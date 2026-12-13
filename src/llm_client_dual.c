/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client_dual.c
 * @brief 完整双思考会话编排（S2 生成 → S1 验证 → 修正循环）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.67：自 llm_client.c 拆出的完整双思考实现单元。会话编排、结果结构与
 * 公开入口（airy_llm_dual_think / airy_llm_dual_result_free /
 * airy_llm_dual_think_simple）逐行搬运；提示词构建与 S1 响应解析改由
 * llm_client_prompt.c 提供（llm_s1_prompt/llm_s1_parse/llm_s2_prompt）。
 *
 * 守卫与原实现一致：仅在 coreloopthree 双思考与元认知模块可用、且非 OSS
 * 构建时编译。现网构建不定义这两个宏，本单元退化为空翻译单元，保留一个
 * typedef 占位以满足 ISO C 对非空 TU 的要求（-Wpedantic 会报错）；单轮
 * 降级路径由 llm_client.c 承担。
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

#if !defined(MEMORYROVOL_OSS) && defined(AIRY_HAS_THINKING_CHAIN) && defined(AIRY_HAS_METACOGNITION)

struct airy_mr_dual_think_config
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

struct airy_mr_dual_think_result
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

/**
 * @brief 执行完整双思考推理会话
 */
airy_err_t airy_llm_dual_think(airy_llm_service_t                *service,
                               const airy_mr_dual_think_config_t *config,
                               const char                        *user_prompt,
                               airy_mr_dual_think_result_t      **out_result)
{
    if (!service || !user_prompt || !out_result)
    {
        return AIRY_EINVAL;
    }
    if (!service->initialized || !service->curl)
    {
        return AIRY_ENOTINIT;
    }

    /* 应用默认配置 */
    airy_mr_dual_think_config_t defaults = {.max_corrections       = 3,
                                            .acceptance_threshold  = 0.7f,
                                            .timeout_ms            = 30000,
                                            .enable_context_window = 1,
                                            .context_window_tokens = 8192,
                                            .enable_working_memory = 1,
                                            .wm_capacity           = 64,
                                            .system_prompt         = NULL,
                                            .temperature_s2        = 0.7f,
                                            .temperature_s1        = 0.3f};
    if (!config)
        config = &defaults;

    /* 分配结果结构 */
    airy_mr_dual_think_result_t *result =
        (airy_mr_dual_think_result_t *) AIRY_CALLOC(1, sizeof(airy_mr_dual_think_result_t));
    if (!result)
        return AIRY_ENOMEM;

    result->total_steps       = 0;
    result->total_corrections = 0;
    result->final_confidence  = 0.0f;
    result->accepted          = 0;
    result->final_output      = NULL;
    result->chain_stats_json  = NULL;

    /* 创建思考链路 */
    airy_mr_thinking_chain_t *chain = NULL;
    airy_err_t                err   = tc_chain_create(user_prompt,
                                                      config->enable_context_window ? config->context_window_tokens : 0,
                                                      config->enable_working_memory ? config->wm_capacity : 0,
                                                      &chain);
    if (err != AIRY_SUCCESS)
    {
        AIRY_FREE(result);
        return err;
    }

    /* 创建元认知引擎 */
    airy_mr_metacognition_t *meta = NULL;
    err                           = airy_mr_mc_create(&meta);
    if (err != AIRY_SUCCESS)
    {
        tc_chain_destroy(chain);
        AIRY_FREE(result);
        return err;
    }
    airy_mr_mc_set_chain(meta, chain);

    /* 启动思考链路 */
    tc_chain_start(chain);

    uint64_t start_ns = airy_time_monotonic_ns();

    /* ========== Phase 2: 流式批判循环 ========== */

    /* Step 1: S2首次生成 */
    airy_mr_thinking_step_t *gen_step = NULL;
    err = tc_step_create(chain, TC_STEP_GENERATION, user_prompt, strlen(user_prompt), NULL, 0, &gen_step);
    if (err != AIRY_SUCCESS)
        goto cleanup_fail;

    char  *current_content = NULL;
    size_t current_len     = 0;

    /* 构建带系统提示的完整prompt（如果有） */
    char       *full_prompt   = NULL;
    const char *actual_prompt = user_prompt;
    if (config->system_prompt)
    {
        size_t plen = strlen(config->system_prompt) + strlen(user_prompt) + 16;
        full_prompt = (char *) AIRY_MALLOC(plen);
        if (full_prompt)
        {
            snprintf(full_prompt, plen, "%s\n\n%s", config->system_prompt, user_prompt);
            actual_prompt = full_prompt;
        }
    }

    err = airy_llm_service_call(service, actual_prompt, &current_content);
    if (full_prompt)
        AIRY_FREE(full_prompt);

    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Dual-think S2 initial generation failed: err=%d", (int) err);
        goto cleanup_fail;
    }
    current_len = strlen(current_content);

    /* 记录到Context Window */
    tc_context_window_append(chain->ctx_window, current_content, current_len);

    /* 标记步骤完成 */
    tc_step_complete(gen_step, current_content, current_len, 0.75f, "S2-generator");
    result->total_steps++;

    /* 存储到Working Memory */
    if (config->enable_working_memory)
    {
        tc_working_memory_store(
            chain->working_mem, "initial_output", current_content, current_len + 1, "text/plain", 1);
    }

    /* Step 2-N: S1验证 → [修正循环] */
    int    correction_round = 0;
    float  best_confidence  = 0.0f;
    char  *best_content     = NULL;
    size_t best_len         = 0;
    int    accepted         = 0;

    while (correction_round < config->max_corrections)
    {
        /* 构建S1验证提示 */
        char  *s1_prompt  = NULL;
        char  *recent_ctx = NULL;
        size_t ctx_len    = 0;

        tc_context_window_get_recent(chain->ctx_window, 500, &recent_ctx, &ctx_len);

        err = llm_s1_prompt(service, user_prompt, current_content, recent_ctx, &s1_prompt);
        if (recent_ctx)
            AIRY_FREE(recent_ctx);

        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Failed to build S1 prompt, accepting current content");
            accepted = 1;
            break;
        }

        /* 调用LLM进行S1验证 */
        char *s1_response = NULL;
        err               = airy_llm_service_call(service, s1_prompt, &s1_response);
        AIRY_FREE(s1_prompt);

        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("S1 verification LLM call failed: err=%d, accepting current", (int) err);
            accepted = 1;
            AIRY_FREE(s1_response);
            break;
        }

        /* 解析S1验证结果 */
        float confidence    = 0.0f;
        float dim_scores[5] = {0};
        char *critique      = NULL;
        char *suggested_fix = NULL;

        int is_valid = llm_s1_parse(s1_response, &confidence, dim_scores, &critique, &suggested_fix);
        AIRY_FREE(s1_response);

        /* 创建验证步骤记录 */
        airy_mr_thinking_step_t *verify_step = NULL;
        tc_step_create(
            chain, TC_STEP_VERIFICATION, user_prompt, strlen(user_prompt), &gen_step->step_id, 1, &verify_step);

        int verify_valid = (is_valid || confidence >= config->acceptance_threshold) ? 1 : 0;
        tc_step_verify(verify_step, &verify_valid, critique ? critique : "", critique ? strlen(critique) : 0);
        tc_step_complete(verify_step,
                         critique ? critique : "No critique (accepted)",
                         critique ? strlen(critique) : 18,
                         confidence,
                         "S1-verifier");
        result->total_steps++;

        /* 同时运行元认知本地评估（作为交叉验证） */
        mc_evaluation_result_t mc_eval;
        char                  *mc_ctx     = NULL;
        size_t                 mc_ctx_len = 0;
        tc_context_window_get_recent(chain->ctx_window, 300, &mc_ctx, &mc_ctx_len);
        airy_mr_mc_evaluate_step(meta, gen_step, mc_ctx, mc_ctx_len, &mc_eval);
        if (mc_ctx)
            AIRY_FREE(mc_ctx);

        /* 综合判断：LLM S1验证 + 元认知本地评估 */
        float combined_confidence = (confidence + mc_eval.overall_score) / 2.0f;
        if (combined_confidence > best_confidence)
        {
            best_confidence = combined_confidence;
            if (best_content)
                AIRY_FREE(best_content);
            best_content = AIRY_STRDUP(current_content);
            best_len     = current_len;
        }

        /* 反馈到元认知校准器 */
        airy_mr_mc_feedback(meta, confidence, verify_valid);

        if (verify_valid && mc_eval.is_acceptable)
        {
            accepted                 = 1;
            result->final_confidence = combined_confidence;
            if (mc_eval.critique_text)
                AIRY_FREE(mc_eval.critique_text);
            if (critique)
                AIRY_FREE(critique);
            if (suggested_fix)
                AIRY_FREE(suggested_fix);
            break;
        }

        /* 未通过 → 准备修正 */
        correction_round++;
        result->total_corrections++;

        AIRY_LOG_INFO("Dual-think round %d: not accepted (conf=%.2f, mc=%.2f), correcting...",
                      correction_round,
                      confidence,
                      mc_eval.overall_score);

        if (correction_round >= config->max_corrections)
        {
            AIRY_LOG_WARN("Dual-think: max corrections (%d) reached, using best result", config->max_corrections);
            if (mc_eval.critique_text)
                AIRY_FREE(mc_eval.critique_text);
            if (critique)
                AIRY_FREE(critique);
            if (suggested_fix)
                AIRY_FREE(suggested_fix);
            break;
        }

        /* 使用元认知纠错或LLM建议修复 */
        const char *fix_text = (suggested_fix && strlen(suggested_fix) > 5)
                                   ? suggested_fix
                                   : (mc_eval.critique_text ? mc_eval.critique_text : "Please improve quality.");

        /* 构建修正提示 */
        char *corr_prompt = NULL;
        err = llm_s2_prompt(user_prompt, current_content, fix_text, correction_round, &corr_prompt);
        if (mc_eval.critique_text)
            AIRY_FREE(mc_eval.critique_text);
        if (critique)
            AIRY_FREE(critique);
        if (suggested_fix)
            AIRY_FREE(suggested_fix);

        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Failed to build correction prompt, stopping");
            break;
        }

        /* 创建修正步骤 */
        airy_mr_thinking_step_t *corr_step   = NULL;
        uint32_t                 corr_deps[] = {verify_step->step_id};
        tc_step_create(chain, TC_STEP_CORRECTION, corr_prompt, strlen(corr_prompt), corr_deps, 1, &corr_step);

        /* S2重新生成 */
        char *corrected_content = NULL;
        err                     = airy_llm_service_call(service, corr_prompt, &corrected_content);
        AIRY_FREE(corr_prompt);

        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Correction generation failed: err=%d, keeping previous", (int) err);
            tc_step_complete(corr_step, "correction_failed", 16, 0.0f, "S2-corrector");
            result->total_steps++;
            break;
        }

        /* 更新当前内容 */
        AIRY_FREE(current_content);
        current_content = corrected_content;
        current_len     = strlen(corrected_content);

        /* 追加到Context Window */
        tc_context_window_append(chain->ctx_window, corrected_content, current_len);

        tc_step_complete(corr_step, corrected_content, current_len, 0.60f, "S2-corrector");
        result->total_steps++;
    }

    /* ========== 输出结果 ========== */
    uint64_t end_ns    = airy_time_monotonic_ns();
    result->elapsed_ns = end_ns - start_ns;
    result->accepted   = accepted;

    if (accepted && current_content)
    {
        result->final_output     = AIRY_STRDUP(current_content);
        result->final_output_len = strlen(current_content);
    }
    else if (best_content)
    {
        result->final_output     = best_content;
        best_content             = NULL;
        result->final_output_len = best_len;
    }
    else
    {
        result->final_output     = AIRY_STRDUP(current_content ? current_content : "(no output)");
        result->final_output_len = strlen(result->final_output);
    }

    /* 获取链路统计 */
    tc_chain_stats(chain, &result->chain_stats_json, &result->chain_stats_len);

    AIRY_LOG_INFO("Dual-think complete: steps=%u corrections=%u accepted=%d conf=%.2f elapsed=%.1fms",
                  result->total_steps,
                  result->total_corrections,
                  result->accepted,
                  result->final_confidence,
                  (double) (result->elapsed_ns / 1000000));

    AIRY_FREE(current_content);
    if (best_content)
        AIRY_FREE(best_content);
    airy_mr_mc_destroy(meta);
    tc_chain_stop(chain);
    tc_chain_destroy(chain);
    *out_result = result;
    return AIRY_SUCCESS;

cleanup_fail:
    AIRY_FREE(current_content);
    if (best_content)
        AIRY_FREE(best_content);
    airy_mr_mc_destroy(meta);
    tc_chain_stop(chain);
    tc_chain_destroy(chain);
    result->final_output     = NULL;
    result->final_output_len = 0;
    *out_result              = result;
    return err;
}

void airy_llm_dual_result_free(airy_mr_dual_think_result_t *result)
{
    if (!result)
        return;
    if (result->final_output)
        AIRY_FREE(result->final_output);
    if (result->chain_stats_json)
        AIRY_FREE(result->chain_stats_json);
    AIRY_FREE(result);
}

airy_err_t airy_llm_dual_think_simple(airy_llm_service_t *service,
                                      const char         *user_prompt,
                                      char              **out_response)
{
    if (!service || !user_prompt || !out_response)
        return AIRY_EINVAL;

    airy_mr_dual_think_result_t *result = NULL;
    airy_err_t                   err    = airy_llm_dual_think(service, NULL, user_prompt, &result);
    if (err != AIRY_SUCCESS)
        return err;

    if (result && result->final_output)
    {
        *out_response        = result->final_output;
        result->final_output = NULL;
    }
    else
    {
        *out_response = AIRY_STRDUP("");
    }

    airy_llm_dual_result_free(result);
    return AIRY_SUCCESS;
}

#else /* 双思考或元认知模块不可用：本单元为空，保留占位避免空 TU */

typedef int llm_client_dual_unit_marker;

#endif /* !MEMORYROVOL_OSS && AIRY_HAS_THINKING_CHAIN && AIRY_HAS_METACOGNITION */
