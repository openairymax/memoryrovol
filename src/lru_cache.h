/**
 * @file lru_cache.h
 * @brief LRU 缓存管理接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * === O14: 分片 LRU 缓存（Lock Striping） ===
 * 将缓存分为多个独立分片，每个分片有独立的锁和 LRU 链表。
 * 键通过哈希映射到分片，不同分片间的操作完全并行。
 * 默认分片数为 16，适合大多数多核场景。
 */

#ifndef LRU_CACHE_H
#define LRU_CACHE_H

#include "airy_rt.h"
#include "memory_compat.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define DEFAULT_CACHE_TTL_SECONDS 3600
#define LRU_CACHE_DEFAULT_SHARDS  16

    typedef struct cache_entry
    {
        char               *key;
        void               *value;
        size_t              value_size;
        uint64_t            access_count;
        uint64_t            last_access_ns;
        uint64_t            create_time_ns;
        uint64_t            expire_time_ns;
        uint32_t            flags;
        struct cache_entry *prev;
        struct cache_entry *next;
        struct cache_entry *hash_next;
    } cache_entry_t;

    /* === O14: 单个分片结构 === */
    typedef struct lru_cache_shard
    {
        cache_entry_t  **hash_table;
        size_t           hash_table_size;
        cache_entry_t   *head;
        cache_entry_t   *tail;
        uint64_t         current_size;
        uint64_t         entry_count;
        uint64_t         hit_count;
        uint64_t         miss_count;
        uint64_t         evict_count;
        airy_mr_mutex_t *lock;
    } lru_cache_shard_t;

    /* === 聚合统计通过 accessor 函数按需汇总各分片得到（O14 Lock Striping） ===
     * 不在结构体中维护聚合计数器，避免分片间共享变量的数据竞争；
     * 配置型字段(max_size/num_shards/default_ttl_seconds)在 create 时设定后只读。 */
    typedef struct lru_cache
    {
        char               *cache_name;
        uint64_t            max_size;
        uint32_t            num_shards;
        uint32_t            default_ttl_seconds;
        lru_cache_shard_t  *shards;
    } lru_cache_t;

    lru_cache_t *lru_cache_create(const char *name, uint64_t max_size, size_t hash_size);
    void         lru_cache_destroy(lru_cache_t *cache);
    void        *lru_cache_get(lru_cache_t *cache, const char *key, size_t *out_size);
    void        *lru_cache_get_copy(lru_cache_t *cache, const char *key, size_t *out_size);
    int      lru_cache_put(lru_cache_t *cache, const char *key, const void *value, size_t size, uint32_t ttl_seconds);
    int      lru_cache_remove(lru_cache_t *cache, const char *key);
    void     lru_cache_clear(lru_cache_t *cache);
    uint64_t lru_cache_get_entry_count(lru_cache_t *cache);
    uint64_t lru_cache_get_current_size(lru_cache_t *cache);
    uint64_t lru_cache_get_hit_count(lru_cache_t *cache);
    uint64_t lru_cache_get_miss_count(lru_cache_t *cache);
    double   lru_cache_get_hit_rate(lru_cache_t *cache);
    uint64_t lru_cache_get_evict_count(lru_cache_t *cache);

#ifdef __cplusplus
}
#endif

#endif /* LRU_CACHE_H */