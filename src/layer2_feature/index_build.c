/**
 * @file index_build.c
 * @brief L2 HNSW 图结构构建与检索（index.c 拆件单元）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 从 index.c 拆出：索引创建/销毁、向量插入（逐层选邻居并连边）、
 * KNN 检索入口。单层导航原语见 index_hnsw.c，对外 API 见 index.c。
 */

#include "index_internal.h"

/**
 * @brief 创建 HNSW 索引
 */
hnsw_index_t *l2h_new(uint32_t dimension, uint32_t m)
{
    hnsw_index_t *index = (hnsw_index_t *) AIRY_CALLOC(1, sizeof(hnsw_index_t));
    if (!index)
        return NULL;
    index->dimension       = dimension;
    index->m               = m > 0 ? m : DEFAULT_HNSW_M;
    index->m_max           = 2 * index->m;
    index->ef_construction = DEFAULT_EF_CONSTRUCTION;
    index->ef_search       = DEFAULT_EF_SEARCH;
    index->capacity        = 1024;
    index->entry_point     = NULL;
    index->max_level       = 0;
    index->nodes           = (hnsw_node_t **) AIRY_CALLOC(index->capacity, sizeof(hnsw_node_t *));
    if (!index->nodes)
    {
        AIRY_FREE(index);
        return NULL;
    }
    srand((unsigned int) time(NULL));
    airy_mr_mutex_init(&index->mutex);
    return index;
}

/**
 * @brief 销毁 HNSW 索引
 */
void l2h_free(hnsw_index_t *index)
{
    if (!index)
        return;
    for (size_t i = 0; i < index->node_count; i++)
    {
        hnsw_node_t *node = index->nodes[i];
        if (node)
        {
            if (node->id)
                AIRY_FREE(node->id);
            if (node->vector)
                AIRY_FREE(node->vector);
            if (node->neighbors)
            {
                for (uint32_t l = 0; l <= node->level; l++)
                {
                    if (node->neighbors[l])
                        AIRY_FREE(node->neighbors[l]);
                }
                AIRY_FREE(node->neighbors);
            }
            if (node->neighbor_counts)
                AIRY_FREE(node->neighbor_counts);
            if (node->neighbor_capacities)
                AIRY_FREE(node->neighbor_capacities);
            AIRY_FREE(node);
        }
    }
    AIRY_FREE(index->nodes);
    airy_mr_mutex_destroy(&index->mutex);
    AIRY_FREE(index);
}

/**
 * @brief 添加向量到索引
 */
airy_err_t l2h_add(hnsw_index_t *index, const char *id, const float *vector)
{
    if (!index || !id || !vector)
    {
        AIRY_LOG_ERROR("l2h_add: NULL parameter (index=%p, id=%p, vector=%p)",
                  (void*)index, (void*)id, (void*)vector);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(&index->mutex);

    if (index->node_count >= index->capacity)
    {
        size_t        new_cap   = index->capacity * 2;
        hnsw_node_t **new_nodes = (hnsw_node_t **) AIRY_REALLOC(index->nodes, new_cap * sizeof(hnsw_node_t *));
        if (!new_nodes)
        {
            AIRY_LOG_ERROR("l2h_add: failed to expand node array (id=%s, new_cap=%zu)", id, new_cap);
            airy_mr_mutex_unlock(&index->mutex);
            return AIRY_ENOMEM;
        }
        index->nodes    = new_nodes;
        index->capacity = new_cap;
    }

    hnsw_node_t *node = (hnsw_node_t *) AIRY_CALLOC(1, sizeof(hnsw_node_t));
    if (!node)
    {
        AIRY_LOG_ERROR("l2h_add: failed to allocate node (id=%s)", id);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }

    node->id = AIRY_STRDUP(id);
    if (!node->id)
    {
        AIRY_LOG_ERROR("l2h_add: failed to duplicate id string (id=%s)", id);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }
    node->vector = NULL;
    SAFE_MALLOC_ARRAY(node->vector, index->dimension, sizeof(float));
    if (!node->vector)
    {
        AIRY_LOG_ERROR("l2h_add: failed to allocate vector (id=%s, dimension=%u)", id, index->dimension);
        AIRY_FREE(node->id);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }
    AIRY_MEMCPY_SAFE(node->vector, vector, index->dimension * sizeof(float), index->dimension * sizeof(float));

    float norm_sq = 0.0f;
    for (uint32_t i = 0; i < index->dimension; i++)
    {
        norm_sq += vector[i] * vector[i];
    }
    node->norm = norm_sq;

    uint32_t new_level = l2h_level(index->m);
    node->level        = new_level;

    node->neighbors = (hnsw_node_t ***) AIRY_CALLOC(new_level + 1, sizeof(hnsw_node_t **));
    if (!node->neighbors)
    {
        AIRY_LOG_ERROR("l2h_add: failed to allocate neighbors array (id=%s, level=%u)", id, new_level);
        AIRY_FREE(node->vector);
        AIRY_FREE(node->id);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }
    node->neighbor_counts = (size_t *) AIRY_CALLOC(new_level + 1, sizeof(size_t));
    if (!node->neighbor_counts)
    {
        AIRY_LOG_ERROR("l2h_add: failed to allocate neighbor_counts (id=%s, level=%u)", id, new_level);
        AIRY_FREE(node->neighbors);
        AIRY_FREE(node->vector);
        AIRY_FREE(node->id);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }
    node->neighbor_capacities = (size_t *) AIRY_CALLOC(new_level + 1, sizeof(size_t));
    if (!node->neighbor_capacities)
    {
        AIRY_LOG_ERROR("l2h_add: failed to allocate neighbor_capacities (id=%s, level=%u)", id, new_level);
        AIRY_FREE(node->neighbor_counts);
        AIRY_FREE(node->neighbors);
        AIRY_FREE(node->vector);
        AIRY_FREE(node->id);
        AIRY_FREE(node);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }

    for (uint32_t l = 0; l <= new_level; l++)
    {
        node->neighbors[l] = (hnsw_node_t **) AIRY_CALLOC(index->m_max, sizeof(hnsw_node_t *));
        if (!node->neighbors[l])
        {
            for (uint32_t kl = 0; kl < l; kl++)
            {
                AIRY_FREE(node->neighbors[kl]);
            }
            AIRY_FREE(node->neighbor_capacities);
            AIRY_FREE(node->neighbor_counts);
            AIRY_FREE(node->neighbors);
            AIRY_FREE(node->vector);
            AIRY_FREE(node->id);
            AIRY_FREE(node);
            airy_mr_mutex_unlock(&index->mutex);
            return AIRY_ENOMEM;
        }
        node->neighbor_capacities[l] = index->m_max;
    }

    index->nodes[index->node_count++] = node;

    if (index->entry_point == NULL)
    {
        index->entry_point = node;
        index->max_level   = new_level;
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_SUCCESS;
    }

    if (new_level > index->max_level)
    {
        index->max_level = new_level;
    }

    hnsw_node_t *ep = index->entry_point;

    for (uint32_t lc = index->max_level; lc > new_level; lc--)
    {
        hnsw_node_t **cands      = NULL;
        float        *cand_dists = NULL;
        size_t        cand_count = 0;

        l2h_search(index, vector, norm_sq, ep, lc, 1, &cands, &cand_dists, &cand_count);

        if (cands && cand_count > 0)
        {
            ep = cands[0];
            AIRY_FREE(cands);
            AIRY_FREE(cand_dists);
        }
    }

    for (int32_t lc = (int32_t) new_level; lc >= 0; lc--)
    {
        uint32_t      level_l    = (uint32_t) lc;
        hnsw_node_t **cands      = NULL;
        float        *cand_dists = NULL;
        size_t        cand_count = 0;

        l2h_search(index, vector, norm_sq, ep, level_l, index->ef_construction, &cands, &cand_dists, &cand_count);

        hnsw_node_t *next_ep = cands && cand_count > 0 ? cands[0] : ep;

        hnsw_node_t **selected = (hnsw_node_t **) AIRY_CALLOC(index->m, sizeof(hnsw_node_t *));
        if (!selected)
        {
            if (cands)
                AIRY_FREE(cands);
            if (cand_dists)
                AIRY_FREE(cand_dists);
            airy_mr_mutex_unlock(&index->mutex);
            return AIRY_ENOMEM;
        }

        size_t selected_count =
            l2h_select(node, norm_sq, cands, cand_dists, cand_count, selected, index->m, index);

        for (size_t s = 0; s < selected_count; s++)
        {
            if (selected[s])
            {
                l2h_edge_add(node, selected[s], level_l, index->m_max);
            }
        }

        AIRY_FREE(selected);
        if (cands)
            AIRY_FREE(cands);
        if (cand_dists)
            AIRY_FREE(cand_dists);

        ep = next_ep;
    }

    if (new_level > index->max_level)
    {
        index->max_level   = new_level;
        index->entry_point = node;
    }

    airy_mr_mutex_unlock(&index->mutex);
    return AIRY_SUCCESS;
}

/**
 * @brief 搜索最近邻
 */
airy_err_t l2h_knn(
    hnsw_index_t *index, const float *query, uint32_t k, char ***out_ids, float **out_scores, size_t *out_count)
{
    if (!index || !query || !out_ids || !out_scores || !out_count)
    {
        AIRY_LOG_ERROR("l2h_knn: NULL parameter (index=%p, query=%p, out_ids=%p, out_scores=%p, out_count=%p)",
                  (void*)index, (void*)query, (void*)out_ids, (void*)out_scores, (void*)out_count);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(&index->mutex);

    if (index->node_count == 0 || index->entry_point == NULL)
    {
        airy_mr_mutex_unlock(&index->mutex);
        *out_ids    = NULL;
        *out_scores = NULL;
        *out_count  = 0;
        return AIRY_SUCCESS;
    }

    size_t active_count = 0;
    for (size_t i = 0; i < index->node_count; i++)
    {
        if (!index->nodes[i]->deleted)
            active_count++;
    }
    if (active_count == 0)
    {
        airy_mr_mutex_unlock(&index->mutex);
        *out_ids    = NULL;
        *out_scores = NULL;
        *out_count  = 0;
        return AIRY_SUCCESS;
    }

    float query_norm_sq = 0.0f;
    for (uint32_t d = 0; d < index->dimension; d++)
    {
        query_norm_sq += query[d] * query[d];
    }

    hnsw_node_t *ep = index->entry_point;

    for (uint32_t lc = index->max_level; lc > 0; lc--)
    {
        hnsw_node_t **candidates      = NULL;
        float        *candidate_dists = NULL;
        size_t        candidate_count = 0;

        l2h_search(index, query, query_norm_sq, ep, lc, 1, &candidates, &candidate_dists, &candidate_count);

        if (candidates && candidate_count > 0)
        {
            ep = candidates[0];
        }
        if (candidates)
            AIRY_FREE(candidates);
        if (candidate_dists)
            AIRY_FREE(candidate_dists);
    }

    hnsw_node_t **layer0_candidates = NULL;
    float        *layer0_dists      = NULL;
    size_t        layer0_count      = 0;

    l2h_search(
        index, query, query_norm_sq, ep, 0, index->ef_search, &layer0_candidates, &layer0_dists, &layer0_count);

    size_t result_count = k < layer0_count ? k : layer0_count;
    char **ids          = (char **) AIRY_CALLOC(result_count, sizeof(char *));
    float *scores       = (float *) AIRY_CALLOC(result_count, sizeof(float));

    if (!ids || !scores)
    {
        AIRY_LOG_ERROR("l2h_knn: failed to allocate result arrays (result_count=%zu)", result_count);
        if (ids)
            AIRY_FREE(ids);
        if (scores)
            AIRY_FREE(scores);
        if (layer0_candidates)
            AIRY_FREE(layer0_candidates);
        if (layer0_dists)
            AIRY_FREE(layer0_dists);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        ids[i]    = AIRY_STRDUP(layer0_candidates[i]->id);
        scores[i] = layer0_dists[i];
        if (!ids[i])
        {
            AIRY_LOG_WARN("STRDUP failed in HNSW search result, result may be incomplete");
        }
    }

    if (layer0_candidates)
        AIRY_FREE(layer0_candidates);
    if (layer0_dists)
        AIRY_FREE(layer0_dists);

    airy_mr_mutex_unlock(&index->mutex);

    *out_ids    = ids;
    *out_scores = scores;
    *out_count  = result_count;

    return AIRY_SUCCESS;
}
