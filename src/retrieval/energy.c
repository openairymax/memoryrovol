/**
 * @file energy.c
 * @brief 能量函数计算（用于吸引子网络和遗忘）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/forgetting.h"
#include "../include/layer2_feature.h"
#include "../include/retrieval.h"
#include "airy_rt.h"

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>

/**
 * @brief 现代 Hopfield 网络能量函数（softmax-based）
 *
 * 现代 Hopfield 能量函数 (Ramsauer et al., ICLR 2021):
 *   E = -beta^{-1} * log( sum_i exp(beta * dot(xi_i, x)) ) + 0.5 * ||x||^2
 *
 * 当 beta -> infinity 时，退化为经典 Hopfield 能量:
 *   E -> -max_i dot(xi_i, x) + 0.5 * ||x||^2
 *
 * @param state    当前状态向量 (L2归一化)
 * @param patterns 存储模式矩阵 (L2归一化)，大小为 n * dim
 * @param n        模式数量
 * @param dim      向量维度
 * @param beta     逆温度参数 (beta > 0)。beta 越大，softmax 越接近 argmax，
 *                 即吸引子盆地越尖锐。建议与吸引子网络的 beta 保持一致。
 * @return 能量值 (越低越稳定)
 *
 * 数值稳定性: 使用 log-sum-exp trick，减去 max_dot 防止 exp 溢出。
 */
float airy_mr_energy_hopfield(const float *state, const float *patterns, size_t n, size_t dim, float beta)
{
    if (beta <= 0.0f) beta = 1.0f; /* 安全回退 */
    if (n == 0 || dim == 0) return 0.0f;

    /* === O8: 一次遍历存储所有 dot products，避免双重计算 ===
     * 原实现: 第一次扫描找 max_dot, 第二次扫描计算 exp
     * 优化后: 一次扫描完成 dot 计算+max 跟踪, 第二次仅做 exp
     * 对于 L2 归一化向量，内积 = 余弦相似度 ∈ [-1, 1] */

    /* 动态分配，避免大向量栈溢出 */
    float *dots = (float *) AIRY_MALLOC(n * sizeof(float));
    if (!dots)
    {
        /* 回退到原始两遍扫描 */
        float max_dot = -1e30f;
        for (size_t mu = 0; mu < n; mu++)
        {
            const float *pat = patterns + mu * dim;
            float        dot = 0.0f;
            for (size_t i = 0; i < dim; i++)
                dot += pat[i] * state[i];
            if (beta * dot > max_dot)
                max_dot = beta * dot;
        }

        float sum_exp = 0.0f;
        for (size_t mu = 0; mu < n; mu++)
        {
            const float *pat = patterns + mu * dim;
            float        dot = 0.0f;
            for (size_t i = 0; i < dim; i++)
                dot += pat[i] * state[i];
            sum_exp += expf(beta * dot - max_dot);
        }

        float logsumexp = max_dot + logf(sum_exp);
        float norm_sq = 0.0f;
        for (size_t i = 0; i < dim; i++)
            norm_sq += state[i] * state[i];
        return -logsumexp / beta + 0.5f * norm_sq;
    }

    /* Step 1: 一次扫描计算所有内积并跟踪 max */
    float max_dot = -1e30f;
    for (size_t mu = 0; mu < n; mu++)
    {
        const float *pat = patterns + mu * dim;
        float        dot = 0.0f;
        for (size_t i = 0; i < dim; i++)
            dot += pat[i] * state[i];
        dots[mu] = beta * dot;
        if (dots[mu] > max_dot)
            max_dot = dots[mu];
    }

    /* Step 2: logsumexp (复用存储的内积) */
    float sum_exp = 0.0f;
    for (size_t mu = 0; mu < n; mu++)
        sum_exp += expf(dots[mu] - max_dot);

    float logsumexp = max_dot + logf(sum_exp);

    /* Step 3: 0.5 * ||x||^2 */
    float norm_sq = 0.0f;
    for (size_t i = 0; i < dim; i++)
        norm_sq += state[i] * state[i];

    AIRY_FREE(dots);

    return -logsumexp / beta + 0.5f * norm_sq;
}

/* OSS 模式不含遗忘引擎（L3/L4/forgetting 为 PRO 特性），
 * airy_mr_energy_memory 依赖 airy_mr_forgetting_get_weight，
 * 仅在非 OSS 构建下编译，避免链接失败。 */
#if !defined(MEMORYROVOL_OSS)
float airy_mr_energy_memory(airy_mr_forgetting_engine_t *forgetting, const char *record_id)
{

    if (!forgetting || !record_id)
        return 0.0f;
    float weight = 0.0f;
    if (airy_mr_forgetting_get_weight(forgetting, record_id, &weight) == AIRY_SUCCESS)
    {
        return 1.0f - weight;
    }
    return 0.0f;
}
#endif /* !MEMORYROVOL_OSS */
