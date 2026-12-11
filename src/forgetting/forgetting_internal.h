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

#endif
