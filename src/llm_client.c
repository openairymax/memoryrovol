/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client.c
 * @brief LLM 客户端：服务生命周期、完整调用与单轮降级路径
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 实现与大语言模型的交互，支持：
 * - OpenAI API 兼容接口
 * - DeepSeek 等国产模型
 * - 本地模型服务
 *
 * §45.67：原 1226 行单文件按职责拆为四单元，本单元保留服务创建/销毁、
 * 完整调用（含 usage 解析）、响应释放与可用性判断，并承载双思考不可用
 * （OSS 或 coreloopthree 缺失）时的单轮降级路径；单轮 HTTP 交换见
 * llm_client_http.c，完整双思考实现见 llm_client_dual.c 与
 * llm_client_prompt.c。对外契约（include/llm_client.h）零改动。
 */

/* CURL HTTP 客户端（libcurl 已通过CMake检测并定义 AIRY_HAS_CURL=1）
 * 必须在 agentos 合规头文件之前包含，避免 #pragma GCC poison printf 冲突 */
#include <curl/curl.h>

#include "llm_client_internal.h"

#include "../include/license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

/* JSON 解析（cJSON 已通过CMake检测并定义 AIRY_HAS_CJSON=1） */
#include <cjson/cJSON.h>

/**
 * @brief 创建 LLM 服务
 */
airy_err_t airy_llm_service_create(const airy_llm_config_t *config, airy_llm_service_t **out_service)
{
    if (!config || !out_service)
    {
        AIRY_LOG_ERROR("Invalid parameters to llm_service_create");
        return AIRY_EINVAL;
    }

    if (!config->api_key || !config->base_url)
    {
        AIRY_LOG_ERROR("API key and base URL are required");
        return AIRY_EINVAL;
    }

    airy_llm_service_t *service = (airy_llm_service_t *) AIRY_CALLOC(1, sizeof(airy_llm_service_t));
    if (!service)
    {
        return AIRY_ENOMEM;
    }

    /* 复制配置 */
    service->config.model_name =
        config->model_name ? AIRY_STRDUP(config->model_name) : AIRY_STRDUP("gpt-3.5-turbo");
    if (!service->config.model_name)
    {
        AIRY_FREE(service);
        return AIRY_ENOMEM;
    }
    service->config.api_key = AIRY_STRDUP(config->api_key);
    if (!service->config.api_key)
    {
        AIRY_FREE((void *) service->config.model_name);
        AIRY_FREE(service);
        return AIRY_ENOMEM;
    }
    service->config.base_url = AIRY_STRDUP(config->base_url);
    if (!service->config.base_url)
    {
        AIRY_FREE((void *) service->config.api_key);
        AIRY_FREE((void *) service->config.model_name);
        AIRY_FREE(service);
        return AIRY_ENOMEM;
    }
    if (config->system_prompt)
    {
        service->config.system_prompt = AIRY_STRDUP(config->system_prompt);
        if (!service->config.system_prompt)
        {
            AIRY_FREE((void *) service->config.base_url);
            AIRY_FREE((void *) service->config.api_key);
            AIRY_FREE((void *) service->config.model_name);
            AIRY_FREE(service);
            return AIRY_ENOMEM;
        }
    }
    service->config.timeout_ms  = config->timeout_ms > 0 ? config->timeout_ms : 30000;
    service->config.temperature = config->temperature > 0 ? config->temperature : 0.7f;
    service->config.max_tokens  = config->max_tokens > 0 ? config->max_tokens : 2048;
    service->config.top_p       = config->top_p;

    /* 初始化 CURL（不支持降级模式，严格遵循SEC-017） */
    CURL *curl = curl_easy_init();
    if (!curl)
    {
        AIRY_LOG_ERROR("CURL initialization failed - LLM service cannot function without HTTP client");
        if (service->config.system_prompt)
            AIRY_FREE((void *) service->config.system_prompt);
        AIRY_FREE((void *) service->config.base_url);
        AIRY_FREE((void *) service->config.api_key);
        AIRY_FREE((void *) service->config.model_name);
        AIRY_FREE(service);
        return AIRY_ENOTSUP;
    }

    service->curl        = curl;
    service->initialized = 1;
    *out_service         = service;

    AIRY_LOG_INFO("LLM service created for model: %s", service->config.model_name);
    return AIRY_SUCCESS;
}

/**
 * @brief 完整LLM调用接口
 */
airy_err_t airy_llm_complete(airy_llm_service_t       *service,
                                     const airy_llm_request_t *request,
                                     airy_llm_response_t     **out_response)
{
    if (!service || !request || !out_response)
    {
        return AIRY_EINVAL;
    }

    if (!service->initialized)
    {
        return AIRY_ENOTINIT;
    }

    /* 严格模式：无CURL支持时返回明确错误，不返回假SUCCESS (SEC-017) */
    if (!service->curl)
    {
        AIRY_LOG_ERROR("LLM complete attempted but CURL not available - service in invalid state");
        return AIRY_ENOTINIT;
    }

    /* 使用现有的airy_llm_service_call实现作为基础 */
    char           *response_text = NULL;
    airy_err_t err           = airy_llm_service_call(service, request->prompt, &response_text);
    if (err != AIRY_SUCCESS)
    {
        return err;
    }

    airy_llm_response_t *resp = (airy_llm_response_t *) AIRY_CALLOC(1, sizeof(airy_llm_response_t));
    if (!resp)
    {
        AIRY_FREE(response_text);
        return AIRY_ENOMEM;
    }

    resp->text          = response_text;
    resp->usage_tokens  = 0;
    resp->total_tokens  = 0;
    resp->finish_reason = 1;

#ifdef AIRY_HAS_CJSON
    cJSON *resp_json = cJSON_Parse(response_text);
    if (resp_json)
    {
        cJSON *usage = cJSON_GetObjectItem(resp_json, "usage");
        if (usage)
        {
            cJSON *pt = cJSON_GetObjectItem(usage, "prompt_tokens");
            cJSON *ct = cJSON_GetObjectItem(usage, "completion_tokens");
            cJSON *tt = cJSON_GetObjectItem(usage, "total_tokens");
            if (pt && cJSON_IsNumber(pt))
                resp->usage_tokens = (uint32_t) pt->valuedouble;
            if (ct && cJSON_IsNumber(ct))
                resp->usage_tokens += (uint32_t) ct->valuedouble;
            if (tt && cJSON_IsNumber(tt))
                resp->total_tokens = (uint32_t) tt->valuedouble;
            else
                resp->total_tokens = resp->usage_tokens;
        }
        cJSON *choices = cJSON_GetObjectItem(resp_json, "choices");
        if (choices && cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0)
        {
            cJSON *first = cJSON_GetArrayItem(choices, 0);
            cJSON *fr    = cJSON_GetObjectItem(first, "finish_reason");
            if (fr && cJSON_IsString(fr))
            {
                if (strcmp(fr->valuestring, "stop") == 0)
                    resp->finish_reason = 1;
                else if (strcmp(fr->valuestring, "length") == 0)
                    resp->finish_reason = 2;
                else
                    resp->finish_reason = 0;
            }
        }
        cJSON_Delete(resp_json);
    }
#endif

    *out_response = resp;
    return AIRY_SUCCESS;
}

/**
 * @brief 释放LLM响应
 */
void airy_llm_response_free(airy_llm_response_t *response)
{
    if (!response)
        return;

    if (response->text)
    {
        AIRY_FREE(response->text);
    }
    AIRY_FREE(response);
}

/**
 * @brief 销毁 LLM 服务
 */
void airy_llm_service_destroy(airy_llm_service_t *service)
{
    if (!service)
        return;

    if (service->curl)
    {
        curl_easy_cleanup(service->curl);
    }

    if (service->config.model_name)
        AIRY_FREE((void *) service->config.model_name);
    if (service->config.api_key)
        AIRY_FREE((void *) service->config.api_key);
    if (service->config.base_url)
        AIRY_FREE((void *) service->config.base_url);
    if (service->config.system_prompt)
        AIRY_FREE((void *) service->config.system_prompt);

    AIRY_FREE(service);
}

/**
 * @brief 调用 LLM 生成响应
 */
int airy_llm_service_is_available(const airy_llm_service_t *service)
{
    if (!service)
        return 0;
    if (!service->initialized)
        return 0;
    if (!service->curl)
        return 0;
    return 1;
}

/* ============================================================================
 * DS-004: 双思考流式批判循环 — 单轮降级路径
 *
 * 完整实现见 llm_client_dual.c 与 llm_client_prompt.c，二者守卫与本段互补：
 * 本段在 OSS 构建或 coreloopthree 双思考模块缺失时编译，此时只有单轮调用，
 * 没有批判-修正循环。
 * ============================================================================ */

#if defined(MEMORYROVOL_OSS) || !defined(AIRY_HAS_THINKING_CHAIN) || !defined(AIRY_HAS_METACOGNITION)

struct airy_mr_dual_think_config_fallback
{
    int         max_corrections;
    float       acceptance_threshold;
    uint32_t    timeout_ms;
    int         enable_context_window;
    size_t      context_window_tokens;
    int         enable_working_memory;
    size_t      wm_capacity;
    const char *system_prompt;
    float       temperature_s2;
    float       temperature_s1;
};

struct airy_mr_dual_think_result_fallback
{
    char    *final_output;
    size_t   final_output_len;
    int      accepted;
    int      total_steps;
    int      total_corrections;
    float    final_confidence;
    uint64_t elapsed_ns;
    char    *chain_stats_json;
    size_t   chain_stats_len;
};

static const struct airy_mr_dual_think_config_fallback g_dual_think_config_default = {.max_corrections       = 3,
                                                                                      .acceptance_threshold  = 0.7f,
                                                                                      .timeout_ms            = 30000,
                                                                                      .enable_context_window = 1,
                                                                                      .context_window_tokens = 8192,
                                                                                      .enable_working_memory = 1,
                                                                                      .wm_capacity           = 64,
                                                                                      .system_prompt         = NULL,
                                                                                      .temperature_s2        = 0.7f,
                                                                                      .temperature_s1        = 0.3f};

airy_err_t airy_llm_dual_think(airy_llm_service_t             *service,
                                       const airy_mr_dual_think_config_t *config,
                                       const char                        *user_prompt,
                                       airy_mr_dual_think_result_t      **out_result)
{
    if (!service || !user_prompt || !out_result)
        return AIRY_EINVAL;
    if (!service->initialized || !service->curl)
        return AIRY_ENOTINIT;

    if (airy_mr_license_is_revoked())
        return AIRY_ELICENSE;
    if (airy_mr_metering_check_quota(AIRY_METER_LLM_CALLS) < 0)
        return AIRY_ELICENSE;

    struct airy_mr_dual_think_result_fallback *result = (struct airy_mr_dual_think_result_fallback *) AIRY_CALLOC(
        1, sizeof(struct airy_mr_dual_think_result_fallback));
    if (!result)
        return AIRY_ENOMEM;

    const char *actual_prompt = user_prompt;
    char       *full_prompt   = NULL;
    if (config)
    {
        const struct airy_mr_dual_think_config_fallback *cfg =
            (const struct airy_mr_dual_think_config_fallback *) config;
        /* OSS/无 coreloopthree 构建只有单轮降级路径：修正轮数、接受阈值、
         * 温度等参数无法生效，明确告警而不是静默丢弃。 */
        AIRY_LOG_WARN("airy_llm_dual_think: single-pass fallback build; "
                      "max_corrections/acceptance_threshold/temperature ignored");
        if (cfg->system_prompt)
        {
            size_t plen = strlen(cfg->system_prompt) + strlen(user_prompt) + 16;
            full_prompt = (char *) AIRY_MALLOC(plen);
            if (full_prompt)
            {
                snprintf(full_prompt, plen, "%s\n\n%s", cfg->system_prompt, user_prompt);
                actual_prompt = full_prompt;
            }
        }
    }

    char           *response = NULL;
    airy_err_t err      = airy_llm_service_call(service, actual_prompt, &response);
    if (full_prompt)
        AIRY_FREE(full_prompt);

    if (err != AIRY_SUCCESS)
    {
        AIRY_FREE(result);
        return err;
    }

    result->final_output      = response;
    result->final_output_len  = response ? strlen(response) : 0;
    result->accepted          = 0;
    result->total_steps       = 1;
    result->total_corrections = 0;
    result->final_confidence  = 0.0f;
    result->elapsed_ns        = 0;
    result->chain_stats_json  = NULL;
    result->chain_stats_len   = 0;

    airy_mr_metering_increment(AIRY_METER_LLM_CALLS, 1);

    *out_result = (airy_mr_dual_think_result_t *) result;
    return AIRY_SUCCESS;
}

void airy_llm_dual_result_free(airy_mr_dual_think_result_t *result)
{
    if (!result)
        return;
    struct airy_mr_dual_think_result_fallback *r = (struct airy_mr_dual_think_result_fallback *) result;
    if (r->final_output)
        AIRY_FREE(r->final_output);
    if (r->chain_stats_json)
        AIRY_FREE(r->chain_stats_json);
    AIRY_FREE(r);
}

airy_err_t airy_llm_dual_think_simple(airy_llm_service_t *service,
                                              const char            *user_prompt,
                                              char                 **out_response)
{
    if (!service || !user_prompt || !out_response)
        return AIRY_EINVAL;

    airy_mr_dual_think_result_t *result = NULL;
    airy_err_t              err    = airy_llm_dual_think(service, NULL, user_prompt, &result);
    if (err != AIRY_SUCCESS)
        return err;

    struct airy_mr_dual_think_result_fallback *r = (struct airy_mr_dual_think_result_fallback *) result;
    if (r && r->final_output)
    {
        *out_response   = r->final_output;
        r->final_output = NULL;
    }
    else
    {
        *out_response = AIRY_STRDUP("");
    }

    airy_llm_dual_result_free(result);
    return AIRY_SUCCESS;
}

const airy_mr_dual_think_config_t *airy_mr_dual_think_config_default(void)
{
    return (const airy_mr_dual_think_config_t *) &g_dual_think_config_default;
}

#endif /* 双思考不可用：单轮降级路径 */
