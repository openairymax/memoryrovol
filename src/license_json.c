/**
 * @file license_json.c
 * @brief MemoryRovol License 信封解包与已验签载荷解析
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 许可证文件采用 JSON 信封：
 *   {"payload":"<base64(payload_json)>","signature":"<base64(RSA-SHA256)>"}
 * 验签只覆盖 payload 原始字节，字段解析只读取验签后的 payload，
 * 避免在未认证文本上做关键字搜索。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z')
        return (int) (c - 'A');
    if (c >= 'a' && c <= 'z')
        return (int) (c - 'a') + 26;
    if (c >= '0' && c <= '9')
        return (int) (c - '0') + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

int lic_b64_dec(const char *src, size_t n, unsigned char *dst, size_t cap, size_t *out_len)
{
    if (!src || !dst || !out_len || n == 0 || (n % 4) != 0)
        return -1;

    size_t o = 0;
    for (size_t i = 0; i < n; i += 4)
    {
        int v[4];
        int pad = 0;
        for (int j = 0; j < 4; j++)
        {
            unsigned char c = (unsigned char) src[i + (size_t) j];
            if (c == '=')
            {
                if (j < 2 || i + 4 != n)
                    return -1;
                pad++;
                v[j] = 0;
            }
            else
            {
                if (pad > 0)
                    return -1;
                v[j] = b64_val(c);
                if (v[j] < 0)
                    return -1;
            }
        }
        if (pad > 2 || (pad == 1 && src[i + 3] != '=') || (pad == 2 && src[i + 2] != '='))
            return -1;
        int      group = (v[0] << 18) | (v[1] << 12) | (v[2] << 6) | v[3];
        int      bytes = 3 - pad;
        if (o + (size_t) bytes > cap)
            return -1;
        dst[o++] = (unsigned char) ((group >> 16) & 0xFF);
        if (bytes > 1)
            dst[o++] = (unsigned char) ((group >> 8) & 0xFF);
        if (bytes > 2)
            dst[o++] = (unsigned char) (group & 0xFF);
    }
    *out_len = o;
    return 0;
}

static void env_ws(const char **pp)
{
    while (**pp == ' ' || **pp == '\t' || **pp == '\r' || **pp == '\n')
        (*pp)++;
}

static int env_key(const char **pp, char *key, size_t cap)
{
    const char *p = *pp;
    if (*p != '"')
        return -1;
    p++;
    size_t n = 0;
    while (*p && *p != '"')
    {
        if (*p == '\\' || (unsigned char) *p < 0x20 || n + 1 >= cap)
            return -1;
        key[n++] = *p++;
    }
    if (*p != '"')
        return -1;
    key[n] = '\0';
    *pp = p + 1;
    return 0;
}

int lic_env_open(const char *content, const char **pay, size_t *pay_len, const char **sig, size_t *sig_len)
{
    if (!content || !pay || !pay_len || !sig || !sig_len)
        return -1;
    const char *p = content;
    env_ws(&p);
    if (*p != '{')
        return -1;
    p++;
    *pay     = NULL;
    *sig     = NULL;
    *pay_len = 0;
    *sig_len = 0;
    for (;;)
    {
        env_ws(&p);
        if (*p == '}')
        {
            p++;
            break;
        }
        char key[32];
        if (env_key(&p, key, sizeof(key)) != 0)
            return -1;
        env_ws(&p);
        if (*p != ':')
            return -1;
        p++;
        env_ws(&p);
        if (*p != '"')
            return -1;
        p++;
        const char *v = p;
        while (*p && *p != '"')
        {
            if (*p == '\\' || (unsigned char) *p < 0x20)
                return -1;
            p++;
        }
        if (*p != '"')
            return -1;
        size_t vlen = (size_t) (p - v);
        p++;
        if (strcmp(key, "payload") == 0)
        {
            if (*pay)
                return -1;
            *pay     = v;
            *pay_len = vlen;
        }
        else if (strcmp(key, "signature") == 0)
        {
            if (*sig)
                return -1;
            *sig     = v;
            *sig_len = vlen;
        }
        env_ws(&p);
        if (*p == ',')
        {
            p++;
            continue;
        }
        if (*p == '}')
        {
            p++;
            break;
        }
        return -1;
    }
    env_ws(&p);
    if (*p != '\0' || !*pay || !*sig || *pay_len == 0 || *sig_len == 0)
        return -1;
    return 0;
}

typedef struct
{
    char license_id[64];
    char customer[128];
    char type[32];
    long issued_at;
    long expires_at;
    int  has_id;
    int  has_customer;
    int  has_type;
    int  has_issued;
    int  has_expires;
} lic_fields_t;

static int json_str(const char **pp, char *out, size_t cap)
{
    const char *p = *pp;
    if (*p != '"')
        return -1;
    p++;
    size_t n = 0;
    while (*p && *p != '"')
    {
        unsigned char c = (unsigned char) *p++;
        if (c < 0x20)
            return -1;
        if (c == '\\')
        {
            char e = *p++;
            if (e == '"' || e == '\\' || e == '/')
                c = (unsigned char) e;
            else if (e == 'b')
                c = '\b';
            else if (e == 'f')
                c = '\f';
            else if (e == 'n')
                c = '\n';
            else if (e == 'r')
                c = '\r';
            else if (e == 't')
                c = '\t';
            else
                return -1;
        }
        if (n + 1 >= cap)
            return -1;
        out[n++] = (char) c;
    }
    if (*p != '"')
        return -1;
    out[n] = '\0';
    *pp = p + 1;
    return 0;
}

static int json_num(const char **pp, long *out, int *has)
{
    const char *p = *pp;
    const char *s = p;
    if (*p == '-')
        p++;
    if (*p < '0' || *p > '9')
        return -1;
    while (*p >= '0' && *p <= '9')
        p++;
    if (*p == '.' || *p == 'e' || *p == 'E')
        return -1;
    char  buf[32];
    size_t n = (size_t) (p - s);
    if (n >= sizeof(buf))
        return -1;
    memcpy(buf, s, n);
    buf[n] = '\0';
    char *end = NULL;
    long  v   = strtol(buf, &end, 10);
    if (!end || *end != '\0')
        return -1;
    *out = v;
    *has = 1;
    *pp  = p;
    return 0;
}

static int json_skip_value(const char **pp, char *tmp, size_t cap)
{
    env_ws(pp);
    if (**pp == '"')
        return json_str(pp, tmp, cap);
    long v  = 0;
    int  has = 0;
    return json_num(pp, &v, &has);
}

int lic_json_parse(const char *json, airy_mr_license_status_t *status)
{
    if (!json || !status)
        return -1;
    lic_fields_t f;
    memset(&f, 0, sizeof(f));
    const char *p = json;
    env_ws(&p);
    if (*p != '{')
        return -1;
    p++;
    char tmp[256];
    int  need_item = 0;
    for (;;)
    {
        env_ws(&p);
        if (*p == '}')
        {
            if (need_item)
                return -1;
            p++;
            break;
        }
        need_item = 0;
        char key[32];
        if (env_key(&p, key, sizeof(key)) != 0)
            return -1;
        env_ws(&p);
        if (*p != ':')
            return -1;
        p++;
        env_ws(&p);
        if (strcmp(key, "license_id") == 0)
        {
            if (f.has_id || json_str(&p, f.license_id, sizeof(f.license_id)) != 0)
                return -1;
            f.has_id = 1;
        }
        else if (strcmp(key, "customer") == 0)
        {
            if (f.has_customer || json_str(&p, f.customer, sizeof(f.customer)) != 0)
                return -1;
            f.has_customer = 1;
        }
        else if (strcmp(key, "type") == 0)
        {
            if (f.has_type || json_str(&p, f.type, sizeof(f.type)) != 0)
                return -1;
            f.has_type = 1;
        }
        else if (strcmp(key, "issued_at") == 0)
        {
            if (f.has_issued || json_num(&p, &f.issued_at, &f.has_issued) != 0)
                return -1;
        }
        else if (strcmp(key, "expires_at") == 0)
        {
            if (f.has_expires || json_num(&p, &f.expires_at, &f.has_expires) != 0)
                return -1;
        }
        else if (json_skip_value(&p, tmp, sizeof(tmp)) != 0)
        {
            return -1;
        }
        env_ws(&p);
        if (*p == ',')
        {
            p++;
            need_item = 1;
            continue;
        }
        if (*p == '}')
        {
            p++;
            break;
        }
        return -1;
    }
    env_ws(&p);
    if (*p != '\0' || !f.has_id || f.license_id[0] == '\0' || !f.has_type || !f.has_expires ||
        f.expires_at < 0)
        return -1;
    time_t now = time(NULL);
    if (f.has_issued && (f.issued_at < 0 || (long) now + 300 < f.issued_at))
        return -1;

    AIRY_MEMSET(status, 0, sizeof(*status));
    AIRY_STRNCPY_TERM(status->license_id, f.license_id, sizeof(status->license_id));
    status->license_id[sizeof(status->license_id) - 1] = '\0';
    AIRY_STRNCPY_TERM(status->customer, f.customer, sizeof(status->customer));
    status->customer[sizeof(status->customer) - 1] = '\0';
    status->expires_at                            = (time_t) f.expires_at;

    if (strcmp(f.type, "enterprise_plus") == 0 || strcmp(f.type, "enterprise+") == 0)
        status->level = AIRY_LICENSE_ENTERPRISE_PLUS;
    else if (strcmp(f.type, "enterprise") == 0)
        status->level = AIRY_LICENSE_ENTERPRISE;
    else if (strcmp(f.type, "pro") == 0)
        status->level = AIRY_LICENSE_PRO;
    else if (strcmp(f.type, "trial") == 0)
        status->level = AIRY_LICENSE_TRIAL;
    else
        return -1;

    switch (status->level)
    {
    case AIRY_LICENSE_TRIAL:
        status->feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE;
        break;
    case AIRY_LICENSE_PRO:
        status->feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE | AIRY_FEATURE_L3_STRUCTURE |
                                AIRY_FEATURE_FORGETTING;
        break;
    case AIRY_LICENSE_ENTERPRISE:
        status->feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE | AIRY_FEATURE_L3_STRUCTURE |
                                AIRY_FEATURE_L4_PATTERN | AIRY_FEATURE_FORGETTING | AIRY_FEATURE_ATTRACTOR |
                                AIRY_FEATURE_PERSISTENCE | AIRY_FEATURE_ASYNC;
        break;
    default:
        status->feature_flags = 0xFFFFFFFFu;
        break;
    }
    return 0;
}
