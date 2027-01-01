/**
 * @file rerank_internal.h
 * @brief 重排序 prompt 构造内部接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_MR_RERANK_INTERNAL_H
#define AIRY_MR_RERANK_INTERNAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

int airy_mr_rerank_prompt(char       *out,
                          size_t      cap,
                          const char *query,
                          const char *id,
                          const char *title,
                          const char *body);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_MR_RERANK_INTERNAL_H */
