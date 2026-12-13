/**
 * @file persistence.c
 * @brief L4 模式层持久性计算器：生命周期、配置与噪声阈值
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "persistence.h"

#include "layer4_internal.h"
#include "license.h"

/* Unified base library compatibility layer */
#include "memory_compat.h"

#include <math.h>

airy_err_t airy_mr_persistence_create(const void *manager, airy_mr_persistence_t **out_calc)
{
    (void)manager;

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;
    if (!out_calc)
        return AIRY_EINVAL;
    airy_mr_persistence_t *calc =
        (airy_mr_persistence_t *) AIRY_CALLOC(1, sizeof(airy_mr_persistence_t));
    if (!calc)
        return AIRY_ENOMEM;

    calc->noise_factor = 3.0;
    calc->max_dim      = 2;
    calc->lock         = airy_mr_mutex_create();
    if (!calc->lock)
    {
        AIRY_FREE(calc);
        return AIRY_ENOMEM;
    }

    *out_calc = calc;
    return AIRY_SUCCESS;
}

void airy_mr_persistence_destroy(airy_mr_persistence_t *calc)
{
    if (!calc)
        return;
    if (calc->lock)
        airy_mr_mutex_free(calc->lock);
    AIRY_FREE(calc);
}

double airy_mr_persistence_noise_threshold(airy_mr_persistence_t *calc,
                                           const float *distances,
                                           size_t count);

void airy_mr_persistence_features_free(airy_mr_persistence_feature_t **features, size_t count)
{

    if (!features)
        return;
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(features[i]);
    AIRY_FREE(features);
}

airy_err_t airy_mr_persistence_set_noise_factor(airy_mr_persistence_t *calc, double noise_factor)
{
    if (!calc)
        return AIRY_EINVAL;
    if (noise_factor < 0.1 || noise_factor > 10.0)
        return AIRY_EINVAL;
    calc->noise_factor = noise_factor;
    AIRY_LOG_INFO("Persistence noise_factor updated: %.2f", noise_factor);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_persistence_get_noise_factor(airy_mr_persistence_t *calc, double *out_noise_factor)
{
    if (!calc || !out_noise_factor)
        return AIRY_EINVAL;
    *out_noise_factor = calc->noise_factor;
    return AIRY_SUCCESS;
}

double airy_mr_persistence_noise_threshold(airy_mr_persistence_t *calc, const float *distances, size_t count)
{

    if (!calc || !distances || count == 0)
        return 0.1;

    double sum = 0;
    for (size_t i = 0; i < count; i++)
        sum += distances[i];
    double mean = sum / count;
    double var  = 0;
    for (size_t i = 0; i < count; i++)
        var += (distances[i] - mean) * (distances[i] - mean);
    double std = sqrt(var / count);
    return mean + calc->noise_factor * std;
}
