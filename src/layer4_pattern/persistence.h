/**
 * @file persistence.h
 * @brief L4 模式层持久性计算器内部实现头文件
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_PERSISTENCE_IMPL_H
#define AGENTRT_PERSISTENCE_IMPL_H

#include "layer4_pattern.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct agentrt_persistence_calculator
    {
        double           noise_factor;
        int              max_dim;
        agentrt_mutex_t *lock;
    };

    agentrt_error_t agentrt_persistence_calculator_create(const void                        *manager,
                                                          agentrt_persistence_calculator_t **out_calc);

    void agentrt_persistence_calculator_destroy(agentrt_persistence_calculator_t *calc);

    void agentrt_persistence_features_free(agentrt_persistence_feature_t **features, size_t count);

#ifdef __cplusplus
}
#endif

#endif
