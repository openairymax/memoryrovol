/**
 * @file archive.c
 * @brief 记忆归档（将低权重记忆移至冷存储，联�?L2 删除�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/layer1_raw.h"
#include "../include/layer2_feature.h"
#include "../include/license.h"
#include "airy_rt.h"
#include "forgetting_internal.h"

#include <stdio.h>
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

#ifdef _WIN32
    #include <direct.h>
    #define mkdir(path) _mkdir(path)
#else
    #include <sys/stat.h>
#endif

static int is_path_component_safe(const char *id)
{
    if (!id || !*id)
        return 0;
    for (const char *p = id; *p; p++)
    {
        if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' ||
            *p == '|')
        {
            return 0;
        }
    }
    if (strstr(id, "..") != NULL)
        return 0;
    return 1;
}

/* 确保归档目录存在 */
static int ensure_archive_dir(const char *path)
{
    struct stat st = {0};
    if (stat(path, &st) == -1)
    {
#ifdef _WIN32
        if (mkdir(path) != 0)
            return AIRY_EINVAL;
#else
        if (mkdir(path, 0755) != 0)
            return AIRY_EINVAL;
#endif
    }
    return 0;
}

airy_err_t airy_mr_forgetting_archive(airy_mr_forgetting_engine_t *engine, const char **record_ids, size_t count)
{

    if (!engine || !record_ids || count == 0)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_FORGETTING))
        return AIRY_ELICENSE;

    const char *archive_path = engine->manager.archive_path;
    if (!archive_path)
    {
        AIRY_LOG_ERROR("Archive path not configured");
        return AIRY_EINVAL;
    }

    if (ensure_archive_dir(archive_path) != 0)
    {
        AIRY_LOG_ERROR("Failed to create archive directory %s", archive_path);
        return AIRY_EIO;
    }

    for (size_t i = 0; i < count; i++)
    {
        // 检查权重是否低于阈�?
        float weight = 1.0f;
        if (airy_mr_forgetting_get_weight(engine, record_ids[i], &weight) != AIRY_SUCCESS)
        {
            continue;
        }
        if (weight >= engine->manager.threshold)
            continue;

        // 读取原始数据
        void           *data = NULL;
        size_t          len  = 0;
        airy_err_t err  = airy_mr_l1_read(engine->layer1, record_ids[i], &data, &len);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Failed to read L1 record %s", record_ids[i]);
            continue;
        }

        if (!is_path_component_safe(record_ids[i]))
        {
            AIRY_LOG_WARN("Unsafe record ID rejected: %s", record_ids[i]);
            AIRY_FREE(data);
            continue;
        }

        // 写入归档文件
        char archive_file[512];
        snprintf(archive_file, sizeof(archive_file), "%s/%s.raw", archive_path, record_ids[i]);
        FILE *f = fopen(archive_file, "wb");
        if (!f)
        {
            AIRY_FREE(data);
            AIRY_LOG_WARN("Failed to create archive file %s", archive_file);
            continue;
        }
        size_t written = fwrite(data, 1, len, f);
        fclose(f);
        AIRY_FREE(data);
        if (written != len)
        {
            AIRY_LOG_WARN("Incomplete write to archive file %s, skipping deletion", archive_file);
            continue;
        }

        // 删除 L2 向量
        airy_mr_l2_remove(engine->layer2, record_ids[i]);

        // === C3 配套: 归档后物理清除 L1 记录（数据已安全写入归档文件，可释放磁盘空间）===
        if (airy_mr_l1_purge(engine->layer1, record_ids[i]) != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Failed to purge L1 record %s after archiving", record_ids[i]);
        }
    }

    return AIRY_SUCCESS;
}
