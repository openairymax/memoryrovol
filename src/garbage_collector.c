/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file garbage_collector.c
 * @brief 分代垃圾回收器：实例生命周期、对象登记与根集/弱引用维护
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.69：原 687 行单文件按职责拆为三单元。本单元保留默认配置、创建/销毁、
 * 引用计数（retain/release）、根集增删与计数、弱引用登记/注销/解析，以及
 * 三个跨单元辅助函数（gc_time_ns/gc_hash_ptr/gc_lookup，去 static）。
 * 标记-清扫引擎见 gc_engine.c，统计与池登记见 gc_stats.c。
 * 对外契约 include/garbage_collector.h 零改动。
 */

#include "gc_internal.h"

uint64_t gc_time_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

size_t gc_hash_ptr(void *ptr)
{
    uintptr_t val = (uintptr_t) ptr;
    val           = (val >> 4) ^ (val >> 16);
    return (size_t) (val % GC_HASH_BUCKETS);
}

static const gc_config_t gc_default_config = {.young_pressure_threshold = 0.75,
                                              .old_pressure_threshold   = 0.85,
                                              .young_promote_threshold  = GC_DEFAULT_PROMOTE_THRESHOLD,
                                              .time_interval_sec        = 30,
                                              .max_collect_time_ms      = 50,
                                              .enable_concurrent_mark   = false,
                                              .enable_generational      = true,
                                              .enable_cycle_detection   = true};

garbage_collector_t *gc_create(const gc_config_t *config)
{
    garbage_collector_t *gc = (garbage_collector_t *) AIRY_CALLOC(1, sizeof(garbage_collector_t));
    if (!gc)
        return NULL;

    gc->config = config ? *config : gc_default_config;
    AIRY_MEMSET(&gc->stats, 0, sizeof(gc_stats_t));
    gc->lock = airy_mr_mutex_create();
    if (!gc->lock)
    {
        AIRY_FREE(gc);
        return NULL;
    }

    for (int i = 0; i < GC_GEN_COUNT; i++)
    {
        gc->live_list[i]  = NULL;
        gc->live_count[i] = 0;
        gc->live_bytes[i] = 0;
    }
    for (int i = 0; i < GC_HASH_BUCKETS; i++)
    {
        gc->hash_table[i] = NULL;
    }
    gc->roots                = NULL;
    gc->root_count           = 0;
    gc->weak_refs            = NULL;
    gc->pools                = NULL;
    gc->alloc_count_since_gc = 0;
    gc->last_time_gc_ns      = gc_time_ns();
    gc->collecting           = 0;
    return gc;
}

void gc_destroy(garbage_collector_t *gc)
{
    if (!gc)
        return;

    airy_mr_mutex_lock(gc->lock);

    for (int gen = 0; gen < GC_GEN_COUNT; gen++)
    {
        gc_object_header_t *obj = gc->live_list[gen];
        while (obj)
        {
            gc_object_header_t *next = obj->next;
            if (obj->finalizer && obj->user_data)
            {
                obj->finalizer(obj->user_data);
            }
            AIRY_FREE(obj);
            obj = next;
        }
    }

    gc_root_t *root = gc->roots;
    while (root)
    {
        gc_root_t *next = root->next;
        AIRY_FREE(root);
        root = next;
    }

    gc_weak_ref_t *wr = gc->weak_refs;
    while (wr)
    {
        gc_weak_ref_t *next = wr->next;
        AIRY_FREE(wr);
        wr = next;
    }

    gc_pool_tracker_t *pt = gc->pools;
    while (pt)
    {
        gc_pool_tracker_t *next = pt->next;
        AIRY_FREE(pt);
        pt = next;
    }

    airy_mr_mutex_unlock(gc->lock);
    airy_mr_mutex_free(gc->lock);
    AIRY_FREE(gc);
}

gc_object_header_t *gc_lookup(garbage_collector_t *gc, void *ptr)
{
    if (!ptr)
        return NULL;
    size_t              bucket = gc_hash_ptr(ptr);
    gc_object_header_t *hdr    = gc->hash_table[bucket];
    while (hdr)
    {
        if ((void *) ((uint8_t *) hdr + sizeof(gc_object_header_t)) == ptr)
        {
            return hdr;
        }
        hdr = hdr->hash_next;
    }
    return NULL;
}

int gc_retain(garbage_collector_t *gc, void *ptr)
{
    if (!gc || !ptr)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    gc_object_header_t *hdr = gc_lookup(gc, ptr);
    if (!hdr || hdr->magic != GC_MAGIC_ALIVE)
    {
        airy_mr_mutex_unlock(gc->lock);
        return AIRY_EINVAL;
    }
    hdr->ref_count++;
    hdr->last_access_ns = gc_time_ns();

    airy_mr_mutex_unlock(gc->lock);
    return (int) hdr->ref_count;
}

int gc_release(garbage_collector_t *gc, void *ptr)
{
    if (!gc || !ptr)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    gc_object_header_t *hdr = gc_lookup(gc, ptr);
    if (!hdr || hdr->magic != GC_MAGIC_ALIVE)
    {
        airy_mr_mutex_unlock(gc->lock);
        return AIRY_EINVAL;
    }

    if (hdr->ref_count > 0)
        hdr->ref_count--;

    airy_mr_mutex_unlock(gc->lock);
    return (int) hdr->ref_count;
}

int gc_add_root(garbage_collector_t *gc, void **root_loc, const char *name)
{
    if (!gc || !root_loc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    if (gc->root_count >= GC_MAX_ROOTS)
    {
        airy_mr_mutex_unlock(gc->lock);
        return AIRY_EINVAL;
    }

    gc_root_t *existing = gc->roots;
    while (existing)
    {
        if (existing->location == root_loc)
        {
            airy_mr_mutex_unlock(gc->lock);
            return 0;
        }
        existing = existing->next;
    }

    gc_root_t *root = (gc_root_t *) AIRY_CALLOC(1, sizeof(gc_root_t));
    if (!root)
    {
        airy_mr_mutex_unlock(gc->lock);
        return AIRY_EINVAL;
    }

    root->location = root_loc;
    root->name     = name;
    root->next     = gc->roots;
    gc->roots      = root;
    gc->root_count++;

    airy_mr_mutex_unlock(gc->lock);
    return 0;
}

int gc_remove_root(garbage_collector_t *gc, void **root_loc)
{
    if (!gc || !root_loc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);

    gc_root_t **pp = &gc->roots;
    while (*pp)
    {
        if ((*pp)->location == root_loc)
        {
            gc_root_t *doomed = *pp;
            *pp               = doomed->next;
            AIRY_FREE(doomed);
            gc->root_count--;
            airy_mr_mutex_unlock(gc->lock);
            return 0;
        }
        pp = &(*pp)->next;
    }

    airy_mr_mutex_unlock(gc->lock);
    return AIRY_EINVAL;
}

size_t gc_get_root_count(garbage_collector_t *gc)
{
    if (!gc)
        return 0;
    return gc->root_count;
}

gc_weak_ref_t *gc_add_weak_ref(garbage_collector_t *gc, void *target, void **slot)
{
    if (!gc || !target || !slot)
        return NULL;
    airy_mr_mutex_lock(gc->lock);

    gc_object_header_t *hdr = gc_lookup(gc, target);
    if (hdr && hdr->magic == GC_MAGIC_ALIVE)
    {
        hdr->weak_ref_count++;
    }

    gc_weak_ref_t *wref = (gc_weak_ref_t *) AIRY_CALLOC(1, sizeof(gc_weak_ref_t));
    if (!wref)
    {
        airy_mr_mutex_unlock(gc->lock);
        return NULL;
    }

    wref->target  = target;
    wref->slot    = slot;
    wref->next    = gc->weak_refs;
    gc->weak_refs = wref;

    airy_mr_mutex_unlock(gc->lock);
    return wref;
}

void gc_remove_weak_ref(garbage_collector_t *gc, gc_weak_ref_t *wref)
{
    if (!gc || !wref)
        return;
    airy_mr_mutex_lock(gc->lock);

    gc_object_header_t *hdr = gc_lookup(gc, wref->target);
    if (hdr && hdr->magic == GC_MAGIC_ALIVE && hdr->weak_ref_count > 0)
    {
        hdr->weak_ref_count--;
    }

    gc_weak_ref_t **pp = &gc->weak_refs;
    while (*pp)
    {
        if (*pp == wref)
        {
            *pp = wref->next;
            break;
        }
        pp = &(*pp)->next;
    }
    AIRY_FREE(wref);

    airy_mr_mutex_unlock(gc->lock);
}

void *gc_resolve_weak_ref(gc_weak_ref_t *wref)
{
    if (!wref || !wref->slot)
        return NULL;
    return *wref->slot;
}

