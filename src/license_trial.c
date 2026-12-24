/**
 * @file license_trial.c
 * @brief MemoryRovol Trial 期限标记与写入配额单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 标记文件采用固定键值格式 + CRC32 完整性校验并原子落盘；解析失败、
 * 计数器回退或时间回拨均按试用失效处理（fail-closed），计数随写入持久化。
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

#define TRIAL_MAGIC "MRT2"
#define TRIAL_MARKER_NAME ".trial_marker"
#define TRIAL_CLOCK_SKEW 300

static uint32_t g_trial_write_count;
static time_t g_trial_first_run;
static time_t g_trial_last_seen;
static int g_trial_state; /* 0 unloaded, 1 ok, 2 corrupt/tamper, 3 rollback */

static int trial_kv(const char *line, const char *key, unsigned long long *out)
{
    size_t klen = strlen(key);
    if (strncmp(line, key, klen) != 0 || line[klen] != '=')
        return -1;
    errno = 0;
    char *end = NULL;
    unsigned long long value = strtoull(line + klen + 1, &end, 10);
    if (errno != 0 || !end || *end != '\0')
        return -1;
    *out = value;
    return 0;
}

static int trial_parse(const char *buf, size_t len)
{
    if (len < 8 || strncmp(buf, TRIAL_MAGIC "\n", strlen(TRIAL_MAGIC) + 1) != 0)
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

    char copy[256];
    if (len >= sizeof(copy))
        return -1;
    AIRY_MEMCPY(copy, buf, len + 1);
    char *lines[5] = {0};
    int nlines = 0;
    char *p = copy;
    while (p && *p && nlines < 5) {
        lines[nlines++] = p;
        char *nl = strchr(p, '\n');
        if (nl) {
            *nl = '\0';
            p = nl + 1;
        } else {
            p = NULL;
        }
    }
    if (nlines != 4 + 1 || strcmp(lines[0], TRIAL_MAGIC) != 0)
        return -1;
    unsigned long long first = 0, seen = 0, writes = 0;
    if (trial_kv(lines[1], "first", &first) != 0 ||
        trial_kv(lines[2], "seen", &seen) != 0 ||
        trial_kv(lines[3], "writes", &writes) != 0)
        return -1;
    if (first == 0 || seen < first || writes > AIRY_TRIAL_MAX_RECORDS)
        return -1;
    g_trial_first_run = (time_t)first;
    g_trial_last_seen = (time_t)seen;
    g_trial_write_count = (uint32_t)writes;
    return 0;
}

static void trial_persist(void)
{
    char path[512];
    if (lic_store_path(TRIAL_MARKER_NAME, path, sizeof(path)) != 0)
        return;
    char body[192];
    int n = snprintf(body, sizeof(body), "%s\nfirst=%llu\nseen=%llu\nwrites=%llu",
                     TRIAL_MAGIC, (unsigned long long)g_trial_first_run,
                     (unsigned long long)g_trial_last_seen,
                     (unsigned long long)g_trial_write_count);
    if (n <= 0 || (size_t)n >= sizeof(body))
        return;
    uint32_t crc = license_crc32((const unsigned char *)body, (size_t)n);
    char full[224];
    int total = snprintf(full, sizeof(full), "%s\ncrc=%08x\n", body, crc);
    if (total > 0 && (size_t)total < sizeof(full))
        lic_store_write(path, full, (size_t)total);
}

static void trial_load(void)
{
    if (g_trial_state != 0)
        return;
    char path[512];
    if (lic_store_path(TRIAL_MARKER_NAME, path, sizeof(path)) != 0) {
        g_trial_state = 2;
        return;
    }
    char buf[256];
    size_t len = 0;
    int rc = lic_store_read(path, buf, sizeof(buf), &len);
    time_t now = time(NULL);
    if (rc == -1) {
        g_trial_first_run = now;
        g_trial_last_seen = now;
        g_trial_write_count = 0;
        g_trial_state = 1;
        trial_persist();
        return;
    }
    if (rc != 0 || trial_parse(buf, len) != 0) {
        g_trial_state = 2;
        return;
    }
    if (now + TRIAL_CLOCK_SKEW < g_trial_last_seen ||
        now + TRIAL_CLOCK_SKEW < g_trial_first_run) {
        g_trial_state = 3;
        return;
    }
    g_trial_state = 1;
    if (now > g_trial_last_seen) {
        g_trial_last_seen = now;
        trial_persist();
    }
}

int airy_mr_license_trial_expired(void)
{
    if (!airy_mr_license_is_trial())
        return 0;
    trial_load();
    if (g_trial_state != 1)
        return 1;
    time_t now = time(NULL);
    double elapsed_days = difftime(now, g_trial_first_run) / 86400.0;
    return (elapsed_days > AIRY_TRIAL_DURATION_DAYS) ? 1 : 0;
}

uint32_t airy_mr_license_trial_record_count(void)
{
    trial_load();
    return g_trial_write_count;
}

int airy_mr_license_trial_check_write(void)
{
    if (!airy_mr_license_is_trial())
        return 0;
    if (airy_mr_license_trial_expired())
        return AIRY_ELICENSE;
    if (g_trial_write_count >= AIRY_TRIAL_MAX_RECORDS)
        return AIRY_ELICENSE;
    uint32_t prev = g_trial_write_count;
    time_t prev_seen = g_trial_last_seen;
    time_t now = time(NULL);
    g_trial_write_count++;
    if (now > g_trial_last_seen)
        g_trial_last_seen = now;
    trial_persist();
    char path[512];
    char verify[256];
    size_t vlen = 0;
    if (lic_store_path(TRIAL_MARKER_NAME, path, sizeof(path)) != 0 ||
        lic_store_read(path, verify, sizeof(verify), &vlen) != 0 ||
        trial_parse(verify, vlen) != 0) {
        g_trial_write_count = prev;
        g_trial_last_seen = prev_seen;
        return AIRY_ELICENSE;
    }
    return 0;
}
