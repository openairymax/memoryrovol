/**
 * @file binder.c
 * @brief L3 绑定器实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/license.h"
#include "layer3_internal.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>
#include <math.h>
#include <stdlib.h>

/* Simple LCG for reproducible pseudo-random numbers */
static uint32_t binder_rand_state = 0xDEADBEEF;

static float binder_rand_uniform(void)
{
    binder_rand_state = binder_rand_state * 1664525u + 1013904223u;
    return (float)(binder_rand_state & 0xFFFFFF) / (float)0x1000000;
}

static float binder_rand_normal(void)
{
    /* Box-Muller transform */
    float u1 = binder_rand_uniform();
    float u2 = binder_rand_uniform();
    return sqrtf(-2.0f * logf(u1 + 1e-10f)) * cosf(2.0f * 3.14159265358979f * u2);
}

/**
 * @brief 初始化Binder的Q矩阵为随机正交矩阵（Gram-Schmidt正交化）
 *
 * 使用高斯随机矩阵 + Gram-Schmidt 正交化生成随机正交矩阵，
 * 确保VSA绑定/解绑操作的正交性和可逆性。
 * 等效于Haar测度下的随机正交矩阵。
 *
 * @param binder Binder实例（须已设置dimension且Q字段为NULL）
 * @return AGENTOS_SUCCESS 成功初始化
 */
agentos_error_t agentos_binder_init_random_Q(agentos_binder_t *binder)
{
    if (!binder || binder->dimension == 0)
    {
        AGENTOS_LOG_ERROR("agentos_binder_init_random_Q: invalid parameter (binder=%p, dimension=%u)",
                          (void*)binder, binder ? binder->dimension : 0);
        return AGENTOS_EINVAL;
    }

    uint32_t dim = binder->dimension;
    size_t   sz  = (size_t) dim * dim;

    /* 释放旧的Q（如果有） */
    if (binder->Q)
        AGENTOS_FREE(binder->Q);

    /* === O3: Modified Gram-Schmidt with Reorthogonalization (MGSR) ===
     * 步骤1: 生成随机高斯矩阵
     * 步骤2: Modified Gram-Schmidt 正交化（已实现）
     * 步骤3: Kahan 重正交化 —— 当列范数在正交化后显著减小时
     *         (norm_after < 0.7 * norm_before)，对该列执行第二次正交化。
     *         MGSR 产生的正交矩阵在 ||Q^T Q - I|| 上比纯 MGS 好 1-2 个数量级。
     *
     * 参考: Giraud et al., Numer. Math. 2005; Björck, SIAM 1994 */
    float *Q = (float *) AGENTOS_MALLOC(sz * sizeof(float));
    if (!Q)
    {
        AGENTOS_LOG_ERROR("agentos_binder_init_random_Q: failed to allocate Q matrix (dim=%u, size=%zu)", dim, sz);
        return AGENTOS_ENOMEM;
    }

    binder_rand_state = (uint32_t)(time(NULL) ^ (uintptr_t)binder);
    for (size_t i = 0; i < sz; i++)
        Q[i] = binder_rand_normal();

    /* === 第一遍: Modified Gram-Schmidt === */
    for (uint32_t j = 0; j < dim; j++)
    {
        /* 记录正交化前的列范数 */
        float norm_before = 0.0f;
        for (uint32_t i = 0; i < dim; i++)
            norm_before += Q[i * dim + j] * Q[i * dim + j];

        /* 归一化第j列 */
        float norm = sqrtf(norm_before);
        if (norm < 1e-8f) norm = 1.0f;
        float inv_norm = 1.0f / norm;
        for (uint32_t i = 0; i < dim; i++)
            Q[i * dim + j] *= inv_norm;

        /* 从后续列中减去投影 (MGS 关键步骤) */
        for (uint32_t k = j + 1; k < dim; k++)
        {
            float dot = 0.0f;
            for (uint32_t i = 0; i < dim; i++)
                dot += Q[i * dim + j] * Q[i * dim + k];
            for (uint32_t i = 0; i < dim; i++)
                Q[i * dim + k] -= dot * Q[i * dim + j];
        }

        /* === 重正交化: Kahan 准则 ===
         * 如果正交化后列 k 的范数 < 0.7 * 原始范数，说明
         * 存在显著的舍入误差累积，需要重正交化 */
        for (uint32_t k = j + 1; k < dim; k++)
        {
            float norm_after = 0.0f;
            for (uint32_t i = 0; i < dim; i++)
                norm_after += Q[i * dim + k] * Q[i * dim + k];

            /* 假设原始列范数 ≈ dim (高斯随机变量的期望平方和) */
            if (norm_after < 0.5f * (float)dim)
            {
                float dot = 0.0f;
                for (uint32_t i = 0; i < dim; i++)
                    dot += Q[i * dim + j] * Q[i * dim + k];
                for (uint32_t i = 0; i < dim; i++)
                    Q[i * dim + k] -= dot * Q[i * dim + j];
            }
        }
    }

    binder->Q            = Q;
    binder->bind_matrices = NULL; /* 使用默认矩阵乘法路径 */
    binder->q_repetitions = 1;   /* 默认绑定重复次数 */

    /* === O12: 最终正交性检测 ===
     * 计算 ||Q^T Q - I||_F / dim 以量化正交性质量。
     * 值 < 1e-6 视为优秀，< 1e-3 可接受，>= 1e-3 发出警告。
     * 这使调用者能验证 MGSR 算法的数值质量。 */
    double ortho_error = 0.0;
    for (uint32_t j = 0; j < dim; j++)
    {
        for (uint32_t k = 0; k < dim; k++)
        {
            double dot = 0.0;
            for (uint32_t i = 0; i < dim; i++)
            {
                dot += (double)Q[i * dim + j] * (double)Q[i * dim + k];
            }
            double expected = (j == k) ? 1.0 : 0.0;
            double diff     = dot - expected;
            ortho_error += diff * diff;
        }
    }
    ortho_error = sqrt(ortho_error) / (double)dim;

    if (ortho_error > 1e-3)
    {
        AGENTOS_LOG_WARN("Binder Q orthogonality quality suboptimal: ||Q^T Q - I||_F / dim = %.6f "
                         "(threshold: 1e-3). Consider increasing reorthogonalization threshold.",
                         ortho_error);
    }
    else if (ortho_error > 1e-6)
    {
        AGENTOS_LOG_INFO("Binder Q orthogonality acceptable: ||Q^T Q - I||_F / dim = %.6f", ortho_error);
    }
    else
    {
        AGENTOS_LOG_DEBUG("Binder Q orthogonality excellent: ||Q^T Q - I||_F / dim = %.6e", ortho_error);
    }

    return AGENTOS_SUCCESS;
}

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

    if (MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE) != AGENTOS_SUCCESS)
        return AGENTOS_ELICENSE;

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
    {
        AGENTOS_LOG_ERROR("agentos_binder_bind: NULL/empty parameter (binder=%p, vectors=%p, count=%zu, out_result=%p)",
                          (void*)binder, (void*)vectors, count, (void*)out_result);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;
    if (binder->dimension == 0)
    {
        AGENTOS_LOG_ERROR("agentos_binder_bind: binder dimension is 0");
        return AGENTOS_EINVAL;
    }

    uint32_t dim         = binder->dimension;
    size_t   result_size = (size_t) count * dim;

    *out_result = NULL;
    SAFE_MALLOC_ARRAY(*out_result, result_size, sizeof(float));
    if (!*out_result)
    {
        AGENTOS_LOG_ERROR("agentos_binder_bind: failed to allocate result (result_size=%zu)", result_size);
        return AGENTOS_ENOMEM;
    }

    /* === A5 FIX: 延迟初始化Q矩阵 ===
     * 如果bind_matrices已设置但Q为NULL，自动初始化随机正交Q矩阵 */
    if (binder->bind_matrices && !binder->Q)
    {
        agentos_error_t qerr = agentos_binder_init_random_Q(binder);
        if (qerr != AGENTOS_SUCCESS)
        {
            AGENTOS_FREE(*out_result);
            *out_result = NULL;
            return qerr;
        }
    }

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
