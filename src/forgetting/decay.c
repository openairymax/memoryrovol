/**
 * @file decay.c
 * @brief 遗忘衰减计算（基于艾宾浩斯曲线，支持自适应学习）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/layer1_raw.h"
#include "../include/layer2_feature.h"
#include "../include/license.h"
#include "agentos.h"
#include "forgetting_internal.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ADAPTIVE_SAMPLE_SIZE 50     /* 自适应学习所需的最小样本数 */
#define DEFAULT_LEARNING_RATE 0.05f /* 默认学习率 */
#define MIN_LAMBDA 0.001f           /* 最小lambda值 */
#define MAX_LAMBDA 1.0f             /* 最大lambda值 */

/* === O12: 预计算 exp(-x) 查表加速 ===
 * 覆盖 x ∈ [0, EXP_TABLE_MAX_X]，步长 EXP_TABLE_STEP。
 * exp(-20) ≈ 2e-9，超出范围的 x 直接返回 0.0。
 * 使用线性插值处理表内非精确值，误差 < 1e-6。 */
#define EXP_TABLE_MAX_X 20.0
#define EXP_TABLE_STEP  0.001
#define EXP_TABLE_SIZE  20001 /* ceil(EXP_TABLE_MAX_X / EXP_TABLE_STEP) + 1 */

static double g_exp_table[EXP_TABLE_SIZE];
static int    g_exp_table_initialized = 0;

static void exp_table_init(void)
{
    for (size_t i = 0; i < EXP_TABLE_SIZE; i++)
    {
        double x         = (double)i * EXP_TABLE_STEP;
        g_exp_table[i]   = exp(-x);
    }
    g_exp_table_initialized = 1;
}

/* 查表 exp(-x)，线性插值（供 decay.c / prune.c 共享） */
double exp_table_lookup(double x)
{
    if (x <= 0.0)
        return 1.0;
    if (x >= EXP_TABLE_MAX_X)
        return 0.0;

    double  idx_f   = x / EXP_TABLE_STEP;
    size_t  idx_lo  = (size_t)idx_f;
    size_t  idx_hi  = idx_lo + 1;
    double  frac    = idx_f - (double)idx_lo;

    return g_exp_table[idx_lo] * (1.0 - frac) + g_exp_table[idx_hi] * frac;
}

/**
 * @brief 自适应学习历史记录
 */
typedef struct adaptive_record
{
    char     record_id[64];      /* 记录ID */
    float    predicted_weight;   /* 预测权重 */
    float    actual_access_rate; /* 实际访问率（0-1） */
    uint64_t timestamp;          /* 记录时间戳 */
} adaptive_record_t;

/**
 * @brief 自适应学习状态
 */
typedef struct adaptive_state
{
    adaptive_record_t samples[ADAPTIVE_SAMPLE_SIZE]; /* 样本缓冲区 */
    size_t            sample_count;                  /* 当前样本数 */
    size_t            sample_index;                  /* 写入索引（环形） */
    float             learning_rate;                 /* 学习率 */
    int               enabled;                       /* 是否启用自适应 */
    uint64_t          total_adjustments;             /* 总调整次数 */
    float             avg_error;                     /* 平均预测误差 */
    float             lambda_history[100];           /* lambda变化历史（环形缓冲区） */
    size_t            history_count;                 /* 已写入总数（上限100） */
    size_t            history_index;                 /* 环形缓冲写入位置 */
} adaptive_state_t;

static void init_adaptive_state(adaptive_state_t *state);

#define ADAPTIVE(engine) ((adaptive_state_t *) (engine)->adaptive)

agentos_error_t agentos_forgetting_create(const agentos_forgetting_config_t *manager,
                                          agentos_layer1_raw_t              *layer1,
                                          agentos_layer2_feature_t          *layer2,
                                          agentos_raw_metadata_db_t         *meta_db,
                                          agentos_forgetting_engine_t      **out_engine)
{

    if (!layer1 || !out_engine)
        return AGENTOS_EINVAL;

    MR_LICENSE_CHECK(AGENTOS_FEATURE_FORGETTING);

    /* === O12: 确保 exp 查表已初始化（线程安全：多次调用幂等） === */
    if (!g_exp_table_initialized)
        exp_table_init();

    agentos_forgetting_engine_t *eng =
        (agentos_forgetting_engine_t *) AGENTOS_CALLOC(1, sizeof(agentos_forgetting_engine_t));
    if (!eng)
    {
        AGENTOS_LOG_ERROR("Failed to allocate forgetting engine");
        return AGENTOS_ENOMEM;
    }

    if (manager)
    {
        eng->manager = *manager;
    }
    else
    {
        eng->manager.strategy           = AGENTOS_FORGET_EBBINGHAUS;
        eng->manager.lambda             = 0.01;
        eng->manager.threshold          = 0.3;
        eng->manager.min_access         = 1;
        eng->manager.check_interval_sec = 3600;
#ifdef _WIN32
        {
            const char *progdata = getenv("PROGRAMDATA");
            if (progdata && *progdata)
            {
                char buf[512];
                snprintf(buf, sizeof(buf), "%s\\AgentRT\\archive", progdata);
                eng->manager.archive_path = AGENTOS_STRDUP(buf);
            }
            else
            {
                eng->manager.archive_path = AGENTOS_STRDUP("AgentRT\\archive");
            }
        }
#else
        {
            const char *xdg = getenv("XDG_DATA_HOME");
            if (xdg && *xdg)
            {
                char buf[512];
                snprintf(buf, sizeof(buf), "%s/agentos/archive", xdg);
                eng->manager.archive_path = AGENTOS_STRDUP(buf);
            }
            else
            {
                const char *home = getenv("HOME");
                if (home && *home)
                {
                    char buf[512];
                    snprintf(buf, sizeof(buf), "%s/.local/share/agentos/archive", home);
                    eng->manager.archive_path = AGENTOS_STRDUP(buf);
                }
                else
                {
                    eng->manager.archive_path = AGENTOS_STRDUP("agentos/archive");
                }
            }
        }
#endif
    }

    eng->layer1  = layer1;
    eng->layer2  = layer2;
    eng->meta_db = meta_db;
    eng->lock    = agentos_mutex_create();
    if (!eng->lock)
    {
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }

    eng->adaptive = AGENTOS_CALLOC(1, sizeof(adaptive_state_t));
    if (!eng->adaptive)
    {
        agentos_mutex_destroy(eng->lock);
        AGENTOS_FREE(eng);
        return AGENTOS_ENOMEM;
    }
    init_adaptive_state(ADAPTIVE(eng));

    *out_engine = eng;
    return AGENTOS_SUCCESS;
}

void agentos_forgetting_destroy(agentos_forgetting_engine_t *engine)
{
    if (!engine)
        return;
    agentos_forgetting_stop_auto(engine);
    if (engine->adaptive)
        AGENTOS_FREE(engine->adaptive);
    if (engine->manager.archive_path)
    {
        char *p = (char *) engine->manager.archive_path;
        AGENTOS_FREE(p);
    }
    if (engine->lock)
        agentos_mutex_destroy(engine->lock);
    AGENTOS_FREE(engine);
}

/**
 * 艾宾浩斯遗忘曲线：R = exp(-λ * t)  (t 单位为秒)
 *
 * === O12: 使用预计算查表法替代 exp() 调用 ===
 * 通过线性插值查表，避免每次调用 libm exp() 的开销。
 * 对于高频调用的遗忘权重计算场景，可显著降低 CPU 占用。
 */
static double ebbinghaus_weight(double lambda, uint64_t last_access, uint64_t now)
{
    double age_sec = (now - last_access) / 1e9; /* 纳秒转秒 */
    return exp_table_lookup(lambda * age_sec);
}

/**
 * 基于访问次数的遗忘：权重 = min(1.0, access_count / min_access)
 */
static double access_weight(uint32_t access_count, uint32_t min_access)
{
    if (min_access == 0)
        return 0.0;
    return (access_count >= min_access) ? 1.0 : (double) access_count / (double) min_access;
}

/**
 * 初始化自适应学习状态
 */
static void init_adaptive_state(adaptive_state_t *state)
{
    if (!state)
        return;

    AGENTOS_MEMSET(state, 0, sizeof(adaptive_state_t));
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
static void record_adaptive_sample(adaptive_state_t *state, const char *record_id, float predicted, int actual_accessed)
{
    if (!state || !state->enabled || !record_id)
        return;

    adaptive_record_t *record = &state->samples[state->sample_index];

    /* 记录样本数据 */
    AGENTOS_STRNCPY_TERM(record->record_id, record_id, sizeof(record->record_id));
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
static float adapt_lambda(agentos_forgetting_engine_t *engine)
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

agentos_error_t agentos_forgetting_get_weight(agentos_forgetting_engine_t *engine,
                                              const char                  *record_id,
                                              float                       *out_weight)
{

    if (!engine || !record_id || !out_weight)
        return AGENTOS_EINVAL;

    uint64_t now    = agentos_time_monotonic_ns();
    double   weight = 1.0;

    float effective_lambda = engine->manager.lambda;

    if (engine->meta_db)
    {
        agentos_raw_metadata_t *meta = NULL;
        agentos_error_t         err  = agentos_raw_metadata_db_query(engine->meta_db, record_id, &meta);
        if (err == AGENTOS_SUCCESS && meta)
        {
            /* === S22 FIX: 使用 last_access 而非 modified_ns 作为最后访问时间 ===
             * modified_ns 表示元数据最后修改时间，last_access 才是
             * 记录最后被访问/检索的时间。遗忘权重应基于访问热度，
             * 而非元数据修改频率。 */
            uint64_t last_access = meta->last_access > 0 ? meta->last_access
                                  : (meta->modified_ns > 0 ? meta->modified_ns : meta->created_ns);

            switch (engine->manager.strategy)
            {
            case AGENTOS_FORGET_EBBINGHAUS:
                weight = ebbinghaus_weight(effective_lambda, last_access, now);
                break;
            case AGENTOS_FORGET_LINEAR:
            {
                double age_sec = (now - last_access) / 1e9;
                weight         = 1.0 - effective_lambda * age_sec;
                if (weight < 0)
                    weight = 0.0;
            }
            break;
            case AGENTOS_FORGET_ACCESS_BASED:
                weight = access_weight(meta->access_count, engine->manager.min_access);
                break;
            default:
                weight = 1.0;
                break;
            }

            *out_weight = (float) weight;

            if (ADAPTIVE(engine)->enabled)
            {
                int accessed = (weight > engine->manager.threshold) ? 1 : 0;
                record_adaptive_sample(ADAPTIVE(engine), record_id, (float) weight, accessed);
            }

            agentos_raw_metadata_free(meta);
            return AGENTOS_SUCCESS;
        }
    }

    switch (engine->manager.strategy)
    {
    case AGENTOS_FORGET_EBBINGHAUS:
    case AGENTOS_FORGET_LINEAR:
        weight = 1.0;
        break;
    case AGENTOS_FORGET_ACCESS_BASED:
        weight = access_weight(1, engine->manager.min_access);
        break;
    default:
        weight = 1.0;
        break;
    }

    *out_weight = (float) weight;
    return AGENTOS_SUCCESS;
}

/* 自动裁剪线程函数（在 prune.c 中实现） */
static void *auto_worker(void *arg)
{
    agentos_forgetting_engine_t *eng = (agentos_forgetting_engine_t *) arg;
    while (eng->auto_running)
    {
        agentos_task_sleep(eng->manager.check_interval_sec * 1000);
        agentos_forgetting_prune(eng, NULL);
    }
    return NULL;
}

agentos_error_t agentos_forgetting_start_auto(agentos_forgetting_engine_t *engine)
{
    if (!engine)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_FORGETTING))
        return AGENTOS_ELICENSE;
    if (engine->auto_running)
        return AGENTOS_SUCCESS;
    engine->auto_running = 1;
    if (agentos_thread_create(&engine->auto_thread, auto_worker, engine) != 0)
    {
        engine->auto_running = 0;
        return AGENTOS_ENOMEM;
    }
    return AGENTOS_SUCCESS;
}

void agentos_forgetting_stop_auto(agentos_forgetting_engine_t *engine)
{
    if (!engine || !engine->auto_running)
        return;
    engine->auto_running = 0;
    agentos_thread_join(engine->auto_thread, NULL);
}

/**
 * @brief 启用或禁用自适应学习功能
 * @param engine 遗忘引擎实例
 * @param enable 是否启用（1=启用，0=禁用）
 * @param learning_rate 学习率（0.0-1.0），仅在启用时有效
 * @return 错误码
 */
agentos_error_t agentos_forgetting_enable_adaptive(agentos_forgetting_engine_t *engine, int enable, float learning_rate)
{

    if (!engine)
        return AGENTOS_EINVAL;

    MR_LICENSE_CHECK(AGENTOS_FEATURE_FORGETTING);

    agentos_mutex_lock(engine->lock);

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
            init_adaptive_state(ADAPTIVE(engine));
            ADAPTIVE(engine)->enabled       = 1;
            ADAPTIVE(engine)->learning_rate = learning_rate;
        }
    }

    agentos_mutex_unlock(engine->lock);

    return AGENTOS_SUCCESS;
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
agentos_error_t agentos_forgetting_get_adaptive_stats(agentos_forgetting_engine_t *engine,
                                                      size_t                      *sample_count,
                                                      uint64_t                    *total_adjustments,
                                                      float                       *avg_error,
                                                      float                       *current_lambda)
{

    if (!engine)
        return AGENTOS_EINVAL;

    if (sample_count)
        *sample_count = ADAPTIVE(engine)->sample_count;
    if (total_adjustments)
        *total_adjustments = ADAPTIVE(engine)->total_adjustments;
    if (avg_error)
        *avg_error = ADAPTIVE(engine)->avg_error;
    if (current_lambda)
        *current_lambda = engine->manager.lambda;

    return AGENTOS_SUCCESS;
}

/**
 * @brief 显式触发自适应遗忘引擎的 lambda 更新
 *
 * 将 adapt_lambda 从 get_weight 中分离，消除"获取权重"函数的副作用。
 * 调用方应定期调用此函数来更新自适应参数，而非依赖 get_weight 隐式更新。
 */
agentos_error_t agentos_forgetting_update_adaptive(agentos_forgetting_engine_t *engine, const char *record_id)
{

    if (!engine || !record_id)
        return AGENTOS_EINVAL;

    adaptive_state_t *state = ADAPTIVE(engine);

    if (!state->enabled)
        return AGENTOS_SUCCESS;

    /* 检查是否有足够的数据 */
    if (state->sample_count < ADAPTIVE_SAMPLE_SIZE / 2)
    {
        return AGENTOS_SUCCESS; /* 数据不足，不调整 */
    }

    agentos_mutex_lock(engine->lock);

    float new_lambda = adapt_lambda(engine);
    if (fabs(new_lambda - engine->manager.lambda) > 0.0001)
    {
        engine->manager.lambda = new_lambda;
    }

    agentos_mutex_unlock(engine->lock);

    return AGENTOS_SUCCESS;
}

/**
 * @brief 重置自适应学习状态
 * @param engine 遗忘引擎实例
 * @return 错误码
 */
agentos_error_t agentos_forgetting_reset_adaptive(agentos_forgetting_engine_t *engine)
{
    if (!engine)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(engine->lock);
    init_adaptive_state(ADAPTIVE(engine));
    /* 恢复默认lambda值 */
    engine->manager.lambda = 0.01f; /* 默认值 */
    agentos_mutex_unlock(engine->lock);

    return AGENTOS_SUCCESS;
}
