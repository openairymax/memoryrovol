/**
 * @file l4_rank.c
 * @brief 检索期 L4 规则重排：规则关键字命中查询后按 action 提升或抑制候选
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * L4 规则此前只在 evolve 写入、introspect 计数，检索路径完全不消费。
 * 这里直接扫描规则文本中的 action / confidence / condition.keyword_presence
 * （手工界定字段，不依赖 JSON 库）：查询命中规则关键字时，命中关键字
 * 的候选按 action 调整得分并重排；解析失败或字段缺失的规则按不生效
 * 处理，不改变基础检索结果。
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include "layer1_raw.h"
#include "license.h"
#include "airy_rt.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdlib.h>
#include <string.h>

#define L4_MAX_KW 8
#define L4_KW_LEN 24

typedef struct l4_kws
{
    char   words[L4_MAX_KW][L4_KW_LEN];
    size_t n;
} l4_kws_t;

static char chr_low(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char) (c - 'A' + 'a');
    return c;
}

static int is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* 定位 `"key"` 后的值起点：跳过空白与冒号 */
static const char *find_key(const char *rule, const char *key)
{
    char   pat[64];
    size_t n = strlen(key);
    if (!rule || !key || n + 3 >= sizeof(pat))
        return NULL;
    pat[0] = '"';
    memcpy(pat + 1, key, n);
    pat[n + 1] = '"';
    pat[n + 2] = '\0';

    const char *p = rule;
    while ((p = strstr(p, pat)) != NULL)
    {
        const char *q = p + n + 2;
        while (is_space(*q))
            q++;
        if (*q == ':')
        {
            q++;
            while (is_space(*q))
                q++;
            return q;
        }
        p = q;
    }
    return NULL;
}

/* 从引号起的字符串取到输出，返回越过闭合引号的位置 */
static const char *scan_str(const char *p, char *out, size_t cap)
{
    if (!p || *p != '"')
        return NULL;
    p++;
    size_t n = 0;
    while (*p && *p != '"')
    {
        if (*p == '\\' && p[1])
            p++;
        if (n + 1 < cap)
            out[n++] = *p;
        p++;
    }
    if (*p != '"')
        return NULL;
    if (cap > 0)
        out[n] = '\0';
    return p + 1;
}

static void add_kw(l4_kws_t *k, const char *s)
{
    if (!s || !*s || k->n >= L4_MAX_KW)
        return;
    size_t i = 0;
    while (s[i] && i + 1 < L4_KW_LEN)
    {
        k->words[k->n][i] = chr_low(s[i]);
        i++;
    }
    k->words[k->n][i] = '\0';
    k->n++;
}

/* keyword_presence 既接受字符串数组，也接受以词为键的对象 */
static void parse_kws(const char *p, l4_kws_t *k)
{
    if (!p || (*p != '[' && *p != '{'))
        return;
    char close = (*p == '[') ? ']' : '}';
    p++;
    while (*p && *p != close)
    {
        if (*p == '"')
        {
            char w[L4_KW_LEN];
            const char *e = scan_str(p, w, sizeof(w));
            if (!e)
                break;
            add_kw(k, w);
            p = e;
        }
        else
        {
            p++;
        }
    }
}

static int str_has(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (n == 0 || !hay)
        return 0;
    for (const char *p = hay; *p; p++)
    {
        size_t i = 0;
        while (i < n && p[i])
        {
            if (chr_low(p[i]) != needle[i])
                break;
            i++;
        }
        if (i == n)
            return 1;
    }
    return 0;
}

static int has_kw(const char *text, const l4_kws_t *k)
{
    if (!text || k->n == 0)
        return 0;
    for (size_t i = 0; i < k->n; i++)
    {
        if (str_has(text, k->words[i]))
            return 1;
    }
    return 0;
}

static int rec_hit(airy_mr_handle_t *h, const char *id, const l4_kws_t *k)
{
    void  *data = NULL;
    size_t len  = 0;
    if (!id || airy_mr_l1_read(h->l1_raw, id, &data, &len) != AIRY_SUCCESS || !data)
        return 0;
    int hit = has_kw((const char *) data, k);
    AIRY_FREE(data);
    return hit;
}

static float rule_delta(const char *action, float conf)
{
    if (strstr(action, "prioritize"))
        return 0.15f * conf;
    if (strstr(action, "archive"))
        return -0.35f * conf;
    if (strstr(action, "consolidate") || strstr(action, "link-related"))
        return 0.05f * conf;
    return 0.0f;
}

static void apply_rule(airy_mr_handle_t *h, const char *rule, const char *query,
                       char **ids, float *scores, size_t count)
{
    char      action[48];
    l4_kws_t  kws;
    float     conf = 0.5f;

    if (!rule || !query)
        return;
    memset(&kws, 0, sizeof(kws));
    const char *ap = find_key(rule, "action");
    if (!ap || !scan_str(ap, action, sizeof(action)))
        return;
    const char *cp = find_key(rule, "confidence");
    if (cp && *cp)
    {
        double v = strtod(cp, NULL);
        if (v >= 0.0 && v <= 1.0)
            conf = (float) v;
    }
    const char *cond = find_key(rule, "condition");
    if (!cond)
        return;
    parse_kws(find_key(cond, "keyword_presence"), &kws);
    if (kws.n == 0 || !has_kw(query, &kws))
        return;

    float delta = rule_delta(action, conf);
    if (delta == 0.0f)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (!ids[i] || !rec_hit(h, ids[i], &kws))
            continue;
        float s = scores[i] + delta;
        if (s < 0.0f)
            s = 0.0f;
        if (s > 1.0f)
            s = 1.0f;
        scores[i] = s;
    }
}

static void sort_scores(char **ids, float *scores, size_t n)
{
    for (size_t i = 1; i < n; i++)
    {
        float  s  = scores[i];
        char  *id = ids[i];
        size_t j  = i;
        while (j > 0 && scores[j - 1] < s)
        {
            scores[j] = scores[j - 1];
            ids[j]    = ids[j - 1];
            j--;
        }
        scores[j] = s;
        ids[j]    = id;
    }
}

airy_err_t mr_l4_rank(airy_mr_handle_t *handle, const char *query,
                      char **ids, float *scores, size_t count)
{
    if (!handle || !query || !ids || !scores || count == 0)
        return AIRY_EINVAL;
    if (!handle->l4_rule_lock || !handle->l4_rules || handle->l4_rule_count == 0)
        return AIRY_SUCCESS;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_SUCCESS;

    char  *snap[MAX_STORED_RULES];
    size_t n = 0;

    airy_mr_mutex_lock(handle->l4_rule_lock);
    for (size_t i = 0; i < handle->l4_rule_count && n < MAX_STORED_RULES; i++)
    {
        if (!handle->l4_rules[i])
            continue;
        snap[n] = AIRY_STRDUP(handle->l4_rules[i]);
        if (snap[n])
            n++;
    }
    airy_mr_mutex_unlock(handle->l4_rule_lock);

    for (size_t i = 0; i < n; i++)
    {
        apply_rule(handle, snap[i], query, ids, scores, count);
        AIRY_FREE(snap[i]);
    }
    if (n > 0)
        sort_scores(ids, scores, count);
    return AIRY_SUCCESS;
}
