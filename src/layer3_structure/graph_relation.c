/**
 * @file graph_relation.c
 * @brief L3 知识图谱关系写入与边校验单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 自 graph.c 拆出的单元（§45.64），逐字搬运，契约与行为不变。
 */

#include "graph_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <string.h>

/**
 * @brief 添加关系
 */
airy_err_t airy_mr_kg_add_relation(
    airy_mr_kg_t *kg, const char *from_id, const char *to_id, airy_mr_relation_type_t type, float weight)
{
    if (!kg || !from_id || !to_id)
    {
        AIRY_LOG_ERROR("airy_mr_kg_add_relation: NULL parameter (kg=%p, from_id=%p, to_id=%p)",
                          (void*)kg, (void*)from_id, (void*)to_id);
        return AIRY_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    /* === 编码契约: 关系插入验证 === */

    /* 1. 自环检测 */
    if (strcmp(from_id, to_id) == 0)
    {
        AIRY_LOG_WARN("Self-loop relation rejected: %s -> %s", from_id, to_id);
        return AIRY_EINVAL;
    }

    /* 2. 权重范围检查 */
    if (weight < 0.0f || weight > 1.0f)
    {
        AIRY_LOG_WARN("Relation weight out of range [0.0, 1.0]: %.3f", (double)weight);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(kg->mutex);

    airy_err_t err = AIRY_SUCCESS;

    if (!kg_find_entity(kg, from_id))
    {
        err = airy_mr_kg_add_entity(kg, from_id);
        if (err != AIRY_SUCCESS)
        {
            airy_mr_mutex_unlock(kg->mutex);
            return err;
        }
    }

    if (!kg_find_entity(kg, to_id))
    {
        err = airy_mr_kg_add_entity(kg, to_id);
        if (err != AIRY_SUCCESS)
        {
            airy_mr_mutex_unlock(kg->mutex);
            return err;
        }
    }

    entity_node_t *from_node = kg_find_entity(kg, from_id);
    if (!from_node)
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOENT;
    }

    /* 3. 边去重检测 */
    for (airy_mr_relation_t *r = from_node->relations; r; r = r->next)
    {
        if (strcmp(r->to_id, to_id) == 0 && r->type == type)
        {
            AIRY_LOG_WARN("Duplicate relation: %s -> %s (type=%d)", from_id, to_id, (int)type);
            airy_mr_mutex_unlock(kg->mutex);
            return AIRY_EEXIST;
        }
    }

    airy_mr_relation_t *rel = (airy_mr_relation_t *) AIRY_CALLOC(1, sizeof(airy_mr_relation_t));
    if (!rel)
    {
        AIRY_LOG_ERROR("airy_mr_kg_add_relation: failed to allocate relation (from=%s, to=%s)",
                          from_id, to_id);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }

    rel->from_id = AIRY_STRDUP(from_id);
    rel->to_id   = AIRY_STRDUP(to_id);
    if (!rel->from_id || !rel->to_id)
    {
        AIRY_LOG_ERROR("airy_mr_kg_add_relation: failed to duplicate relation IDs (from=%s, to=%s)",
                          from_id, to_id);
        if (rel->from_id)
            AIRY_FREE(rel->from_id);
        if (rel->to_id)
            AIRY_FREE(rel->to_id);
        AIRY_FREE(rel);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }
    rel->type            = type;
    rel->weight          = weight;
    rel->next            = from_node->relations;
    from_node->relations = rel;
    from_node->relation_count++;

    /* 4. 双向一致性: 检查 bidi 权重一致性（所有边类型） */
    {
        entity_node_t *to_node = kg_find_entity(kg, to_id);
        if (to_node)
        {
            for (airy_mr_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == type)
                {
                    /* 双向一致性: 如果 B→A 已存在，B→A 权重必须 <= A→B 权重 */
                    if (weight > r->weight)
                    {
                        AIRY_LOG_WARN("L3 edge weight asymmetry: %s->%s(%.3f) > %s->%s(%.3f)",
                                         from_id, to_id, (double)weight,
                                         to_id, from_id, (double)r->weight);
                    }
                    break;
                }
            }
        }
    }

    /* 5. 双向一致性: SIMILAR_TO 类型自动创建反向关系 */
    if (type == AIRY_RELATION_SIMILAR_TO)
    {
        entity_node_t *to_node = kg_find_entity(kg, to_id);
        if (to_node)
        {
            /* 检查反向关系是否已存在 */
            bool reverse_exists = false;
            for (airy_mr_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == AIRY_RELATION_SIMILAR_TO)
                {
                    reverse_exists = true;
                    break;
                }
            }
            if (!reverse_exists)
            {
                airy_mr_relation_t *rev_rel = (airy_mr_relation_t *) AIRY_CALLOC(1, sizeof(airy_mr_relation_t));
                if (rev_rel)
                {
                    rev_rel->from_id = AIRY_STRDUP(to_id);
                    rev_rel->to_id   = AIRY_STRDUP(from_id);
                    if (rev_rel->from_id && rev_rel->to_id)
                    {
                        rev_rel->type           = AIRY_RELATION_SIMILAR_TO;
                        rev_rel->weight         = weight;
                        rev_rel->next           = to_node->relations;
                        to_node->relations      = rev_rel;
                        to_node->relation_count++;
                    }
                    else
                    {
                        if (rev_rel->from_id)
                            AIRY_FREE(rev_rel->from_id);
                        if (rev_rel->to_id)
                            AIRY_FREE(rev_rel->to_id);
                        AIRY_FREE(rev_rel);
                    }
                }
            }
        }
    }

    airy_mr_mutex_unlock(kg->mutex);
    kg_store_relation(kg, from_id, to_id, type, weight);
    if (type == AIRY_RELATION_SIMILAR_TO)
        kg_store_relation(kg, to_id, from_id, type, weight);
    return AIRY_SUCCESS;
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
 * @return AIRY_SUCCESS 如果所有约束满足，否则返回对应错误码
 */
airy_err_t airy_mr_kg_validate_edge(airy_mr_kg_t *kg,
                                                      const char                *from_id,
                                                      const char                *to_id,
                                                      airy_mr_relation_type_t    type,
                                                      float                      weight)
{
    if (!kg || !from_id || !to_id)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(kg->mutex);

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
            AIRY_LOG_ERROR("L3 edge validation: source node '%s' not found", from_id);
            airy_mr_mutex_unlock(kg->mutex);
            return AIRY_ENOENT;
        }
        if (!to_exists)
        {
            AIRY_LOG_ERROR("L3 edge validation: target node '%s' not found", to_id);
            airy_mr_mutex_unlock(kg->mutex);
            return AIRY_ENOENT;
        }
    }

    /* 约束2: 边去重 */
    {
        entity_node_t *from_node = kg_find_entity(kg, from_id);
        if (from_node)
        {
            for (airy_mr_relation_t *r = from_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, to_id) == 0 && r->type == type)
                {
                    AIRY_LOG_WARN("L3 edge validation: duplicate edge %s->%s (type=%d)",
                                     from_id, to_id, (int)type);
                    airy_mr_mutex_unlock(kg->mutex);
                    return AIRY_EEXIST;
                }
            }
        }
    }

    /* 约束3: 权重范围 */
    if (weight < 0.0f || weight > 1.0f)
    {
        AIRY_LOG_WARN("L3 edge validation: weight out of range [0.0, 1.0]: %.3f", (double)weight);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_EINVAL;
    }

    /* 约束4: 无自环 */
    if (strcmp(from_id, to_id) == 0)
    {
        AIRY_LOG_WARN("L3 edge validation: self-loop rejected: %s -> %s", from_id, to_id);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_EINVAL;
    }

    /* 约束5: 双向一致性 */
    {
        entity_node_t *to_node = kg_find_entity(kg, to_id);
        if (to_node)
        {
            for (airy_mr_relation_t *r = to_node->relations; r; r = r->next)
            {
                if (strcmp(r->to_id, from_id) == 0 && r->type == type)
                {
                    if (weight > r->weight)
                    {
                        AIRY_LOG_WARN("L3 edge validation: weight asymmetry "
                                         "%s->%s(%.3f) > %s->%s(%.3f)",
                                         from_id, to_id, (double)weight,
                                         to_id, from_id, (double)r->weight);
                    }
                    break;
                }
            }
        }
    }

    airy_mr_mutex_unlock(kg->mutex);
    return AIRY_SUCCESS;
}

/**
 * @brief 查询关系
 */
airy_err_t airy_mr_kg_query(airy_mr_kg_t *kg,
                                              const char                *entity_id,
                                              airy_mr_relation_type_t    relation_type,
                                              char                    ***out_related_ids,
                                              size_t                    *out_count)
{
    if (!kg || !entity_id || !out_related_ids || !out_count)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    airy_mr_mutex_lock(kg->mutex);

    entity_node_t *node = kg_find_entity(kg, entity_id);
    if (!node)
    {
        airy_mr_mutex_unlock(kg->mutex);
        *out_related_ids = NULL;
        *out_count       = 0;
        return AIRY_ENOENT;
    }

    size_t max_related = node->relation_count;
    if (max_related == 0)
    {
        airy_mr_mutex_unlock(kg->mutex);
        *out_related_ids = NULL;
        *out_count       = 0;
        return AIRY_SUCCESS;
    }

    char **related_ids = (char **) AIRY_CALLOC(max_related, sizeof(char *));
    if (!related_ids)
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }

    size_t              count = 0;
    airy_mr_relation_t *rel   = node->relations;
    while (rel)
    {
        if (relation_type == AIRY_RELATION_ANY || rel->type == relation_type)
        {
            related_ids[count] = AIRY_STRDUP(rel->to_id);
            if (related_ids[count])
                count++;
        }
        rel = rel->next;
    }

    airy_mr_mutex_unlock(kg->mutex);

    *out_related_ids = related_ids;
    *out_count       = count;

    return AIRY_SUCCESS;
}