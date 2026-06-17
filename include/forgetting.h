/**
 * @file forgetting.h
 * @brief 遗忘机制接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_FORGETTING_H
#define AGENTOS_FORGETTING_H

#include "agentos.h"

#include <stdint.h>

typedef struct agentos_layer1_raw     agentos_layer1_raw_t;
typedef struct agentos_layer2_feature agentos_layer2_feature_t;

typedef enum
{
    AGENTOS_FORGET_NONE = 0,
    AGENTOS_FORGET_EBBINGHAUS,
    AGENTOS_FORGET_LINEAR,
    AGENTOS_FORGET_ACCESS_BASED
} agentos_forget_strategy_t;

typedef struct agentos_forgetting_config
{
    agentos_forget_strategy_t strategy;
    double                    lambda;
    double                    threshold;
    uint32_t                  min_access;
    uint32_t                  check_interval_sec;
    const char               *archive_path;
} agentos_forgetting_config_t;

typedef struct agentos_forgetting_engine agentos_forgetting_engine_t;

typedef struct agentos_raw_metadata_db agentos_raw_metadata_db_t;

agentos_error_t agentos_forgetting_create(const agentos_forgetting_config_t *config,
                                          agentos_layer1_raw_t              *layer1,
                                          agentos_layer2_feature_t          *layer2,
                                          agentos_raw_metadata_db_t         *meta_db,
                                          agentos_forgetting_engine_t      **out_engine);
void            agentos_forgetting_destroy(agentos_forgetting_engine_t *engine);
agentos_error_t agentos_forgetting_prune(agentos_forgetting_engine_t *engine, uint32_t *out_pruned_count);
agentos_error_t agentos_forgetting_start_auto(agentos_forgetting_engine_t *engine);
void            agentos_forgetting_stop_auto(agentos_forgetting_engine_t *engine);
agentos_error_t agentos_forgetting_get_weight(agentos_forgetting_engine_t *engine,
                                              const char                  *record_id,
                                              float                       *out_weight);

#endif
