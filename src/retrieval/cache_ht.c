/**
 * @file cache_ht.c
 * @brief 检索缓存哈希表与 LRU 链表原语
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.72：从 646 行的 cache.c 拆出。本单元只保留与「条目放在哪」有关的
 * 纯结构操作：djb2 哈希、容量取 2 的幂、开放寻址散列表的查/插/删（删除
 * 后回填同簇条目）、以及 LRU 链表头部搬运。不含加锁，加锁责任在调用方。
 */

#include "cache_internal.h"

/* djb2 hash */
unsigned long hash_key(const char *str)
{
    unsigned long hash = 5381;
    int           c;
    while ((c = *str++))
        hash = ((hash << 5) + hash) + c;
    return hash;
}

/* === O10: hash table helpers === */

size_t cache_next_pow2(size_t n) { size_t p = 1; while (p < n) p <<= 1; return p; }

cache_node_t *cache_ht_find(airy_mr_retrieval_cache_t *c, const char *key)
{
    if (!c->ht_nodes || !c->ht_size) return NULL;
    unsigned long h = hash_key(key); size_t p = h & c->ht_mask, s = p;
    while (c->ht_nodes[p]) {
        if (strcmp(c->ht_nodes[p]->key, key) == 0) return c->ht_nodes[p];
        p = (p + 1) & c->ht_mask; if (p == s) break;
    }
    return NULL;
}

void cache_ht_insert(airy_mr_retrieval_cache_t *c, cache_node_t *n)
{
    if (!c->ht_nodes || !c->ht_size || !n || !n->key) return;
    unsigned long h = hash_key(n->key); size_t p = h & c->ht_mask;
    while (c->ht_nodes[p]) p = (p + 1) & c->ht_mask;
    c->ht_nodes[p] = n;
}

void cache_ht_remove(airy_mr_retrieval_cache_t *c, cache_node_t *n)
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
void move_to_head(cache_node_t *node, airy_mr_retrieval_cache_t *cache)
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
