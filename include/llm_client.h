/**
 * @file llm_client.h
 * @brief LLM客户端接口（公共 API — 不透明指针模式）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_LLM_CLIENT_H
#define AGENTRT_LLM_CLIENT_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

typedef struct agentrt_llm_service agentrt_llm_service_t;

typedef struct agentrt_llm_config
{
    const char *model_name;
    const char *api_key;
    const char *base_url;
    uint32_t    timeout_ms;
    float       temperature;
    uint32_t    max_tokens;
} agentrt_llm_config_t;

typedef struct agentrt_llm_request
{
    const char *model;
    const char *prompt;
    float       temperature;
    uint32_t    max_tokens;
    const char *system_prompt;
} agentrt_llm_request_t;

typedef struct agentrt_llm_response
{
    char    *text;
    uint32_t usage_tokens;
    uint32_t total_tokens;
    uint32_t finish_reason;
} agentrt_llm_response_t;

typedef struct agentrt_dual_think_config agentrt_dual_think_config_t;
typedef struct agentrt_dual_think_result agentrt_dual_think_result_t;

agentrt_error_t agentrt_llm_service_create(const agentrt_llm_config_t *config, agentrt_llm_service_t **out_service);
void            agentrt_llm_service_destroy(agentrt_llm_service_t *service);
agentrt_error_t agentrt_llm_service_call(agentrt_llm_service_t *service, const char *prompt, char **out_response);
int             agentrt_llm_service_is_available(const agentrt_llm_service_t *service);
agentrt_error_t agentrt_llm_complete(agentrt_llm_service_t       *service,
                                     const agentrt_llm_request_t *request,
                                     agentrt_llm_response_t     **out_response);
void            agentrt_llm_response_free(agentrt_llm_response_t *response);

agentrt_error_t agentrt_llm_dual_think(agentrt_llm_service_t             *service,
                                       const agentrt_dual_think_config_t *config,
                                       const char                        *user_prompt,
                                       agentrt_dual_think_result_t      **out_result);
void            agentrt_llm_dual_result_free(agentrt_dual_think_result_t *result);
agentrt_error_t agentrt_llm_dual_think_simple(agentrt_llm_service_t *service,
                                              const char            *user_prompt,
                                              char                 **out_response);

const agentrt_dual_think_config_t *agentrt_dual_think_config_default(void);

#endif
