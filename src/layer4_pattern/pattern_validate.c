/**
 * @file pattern_validate.c
 * @brief L4 规则文本校验（name/condition/action 三字段与花括号配平）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 规则文本来自 LLM 生成，进入匹配器之前必须先在本地判定「结构是否完整」，
 * 因此这一支是纯文本扫描：不持有生成器/匹配器状态，只依赖许可证门。
 * 与层实现分离后，校验判据可以独立演进（例如后续接入真正的 JSON 解析），
 * 不必与匹配器的向量运算共用同一个编译单元。
 */

#include "../include/license.h"
#include "layer4_internal.h"

#include <string.h>

airy_err_t airy_mr_pattern_validate(const char *rule_text, int *out_valid)
{

    if (!rule_text || !out_valid)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;

    *out_valid = 0;

    const char *p = rule_text;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    if (*p != '{')
        return AIRY_SUCCESS;

    int    has_name = 0, has_condition = 0, has_action = 0, has_braces = 0;
    size_t brace_depth = 0;

    for (; *p; p++)
    {
        if (*p == '{')
        {
            brace_depth++;
            has_braces++;
        }
        else if (*p == '}')
        {
            brace_depth--;
        }
        else if (*p == '"')
        {
            const char *start = ++p;
            while (*p && *p != '"')
                p++;

            if (!*p)
                break;

            size_t len = (size_t) (p - start);

            if (len == 4 && strncmp(start, "name", 4) == 0)
                has_name = 1;
            else if (len == 9 && strncmp(start, "condition", 9) == 0)
                has_condition = 1;
            else if (len == 6 && strncmp(start, "action", 6) == 0)
                has_action = 1;

            if (*p)
                p++;
        }
    }

    if (has_braces < 2 || brace_depth != 0)
        return AIRY_SUCCESS;

    *out_valid = (has_name && has_condition && has_action) ? 1 : 0;
    return AIRY_SUCCESS;
}
