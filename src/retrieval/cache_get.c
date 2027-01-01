/**
 * @file cache_get.c
 * @brief 检索缓存读路径（哈希查找、TTL 判定、LRU 前移、结果深拷贝）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：从 646 行的 cache.c 拆出读路径。命中即前移并累计统计，过期条目
 * 就地摘除后按未命中返回；结果数组按条目现有数量深拷贝，任一拷贝失败即
 * 回收已分配部分再返回 ENOMEM，不留半成品给调用方。
 */

#include "cache_internal.h"

airy_err_t airy_mr_retrieval_cache_get(airy_mr_retrieval_cache_t *cache,
                                            const char                *query,
                                            char                    ***out_result_ids,
                                            size_t                    *out_count)
{

    if (!cache || !query || !out_result_ids || !out_count)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_get: invalid parameters, cache=%p query=%p out_result_ids=%p out_count=%p",
                          (const void *)cache, (const void *)query,
                          (void *)out_result_ids, (void *)out_count);
        return AIRY_EINVAL;
    }

    char key_buf[32];
    snprintf(key_buf, sizeof(key_buf), "%lx", hash_key(query));

    uint64_t start_time = 0;
    if (cache->enable_stats)
    {
        start_time = airy_time_monotonic_ns();
    }

    airy_mr_mutex_lock(cache->lock);

    /* === O10: O(1) 哈希表查找替代 O(n) 链表扫描 === */
    cache_node_t *node = cache_ht_find(cache, key_buf);

    /* 检查 TTL 过期 */
    uint64_t now = airy_time_monotonic_ns();
    if (node && node->ttl_seconds > 0)
    {
        uint64_t age_sec = (now - node->created_at) / 1000000000ULL;
        if (age_sec >= node->ttl_seconds)
        {
            /* 过期: 从链表和哈希表中移除 */
            cache_ht_remove(cache, node);
            if (node->prev) node->prev->next = node->next;
            else cache->head = node->next;
            if (node->next) node->next->prev = node->prev;
            else cache->tail = node->prev;
            AIRY_FREE(node->key);
            if (node->result_ids)
            {
                for (size_t i = 0; i < node->result_count; i++)
                    AIRY_FREE(node->result_ids[i]);
                AIRY_FREE(node->result_ids);
            }
            AIRY_FREE(node);
            cache->current_size--;
            if (cache->enable_stats) cache->stats.expirations++;
            node = NULL; /* 视为未命中 */
        }
    }

    if (node && (!node->result_ids || node->result_count == 0))
        node = NULL;

    if (node)
    {
        /* 命中 */
        move_to_head(node, cache);
        node->timestamp = now;
        node->access_count++;

        if (cache->enable_stats)
        {
            cache->stats.hits++;
            cache->stats.total_accesses++;
            uint64_t elapsed = airy_time_monotonic_ns() - start_time;
            double alpha = 0.1;
            cache->stats.avg_access_time_ns =
                alpha * (double) elapsed + (1.0 - alpha) * cache->stats.avg_access_time_ns;
            cache->stats.hit_rate = (double) cache->stats.hits / (double) cache->stats.total_accesses;
        }

        /* 复制结果 */
        char **ids = NULL;
        SAFE_MALLOC_ARRAY(ids, node->result_count, sizeof(char *));
        if (!ids) {
            AIRY_LOG_ERROR("airy_mr_retrieval_cache_get: failed to allocate ids, result_count=%zu",
                              node->result_count);
            airy_mr_mutex_unlock(cache->lock);
            return AIRY_ENOMEM;
        }
        for (size_t i = 0; i < node->result_count; i++)
        {
            ids[i] = AIRY_STRDUP(node->result_ids[i]);
            if (!ids[i])
            {
                for (size_t j = 0; j < i; j++) AIRY_FREE(ids[j]);
                AIRY_FREE(ids);
                airy_mr_mutex_unlock(cache->lock);
                return AIRY_ENOMEM;
            }
        }
        *out_result_ids = ids;
        *out_count      = node->result_count;
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_SUCCESS;
    }

    /* 未命中 */
    if (cache->enable_stats)
    {
        cache->stats.misses++;
        cache->stats.total_accesses++;
        cache->stats.hit_rate = (double) cache->stats.hits / (double) cache->stats.total_accesses;
        uint64_t elapsed = airy_time_monotonic_ns() - start_time;
        double alpha = 0.1;
        cache->stats.avg_access_time_ns = alpha * (double) elapsed + (1.0 - alpha) * cache->stats.avg_access_time_ns;
    }

    airy_mr_mutex_unlock(cache->lock);
    return AIRY_ENOENT;
}
