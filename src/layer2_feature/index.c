/**
 * @file index.c
 * @brief L2 特征层 HNSW 索引的对外 API
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.65：原 996 行本文件拆为三单元——单层导航原语在 index_hnsw.c，
 * 图构建与检索在 index_build.c，本文件保留 airy_mr_l2_* 公共 API、
 * 文本嵌入生成与按 id 取向量。对外契约仍是 include/layer2_feature.h。
 */

#include "../include/layer2_feature.h"
#include "embedder.h"
#include "index_internal.h"

/**
 * @brief 生成文本嵌入向量（委托给embedder模块）
 */
static float *generate_text_embedding(const char *text, uint32_t dim)
{
    if (!text)
        return NULL;

    float          *embedding = NULL;
    size_t          embed_dim = 0;
    airy_err_t err       = airy_mr_embedder_embed(text, &embedding, &embed_dim);

    if (err == AIRY_SUCCESS && embedding && embed_dim > 0)
    {
        if (embed_dim == dim)
        {
            return embedding;
        }
        float *vector = (float *) AIRY_CALLOC(dim, sizeof(float));
        if (!vector)
        {
            AIRY_FREE(embedding);
            return NULL;
        }
        uint32_t copy_dim = embed_dim < dim ? (uint32_t) embed_dim : dim;
        AIRY_MEMCPY_SAFE(vector, embedding, copy_dim * sizeof(float), copy_dim * sizeof(float));
        AIRY_FREE(embedding);
        return vector;
    }

    float *vector = (float *) AIRY_CALLOC(dim, sizeof(float));
    if (!vector)
        return NULL;
    size_t len = strlen(text);
    if (len == 0)
        return vector;
    for (uint32_t i = 0; i < dim; i++)
    {
        vector[i] = (float) ((unsigned char) text[i % len]) / 255.0f;
    }
    return vector;
}

airy_err_t airy_mr_l2_create(const airy_mr_l2_config_t *manager,
                                              airy_mr_l2_t             **out)
{
    if (!out)
    {
        AIRY_LOG_ERROR("airy_mr_l2_create: NULL output parameter");
        return AIRY_EINVAL;
    }

    airy_mr_l2_t *l2 = (airy_mr_l2_t *) AIRY_CALLOC(1, sizeof(airy_mr_l2_t));
    if (!l2)
    {
        AIRY_LOG_ERROR("airy_mr_l2_create: failed to allocate layer2 feature structure");
        return AIRY_ENOMEM;
    }

    l2->index_type = manager && manager->index_type ? manager->index_type : AIRY_INDEX_HNSW;
    l2->dimension  = manager && manager->dimension ? manager->dimension : 128;
    l2->m          = manager && manager->hnsw_m ? manager->hnsw_m : DEFAULT_HNSW_M;

    if (manager && manager->index_path)
    {
        snprintf(l2->index_path, sizeof(l2->index_path), "%s", manager->index_path);
    }
    if (manager && manager->embedding_model)
    {
        snprintf(l2->embedding_model, sizeof(l2->embedding_model), "%s", manager->embedding_model);
    }

    l2->hnsw = l2h_new(l2->dimension, l2->m);
    if (!l2->hnsw)
    {
        AIRY_LOG_ERROR("airy_mr_l2_create: failed to create HNSW index (dimension=%u, m=%u)", l2->dimension, l2->m);
        AIRY_FREE(l2);
        return AIRY_ENOMEM;
    }
    if (l2->index_path[0] != '\0')
    {
        airy_err_t load_rc = l2h_load(l2->hnsw, l2->index_path);
        if (load_rc != AIRY_SUCCESS && load_rc != AIRY_ENOENT)
        {
            AIRY_LOG_WARN("airy_mr_l2_create: index reload failed (rc=%d), starting empty", (int)load_rc);
            l2h_free(l2->hnsw);
            l2->hnsw = l2h_new(l2->dimension, l2->m);
            if (!l2->hnsw)
            {
                AIRY_FREE(l2);
                return AIRY_ENOMEM;
            }
        }
    }

    *out = l2;
    return AIRY_SUCCESS;
}

void airy_mr_l2_destroy(airy_mr_l2_t *l2)
{
    if (!l2)
        return;
    if (l2->hnsw)
    {
        if (l2->index_path[0] != '\0' && l2h_save(l2->hnsw, l2->index_path) != AIRY_SUCCESS)
            AIRY_LOG_WARN("airy_mr_l2_destroy: index snapshot save failed for '%s'", l2->index_path);
        l2h_free(l2->hnsw);
    }
    AIRY_FREE(l2);
}

airy_err_t airy_mr_l2_add(airy_mr_l2_t *l2, const char *id, const char *text)
{
    if (!l2 || !id || !text)
    {
        AIRY_LOG_ERROR("airy_mr_l2_add: NULL parameter (l2=%p, id=%p, text=%p)",
                  (void*)l2, (void*)id, (void*)text);
        return AIRY_EINVAL;
    }

    float *vector = generate_text_embedding(text, l2->dimension);
    if (!vector)
    {
        AIRY_LOG_ERROR("airy_mr_l2_add: failed to generate embedding (id=%s, dimension=%u)", id, l2->dimension);
        return AIRY_ENOMEM;
    }

    airy_err_t err = l2h_add(l2->hnsw, id, vector);
    AIRY_FREE(vector);

    return err;
}

airy_err_t airy_mr_l2_remove(airy_mr_l2_t *l2, const char *id)
{
    if (!l2 || !id)
        return AIRY_EINVAL;

    hnsw_index_t *index = l2->hnsw;
    if (!index)
        return AIRY_ENOENT;

    airy_mr_mutex_lock(&index->mutex);

    for (size_t i = 0; i < index->node_count; i++)
    {
        if (!index->nodes[i]->deleted && strcmp(index->nodes[i]->id, id) == 0)
        {
            index->nodes[i]->deleted = 1;
            airy_mr_mutex_unlock(&index->mutex);
            return AIRY_SUCCESS;
        }
    }

    airy_mr_mutex_unlock(&index->mutex);
    return AIRY_ENOENT;
}

airy_err_t airy_mr_l2_search(
    airy_mr_l2_t *l2, const char *query, uint32_t k, char ***out_ids, float **out_scores, size_t *out_count)
{
    if (!l2 || !query || !out_ids || !out_scores || !out_count)
    {
        AIRY_LOG_ERROR("airy_mr_l2_search: NULL parameter (l2=%p, query=%p, out_ids=%p, out_scores=%p, out_count=%p)",
                  (void*)l2, (void*)query, (void*)out_ids, (void*)out_scores, (void*)out_count);
        return AIRY_EINVAL;
    }

    float *vector = generate_text_embedding(query, l2->dimension);
    if (!vector)
    {
        AIRY_LOG_ERROR("airy_mr_l2_search: failed to generate query embedding (dimension=%u)", l2->dimension);
        return AIRY_ENOMEM;
    }

    airy_err_t err = l2h_knn(l2->hnsw, vector, k, out_ids, out_scores, out_count);
    AIRY_FREE(vector);

    return err;
}

airy_err_t airy_mr_l2_stats(airy_mr_l2_t *l2, size_t *out_count)
{
    if (!l2 || !out_count)
        return AIRY_EINVAL;
    if (!l2->hnsw)
    {
        *out_count = 0;
        return AIRY_SUCCESS;
    }
    airy_mr_mutex_lock(&l2->hnsw->mutex);
    size_t active = 0;
    for (size_t i = 0; i < l2->hnsw->node_count; i++)
    {
        if (!l2->hnsw->nodes[i]->deleted)
            active++;
    }
    airy_mr_mutex_unlock(&l2->hnsw->mutex);
    *out_count = active;
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_l2_get_vector_by_id(airy_mr_l2_t *l2,
                                                        const char               *id,
                                                        float                   **out_vector,
                                                        size_t                   *out_dim)
{

    if (!l2 || !id || !out_vector || !out_dim)
        return AIRY_EINVAL;
    if (!l2->hnsw)
        return AIRY_ENOENT;

    airy_mr_mutex_lock(&l2->hnsw->mutex);

    for (size_t i = 0; i < l2->hnsw->node_count; i++)
    {
        if (!l2->hnsw->nodes[i]->deleted && strcmp(l2->hnsw->nodes[i]->id, id) == 0)
        {
            size_t dim = l2->hnsw->dimension;
            float *vec = NULL;
            SAFE_MALLOC_ARRAY(vec, dim, sizeof(float));
            AIRY_MEMCPY_SAFE(vec, l2->hnsw->nodes[i]->vector, dim * sizeof(float), dim * sizeof(float));
            *out_vector = vec;
            *out_dim    = dim;
            airy_mr_mutex_unlock(&l2->hnsw->mutex);
            return AIRY_SUCCESS;
        }
    }

    airy_mr_mutex_unlock(&l2->hnsw->mutex);
    return AIRY_ENOENT;
}
