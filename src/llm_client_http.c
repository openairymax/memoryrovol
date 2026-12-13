/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client_http.c
 * @brief LLM 客户端单轮 HTTP 交换（curl 请求构造与响应解析）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.67：自 llm_client.c 拆出的单轮调用单元。请求构造（model/temperature/
 * max_tokens/top_p/messages）、鉴权头、超时与响应解析逐行搬运；许可证吊销与
 * 计量配额检查、成功后的计量自增仍留在这里——它们与「是否真的发出过一次
 * LLM 调用」同生共死，挪走会改变计量语义。
 */

/* CURL HTTP 客户端（libcurl 已通过CMake检测并定义 AIRY_HAS_CURL=1）
 * 必须在 agentos 合规头文件之前包含，避免 #pragma GCC poison printf 冲突 */
#include <curl/curl.h>

#include "llm_client_internal.h"

#include "../include/license.h"

#include <stdlib.h>

#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

/* JSON 解析（cJSON 已通过CMake检测并定义 AIRY_HAS_CJSON=1） */
#include <cjson/cJSON.h>

/**
 * @brief HTTP 响应回调函数
 */
static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp)
{
    size_t           realsize = size * nmemb;
    memory_buffer_t *mem      = (memory_buffer_t *) userp;

    char *ptr = (char *) AIRY_REALLOC(mem->data, mem->size + realsize + 1);
    if (!ptr)
    {
        return 0;
    }

    mem->data = ptr;
    AIRY_MEMCPY_SAFE(&(mem->data[mem->size]), contents, realsize, realsize);
    mem->size += realsize;
    mem->data[mem->size] = 0;

    return realsize;
}

airy_err_t airy_llm_service_call(airy_llm_service_t *service, const char *prompt, char **out_response)
{
    if (!service || !prompt || !out_response)
    {
        return AIRY_EINVAL;
    }

    if (!service->initialized)
    {
        return AIRY_ENOTINIT;
    }

    if (airy_mr_license_is_revoked())
        return AIRY_ELICENSE;
    if (airy_mr_metering_check_quota(AIRY_METER_LLM_CALLS) < 0)
        return AIRY_ELICENSE;

    /* 严格模式：无CURL支持时返回明确错误 (SEC-017) */
    if (!service->curl)
    {
        AIRY_LOG_ERROR("LLM service call attempted but CURL not available");
        return AIRY_ENOTINIT;
    }

    /* 构建请求 URL */
    char *url = (char *) AIRY_MALLOC(strlen(service->config.base_url) + 32);
    if (!url)
        return AIRY_ENOMEM;
    snprintf(url, strlen(service->config.base_url) + 32, "%s/chat/completions", service->config.base_url);

    /* 构建请求 JSON */
    cJSON *root = cJSON_CreateObject();
    if (!root)
    {
        AIRY_FREE(url);
        return AIRY_ENOMEM;
    }
    cJSON_AddStringToObject(root, "model", service->config.model_name);
    cJSON_AddNumberToObject(root, "temperature", service->config.temperature);
    cJSON_AddNumberToObject(root, "max_tokens", service->config.max_tokens);
    if (service->config.top_p > 0)
        cJSON_AddNumberToObject(root, "top_p", service->config.top_p);

    /* 构建消息数组 */
    cJSON *messages = cJSON_AddArrayToObject(root, "messages");
    if (service->config.system_prompt)
    {
        cJSON *sys_msg = cJSON_CreateObject();
        cJSON_AddStringToObject(sys_msg, "role", "system");
        cJSON_AddStringToObject(sys_msg, "content", service->config.system_prompt);
        cJSON_AddItemToArray(messages, sys_msg);
    }
    cJSON *message  = cJSON_CreateObject();
    cJSON_AddStringToObject(message, "role", "user");
    cJSON_AddStringToObject(message, "content", prompt);
    cJSON_AddItemToArray(messages, message);

    char *request_json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);

    if (!request_json)
    {
        return AIRY_ENOMEM;
    }

    /* 准备 HTTP 请求 */
    curl_easy_reset(service->curl);
    curl_easy_setopt(service->curl, CURLOPT_URL, url);
    curl_easy_setopt(service->curl, CURLOPT_POSTFIELDS, request_json);

    /* 设置请求头 */
    struct curl_slist *headers     = NULL;
    char              *auth_header = (char *) AIRY_MALLOC(strlen(service->config.api_key) + 32);
    if (!auth_header)
    {
        AIRY_FREE(request_json);
        return AIRY_ENOMEM;
    }
    snprintf(auth_header, strlen(service->config.api_key) + 32, "Authorization: Bearer %s", service->config.api_key);
    headers = curl_slist_append(headers, auth_header);
    AIRY_FREE(auth_header);
    headers = curl_slist_append(headers, "Content-Type: application/json");
    curl_easy_setopt(service->curl, CURLOPT_HTTPHEADER, headers);

    /* 设置超时 */
    curl_easy_setopt(service->curl, CURLOPT_TIMEOUT_MS, (long) service->config.timeout_ms);

    /* 准备响应缓冲区 */
    memory_buffer_t response = {0};
    curl_easy_setopt(service->curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(service->curl, CURLOPT_WRITEDATA, (void *) &response);

    /* 执行请求 */
    CURLcode res = curl_easy_perform(service->curl);
    curl_slist_free_all(headers);
    AIRY_FREE(request_json);
    AIRY_FREE(url);

    if (res != CURLE_OK)
    {
        AIRY_LOG_ERROR("LLM service call failed: %s", curl_easy_strerror(res));
        if (response.data)
            AIRY_FREE(response.data);
        return AIRY_EUNKNOWN;
    }

    /* 检查 HTTP 状态码 */
    long response_code = 0;
    curl_easy_getinfo(service->curl, CURLINFO_RESPONSE_CODE, &response_code);
    if (response_code != 200)
    {
        AIRY_LOG_ERROR("LLM service returned error code: %ld", response_code);
        if (response.data)
            AIRY_FREE(response.data);
        return AIRY_EUNKNOWN;
    }

    /* 解析响应 JSON */
    cJSON *response_json = cJSON_Parse(response.data);
    AIRY_FREE(response.data);

    if (!response_json)
    {
        AIRY_LOG_ERROR("Failed to parse LLM response");
        return AIRY_EUNKNOWN;
    }

    /* 提取响应内容 */
    cJSON *choices = cJSON_GetObjectItemCaseSensitive(response_json, "choices");
    if (!choices || !cJSON_IsArray(choices) || cJSON_GetArraySize(choices) == 0)
    {
        AIRY_LOG_ERROR("No choices in LLM response");
        cJSON_Delete(response_json);
        return AIRY_EUNKNOWN;
    }

    cJSON *first_choice = cJSON_GetArrayItem(choices, 0);
    cJSON *message_obj  = cJSON_GetObjectItemCaseSensitive(first_choice, "message");
    if (!message_obj)
    {
        AIRY_LOG_ERROR("No message in LLM response");
        cJSON_Delete(response_json);
        return AIRY_EUNKNOWN;
    }

    cJSON *content = cJSON_GetObjectItemCaseSensitive(message_obj, "content");
    if (!content || !cJSON_IsString(content))
    {
        AIRY_LOG_ERROR("No content in LLM response");
        cJSON_Delete(response_json);
        return AIRY_EUNKNOWN;
    }

    *out_response = AIRY_STRDUP(content->valuestring);
    cJSON_Delete(response_json);

    if (!*out_response)
    {
        return AIRY_ENOMEM;
    }

    airy_mr_metering_increment(AIRY_METER_LLM_CALLS, 1);

    return AIRY_SUCCESS;
}
