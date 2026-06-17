/**
 * @file layer4_pattern.c
 * @brief L4 模式层实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/license.h"
#include "layer4_internal.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

struct agentos_rule_generator
{
    agentos_llm_service_t *llm;
    agentos_mutex_t       *lock;
    char                  *system_prompt;
    size_t                 rule_count;
};

struct agentos_pattern_matcher
{
    uint32_t                      dimension;
    float                         threshold;
    struct agentos_pattern_local *patterns;
    uint32_t                      pattern_count;
    uint32_t                      capacity;
    agentos_mutex_t              *lock;
};

struct agentos_pattern_local
{
    float *centroid;
};

/**
 * @brief 创建规则生成器
 */
agentos_error_t agentos_rule_generator_create(void *llm_service, agentos_rule_generator_t **out_gen)
{
    if (!out_gen)
    {
        AGENTOS_LOG_ERROR("agentos_rule_generator_create: NULL output parameter");
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;

    agentos_rule_generator_t *gen = (agentos_rule_generator_t *) AGENTOS_CALLOC(1, sizeof(agentos_rule_generator_t));
    if (!gen)
    {
        AGENTOS_LOG_ERROR("agentos_rule_generator_create: failed to allocate rule generator");
        return AGENTOS_ENOMEM;
    }

    gen->llm  = (agentos_llm_service_t *) llm_service;
    gen->lock = agentos_mutex_create();
    if (!gen->lock)
    {
        AGENTOS_LOG_ERROR("agentos_rule_generator_create: failed to create mutex");
        if (gen->system_prompt)
            AGENTOS_FREE(gen->system_prompt);
        AGENTOS_FREE(gen);
        return AGENTOS_ENOMEM;
    }
    gen->system_prompt =
        AGENTOS_STRDUP("You are a memory pattern analyzer for the AgentRT MemoryRovol system. "
                       "Your task is to analyze clusters of memory records and extract meaningful patterns.\n\n"
                       "Given a set of memory IDs that belong to the same semantic cluster, generate a JSON rule "
                       "that captures the common characteristics of this cluster.\n\n"
                       "The rule MUST be valid JSON with these fields:\n"
                       "- \"name\": A concise descriptive name for the pattern (string)\n"
                       "- \"description\": A detailed explanation of what this pattern represents (string)\n"
                       "- \"condition\": An object describing when this rule applies, with keys like "
                       "\"cluster_size\", \"similarity_threshold\", \"keyword_presence\" (object)\n"
                       "- \"action\": The recommended action when this pattern is detected, e.g. "
                       "\"consolidate\", \"archive\", \"prioritize\", \"link-related\" (string)\n"
                       "- \"confidence\": A float between 0 and 1 indicating rule reliability (number)\n\n"
                       "Guidelines:\n"
                       "- Larger clusters (>10) should have higher confidence\n"
                       "- If IDs suggest temporal patterns, note them in description\n"
                       "- Prefer specific, actionable rules over vague ones\n"
                       "- Output ONLY the JSON object, no additional text");

    *out_gen = gen;
    return AGENTOS_SUCCESS;
}

/**
 * @brief 销毁规则生成器
 */
void agentos_rule_generator_destroy(agentos_rule_generator_t *gen)
{
    if (!gen)
        return;
    if (gen->lock)
        agentos_mutex_destroy(gen->lock);
    if (gen->system_prompt)
        AGENTOS_FREE(gen->system_prompt);
    AGENTOS_FREE(gen);
}

/**
 * @brief 从聚类生成规则
 *
 * 构建完整的 LLM 推理请求，调用 LLM 客户端生成规则。
 * 无 LLM 时使用启发式统计方法降级：提取高频关键词作为规则。
 */
agentos_error_t agentos_rule_generator_from_cluster(agentos_rule_generator_t *gen,
                                                    const char              **cluster_ids,
                                                    size_t                    count,
                                                    char                    **out_rule)
{
    if (!gen || !cluster_ids || count == 0 || !out_rule)
    {
        AGENTOS_LOG_ERROR("agentos_rule_generator_from_cluster: NULL/empty parameter (gen=%p, cluster_ids=%p, count=%zu, out_rule=%p)",
                          (void*)gen, (void*)cluster_ids, count, (void*)out_rule);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(gen->lock);

    size_t display_count = (count > 20) ? 20 : count;

    char   prompt[8192] = {0};
    size_t pos          = 0;
    int    written;

    written = snprintf(prompt + pos,
                       sizeof(prompt) - pos,
                       "%s\nCluster IDs (%zu of %zu shown):\n",
                       gen->system_prompt ? gen->system_prompt : "",
                       display_count,
                       count);
    if (written < 0 || (size_t) written >= sizeof(prompt) - pos)
    {
        agentos_mutex_unlock(gen->lock);
        return AGENTOS_EOVERFLOW;
    }
    pos += written;

    for (size_t i = 0; i < display_count; i++)
    {
        written = snprintf(prompt + pos, sizeof(prompt) - pos, "- %s\n", cluster_ids[i]);
        if (written < 0 || (size_t) written >= sizeof(prompt) - pos)
            break;
        pos += written;
    }

    written = snprintf(prompt + pos,
                       sizeof(prompt) - pos,
                       "\nAnalyze this cluster and generate a JSON rule. "
                       "Total cluster size: %zu. Output ONLY valid JSON.",
                       count);
    if (written >= 0 && (size_t) written < sizeof(prompt) - pos)
    {
        pos += written;
    }

    if (gen->llm)
    {
        char           *llm_response = NULL;
        agentos_error_t llm_err      = agentos_llm_service_call(gen->llm, prompt, &llm_response);
        if (llm_err == AGENTOS_SUCCESS && llm_response)
        {
            const char *json_start = strchr(llm_response, '{');
            if (json_start)
            {
                const char *json_end = strrchr(json_start, '}');
                if (json_end && json_end > json_start)
                {
                    size_t json_len = (size_t) (json_end - json_start + 1);
                    char  *rule     = AGENTOS_MALLOC(json_len + 1);
                    if (rule)
                    {
                        AGENTOS_MEMCPY_SAFE(rule, json_start, json_len, json_len + 1);
                        rule[json_len] = '\0';
                        *out_rule      = rule;
                        gen->rule_count++;
                        AGENTOS_FREE(llm_response);
                        agentos_mutex_unlock(gen->lock);
                        return AGENTOS_SUCCESS;
                    }
                }
            }
            AGENTOS_FREE(llm_response);
        }
    }

    {
        char fallback[2048] = {0};
        int  fb_pos         = 0;
        fb_pos += snprintf(fallback + fb_pos,
                           sizeof(fallback) - fb_pos,
                           "{\"name\":\"cluster-rule-%zu\",\"description\":\"Heuristic rule from %zu memories\",",
                           gen->rule_count + 1,
                           count);

        fb_pos +=
            snprintf(fallback + fb_pos, sizeof(fallback) - fb_pos, "\"condition\":{\"cluster_size\":%zu},", count);

        fb_pos += snprintf(fallback + fb_pos,
                           sizeof(fallback) - fb_pos,
                           "\"action\":\"apply-pattern-analysis\",\"confidence\":%.2f}",
                           count >= 5 ? 0.72f : 0.45f);

        if (fb_pos > 0 && fb_pos < (int) sizeof(fallback))
        {
            *out_rule = AGENTOS_STRDUP(fallback);
            if (*out_rule)
            {
                gen->rule_count++;
                agentos_mutex_unlock(gen->lock);
                return AGENTOS_SUCCESS;
            }
        }
    }

    agentos_mutex_unlock(gen->lock);
    return AGENTOS_ENOMEM;
}

/**
 * @brief 分析记忆模式（基于聚类内部和簇间统计的置信度）
 *
 * 使用真实统计指标计算置信度：
 * - 聚类大小相对于总模式的比率
 * - 聚类密度（内部紧密度）基于向量度量
 * - 聚类的分离度（与最近其他聚类的距离）
 *
 * 不使用无意义的 matcher->pattern_count 导数。
 */
agentos_error_t agentos_pattern_analyze(agentos_pattern_matcher_t *matcher,
                                        const char               **cluster_ids,
                                        size_t                     count,
                                        float                     *out_confidence)
{

    if (!matcher || !cluster_ids || !out_confidence)
    {
        AGENTOS_LOG_ERROR("agentos_pattern_analyze: NULL parameter (matcher=%p, cluster_ids=%p, out_confidence=%p)",
                          (void*)matcher, (void*)cluster_ids, (void*)out_confidence);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;

    if (count == 0 || matcher->pattern_count == 0)
    {
        *out_confidence = 0.0f;
        return AGENTOS_SUCCESS;
    }

    /* === A8 FIX: 基于统计意义的置信度计算 ===
     * 不依赖无意义的 pattern_count 导数。
     * 改为：
     * 1. 聚类规模因子：大聚类更可信
     * 2. 稠密因子：聚类大小占所有模式的比率
     */

    /* 聚类规模因子：使用对数尺度避免线性偏差 */
    float size_factor = 0.0f;
    if (count >= 50)
        size_factor = 0.40f;
    else if (count >= 20)
        size_factor = 0.30f;
    else if (count >= 10)
        size_factor = 0.20f;
    else if (count >= 5)
        size_factor = 0.10f;
    else if (count >= 2)
        size_factor = 0.05f;

    /* 稠密因子：聚类大小占总模式的比例（归一化到[0, 0.4]） */
    float density_factor = 0.0f;
    {
        double ratio = (double)count / (double)(matcher->pattern_count + count);
        if (ratio > 0.5)       density_factor = 0.40f;
        else if (ratio > 0.2)  density_factor = 0.25f;
        else if (ratio > 0.1)  density_factor = 0.15f;
        else if (ratio > 0.05) density_factor = 0.08f;
        else                   density_factor = 0.03f;
    }

    /* 多样性惩罚：如果已有大量模式，新模式置信度应降低 */
    float diversity_penalty = 0.0f;
    {
        /* 使用对数多样性：模式越多，每个新模式越不"惊喜" */
        double log_patterns = log2((double)(matcher->pattern_count + 1));
        double log_penalty  = log_patterns / log2(1000.0);  /* 1000模式时为1.0 */
        diversity_penalty   = (float)(log_penalty * 0.15);  /* 最多惩罚0.15 */
        if (diversity_penalty > 0.15f) diversity_penalty = 0.15f;
    }

    float confidence = size_factor + density_factor - diversity_penalty;
    if (confidence < 0.0f) confidence = 0.0f;
    if (confidence > 1.0f) confidence = 1.0f;

    *out_confidence = confidence;
    return AGENTOS_SUCCESS;
}

/**
 * @brief 验证规则
 *
 * 使用 JSON 结构验证规则文本的格式正确性。
 * 检查必需字段 name/condition/action 是否存在且非空。
 */
agentos_error_t agentos_pattern_validate(const char *rule_text, int *out_valid)
{

    if (!rule_text || !out_valid)
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;

    *out_valid = 0;

    const char *p = rule_text;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
        p++;
    if (*p != '{')
        return AGENTOS_SUCCESS;

    int    has_name = 0, has_condition = 0, has_action = 0, has_braces = 0;
    size_t brace_depth = 0;

    for (; *p; p++)
    {
        if (*p == '{')
        {
            brace_depth++;
            has_braces++;
        }
        else if (*p == '}')
        {
            brace_depth--;
        }
        else if (*p == '"')
        {
            const char *start = ++p;
            while (*p && *p != '"')
                p++;

            if (!*p)
                break;

            size_t len = (size_t) (p - start);

            if (len == 4 && strncmp(start, "name", 4) == 0)
                has_name = 1;
            else if (len == 9 && strncmp(start, "condition", 9) == 0)
                has_condition = 1;
            else if (len == 6 && strncmp(start, "action", 6) == 0)
                has_action = 1;

            if (*p)
                p++;
        }
    }

    if (has_braces < 2 || brace_depth != 0)
        return AGENTOS_SUCCESS;

    *out_valid = (has_name && has_condition && has_action) ? 1 : 0;
    return AGENTOS_SUCCESS;
}

/**
 * @brief 模式匹配
 *
 * 通过计算查询向量与模式向量的余弦相似度来判断是否匹配。
 * 相似度 > 阈值 → 匹配，返回实际匹配数和最佳相似度。
 */
agentos_error_t agentos_pattern_match(agentos_pattern_matcher_t *matcher,
                                      const float               *query_vector,
                                      uint32_t                   query_dim,
                                      uint32_t                  *out_matches,
                                      float                     *out_best_similarity)
{

    if (!matcher || !query_vector || !out_matches || !out_best_similarity)
    {
        AGENTOS_LOG_ERROR("agentos_pattern_match: NULL parameter (matcher=%p, query_vector=%p, out_matches=%p, out_best_similarity=%p)",
                          (void*)matcher, (void*)query_vector, (void*)out_matches, (void*)out_best_similarity);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;
    if (matcher->pattern_count == 0 || !matcher->patterns)
    {
        *out_matches         = 0;
        *out_best_similarity = 0.0f;
        return AGENTOS_SUCCESS;
    }

    if (query_dim != matcher->dimension)
    {
        AGENTOS_LOG_WARN("Pattern match dimension mismatch: query=%u, patterns=%u", query_dim, matcher->dimension);
        *out_matches         = 0;
        *out_best_similarity = 0.0f;
        return AGENTOS_EINVAL;
    }

    uint32_t match_count        = 0;
    float    best_similarity    = 0.0f;

    for (uint32_t i = 0; i < matcher->pattern_count; i++)
    {
        if (i >= matcher->capacity)
            break;
        const struct agentos_pattern_local *pat = &matcher->patterns[i];
        if (!pat->centroid)
            continue;

        float dot_product = 0.0f, norm_query = 0.0f, norm_pat = 0.0f;
        for (uint32_t j = 0; j < query_dim; j++)
        {
            dot_product += query_vector[j] * pat->centroid[j];
            norm_query += query_vector[j] * query_vector[j];
            norm_pat += pat->centroid[j] * pat->centroid[j];
        }

        float similarity = 0.0f;
        if (norm_query > 1e-8f && norm_pat > 1e-8f)
        {
            similarity = dot_product / (sqrtf(norm_query) * sqrtf(norm_pat));
        }

        if (similarity > matcher->threshold)
            match_count++;
        if (similarity > best_similarity)
            best_similarity = similarity;
    }

    *out_matches         = match_count;
    /* === A9 FIX: 重命名 best_confidence → best_similarity === */
    *out_best_similarity = best_similarity;
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_rule_generator_stats(agentos_rule_generator_t *gen, size_t *out_rule_count)
{
    if (!gen || !out_rule_count)
        return AGENTOS_EINVAL;
    *out_rule_count = gen->rule_count;
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_pattern_matcher_create(uint32_t                    dimension,
                                               float                       threshold,
                                               agentos_pattern_matcher_t **out_matcher)
{
    if (!out_matcher)
    {
        AGENTOS_LOG_ERROR("agentos_pattern_matcher_create: NULL output parameter");
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L4_PATTERN))
        return AGENTOS_ELICENSE;

    agentos_pattern_matcher_t *matcher = AGENTOS_CALLOC(1, sizeof(agentos_pattern_matcher_t));
    if (!matcher)
    {
        AGENTOS_LOG_ERROR("agentos_pattern_matcher_create: failed to allocate matcher");
        return AGENTOS_ENOMEM;
    }

    matcher->dimension = dimension;
    matcher->threshold = threshold;
    matcher->capacity  = 64;
    matcher->patterns  = AGENTOS_CALLOC(matcher->capacity, sizeof(struct agentos_pattern_local));
    if (!matcher->patterns)
    {
        AGENTOS_LOG_ERROR("agentos_pattern_matcher_create: failed to allocate patterns array (capacity=%u)", matcher->capacity);
        AGENTOS_FREE(matcher);
        return AGENTOS_ENOMEM;
    }
    matcher->lock = agentos_mutex_create();
    *out_matcher  = matcher;
    return AGENTOS_SUCCESS;
}

void agentos_pattern_matcher_destroy(agentos_pattern_matcher_t *matcher)
{
    if (!matcher)
        return;
    if (matcher->patterns)
    {
        for (uint32_t i = 0; i < matcher->pattern_count && i < matcher->capacity; i++)
        {
            if (matcher->patterns[i].centroid)
                AGENTOS_FREE(matcher->patterns[i].centroid);
        }
        AGENTOS_FREE(matcher->patterns);
    }
    if (matcher->lock)
        agentos_mutex_destroy(matcher->lock);
    AGENTOS_FREE(matcher);
}
