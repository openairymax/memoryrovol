/**
 * @file relation.c
 * @brief L3 结构层关系编码器（支持持久化）
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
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
        return AGENTOS_EINVAL;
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
        return err;

    const float *pred_pair[2] = {enc->role_predicate, predicate};
    err                       = agentos_binder_bind(enc->binder, pred_pair, 2, &bound_pred);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_FREE(bound_subj);
        return err;
    }

    const float *obj_pair[2] = {enc->role_object, object};
    err                      = agentos_binder_bind(enc->binder, obj_pair, 2, &bound_obj);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_FREE(bound_subj);
        AGENTOS_FREE(bound_pred);
        return err;
    }

    float *result = (float *) AGENTOS_MALLOC(dim * sizeof(float));
    if (!result)
    {
        AGENTOS_FREE(bound_subj);
        AGENTOS_FREE(bound_pred);
        AGENTOS_FREE(bound_obj);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < dim; i++)
    {
        result[i] = bound_subj[i] + bound_pred[i] + bound_obj[i];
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
        return AGENTOS_EINVAL;
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;
    if (!enc->binder || enc->binder->dimension == 0)
        return AGENTOS_EINVAL;

    size_t dim       = enc->binder->dimension;
    float *event_vec = (float *) AGENTOS_CALLOC(dim, sizeof(float));
    if (!event_vec)
        return AGENTOS_ENOMEM;

    for (size_t i = 0; i < count; i++)
    {
        const agentos_relation_t *rel = relations[i];
        if (!rel)
            continue;

        float  from_vec_buf[768];
        float  to_vec_buf[768];
        size_t vec_dim = dim > 768 ? 768 : dim;
        memset(from_vec_buf, 0, sizeof(float) * vec_dim);
        memset(to_vec_buf, 0, sizeof(float) * vec_dim);

        if (rel->from_id)
        {
            const char *id_str = rel->from_id;
            size_t      id_len = strlen(id_str);
            for (size_t j = 0; j < vec_dim; j++)
            {
                from_vec_buf[j] = (float) (id_str[j % id_len]) / 255.0f;
            }
        }
        else
        {
            for (size_t j = 0; j < vec_dim; j++)
            {
                from_vec_buf[j] = (float) (j + 1) / (float) vec_dim * 0.1f;
            }
        }
        if (rel->to_id)
        {
            const char *id_str = rel->to_id;
            size_t      id_len = strlen(id_str);
            for (size_t j = 0; j < vec_dim; j++)
            {
                to_vec_buf[j] = (float) (id_str[j % id_len]) / 255.0f;
            }
        }
        else
        {
            for (size_t j = 0; j < vec_dim; j++)
            {
                to_vec_buf[j] = (float) (j + 1) / (float) vec_dim * 0.1f;
            }
        }

        float norm_from = 0, norm_to = 0;
        for (size_t j = 0; j < vec_dim; j++)
        {
            norm_from += from_vec_buf[j] * from_vec_buf[j];
            norm_to += to_vec_buf[j] * to_vec_buf[j];
        }
        if (norm_from > 0)
        {
            float inv = 1.0f / sqrtf(norm_from);
            for (size_t j = 0; j < vec_dim; j++)
                from_vec_buf[j] *= inv;
        }
        if (norm_to > 0)
        {
            float inv = 1.0f / sqrtf(norm_to);
            for (size_t j = 0; j < vec_dim; j++)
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
