/**
 * @file miner_discover.c
 * @brief 基础模式发现 — 从聚类标签中统计 top-k 最大聚类 (STUB-03)
 *
 * 轻量级独立函数，不依赖完整的 L4 挖掘管线。
 * 输入聚类标签数组，按聚类大小降序排列，输出 top-k 作为"模式"。
 *
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "agentos.h"
#include "layer4_pattern.h"

#include "memory_compat.h"

#include <stdlib.h>
#include <string.h>

static int compare_pattern_by_size_desc(const void *a, const void *b)
{
    const miner_pattern_info_t *pa = (const miner_pattern_info_t *)a;
    const miner_pattern_info_t *pb = (const miner_pattern_info_t *)b;

    if (pa->size > pb->size)
        return -1;
    if (pa->size < pb->size)
        return 1;
    return 0;
}

agentos_error_t miner_discover_patterns(const int *labels, size_t n,
                                         size_t top_k,
                                         miner_pattern_info_t **out_patterns,
                                         size_t *out_count)
{
    if (!labels || n == 0 || !out_patterns || !out_count)
        return AGENTOS_EINVAL;

    *out_patterns = NULL;
    *out_count    = 0;

    if (n == 0)
        return AGENTOS_SUCCESS;

    int max_label = -1;
    for (size_t i = 0; i < n; i++)
    {
        if (labels[i] > max_label)
            max_label = labels[i];
    }

    if (max_label < 0)
        return AGENTOS_EINVAL;

    size_t num_clusters = (size_t)(max_label + 1);

    miner_pattern_info_t *info =
        (miner_pattern_info_t *)AGENTOS_CALLOC(num_clusters, sizeof(miner_pattern_info_t));
    if (!info)
        return AGENTOS_ENOMEM;

    for (size_t c = 0; c < num_clusters; c++)
        info[c].cluster_id = (int)c;

    for (size_t i = 0; i < n; i++)
    {
        int lbl = labels[i];
        if (lbl >= 0 && (size_t)lbl < num_clusters)
            info[lbl].size++;
    }

    qsort(info, num_clusters, sizeof(miner_pattern_info_t), compare_pattern_by_size_desc);

    size_t valid_count = 0;
    for (size_t i = 0; i < num_clusters; i++)
    {
        if (info[i].size > 0)
            valid_count++;
    }

    if (valid_count == 0)
    {
        AGENTOS_FREE(info);
        return AGENTOS_SUCCESS;
    }

    size_t result_count = valid_count;
    if (top_k > 0 && top_k < result_count)
        result_count = top_k;

    miner_pattern_info_t *result =
        (miner_pattern_info_t *)AGENTOS_MALLOC(result_count * sizeof(miner_pattern_info_t));
    if (!result)
    {
        AGENTOS_FREE(info);
        return AGENTOS_ENOMEM;
    }

    memcpy(result, info, result_count * sizeof(miner_pattern_info_t));
    AGENTOS_FREE(info);

    *out_patterns = result;
    *out_count    = result_count;

    return AGENTOS_SUCCESS;
}