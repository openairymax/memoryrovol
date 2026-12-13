/**
 * @file embedder.c
 * @brief L2 特征层嵌入器：进程级单例、惰性初始化与公共 API
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.66：原 1206 行单文件按后端归属拆为三单元，本单元只保留
 * 「公共 API + 全局实例 + 初始化互斥 + 降级裁决」；远端后端见
 * embedder_http.c，本地后端见 embedder_backend.c，共享契约见
 * embedder_internal.h。对外契约（include/embedder.h）零改动。
 */

#include "embedder.h"

#include "../../include/layer2_feature.h"
#include "embedder_internal.h"
#include "logging_compat.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>

embedder_instance_t *g_embedder = NULL;

static airy_mr_mutex_t *g_init_lock   = NULL;
static volatile int     g_initialized = 0;

/* 确保初始化（原 ensure_initialized，跨单元入口名 l2e_boot）*/
void l2e_boot(void)
{
    if (__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE))
        return;

    static airy_mr_mutex_t *local_lock = NULL;
    if (!local_lock)
    {
        airy_mr_mutex_t *new_lock = airy_mr_mutex_create();
        if (!new_lock)
            return;
        if (!__atomic_compare_exchange_n(&g_init_lock, &local_lock, new_lock, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        {
            airy_mr_mutex_free(new_lock);
        }
        else
        {
            local_lock = g_init_lock;
        }
    }
    airy_mr_mutex_lock(g_init_lock);

    if (!g_embedder)
    {
        g_embedder = (embedder_instance_t *) AIRY_CALLOC(1, sizeof(embedder_instance_t));
        if (g_embedder)
        {
            /* === P3.13: 默认使用 BM25+TF-IDF 语义嵌入（取代 hash）===
             * S18 FIX 沿用：无 API 密钥时使用本地计算（BM25 零外部依赖）。
             * hash（LOCAL）保留为降级后端，enable_fallback=1 时自动降级。*/
            g_embedder->type            = EMBEDDER_BM25_TFIDF;
            g_embedder->dimension       = 384;
            g_embedder->enable_fallback = 1;
            g_embedder->lock            = airy_mr_mutex_create();
            /* 分配 BM25 语料统计数组（IDF 计算所需，384 维 * 4 字节 = 1.5KB）*/
            g_embedder->bm25_doc_freq   = (uint32_t *) AIRY_CALLOC(384, sizeof(uint32_t));
            g_embedder->bm25_total_docs  = 0;
            g_embedder->bm25_total_tokens = 0;
            __atomic_store_n(&g_initialized, 1, __ATOMIC_RELEASE);
        }
    }
    else
    {
        __atomic_store_n(&g_initialized, 1, __ATOMIC_RELEASE);
    }

    airy_mr_mutex_unlock(g_init_lock);
}

/* 公共 API */
airy_err_t airy_mr_embedder_init(const char *api_key, const char *base_url, int dimension)
{
    l2e_boot();

    if (!g_embedder)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_init: global embedder not initialized");
        return AIRY_ENOMEM;
    }

    if (api_key)
    {
        if (g_embedder->api_key)
            AIRY_FREE(g_embedder->api_key);
        g_embedder->api_key = AIRY_STRDUP(api_key);
    }

    if (base_url)
    {
        if (g_embedder->base_url)
            AIRY_FREE(g_embedder->base_url);
        g_embedder->base_url = AIRY_STRDUP(base_url);
    }

    if (dimension > 0)
    {
        g_embedder->dimension = dimension;
    }

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_embedder_embed_ex(const char *text,
                                           float      **out_embedding,
                                           size_t      *out_dim,
                                           int         *out_degraded)
{
    if (!text || !out_embedding || !out_dim)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_embed_ex: NULL parameter (text=%p, out_embedding=%p, out_dim=%p)",
                          (void*)text, (void*)out_embedding, (void*)out_dim);
        return AIRY_EINVAL;
    }

    if (out_degraded)
        *out_degraded = 0; /* 默认未降级；hash 降级时置 1（ACC-DT14）*/

    l2e_boot();

    if (!g_embedder)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_embed_ex: global embedder not initialized");
        return AIRY_ENOMEM;
    }

    size_t dim = 0;
    float *emb = NULL;

    switch (g_embedder->type)
    {
    case EMBEDDER_OPENAI:
        dim = l2e_openai(text, &emb);
        break;
    case EMBEDDER_DEEPSEEK:
        dim = l2e_deepseek(text, &emb);
        break;
    case EMBEDDER_SENTENCE_TRANSFORMERS:
        dim = l2e_sentence(text, &emb, g_embedder->dimension);
        break;
    case EMBEDDER_ONNX_RUNTIME:
        dim = l2e_onnx(text, &emb, g_embedder->dimension);
        break;
    case EMBEDDER_BM25_TFIDF:
        /* P3.13: BM25+TF-IDF 语义嵌入（默认后端）*/
        dim = l2e_bm25(text, &emb, g_embedder->dimension, g_embedder);
        break;
    case EMBEDDER_LOCAL:
    default:
        dim = l2e_local(text, &emb, g_embedder->dimension);
        break;
    }

    /* 降级：主后端失败且非 LOCAL 时回退到 hash（标记 degraded=1，ACC-DT14）*/
    if ((dim == 0 || !emb) && g_embedder->enable_fallback && g_embedder->type != EMBEDDER_LOCAL)
    {
        AIRY_LOG_WARN("Embedder backend %d failed, falling back to local hash (degraded)", g_embedder->type);
        dim = l2e_local(text, &emb, g_embedder->dimension);
        if (out_degraded)
            *out_degraded = 1;
    }

    if (dim == 0 || !emb)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_embed_ex: embedding generation failed (type=%d, dim=%zu, emb=%p)",
                          g_embedder ? (int)g_embedder->type : -1, dim, (void*)emb);
        return AIRY_EINVAL;
    }

    *out_embedding = emb;
    *out_dim       = dim;

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_embedder_embed(const char *text, float **out_embedding, size_t *out_dim)
{
    /* 兼容包装：不关心降级标记，委托至 embed_ex */
    return airy_mr_embedder_embed_ex(text, out_embedding, out_dim, NULL);
}

void airy_mr_embedder_cleanup(void)
{
    if (g_embedder)
    {
        if (g_embedder->api_key)
        {
            AIRY_FREE(g_embedder->api_key);
            g_embedder->api_key = NULL;
        }
        if (g_embedder->base_url)
        {
            AIRY_FREE(g_embedder->base_url);
            g_embedder->base_url = NULL;
        }
        if (g_embedder->model_path)
        {
            AIRY_FREE(g_embedder->model_path);
            g_embedder->model_path = NULL;
        }
        /* P3.13: 释放 BM25 语料统计 */
        if (g_embedder->bm25_doc_freq)
        {
            AIRY_FREE(g_embedder->bm25_doc_freq);
            g_embedder->bm25_doc_freq = NULL;
        }
        g_embedder->bm25_total_docs   = 0;
        g_embedder->bm25_total_tokens = 0;
        if (g_embedder->lock)
        {
            airy_mr_mutex_free(g_embedder->lock);
            g_embedder->lock = NULL;
        }
        AIRY_FREE(g_embedder);
        g_embedder = NULL;
    }

    if (g_init_lock)
    {
        airy_mr_mutex_free(g_init_lock);
        g_init_lock = NULL;
    }

    __atomic_store_n(&g_initialized, 0, __ATOMIC_RELEASE);
}

airy_err_t airy_mr_embedder_init_ex(const airy_mr_embedder_config_t *config)
{
    if (!config)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_init_ex: NULL config parameter");
        return AIRY_EINVAL;
    }

    l2e_boot();
    if (!g_embedder)
    {
        AIRY_LOG_ERROR("airy_mr_embedder_init_ex: global embedder not initialized");
        return AIRY_ENOMEM;
    }

    airy_mr_mutex_lock(g_embedder->lock);

    int old_dim = g_embedder->dimension;
    g_embedder->type            = (embedder_type_t) config->type;
    g_embedder->dimension       = config->dimension > 0 ? config->dimension : 384;
    g_embedder->enable_fallback = config->enable_fallback;
    g_embedder->timeout_sec     = config->timeout_sec > 0 ? config->timeout_sec : 30.0f;

    /* P3.13: BM25 语料统计管理 — 维度变化或首次启用 BM25 时（重新）分配 */
    if (g_embedder->type == EMBEDDER_BM25_TFIDF)
    {
        if (!g_embedder->bm25_doc_freq || g_embedder->dimension != old_dim)
        {
            if (g_embedder->bm25_doc_freq)
                AIRY_FREE(g_embedder->bm25_doc_freq);
            g_embedder->bm25_doc_freq = (uint32_t *) AIRY_CALLOC((size_t) g_embedder->dimension, sizeof(uint32_t));
            if (!g_embedder->bm25_doc_freq)
            {
                AIRY_LOG_ERROR("airy_mr_embedder_init_ex: bm25_doc_freq allocation failed (dim=%d)", g_embedder->dimension);
                /* 非致命：BM25 函数内会容忍 NULL doc_freq（IDF 退化为常数）*/
            }
            g_embedder->bm25_total_docs   = 0;
            g_embedder->bm25_total_tokens = 0;
        }
    }

    if (config->api_key)
    {
        if (g_embedder->api_key)
            AIRY_FREE(g_embedder->api_key);
        g_embedder->api_key = AIRY_STRDUP(config->api_key);
    }

    if (config->base_url)
    {
        if (g_embedder->base_url)
            AIRY_FREE(g_embedder->base_url);
        g_embedder->base_url = AIRY_STRDUP(config->base_url);
    }

    if (config->model_path)
    {
        if (g_embedder->model_path)
            AIRY_FREE(g_embedder->model_path);
        g_embedder->model_path = AIRY_STRDUP(config->model_path);
    }

    airy_mr_mutex_unlock(g_embedder->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_embedder_set_type(airy_mr_embedder_type_t type)
{
    l2e_boot();
    if (!g_embedder)
        return AIRY_ENOMEM;

    airy_mr_mutex_lock(g_embedder->lock);
    g_embedder->type = (embedder_type_t) type;

    /* P3.13: 切换到 BM25 时确保语料统计已分配 */
    if (g_embedder->type == EMBEDDER_BM25_TFIDF && !g_embedder->bm25_doc_freq)
    {
        g_embedder->bm25_doc_freq = (uint32_t *) AIRY_CALLOC((size_t) g_embedder->dimension, sizeof(uint32_t));
        if (!g_embedder->bm25_doc_freq)
            AIRY_LOG_ERROR("airy_mr_embedder_set_type: bm25_doc_freq allocation failed (dim=%d)", g_embedder->dimension);
        g_embedder->bm25_total_docs   = 0;
        g_embedder->bm25_total_tokens = 0;
    }

    airy_mr_mutex_unlock(g_embedder->lock);

    return AIRY_SUCCESS;
}

airy_mr_embedder_type_t airy_mr_embedder_get_type(void)
{
    if (!g_embedder)
        return AIRY_EMBEDDER_LOCAL;
    return (airy_mr_embedder_type_t) g_embedder->type;
}
