/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file storage_internal.h
 * @brief L1 原始卷拆件后的跨单元契约
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.68：storage.c 由 714 行拆为三单元后，原先只在单文件内可见的实例
 * 结构、异步队列类型与路径辅助函数需要在单元间共享，集中收在本头文件。
 * 对外契约 include/layer1_raw.h 零改动。
 */

#ifndef AIRY_MR_STORAGE_INTERNAL_H
#define AIRY_MR_STORAGE_INTERNAL_H

#include "../include/layer1_raw.h"
#include "logger.h"
#include "memory_compat.h"
#include "platform.h"
#include "string_compat.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <direct.h>
    #include <io.h>
    #include <process.h>
    #include <sys/stat.h>
    #define mkdir(path) _mkdir(path)
    #define getpid _getpid
#else
    #include <sys/stat.h>
    #include <unistd.h>
#endif

#define DEFAULT_QUEUE_SIZE 1024
#define DEFAULT_WORKERS 4

/**
 * @brief L1 原始卷内部结构
 */
typedef struct airy_mr_l1_inner
{
    char              storage_path[256];
    uint32_t          queue_size;
    uint32_t          async_workers;
    void             *queue;
    airy_mr_mutex_t   mutex;
    airy_cond_t    cond;
    int               shutdown;
    airy_thread_t *workers;
} airy_mr_l1_inner_t;

struct airy_mr_layer1_raw
{
    airy_mr_l1_inner_t *inner;
};

/**
 * @brief 队列条目
 */
typedef struct queue_entry
{
    char               *id;
    void               *data;
    size_t              len;
    struct queue_entry *next;
} queue_entry_t;

typedef struct async_queue
{
    queue_entry_t  *head;
    queue_entry_t  *tail;
    size_t          count;
    size_t          max_size;
    airy_mr_mutex_t mutex;
    airy_cond_t  cond;
    int             shutdown;
} async_queue_t;

/* 路径辅助：l1s_safe_id 校验 id 是否可安全拼进路径，l1s_mkdirs 逐级建目录 */
int        l1s_safe_id(const char *id);
airy_err_t l1s_mkdirs(const char *path);

#endif /* AIRY_MR_STORAGE_INTERNAL_H */
