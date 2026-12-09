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

airy_mr_unbinder_t *airy_mr_unbinder_create(airy_mr_binder_t *binder)
{
    if (!binder)
    {
        AIRY_LOG_ERROR("airy_mr_unbinder_create: NULL binder parameter");
        return NULL;
    }
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return NULL;
    airy_mr_unbinder_t *unb = (airy_mr_unbinder_t *) AIRY_CALLOC(1, sizeof(airy_mr_unbinder_t));
    if (!unb)
    {
        AIRY_LOG_ERROR("airy_mr_unbinder_create: failed to allocate unbinder");
        return NULL;
    }
    unb->binder = binder;
    unb->lock   = airy_mr_mutex_create();
    if (!unb->lock)
    {
        AIRY_LOG_ERROR("airy_mr_unbinder_create: failed to create mutex");
        AIRY_FREE(unb);
        return NULL;
    }
    return unb;
}

void airy_mr_unbinder_destroy(airy_mr_unbinder_t *unbinder)
{
    if (!unbinder)
        return;
    if (unbinder->lock)
        airy_mr_mutex_free(unbinder->lock);
    AIRY_FREE(unbinder);
}

/**
 * 实数域解绑（当前仅支持Q=1且使用伪逆）
 */
static void unbind_real_q1(const float *bound, const float *known, float *out, size_t dim, float *mat)
{
    if (mat)
    {
        float *gk = (float *) airy_mr_malloc_array(dim, sizeof(float));
        float *gu = (float *) airy_mr_malloc_array(dim, sizeof(float));
        if (!gk || !gu)
        {
            AIRY_FREE(gk);
            AIRY_FREE(gu);
            AIRY_MEMSET(out, 0, dim * sizeof(float));
            return;
        }
        AIRY_MEMSET(gk, 0, dim * sizeof(float));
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
        AIRY_FREE(gk);
        AIRY_FREE(gu);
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

airy_err_t airy_mr_unbinder_unbind(airy_mr_unbinder_t *unbinder,
                                        const float        *bound_vector,
                                        const float        *known_vectors[],
                                        size_t              known_count,
                                        float            ***out_vectors,
                                        size_t             *out_count)
{

    if (!unbinder || !bound_vector || !known_vectors || known_count == 0 || !out_vectors || !out_count)
    {
        AIRY_LOG_ERROR("airy_mr_unbinder_unbind: NULL/empty parameter (unbinder=%p, bound_vector=%p, known_vectors=%p, known_count=%zu, out_vectors=%p, out_count=%p)",
                          (void*)unbinder, (void*)bound_vector, (void*)known_vectors, known_count, (void*)out_vectors, (void*)out_count);
        return AIRY_EINVAL;
    }

    airy_mr_binder_t *binder      = unbinder->binder;
    size_t            dim         = binder->dimension;
    int               use_complex = binder->use_complex;
    int               Q           = binder->q_repetitions > 0 ? binder->q_repetitions : 1;

    float **results = NULL;
    float *unknown  = NULL;
    float *scratch  = NULL;

    SAFE_MALLOC_ARRAY(results, 1, sizeof(float *));
    if (!results)
    {
        AIRY_LOG_ERROR("airy_mr_unbinder_unbind: failed to allocate results array");
        return AIRY_ENOMEM;
    }

    SAFE_MALLOC_ARRAY(unknown, dim, sizeof(float));
    if (!unknown) {
        AIRY_LOG_ERROR("airy_mr_unbinder_unbind: failed to allocate unknown vector (dim=%zu)", dim);
        AIRY_FREE(results);
        return AIRY_ENOMEM;
    }
    /* 多已知向量：依次从上一个结果中消去，双缓冲交替承接。 */
    if (known_count > 1) {
        SAFE_MALLOC_ARRAY(scratch, dim, sizeof(float));
        if (!scratch) {
            AIRY_FREE(unknown);
            AIRY_FREE(results);
            return AIRY_ENOMEM;
        }
    }

    airy_err_t rc = AIRY_SUCCESS;
    const float *cur = bound_vector;
    float *bufs[2] = { unknown, scratch };

    airy_mr_mutex_lock(unbinder->lock);
    for (size_t k = 0; k < known_count; k++)
    {
        float *next = bufs[k % 2];
        if (use_complex)
        {
            unbind_complex_op(cur, known_vectors[k], next, dim);
        }
        else if (Q == 1 && binder->bind_matrices)
        {
            float *g_output = (float *) airy_mr_malloc_array(dim, sizeof(float));
            if (!g_output)
            {
                rc = AIRY_ENOMEM;
                break;
            }
            AIRY_MEMSET(g_output, 0, dim * sizeof(float));
            binder->bind_matrices(binder, known_vectors[k], g_output);
            unbind_real_q1(cur, g_output, next, dim, NULL);
            AIRY_FREE(g_output);
        }
        else if (Q == 1)
        {
            /* 默认绑定路径：逐元素除法，不再以零向量冒充结果。 */
            unbind_real_q1(cur, known_vectors[k], next, dim, NULL);
        }
        else
        {
            /* Q>1 且无矩阵钩子：无对应的解绑算子，显式不支持。 */
            rc = AIRY_ENOTSUP;
            break;
        }
        cur = next;
    }
    airy_mr_mutex_unlock(unbinder->lock);

    if (rc != AIRY_SUCCESS)
    {
        AIRY_FREE(scratch);
        AIRY_FREE(unknown);
        AIRY_FREE(results);
        return rc;
    }

    results[0]   = (float *) cur;
    *out_vectors = results;
    *out_count   = 1;
    /* 释放结果未占用的另一个缓冲（known_count 为偶数时结果在 scratch）。 */
    AIRY_FREE(cur == unknown ? scratch : unknown);
    return AIRY_SUCCESS;
}
