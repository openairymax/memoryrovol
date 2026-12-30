/**
 * @file layer4_internal.h
 * @brief L4 模式层内部类型定义（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LAYER4_INTERNAL_H
#define AIRY_LAYER4_INTERNAL_H

#include "airy_rt.h"
#include "layer4_pattern.h"
#include "llm_client.h"

#include <stddef.h>
#include <stdint.h>

/** @brief 从种子文本抽取关键字 JSON 数组（最多 4 词）；返回词数，0 表示无可用关键字 */
size_t mr_rule_keywords(const char *text, char *out, size_t cap);

/** @brief 带种子正文的规则生成：种子关键字进入 condition.keyword_presence */
airy_err_t airy_mr_rule_gen_seed(airy_mr_rule_gen_t *gen, const char **cluster_ids,
                                 size_t count, const char *seed_text, char **out_rule);

#endif
