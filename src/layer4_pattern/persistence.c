/**
 * @file persistence.c
 * @brief L4 模式层持久性计算器（基于Ripser�?
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "persistence.h"

#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

#ifdef HAVE_RIPSER
    #include <ripser.h>

static void ripser_callback(double birth, double death, int dim, void *user)
{
    feature_collector_t *col = (feature_collector_t *) user;
    collector_add(col, dim, birth, death);
}
#endif

/**
 * @brief 向特征收集器添加一个持久化特征点（birth-death 对）
 *
 * @param col 特征收集器指针
 * @param dim 拓扑维度
 * @param birth 出生时间
 * @param death 死亡时间（持久化特征 death > birth）
 */
void collector_add(feature_collector_t *col, int dim, double birth, double death)
{
    if (!col || dim < 0 || death <= birth)
        return;

    if (col->count >= col->capacity)
    {
        size_t                          new_cap      = col->capacity == 0 ? 16 : col->capacity * 2;
        agentos_persistence_feature_t **new_features = (agentos_persistence_feature_t **) AGENTOS_REALLOC(
            col->features, new_cap * sizeof(agentos_persistence_feature_t *));
        if (!new_features)
            return;
        col->features = new_features;
        col->capacity = new_cap;
    }

    agentos_persistence_feature_t *feat =
        (agentos_persistence_feature_t *) AGENTOS_CALLOC(1, sizeof(agentos_persistence_feature_t));
    if (!feat)
        return;

    feat->dimension   = dim;
    feat->birth       = birth;
    feat->death       = death;
    feat->persistence = death - birth;

    col->features[col->count] = feat;
    col->count++;
}

agentos_error_t agentos_persistence_calculator_create(const void *manager, agentos_persistence_calculator_t **out_calc)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (!out_calc)
        return AGENTOS_EINVAL;
    agentos_persistence_calculator_t *calc =
        (agentos_persistence_calculator_t *) AGENTOS_CALLOC(1, sizeof(agentos_persistence_calculator_t));
    if (!calc)
        return AGENTOS_ENOMEM;

    calc->noise_factor = 3.0;
    calc->max_dim      = 2;
    calc->lock         = agentos_mutex_create();
    if (!calc->lock)
    {
        AGENTOS_FREE(calc);
        return AGENTOS_ENOMEM;
    }

    *out_calc = calc;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_calculator_destroy(agentos_persistence_calculator_t *calc)
{
    if (!calc)
        return;
    if (calc->lock)
        agentos_mutex_destroy(calc->lock);
    AGENTOS_FREE(calc);
}

double agentos_persistence_noise_threshold(agentos_persistence_calculator_t *calc,
                                           const float *distances,
                                           size_t count);

/**
 * @brief Union-Find data structure for 0D persistence computation
 */
typedef struct
{
    int    parent;
    int    rank;
    float  birth_distance;
} uf_node_t;

static int uf_find(uf_node_t *uf, int x)
{
    while (uf[x].parent != x)
    {
        uf[x].parent = uf[uf[x].parent].parent;
        x            = uf[x].parent;
    }
    return x;
}

static void uf_union(uf_node_t *uf, int a, int b, float merge_dist,
                     agentos_persistence_feature_t ***out_features,
                     size_t *out_count, size_t *capacity)
{
    int ra = uf_find(uf, a);
    int rb = uf_find(uf, b);
    if (ra == rb)
        return;

    if (uf[ra].rank < uf[rb].rank)
    {
        int tmp = ra;
        ra      = rb;
        rb      = tmp;
    }

    uf[rb].parent = ra;
    if (uf[ra].rank == uf[rb].rank)
        uf[ra].rank++;

    if (*out_count >= *capacity)
    {
        size_t new_cap = (*capacity == 0) ? 16 : (*capacity) * 2;
        agentos_persistence_feature_t **new_features =
            (agentos_persistence_feature_t **)AGENTOS_REALLOC(
                *out_features, new_cap * sizeof(agentos_persistence_feature_t *));
        if (!new_features)
            return;
        *out_features = new_features;
        *capacity     = new_cap;
    }

    agentos_persistence_feature_t *feat =
        (agentos_persistence_feature_t *)AGENTOS_CALLOC(1, sizeof(agentos_persistence_feature_t));
    if (!feat)
        return;

    feat->dimension   = 0;
    feat->birth       = 0.0;
    feat->death       = (double)merge_dist;
    feat->persistence = feat->death - feat->birth;

    (*out_features)[*out_count] = feat;
    (*out_count)++;
}

typedef struct
{
    int   i;
    int   j;
    float dist;
} edge_t;

static int edge_compare(const void *a, const void *b)
{
    const edge_t *ea = (const edge_t *)a;
    const edge_t *eb = (const edge_t *)b;
    if (ea->dist < eb->dist)
        return -1;
    if (ea->dist > eb->dist)
        return 1;
    return 0;
}

agentos_error_t agentos_persistence_calculator_compute(agentos_persistence_calculator_t *calc,
                                                       const float                     *distance_matrix,
                                                       size_t                           count,
                                                       agentos_persistence_feature_t  ***out_features,
                                                       size_t                           *out_count)
{
    if (!calc || !distance_matrix || count < 2 || !out_features || !out_count)
        return AGENTOS_EINVAL;

    size_t num_edges = (count * (count - 1)) / 2;
    if (num_edges == 0)
    {
        *out_features = NULL;
        *out_count    = 0;
        return AGENTOS_SUCCESS;
    }

    edge_t *edges = (edge_t *)AGENTOS_MALLOC(num_edges * sizeof(edge_t));
    if (!edges)
        return AGENTOS_ENOMEM;

    size_t e = 0;
    for (size_t i = 0; i < count; i++)
    {
        for (size_t j = i + 1; j < count; j++)
        {
            edges[e].i    = (int)i;
            edges[e].j    = (int)j;
            edges[e].dist = distance_matrix[i * count + j];
            e++;
        }
    }

    qsort(edges, num_edges, sizeof(edge_t), edge_compare);

    uf_node_t *uf = (uf_node_t *)AGENTOS_MALLOC(count * sizeof(uf_node_t));
    if (!uf)
    {
        AGENTOS_FREE(edges);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < count; i++)
    {
        uf[i].parent        = (int)i;
        uf[i].rank          = 0;
        uf[i].birth_distance = 0.0f;
    }

    agentos_persistence_feature_t **features = NULL;
    size_t                          feat_count  = 0;
    size_t                          feat_capacity = 0;

    double noise = agentos_persistence_noise_threshold(calc, NULL, count);

    for (size_t k = 0; k < num_edges; k++)
    {
        float merge_dist = edges[k].dist;
        if ((double)merge_dist > noise * calc->noise_factor)
            break;

        uf_union(uf, edges[k].i, edges[k].j, merge_dist,
                 &features, &feat_count, &feat_capacity);
    }

    AGENTOS_FREE(edges);
    AGENTOS_FREE(uf);

    *out_features = features;
    *out_count    = feat_count;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_features_free(agentos_persistence_feature_t **features, size_t count)
{

    if (!features)
        return;
    for (size_t i = 0; i < count; i++)
        AGENTOS_FREE(features[i]);
    AGENTOS_FREE(features);
}

double agentos_persistence_noise_threshold(agentos_persistence_calculator_t *calc, const float *distances, size_t count)
{

    if (!calc || !distances || count == 0)
        return 0.1;

    double sum = 0;
    for (size_t i = 0; i < count; i++)
        sum += distances[i];
    double mean = sum / count;
    double var  = 0;
    for (size_t i = 0; i < count; i++)
        var += (distances[i] - mean) * (distances[i] - mean);
    double std = sqrt(var / count);
    return mean + calc->noise_factor * std;
}
