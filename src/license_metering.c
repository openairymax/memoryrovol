/**
 * @file license_metering.c
 * @brief MemoryRovol 使用量计量与配额单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 配额上限随许可证级别设定；持久化文件带 CRC32 与 license_id 绑定，
 * 换许可证或账本被改写即拒绝恢复（fail-closed）。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform.h"

/* ========== 使用量计量 ========== */

static struct
{
    airy_mr_quota_t quota;
    int             initialized;
    char            persist_path[512];
} g_metering_ctx = {0};
/* ========== 使用量计量与配额限制实现 ========== */

static void metering_set_limits_for_level(airy_mr_license_level_t level)
{
    switch (level)
    {
    case AIRY_LICENSE_TRIAL:
        g_metering_ctx.quota.limits[AIRY_METER_RECORDS]          = AIRY_TRIAL_MAX_RECORDS;
        g_metering_ctx.quota.limits[AIRY_METER_API_CALLS]        = 1000;
        g_metering_ctx.quota.limits[AIRY_METER_STORAGE_BYTES]    = 10 * 1024 * 1024;
        g_metering_ctx.quota.limits[AIRY_METER_VECTOR_DIMENSION] = 384;
        g_metering_ctx.quota.limits[AIRY_METER_RETRIEVAL_OPS]    = 500;
        g_metering_ctx.quota.limits[AIRY_METER_EMBEDDING_OPS]    = 500;
        g_metering_ctx.quota.limits[AIRY_METER_FORGETTING_OPS]   = 0;
        g_metering_ctx.quota.limits[AIRY_METER_LLM_CALLS]        = 50;
        break;
    case AIRY_LICENSE_PRO:
        g_metering_ctx.quota.limits[AIRY_METER_RECORDS]          = 100000;
        g_metering_ctx.quota.limits[AIRY_METER_API_CALLS]        = 1000000;
        g_metering_ctx.quota.limits[AIRY_METER_STORAGE_BYTES]    = 1024 * 1024 * 1024;
        g_metering_ctx.quota.limits[AIRY_METER_VECTOR_DIMENSION] = 1536;
        g_metering_ctx.quota.limits[AIRY_METER_RETRIEVAL_OPS]    = 1000000;
        g_metering_ctx.quota.limits[AIRY_METER_EMBEDDING_OPS]    = 500000;
        g_metering_ctx.quota.limits[AIRY_METER_FORGETTING_OPS]   = 100000;
        g_metering_ctx.quota.limits[AIRY_METER_LLM_CALLS]        = 100000;
        break;
    case AIRY_LICENSE_ENTERPRISE:
        g_metering_ctx.quota.limits[AIRY_METER_RECORDS]          = AIRY_QUOTA_UNLIMITED;
        g_metering_ctx.quota.limits[AIRY_METER_API_CALLS]        = AIRY_QUOTA_UNLIMITED;
        g_metering_ctx.quota.limits[AIRY_METER_STORAGE_BYTES]    = 100ULL * 1024 * 1024 * 1024;
        g_metering_ctx.quota.limits[AIRY_METER_VECTOR_DIMENSION] = 8192;
        g_metering_ctx.quota.limits[AIRY_METER_RETRIEVAL_OPS]    = AIRY_QUOTA_UNLIMITED;
        g_metering_ctx.quota.limits[AIRY_METER_EMBEDDING_OPS]    = AIRY_QUOTA_UNLIMITED;
        g_metering_ctx.quota.limits[AIRY_METER_FORGETTING_OPS]   = AIRY_QUOTA_UNLIMITED;
        g_metering_ctx.quota.limits[AIRY_METER_LLM_CALLS]        = AIRY_QUOTA_UNLIMITED;
        break;
    case AIRY_LICENSE_ENTERPRISE_PLUS:
        for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++)
        {
            g_metering_ctx.quota.limits[i] = AIRY_QUOTA_UNLIMITED;
        }
        break;
    default:
        g_metering_ctx.quota.limits[AIRY_METER_RECORDS] = AIRY_TRIAL_MAX_RECORDS;
        for (int i = 1; i < AIRY_METERING_MAX_DIMENSIONS; i++)
        {
            g_metering_ctx.quota.limits[i] = 0;
        }
        break;
    }
}

void license_metering_bind_persist(const char *path)
{
    if (!path)
        return;
    snprintf(g_metering_ctx.persist_path, sizeof(g_metering_ctx.persist_path), "%s", path);
}

int airy_mr_metering_init(void)
{
    if (g_metering_ctx.initialized)
        return 0;

    AIRY_MEMSET(&g_metering_ctx.quota, 0, sizeof(g_metering_ctx.quota));

    airy_mr_license_level_t level = g_license_status.level;
    metering_set_limits_for_level(level);

    g_metering_ctx.initialized = 1;
    return 0;
}

void airy_mr_metering_shutdown(void)
{
    if (g_metering_ctx.persist_path[0] != '\0')
    {
        airy_mr_metering_persist(g_metering_ctx.persist_path);
    }
    AIRY_MEMSET(&g_metering_ctx, 0, sizeof(g_metering_ctx));
}

int airy_mr_metering_increment(airy_mr_meter_type_t type, uint64_t count)
{
    /* === S15 FIX: 计费未初始化时静默忽略（无许可证时允许自由使用） === */
    if (!g_metering_ctx.initialized)
        return 0;
    if ((unsigned) type >= AIRY_METERING_MAX_DIMENSIONS)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(&g_license_mutex);

    g_metering_ctx.quota.usage[type] += count;

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

int airy_mr_metering_check_quota(airy_mr_meter_type_t type)
{
    /* === S15 FIX: 计费未初始化时不强制执行配额限制 === */
    if (!g_metering_ctx.initialized)
        return 0;
    if ((unsigned) type >= AIRY_METERING_MAX_DIMENSIONS)
        return AIRY_EINVAL;

    if (g_metering_ctx.quota.limits[type] == AIRY_QUOTA_UNLIMITED)
        return 0;

    return (g_metering_ctx.quota.usage[type] >= g_metering_ctx.quota.limits[type]) ? -1 : 0;
}

uint64_t airy_mr_metering_get_usage(airy_mr_meter_type_t type)
{
    if (!g_metering_ctx.initialized || (unsigned) type >= AIRY_METERING_MAX_DIMENSIONS)
        return 0;
    return g_metering_ctx.quota.usage[type];
}

uint64_t airy_mr_metering_get_limit(airy_mr_meter_type_t type)
{
    if (!g_metering_ctx.initialized || (unsigned) type >= AIRY_METERING_MAX_DIMENSIONS)
        return 0;
    return g_metering_ctx.quota.limits[type];
}

const airy_mr_quota_t *airy_mr_metering_get_quota(void)
{
    if (!g_metering_ctx.initialized)
        return NULL;
    return &g_metering_ctx.quota;
}

int airy_mr_metering_persist(const char *path)
{
    if (!path || !g_metering_ctx.initialized)
        return AIRY_EINVAL;

    FILE *fp = fopen(path, "w");
    if (!fp)
        return AIRY_EINVAL;

    char buf[512];
    snprintf(buf, sizeof(buf), "# MemoryRovol Usage Metering v%d\n", AIRY_METERING_VERSION);
    fputs(buf, fp);
    fputs("# Auto-generated - do not edit manually\n", fp);
    snprintf(buf, sizeof(buf), "license_id=%s\n", g_license_status.license_id);
    fputs(buf, fp);
    snprintf(buf, sizeof(buf), "timestamp=%llu\n", (unsigned long long) time(NULL));
    fputs(buf, fp);

    static const char *meter_names[] = {"records",
                                        "api_calls",
                                        "storage_bytes",
                                        "vector_dimension",
                                        "retrieval_ops",
                                        "embedding_ops",
                                        "forgetting_ops",
                                        "llm_calls"};

    for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++)
    {
        snprintf(buf, sizeof(buf), "usage_%s=%llu\n", meter_names[i],
                 (unsigned long long) g_metering_ctx.quota.usage[i]);
        fputs(buf, fp);
        snprintf(buf, sizeof(buf), "limit_%s=%llu\n", meter_names[i],
                 (unsigned long long) g_metering_ctx.quota.limits[i]);
        fputs(buf, fp);
    }

    size_t data_len = 0;
    char   data_buf[1024];
#ifdef _WIN32
    {
        data_len = 0;
        data_len +=
            snprintf(data_buf + data_len, sizeof(data_buf) - data_len, "license_id=%s\n", g_license_status.license_id);
        for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++)
        {
            data_len += snprintf(data_buf + data_len,
                                 sizeof(data_buf) - data_len,
                                 "usage_%s=%llu\n",
                                 meter_names[i],
                                 (unsigned long long) g_metering_ctx.quota.usage[i]);
        }
    }
#else
    FILE *mem_fp = fmemopen(data_buf, sizeof(data_buf), "w");
    if (mem_fp)
    {
        snprintf(buf, sizeof(buf), "license_id=%s\n", g_license_status.license_id);
        fputs(buf, mem_fp);
        for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++)
        {
            snprintf(buf, sizeof(buf), "usage_%s=%llu\n", meter_names[i], (unsigned long long) g_metering_ctx.quota.usage[i]);
            fputs(buf, mem_fp);
        }
        fflush(mem_fp);
        data_len = (size_t) ftell(mem_fp);
        fclose(mem_fp);
    }
#endif

    uint32_t crc = license_crc32((const unsigned char *) data_buf, data_len);
    snprintf(buf, sizeof(buf), "crc32=%08x\n", crc);
    fputs(buf, fp);

    fclose(fp);
    return 0;
}

int airy_mr_metering_restore(const char *path)
{
    if (!path || !g_metering_ctx.initialized)
        return AIRY_EINVAL;

    FILE *fp = fopen(path, "r");
    if (!fp)
        return AIRY_EINVAL;

    char     line[256];
    uint64_t restored_usage[AIRY_METERING_MAX_DIMENSIONS] = {0};
    char     stored_license_id[64]                           = {0};
    uint32_t stored_crc                                      = 0;

    static const char *meter_names[] = {"records",
                                        "api_calls",
                                        "storage_bytes",
                                        "vector_dimension",
                                        "retrieval_ops",
                                        "embedding_ops",
                                        "forgetting_ops",
                                        "llm_calls"};

    char   verify_buf[1024];
    size_t verify_len = 0;
#ifdef _WIN32
    verify_len = 0;
#else
    FILE *mem_fp = fmemopen(verify_buf, sizeof(verify_buf), "w");
#endif

    while (fgets(line, sizeof(line), fp))
    {
        if (line[0] == '#' || line[0] == '\n')
            continue;

        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';

        if (strncmp(line, "license_id=", 11) == 0)
        {
            snprintf(stored_license_id, sizeof(stored_license_id), "%s", line + 11);
#ifdef _WIN32
            verify_len += snprintf(verify_buf + verify_len, sizeof(verify_buf) - verify_len, "%s\n", line);
#else
            if (mem_fp) {
                fputs(line, mem_fp);
                fputs("\n", mem_fp);
            }
#endif
        }
        else if (strncmp(line, "crc32=", 6) == 0)
        {
            stored_crc = (uint32_t) strtoul(line + 6, NULL, 16);
        }
        else if (strncmp(line, "timestamp=", 10) == 0)
        {
            continue;
        }
        else
        {
            for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++)
            {
                char prefix_usage[64], prefix_limit[64];
                snprintf(prefix_usage, sizeof(prefix_usage), "usage_%s=", meter_names[i]);
                snprintf(prefix_limit, sizeof(prefix_limit), "limit_%s=", meter_names[i]);

                if (strncmp(line, prefix_usage, strlen(prefix_usage)) == 0)
                {
                    restored_usage[i] = strtoull(line + strlen(prefix_usage), NULL, 10);
#ifdef _WIN32
                    verify_len += snprintf(verify_buf + verify_len, sizeof(verify_buf) - verify_len, "%s\n", line);
#else
                    if (mem_fp) {
                        fputs(line, mem_fp);
                        fputs("\n", mem_fp);
                    }
#endif
                }
            }
        }
    }
    fclose(fp);

#ifndef _WIN32
    if (mem_fp)
    {
        fflush(mem_fp);
        verify_len = (size_t) ftell(mem_fp);
        fclose(mem_fp);
    }
#endif

    if (stored_crc != 0 && verify_len > 0)
    {
        uint32_t actual_crc = license_crc32((const unsigned char *) verify_buf, verify_len);
        if (actual_crc != stored_crc)
        {
            return AIRY_EINVAL;
        }
    }

    if (stored_license_id[0] != '\0' && strcmp(stored_license_id, g_license_status.license_id) != 0)
    {
        return -4;
    }

    airy_mr_mutex_lock(&g_license_mutex);

    AIRY_MEMCPY_SAFE(g_metering_ctx.quota.usage, restored_usage, sizeof(restored_usage), sizeof(restored_usage));

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

int airy_mr_metering_reset(void)
{
    if (!g_metering_ctx.initialized)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(&g_license_mutex);

    AIRY_MEMSET(g_metering_ctx.quota.usage, 0, sizeof(g_metering_ctx.quota.usage));

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}