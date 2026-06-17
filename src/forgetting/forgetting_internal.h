/**
 * @file forgetting_internal.h
 * @brief 遗忘引擎内部类型定义（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_FORGETTING_INTERNAL_H
#define AGENTOS_FORGETTING_INTERNAL_H

#include "agentos.h"
#include "forgetting.h"

struct agentos_forgetting_engine
{
    agentos_forgetting_config_t manager;
    agentos_layer1_raw_t       *layer1;
    agentos_layer2_feature_t   *layer2;
    agentos_raw_metadata_db_t  *meta_db;
    agentos_mutex_t            *lock;
    int                         auto_running;
    agentos_thread_t            auto_thread;
    void                       *adaptive;
};

/* === O12: 预计算 exp(-x) 查表，供 decay.c / prune.c 共享 === */
double exp_table_lookup(double x);

#endif
