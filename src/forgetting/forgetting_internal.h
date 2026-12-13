/**
 * @file forgetting_internal.h
 * @brief 遗忘引擎内部类型定义（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_FORGETTING_INTERNAL_H
#define AIRY_FORGETTING_INTERNAL_H

#include "airy_rt.h"
#include "forgetting.h"
#include "memory_compat.h"

struct airy_mr_forgetting_engine
{
    airy_mr_forgetting_config_t manager;
    airy_mr_l1_t       *layer1;
    airy_mr_l2_t   *layer2;
    airy_mr_raw_metadata_db_t  *meta_db;
    airy_mr_mutex_t            *lock;
    int                         auto_running;
    airy_thread_t            auto_thread;
    void                       *adaptive;
};

/* === O12: 预计算 exp(-x) 查表，供 decay.c / prune.c 共享 === */
double exp_table_lookup(double x);

/* importance 对衰减速度的缩放系数，供 decay.c / prune.c 共享 */
double mr_decay_scale(double importance);

/* 记忆年龄（秒）。last_access 与 now 必须同处一个时间域（墙钟）；墙钟回拨
 * 或时间戳缺失时返回 0，避免无符号相减下溢把最新记忆判成最旧。 */
double mr_age_sec(uint64_t last_access, uint64_t now);

/* 持久化时间戳的墙钟下限（2017-07-14 之后）。低于该值只可能来自旧版
 * 单调钟写入：单调钟以开机为原点，与墙钟不可比；升级后若直接按墙钟
 * 求年龄，全部旧记录会被判成数十年前而一次性裁剪。此类记录按"年龄
 * 未知"保留，待再次写入时由新墙钟时间戳接管。 */
#define AIRY_MR_WALL_FLOOR_NS 1500000000000000000ULL

static inline uint64_t mr_stamp_ok(uint64_t stamp)
{
    return stamp >= AIRY_MR_WALL_FLOOR_NS;
}

/* === §45.73: 自适应学习状态（decay.c 拆件后跨单元共享） ===
 * 样本环与 lambda 历史环的容量是结构体布局的一部分，故与结构体同处一头；
 * 学习率上下限与默认值只被自适应单元使用，留在 decay_adaptive.c。 */
#define ADAPTIVE_SAMPLE_SIZE 50 /* 自适应学习所需的最小样本数 */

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

#define ADAPTIVE(engine) ((adaptive_state_t *) (engine)->adaptive)

/* 衰减原语（decay_weight.c），供 get_weight 与 prune 路径复用 */
double mr_ebbinghaus(double lambda, uint64_t last_access, uint64_t now);
double mr_access_w(uint32_t access_count, uint32_t min_access);

/* 自适应学习（decay_adaptive.c） */
void  mr_adapt_init(adaptive_state_t *state);
void  mr_adapt_sample(adaptive_state_t *state, const char *record_id, float predicted, int actual_accessed);
float mr_adapt_lambda(airy_mr_forgetting_engine_t *engine);

#endif
