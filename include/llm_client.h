/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client.h
 * @brief LLM客户端接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LLM_CLIENT_H
#define AIRY_LLM_CLIENT_H

#include "airy_rt.h"

#include <stddef.h>
#include <stdint.h>

typedef struct airy_llm_service airy_llm_service_t;

typedef struct airy_llm_config
{
    const char *model_name;
    const char *api_key;
    const char *base_url;
    uint32_t    timeout_ms;
    float       temperature;
    uint32_t    max_tokens;
    const char *system_prompt; /**< 系统提示词，NULL 表示不下发 */
    double      top_p;         /**< 核采样阈值，<=0 表示不下发 */
} airy_llm_config_t;

typedef struct airy_llm_request
{
    const char *model;
    const char *prompt;
    float       temperature;
    uint32_t    max_tokens;
    const char *system_prompt;
} airy_llm_request_t;

typedef struct airy_llm_response
{
    char    *text;
    uint32_t usage_tokens;
    uint32_t total_tokens;
    uint32_t finish_reason;
} airy_llm_response_t;

typedef struct airy_mr_dual_think_config airy_mr_dual_think_config_t;
typedef struct airy_mr_dual_think_result airy_mr_dual_think_result_t;

airy_err_t airy_llm_service_create(const airy_llm_config_t *config, airy_llm_service_t **out_service);
void            airy_llm_service_destroy(airy_llm_service_t *service);
airy_err_t airy_llm_service_call(airy_llm_service_t *service, const char *prompt, char **out_response);
int             airy_llm_service_is_available(const airy_llm_service_t *service);
airy_err_t airy_llm_complete(airy_llm_service_t       *service,
                                     const airy_llm_request_t *request,
                                     airy_llm_response_t     **out_response);
void            airy_llm_response_free(airy_llm_response_t *response);

airy_err_t airy_llm_dual_think(airy_llm_service_t             *service,
                                       const airy_mr_dual_think_config_t *config,
                                       const char                        *user_prompt,
                                       airy_mr_dual_think_result_t      **out_result);
void            airy_llm_dual_result_free(airy_mr_dual_think_result_t *result);
airy_err_t airy_llm_dual_think_simple(airy_llm_service_t *service,
                                              const char            *user_prompt,
                                              char                 **out_response);

const airy_mr_dual_think_config_t *airy_mr_dual_think_config_default(void);

#endif
