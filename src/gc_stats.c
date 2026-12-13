/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file gc_stats.c
 * @brief 分代垃圾回收器：统计读取、压力计算与内存池登记
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.69：自 garbage_collector.c 拆出。承载 gc_get_stats/reset_stats、
 * 存活与累计字节查询、压力系数计算，以及外部内存池的登记/注销
 * （池用量回调并入统计）。实例结构由 gc_internal.h 提供。
 */

#include "gc_internal.h"

const gc_stats_t *gc_get_stats(garbage_collector_t *gc)
{
    if (!gc)
        return NULL;
    return &gc->stats;
}

int gc_reset_stats(garbage_collector_t *gc)
{
    if (!gc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);
    AIRY_MEMSET(&gc->stats, 0, sizeof(gc_stats_t));
    gc->last_time_gc_ns = gc_time_ns();
    airy_mr_mutex_unlock(gc->lock);
    return 0;
}

uint64_t gc_get_live_bytes(garbage_collector_t *gc)
{
    if (!gc)
        return 0;
    uint64_t total = 0;
    airy_mr_mutex_lock(gc->lock);
    for (int i = 0; i < GC_GEN_COUNT; i++)
        total += gc->live_bytes[i];
    airy_mr_mutex_unlock(gc->lock);
    return total;
}

uint64_t gc_get_total_bytes(garbage_collector_t *gc)
{
    if (!gc)
        return 0;
    uint64_t total = 0;
    airy_mr_mutex_lock(gc->lock);

    gc_pool_tracker_t *pt = gc->pools;
    while (pt)
    {
        if (pt->total_fn)
            total += pt->total_fn(pt->pool);
        pt = pt->next;
    }
    for (int i = 0; i < GC_GEN_COUNT; i++)
        total += gc->live_bytes[i];

    airy_mr_mutex_unlock(gc->lock);
    return total;
}

double gc_get_pressure(garbage_collector_t *gc)
{
    if (!gc)
        return 0.0;
    uint64_t total = gc_get_total_bytes(gc);
    if (total == 0)
        return 0.0;
    uint64_t used = 0;

    gc_pool_tracker_t *pt = gc->pools;
    while (pt)
    {
        if (pt->used_fn)
            used += pt->used_fn(pt->pool);
        pt = pt->next;
    }
    for (int i = 0; i < GC_GEN_COUNT; i++)
        used += gc->live_bytes[i];

    return (double) used / (double) total;
}

int gc_register_pool(garbage_collector_t *gc,
                     void                *pool,
                     uint64_t (*pool_used_fn)(void *),
                     uint64_t (*pool_total_fn)(void *))
{
    if (!gc || !pool)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    gc_pool_tracker_t *pt = (gc_pool_tracker_t *) AIRY_CALLOC(1, sizeof(gc_pool_tracker_t));
    if (!pt)
    {
        airy_mr_mutex_unlock(gc->lock);
        return AIRY_EINVAL;
    }

    pt->pool     = pool;
    pt->used_fn  = pool_used_fn;
    pt->total_fn = pool_total_fn;
    pt->next     = gc->pools;
    gc->pools    = pt;

    airy_mr_mutex_unlock(gc->lock);
    return 0;
}

int gc_unregister_pool(garbage_collector_t *gc, void *pool)
{
    if (!gc || !pool)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    gc_pool_tracker_t **pp = &gc->pools;
    while (*pp)
    {
        if ((*pp)->pool == pool)
        {
            gc_pool_tracker_t *doomed = *pp;
            *pp                       = doomed->next;
            AIRY_FREE(doomed);
            airy_mr_mutex_unlock(gc->lock);
            return 0;
        }
        pp = &(*pp)->next;
    }

    airy_mr_mutex_unlock(gc->lock);
    return AIRY_EINVAL;
}
