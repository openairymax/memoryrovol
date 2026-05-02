/**
 * @file layer4_internal.h
 * @brief L4 模式层内部类型定义（不对外暴露）
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#ifndef AGENTOS_LAYER4_INTERNAL_H
#define AGENTOS_LAYER4_INTERNAL_H

#include "layer4_pattern.h"
#include "agentos.h"
#include <stddef.h>
#include <stdint.h>

struct agentos_rule_generator {
    agentos_llm_service_t* llm_service;
    char** rules;
    size_t rule_count;
    size_t rule_capacity;
    agentos_mutex_t* lock;
};

struct agentos_pattern_matcher {
    uint32_t dimension;
    float threshold;
    float** pattern_vectors;
    uint32_t* pattern_ids;
    size_t pattern_count;
    size_t pattern_capacity;
    agentos_mutex_t* lock;
};

struct agentos_persistence_calculator {
    const void* manager;
    agentos_mutex_t* lock;
};

struct feature_collector {
    agentos_persistence_feature_t** features;
    size_t count;
    size_t capacity;
};

#endif
