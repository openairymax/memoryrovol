/**
 * @file cache_internal.h
 * @brief 检索缓存内部类型与跨单元原型（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：原 646 行 cache.c 按职责拆为五单元。本头收拢缓存节点、性能统计、
 * 缓存实例三处结构定义，以及哈希表工具与 LRU 链表操作的跨单元原型。
 */

#ifndef AIRY_RETRIEVAL_CACHE_INTERNAL_H
#define AIRY_RETRIEVAL_CACHE_INTERNAL_H

#include "../include/retrieval.h"
#include "airy_rt.h"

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

struct airy_mr_retrieval_cache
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
    airy_mr_mutex_t *lock;
};

/* djb2 哈希 */
unsigned long hash_key(const char *str);

airy_err_t airy_mr_retrieval_cache_create(size_t max_size, airy_mr_retrieval_cache_t **out_cache);
void airy_mr_retrieval_cache_destroy(airy_mr_retrieval_cache_t *cache);
airy_err_t airy_mr_retrieval_cache_put(airy_mr_retrieval_cache_t *cache, const char *query, const char **result_ids, size_t result_count);
airy_err_t airy_mr_retrieval_cache_get(airy_mr_retrieval_cache_t *cache, const char *query, char ***out_result_ids, size_t *out_count);

/* === O10: hash table helpers === */

size_t cache_next_pow2(size_t n);

cache_node_t *cache_ht_find(airy_mr_retrieval_cache_t *c, const char *key);

void cache_ht_insert(airy_mr_retrieval_cache_t *c, cache_node_t *n);

void cache_ht_remove(airy_mr_retrieval_cache_t *c, cache_node_t *n);

/* 将节点移动到链表头部 */
void move_to_head(cache_node_t *node, airy_mr_retrieval_cache_t *cache);

#endif
