/**
 * @file persistence.h
 * @brief L4 模式层持久性计算器内部实现头文件
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_PERSISTENCE_IMPL_H
#define AGENTOS_PERSISTENCE_IMPL_H

#include "layer4_pattern.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct agentos_persistence_calculator
    {
        double           noise_factor;
        int              max_dim;
        agentos_mutex_t *lock;
    };

    agentos_error_t agentos_persistence_calculator_create(const void                        *manager,
                                                          agentos_persistence_calculator_t **out_calc);

    void agentos_persistence_calculator_destroy(agentos_persistence_calculator_t *calc);

    void agentos_persistence_features_free(agentos_persistence_feature_t **features, size_t count);

#ifdef __cplusplus
}
#endif

#endif
