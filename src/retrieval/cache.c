/**
 * @file cache.c
 * @brief 检索缓存（增强型LRU实现，支持TTL和统计）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/retrieval.h"
#include "agentrt.h"

#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

#define DEFAULT_CACHE_TTL_SEC 3600 /* 默认TTL：1小时 */
#define CACHE_HT_LOAD_FACTOR 0.5f  /* 哈希表负载因子 */

/* === O10: 哈希表条目（开放寻址），O(1) 缓存查找 === */
#define CACHE_HT_EMPTY ((size_t)-1)

/* 前向声明 */
static size_t cache_next_pow2(size_t n);

typedef struct cache_node
{
    char              *key;          /**< 查询键 */
    char             **result_ids;   /**< 缓存结果ID数组 */
    size_t             result_count; /**< 结果数量 */
    uint64_t           timestamp;    /**< 最近使用时间戳 */
    uint64_t           created_at;   /**< 创建时间戳 */
    uint32_t           access_count; /**< 访问次数 */
    uint32_t           ttl_seconds;  /**< TTL */
    struct cache_node *next;
    struct cache_node *prev;
} cache_node_t;

/**
 * @brief 缓存性能统计
 */
typedef struct cache_stats
{
    uint64_t hits;               /**< 命中次数 */
    uint64_t misses;             /**< 未命中次数 */
    uint64_t evictions;          /**< 淘汰次数 */
    uint64_t expirations;        /**< 过期次数 */
    uint64_t total_accesses;     /**< 总访问次数 */
    double   hit_rate;           /**< 命中率 (0.0-1.0) */
    double   avg_access_time_ns; /**< 平均访问时间（纳秒） */
    uint64_t last_stats_reset;   /**< 上次重置统计的时间 */
} cache_stats_t;

struct agentrt_retrieval_cache
{
    cache_node_t    *head;          /**< LRU 链表头（最近使用） */
    cache_node_t    *tail;          /**< LRU 链表尾（最久未用） */
    size_t           max_size;      /**< 最大条目数 */
    size_t           current_size;  /**< 当前条目数 */
    /* === O10: 哈希表 O(1) 查找 === */
    size_t          *ht_indices;    /**< 开放寻址哈希表 (存 node index, CACHE_HT_EMPTY=空) */
    cache_node_t   **ht_nodes;      /**< 哈希表节点指针 (NULL=空) */
    size_t           ht_size;       /**< 哈希表大小 (2的幂) */
    size_t           ht_mask;       /**< ht_size - 1 */
    uint32_t         default_ttl;   /**< 默认TTL（秒） */
    int              enable_stats;  /**< 是否启用统计 */
    int              enable_lfu;    /**< 是否启用LFU辅助 */
    cache_stats_t    stats;         /**< 性能统计 */
    agentrt_mutex_t *lock;
};

agentrt_error_t agentrt_retrieval_cache_create(size_t max_size, agentrt_retrieval_cache_t **out_cache)
{

    if (!out_cache)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_create: invalid parameters, out_cache=%p", (void *)out_cache);
        return AGENTRT_EINVAL;
    }

    agentrt_retrieval_cache_t *cache =
        (agentrt_retrieval_cache_t *) AGENTRT_CALLOC(1, sizeof(agentrt_retrieval_cache_t));
    if (!cache)
    {
        AGENTRT_LOG_ERROR("Failed to allocate cache");
        return AGENTRT_ENOMEM;
    }

    cache->max_size     = max_size;
    cache->default_ttl  = DEFAULT_CACHE_TTL_SEC;
    cache->enable_stats = 1; /* 默认启用统计 */
    cache->enable_lfu   = 0;

    /* === O10: 初始化哈希表，负载因子 0.5 === */
    cache->ht_size = cache_next_pow2((size_t)(max_size / CACHE_HT_LOAD_FACTOR) + 1);
    cache->ht_mask = cache->ht_size - 1;
    cache->ht_nodes = (cache_node_t **) AGENTRT_CALLOC(cache->ht_size, sizeof(cache_node_t *));
    if (!cache->ht_nodes)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_create: failed to allocate hash table, ht_size=%zu", cache->ht_size);
        AGENTRT_FREE(cache);
        return AGENTRT_ENOMEM;
    }

    /* 初始化统计信息 */
    AGENTRT_MEMSET(&cache->stats, 0, sizeof(cache_stats_t));
    cache->stats.last_stats_reset = agentrt_time_monotonic_ns();

    cache->lock = agentrt_mutex_create();
    if (!cache->lock)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_create: failed to create mutex");
        AGENTRT_FREE(cache);
        return AGENTRT_ENOMEM;
    }

    *out_cache = cache;
    return AGENTRT_SUCCESS;
}

void agentrt_retrieval_cache_destroy(agentrt_retrieval_cache_t *cache)
{
    if (!cache)
        return;

    agentrt_mutex_lock(cache->lock);
    cache_node_t *node = cache->head;
    while (node)
    {
        cache_node_t *next = node->next;
        AGENTRT_FREE(node->key);
        if (node->result_ids)
        {
            for (size_t i = 0; i < node->result_count; i++)
                AGENTRT_FREE(node->result_ids[i]);
            AGENTRT_FREE(node->result_ids);
        }
        AGENTRT_FREE(node);
        node = next;
    }
    /* O10: 释放哈希表 */
    AGENTRT_FREE(cache->ht_nodes);
    agentrt_mutex_unlock(cache->lock);
    agentrt_mutex_free(cache->lock);
    AGENTRT_FREE(cache);
}

/* djb2 hash */
static unsigned long hash_key(const char *str)
{
    unsigned long hash = 5381;
    int           c;
    while ((c = *str++))
        hash = ((hash << 5) + hash) + c;
    return hash;
}

/* === O10: hash table helpers === */

static size_t cache_next_pow2(size_t n) { size_t p = 1; while (p < n) p <<= 1; return p; }

static cache_node_t *cache_ht_find(agentrt_retrieval_cache_t *c, const char *key)
{
    if (!c->ht_nodes || !c->ht_size) return NULL;
    unsigned long h = hash_key(key); size_t p = h & c->ht_mask, s = p;
    while (c->ht_nodes[p]) {
        if (strcmp(c->ht_nodes[p]->key, key) == 0) return c->ht_nodes[p];
        p = (p + 1) & c->ht_mask; if (p == s) break;
    }
    return NULL;
}

static void cache_ht_insert(agentrt_retrieval_cache_t *c, cache_node_t *n)
{
    if (!c->ht_nodes || !c->ht_size || !n || !n->key) return;
    unsigned long h = hash_key(n->key); size_t p = h & c->ht_mask;
    while (c->ht_nodes[p]) p = (p + 1) & c->ht_mask;
    c->ht_nodes[p] = n;
}

static void cache_ht_remove(agentrt_retrieval_cache_t *c, cache_node_t *n)
{
    if (!c->ht_nodes || !c->ht_size || !n || !n->key) return;
    unsigned long h = hash_key(n->key); size_t p = h & c->ht_mask, s = p;
    while (c->ht_nodes[p]) {
        if (c->ht_nodes[p] == n) {
            c->ht_nodes[p] = NULL;
            size_t nx = (p + 1) & c->ht_mask;
            while (c->ht_nodes[nx]) {
                cache_node_t *rn = c->ht_nodes[nx]; c->ht_nodes[nx] = NULL;
                cache_ht_insert(c, rn); nx = (nx + 1) & c->ht_mask;
                if (nx == s) break;
            }
            return;
        }
        p = (p + 1) & c->ht_mask; if (p == s) break;
    }
}

/* 将节点移动到链表头部 */
static void move_to_head(cache_node_t *node, agentrt_retrieval_cache_t *cache)
{
    if (node == cache->head)
        return;

    // 从链表中移除
    if (node->prev)
        node->prev->next = node->next;
    if (node->next)
        node->next->prev = node->prev;
    if (cache->tail == node)
        cache->tail = node->prev;

    // 插入头部
    node->next = cache->head;
    node->prev = NULL;
    if (cache->head)
        cache->head->prev = node;
    cache->head = node;
    if (!cache->tail)
        cache->tail = node;
}

agentrt_error_t agentrt_retrieval_cache_get(agentrt_retrieval_cache_t *cache,
                                            const char                *query,
                                            char                    ***out_result_ids,
                                            size_t                    *out_count)
{

    if (!cache || !query || !out_result_ids || !out_count)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_get: invalid parameters, cache=%p query=%p out_result_ids=%p out_count=%p",
                          (const void *)cache, (const void *)query,
                          (void *)out_result_ids, (void *)out_count);
        return AGENTRT_EINVAL;
    }

    char key_buf[32];
    snprintf(key_buf, sizeof(key_buf), "%lx", hash_key(query));

    uint64_t start_time = 0;
    if (cache->enable_stats)
    {
        start_time = agentrt_time_monotonic_ns();
    }

    agentrt_mutex_lock(cache->lock);

    /* === O10: O(1) 哈希表查找替代 O(n) 链表扫描 === */
    cache_node_t *node = cache_ht_find(cache, key_buf);

    /* 检查 TTL 过期 */
    uint64_t now = agentrt_time_monotonic_ns();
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
            AGENTRT_FREE(node->key);
            if (node->result_ids)
            {
                for (size_t i = 0; i < node->result_count; i++)
                    AGENTRT_FREE(node->result_ids[i]);
                AGENTRT_FREE(node->result_ids);
            }
            AGENTRT_FREE(node);
            cache->current_size--;
            if (cache->enable_stats) cache->stats.expirations++;
            node = NULL; /* 视为未命中 */
        }
    }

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
            uint64_t elapsed = agentrt_time_monotonic_ns() - start_time;
            double alpha = 0.1;
            cache->stats.avg_access_time_ns =
                alpha * (double) elapsed + (1.0 - alpha) * cache->stats.avg_access_time_ns;
            cache->stats.hit_rate = (double) cache->stats.hits / (double) cache->stats.total_accesses;
        }

        /* 复制结果 */
        char **ids = NULL;
        SAFE_MALLOC_ARRAY(ids, node->result_count, sizeof(char *));
        if (!ids) {
            AGENTRT_LOG_ERROR("agentrt_retrieval_cache_get: failed to allocate ids, result_count=%zu",
                              node->result_count);
            agentrt_mutex_unlock(cache->lock);
            return AGENTRT_ENOMEM;
        }
        for (size_t i = 0; i < node->result_count; i++)
        {
            ids[i] = AGENTRT_STRDUP(node->result_ids[i]);
            if (!ids[i])
            {
                for (size_t j = 0; j < i; j++) AGENTRT_FREE(ids[j]);
                AGENTRT_FREE(ids);
                agentrt_mutex_unlock(cache->lock);
                return AGENTRT_ENOMEM;
            }
        }
        *out_result_ids = ids;
        *out_count      = node->result_count;
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_SUCCESS;
    }

    /* 未命中 */
    if (cache->enable_stats)
    {
        cache->stats.misses++;
        cache->stats.total_accesses++;
        cache->stats.hit_rate = (double) cache->stats.hits / (double) cache->stats.total_accesses;
        uint64_t elapsed = agentrt_time_monotonic_ns() - start_time;
        double alpha = 0.1;
        cache->stats.avg_access_time_ns = alpha * (double) elapsed + (1.0 - alpha) * cache->stats.avg_access_time_ns;
    }

    agentrt_mutex_unlock(cache->lock);
    return AGENTRT_ENOENT;
}

agentrt_error_t agentrt_retrieval_cache_put(agentrt_retrieval_cache_t *cache,
                                            const char                *query,
                                            const char               **result_ids,
                                            size_t                     result_count)
{

    if (!cache || !query || !result_ids || result_count == 0)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_put: invalid parameters, cache=%p query=%p result_ids=%p result_count=%zu",
                          (const void *)cache, (const void *)query,
                          (const void *)result_ids, result_count);
        return AGENTRT_EINVAL;
    }

    char key_buf[32];
    snprintf(key_buf, sizeof(key_buf), "%lx", hash_key(query));

    agentrt_mutex_lock(cache->lock);

    /* === O10: O(1) 哈希表查找替代 O(n) 链表扫描 === */
    cache_node_t *node = cache_ht_find(cache, key_buf);

    // 如果已存在，更新并移动到头部
    if (node)
    {
        // 释放旧结�?
        for (size_t i = 0; i < node->result_count; i++)
            AGENTRT_FREE(node->result_ids[i]);
        AGENTRT_FREE(node->result_ids);
        // 复制新结?
        node->result_ids = NULL;
        SAFE_MALLOC_ARRAY(node->result_ids, result_count, sizeof(char *));
        if (!node->result_ids) {
            AGENTRT_LOG_ERROR("agentrt_retrieval_cache_put: failed to allocate result_ids for existing node, result_count=%zu",
                              result_count);
            agentrt_mutex_unlock(cache->lock);
            return AGENTRT_ENOMEM;
        }
        for (size_t i = 0; i < result_count; i++)
        {
            node->result_ids[i] = AGENTRT_STRDUP(result_ids[i]);
            if (!node->result_ids[i])
            {
                for (size_t j = 0; j < i; j++)
                    AGENTRT_FREE(node->result_ids[j]);
                AGENTRT_FREE(node->result_ids);
                node->result_ids   = NULL;
                node->result_count = 0;
                agentrt_mutex_unlock(cache->lock);
                return AGENTRT_ENOMEM;
            }
        }
        node->result_count = result_count;
        node->timestamp    = agentrt_time_monotonic_ns();
        move_to_head(node, cache);
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_SUCCESS;
    }

    // 创建新节�?
    node = (cache_node_t *) AGENTRT_CALLOC(1, sizeof(cache_node_t));
    if (!node)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_put: failed to allocate cache node");
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_ENOMEM;
    }
    node->key = AGENTRT_STRDUP(key_buf);
    if (!node->key)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_put: failed to duplicate key");
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_ENOMEM;
    }
    node->result_ids = NULL;
    SAFE_MALLOC_ARRAY(node->result_ids, result_count, sizeof(char *));
    if (!node->result_ids) {
        AGENTRT_LOG_ERROR("agentrt_retrieval_cache_put: failed to allocate result_ids for new node, result_count=%zu",
                          result_count);
        AGENTRT_FREE(node->key);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_ENOMEM;
    }
    for (size_t i = 0; i < result_count; i++)
    {
        node->result_ids[i] = AGENTRT_STRDUP(result_ids[i]);
        if (!node->result_ids[i])
        {
            for (size_t j = 0; j < i; j++)
                AGENTRT_FREE(node->result_ids[j]);
            AGENTRT_FREE(node->result_ids);
            AGENTRT_FREE(node->key);
            AGENTRT_FREE(node);
            agentrt_mutex_unlock(cache->lock);
            return AGENTRT_ENOMEM;
        }
    }
    node->result_count = result_count;
    node->timestamp    = agentrt_time_monotonic_ns();
    node->created_at   = agentrt_time_monotonic_ns(); /* 设置创建时间 */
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
            AGENTRT_FREE(tail->key);
            for (size_t i = 0; i < tail->result_count; i++)
                AGENTRT_FREE(tail->result_ids[i]);
            AGENTRT_FREE(tail->result_ids);
            AGENTRT_FREE(tail);
            cache->current_size--;

            if (cache->enable_stats)
            {
                cache->stats.evictions++;
            }
        }
    }

    agentrt_mutex_unlock(cache->lock);
    return AGENTRT_SUCCESS;
}

/**
 * @brief 获取缓存性能统计信息
 * @param cache 缓存实例
 * @param[out] stats 输出的统计信息结构体
 * @return 错误码
 */
agentrt_error_t agentrt_retrieval_cache_get_stats(agentrt_retrieval_cache_t *cache, cache_stats_t **stats)
{

    if (!cache || !stats)
        return AGENTRT_EINVAL;

    if (!cache->enable_stats)
    {
        /* 统计未启用 */
        *stats = NULL;
        return AGENTRT_EPERM;
    }

    agentrt_mutex_lock(cache->lock);
    cache_stats_t *copy = (cache_stats_t *) AGENTRT_MALLOC(sizeof(cache_stats_t));
    if (!copy)
    {
        agentrt_mutex_unlock(cache->lock);
        return AGENTRT_ENOMEM;
    }
    AGENTRT_MEMCPY_SAFE(copy, &cache->stats, sizeof(cache_stats_t), sizeof(cache_stats_t));
    *stats = copy;
    agentrt_mutex_unlock(cache->lock);

    return AGENTRT_SUCCESS;
}

/**
 * @brief 重置缓存统计信息
 * @param cache 缓存实例
 * @return 错误码
 */
agentrt_error_t agentrt_retrieval_cache_reset_stats(agentrt_retrieval_cache_t *cache)
{
    if (!cache)
        return AGENTRT_EINVAL;

    agentrt_mutex_lock(cache->lock);
    AGENTRT_MEMSET(&cache->stats, 0, sizeof(cache_stats_t));
    cache->stats.last_stats_reset = agentrt_time_monotonic_ns();
    agentrt_mutex_unlock(cache->lock);

    return AGENTRT_SUCCESS;
}

/**
 * @brief 配置缓存默认TTL
 * @param cache 缓存实例
 * @param ttl_seconds TTL值（秒），0表示永不过期
 * @return 错误码
 */
agentrt_error_t agentrt_retrieval_cache_set_default_ttl(agentrt_retrieval_cache_t *cache, uint32_t ttl_seconds)
{

    if (!cache)
        return AGENTRT_EINVAL;

    agentrt_mutex_lock(cache->lock);
    cache->default_ttl = ttl_seconds;
    agentrt_mutex_unlock(cache->lock);

    return AGENTRT_SUCCESS;
}

/**
 * @brief 启用或禁用LFU辅助策略
 * @param cache 缓存实例
 * @param enable 是否启用（1=启用，0=禁用）
 * @return 错误码
 */
agentrt_error_t agentrt_retrieval_cache_enable_lfu(agentrt_retrieval_cache_t *cache, int enable)
{

    if (!cache)
        return AGENTRT_EINVAL;

    agentrt_mutex_lock(cache->lock);
    cache->enable_lfu = enable;
    agentrt_mutex_unlock(cache->lock);

    return AGENTRT_SUCCESS;
}

/**
 * @brief 清除所有过期的缓存条目
 * @param cache 缓存实例
 * @param[out] cleared_count 清除的条目数（可选）
 * @return 错误码
 */
agentrt_error_t agentrt_retrieval_cache_purge_expired(agentrt_retrieval_cache_t *cache, size_t *cleared_count)
{

    if (!cache)
        return AGENTRT_EINVAL;

    size_t   cleared = 0;
    uint64_t now     = agentrt_time_monotonic_ns();

    agentrt_mutex_lock(cache->lock);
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

                AGENTRT_FREE(node->key);
                if (node->result_ids)
                {
                    for (size_t i = 0; i < node->result_count; i++)
                    {
                        AGENTRT_FREE(node->result_ids[i]);
                    }
                    AGENTRT_FREE(node->result_ids);
                }
                AGENTRT_FREE(node);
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

    agentrt_mutex_unlock(cache->lock);

    if (cleared_count)
    {
        *cleared_count = cleared;
    }

    return AGENTRT_SUCCESS;
}
