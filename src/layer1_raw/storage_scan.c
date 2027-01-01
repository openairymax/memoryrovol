/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file storage_scan.c
 * @brief L1 原始卷：id 枚举、异步队列刷盘与字符串数组释放
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.68：自 storage.c 拆出。承载目录扫描枚举（过滤 .dat 后缀、逐项
 * 校验路径分量）、异步队列排空（含超时等待）与导出数组的释放。
 * 单条记录读写删见 storage.c，实例生命周期见 storage_path.c。
 */

#include "storage_internal.h"

airy_err_t airy_mr_l1_list_ids(airy_mr_l1_t *l1, char ***out_ids, size_t *out_count)
{
    if (!l1 || !out_ids || !out_count)
    {
        AIRY_LOG_ERROR("airy_mr_l1_list_ids: NULL parameter (l1=%p, out_ids=%p, out_count=%p)", (void*)l1, (void*)out_ids, (void*)out_count);
        return AIRY_EINVAL;
    }

    *out_ids   = NULL;
    *out_count = 0;

    const char *path = l1->inner->storage_path;
    if (!path || !*path)
        return AIRY_SUCCESS;

#ifndef _WIN32
    DIR *dir = opendir(path);
    if (!dir)
    {
        AIRY_LOG_WARN("airy_mr_l1_list_ids: failed to open directory (path=%s)", path);
        return AIRY_SUCCESS;
    }

    size_t capacity = 32;
    size_t count    = 0;
    if (capacity > SIZE_MAX / sizeof(char *)) {
        AIRY_LOG_ERROR("airy_mr_l1_list_ids: capacity overflow (capacity=%zu)", capacity);
        closedir(dir);
        return AIRY_EOVERFLOW;
    }
    char **ids      = (char **) AIRY_MALLOC(capacity * sizeof(char *));
    if (!ids)
    {
        AIRY_LOG_ERROR("airy_mr_l1_list_ids: failed to allocate id array (capacity=%zu)", capacity);
        closedir(dir);
        return AIRY_ENOMEM;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        const char *name     = entry->d_name;
        size_t      name_len = strlen(name);
        if (name_len < 5)
            continue;
        if (strcmp(name + name_len - 4, ".dat") != 0)
            continue;

        char *id = (char *) AIRY_MALLOC(name_len - 3);
        if (!id)
        {
            AIRY_LOG_WARN("airy_mr_l1_list_ids: failed to allocate id string (name=%s)", name);
            continue;
        }
        AIRY_MEMCPY_SAFE(id, name, name_len - 4, name_len - 3);
        id[name_len - 4] = '\0';

        if (!l1s_safe_id(id))
        {
            AIRY_FREE(id);
            continue;
        }

        if (count >= capacity)
        {
            capacity *= 2;
            char **new_ids = (char **) AIRY_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                AIRY_LOG_WARN("airy_mr_l1_list_ids: realloc failed (capacity=%zu)", capacity);
                AIRY_FREE(id);
                break;
            }
            ids = new_ids;
        }
        ids[count++] = id;
    }

    closedir(dir);
    *out_ids   = ids;
    *out_count = count;
#else
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s\\*.dat", path);
    WIN32_FIND_DATAA find_data;
    HANDLE           hFind = FindFirstFileA(pattern, &find_data);
    if (hFind == INVALID_HANDLE_VALUE)
        return AIRY_SUCCESS;

    size_t capacity = 32;
    size_t count    = 0;
    char **ids = NULL;
    SAFE_MALLOC_ARRAY(ids, capacity, sizeof(char *));

    do
    {
        const char *name     = find_data.cFileName;
        size_t      name_len = strlen(name);
        if (name_len < 5)
            continue;

        char *id = (char *) AIRY_MALLOC(name_len - 3);
        if (!id)
        {
            AIRY_LOG_WARN("airy_mr_l1_list_ids: failed to allocate id string (name=%s)", name);
            continue;
        }
        AIRY_MEMCPY_SAFE(id, name, name_len - 4, name_len - 3);
        id[name_len - 4] = '\0';

        if (!l1s_safe_id(id))
        {
            AIRY_FREE(id);
            continue;
        }

        if (count >= capacity)
        {
            capacity *= 2;
            char **new_ids = (char **) AIRY_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                AIRY_LOG_WARN("airy_mr_l1_list_ids: realloc failed (capacity=%zu)", capacity);
                AIRY_FREE(id);
                break;
            }
            ids = new_ids;
        }
        ids[count++] = id;
    } while (FindNextFileA(hFind, &find_data));

    FindClose(hFind);
    *out_ids   = ids;
    *out_count = count;
#endif

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_l1_flush(airy_mr_l1_t *l1, uint32_t timeout_ms)
{
    if (!l1)
    {
        AIRY_LOG_ERROR("airy_mr_l1_flush: l1 is NULL");
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(&l1->inner->mutex);

    if (l1->inner->queue)
    {
        async_queue_t *q        = (async_queue_t *) l1->inner->queue;
        uint64_t       deadline = 0;
        if (timeout_ms > 0)
        {
            deadline = airy_time_ms() + timeout_ms;
        }

        while (q->count > 0)
        {
            if (timeout_ms > 0)
            {
                uint64_t now = airy_time_ms();
                if (now >= deadline)
                {
                    AIRY_LOG_WARN("airy_mr_l1_flush: timed out (timeout_ms=%u, remaining=%zu)", timeout_ms, q->count);
                    airy_mr_mutex_unlock(&l1->inner->mutex);
                    return AIRY_ETIMEDOUT;
                }
            }
            airy_mr_mutex_unlock(&l1->inner->mutex);
            struct timespec wait_ts = {.tv_sec = 0, .tv_nsec = 10000000L};
            nanosleep(&wait_ts, NULL);
            airy_mr_mutex_lock(&l1->inner->mutex);
        }
    }

    airy_mr_mutex_unlock(&l1->inner->mutex);
    return AIRY_SUCCESS;
}

void airy_mr_free_string_array(char **arr, size_t count)
{
    if (!arr)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (arr[i])
            AIRY_FREE(arr[i]);
    }
    AIRY_FREE(arr);
}
