/**
 * @file query.c
 * @brief 查询入口：L2 召回、L3 扩展、低分噪声剔除
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 低于 MR_QUERY_MIN_SCORE 的命中原地压缩剔除，不把无关记忆注入上下文。
 *
 * §45.59：memoryrovol.c 按职责拆分（单文件 SLOC < 500）。公共契约仍由
 * memoryrovol.h 单一持有；跨单元的内部约定集中在 memoryrovol_internal.h。
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include "layer1_raw.h"
#include "layer2_feature.h"
#ifndef MEMORYROVOL_OSS
    #include "forgetting/forgetting_internal.h"
    #include "layer3_structure/layer3_internal.h"
    #include "layer4_pattern/layer4_internal.h"
#endif
#include "airy_rt.h"
#include "license.h"
#include "platform.h"

extern void airy_sleep_ms(unsigned int ms);
#include "retrieval.h"

#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

airy_err_t airy_mr_query(airy_mr_handle_t *handle,
                                        const char                 *query,
                                        uint32_t                    limit,
                                        char                     ***out_record_ids,
                                        float                     **out_scores,
                                        size_t                     *out_count)
{
    if (!handle || !query || !out_record_ids || !out_scores || !out_count || !handle->initialized)
    {
        return AIRY_EINVAL;
    }
    if (limit == 0)
    {
        *out_record_ids = NULL;
        *out_scores     = NULL;
        *out_count      = 0;
        return AIRY_EINVAL;
    }

    uint64_t   t_query = airy_time_monotonic_ns();
    airy_err_t err     = airy_mr_l2_search(
        handle->l2_feature, query, limit, out_record_ids, out_scores, out_count);
    if (err != AIRY_SUCCESS)
    {
        airy_mr_monitoring_record_error(handle->monitoring, 1, "l2_search");
        return err;
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX S27: L3 知识图谱扩展 ===
     * 与 airy_mr_retrieve 保持一致，通过 L3 图谱
     * 扩展 L2 初步检索结果，提升召回广度。
     */
    if (handle->l3_struct && *out_count > 0 && *out_count < limit)
    {
        char  **expanded_ids    = (char **) AIRY_CALLOC(limit * 2, sizeof(char *));
        float  *expanded_scores = (float *) AIRY_CALLOC(limit * 2, sizeof(float));
        size_t  expanded_count  = 0;

        if (expanded_ids && expanded_scores)
        {
            /* 先复制原始结果 */
            for (size_t i = 0; i < *out_count && expanded_count < limit * 2; i++)
            {
                expanded_ids[expanded_count]    = AIRY_STRDUP((*out_record_ids)[i]);
                expanded_scores[expanded_count] = (*out_scores)[i];
                expanded_count++;
            }

            /* 对每个候选查询 L3 图谱 */
            for (size_t i = 0; i < *out_count && expanded_count < limit * 2; i++)
            {
                char  **related_ids   = NULL;
                size_t  related_count = 0;
                airy_err_t kg_err =
                    airy_mr_kg_query(handle->l3_struct,
                                                   (*out_record_ids)[i],
                                                   AIRY_RELATION_SIMILAR_TO,
                                                   &related_ids, &related_count);
                if (kg_err == AIRY_SUCCESS && related_ids && related_count > 0)
                {
                    for (size_t j = 0; j < related_count && expanded_count < limit * 2; j++)
                    {
                        if (!related_ids[j])
                            continue;
                        /* 去重 */
                        int dup = 0;
                        for (size_t k = 0; k < expanded_count; k++)
                        {
                            if (expanded_ids[k] &&
                                strcmp(expanded_ids[k], related_ids[j]) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                        {
                            expanded_ids[expanded_count]    = AIRY_STRDUP(related_ids[j]);
                            expanded_scores[expanded_count] = (*out_scores)[i] * 0.7f;
                            expanded_count++;
                        }
                    }
                    for (size_t j = 0; j < related_count; j++)
                        AIRY_FREE(related_ids[j]);
                    AIRY_FREE(related_ids);
                }
            }

            /* 用扩展结果替换原始结果 */
            for (size_t i = 0; i < *out_count; i++)
                AIRY_FREE((*out_record_ids)[i]);
            AIRY_FREE(*out_record_ids);
            AIRY_FREE(*out_scores);
            *out_record_ids = expanded_ids;
            *out_scores     = expanded_scores;
            *out_count      = expanded_count;

            /* 截断到 limit */
            if (*out_count > limit)
            {
                for (size_t i = limit; i < *out_count; i++)
                    AIRY_FREE(expanded_ids[i]);
                *out_count = limit;
            }
        }
        else
        {
            if (expanded_ids)
                AIRY_FREE(expanded_ids);
            if (expanded_scores)
                AIRY_FREE(expanded_scores);
        }
    }
#endif  /* MEMORYROVOL_OSS */

    /* 2.4.2.2：检索质量——过滤低分噪声。L2 余弦相似度低于阈值的命中
     * 视为无关记忆，原地压缩剔除（释放被滤掉的 id 字符串），避免把
     * 不相关记忆注入上下文误导模型。 */
    {
        size_t w = 0;
        for (size_t i = 0; i < *out_count; i++)
        {
            if ((*out_scores)[i] >= MR_QUERY_MIN_SCORE)
            {
                if (w != i)
                {
                    (*out_record_ids)[w] = (*out_record_ids)[i];
                    (*out_scores)[w]     = (*out_scores)[i];
                }
                w++;
            }
            else
            {
                AIRY_FREE((*out_record_ids)[i]);
            }
        }
        for (size_t i = w; i < *out_count; i++)
            (*out_record_ids)[i] = NULL;
        *out_count = w;
    }

    airy_mr_monitoring_record_query(
        handle->monitoring, airy_time_monotonic_ns() - t_query, (uint64_t) *out_count, 0);
    return AIRY_SUCCESS;
}

