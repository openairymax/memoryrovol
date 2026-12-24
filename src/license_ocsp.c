/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */
/**
 * @file license_ocsp.c
 * @brief MemoryRovol 吊销端点协议：严格 JSON 响应解析与 fail-closed 判定。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 响应必须为 HTTP 200、完整 JSON 对象且含布尔 revoked 字段；其余情况一律
 * 返回 UNAVAILABLE，由调用方 fail-closed，绝不把未确认结果放行为 VALID。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cjson/cJSON.h>

#define OCSP_RESP_CAP 8192


static int ocsp_http_ok(const char *resp)
{
    if (strncmp(resp, "HTTP/1.", 7) != 0)
        return -1;
    const char *sp = strchr(resp, ' ');
    if (!sp)
        return -1;
    while (*sp == ' ')
        sp++;
    if (strncmp(sp, "200", 3) != 0)
        return -1;
    return (sp[3] == ' ' || sp[3] == '\r') ? 0 : -1;
}

static void ocsp_reason(cJSON *item, airy_mr_revocation_result_t *result)
{
    if (!cJSON_IsString(item) || !item->valuestring)
        return;
    AIRY_STRNCPY_TERM(result->revocation_reason, item->valuestring,
                      sizeof(result->revocation_reason));
    result->revocation_reason[sizeof(result->revocation_reason) - 1] = '\0';
}

static int ocsp_parse_body(const char *body, airy_mr_revocation_result_t *result)
{
    cJSON *root = cJSON_Parse(body);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return -1;
    }
    cJSON *revoked = cJSON_GetObjectItemCaseSensitive(root, "revoked");
    if (!cJSON_IsBool(revoked)) {
        cJSON_Delete(root);
        result->status = AIRY_REVOCATION_UNAVAILABLE;
        return -1;
    }
    int is_rev = cJSON_IsTrue(revoked) ? 1 : 0;
    cJSON *st = cJSON_GetObjectItemCaseSensitive(root, "status");
    if (cJSON_IsString(st) && st->valuestring) {
        int status_rev = strcmp(st->valuestring, "revoked") == 0;
        int status_ok = strcmp(st->valuestring, "valid") == 0;
        if ((is_rev && !status_rev) || (!is_rev && !status_ok)) {
            cJSON_Delete(root);
            result->status = AIRY_REVOCATION_UNAVAILABLE;
            return -1;
        }
    }
    if (is_rev) {
        result->status = AIRY_REVOCATION_REVOKED;
        ocsp_reason(cJSON_GetObjectItemCaseSensitive(root, "reason"), result);
    } else {
        result->status = AIRY_REVOCATION_VALID;
    }
    cJSON_Delete(root);
    return is_rev;
}

int lic_ocsp_check(const char *license_id, const char *url,
                   airy_mr_revocation_result_t *result, time_t now)
{
    (void)now;
    if (!license_id || !url || !result)
        return -1;
    result->status = AIRY_REVOCATION_UNAVAILABLE;

    cJSON *req = cJSON_CreateObject();
    if (!req)
        return -1;
    cJSON_AddStringToObject(req, "license_id", license_id);
    cJSON_AddStringToObject(req, "action", "check");
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    if (!body || strlen(body) >= 1024) {
        cJSON_free(body);
        return -1;
    }

    char raw[OCSP_RESP_CAP];
    size_t raw_len = 0;
    int rc = lic_ocsp_post(url, body, raw, sizeof(raw), &raw_len);
    cJSON_free(body);
    if (rc != 0 || raw_len == 0)
        return -1;
    raw[raw_len < sizeof(raw) ? raw_len : sizeof(raw) - 1] = '\0';
    if (ocsp_http_ok(raw) != 0)
        return -1;
    const char *sep = strstr(raw, "\r\n\r\n");
    if (!sep)
        return -1;
    return ocsp_parse_body(sep + 4, result);
}
