/**
 * @file forgetting.h
 * @brief 遗忘机制接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_FORGETTING_H
#define AGENTRT_FORGETTING_H

#include "agentrt.h"

#include <stdint.h>

typedef struct agentrt_layer1_raw     agentrt_layer1_raw_t;
typedef struct agentrt_layer2_feature agentrt_layer2_feature_t;

typedef enum
{
    AGENTRT_FORGET_NONE = 0,
    AGENTRT_FORGET_EBBINGHAUS,
    AGENTRT_FORGET_LINEAR,
    AGENTRT_FORGET_ACCESS_BASED
} agentrt_forget_strategy_t;

typedef struct agentrt_forgetting_config
{
    agentrt_forget_strategy_t strategy;
    double                    lambda;
    double                    threshold;
    uint32_t                  min_access;
    uint32_t                  check_interval_sec;
    const char               *archive_path;
} agentrt_forgetting_config_t;

typedef struct agentrt_forgetting_engine agentrt_forgetting_engine_t;

typedef struct agentrt_raw_metadata_db agentrt_raw_metadata_db_t;

agentrt_error_t agentrt_forgetting_create(const agentrt_forgetting_config_t *config,
                                          agentrt_layer1_raw_t              *layer1,
                                          agentrt_layer2_feature_t          *layer2,
                                          agentrt_raw_metadata_db_t         *meta_db,
                                          agentrt_forgetting_engine_t      **out_engine);
void            agentrt_forgetting_destroy(agentrt_forgetting_engine_t *engine);
agentrt_error_t agentrt_forgetting_prune(agentrt_forgetting_engine_t *engine, uint32_t *out_pruned_count);
agentrt_error_t agentrt_forgetting_start_auto(agentrt_forgetting_engine_t *engine);
void            agentrt_forgetting_stop_auto(agentrt_forgetting_engine_t *engine);
agentrt_error_t agentrt_forgetting_get_weight(agentrt_forgetting_engine_t *engine,
                                              const char                  *record_id,
                                              float                       *out_weight);

#endif
