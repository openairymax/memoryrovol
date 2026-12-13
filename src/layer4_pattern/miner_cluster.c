/**
 * @file miner_cluster.c
 * @brief 模式挖掘器：距离矩阵、持久同调与聚类三步原语
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：从 806 行 miner.c 迁出的三步计算原语。函数体逐行搬运，未改语义；
 * 三个辅助函数去 static 以便 miner_mine.c 调用。
 */

#include "miner_internal.h"

/**
 * @brief 计算距离矩阵（归一化余弦距离）
 *
 * 先将每个向量L2归一化，再计算1-dot作为余弦距离。
 * 如果不归一化，1-dot不是有效的余弦距离度量。
 */
float *mr_miner_dist(const float *vectors, size_t count, size_t dim)
{
    if (count == 0)
        return NULL;
    if (count > 10000)
        return NULL;
    if (count > SIZE_MAX / count)
        return NULL;
    size_t matrix_size = count * count;
    float *dist = (float *) airy_mr_malloc_array(matrix_size, sizeof(float));
    if (!dist)
        return NULL;

    /* === A6 FIX: 先L2归一化所有向量 === */
    float *normalized = (float *) airy_mr_malloc_array(count * dim, sizeof(float));
    if (!normalized)
    {
        AIRY_FREE(dist);
        return NULL;
    }
    for (size_t i = 0; i < count; i++)
    {
        const float *vi = vectors + i * dim;
        float        norm = 0.0f;
        for (size_t k = 0; k < dim; k++)
            norm += vi[k] * vi[k];
        norm = sqrtf(norm);
        float *ni = normalized + i * dim;
        if (norm > 1e-8f)
        {
            float inv = 1.0f / norm;
            for (size_t k = 0; k < dim; k++)
                ni[k] = vi[k] * inv;
        }
        else
        {
            AIRY_MEMSET(ni, 0, dim * sizeof(float));
        }
    }

    for (size_t i = 0; i < count; i++)
    {
        dist[i * count + i] = 0.0f;
        for (size_t j = i + 1; j < count; j++)
        {
            float       dot = 0.0f;
            const float *ni = normalized + i * dim;
            const float *nj = normalized + j * dim;
            for (size_t k = 0; k < dim; k++)
            {
                dot += ni[k] * nj[k];
            }
            float d             = 1.0f - dot; // 归一化后1-dot = 余弦距离
            dist[i * count + j] = d;
            dist[j * count + i] = d;
        }
    }
    AIRY_FREE(normalized);
    return dist;
}

/**
 * @brief 执行持久同调计算
 */
airy_err_t mr_miner_pers(airy_mr_l4_t        *miner,
                         const float                     *distance_matrix,
                         size_t                           count,
                         airy_mr_persistence_feature_t ***out_features,
                         size_t                          *out_count)
{

    if (!miner->pers_calc)
        return AIRY_ENOTSUP;
    return airy_mr_persistence_compute(miner->pers_calc, distance_matrix, count, out_features, out_count);
}

/**
 * @brief 执行聚类
 */
airy_err_t mr_miner_clu(airy_mr_l4_t *miner,
                        const float              *vectors,
                        size_t                    count,
                        int                     **out_labels,
                        float                   **out_centroids,
                        int                      *out_num_clusters)
{

    if (!miner->cluster_engine)
        return AIRY_ENOTSUP;
    return airy_mr_clustering_cluster(
        miner->cluster_engine, vectors, count, out_labels, out_centroids, out_num_clusters);
}
