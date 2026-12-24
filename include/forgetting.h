/**
 * @file forgetting.h
 * @brief 遗忘机制接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_FORGETTING_H
#define AIRY_FORGETTING_H

#include "airy_rt.h"

#include <stdint.h>

typedef struct airy_mr_layer1_raw     airy_mr_l1_t;
typedef struct airy_mr_layer2_feature airy_mr_l2_t;

typedef enum
{
    AIRY_FORGET_NONE = 0,
    AIRY_FORGET_EBBINGHAUS,
    AIRY_FORGET_LINEAR,
    AIRY_FORGET_ACCESS_BASED
} airy_mr_forget_strategy_t;

typedef struct airy_mr_forgetting_config
{
    airy_mr_forget_strategy_t strategy;
    double                    lambda;
    double                    threshold;
    uint32_t                  min_access;
    uint32_t                  check_interval_sec;
    const char               *archive_path;
} airy_mr_forgetting_config_t;

typedef struct airy_mr_forgetting_engine airy_mr_forgetting_engine_t;

typedef struct airy_mr_raw_metadata_db airy_mr_raw_metadata_db_t;

airy_err_t airy_mr_forgetting_create(const airy_mr_forgetting_config_t *config,
                                          airy_mr_l1_t              *layer1,
                                          airy_mr_l2_t          *layer2,
                                          airy_mr_raw_metadata_db_t         *meta_db,
                                          airy_mr_forgetting_engine_t      **out_engine);
void            airy_mr_forgetting_destroy(airy_mr_forgetting_engine_t *engine);
airy_err_t airy_mr_forgetting_prune(airy_mr_forgetting_engine_t *engine, uint32_t *out_pruned_count);
airy_err_t airy_mr_forgetting_start_auto(airy_mr_forgetting_engine_t *engine);
void            airy_mr_forgetting_stop_auto(airy_mr_forgetting_engine_t *engine);
airy_err_t airy_mr_forgetting_get_weight(airy_mr_forgetting_engine_t *engine,
                                              const char                  *record_id,
                                              float                       *out_weight);
airy_err_t airy_mr_forgetting_revive(airy_mr_forgetting_engine_t *engine,
                                          const char                  *record_id,
                                          void                       **out_data,
                                          size_t                      *out_len);

#endif
