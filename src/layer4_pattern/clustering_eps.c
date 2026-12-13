/**
 * @file clustering_eps.c
 * @brief epsilon 自动估计：k-distance 曲线肘部（O21）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "clustering_internal.h"
#include "layer4_internal.h"

#include <stdlib.h>

#include "memory_compat.h"

#include <math.h>

/* qsort comparison: descending order for kdist values */
static int cmp_kdist_desc(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    if (da > db)
        return -1;
    if (da < db)
        return 1;
    return 0;
}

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
float clu_auto_eps(const float *vectors, size_t count, int dim, int min_pts, float fallback)
{
    float  eps  = fallback;
    double *kdist = (double *) AIRY_MALLOC(count * sizeof(double));
    if (!kdist)
        return eps;

    int kth = min_pts - 1;
    if (kth < 1)
        kth = 1;

    for (size_t i = 0; i < count; i++)
    {
        const float *pi = vectors + i * dim;
        /* 计算到第 k 近邻的距离（简单选择排序获取第 k 个） */
        double *dists_i = (double *) AIRY_MALLOC(count * sizeof(double));
        if (!dists_i)
        {
            kdist[i] = eps; /* 回退到默认值 */
            continue;
        }
        size_t di = 0;
        for (size_t j = 0; j < count; j++)
        {
            if (i == j)
                continue;
            const float *pj = vectors + j * dim;
            double       dsq = 0.0;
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
            double tmp       = dists_i[kk];
            dists_i[kk]      = dists_i[min_pos];
            dists_i[min_pos] = tmp;
        }
        kdist[i] = (kth < (int)di) ? dists_i[kth - 1] : dists_i[di - 1];
        AIRY_FREE(dists_i);
    }

    /* 降序排列 kdist — 使用 qsort O(n log n) 替代冒泡 O(n²) */
    qsort(kdist, count, sizeof(double), cmp_kdist_desc);

    /* 寻找肘部拐点: max |Δ²| / (1 + |Δ¹|) */
    double best_score = 0.0;
    size_t elbow_pos  = 0;
    for (size_t j = 1; j < count - 1; j++)
    {
        double d1_prev = kdist[j - 1] - kdist[j]; /* 左差分 */
        double d1_next = kdist[j] - kdist[j + 1]; /* 右差分 */
        double d2      = d1_next - d1_prev;       /* 二阶差分 */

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
        eps = (float)auto_eps;
        AIRY_LOG_INFO("Auto epsilon: kdist[elbow=%zu] = %.4f (min_pts=%d, score=%.4f)", elbow_pos,
                      auto_eps, min_pts, best_score);
    }
    AIRY_FREE(kdist);
    return eps;
}
