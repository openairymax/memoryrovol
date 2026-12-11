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

/* 记忆年龄（秒）。时间戳来自单调钟且会跨重启落盘，恢复后可能大于当前
 * now；此处按"刚访问"处理，避免无符号相减下溢把最新记忆判成最旧。 */
double mr_age_sec(uint64_t last_access, uint64_t now);

#endif
