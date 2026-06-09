/**
 * @file hybrid.c
 * @brief 混合检索实现（加权融合、RRF�?
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "check.h"
#include "layer2_feature.h"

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
    AGENTOS_FREE(bm25_dscores);
    for (size_t i = 0; i < vec_count; i++)
        AGENTOS_FREE(vec_ids[i]);
    AGENTOS_FREE(vec_ids);
    AGENTOS_FREE(vec_scores);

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

    // 构建候选集�?
    size_t         cap   = vec_count + bm25_count;
    hybrid_item_t *items = AGENTOS_CALLOC(cap, sizeof(hybrid_item_t));
    if (!items)
    {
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
    AGENTOS_FREE(bm25_dscores);
    for (size_t i = 0; i < vec_count; i++)
        AGENTOS_FREE(vec_ids[i]);
    AGENTOS_FREE(vec_ids);
    AGENTOS_FREE(vec_scores);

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
