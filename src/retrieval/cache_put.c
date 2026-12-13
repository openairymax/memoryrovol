/**
 * @file cache_put.c
 * @brief 检索缓存写路径（既有键更新、新键插入、超容淘汰）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：从 646 行的 cache.c 拆出写路径。键已存在时原地换结果集并前移；
 * 新键插入头部后若越过 max_size 则摘除链表尾，同时从哈希表移除，保证
 * 「链表长度」与「哈希表可见条目」始终一致。深拷贝失败时逐层回滚。
 *
 * 原文件三处注释带截断替换字符（「释放旧结」「复制新结」「创建新节」），
 * 本次重写补全为「释放旧结点」「复制新结果」「创建新节点」，除此之外
 * 未改任何代码与注释语义。
 */

#include "cache_internal.h"

airy_err_t airy_mr_retrieval_cache_put(airy_mr_retrieval_cache_t *cache,
                                            const char                *query,
                                            const char               **result_ids,
                                            size_t                     result_count)
{

    if (!cache || !query || !result_ids || result_count == 0)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_put: invalid parameters, cache=%p query=%p result_ids=%p result_count=%zu",
                          (const void *)cache, (const void *)query,
                          (const void *)result_ids, result_count);
        return AIRY_EINVAL;
    }

    char key_buf[32];
    snprintf(key_buf, sizeof(key_buf), "%lx", hash_key(query));

    airy_mr_mutex_lock(cache->lock);

    /* === O10: O(1) 哈希表查找替代 O(n) 链表扫描 === */
    cache_node_t *node = cache_ht_find(cache, key_buf);

    // 如果已存在，更新并移动到头部
    if (node)
    {
        // 释放旧结点
        for (size_t i = 0; i < node->result_count; i++)
            AIRY_FREE(node->result_ids[i]);
        AIRY_FREE(node->result_ids);
        // 复制新结果
        node->result_ids = NULL;
        SAFE_MALLOC_ARRAY(node->result_ids, result_count, sizeof(char *));
        if (!node->result_ids) {
            AIRY_LOG_ERROR("airy_mr_retrieval_cache_put: failed to allocate result_ids for existing node, result_count=%zu",
                              result_count);
            airy_mr_mutex_unlock(cache->lock);
            return AIRY_ENOMEM;
        }
        for (size_t i = 0; i < result_count; i++)
        {
            node->result_ids[i] = AIRY_STRDUP(result_ids[i]);
            if (!node->result_ids[i])
            {
                for (size_t j = 0; j < i; j++)
                    AIRY_FREE(node->result_ids[j]);
                AIRY_FREE(node->result_ids);
                node->result_ids   = NULL;
                node->result_count = 0;
                airy_mr_mutex_unlock(cache->lock);
                return AIRY_ENOMEM;
            }
        }
        node->result_count = result_count;
        node->timestamp    = airy_time_monotonic_ns();
        move_to_head(node, cache);
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_SUCCESS;
    }

    // 创建新节点
    node = (cache_node_t *) AIRY_CALLOC(1, sizeof(cache_node_t));
    if (!node)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_put: failed to allocate cache node");
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_ENOMEM;
    }
    node->key = AIRY_STRDUP(key_buf);
    if (!node->key)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_put: failed to duplicate key");
        AIRY_FREE(node);
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_ENOMEM;
    }
    node->result_ids = NULL;
    SAFE_MALLOC_ARRAY(node->result_ids, result_count, sizeof(char *));
    if (!node->result_ids) {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_put: failed to allocate result_ids for new node, result_count=%zu",
                          result_count);
        AIRY_FREE(node->key);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(cache->lock);
        return AIRY_ENOMEM;
    }
    for (size_t i = 0; i < result_count; i++)
    {
        node->result_ids[i] = AIRY_STRDUP(result_ids[i]);
        if (!node->result_ids[i])
        {
            for (size_t j = 0; j < i; j++)
                AIRY_FREE(node->result_ids[j]);
            AIRY_FREE(node->result_ids);
            AIRY_FREE(node->key);
            AIRY_FREE(node);
            airy_mr_mutex_unlock(cache->lock);
            return AIRY_ENOMEM;
        }
    }
    node->result_count = result_count;
    node->timestamp    = airy_time_monotonic_ns();
    node->created_at   = airy_time_monotonic_ns(); /* 设置创建时间 */
    node->access_count = 1;                           /* 初始访问次数为1 */
    node->ttl_seconds  = cache->default_ttl;          /* 使用默认TTL */

    /* 插入头部 */
    node->next = cache->head;
    node->prev = NULL;
    if (cache->head)
        cache->head->prev = node;
    cache->head = node;
    if (!cache->tail)
        cache->tail = node;
    cache->current_size++;

    /* O10: 插入哈希表 */
    cache_ht_insert(cache, node);

    /* 如果超过最大容量，移除尾部 */
    if (cache->current_size > cache->max_size)
    {
        cache_node_t *tail = cache->tail;
        if (tail)
        {
            /* O10: 从哈希表中移除 */
            cache_ht_remove(cache, tail);
            cache->tail = tail->prev;
            if (cache->tail)
                cache->tail->next = NULL;
            AIRY_FREE(tail->key);
            for (size_t i = 0; i < tail->result_count; i++)
                AIRY_FREE(tail->result_ids[i]);
            AIRY_FREE(tail->result_ids);
            AIRY_FREE(tail);
            cache->current_size--;

            if (cache->enable_stats)
            {
                cache->stats.evictions++;
            }
        }
    }

    airy_mr_mutex_unlock(cache->lock);
    return AIRY_SUCCESS;
}
