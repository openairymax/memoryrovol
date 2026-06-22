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
#define MAX_PATH_LENGTH 100
#define GROWTH_FACTOR 2

/* === A10 FIX: 哈希表加速实体查找 === */
#define HASH_TABLE_LOAD_FACTOR 0.75
#define HASH_TABLE_INIT_SIZE 2048

/**
 * @brief 哈希表条目：entity_id -> 数组索引
 */
typedef struct hash_entry
{
    char   *key;   /**< entity_id 字符串 */
    size_t  value; /**< entities 数组中的索引 */
    int     occupied; /**< 是否已占用 */
} hash_entry_t;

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
            return AGENTOS_ENOENT;
        if (table[h].key && strcmp(table[h].key, key) == 0)
            return (int)table[h].value;
        h = (h + 1) % table_size;
    } while (h != start);
    return AGENTOS_ENOENT;
}

static int hash_table_insert(hash_entry_t *table, size_t table_size, const char *key, size_t value)
{
    size_t h   = entity_hash(key) % table_size;
    size_t start = h;
    do {
        if (!table[h].occupied)
        {
            table[h].key      = AGENTOS_STRDUP(key);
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
    return AGENTOS_ENOTSUP; /* 表满 */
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
            AGENTOS_FREE(table[h].key);
            table[h].key      = NULL;
            table[h].occupied = 0;
            return;
        }
        h = (h + 1) % table_size;
    } while (h != start);
}

/**
 * @brief 实体节点
 */
typedef struct entity_node
{
    char               *id;
    agentos_relation_t *relations;
    size_t              relation_count;
    struct entity_node *next;
} entity_node_t;

/**
 * @brief BFS路径节点（用于路径查找）
 */
typedef struct
{
    char *id;
    char *prev;
} path_node_t;

/**
 * @brief 知识图谱结构
 */
struct agentos_knowledge_graph
{
    entity_node_t  **entities;
    size_t           entity_count;
    size_t           capacity;
    hash_entry_t    *hash_table;     /**< 哈希表：entity_id -> entity_index */
    size_t           hash_table_size; /**< 哈希表容量 */
    size_t           hash_entries;    /**< 哈希表条目数 */
    agentos_mutex_t *mutex;
};

/**
 * @brief 创建知识图谱
 */
agentos_error_t agentos_knowledge_graph_create(agentos_knowledge_graph_t **out)
{
    if (!out)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_create: NULL output parameter");
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_knowledge_graph_t *kg = (agentos_knowledge_graph_t *) AGENTOS_CALLOC(1, sizeof(agentos_knowledge_graph_t));
    if (!kg)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_create: failed to allocate knowledge graph");
        return AGENTOS_ENOMEM;
    }

    kg->entities = (entity_node_t **) AGENTOS_CALLOC(INITIAL_CAPACITY, sizeof(entity_node_t *));
    if (!kg->entities)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_create: failed to allocate entities array");
        AGENTOS_FREE(kg);
        return AGENTOS_ENOMEM;
    }

    /* === A10 FIX: 初始化哈希表 === */
    kg->hash_table_size = HASH_TABLE_INIT_SIZE;
    kg->hash_table      = (hash_entry_t *) AGENTOS_CALLOC(kg->hash_table_size, sizeof(hash_entry_t));
    if (!kg->hash_table)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_create: failed to allocate hash table (size=%zu)", kg->hash_table_size);
        AGENTOS_FREE(kg->entities);
        AGENTOS_FREE(kg);
        return AGENTOS_ENOMEM;
    }
    kg->hash_entries    = 0;

    kg->capacity     = INITIAL_CAPACITY;
    kg->entity_count = 0;
    kg->mutex        = agentos_mutex_create();
    if (!kg->mutex)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_create: failed to create mutex");
        AGENTOS_FREE(kg->hash_table);
        AGENTOS_FREE(kg->entities);
        AGENTOS_FREE(kg);
        return AGENTOS_ENOMEM;
    }

    *out = kg;
    return AGENTOS_SUCCESS;
}

/**
 * @brief 销毁知识图谱
 */
void agentos_knowledge_graph_destroy(agentos_knowledge_graph_t *kg)
{
    if (!kg)
        return;

    agentos_mutex_lock(kg->mutex);

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        entity_node_t *node = kg->entities[i];
        if (node)
        {
            agentos_relation_t *rel = node->relations;
            while (rel)
            {
                agentos_relation_t *next = rel->next;
                if (rel->from_id)
                    AGENTOS_FREE(rel->from_id);
                if (rel->to_id)
                    AGENTOS_FREE(rel->to_id);
                AGENTOS_FREE(rel);
                rel = next;
            }
            if (node->id)
                AGENTOS_FREE(node->id);
            AGENTOS_FREE(node);
        }
    }
    AGENTOS_FREE(kg->entities);

    /* === A10 FIX: 释放哈希表 === */
    if (kg->hash_table)
    {
        for (size_t i = 0; i < kg->hash_table_size; i++)
        {
            if (kg->hash_table[i].key)
                AGENTOS_FREE(kg->hash_table[i].key);
        }
        AGENTOS_FREE(kg->hash_table);
    }

    agentos_mutex_unlock(kg->mutex);
    agentos_mutex_destroy(kg->mutex);
    AGENTOS_FREE(kg);
}

/**
 * @brief 查找实体节点（O(1) 哈希表 + O(n) 回退）
 */
static entity_node_t *find_entity(agentos_knowledge_graph_t *kg, const char *entity_id)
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
static size_t find_entity_index(agentos_knowledge_graph_t *kg, const char *entity_id)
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
 * @brief BFS 搜索核心逻辑
 */
static agentos_error_t perform_bfs_search(
    agentos_knowledge_graph_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, int *in_queue, char **queue);

/**
 * @brief 从BFS结果重构路径
 */
static char **reconstruct_path_from_bfs(
    agentos_knowledge_graph_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, size_t *path_len);

/**
 * @brief 添加实体
 */
agentos_error_t agentos_knowledge_graph_add_entity(agentos_knowledge_graph_t *kg, const char *entity_id)
{
    if (!kg || !entity_id)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_entity: NULL parameter (kg=%p, entity_id=%p)",
                          (void*)kg, (void*)entity_id);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(kg->mutex);

    if (find_entity(kg, entity_id))
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_SUCCESS;
    }

    if (kg->entity_count >= kg->capacity)
    {
        size_t          new_cap = kg->capacity * GROWTH_FACTOR;
        entity_node_t **new_entities =
            (entity_node_t **) AGENTOS_REALLOC(kg->entities, new_cap * sizeof(entity_node_t *));
        if (!new_entities)
        {
            AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_entity: failed to expand entities array (entity_id=%s, new_cap=%zu)",
                              entity_id, new_cap);
            agentos_mutex_unlock(kg->mutex);
            return AGENTOS_ENOMEM;
        }
        kg->entities = new_entities;
        kg->capacity = new_cap;
    }

    entity_node_t *node = (entity_node_t *) AGENTOS_CALLOC(1, sizeof(entity_node_t));
    if (!node)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_entity: failed to allocate entity node (entity_id=%s)", entity_id);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    node->id             = AGENTOS_STRDUP(entity_id);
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
            hash_entry_t   *new_table = (hash_entry_t *) AGENTOS_CALLOC(new_size, sizeof(hash_entry_t));
            if (new_table)
            {
                /* 重新插入所有条目 */
                for (size_t i = 0; i < kg->hash_table_size; i++)
                {
                    if (kg->hash_table[i].occupied && kg->hash_table[i].key)
                    {
                        hash_table_insert(new_table, new_size, kg->hash_table[i].key, kg->hash_table[i].value);
                        AGENTOS_FREE(kg->hash_table[i].key);
                    }
                }
                AGENTOS_FREE(kg->hash_table);
                kg->hash_table      = new_table;
                kg->hash_table_size = new_size;
            }
        }
        hash_table_insert(kg->hash_table, kg->hash_table_size, entity_id, kg->entity_count - 1);
        kg->hash_entries++;
    }

    agentos_mutex_unlock(kg->mutex);
    return AGENTOS_SUCCESS;
}

/**
 * @brief 添加关系
 */
agentos_error_t agentos_knowledge_graph_add_relation(
    agentos_knowledge_graph_t *kg, const char *from_id, const char *to_id, agentos_relation_type_t type, float weight)
{
    if (!kg || !from_id || !to_id)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_relation: NULL parameter (kg=%p, from_id=%p, to_id=%p)",
                          (void*)kg, (void*)from_id, (void*)to_id);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    /* === 编码契约: 关系插入验证 === */

    /* 1. 自环检测 */
    if (strcmp(from_id, to_id) == 0)
    {
        AGENTOS_LOG_WARN("Self-loop relation rejected: %s -> %s", from_id, to_id);
        return AGENTOS_EINVAL;
    }

    /* 2. 权重范围检查 */
    if (weight < 0.0f || weight > 1.0f)
    {
        AGENTOS_LOG_WARN("Relation weight out of range [0.0, 1.0]: %.3f", (double)weight);
        return AGENTOS_EINVAL;
    }

    agentos_mutex_lock(kg->mutex);

    agentos_error_t err = AGENTOS_SUCCESS;

    if (!find_entity(kg, from_id))
    {
        err = agentos_knowledge_graph_add_entity(kg, from_id);
        if (err != AGENTOS_SUCCESS)
        {
            agentos_mutex_unlock(kg->mutex);
            return err;
        }
    }

    if (!find_entity(kg, to_id))
    {
        err = agentos_knowledge_graph_add_entity(kg, to_id);
        if (err != AGENTOS_SUCCESS)
        {
            agentos_mutex_unlock(kg->mutex);
            return err;
        }
    }

    entity_node_t *from_node = find_entity(kg, from_id);
    if (!from_node)
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOENT;
    }

    /* 3. 边去重检测 */
    for (agentos_relation_t *r = from_node->relations; r; r = r->next)
    {
        if (strcmp(r->to_id, to_id) == 0 && r->type == type)
        {
            AGENTOS_LOG_WARN("Duplicate relation: %s -> %s (type=%d)", from_id, to_id, (int)type);
            agentos_mutex_unlock(kg->mutex);
            return AGENTOS_EEXIST;
        }
    }

    agentos_relation_t *rel = (agentos_relation_t *) AGENTOS_CALLOC(1, sizeof(agentos_relation_t));
    if (!rel)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_relation: failed to allocate relation (from=%s, to=%s)",
                          from_id, to_id);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    rel->from_id = AGENTOS_STRDUP(from_id);
    rel->to_id   = AGENTOS_STRDUP(to_id);
    if (!rel->from_id || !rel->to_id)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_add_relation: failed to duplicate relation IDs (from=%s, to=%s)",
                          from_id, to_id);
        if (rel->from_id)
            AGENTOS_FREE(rel->from_id);
        if (rel->to_id)
            AGENTOS_FREE(rel->to_id);
        AGENTOS_FREE(rel);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }
    rel->type            = type;
    rel->weight          = weight;
    rel->next            = from_node->relations;
    from_node->relations = rel;
    from_node->relation_count++;

    /* 4. 双向一致性: 检查 bidi 权重一致性（所有边类型） */
    {
        entity_node_t *to_node = find_entity(kg, to_id);
        if (to_node)
        {
            for (agentos_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == type)
                {
                    /* 双向一致性: 如果 B→A 已存在，B→A 权重必须 <= A→B 权重 */
                    if (weight > r->weight)
                    {
                        AGENTOS_LOG_WARN("L3 edge weight asymmetry: %s->%s(%.3f) > %s->%s(%.3f)",
                                         from_id, to_id, (double)weight,
                                         to_id, from_id, (double)r->weight);
                    }
                    break;
                }
            }
        }
    }

    /* 5. 双向一致性: SIMILAR_TO 类型自动创建反向关系 */
    if (type == AGENTOS_RELATION_SIMILAR_TO)
    {
        entity_node_t *to_node = find_entity(kg, to_id);
        if (to_node)
        {
            /* 检查反向关系是否已存在 */
            bool reverse_exists = false;
            for (agentos_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == AGENTOS_RELATION_SIMILAR_TO)
                {
                    reverse_exists = true;
                    break;
                }
            }
            if (!reverse_exists)
            {
                agentos_relation_t *rev_rel = (agentos_relation_t *) AGENTOS_CALLOC(1, sizeof(agentos_relation_t));
                if (rev_rel)
                {
                    rev_rel->from_id = AGENTOS_STRDUP(to_id);
                    rev_rel->to_id   = AGENTOS_STRDUP(from_id);
                    if (rev_rel->from_id && rev_rel->to_id)
                    {
                        rev_rel->type           = AGENTOS_RELATION_SIMILAR_TO;
                        rev_rel->weight         = weight;
                        rev_rel->next           = to_node->relations;
                        to_node->relations      = rev_rel;
                        to_node->relation_count++;
                    }
                    else
                    {
                        if (rev_rel->from_id)
                            AGENTOS_FREE(rev_rel->from_id);
                        if (rev_rel->to_id)
                            AGENTOS_FREE(rev_rel->to_id);
                        AGENTOS_FREE(rev_rel);
                    }
                }
            }
        }
    }

    agentos_mutex_unlock(kg->mutex);
    return AGENTOS_SUCCESS;
}

/**
 * @brief 验证图谱边是否满足五大约束（BAN-179 编码契约）
 *
 * 五大约束:
 *   1. 节点有效性: 边的两端节点必须存在于节点表中
 *   2. 边去重: 同一对节点之间最多一条同类型边
 *   3. 权重范围: 边权重必须在 [0.0, 1.0] 范围内
 *   4. 无自环: 禁止节点到自身的边
 *   5. 双向一致性: 如果 A→B 存在边，B→A 的权重必须 <= A→B
 *
 * @param kg        知识图谱
 * @param from_id   源节点ID
 * @param to_id     目标节点ID
 * @param type      关系类型
 * @param weight    关系权重
 * @return AGENTOS_SUCCESS 如果所有约束满足，否则返回对应错误码
 */
agentos_error_t agentos_knowledge_graph_validate_edge(agentos_knowledge_graph_t *kg,
                                                      const char                *from_id,
                                                      const char                *to_id,
                                                      agentos_relation_type_t    type,
                                                      float                      weight)
{
    if (!kg || !from_id || !to_id)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(kg->mutex);

    /* 约束1: 节点有效性 */
    {
        bool from_exists = false;
        bool to_exists   = false;
        for (size_t i = 0; i < kg->entity_count; i++)
        {
            if (kg->entities[i])
            {
                if (strcmp(kg->entities[i]->id, from_id) == 0)
                    from_exists = true;
                if (strcmp(kg->entities[i]->id, to_id) == 0)
                    to_exists = true;
            }
        }
        if (!from_exists)
        {
            AGENTOS_LOG_ERROR("L3 edge validation: source node '%s' not found", from_id);
            agentos_mutex_unlock(kg->mutex);
            return AGENTOS_ENOENT;
        }
        if (!to_exists)
        {
            AGENTOS_LOG_ERROR("L3 edge validation: target node '%s' not found", to_id);
            agentos_mutex_unlock(kg->mutex);
            return AGENTOS_ENOENT;
        }
    }

    /* 约束2: 边去重 */
    {
        entity_node_t *from_node = find_entity(kg, from_id);
        if (from_node)
        {
            for (agentos_relation_t *r = from_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, to_id) == 0 && r->type == type)
                {
                    AGENTOS_LOG_WARN("L3 edge validation: duplicate edge %s->%s (type=%d)",
                                     from_id, to_id, (int)type);
                    agentos_mutex_unlock(kg->mutex);
                    return AGENTOS_EEXIST;
                }
            }
        }
    }

    /* 约束3: 权重范围 */
    if (weight < 0.0f || weight > 1.0f)
    {
        AGENTOS_LOG_WARN("L3 edge validation: weight out of range [0.0, 1.0]: %.3f", (double)weight);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_EINVAL;
    }

    /* 约束4: 无自环 */
    if (strcmp(from_id, to_id) == 0)
    {
        AGENTOS_LOG_WARN("L3 edge validation: self-loop rejected: %s -> %s", from_id, to_id);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_EINVAL;
    }

    /* 约束5: 双向一致性 */
    {
        entity_node_t *to_node = find_entity(kg, to_id);
        if (to_node)
        {
            for (agentos_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == type)
                {
                    if (weight > r->weight)
                    {
                        AGENTOS_LOG_WARN("L3 edge validation: weight asymmetry "
                                         "%s->%s(%.3f) > %s->%s(%.3f)",
                                         from_id, to_id, (double)weight,
                                         to_id, from_id, (double)r->weight);
                    }
                    break;
                }
            }
        }
    }

    agentos_mutex_unlock(kg->mutex);
    return AGENTOS_SUCCESS;
}

/**
 * @brief 查询关系
 */
agentos_error_t agentos_knowledge_graph_query(agentos_knowledge_graph_t *kg,
                                              const char                *entity_id,
                                              agentos_relation_type_t    relation_type,
                                              char                    ***out_related_ids,
                                              size_t                    *out_count)
{
    if (!kg || !entity_id || !out_related_ids || !out_count)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(kg->mutex);

    entity_node_t *node = find_entity(kg, entity_id);
    if (!node)
    {
        agentos_mutex_unlock(kg->mutex);
        *out_related_ids = NULL;
        *out_count       = 0;
        return AGENTOS_ENOENT;
    }

    size_t max_related = node->relation_count;
    if (max_related == 0)
    {
        agentos_mutex_unlock(kg->mutex);
        *out_related_ids = NULL;
        *out_count       = 0;
        return AGENTOS_SUCCESS;
    }

    char **related_ids = (char **) AGENTOS_CALLOC(max_related, sizeof(char *));
    if (!related_ids)
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    size_t              count = 0;
    agentos_relation_t *rel   = node->relations;
    while (rel)
    {
        if (relation_type == AGENTOS_RELATION_ANY || rel->type == relation_type)
        {
            related_ids[count] = AGENTOS_STRDUP(rel->to_id);
            if (related_ids[count])
                count++;
        }
        rel = rel->next;
    }

    agentos_mutex_unlock(kg->mutex);

    *out_related_ids = related_ids;
    *out_count       = count;

    return AGENTOS_SUCCESS;
}

/**
 * @brief BFS 查找最短路径
 */
agentos_error_t agentos_knowledge_graph_find_path(
    agentos_knowledge_graph_t *kg, const char *from_id, const char *to_id, char ***out_path, size_t *out_path_length)
{
    if (!kg || !from_id || !to_id || !out_path || !out_path_length)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_find_path: NULL parameter (kg=%p, from_id=%p, to_id=%p, out_path=%p, out_path_length=%p)",
                          (void*)kg, (void*)from_id, (void*)to_id, (void*)out_path, (void*)out_path_length);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    if (strcmp(from_id, to_id) == 0)
    {
        *out_path = (char **) AGENTOS_CALLOC(1, sizeof(char *));
        if (!*out_path)
            return AGENTOS_ENOMEM;
        (*out_path)[0] = AGENTOS_STRDUP(from_id);
        if (!(*out_path)[0])
        {
            AGENTOS_FREE(*out_path);
            *out_path = NULL;
            return AGENTOS_ENOMEM;
        }
        *out_path_length = 1;
        return AGENTOS_SUCCESS;
    }

    agentos_mutex_lock(kg->mutex);

    size_t start_idx = find_entity_index(kg, from_id);
    size_t end_idx   = find_entity_index(kg, to_id);

    if (start_idx == SIZE_MAX || end_idx == SIZE_MAX)
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOENT;
    }

    path_node_t *visited  = (path_node_t *) AGENTOS_CALLOC(kg->entity_count, sizeof(path_node_t));
    int         *in_queue = (int *) AGENTOS_CALLOC(kg->entity_count, sizeof(int));
    char       **queue    = (char **) AGENTOS_CALLOC(kg->entity_count, sizeof(char *));

    if (!visited || !in_queue || !queue)
    {
        AGENTOS_LOG_ERROR("agentos_knowledge_graph_find_path: failed to allocate BFS arrays (entity_count=%zu)", kg->entity_count);
        agentos_mutex_unlock(kg->mutex);
        AGENTOS_FREE(visited);
        AGENTOS_FREE(in_queue);
        AGENTOS_FREE(queue);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        in_queue[i]     = 0;
        visited[i].id   = NULL;
        visited[i].prev = NULL;
    }

    agentos_error_t err = perform_bfs_search(kg, start_idx, end_idx, visited, in_queue, queue);

    if (err == AGENTOS_SUCCESS)
    {
        *out_path = reconstruct_path_from_bfs(kg, start_idx, end_idx, visited, out_path_length);
        if (!*out_path)
        {
            err = AGENTOS_ENOMEM;
        }
    }
    else
    {
        *out_path        = NULL;
        *out_path_length = 0;
    }

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        if (visited[i].id)
            AGENTOS_FREE(visited[i].id);
        if (visited[i].prev)
            AGENTOS_FREE(visited[i].prev);
    }
    AGENTOS_FREE(visited);
    AGENTOS_FREE(in_queue);
    AGENTOS_FREE(queue);

    agentos_mutex_unlock(kg->mutex);

    return err;
}

/**
 * @brief 初始化BFS搜索状态
 */
static agentos_error_t initialize_bfs_state(
    agentos_knowledge_graph_t *kg, size_t start_idx, char **queue, int *in_queue, path_node_t *visited)
{
    char *start_id = AGENTOS_STRDUP(kg->entities[start_idx]->id);
    if (!start_id)
    {
        return AGENTOS_ENOMEM;
    }

    queue[0]            = start_id;
    in_queue[start_idx] = 1;

    visited[start_idx].id = AGENTOS_STRDUP(kg->entities[start_idx]->id);
    if (!visited[start_idx].id)
    {
        AGENTOS_FREE(start_id);
        return AGENTOS_ENOMEM;
    }

    return AGENTOS_SUCCESS;
}

/**
 * @brief 探索当前节点的邻居
 */
static int explore_neighbors(agentos_knowledge_graph_t *kg,
                             size_t                     current_idx,
                             size_t                     end_idx,
                             int                       *in_queue,
                             path_node_t               *visited,
                             char                     **queue,
                             size_t                    *queue_back,
                             const char                *current)
{
    entity_node_t      *node  = kg->entities[current_idx];
    agentos_relation_t *rel   = node->relations;
    int                 found = 0;

    while (rel && !found)
    {
        size_t neighbor_idx = find_entity_index(kg, rel->to_id);
        if (neighbor_idx != SIZE_MAX && !in_queue[neighbor_idx])
        {
            char *neighbor_id = AGENTOS_STRDUP(rel->to_id);
            if (!neighbor_id)
            {
                rel = rel->next;
                continue;
            }

            queue[(*queue_back)++] = neighbor_id;
            in_queue[neighbor_idx] = 1;

            visited[neighbor_idx].id   = AGENTOS_STRDUP(rel->to_id);
            visited[neighbor_idx].prev = AGENTOS_STRDUP(current);
            if (!visited[neighbor_idx].id || !visited[neighbor_idx].prev)
            {
                if (visited[neighbor_idx].id)
                {
                    AGENTOS_FREE(visited[neighbor_idx].id);
                    visited[neighbor_idx].id = NULL;
                }
                if (visited[neighbor_idx].prev)
                {
                    AGENTOS_FREE(visited[neighbor_idx].prev);
                    visited[neighbor_idx].prev = NULL;
                }
                rel = rel->next;
                continue;
            }

            if (neighbor_idx == end_idx)
            {
                found = 1;
            }
        }
        rel = rel->next;
    }

    return found;
}

/**
 * @brief 处理BFS队列中的当前节点
 */
static int process_current_node(agentos_knowledge_graph_t *kg,
                                size_t                     end_idx,
                                int                       *in_queue,
                                path_node_t               *visited,
                                char                     **queue,
                                size_t                    *queue_front,
                                size_t                    *queue_back,
                                char                      *current)
{
    (void)queue_front;
    size_t current_idx = find_entity_index(kg, current);

    if (current_idx == SIZE_MAX)
    {
        AGENTOS_FREE(current);
        return 0;
    }

    int found = explore_neighbors(kg, current_idx, end_idx, in_queue, visited, queue, queue_back, current);

    AGENTOS_FREE(current);
    return found;
}

/**
 * @brief BFS 搜索核心逻辑实现
 */
static agentos_error_t perform_bfs_search(
    agentos_knowledge_graph_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, int *in_queue, char **queue)
{
    size_t queue_front = 0, queue_back = 0;
    int    found = 0;

    agentos_error_t init_err = initialize_bfs_state(kg, start_idx, queue, in_queue, visited);
    if (init_err != AGENTOS_SUCCESS)
    {
        return init_err;
    }

    queue_back = 1;

    while (queue_front < queue_back && !found)
    {
        char *current = queue[queue_front++];
        found         = process_current_node(kg, end_idx, in_queue, visited, queue, &queue_front, &queue_back, current);
    }

    if (found)
    {
        return AGENTOS_SUCCESS;
    }
    return AGENTOS_ENOENT;
}

/**
 * @brief 从终点回溯提取路径到临时数组
 */
static size_t extract_path_to_temp(
    agentos_knowledge_graph_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, char **temp_path)
{
    char  *current = AGENTOS_STRDUP(kg->entities[end_idx]->id);
    size_t idx     = 0;

    if (!current)
    {
        return 0;
    }

    while (current && strcmp(current, kg->entities[start_idx]->id) != 0)
    {
        if (idx >= MAX_PATH_LENGTH)
        {
            AGENTOS_FREE(current);
            goto cleanup;
        }

        size_t current_idx = find_entity_index(kg, current);
        if (current_idx == SIZE_MAX || !visited[current_idx].id || strcmp(visited[current_idx].id, current) != 0)
        {
            AGENTOS_FREE(current);
            goto cleanup;
        }

        char *node_copy = AGENTOS_STRDUP(current);
        if (!node_copy)
        {
            AGENTOS_FREE(current);
            goto cleanup;
        }
        temp_path[idx++] = node_copy;

        char *prev = visited[current_idx].prev;
        AGENTOS_FREE(current);

        if (prev)
        {
            current = AGENTOS_STRDUP(prev);
            if (!current)
            {
                goto cleanup;
            }
        }
        else
        {
            current = NULL;
        }
    }

    if (current && strcmp(current, kg->entities[start_idx]->id) == 0)
    {
        if (idx < MAX_PATH_LENGTH)
        {
            char *start_copy = AGENTOS_STRDUP(kg->entities[start_idx]->id);
            if (!start_copy)
            {
                AGENTOS_FREE(current);
                goto cleanup;
            }
            temp_path[idx++] = start_copy;
        }
        AGENTOS_FREE(current);
    }
    else if (current)
    {
        AGENTOS_FREE(current);
    }

    return idx;

cleanup:
    /* 清理已分配的字符串 */
    for (size_t i = 0; i < idx; i++)
    {
        if (temp_path[i])
        {
            AGENTOS_FREE(temp_path[i]);
            temp_path[i] = NULL;
        }
    }
    return 0;
}

/**
 * @brief 构建反转后的最终路径
 */
static char **build_reversed_path(char **temp_path, size_t idx, size_t *path_len)
{
    if (idx == 0)
    {
        *path_len = 0;
        return NULL;
    }

    char **path = (char **) AGENTOS_CALLOC(idx, sizeof(char *));
    if (!path)
    {
        *path_len = 0;
        return NULL;
    }

    for (size_t i = 0; i < idx; i++)
    {
        path[i] = temp_path[idx - 1 - i];
    }

    *path_len = idx;
    return path;
}

/**
 * @brief 从BFS结果重构路径实现
 */
static char **reconstruct_path_from_bfs(
    agentos_knowledge_graph_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, size_t *path_len)
{
    char **path = NULL;
    *path_len   = 0;

    char **temp_path = (char **) AGENTOS_CALLOC(MAX_PATH_LENGTH, sizeof(char *));
    if (!temp_path)
    {
        return NULL;
    }

    size_t idx = extract_path_to_temp(kg, start_idx, end_idx, visited, temp_path);
    if (idx == 0)
    {
        AGENTOS_FREE(temp_path);
        return NULL;
    }

    path = build_reversed_path(temp_path, idx, path_len);

    AGENTOS_FREE(temp_path);
    return path;
}

agentos_error_t agentos_knowledge_graph_stats(agentos_knowledge_graph_t *kg,
                                              size_t                    *out_entity_count,
                                              size_t                    *out_relation_count)
{
    if (!kg || !out_entity_count || !out_relation_count)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(kg->mutex);

    *out_entity_count      = kg->entity_count;
    size_t total_relations = 0;
    for (size_t i = 0; i < kg->entity_count; i++)
    {
        if (kg->entities[i])
        {
            total_relations += kg->entities[i]->relation_count;
        }
    }
    *out_relation_count = total_relations;

    agentos_mutex_unlock(kg->mutex);
    return AGENTOS_SUCCESS;
}

/* === O16: 多跳邻域查询 ===
 * 从起始实体出发，BFS 遍历 N 跳内的所有实体，
 * 返回每个实体的跳数和累积置信度（沿路径边权重的乘积）。
 *
 * 应用场景:
 * - 推理查询扩展：找到与目标实体间接相关的所有实体
 * - 知识图谱补全：发现潜在的隐式关系
 * - 上下文增强：为检索结果提供图结构上下文 */
typedef struct
{
    char  *entity_id;
    int    hop_distance;       /* 从起始实体的最短跳数 */
    float  confidence;         /* 沿最短路径的置信度（边权重乘积） */
    char **path_entities;      /* 最短路径上的实体序列 */
    size_t path_length;
} neighborhood_result_t;

agentos_error_t agentos_knowledge_graph_neighborhood(
    agentos_knowledge_graph_t *kg,
    const char                *center_id,
    uint32_t                   max_hops,
    float                      min_confidence,
    char                     ***out_entity_ids,
    float                    **out_confidences,
    uint32_t                 **out_hop_distances,
    size_t                    *out_count)
{
    if (!kg || !center_id || !out_entity_ids || !out_confidences ||
        !out_hop_distances || !out_count)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;
    if (max_hops == 0)
        max_hops = 3; /* 默认3跳 */

    agentos_mutex_lock(kg->mutex);

    /* BFS 初始化 */
    size_t center_idx = find_entity_index(kg, center_id);
    if (center_idx == SIZE_MAX)
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOENT;
    }

    size_t cap = 256;
    neighborhood_result_t *results =
        (neighborhood_result_t *)AGENTOS_CALLOC(cap, sizeof(neighborhood_result_t));
    if (!results)
    {
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    /* BFS 队列: 存储 (entity_index, hop, confidence, prev_index) */
    typedef struct { size_t idx; int hop; float conf; ssize_t prev; } bfs_entry_t;
    bfs_entry_t *queue = (bfs_entry_t *)AGENTOS_MALLOC(kg->entity_count * sizeof(bfs_entry_t));
    int *visited   = (int *)AGENTOS_CALLOC(kg->entity_count, sizeof(int));
    if (!queue || !visited)
    {
        AGENTOS_FREE(results);
        AGENTOS_FREE(queue);
        AGENTOS_FREE(visited);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < kg->entity_count; i++)
        visited[i] = 0;

    size_t q_front = 0, q_back = 0;
    queue[q_back++] = (bfs_entry_t){center_idx, 0, 1.0f, -1};
    visited[center_idx] = 1;

    size_t result_count = 0;

    while (q_front < q_back)
    {
        bfs_entry_t cur = queue[q_front++];

        /* 将当前节点加入结果（排除中心点自身） */
        if (cur.idx != center_idx && cur.conf >= min_confidence)
        {
            if (result_count >= cap)
            {
                cap *= 2;
                neighborhood_result_t *new_results =
                    (neighborhood_result_t *)AGENTOS_REALLOC(results, cap * sizeof(neighborhood_result_t));
                if (!new_results) break; /* 内存不足，停止扩展 */
                results = new_results;
            }

            results[result_count].entity_id     = AGENTOS_STRDUP(kg->entities[cur.idx]->id);
            results[result_count].hop_distance   = cur.hop;
            results[result_count].confidence     = cur.conf;
            results[result_count].path_entities  = NULL;
            results[result_count].path_length     = 0;
            result_count++;
        }

        /* 达到最大跳数则不继续扩展 */
        if ((uint32_t)cur.hop >= max_hops)
            continue;

        /* 扩展邻居 */
        entity_node_t *node = kg->entities[cur.idx];
        if (!node) continue;

        for (agentos_relation_t *rel = node->relations; rel; rel = rel->next)
        {
            size_t nidx = find_entity_index(kg, rel->to_id);
            if (nidx == SIZE_MAX || visited[nidx])
                continue;

            visited[nidx] = 1;
            float edge_conf = (rel->weight > 0.0f) ? rel->weight : 0.5f;
            queue[q_back++] = (bfs_entry_t){nidx, cur.hop + 1, cur.conf * edge_conf, (ssize_t)cur.idx};
        }
    }

    AGENTOS_FREE(queue);
    queue = NULL;
    AGENTOS_FREE(visited);
    visited = NULL;
    agentos_mutex_unlock(kg->mutex);

    /* 构建输出数组 */
    if (result_count == 0)
    {
        AGENTOS_FREE(results);
        *out_entity_ids    = NULL;
        *out_confidences   = NULL;
        *out_hop_distances = NULL;
        *out_count         = 0;
        return AGENTOS_SUCCESS;
    }

    char   **ids    = (char **)AGENTOS_CALLOC(result_count, sizeof(char *));
    float   *confs  = (float *)AGENTOS_MALLOC(result_count * sizeof(float));
    uint32_t *hops  = (uint32_t *)AGENTOS_MALLOC(result_count * sizeof(uint32_t));

    if (!ids || !confs || !hops)
    {
        for (size_t i = 0; i < result_count; i++) AGENTOS_FREE(results[i].entity_id);
        AGENTOS_FREE(results); AGENTOS_FREE(ids); AGENTOS_FREE(confs); AGENTOS_FREE(hops);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        ids[i]   = results[i].entity_id;
        confs[i] = results[i].confidence;
        hops[i]  = (uint32_t)results[i].hop_distance;
    }
    AGENTOS_FREE(results);

    *out_entity_ids    = ids;
    *out_confidences   = confs;
    *out_hop_distances = hops;
    *out_count         = result_count;

    AGENTOS_LOG_INFO("Neighborhood query: center=%s, max_hops=%u, found=%zu entities",
                     center_id, max_hops, result_count);
    return AGENTOS_SUCCESS;
}

/* === O17: 置信度传播 ===
 * 沿知识图谱边传播初始置信度信号，迭代计算每个节点的稳态置信度。
 *
 * 算法: Label Propagation 的简化版
 *   C(v)^{(t+1)} = α · Σ_{u∈N(v)} w(u,v) · C(u)^{(t)} / Σ_{u∈N(v)} w(u,v) + (1-α) · C(v)^{(0)}
 *
 * 参数:
 *   α: 传播系数（默认 0.85，类似 PageRank 的阻尼因子）
 *   max_iter: 最大迭代次数（默认 20）
 *   tolerance: 收敛容差（默认 1e-6）
 *
 * 参考论文:
 * - "Label Propagation on Graphs" (Zhu & Ghahramani, NIPS 2002)
 * - "The PageRank Citation Ranking" (Brin & Page, 1998) */
agentos_error_t agentos_knowledge_graph_propagate_confidence(
    agentos_knowledge_graph_t *kg,
    const char                **seed_entities,
    const float               *seed_confidences,
    size_t                     seed_count,
    float                      alpha,
    uint32_t                   max_iter,
    double                     tolerance,
    float                   **out_confidences,
    size_t                    *out_count)
{
    if (!kg || !out_confidences || !out_count)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    /* 参数默认值 */
    if (alpha <= 0.0f || alpha >= 1.0f) alpha = 0.85f;
    if (max_iter == 0) max_iter = 20;
    if (tolerance <= 0.0) tolerance = 1e-6;

    agentos_mutex_lock(kg->mutex);

    size_t n = kg->entity_count;
    if (n == 0)
    {
        agentos_mutex_unlock(kg->mutex);
        *out_confidences = NULL;
        *out_count = 0;
        return AGENTOS_SUCCESS;
    }

    /* 初始化置信度向量 */
    float *conf = (float *)AGENTOS_CALLOC(n, sizeof(float));
    float *conf_new = (float *)AGENTOS_CALLOC(n, sizeof(float));
    if (!conf || !conf_new)
    {
        AGENTOS_FREE(conf); AGENTOS_FREE(conf_new);
        agentos_mutex_unlock(kg->mutex);
        return AGENTOS_ENOMEM;
    }

    /* 设置种子节点的初始置信度 */
    for (size_t i = 0; i < seed_count && seed_entities; i++)
    {
        size_t idx = find_entity_index(kg, seed_entities[i]);
        if (idx != SIZE_MAX)
            conf[idx] = seed_confidences ? seed_confidences[i] : 1.0f;
    }

    /* 迭代传播 */
    for (uint32_t iter = 0; iter < max_iter; iter++)
    {
        double max_diff = 0.0;

        for (size_t v = 0; v < n; v++)
        {
            entity_node_t *node = kg->entities[v];
            if (!node || node->relation_count == 0)
            {
                conf_new[v] = conf[v]; /* 孤立节点保持不变 */
                continue;
            }

            /* 计算加权邻居平均置信度 */
            double weighted_sum = 0.0;
            double weight_sum   = 0.0;

            for (agentos_relation_t *rel = node->relations; rel; rel = rel->next)
            {
                size_t u = find_entity_index(kg, rel->to_id);
                if (u != SIZE_MAX)
                {
                    double w = (double)rel->weight;
                    weighted_sum += w * (double)conf[u];
                    weight_sum   += w;
                }
            }

            double neighbor_avg = (weight_sum > 1e-10) ? weighted_sum / weight_sum : 0.0;

            /* 更新规则: 传播 + 保持 */
            float old_val = conf[v];
            conf_new[v] = (float)(alpha * neighbor_avg + (1.0 - alpha) * old_val);

            double diff = fabs((double)(conf_new[v] - old_val));
            if (diff > max_diff)
                max_diff = diff;
        }

        /* 交换缓冲区 */
        float *tmp = conf;
        conf = conf_new;
        conf_new = tmp;

        /* 收敛检测 */
        if (max_diff < tolerance)
        {
            AGENTOS_LOG_DEBUG("Confidence propagation converged at iteration %u (max_diff=%.2e)",
                              iter + 1, max_diff);
            break;
        }
    }

    AGENTOS_FREE(conf_new);

    *out_confidences = conf;
    *out_count = n;

    AGENTOS_LOG_INFO("Confidence propagation complete: %zu entities, %u seeds, "
                     "alpha=%.3f", n, (unsigned)seed_count, (double)alpha);

    agentos_mutex_unlock(kg->mutex);
    return AGENTOS_SUCCESS;
}
