/**
 * @file cache_stats.c
 * @brief 检索缓存统计快照与过期清扫
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：从 646 行的 cache.c 拆出统计与清扫。统计读取返回堆上副本，
 * 调用方持有并自行释放；清扫只在持锁窗口内遍历整条 LRU 链表，逐条比对
 * TTL 后摘链、移表、释放，并同步 current_size 与 expirations 计数。
 */

#include "cache_internal.h"

/**
 * @brief 获取缓存性能统计信息
 * @param cache 缓存实例
 * @param[out] stats 输出的统计信息结构体
 * @return 错误码
 */
airy_err_t airy_mr_retrieval_cache_get_stats(airy_mr_retrieval_cache_t *cache, cache_stats_t **stats)
{

    if (!cache || !stats)
        return AIRY_EINVAL;

    if (!cache->enable_stats)
    {
        /* 统计未启用 */
        *stats = NULL;
        return AIRY_EPERM;
    }

    airy_mr_mutex_lock(cache->lock);
    cache_stats_t *copy = (cache_stats_t *) AIRY_MALLOC(sizeof(cache_stats_t));
    if (!copy)
    {
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_ENOMEM;
    }
    AIRY_MEMCPY_SAFE(copy, &cache->stats, sizeof(cache_stats_t), sizeof(cache_stats_t));
    *stats = copy;
    airy_mr_mutex_unlock(cache->lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 重置缓存统计信息
 * @param cache 缓存实例
 * @return 错误码
 */
airy_err_t airy_mr_retrieval_cache_reset_stats(airy_mr_retrieval_cache_t *cache)
{
    if (!cache)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(cache->lock);
    AIRY_MEMSET(&cache->stats, 0, sizeof(cache_stats_t));
    cache->stats.last_stats_reset = airy_time_monotonic_ns();
    airy_mr_mutex_unlock(cache->lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 清除所有过期的缓存条目
 * @param cache 缓存实例
 * @param[out] cleared_count 清除的条目数（可选）
 * @return 错误码
 */
airy_err_t airy_mr_retrieval_cache_purge_expired(airy_mr_retrieval_cache_t *cache, size_t *cleared_count)
{

    if (!cache)
        return AIRY_EINVAL;

    size_t   cleared = 0;
    uint64_t now     = airy_time_monotonic_ns();

    airy_mr_mutex_lock(cache->lock);
    cache_node_t *node = cache->head;

    while (node)
    {
        cache_node_t *next_node = node->next;

        if (node->ttl_seconds > 0)
        {
            uint64_t age_sec = (now - node->created_at) / 1000000000ULL;
            if (age_sec >= node->ttl_seconds)
            {
                /* O10: 从哈希表中移除过期条目 */
                cache_ht_remove(cache, node);
                /* 条目已过期，移除它 */
                if (node->prev)
                    node->prev->next = node->next;
                if (node->next)
                    node->next->prev = node->prev;
                if (cache->head == node)
                    cache->head = node->next;
                if (cache->tail == node)
                    cache->tail = node->prev;

                AIRY_FREE(node->key);
                if (node->result_ids)
                {
                    for (size_t i = 0; i < node->result_count; i++)
                    {
                        AIRY_FREE(node->result_ids[i]);
                    }
                    AIRY_FREE(node->result_ids);
                }
                AIRY_FREE(node);
                cache->current_size--;
                cleared++;

                if (cache->enable_stats)
                {
                    cache->stats.expirations++;
                }
            }
        }

        node = next_node;
    }

    airy_mr_mutex_unlock(cache->lock);

    if (cleared_count)
    {
        *cleared_count = cleared;
    }

    return AIRY_SUCCESS;
}
