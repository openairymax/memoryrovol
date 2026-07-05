/**
 * @file rules.h
 * @brief L4 规则生成器接口类型定义（内部头文件）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * FIX F5: rules.c 已从构建中移除。此头文件仅保留 validator.h 需要的类型定义。
 * 规则生成器的实际实现在 layer4_pattern.c 中。
 */

#ifndef AGENTRT_RULES_H
#define AGENTRT_RULES_H

#include "layer4_pattern.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 模式规则结构体
     */
    struct agentrt_pattern_rule
    {
        int    id;
        char   antecedent[256];
        char   consequent[256];
        double support;
        double confidence;
        double lift;
    };
    typedef struct agentrt_pattern_rule agentrt_pattern_rule_t;

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_RULES_H */