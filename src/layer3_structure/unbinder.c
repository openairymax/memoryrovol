/**
 * @file unbinder.c
 * @brief L3 结构层解绑算子实�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer3_internal.h"
#include "license.h"
#include "logger.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

agentos_unbinder_t *agentos_unbinder_create(agentos_binder_t *binder)
{
    if (!binder)
    {
        AGENTOS_LOG_ERROR("agentos_unbinder_create: NULL binder parameter");
        return NULL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return NULL;
    agentos_unbinder_t *unb = (agentos_unbinder_t *) AGENTOS_CALLOC(1, sizeof(agentos_unbinder_t));
    if (!unb)
    {
        AGENTOS_LOG_ERROR("agentos_unbinder_create: failed to allocate unbinder");
        return NULL;
    }
    unb->binder = binder;
    unb->lock   = agentos_mutex_create();
    if (!unb->lock)
    {
        AGENTOS_LOG_ERROR("agentos_unbinder_create: failed to create mutex");
        AGENTOS_FREE(unb);
        return NULL;
    }
    return unb;
}

void agentos_unbinder_destroy(agentos_unbinder_t *unbinder)
{
    if (!unbinder)
        return;
    if (unbinder->lock)
        agentos_mutex_destroy(unbinder->lock);
    AGENTOS_FREE(unbinder);
}

/**
 * 实数域解绑（当前仅支持Q=1且使用伪逆）
 */
static void unbind_real_q1(const float *bound, const float *known, float *out, size_t dim, float *mat)
{
    if (mat)
    {
        float *gk = (float *) agentos_malloc_array(dim, sizeof(float));
        float *gu = (float *) agentos_malloc_array(dim, sizeof(float));
        if (!gk || !gu)
        {
            AGENTOS_FREE(gk);
            AGENTOS_FREE(gu);
            AGENTOS_MEMSET(out, 0, dim * sizeof(float));
            return;
        }
        AGENTOS_MEMSET(gk, 0, dim * sizeof(float));
        for (size_t i = 0; i < dim; i++)
        {
            for (size_t j = 0; j < dim; j++)
            {
                gk[i] += mat[i * dim + j] * known[j];
            }
        }
        for (size_t i = 0; i < dim; i++)
        {
            if (fabsf(gk[i]) > 1e-6f)
                gu[i] = bound[i] / gk[i];
            else
                gu[i] = 0;
        }
        for (size_t i = 0; i < dim; i++)
        {
            out[i] = 0;
            for (size_t j = 0; j < dim; j++)
            {
                out[i] += mat[j * dim + i] * gu[j];
            }
        }
        AGENTOS_FREE(gk);
        AGENTOS_FREE(gu);
    }
    else
    {
        for (size_t i = 0; i < dim; i++)
        {
            if (fabsf(known[i]) > 1e-6f)
                out[i] = bound[i] / known[i];
            else
                out[i] = 0;
        }
    }
}

/**
 * 复数域解?
 *
 * FIX F3: 复数除法 (a+bi)/(c+di) = (ac+bd)/(c²+d²) + (bc-ad)/(c²+d²)i
 * 向量按 (re, im, re, im, ...) 交织存储
 */
static void unbind_complex_op(const float *bound, const float *known, float *out, size_t dim)
{
    for (size_t k = 0; k + 1 < dim; k += 2)
    {
        float a = bound[k];      /* bound 实部 */
        float b = bound[k + 1];  /* bound 虚部 */
        float c = known[k];      /* known 实部 */
        float d = known[k + 1];  /* known 虚部 */

        float denom = c * c + d * d;
        if (denom > 1e-12f)
        {
            out[k]     = (a * c + b * d) / denom;
            out[k + 1] = (b * c - a * d) / denom;
        }
        else
        {
            out[k]     = 0.0f;
            out[k + 1] = 0.0f;
        }
    }
    /* 奇数维度尾部填充零 */
    if (dim % 2 != 0)
    {
        out[dim - 1] = 0.0f;
    }
}

agentos_error_t agentos_unbinder_unbind(agentos_unbinder_t *unbinder,
                                        const float        *bound_vector,
                                        const float        *known_vectors[],
                                        size_t              known_count,
                                        float            ***out_vectors,
                                        size_t             *out_count)
{

    if (!unbinder || !bound_vector || !known_vectors || known_count == 0 || !out_vectors || !out_count)
    {
        AGENTOS_LOG_ERROR("agentos_unbinder_unbind: NULL/empty parameter (unbinder=%p, bound_vector=%p, known_vectors=%p, known_count=%zu, out_vectors=%p, out_count=%p)",
                          (void*)unbinder, (void*)bound_vector, (void*)known_vectors, known_count, (void*)out_vectors, (void*)out_count);
        return AGENTOS_EINVAL;
    }

    agentos_binder_t *binder      = unbinder->binder;
    size_t            dim         = binder->dimension;
    int               use_complex = binder->use_complex;
    int               Q           = binder->q_repetitions > 0 ? binder->q_repetitions : 1;

    // 目前只支持已知一个向量的情况
    if (known_count != 1)
        return AGENTOS_ENOTSUP;

    float **results = NULL;
    SAFE_MALLOC_ARRAY(results, 1, sizeof(float *));
    if (!results)
    {
        AGENTOS_LOG_ERROR("agentos_unbinder_unbind: failed to allocate results array");
        return AGENTOS_ENOMEM;
    }

    float *unknown = NULL;
    SAFE_MALLOC_ARRAY(unknown, dim, sizeof(float));
    if (!unknown) {
        AGENTOS_LOG_ERROR("agentos_unbinder_unbind: failed to allocate unknown vector (dim=%zu)", dim);
        AGENTOS_FREE(results);
        return AGENTOS_ENOMEM;
    }

    agentos_mutex_lock(unbinder->lock);

    if (use_complex)
    {
        unbind_complex_op(bound_vector, known_vectors[0], unknown, dim);
    }
    else
    {
        if (Q == 1 && binder->bind_matrices)
        {
            float *g_output = (float *) agentos_malloc_array(dim, sizeof(float));
            if (!g_output)
            {
                AGENTOS_MEMSET(unknown, 0, dim * sizeof(float));
            }
            else
            {
                AGENTOS_MEMSET(g_output, 0, dim * sizeof(float));
                binder->bind_matrices(binder, known_vectors[0], g_output);
                unbind_real_q1(bound_vector, g_output, unknown, dim, NULL);
                AGENTOS_FREE(g_output);
            }
        }
        else
        {
            AGENTOS_MEMSET(unknown, 0, dim * sizeof(float));
        }
    }

    agentos_mutex_unlock(unbinder->lock);

    results[0]   = unknown;
    *out_vectors = results;
    *out_count   = 1;
    return AGENTOS_SUCCESS;
}
