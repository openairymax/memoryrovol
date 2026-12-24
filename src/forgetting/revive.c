/**
 * @file revive.c
 * @brief 记忆复活（从归档恢复�?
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

airy_err_t airy_mr_forgetting_revive(airy_mr_forgetting_engine_t *engine,
                                          const char                  *record_id,
                                          void                       **out_data,
                                          size_t                      *out_len)
{

    if (!engine || !record_id || !out_data || !out_len)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_FORGETTING))
        return AIRY_ELICENSE;
    if (!is_path_component_safe(record_id))
        return AIRY_EINVAL;

    const char *archive_path = engine->manager.archive_path;
    if (!archive_path)
    {
        AIRY_LOG_ERROR("Archive path not configured");
        return AIRY_EINVAL;
    }

    char archive_file[512];
    int n = snprintf(archive_file, sizeof(archive_file), "%s/%s.raw", archive_path, record_id);
    if (n < 0 || (size_t) n >= sizeof(archive_file))
        return AIRY_EINVAL;

    FILE *f = fopen(archive_file, "rb");
    if (!f)
        return AIRY_ENOENT;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0)
    {
        fclose(f);
        return AIRY_EIO;
    }

    size_t need = size > 0 ? (size_t) size : 1u;
    void *data = AIRY_MALLOC(need);
    if (!data)
    {
        fclose(f);
        return AIRY_ENOMEM;
    }

    size_t read = size > 0 ? fread(data, 1, (size_t) size, f) : 0u;
    fclose(f);
    if (read != (size_t) size)
    {
        AIRY_FREE(data);
        return AIRY_EIO;
    }

    // 重新写入 L1
    airy_err_t err = airy_mr_l1_write(engine->layer1, record_id, data, (size_t) size);
    if (err != AIRY_SUCCESS)
    {
        AIRY_FREE(data);
        return err;
    }

    // 删除归档文件
    if (remove(archive_file) != 0)
    {
        AIRY_LOG_WARN("Failed to remove archive file: %s", archive_file);
    }

    *out_data = data;
    *out_len  = size;
    return AIRY_SUCCESS;
}
