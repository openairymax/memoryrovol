/**
 * @file clustering.c
 * @brief L4 Pattern layer clustering engine (using HDBSCAN algorithm)
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_HDBSCAN
    #include <hdbscan/hdbscan.h>
#endif

typedef struct
{
    int   min_cluster_size;
    int   min_samples;
    int   max_clusters;
    float epsilon;
} clustering_params_t;

struct agentos_clustering_engine
{
    char                 method[32];
    clustering_params_t *params;
    agentos_mutex_t     *lock;
    int                  dim;
};
typedef struct agentos_clustering_engine agentos_clustering_engine_t;

agentos_error_t agentos_clustering_engine_create(const char                   *method,
                                                 const char                   *manager,
                                                 agentos_clustering_engine_t **out_engine)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (!method || !out_engine)
    {
        AGENTOS_LOG_ERROR("agentos_clustering_engine_create: NULL parameter (method=%p, out_engine=%p)",
                          (void*)method, (void*)out_engine);
        return AGENTOS_EINVAL;
    }

    agentos_clustering_engine_t *eng =
        (agentos_clustering_engine_t *) AGENTOS_CALLOC(1, sizeof(agentos_clustering_engine_t));
    if (!eng)
    {
        AGENTOS_LOG_ERROR("agentos_clustering_engine_create: failed to allocate engine");
        return AGENTOS_ENOMEM;
    }

    AGENTOS_STRNCPY_TERM(eng->method, method, sizeof(eng->method));
    eng->lock = agentos_mutex_create();
    if (!eng->lock)
    {
        AGENTOS_LOG_ERROR("agentos_clustering_engine_create: failed to create mutex");
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }

    eng->params = (clustering_params_t *) AGENTOS_CALLOC(1, sizeof(clustering_params_t));
    if (!eng->params)
    {
        AGENTOS_LOG_ERROR("agentos_clustering_engine_create: failed to allocate params");
        agentos_mutex_destroy(eng->lock);
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }
    eng->params->min_cluster_size = 5;
    eng->params->min_samples      = 1;
    eng->params->max_clusters     = 100;
    eng->params->epsilon          = 0.5f;
    eng->dim                      = 384;

    *out_engine = eng;
    return AGENTOS_SUCCESS;
}

void agentos_clustering_engine_destroy(agentos_clustering_engine_t *engine)
{
    if (!engine)
        return;
    if (engine->params)
        AGENTOS_FREE(engine->params);
    if (engine->lock)
        agentos_mutex_destroy(engine->lock);
    AGENTOS_FREE(engine);
}

/* qsort comparison: descending order for kdist values */
static int cmp_kdist_desc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da > db) return -1;
    if (da < db) return 1;
    return 0;
}

agentos_error_t agentos_clustering_engine_cluster(agentos_clustering_engine_t *engine,
                                                  const float                 *vectors,
                                                  size_t                       count,
                                                  int                        **out_labels,
                                                  float                      **out_centroids,
                                                  int                         *out_num_clusters)
{

    if (!engine || !vectors || count == 0 || !out_labels || !out_num_clusters)
    {
        AGENTOS_LOG_ERROR("agentos_clustering_engine_cluster: NULL/empty parameter (engine=%p, vectors=%p, count=%zu, out_labels=%p, out_num_clusters=%p)",
                          (void*)engine, (void*)vectors, count, (void*)out_labels, (void*)out_num_clusters);
        return AGENTOS_EINVAL;
    }

#ifdef HAVE_HDBSCAN
    // Use HDBSCAN for clustering - convert float vectors to double for HDBSCAN
    double *double_vectors = (double *)AGENTOS_MALLOC((size_t)count * (size_t)engine->dim * sizeof(double));
    if (!double_vectors)
        return AGENTOS_ENOMEM;
    for (int i = 0; i < count; i++) {
        for (int d = 0; d < (int)engine->dim; d++) {
            double_vectors[i * (int)engine->dim + d] = (double)vectors[i * (int)engine->dim + d];
        }
    }
    hdbscan_input input;
    input.data             = double_vectors;
    input.num_points       = count;
    input.dim              = (int) engine->dim;
    input.min_cluster_size = 5;
    input.min_samples      = 1;

    hdbscan_output output;
    hdbscan_cluster(&input, &output);

    AGENTOS_FREE(double_vectors);

    int *labels = NULL;
    SAFE_MALLOC_ARRAY(labels, count, sizeof(int));
    AGENTOS_MEMCPY_SAFE(labels, output.labels, count * sizeof(int), count * sizeof(int));

    // 计算聚类中心（可选，HDBSCAN不直接提供）
    float *centroids    = NULL;
    int    num_clusters = output.num_clusters;

    hdbscan_free_output(&output);

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AGENTOS_SUCCESS;
#else
    int   dim     = engine->dim;
    float eps     = engine->params->epsilon;
    int   min_pts = engine->params->min_cluster_size;
    if (min_pts < 2)
        min_pts = 2;

    /* === O21: k-distance graph 自动估计 epsilon ===
     *
     * 数学原理 (Ester et al., KDD 1996):
     *
     * 定义 kdist(i) = 点 i 到第 (min_pts-1) 近邻的距离。
     * 将 kdist 值按降序排列，得到曲线 f(j) = kdist_{(j)}。
     * epsilon 应选择在曲线的"肘部"拐点，该点满足:
     *   j* = argmax_j |Δ²f(j)| / (1 + |Δ¹f(j)|)
     *
     * 其中 Δ¹ 为相邻值的一阶前向差分, Δ² 为二阶差分。
     * 分母中的归一化项防止渐变区域（虽然一阶差很小，
     * 但非拐点）被错误选中。
     *
     * 直观解释:
     * - k-distance 图从左到右: 远处点(大kdist) → 近处点(小kdist)
     * - 拐点左侧: 稀疏区域（间距大, 一阶差分大）
     * - 拐点右侧: 密集区域（间距小, 一阶差分小）
     * - epsilon 取拐点处的 kdist 值, 能最好地区分不同密度的簇
     *
     * 示例 (min_pts=5):
     *   排序后 kdist: [2.0, 1.8, 1.6, 1.3, 0.9, 0.8, 0.4, 0.3, 0.3, 0.2, 0.1...]
     *   一阶差分 Δ¹: [0.2, 0.2, 0.3, 0.4, 0.1, 0.4, 0.1, 0.0, 0.1, 0.1...]
     *   二阶差分 Δ²: [0.0, 0.1, 0.1, 0.3, 0.3, 0.3, 0.1, 0.1, 0.0, ...]
     *   归一化二阶: [0.00, 0.08, 0.07, 0.21, 0.27, 0.21, 0.09, 0.10, 0.00...]
     *   拐点位于 j=4 → epsilon = kdist_{(4)} = 0.9 (最近的一个明显密度变化) */
    double *kdist = (double *) AGENTOS_MALLOC(count * sizeof(double));
    if (kdist)
    {
        int kth = min_pts - 1;
        if (kth < 1) kth = 1;

        for (size_t i = 0; i < count; i++)
        {
            const float *pi = vectors + i * dim;
            /* 计算到第 k 近邻的距离（简单选择排序获取第 k 个） */
            double *dists_i = (double *) AGENTOS_MALLOC(count * sizeof(double));
            if (!dists_i)
            {
                kdist[i] = eps; /* 回退到默认值 */
                continue;
            }
            size_t di = 0;
            for (size_t j = 0; j < count; j++)
            {
                if (i == j) continue;
                const float *pj = vectors + j * dim;
                double dsq = 0.0;
                for (int d = 0; d < dim; d++)
                {
                    double diff = (double)pi[d] - (double)pj[d];
                    dsq += diff * diff;
                }
                dists_i[di++] = sqrt(dsq);
            }
            /* 将前 kth 个最小值排到前面 */
            for (int kk = 0; kk < kth && kk < (int)di; kk++)
            {
                size_t min_pos = (size_t)kk;
                for (size_t jj = (size_t)kk + 1; jj < di; jj++)
                {
                    if (dists_i[jj] < dists_i[min_pos])
                        min_pos = jj;
                }
                double tmp = dists_i[kk];
                dists_i[kk] = dists_i[min_pos];
                dists_i[min_pos] = tmp;
            }
            kdist[i] = (kth < (int)di) ? dists_i[kth - 1] : dists_i[di - 1];
            AGENTOS_FREE(dists_i);
        }

        /* 降序排列 kdist — 使用 qsort O(n log n) 替代冒泡 O(n²) */
        qsort(kdist, count, sizeof(double), cmp_kdist_desc);

        /* 寻找肘部拐点: max |Δ²| / (1 + |Δ¹|) */
        double best_score = 0.0;
        size_t elbow_pos  = 0;
        for (size_t j = 1; j < count - 1; j++)
        {
            double d1_prev = kdist[j - 1] - kdist[j];     /* 左差分 */
            double d1_next = kdist[j] - kdist[j + 1];     /* 右差分 */
            double d2      = d1_next - d1_prev;            /* 二阶差分 */

            double d1_norm = (fabs(d1_prev) + fabs(d1_next)) * 0.5;
            double score   = fabs(d2) / (1.0 + d1_norm);

            if (score > best_score)
            {
                best_score = score;
                elbow_pos  = j;
            }
        }

        /* epsilon = 拐点处的 kdist 值 */
        double auto_eps = kdist[elbow_pos];
        if (auto_eps > 0.0 && auto_eps < 10.0)
        {
            eps = (float) auto_eps;
            AGENTOS_LOG_INFO("Auto epsilon: kdist[elbow=%zu] = %.4f (min_pts=%d, score=%.4f)",
                             elbow_pos, auto_eps, min_pts, best_score);
        }
        AGENTOS_FREE(kdist);
    }

    int *labels = (int *) AGENTOS_CALLOC(count, sizeof(int));
    if (!labels)
        return AGENTOS_ENOMEM;
    for (size_t i = 0; i < count; i++)
        labels[i] = -1;

    /* === O4: 单次遍历邻居计算 ===
     * 原实现分两次遍历（先计数、再填充），每对距离计算两次。
     * 改为使用动态数组 (realloc) 在一次遍历中完成计数和填充，
     * 将距离计算次数从 2*n² 降至 n²。 */
    float   eps_sq        = eps * eps;
    int   **neighbor_lists = (int **) AGENTOS_CALLOC(count, sizeof(int *));
    size_t *neighbor_caps  = (size_t *) AGENTOS_CALLOC(count, sizeof(size_t));
    size_t *neighbor_cnts  = (size_t *) AGENTOS_CALLOC(count, sizeof(size_t));
    if (!neighbor_lists || !neighbor_cnts || !neighbor_caps)
    {
        AGENTOS_FREE(neighbor_lists);
        AGENTOS_FREE(neighbor_cnts);
        AGENTOS_FREE(neighbor_caps);
        AGENTOS_FREE(labels);
        return AGENTOS_ENOMEM;
    }

    /* 预分配初始容量（估计邻域大小） */
    for (size_t i = 0; i < count; i++)
    {
        neighbor_caps[i] = 8; /* 初始小容量，按需扩展 */
        neighbor_lists[i] = (int *) AGENTOS_MALLOC(neighbor_caps[i] * sizeof(int));
        if (!neighbor_lists[i])
        {
            for (size_t k = 0; k < i; k++)
                AGENTOS_FREE(neighbor_lists[k]);
            AGENTOS_FREE(neighbor_lists);
            AGENTOS_FREE(neighbor_cnts);
            AGENTOS_FREE(neighbor_caps);
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }
    }

    /* 单次遍历：计算距离并直接填充邻居 */
    for (size_t i = 0; i < count; i++)
    {
        const float *pi = vectors + i * dim;
        for (size_t j = i + 1; j < count; j++)
        {
            const float *pj = vectors + j * dim;
            float dist_sq = 0.0f;
            for (int d = 0; d < dim; d++)
            {
                float diff = pi[d] - pj[d];
                dist_sq += diff * diff;
            }
            if (dist_sq <= eps_sq)
            {
                /* 将 j 加入 i 的邻居列表 */
                if (neighbor_cnts[i] >= neighbor_caps[i])
                {
                    neighbor_caps[i] *= 2;
                    int *new_list = (int *) AGENTOS_REALLOC(neighbor_lists[i], neighbor_caps[i] * sizeof(int));
                    if (!new_list)
                    {
                        for (size_t k = 0; k < count; k++)
                            AGENTOS_FREE(neighbor_lists[k]);
                        AGENTOS_FREE(neighbor_lists);
                        AGENTOS_FREE(neighbor_cnts);
                        AGENTOS_FREE(neighbor_caps);
                        AGENTOS_FREE(labels);
                        return AGENTOS_ENOMEM;
                    }
                    neighbor_lists[i] = new_list;
                }
                neighbor_lists[i][neighbor_cnts[i]++] = (int)j;

                /* 将 i 加入 j 的邻居列表 */
                if (neighbor_cnts[j] >= neighbor_caps[j])
                {
                    neighbor_caps[j] *= 2;
                    int *new_list2 = (int *) AGENTOS_REALLOC(neighbor_lists[j], neighbor_caps[j] * sizeof(int));
                    if (!new_list2)
                    {
                        for (size_t k = 0; k < count; k++)
                            AGENTOS_FREE(neighbor_lists[k]);
                        AGENTOS_FREE(neighbor_lists);
                        AGENTOS_FREE(neighbor_cnts);
                        AGENTOS_FREE(neighbor_caps);
                        AGENTOS_FREE(labels);
                        return AGENTOS_ENOMEM;
                    }
                    neighbor_lists[j] = new_list2;
                }
                neighbor_lists[j][neighbor_cnts[j]++] = (int)i;
            }
        }
    }
    AGENTOS_FREE(neighbor_caps);
    neighbor_caps = NULL;

    /* 第二步：DBSCAN聚类（使用预计算邻居列表） */
    int cluster_id = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (labels[i] != -1)
            continue;

        if (neighbor_cnts[i] < (size_t) min_pts)
        {
            labels[i] = -1; /* 噪声点（暂时标记，后续可能被其他核心点包含） */
            continue;
        }

        cluster_id++;
        labels[i] = cluster_id;

        /* 用栈模拟递归扩展簇 */
        int   *stack      = (int *) AGENTOS_MALLOC(count * sizeof(int));
        size_t stack_size = 0;
        if (!stack)
        {
            for (size_t k = 0; k < count; k++)
                AGENTOS_FREE(neighbor_lists[k]);
            AGENTOS_FREE(neighbor_lists);
            AGENTOS_FREE(neighbor_cnts);
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }

        /* 将种子点入栈 */
        for (size_t n = 0; n < neighbor_cnts[i]; n++)
        {
            int q = neighbor_lists[i][n];
            if (labels[q] == -1 || labels[q] == 0)
            {
                labels[q]      = cluster_id;
                stack[stack_size++] = q;
            }
        }

        while (stack_size > 0)
        {
            int    q      = stack[--stack_size];
            size_t q_ncnt = neighbor_cnts[q];

            /* 检查q是否为核心点 */
            if (q_ncnt < (size_t) min_pts)
                continue;

            for (size_t n = 0; n < q_ncnt; n++)
            {
                int r = neighbor_lists[q][n];
                if (labels[r] == -1 || labels[r] == 0)
                {
                    labels[r]      = cluster_id;
                    stack[stack_size++] = r;
                }
            }
        }

        AGENTOS_FREE(stack);
    }

    int num_clusters = cluster_id;

    /* 释放邻居列表 */
    for (size_t k = 0; k < count; k++)
        AGENTOS_FREE(neighbor_lists[k]);
    AGENTOS_FREE(neighbor_lists);
    neighbor_lists = NULL;
    AGENTOS_FREE(neighbor_cnts);
    neighbor_cnts = NULL;

    float *centroids = NULL;
    if (num_clusters > 0 && out_centroids)
    {
        centroids = (float *) AGENTOS_CALLOC(num_clusters * dim, sizeof(float));
        if (!centroids)
        {
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
        }
        int *cluster_counts = (int *) AGENTOS_CALLOC(num_clusters, sizeof(int));
        if (!cluster_counts)
        {
            AGENTOS_FREE(centroids);
            AGENTOS_FREE(labels);
            return AGENTOS_ENOMEM;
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
                    centroids[c * dim + d] /= (float) cluster_counts[c];
                }
            }
        }
        AGENTOS_FREE(cluster_counts);
        cluster_counts = NULL;
    }

    /* === 编码契约: 聚类质量门禁 === */
    if (num_clusters > 0)
    {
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
                AGENTOS_LOG_WARN("Cluster %d size (%d) below min_pts (%d)",
                                 c + 1, cluster_size, min_pts);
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
            AGENTOS_LOG_WARN("High noise ratio: %.1f%% (%zu/%zu points)",
                             noise_ratio * 100.0f, noise_count, count);
        }

        /* 3. 轮廓系数（简化版：基于簇内紧密度） */
        if (num_clusters > 1 && centroids)
        {
            float total_cohesion = 0.0f;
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
                        const float *ca_cent  = centroids + ca * dim;
                        const float *cb_cent  = centroids + cb * dim;
                        float        dist_sq  = 0.0f;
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
                float silhouette = 0.0f;
                if (avg_separation + avg_cohesion > 0.0f)
                {
                    silhouette = (avg_separation - avg_cohesion) /
                                 (avg_separation > avg_cohesion ? avg_separation : avg_cohesion);
                }

                AGENTOS_LOG_INFO("Clustering quality: silhouette=%.3f, noise=%.1f%%, clusters=%d",
                                 (double)silhouette, (double)(noise_ratio * 100.0f), num_clusters);

                if (silhouette < 0.5f && silhouette >= 0.0f)
                {
                    AGENTOS_LOG_WARN("Low silhouette score (%.3f < 0.5), clustering quality may be poor",
                                     (double)silhouette);
                }
            }
        }
    }

    *out_labels       = labels;
    *out_centroids    = centroids;
    *out_num_clusters = num_clusters;
    return AGENTOS_SUCCESS;
#endif
}
