/**
 * @file cache_manager.h
 * @brief LRU缓存管理接口（托管模式，带 agentrt_error_t 返回值）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 本模块提供与 lru_cache.h 不同的托管式缓存接口：
 * - 函数返回 agentrt_error_t 错误码
 * - 支持默认 TTL
 * - 与 lru_cache.h 的基础接口互不冲突
 */

#ifndef CACHE_MANAGER_H
#define CACHE_MANAGER_H

#include "memory_compat.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define MAX_CACHE_ENTRIES 10000
#define DEFAULT_CACHE_TTL_SECONDS 3600

    typedef struct managed_cache_entry
    {
        char                       *key;
        void                       *value;
        size_t                      value_size;
        uint64_t                    access_count;
        uint64_t                    last_access_ns;
        uint64_t                    create_time_ns;
        uint64_t                    expire_time_ns;
        uint32_t                    flags;
        struct managed_cache_entry *prev;
        struct managed_cache_entry *next;
        struct managed_cache_entry *hash_next;
    } managed_cache_entry_t;

    typedef struct managed_lru_cache
    {
        char                   *cache_name;
        uint64_t                max_size;
        uint64_t                current_size;
        uint64_t                entry_count;
        uint64_t                hit_count;
        uint64_t                miss_count;
        uint64_t                evict_count;
        managed_cache_entry_t **hash_table;
        size_t                  hash_table_size;
        managed_cache_entry_t  *head;
        managed_cache_entry_t  *tail;
        agentrt_mutex_t        *lock;
        uint32_t                default_ttl_seconds;
    } managed_lru_cache_t;

    agentrt_error_t managed_lru_cache_create(const char *name, uint64_t max_size, managed_lru_cache_t **out_cache);
    void            managed_lru_cache_destroy(managed_lru_cache_t *cache);
    agentrt_error_t managed_lru_cache_get(managed_lru_cache_t *cache,
                                          const char          *key,
                                          void               **out_value,
                                          size_t              *out_size);
    agentrt_error_t managed_lru_cache_put(managed_lru_cache_t *cache, const char *key, const void *value, size_t size);
    agentrt_error_t managed_lru_cache_remove(managed_lru_cache_t *cache, const char *key);
    void            managed_lru_cache_clear(managed_lru_cache_t *cache);
    uint64_t        managed_lru_cache_get_hit_count(managed_lru_cache_t *cache);
    uint64_t        managed_lru_cache_get_miss_count(managed_lru_cache_t *cache);
    double          managed_lru_cache_get_hit_rate(managed_lru_cache_t *cache);

#ifdef __cplusplus
}
#endif

#endif /* CACHE_MANAGER_H */
