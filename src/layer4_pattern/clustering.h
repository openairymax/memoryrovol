/**
 * @file clustering.h
 * @brief L4 聚类引擎接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_CLUSTERING_H
#define AGENTRT_CLUSTERING_H

#include "layer4_pattern.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct agentrt_clustering_engine
    {
        char             method[32];
        void            *params;
        agentrt_mutex_t *lock;
    };
    typedef struct agentrt_clustering_engine agentrt_clustering_engine_t;

    agentrt_error_t agentrt_clustering_engine_create(const char                   *method,
                                                     const char                   *manager,
                                                     agentrt_clustering_engine_t **out_engine);

    void agentrt_clustering_engine_destroy(agentrt_clustering_engine_t *engine);

    agentrt_error_t agentrt_clustering_engine_cluster(agentrt_clustering_engine_t *engine,
                                                      const float                 *vectors,
                                                      size_t                       count,
                                                      int                        **out_labels,
                                                      float                      **out_centroids,
                                                      int                         *out_num_clusters);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_CLUSTERING_H */
