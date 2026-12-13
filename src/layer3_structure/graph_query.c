/**
 * @file graph_query.c
 * @brief L3 知识图谱统计、邻域与置信度传播单元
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

airy_err_t airy_mr_kg_stats(airy_mr_kg_t *kg,
                                              size_t                    *out_entity_count,
                                              size_t                    *out_relation_count)
{
    if (!kg || !out_entity_count || !out_relation_count)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    airy_mr_mutex_lock(kg->mutex);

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

    airy_mr_mutex_unlock(kg->mutex);
    return AIRY_SUCCESS;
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

airy_err_t airy_mr_kg_neighborhood(
    airy_mr_kg_t *kg,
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
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;
    if (max_hops == 0)
        max_hops = 3; /* 默认3跳 */

    airy_mr_mutex_lock(kg->mutex);

    /* BFS 初始化 */
    size_t center_idx = kg_find_index(kg, center_id);
    if (center_idx == SIZE_MAX)
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOENT;
    }

    size_t cap = 256;
    neighborhood_result_t *results =
        (neighborhood_result_t *)AIRY_CALLOC(cap, sizeof(neighborhood_result_t));
    if (!results)
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }

    /* BFS 队列: 存储 (entity_index, hop, confidence, prev_index) */
    typedef struct { size_t idx; int hop; float conf; ssize_t prev; } bfs_entry_t;
    bfs_entry_t *queue = (bfs_entry_t *)AIRY_MALLOC(kg->entity_count * sizeof(bfs_entry_t));
    int *visited   = (int *)AIRY_CALLOC(kg->entity_count, sizeof(int));
    if (!queue || !visited)
    {
        AIRY_FREE(results);
        AIRY_FREE(queue);
        AIRY_FREE(visited);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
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
                    (neighborhood_result_t *)AIRY_REALLOC(results, cap * sizeof(neighborhood_result_t));
                if (!new_results) break; /* 内存不足，停止扩展 */
                results = new_results;
            }

            results[result_count].entity_id     = AIRY_STRDUP(kg->entities[cur.idx]->id);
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

        for (airy_mr_relation_t *rel = node->relations; rel; rel = rel->next)
        {
            size_t nidx = kg_find_index(kg, rel->to_id);
            if (nidx == SIZE_MAX || visited[nidx])
                continue;

            visited[nidx] = 1;
            float edge_conf = (rel->weight > 0.0f) ? rel->weight : 0.5f;
            queue[q_back++] = (bfs_entry_t){nidx, cur.hop + 1, cur.conf * edge_conf, (ssize_t)cur.idx};
        }
    }

    AIRY_FREE(queue);
    queue = NULL;
    AIRY_FREE(visited);
    visited = NULL;
    airy_mr_mutex_unlock(kg->mutex);

    /* 构建输出数组 */
    if (result_count == 0)
    {
        AIRY_FREE(results);
        *out_entity_ids    = NULL;
        *out_confidences   = NULL;
        *out_hop_distances = NULL;
        *out_count         = 0;
        return AIRY_SUCCESS;
    }

    char   **ids    = (char **)AIRY_CALLOC(result_count, sizeof(char *));
    float   *confs  = (float *)AIRY_MALLOC(result_count * sizeof(float));
    uint32_t *hops  = (uint32_t *)AIRY_MALLOC(result_count * sizeof(uint32_t));

    if (!ids || !confs || !hops)
    {
        for (size_t i = 0; i < result_count; i++) AIRY_FREE(results[i].entity_id);
        AIRY_FREE(results); AIRY_FREE(ids); AIRY_FREE(confs); AIRY_FREE(hops);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        ids[i]   = results[i].entity_id;
        confs[i] = results[i].confidence;
        hops[i]  = (uint32_t)results[i].hop_distance;
    }
    AIRY_FREE(results);

    *out_entity_ids    = ids;
    *out_confidences   = confs;
    *out_hop_distances = hops;
    *out_count         = result_count;

    AIRY_LOG_INFO("Neighborhood query: center=%s, max_hops=%u, found=%zu entities",
                     center_id, max_hops, result_count);
    return AIRY_SUCCESS;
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
airy_err_t airy_mr_kg_propagate_confidence(
    airy_mr_kg_t *kg,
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
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    /* 参数默认值 */
    if (alpha <= 0.0f || alpha >= 1.0f) alpha = 0.85f;
    if (max_iter == 0) max_iter = 20;
    if (tolerance <= 0.0) tolerance = 1e-6;

    airy_mr_mutex_lock(kg->mutex);

    size_t n = kg->entity_count;
    if (n == 0)
    {
        airy_mr_mutex_unlock(kg->mutex);
        *out_confidences = NULL;
        *out_count = 0;
        return AIRY_SUCCESS;
    }

    /* 初始化置信度向量 */
    float *conf = (float *)AIRY_CALLOC(n, sizeof(float));
    float *conf_new = (float *)AIRY_CALLOC(n, sizeof(float));
    if (!conf || !conf_new)
    {
        AIRY_FREE(conf); AIRY_FREE(conf_new);
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOMEM;
    }

    /* 设置种子节点的初始置信度 */
    for (size_t i = 0; i < seed_count && seed_entities; i++)
    {
        size_t idx = kg_find_index(kg, seed_entities[i]);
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

            for (airy_mr_relation_t *rel = node->relations; rel; rel = rel->next)
            {
                size_t u = kg_find_index(kg, rel->to_id);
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
            AIRY_LOG_DEBUG("Confidence propagation converged at iteration %u (max_diff=%.2e)",
                              iter + 1, max_diff);
            break;
        }
    }

    AIRY_FREE(conf_new);

    *out_confidences = conf;
    *out_count = n;

    AIRY_LOG_INFO("Confidence propagation complete: %zu entities, %u seeds, "
                     "alpha=%.3f", n, (unsigned)seed_count, (double)alpha);

    airy_mr_mutex_unlock(kg->mutex);
    return AIRY_SUCCESS;
}