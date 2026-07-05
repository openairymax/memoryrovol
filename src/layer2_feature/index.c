/**
 * @file layer2_feature.c
 * @brief L2 特征层实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/layer2_feature.h"
#include "embedder.h"
#include "logger.h"

#include <float.h>
#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "platform.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

#define DEFAULT_HNSW_M 16
#define DEFAULT_EF_CONSTRUCTION 200
#define DEFAULT_EF_SEARCH 100

typedef struct hnsw_node
{
    char               *id;
    float              *vector;
    float               norm;
    uint32_t            level;
    struct hnsw_node ***neighbors;
    size_t             *neighbor_counts;
    size_t             *neighbor_capacities;
    int                 deleted;
} hnsw_node_t;

typedef struct hnsw_index
{
    hnsw_node_t     **nodes;
    size_t            node_count;
    size_t            capacity;
    uint32_t          dimension;
    uint32_t          m;
    uint32_t          m_max;
    uint32_t          ef_construction;
    uint32_t          ef_search;
    struct hnsw_node *entry_point;
    uint32_t          max_level;
    agentrt_mutex_t   mutex;
} hnsw_index_t;

struct agentrt_layer2_feature
{
    hnsw_index_t        *hnsw;
    agentrt_index_type_t index_type;
    char                 index_path[256];
    char                 embedding_model[128];
    uint32_t             dimension;
    uint32_t             m;
};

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

static uint32_t random_level(uint32_t m)
{
    if (m <= 1)
        return 0;
    double r = (double) rand() / ((double) RAND_MAX + 1.0);
    if (r <= 0.0)
        r = DBL_MIN;
    double ml = 1.0 / log((double) m);
    return (uint32_t) floor(-log(r) * ml);
}

static void search_layer(hnsw_index_t  *index,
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
    cand            = (void *) AGENTRT_CALLOC(cand_cap, sizeof(*cand));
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
        (hnsw_node_t **) agentrt_malloc_array(result_count, sizeof(hnsw_node_t *));
    float        *dists        =
        (float *) agentrt_malloc_array(result_count, sizeof(float));
    if (!results || !dists)
    {
        if (results)
            AGENTRT_FREE(results);
        if (dists)
            AGENTRT_FREE(dists);
        AGENTRT_FREE(cand);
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

    AGENTRT_FREE(cand);
    *out_candidates = results;
    *out_dists      = dists;
    *out_count      = result_count;
}

static size_t select_neighbors_heuristic(hnsw_node_t  *query_node,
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

static void add_bidirectional_edge(hnsw_node_t *a, hnsw_node_t *b, uint32_t level, uint32_t m_max)
{
    if (!a || !b || a == b)
        return;

    if (level > a->level || level > b->level)
        return;

    if (!a->neighbors[level])
    {
        a->neighbors[level]           = (hnsw_node_t **) AGENTRT_CALLOC(m_max, sizeof(hnsw_node_t *));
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
        b->neighbors[level]           = (hnsw_node_t **) AGENTRT_CALLOC(m_max, sizeof(hnsw_node_t *));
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

/**
 * @brief 生成文本嵌入向量（委托给embedder模块）
 */
static float *generate_text_embedding(const char *text, uint32_t dim)
{
    if (!text)
        return NULL;

    float          *embedding = NULL;
    size_t          embed_dim = 0;
    agentrt_error_t err       = agentrt_embedder_embed(text, &embedding, &embed_dim);

    if (err == AGENTRT_SUCCESS && embedding && embed_dim > 0)
    {
        if (embed_dim == dim)
        {
            return embedding;
        }
        float *vector = (float *) AGENTRT_CALLOC(dim, sizeof(float));
        if (!vector)
        {
            AGENTRT_FREE(embedding);
            return NULL;
        }
        uint32_t copy_dim = embed_dim < dim ? (uint32_t) embed_dim : dim;
        AGENTRT_MEMCPY_SAFE(vector, embedding, copy_dim * sizeof(float), copy_dim * sizeof(float));
        AGENTRT_FREE(embedding);
        return vector;
    }

    float *vector = (float *) AGENTRT_CALLOC(dim, sizeof(float));
    if (!vector)
        return NULL;
    size_t len = strlen(text);
    if (len == 0)
        return vector;
    for (uint32_t i = 0; i < dim; i++)
    {
        vector[i] = (float) ((unsigned char) text[i % len]) / 255.0f;
    }
    return vector;
}

/**
 * @brief 创建 HNSW 索引
 */
static hnsw_index_t *hnsw_create(uint32_t dimension, uint32_t m)
{
    hnsw_index_t *index = (hnsw_index_t *) AGENTRT_CALLOC(1, sizeof(hnsw_index_t));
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
    index->nodes           = (hnsw_node_t **) AGENTRT_CALLOC(index->capacity, sizeof(hnsw_node_t *));
    if (!index->nodes)
    {
        AGENTRT_FREE(index);
        return NULL;
    }
    srand((unsigned int) time(NULL));
    agentrt_mutex_init(&index->mutex);
    return index;
}

/**
 * @brief 销毁 HNSW 索引
 */
static void hnsw_destroy(hnsw_index_t *index)
{
    if (!index)
        return;
    for (size_t i = 0; i < index->node_count; i++)
    {
        hnsw_node_t *node = index->nodes[i];
        if (node)
        {
            if (node->id)
                AGENTRT_FREE(node->id);
            if (node->vector)
                AGENTRT_FREE(node->vector);
            if (node->neighbors)
            {
                for (uint32_t l = 0; l <= node->level; l++)
                {
                    if (node->neighbors[l])
                        AGENTRT_FREE(node->neighbors[l]);
                }
                AGENTRT_FREE(node->neighbors);
            }
            if (node->neighbor_counts)
                AGENTRT_FREE(node->neighbor_counts);
            if (node->neighbor_capacities)
                AGENTRT_FREE(node->neighbor_capacities);
            AGENTRT_FREE(node);
        }
    }
    AGENTRT_FREE(index->nodes);
    agentrt_mutex_destroy(&index->mutex);
    AGENTRT_FREE(index);
}

/**
 * @brief 添加向量到索引
 */
static agentrt_error_t hnsw_add(hnsw_index_t *index, const char *id, const float *vector)
{
    if (!index || !id || !vector)
    {
        LOG_ERROR("hnsw_add: NULL parameter (index=%p, id=%p, vector=%p)",
                  (void*)index, (void*)id, (void*)vector);
        return AGENTRT_EINVAL;
    }

    agentrt_mutex_lock(&index->mutex);

    if (index->node_count >= index->capacity)
    {
        size_t        new_cap   = index->capacity * 2;
        hnsw_node_t **new_nodes = (hnsw_node_t **) AGENTRT_REALLOC(index->nodes, new_cap * sizeof(hnsw_node_t *));
        if (!new_nodes)
        {
            LOG_ERROR("hnsw_add: failed to expand node array (id=%s, new_cap=%zu)", id, new_cap);
            agentrt_mutex_unlock(&index->mutex);
            return AGENTRT_ENOMEM;
        }
        index->nodes    = new_nodes;
        index->capacity = new_cap;
    }

    hnsw_node_t *node = (hnsw_node_t *) AGENTRT_CALLOC(1, sizeof(hnsw_node_t));
    if (!node)
    {
        LOG_ERROR("hnsw_add: failed to allocate node (id=%s)", id);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }

    node->id = AGENTRT_STRDUP(id);
    if (!node->id)
    {
        LOG_ERROR("hnsw_add: failed to duplicate id string (id=%s)", id);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }
    node->vector = NULL;
    SAFE_MALLOC_ARRAY(node->vector, index->dimension, sizeof(float));
    if (!node->vector)
    {
        LOG_ERROR("hnsw_add: failed to allocate vector (id=%s, dimension=%u)", id, index->dimension);
        AGENTRT_FREE(node->id);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }
    AGENTRT_MEMCPY_SAFE(node->vector, vector, index->dimension * sizeof(float), index->dimension * sizeof(float));

    float norm_sq = 0.0f;
    for (uint32_t i = 0; i < index->dimension; i++)
    {
        norm_sq += vector[i] * vector[i];
    }
    node->norm = norm_sq;

    uint32_t new_level = random_level(index->m);
    node->level        = new_level;

    node->neighbors = (hnsw_node_t ***) AGENTRT_CALLOC(new_level + 1, sizeof(hnsw_node_t **));
    if (!node->neighbors)
    {
        LOG_ERROR("hnsw_add: failed to allocate neighbors array (id=%s, level=%u)", id, new_level);
        AGENTRT_FREE(node->vector);
        AGENTRT_FREE(node->id);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }
    node->neighbor_counts = (size_t *) AGENTRT_CALLOC(new_level + 1, sizeof(size_t));
    if (!node->neighbor_counts)
    {
        LOG_ERROR("hnsw_add: failed to allocate neighbor_counts (id=%s, level=%u)", id, new_level);
        AGENTRT_FREE(node->neighbors);
        AGENTRT_FREE(node->vector);
        AGENTRT_FREE(node->id);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }
    node->neighbor_capacities = (size_t *) AGENTRT_CALLOC(new_level + 1, sizeof(size_t));
    if (!node->neighbor_capacities)
    {
        LOG_ERROR("hnsw_add: failed to allocate neighbor_capacities (id=%s, level=%u)", id, new_level);
        AGENTRT_FREE(node->neighbor_counts);
        AGENTRT_FREE(node->neighbors);
        AGENTRT_FREE(node->vector);
        AGENTRT_FREE(node->id);
        AGENTRT_FREE(node);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }

    for (uint32_t l = 0; l <= new_level; l++)
    {
        node->neighbors[l] = (hnsw_node_t **) AGENTRT_CALLOC(index->m_max, sizeof(hnsw_node_t *));
        if (!node->neighbors[l])
        {
            for (uint32_t kl = 0; kl < l; kl++)
            {
                AGENTRT_FREE(node->neighbors[kl]);
            }
            AGENTRT_FREE(node->neighbor_capacities);
            AGENTRT_FREE(node->neighbor_counts);
            AGENTRT_FREE(node->neighbors);
            AGENTRT_FREE(node->vector);
            AGENTRT_FREE(node->id);
            AGENTRT_FREE(node);
            agentrt_mutex_unlock(&index->mutex);
            return AGENTRT_ENOMEM;
        }
        node->neighbor_capacities[l] = index->m_max;
    }

    index->nodes[index->node_count++] = node;

    if (index->entry_point == NULL)
    {
        index->entry_point = node;
        index->max_level   = new_level;
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_SUCCESS;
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

        search_layer(index, vector, norm_sq, ep, lc, 1, &cands, &cand_dists, &cand_count);

        if (cands && cand_count > 0)
        {
            ep = cands[0];
            AGENTRT_FREE(cands);
            AGENTRT_FREE(cand_dists);
        }
    }

    for (int32_t lc = (int32_t) new_level; lc >= 0; lc--)
    {
        uint32_t      level_l    = (uint32_t) lc;
        hnsw_node_t **cands      = NULL;
        float        *cand_dists = NULL;
        size_t        cand_count = 0;

        search_layer(index, vector, norm_sq, ep, level_l, index->ef_construction, &cands, &cand_dists, &cand_count);

        hnsw_node_t *next_ep = cands && cand_count > 0 ? cands[0] : ep;

        hnsw_node_t **selected = (hnsw_node_t **) AGENTRT_CALLOC(index->m, sizeof(hnsw_node_t *));
        if (!selected)
        {
            if (cands)
                AGENTRT_FREE(cands);
            if (cand_dists)
                AGENTRT_FREE(cand_dists);
            agentrt_mutex_unlock(&index->mutex);
            return AGENTRT_ENOMEM;
        }

        size_t selected_count =
            select_neighbors_heuristic(node, norm_sq, cands, cand_dists, cand_count, selected, index->m, index);

        for (size_t s = 0; s < selected_count; s++)
        {
            if (selected[s])
            {
                add_bidirectional_edge(node, selected[s], level_l, index->m_max);
            }
        }

        AGENTRT_FREE(selected);
        if (cands)
            AGENTRT_FREE(cands);
        if (cand_dists)
            AGENTRT_FREE(cand_dists);

        ep = next_ep;
    }

    if (new_level > index->max_level)
    {
        index->max_level   = new_level;
        index->entry_point = node;
    }

    agentrt_mutex_unlock(&index->mutex);
    return AGENTRT_SUCCESS;
}

/**
 * @brief 搜索最近邻
 */
static agentrt_error_t hnsw_search(
    hnsw_index_t *index, const float *query, uint32_t k, char ***out_ids, float **out_scores, size_t *out_count)
{
    if (!index || !query || !out_ids || !out_scores || !out_count)
    {
        LOG_ERROR("hnsw_search: NULL parameter (index=%p, query=%p, out_ids=%p, out_scores=%p, out_count=%p)",
                  (void*)index, (void*)query, (void*)out_ids, (void*)out_scores, (void*)out_count);
        return AGENTRT_EINVAL;
    }

    agentrt_mutex_lock(&index->mutex);

    if (index->node_count == 0 || index->entry_point == NULL)
    {
        agentrt_mutex_unlock(&index->mutex);
        *out_ids    = NULL;
        *out_scores = NULL;
        *out_count  = 0;
        return AGENTRT_SUCCESS;
    }

    size_t active_count = 0;
    for (size_t i = 0; i < index->node_count; i++)
    {
        if (!index->nodes[i]->deleted)
            active_count++;
    }
    if (active_count == 0)
    {
        agentrt_mutex_unlock(&index->mutex);
        *out_ids    = NULL;
        *out_scores = NULL;
        *out_count  = 0;
        return AGENTRT_SUCCESS;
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

        search_layer(index, query, query_norm_sq, ep, lc, 1, &candidates, &candidate_dists, &candidate_count);

        if (candidates && candidate_count > 0)
        {
            ep = candidates[0];
        }
        if (candidates)
            AGENTRT_FREE(candidates);
        if (candidate_dists)
            AGENTRT_FREE(candidate_dists);
    }

    hnsw_node_t **layer0_candidates = NULL;
    float        *layer0_dists      = NULL;
    size_t        layer0_count      = 0;

    search_layer(
        index, query, query_norm_sq, ep, 0, index->ef_search, &layer0_candidates, &layer0_dists, &layer0_count);

    size_t result_count = k < layer0_count ? k : layer0_count;
    char **ids          = (char **) AGENTRT_CALLOC(result_count, sizeof(char *));
    float *scores       = (float *) AGENTRT_CALLOC(result_count, sizeof(float));

    if (!ids || !scores)
    {
        LOG_ERROR("hnsw_search: failed to allocate result arrays (result_count=%zu)", result_count);
        if (ids)
            AGENTRT_FREE(ids);
        if (scores)
            AGENTRT_FREE(scores);
        if (layer0_candidates)
            AGENTRT_FREE(layer0_candidates);
        if (layer0_dists)
            AGENTRT_FREE(layer0_dists);
        agentrt_mutex_unlock(&index->mutex);
        return AGENTRT_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        ids[i]    = AGENTRT_STRDUP(layer0_candidates[i]->id);
        scores[i] = layer0_dists[i];
        if (!ids[i])
        {
            AGENTRT_LOG_WARN("STRDUP failed in HNSW search result, result may be incomplete");
        }
    }

    if (layer0_candidates)
        AGENTRT_FREE(layer0_candidates);
    if (layer0_dists)
        AGENTRT_FREE(layer0_dists);

    agentrt_mutex_unlock(&index->mutex);

    *out_ids    = ids;
    *out_scores = scores;
    *out_count  = result_count;

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer2_feature_create(const agentrt_layer2_feature_config_t *manager,
                                              agentrt_layer2_feature_t             **out)
{
    if (!out)
    {
        LOG_ERROR("agentrt_layer2_feature_create: NULL output parameter");
        return AGENTRT_EINVAL;
    }

    agentrt_layer2_feature_t *l2 = (agentrt_layer2_feature_t *) AGENTRT_CALLOC(1, sizeof(agentrt_layer2_feature_t));
    if (!l2)
    {
        LOG_ERROR("agentrt_layer2_feature_create: failed to allocate layer2 feature structure");
        return AGENTRT_ENOMEM;
    }

    l2->index_type = manager && manager->index_type ? manager->index_type : AGENTRT_INDEX_HNSW;
    l2->dimension  = manager && manager->dimension ? manager->dimension : 128;
    l2->m          = manager && manager->hnsw_m ? manager->hnsw_m : DEFAULT_HNSW_M;

    if (manager && manager->index_path)
    {
        snprintf(l2->index_path, sizeof(l2->index_path), "%s", manager->index_path);
    }
    if (manager && manager->embedding_model)
    {
        snprintf(l2->embedding_model, sizeof(l2->embedding_model), "%s", manager->embedding_model);
    }

    l2->hnsw = hnsw_create(l2->dimension, l2->m);
    if (!l2->hnsw)
    {
        LOG_ERROR("agentrt_layer2_feature_create: failed to create HNSW index (dimension=%u, m=%u)", l2->dimension, l2->m);
        AGENTRT_FREE(l2);
        return AGENTRT_ENOMEM;
    }

    *out = l2;
    return AGENTRT_SUCCESS;
}

void agentrt_layer2_feature_destroy(agentrt_layer2_feature_t *l2)
{
    if (!l2)
        return;
    if (l2->hnsw)
    {
        hnsw_destroy(l2->hnsw);
    }
    AGENTRT_FREE(l2);
}

agentrt_error_t agentrt_layer2_feature_add(agentrt_layer2_feature_t *l2, const char *id, const char *text)
{
    if (!l2 || !id || !text)
    {
        LOG_ERROR("agentrt_layer2_feature_add: NULL parameter (l2=%p, id=%p, text=%p)",
                  (void*)l2, (void*)id, (void*)text);
        return AGENTRT_EINVAL;
    }

    float *vector = generate_text_embedding(text, l2->dimension);
    if (!vector)
    {
        LOG_ERROR("agentrt_layer2_feature_add: failed to generate embedding (id=%s, dimension=%u)", id, l2->dimension);
        return AGENTRT_ENOMEM;
    }

    agentrt_error_t err = hnsw_add(l2->hnsw, id, vector);
    AGENTRT_FREE(vector);

    return err;
}

agentrt_error_t agentrt_layer2_feature_remove(agentrt_layer2_feature_t *l2, const char *id)
{
    if (!l2 || !id)
        return AGENTRT_EINVAL;

    hnsw_index_t *index = l2->hnsw;
    if (!index)
        return AGENTRT_ENOENT;

    agentrt_mutex_lock(&index->mutex);

    for (size_t i = 0; i < index->node_count; i++)
    {
        if (!index->nodes[i]->deleted && strcmp(index->nodes[i]->id, id) == 0)
        {
            index->nodes[i]->deleted = 1;
            agentrt_mutex_unlock(&index->mutex);
            return AGENTRT_SUCCESS;
        }
    }

    agentrt_mutex_unlock(&index->mutex);
    return AGENTRT_ENOENT;
}

agentrt_error_t agentrt_layer2_feature_search(
    agentrt_layer2_feature_t *l2, const char *query, uint32_t k, char ***out_ids, float **out_scores, size_t *out_count)
{
    if (!l2 || !query || !out_ids || !out_scores || !out_count)
    {
        LOG_ERROR("agentrt_layer2_feature_search: NULL parameter (l2=%p, query=%p, out_ids=%p, out_scores=%p, out_count=%p)",
                  (void*)l2, (void*)query, (void*)out_ids, (void*)out_scores, (void*)out_count);
        return AGENTRT_EINVAL;
    }

    float *vector = generate_text_embedding(query, l2->dimension);
    if (!vector)
    {
        LOG_ERROR("agentrt_layer2_feature_search: failed to generate query embedding (dimension=%u)", l2->dimension);
        return AGENTRT_ENOMEM;
    }

    agentrt_error_t err = hnsw_search(l2->hnsw, vector, k, out_ids, out_scores, out_count);
    AGENTRT_FREE(vector);

    return err;
}

agentrt_error_t agentrt_layer2_feature_stats(agentrt_layer2_feature_t *l2, size_t *out_count)
{
    if (!l2 || !out_count)
        return AGENTRT_EINVAL;
    if (!l2->hnsw)
    {
        *out_count = 0;
        return AGENTRT_SUCCESS;
    }
    agentrt_mutex_lock(&l2->hnsw->mutex);
    size_t active = 0;
    for (size_t i = 0; i < l2->hnsw->node_count; i++)
    {
        if (!l2->hnsw->nodes[i]->deleted)
            active++;
    }
    agentrt_mutex_unlock(&l2->hnsw->mutex);
    *out_count = active;
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer2_feature_get_vector_by_id(agentrt_layer2_feature_t *l2,
                                                        const char               *id,
                                                        float                   **out_vector,
                                                        size_t                   *out_dim)
{

    if (!l2 || !id || !out_vector || !out_dim)
        return AGENTRT_EINVAL;
    if (!l2->hnsw)
        return AGENTRT_ENOENT;

    agentrt_mutex_lock(&l2->hnsw->mutex);

    for (size_t i = 0; i < l2->hnsw->node_count; i++)
    {
        if (!l2->hnsw->nodes[i]->deleted && strcmp(l2->hnsw->nodes[i]->id, id) == 0)
        {
            size_t dim = l2->hnsw->dimension;
            float *vec = NULL;
            SAFE_MALLOC_ARRAY(vec, dim, sizeof(float));
            AGENTRT_MEMCPY_SAFE(vec, l2->hnsw->nodes[i]->vector, dim * sizeof(float), dim * sizeof(float));
            *out_vector = vec;
            *out_dim    = dim;
            agentrt_mutex_unlock(&l2->hnsw->mutex);
            return AGENTRT_SUCCESS;
        }
    }

    agentrt_mutex_unlock(&l2->hnsw->mutex);
    return AGENTRT_ENOENT;
}
