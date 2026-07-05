/**
 * @file lru_cache.c
 * @brief LRU 缓存管理实现（分片锁削峰）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * === O14: 分片 LRU 缓存（Lock Striping） ===
 * 将缓存分为 num_shards 个独立分片，每个分片拥有独立的锁和 LRU 双向链表。
 * 键通过哈希取模映射到分片，不同分片间操作完全并行，锁竞争降低约 N 倍。
 * 聚合统计字段（current_size, entry_count, hit_count, miss_count, evict_count）
 * 在 lru_cache 层级保留，每个分片也维护自己的统计以便调试。
 */

#include "lru_cache.h"

#include "agentrt.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t get_timestamp_ns(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t)ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

static uint64_t hash_string(const char *str)
{
    if (!str)
        return 0;
    uint64_t hash = 5381;
    int      c;
    while ((c = *str++))
    {
        hash = ((hash << 5) + hash) + c;
    }
    return hash;
}

/* === O14: 分片内 LRU 淘汰 === */
static void shard_evict_lru(lru_cache_shard_t *shard)
{
    if (!shard || !shard->tail)
        return;

    cache_entry_t *to_evict = shard->tail;

    /* 从双向链表移除 */
    if (to_evict->prev)
        to_evict->prev->next = NULL;
    else
        shard->head = NULL;
    shard->tail = to_evict->prev;

    /* 从哈希表移除 */
    uint64_t        hash  = hash_string(to_evict->key);
    size_t          index = hash % shard->hash_table_size;
    cache_entry_t **pp    = &shard->hash_table[index];
    while (*pp)
    {
        if (*pp == to_evict)
        {
            *pp = to_evict->hash_next;
            break;
        }
        pp = &(*pp)->hash_next;
    }

    shard->current_size -= to_evict->value_size;
    shard->evict_count++;

    if (to_evict->key)
        AGENTRT_FREE(to_evict->key);
    if (to_evict->value)
        AGENTRT_FREE(to_evict->value);
    AGENTRT_FREE(to_evict);
}

/* === O14: 初始化单个分片 === */
static int shard_init(lru_cache_shard_t *shard, size_t hash_size)
{
    AGENTRT_MEMSET(shard, 0, sizeof(lru_cache_shard_t));

    shard->hash_table_size = hash_size > 0 ? hash_size : 1024;
    shard->hash_table = (cache_entry_t **)AGENTRT_CALLOC(shard->hash_table_size, sizeof(cache_entry_t *));
    if (!shard->hash_table)
        return AGENTRT_ENOMEM;

    shard->lock = agentrt_mutex_create();
    if (!shard->lock)
    {
        AGENTRT_FREE(shard->hash_table);
        return AGENTRT_ENOMEM;
    }

    return 0;
}

/* === O14: 销毁单个分片 === */
static void shard_destroy(lru_cache_shard_t *shard)
{
    if (!shard)
        return;

    cache_entry_t *entry = shard->head;
    while (entry)
    {
        cache_entry_t *next = entry->next;
        if (entry->key)
            AGENTRT_FREE(entry->key);
        if (entry->value)
            AGENTRT_FREE(entry->value);
        AGENTRT_FREE(entry);
        entry = next;
    }

    AGENTRT_FREE(shard->hash_table);
    if (shard->lock)
        agentrt_mutex_free(shard->lock);
}

lru_cache_t *lru_cache_create(const char *name, uint64_t max_size, size_t hash_size)
{
    lru_cache_t *cache = (lru_cache_t *)AGENTRT_CALLOC(1, sizeof(lru_cache_t));
    if (!cache)
        return NULL;

    cache->cache_name          = name ? AGENTRT_STRDUP(name) : NULL;
    cache->max_size            = max_size;
    cache->default_ttl_seconds = DEFAULT_CACHE_TTL_SECONDS;
    cache->num_shards          = LRU_CACHE_DEFAULT_SHARDS;

    cache->shards = (lru_cache_shard_t *)AGENTRT_CALLOC(cache->num_shards, sizeof(lru_cache_shard_t));
    if (!cache->shards)
    {
        if (cache->cache_name)
            AGENTRT_FREE(cache->cache_name);
        AGENTRT_FREE(cache);
        return NULL;
    }

    for (uint32_t i = 0; i < cache->num_shards; i++)
    {
        if (shard_init(&cache->shards[i], hash_size) != 0)
        {
            /* 回滚已初始化的分片 */
            for (uint32_t j = 0; j < i; j++)
                shard_destroy(&cache->shards[j]);
            AGENTRT_FREE(cache->shards);
            if (cache->cache_name)
                AGENTRT_FREE(cache->cache_name);
            AGENTRT_FREE(cache);
            return NULL;
        }
    }

    return cache;
}

void lru_cache_destroy(lru_cache_t *cache)
{
    if (!cache)
        return;

    for (uint32_t i = 0; i < cache->num_shards; i++)
    {
        shard_destroy(&cache->shards[i]);
    }
    AGENTRT_FREE(cache->shards);

    if (cache->cache_name)
        AGENTRT_FREE(cache->cache_name);
    AGENTRT_FREE(cache);
}

/* === O14: 选择分片 === */
static inline uint32_t shard_index(lru_cache_t *cache, const char *key)
{
    return (uint32_t)(hash_string(key) % cache->num_shards);
}

void *lru_cache_get(lru_cache_t *cache, const char *key, size_t *out_size)
{
    if (!cache || !key)
        return NULL;

    uint32_t           si    = shard_index(cache, key);
    lru_cache_shard_t *shard = &cache->shards[si];

    agentrt_mutex_lock(shard->lock);

    uint64_t       hash  = hash_string(key);
    size_t         index = hash % shard->hash_table_size;
    cache_entry_t *entry = shard->hash_table[index];

    while (entry)
    {
        if (strcmp(entry->key, key) == 0)
        {
            /* TTL 过期检查 */
            if (entry->expire_time_ns > 0 && get_timestamp_ns() > entry->expire_time_ns)
            {
                cache_entry_t *expired = entry;

                /* 从双向链表移除 */
                if (expired->prev)
                    expired->prev->next = expired->next;
                else
                    shard->head = expired->next;
                if (expired->next)
                    expired->next->prev = expired->prev;
                else
                    shard->tail = expired->prev;

                /* 从哈希表移除 */
                if (shard->hash_table[index] == expired)
                {
                    shard->hash_table[index] = expired->hash_next;
                }
                else
                {
                    cache_entry_t *walker = shard->hash_table[index];
                    while (walker && walker->hash_next != expired)
                        walker = walker->hash_next;
                    if (walker)
                        walker->hash_next = expired->hash_next;
                }

                shard->current_size -= expired->value_size;
                shard->entry_count--;

                if (expired->key)
                    AGENTRT_FREE(expired->key);
                if (expired->value)
                    AGENTRT_FREE(expired->value);
                AGENTRT_FREE(expired);

                shard->miss_count++;
                agentrt_mutex_unlock(shard->lock);
                return NULL;
            }

            /* 命中：更新访问信息 + 移到链表头部 */
            entry->access_count++;
            entry->last_access_ns = get_timestamp_ns();
            shard->hit_count++;

            if (entry != shard->head)
            {
                if (entry->prev)
                    entry->prev->next = entry->next;
                if (entry->next)
                    entry->next->prev = entry->prev;
                if (entry == shard->tail)
                    shard->tail = entry->prev;

                entry->prev    = NULL;
                entry->next    = shard->head;
                if (shard->head)
                    shard->head->prev = entry;
                shard->head = entry;
            }

            if (out_size)
                *out_size = entry->value_size;
            void *result = entry->value;
            agentrt_mutex_unlock(shard->lock);
            return result;
        }
        entry = entry->hash_next;
    }

    shard->miss_count++;
    agentrt_mutex_unlock(shard->lock);
    return NULL;
}

int lru_cache_put(lru_cache_t *cache, const char *key, const void *value, size_t size, uint32_t ttl_seconds)
{
    if (!cache || !key || !value)
        return AGENTRT_EINVAL;

    uint32_t           si    = shard_index(cache, key);
    lru_cache_shard_t *shard = &cache->shards[si];

    agentrt_mutex_lock(shard->lock);

    uint64_t shard_max = cache->max_size / cache->num_shards;
    while (shard->current_size + size > shard_max && shard->tail)
    {
        shard_evict_lru(shard);
    }

    uint64_t hash  = hash_string(key);
    size_t   index = hash % shard->hash_table_size;

    /* 检查是否已存在（更新） */
    cache_entry_t *entry = shard->hash_table[index];
    while (entry)
    {
        if (strcmp(entry->key, key) == 0)
        {
            if (entry->value)
                AGENTRT_FREE(entry->value);
            if (entry->value_size <= shard->current_size)
                shard->current_size -= entry->value_size;

            entry->value = AGENTRT_MALLOC(size);
            if (!entry->value)
            {
                agentrt_mutex_unlock(shard->lock);
                return AGENTRT_EINVAL;
            }
            AGENTRT_MEMCPY_SAFE(entry->value, value, size, size);
            entry->value_size = size;
            shard->current_size += size;
            entry->access_count++;
            entry->last_access_ns = get_timestamp_ns();

            entry->expire_time_ns = (ttl_seconds > 0)
                ? get_timestamp_ns() + (uint64_t)ttl_seconds * 1000000000ULL
                : 0;

            /* 移到头部 */
            if (entry != shard->head)
            {
                if (entry->prev)
                    entry->prev->next = entry->next;
                if (entry->next)
                    entry->next->prev = entry->prev;
                if (entry == shard->tail)
                    shard->tail = entry->prev;

                entry->prev    = NULL;
                entry->next    = shard->head;
                if (shard->head)
                    shard->head->prev = entry;
                shard->head = entry;
            }

            agentrt_mutex_unlock(shard->lock);
            return 0;
        }
        entry = entry->hash_next;
    }

    /* 新建条目 */
    cache_entry_t *new_entry = (cache_entry_t *)AGENTRT_CALLOC(1, sizeof(cache_entry_t));
    if (!new_entry)
    {
        agentrt_mutex_unlock(shard->lock);
        return AGENTRT_EINVAL;
    }

    new_entry->key = AGENTRT_STRDUP(key);
    if (!new_entry->key)
    {
        AGENTRT_FREE(new_entry);
        agentrt_mutex_unlock(shard->lock);
        return AGENTRT_EINVAL;
    }
    new_entry->value = AGENTRT_MALLOC(size);
    if (!new_entry->value)
    {
        AGENTRT_FREE(new_entry->key);
        AGENTRT_FREE(new_entry);
        agentrt_mutex_unlock(shard->lock);
        return AGENTRT_EINVAL;
    }

    AGENTRT_MEMCPY_SAFE(new_entry->value, value, size, size);
    new_entry->value_size     = size;
    new_entry->create_time_ns = get_timestamp_ns();
    new_entry->last_access_ns = new_entry->create_time_ns;
    new_entry->access_count   = 1;
    new_entry->expire_time_ns = (ttl_seconds > 0)
        ? new_entry->create_time_ns + (uint64_t)ttl_seconds * 1000000000ULL
        : 0;

    /* 插入哈希表 */
    new_entry->hash_next      = shard->hash_table[index];
    shard->hash_table[index]  = new_entry;

    /* 插入双向链表头部 */
    new_entry->next = shard->head;
    new_entry->prev = NULL;
    if (shard->head)
        shard->head->prev = new_entry;
    shard->head = new_entry;
    if (!shard->tail)
        shard->tail = new_entry;

    shard->current_size += size;
    shard->entry_count++;

    agentrt_mutex_unlock(shard->lock);
    return 0;
}

int lru_cache_remove(lru_cache_t *cache, const char *key)
{
    if (!cache || !key)
        return AGENTRT_EINVAL;

    uint32_t           si    = shard_index(cache, key);
    lru_cache_shard_t *shard = &cache->shards[si];

    agentrt_mutex_lock(shard->lock);

    uint64_t hash  = hash_string(key);
    size_t   index = hash % shard->hash_table_size;

    cache_entry_t **pp = &shard->hash_table[index];
    while (*pp)
    {
        if (strcmp((*pp)->key, key) == 0)
        {
            cache_entry_t *entry = *pp;
            *pp                  = entry->hash_next;

            if (entry->prev)
                entry->prev->next = entry->next;
            else
                shard->head = entry->next;
            if (entry->next)
                entry->next->prev = entry->prev;
            else
                shard->tail = entry->prev;

            shard->current_size -= entry->value_size;
            shard->entry_count--;

            if (entry->key)
                AGENTRT_FREE(entry->key);
            if (entry->value)
                AGENTRT_FREE(entry->value);
            AGENTRT_FREE(entry);

            agentrt_mutex_unlock(shard->lock);
            return 0;
        }
        pp = &(*pp)->hash_next;
    }

    agentrt_mutex_unlock(shard->lock);
    return AGENTRT_EINVAL;
}

void lru_cache_clear(lru_cache_t *cache)
{
    if (!cache)
        return;

    for (uint32_t i = 0; i < cache->num_shards; i++)
    {
        lru_cache_shard_t *shard = &cache->shards[i];
        agentrt_mutex_lock(shard->lock);

        cache_entry_t *entry = shard->head;
        while (entry)
        {
            cache_entry_t *next = entry->next;
            if (entry->key)
                AGENTRT_FREE(entry->key);
            if (entry->value)
                AGENTRT_FREE(entry->value);
            AGENTRT_FREE(entry);
            entry = next;
        }

        AGENTRT_MEMSET(shard->hash_table, 0, shard->hash_table_size * sizeof(cache_entry_t *));
        shard->head         = NULL;
        shard->tail         = NULL;
        shard->current_size = 0;
        shard->entry_count  = 0;

        agentrt_mutex_unlock(shard->lock);
    }
}

/* === O14: 聚合统计：遍历所有分片汇总 === */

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