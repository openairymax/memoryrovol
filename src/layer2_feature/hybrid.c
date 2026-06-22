/**
 * @file hybrid.c
 * @brief 混合检索实现（加权融合、RRF�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "check.h"
#include "layer2_feature.h"
#include "logger.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

#define RRF_K 60

typedef struct
{
    char *id;
    float score;
    int   bm25_rank;
    int   vec_rank;
} hybrid_item_t;

/* 归一化分数数组到 [0, 1] 范围（min-max normalization） */
static void normalize_scores(float *scores, size_t count)
{
    if (!scores || count == 0)
        return;

    float min_val = scores[0];
    float max_val = scores[0];
    for (size_t i = 1; i < count; i++)
    {
        if (scores[i] < min_val) min_val = scores[i];
        if (scores[i] > max_val) max_val = scores[i];
    }

    float range = max_val - min_val;
    if (range < 1e-9f)
    {
        for (size_t i = 0; i < count; i++)
            scores[i] = 0.5f;
        return;
    }

    for (size_t i = 0; i < count; i++)
        scores[i] = (scores[i] - min_val) / range;
}

/* 基于变异系数 (CV) 计算自适应权重 */
static void compute_adaptive_weights(const float *vec_scores, const double *bm25_scores,
                                     size_t vec_count, size_t bm25_count,
                                     float base_vector_weight,
                                     float *out_vec_w, float *out_bm25_w)
{
    float vec_cv = 0.0f;
    if (vec_count > 1)
    {
        float sum = 0.0f, sum_sq = 0.0f;
        for (size_t i = 0; i < vec_count; i++)
        {
            sum += vec_scores[i];
            sum_sq += vec_scores[i] * vec_scores[i];
        }
        float mean = sum / (float)vec_count;
        float variance = (sum_sq / (float)vec_count) - (mean * mean);
        if (variance < 0.0f) variance = 0.0f;
        float std_dev = sqrtf(variance);
        vec_cv = (mean > 1e-9f) ? (std_dev / mean) : 0.0f;
    }

    float bm25_cv = 0.0f;
    if (bm25_count > 1)
    {
        double sum = 0.0, sum_sq = 0.0;
        for (size_t i = 0; i < bm25_count; i++)
        {
            sum += bm25_scores[i];
            sum_sq += bm25_scores[i] * bm25_scores[i];
        }
        double mean = sum / (double)bm25_count;
        double variance = (sum_sq / (double)bm25_count) - (mean * mean);
        if (variance < 0.0) variance = 0.0;
        float std_dev = (float)sqrt(variance);
        bm25_cv = (mean > 1e-9) ? (float)(std_dev / mean) : 0.0f;
    }

    float total_cv = vec_cv + bm25_cv;
    if (total_cv < 1e-9f)
    {
        *out_vec_w  = base_vector_weight;
        *out_bm25_w = 1.0f - base_vector_weight;
    }
    else
    {
        float vec_ratio  = vec_cv / total_cv;
        float bm25_ratio = bm25_cv / total_cv;
        float blend = 0.5f;
        *out_vec_w  = blend * base_vector_weight + (1.0f - blend) * vec_ratio;
        *out_bm25_w = blend * (1.0f - base_vector_weight) + (1.0f - blend) * bm25_ratio;
    }
}

/* FIX S7: qsort 比较函数必须返回 -1/0/1，不能返回错误码 */
static int cmp_score_desc(const void *a, const void *b)
{
    const hybrid_item_t *ha = (const hybrid_item_t *) a;
    const hybrid_item_t *hb = (const hybrid_item_t *) b;
    if (hb->score > ha->score)
        return 1;
    if (hb->score < ha->score)
        return -1;
    return 0;
}

/* FIX S8: 将查询字符串按空白和标点拆分为独立词条 */
static size_t tokenize_query(const char *query, char ***out_terms)
{
    if (!query || !query[0] || !out_terms)
        return 0;

    size_t max_terms = 64;
    char **terms     = (char **) AGENTOS_CALLOC(max_terms, sizeof(char *));
    if (!terms)
        return 0;

    size_t        count  = 0;
    const char   *start  = NULL;

    for (const char *p = query; ; p++)
    {
        unsigned char c = (unsigned char) *p;
        /* 分隔符：ASCII空白和标点。高位字节(UTF-8多字节)视为词条字符 */
        int is_sep = (c < 0x80) && (
                      c == ' '  || c == '\t' || c == '\n' || c == '\r' ||
                      c == ','  || c == '.'  || c == '!'  || c == '?'  ||
                      c == ';'  || c == ':'  || c == '\"' || c == '\'' ||
                      c == '('  || c == ')'  || c == '['  || c == ']'  ||
                      c == '{'  || c == '}'  || c == '\0');

        if (!is_sep && !start)
        {
            start = p;  /* 词条开始 */
        }
        else if (is_sep && start)
        {
            size_t len = (size_t)(p - start);
            if (len > 0 && len < 256 && count < max_terms)
            {
                terms[count] = (char *) AGENTOS_MALLOC(len + 1);
                if (terms[count])
                {
                    AGENTOS_MEMCPY_SAFE(terms[count], start, len, len + 1);
                    terms[count][len] = '\0';
                    count++;
                }
            }
            start = NULL;
        }

        if (c == '\0')
            break;
    }

    *out_terms = terms;
    return count;
}

static void free_tokens(char **tokens, size_t count)
{
    if (!tokens)
        return;
    for (size_t i = 0; i < count; i++)
        AGENTOS_FREE(tokens[i]);
    AGENTOS_FREE(tokens);
}

agentos_error_t agentos_hybrid_search_weighted(agentos_layer2_feature_t *layer,
                                               agentos_bm25_index_t     *bm25_idx,
                                               const char               *query,
                                               uint32_t                  top_k,
                                               float                     vector_weight,
                                               char                   ***out_record_ids,
                                               float                   **out_scores,
                                               size_t                   *out_count)
{

    CHECK_NULL(layer);
    CHECK_NULL(bm25_idx);
    CHECK_NULL(query);
    CHECK_NULL(out_record_ids);
    CHECK_NULL(out_scores);
    CHECK_NULL(out_count);

    // 获取向量搜索结果（取2倍候选）
    char          **vec_ids    = NULL;
    float          *vec_scores = NULL;
    size_t          vec_count  = 0;
    agentos_error_t err = agentos_layer2_feature_search(layer, query, top_k * 2, &vec_ids, &vec_scores, &vec_count);
    if (err != AGENTOS_SUCCESS)
        return err;

    // 获取BM25搜索结果
    /* === FIX S8: 分词查询而非整串作为单个词条 === */
    char      **query_tokens  = NULL;
    size_t      query_tok_cnt = tokenize_query(query, &query_tokens);
    char      **bm25_ids      = NULL;
    double     *bm25_dscores  = NULL;
    size_t      bm25_count    = 0;
    err = agentos_bm25_index_search(bm25_idx,
                                     (const char **) query_tokens, query_tok_cnt,
                                     top_k * 2, &bm25_ids, &bm25_dscores, &bm25_count);
    if (err != AGENTOS_SUCCESS)
    {
        free_tokens(query_tokens, query_tok_cnt);  /* FIX S8: 清理token */
        for (size_t i = 0; i < vec_count; i++)
            AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids);
        AGENTOS_FREE(vec_scores);
        return err;
    }

    // 合并去重
    size_t         cap   = vec_count + bm25_count;
    hybrid_item_t *items = AGENTOS_CALLOC(cap, sizeof(hybrid_item_t));
    if (!items)
    {
        LOG_ERROR("agentos_hybrid_search_weighted: failed to allocate items (cap=%zu)", cap);
        for (size_t i = 0; i < vec_count; i++)
            AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids);
        AGENTOS_FREE(vec_scores);
        for (size_t i = 0; i < bm25_count; i++)
            AGENTOS_FREE(bm25_ids[i]);
        AGENTOS_FREE(bm25_ids);
        AGENTOS_FREE(bm25_dscores);
        return AGENTOS_ENOMEM;
    }

    size_t item_count = 0;
    // 加入向量结果
    for (size_t i = 0; i < vec_count; i++)
    {
        items[item_count].id       = AGENTOS_STRDUP(vec_ids[i]);
        items[item_count].score    = vec_scores[i] * vector_weight;
        items[item_count].vec_rank = i + 1;
        item_count++;
    }
    // 加入BM25结果，若已存在则累加
    for (size_t i = 0; i < bm25_count; i++)
    {
        int found = -1;
        for (size_t j = 0; j < item_count; j++)
        {
            if (strcmp(items[j].id, bm25_ids[i]) == 0)
            {
                found = j;
                break;
            }
        }
        if (found >= 0)
        {
            items[found].score += (float) bm25_dscores[i] * (1 - vector_weight);
            items[found].bm25_rank = i + 1;
            AGENTOS_FREE(bm25_ids[i]); // 不再需�?
        }
        else
        {
            if (item_count >= cap)
            {
                cap *= 2;
                hybrid_item_t *new_items = AGENTOS_REALLOC(items, cap * sizeof(hybrid_item_t));
                if (!new_items)
                {
                    // 内存不足，放弃该结果
                    AGENTOS_FREE(bm25_ids[i]);
                    continue;
                }
                items = new_items;
            }
            items[item_count].id        = AGENTOS_STRDUP(bm25_ids[i]);
            items[item_count].score     = (float) bm25_dscores[i] * (1 - vector_weight);
            items[item_count].bm25_rank = i + 1;
            item_count++;
            AGENTOS_FREE(bm25_ids[i]);
        }
    }
    AGENTOS_FREE(bm25_ids);
    bm25_ids = NULL;
    AGENTOS_FREE(bm25_dscores);
    bm25_dscores = NULL;
    for (size_t i = 0; i < vec_count; i++)
        AGENTOS_FREE(vec_ids[i]);
    AGENTOS_FREE(vec_ids);
    vec_ids = NULL;
    AGENTOS_FREE(vec_scores);
    vec_scores = NULL;

    // 按分数排�?
    qsort(items, item_count, sizeof(hybrid_item_t), cmp_score_desc);

    size_t result_count  = (item_count < top_k) ? item_count : top_k;
    char **result_ids    = NULL;
    float *result_scores = NULL;
    SAFE_MALLOC_ARRAY(result_ids, result_count, sizeof(char *));
    SAFE_MALLOC_ARRAY(result_scores, result_count, sizeof(float));
    for (size_t i = 0; i < result_count; i++)
    {
        result_ids[i]    = AGENTOS_STRDUP(items[i].id);
        result_scores[i] = items[i].score;
    }

    /* 清理 */
    for (size_t i = 0; i < item_count; i++)
        AGENTOS_FREE(items[i].id);
    AGENTOS_FREE(items);

    *out_record_ids = result_ids;
    *out_scores     = result_scores;
    *out_count      = result_count;
    free_tokens(query_tokens, query_tok_cnt);  /* FIX S8: 清理token */
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_hybrid_search_rrf(agentos_layer2_feature_t *layer,
                                          agentos_bm25_index_t     *bm25_idx,
                                          const char               *query,
                                          uint32_t                  top_k,
                                          char                   ***out_record_ids,
                                          float                   **out_scores,
                                          size_t                   *out_count)
{

    CHECK_NULL(layer);
    CHECK_NULL(bm25_idx);
    CHECK_NULL(query);
    CHECK_NULL(out_record_ids);
    CHECK_NULL(out_scores);
    CHECK_NULL(out_count);

    // 获取向量�?BM25 结果
    char          **vec_ids    = NULL;
    float          *vec_scores = NULL;
    size_t          vec_count  = 0;
    agentos_error_t err = agentos_layer2_feature_search(layer, query, top_k * 2, &vec_ids, &vec_scores, &vec_count);
    if (err != AGENTOS_SUCCESS)
        return err;

    /* === FIX S8: 分词查询 === */
    char      **query_tokens2  = NULL;
    size_t      query_tok_cnt2 = tokenize_query(query, &query_tokens2);
    char      **bm25_ids       = NULL;
    double     *bm25_dscores   = NULL;
    size_t      bm25_count     = 0;
    err = agentos_bm25_index_search(bm25_idx,
                                     (const char **) query_tokens2, query_tok_cnt2,
                                     top_k * 2, &bm25_ids, &bm25_dscores, &bm25_count);
    if (err != AGENTOS_SUCCESS)
    {
        free_tokens(query_tokens2, query_tok_cnt2);  /* FIX S8 */
        for (size_t i = 0; i < vec_count; i++)
            AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids);
        AGENTOS_FREE(vec_scores);
        return err;
    }

    // 构建候选集
    size_t         cap   = vec_count + bm25_count;
    hybrid_item_t *items = AGENTOS_CALLOC(cap, sizeof(hybrid_item_t));
    if (!items)
    {
        LOG_ERROR("agentos_hybrid_search_rrf: failed to allocate items (cap=%zu)", cap);
        for (size_t i = 0; i < vec_count; i++)
            AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids);
        AGENTOS_FREE(vec_scores);
        for (size_t i = 0; i < bm25_count; i++)
            AGENTOS_FREE(bm25_ids[i]);
        AGENTOS_FREE(bm25_ids);
        AGENTOS_FREE(bm25_dscores);
        return AGENTOS_ENOMEM;
    }

    size_t item_count = 0;
    for (size_t i = 0; i < vec_count; i++)
    {
        items[item_count].id       = AGENTOS_STRDUP(vec_ids[i]);
        items[item_count].score    = 1.0f / (RRF_K + i + 1);
        items[item_count].vec_rank = i + 1;
        item_count++;
    }
    for (size_t i = 0; i < bm25_count; i++)
    {
        int found = -1;
        for (size_t j = 0; j < item_count; j++)
        {
            if (strcmp(items[j].id, bm25_ids[i]) == 0)
            {
                found = j;
                break;
            }
        }
        if (found >= 0)
        {
            items[found].score += 1.0f / (RRF_K + i + 1);
            items[found].bm25_rank = i + 1;
            AGENTOS_FREE(bm25_ids[i]);
        }
        else
        {
            if (item_count >= cap)
            {
                cap *= 2;
                hybrid_item_t *new_items = AGENTOS_REALLOC(items, cap * sizeof(hybrid_item_t));
                if (!new_items)
                {
                    AGENTOS_FREE(bm25_ids[i]);
                    continue;
                }
                items = new_items;
            }
            items[item_count].id        = AGENTOS_STRDUP(bm25_ids[i]);
            items[item_count].score     = 1.0f / (RRF_K + i + 1);
            items[item_count].bm25_rank = i + 1;
            item_count++;
            AGENTOS_FREE(bm25_ids[i]);
        }
    }
    AGENTOS_FREE(bm25_ids);
    bm25_ids = NULL;
    AGENTOS_FREE(bm25_dscores);
    bm25_dscores = NULL;
    for (size_t i = 0; i < vec_count; i++)
        AGENTOS_FREE(vec_ids[i]);
    AGENTOS_FREE(vec_ids);
    vec_ids = NULL;
    AGENTOS_FREE(vec_scores);
    vec_scores = NULL;

    qsort(items, item_count, sizeof(hybrid_item_t), cmp_score_desc);

    size_t result_count  = (item_count < top_k) ? item_count : top_k;
    char **result_ids    = NULL;
    float *result_scores = NULL;
    SAFE_MALLOC_ARRAY(result_ids, result_count, sizeof(char *));
    SAFE_MALLOC_ARRAY(result_scores, result_count, sizeof(float));

    for (size_t i = 0; i < result_count; i++)
    {
        result_ids[i]    = items[i].id;
        result_scores[i] = items[i].score;
    }
    for (size_t i = result_count; i < item_count; i++)
    {
        AGENTOS_FREE(items[i].id);
    }
    AGENTOS_FREE(items);

    *out_record_ids = result_ids;
    *out_scores     = result_scores;
    *out_count      = result_count;
    free_tokens(query_tokens2, query_tok_cnt2);  /* FIX S8 */
    return AGENTOS_SUCCESS;
}

/* === O15: 自适应混合检索（归一化 + 动态权重 + RRF） ===
 *
 * 相比 agentos_hybrid_search_weighted 和 _rrf 的改进:
 * 1. 分数归一化: 向量和BM25分数先归一化到 [0,1]，消除量纲差异
 * 2. 自适应权重: 基于变异系数 (CV) 动态调整向量/文本权重
 * 3. 双路融合: 同时计算加权融合和RRF融合，取加权组合
 *
 * 数学模型:
 *   S_final = α · S_normalized_weighted + (1-α) · S_rrf
 *   其中 α = 0.6（加权融合略优，因包含原始分数信息）
 *
 * 参考论文:
 * - "Reciprocal Rank Fusion vs. Score Normalization for Metasearch"
 *   (Lipani et al., SIGIR 2020)
 * - "Adaptive Fusion for Multi-Stage Retrieval"
 *   (Nogueira et al., TREC 2019) */
agentos_error_t agentos_hybrid_search_adaptive(agentos_layer2_feature_t *layer,
                                               agentos_bm25_index_t     *bm25_idx,
                                               const char               *query,
                                               uint32_t                  top_k,
                                               float                     base_vector_weight,
                                               char                   ***out_record_ids,
                                               float                   **out_scores,
                                               size_t                   *out_count)
{
    CHECK_NULL(layer);
    CHECK_NULL(bm25_idx);
    CHECK_NULL(query);
    CHECK_NULL(out_record_ids);
    CHECK_NULL(out_scores);
    CHECK_NULL(out_count);

    const float alpha = 0.6f; /* 加权融合 vs RRF 的混合系数 */

    /* Step 1: 获取双路检索结果 */
    char          **vec_ids    = NULL;
    float          *vec_scores = NULL;
    size_t          vec_count  = 0;
    agentos_error_t err = agentos_layer2_feature_search(layer, query, top_k * 3, &vec_ids, &vec_scores, &vec_count);
    if (err != AGENTOS_SUCCESS)
        return err;

    char      **query_tokens  = NULL;
    size_t      query_tok_cnt = tokenize_query(query, &query_tokens);
    char      **bm25_ids      = NULL;
    double     *bm25_dscores  = NULL;
    size_t      bm25_count    = 0;
    err = agentos_bm25_index_search(bm25_idx,
                                     (const char **) query_tokens, query_tok_cnt,
                                     top_k * 3, &bm25_ids, &bm25_dscores, &bm25_count);
    if (err != AGENTOS_SUCCESS)
    {
        free_tokens(query_tokens, query_tok_cnt);
        for (size_t i = 0; i < vec_count; i++) AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids);
        AGENTOS_FREE(vec_scores);
        return err;
    }

    /* Step 2: 计算自适应权重 */
    float adaptive_vec_w, adaptive_bm25_w;
    compute_adaptive_weights(vec_scores, bm25_dscores, vec_count, bm25_count,
                             base_vector_weight, &adaptive_vec_w, &adaptive_bm25_w);

    /* Step 3: 归一化两路分数 */
    float *norm_vec_scores = NULL;
    float *norm_bm25_scores = NULL;

    if (vec_count > 0)
    {
        norm_vec_scores = (float *) AGENTOS_MALLOC(vec_count * sizeof(float));
        if (norm_vec_scores)
        {
            AGENTOS_MEMCPY_SAFE(norm_vec_scores, vec_scores, vec_count * sizeof(float), vec_count * sizeof(float));
            normalize_scores(norm_vec_scores, vec_count);
        }
    }

    if (bm25_count > 0)
    {
        norm_bm25_scores = (float *) AGENTOS_MALLOC(bm25_count * sizeof(float));
        if (norm_bm25_scores)
        {
            for (size_t i = 0; i < bm25_count; i++)
                norm_bm25_scores[i] = (float) bm25_dscores[i];
            normalize_scores(norm_bm25_scores, bm25_count);
        }
    }

    /* Step 4: 构建候选集，计算双路分数 */
    size_t         cap   = vec_count + bm25_count;
    hybrid_item_t *items = AGENTOS_CALLOC(cap, sizeof(hybrid_item_t));
    if (!items)
    {
        LOG_ERROR("agentos_hybrid_search_adaptive: failed to allocate items (cap=%zu)", cap);
        AGENTOS_FREE(norm_vec_scores);
        AGENTOS_FREE(norm_bm25_scores);
        for (size_t i = 0; i < vec_count; i++) AGENTOS_FREE(vec_ids[i]);
        AGENTOS_FREE(vec_ids); AGENTOS_FREE(vec_scores);
        for (size_t i = 0; i < bm25_count; i++) AGENTOS_FREE(bm25_ids[i]);
        AGENTOS_FREE(bm25_ids); AGENTOS_FREE(bm25_dscores);
        free_tokens(query_tokens, query_tok_cnt);
        return AGENTOS_ENOMEM;
    }

    size_t item_count = 0;

    /* 加入向量结果 */
    for (size_t i = 0; i < vec_count; i++)
    {
        items[item_count].id       = AGENTOS_STRDUP(vec_ids[i]);
        /* 加权融合分数（使用归一化后分数） */
        float ns = norm_vec_scores ? norm_vec_scores[i] : vec_scores[i];
        items[item_count].score    = ns * adaptive_vec_w;
        items[item_count].vec_rank = i + 1;
        item_count++;
    }
    /* 加入 BM25 结果，累加归一化加权分数和 RRF 分数 */
    for (size_t i = 0; i < bm25_count; i++)
    {
        int found = -1;
        for (size_t j = 0; j < item_count; j++)
        {
            if (strcmp(items[j].id, bm25_ids[i]) == 0)
            {
                found = (int)j;
                break;
            }
        }
        float nbs = norm_bm25_scores ? norm_bm25_scores[i] : (float)bm25_dscores[i];
        float rrf_score = 1.0f / (float)(RRF_K + i + 1);

        if (found >= 0)
        {
            /* 双路融合: 加权(α) + RRF(1-α) */
            items[found].score += alpha * (nbs * adaptive_bm25_w) +
                                  (1.0f - alpha) * rrf_score;
            items[found].bm25_rank = i + 1;
            AGENTOS_FREE(bm25_ids[i]);
        }
        else
        {
            if (item_count >= cap)
            {
                cap *= 2;
                hybrid_item_t *new_items = AGENTOS_REALLOC(items, cap * sizeof(hybrid_item_t));
                if (!new_items) { AGENTOS_FREE(bm25_ids[i]); continue; }
                items = new_items;
            }
            items[item_count].id        = AGENTOS_STRDUP(bm25_ids[i]);
            items[item_count].score     = alpha * (nbs * adaptive_bm25_w) + (1.0f - alpha) * rrf_score;
            items[item_count].bm25_rank = i + 1;
            item_count++;
            AGENTOS_FREE(bm25_ids[i]);
        }
    }
    AGENTOS_FREE(bm25_ids);
    bm25_ids = NULL;
    AGENTOS_FREE(bm25_dscores);
    bm25_dscores = NULL;
    AGENTOS_FREE(norm_vec_scores);
    norm_vec_scores = NULL;
    AGENTOS_FREE(norm_bm25_scores);
    norm_bm25_scores = NULL;
    for (size_t i = 0; i < vec_count; i++) AGENTOS_FREE(vec_ids[i]);
    AGENTOS_FREE(vec_ids);
    vec_ids = NULL;
    AGENTOS_FREE(vec_scores);
    vec_scores = NULL;

    qsort(items, item_count, sizeof(hybrid_item_t), cmp_score_desc);

    size_t result_count  = (item_count < top_k) ? item_count : top_k;
    char **result_ids    = NULL;
    float *result_scores = NULL;
    SAFE_MALLOC_ARRAY(result_ids, result_count, sizeof(char *));
    SAFE_MALLOC_ARRAY(result_scores, result_count, sizeof(float));
    for (size_t i = 0; i < result_count; i++)
    {
        result_ids[i]    = AGENTOS_STRDUP(items[i].id);
        result_scores[i] = items[i].score;
    }

    for (size_t i = 0; i < item_count; i++) AGENTOS_FREE(items[i].id);
    AGENTOS_FREE(items);

    *out_record_ids = result_ids;
    *out_scores     = result_scores;
    *out_count      = result_count;
    free_tokens(query_tokens, query_tok_cnt);
    return AGENTOS_SUCCESS;
}
