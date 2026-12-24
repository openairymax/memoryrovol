/**
 * @file license_metering.c
 * @brief MemoryRovol 使用量计量与配额单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 计量账本默认持久化到平台数据目录，采用固定键值格式 + CRC32 校验并原子写；
 * 缺字段、CRC 错误、license_id 不匹配或时间回拨时 fail-closed 拒绝配额判断。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"
#include "types.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform.h"

#define METER_MAGIC "MRM1"
#define METER_FILE_NAME "metering.state"
#define METER_CLOCK_SKEW 300

static const char *g_meter_names[AIRY_METERING_MAX_DIMENSIONS] = {
    "records",         "api_calls",       "storage_bytes", "vector_dimension",
    "retrieval_ops",   "embedding_ops",   "forgetting_ops", "llm_calls"};

static struct
{
    airy_mr_quota_t quota;
    int             initialized;
    int             dirty;
    int             corrupt;
    int             bound;
    uint64_t        seen;
    char            persist_path[512];
} g_metering_ctx;

static const char *meter_path(void)
{
    if (g_metering_ctx.bound && g_metering_ctx.persist_path[0] != '\0')
        return g_metering_ctx.persist_path;
    if (lic_store_path(METER_FILE_NAME, g_metering_ctx.persist_path,
                           sizeof(g_metering_ctx.persist_path)) != 0)
        return NULL;
    return g_metering_ctx.persist_path;
}

static void metering_set_limits_for_level(airy_mr_license_level_t level)
{
    switch (level) {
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
            g_metering_ctx.quota.limits[i] = AIRY_QUOTA_UNLIMITED;
        break;
    default:
        g_metering_ctx.quota.limits[AIRY_METER_RECORDS] = AIRY_TRIAL_MAX_RECORDS;
        for (int i = 1; i < AIRY_METERING_MAX_DIMENSIONS; i++)
            g_metering_ctx.quota.limits[i] = 0;
        break;
    }
}

void license_metering_bind_persist(const char *path)
{
    if (!path || !path[0])
        return;
    snprintf(g_metering_ctx.persist_path, sizeof(g_metering_ctx.persist_path), "%s", path);
    g_metering_ctx.bound = 1;
}

static int meter_kv_u64(const char *line, const char *key, uint64_t *out)
{
    size_t klen = strlen(key);
    if (strncmp(line, key, klen) != 0 || line[klen] != '=')
        return -1;
    errno = 0;
    char *end = NULL;
    unsigned long long value = strtoull(line + klen + 1, &end, 10);
    if (errno != 0 || !end || *end != '\0')
        return -1;
    *out = (uint64_t)value;
    return 0;
}

static int metering_parse(const char *buf, size_t len, uint64_t *usage, uint64_t *seen_out)
{
    static const size_t expect_lines = 3 + AIRY_METERING_MAX_DIMENSIONS + 1;
    if (len < 8 || strncmp(buf, METER_MAGIC "\n", strlen(METER_MAGIC) + 1) != 0)
        return -1;
    const char *crc_pos = strstr(buf, "\ncrc=");
    if (!crc_pos)
        return -1;
    size_t body_len = (size_t)(crc_pos - buf) + 1;
    const char *crc_field = crc_pos + 5;
    if (strlen(crc_field) != 9 || crc_field[8] != '\n')
        return -1;
    char hex[9];
    AIRY_MEMCPY(hex, crc_field, 8);
    hex[8] = '\0';
    char *end = NULL;
    unsigned long stored = strtoul(hex, &end, 16);
    if (!end || *end != '\0')
        return -1;
    if (license_crc32((const unsigned char *)buf, body_len) != (uint32_t)stored)
        return -1;

    char copy[1024];
    if (len >= sizeof(copy))
        return -1;
    AIRY_MEMCPY(copy, buf, len + 1);
    char *lines[16] = {0};
    size_t nlines = 0;
    char *p = copy;
    while (p && *p) {
        if (nlines >= expect_lines + 1)
            return -1;
        lines[nlines++] = p;
        char *nl = strchr(p, '\n');
        if (nl) {
            *nl = '\0';
            p = nl + 1;
        } else {
            p = NULL;
        }
    }
    if (nlines != expect_lines || strcmp(lines[0], METER_MAGIC) != 0)
        return -1;
    if (strncmp(lines[1], "license_id=", 11) != 0 ||
        strcmp(lines[1] + 11, g_license_status.license_id) != 0)
        return -1;
    if (strncmp(lines[2], "seen=", 5) != 0)
        return -1;
    uint64_t seen = 0;
    if (meter_kv_u64(lines[2], "seen", &seen) != 0 || seen == 0)
        return -1;
    for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++) {
        uint64_t value = 0;
        if (meter_kv_u64(lines[3 + i], g_meter_names[i], &value) != 0)
            return -1;
        usage[i] = value;
    }
    if (strncmp(lines[3 + AIRY_METERING_MAX_DIMENSIONS], "crc=", 4) != 0)
        return -1;
    *seen_out = seen;
    return 0;
}

int airy_mr_metering_persist(const char *path)
{
    if (!path || !path[0] || !g_metering_ctx.initialized || g_metering_ctx.corrupt)
        return AIRY_EINVAL;

    char body[768];
    size_t used = (size_t)snprintf(body, sizeof(body), "%s\nlicense_id=%s\nseen=%llu\n",
                                   METER_MAGIC, g_license_status.license_id,
                                   (unsigned long long)g_metering_ctx.seen);
    if (used >= sizeof(body))
        return AIRY_EINVAL;
    for (int i = 0; i < AIRY_METERING_MAX_DIMENSIONS; i++) {
        int n = snprintf(body + used, sizeof(body) - used, "%s=%llu\n", g_meter_names[i],
                         (unsigned long long)g_metering_ctx.quota.usage[i]);
        if (n <= 0 || used + (size_t)n >= sizeof(body))
            return AIRY_EINVAL;
        used += (size_t)n;
    }
    uint32_t crc = license_crc32((const unsigned char *)body, used);
    char full[800];
    int total = snprintf(full, sizeof(full), "%scrc=%08x\n", body, crc);
    if (total <= 0 || (size_t)total >= sizeof(full))
        return AIRY_EINVAL;
    if (lic_store_write(path, full, (size_t)total) != 0)
        return AIRY_EINVAL;
    g_metering_ctx.dirty = 0;
    return 0;
}

int airy_mr_metering_restore(const char *path)
{
    if (!path || !path[0] || !g_metering_ctx.initialized)
        return AIRY_EINVAL;
    char buf[1024];
    size_t len = 0;
    int rc = lic_store_read(path, buf, sizeof(buf), &len);
    if (rc != 0)
        return AIRY_EINVAL;
    uint64_t usage[AIRY_METERING_MAX_DIMENSIONS] = {0};
    uint64_t seen = 0;
    if (metering_parse(buf, len, usage, &seen) != 0) {
        g_metering_ctx.corrupt = 1;
        return AIRY_EINVAL;
    }
    time_t now = time(NULL);
    if (now + METER_CLOCK_SKEW < (time_t)seen) {
        g_metering_ctx.corrupt = 1;
        return -4;
    }
    airy_mr_mutex_lock(&g_license_mutex);
    AIRY_MEMCPY(g_metering_ctx.quota.usage, usage, sizeof(usage));
    g_metering_ctx.seen = (uint64_t)now;
    g_metering_ctx.dirty = 1;
    airy_mr_mutex_unlock(&g_license_mutex);
    return 0;
}

int airy_mr_metering_init(void)
{
    AIRY_MEMSET(&g_metering_ctx.quota, 0, sizeof(g_metering_ctx.quota));
    g_metering_ctx.corrupt = 0;
    g_metering_ctx.dirty = 0;
    g_metering_ctx.seen = (uint64_t)time(NULL);
    metering_set_limits_for_level(g_license_status.level);
    g_metering_ctx.initialized = 1;
    const char *path = meter_path();
    if (path) {
        char probe[1024];
        size_t len = 0;
        int rc = lic_store_read(path, probe, sizeof(probe), &len);
        if (rc == 0)
            (void)airy_mr_metering_restore(path);
    }
    return 0;
}

void airy_mr_metering_shutdown(void)
{
    if (g_metering_ctx.initialized && g_metering_ctx.dirty) {
        const char *path = meter_path();
        if (path)
            (void)airy_mr_metering_persist(path);
    }
    AIRY_MEMSET(&g_metering_ctx, 0, sizeof(g_metering_ctx));
}

int airy_mr_metering_increment(airy_mr_meter_type_t type, uint64_t count)
{
    if (!g_metering_ctx.initialized || g_metering_ctx.corrupt)
        return g_metering_ctx.corrupt ? AIRY_ELICENSE : 0;
    if ((unsigned)type >= AIRY_METERING_MAX_DIMENSIONS)
        return AIRY_EINVAL;
    airy_mr_mutex_lock(&g_license_mutex);
    uint64_t prev = g_metering_ctx.quota.usage[type];
    g_metering_ctx.quota.usage[type] += count;
    g_metering_ctx.seen = (uint64_t)time(NULL);
    g_metering_ctx.dirty = 1;
    airy_mr_mutex_unlock(&g_license_mutex);
    const char *path = meter_path();
    if (path && airy_mr_metering_persist(path) != 0) {
        airy_mr_mutex_lock(&g_license_mutex);
        g_metering_ctx.quota.usage[type] = prev;
        g_metering_ctx.dirty = 1;
        airy_mr_mutex_unlock(&g_license_mutex);
        return AIRY_ELICENSE;
    }
    return 0;
}

int airy_mr_metering_check_quota(airy_mr_meter_type_t type)
{
    if (!g_metering_ctx.initialized)
        return 0;
    if (g_metering_ctx.corrupt)
        return AIRY_ELICENSE;
    if ((unsigned)type >= AIRY_METERING_MAX_DIMENSIONS)
        return AIRY_EINVAL;
    if (g_metering_ctx.quota.limits[type] == AIRY_QUOTA_UNLIMITED)
        return 0;
    return (g_metering_ctx.quota.usage[type] >= g_metering_ctx.quota.limits[type]) ? -1 : 0;
}

uint64_t airy_mr_metering_get_usage(airy_mr_meter_type_t type)
{
    if (!g_metering_ctx.initialized || (unsigned)type >= AIRY_METERING_MAX_DIMENSIONS)
        return 0;
    return g_metering_ctx.quota.usage[type];
}

uint64_t airy_mr_metering_get_limit(airy_mr_meter_type_t type)
{
    if (!g_metering_ctx.initialized || (unsigned)type >= AIRY_METERING_MAX_DIMENSIONS)
        return 0;
    return g_metering_ctx.quota.limits[type];
}

const airy_mr_quota_t *airy_mr_metering_get_quota(void)
{
    if (!g_metering_ctx.initialized)
        return NULL;
    return &g_metering_ctx.quota;
}

int airy_mr_metering_reset(void)
{
    if (!g_metering_ctx.initialized)
        return AIRY_EINVAL;
    if (g_metering_ctx.corrupt)
        return AIRY_ELICENSE;
    airy_mr_mutex_lock(&g_license_mutex);
    AIRY_MEMSET(g_metering_ctx.quota.usage, 0, sizeof(g_metering_ctx.quota.usage));
    g_metering_ctx.seen = (uint64_t)time(NULL);
    g_metering_ctx.dirty = 1;
    airy_mr_mutex_unlock(&g_license_mutex);
    return 0;
}
