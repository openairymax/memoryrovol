/**
 * @file binder.c
 * @brief L3 绑定器实现
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "../include/license.h"
#include "layer3_internal.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

typedef struct binder_config
{
    float similarity_threshold;
    int   max_bindings_per_entity;
} binder_config_t;

typedef struct binding_context
{
    agentos_knowledge_graph_t *kg;
    binder_config_t            manager;
} binding_context_t;

static binding_context_t *g_binding_ctx = NULL;

static agentos_error_t ensure_binding_context(void)
{
    if (g_binding_ctx)
        return AGENTOS_SUCCESS;

    g_binding_ctx = (binding_context_t *) AGENTOS_CALLOC(1, sizeof(binding_context_t));
    if (!g_binding_ctx)
        return AGENTOS_ENOMEM;

    agentos_error_t err = agentos_knowledge_graph_create(&g_binding_ctx->kg);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_FREE(g_binding_ctx);
        g_binding_ctx = NULL;
        return err;
    }

    g_binding_ctx->manager.similarity_threshold    = 0.7f;
    g_binding_ctx->manager.max_bindings_per_entity = 100;

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_layer3_bind_entities(const char             *entity_a,
                                             const char             *entity_b,
                                             agentos_relation_type_t relation_type,
                                             float                   weight)
{
    if (!entity_a || !entity_b)
        return AGENTOS_EINVAL;

    MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE);

    agentos_error_t err = ensure_binding_context();
    if (err != AGENTOS_SUCCESS)
        return err;

    return agentos_knowledge_graph_add_relation(g_binding_ctx->kg, entity_a, entity_b, relation_type, weight);
}

/**
 * @brief 绑定算子：将多个向量通过 Q 矩阵绑定，生成关联矩阵
 *
 * 接收 count 个向量（每个维度为 binder->dimension），
 * 通过 Q 矩阵进行线性变换后输出结果矩阵。
 * 同时在知识图谱中建立实体间的绑定关系。
 */
agentos_error_t agentos_binder_bind(agentos_binder_t *binder, const float **vectors, size_t count, float **out_result)
{

    if (!binder || !vectors || count == 0 || !out_result)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;
    if (binder->dimension == 0)
        return AGENTOS_EINVAL;

    uint32_t dim         = binder->dimension;
    size_t   result_size = (size_t) count * dim;

    *out_result = NULL;
    SAFE_MALLOC_ARRAY(*out_result, result_size, sizeof(float));
    if (!*out_result)
        return AGENTOS_ENOMEM;

    if (binder->bind_matrices && binder->Q)
    {
        for (size_t i = 0; i < count; i++)
        {
            const float *v = vectors[i];
            if (!v)
                continue;

            float *out_row = (*out_result) + i * dim;

            if (binder->use_complex && dim >= 2)
            {
                for (uint32_t j = 0; j + 1 < dim; j += 2)
                {
                    float re = 0.0f, im = 0.0f;
                    for (uint32_t k = 0; k + 1 < dim; k += 2)
                    {
                        float q_re = binder->Q[j * dim + k];
                        float q_im = binder->Q[j * dim + k + 1];
                        float v_re = v[k];
                        float v_im = v[k + 1];
                        re += q_re * v_re - q_im * v_im;
                        im += q_re * v_im + q_im * v_re;
                    }
                    out_row[j]     = re;
                    out_row[j + 1] = im;
                }
            }
            else
            {
                for (uint32_t j = 0; j < dim; j++)
                {
                    float sum = 0.0f;
                    for (uint32_t k = 0; k < dim; k++)
                    {
                        sum += binder->Q[j * dim + k] * v[k];
                    }
                    out_row[j] = sum;
                }
            }
        }
    }
    else
    {
        for (size_t i = 0; i < count; i++)
        {
            const float *v = vectors[i];
            if (!v)
                continue;
            AGENTOS_MEMCPY_SAFE((*out_result) + i * dim, v, dim * sizeof(float), dim * sizeof(float));
        }
    }

    return AGENTOS_SUCCESS;
}

void agentos_binder_cleanup(void)
{
    if (!g_binding_ctx)
        return;

    if (g_binding_ctx->kg)
    {
        agentos_knowledge_graph_destroy(g_binding_ctx->kg);
    }

    AGENTOS_FREE(g_binding_ctx);
    g_binding_ctx = NULL;
}
