/**
 * @file clustering_graph.c
 * @brief 邻域图构建与 DBSCAN 簇扩展
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "clustering_internal.h"
#include "layer4_internal.h"

#include <stdlib.h>

#include "memory_compat.h"

/* === O4: 单次遍历邻居计算 ===
 * 原实现分两次遍历（先计数、再填充），每对距离计算两次。
 * 改为使用动态数组 (realloc) 在一次遍历中完成计数和填充，
 * 将距离计算次数从 2*n² 降至 n²。 */
airy_err_t clu_graph_build(const float *vectors, size_t count, int dim, float eps, int ***lists,
                           size_t **cnts)
{
    float   eps_sq         = eps * eps;
    int   **neighbor_lists = (int **) AIRY_CALLOC(count, sizeof(int *));
    size_t *neighbor_caps  = (size_t *) AIRY_CALLOC(count, sizeof(size_t));
    size_t *neighbor_cnts  = (size_t *) AIRY_CALLOC(count, sizeof(size_t));
    if (!neighbor_lists || !neighbor_cnts || !neighbor_caps)
    {
        AIRY_FREE(neighbor_lists);
        AIRY_FREE(neighbor_cnts);
        AIRY_FREE(neighbor_caps);
        return AIRY_ENOMEM;
    }

    /* 预分配初始容量（估计邻域大小） */
    for (size_t i = 0; i < count; i++)
    {
        neighbor_caps[i] = 8; /* 初始小容量，按需扩展 */
        neighbor_lists[i] = (int *) AIRY_MALLOC(neighbor_caps[i] * sizeof(int));
        if (!neighbor_lists[i])
        {
            for (size_t k = 0; k < i; k++)
                AIRY_FREE(neighbor_lists[k]);
            AIRY_FREE(neighbor_lists);
            AIRY_FREE(neighbor_cnts);
            AIRY_FREE(neighbor_caps);
            return AIRY_ENOMEM;
        }
    }

    /* 单次遍历：计算距离并直接填充邻居 */
    for (size_t i = 0; i < count; i++)
    {
        const float *pi = vectors + i * dim;
        for (size_t j = i + 1; j < count; j++)
        {
            const float *pj      = vectors + j * dim;
            float        dist_sq = 0.0f;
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
                    int *new_list = (int *) AIRY_REALLOC(neighbor_lists[i],
                                                         neighbor_caps[i] * sizeof(int));
                    if (!new_list)
                    {
                        for (size_t k = 0; k < count; k++)
                            AIRY_FREE(neighbor_lists[k]);
                        AIRY_FREE(neighbor_lists);
                        AIRY_FREE(neighbor_cnts);
                        AIRY_FREE(neighbor_caps);
                        return AIRY_ENOMEM;
                    }
                    neighbor_lists[i] = new_list;
                }
                neighbor_lists[i][neighbor_cnts[i]++] = (int)j;

                /* 将 i 加入 j 的邻居列表 */
                if (neighbor_cnts[j] >= neighbor_caps[j])
                {
                    neighbor_caps[j] *= 2;
                    int *new_list2 = (int *) AIRY_REALLOC(neighbor_lists[j],
                                                          neighbor_caps[j] * sizeof(int));
                    if (!new_list2)
                    {
                        for (size_t k = 0; k < count; k++)
                            AIRY_FREE(neighbor_lists[k]);
                        AIRY_FREE(neighbor_lists);
                        AIRY_FREE(neighbor_cnts);
                        AIRY_FREE(neighbor_caps);
                        return AIRY_ENOMEM;
                    }
                    neighbor_lists[j] = new_list2;
                }
                neighbor_lists[j][neighbor_cnts[j]++] = (int)i;
            }
        }
    }
    AIRY_FREE(neighbor_caps);

    *lists = neighbor_lists;
    *cnts  = neighbor_cnts;
    return AIRY_SUCCESS;
}

void clu_graph_free(int **lists, size_t *cnts, size_t count)
{
    if (lists)
    {
        for (size_t k = 0; k < count; k++)
            AIRY_FREE(lists[k]);
        AIRY_FREE(lists);
    }
    AIRY_FREE(cnts);
}

/* 第二步：DBSCAN 聚类（使用预计算邻居列表） */
int clu_label(int **lists, const size_t *cnts, size_t count, int min_pts, int *labels)
{
    int cluster_id = 0;
    for (size_t i = 0; i < count; i++)
    {
        if (labels[i] != -1)
            continue;

        if (cnts[i] < (size_t)min_pts)
        {
            labels[i] = -1; /* 噪声点（暂时标记，后续可能被其他核心点包含） */
            continue;
        }

        cluster_id++;
        labels[i] = cluster_id;

        /* 用栈模拟递归扩展簇 */
        int   *stack      = (int *) AIRY_MALLOC(count * sizeof(int));
        size_t stack_size = 0;
        if (!stack)
            return -AIRY_ENOMEM;

        /* 将种子点入栈 */
        for (size_t n = 0; n < cnts[i]; n++)
        {
            int q = lists[i][n];
            if (labels[q] == -1 || labels[q] == 0)
            {
                labels[q]           = cluster_id;
                stack[stack_size++] = q;
            }
        }

        while (stack_size > 0)
        {
            int    q      = stack[--stack_size];
            size_t q_ncnt = cnts[q];

            /* 检查q是否为核心点 */
            if (q_ncnt < (size_t)min_pts)
                continue;

            for (size_t n = 0; n < q_ncnt; n++)
            {
                int r = lists[q][n];
                if (labels[r] == -1 || labels[r] == 0)
                {
                    labels[r]           = cluster_id;
                    stack[stack_size++] = r;
                }
            }
        }

        AIRY_FREE(stack);
    }

    return cluster_id;
}
