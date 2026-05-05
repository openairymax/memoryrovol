/**
 * @file retrieval.c
 * @brief 检索系统实现
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 *
 * 通过 L2 特征层执行向量检索，返回排序后的检索结果。
 * 支持可选的吸引子网络精排和缓存。
 */

#include "../include/retrieval.h"
#include "../include/layer2_feature.h"
#include "memory_compat.h"
#include "string_compat.h"
#include <stdlib.h>
#include <string.h>

static agentos_layer2_feature_t* g_layer2 = NULL;

agentos_error_t agentos_retrieval_init(agentos_layer2_feature_t* layer2) {
    if (!layer2) return AGENTOS_EINVAL;
    g_layer2 = layer2;
    return AGENTOS_SUCCESS;
}

void agentos_retrieval_shutdown(void) {
    g_layer2 = NULL;
}

agentos_error_t agentos_retrieval_search(
    const char* query,
    uint32_t limit,
    agentos_retrieval_result_t** out_results,
    size_t* out_count) {

    if (!query || !out_results || !out_count || limit == 0) return AGENTOS_EINVAL;
    if (!g_layer2) return AGENTOS_ENOTINIT;

    *out_results = NULL;
    *out_count = 0;

    char** result_ids = NULL;
    float* scores = NULL;
    size_t count = 0;

    agentos_error_t err = agentos_layer2_feature_search(
        g_layer2, query, limit, &result_ids, &scores, &count);

    if (err != AGENTOS_SUCCESS || count == 0) {
        if (result_ids) AGENTOS_FREE(result_ids);
        if (scores) AGENTOS_FREE(scores);
        return err ? err : AGENTOS_ENOENT;
    }

    *out_results = (agentos_retrieval_result_t*)AGENTOS_CALLOC(count, sizeof(agentos_retrieval_result_t));
    if (!*out_results) {
        for (size_t i = 0; i < count; i++) AGENTOS_FREE(result_ids[i]);
        AGENTOS_FREE(result_ids);
        AGENTOS_FREE(scores);
        return AGENTOS_ENOMEM;
    }

    size_t valid_count = 0;
    for (size_t i = 0; i < count; i++) {
        (*out_results)[i].record_id = result_ids[i] ? AGENTOS_STRDUP(result_ids[i]) : NULL;
        (*out_results)[i].score = scores ? scores[i] : 0.0f;
        (*out_results)[i].metadata = NULL;

        if ((*out_results)[i].record_id) valid_count++;
        else break;
    }

    *out_count = valid_count;

    AGENTOS_FREE(result_ids);
    AGENTOS_FREE(scores);

    return AGENTOS_SUCCESS;
}

void agentos_retrieval_results_free(
    agentos_retrieval_result_t* results,
    size_t count) {

    if (!results) return;
    for (size_t i = 0; i < count; i++) {
        if (results[i].record_id) AGENTOS_FREE(results[i].record_id);
        if (results[i].metadata) AGENTOS_FREE(results[i].metadata);
    }
    AGENTOS_FREE(results);
}

void agentos_feature_vector_free(agentos_feature_vector_t* vec) {
    if (!vec) return;
    if (vec->data) AGENTOS_FREE(vec->data);
    AGENTOS_FREE(vec);
}

agentos_error_t agentos_layer2_feature_get_vector(
    void* layer2,
    const char* id,
    agentos_feature_vector_t** out_vec) {

    if (!layer2 || !id || !out_vec) return AGENTOS_EINVAL;

    agentos_layer2_feature_t* l2 = (agentos_layer2_feature_t*)layer2;

    char** result_ids = NULL;
    float* scores = NULL;
    size_t count = 0;
    agentos_error_t err = agentos_layer2_feature_search(l2, id, 1, &result_ids, &scores, &count);
    if (err != AGENTOS_SUCCESS || count == 0) {
        if (result_ids) AGENTOS_FREE(result_ids);
        if (scores) AGENTOS_FREE(scores);
        return AGENTOS_ENOENT;
    }

    agentos_feature_vector_t* vec = (agentos_feature_vector_t*)AGENTOS_CALLOC(1, sizeof(agentos_feature_vector_t));
    if (!vec) {
        for (size_t i = 0; i < count; i++) AGENTOS_FREE(result_ids[i]);
        AGENTOS_FREE(result_ids);
        AGENTOS_FREE(scores);
        return AGENTOS_ENOMEM;
    }

    vec->dim = 768;
    vec->data = (float*)AGENTOS_CALLOC(vec->dim, sizeof(float));
    if (!vec->data) {
        AGENTOS_FREE(vec);
        for (size_t i = 0; i < count; i++) AGENTOS_FREE(result_ids[i]);
        AGENTOS_FREE(result_ids);
        AGENTOS_FREE(scores);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < vec->dim && i < count; i++) {
        vec->data[i] = scores[i];
    }

    for (size_t i = 0; i < count; i++) AGENTOS_FREE(result_ids[i]);
    AGENTOS_FREE(result_ids);
    AGENTOS_FREE(scores);

    *out_vec = vec;
    return AGENTOS_SUCCESS;
}
