/**
 * @file index_hnsw.c
 * @brief L2 HNSW 单层导航与邻居维护（index.c 拆件单元）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 从 index.c 拆出：预计算范数的余弦相似度、随机层级抽样、单层贪心搜索、
 * 启发式邻居选择与双向边维护。图生命周期与检索入口见 index_build.c，
 * 对外 API 见 index.c。
 */

#include "index_internal.h"

/* 使用预计算范数的余弦相似度计算 */
static float cosine_similarity_precomputed(
    const float *a, const float *b, float a_norm_sq, float b_norm_sq, uint32_t dim)
{
    float dot = 0.0f;
    for (uint32_t i = 0; i < dim; i++)
    {
        dot += a[i] * b[i];
    }
    if (a_norm_sq == 0 || b_norm_sq == 0)
        return 0.0f;
    return dot / (sqrtf(a_norm_sq) * sqrtf(b_norm_sq));
}

uint32_t l2h_level(uint32_t m)
{
    if (m <= 1)
        return 0;
    double r = (double) rand() / ((double) RAND_MAX + 1.0);
    if (r <= 0.0)
        r = DBL_MIN;
    double ml = 1.0 / log((double) m);
    return (uint32_t) floor(-log(r) * ml);
}

void l2h_search(hnsw_index_t  *index,
                         const float   *query,
                         float          query_norm_sq,
                         hnsw_node_t   *entry,
                         uint32_t       level,
                         uint32_t       ef,
                         hnsw_node_t ***out_candidates,
                         float        **out_dists,
                         size_t        *out_count)
{
    struct
    {
        hnsw_node_t *node;
        float        dist;
        int          visited;
    }     *cand     = NULL;
    size_t cand_cap = ef + 64;
    cand            = (void *) AIRY_CALLOC(cand_cap, sizeof(*cand));
    if (!cand)
    {
        *out_candidates = NULL;
        *out_dists      = NULL;
        *out_count      = 0;
        return;
    }
    for (size_t i = 0; i < cand_cap; i++)
        cand[i].dist = 1e9f;

    cand[0].node = entry;
    cand[0].dist = -cosine_similarity_precomputed(query, entry->vector, query_norm_sq, entry->norm, index->dimension);
    cand[0].visited   = 1;
    size_t cand_count = 1;

    int progress = 1;
    while (progress)
    {
        progress          = 0;
        float  worst_dist = cand[0].dist;
        size_t worst_idx  = 0;
        for (size_t i = 1; i < cand_count; i++)
        {
            if (cand[i].dist > worst_dist)
            {
                worst_dist = cand[i].dist;
                worst_idx  = i;
            }
        }

        for (size_t i = 0; i < cand_count; i++)
        {
            if (cand[i].visited == 2)
                continue;
            if (cand[i].dist > worst_dist && cand_count >= ef)
                continue;

            cand[i].visited   = 2;
            hnsw_node_t *node = cand[i].node;
            if (!node->neighbors || level > node->level || !node->neighbors[level])
                continue;
            size_t ncnt = node->neighbor_counts[level];

            for (size_t j = 0; j < ncnt; j++)
            {
                hnsw_node_t *nb = node->neighbors[level][j];
                if (!nb || nb->deleted)
                    continue;

                float nb_dist =
                    -cosine_similarity_precomputed(query, nb->vector, query_norm_sq, nb->norm, index->dimension);

                int found = 0;
                for (size_t k = 0; k < cand_count; k++)
                {
                    if (cand[k].node == nb)
                    {
                        found = 1;
                        break;
                    }
                }
                if (found)
                    continue;

                if (cand_count < cand_cap)
                {
                    cand[cand_count].node    = nb;
                    cand[cand_count].dist    = nb_dist;
                    cand[cand_count].visited = 1;
                    cand_count++;
                    progress = 1;
                }
                else if (nb_dist < worst_dist)
                {
                    cand[worst_idx].node    = nb;
                    cand[worst_idx].dist    = nb_dist;
                    cand[worst_idx].visited = 1;
                    worst_dist              = nb_dist;
                    for (size_t k = 1; k < cand_count; k++)
                    {
                        if (cand[k].dist > worst_dist)
                        {
                            worst_dist = cand[k].dist;
                            worst_idx  = k;
                        }
                    }
                    progress = 1;
                }
            }
        }
    }

    size_t        result_count = cand_count < (size_t) ef ? cand_count : (size_t) ef;
    hnsw_node_t **results =
        (hnsw_node_t **) airy_mr_malloc_array(result_count, sizeof(hnsw_node_t *));
    float        *dists        =
        (float *) airy_mr_malloc_array(result_count, sizeof(float));
    if (!results || !dists)
    {
        if (results)
            AIRY_FREE(results);
        if (dists)
            AIRY_FREE(dists);
        AIRY_FREE(cand);
        *out_candidates = NULL;
        *out_dists      = NULL;
        *out_count      = 0;
        return;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        float  min_dist = 1e9f;
        size_t min_idx  = 0;
        for (size_t j = 0; j < cand_count; j++)
        {
            if (cand[j].visited == 3)
                continue;
            if (cand[j].dist < min_dist)
            {
                min_dist = cand[j].dist;
                min_idx  = j;
            }
        }
        cand[min_idx].visited = 3;
        results[i]            = cand[min_idx].node;
        dists[i]              = -min_dist;
    }

    AIRY_FREE(cand);
    *out_candidates = results;
    *out_dists      = dists;
    *out_count      = result_count;
}

size_t l2h_select(hnsw_node_t  *query_node,
                                         float         query_norm_sq,
                                         hnsw_node_t **candidates,
                                         float        *candidate_dists,
                                         size_t        candidate_count,
                                         hnsw_node_t **result,
                                         size_t        max_neighbors,
                                         hnsw_index_t *index)
{
    if (candidate_count == 0)
    {
        (void)query_node;
        (void)query_norm_sq;
        (void)index;
        return 0;
    }

    /* === FIX S33: 实现 HNSW 论文标准的启发式邻居选择（含剪枝） ===
     *
     * 论文: Malkov & Yashunin, "Efficient and robust approximate nearest
     * neighbor search using Hierarchical Navigable Small World graphs",
     * TPAMI 2020, Algorithm 4 (SELECT_NEIGHBORS_HEURISTIC).
     *
     * 核心思想: 不是简单取前 M 个最近邻居，而是基于以下准则剪枝:
     *   如果候选 c 与已选邻居 s 的距离 < 查询节点与 c 的距离，
     *   则 s 已经覆盖了 c，不需要重复连接。
     *
     * 这避免了在同方向上的冗余出边，提升了图的导航效率。
     */

    size_t result_count = 0;

    /* Step 1: 按到查询节点的距离排序所有候选 */
    for (size_t i = 0; i < candidate_count; i++)
    {
        if (!candidates[i] || candidate_dists[i] > 999999.0f)
            continue;

        float  min_dist = candidate_dists[i];
        size_t min_idx  = i;

        for (size_t j = i + 1; j < candidate_count; j++)
        {
            if (!candidates[j] || candidate_dists[j] > 999999.0f)
                continue;
            if (candidate_dists[j] < min_dist)
            {
                min_dist = candidate_dists[j];
                min_idx  = j;
            }
        }

        if (min_dist > 999999.0f)
            break;

        /* Swap candidate i with the nearest one */
        if (min_idx != i)
        {
            hnsw_node_t *tmp_node = candidates[i];
            candidates[i]         = candidates[min_idx];
            candidates[min_idx]   = tmp_node;

            float tmp_dist        = candidate_dists[i];
            candidate_dists[i]    = candidate_dists[min_idx];
            candidate_dists[min_idx] = tmp_dist;
        }

        /* Step 2: 剪枝检查 - 如果候选与任何已选邻居的距离
         * 小于候选到查询节点的距离，则跳过该候选 */
        int pruned = 0;
        for (size_t r = 0; r < result_count; r++)
        {
            hnsw_node_t *selected = result[r];
            if (!selected || selected == candidates[i])
                continue;

            float sel_dist = -cosine_similarity_precomputed(
                candidates[i]->vector, selected->vector,
                candidates[i]->norm, selected->norm,
                index->dimension);

            /* 如果已选邻居 s 比查询更接近候选 c，
             * 则 s 已经覆盖了 c，剪枝此候选 */
            if (sel_dist < min_dist)
            {
                pruned = 1;
                break;
            }
        }

        if (!pruned)
        {
            result[result_count] = candidates[i];
            result_count++;
            if (result_count >= max_neighbors)
                break;
        }
    }

    return result_count;
}

void l2h_edge_add(hnsw_node_t *a, hnsw_node_t *b, uint32_t level, uint32_t m_max)
{
    if (!a || !b || a == b)
        return;

    if (level > a->level || level > b->level)
        return;

    if (!a->neighbors[level])
    {
        a->neighbors[level]           = (hnsw_node_t **) AIRY_CALLOC(m_max, sizeof(hnsw_node_t *));
        a->neighbor_capacities[level] = m_max;
        a->neighbor_counts[level]     = 0;
    }

    int exists_a = 0;
    for (size_t i = 0; i < a->neighbor_counts[level]; i++)
    {
        if (a->neighbors[level][i] == b)
        {
            exists_a = 1;
            break;
        }
    }
    if (!exists_a && a->neighbor_counts[level] < a->neighbor_capacities[level])
    {
        a->neighbors[level][a->neighbor_counts[level]++] = b;
    }

    if (!b->neighbors[level])
    {
        b->neighbors[level]           = (hnsw_node_t **) AIRY_CALLOC(m_max, sizeof(hnsw_node_t *));
        b->neighbor_capacities[level] = m_max;
        b->neighbor_counts[level]     = 0;
    }

    int exists_b = 0;
    for (size_t i = 0; i < b->neighbor_counts[level]; i++)
    {
        if (b->neighbors[level][i] == a)
        {
            exists_b = 1;
            break;
        }
    }
    if (!exists_b && b->neighbor_counts[level] < b->neighbor_capacities[level])
    {
        b->neighbors[level][b->neighbor_counts[level]++] = a;
    }
}
