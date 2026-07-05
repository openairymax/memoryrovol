/**
 * @file validator.h
 * @brief L4 模式验证器接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_VALIDATOR_H
#define AGENTRT_VALIDATOR_H

#include "layer4_pattern.h"
#include "persistence.h"
#include "rules.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    struct agentrt_pattern_validator
    {
        double           min_confidence;
        int              min_support;
        agentrt_mutex_t *lock;
    };
    typedef struct agentrt_pattern_validator agentrt_pattern_validator_t;

    struct agentrt_pattern
    {
        int                     id;
        int                     dimension;
        double                  birth;
        double                  death;
        double                  persistence;
        double                  confidence;
        char                    description[512];
        float                  *centroid;
        agentrt_pattern_rule_t *rules;
        size_t                  rule_count;
    };
    typedef struct agentrt_pattern agentrt_pattern_t;

    agentrt_error_t agentrt_pattern_validator_create(const void *manager, agentrt_pattern_validator_t **out_val);

    void agentrt_pattern_validator_destroy(agentrt_pattern_validator_t *val);

    agentrt_error_t agentrt_pattern_validator_validate(agentrt_pattern_validator_t *validator,
                                                       const agentrt_pattern_t     *pattern,
                                                       const float                 *test_vectors,
                                                       size_t                       test_count,
                                                       int                         *out_valid,
                                                       float                       *out_confidence);

    agentrt_pattern_t *agentrt_pattern_create(
        const char *description, const char *rule_json, float confidence, const float *centroid, size_t dimension);

    void agentrt_pattern_free(agentrt_pattern_t *pattern);

    void agentrt_patterns_free(agentrt_pattern_t **patterns, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_VALIDATOR_H */
