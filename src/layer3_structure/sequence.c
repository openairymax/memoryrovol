/**
 * @file sequence.c
 * @brief L3 结构层时序编码器
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer3_internal.h"
#include "license.h"
#include "platform.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <string.h>

static float *sinusoidal_position(size_t index, size_t dim)
{
    float *vec = (float *) agentrt_malloc_array(dim, sizeof(float));
    if (!vec)
        return NULL;
    for (size_t i = 0; i < dim; i++)
    {
        if (i % 2 == 0)
        {
            vec[i] = sinf(index / powf(10000.0f, (float) i / dim));
        }
        else
        {
            vec[i] = cosf(index / powf(10000.0f, (float) (i - 1) / dim));
        }
    }
    return vec;
}

/**
 * @brief 线性位置编码（基于 Fourier 特征展开）
 *
 * 原公式 vec[i] = base + sin(theta*PI) + cos(theta*e*index)
 * 混合了线性缩放、正弦和指数频率增长，缺乏数学依据。
 *
 * === S25 FIX: 替换为标准 Fourier 特征展开 ===
 *
 * 使用多频正弦编码，每个维度产生不同频率的信号:
 *   vec[i] = sin(2 * PI * freq_i * index)
 *
 * 频率从低到高均匀分布: freq_i = (i + 1) / dim
 * 这确保:
 *   - 每个位置有唯一编码（多频混合）
 *   - 相邻位置有相似编码（低频主导）
 *   - 频率范围在 (1/dim, 1] 之间，提供多层次信息
 */
static float *linear_position(size_t index, size_t dim)
{
    float *vec = (float *) agentrt_malloc_array(dim, sizeof(float));
    if (!vec)
        return NULL;

    const double TWO_PI = 6.283185307179586;
    for (size_t i = 0; i < dim; i++)
    {
        /* 频率: 从 1/dim 线性增长到 1.0 */
        double freq = (double)(i + 1) / (double)dim;
        /* Fourier 特征: sin(2*PI * freq * index) */
        vec[i] = (float)sin(TWO_PI * freq * (double)index);
    }
    return vec;
}

agentrt_sequence_encoder_t *agentrt_sequence_encoder_create(agentrt_binder_t *binder, int position_encoding)
{

    if (!binder)
        return NULL;
    if (!MR_LICENSE_CHECK(AGENTRT_FEATURE_L3_STRUCTURE))
        return NULL;
    agentrt_sequence_encoder_t *enc =
        (agentrt_sequence_encoder_t *) AGENTRT_CALLOC(1, sizeof(agentrt_sequence_encoder_t));
    if (!enc)
        return NULL;

    enc->binder            = binder;
    enc->position_encoding = position_encoding;
    enc->max_len           = 1024; // 预分配最�?024个位置向�?
    enc->position_vectors  = (float **) AGENTRT_CALLOC(enc->max_len, sizeof(float *));
    enc->lock              = agentrt_mutex_create();

    if (!enc->position_vectors || !enc->lock)
    {
        if (enc->position_vectors)
            AGENTRT_FREE(enc->position_vectors);
        if (enc->lock)
            agentrt_mutex_free(enc->lock);
        AGENTRT_FREE(enc);
        return NULL;
    }

    // 预生成位置向�?
    size_t dim = binder->dimension;
    for (size_t i = 0; i < enc->max_len; i++)
    {
        if (position_encoding == 1)
        {
            enc->position_vectors[i] = sinusoidal_position(i, dim);
        }
        else
        {
            enc->position_vectors[i] = linear_position(i, dim);
        }
        if (!enc->position_vectors[i])
        {
            for (size_t j = 0; j < i; j++)
                AGENTRT_FREE(enc->position_vectors[j]);
            AGENTRT_FREE(enc->position_vectors);
            agentrt_mutex_free(enc->lock);
            AGENTRT_FREE(enc);
            return NULL;
        }
    }

    return enc;
}

void agentrt_sequence_encoder_destroy(agentrt_sequence_encoder_t *enc)
{
    if (!enc)
        return;
    if (enc->position_vectors)
    {
        for (size_t i = 0; i < enc->max_len; i++)
        {
            AGENTRT_FREE(enc->position_vectors[i]);
        }
        AGENTRT_FREE(enc->position_vectors);
    }
    if (enc->lock)
        agentrt_mutex_free(enc->lock);
    AGENTRT_FREE(enc);
}

agentrt_error_t agentrt_sequence_encode(agentrt_sequence_encoder_t *enc,
                                        const float               **items,
                                        size_t                      count,
                                        float                     **out_sequence)
{

    if (!enc || !items || count == 0 || !out_sequence)
        return AGENTRT_EINVAL;
    if (count > enc->max_len)
        return AGENTRT_EOVERFLOW;

    size_t dim = enc->binder->dimension;
    float *sum = (float *) AGENTRT_CALLOC(dim, sizeof(float));
    if (!sum)
        return AGENTRT_ENOMEM;

    for (size_t i = 0; i < count; i++)
    {
        const float    *pos_vec    = enc->position_vectors[i];
        const float    *vectors[2] = {pos_vec, items[i]};
        float          *bound      = NULL;
        agentrt_error_t err        = agentrt_binder_bind(enc->binder, vectors, 2, &bound);
        if (err != AGENTRT_SUCCESS)
        {
            AGENTRT_FREE(sum);
            return err;
        }
        for (size_t j = 0; j < dim; j++)
            sum[j] += bound[j];
        AGENTRT_FREE(bound);
    }

    // 归一�?
    float norm = 0;
    for (size_t i = 0; i < dim; i++)
        norm += sum[i] * sum[i];
    if (norm > 0)
    {
        float inv = 1.0f / sqrtf(norm);
        for (size_t i = 0; i < dim; i++)
            sum[i] *= inv;
    }

    *out_sequence = sum;
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_sequence_get_position(agentrt_sequence_encoder_t *enc, size_t index, float **out_vec)
{

    if (!enc || !out_vec)
        return AGENTRT_EINVAL;
    if (index >= enc->max_len)
        return AGENTRT_EOVERFLOW;

    size_t dim = enc->binder->dimension;
    float *vec = NULL;
    SAFE_MALLOC_ARRAY(vec, dim, sizeof(float));
    AGENTRT_MEMCPY_SAFE(vec, enc->position_vectors[index], dim * sizeof(float), dim * sizeof(float));

    *out_vec = vec;
    return AGENTRT_SUCCESS;
}
