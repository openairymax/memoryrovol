/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client_prompt.c
 * @brief 双思考提示词构建与 S1 验证响应解析
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.67：自 llm_client.c 拆出的双思考辅助单元。S2 校正回调、S1 验证提示词、
 * S2 修正提示词与 S1 响应 JSON 解析逐行搬运，仅去掉 static 并改名为
 * llm_s2_gen/llm_s1_prompt/llm_s2_prompt/llm_s1_parse，供 llm_client_dual.c
 * 跨单元调用（声明见 llm_client_internal.h）。
 *
 * 守卫与原实现一致：仅在 coreloopthree 双思考与元认知模块可用、且非 OSS
 * 构建时编译。现网构建不定义这两个宏，故本单元退化为空翻译单元，需保留
 * 一个 typedef 占位以满足 ISO C 对非空 TU 的要求（-Wpedantic 会报错）。
 */

/* CURL HTTP 客户端（libcurl 已通过CMake检测并定义 AIRY_HAS_CURL=1）
 * 必须在 agentos 合规头文件之前包含，避免 #pragma GCC poison printf 冲突 */
#include <curl/curl.h>

#include "llm_client_internal.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

/* JSON 解析（cJSON 已通过CMake检测并定义 AIRY_HAS_CJSON=1） */
#include <cjson/cJSON.h>

#if !defined(MEMORYROVOL_OSS) && defined(AIRY_HAS_THINKING_CHAIN) && defined(AIRY_HAS_METACOGNITION)

/**
 * @brief S2校正函数 — 调用LLM API根据context修正错误
 *
 * 这是连接llm_client和thinking_chain/metacognition的桥梁函数。
 * 作为airy_mr_mc_apply_correction的corrector_fn参数使用。
 */
airy_err_t llm_s2_gen(const char *input, size_t input_len, char **output, size_t *output_len, void *user_data)
{
    if (!input || !output || !output_len || !user_data)
    {
        return AIRY_EINVAL;
    }

    airy_llm_service_t *service = (airy_llm_service_t *) user_data;
    if (!service->initialized || !service->curl)
    {
        return AIRY_ENOTINIT;
    }

    return airy_llm_service_call(service, input, output);
}

/**
 * @brief 构建S1验证提示词（让LLM扮演验证者角色）
 */
airy_err_t llm_s1_prompt(airy_llm_service_t *service,
                         const char         *original_prompt,
                         const char         *generated_content,
                         const char         *critique_context,
                         char              **out_prompt)
{
    if (!service || !original_prompt || !generated_content || !out_prompt)
    {
        return AIRY_EINVAL;
    }

    size_t buf_size = strlen(original_prompt) + strlen(generated_content) + 1024;
    if (critique_context)
        buf_size += strlen(critique_context);

    char *buf = (char *) AIRY_MALLOC(buf_size);
    if (!buf)
        return AIRY_ENOMEM;

    int written = snprintf(buf,
                           buf_size,
                           "You are a critical verifier (S1 role). Evaluate the following generated content "
                           "for quality and accuracy.\n\n"
                           "[Original Task]\n%s\n\n"
                           "[Generated Content to Verify]\n%s\n\n"
                           "%s"
                           "Respond in JSON format:\n"
                           "{\n"
                           "  \"is_acceptable\": true/false,\n"
                           "  \"confidence\": 0.0-1.0,\n"
                           "  \"relevance_score\": 0.0-1.0,\n"
                           "  \"accuracy_score\": 0.0-1.0,\n"
                           "  \"completeness_score\": 0.0-1.0,\n"
                           "  \"consistency_score\": 0.0-1.0,\n"
                           "  \"clarity_score\": 0.0-1.0,\n"
                           "  \"critique\": \"detailed criticism or empty if acceptable\",\n"
                           "  \"suggested_fix\": \"specific improvement suggestion or empty\"\n"
                           "}",
                           original_prompt,
                           generated_content,
                           critique_context ? critique_context : "");

    if (written <= 0 || (size_t) written >= buf_size)
    {
        AIRY_FREE(buf);
        return AIRY_ENOMEM;
    }

    *out_prompt = buf;
    return AIRY_SUCCESS;
}

/**
 * @brief 构建S2修正提示词（基于S1批判意见重新生成）
 */
airy_err_t llm_s2_prompt(const char *original_prompt,
                         const char *previous_content,
                         const char *critique,
                         int         correction_num,
                         char      **out_prompt)
{
    if (!original_prompt || !previous_content || !critique || !out_prompt)
    {
        return AIRY_EINVAL;
    }

    size_t buf_size = strlen(original_prompt) + strlen(previous_content) + strlen(critique) + 512;
    char  *buf      = (char *) AIRY_MALLOC(buf_size);
    if (!buf)
        return AIRY_ENOMEM;

    int written = snprintf(buf,
                           buf_size,
                           "[Revision Request #%d]\n\n"
                           "Your previous response was reviewed and needs improvement.\n\n"
                           "[Original Task]\n%s\n\n"
                           "[Your Previous Response]\n%s\n\n"
                           "[Reviewer Critique]\n%s\n\n"
                           "Please revise your response addressing all points in the critique. "
                           "Maintain the same structure but improve quality based on feedback.",
                           correction_num,
                           original_prompt,
                           previous_content,
                           critique);

    if (written <= 0 || (size_t) written >= buf_size)
    {
        AIRY_FREE(buf);
        return AIRY_ENOMEM;
    }

    *out_prompt = buf;
    return AIRY_SUCCESS;
}

/**
 * @brief 解析S1验证响应JSON
 */
int llm_s1_parse(
    const char *response, float *out_confidence, float *out_scores, char **out_critique, char **out_suggested_fix)
{
    if (!response)
        return 0;

    cJSON *root = cJSON_Parse(response);
    if (!root)
        return 0;

    int   is_acceptable = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_acceptable"));
    float confidence    = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "confidence"));

    if (out_confidence)
        *out_confidence = confidence;

    if (out_scores)
    {
        out_scores[0] = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "relevance_score"));
        out_scores[1] = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "accuracy_score"));
        out_scores[2] = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "completeness_score"));
        out_scores[3] = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "consistency_score"));
        out_scores[4] = (float) cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(root, "clarity_score"));
    }

    if (out_critique)
    {
        cJSON *crit   = cJSON_GetObjectItemCaseSensitive(root, "critique");
        *out_critique = crit && cJSON_IsString(crit) ? AIRY_STRDUP(crit->valuestring) : NULL;
    }

    if (out_suggested_fix)
    {
        cJSON *fix         = cJSON_GetObjectItemCaseSensitive(root, "suggested_fix");
        *out_suggested_fix = fix && cJSON_IsString(fix) ? AIRY_STRDUP(fix->valuestring) : NULL;
    }

    cJSON_Delete(root);
    return is_acceptable;
}

#else /* 双思考或元认知模块不可用：本单元为空，保留占位避免空 TU */

typedef int llm_client_prompt_unit_marker;

#endif /* !MEMORYROVOL_OSS && AIRY_HAS_THINKING_CHAIN && AIRY_HAS_METACOGNITION */
