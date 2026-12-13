/**
 * @file miner_mine.c
 * @brief 模式挖掘器：单次挖掘流水线（距离矩阵 → 持久同调 → 聚类 → 规则）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：从 806 行 miner.c 迁出的挖掘主流程。函数体逐行搬运，未改语义；
 * 只把四个原静态辅助函数的调用改为跨单元命名（mr_miner_*）。
 */

#include "miner_internal.h"

airy_err_t airy_mr_pattern_miner_mine(airy_mr_l4_t *miner,
                                           const float              *vectors,
                                           const char              **vector_ids,
                                           size_t                    count,
                                           airy_mr_pattern_t      ***out_patterns,
                                           size_t                   *out_count)
{

    if (!miner || !vectors || !vector_ids || count == 0 || !out_patterns || !out_count)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_mine: NULL/empty parameter (miner=%p, vectors=%p, vector_ids=%p, count=%zu, out_patterns=%p, out_count=%p)",
                          (void*)miner, (void*)vectors, (void*)vector_ids, count, (void*)out_patterns, (void*)out_count);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(miner->lock);

    /* === FIX S30: 保存原始 min_cluster_size，函数结束前恢复 === */
    const int saved_min_cluster_size = miner->manager.min_cluster_size;

    // 1. 计算距离矩阵
    size_t dim             = MINER_DEFAULT_EMBEDDING_DIM;
    float *distance_matrix = mr_miner_dist(vectors, count, dim);
    if (!distance_matrix)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_mine: failed to compute distance matrix (count=%zu, dim=%zu)", count, dim);
        airy_mr_mutex_unlock(miner->lock);
        return AIRY_ENOMEM;
    }

    // 2. 计算持久特征（用于聚类稳定性过滤）
    airy_mr_persistence_feature_t **features      = NULL;
    size_t                          feature_count = 0;
    mr_miner_pers(miner, distance_matrix, count, &features, &feature_count);

    /* === S1 FIX: 利用PH特征计算每个数据点的稳定性分数 ===
     * 为每个数据点计算拓扑稳定性：统计该点参与的高持久特征数
     * 高稳定性点更可能是真实的聚类成员，低稳定性点可能是噪声
     */
    float *point_stability = NULL;
    if (features && feature_count > 0)
    {
        point_stability = (float *) AIRY_CALLOC(count, sizeof(float));
        if (point_stability)
        {
            /* 计算持久值的均值作为参考阈值 */
            double sum_persistence = 0.0;
            for (size_t f = 0; f < feature_count; f++)
            {
                sum_persistence += features[f]->persistence;
            }
            double mean_persistence = feature_count > 0 ? sum_persistence / feature_count : 0.0;

            /* === O7: 持久性稳定性评分 —— 基于距离的启发式近似 ===
             * 注意: 此方法不是精确的特征成员追踪。它使用距离阈值
             * (dist <= feature.death) 作为启发式来近似点对特征参与度。
             *
             * 复杂度优化: 原 O(f * n²) → O(n² log f)
             * 数学等价: sum_{f} [dist<=death_f] * pers_f
             *         = 对每组 (p,q), sum_{f: death_f >= dist} pers_f
             *         = total_pers - prefix_sum[idx-1] (交换求和次序)
             * 步骤: (1) death升序排列 (2) pers前缀和 (3) 二分查找 */
            {
                AIRY_LOG_INFO("O7 stability: %zu features, %zu points, estimating O(%.0f) complexity",
                                 feature_count, count, (double)count * count * log2((double)feature_count));

                typedef struct { double death; double persistence; } sf_t;
                sf_t *sorted = (sf_t *) AIRY_MALLOC(feature_count * sizeof(sf_t));
                if (sorted)
                {
                    for (size_t f = 0; f < feature_count; f++)
                    {
                        sorted[f].death       = features[f]->death;
                        sorted[f].persistence = features[f]->persistence;
                    }
                    /* 插入排序 —— feature_count 通常较小 (< 100) */
                    for (size_t i = 1; i < feature_count; i++)
                    {
                        sf_t key = sorted[i];
                        size_t j = i;
                        while (j > 0 && sorted[j - 1].death > key.death)
                            { sorted[j] = sorted[j - 1]; j--; }
                        sorted[j] = key;
                    }

                    AIRY_LOG_DEBUG("O7 sorted features: death range [%.4f, %.4f], "
                                      "persistence range [%.4f, %.4f]",
                                      sorted[0].death,
                                      sorted[feature_count - 1].death,
                                      sorted[0].persistence,
                                      sorted[feature_count - 1].persistence);

                    double *pref = (double *) AIRY_MALLOC(feature_count * sizeof(double));
                    if (pref)
                    {
                        double run = 0.0;
                        for (size_t f = 0; f < feature_count; f++)
                            { run += sorted[f].persistence; pref[f] = run; }
                        double total_pers = pref[feature_count - 1];

                        AIRY_LOG_DEBUG("O7 prefix sum: total_persistence=%.6f, "
                                          "first_half_sum=%.6f, second_half_sum=%.6f",
                                          total_pers,
                                          feature_count >= 2 ? pref[feature_count / 2 - 1] : 0.0,
                                          feature_count >= 2 ? total_pers - pref[feature_count / 2 - 1] : total_pers);

                        /* 采样日志: 记录二分查找过程 (最多采样 3 对点) */
                        size_t sample_count = 0;

                        for (size_t p = 0; p < count; p++)
                        {
                            for (size_t q = p + 1; q < count; q++)
                            {
                                double dval = (double) distance_matrix[p * count + q];
                                size_t lo = 0, hi = feature_count;
                                while (lo < hi)
                                {
                                    size_t mid = lo + (hi - lo) / 2;
                                    if (sorted[mid].death < dval)
                                        lo = mid + 1;
                                    else
                                        hi = mid;
                                }
                                if (lo < feature_count)
                                {
                                    double contrib = total_pers;
                                    if (lo > 0) contrib -= pref[lo - 1];
                                    point_stability[p] += (float) contrib;
                                    point_stability[q] += (float) contrib;

                                    /* 前3对点输出详细二分查找日志 */
                                    if (sample_count < 3)
                                    {
                                        AIRY_LOG_DEBUG("O7 binary_search[%zu]: "
                                            "dist(p=%zu,q=%zu)=%.6f, "
                                            "idx=%zu (death=%.4f, %zu/%zu features matched), "
                                            "prefix[idx-1]=%.6f, total=%.6f, contrib=%.6f, "
                                            "stability[%zu]=%.6f, stability[%zu]=%.6f",
                                            sample_count, p, q, dval,
                                            lo, sorted[lo].death, feature_count - lo, feature_count,
                                            lo > 0 ? pref[lo - 1] : 0.0, total_pers, contrib,
                                            p, (double)point_stability[p],
                                            q, (double)point_stability[q]);
                                        sample_count++;
                                    }
                                }
                            }
                        }

                        AIRY_LOG_DEBUG("O7 completed: %zu pairs processed, %zu binary searches logged",
                                          count * (count - 1) / 2, sample_count);

                        AIRY_FREE(pref);
                        pref = NULL;
                    }
                    AIRY_FREE(sorted);
                    sorted = NULL;
                }
            }
            /* 归一化稳定性分数到 [0,1] */
            float max_stab = 0.0f;
            for (size_t p = 0; p < count; p++)
            {
                if (point_stability[p] > max_stab)
                    max_stab = point_stability[p];
            }
            if (max_stab > 0.0f)
            {
                for (size_t p = 0; p < count; p++)
                {
                    point_stability[p] /= max_stab;
                }
            }

            /* === FIX S30: 自适应调整 min_cluster_size ===
             * 当持久特征较强时降低聚类要求（允许更小的簇被视为有意义）。
             * 注意: mean_persistence 高意味着数据拓扑结构清晰，
             * 因此 threshold/mean < 1，减小 min_cluster_size 是合理的。
             * 原始值已在函数入口处保存，将在解锁前恢复。 */
            if (mean_persistence > 0.0 && miner->manager.min_cluster_size > 1)
            {
                size_t adjusted = (size_t)(miner->manager.min_cluster_size
                    * (miner->manager.persistence_threshold / mean_persistence));
                if (adjusted < 1) adjusted = 1;
                miner->manager.min_cluster_size = (int) adjusted;
            }
        }
    }

    if (features)
    {
        airy_mr_persistence_features_free(features, feature_count);
    }
    AIRY_FREE(distance_matrix);

    // 3. 执行聚类
    int            *labels       = NULL;
    float          *centroids    = NULL;
    int             num_clusters = 0;
    airy_err_t err          = mr_miner_clu(miner, vectors, count, &labels, &centroids, &num_clusters);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_mine: clustering failed (error=%d, count=%zu)", err, count);
        if (point_stability) AIRY_FREE(point_stability);
        /* FIX S30: 恢复原始 min_cluster_size */
        miner->manager.min_cluster_size = saved_min_cluster_size;
        airy_mr_mutex_unlock(miner->lock);
        return err;
    }

    /* === S1 FIX: 用稳定性分数过滤低质量聚类成员 === */
    if (point_stability && labels && num_clusters > 0)
    {
        for (size_t p = 0; p < count; p++)
        {
            if (point_stability[p] < 0.2f)
            {
                labels[p] = -1; /* 标记为噪声 */
            }
        }
    }
    if (point_stability) AIRY_FREE(point_stability);

    // 4. 生成规则
    airy_mr_pattern_t **patterns      = NULL;
    size_t              pattern_count = 0;
    err =
        mr_miner_rule(miner, vectors, vector_ids, count, labels, num_clusters, &patterns, &pattern_count);

    AIRY_FREE(labels);
    labels = NULL;
    if (centroids)
        AIRY_FREE(centroids);
    centroids = NULL;

    /* FIX S30: 恢复原始 min_cluster_size */
    miner->manager.min_cluster_size = saved_min_cluster_size;
    airy_mr_mutex_unlock(miner->lock);

    if (err != AIRY_SUCCESS)
    {
        if (patterns)
        {
            for (size_t i = 0; i < pattern_count; i++)
                airy_mr_pattern_free(patterns[i]);
            AIRY_FREE(patterns);
        }
        return err;
    }

    *out_patterns = patterns;
    *out_count    = pattern_count;
    return AIRY_SUCCESS;
}
