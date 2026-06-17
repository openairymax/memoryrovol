/**
 * @file llm_client.h
 * @brief LLM客户端接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_LLM_CLIENT_H
#define AGENTOS_LLM_CLIENT_H

#include "agentos.h"

#include <stddef.h>
#include <stdint.h>

typedef struct agentos_llm_service agentos_llm_service_t;

typedef struct agentos_llm_config
{
    const char *model_name;
    const char *api_key;
    const char *base_url;
    uint32_t    timeout_ms;
    float       temperature;
    uint32_t    max_tokens;
} agentos_llm_config_t;

typedef struct agentos_llm_request
{
    const char *model;
    const char *prompt;
    float       temperature;
    uint32_t    max_tokens;
    const char *system_prompt;
} agentos_llm_request_t;

typedef struct agentos_llm_response
{
    char    *text;
    uint32_t usage_tokens;
    uint32_t total_tokens;
    uint32_t finish_reason;
} agentos_llm_response_t;

typedef struct agentos_dual_think_config agentos_dual_think_config_t;
typedef struct agentos_dual_think_result agentos_dual_think_result_t;

agentos_error_t agentos_llm_service_create(const agentos_llm_config_t *config, agentos_llm_service_t **out_service);
void            agentos_llm_service_destroy(agentos_llm_service_t *service);
agentos_error_t agentos_llm_service_call(agentos_llm_service_t *service, const char *prompt, char **out_response);
int             agentos_llm_service_is_available(const agentos_llm_service_t *service);
agentos_error_t agentos_llm_complete(agentos_llm_service_t       *service,
                                     const agentos_llm_request_t *request,
                                     agentos_llm_response_t     **out_response);
void            agentos_llm_response_free(agentos_llm_response_t *response);

agentos_error_t agentos_llm_dual_think(agentos_llm_service_t             *service,
                                       const agentos_dual_think_config_t *config,
                                       const char                        *user_prompt,
                                       agentos_dual_think_result_t      **out_result);
void            agentos_llm_dual_result_free(agentos_dual_think_result_t *result);
agentos_error_t agentos_llm_dual_think_simple(agentos_llm_service_t *service,
                                              const char            *user_prompt,
                                              char                 **out_response);

const agentos_dual_think_config_t *agentos_dual_think_config_default(void);

#endif
