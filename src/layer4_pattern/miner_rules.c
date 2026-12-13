/**
 * @file miner_rules.c
 * @brief 模式挖掘器：按聚类生成模式规则
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：从 806 行 miner.c 迁出的规则生成单元。函数体逐行搬运，未改语义；
 * 原静态函数 generate_rules_for_clusters 去 static 并改名为 mr_miner_rule。
 */

#include "miner_internal.h"

/**
 * @brief 为每个聚类生成规则
 */
airy_err_t mr_miner_rule(airy_mr_l4_t *miner,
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
