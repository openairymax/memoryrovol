/**
 * @file clustering.c
 * @brief L4 Pattern layer clustering engine (using HDBSCAN algorithm)
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "clustering_internal.h"
#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

#ifdef HAVE_HDBSCAN
    #include <hdbscan/hdbscan.h>
#endif

airy_err_t airy_mr_clustering_create(const char                   *method,
                                                 const char                   *manager,
                                                 airy_mr_clustering_t **out_engine)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;
    if (!method || !out_engine)
    {
        AIRY_LOG_ERROR("airy_mr_clustering_create: NULL parameter (method=%p, out_engine=%p)",
                          (void*)method, (void*)out_engine);
        return AIRY_EINVAL;
    }

    airy_mr_clustering_t *eng =
        (airy_mr_clustering_t *) AIRY_CALLOC(1, sizeof(airy_mr_clustering_t));
    if (!eng)
    {
        AIRY_LOG_ERROR("airy_mr_clustering_create: failed to allocate engine");
        return AIRY_ENOMEM;
    }

    AIRY_STRNCPY_TERM(eng->method, method, sizeof(eng->method));
    eng->lock = airy_mr_mutex_create();
    if (!eng->lock)
    {
        AIRY_LOG_ERROR("airy_mr_clustering_create: failed to create mutex");
        AIRY_FREE(eng);
        return AIRY_ENOMEM;
    }

    eng->params = (clustering_params_t *) AIRY_CALLOC(1, sizeof(clustering_params_t));
    if (!eng->params)
    {
        AIRY_LOG_ERROR("airy_mr_clustering_create: failed to allocate params");
        airy_mr_mutex_free(eng->lock);
        AIRY_FREE(eng);
        return AIRY_ENOMEM;
    }
    eng->params->min_cluster_size = 5;
    eng->params->min_samples      = 1;
    eng->params->max_clusters     = 100;
    eng->params->epsilon          = 0.5f;
    eng->dim                      = 384;

    *out_engine = eng;
    return AIRY_SUCCESS;
}

void airy_mr_clustering_destroy(airy_mr_clustering_t *engine)
{
    if (!engine)
        return;
    if (engine->params)
        AIRY_FREE(engine->params);
    if (engine->lock)
        airy_mr_mutex_free(engine->lock);
    AIRY_FREE(engine);
}

airy_err_t airy_mr_clustering_cluster(airy_mr_clustering_t *engine,
                                                  const float                 *vectors,
                                                  size_t                       count,
                                                  int                        **out_labels,
                                                  float                      **out_centroids,
                                                  int                         *out_num_clusters)
{

    if (!engine || !vectors || count == 0 || !out_labels || !out_num_clusters)
    {
        AIRY_LOG_ERROR("airy_mr_clustering_cluster: NULL/empty parameter (engine=%p, vectors=%p, count=%zu, out_labels=%p, out_num_clusters=%p)",
                          (void*)engine, (void*)vectors, count, (void*)out_labels, (void*)out_num_clusters);
        return AIRY_EINVAL;
    }

#ifdef HAVE_HDBSCAN
    // Use HDBSCAN for clustering - convert float vectors to double for HDBSCAN
    double *double_vectors = (double *)AIRY_MALLOC((size_t)count * (size_t)engine->dim * sizeof(double));
    if (!double_vectors)
        return AIRY_ENOMEM;
    for (int i = 0; i < count; i++) {
        for (int d = 0; d < (int)engine->dim; d++) {
            double_vectors[i * (int)engine->dim + d] = (double)vectors[i * (int)engine->dim + d];
        }
    }
    hdbscan_input input;
    input.data             = double_vectors;
    input.num_points       = count;
    input.dim              = (int) engine->dim;
    input.min_cluster_size = 5;
    input.min_samples      = 1;

    hdbscan_output output;
    hdbscan_cluster(&input, &output);

    AIRY_FREE(double_vectors);

    int *labels = NULL;
    SAFE_MALLOC_ARRAY(labels, count, sizeof(int));
    AIRY_MEMCPY_SAFE(labels, output.labels, count * sizeof(int), count * sizeof(int));

    // 计算聚类中心（可选，HDBSCAN不直接提供）
    float *centroids    = NULL;
    int    num_clusters = output.num_clusters;

    hdbscan_free_output(&output);

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AIRY_SUCCESS;
#else
    int dim = engine->dim;
    int min_pts = engine->params->min_cluster_size;
    if (min_pts < 2)
        min_pts = 2;

    float eps = clu_auto_eps(vectors, count, dim, min_pts, engine->params->epsilon);

    int *labels = (int *) AIRY_CALLOC(count, sizeof(int));
    if (!labels)
        return AIRY_ENOMEM;
    for (size_t i = 0; i < count; i++)
        labels[i] = -1;

    int   **lists = NULL;
    size_t *cnts  = NULL;
    if (clu_graph_build(vectors, count, dim, eps, &lists, &cnts) != AIRY_SUCCESS)
    {
        AIRY_FREE(labels);
        return AIRY_ENOMEM;
    }

    int num_clusters = clu_label(lists, cnts, count, min_pts, labels);
    clu_graph_free(lists, cnts, count);
    if (num_clusters < 0)
    {
        AIRY_FREE(labels);
        return AIRY_ENOMEM;
    }

    float *centroids = NULL;
    if (num_clusters > 0 && out_centroids)
    {
        centroids = clu_centroids(vectors, count, dim, labels, num_clusters);
        if (!centroids)
        {
            AIRY_FREE(labels);
            return AIRY_ENOMEM;
        }
    }

    clu_audit(vectors, count, dim, labels, centroids, num_clusters, min_pts);

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AIRY_SUCCESS;
#endif
}
