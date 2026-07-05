/**
 * @file bm25.c
 * @brief BM25 内存索引实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer2_feature.h"
#include "logger.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* === S20 FIX: 比较函数用于 qsort 替代 O(n²) 冒泡排序 === */
typedef struct { size_t idx; double score; } bm25_score_idx_t;

static int bm25_cmp_score_desc(const void *a, const void *b)
{
    double sa = ((const bm25_score_idx_t *)a)->score;
    double sb = ((const bm25_score_idx_t *)b)->score;
    if (sa > sb) return -1;
    if (sa < sb) return 1;
    return 0;
}

#define BM25_K1 1.2
#define BM25_B 0.75

typedef struct
{
    char  *term;
    size_t tf;
} bm25_term_entry_t;

typedef struct
{
    char              *doc_id;
    bm25_term_entry_t *terms;
    size_t             term_count;
    size_t             term_cap;
    size_t             doc_len;
} bm25_doc_t;

typedef struct
{
    char  *term;
    size_t df;
} bm25_df_entry_t;

struct agentrt_bm25_index
{
    bm25_doc_t      *docs;
    size_t           doc_count;
    size_t           doc_cap;
    bm25_df_entry_t *df_table;
    size_t           df_count;
    size_t           df_cap;
    double           avg_dl;
    size_t           total_terms;
};

agentrt_bm25_index_t *agentrt_bm25_index_create(size_t capacity)
{
    agentrt_bm25_index_t *idx = AGENTRT_CALLOC(1, sizeof(agentrt_bm25_index_t));
    if (!idx)
        return NULL;

    size_t cap = capacity > 0 ? capacity : 16;
    idx->docs  = AGENTRT_CALLOC(cap, sizeof(bm25_doc_t));
    if (!idx->docs)
    {
        AGENTRT_FREE(idx);
        return NULL;
    }
    idx->doc_cap  = cap;
    idx->df_cap   = 64;
    idx->df_table = AGENTRT_CALLOC(idx->df_cap, sizeof(bm25_df_entry_t));
    if (!idx->df_table)
    {
        AGENTRT_FREE(idx->docs);
        AGENTRT_FREE(idx);
        return NULL;
    }
    return idx;
}

void agentrt_bm25_index_destroy(agentrt_bm25_index_t *idx)
{
    if (!idx)
        return;
    for (size_t i = 0; i < idx->doc_count; i++)
    {
        AGENTRT_FREE(idx->docs[i].doc_id);
        for (size_t j = 0; j < idx->docs[i].term_count; j++)
            AGENTRT_FREE(idx->docs[i].terms[j].term);
        AGENTRT_FREE(idx->docs[i].terms);
    }
    AGENTRT_FREE(idx->docs);
    for (size_t i = 0; i < idx->df_count; i++)
        AGENTRT_FREE(idx->df_table[i].term);
    AGENTRT_FREE(idx->df_table);
    AGENTRT_FREE(idx);
}

static size_t bm25_find_df(agentrt_bm25_index_t *idx, const char *term)
{
    for (size_t i = 0; i < idx->df_count; i++)
    {
        if (strcmp(idx->df_table[i].term, term) == 0)
            return i;
    }
    return (size_t) -1;
}

static void bm25_update_df(agentrt_bm25_index_t *idx, const char *term)
{
    size_t pos = bm25_find_df(idx, term);
    if (pos != (size_t) -1)
    {
        idx->df_table[pos].df++;
        return;
    }
    if (idx->df_count >= idx->df_cap)
    {
        idx->df_cap *= 2;
        bm25_df_entry_t *new_tbl = AGENTRT_REALLOC(idx->df_table, idx->df_cap * sizeof(bm25_df_entry_t));
        if (!new_tbl)
            return;
        idx->df_table = new_tbl;
    }
    idx->df_table[idx->df_count].term = AGENTRT_STRDUP(term);
    idx->df_table[idx->df_count].df   = 1;
    idx->df_count++;
}

int agentrt_bm25_index_add_doc(agentrt_bm25_index_t *idx, const char *doc_id, const char **terms, size_t term_count)
{
    if (!idx)
    {
        LOG_ERROR("agentrt_bm25_index_add_doc: NULL index parameter");
        return AGENTRT_EINVAL;
    }
    if (!doc_id || !terms || term_count == 0)
    {
        LOG_ERROR("agentrt_bm25_index_add_doc: NULL/empty parameter (doc_id=%p, terms=%p, term_count=%zu)",
                  (void*)doc_id, (void*)terms, term_count);
        return AGENTRT_EINVAL;
    }

    if (idx->doc_count >= idx->doc_cap)
    {
        idx->doc_cap         = idx->doc_cap > 0 ? idx->doc_cap * 2 : 16;
        bm25_doc_t *new_docs = AGENTRT_REALLOC(idx->docs, idx->doc_cap * sizeof(bm25_doc_t));
        if (!new_docs)
        {
            LOG_ERROR("agentrt_bm25_index_add_doc: failed to expand docs array (doc_id=%s, new_cap=%zu)",
                      doc_id, idx->doc_cap);
            return AGENTRT_EINVAL;
        }
        idx->docs = new_docs;
    }

    bm25_doc_t *doc = &idx->docs[idx->doc_count];
    AGENTRT_MEMSET(doc, 0, sizeof(bm25_doc_t));
    doc->doc_id = AGENTRT_STRDUP(doc_id);
    if (!doc->doc_id)
    {
        LOG_ERROR("agentrt_bm25_index_add_doc: failed to duplicate doc_id (doc_id=%s)", doc_id);
        return AGENTRT_EINVAL;
    }

    doc->term_cap = term_count > 0 ? term_count : 4;
    doc->terms    = AGENTRT_CALLOC(doc->term_cap, sizeof(bm25_term_entry_t));
    if (!doc->terms)
    {
        LOG_ERROR("agentrt_bm25_index_add_doc: failed to allocate terms array (doc_id=%s, term_cap=%zu)",
                  doc_id, doc->term_cap);
        AGENTRT_FREE(doc->doc_id);
        return AGENTRT_EINVAL;
    }

    for (size_t i = 0; i < term_count; i++)
    {
        const char *t = terms[i];
        if (!t)
            continue;

        size_t found = (size_t) -1;
        for (size_t j = 0; j < doc->term_count; j++)
        {
            if (strcmp(doc->terms[j].term, t) == 0)
            {
                found = j;
                break;
            }
        }

        if (found != (size_t) -1)
        {
            doc->terms[found].tf++;
        }
        else
        {
            if (doc->term_count >= doc->term_cap)
            {
                doc->term_cap *= 2;
                bm25_term_entry_t *new_terms = AGENTRT_REALLOC(doc->terms, doc->term_cap * sizeof(bm25_term_entry_t));
                if (!new_terms)
                    return AGENTRT_EINVAL;
                doc->terms = new_terms;
            }
            doc->terms[doc->term_count].term = AGENTRT_STRDUP(t);
            doc->terms[doc->term_count].tf   = 1;
            doc->term_count++;
            bm25_update_df(idx, t);
        }
        doc->doc_len++;
    }

    idx->total_terms += doc->doc_len;
    idx->doc_count++;
    idx->avg_dl = idx->doc_count > 0 ? (double) idx->total_terms / (double) idx->doc_count : 0.0;
    return 0;
}

static double bm25_score_term(const agentrt_bm25_index_t *idx, const bm25_doc_t *doc, const char *query_term)
{
    size_t df_pos = (size_t) -1;
    for (size_t i = 0; i < idx->df_count; i++)
    {
        if (strcmp(idx->df_table[i].term, query_term) == 0)
        {
            df_pos = i;
            break;
        }
    }
    if (df_pos == (size_t) -1)
        return 0.0;

    double df  = (double) idx->df_table[df_pos].df;
    double N   = (double) idx->doc_count;
    double idf = log((N - df + 0.5) / (df + 0.5) + 1.0);
    if (idf < 0.0)
        idf = 0.0;

    double tf = 0.0;
    for (size_t j = 0; j < doc->term_count; j++)
    {
        if (strcmp(doc->terms[j].term, query_term) == 0)
        {
            tf = (double) doc->terms[j].tf;
            break;
        }
    }
    if (tf == 0.0)
        return 0.0;

    double doc_len = (double) doc->doc_len;
    double avgdl   = idx->avg_dl > 0.0 ? idx->avg_dl : 1.0;
    double k1      = BM25_K1;
    double b       = BM25_B;

    double numerator   = tf * (k1 + 1.0);
    double denominator = tf + k1 * (1.0 - b + b * (doc_len / avgdl));
    return idf * (numerator / denominator);
}

int agentrt_bm25_index_search(const agentrt_bm25_index_t *idx,
                              const char                **query_terms,
                              size_t                      query_count,
                              size_t                      max_results,
                              char                     ***out_doc_ids,
                              double                    **out_scores,
                              size_t                     *out_count)
{
    if (!idx || !query_terms || !out_doc_ids || !out_scores || !out_count)
    {
        LOG_ERROR("agentrt_bm25_index_search: NULL parameter (idx=%p, query_terms=%p, out_doc_ids=%p, out_scores=%p, out_count=%p)",
                  (void*)idx, (void*)query_terms, (void*)out_doc_ids, (void*)out_scores, (void*)out_count);
        return AGENTRT_EINVAL;
    }

    size_t n = idx->doc_count;
    if (n == 0 || max_results == 0 || query_count == 0)
    {
        *out_doc_ids = AGENTRT_CALLOC(1, sizeof(char *));
        *out_scores  = AGENTRT_CALLOC(1, sizeof(double));
        *out_count   = 0;
        return 0;
    }

    double *scores = AGENTRT_CALLOC(n, sizeof(double));
    if (!scores)
    {
        LOG_ERROR("agentrt_bm25_index_search: failed to allocate scores array (n=%zu)", n);
        return AGENTRT_EINVAL;
    }

    for (size_t i = 0; i < n; i++)
    {
        scores[i] = 0.0;
        for (size_t q = 0; q < query_count; q++)
        {
            scores[i] += bm25_score_term(idx, &idx->docs[i], query_terms[q]);
        }
    }

    if (n > SIZE_MAX / sizeof(size_t)) {
        AGENTRT_FREE(scores);
        return AGENTRT_EOVERFLOW;
    }
    size_t *ranked = AGENTRT_MALLOC(n * sizeof(size_t));
    if (!ranked)
    {
        LOG_ERROR("agentrt_bm25_index_search: failed to allocate ranked array (n=%zu)", n);
        AGENTRT_FREE(scores);
        return AGENTRT_EINVAL;
    }
    for (size_t i = 0; i < n; i++)
        ranked[i] = i;

    /* === S20 FIX: 使用 qsort 替代 O(n²) 冒泡排序 === */
    {
        bm25_score_idx_t *si = AGENTRT_MALLOC(n * sizeof(bm25_score_idx_t));
        if (si)
        {
            for (size_t i = 0; i < n; i++)
            {
                si[i].idx   = i;
                si[i].score = scores[i];
            }
            qsort(si, n, sizeof(bm25_score_idx_t), bm25_cmp_score_desc);
            for (size_t i = 0; i < n; i++)
                ranked[i] = si[i].idx;
            AGENTRT_FREE(si);
        }
        /* 如果分配失败，使用简单的选择排序作为回退 */
        else
        {
            for (size_t i = 0; i + 1 < n; i++)
            {
                size_t best = i;
                for (size_t j = i + 1; j < n; j++)
                {
                    if (scores[ranked[j]] > scores[ranked[best]])
                        best = j;
                }
                if (best != i)
                {
                    size_t tmp = ranked[i];
                    ranked[i]  = ranked[best];
                    ranked[best] = tmp;
                }
            }
        }
    }

    size_t keep = max_results < n ? max_results : n;
    size_t real = 0;
    for (size_t i = 0; i < keep; i++)
    {
        if (scores[ranked[i]] > 0.0)
            real++;
    }

    char  **ids   = AGENTRT_CALLOC(real > 0 ? real : 1, sizeof(char *));
    double *out_s = AGENTRT_CALLOC(real > 0 ? real : 1, sizeof(double));
    if (!ids || !out_s)
    {
        LOG_ERROR("agentrt_bm25_index_search: failed to allocate result arrays (real=%zu)", real);
        AGENTRT_FREE(ids);
        AGENTRT_FREE(out_s);
        AGENTRT_FREE(scores);
        AGENTRT_FREE(ranked);
        return AGENTRT_EINVAL;
    }

    size_t cnt = 0;
    for (size_t i = 0; i < keep && cnt < real; i++)
    {
        if (scores[ranked[i]] > 0.0)
        {
            ids[cnt]   = AGENTRT_STRDUP(idx->docs[ranked[i]].doc_id);
            out_s[cnt] = scores[ranked[i]];
            cnt++;
        }
    }

    *out_doc_ids = ids;
    *out_scores  = out_s;
    *out_count   = cnt;

    AGENTRT_FREE(scores);
    AGENTRT_FREE(ranked);
    return 0;
}

size_t agentrt_bm25_index_doc_count(const agentrt_bm25_index_t *idx)
{
    return idx ? idx->doc_count : 0;
}

void agentrt_bm25_index_reset(agentrt_bm25_index_t *idx)
{
    if (!idx)
        return;
    for (size_t i = 0; i < idx->doc_count; i++)
    {
        AGENTRT_FREE(idx->docs[i].doc_id);
        for (size_t j = 0; j < idx->docs[i].term_count; j++)
            AGENTRT_FREE(idx->docs[i].terms[j].term);
        AGENTRT_FREE(idx->docs[i].terms);
    }
    idx->doc_count   = 0;
    idx->total_terms = 0;
    idx->avg_dl      = 0.0;
    for (size_t i = 0; i < idx->df_count; i++)
        AGENTRT_FREE(idx->df_table[i].term);
    idx->df_count = 0;
}
