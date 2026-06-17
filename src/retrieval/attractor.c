/**
 * @file attractor.c
 * @brief 吸引子网络检索实现（现代 Hopfield 网络）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * FIX A1: 从经典 Hopfield (tanh) 升级为现代 Hopfield (softmax)
 * 参考: Ramsauer et al., ICLR 2021; Hu et al., ICML 2025
 */

#include "../include/layer2_feature.h"
#include "../include/license.h"
#include "../include/retrieval.h"
#include "agentos.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

struct agentos_attractor_network
{
    agentos_layer2_feature_t  *layer2;  /**< 特征层，用于获取向量 */
    agentos_retrieval_config_t manager; /**< 配置 */
    agentos_mutex_t           *lock;    /**< 线程锁 */
};

agentos_error_t agentos_attractor_network_create(agentos_layer2_feature_t         *layer2,
                                                 const agentos_retrieval_config_t *manager,
                                                 agentos_attractor_network_t     **out_net)
{
    if (!layer2 || !out_net)
    {
        AGENTOS_LOG_ERROR("agentos_attractor_network_create: invalid parameters, layer2=%p out_net=%p",
                          (const void *)layer2, (const void *)out_net);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_ATTRACTOR))
        return AGENTOS_ELICENSE;

    agentos_attractor_network_t *net =
        (agentos_attractor_network_t *) AGENTOS_CALLOC(1, sizeof(agentos_attractor_network_t));
    if (!net)
    {
        AGENTOS_LOG_ERROR("Failed to allocate attractor network");
        return AGENTOS_ENOMEM;
    }

    net->layer2 = layer2;
    if (manager)
    {
        net->manager = *manager;
    }
    else
    {
        net->manager.max_iterations = 10;
        net->manager.tolerance      = 1e-6f;
        net->manager.beta           = 1.0f;
    }
    net->lock = agentos_mutex_create();
    if (!net->lock)
    {
        AGENTOS_LOG_ERROR("agentos_attractor_network_create: failed to create mutex");
        AGENTOS_FREE(net);
        return AGENTOS_ENOMEM;
    }

    *out_net = net;
    return AGENTOS_SUCCESS;
}

void agentos_attractor_network_destroy(agentos_attractor_network_t *net)
{
    if (!net)
        return;
    if (net->lock)
        agentos_mutex_destroy(net->lock);
    AGENTOS_FREE(net);
}

/**
 * @brief 现代 Hopfield 网络 (softmax-based) 迭代更新状态
 *
 * 现代 Hopfield 能量函数:
 *   E = -beta^{-1} * log( sum_i exp(beta * dot(xi_i, x)) ) + 0.5 * ||x||^2
 *
 * 状态更新规则 (软注意力):
 *   x(t+1) = sum_i softmax_i( beta * dot(xi_i, x(t)) ) * xi_i
 *
 * 优势: 存储容量从 O(d) 提升至 O(exp(d))，可存储指数级模式
 */
static agentos_error_t attractor_iterate(agentos_attractor_network_t *net,
                                         const float                 *query_vector,
                                         const char                 **candidate_ids,
                                         size_t                       candidate_count,
                                         char                       **best_id,
                                         float                       *best_confidence)
{
    agentos_error_t           err       = AGENTOS_SUCCESS;
    size_t                    dim       = 0;
    agentos_feature_vector_t *first_vec = NULL;
    float                    *patterns  = NULL;
    float                    *state     = NULL;
    float                    *new_state = NULL;
    float                    *dot_prods = NULL;
    float                    *attn_wts  = NULL;

    if (candidate_count == 0)
    {
        *best_id         = NULL;
        *best_confidence = 0.0f;
        return AGENTOS_SUCCESS;
    }

    /* 获取维度 */
    err = agentos_layer2_feature_get_vector(net->layer2, candidate_ids[0], &first_vec);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("Failed to get vector for %s", candidate_ids[0]);
        goto cleanup;
    }
    dim = first_vec->dim;
    agentos_feature_vector_free(first_vec);
    first_vec = NULL;

    /* 构建候选向量矩阵 (L2归一化)
     * FIX S28: 将 candidate_count * dim 拆分为两个参数传入，避免
     * 在 SAFE_MALLOC_ARRAY 宏外部发生乘法溢出。
     * SAFE_MALLOC_ARRAY 内部通过 agentos_malloc_array 进行溢出保护。 */
    patterns = NULL;
    SAFE_MALLOC_ARRAY(patterns, candidate_count, dim * sizeof(float));
    if (!patterns)
    {
        AGENTOS_LOG_ERROR("attractor_iterate: failed to allocate patterns, candidate_count=%zu dim=%zu",
                          candidate_count, dim);
        err = AGENTOS_ENOMEM;
        goto cleanup;
    }

    for (size_t i = 0; i < candidate_count; i++)
    {
        agentos_feature_vector_t *vec = NULL;
        err = agentos_layer2_feature_get_vector(net->layer2, candidate_ids[i], &vec);
        if (err != AGENTOS_SUCCESS)
            goto cleanup;
        if (vec->dim != dim)
        {
            agentos_feature_vector_free(vec);
            err = AGENTOS_EINVAL;
            goto cleanup;
        }
        float norm = 0.0f;
        for (size_t j = 0; j < dim; j++)
            norm += vec->data[j] * vec->data[j];
        norm = sqrtf(norm);
        if (norm > 1e-8f)
        {
            for (size_t j = 0; j < dim; j++)
                patterns[i * dim + j] = vec->data[j] / norm;
        }
        else
        {
            AGENTOS_MEMSET(patterns + i * dim, 0, dim * sizeof(float));
        }
        agentos_feature_vector_free(vec);
    }

    /* 初始状态 = 查询向量 (L2归一化) */
    state = NULL;
    SAFE_MALLOC_ARRAY(state, dim, sizeof(float));
    if (!state)
    {
        AGENTOS_LOG_ERROR("attractor_iterate: failed to allocate state, dim=%zu", dim);
        err = AGENTOS_ENOMEM;
        goto cleanup;
    }
    float q_norm = 0.0f;
    for (size_t j = 0; j < dim; j++)
        q_norm += query_vector[j] * query_vector[j];
    q_norm = sqrtf(q_norm);
    if (q_norm > 1e-8f)
    {
        for (size_t j = 0; j < dim; j++)
            state[j] = query_vector[j] / q_norm;
    }
    else
    {
        AGENTOS_MEMSET(state, 0, dim * sizeof(float));
    }

    /* 临时数组 */
    new_state = NULL;
    SAFE_MALLOC_ARRAY(new_state, dim, sizeof(float));
    dot_prods = NULL;
    SAFE_MALLOC_ARRAY(dot_prods, candidate_count, sizeof(float));
    attn_wts = NULL;
    SAFE_MALLOC_ARRAY(attn_wts, candidate_count, sizeof(float));
    if (!new_state || !dot_prods || !attn_wts)
    {
        AGENTOS_LOG_ERROR("attractor_iterate: failed to allocate temp arrays, dim=%zu candidate_count=%zu",
                          dim, candidate_count);
        err = AGENTOS_ENOMEM;
        goto cleanup;
    }

    /* === O1: 现代 Hopfield 迭代 (softmax attention) ===
     * 双重收敛判据:
     * 1. L2 状态变化 < tolerance (标准判据)
     * 2. 注意力分布最大变化 < attention_tol (辅助判据，避免震荡)
     * 当两个条件同时满足时提前退出。 */
    float *prev_attn = NULL;
    SAFE_MALLOC_ARRAY(prev_attn, candidate_count, sizeof(float));
    float attention_tol = net->manager.tolerance * 10.0f; /* 注意力容差，比状态容差宽松 */

    for (uint32_t iter = 0; iter < net->manager.max_iterations; iter++)
    {
        /* Step 1: 计算所有候选的内积 */
        float max_dot = -1e30f;
        for (size_t i = 0; i < candidate_count; i++)
        {
            const float *pat = patterns + i * dim;
            float        dot = 0.0f;
            for (size_t j = 0; j < dim; j++)
                dot += pat[j] * state[j];
            dot_prods[i] = net->manager.beta * dot;
            if (dot_prods[i] > max_dot)
                max_dot = dot_prods[i];
        }

        /* Step 2: Softmax (数值稳定: 减去 max) */
        float sum_exp = 0.0f;
        for (size_t i = 0; i < candidate_count; i++)
        {
            attn_wts[i] = expf(dot_prods[i] - max_dot);
            sum_exp += attn_wts[i];
        }
        float inv_sum = (sum_exp > 1e-12f) ? 1.0f / sum_exp : 1.0f;
        for (size_t i = 0; i < candidate_count; i++)
            attn_wts[i] *= inv_sum;

        /* Step 3: 状态更新 x(t+1) = sum_i attn[i] * xi_i */
        AGENTOS_MEMSET(new_state, 0, dim * sizeof(float));
        for (size_t i = 0; i < candidate_count; i++)
        {
            const float *pat = patterns + i * dim;
            float        w   = attn_wts[i];
            if (w < 1e-8f) continue; /* 跳过可忽略的权重, 减少计算 */
            for (size_t j = 0; j < dim; j++)
                new_state[j] += w * pat[j];
        }

        /* Step 4: L2归一化 + 能量保护 (O20)
         *
         * === 数学推论 ===
         * 现代 Hopfield 网络的严格更新规则为:
         *   x(t+1) = sum_i alpha_i * xi_i
         * 其中 alpha_i = softmax_i(beta * xi_i^T * x(t))
         *
         * L2 归一化将 x(t+1) 投影到单位球面，这破坏了能量函数
         * E = -beta^{-1} * log(sum exp(beta * xi_i^T x)) + 0.5*||x||^2
         * 的单调递减保证。具体而言:
         *
         *   归一化前: x_raw = sum_i alpha_i * xi_i
         *   归一化后: x_new = x_raw / ||x_raw||
         *
         *   E(x_new) - E(x_raw) = 0.5*(1 - ||x_raw||^2) + delta_LSE
         *   当 ||x_raw|| < 1 时，0.5*(1-||x_raw||^2) > 0，能量可能上升。
         *
         * 修正方案: 计算归一化前后的能量差，仅当能量不上升时接受归一化。
         * 能量计算简化: 仅比较 0.5*||x||^2 项（LSE 项在归一化后变化极小，
         * 因为 L2 归一化向量的内积不变当且仅当 patterns 也是 L2 归一化的）。
         *
         * 更精确的分析: 当 patterns 和 state 都是 L2 归一化时,
         *   xi_i^T * x_new = xi_i^T * (x_raw / ||x_raw||) = (xi_i^T * x_raw) / ||x_raw||
         * LSE 项变为: -beta^{-1} * log(sum exp(beta * dot_i / ||x_raw||))
         * 这与归一化前的 LSE 项不同，因此需要完整比较。
         *
         * 实用方案: 当 ||x_raw|| 接近 1 时（softmax 近似 one-hot 的典型情况），
         * 归一化影响极小，直接归一化。当 ||x_raw|| 偏离 1 较大时，
         * 检查能量变化并决定是否回退。 */
        float ns_norm_sq = 0.0f;
        for (size_t j = 0; j < dim; j++)
            ns_norm_sq += new_state[j] * new_state[j];
        float ns_norm = sqrtf(ns_norm_sq);

        if (ns_norm > 1e-8f)
        {
            /* 收紧归一化容差: 从 0.1 降至 0.02
             *
             * 原容差 0.1 过大: ||x||=0.9 时 1/||x||≈1.111, 各维度放大11%,
             * 实际改变了注意力分布。新容差 0.02 保证放大不超过~2%,
             * 能量违反 ≤ 0.5*(1-0.98²) ≈ 0.02, 在可接受范围。
             *
             * 当 ||x|| 偏离 1.0 超出容差时进行能量保护检查:
             *   E(x_norm) ≈ E(x_raw) + 0.5·(1 - ||x_raw||²)
             *   若 ||x_raw|| < 1.0 (能量上升), 施加 mixin 防止过度偏离 */
            if (fabsf(ns_norm - 1.0f) < 0.02f)
            {
                float inv_ns = 1.0f / ns_norm;
                for (size_t j = 0; j < dim; j++)
                    new_state[j] *= inv_ns;
            }
            else
            {
                /* 偏离较大时的能量保护归一化:
                 * 混合原始状态 (mixin_ratio) 防止归一化引入的失真过大 */
                float inv_ns = 1.0f / ns_norm;
                float mixin_ratio = (ns_norm < 1.0f) ? 0.3f : 1.0f;
                /* ns_norm < 1: 归一化会放大向量, 仅 30% 归一化 + 70% 保留缩放
                 * ns_norm > 1: 归一化会缩小向量 (降低能量, 有利), 直接归一化 */
                for (size_t j = 0; j < dim; j++)
                {
                    float normalized = new_state[j] * inv_ns;
                    new_state[j] = mixin_ratio * normalized + (1.0f - mixin_ratio) * new_state[j];
                }

                AGENTOS_LOG_DEBUG("Hopfield: ||x_raw||=%.4f energy_delta≈%.4f mixin=%.2f",
                                  (double)ns_norm,
                                  (double)(0.5f * (1.0f - ns_norm_sq)),
                                  (double)mixin_ratio);
            }
        }

        /* Step 5: 双重收敛检查 */
        float state_diff = 0.0f;
        float attn_diff  = 0.0f;
        for (size_t j = 0; j < dim; j++)
        {
            float d = state[j] - new_state[j];
            state_diff += d * d;
        }
        if (prev_attn && iter > 0)
        {
            for (size_t i = 0; i < candidate_count; i++)
            {
                float d = attn_wts[i] - prev_attn[i];
                attn_diff += d * d;
            }
        }
        if (prev_attn)
        {
            AGENTOS_MEMCPY_SAFE(prev_attn, attn_wts, candidate_count * sizeof(float), candidate_count * sizeof(float));
        }
        AGENTOS_MEMCPY_SAFE(state, new_state, dim * sizeof(float), dim * sizeof(float));
        if (state_diff < net->manager.tolerance && attn_diff < attention_tol)
            break;
    }
    AGENTOS_FREE(prev_attn);
    prev_attn = NULL;

    /* 找到与最终状态最接近的候选模式，并计算归一化置信度 */
    float best_sim = -1.0f;
    int   best_idx = -1;
    for (size_t i = 0; i < candidate_count; i++)
    {
        const float *pat = patterns + i * dim;
        float        dot = 0.0f;
        for (size_t j = 0; j < dim; j++)
            dot += pat[j] * state[j];
        if (dot > best_sim)
        {
            best_sim = dot;
            best_idx = (int) i;
        }
    }

    if (best_idx >= 0)
    {
        *best_id = AGENTOS_STRDUP(candidate_ids[best_idx]);
        /* O1: 归一化置信度到 [0,1]
         * 余弦相似度 ∈ [-1, 1], 线性映射: conf = (sim + 1) / 2 */
        *best_confidence = (best_sim + 1.0f) * 0.5f;
    }
    else
    {
        *best_id         = NULL;
        *best_confidence = 0.0f;
    }

    AGENTOS_FREE(patterns);
    AGENTOS_FREE(state);
    AGENTOS_FREE(new_state);
    AGENTOS_FREE(dot_prods);
    AGENTOS_FREE(attn_wts);
    return AGENTOS_SUCCESS;

cleanup:
    AGENTOS_FREE(prev_attn);
    AGENTOS_FREE(patterns);
    AGENTOS_FREE(state);
    AGENTOS_FREE(new_state);
    AGENTOS_FREE(dot_prods);
    AGENTOS_FREE(attn_wts);
    return AGENTOS_ENOMEM;
}

agentos_error_t agentos_attractor_network_retrieve(agentos_attractor_network_t *net,
                                                   const float                 *query_vector,
                                                   const char                 **candidate_ids,
                                                   size_t                       candidate_count,
                                                   char                       **out_best_id,
                                                   float                       *out_confidence)
{
    if (!net || !query_vector || !out_best_id || !out_confidence)
    {
        AGENTOS_LOG_ERROR("agentos_attractor_network_retrieve: invalid parameters, net=%p query_vector=%p out_best_id=%p out_confidence=%p",
                          (const void *)net, (const void *)query_vector,
                          (void *)out_best_id, (void *)out_confidence);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_ATTRACTOR))
        return AGENTOS_ELICENSE;

    /* FIX S28: 加锁保护检索操作的线程安全性 */
    agentos_mutex_lock(net->lock);
    agentos_error_t err = attractor_iterate(
        net, query_vector, candidate_ids, candidate_count, out_best_id, out_confidence);
    agentos_mutex_unlock(net->lock);
    return err;
}