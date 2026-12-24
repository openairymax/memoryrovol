/**
 * @file license_crl.c
 * @brief MemoryRovol 许可证吊销（CRL/OCSP）单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * CRL 为严格校验的本地文件列表，OCSP 兼容端点走 license_ocsp.c 的
 * HTTPS 客户端；两者都失败时状态为 UNAVAILABLE 而非 VALID。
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

/* ========== CRL 吊销列表 ========== */

typedef struct
{
    char   license_id[64];
    char   reason[128];
    time_t revoked_at;
} crl_entry_t;

static void crl_free_entries(void);

static struct
{
    crl_entry_t                *entries;
    size_t                      count;
    size_t                      capacity;
    time_t                      last_loaded;
    int                         crl_configured;
    int                         crl_invalid;
    char                        ocsp_url[512];
    airy_mr_revocation_status_t cached_status;
    time_t                      last_revocation_check;
    char                        cached_reason[128];
} g_revocation_ctx = {0};
/* ========== CRL 吊销检查实现 ========== */

static void crl_free_entries(void)
{
    if (g_revocation_ctx.entries)
    {
        AIRY_FREE(g_revocation_ctx.entries);
        g_revocation_ctx.entries = NULL;
    }
    g_revocation_ctx.count    = 0;
    g_revocation_ctx.capacity = 0;
}

/* shutdown 对称回收：先释放条目，再连同缓存与 OCSP 配置一并清零。
 * 仅供入口单元在 airy_mr_license_shutdown 调用；load_crl 内部仍走
 * crl_free_entries，保持既有「只换条目、不动 OCSP 配置」语义。 */
void license_crl_release(void)
{
    crl_free_entries();
    AIRY_MEMSET(&g_revocation_ctx, 0, sizeof(g_revocation_ctx));
}

static int crl_parse_line(const char *line, size_t line_len, crl_entry_t *entry)
{
    if (!line || !entry || line_len == 0)
        return AIRY_EINVAL;

    AIRY_MEMSET(entry, 0, sizeof(*entry));

    const char *p = line;
    while (*p == ' ' || *p == '\t')
        p++;

    if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0')
        return 1;

    const char *id_start = p;
    while (*p && *p != ',' && *p != '\n' && *p != '\r')
        p++;
    size_t id_len = (size_t) (p - id_start);
    if (id_len == 0 || id_len >= sizeof(entry->license_id))
        return AIRY_EINVAL;
    AIRY_MEMCPY_SAFE(entry->license_id, id_start, id_len, sizeof(entry->license_id));
    entry->license_id[id_len] = '\0';

    if (*p == ',')
    {
        p++;
        const char *reason_start = p;
        while (*p && *p != ',' && *p != '\n' && *p != '\r')
            p++;
        size_t reason_len = (size_t) (p - reason_start);
        if (reason_len > 0)
        {
            if (reason_len >= sizeof(entry->reason))
                reason_len = sizeof(entry->reason) - 1;
            AIRY_MEMCPY_SAFE(entry->reason, reason_start, reason_len, sizeof(entry->reason));
            entry->reason[reason_len] = '\0';
        }

        if (*p == ',')
        {
            p++;
            if (*p == '\0' || *p == ',')
            {
                entry->revoked_at = 0;
                return 0;
            }
            const char *digits = p;
            uint64_t    val    = 0;
            while (*p >= '0' && *p <= '9')
            {
                if (val > ((uint64_t) -1 - (uint64_t) (*p - '0')) / 10ULL)
                    return AIRY_EINVAL;
                val = val * 10ULL + (uint64_t) (*p - '0');
                p++;
            }
            if (p == digits || (*p != '\0' && *p != '\r' && *p != '\n'))
                return AIRY_EINVAL;
            entry->revoked_at = (time_t) val;
        }
    }

    return 0;
}

static void crl_mark_invalid(void)
{
    airy_mr_mutex_lock(&g_license_mutex);
    crl_free_entries();
    g_revocation_ctx.crl_configured      = 1;
    g_revocation_ctx.crl_invalid         = 1;
    g_revocation_ctx.cached_status       = AIRY_REVOCATION_UNKNOWN;
    g_revocation_ctx.last_revocation_check = 0;
    airy_mr_mutex_unlock(&g_license_mutex);
}

int airy_mr_license_load_crl(const char *crl_path)
{
    if (!crl_path || !crl_path[0])
        return AIRY_EINVAL;

    char  *raw = (char *) AIRY_MALLOC(AIRY_CRL_MAX_FILE_SIZE + 1);
    if (!raw)
    {
        crl_mark_invalid();
        return AIRY_ENOMEM;
    }
    size_t raw_len = 0;
    if (lic_store_read(crl_path, raw, AIRY_CRL_MAX_FILE_SIZE + 1, &raw_len) != 0)
    {
        AIRY_FREE(raw);
        crl_mark_invalid();
        return AIRY_EINVAL;
    }
    raw[raw_len] = '\0';

    size_t valid_count = 0;
    size_t pos         = 0;
    while (pos < raw_len)
    {
        size_t end = pos;
        while (end < raw_len && raw[end] != '\n')
            end++;
        size_t len = end - pos;
        if (len >= 512)
        {
            AIRY_FREE(raw);
            crl_mark_invalid();
            return AIRY_EINVAL;
        }
        char line[512];
        AIRY_MEMCPY(line, raw + pos, len);
        line[len] = '\0';
        crl_entry_t entry;
        int pr = crl_parse_line(line, len, &entry);
        if (pr < 0)
        {
            AIRY_FREE(raw);
            crl_mark_invalid();
            return AIRY_EINVAL;
        }
        if (pr == 0)
        {
            valid_count++;
            if (valid_count > AIRY_CRL_MAX_ENTRIES)
            {
                AIRY_FREE(raw);
                crl_mark_invalid();
                return AIRY_EINVAL;
            }
        }
        pos = end + (end < raw_len ? 1U : 0U);
    }

    crl_entry_t *new_entries = NULL;
    if (valid_count > 0)
    {
        new_entries = (crl_entry_t *) AIRY_CALLOC(valid_count, sizeof(crl_entry_t));
        if (!new_entries)
        {
            AIRY_FREE(raw);
            crl_mark_invalid();
            return AIRY_ENOMEM;
        }
        size_t entry_count = 0;
        pos                = 0;
        while (pos < raw_len && entry_count < valid_count)
        {
            size_t end = pos;
            while (end < raw_len && raw[end] != '\n')
                end++;
            size_t len = end - pos;
            char   line[512];
            AIRY_MEMCPY(line, raw + pos, len);
            line[len] = '\0';
            crl_entry_t entry;
            if (crl_parse_line(line, len, &entry) == 0)
                new_entries[entry_count++] = entry;
            pos = end + (end < raw_len ? 1U : 0U);
        }
    }
    AIRY_FREE(raw);

    airy_mr_mutex_lock(&g_license_mutex);
    crl_free_entries();
    g_revocation_ctx.entries              = new_entries;
    g_revocation_ctx.count                = valid_count;
    g_revocation_ctx.capacity             = valid_count;
    g_revocation_ctx.last_loaded          = time(NULL);
    g_revocation_ctx.crl_configured        = 1;
    g_revocation_ctx.crl_invalid           = 0;
    g_revocation_ctx.cached_status         = AIRY_REVOCATION_UNKNOWN;
    g_revocation_ctx.last_revocation_check = 0;
    g_revocation_ctx.cached_reason[0]      = '\0';
    airy_mr_mutex_unlock(&g_license_mutex);
    return 0;
}

int airy_mr_license_set_ocsp_url(const char *ocsp_url)
{
    if (!ocsp_url)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(&g_license_mutex);

    snprintf(g_revocation_ctx.ocsp_url, sizeof(g_revocation_ctx.ocsp_url), "%s", ocsp_url);
    g_revocation_ctx.cached_status          = AIRY_REVOCATION_UNKNOWN;
    g_revocation_ctx.last_revocation_check  = 0;
    g_revocation_ctx.cached_reason[0]       = '\0';

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

static int check_crl_revocation(const char *license_id)
{
    if (!g_revocation_ctx.entries || g_revocation_ctx.count == 0)
        return 0;

    for (size_t i = 0; i < g_revocation_ctx.count; i++)
    {
        if (strcmp(g_revocation_ctx.entries[i].license_id, license_id) == 0)
        {
            return 1;
        }
    }
    return 0;
}

int airy_mr_license_check_revocation(airy_mr_revocation_result_t *result)
{
    if (!result)
        return AIRY_EINVAL;

    AIRY_MEMSET(result, 0, sizeof(*result));
    result->status = AIRY_REVOCATION_UNKNOWN;

    if (!g_license_initialized || !g_license_status.valid)
    {
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return 0;
    }

    airy_mr_mutex_lock(&g_license_mutex);

    time_t now = time(NULL);
    if ((g_revocation_ctx.cached_status == AIRY_REVOCATION_VALID ||
         g_revocation_ctx.cached_status == AIRY_REVOCATION_REVOKED) &&
        g_revocation_ctx.last_revocation_check <= now &&
        (now - g_revocation_ctx.last_revocation_check) < AIRY_REVOCATION_CHECK_INTERVAL_SEC)
    {
        result->status       = g_revocation_ctx.cached_status;
        result->last_checked = g_revocation_ctx.last_revocation_check;
        AIRY_STRNCPY_TERM(result->revocation_reason, g_revocation_ctx.cached_reason,
                          sizeof(result->revocation_reason));
        result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
        airy_mr_mutex_unlock(&g_license_mutex);
        return 0;
    }

    if (g_revocation_ctx.crl_invalid)
    {
        result->status       = AIRY_REVOCATION_UNAVAILABLE;
        result->last_checked = now;
        AIRY_STRNCPY_TERM(result->revocation_reason, "invalid CRL", sizeof(result->revocation_reason));
        result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
        airy_mr_mutex_unlock(&g_license_mutex);
        return 0;
    }

    int crl_revoked = check_crl_revocation(g_license_status.license_id);
    if (crl_revoked > 0)
    {
        result->status       = AIRY_REVOCATION_REVOKED;
        result->last_checked = now;
        for (size_t i = 0; i < g_revocation_ctx.count; i++)
        {
            if (strcmp(g_revocation_ctx.entries[i].license_id, g_license_status.license_id) == 0)
            {
                AIRY_STRNCPY_TERM(result->revocation_reason, g_revocation_ctx.entries[i].reason,
                                  sizeof(result->revocation_reason));
                result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
                break;
            }
        }
    }
    else if (g_revocation_ctx.ocsp_url[0] != '\0')
    {
        result->last_checked = now;
        if (lic_ocsp_check(g_license_status.license_id, g_revocation_ctx.ocsp_url, result, now) < 0)
        {
            result->status = AIRY_REVOCATION_UNAVAILABLE;
            if (result->revocation_reason[0] == '\0')
                AIRY_STRNCPY_TERM(result->revocation_reason, "revocation endpoint unavailable",
                                  sizeof(result->revocation_reason));
            result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
        }
    }
    else
    {
        result->status       = AIRY_REVOCATION_VALID;
        result->last_checked = now;
    }

    if (result->status == AIRY_REVOCATION_VALID || result->status == AIRY_REVOCATION_REVOKED)
    {
        g_revocation_ctx.cached_status         = result->status;
        g_revocation_ctx.last_revocation_check = now;
        AIRY_STRNCPY_TERM(g_revocation_ctx.cached_reason, result->revocation_reason,
                          sizeof(g_revocation_ctx.cached_reason));
        g_revocation_ctx.cached_reason[sizeof(g_revocation_ctx.cached_reason) - 1] = '\0';
    }

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

int airy_mr_license_is_revoked(void)
{
    /* 吊销校验只约束已签名授权书：未授权/试用态没有可吊销的许可实体，
     * 其使用边界由试用期限与写入配额约束，不得误判为已吊销。 */
    if (!g_license_initialized || !g_license_status.valid)
        return 0;
    airy_mr_revocation_result_t result;
    if (airy_mr_license_check_revocation(&result) != 0)
        return 1;
    return (result.status == AIRY_REVOCATION_VALID) ? 0 : 1;
}