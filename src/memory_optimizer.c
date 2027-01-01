/**
 * @file memory_optimizer.c
 * @brief MemoryRovol 内存优化器实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 内存优化器负责四层记忆系统的内存管理和优化。
 * 本文件是主入口，整合了内存池和LRU缓存模块。
 *
 * 架构：
 * - memory_pool.c/h: 内存池管理
 * - lru_cache.c/h: LRU缓存管理
 * - memory_optimizer.c: 优化器主逻辑（本文件）
 */

#include "airy_rt.h"
#include "config.h"
#include "logger.h"
#include "lru_cache.h"
#include "memory_pool.h"
#include "memoryrovol.h"

#include <stdlib.h>
#include <string.h>

#define MAX_MEMORY_POOLS 16
#define DEFAULT_POOL_SIZE (64 * 1024 * 1024)
#define DEFAULT_CACHE_SIZE (128 * 1024 * 1024)
#define DEFRAGMENT_THRESHOLD 0.3

struct airy_mr_memory_optimizer
{
    char                    *optimizer_id;
    memory_pool_t           *pools[MAX_MEMORY_POOLS];
    uint32_t                 pool_count;
    lru_cache_t             *caches[MAX_MEMORY_POOLS];
    uint32_t                 cache_count;
    uint64_t                 total_allocated;
    uint64_t                 total_freed;
    uint64_t                 peak_usage;
    uint64_t                 cache_hits;
    uint64_t                 cache_misses;
    uint64_t                 defrag_operations;
    double                   fragmentation_ratio;
    airy_mr_mutex_t         *lock;
    airy_mr_observability_t *obs;
    uint64_t                 last_defrag_time_ns;
    uint32_t                 defrag_interval_ms;
    uint8_t                  auto_defrag;
    uint8_t                  auto_compress;
};
typedef struct airy_mr_memory_optimizer airy_mr_optimizer_t;

static airy_mr_optimizer_t *g_memory_optimizer = NULL;

airy_mr_optimizer_t *airy_mr_optimizer_create(void)
{
    airy_mr_optimizer_t *opt =
        (airy_mr_optimizer_t *) AIRY_CALLOC(1, sizeof(airy_mr_optimizer_t));
    if (!opt)
        return NULL;

    opt->optimizer_id        = AIRY_STRDUP("memory_optimizer_default");
    opt->pool_count          = 0;
    opt->cache_count         = 0;
    opt->total_allocated     = 0;
    opt->total_freed         = 0;
    opt->peak_usage          = 0;
    opt->cache_hits          = 0;
    opt->cache_misses        = 0;
    opt->defrag_operations   = 0;
    opt->fragmentation_ratio = 0.0;
    opt->defrag_interval_ms  = 60000;
    opt->auto_defrag         = 1;
    opt->auto_compress       = 1;

    opt->lock = airy_mr_mutex_create();
    if (!opt->lock)
    {
        AIRY_FREE(opt->optimizer_id);
        AIRY_FREE(opt);
        return NULL;
    }

    opt->obs = airy_mr_observability_create();
    if (opt->obs)
    {
        airy_mr_observability_register_metric(
            opt->obs, "memory_allocated_total", AIRY_METRIC_COUNTER, "Total memory allocated");
        airy_mr_observability_register_metric(
            opt->obs, "memory_freed_total", AIRY_METRIC_COUNTER, "Total memory freed");
        airy_mr_observability_register_metric(opt->obs, "memory_peak_usage", AIRY_METRIC_GAUGE, "Peak memory usage");
        airy_mr_observability_register_metric(opt->obs, "cache_hit_rate", AIRY_METRIC_GAUGE, "Cache hit rate");
    }

    g_memory_optimizer = opt;
    return opt;
}

void airy_mr_optimizer_destroy(airy_mr_optimizer_t *opt)
{
    if (!opt)
        return;

    if (opt == g_memory_optimizer)
    {
        g_memory_optimizer = NULL;
    }

    for (uint32_t i = 0; i < opt->pool_count; i++)
    {
        if (opt->pools[i])
        {
            memory_pool_destroy(opt->pools[i]);
        }
    }

    for (uint32_t i = 0; i < opt->cache_count; i++)
    {
        if (opt->caches[i])
        {
            lru_cache_destroy(opt->caches[i]);
        }
    }

    if (opt->obs)
    {
        airy_mr_observability_destroy(opt->obs);
    }

    if (opt->lock)
    {
        airy_mr_mutex_free(opt->lock);
    }

    if (opt->optimizer_id)
    {
        AIRY_FREE(opt->optimizer_id);
    }

    AIRY_FREE(opt);
}

airy_err_t airy_mr_optimizer_create_pool(airy_mr_optimizer_t *opt,
                                                     uint8_t                     pool_id,
                                                     const char                 *name,
                                                     uint64_t                    size)
{

    if (!opt || !name)
        return AIRY_EINVAL;
    if (pool_id >= MAX_MEMORY_POOLS)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(opt->lock);

    if (opt->pools[pool_id])
    {
        airy_mr_mutex_unlock(opt->lock);
        return AIRY_EEXIST;
    }

    memory_pool_t *pool = memory_pool_create(pool_id, name, size);
    if (!pool)
    {
        airy_mr_mutex_unlock(opt->lock);
        return AIRY_ENOMEM;
    }

    opt->pools[pool_id] = pool;
    opt->pool_count++;

    airy_mr_mutex_unlock(opt->lock);
    return AIRY_SUCCESS;
}

void *airy_mr_optimizer_alloc(airy_mr_optimizer_t *opt, uint8_t pool_id, size_t size)
{

    if (!opt || pool_id >= MAX_MEMORY_POOLS)
        return NULL;

    memory_pool_t *pool = opt->pools[pool_id];
    if (!pool)
        return NULL;

    void *ptr = memory_pool_alloc(pool, size);
    if (ptr)
    {
        airy_mr_mutex_lock(opt->lock);
        opt->total_allocated += size;
        if (opt->total_allocated > opt->peak_usage)
        {
            opt->peak_usage = opt->total_allocated;
        }
        airy_mr_mutex_unlock(opt->lock);
    }

    return ptr;
}

void airy_mr_optimizer_free(airy_mr_optimizer_t *opt, uint8_t pool_id, void *ptr)
{

    if (!opt || pool_id >= MAX_MEMORY_POOLS || !ptr)
        return;

    memory_pool_t *pool = opt->pools[pool_id];
    if (!pool)
        return;

    memory_pool_free(pool, ptr);
}

airy_err_t airy_mr_optimizer_create_cache(airy_mr_optimizer_t *opt,
                                                      uint32_t                    cache_id,
                                                      const char                 *name,
                                                      uint64_t                    max_size)
{

    if (!opt || !name)
        return AIRY_EINVAL;
    if (cache_id >= MAX_MEMORY_POOLS)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(opt->lock);

    if (opt->caches[cache_id])
    {
        airy_mr_mutex_unlock(opt->lock);
        return AIRY_EEXIST;
    }

    lru_cache_t *cache = lru_cache_create(name, max_size, 1024);
    if (!cache)
    {
        airy_mr_mutex_unlock(opt->lock);
        return AIRY_ENOMEM;
    }

    opt->caches[cache_id] = cache;
    opt->cache_count++;

    airy_mr_mutex_unlock(opt->lock);
    return AIRY_SUCCESS;
}

void *airy_mr_optimizer_cache_get(airy_mr_optimizer_t *opt,
                                         uint32_t                    cache_id,
                                         const char                 *key,
                                         size_t                     *out_size)
{

    if (!opt || cache_id >= MAX_MEMORY_POOLS || !key)
        return NULL;

    lru_cache_t *cache = opt->caches[cache_id];
    if (!cache)
        return NULL;

    void *result = lru_cache_get_copy(cache, key, out_size);

    airy_mr_mutex_lock(opt->lock);
    if (result)
    {
        opt->cache_hits++;
    }
    else
    {
        opt->cache_misses++;
    }
    airy_mr_mutex_unlock(opt->lock);

    return result;
}

int airy_mr_optimizer_cache_put(airy_mr_optimizer_t *opt,
                                       uint32_t                    cache_id,
                                       const char                 *key,
                                       const void                 *value,
                                       size_t                      size,
                                       uint32_t                    ttl_seconds)
{

    if (!opt || cache_id >= MAX_MEMORY_POOLS || !key || !value)
        return AIRY_EINVAL;

    lru_cache_t *cache = opt->caches[cache_id];
    if (!cache)
        return AIRY_EINVAL;

    return lru_cache_put(cache, key, value, size, ttl_seconds);
}

airy_err_t airy_mr_optimizer_defragment(airy_mr_optimizer_t *opt, uint8_t pool_id)
{

    if (!opt || pool_id >= MAX_MEMORY_POOLS)
        return AIRY_EINVAL;

    memory_pool_t *pool = opt->pools[pool_id];
    if (!pool)
        return AIRY_ENOENT;

    double frag = memory_pool_get_fragmentation_ratio(pool);
    if (frag < DEFRAGMENT_THRESHOLD)
    {
        return AIRY_SUCCESS;
    }

    airy_mr_mutex_lock(opt->lock);
    opt->defrag_operations++;

    memory_block_header_t *block     = pool->used_list;
    size_t                 compacted = 0;
    while (block)
    {
        memory_block_header_t *next = block->next;
        if (!block->in_use)
        {
            if (block->prev)
                block->prev->next = next;
            else
                pool->used_list = next;
            if (next)
                next->prev = block->prev;

            block->next = pool->free_list;
            block->prev = NULL;
            if (pool->free_list)
                pool->free_list->prev = block;
            pool->free_list = block;
            compacted++;
        }
        block = next;
    }

    airy_mr_mutex_unlock(opt->lock);

    /* 上面的压缩只是把零散块搬回空闲链；碎片本身由「相邻空闲块未合并」造成，
     * 不合并回大块，下一次大分配照样失败。 */
    int      merged = memory_pool_defragment(pool);
    uint64_t blocks = memory_pool_get_free_block_count(pool);

    AIRY_LOG_INFO("Defragmented pool %u: %zu blocks compacted, %d pairs merged "
                  "(free blocks=%llu, frag=%.1f%%)",
                  pool_id, compacted, merged, (unsigned long long) blocks, frag * 100);

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_optimizer_get_stats(airy_mr_optimizer_t *opt, char *out_json, size_t json_size)
{

    if (!opt || !out_json)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(opt->lock);

    int written = snprintf(out_json,
                           json_size,
                           "{"
                           "\"optimizer_id\": \"%s\","
                           "\"pool_count\": %u,"
                           "\"cache_count\": %u,"
                           "\"total_allocated\": %lu,"
                           "\"total_freed\": %lu,"
                           "\"peak_usage\": %lu,"
                           "\"cache_hits\": %lu,"
                           "\"cache_misses\": %lu,"
                           "\"defrag_operations\": %lu,"
                           "\"cache_hit_rate\": %.3f"
                           "}",
                           opt->optimizer_id ? opt->optimizer_id : "unknown",
                           opt->pool_count,
                           opt->cache_count,
                           (unsigned long) opt->total_allocated,
                           (unsigned long) opt->total_freed,
                           (unsigned long) opt->peak_usage,
                           (unsigned long) opt->cache_hits,
                           (unsigned long) opt->cache_misses,
                           (unsigned long) opt->defrag_operations,
                           (opt->cache_hits + opt->cache_misses) > 0
                               ? (double) opt->cache_hits / (opt->cache_hits + opt->cache_misses)
                               : 0.0);

    airy_mr_mutex_unlock(opt->lock);

    if (written < 0 || (size_t) written >= json_size)
    {
        return AIRY_ERANGE;
    }

    return AIRY_SUCCESS;
}

airy_mr_optimizer_t *airy_mr_optimizer_get_global(void)
{
    return g_memory_optimizer;
}
