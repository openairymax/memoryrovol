/**
 * @file persistence_feature.c
 * @brief L4 模式层持久性计算器：特征收集、质量评分与显著性排序
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "persistence.h"

#include "layer4_internal.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"

#include <math.h>

#ifdef HAVE_RIPSER
    #include <ripser.h>

static void ripser_callback(double birth, double death, int dim, void *user)
{
    feature_collector_t *col = (feature_collector_t *) user;
    collector_add(col, dim, birth, death);
}
#endif

/**
 * @brief 向特征收集器添加一个持久化特征点（birth-death 对）
 *
 * @param col 特征收集器指针
 * @param dim 拓扑维度
 * @param birth 出生时间
 * @param death 死亡时间（持久化特征 death > birth）
 */
void collector_add(feature_collector_t *col, int dim, double birth, double death)
{
    if (!col || dim < 0 || death <= birth)
        return;

    if (col->count >= col->capacity)
    {
        size_t                          new_cap      = col->capacity == 0 ? 16 : col->capacity * 2;
        airy_mr_persistence_feature_t **new_features = (airy_mr_persistence_feature_t **) AIRY_REALLOC(
            col->features, new_cap * sizeof(airy_mr_persistence_feature_t *));
        if (!new_features)
            return;
        col->features = new_features;
        col->capacity = new_cap;
    }

    airy_mr_persistence_feature_t *feat =
        (airy_mr_persistence_feature_t *) AIRY_CALLOC(1, sizeof(airy_mr_persistence_feature_t));
    if (!feat)
        return;

    feat->dimension   = dim;
    feat->birth       = birth;
    feat->death       = death;
    feat->persistence = death - birth;

    col->features[col->count] = feat;
    col->count++;
}

/* === O18: 持久特征质量评分 ===
 *
 * 为每个持久特征计算质量分数，量化其在噪声背景下的显著性。
 *
 * 质量公式:
 *   Q(f) = persistence(f) / noise_threshold × log2(1 + death(f))
 *
 * 其中:
 *   - persistence(f) = death - birth（特征寿命）
 *   - noise_threshold: Tukey's fence 噪声阈值
 *   - log2(1+death): 对数缩放，避免短命特征的假阳性
 *
 * 解释:
 *   Q > 1.0  : 高质量特征，远高于噪声水平
 *   Q ∈ [0.5, 1.0]: 中等质量特征
 *   Q < 0.5  : 低质量特征，可能是噪声残留
 *
 * 参考论文:
 * - "Statistical Topological Data Analysis" (Fasy et al., 2014) */
airy_err_t airy_mr_persistence_score_features(
    airy_mr_persistence_t     *calc,
    const airy_mr_persistence_feature_t **features,
    size_t                                count,
    double                                noise_threshold,
    float                               **out_quality_scores,
    size_t                               *out_count)
{
    if (!calc || !features || !out_quality_scores || !out_count)
        return AIRY_EINVAL;

    if (count == 0 || noise_threshold < 1e-8)
    {
        *out_quality_scores = NULL;
        *out_count         = 0;
        return AIRY_SUCCESS;
    }

    float *scores = (float *)AIRY_MALLOC(count * sizeof(float));
    if (!scores)
        return AIRY_ENOMEM;

    size_t valid_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (!features[i])
        {
            scores[i] = 0.0f;
            continue;
        }

        double pers = features[i]->persistence; /* death - birth */
        double death = features[i]->death;

        /* 核心质量公式 */
        double raw_quality = pers / noise_threshold * log2(1.0 + death);

        /* 饱和截断到 [0, 10] 范围 */
        if (raw_quality < 0.0) raw_quality = 0.0;
        if (raw_quality > 10.0) raw_quality = 10.0;

        scores[i] = (float)raw_quality;
        valid_count++;
    }

    AIRY_LOG_INFO("Persistence feature scoring: %zu/%zu features scored, "
                     "noise_threshold=%.6f, "
                     "quality range [%.4f, %.4f]",
                     valid_count, count, noise_threshold,
                     (double)scores[0], (double)scores[count > 0 ? count - 1 : 0]);

    *out_quality_scores = scores;
    *out_count         = count;
    return AIRY_SUCCESS;
}

/* === O19: 持久特征显著性排序 ===
 *
 * 按质量分数降序排列特征，并过滤低质量特征。
 *
 * 参数:
 *   min_quality: 最低质量阈值（默认 0.5），低于此值的特征被丢弃
 *   top_k: 返回的最大特征数量（0 表示返回全部） */
typedef struct
{
    int   index;
    float score;
} ranked_feature_t;

static int cmp_ranked_desc(const void *a, const void *b)
{
    float sa = ((const ranked_feature_t *)a)->score;
    float sb = ((const ranked_feature_t *)b)->score;
    if (sa > sb) return -1;
    if (sa < sb) return  1;
    return 0;
}

airy_err_t airy_mr_persistence_rank_features(
    const airy_mr_persistence_feature_t **features,
    const float                          *quality_scores,
    size_t                                 count,
    float                                  min_quality,
    uint32_t                               top_k,
    airy_mr_persistence_feature_t      ***out_ranked,
    float                               **out_ranked_scores,
    size_t                               *out_ranked_count)
{
    if (!features || !quality_scores || !out_ranked || !out_ranked_scores || !out_ranked_count)
        return AIRY_EINVAL;

    if (count == 0)
    {
        *out_ranked       = NULL;
        *out_ranked_scores = NULL;
        *out_ranked_count  = 0;
        return AIRY_SUCCESS;
    }

    if (min_quality <= 0.0f) min_quality = 0.5f;
    if (top_k == 0) top_k = (uint32_t)count;

    /* 构建排序条目 */
    ranked_feature_t *ranked = (ranked_feature_t *)AIRY_MALLOC(count * sizeof(ranked_feature_t));
    if (!ranked)
        return AIRY_ENOMEM;

    size_t filtered = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (features[i] && quality_scores[i] >= min_quality)
        {
            ranked[filtered].index = (int)i;
            ranked[filtered].score = quality_scores[i];
            filtered++;
        }
    }

    /* 按质量降序排列 */
    qsort(ranked, filtered, sizeof(ranked_feature_t), cmp_ranked_desc);

    /* 截取 top_k */
    size_t result_count = (filtered < (size_t)top_k) ? filtered : (size_t)top_k;

    airy_mr_persistence_feature_t **result_feats =
        (airy_mr_persistence_feature_t **)AIRY_CALLOC(result_count, sizeof(airy_mr_persistence_feature_t *));
    float *result_scores = (float *)AIRY_MALLOC(result_count * sizeof(float));

    if (!result_feats || !result_scores)
    {
        AIRY_FREE(ranked); AIRY_FREE(result_feats); AIRY_FREE(result_scores);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        result_feats[i]    = (airy_mr_persistence_feature_t *)features[ranked[i].index];
        result_scores[i]   = ranked[i].score;
    }
    AIRY_FREE(ranked);

    *out_ranked        = result_feats;
    *out_ranked_scores = result_scores;
    *out_ranked_count  = result_count;

    AIRY_LOG_INFO("Persistence ranking: %zu -> %zu features (min_q=%.2f, top_k=%u)",
                     count, result_count, (double)min_quality, top_k);
    return AIRY_SUCCESS;
}
