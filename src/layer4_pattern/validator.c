/**
 * @file validator.c
 * @brief L4 模式层模式验证器
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "validator.h"

#include "layer4_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

airy_err_t airy_mr_pattern_validator_create(const void                   *manager __attribute__((unused)),
                                                 airy_mr_pattern_validator_t **out_validator)
{

    if (!out_validator)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;
    airy_mr_pattern_validator_t *val =
        (airy_mr_pattern_validator_t *) AIRY_CALLOC(1, sizeof(airy_mr_pattern_validator_t));
    if (!val)
        return AIRY_ENOMEM;

    val->min_confidence = 0.5;
    val->min_support    = 3;
    val->lock           = airy_mr_mutex_create();
    if (!val->lock)
    {
        AIRY_FREE(val);
        return AIRY_ENOMEM;
    }

    *out_validator = val;
    return AIRY_SUCCESS;
}

void airy_mr_pattern_validator_destroy(airy_mr_pattern_validator_t *validator)
{
    if (!validator)
        return;
    if (validator->lock)
        airy_mr_mutex_free(validator->lock);
    AIRY_FREE(validator);
}

airy_err_t airy_mr_pattern_validator_validate(airy_mr_pattern_validator_t *validator,
                                                   const airy_mr_pattern_t     *pattern,
                                                   const float                 *test_vectors,
                                                   size_t                       test_count,
                                                   int                         *out_valid,
                                                   float                       *out_confidence)
{

    if (!validator || !pattern || !out_valid)
        return AIRY_EINVAL;

    int   valid      = 1;
    float confidence = pattern->confidence;

    if (confidence < validator->min_confidence)
    {
        valid = 0;
    }

    if (test_vectors && test_count > 0 && pattern->centroid && pattern->dimension > 0)
    {
        int    dim      = pattern->dimension;
        double avg_dist = 0.0;
        for (size_t i = 0; i < test_count; i++)
        {
            double dist = 0.0;
            for (int j = 0; j < dim; j++)
            {
                double diff = test_vectors[i * dim + j] - pattern->centroid[j];
                dist += diff * diff;
            }
            avg_dist += sqrt(dist);
        }
        avg_dist /= test_count;

        if (avg_dist > 0.5)
            valid = 0;
    }

    *out_valid = valid;
    if (out_confidence)
        *out_confidence = confidence;
    return AIRY_SUCCESS;
}
