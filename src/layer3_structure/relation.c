/**
 * @file relation.c
 * @brief L3 结构层关系编码器（支持持久化）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/license.h"
#include "agentos.h"
#include "layer3_internal.h"

extern float *deterministic_basis_vector(size_t dim, uint32_t seed);
#include "logger.h"
#include "platform.h"

#include <sqlite3.h>
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

static const char *create_relations_table_sql = "CREATE TABLE IF NOT EXISTS relations ("
                                                "from_id TEXT,"
                                                "to_id TEXT,"
                                                "type INTEGER,"
                                                "weight REAL,"
                                                "metadata TEXT,"
                                                "PRIMARY KEY (from_id, to_id, type)"
                                                ");";

agentos_relation_encoder_t *agentos_relation_encoder_create(agentos_binder_t                        *binder,
                                                            const agentos_layer3_structure_config_t *manager)
{

    if (!binder)
        return NULL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return NULL;

    agentos_relation_encoder_t *enc =
        (agentos_relation_encoder_t *) AGENTOS_CALLOC(1, sizeof(agentos_relation_encoder_t));
    if (!enc)
    {
        AGENTOS_LOG_ERROR("Failed to allocate relation encoder");
        return NULL;
    }

    enc->binder = binder;
    enc->lock   = agentos_mutex_create();
    if (!enc->lock)
    {
        AGENTOS_FREE(enc);
        return NULL;
    }

    size_t dim          = binder->dimension;
    enc->role_subject   = deterministic_basis_vector(dim, 0);
    enc->role_predicate = deterministic_basis_vector(dim, 1);
    enc->role_object    = deterministic_basis_vector(dim, 2);

    if (!enc->role_subject || !enc->role_predicate || !enc->role_object)
    {
        if (enc->role_subject)
            AGENTOS_FREE(enc->role_subject);
        if (enc->role_predicate)
            AGENTOS_FREE(enc->role_predicate);
        if (enc->role_object)
            AGENTOS_FREE(enc->role_object);
        agentos_mutex_destroy(enc->lock);
        AGENTOS_FREE(enc);
        return NULL;
    }

    // 打开数据�?
    if (manager && manager->db_path)
    {
        enc->db_path = AGENTOS_STRDUP(manager->db_path);
        int rc       = sqlite3_open(manager->db_path, &enc->db);
        if (rc != SQLITE_OK)
        {
            AGENTOS_LOG_ERROR("Failed to open relation database: %s", sqlite3_errmsg(enc->db));
            AGENTOS_FREE(enc->role_subject);
            AGENTOS_FREE(enc->role_predicate);
            AGENTOS_FREE(enc->role_object);
            agentos_mutex_destroy(enc->lock);
            AGENTOS_FREE(enc);
            return NULL;
        }
        char *errmsg = NULL;
        rc           = sqlite3_exec(enc->db, create_relations_table_sql, NULL, NULL, &errmsg);
        if (rc != SQLITE_OK)
        {
            AGENTOS_LOG_ERROR("Failed to create relations table: %s", errmsg);
            sqlite3_free(errmsg);
            sqlite3_close(enc->db);
            AGENTOS_FREE(enc->db_path);
            AGENTOS_FREE(enc->role_subject);
            AGENTOS_FREE(enc->role_predicate);
            AGENTOS_FREE(enc->role_object);
            agentos_mutex_destroy(enc->lock);
            AGENTOS_FREE(enc);
            return NULL;
        }
    }

    return enc;
}

void agentos_relation_encoder_destroy(agentos_relation_encoder_t *enc)
{
    if (!enc)
        return;
    AGENTOS_FREE(enc->role_subject);
    AGENTOS_FREE(enc->role_predicate);
    AGENTOS_FREE(enc->role_object);
    if (enc->db)
        sqlite3_close(enc->db);
    if (enc->db_path)
        AGENTOS_FREE(enc->db_path);
    if (enc->lock)
        agentos_mutex_destroy(enc->lock);
    AGENTOS_FREE(enc);
}

agentos_error_t agentos_relation_encode_triple(agentos_relation_encoder_t *enc,
                                               const float                *subject,
                                               const float                *predicate,
                                               const float                *object,
                                               float                     **out_relation)
{

    if (!enc || !subject || !predicate || !object || !out_relation)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_triple: NULL parameter (enc=%p, subject=%p, predicate=%p, object=%p, out_relation=%p)",
                          (void*)enc, (void*)subject, (void*)predicate, (void*)object, (void*)out_relation);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    size_t          dim        = enc->binder->dimension;
    float          *bound_subj = NULL;
    float          *bound_pred = NULL;
    float          *bound_obj  = NULL;
    agentos_error_t err;

    const float *subj_pair[2] = {enc->role_subject, subject};
    err                       = agentos_binder_bind(enc->binder, subj_pair, 2, &bound_subj);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_triple: failed to bind subject (error=%d)", err);
        return err;
    }

    const float *pred_pair[2] = {enc->role_predicate, predicate};
    err                       = agentos_binder_bind(enc->binder, pred_pair, 2, &bound_pred);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_triple: failed to bind predicate (error=%d)", err);
        AGENTOS_FREE(bound_subj);
        return err;
    }

    const float *obj_pair[2] = {enc->role_object, object};
    err                      = agentos_binder_bind(enc->binder, obj_pair, 2, &bound_obj);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_triple: failed to bind object (error=%d)", err);
        AGENTOS_FREE(bound_subj);
        AGENTOS_FREE(bound_pred);
        return err;
    }

    /* SEC-03: overflow check for dim * sizeof(float) */
    float *result = NULL;
    SAFE_MALLOC_ARRAY(result, dim, sizeof(float));

    /* === FIX S32: 合并角色向量和实体向量 ===
     * binder_bind 绑定 (role, entity) 产生 2*dim 个元素:
     *   前半 dim: Q·role 的角色编码
     *   后半 dim: Q·entity 的实体编码
     * 原代码仅使用前半 (角色编码)，丢弃了实体编码，
     * 导致不同实体的相同关系产生相同编码。
     *
     * 修复: 将角色编码与实体编码按元素相加，
     * 使关系编码包含实体信息，区分不同实体的相同关系。 */
    for (size_t i = 0; i < dim; i++)
    {
        /* 角色编码 + 实体编码: 使关系编码双射于 (角色, 实体) 对 */
        result[i] = (bound_subj[i] + bound_subj[i + dim]) +
                    (bound_pred[i] + bound_pred[i + dim]) +
                    (bound_obj[i]  + bound_obj[i + dim]);
    }

    AGENTOS_FREE(bound_subj);
    AGENTOS_FREE(bound_pred);
    AGENTOS_FREE(bound_obj);

    *out_relation = result;
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_relation_encode_event(agentos_relation_encoder_t *enc,
                                              const agentos_relation_t  **relations,
                                              size_t                      count,
                                              float                     **out_event)
{
    if (!enc || !relations || count == 0 || !out_event)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_event: NULL/empty parameter (enc=%p, relations=%p, count=%zu, out_event=%p)",
                          (void*)enc, (void*)relations, count, (void*)out_event);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;
    if (!enc->binder || enc->binder->dimension == 0)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_event: binder not initialized or dimension is 0");
        return AGENTOS_EINVAL;
    }

    size_t dim       = enc->binder->dimension;
    float *event_vec = (float *) AGENTOS_CALLOC(dim, sizeof(float));
    if (!event_vec)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_event: failed to allocate event vector (dim=%zu)", dim);
        return AGENTOS_ENOMEM;
    }

    /* === FIX S31: 动态分配而非固定栈数组 ===
     * 原代码使用 from_vec_buf[768] / to_vec_buf[768] 固定栈数组，
     * 当 binder->dimension > 768 时会读越界。
     * 改为动态分配，与 binder 维度一致。
     */
    float *from_vec_buf = (float *) AGENTOS_CALLOC(dim, sizeof(float));
    float *to_vec_buf   = (float *) AGENTOS_CALLOC(dim, sizeof(float));
    if (!from_vec_buf || !to_vec_buf)
    {
        AGENTOS_LOG_ERROR("agentos_relation_encode_event: failed to allocate hash vector buffers (dim=%zu)", dim);
        AGENTOS_FREE(from_vec_buf);
        AGENTOS_FREE(to_vec_buf);
        AGENTOS_FREE(event_vec);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < count; i++)
    {
        const agentos_relation_t *rel = relations[i];
        if (!rel)
            continue;

        /* === A11 FIX: 基于哈希的确定性向量嵌入 ===
         * 使用 djb2 哈希将ID字符串映射为维度向量，然后归一化。
         * 替代原先的字符码/255.0失真的非语义编码。
         */
        {
            /* 生成from_id的确定性向量 */
            size_t id_hash = 5381;
            if (rel->from_id)
            {
                for (const char *p = rel->from_id; *p; p++)
                    id_hash = ((id_hash << 5) + id_hash) + (unsigned char)*p;
            }
            /* 使用哈希值作为伪随机种子生成确定性向量 */
            unsigned int seed = (unsigned int)(id_hash & 0xFFFFFFFFu);
            for (size_t j = 0; j < dim; j++)
            {
                seed = seed * 1664525u + 1013904223u;
                from_vec_buf[j] = ((float)(seed & 0x7FFFFFFFu) / (float)0x80000000u) * 2.0f - 1.0f;
            }
        }
        {
            /* 生成to_id的确定性向量 */
            size_t id_hash = 5381;
            if (rel->to_id)
            {
                for (const char *p = rel->to_id; *p; p++)
                    id_hash = ((id_hash << 5) + id_hash) + (unsigned char)*p;
            }
            unsigned int seed = (unsigned int)(id_hash & 0xFFFFFFFFu);
            for (size_t j = 0; j < dim; j++)
            {
                seed = seed * 1664525u + 1013904223u;
                to_vec_buf[j] = ((float)(seed & 0x7FFFFFFFu) / (float)0x80000000u) * 2.0f - 1.0f;
            }
        }

        float norm_from = 0, norm_to = 0;
        for (size_t j = 0; j < dim; j++)
        {
            norm_from += from_vec_buf[j] * from_vec_buf[j];
            norm_to += to_vec_buf[j] * to_vec_buf[j];
        }
        if (norm_from > 0)
        {
            float inv = 1.0f / sqrtf(norm_from);
            for (size_t j = 0; j < dim; j++)
                from_vec_buf[j] *= inv;
        }
        if (norm_to > 0)
        {
            float inv = 1.0f / sqrtf(norm_to);
            for (size_t j = 0; j < dim; j++)
                to_vec_buf[j] *= inv;
        }

        float          *bound_from   = NULL;
        const float    *from_pair[2] = {enc->role_subject, from_vec_buf};
        agentos_error_t err          = agentos_binder_bind(enc->binder, from_pair, 2, &bound_from);
        if (err != AGENTOS_SUCCESS || !bound_from)
        {
            AGENTOS_FREE(event_vec);
            return err != AGENTOS_SUCCESS ? err : AGENTOS_ENOMEM;
        }

        float       *bound_to   = NULL;
        const float *to_pair[2] = {enc->role_object, to_vec_buf};
        err                     = agentos_binder_bind(enc->binder, to_pair, 2, &bound_to);
        if (err != AGENTOS_SUCCESS || !bound_to)
        {
            AGENTOS_FREE(bound_from);
            AGENTOS_FREE(event_vec);
            return err != AGENTOS_SUCCESS ? err : AGENTOS_ENOMEM;
        }

        float weight = rel->weight > 0 ? rel->weight : 1.0f;
        for (size_t j = 0; j < dim; j++)
        {
            event_vec[j] += weight * (bound_from[j] + bound_to[j]);
        }

        AGENTOS_FREE(bound_from);
        AGENTOS_FREE(bound_to);
    }

    /* FIX S31: 释放动态分配的哈希向量缓冲区 */
    AGENTOS_FREE(from_vec_buf);
    from_vec_buf = NULL;
    AGENTOS_FREE(to_vec_buf);
    to_vec_buf = NULL;

    float norm = 0;
    for (size_t j = 0; j < dim; j++)
    {
        norm += event_vec[j] * event_vec[j];
    }
    if (norm > 0)
    {
        float inv = 1.0f / sqrtf(norm);
        for (size_t j = 0; j < dim; j++)
            event_vec[j] *= inv;
    }

    *out_event = event_vec;
    return AGENTOS_SUCCESS;
}

agentos_relation_t *agentos_relation_copy(const agentos_relation_t *src)
{
    if (!src)
        return NULL;
    agentos_relation_t *dst = (agentos_relation_t *) AGENTOS_MALLOC(sizeof(agentos_relation_t));
    if (!dst)
        return NULL;
    dst->from_id       = src->from_id ? AGENTOS_STRDUP(src->from_id) : NULL;
    dst->to_id         = src->to_id ? AGENTOS_STRDUP(src->to_id) : NULL;
    dst->type          = src->type;
    dst->weight        = src->weight;
    dst->metadata_json = src->metadata_json ? AGENTOS_STRDUP(src->metadata_json) : NULL;
    if ((src->from_id && !dst->from_id) || (src->to_id && !dst->to_id) || (src->metadata_json && !dst->metadata_json))
    {
        if (dst->from_id)
            AGENTOS_FREE(dst->from_id);
        if (dst->to_id)
            AGENTOS_FREE(dst->to_id);
        if (dst->metadata_json)
            AGENTOS_FREE(dst->metadata_json);
        AGENTOS_FREE(dst);
        return NULL;
    }
    return dst;
}

void agentos_relations_free(agentos_relation_t **relations, size_t count)
{
    if (!relations)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (relations[i])
        {
            if (relations[i]->from_id)
                AGENTOS_FREE(relations[i]->from_id);
            if (relations[i]->to_id)
                AGENTOS_FREE(relations[i]->to_id);
            if (relations[i]->metadata_json)
                AGENTOS_FREE(relations[i]->metadata_json);
            AGENTOS_FREE(relations[i]);
        }
    }
    AGENTOS_FREE(relations);
}
