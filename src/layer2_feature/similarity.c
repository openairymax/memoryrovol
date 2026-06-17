/**
 * @file similarity.c
 * @brief 相似度计算函�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer2_feature.h"

#include <math.h>

float agentos_similarity_cosine(const float *a, const float *b, size_t dim)
{
    /* 使用 double 累加器避免 384 维 float 累加的精度损失 */
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < dim; i++)
    {
        dot += (double)a[i] * (double)b[i];
        na  += (double)a[i] * (double)a[i];
        nb  += (double)b[i] * (double)b[i];
    }
    if (na == 0.0 || nb == 0.0)
        return 0.0f;
    return (float)(dot / (sqrt(na) * sqrt(nb)));
}

float agentos_similarity_l2_squared(const float *a, const float *b, size_t dim)
{
    float dist = 0.0f;
    for (size_t i = 0; i < dim; i++)
    {
        float d = a[i] - b[i];
        dist += d * d;
    }
    return dist;
}

float agentos_distance_to_score(float distance, const char *metric)
{
    if (strcmp(metric, "cosine") == 0)
    {
        return 1.0f - distance;
    }
    else if (strcmp(metric, "l2") == 0)
    {
        return expf(-distance);
    }
    else if (strcmp(metric, "ip") == 0)
    {
        return distance;
    }
    return 0.0f;
}

void agentos_similarity_normalize(float *vec, size_t dim)
{
    /* 使用 double 累加器避免大量浮点累加的精度损失 */
    double norm = 0.0;
    for (size_t i = 0; i < dim; i++)
    {
        norm += (double)vec[i] * (double)vec[i];
    }
    if (norm > 0.0)
    {
        double inv = 1.0 / sqrt(norm);
        for (size_t i = 0; i < dim; i++)
        {
            vec[i] = (float)((double)vec[i] * inv);
        }
    }
}