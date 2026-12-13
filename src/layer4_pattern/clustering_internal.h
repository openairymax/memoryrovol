/**
 * @file clustering_internal.h
 * @brief L4 聚类引擎内部类型与单元间契约（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_CLUSTERING_INTERNAL_H
#define AIRY_CLUSTERING_INTERNAL_H

#include "airy_rt.h"
#include "memory_compat.h"

#include <stddef.h>

typedef struct
{
    int   min_cluster_size;
    int   min_samples;
    int   max_clusters;
    float epsilon;
} clustering_params_t;

struct airy_mr_clustering_engine
{
    char                 method[32];
    clustering_params_t *params;
    airy_mr_mutex_t     *lock;
    int                  dim;
};
typedef struct airy_mr_clustering_engine airy_mr_clustering_t;

/* k-distance 图肘部估计：返回按密度曲线拐点确定的 epsilon，失败时沿用 fallback。 */
float clu_auto_eps(const float *vectors, size_t count, int dim, int min_pts, float fallback);

/* 邻域图：单次遍历构建互反邻居表，lists/cnts 由调用方持有并交给 clu_graph_free。 */
airy_err_t clu_graph_build(const float *vectors, size_t count, int dim, float eps, int ***lists,
                           size_t **cnts);
void clu_graph_free(int **lists, size_t *cnts, size_t count);

/* DBSCAN 簇扩展：labels 需预置 -1；返回簇数，失败返回负错误码。 */
int clu_label(int **lists, const size_t *cnts, size_t count, int min_pts, int *labels);

/* 簇质心：返回 num_clusters * dim 的连续数组，失败返回 NULL。 */
float *clu_centroids(const float *vectors, size_t count, int dim, const int *labels,
                     int num_clusters);

/* 聚类质量门禁：最小簇、噪声比例与简化轮廓系数，仅产生日志。 */
void clu_audit(const float *vectors, size_t count, int dim, const int *labels,
               const float *centroids, int num_clusters, int min_pts);

#endif
