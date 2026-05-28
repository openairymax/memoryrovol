/**
 * @file clustering.c
 * @brief L4 Pattern layer clustering engine (using HDBSCAN algorithm)
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

#ifdef HAVE_HDBSCAN
    #include <hdbscan/hdbscan.h>
#endif

typedef struct
{
    int   min_cluster_size;
    int   min_samples;
    int   max_clusters;
    float epsilon;
} clustering_params_t;

struct agentos_clustering_engine
{
    char                 method[32];
    clustering_params_t *params;
    agentos_mutex_t     *lock;
    int                  dim;
};
typedef struct agentos_clustering_engine agentos_clustering_engine_t;

agentos_error_t agentos_clustering_engine_create(const char                   *method,
                                                 const char                   *manager,
                                                 agentos_clustering_engine_t **out_engine)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (!method || !out_engine)
        return AGENTOS_EINVAL;

    agentos_clustering_engine_t *eng =
        (agentos_clustering_engine_t *) AGENTOS_CALLOC(1, sizeof(agentos_clustering_engine_t));
    if (!eng)
        return AGENTOS_ENOMEM;

    strncpy(eng->method, method, sizeof(eng->method) - 1);
    eng->lock = agentos_mutex_create();
    if (!eng->lock)
    {
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }

    eng->params = (clustering_params_t *) AGENTOS_CALLOC(1, sizeof(clustering_params_t));
    if (!eng->params)
    {
        agentos_mutex_destroy(eng->lock);
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }
    eng->params->min_cluster_size = 5;
    eng->params->min_samples      = 1;
    eng->params->max_clusters     = 100;
    eng->params->epsilon          = 0.5f;
    eng->dim                      = 384;

    *out_engine = eng;
    return AGENTOS_SUCCESS;
}

void agentos_clustering_engine_destroy(agentos_clustering_engine_t *engine)
{
    if (!engine)
        return;
    if (engine->params)
        AGENTOS_FREE(engine->params);
    if (engine->lock)
        agentos_mutex_destroy(engine->lock);
    AGENTOS_FREE(engine);
}

agentos_error_t agentos_clustering_engine_cluster(agentos_clustering_engine_t *engine,
                                                  const float                 *vectors,
                                                  size_t                       count,
                                                  int                        **out_labels,
                                                  float                      **out_centroids,
                                                  int                         *out_num_clusters)
{

    if (!engine || !vectors || count == 0 || !out_labels || !out_num_clusters)
        return AGENTOS_EINVAL;

#ifdef HAVE_HDBSCAN
    // Use HDBSCAN for clustering
    hdbscan_input input;
    input.data             = (double *) vectors;
    input.num_points       = count;
    input.dim              = (int) engine->dim;
    input.min_cluster_size = 5;
    input.min_samples      = 1;

    hdbscan_output output;
    hdbscan_cluster(&input, &output);

    int *labels = (int *) AGENTOS_MALLOC(count * sizeof(int));
    if (!labels)
    {
        hdbscan_free_output(&output);
        return AGENTOS_ENOMEM;
    }
    memcpy(labels, output.labels, count * sizeof(int));

    // 计算聚类中心（可选，HDBSCAN不直接提供）
    float *centroids    = NULL;
    int    num_clusters = output.num_clusters;

    hdbscan_free_output(&output);

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AGENTOS_SUCCESS;
#else
    int   dim     = engine->dim;
    float eps     = engine->params->epsilon;
    int   min_pts = engine->params->min_cluster_size;
    if (min_pts < 2)
        min_pts = 2;

    int *labels = (int *) AGENTOS_CALLOC(count, sizeof(int));
    if (!labels)
        return AGENTOS_ENOMEM;
    for (size_t i = 0; i < count; i++)
        labels[i] = -1;

    int cluster_id = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (labels[i] != -1)
            continue;

        float *neighbors    = (float *) AGENTOS_MALLOC(count * sizeof(float));
        int   *neighbor_idx = (int *) AGENTOS_MALLOC(count * sizeof(int));
        if (!neighbors || !neighbor_idx)
        {
            AGENTOS_FREE(neighbors);
            AGENTOS_FREE(neighbor_idx);
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }

        int          neighbor_count = 0;
        const float *pi             = vectors + i * dim;
        for (size_t j = 0; j < count; j++)
        {
            if (i == j)
                continue;
            const float *pj      = vectors + j * dim;
            float        dist_sq = 0.0f;
            for (int d = 0; d < dim; d++)
            {
                float diff = pi[d] - pj[d];
                dist_sq += diff * diff;
            }
            float dist = sqrtf(dist_sq);
            if (dist <= eps)
            {
                neighbor_idx[neighbor_count] = (int) j;
                neighbor_count++;
            }
        }

        if (neighbor_count < min_pts)
        {
            labels[i] = -1;
            AGENTOS_FREE(neighbors);
            AGENTOS_FREE(neighbor_idx);
            continue;
        }

        cluster_id++;
        labels[i] = cluster_id;

        for (int k = 0; k < neighbor_count; k++)
        {
            int q = neighbor_idx[k];
            if (labels[q] == -1)
            {
                labels[q] = cluster_id;

                float *q_neighbors    = (float *) AGENTOS_MALLOC(count * sizeof(float));
                int   *q_neighbor_idx = (int *) AGENTOS_MALLOC(count * sizeof(int));
                if (!q_neighbors || !q_neighbor_idx)
                {
                    AGENTOS_FREE(q_neighbors);
                    AGENTOS_FREE(q_neighbor_idx);
                    AGENTOS_FREE(neighbors);
                    AGENTOS_FREE(neighbor_idx);
                    AGENTOS_FREE(labels);
                    return AGENTOS_ENOMEM;
                }

                int          q_count = 0;
                const float *pq      = vectors + q * dim;
                for (size_t r = 0; r < count; r++)
                {
                    if (r == (size_t) q)
                        continue;
                    const float *pr      = vectors + r * dim;
                    float        dist_sq = 0.0f;
                    for (int d = 0; d < dim; d++)
                    {
                        float diff = pq[d] - pr[d];
                        dist_sq += diff * diff;
                    }
                    if (sqrtf(dist_sq) <= eps)
                    {
                        q_neighbor_idx[q_count] = (int) r;
                        q_count++;
                    }
                }

                if (q_count >= min_pts)
                {
                    for (int s = 0; s < q_count; s++)
                    {
                        int r_idx = q_neighbor_idx[s];
                        if (labels[r_idx] == -1)
                        {
                            labels[r_idx]                = cluster_id;
                            neighbor_idx[neighbor_count] = r_idx;
                            neighbor_count++;
                        }
                    }
                }
                AGENTOS_FREE(q_neighbors);
                AGENTOS_FREE(q_neighbor_idx);
            }
        }
        AGENTOS_FREE(neighbors);
        AGENTOS_FREE(neighbor_idx);
    }

    int num_clusters = cluster_id;

    float *centroids = NULL;
    if (num_clusters > 0 && out_centroids)
    {
        centroids = (float *) AGENTOS_CALLOC(num_clusters * dim, sizeof(float));
        if (!centroids)
        {
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }
        int *cluster_counts = (int *) AGENTOS_CALLOC(num_clusters, sizeof(int));
        if (!cluster_counts)
        {
            AGENTOS_FREE(centroids);
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }
        for (size_t i = 0; i < count; i++)
        {
            int cid = labels[i];
            if (cid <= 0 || cid > num_clusters)
                continue;
            int          idx = cid - 1;
            const float *pi  = vectors + i * dim;
            for (int d = 0; d < dim; d++)
            {
                centroids[idx * dim + d] += pi[d];
            }
            cluster_counts[idx]++;
        }
        for (int c = 0; c < num_clusters; c++)
        {
            if (cluster_counts[c] > 0)
            {
                for (int d = 0; d < dim; d++)
                {
                    centroids[c * dim + d] /= (float) cluster_counts[c];
                }
            }
        }
        AGENTOS_FREE(cluster_counts);
    }

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AGENTOS_SUCCESS;
#endif
}
