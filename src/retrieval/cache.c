/**
 * @file cache.c
 * @brief 检索缓存（增强型LRU实现，支持TTL和统计）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：原 646 行单文件按职责拆为五单元。本单元保留实例生命周期
 * （创建/销毁）与两项运行期配置（默认 TTL、LFU 辅助开关）；哈希表与
 * LRU 链表原语见 cache_ht.c，读路径见 cache_get.c，写路径与容量淘汰见
 * cache_put.c，统计与过期清扫见 cache_stats.c。结构定义与跨单元原型
 * 收拢在 cache_internal.h。
 */

#include "cache_internal.h"

airy_err_t airy_mr_retrieval_cache_create(size_t max_size, airy_mr_retrieval_cache_t **out_cache)
{

    if (!out_cache)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_create: invalid parameters, out_cache=%p", (void *)out_cache);
        return AIRY_EINVAL;
    }

    airy_mr_retrieval_cache_t *cache =
        (airy_mr_retrieval_cache_t *) AIRY_CALLOC(1, sizeof(airy_mr_retrieval_cache_t));
    if (!cache)
    {
        AIRY_LOG_ERROR("Failed to allocate cache");
        return AIRY_ENOMEM;
    }

    cache->max_size     = max_size;
    cache->default_ttl  = DEFAULT_CACHE_TTL_SEC;
    cache->enable_stats = 1; /* 默认启用统计 */
    cache->enable_lfu   = 0;

    /* === O10: 初始化哈希表，负载因子 0.5 === */
    cache->ht_size = cache_next_pow2((size_t)(max_size / CACHE_HT_LOAD_FACTOR) + 1);
    cache->ht_mask = cache->ht_size - 1;
    cache->ht_nodes = (cache_node_t **) AIRY_CALLOC(cache->ht_size, sizeof(cache_node_t *));
    if (!cache->ht_nodes)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_create: failed to allocate hash table, ht_size=%zu", cache->ht_size);
        AIRY_FREE(cache);
        return AIRY_ENOMEM;
    }

    /* 初始化统计信息 */
    AIRY_MEMSET(&cache->stats, 0, sizeof(cache_stats_t));
    cache->stats.last_stats_reset = airy_time_monotonic_ns();

    cache->lock = airy_mr_mutex_create();
    if (!cache->lock)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_cache_create: failed to create mutex");
        AIRY_FREE(cache);
        return AIRY_ENOMEM;
    }

    *out_cache = cache;
    return AIRY_SUCCESS;
}

void airy_mr_retrieval_cache_destroy(airy_mr_retrieval_cache_t *cache)
{
    if (!cache)
        return;

    airy_mr_mutex_lock(cache->lock);
    cache_node_t *node = cache->head;
    while (node)
    {
        cache_node_t *next = node->next;
        AIRY_FREE(node->key);
        if (node->result_ids)
        {
            for (size_t i = 0; i < node->result_count; i++)
                AIRY_FREE(node->result_ids[i]);
            AIRY_FREE(node->result_ids);
        }
        AIRY_FREE(node);
        node = next;
    }
    /* O10: 释放哈希表 */
    AIRY_FREE(cache->ht_nodes);
    airy_mr_mutex_unlock(cache->lock);
    airy_mr_mutex_free(cache->lock);
    AIRY_FREE(cache);
}

/**
 * @brief 配置缓存默认TTL
 * @param cache 缓存实例
 * @param ttl_seconds TTL值（秒），0表示永不过期
 * @return 错误码
 */
airy_err_t airy_mr_retrieval_cache_set_default_ttl(airy_mr_retrieval_cache_t *cache, uint32_t ttl_seconds)
{

    if (!cache)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(cache->lock);
    cache->default_ttl = ttl_seconds;
    airy_mr_mutex_unlock(cache->lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 启用或禁用LFU辅助策略
 * @param cache 缓存实例
 * @param enable 是否启用（1=启用，0=禁用）
 * @return 错误码
 */
airy_err_t airy_mr_retrieval_cache_enable_lfu(airy_mr_retrieval_cache_t *cache, int enable)
{

    if (!cache)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(cache->lock);
    cache->enable_lfu = enable;
    airy_mr_mutex_unlock(cache->lock);

    return AIRY_SUCCESS;
}
