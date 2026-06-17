/**
 * @file persistence.c
 * @brief L4 模式层持久性计算器（基于Ripser�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "persistence.h"

#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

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
        agentos_persistence_feature_t **new_features = (agentos_persistence_feature_t **) AGENTOS_REALLOC(
            col->features, new_cap * sizeof(agentos_persistence_feature_t *));
        if (!new_features)
            return;
        col->features = new_features;
        col->capacity = new_cap;
    }

    agentos_persistence_feature_t *feat =
        (agentos_persistence_feature_t *) AGENTOS_CALLOC(1, sizeof(agentos_persistence_feature_t));
    if (!feat)
        return;

    feat->dimension   = dim;
    feat->birth       = birth;
    feat->death       = death;
    feat->persistence = death - birth;

    col->features[col->count] = feat;
    col->count++;
}

agentos_error_t agentos_persistence_calculator_create(const void *manager, agentos_persistence_calculator_t **out_calc)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (!out_calc)
        return AGENTOS_EINVAL;
    agentos_persistence_calculator_t *calc =
        (agentos_persistence_calculator_t *) AGENTOS_CALLOC(1, sizeof(agentos_persistence_calculator_t));
    if (!calc)
        return AGENTOS_ENOMEM;

    calc->noise_factor = 3.0;
    calc->max_dim      = 2;
    calc->lock         = agentos_mutex_create();
    if (!calc->lock)
    {
        AGENTOS_FREE(calc);
        return AGENTOS_ENOMEM;
    }

    *out_calc = calc;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_calculator_destroy(agentos_persistence_calculator_t *calc)
{
    if (!calc)
        return;
    if (calc->lock)
        agentos_mutex_destroy(calc->lock);
    AGENTOS_FREE(calc);
}

double agentos_persistence_noise_threshold(agentos_persistence_calculator_t *calc,
                                           const float *distances,
                                           size_t count);

/**
 * @brief Union-Find data structure for 0D persistence computation
 */
typedef struct
{
    int    parent;
    int    rank;
    float  birth_distance;
} uf_node_t;

static int uf_find(uf_node_t *uf, int x)
{
    while (uf[x].parent != x)
    {
        uf[x].parent = uf[uf[x].parent].parent;
        x            = uf[x].parent;
    }
    return x;
}

static void uf_union(uf_node_t *uf, int a, int b, float merge_dist,
                     agentos_persistence_feature_t ***out_features,
                     size_t *out_count, size_t *capacity)
{
    int ra = uf_find(uf, a);
    int rb = uf_find(uf, b);
    if (ra == rb)
        return;

    if (uf[ra].rank < uf[rb].rank)
    {
        int tmp = ra;
        ra      = rb;
        rb      = tmp;
    }

    uf[rb].parent = ra;
    if (uf[ra].rank == uf[rb].rank)
        uf[ra].rank++;

    if (*out_count >= *capacity)
    {
        size_t new_cap = (*capacity == 0) ? 16 : (*capacity) * 2;
        agentos_persistence_feature_t **new_features =
            (agentos_persistence_feature_t **)AGENTOS_REALLOC(
                *out_features, new_cap * sizeof(agentos_persistence_feature_t *));
        if (!new_features)
            return;
        *out_features = new_features;
        *capacity     = new_cap;
    }

    agentos_persistence_feature_t *feat =
        (agentos_persistence_feature_t *)AGENTOS_CALLOC(1, sizeof(agentos_persistence_feature_t));
    if (!feat)
        return;

    feat->dimension   = 0;
    feat->birth       = 0.0;
    feat->death       = (double)merge_dist;
    feat->persistence = feat->death - feat->birth;

    (*out_features)[*out_count] = feat;
    (*out_count)++;
}

typedef struct
{
    int   i;
    int   j;
    float dist;
} edge_t;

static int edge_compare(const void *a, const void *b)
{
    const edge_t *ea = (const edge_t *)a;
    const edge_t *eb = (const edge_t *)b;
    if (ea->dist < eb->dist)
        return -1;
    if (ea->dist > eb->dist)
        return 1;
    return 0;
}

agentos_error_t agentos_persistence_calculator_compute(agentos_persistence_calculator_t *calc,
                                                       const float                     *distance_matrix,
                                                       size_t                           count,
                                                       agentos_persistence_feature_t  ***out_features,
                                                       size_t                           *out_count)
{
    if (!calc || !distance_matrix || count < 2 || !out_features || !out_count)
        return AGENTOS_EINVAL;

    size_t num_edges = (count * (count - 1)) / 2;
    if (num_edges == 0)
    {
        *out_features = NULL;
        *out_count    = 0;
        return AGENTOS_SUCCESS;
    }

    edge_t *edges = NULL;
    SAFE_MALLOC_ARRAY(edges, num_edges, sizeof(edge_t));

    size_t e = 0;
    for (size_t i = 0; i < count; i++)
    {
        for (size_t j = i + 1; j < count; j++)
        {
            edges[e].i    = (int)i;
            edges[e].j    = (int)j;
            edges[e].dist = distance_matrix[i * count + j];
            e++;
        }
    }

    qsort(edges, num_edges, sizeof(edge_t), edge_compare);

    uf_node_t *uf = NULL;
    SAFE_MALLOC_ARRAY(uf, count, sizeof(uf_node_t));

    for (size_t i = 0; i < count; i++)
    {
        uf[i].parent        = (int)i;
        uf[i].rank          = 0;
        uf[i].birth_distance = 0.0f;
    }

    agentos_persistence_feature_t **features = NULL;
    size_t                          feat_count  = 0;
    size_t                          feat_capacity = 0;

    /* === O2: 基于已排序边的鲁棒噪声阈值 ===
     * 使用四分位距 (IQR) 替代均值+标准差，对离群值鲁棒。
     * Tukey's fence: noise = Q3 + noise_factor * IQR
     * 由于 edges 已按 dist 升序排列，Q1, Q3 可直接索引获取。
     * 消除了原先的 O(n) 内存分配和 O(n) 均值/std 扫描。 */

    AGENTOS_LOG_INFO("Persistence compute: %zu points, %zu edges, noise_factor=%.2f",
                     count, num_edges, (double)calc->noise_factor);

    double noise;
    size_t est_edges = 0;
    {
        size_t q1_idx = num_edges / 4;
        size_t q3_idx = (3 * num_edges) / 4;
        if (q1_idx >= num_edges) q1_idx = 0;
        if (q3_idx >= num_edges) q3_idx = num_edges - 1;

        double q1 = (double)edges[q1_idx].dist;
        double q3 = (double)edges[q3_idx].dist;
        double iqr = q3 - q1;

        /* noise = Q3 + noise_factor * IQR，当 IQR=0 时使用绝对回退值 */
        if (iqr > 1e-8)
        {
            noise = q3 + calc->noise_factor * iqr;
        }
        else
        {
            /* 所有距离几乎相同：使用最大距离的 80% 作为阈值 */
            noise = (double)edges[num_edges - 1].dist * 0.8;
        }
        if (noise < 0.01)
            noise = 0.1; /* 绝对下界 */

        AGENTOS_LOG_INFO("Persistence IQR stats: Q1=%.6f, Q3=%.6f, IQR=%.6f, noise_threshold=%.6f "
                         "(min_dist=%.6f, max_dist=%.6f)",
                         q1, q3, iqr, noise,
                         (double)edges[0].dist,
                         (double)edges[num_edges - 1].dist);

        /* 预估: 有多少边在噪声阈值内 */
        for (size_t k = 0; k < num_edges && (double)edges[k].dist <= noise; k++)
            est_edges++;
        AGENTOS_LOG_INFO("Persistence filtering: ~%zu/%zu edges (%.1f%%) within noise threshold",
                         est_edges, num_edges,
                         num_edges > 0 ? 100.0 * (double)est_edges / (double)num_edges : 0.0);
    }

    /* === S31 FIX: 每步合并日志记录 ===
     * 记录 Union-Find 合并过程中距离阈值与特征数量的变化，
     * 用于观察 noise_factor 修复前后的行为差异。
     * est_edges 已在上面通过一次遍历计算，在此复用。 */
    size_t edges_processed  = 0;
    size_t merges_performed = 0;

    size_t edge_milestones[4] = {0};
    if (est_edges > 0)
    {
        edge_milestones[0] = est_edges / 4;
        edge_milestones[1] = est_edges / 2;
        edge_milestones[2] = (3 * est_edges) / 4;
        edge_milestones[3] = est_edges;
    }

    /* 前5条边输出详细日志 */
    size_t verbose_count = (num_edges > 5) ? 5 : num_edges;

    for (size_t k = 0; k < num_edges; k++)
    {
        float merge_dist = edges[k].dist;
        /* === FIX S31: noise 已在上面通过 Tukey's fence 包含 noise_factor ===
         * 原: if ((double)merge_dist > noise * calc->noise_factor)
         * 导致 noise_factor 被双重应用，阈值膨胀约 3 倍，过滤过度。
         * noise = Q3 + noise_factor * IQR 已在上面计算完成。 */
        if ((double)merge_dist > noise)
        {
            AGENTOS_LOG_INFO("Persistence loop break: merge_dist=%.6f > noise=%.6f, "
                             "edges_processed=%zu, merges=%zu, features=%zu",
                             (double)merge_dist, noise,
                             edges_processed, merges_performed, feat_count);
            break;
        }

        size_t feat_before = feat_count;
        uf_union(uf, edges[k].i, edges[k].j, merge_dist,
                 &features, &feat_count, &feat_capacity);
        edges_processed++;

        if (feat_count > feat_before)
            merges_performed++;

        /* 前5条边输出详细合并日志 */
        if (k < verbose_count)
        {
            AGENTOS_LOG_DEBUG("Persistence merge[%zu]: i=%d j=%d dist=%.6f "
                              "(noise=%.6f, residual=%.6f), "
                              "features: %zu -> %zu (%s)",
                              k, edges[k].i, edges[k].j, (double)merge_dist,
                              noise, noise - (double)merge_dist,
                              feat_before, feat_count,
                              feat_count > feat_before ? "NEW" : "dup");
        }

        /* 里程碑报告: 进度百分比 + 特征统计 */
        for (int m = 0; m < 4; m++)
        {
            if (edges_processed >= edge_milestones[m] &&
                edges_processed - 1 < edge_milestones[m])
            {
                AGENTOS_LOG_INFO("Persistence progress %zu%%: edge %zu/%zu (dist=%.6f), "
                                 "features=%zu, merges=%zu, merge_rate=%.1f%%",
                                 (size_t)(25 * (m + 1)), edges_processed, est_edges,
                                 (double)merge_dist, feat_count, merges_performed,
                                 edges_processed > 0
                                     ? 100.0 * (double)merges_performed / (double)edges_processed
                                     : 0.0);
                break;
            }
        }

        /* 每 1000 条边报告一次 (避免日志爆炸) */
        if (edges_processed % 1000 == 0 && k >= verbose_count)
        {
            AGENTOS_LOG_DEBUG("Persistence intermediate: edge=%zu, dist=%.6f, "
                              "features=%zu, merges=%zu",
                              edges_processed, (double)merge_dist,
                              feat_count, merges_performed);
        }
    }

    /* === 最终摘要 === */
    {
        double max_death = 0.0, sum_pers = 0.0;
        for (size_t f = 0; f < feat_count; f++)
        {
            if (features[f]->death > max_death)
                max_death = features[f]->death;
            sum_pers += features[f]->persistence;
        }
        double mean_pers = feat_count > 0 ? sum_pers / (double)feat_count : 0.0;

        AGENTOS_LOG_INFO("Persistence summary: %zu features generated from %zu edges (%zu merges), "
                         "merge_rate=%.1f%%, max_death=%.6f, mean_pers=%.6f",
                         feat_count, edges_processed, merges_performed,
                         edges_processed > 0
                             ? 100.0 * (double)merges_performed / (double)edges_processed
                             : 0.0,
                         max_death, mean_pers);
    }

    AGENTOS_FREE(edges);
    AGENTOS_FREE(uf);

    *out_features = features;
    *out_count    = feat_count;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_features_free(agentos_persistence_feature_t **features, size_t count)
{

    if (!features)
        return;
    for (size_t i = 0; i < count; i++)
        AGENTOS_FREE(features[i]);
    AGENTOS_FREE(features);
}

agentos_error_t agentos_persistence_set_noise_factor(agentos_persistence_calculator_t *calc, double noise_factor)
{
    if (!calc)
        return AGENTOS_EINVAL;
    if (noise_factor < 0.1 || noise_factor > 10.0)
        return AGENTOS_EINVAL;
    calc->noise_factor = noise_factor;
    AGENTOS_LOG_INFO("Persistence noise_factor updated: %.2f", noise_factor);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_persistence_get_noise_factor(agentos_persistence_calculator_t *calc, double *out_noise_factor)
{
    if (!calc || !out_noise_factor)
        return AGENTOS_EINVAL;
    *out_noise_factor = calc->noise_factor;
    return AGENTOS_SUCCESS;
}

double agentos_persistence_noise_threshold(agentos_persistence_calculator_t *calc, const float *distances, size_t count)
{

    if (!calc || !distances || count == 0)
        return 0.1;

    double sum = 0;
    for (size_t i = 0; i < count; i++)
        sum += distances[i];
    double mean = sum / count;
    double var  = 0;
    for (size_t i = 0; i < count; i++)
        var += (distances[i] - mean) * (distances[i] - mean);
    double std = sqrt(var / count);
    return mean + calc->noise_factor * std;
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
agentos_error_t agentos_persistence_score_features(
    agentos_persistence_calculator_t     *calc,
    const agentos_persistence_feature_t **features,
    size_t                                count,
    double                                noise_threshold,
    float                               **out_quality_scores,
    size_t                               *out_count)
{
    if (!calc || !features || !out_quality_scores || !out_count)
        return AGENTOS_EINVAL;

    if (count == 0 || noise_threshold < 1e-8)
    {
        *out_quality_scores = NULL;
        *out_count         = 0;
        return AGENTOS_SUCCESS;
    }

    float *scores = (float *)AGENTOS_MALLOC(count * sizeof(float));
    if (!scores)
        return AGENTOS_ENOMEM;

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

    AGENTOS_LOG_INFO("Persistence feature scoring: %zu/%zu features scored, "
                     "noise_threshold=%.6f, "
                     "quality range [%.4f, %.4f]",
                     valid_count, count, noise_threshold,
                     (double)scores[0], (double)scores[count > 0 ? count - 1 : 0]);

    *out_quality_scores = scores;
    *out_count         = count;
    return AGENTOS_SUCCESS;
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

agentos_error_t agentos_persistence_rank_features(
    const agentos_persistence_feature_t **features,
    const float                          *quality_scores,
    size_t                                 count,
    float                                  min_quality,
    uint32_t                               top_k,
    agentos_persistence_feature_t      ***out_ranked,
    float                               **out_ranked_scores,
    size_t                               *out_ranked_count)
{
    if (!features || !quality_scores || !out_ranked || !out_ranked_scores || !out_ranked_count)
        return AGENTOS_EINVAL;

    if (count == 0)
    {
        *out_ranked       = NULL;
        *out_ranked_scores = NULL;
        *out_ranked_count  = 0;
        return AGENTOS_SUCCESS;
    }

    if (min_quality <= 0.0f) min_quality = 0.5f;
    if (top_k == 0) top_k = (uint32_t)count;

    /* 构建排序条目 */
    ranked_feature_t *ranked = (ranked_feature_t *)AGENTOS_MALLOC(count * sizeof(ranked_feature_t));
    if (!ranked)
        return AGENTOS_ENOMEM;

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

    agentos_persistence_feature_t **result_feats =
        (agentos_persistence_feature_t **)AGENTOS_CALLOC(result_count, sizeof(agentos_persistence_feature_t *));
    float *result_scores = (float *)AGENTOS_MALLOC(result_count * sizeof(float));

    if (!result_feats || !result_scores)
    {
        AGENTOS_FREE(ranked); AGENTOS_FREE(result_feats); AGENTOS_FREE(result_scores);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < result_count; i++)
    {
        result_feats[i]    = (agentos_persistence_feature_t *)features[ranked[i].index];
        result_scores[i]   = ranked[i].score;
    }
    AGENTOS_FREE(ranked);

    *out_ranked        = result_feats;
    *out_ranked_scores = result_scores;
    *out_ranked_count  = result_count;

    AGENTOS_LOG_INFO("Persistence ranking: %zu -> %zu features (min_q=%.2f, top_k=%u)",
                     count, result_count, (double)min_quality, top_k);
    return AGENTOS_SUCCESS;
}
