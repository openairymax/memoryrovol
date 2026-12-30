/**
 * @file retrieve.c
 * @brief 检索入口：L2 相似度召回、L3 图谱扩展、吸引子精排
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 返回结果按 id 回读 L1 正文；图谱扩展分数按 0.7 衰减，并截断到调用方上限。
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

airy_err_t airy_mr_retrieve(airy_mr_handle_t *handle,
                                           const char                 *query,
                                           size_t                      max_results,
                                           airy_mr_memory_t          **out_results,
                                           size_t                     *out_count)
{
    if (!handle || !query || !out_results || !out_count || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    if (max_results == 0)
    {
        *out_results = NULL;
        *out_count   = 0;
        return AIRY_EINVAL;
    }

    /* 使用 L2 特征层进行相似度检索 */
    uint64_t    t_query      = airy_time_monotonic_ns();
    char          **result_ids   = NULL;
    float          *scores       = NULL;
    size_t          result_count = 0;
    airy_err_t err          = AIRY_SUCCESS;

    err = airy_mr_l2_search(
        handle->l2_feature, query, (uint32_t) max_results, &result_ids, &scores, &result_count);

    if (err != AIRY_SUCCESS || result_count == 0)
    {
        *out_results = NULL;
        *out_count   = 0;
        if (result_ids)
        {
            for (size_t i = 0; i < result_count; i++)
            {
                if (result_ids[i])
                    AIRY_FREE(result_ids[i]);
            }
            AIRY_FREE(result_ids);
        }
        if (scores)
            AIRY_FREE(scores);
        if (err != AIRY_SUCCESS)
            airy_mr_monitoring_record_error(handle->monitoring, 1, "l2_search");
        else
            airy_mr_monitoring_record_query(
                handle->monitoring, airy_time_monotonic_ns() - t_query, 0, 0);
        return err;
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX S4: L3 知识图谱扩展 ===
     * 对每个 L2 候选，查询 L3 图谱中相关实体，扩展检索广度
     */
    if (handle->l3_struct && result_count < max_results)
    {
        /* 收集扩展 ID，使用固定上限避免膨胀 */
        size_t  expand_limit = max_results * 2;
        char  **expanded_ids = (char **) AIRY_CALLOC(expand_limit, sizeof(char *));
        float  *expanded_scores =
            (float *) AIRY_CALLOC(expand_limit, sizeof(float));
        size_t expanded_count = 0;

        if (expanded_ids && expanded_scores)
        {
            /* 先复制原始结果 */
            for (size_t i = 0; i < result_count && expanded_count < expand_limit; i++)
            {
                expanded_ids[expanded_count]    = AIRY_STRDUP(result_ids[i]);
                expanded_scores[expanded_count] = scores[i];
                expanded_count++;
            }

            /* 对每个候选查询 L3 图谱 */
            for (size_t i = 0; i < result_count && expanded_count < expand_limit; i++)
            {
                char  **related_ids = NULL;
                size_t  related_count = 0;
                airy_err_t kg_err =
                    airy_mr_kg_query(handle->l3_struct, result_ids[i],
                                                   AIRY_RELATION_SIMILAR_TO,
                                                   &related_ids, &related_count);
                if (kg_err == AIRY_SUCCESS && related_ids && related_count > 0)
                {
                    for (size_t j = 0; j < related_count && expanded_count < expand_limit; j++)
                    {
                        if (!related_ids[j])
                            continue;
                        /* 去重检查 */
                        int dup = 0;
                        for (size_t k = 0; k < expanded_count; k++)
                        {
                            if (expanded_ids[k] && strcmp(expanded_ids[k], related_ids[j]) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                        {
                            expanded_ids[expanded_count]    = AIRY_STRDUP(related_ids[j]);
                            expanded_scores[expanded_count] = scores[i] * 0.7f; /* 图谱关系得分衰减 */
                            expanded_count++;
                        }
                    }
                    for (size_t j = 0; j < related_count; j++)
                        AIRY_FREE(related_ids[j]);
                    AIRY_FREE(related_ids);
                }
            }

            /* === FIX S4: 吸引子网络精排 === */
            if (handle->attractor && expanded_count > 1)
            {
                airy_mr_feature_t *qvec = NULL;
                err = airy_mr_l2_get_vector(handle->l2_feature, query, &qvec);
                if (err == AIRY_SUCCESS && qvec && qvec->dim > 0)
                {
                    char   *best_id       = NULL;
                    float   best_conf     = 0.0f;
                    airy_err_t attr_err = airy_mr_attractor_retrieve(
                        handle->attractor, qvec->data,
                        (const char **) expanded_ids, expanded_count,
                        &best_id, &best_conf);
                    if (attr_err == AIRY_SUCCESS && best_id)
                    {
                        /* 将吸引子最高分候选置顶 */
                        for (size_t i = 0; i < expanded_count; i++)
                        {
                            if (expanded_ids[i] && strcmp(expanded_ids[i], best_id) == 0)
                            {
                                expanded_scores[i] = best_conf > expanded_scores[i] ? best_conf : expanded_scores[i];
                                /* 冒泡到第一位 */
                                if (i > 0)
                                {
                                    char  *tmp_id  = expanded_ids[0];
                                    float  tmp_sc  = expanded_scores[0];
                                    expanded_ids[0]    = expanded_ids[i];
                                    expanded_scores[0] = expanded_scores[i];
                                    expanded_ids[i]    = tmp_id;
                                    expanded_scores[i] = tmp_sc;
                                }
                                break;
                            }
                        }
                        AIRY_FREE(best_id);
                    }
                    airy_mr_feature_free(qvec);
                }
            }

            /* 用扩展结果替换原始结果 */
            for (size_t i = 0; i < result_count; i++)
                AIRY_FREE(result_ids[i]);
            AIRY_FREE(result_ids);
            AIRY_FREE(scores);
            result_ids   = expanded_ids;
            scores       = expanded_scores;
            result_count = expanded_count;
            /* 截断到 max_results */
            if (result_count > max_results)
            {
                for (size_t i = max_results; i < result_count; i++)
                {
                    AIRY_FREE(expanded_ids[i]);
                }
                result_count = max_results;
            }
        }
        else
        {
            /* 分配失败，释放并保持原结果 */
            if (expanded_ids)
                AIRY_FREE(expanded_ids);
            if (expanded_scores)
                AIRY_FREE(expanded_scores);
        }
    }

    /* L4 规则参与检索：查询命中规则关键字时按 action 调整候选得分并重排 */
    if (handle->l4_rule_count > 0 && result_count > 0)
        (void) mr_l4_rank(handle, query, result_ids, scores, result_count);
#endif  /* MEMORYROVOL_OSS */

    *out_results = (airy_mr_memory_t *) AIRY_CALLOC(result_count, sizeof(airy_mr_memory_t));
    if (!*out_results)
    {
        if (result_ids)
        {
            for (size_t i = 0; i < result_count; i++)
            {
                if (result_ids[i])
                    AIRY_FREE(result_ids[i]);
            }
            AIRY_FREE(result_ids);
        }
        if (scores)
            AIRY_FREE(scores);
        return AIRY_ENOMEM;
    }

    /* 填充结果 */
    for (size_t i = 0; i < result_count; i++)
    {
        (*out_results)[i].record_id = result_ids[i] ? AIRY_STRDUP(result_ids[i]) : NULL;
        if (!(*out_results)[i].record_id)
        {
            for (size_t j = 0; j < i; j++)
            {
                AIRY_FREE((*out_results)[j].record_id);
                AIRY_FREE((*out_results)[j].data);
            }
            AIRY_FREE(*out_results);
            *out_results = NULL;
            for (size_t k = 0; k < result_count; k++)
            {
                if (result_ids[k])
                    AIRY_FREE(result_ids[k]);
            }
            AIRY_FREE(result_ids);
            AIRY_FREE(scores);
            return AIRY_ENOMEM;
        }
        (*out_results)[i].score      = scores[i];
        (*out_results)[i].created_at = time(NULL);
        (*out_results)[i].updated_at = time(NULL);

        /* 从 L1 读取内容 */
        void           *data     = NULL;
        size_t          len      = 0;
        airy_err_t read_err = airy_mr_l1_read(handle->l1_raw, result_ids[i], &data, &len);
        if (read_err == AIRY_SUCCESS && data)
        {
            (*out_results)[i].data     = data;
            (*out_results)[i].data_len = len;
            (*out_results)[i].metadata = NULL;
        }
        else
        {
            (*out_results)[i].data     = NULL;
            (*out_results)[i].data_len = 0;
            (*out_results)[i].metadata = NULL;
        }
    }

    *out_count = result_count;

    airy_mr_monitoring_record_query(
        handle->monitoring, airy_time_monotonic_ns() - t_query, (uint64_t) result_count, 0);

    for (size_t i = 0; i < result_count; i++)
    {
        if (result_ids[i])
            AIRY_FREE(result_ids[i]);
    }
    AIRY_FREE(result_ids);
    AIRY_FREE(scores);

    return AIRY_SUCCESS;
}

