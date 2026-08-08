/**
 * @file persistence.h
 * @brief L4 模式层持久性计算器内部实现头文件
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_PERSISTENCE_IMPL_H
#define AIRY_PERSISTENCE_IMPL_H

#include "layer4_pattern.h"
#include "memory_compat.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct airy_mr_persistence_calculator
    {
        double           noise_factor;
        int              max_dim;
        airy_mr_mutex_t *lock;
    };

    airy_err_t airy_mr_persistence_create(const void                        *manager,
                                                          airy_mr_persistence_t **out_calc);

    void airy_mr_persistence_destroy(airy_mr_persistence_t *calc);

    void airy_mr_persistence_features_free(airy_mr_persistence_feature_t **features, size_t count);

#ifdef __cplusplus
}
#endif

#endif
