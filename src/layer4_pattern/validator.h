/**
 * @file validator.h
 * @brief L4 模式验证器接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_VALIDATOR_H
#define AIRY_VALIDATOR_H

#include "layer4_pattern.h"
#include "persistence.h"
#include "rules.h"
#include "memory_compat.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct airy_mr_pattern_validator
    {
        double           min_confidence;
        int              min_support;
        airy_mr_mutex_t *lock;
    };
    typedef struct airy_mr_pattern_validator airy_mr_pattern_validator_t;

    struct airy_mr_pattern
    {
        int                     id;
        int                     dimension;
        double                  birth;
        double                  death;
        double                  persistence;
        double                  confidence;
        char                    description[512];
        float                  *centroid;
        airy_mr_pattern_rule_t *rules;
        size_t                  rule_count;
    };
    typedef struct airy_mr_pattern airy_mr_pattern_t;

    airy_err_t airy_mr_pattern_validator_create(const void *manager, airy_mr_pattern_validator_t **out_val);

    void airy_mr_pattern_validator_destroy(airy_mr_pattern_validator_t *val);

    airy_err_t airy_mr_pattern_validator_validate(airy_mr_pattern_validator_t *validator,
                                                       const airy_mr_pattern_t     *pattern,
                                                       const float                 *test_vectors,
                                                       size_t                       test_count,
                                                       int                         *out_valid,
                                                       float                       *out_confidence);

    airy_mr_pattern_t *airy_mr_pattern_create(
        const char *description, const char *rule_json, float confidence, const float *centroid, size_t dimension);

    void airy_mr_pattern_free(airy_mr_pattern_t *pattern);

    void airy_mr_patterns_free(airy_mr_pattern_t **patterns, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_VALIDATOR_H */
