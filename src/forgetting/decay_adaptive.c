/**
 * @file decay_adaptive.c
 * @brief 遗忘策略的自适应学习（样本环、lambda 梯度调整与四条公开 API）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.73：从 620 行的 decay.c 拆出。样本容量、学习率上下限与梯度方向
 * 均原样保留：actual > predicted（低估访问率）时减小 lambda 以减慢遗忘；
 * lambda 限定在 [MIN_LAMBDA, MAX_LAMBDA]；历史环容量 100，避免 memmove。
 * 样本环与状态结构在 forgetting_internal.h，三条内部函数去 static 短名化。
 */

#include "../include/layer1_raw.h"
#include "../include/license.h"
#include "airy_rt.h"
#include "forgetting_internal.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <time.h>

#define DEFAULT_LEARNING_RATE 0.05f /* 默认学习率 */
#define MIN_LAMBDA 0.001f           /* 最小lambda值 */
#define MAX_LAMBDA 1.0f             /* 最大lambda值 */

/**
 * 初始化自适应学习状态
 */
void mr_adapt_init(adaptive_state_t *state)
{
    if (!state)
        return;

    AIRY_MEMSET(state, 0, sizeof(adaptive_state_t));
    state->learning_rate = DEFAULT_LEARNING_RATE;
    state->enabled       = 0; /* 默认禁用 */
}

/**
 * 记录一个样本用于自适应学习
 * @param state 自适应状态
 * @param record_id 记录ID
 * @param predicted 预测的遗忘权重
 * @param actual 实际的访问情况（1=被访问，0=未被访问）
 */
void mr_adapt_sample(adaptive_state_t *state, const char *record_id, float predicted, int actual_accessed)
{
    if (!state || !state->enabled || !record_id)
        return;

    adaptive_record_t *record = &state->samples[state->sample_index];

    /* 记录样本数据 */
    AIRY_STRNCPY_TERM(record->record_id, record_id, sizeof(record->record_id));
    record->record_id[sizeof(record->record_id) - 1] = '\0';
    record->predicted_weight                         = predicted;
    record->actual_access_rate                       = actual_accessed ? 1.0f : 0.0f;
    record->timestamp                                = (uint64_t) time(NULL);

    /* 更新索引（环形缓冲） */
    state->sample_index = (state->sample_index + 1) % ADAPTIVE_SAMPLE_SIZE;
    if (state->sample_count < ADAPTIVE_SAMPLE_SIZE)
    {
        state->sample_count++;
    }
}

/**
 * 基于历史样本调整lambda参数
 * @param engine 遗忘引擎实例
 * @return 调整后的lambda值
 */
float mr_adapt_lambda(airy_mr_forgetting_engine_t *engine)
{
    adaptive_state_t *state = ADAPTIVE(engine);

    /* 检查是否有足够的数据 */
    if (state->sample_count < ADAPTIVE_SAMPLE_SIZE / 2)
    {
        return engine->manager.lambda; /* 数据不足，不调整 */
    }

    /* === O11: 合并两次遍历为单次遍历 ===
     * 原实现: 第一次遍历计算 total_error (行249-257),
     *         第二次遍历计算 actual_avg / predicted_avg (行274-278)
     * 优化后: 单次遍历同时收集所有统计量 */
    float total_error   = 0.0f;
    float actual_sum    = 0.0f;
    float predicted_sum = 0.0f;
    size_t valid_samples = 0;

    for (size_t i = 0; i < state->sample_count; i++)
    {
        adaptive_record_t *record = &state->samples[i];

        float error = fabsf(record->predicted_weight - record->actual_access_rate);
        total_error += error;
        actual_sum    += record->actual_access_rate;
        predicted_sum += record->predicted_weight;
        valid_samples++;
    }

    if (valid_samples == 0)
        return engine->manager.lambda;

    /* 更新平均误差 */
    state->avg_error = total_error / (float) valid_samples;

    float actual_avg    = actual_sum / (float) valid_samples;
    float predicted_avg = predicted_sum / (float) valid_samples;

    /* === FIX S29: 自适应 lambda 梯度方向修正 ===
     * 艾宾浩斯公式: R = exp(-lambda * t)
     * 当 actual > predicted（低估了访问率）时，需要减慢遗忘
     * 即减小 lambda 使预测权重上升。
     * diff = actual - predicted > 0 => 需要减小 lambda
     * 因此: new_lambda = lambda - adjustment (而非 + adjustment)
     */
    float diff = actual_avg - predicted_avg;
    float adjustment = diff * state->learning_rate;

    float new_lambda = engine->manager.lambda - adjustment;

    /* 限制lambda范围 */
    if (new_lambda < MIN_LAMBDA)
        new_lambda = MIN_LAMBDA;
    if (new_lambda > MAX_LAMBDA)
        new_lambda = MAX_LAMBDA;

    /* === O6: 环形缓冲区记录lambda历史，消除O(n)的memmove === */
    state->lambda_history[state->history_index] = new_lambda;
    state->history_index = (state->history_index + 1) % 100;
    if (state->history_count < 100)
        state->history_count++;

    state->total_adjustments++;

    return new_lambda;
}

/**
 * @brief 启用或禁用自适应学习功能
 * @param engine 遗忘引擎实例
 * @param enable 是否启用（1=启用，0=禁用）
 * @param learning_rate 学习率（0.0-1.0），仅在启用时有效
 * @return 错误码
 */
airy_err_t airy_mr_forgetting_enable_adaptive(airy_mr_forgetting_engine_t *engine, int enable, float learning_rate)
{

    if (!engine)
        return AIRY_EINVAL;

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_FORGETTING))
        return AIRY_ELICENSE;

    airy_mr_mutex_lock(engine->lock);

    ADAPTIVE(engine)->enabled = enable;

    if (enable)
    {
        /* 验证并设置学习率 */
        if (learning_rate < 0.001f || learning_rate > 1.0f)
        {
            learning_rate = DEFAULT_LEARNING_RATE; /* 使用默认值 */
        }
        ADAPTIVE(engine)->learning_rate = learning_rate;

        /* 如果之前未初始化，现在初始化 */
        if (ADAPTIVE(engine)->sample_count == 0 && ADAPTIVE(engine)->sample_index == 0)
        {
            mr_adapt_init(ADAPTIVE(engine));
            ADAPTIVE(engine)->enabled       = 1;
            ADAPTIVE(engine)->learning_rate = learning_rate;
        }
    }

    airy_mr_mutex_unlock(engine->lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 获取自适应学习状态信息
 * @param engine 遗忘引擎实例
 * @param[out] sample_count 当前样本数量
 * @param[out] total_adjustments 总调整次数
 * @param[out] avg_error 平均预测误差
 * @param[out] current_lambda 当前的lambda值
 * @return 错误码
 */
airy_err_t airy_mr_forgetting_get_adaptive_stats(airy_mr_forgetting_engine_t *engine,
                                                      size_t                      *sample_count,
                                                      uint64_t                    *total_adjustments,
                                                      float                       *avg_error,
                                                      float                       *current_lambda)
{

    if (!engine)
        return AIRY_EINVAL;

    if (sample_count)
        *sample_count = ADAPTIVE(engine)->sample_count;
    if (total_adjustments)
        *total_adjustments = ADAPTIVE(engine)->total_adjustments;
    if (avg_error)
        *avg_error = ADAPTIVE(engine)->avg_error;
    if (current_lambda)
        *current_lambda = engine->manager.lambda;

    return AIRY_SUCCESS;
}

/**
 * @brief 显式触发自适应遗忘引擎的 lambda 更新
 *
 * 将 adapt_lambda 从 get_weight 中分离，消除"获取权重"函数的副作用。
 * 调用方应定期调用此函数来更新自适应参数，而非依赖 get_weight 隐式更新。
 */
airy_err_t airy_mr_forgetting_update_adaptive(airy_mr_forgetting_engine_t *engine, const char *record_id)
{

    if (!engine || !record_id)
        return AIRY_EINVAL;

    adaptive_state_t *state = ADAPTIVE(engine);

    if (!state->enabled)
        return AIRY_SUCCESS;

    /* 检查是否有足够的数据 */
    if (state->sample_count < ADAPTIVE_SAMPLE_SIZE / 2)
    {
        return AIRY_SUCCESS; /* 数据不足，不调整 */
    }

    airy_mr_mutex_lock(engine->lock);

    float new_lambda = mr_adapt_lambda(engine);
    if (fabs(new_lambda - engine->manager.lambda) > 0.0001)
    {
        engine->manager.lambda = new_lambda;
    }

    airy_mr_mutex_unlock(engine->lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 重置自适应学习状态
 * @param engine 遗忘引擎实例
 * @return 错误码
 */
airy_err_t airy_mr_forgetting_reset_adaptive(airy_mr_forgetting_engine_t *engine)
{
    if (!engine)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(engine->lock);
    mr_adapt_init(ADAPTIVE(engine));
    /* 恢复默认lambda值 */
    engine->manager.lambda = 0.01f; /* 默认值 */
    airy_mr_mutex_unlock(engine->lock);

    return AIRY_SUCCESS;
}
