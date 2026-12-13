/**
 * @file clustering_quality.c
 * @brief 簇质心计算与聚类质量门禁
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "clustering_internal.h"
#include "layer4_internal.h"

#include <stdlib.h>

#include "memory_compat.h"

#include <math.h>

float *clu_centroids(const float *vectors, size_t count, int dim, const int *labels,
                     int num_clusters)
{
    float *centroids = (float *) AIRY_CALLOC(num_clusters * dim, sizeof(float));
    if (!centroids)
        return NULL;
    int *cluster_counts = (int *) AIRY_CALLOC(num_clusters, sizeof(int));
    if (!cluster_counts)
    {
        AIRY_FREE(centroids);
        return NULL;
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
                centroids[c * dim + d] /= (float)cluster_counts[c];
            }
        }
    }
    AIRY_FREE(cluster_counts);
    return centroids;
}

/* === 编码契约: 聚类质量门禁 === */
void clu_audit(const float *vectors, size_t count, int dim, const int *labels,
               const float *centroids, int num_clusters, int min_pts)
{
    if (num_clusters <= 0)
        return;

    /* 1. 最小簇大小检查 */
    for (int c = 0; c < num_clusters; c++)
    {
        int cluster_size = 0;
        for (size_t i = 0; i < count; i++)
        {
            if (labels[i] == c + 1)
                cluster_size++;
        }
        if (cluster_size < min_pts)
        {
            AIRY_LOG_WARN("Cluster %d size (%d) below min_pts (%d)", c + 1, cluster_size, min_pts);
        }
    }

    /* 2. 噪声比例检查 */
    size_t noise_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (labels[i] <= 0)
            noise_count++;
    }
    float noise_ratio = (float)noise_count / (float)count;
    if (noise_ratio > 0.5f)
    {
        AIRY_LOG_WARN("High noise ratio: %.1f%% (%zu/%zu points)", noise_ratio * 100.0f, noise_count,
                      count);
    }

    /* 3. 轮廓系数（简化版：基于簇内紧密度） */
    if (num_clusters > 1 && centroids)
    {
        float  total_cohesion = 0.0f;
        size_t assigned_count = 0;
        for (size_t i = 0; i < count; i++)
        {
            int cid = labels[i];
            if (cid <= 0 || cid > num_clusters)
                continue;
            const float *pi      = vectors + i * dim;
            const float *cent    = centroids + (cid - 1) * dim;
            float        dist_sq = 0.0f;
            for (int d = 0; d < dim; d++)
            {
                float diff = pi[d] - cent[d];
                dist_sq += diff * diff;
            }
            total_cohesion += sqrtf(dist_sq);
            assigned_count++;
        }

        if (assigned_count > 0)
        {
            float avg_cohesion = total_cohesion / (float)assigned_count;

            /* 计算平均簇间距离 */
            float total_separation = 0.0f;
            int   sep_pairs        = 0;
            for (int ca = 0; ca < num_clusters; ca++)
            {
                for (int cb = ca + 1; cb < num_clusters; cb++)
                {
                    const float *ca_cent = centroids + ca * dim;
                    const float *cb_cent = centroids + cb * dim;
                    float        dist_sq = 0.0f;
                    for (int d = 0; d < dim; d++)
                    {
                        float diff = ca_cent[d] - cb_cent[d];
                        dist_sq += diff * diff;
                    }
                    total_separation += sqrtf(dist_sq);
                    sep_pairs++;
                }
            }

            float avg_separation = sep_pairs > 0 ? total_separation / (float)sep_pairs : 0.0f;
            float silhouette     = 0.0f;
            if (avg_separation + avg_cohesion > 0.0f)
            {
                silhouette = (avg_separation - avg_cohesion) /
                             (avg_separation > avg_cohesion ? avg_separation : avg_cohesion);
            }

            AIRY_LOG_INFO("Clustering quality: silhouette=%.3f, noise=%.1f%%, clusters=%d",
                          (double)silhouette, (double)(noise_ratio * 100.0f), num_clusters);

            if (silhouette < 0.5f && silhouette >= 0.0f)
            {
                AIRY_LOG_WARN("Low silhouette score (%.3f < 0.5), clustering quality may be poor",
                              (double)silhouette);
            }
        }
    }
}
