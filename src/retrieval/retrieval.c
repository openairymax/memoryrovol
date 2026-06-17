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
#include "agentos.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>

static agentos_layer2_feature_t *g_layer2 = NULL;

agentos_error_t agentos_retrieval_init(agentos_layer2_feature_t *layer2)
{
    if (!layer2)
        return AGENTOS_EINVAL;
    g_layer2 = layer2;
    return AGENTOS_SUCCESS;
}

void agentos_retrieval_shutdown(void)
{
    g_layer2 = NULL;
}

agentos_error_t agentos_retrieval_search(const char                  *query,
                                         uint32_t                     limit,
                                         agentos_retrieval_result_t **out_results,
                                         size_t                      *out_count)
{

    if (!query || !out_results || !out_count || limit == 0)
    {
        AGENTOS_LOG_ERROR("agentos_retrieval_search: invalid parameters, query=%p out_results=%p out_count=%p limit=%u",
                          (const void *)query, (void *)out_results, (void *)out_count, limit);
        return AGENTOS_EINVAL;
    }
    if (!g_layer2)
    {
        AGENTOS_LOG_ERROR("agentos_retrieval_search: layer2 not initialized");
        return AGENTOS_ENOTINIT;
    }

    *out_results = NULL;
    *out_count   = 0;

    char **result_ids = NULL;
    float *scores     = NULL;
    size_t count      = 0;

    agentos_error_t err = agentos_layer2_feature_search(g_layer2, query, limit, &result_ids, &scores, &count);

    if (err != AGENTOS_SUCCESS || count == 0)
    {
        if (err != AGENTOS_SUCCESS)
            AGENTOS_LOG_ERROR("agentos_retrieval_search: layer2 search failed, err=%d query=%s", err, query);
        else
            AGENTOS_LOG_WARN("agentos_retrieval_search: layer2 search returned no results, query=%s", query);
        if (result_ids)
            AGENTOS_FREE(result_ids);
        if (scores)
            AGENTOS_FREE(scores);
        return err ? err : AGENTOS_ENOENT;
    }

    *out_results = (agentos_retrieval_result_t *) AGENTOS_CALLOC(count, sizeof(agentos_retrieval_result_t));
    if (!*out_results)
    {
        AGENTOS_LOG_ERROR("agentos_retrieval_search: failed to allocate results, count=%zu", count);
        for (size_t i = 0; i < count; i++)
            AGENTOS_FREE(result_ids[i]);
        AGENTOS_FREE(result_ids);
        AGENTOS_FREE(scores);
        return AGENTOS_ENOMEM;
    }

    size_t valid_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        (*out_results)[i].record_id = result_ids[i] ? AGENTOS_STRDUP(result_ids[i]) : NULL;
        (*out_results)[i].score     = scores ? scores[i] : 0.0f;
        (*out_results)[i].metadata  = NULL;

        if ((*out_results)[i].record_id)
            valid_count++;
        /* 不因单个 record_id 为 NULL 而丢弃后续结果 */
    }

    *out_count = valid_count;

    AGENTOS_FREE(result_ids);
    AGENTOS_FREE(scores);

    return AGENTOS_SUCCESS;
}

void agentos_retrieval_results_free(agentos_retrieval_result_t *results, size_t count)
{

    if (!results)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (results[i].record_id)
            AGENTOS_FREE(results[i].record_id);
        if (results[i].metadata)
            AGENTOS_FREE(results[i].metadata);
    }
    AGENTOS_FREE(results);
}

void agentos_feature_vector_free(agentos_feature_vector_t *vec)
{
    if (!vec)
        return;
    if (vec->data)
        AGENTOS_FREE(vec->data);
    AGENTOS_FREE(vec);
}

agentos_error_t agentos_layer2_feature_get_vector(void *layer2, const char *id, agentos_feature_vector_t **out_vec)
{

    if (!layer2 || !id || !out_vec)
    {
        AGENTOS_LOG_ERROR("agentos_layer2_feature_get_vector: invalid parameters, layer2=%p id=%p out_vec=%p",
                          layer2, (const void *)id, (void *)out_vec);
        return AGENTOS_EINVAL;
    }

    agentos_layer2_feature_t *l2 = (agentos_layer2_feature_t *) layer2;

    float          *raw_vec = NULL;
    size_t          dim     = 0;
    agentos_error_t err     = agentos_layer2_feature_get_vector_by_id(l2, id, &raw_vec, &dim);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("agentos_layer2_feature_get_vector: get_vector_by_id failed, err=%d id=%s", err, id);
        return err;
    }

    agentos_feature_vector_t *vec = (agentos_feature_vector_t *) AGENTOS_CALLOC(1, sizeof(agentos_feature_vector_t));
    if (!vec)
    {
        AGENTOS_LOG_ERROR("agentos_layer2_feature_get_vector: failed to allocate vec, id=%s dim=%zu", id, dim);
        AGENTOS_FREE(raw_vec);
        return AGENTOS_ENOMEM;
    }

    vec->dim  = dim;
    vec->data = raw_vec;

    *out_vec = vec;
    return AGENTOS_SUCCESS;
}
