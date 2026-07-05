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
#include "agentrt.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>

static agentrt_layer2_feature_t *g_layer2 = NULL;

agentrt_error_t agentrt_retrieval_init(agentrt_layer2_feature_t *layer2)
{
    if (!layer2)
        return AGENTRT_EINVAL;
    g_layer2 = layer2;
    return AGENTRT_SUCCESS;
}

void agentrt_retrieval_shutdown(void)
{
    g_layer2 = NULL;
}

agentrt_error_t agentrt_retrieval_search(const char                  *query,
                                         uint32_t                     limit,
                                         agentrt_retrieval_result_t **out_results,
                                         size_t                      *out_count)
{

    if (!query || !out_results || !out_count || limit == 0)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_search: invalid parameters, query=%p out_results=%p out_count=%p limit=%u",
                          (const void *)query, (void *)out_results, (void *)out_count, limit);
        return AGENTRT_EINVAL;
    }
    if (!g_layer2)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_search: layer2 not initialized");
        return AGENTRT_ENOTINIT;
    }

    *out_results = NULL;
    *out_count   = 0;

    char **result_ids = NULL;
    float *scores     = NULL;
    size_t count      = 0;

    agentrt_error_t err = agentrt_layer2_feature_search(g_layer2, query, limit, &result_ids, &scores, &count);

    if (err != AGENTRT_SUCCESS || count == 0)
    {
        if (err != AGENTRT_SUCCESS)
            AGENTRT_LOG_ERROR("agentrt_retrieval_search: layer2 search failed, err=%d query=%s", err, query);
        else
            AGENTRT_LOG_WARN("agentrt_retrieval_search: layer2 search returned no results, query=%s", query);
        if (result_ids)
            AGENTRT_FREE(result_ids);
        if (scores)
            AGENTRT_FREE(scores);
        return err ? err : AGENTRT_ENOENT;
    }

    *out_results = (agentrt_retrieval_result_t *) AGENTRT_CALLOC(count, sizeof(agentrt_retrieval_result_t));
    if (!*out_results)
    {
        AGENTRT_LOG_ERROR("agentrt_retrieval_search: failed to allocate results, count=%zu", count);
        for (size_t i = 0; i < count; i++)
            AGENTRT_FREE(result_ids[i]);
        AGENTRT_FREE(result_ids);
        AGENTRT_FREE(scores);
        return AGENTRT_ENOMEM;
    }

    size_t valid_count = 0;
    for (size_t i = 0; i < count; i++)
    {
        (*out_results)[i].record_id = result_ids[i] ? AGENTRT_STRDUP(result_ids[i]) : NULL;
        (*out_results)[i].score     = scores ? scores[i] : 0.0f;
        (*out_results)[i].metadata  = NULL;

        if ((*out_results)[i].record_id)
            valid_count++;
        /* 不因单个 record_id 为 NULL 而丢弃后续结果 */
    }

    *out_count = valid_count;

    AGENTRT_FREE(result_ids);
    AGENTRT_FREE(scores);

    return AGENTRT_SUCCESS;
}

void agentrt_retrieval_results_free(agentrt_retrieval_result_t *results, size_t count)
{

    if (!results)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (results[i].record_id)
            AGENTRT_FREE(results[i].record_id);
        if (results[i].metadata)
            AGENTRT_FREE(results[i].metadata);
    }
    AGENTRT_FREE(results);
}

void agentrt_feature_vector_free(agentrt_feature_vector_t *vec)
{
    if (!vec)
        return;
    if (vec->data)
        AGENTRT_FREE(vec->data);
    AGENTRT_FREE(vec);
}

agentrt_error_t agentrt_layer2_feature_get_vector(void *layer2, const char *id, agentrt_feature_vector_t **out_vec)
{

    if (!layer2 || !id || !out_vec)
    {
        AGENTRT_LOG_ERROR("agentrt_layer2_feature_get_vector: invalid parameters, layer2=%p id=%p out_vec=%p",
                          layer2, (const void *)id, (void *)out_vec);
        return AGENTRT_EINVAL;
    }

    agentrt_layer2_feature_t *l2 = (agentrt_layer2_feature_t *) layer2;

    float          *raw_vec = NULL;
    size_t          dim     = 0;
    agentrt_error_t err     = agentrt_layer2_feature_get_vector_by_id(l2, id, &raw_vec, &dim);
    if (err != AGENTRT_SUCCESS)
    {
        AGENTRT_LOG_ERROR("agentrt_layer2_feature_get_vector: get_vector_by_id failed, err=%d id=%s", err, id);
        return err;
    }

    agentrt_feature_vector_t *vec = (agentrt_feature_vector_t *) AGENTRT_CALLOC(1, sizeof(agentrt_feature_vector_t));
    if (!vec)
    {
        AGENTRT_LOG_ERROR("agentrt_layer2_feature_get_vector: failed to allocate vec, id=%s dim=%zu", id, dim);
        AGENTRT_FREE(raw_vec);
        return AGENTRT_ENOMEM;
    }

    vec->dim  = dim;
    vec->data = raw_vec;

    *out_vec = vec;
    return AGENTRT_SUCCESS;
}
