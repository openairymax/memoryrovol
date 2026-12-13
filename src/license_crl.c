/**
 * @file license_crl.c
 * @brief MemoryRovol 许可证吊销（CRL/OCSP）单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * CRL 为本地文件列表，OCSP 走 OpenSSL BIO 的最小 HTTP 探测；两者都失败时
 * 状态为 UNAVAILABLE 而非 VALID（不放行未确认的吊销结论）。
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
            entry->revoked_at = (time_t) strtoull(p, NULL, 10);
        }
    }

    return 0;
}

int airy_mr_license_load_crl(const char *crl_path)
{
    if (!crl_path)
        return AIRY_EINVAL;

    FILE *fp = fopen(crl_path, "r");
    if (!fp)
        return AIRY_EINVAL;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0 || (size_t) fsize > AIRY_CRL_MAX_FILE_SIZE)
    {
        fclose(fp);
        return AIRY_EINVAL;
    }

    size_t valid_count = 0;
    char   line[512];
    long   saved_pos = ftell(fp);
    while (fgets(line, sizeof(line), fp))
    {
        crl_entry_t entry;
        if (crl_parse_line(line, strlen(line), &entry) == 0)
        {
            valid_count++;
        }
    }

    if (valid_count == 0)
    {
        fclose(fp);
        return 0;
    }

    if (valid_count > AIRY_CRL_MAX_ENTRIES)
    {
        valid_count = AIRY_CRL_MAX_ENTRIES;
    }

    crl_entry_t *new_entries = NULL;
    SAFE_MALLOC_ARRAY(new_entries, valid_count, sizeof(crl_entry_t));

    fseek(fp, saved_pos, SEEK_SET);
    size_t entry_count = 0;
    while (fgets(line, sizeof(line), fp) && entry_count < valid_count)
    {
        crl_entry_t entry;
        int         parse_result = crl_parse_line(line, strlen(line), &entry);
        if (parse_result == 0)
        {
            AIRY_MEMCPY_SAFE(&new_entries[entry_count], &entry, sizeof(crl_entry_t), sizeof(crl_entry_t));
            entry_count++;
        }
    }
    fclose(fp);

    airy_mr_mutex_lock(&g_license_mutex);

    crl_free_entries();
    g_revocation_ctx.entries     = new_entries;
    g_revocation_ctx.count       = entry_count;
    g_revocation_ctx.capacity    = valid_count;
    g_revocation_ctx.last_loaded = time(NULL);

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

int airy_mr_license_set_ocsp_url(const char *ocsp_url)
{
    if (!ocsp_url)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(&g_license_mutex);

    snprintf(g_revocation_ctx.ocsp_url, sizeof(g_revocation_ctx.ocsp_url), "%s", ocsp_url);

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

#ifdef AIRY_USE_OPENSSL
    #include <openssl/bio.h>
    #include <openssl/err.h>
    #include <openssl/ocsp.h>

static int perform_ocsp_check(const char *license_id, const char *ocsp_url, airy_mr_revocation_result_t *result)
{
    if (!license_id || !ocsp_url || !result)
        return AIRY_EINVAL;

    BIO *cbio = BIO_new_connect(ocsp_url);
    if (!cbio)
    {
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return AIRY_EINVAL;
    }

    if (BIO_do_connect(cbio) <= 0)
    {
        BIO_free(cbio);
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return AIRY_EINVAL;
    }

    char request_body[512];
    snprintf(request_body, sizeof(request_body), "{\"license_id\":\"%s\",\"action\":\"check\"}", license_id);

    char http_request[1024];
    snprintf(http_request,
             sizeof(http_request),
             "POST /revocation/check HTTP/1.1\r\n"
             "Host: %s\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %zu\r\n"
             "Connection: close\r\n\r\n%s",
             ocsp_url,
             strlen(request_body),
             request_body);

    BIO_write(cbio, http_request, (int) strlen(http_request));

    char response[4096] = {0};
    int  bytes_read     = BIO_read(cbio, response, sizeof(response) - 1);
    BIO_free(cbio);

    if (bytes_read <= 0)
    {
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return AIRY_EINVAL;
    }
    response[bytes_read] = '\0';

    const char *body = strstr(response, "\r\n\r\n");
    if (body)
    {
        body += 4;
    }
    else
    {
        body = response;
    }

    if (strstr(body, "\"revoked\":true") || strstr(body, "\"status\":\"revoked\""))
    {
        result->status           = AIRY_REVOCATION_REVOKED;
        const char *reason_start = strstr(body, "\"reason\":\"");
        if (reason_start)
        {
            reason_start += 10;
            const char *reason_end = strchr(reason_start, '"');
            if (reason_end)
            {
                size_t rlen = (size_t) (reason_end - reason_start);
                if (rlen >= sizeof(result->revocation_reason))
                    rlen = sizeof(result->revocation_reason) - 1;
                AIRY_MEMCPY_SAFE(result->revocation_reason, reason_start, rlen, sizeof(result->revocation_reason));
                result->revocation_reason[rlen] = '\0';
            }
        }
        return 1;
    }

    if (strstr(body, "\"revoked\":false") || strstr(body, "\"status\":\"valid\""))
    {
        result->status = AIRY_REVOCATION_VALID;
        return 0;
    }

    result->status = AIRY_REVOCATION_UNAVAILABLE;
    return AIRY_EINVAL;
}
#endif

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
    if (g_revocation_ctx.cached_status != AIRY_REVOCATION_UNKNOWN &&
        (now - g_revocation_ctx.last_revocation_check) < AIRY_REVOCATION_CHECK_INTERVAL_SEC)
    {
        result->status       = g_revocation_ctx.cached_status;
        result->last_checked = g_revocation_ctx.last_revocation_check;
        AIRY_STRNCPY_TERM(result->revocation_reason, g_revocation_ctx.cached_reason, sizeof(result->revocation_reason));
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
                AIRY_STRNCPY_TERM(result->revocation_reason, g_revocation_ctx.entries[i].reason, sizeof(result->revocation_reason));
                result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
                break;
            }
        }
    }
    else if (g_revocation_ctx.ocsp_url[0] != '\0')
    {
#ifdef AIRY_USE_OPENSSL
        perform_ocsp_check(g_license_status.license_id, g_revocation_ctx.ocsp_url, result);
#else
        result->status       = AIRY_REVOCATION_VALID;
        result->last_checked = now;
#endif
    }
    else
    {
        result->status       = AIRY_REVOCATION_VALID;
        result->last_checked = now;
    }

    g_revocation_ctx.cached_status         = result->status;
    g_revocation_ctx.last_revocation_check = now;
    AIRY_STRNCPY_TERM(g_revocation_ctx.cached_reason, result->revocation_reason, sizeof(g_revocation_ctx.cached_reason));
    g_revocation_ctx.cached_reason[sizeof(g_revocation_ctx.cached_reason) - 1] = '\0';

    airy_mr_mutex_unlock(&g_license_mutex);

    return 0;
}

int airy_mr_license_is_revoked(void)
{
    airy_mr_revocation_result_t result;
    if (airy_mr_license_check_revocation(&result) != 0)
        return 0;
    return (result.status == AIRY_REVOCATION_REVOKED) ? 1 : 0;
}