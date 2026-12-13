/**
 * @file embedder_http.c
 * @brief L2 嵌入器远端后端：OpenAI 与 DeepSeek（curl + cJSON）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.66：自 embedder.c 拆出的远端嵌入单元。行为与拆分前逐行一致：
 * 请求构造、Authorization 头擦除、响应解析与失败返回 0 的契约不变；
 * 降级裁决仍由 embedder.c 的公共 API 统一给出。
 */

#include <curl/curl.h>

#include "embedder_internal.h"
#include "logging_compat.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <cjson/cJSON.h>
#include <stdlib.h>
#include <string.h>

/* JSON转义相关常量 */
#define ESCAPE_TABLE_SIZE 256
#define UNICODE_ESCAPE_LEN 6   /* \uXXXX 的长度 */
#define UNICODE_SNPRINTF_BUF 7 /* snprintf缓冲区大小（6+1） */

/* 内存缓冲区（用于 HTTP 响应） */
typedef struct memory_buffer
{
    char  *data;
    size_t size;
} memory_buffer_t;

/* 回调函数：收集HTTP响应数据 */
static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp)
{
    size_t           realsize = size * nmemb;
    memory_buffer_t *mem      = (memory_buffer_t *) userp;
    char            *ptr      = (char *) AIRY_REALLOC(mem->data, mem->size + realsize + 1);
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

/**
 * @brief JSON字符串转义（防止注入）
 *
 * 转义字符：", \, /, 退格, 换页, 换行, 回车, 制表符, 控制字符(0x00-0x1F)
 * @param src 原始字符串
 * @param out 输出缓冲区（需由调用者释放）
 * @return 转义后的字符串长度，失败返回 -1
 */
static ssize_t json_escape_string(const char *src, char **out)
{
    if (!src || !out)
        return AIRY_EINVAL;

    // 转义查找表：每个字符的转义长度和转义字符串
    static const struct
    {
        const char *escape; // 转义序列，NULL表示直接复制或Unicode转义
        int         len;    // 转义后的长度
    } escape_table[ESCAPE_TABLE_SIZE] = {
        ['"']  = {"\\\"", 2},
        ['\\'] = {"\\\\", 2},
        ['\b'] = {"\\b", 2},
        ['\f'] = {"\\f", 2},
        ['\n'] = {"\\n", 2},
        ['\r'] = {"\\r", 2},
        ['\t'] = {"\\t", 2},
        // 控制字符(0x00-0x1F)由特殊逻辑处理，len=6, escape=NULL
    };

    size_t len         = strlen(src);
    size_t escaped_len = 0;

    // 第一阶段：计算转义后的总长度
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char) src[i];
        if (c < 0x20)
        {
            // 控制字符使用Unicode转义：\uXXXX (6个字符)
            escaped_len += UNICODE_ESCAPE_LEN;
        }
        else if (escape_table[c].len > 0)
        {
            // 特殊转义字符
            escaped_len += escape_table[c].len;
        }
        else
        {
            // 普通字符直接复制
            escaped_len += 1;
        }
    }

    char *escaped = (char *) AIRY_MALLOC(escaped_len + 1);
    if (!escaped)
        return AIRY_EINVAL;

    size_t pos = 0;
    // 第二阶段：填充转义后的字符串
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char) src[i];
        if (c < 0x20)
        {
            // 控制字符：生成Unicode转义序列
            pos += snprintf(escaped + pos, UNICODE_SNPRINTF_BUF, "\\u%04x", c);
        }
        else if (escape_table[c].len > 0 && escape_table[c].escape != NULL)
        {
            // 特殊转义字符：复制转义序列
            const char *esc     = escape_table[c].escape;
            size_t      esc_len = escape_table[c].len;
            for (size_t j = 0; j < esc_len; j++)
            {
                escaped[pos++] = esc[j];
            }
        }
        else
        {
            // 普通字符：直接复制
            escaped[pos++] = (char) c;
        }
    }
    escaped[pos] = '\0';
    *out         = escaped;
    return (ssize_t) pos;
}

/* 生成 OpenAI 嵌入 */
size_t l2e_openai(const char *text, float **out_embedding)
{
    l2e_boot();

    if (!g_embedder || !text)
        return 0;

    CURL *curl = curl_easy_init();
    if (!curl)
        return 0;

    memory_buffer_t chunk = {0};
    chunk.data            = (char *) AIRY_MALLOC(1);
    if (!chunk.data)
    {
        curl_easy_cleanup(curl);
        return 0;
    }

    char *escaped_text = NULL;
    if (json_escape_string(text, &escaped_text) < 0)
    {
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    char *json_data;
    /* 计算所需缓冲区大小：固定部分43字符 + escaped_text长度 + 1个空终止符 */
    size_t json_len = 43 + strlen(escaped_text) + 1;
    json_data       = (char *) AIRY_MALLOC(json_len);
    if (!json_data)
    {
        AIRY_FREE(escaped_text);
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }
    int ret = snprintf(json_data, json_len, "{\"input\":\"%s\",\"model\":\"text-embedding-ada-002\"}", escaped_text);
    AIRY_FREE(escaped_text);
    if (ret < 0 || (size_t) ret >= json_len)
    {
        AIRY_FREE(json_data);
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    struct curl_slist *headers = NULL;
    headers                    = curl_slist_append(headers, "Content-Type: application/json");
    char auth_header[256];
    snprintf(
        auth_header, sizeof(auth_header), "Authorization: Bearer %s", g_embedder->api_key ? g_embedder->api_key : "");
    headers = curl_slist_append(headers, auth_header);
    explicit_bzero(auth_header, sizeof(auth_header));

    curl_easy_setopt(curl, CURLOPT_URL, g_embedder->base_url ? g_embedder->base_url : "https://api.openai.com/v1");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_data);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *) &chunk);

    CURLcode res = curl_easy_perform(curl);

    AIRY_FREE(json_data);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK)
    {
        AIRY_LOG_ERROR("generate_openai_embedding: CURL request failed (curl_code=%d, url=%s)",
                          res, g_embedder->base_url ? g_embedder->base_url : "https://api.openai.com/v1");
        AIRY_FREE(chunk.data);
        return 0;
    }

    /* 简单解析 JSON（实际应用中应使用完整 JSON 解析器） */
    cJSON *root = cJSON_Parse(chunk.data);
    if (!root)
    {
        AIRY_LOG_ERROR("generate_openai_embedding: JSON parse failed (response_len=%zu)", chunk.size);
        AIRY_FREE(chunk.data);
        return 0;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!data || !cJSON_IsArray(data))
    {
        AIRY_LOG_ERROR("generate_openai_embedding: missing or invalid 'data' array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }

    cJSON *embedding_obj = cJSON_GetArrayItem(data, 0);
    if (!embedding_obj)
    {
        AIRY_LOG_ERROR("generate_openai_embedding: empty data array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }
    cJSON *embedding_arr = cJSON_GetObjectItem(embedding_obj, "embedding");
    if (!embedding_arr || !cJSON_IsArray(embedding_arr))
    {
        AIRY_LOG_ERROR("generate_openai_embedding: missing or invalid 'embedding' array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }

    size_t count = (size_t) cJSON_GetArraySize(embedding_arr);
    if (count > SIZE_MAX / sizeof(float)) {
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }
    float *emb   = (float *) airy_mr_malloc_array(count, sizeof(float));

    if (emb)
    {
        for (size_t i = 0; i < count; i++)
        {
            cJSON *val = cJSON_GetArrayItem(embedding_arr, i);
            emb[i]     = val ? (float) val->valuedouble : 0.0f;
        }
        *out_embedding = emb;
    }

    cJSON_Delete(root);
    AIRY_FREE(chunk.data);

    return emb ? count : 0;
}

/* 生成 DeepSeek 嵌入 */
size_t l2e_deepseek(const char *text, float **out_embedding)
{
    l2e_boot();

    if (!g_embedder || !text)
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: NULL parameter (g_embedder=%p, text=%p)",
                          (void*)g_embedder, (void*)text);
        return 0;
    }

    CURL *curl = curl_easy_init();
    if (!curl)
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: curl_easy_init failed");
        return 0;
    }

    memory_buffer_t chunk = {0};
    chunk.data            = (char *) AIRY_MALLOC(1);
    if (!chunk.data)
    {
        curl_easy_cleanup(curl);
        return 0;
    }

    char *escaped_text = NULL;
    if (json_escape_string(text, &escaped_text) < 0)
    {
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    char *json_data;
    /* 计算所需缓冲区大小：固定部分28字符 + escaped_text长度 + 1个空终止符 */
    size_t json_len = 28 + strlen(escaped_text) + 1;
    json_data       = (char *) AIRY_MALLOC(json_len);
    if (!json_data)
    {
        AIRY_FREE(escaped_text);
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }
    int ret = snprintf(json_data, json_len, "{\"input\":\"%s\",\"model\":\"embedding\"}", escaped_text);
    AIRY_FREE(escaped_text);
    if (ret < 0 || (size_t) ret >= json_len)
    {
        AIRY_FREE(json_data);
        AIRY_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    struct curl_slist *headers = NULL;
    headers                    = curl_slist_append(headers, "Content-Type: application/json");
    char auth_header[256];
    snprintf(
        auth_header, sizeof(auth_header), "Authorization: Bearer %s", g_embedder->api_key ? g_embedder->api_key : "");
    headers = curl_slist_append(headers, auth_header);
    explicit_bzero(auth_header, sizeof(auth_header));

    curl_easy_setopt(curl, CURLOPT_URL, g_embedder->base_url ? g_embedder->base_url : "https://api.deepseek.com/v1");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_data);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *) &chunk);

    CURLcode res = curl_easy_perform(curl);

    AIRY_FREE(json_data);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK)
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: CURL request failed (curl_code=%d, url=%s)",
                          res, g_embedder->base_url ? g_embedder->base_url : "https://api.deepseek.com/v1");
        if (chunk.data)
            AIRY_FREE(chunk.data);
        return 0;
    }

    cJSON *root = cJSON_Parse(chunk.data);
    if (!root)
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: JSON parse failed (response_len=%zu)", chunk.size);
        AIRY_FREE(chunk.data);
        return 0;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!data || !cJSON_IsArray(data))
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: missing or invalid 'data' array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }

    cJSON *embedding_obj = cJSON_GetArrayItem(data, 0);
    if (!embedding_obj)
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: empty data array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }
    cJSON *embedding_arr = cJSON_GetObjectItem(embedding_obj, "embedding");
    if (!embedding_arr || !cJSON_IsArray(embedding_arr))
    {
        AIRY_LOG_ERROR("generate_deepseek_embedding: missing or invalid 'embedding' array in response");
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }

    size_t count = (size_t) cJSON_GetArraySize(embedding_arr);
    if (count > SIZE_MAX / sizeof(float))
    {
        cJSON_Delete(root);
        AIRY_FREE(chunk.data);
        return 0;
    }
    float *emb   = (float *) airy_mr_malloc_array(count, sizeof(float));

    if (emb)
    {
        for (size_t i = 0; i < count; i++)
        {
            cJSON *val = cJSON_GetArrayItem(embedding_arr, i);
            emb[i]     = val ? (float) val->valuedouble : 0.0f;
        }
        *out_embedding = emb;
    }

    cJSON_Delete(root);
    AIRY_FREE(chunk.data);

    return emb ? count : 0;
}
