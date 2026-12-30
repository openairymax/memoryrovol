/**
 * @file evolve.c
 * @brief 四层演化：关系抽取、规则挖掘、遗忘裁剪
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 演化是一次批处理：先预加载 L1 内容与 L2 向量，再在内存中建边，避免 O(n²) 次独立检索。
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

airy_err_t airy_mr_evolve(airy_mr_handle_t *handle, int force)
{
#ifdef MEMORYROVOL_OSS
    (void)force;
#endif
    if (!handle || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    char          **ids   = NULL;
    size_t          count = 0;
    airy_err_t err   = airy_mr_l1_list_ids(handle->l1_raw, &ids, &count);
    if (err != AIRY_SUCCESS || count == 0)
    {
        if (ids)
            airy_mr_free_string_array(ids, count);
        return (err == AIRY_SUCCESS) ? AIRY_SUCCESS : err;
    }

    /* === S2 FIX: 预加载所有内容到内存，避免 O(n²) 文件I/O === */
#ifndef MEMORYROVOL_OSS
    char  **contents = NULL;
    size_t *lens     = NULL;
    float **cached_vecs = NULL;
    size_t *cached_dims = NULL;
    if (handle->l3_struct)
    {
        contents = (char **) AIRY_CALLOC(count, sizeof(char *));
        lens     = (size_t *) AIRY_CALLOC(count, sizeof(size_t));
        if (contents && lens)
        {
            for (size_t i = 0; i < count; i++)
            {
                void  *data = NULL;
                size_t len  = 0;
                err         = airy_mr_l1_read(handle->l1_raw, ids[i], &data, &len);
                if (err == AIRY_SUCCESS && data)
                {
                    contents[i] = (char *) data;
                    lens[i]     = len;
                }
            }
        }
    }

    /* ========== L3 语义关系抽取 ========== */
    if (handle->l3_struct)
    {
        /* === A13 FIX: 预取所有L2向量到缓存，避免O(n²)次独立HNSW检索 ===
         * 缓存句柄只有外层一对（上面声明）：本块内再声明会遮蔽外层，使
         * 块尾的释放读到的恒为 NULL，每次演化泄漏缓存数组与全部向量副本。 */
        if (handle->l2_feature)
        {
            cached_vecs = (float **) AIRY_CALLOC(count, sizeof(float *));
            cached_dims = (size_t *) AIRY_CALLOC(count, sizeof(size_t));
            if (cached_vecs && cached_dims)
            {
                for (size_t k = 0; k < count; k++)
                {
                    if (!contents[k])
                        continue;
                    airy_err_t verr =
                        airy_mr_l2_get_vector_by_id(handle->l2_feature, ids[k], &cached_vecs[k], &cached_dims[k]);
                    if (verr != AIRY_SUCCESS)
                    {
                        cached_vecs[k] = NULL;
                        cached_dims[k] = 0;
                    }
                }
            }
        }

        for (size_t i = 0; i < count; i++)
        {
            if (!contents[i])
                continue;

            /* 时序关系: 相邻记忆 */
            if (i > 0)
            {
                airy_mr_kg_add_relation(
                    handle->l3_struct, ids[i - 1], ids[i], AIRY_RELATION_BEFORE, 1.0f);
            }

            /* 语义关系: 基于L2特征向量的余弦相似度 */
            for (size_t j = 0; j < count && j < i; j++)
            {
                if (!contents[j])
                    continue;

                /* === S3 FIX: 使用L2特征向量语义相似度替换memcmp ===
                 * === A13 FIX: 从预取缓存获取向量，避免O(n²)独立检索 === */
                float  similarity = 0.0f;
                float *vec_i      = cached_vecs ? cached_vecs[i] : NULL;
                float *vec_j      = cached_vecs ? cached_vecs[j] : NULL;
                size_t dim_i      = cached_dims ? cached_dims[i] : 0;
                size_t dim_j      = cached_dims ? cached_dims[j] : 0;

                /* 缓存未命中时回退到独立检索 */
                if (!vec_i && handle->l2_feature)
                {
                    airy_mr_l2_get_vector_by_id(handle->l2_feature, ids[i], &vec_i, &dim_i);
                }
                if (!vec_j && handle->l2_feature)
                {
                    airy_mr_l2_get_vector_by_id(handle->l2_feature, ids[j], &vec_j, &dim_j);
                }

                if (vec_i && vec_j && dim_i > 0 && dim_i == dim_j)
                {
                    /* 余弦相似度 */
                    float dot = 0.0f, norm_i = 0.0f, norm_j = 0.0f;
                    for (size_t d = 0; d < dim_i; d++)
                    {
                        dot   += vec_i[d] * vec_j[d];
                        norm_i += vec_i[d] * vec_i[d];
                        norm_j += vec_j[d] * vec_j[d];
                    }
                    if (norm_i > 0.0f && norm_j > 0.0f)
                    {
                        similarity = dot / (sqrtf(norm_i) * sqrtf(norm_j));
                    }
                }
                else
                {
                    /* 回退到关键词重叠度（向量不可用时） */
                    size_t overlap = 0;
                    size_t min_len = lens[i] < lens[j] ? lens[i] : lens[j];
                    if (min_len > 10)
                    {
                        size_t window = (min_len > 64) ? 64 : min_len;
                        for (size_t w = 0; w + window <= lens[i]; w += window / 2)
                        {
                            for (size_t v = 0; v + window <= lens[j]; v += window / 2)
                            {
                                if (memcmp(contents[i] + w, contents[j] + v, window) == 0)
                                {
                                    overlap++;
                                    break;
                                }
                            }
                        }
                        size_t max_windows = (lens[i] / (window / 2 + 1)) + 1;
                        similarity = (max_windows > 0) ? (float) overlap / (float) max_windows : 0.0f;
                    }
                }

                /* === A13 FIX: 仅释放在缓存之外独立获取的向量 === */
                /* 如果vec_i是从缓存获取的，不要释放；如果是fallback分配的，需要释放 */
                int free_vec_i = (cached_vecs && cached_vecs[i] == vec_i) ? 0 : 1;
                int free_vec_j = (cached_vecs && cached_vecs[j] == vec_j) ? 0 : 1;
                if (free_vec_i && vec_i) AIRY_FREE(vec_i);
                if (free_vec_j && vec_j) AIRY_FREE(vec_j);

                if (similarity > 0.3f)
                {
                    airy_mr_kg_add_relation(
                        handle->l3_struct, ids[j], ids[i], AIRY_RELATION_SIMILAR_TO, similarity);
                }

                /* 包含关系: 长内容包含短内容 */
                if (lens[i] > lens[j] * 2 && lens[j] > 5)
                {
                    if (airy_mr_contains(contents[i], lens[i], contents[j], lens[j]))
                    {
                        airy_mr_kg_add_relation(
                            handle->l3_struct, ids[j], ids[i], AIRY_RELATION_MEMBERS_OF, 0.9f);
                    }
                }

                /* === A4 FIX: 双向因果检测，避免对所有j<i创建错误因果边 ===
                 * 要求：cause侧含效果指示词(therefore/thus...)，effect侧含原因指示词(because/due to...) */
                {
                    int cause_markers_found = 0;
                    static const char *cause_indicators[] = {
                        "therefore", "thus", "hence", "so that", "leads to", "caused", "result", "consequently"};
                    for (size_t m = 0; m < sizeof(cause_indicators) / sizeof(cause_indicators[0]); m++)
                    {
                        if (airy_mr_contains(contents[j], lens[j],
                                              cause_indicators[m], strlen(cause_indicators[m])))
                        {
                            cause_markers_found = 1;
                            break;
                        }
                    }

                    int effect_markers_found = 0;
                    static const char *effect_indicators[] = {
                        "because", "due to", "since", "as a result", "owing to", "on account of"};
                    for (size_t m = 0; m < sizeof(effect_indicators) / sizeof(effect_indicators[0]); m++)
                    {
                        if (airy_mr_contains(contents[i], lens[i],
                                              effect_indicators[m], strlen(effect_indicators[m])))
                        {
                            effect_markers_found = 1;
                            break;
                        }
                    }

                    /* 只有双向都含因果标记时才创建因果边 */
                    if (cause_markers_found && effect_markers_found)
                    {
                        airy_mr_kg_add_relation(
                            handle->l3_struct, ids[j], ids[i], AIRY_RELATION_CAUSES, 0.7f);
                    }
                    else if (cause_markers_found || effect_markers_found)
                    {
                        /* 单向标记仅以较低置信度创建 */
                        airy_mr_kg_add_relation(
                            handle->l3_struct, ids[j], ids[i], AIRY_RELATION_CAUSES, 0.35f);
                    }
                }
            }
        }
    } /* end if (handle->l3_struct) */

    /* === A13 FIX: 释放预取的向量缓存（L3完成后，L4前释放） === */
    if (cached_vecs)
    {
        for (size_t k = 0; k < count; k++)
        {
            if (cached_vecs[k])
                AIRY_FREE(cached_vecs[k]);
        }
        AIRY_FREE(cached_vecs);
    }
    if (cached_dims)
        AIRY_FREE(cached_dims);
#else
    char  **contents = NULL;
    size_t *lens     = NULL;
#endif

    /* ========== L4 规则挖掘 ========== */
#ifndef MEMORYROVOL_OSS
    if (handle->l4_pattern && count >= 3)
    {
        int rules_added = 0;
        /* === S26 FIX: 批次处理而非逐条O(n²)循环 ===
         * 从预加载的内容采样EVOLVE_BATCH_SIZE条进行规则挖掘 */
        size_t sample_count = (count < EVOLVE_BATCH_SIZE) ? count : EVOLVE_BATCH_SIZE;
        size_t step         = count / sample_count;
        if (step < 1) step = 1;

        for (size_t si = 0; si < sample_count; si++)
        {
            size_t i = si * step;
            if (i >= count) break;

            /* 优先使用已预加载的 contents，避免重复L1读取 */
            char  *item_data = NULL;
            if (contents && contents[i])
            {
                item_data = contents[i];
            }
            /* 回退到L1读取 */
            if (!item_data)
            {
                void  *raw_data = NULL;
                size_t raw_len  = 0;
                err = airy_mr_l1_read(handle->l1_raw, ids[i], &raw_data, &raw_len);
                if (err != AIRY_SUCCESS || !raw_data)
                    continue;
                item_data = (char *) raw_data;
            }

            /* 通过L2检索相似记忆 */
            char **sim_ids    = NULL;
            float *sim_scores = NULL;
            size_t sim_count  = 0;
            airy_mr_l2_search(
                handle->l2_feature, item_data, 5, &sim_ids, &sim_scores, &sim_count);

            if (sim_count >= 2)
            {
                const char **cluster_ids = (const char **) sim_ids;
                char        *rule_text   = NULL;
                airy_mr_rule_gen_seed(handle->l4_pattern, cluster_ids, sim_count,
                                      item_data, &rule_text);
                if (rule_text && handle->l4_rule_lock)
                {
                    airy_mr_mutex_lock(handle->l4_rule_lock);
                    if (handle->l4_rule_count < MAX_STORED_RULES)
                    {
                        handle->l4_rules[handle->l4_rule_count] = rule_text;
                        handle->l4_rule_count++;
                        rules_added = 1;
                        rule_text = NULL;
                    }
                    airy_mr_mutex_unlock(handle->l4_rule_lock);
                    if (rule_text)
                        AIRY_FREE(rule_text);
                }
                else if (rule_text)
                {
                    AIRY_FREE(rule_text);
                }
            }

            if (sim_ids)
            {
                for (size_t si2 = 0; si2 < sim_count; si2++)
                    AIRY_FREE(sim_ids[si2]);
                AIRY_FREE(sim_ids);
            }
            if (sim_scores)
                AIRY_FREE(sim_scores);

            /* 只释放非预加载的数据 */
            if (!contents || !contents[i])
                AIRY_FREE(item_data);
        }
        if (rules_added)
            (void) mr_l4_save(handle);
    }
#endif

    /* 释放预加载内容 */
    if (contents)
    {
        for (size_t i = 0; i < count; i++)
        {
            if (contents[i])
                AIRY_FREE(contents[i]);
        }
        AIRY_FREE(contents);
    }
    if (lens)
        AIRY_FREE(lens);

    /* ========== 遗忘裁剪 ========== */
#ifndef MEMORYROVOL_OSS
    if (handle->forgetting && !force)
    {
        uint32_t pruned = 0;
        airy_mr_forgetting_prune(handle->forgetting, &pruned);
    }
#endif

    if (ids)
    {
        airy_mr_free_string_array(ids, count);
    }

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_forget(airy_mr_handle_t *handle)
{
    if (!handle || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    if (!handle->forgetting)
        return AIRY_ENOTSUP;

#ifndef MEMORYROVOL_OSS
    uint32_t pruned_count = 0;
    return airy_mr_forgetting_prune(handle->forgetting, &pruned_count);
#else
    return AIRY_ENOTSUP;
#endif
}

