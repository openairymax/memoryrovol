/**
 * @file miner.c
 * @brief 模式挖掘器（基于持久同调和聚类）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "airy_rt.h"
#include "clustering.h"
#include "layer4_internal.h"
#include "license.h"
#include "logger.h"
#include "persistence.h"
#include "rules.h"
#include "validator.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

#ifndef MINER_DEFAULT_EMBEDDING_DIM
    #define MINER_DEFAULT_EMBEDDING_DIM 384
#endif
#include "platform.h"

#include <math.h>
#include <time.h>
#include <unistd.h>

#ifdef HAVE_RIPSER
    #include <ripser.h>
#endif

#ifdef HAVE_HDBSCAN
    #include <hdbscan/hdbscan.h>
#endif

/* 默认配置 */
#define DEFAULT_MIN_CLUSTER_SIZE 5
#define DEFAULT_PERSISTENCE_THRESHOLD 0.1
#define DEFAULT_MINING_INTERVAL 3600

struct airy_mr_l4_config
{
    int    auto_mining;
    int    mining_interval_sec;
    double min_persistence;
    double persistence_threshold;
    int    min_cluster_size;
    char  *pattern_storage_path;
    char   data_source[128];
};
typedef struct airy_mr_l4_config airy_mr_l4_config_t;

struct airy_mr_layer4_pattern
{
    airy_mr_persistence_t *pers_calc;
    airy_mr_clustering_t      *cluster_engine;
    airy_mr_rule_gen_t         *rule_gen;
    airy_mr_pattern_validator_t      *validator;
    airy_mr_mutex_t                  *lock;
    airy_mr_l4_config_t   manager;
    airy_thread_t                  auto_thread;
    int                               auto_running;
    void                             *data_source_ctx;
    airy_err_t (*get_vectors_func)(void *ctx, float **out_vectors, char ***out_ids, size_t *out_count);
    airy_mr_pattern_t **last_discovered_patterns;
    size_t              last_discovered_count;
};
typedef struct airy_mr_layer4_pattern airy_mr_l4_t;

static void airy_mr_pattern_miner_stop_auto(airy_mr_l4_t *miner);

/* ==================== 内部辅助函数 ==================== */

/**
 * @brief 计算距离矩阵（归一化余弦距离）
 *
 * 先将每个向量L2归一化，再计算1-dot作为余弦距离。
 * 如果不归一化，1-dot不是有效的余弦距离度量。
 */
static float *compute_distance_matrix(const float *vectors, size_t count, size_t dim)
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
static airy_err_t compute_persistence(airy_mr_l4_t        *miner,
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
static airy_err_t perform_clustering(airy_mr_l4_t *miner,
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

/**
 * @brief 为每个聚类生成规�?
 */
static airy_err_t generate_rules_for_clusters(airy_mr_l4_t *miner,
                                                   const float              *vectors,
                                                   const char              **vector_ids,
                                                   size_t                    count,
                                                   const int                *labels,
                                                   int                       num_clusters,
                                                   airy_mr_pattern_t      ***out_patterns,
                                                   size_t                   *out_count)
{

    if (!miner->rule_gen)
        return AIRY_ENOTSUP;

    size_t              dim         = MINER_DEFAULT_EMBEDDING_DIM;
    size_t              pattern_cap = 16;
    size_t              pattern_cnt = 0;
    airy_mr_pattern_t **patterns = NULL;
    SAFE_MALLOC_ARRAY(patterns, pattern_cap, sizeof(airy_mr_pattern_t *));
    if (!patterns)
        return AIRY_ENOMEM;

    for (int c = 0; c < num_clusters; c++)
    {
        // 统计该聚类的大小
        size_t cluster_size = 0;
        for (size_t i = 0; i < count; i++)
        {
            if (labels[i] == c)
                cluster_size++;
        }
        if (cluster_size < (size_t) miner->manager.min_cluster_size)
            continue;

        // 收集该聚类的向量和ID
        float       *cluster_vectors = NULL;
        const char **cluster_ids     = NULL;
        SAFE_MALLOC_ARRAY(cluster_vectors, cluster_size * dim, sizeof(float));
        SAFE_MALLOC_ARRAY(cluster_ids, cluster_size, sizeof(const char *));
        if (!cluster_vectors || !cluster_ids) {
            if (cluster_vectors) AIRY_FREE(cluster_vectors);
            if (cluster_ids) AIRY_FREE(cluster_ids);
            for (size_t k = 0; k < pattern_cnt; k++)
                AIRY_FREE(patterns[k]);
            AIRY_FREE(patterns);
            return AIRY_ENOMEM;
        }
        size_t idx = 0;
        for (size_t i = 0; i < count; i++)
        {
            if (labels[i] == c)
            {
                AIRY_MEMCPY_SAFE(cluster_vectors + idx * dim, vectors + i * dim, dim * sizeof(float), dim * sizeof(float));
                cluster_ids[idx] = vector_ids[i];
                idx++;
            }
        }

        // 生成规则
        char           *rule_json = NULL;
        airy_err_t err =
            airy_mr_rule_gen_from_cluster(miner->rule_gen, cluster_ids, cluster_size, &rule_json);
        if (err == AIRY_SUCCESS && rule_json)
        {
            // 计算聚类中心（可用均值）
            float *centroid = (float *) AIRY_CALLOC(dim, sizeof(float));
            if (centroid)
            {
                for (size_t j = 0; j < cluster_size; j++)
                {
                    const float *v = cluster_vectors + j * dim;
                    for (size_t k = 0; k < dim; k++)
                    {
                        centroid[k] += v[k];
                    }
                }
                /* === S23 FIX: L2归一化聚类中心 ===
             * 未归一化的中心会导致余弦相似度计算不准确。
             * 对均值中心进行L2归一化，确保后续的余弦距离计算基于单位向量。 */
            for (size_t k = 0; k < dim; k++)
                centroid[k] /= (float) cluster_size;
            {
                float norm = 0.0f;
                for (size_t k = 0; k < dim; k++)
                    norm += centroid[k] * centroid[k];
                if (norm > 1e-8f)
                {
                    float inv = 1.0f / sqrtf(norm);
                    for (size_t k = 0; k < dim; k++)
                        centroid[k] *= inv;
                }
            }
            }
            if (!centroid)
            {
                AIRY_FREE(rule_json);
                AIRY_FREE(cluster_vectors);
                AIRY_FREE(cluster_ids);
                continue;
            }
            airy_mr_pattern_t *pat = airy_mr_pattern_create("Auto-mined pattern", rule_json, 0.8f, centroid, dim);
            if (pat)
            {
                if (pattern_cnt >= pattern_cap)
                {
                    pattern_cap *= 2;
                    airy_mr_pattern_t **new_pats =
                        (airy_mr_pattern_t **) AIRY_REALLOC(patterns, pattern_cap * sizeof(airy_mr_pattern_t *));
                    if (!new_pats)
                    {
                        airy_mr_pattern_free(pat);
                        AIRY_FREE(rule_json);
                        AIRY_FREE(cluster_vectors);
                        AIRY_FREE(cluster_ids);
                        AIRY_FREE(centroid);
                        continue;
                    }
                    patterns = new_pats;
                }
                patterns[pattern_cnt++] = pat;
            }
            AIRY_FREE(rule_json);
            if (centroid)
                AIRY_FREE(centroid);
        }
        AIRY_FREE(cluster_vectors);
        AIRY_FREE(cluster_ids);
    }

    *out_patterns = patterns;
    *out_count    = pattern_cnt;
    return AIRY_SUCCESS;
}

/* ==================== 公共接口 ==================== */

airy_err_t airy_mr_pattern_miner_create(const airy_mr_l4_config_t *manager,
                                             airy_mr_l4_t             **out_miner)
{

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;
    if (!out_miner)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_create: NULL output parameter");
        return AIRY_EINVAL;
    }

    airy_mr_l4_t *miner = (airy_mr_l4_t *) AIRY_CALLOC(1, sizeof(airy_mr_l4_t));
    if (!miner)
    {
        AIRY_LOG_ERROR("Failed to allocate pattern miner");
        return AIRY_ENOMEM;
    }

    // 设置配置
    if (manager)
    {
        miner->manager = *manager;
    }
    else
    {
        miner->manager.min_cluster_size      = DEFAULT_MIN_CLUSTER_SIZE;
        miner->manager.persistence_threshold = DEFAULT_PERSISTENCE_THRESHOLD;
        miner->manager.mining_interval_sec   = DEFAULT_MINING_INTERVAL;
        miner->manager.pattern_storage_path  = NULL;
    }

    // 创建子组�?
    airy_err_t err;

    err = airy_mr_persistence_create(NULL, &miner->pers_calc);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create persistence calculator");
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_clustering_create("hdbscan", "{\"min_cluster_size\":5}", &miner->cluster_engine);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create clustering engine");
        airy_mr_persistence_destroy(miner->pers_calc);
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_rule_gen_create(NULL, &miner->rule_gen);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create rule generator");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_pattern_validator_create(NULL, &miner->validator);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create pattern validator");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        airy_mr_rule_gen_destroy(miner->rule_gen);
        AIRY_FREE(miner);
        return err;
    }

    miner->lock = airy_mr_mutex_create();
    if (!miner->lock)
    {
        AIRY_LOG_ERROR("Failed to create mutex");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        airy_mr_rule_gen_destroy(miner->rule_gen);
        airy_mr_pattern_validator_destroy(miner->validator);
        AIRY_FREE(miner);
        return AIRY_ENOMEM;
    }

    *out_miner = miner;
    return AIRY_SUCCESS;
}

void airy_mr_pattern_miner_destroy(airy_mr_l4_t *miner)
{
    if (!miner)
        return;

    airy_mr_pattern_miner_stop_auto(miner);

    airy_mr_mutex_lock(miner->lock);

    if (miner->pers_calc)
        airy_mr_persistence_destroy(miner->pers_calc);
    if (miner->cluster_engine)
        airy_mr_clustering_destroy(miner->cluster_engine);
    if (miner->rule_gen)
        airy_mr_rule_gen_destroy(miner->rule_gen);
    if (miner->validator)
        airy_mr_pattern_validator_destroy(miner->validator);

    if (miner->last_discovered_patterns)
    {
        for (size_t i = 0; i < miner->last_discovered_count; i++)
        {
            airy_mr_pattern_free(miner->last_discovered_patterns[i]);
        }
        AIRY_FREE(miner->last_discovered_patterns);
    }
    if (miner->manager.pattern_storage_path)
        AIRY_FREE(miner->manager.pattern_storage_path);

    airy_mr_mutex_unlock(miner->lock);
    airy_mr_mutex_free(miner->lock);
    AIRY_FREE(miner);
}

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
    float *distance_matrix = compute_distance_matrix(vectors, count, dim);
    if (!distance_matrix)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_mine: failed to compute distance matrix (count=%zu, dim=%zu)", count, dim);
        airy_mr_mutex_unlock(miner->lock);
        return AIRY_ENOMEM;
    }

    // 2. 计算持久特征（用于聚类稳定性过滤）
    airy_mr_persistence_feature_t **features      = NULL;
    size_t                          feature_count = 0;
    compute_persistence(miner, distance_matrix, count, &features, &feature_count);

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
    airy_err_t err          = perform_clustering(miner, vectors, count, &labels, &centroids, &num_clusters);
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
        generate_rules_for_clusters(miner, vectors, vector_ids, count, labels, num_clusters, &patterns, &pattern_count);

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

/* ==================== 自动挖掘线程 ==================== */

static void *auto_miner_thread_func(void *arg)
{
    airy_mr_l4_t *miner = (airy_mr_l4_t *) arg;

    while (miner->auto_running)
    {
        // 等待配置的间�?
        sleep(miner->manager.mining_interval_sec);

        if (!miner->auto_running)
            break;

        // 需要获取向量数�?
        if (!miner->get_vectors_func)
        {
            AIRY_LOG_WARN("No vector source set for auto mining");
            continue;
        }

        float          *vectors = NULL;
        char          **ids     = NULL;
        size_t          count   = 0;
        airy_err_t err     = miner->get_vectors_func(miner->data_source_ctx, &vectors, &ids, &count);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_ERROR("Failed to get vectors for auto mining");
            continue;
        }

        if (count == 0)
        {
            if (vectors)
                AIRY_FREE(vectors);
            if (ids)
            {
                for (size_t i = 0; i < count; i++)
                    AIRY_FREE(ids[i]);
                AIRY_FREE(ids);
            }
            continue;
        }

        airy_mr_pattern_t **patterns      = NULL;
        size_t              pattern_count = 0;
        err = airy_mr_pattern_miner_mine(miner, vectors, (const char **) ids, count, &patterns, &pattern_count);
        if (err == AIRY_SUCCESS && pattern_count > 0)
        {
            AIRY_LOG_INFO("Auto mining discovered %zu patterns", pattern_count);
            airy_mr_mutex_lock(miner->lock);
            if (miner->last_discovered_patterns)
            {
                airy_mr_patterns_free(miner->last_discovered_patterns, miner->last_discovered_count);
            }
            miner->last_discovered_patterns = patterns;
            miner->last_discovered_count    = pattern_count;
            airy_mr_mutex_unlock(miner->lock);
        }

        AIRY_FREE(vectors);
        for (size_t i = 0; i < count; i++)
            AIRY_FREE(ids[i]);
        AIRY_FREE(ids);
    }
    return NULL;
}

airy_err_t airy_mr_pattern_miner_start_auto(airy_mr_l4_t *miner)
{
    if (!miner)
        return AIRY_EINVAL;
    if (miner->manager.mining_interval_sec == 0)
    {
        AIRY_LOG_WARN("Auto mining interval is 0, not starting thread");
        return AIRY_SUCCESS;
    }
    if (miner->auto_running)
        return AIRY_SUCCESS;

    miner->auto_running = 1;
    if (airy_thread_create(&miner->auto_thread, auto_miner_thread_func, miner) != 0)
    {
        miner->auto_running = 0;
        AIRY_LOG_ERROR("Failed to create auto mining thread");
        return AIRY_ENOMEM;
    }
    return AIRY_SUCCESS;
}

void airy_mr_pattern_miner_stop_auto(airy_mr_l4_t *miner)
{
    if (!miner || !miner->auto_running)
        return;
    miner->auto_running = 0;
    airy_thread_join(miner->auto_thread, NULL);
}

/* ==================== 设置数据源回�?==================== */

void airy_mr_pattern_miner_set_data_source(airy_mr_l4_t *miner,
                                           void                     *ctx,
                                           airy_err_t (*get_vectors)(void *, float **, char ***, size_t *))
{

    if (!miner)
        return;
    airy_mr_mutex_lock(miner->lock);
    miner->data_source_ctx  = ctx;
    miner->get_vectors_func = get_vectors;
    airy_mr_mutex_unlock(miner->lock);
}
