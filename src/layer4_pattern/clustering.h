/**
 * @file clustering.h
 * @brief L4 聚类引擎接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_CLUSTERING_H
#define AIRY_CLUSTERING_H

#include "layer4_pattern.h"
#include "memory_compat.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct airy_mr_clustering_engine
    {
        char             method[32];
        void            *params;
        airy_mr_mutex_t *lock;
    };
    typedef struct airy_mr_clustering_engine airy_mr_clustering_t;

    airy_err_t airy_mr_clustering_create(const char                   *method,
                                                     const char                   *manager,
                                                     airy_mr_clustering_t **out_engine);

    void airy_mr_clustering_destroy(airy_mr_clustering_t *engine);

    airy_err_t airy_mr_clustering_cluster(airy_mr_clustering_t *engine,
                                                      const float                 *vectors,
                                                      size_t                       count,
                                                      int                        **out_labels,
                                                      float                      **out_centroids,
                                                      int                         *out_num_clusters);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_CLUSTERING_H */
