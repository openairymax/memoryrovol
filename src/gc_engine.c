/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file gc_engine.c
 * @brief 分代垃圾回收器：标记-清扫引擎与收集入口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.69：自 garbage_collector.c 拆出。承载灰集标记、黑化扫描、按代清扫、
 * 单轮收集调度与三个公开收集入口（gc_collect/gc_collect_young/
 * gc_collect_old）。四个引擎辅助函数仍为文件内 static，实例结构、容量常量
 * 与 gc_lookup/gc_time_ns/gc_hash_ptr 由 gc_internal.h 提供。
 */

#include "gc_internal.h"

static void gc_mark_gray(garbage_collector_t *gc, gc_object_header_t *hdr)
{
    (void)gc;
    if (!hdr || hdr->color == GC_COLOR_GRAY || hdr->color == GC_COLOR_BLACK)
        return;
    hdr->color = GC_COLOR_GRAY;
}

static void gc_scan_blacken(garbage_collector_t *gc)
{
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (int gen = 0; gen < GC_GEN_COUNT; gen++)
        {
            gc_object_header_t *obj = gc->live_list[gen];
            while (obj)
            {
                if (obj->color == GC_COLOR_GRAY && obj->ref_count > 0)
                {
                    obj->color = GC_COLOR_BLACK;
                    changed    = true;
                }
                obj = obj->next;
            }
        }
    }
}

static uint64_t gc_sweep_generation(garbage_collector_t *gc, int gen)
{
    uint64_t reclaimed_bytes   = 0;
    uint64_t reclaimed_objects = 0;

    gc_object_header_t **pp = &gc->live_list[gen];
    while (*pp)
    {
        gc_object_header_t *obj = *pp;
        if (obj->color == GC_COLOR_WHITE && obj->ref_count == 0)
        {
            *pp = obj->next;

            if (obj->finalizer && obj->user_data)
            {
                obj->finalizer(obj->user_data);
            }

            gc_weak_ref_t *wr = gc->weak_refs;
            while (wr)
            {
                if (wr->target == (void *) ((uint8_t *) obj + sizeof(gc_object_header_t)))
                {
                    *(wr->slot) = NULL;
                    gc->stats.weak_ref_cleared++;
                }
                wr = wr->next;
            }

            reclaimed_bytes += obj->size;
            reclaimed_objects++;

            size_t               bucket = gc_hash_ptr((void *) ((uint8_t *) obj + sizeof(gc_object_header_t)));
            gc_object_header_t **hp     = &gc->hash_table[bucket];
            while (*hp)
            {
                if (*hp == obj)
                {
                    *hp = obj->hash_next;
                    break;
                }
                hp = &(*hp)->hash_next;
            }

            obj->magic = GC_MAGIC_COLLECTED;
            AIRY_FREE(obj);

            gc->live_count[gen]--;
        }
        else
        {
            if (obj->color != GC_COLOR_BLACK)
            {
                obj->color = GC_COLOR_WHITE;
            }

            if (gc->config.enable_generational && gen == GC_GEN_YOUNG &&
                obj->ref_count >= gc->config.young_promote_threshold)
            {

                obj->generation = GC_GEN_OLD;
                obj->next       = gc->live_list[GC_GEN_OLD];
                if (gc->live_list[GC_GEN_OLD])
                {
                    gc->live_list[GC_GEN_OLD]->prev = obj;
                }
                obj->prev                 = NULL;
                gc->live_list[GC_GEN_OLD] = obj;
                *pp                       = obj->next;
                if (*pp)
                    (*pp)->prev = NULL;

                gc->live_count[GC_GEN_YOUNG]--;
                gc->live_count[GC_GEN_OLD]++;
                gc->live_bytes[GC_GEN_YOUNG] -= obj->size;
                gc->live_bytes[GC_GEN_OLD] += obj->size;
                gc->stats.objects_promoted++;
                continue;
            }
            pp = &obj->next;
        }
    }

    gc->stats.objects_reclaimed += reclaimed_objects;
    gc->stats.bytes_reclaimed += reclaimed_bytes;
    return reclaimed_objects;
}

static int gc_run_collect(garbage_collector_t *gc, int target_gen, gc_trigger_t trigger)
{
    (void)target_gen;
    (void)trigger;
    if (!gc || gc->collecting)
        return AIRY_EINVAL;
    gc->collecting = 1;

    uint64_t t_start = gc_time_ns();

    for (int gen = 0; gen < GC_GEN_COUNT; gen++)
    {
        if (target_gen >= 0 && gen != target_gen)
            continue;

        gc_object_header_t *obj = gc->live_list[gen];
        while (obj)
        {
            obj->color = GC_COLOR_WHITE;
            obj        = obj->next;
        }
    }

    gc_root_t *root = gc->roots;
    while (root)
    {
        if (root->location && *(root->location))
        {
            gc_object_header_t *hdr = gc_lookup(gc, *(root->location));
            if (hdr)
                gc_mark_gray(gc, hdr);
        }
        root = root->next;
    }

    gc_scan_blacken(gc);

    if (target_gen >= 0)
    {
        gc_sweep_generation(gc, target_gen);
        gc->stats.generation_gc_counts[target_gen]++;
        if (target_gen == GC_GEN_YOUNG)
            gc->stats.young_collections++;
        else
            gc->stats.old_collections++;
    }
    else
    {
        for (int gen = 0; gen < GC_GEN_COUNT; gen++)
        {
            gc_sweep_generation(gc, gen);
            gc->stats.generation_gc_counts[gen]++;
        }
        gc->stats.young_collections++;
        gc->stats.old_collections++;
    }

    uint64_t t_end    = gc_time_ns();
    uint64_t duration = t_end - t_start;

    gc->stats.total_collections++;
    gc->stats.collect_time_ns += duration;
    gc->stats.last_collect_ns = t_end;
    if (gc->stats.total_collections > 0)
    {
        gc->stats.avg_pause_ns = (double) gc->stats.collect_time_ns / gc->stats.total_collections;
    }
    gc->alloc_count_since_gc = 0;
    gc->last_time_gc_ns      = t_end;

    gc->collecting = 0;
    return 0;
}

int gc_collect(garbage_collector_t *gc, gc_trigger_t trigger)
{
    if (!gc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);
    int ret = gc_run_collect(gc, -1, trigger);
    airy_mr_mutex_unlock(gc->lock);
    return ret;
}

int gc_collect_young(garbage_collector_t *gc)
{
    if (!gc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);
    int ret = gc_run_collect(gc, GC_GEN_YOUNG, GC_TRIGGER_TIME);
    airy_mr_mutex_unlock(gc->lock);
    return ret;
}

int gc_collect_old(garbage_collector_t *gc)
{
    if (!gc)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(gc->lock);
    int ret = gc_run_collect(gc, GC_GEN_OLD, GC_TRIGGER_TIME);
    airy_mr_mutex_unlock(gc->lock);
    return ret;
}

