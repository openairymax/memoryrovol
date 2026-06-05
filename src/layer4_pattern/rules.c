/**
 * @file rules.c
 * @brief L4 Pattern layer rule generator (with LLM service integration)
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "layer4_internal.h"
#include "license.h"
#include "llm_client.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

struct agentos_rule_generator
{
    agentos_llm_service_t *llm;
    agentos_mutex_t       *lock;
    size_t                 rule_count;
};

agentos_error_t agentos_rule_generator_create(void *llm_service, agentos_rule_generator_t **out_gen)
{

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (!out_gen)
        return AGENTOS_EINVAL;
    agentos_rule_generator_t *gen = (agentos_rule_generator_t *) AGENTOS_CALLOC(1, sizeof(agentos_rule_generator_t));
    if (!gen)
        return AGENTOS_ENOMEM;

    gen->llm  = (agentos_llm_service_t *) llm_service;
    gen->lock = agentos_mutex_create();
    if (!gen->lock)
    {
        AGENTOS_FREE(gen);
        return AGENTOS_ENOMEM;
    }

    *out_gen = gen;
    return AGENTOS_SUCCESS;
}

void agentos_rule_generator_destroy(agentos_rule_generator_t *gen)
{
    if (!gen)
        return;
    if (gen->lock)
        agentos_mutex_destroy(gen->lock);
    AGENTOS_FREE(gen);
}

/**
 * @brief 启发式规则生成（无LLM时的降级方案）
 *
 * 从聚类记忆中提取共性特征，生成基于统计的JSON规则
 */
static char *rule_generate_fallback(const float *cluster_vectors, const char **cluster_ids, size_t count)
{
    if (!cluster_ids || count == 0)
        return NULL;

    /* 计算聚类特征 */
    char name_buffer[128] = {0};
    snprintf(name_buffer, sizeof(name_buffer), "AutoRule_cluster_%zu", count);

    /* 提取高频关键词作为规则条件 */
    char   condition_buffer[512] = {0};
    size_t offset                = snprintf(condition_buffer, sizeof(condition_buffer), "cluster_size=%zu AND ", count);

    /* 使用ID前缀生成简单的匹配条件 */
    if (count > 0 && cluster_ids[0])
    {
        const char *first_id   = cluster_ids[0];
        size_t      prefix_len = 0;
        for (size_t i = 0; i < strlen(first_id) && i < 64; i++)
        {
            if (first_id[i] == '_' || first_id[i] == ':')
                break;
            prefix_len++;
        }
        if (prefix_len > 0)
        {
            snprintf(condition_buffer + offset, sizeof(condition_buffer) - offset, "id_prefix='%.64s'", first_id);
        }
    }

    /* 根据聚类大小计算置信度 */
    float confidence = 0.3f;
    if (count >= 50)
        confidence = 0.9f;
    else if (count >= 20)
        confidence = 0.8f;
    else if (count >= 10)
        confidence = 0.7f;
    else if (count >= 5)
        confidence = 0.6f;
    else if (count >= 2)
        confidence = 0.5f;

    /* 构建JSON规则 */
    char *rule = (char *) AGENTOS_CALLOC(1, 1024);
    if (!rule)
        return NULL;

    snprintf(rule,
             1024,
             "{"
             "\"name\":\"%s\","
             "\"description\":\"Auto-generated rule from %zu memories in cluster\","
             "\"condition\":\"%s\","
             "\"action\":\"tag_cluster\","
             "\"confidence\":%.2f"
             "}",
             name_buffer,
             count,
             condition_buffer[0] ? condition_buffer : "cluster_size>0",
             confidence);

    return rule;
}

agentos_error_t agentos_rule_generator_generate(agentos_rule_generator_t *gen,
                                                const float              *cluster_vectors,
                                                const char              **cluster_ids,
                                                size_t                    count,
                                                char                    **out_rule)
{

    if (!gen || !cluster_vectors || !cluster_ids || count == 0 || !out_rule)
        return AGENTOS_EINVAL;

    char   prompt[4096] = {0};
    size_t offset       = snprintf(
        prompt,
        sizeof(prompt),
        "You are a pattern analyzer. Given the following set of memory IDs that belong to the same cluster:\n");
    for (size_t i = 0; i < count && i < 20 && offset < sizeof(prompt) - 1; i++)
    {
        size_t len = strlen(cluster_ids[i]);
        if (offset + len + 2 < sizeof(prompt))
        {
            memcpy(prompt + offset, cluster_ids[i], len);
            offset += len;
            prompt[offset++] = '\n';
            prompt[offset]   = '\0';
        }
    }
    if (offset < sizeof(prompt) - 100)
    {
        snprintf(prompt + offset,
                 sizeof(prompt) - offset,
                 "\nPlease generate a JSON rule that captures the commons characteristics of this cluster. "
                 "The rule should have fields: 'name', 'description', 'condition', 'action', and 'confidence'. "
                 "Output only valid JSON.");
    }

    if (!gen->llm)
    {
        /* 无LLM服务，使用启发式统计方法从聚类数据生成规则 */
        *out_rule = rule_generate_fallback(cluster_vectors, cluster_ids, count);
        if (!*out_rule)
            return AGENTOS_ENOMEM;
        return AGENTOS_SUCCESS;
    }

    agentos_llm_request_t req;
    AGENTOS_MEMSET(&req, 0, sizeof(req));
    req.model       = "gpt-4";
    req.prompt      = prompt;
    req.max_tokens  = 512;
    req.temperature = 0.7;

    agentos_llm_response_t *resp = NULL;
    agentos_error_t         err  = agentos_llm_complete(gen->llm, &req, &resp);
    if (err != AGENTOS_SUCCESS)
        return err;

    *out_rule = AGENTOS_STRDUP(resp->text);
    agentos_llm_response_free(resp);
    if (*out_rule)
    {
        gen->rule_count++;
        return AGENTOS_SUCCESS;
    }
    return AGENTOS_ENOMEM;
}

agentos_error_t agentos_rule_generator_stats(agentos_rule_generator_t *gen, size_t *out_rule_count)
{
    if (!gen || !out_rule_count)
        return AGENTOS_EINVAL;
    *out_rule_count = gen->rule_count;
    return AGENTOS_SUCCESS;
}
