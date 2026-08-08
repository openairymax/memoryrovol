/**
 * @file llm_client_internal.h
 * @brief LLM客户端内部类型定义（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LLM_CLIENT_INTERNAL_H
#define AIRY_LLM_CLIENT_INTERNAL_H

#include "airy_rt.h"
#include "llm_client.h"
#include "memory_compat.h"

struct airy_llm_service
{
    char            *model_name;
    char            *api_key;
    char            *base_url;
    uint32_t         timeout_ms;
    float            temperature;
    uint32_t         max_tokens;
    int              available;
    airy_mr_mutex_t *lock;
    void            *curl_handle;
};

struct airy_mr_dual_think_result
{
    char    *final_output;
    size_t   final_output_len;
    uint32_t total_steps;
    uint32_t total_corrections;
    uint64_t elapsed_ns;
    float    final_confidence;
    int      accepted;
    char    *chain_stats_json;
    size_t   chain_stats_len;
};

#endif
