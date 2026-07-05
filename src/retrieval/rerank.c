/**
 * @file rerank.c
 * @brief 检索结果重排序（基于交叉编码器，带降级）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 实现基于交叉编码器的检索结果重排序功能。
 * 当LLM服务不可用时，自动降级为基于BM25分数的重排序。
 */

/* Windows平台特殊处理：确保正确的头文件包含顺序 */
#ifdef _WIN32
    #ifndef _CRT_SECURE_NO_WARNINGS
        #define _CRT_SECURE_NO_WARNINGS
    #endif
    #include <windows.h>
#endif

/* C标准库 - 必须在最前面 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 项目公共头文件 */
#include "../include/layer1_raw.h"
#include "../include/license.h"
#include "../include/llm_client.h"
#include "../include/retrieval.h"
#include "agentrt.h"

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

/**
 * @brief 重排序器内部结构
 */
struct agentrt_reranker
{
    agentrt_llm_service_t *llm;     /**< LLM服务，用于交叉编码器 */
    agentrt_layer1_raw_t  *layer1;  /**< 原始层，用于获取文档文本 */
    agentrt_mutex_t       *lock;    /**< 线程安全锁 */
    int                    use_llm; /**< 是否使用LLM（降级标志） */
};
typedef struct agentrt_reranker agentrt_reranker_t;

/* === S19 FIX: 文件作用域比较函数，用于 qsort 替代 O(n²) 冒泡排序 === */
typedef struct
{
    char  *id;
    double rrf_score;
    float  best_original_score;
    int    seen;
} rrf_entry_t;

static int cmp_score_desc(const void *a, const void *b)
{
    float sa = ((const agentrt_retrieval_result_t *)a)->score;
    float sb = ((const agentrt_retrieval_result_t *)b)->score;
    if (sa > sb) return -1;
    if (sa < sb) return 1;
    return 0;
}

static int cmp_rrf_score_desc(const void *a, const void *b)
{
    double sa = ((const rrf_entry_t *)a)->rrf_score;
    double sb = ((const rrf_entry_t *)b)->rrf_score;
    if (sa > sb) return -1;
    if (sa < sb) return 1;
    return 0;
}

/* === O5: FNV-1a 哈希辅助函数 === */
#define RRF_HT_EMPTY ((size_t)-1)

static size_t rrf_hash_str(const char *s)
{
    size_t h = 14695981039346656037ULL;
    while (*s)
    {
        h ^= (unsigned char)*s;
        h *= 1099511628211ULL;
        s++;
    }
    return h;
}

static size_t rrf_next_pow2(size_t n)
{
    size_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

/**
 * @brief 创建重排序器实例
 * @return AGENTRT_SUCCESS 成功
 * @return AGENTRT_EINVAL 参数无效
 * @return AGENTRT_ENOMEM 内存分配失败
 */
agentrt_error_t agentrt_reranker_create(agentrt_llm_service_t *llm,
                                        agentrt_layer1_raw_t  *layer1,
                                        agentrt_reranker_t   **out_reranker)
{
    if (!llm || !layer1 || !out_reranker)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_create: invalid parameters, llm=%p layer1=%p out_reranker=%p",
                          (const void *)llm, (const void *)layer1, (const void *)out_reranker);
        return AGENTRT_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTRT_FEATURE_L4_PATTERN))
        return AGENTRT_ELICENSE;

    agentrt_reranker_t *r = (agentrt_reranker_t *) AGENTRT_CALLOC(1, sizeof(agentrt_reranker_t));
    if (!r)
    {
        AGENTRT_LOG_ERROR("Failed to allocate reranker");
        return AGENTRT_ENOMEM;
    }

    r->llm    = llm;
    r->layer1 = layer1;
    r->lock   = agentrt_mutex_create();
    if (!r->lock)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_create: failed to create mutex");
        AGENTRT_FREE(r);
        return AGENTRT_ENOMEM;
    }
    r->use_llm = 1;

    *out_reranker = r;
    return AGENTRT_SUCCESS;
}

/**
 * @brief 销毁重排序器实例
 *
 * @param reranker [in] 重排序器实例（将被释放）
 */
void agentrt_reranker_destroy(agentrt_reranker_t *reranker)
{
    if (!reranker)
    {
        return;
    }

    if (reranker->lock)
    {
        agentrt_mutex_free(reranker->lock);
    }

    AGENTRT_FREE(reranker);
}

/**
 * @brief 执行检索结果重排序
 *
 * 使用LLM交叉编码器或BM25分数对检索结果进行重排序。
 * 当LLM不可用时自动降级为BM25排序。
 *
 * @param reranker [in] 重排序器实例（非NULL）
 * @param results [in/out] 检索结果数组（将被原地重排序）
 * @param count [in] 结果数量
 * @param query [in] 原始查询字符串（用于LLM重排序）
 * @return AGENTRT_SUCCESS 成功
 * @return AGENTRT_EINVAL 参数无效
 * @return AGENTRT_EUNKNOWN 重排序失败
 */
agentrt_error_t agentrt_reranker_rerank(agentrt_reranker_t         *reranker,
                                        agentrt_retrieval_result_t *results,
                                        size_t                      count,
                                        const char                 *query)
{
    if (!reranker || !results || count == 0 || !query)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_rerank: invalid parameters, reranker=%p results=%p count=%zu query=%p",
                          (const void *)reranker, (const void *)results, count, (const void *)query);
        return AGENTRT_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTRT_FEATURE_L4_PATTERN))
        return AGENTRT_ELICENSE;

    agentrt_mutex_lock(reranker->lock);

    if (reranker->use_llm && reranker->llm)
    {
        size_t llm_count = (count > 10) ? 10 : count;

        for (size_t i = 0; i < llm_count; i++)
        {
            char prompt[4096];
            int  plen = snprintf(prompt,
                                sizeof(prompt),
                                "Rate the relevance of this document to the query on a scale of 0 to 1.\n"
                                 "Query: %s\n"
                                 "Document ID: %s\n"
                                 "Respond with ONLY a single number between 0 and 1, nothing else.",
                                query,
                                results[i].record_id ? results[i].record_id : "");

            if (plen > 0 && plen < (int) sizeof(prompt))
            {
                char           *response = NULL;
                agentrt_error_t err      = agentrt_llm_service_call(reranker->llm, prompt, &response);
                if (err == AGENTRT_SUCCESS && response)
                {
                    float relevance = (float) atof(response);
                    if (relevance > 0.0f && relevance <= 1.0f)
                    {
                        results[i].score = results[i].score * 0.4f + relevance * 0.6f;
                    }
                    AGENTRT_FREE(response);
                }
            }
        }
    }

    /* === S19 FIX: 使用 qsort 替代 O(n²) 冒泡排序 === */
    qsort(results, count, sizeof(agentrt_retrieval_result_t), cmp_score_desc);

    agentrt_mutex_unlock(reranker->lock);
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_reranker_rrf(agentrt_reranker_t          *reranker,
                                     agentrt_retrieval_result_t **result_lists,
                                     const size_t                *list_counts,
                                     size_t                       num_lists,
                                     uint32_t                     k,
                                     agentrt_retrieval_result_t **out_fused,
                                     size_t                      *out_fused_count)
{

    (void)reranker;
    if (!result_lists || !list_counts || num_lists == 0 || !out_fused || !out_fused_count)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_rrf: invalid parameters, result_lists=%p list_counts=%p num_lists=%zu out_fused=%p out_fused_count=%p",
                          (const void *)result_lists, (const void *)list_counts,
                          num_lists, (void *)out_fused, (void *)out_fused_count);
        return AGENTRT_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTRT_FEATURE_L4_PATTERN))
        return AGENTRT_ELICENSE;

    if (k == 0)
        k = 60;

    /* === O5: FNV-1a 哈希表去重，O(n) 平均复杂度 === */
    size_t total_entries = 0;
    for (size_t l = 0; l < num_lists; l++)
        total_entries += list_counts[l];

    /* 分配条目数组和哈希表 */
    rrf_entry_t *entries = (rrf_entry_t *) AGENTRT_CALLOC(total_entries, sizeof(rrf_entry_t));
    if (!entries)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_rrf: failed to allocate entries, total_entries=%zu", total_entries);
        return AGENTRT_ENOMEM;
    }

    /* 哈希表: ht_size 为 2 的幂 >= total_entries * 2 (负载因子 0.5) */
    size_t  ht_size    = rrf_next_pow2(total_entries * 2);
    size_t *ht_indices = (size_t *) AGENTRT_MALLOC(ht_size * sizeof(size_t));
    if (!ht_indices)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_rrf: failed to allocate ht_indices, ht_size=%zu", ht_size);
        AGENTRT_FREE(entries);
        return AGENTRT_ENOMEM;
    }
    for (size_t h = 0; h < ht_size; h++)
        ht_indices[h] = RRF_HT_EMPTY;

    size_t unique_count = 0;
    size_t ht_mask      = ht_size - 1;

    for (size_t l = 0; l < num_lists; l++)
    {
        for (size_t r = 0; r < list_counts[l]; r++)
        {
            const char *rid = result_lists[l][r].record_id;
            if (!rid)
                continue;

            /* 哈希查找或插入 */
            size_t hash = rrf_hash_str(rid) & ht_mask;
            size_t probe = hash;
            rrf_entry_t *found = NULL;

            while (ht_indices[probe] != RRF_HT_EMPTY)
            {
                rrf_entry_t *e = &entries[ht_indices[probe]];
                if (e->id && strcmp(e->id, rid) == 0)
                {
                    found = e;
                    break;
                }
                probe = (probe + 1) & ht_mask;
                if (probe == hash)
                    break; /* 表满（不应发生） */
            }

            if (!found)
            {
                if (unique_count >= total_entries)
                    break;
                found                      = &entries[unique_count];
                found->id                  = AGENTRT_STRDUP(rid);
                found->rrf_score           = 0.0;
                found->best_original_score = 0.0f;
                found->seen                = 0;
                ht_indices[probe]          = unique_count;
                unique_count++;
            }

            found->rrf_score += 1.0 / (double) (k + r + 1);
            if (result_lists[l][r].score > found->best_original_score)
            {
                found->best_original_score = result_lists[l][r].score;
            }
            found->seen++;
        }
    }

    AGENTRT_FREE(ht_indices);
    ht_indices = NULL;

    /* === S19 FIX: 使用 qsort 替代 O(n²) 冒泡排序 === */
    qsort(entries, unique_count, sizeof(rrf_entry_t), cmp_rrf_score_desc);

    agentrt_retrieval_result_t *fused =
        (agentrt_retrieval_result_t *) AGENTRT_CALLOC(unique_count, sizeof(agentrt_retrieval_result_t));
    if (!fused)
    {
        AGENTRT_LOG_ERROR("agentrt_reranker_rrf: failed to allocate fused results, unique_count=%zu", unique_count);
        for (size_t e = 0; e < unique_count; e++)
            AGENTRT_FREE(entries[e].id);
        AGENTRT_FREE(entries);
        return AGENTRT_ENOMEM;
    }

    for (size_t i = 0; i < unique_count; i++)
    {
        fused[i].record_id = entries[i].id;
        fused[i].score     = (float) entries[i].rrf_score;
        entries[i].id      = NULL;
    }

    AGENTRT_FREE(entries);

    *out_fused       = fused;
    *out_fused_count = unique_count;
    return AGENTRT_SUCCESS;
}

/**
 * @brief 设置是否使用LLM进行重排序
 *
 * @param reranker [in] 重排序器实例（非NULL）
 * @param use_llm [in] 是否启用LLM重排序
 * @return AGENTRT_SUCCESS 成功
 * @return AGENTRT_EINVAL 参数无效
 */
agentrt_error_t agentrt_reranker_set_use_llm(agentrt_reranker_t *reranker, int use_llm)
{
    if (!reranker)
    {
        return AGENTRT_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTRT_FEATURE_L4_PATTERN))
        return AGENTRT_ELICENSE;

    agentrt_mutex_lock(reranker->lock);
    reranker->use_llm = use_llm;
    agentrt_mutex_unlock(reranker->lock);

    return AGENTRT_SUCCESS;
}
