/**
 * @file retrieval.c
 * @brief 检索系统实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 通过 L2 特征层执行向量检索，返回排序后的检索结果。
 * 支持可选的吸引子网络精排和缓存。
 */

#include "../include/retrieval.h"

#include "../include/layer2_feature.h"
#include "airy_rt.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>

static airy_mr_l2_t *g_layer2 = NULL;

airy_err_t airy_mr_retrieval_init(airy_mr_l2_t *layer2)
{
    if (!layer2)
        return AIRY_EINVAL;
    g_layer2 = layer2;
    return AIRY_SUCCESS;
}

void airy_mr_retrieval_shutdown(void)
{
    g_layer2 = NULL;
}

airy_err_t airy_mr_retrieval_search(const char                  *query,
                                         uint32_t                     limit,
                                         airy_mr_retrieval_result_t **out_results,
                                         size_t                      *out_count)
{

    if (!query || !out_results || !out_count || limit == 0)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_search: invalid parameters, query=%p out_results=%p out_count=%p limit=%u",
                          (const void *)query, (void *)out_results, (void *)out_count, limit);
        return AIRY_EINVAL;
    }
    if (!g_layer2)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_search: layer2 not initialized");
        return AIRY_ENOTINIT;
    }

    *out_results = NULL;
    *out_count   = 0;

    char **result_ids = NULL;
    float *scores     = NULL;
    size_t count      = 0;

    airy_err_t err = airy_mr_l2_search(g_layer2, query, limit, &result_ids, &scores, &count);

    if (err != AIRY_SUCCESS || count == 0)
    {
        if (err != AIRY_SUCCESS)
            AIRY_LOG_ERROR("airy_mr_retrieval_search: layer2 search failed, err=%d query=%s", err, query);
        else
            AIRY_LOG_WARN("airy_mr_retrieval_search: layer2 search returned no results, query=%s", query);
        if (result_ids)
            AIRY_FREE(result_ids);
        if (scores)
            AIRY_FREE(scores);
        return err ? err : AIRY_ENOENT;
    }

    *out_results = (airy_mr_retrieval_result_t *) AIRY_CALLOC(count, sizeof(airy_mr_retrieval_result_t));
    if (!*out_results)
    {
        AIRY_LOG_ERROR("airy_mr_retrieval_search: failed to allocate results, count=%zu", count);
        for (size_t i = 0; i < count; i++)
            AIRY_FREE(result_ids[i]);
        AIRY_FREE(result_ids);
        AIRY_FREE(scores);
        return AIRY_ENOMEM;
    }

    size_t valid_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        (*out_results)[i].record_id = result_ids[i] ? AIRY_STRDUP(result_ids[i]) : NULL;
        (*out_results)[i].score     = scores ? scores[i] : 0.0f;
        (*out_results)[i].metadata  = NULL;

        if ((*out_results)[i].record_id)
            valid_count++;
        /* 不因单个 record_id 为 NULL 而丢弃后续结果 */
    }

    *out_count = valid_count;

    AIRY_FREE(result_ids);
    AIRY_FREE(scores);

    return AIRY_SUCCESS;
}

void airy_mr_retrieval_results_free(airy_mr_retrieval_result_t *results, size_t count)
{

    if (!results)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (results[i].record_id)
            AIRY_FREE(results[i].record_id);
        if (results[i].metadata)
            AIRY_FREE(results[i].metadata);
    }
    AIRY_FREE(results);
}

void airy_mr_feature_free(airy_mr_feature_t *vec)
{
    if (!vec)
        return;
    if (vec->data)
        AIRY_FREE(vec->data);
    AIRY_FREE(vec);
}

airy_err_t airy_mr_l2_get_vector(void *layer2, const char *id, airy_mr_feature_t **out_vec)
{

    if (!layer2 || !id || !out_vec)
    {
        AIRY_LOG_ERROR("airy_mr_l2_get_vector: invalid parameters, layer2=%p id=%p out_vec=%p",
                          layer2, (const void *)id, (void *)out_vec);
        return AIRY_EINVAL;
    }

    airy_mr_l2_t *l2 = (airy_mr_l2_t *) layer2;

    float          *raw_vec = NULL;
    size_t          dim     = 0;
    airy_err_t err     = airy_mr_l2_get_vector_by_id(l2, id, &raw_vec, &dim);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_l2_get_vector: get_vector_by_id failed, err=%d id=%s", err, id);
        return err;
    }

    airy_mr_feature_t *vec = (airy_mr_feature_t *) AIRY_CALLOC(1, sizeof(airy_mr_feature_t));
    if (!vec)
    {
        AIRY_LOG_ERROR("airy_mr_l2_get_vector: failed to allocate vec, id=%s dim=%zu", id, dim);
        AIRY_FREE(raw_vec);
        return AIRY_ENOMEM;
    }

    vec->dim  = dim;
    vec->data = raw_vec;

    *out_vec = vec;
    return AIRY_SUCCESS;
}
