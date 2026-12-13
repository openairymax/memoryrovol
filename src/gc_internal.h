/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file gc_internal.h
 * @brief 分代垃圾回收器拆件后的跨单元契约
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.69：garbage_collector.c 由 687 行拆为三单元后，原先只在单文件内可见的
 * 回收器实例结构、池追踪器、容量常量与三个辅助函数需要在单元间共享，
 * 集中收在本头文件。对外契约 garbage_collector.h 零改动。
 */

#ifndef AIRY_MR_GC_INTERNAL_H
#define AIRY_MR_GC_INTERNAL_H

#include "garbage_collector.h"
#include "logger.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GC_HASH_BUCKETS 256
#define GC_MAX_ROOTS 1024
#define GC_DEFAULT_PROMOTE_THRESHOLD 6

typedef struct gc_pool_tracker
{
    void *pool;
    uint64_t (*used_fn)(void *);
    uint64_t (*total_fn)(void *);
    struct gc_pool_tracker *next;
} gc_pool_tracker_t;

struct garbage_collector
{
    gc_config_t config;
    gc_stats_t  stats;

    gc_object_header_t *live_list[GC_GEN_COUNT];
    size_t              live_count[GC_GEN_COUNT];
    uint64_t            live_bytes[GC_GEN_COUNT];

    gc_object_header_t *hash_table[GC_HASH_BUCKETS];

    gc_root_t *roots;
    size_t     root_count;

    gc_weak_ref_t *weak_refs;

    gc_pool_tracker_t *pools;

    airy_mr_mutex_t *lock;
    uint64_t         alloc_count_since_gc;
    uint64_t         last_time_gc_ns;
    int              collecting;
};

/* 辅助函数：单调时钟、指针哈希、哈希桶内查找。原为单文件内 static，
 * 拆件后跨单元共享（gc_core.c 定义，gc_engine.c/gc_stats.c 调用）。 */
uint64_t             gc_time_ns(void);
size_t               gc_hash_ptr(void *ptr);
gc_object_header_t  *gc_lookup(garbage_collector_t *gc, void *ptr);

#endif /* AIRY_MR_GC_INTERNAL_H */
