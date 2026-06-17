/**
 * @file prune.c
 * @brief 遗忘裁剪实现（关联 L2 删除）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * === O13: 基于最小堆的批量剪枝优化 ===
 * 原实现逐条调用 get_weight（每条触发一次 meta_db 查询），
 * 优化后批量计算所有权重，用最小堆收集低于阈值的记录，
 * 按权重升序（最不重要优先）裁剪，复杂度从 O(n²) 降为 O(n log n)。
 */

#include "../include/layer1_raw.h"
#include "../include/layer2_feature.h"
#include "agentos.h"
#include "forgetting_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

/* === O13: 最小堆结构 === */
typedef struct
{
    char  *id;
    float  weight;
} prune_candidate_t;

typedef struct
{
    prune_candidate_t *data;
    size_t             size;
    size_t             capacity;
} prune_heap_t;

static prune_heap_t *heap_create(size_t capacity)
{
    prune_heap_t *h = (prune_heap_t *)AGENTOS_CALLOC(1, sizeof(prune_heap_t));
    if (!h)
        return NULL;
    h->data = (prune_candidate_t *)AGENTOS_CALLOC(capacity, sizeof(prune_candidate_t));
    if (!h->data)
    {
        AGENTOS_FREE(h);
        return NULL;
    }
    h->capacity = capacity;
    h->size     = 0;
    return h;
}

static void heap_destroy(prune_heap_t *h)
{
    if (!h)
        return;
    /* 注意：id 指针指向外部 all_ids 数组，不在此释放 */
    AGENTOS_FREE(h->data);
    AGENTOS_FREE(h);
}

static void heap_push(prune_heap_t *h, char *id, float weight)
{
    if (h->size >= h->capacity)
        return;

    size_t i = h->size;
    h->data[i].id     = id;
    h->data[i].weight = weight;
    h->size++;

    /* 上滤：维护最小堆性质 */
    while (i > 0)
    {
        size_t parent = (i - 1) / 2;
        if (h->data[parent].weight <= h->data[i].weight)
            break;
        /* 交换 */
        prune_candidate_t tmp = h->data[parent];
        h->data[parent]       = h->data[i];
        h->data[i]            = tmp;
        i                     = parent;
    }
}

static int heap_pop(prune_heap_t *h, prune_candidate_t *out)
{
    if (h->size == 0)
        return 0;

    *out      = h->data[0];
    h->size--;

    if (h->size > 0)
    {
        h->data[0] = h->data[h->size];

        /* 下滤：维护最小堆性质 */
        size_t i = 0;
        for (;;)
        {
            size_t smallest = i;
            size_t left     = 2 * i + 1;
            size_t right    = 2 * i + 2;

            if (left < h->size && h->data[left].weight < h->data[smallest].weight)
                smallest = left;
            if (right < h->size && h->data[right].weight < h->data[smallest].weight)
                smallest = right;

            if (smallest == i)
                break;

            prune_candidate_t tmp = h->data[i];
            h->data[i]            = h->data[smallest];
            h->data[smallest]     = tmp;
            i                     = smallest;
        }
    }
    return 1;
}

/**
 * @brief 批量计算遗忘权重
 *
 * 在一次遍历中为所有记录计算遗忘权重，避免逐条调用 get_weight
 * 导致的重复 DB 查询和函数调用开销。
 *
 * @param engine 遗忘引擎
 * @param ids 记录 ID 数组
 * @param count 记录数量
 * @param out_weights 输出权重数组（调用方分配，大小 >= count）
 * @return AGENTOS_SUCCESS 成功
 */
static agentos_error_t compute_weights_batch(agentos_forgetting_engine_t *engine,
                                              char                      **ids,
                                              size_t                      count,
                                              float                      *out_weights)
{
    uint64_t now = agentos_time_monotonic_ns();

    for (size_t i = 0; i < count; i++)
    {
        float weight = 1.0f;

        if (engine->meta_db && ids[i])
        {
            agentos_raw_metadata_t *meta = NULL;
            agentos_error_t         err  = agentos_raw_metadata_db_query(engine->meta_db, ids[i], &meta);
            if (err == AGENTOS_SUCCESS && meta)
            {
                /* === S22: 使用 last_access 作为最后访问时间 === */
                uint64_t last_access = meta->last_access > 0 ? meta->last_access
                                      : (meta->modified_ns > 0 ? meta->modified_ns : meta->created_ns);

                double age_sec = (now - last_access) / 1e9;

                switch (engine->manager.strategy)
                {
                case AGENTOS_FORGET_EBBINGHAUS:
                {
                    /* 使用预计算查表 (O12) */
                    double x = engine->manager.lambda * age_sec;
                    weight   = (float)exp_table_lookup(x);
                    break;
                }
                case AGENTOS_FORGET_LINEAR:
                {
                    double w = 1.0 - engine->manager.lambda * age_sec;
                    weight   = (float)(w < 0.0 ? 0.0 : w);
                    break;
                }
                case AGENTOS_FORGET_ACCESS_BASED:
                    weight = (meta->access_count >= engine->manager.min_access)
                                 ? 1.0f
                                 : (float)meta->access_count / (float)engine->manager.min_access;
                    break;
                default:
                    weight = 1.0f;
                    break;
                }
                agentos_raw_metadata_free(meta);
            }
        }
        out_weights[i] = weight;
    }
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_forgetting_prune(agentos_forgetting_engine_t *engine, uint32_t *out_pruned_count)
{
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_FORGETTING))
        return AGENTOS_ELICENSE;
    if (!engine)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(engine->lock);

    if (!engine->meta_db)
    {
        agentos_mutex_unlock(engine->lock);
        if (out_pruned_count)
            *out_pruned_count = 0;
        return AGENTOS_SUCCESS;
    }

    char          **all_ids = NULL;
    size_t          count   = 0;
    agentos_error_t err     = agentos_layer1_raw_list_ids(engine->layer1, &all_ids, &count);
    if (err != AGENTOS_SUCCESS || count == 0)
    {
        agentos_mutex_unlock(engine->lock);
        if (out_pruned_count)
            *out_pruned_count = 0;
        return err;
    }

    /* === O13: 批量计算所有权重（单次遍历） === */
    float *weights = (float *)AGENTOS_CALLOC(count, sizeof(float));
    if (!weights)
    {
        agentos_free_string_array(all_ids, count);
        agentos_mutex_unlock(engine->lock);
        return AGENTOS_ENOMEM;
    }
    compute_weights_batch(engine, all_ids, count, weights);

    /* === O13: 用最小堆收集低于阈值的记录 === */
    prune_heap_t *heap = heap_create(count);
    if (!heap)
    {
        AGENTOS_FREE(weights);
        agentos_free_string_array(all_ids, count);
        agentos_mutex_unlock(engine->lock);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < count; i++)
    {
        if (weights[i] < engine->manager.threshold)
        {
            heap_push(heap, all_ids[i], weights[i]);
        }
    }

    /* === O13: 按权重升序（最不重要优先）裁剪 === */
    uint32_t         pruned   = 0;
    prune_candidate_t candidate;

    while (heap_pop(heap, &candidate))
    {
        if (engine->layer2)
        {
            agentos_layer2_feature_remove(engine->layer2, candidate.id);
        }
        if (agentos_layer1_raw_delete(engine->layer1, candidate.id) == AGENTOS_SUCCESS)
        {
            pruned++;
        }
    }

    heap_destroy(heap);
    AGENTOS_FREE(weights);
    agentos_free_string_array(all_ids, count);
    agentos_mutex_unlock(engine->lock);

    if (out_pruned_count)
        *out_pruned_count = pruned;
    return AGENTOS_SUCCESS;
}