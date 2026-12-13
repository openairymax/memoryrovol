/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file llm_client_internal.h
 * @brief LLM 客户端内部契约（llm_client 单元族私有，不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.67：原 1226 行 llm_client.c 按职责拆为四单元（G24：每件 < 500 行）：
 *   llm_client.c        服务生命周期、完整调用与单轮降级路径
 *   llm_client_http.c   单轮 HTTP 交换（curl 请求构造与响应解析）
 *   llm_client_dual.c   完整双思考会话编排（仅在 THINKING_CHAIN 可用时编译）
 *   llm_client_prompt.c 双思考提示词构建与 S1 响应解析（同上）
 *
 * 双思考可选模块头文件在 0.1.19 C3 退役后已不存在，两个 AIRY_HAS_* 宏在
 * 当前所有构建中均未定义，故 dual/prompt 两件在现网构建下为空单元；
 * 其实现按「原样保留、条件编译边界不变」搬迁，不做删改。
 * 对外契约仍是 include/llm_client.h。
 */
#ifndef AIRY_MROVOL_LLM_CLIENT_INTERNAL_H
#define AIRY_MROVOL_LLM_CLIENT_INTERNAL_H

/* CURL HTTP 客户端（libcurl 已通过CMake检测并定义 AIRY_HAS_CURL=1）
 * 必须在 agentos 合规头文件之前包含，避免 #pragma GCC poison printf 冲突 */
#include <curl/curl.h>

#include "../include/llm_client.h"

#include <stddef.h>
#include <stdint.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"

/* 双思考系统模块 (DS-004集成)
 * 注意：这些头文件来自 AgentRT coreloopthree 模块。
 * CMake 构建时应通过 target_include_directories 设置正确的包含路径。
 */
#if defined(AIRY_HAS_THINKING_CHAIN)
    #include "thinking_chain.h"
#endif
#if defined(AIRY_HAS_METACOGNITION)
    #include "metacognition.h"
#endif

#ifndef AIRY_HAS_THINKING_CHAIN
    #define airy_mr_thinking_chain_t void
    #define AIRY_TC_PHASE_INITIAL 0
    #define AIRY_TC_PHASE_ANALYSIS 1
    #define AIRY_TC_PHASE_SYNTHESIS 2
#endif

#ifndef AIRY_HAS_METACOGNITION
    #define airy_mr_metacognition_t void
    #define AIRY_MC_LEVEL_NONE 0
    #define AIRY_MC_LEVEL_BASIC 1
    #define AIRY_MC_LEVEL_REFLECTIVE 2
#endif

/**
 * @brief 内存缓冲区（用于 HTTP 响应）
 */
typedef struct
{
    char  *data;
    size_t size;
} memory_buffer_t;

/**
 * @brief LLM 服务内部结构
 */
struct airy_llm_service
{
    airy_llm_config_t config;      /**< 配置 */
    CURL                *curl;        /**< CURL 句柄 */
    int                  initialized; /**< 初始化标志 */
};

/* 完整双思考实现的跨单元辅助（llm_client_prompt.c 提供）。
 * 判据与实现单元的守卫完全一致：宏未定义时既无声明也无定义，与拆件前
 * 「静态函数只在同一条件块内可见」等价。 */
#if !defined(MEMORYROVOL_OSS) && defined(AIRY_HAS_THINKING_CHAIN) && defined(AIRY_HAS_METACOGNITION)

airy_err_t llm_s2_gen(
    const char *input, size_t input_len, char **output, size_t *output_len, void *user_data);
airy_err_t llm_s1_prompt(airy_llm_service_t *service,
                         const char         *original_prompt,
                         const char         *generated_content,
                         const char         *critique_context,
                         char              **out_prompt);
airy_err_t llm_s2_prompt(const char *original_prompt,
                         const char *previous_content,
                         const char *critique,
                         int         correction_num,
                         char      **out_prompt);
int        llm_s1_parse(
    const char *response, float *out_confidence, float *out_scores, char **out_critique, char **out_suggested_fix);

#endif /* 完整双思考实现可用 */

#endif /* AIRY_MROVOL_LLM_CLIENT_INTERNAL_H */
