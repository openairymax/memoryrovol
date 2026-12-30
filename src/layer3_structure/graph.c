/**
 * @file graph.c
 * @brief L3 知识图谱实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer3_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <string.h>

#define INITIAL_CAPACITY 1024
#define GROWTH_FACTOR 2

/* === A10 FIX: 哈希表加速实体查找 === */
#define HASH_TABLE_LOAD_FACTOR 0.75
#define HASH_TABLE_INIT_SIZE 2048

#include "graph_internal.h"

/**
 * @brief 简单字符串哈希 (djb2)
 */
static size_t entity_hash(const char *str)
{
    size_t hash = 5381;
    int    c;
    while ((c = (unsigned char)*str++))
        hash = ((hash << 5) + hash) + (size_t)c;
    return hash;
}

/**
 * @brief 哈希表查找/插入
 */
static int hash_table_find(hash_entry_t *table, size_t table_size, const char *key)
{
    size_t h   = entity_hash(key) % table_size;
    size_t start = h;
    do {
        if (!table[h].occupied)
            return AIRY_ENOENT;
        if (table[h].key && strcmp(table[h].key, key) == 0)
            return (int)table[h].value;
        h = (h + 1) % table_size;
    } while (h != start);
    return AIRY_ENOENT;
}

static int hash_table_insert(hash_entry_t *table, size_t table_size, const char *key, size_t value)
{
    size_t h   = entity_hash(key) % table_size;
    size_t start = h;
    do {
        if (!table[h].occupied)
        {
            table[h].key      = AIRY_STRDUP(key);
            table[h].value    = value;
            table[h].occupied = 1;
            return 0;
        }
        /* 已存在则更新 */
        if (table[h].key && strcmp(table[h].key, key) == 0)
        {
            table[h].value = value;
            return 0;
        }
        h = (h + 1) % table_size;
    } while (h != start);
    return AIRY_ENOTSUP; /* 表满 */
}

static void __attribute__((unused)) hash_table_remove(hash_entry_t *table, size_t table_size, const char *key)
{
    size_t h   = entity_hash(key) % table_size;
    size_t start = h;
    do {
        if (!table[h].occupied)
            return;
        if (table[h].key && strcmp(table[h].key, key) == 0)
        {
            AIRY_FREE(table[h].key);
            table[h].key      = NULL;
            table[h].occupied = 0;
            return;
        }
        h = (h + 1) % table_size;
    } while (h != start);
}

/**
 * @brief 创建知识图谱
 */
airy_err_t airy_mr_kg_create(airy_mr_kg_t **out)
{
    if (!out)
    {
        AIRY_LOG_ERROR("airy_mr_kg_create: NULL output parameter");
        return AIRY_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    airy_mr_kg_t *kg = (airy_mr_kg_t *) AIRY_CALLOC(1, sizeof(airy_mr_kg_t));
    if (!kg)
    {
        AIRY_LOG_ERROR("airy_mr_kg_create: failed to allocate knowledge graph");
        return AIRY_ENOMEM;
    }

    kg->entities = (entity_node_t **) AIRY_CALLOC(INITIAL_CAPACITY, sizeof(entity_node_t *));
    if (!kg->entities)
    {
        AIRY_LOG_ERROR("airy_mr_kg_create: failed to allocate entities array");
        AIRY_FREE(kg);
        return AIRY_ENOMEM;
    }

    /* === A10 FIX: 初始化哈希表 === */
    kg->hash_table_size = HASH_TABLE_INIT_SIZE;
    kg->hash_table      = (hash_entry_t *) AIRY_CALLOC(kg->hash_table_size, sizeof(hash_entry_t));
    if (!kg->hash_table)
    {
        AIRY_LOG_ERROR("airy_mr_kg_create: failed to allocate hash table (size=%zu)", kg->hash_table_size);
        AIRY_FREE(kg->entities);
        AIRY_FREE(kg);
        return AIRY_ENOMEM;
    }
    kg->hash_entries    = 0;

    kg->capacity     = INITIAL_CAPACITY;
    kg->entity_count = 0;
    kg->mutex        = airy_mr_mutex_create();
    if (!kg->mutex)
    {
        AIRY_LOG_ERROR("airy_mr_kg_create: failed to create mutex");
        AIRY_FREE(kg->hash_table);
        AIRY_FREE(kg->entities);
        AIRY_FREE(kg);
        return AIRY_ENOMEM;
    }

    *out = kg;
    return AIRY_SUCCESS;
}

/**
 * @brief 销毁知识图谱
 */
void airy_mr_kg_destroy(airy_mr_kg_t *kg)
{
    if (!kg)
        return;

    airy_mr_mutex_lock(kg->mutex);

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        entity_node_t *node = kg->entities[i];
        if (node)
        {
            airy_mr_relation_t *rel = node->relations;
            while (rel)
            {
                airy_mr_relation_t *next = rel->next;
                if (rel->from_id)
                    AIRY_FREE(rel->from_id);
                if (rel->to_id)
                    AIRY_FREE(rel->to_id);
                AIRY_FREE(rel);
                rel = next;
            }
            if (node->id)
                AIRY_FREE(node->id);
            AIRY_FREE(node);
        }
    }
    AIRY_FREE(kg->entities);

    /* === A10 FIX: 释放哈希表 === */
    if (kg->hash_table)
    {
        for (size_t i = 0; i < kg->hash_table_size; i++)
        {
            if (kg->hash_table[i].key)
                AIRY_FREE(kg->hash_table[i].key);
        }
        AIRY_FREE(kg->hash_table);
    }

    airy_mr_mutex_unlock(kg->mutex);
    airy_mr_mutex_free(kg->mutex);
    if (kg->store_path)
        AIRY_FREE(kg->store_path);
    AIRY_FREE(kg);
}

/**
 * @brief 查找实体节点（O(1) 哈希表 + O(n) 回退）
 */
entity_node_t *kg_find_entity(airy_mr_kg_t *kg, const char *entity_id)
{
    /* === A10 FIX: 哈希表 O(1) 查找 === */
    if (kg->hash_table && kg->hash_table_size > 0)
    {
        int idx = hash_table_find(kg->hash_table, kg->hash_table_size, entity_id);
        if (idx >= 0 && (size_t)idx < kg->entity_count)
            return kg->entities[idx];
    }
    /* 回退到线性扫描 */
    for (size_t i = 0; i < kg->entity_count; i++)
    {
        if (kg->entities[i] && strcmp(kg->entities[i]->id, entity_id) == 0)
        {
            return kg->entities[i];
        }
    }
    return NULL;
}

/**
 * @brief 查找实体索引（O(1) 哈希表 + O(n) 回退）
 * @param kg 知识图谱
 * @param entity_id 实体ID
 * @return 实体索引，如果未找到返回 SIZE_MAX
 */
size_t kg_find_index(airy_mr_kg_t *kg, const char *entity_id)
{
    /* === A10 FIX: 哈希表 O(1) 查找 === */
    if (kg->hash_table && kg->hash_table_size > 0)
    {
        int idx = hash_table_find(kg->hash_table, kg->hash_table_size, entity_id);
        if (idx >= 0 && (size_t)idx < kg->entity_count)
            return (size_t)idx;
    }
    /* 回退到线性扫描 */
    for (size_t i = 0; i < kg->entity_count; i++)
    {
        if (kg->entities[i] && strcmp(kg->entities[i]->id, entity_id) == 0)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/**
 * @brief 添加实体
 */
airy_err_t airy_mr_kg_add_entity(airy_mr_kg_t *kg, const char *entity_id)
{
    if (!kg || !entity_id)
    {
        AIRY_LOG_ERROR("airy_mr_kg_add_entity: NULL parameter (kg=%p, entity_id=%p)",
                          (void*)kg, (void*)entity_id);
        return AIRY_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    airy_mr_mutex_lock(kg->mutex);

    if (kg_find_entity(kg, entity_id))
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_SUCCESS;
    }

    if (kg->entity_count >= kg->capacity)
    {
        size_t          new_cap = kg->capacity * GROWTH_FACTOR;
        entity_node_t **new_entities =
            (entity_node_t **) AIRY_REALLOC(kg->entities, new_cap * sizeof(entity_node_t *));
        if (!new_entities)
        {
            AIRY_LOG_ERROR("airy_mr_kg_add_entity: failed to expand entities array (entity_id=%s, new_cap=%zu)",
                              entity_id, new_cap);
            airy_mr_mutex_unlock(kg->mutex);
            return AIRY_ENOMEM;
        }
        kg->entities = new_entities;
        kg->capacity = new_cap;
    }

    entity_node_t *node = (entity_node_t *) AIRY_CALLOC(1, sizeof(entity_node_t));
    if (!node)
    {
        AIRY_LOG_ERROR("airy_mr_kg_add_entity: failed to allocate entity node (entity_id=%s)", entity_id);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }

    node->id             = AIRY_STRDUP(entity_id);
    node->relations      = NULL;
    node->relation_count = 0;
    node->next           = NULL;

    kg->entities[kg->entity_count++] = node;

    /* === A10 FIX: 插入哈希表 === */
    if (kg->hash_table)
    {
        if (kg->hash_entries + 1 > (size_t)((double)kg->hash_table_size * HASH_TABLE_LOAD_FACTOR))
        {
            /* 哈希表扩容：2倍增长 */
            size_t          new_size = kg->hash_table_size * 2;
            hash_entry_t   *new_table = (hash_entry_t *) AIRY_CALLOC(new_size, sizeof(hash_entry_t));
            if (new_table)
            {
                /* 重新插入所有条目 */
                for (size_t i = 0; i < kg->hash_table_size; i++)
                {
                    if (kg->hash_table[i].occupied && kg->hash_table[i].key)
                    {
                        hash_table_insert(new_table, new_size, kg->hash_table[i].key, kg->hash_table[i].value);
                        AIRY_FREE(kg->hash_table[i].key);
                    }
                }
                AIRY_FREE(kg->hash_table);
                kg->hash_table      = new_table;
                kg->hash_table_size = new_size;
            }
        }
        hash_table_insert(kg->hash_table, kg->hash_table_size, entity_id, kg->entity_count - 1);
        kg->hash_entries++;
    }

    airy_mr_mutex_unlock(kg->mutex);
    kg_store_entity(kg, entity_id);
    return AIRY_SUCCESS;
}
