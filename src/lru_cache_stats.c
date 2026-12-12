/**
 * @file lru_cache_stats.c
 * @brief LRU 缓存聚合统计（分片求和的只读访问器）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * O14 的分片结构刻意不维护跨分片聚合计数器：分片间共享计数变量会把
 * Lock Striping 的并行度重新压回单点竞争。统计值一律由本单元遍历分片
 * 按需求和，故访问器本身无锁，读到的是各分片计数的近似快照。
 * 与 lru_cache.c 的读写路径分离后，缓存热路径不必携带统计代码的
 * 可读性负担，统计口径也只有这一处定义。
 */

#include "lru_cache.h"

#include <stdint.h>

/* 遍历所有分片求和：各访问器共用同一遍历形状。 */
uint64_t lru_cache_get_entry_count(lru_cache_t *cache)
{
    if (!cache)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
        total += cache->shards[i].entry_count;
    return total;
}

uint64_t lru_cache_get_current_size(lru_cache_t *cache)
{
    if (!cache)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
        total += cache->shards[i].current_size;
    return total;
}

uint64_t lru_cache_get_hit_count(lru_cache_t *cache)
{
    if (!cache)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
        total += cache->shards[i].hit_count;
    return total;
}

uint64_t lru_cache_get_miss_count(lru_cache_t *cache)
{
    if (!cache)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
        total += cache->shards[i].miss_count;
    return total;
}

double lru_cache_get_hit_rate(lru_cache_t *cache)
{
    if (!cache)
        return 0.0;
    uint64_t hits = 0, misses = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
    {
        hits   += cache->shards[i].hit_count;
        misses += cache->shards[i].miss_count;
    }
    uint64_t total = hits + misses;
    if (total == 0)
        return 0.0;
    return (double)hits / total;
}

uint64_t lru_cache_get_evict_count(lru_cache_t *cache)
{
    if (!cache)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < cache->num_shards; i++)
        total += cache->shards[i].evict_count;
    return total;
}
