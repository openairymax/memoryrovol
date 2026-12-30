/**
 * @file rule_seed.c
 * @brief L4 规则关键字抽取：从聚类种子正文生成 condition.keyword_presence 片段
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 无 LLM 降级路径下规则只看到记忆 ID，规则文本无法被检索期匹配。这里从
 * 种子记录正文抽取少量长词作为关键字数组，供检索期规则命中判定使用；
 * 仅保留字母数字下划线长词，保证 JSON 片段无需转义。
 */

#include "layer4_internal.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

#define KW_MAX 4
#define KW_LEN 24

static int kw_stop(const char *w, size_t n)
{
    static const char *const stop[] = {
        "this", "that", "with", "from", "have", "been", "will", "your",
        "about", "after", "before", "when", "then", "them", "they",
        "were", "into", "more", "than", "some", "such", "only", "also",
        "just", "like", "each", "other", "there", "their", "which"
    };
    if (n < 4)
        return 1;
    for (size_t i = 0; i < sizeof(stop) / sizeof(stop[0]); i++)
    {
        if (strlen(stop[i]) == n && strncmp(stop[i], w, n) == 0)
            return 1;
    }
    return 0;
}

static int kw_seen(char seen[KW_MAX][KW_LEN], size_t count, const char *w, size_t n)
{
    for (size_t i = 0; i < count; i++)
    {
        if (strlen(seen[i]) == n && strncmp(seen[i], w, n) == 0)
            return 1;
    }
    return 0;
}

static int kw_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

size_t mr_rule_keywords(const char *text, char *out, size_t cap)
{
    char   seen[KW_MAX][KW_LEN];
    size_t count = 0;
    size_t pos   = 0;

    if (!text || !out || cap < 8)
        return 0;
    out[0] = '\0';

    const char *p = text;
    while (*p && count < KW_MAX)
    {
        while (*p && !kw_char(*p))
            p++;
        const char *start = p;
        while (*p && kw_char(*p))
            p++;
        size_t n = (size_t) (p - start);
        if (n < 4 || n >= KW_LEN)
            continue;

        char low[KW_LEN];
        for (size_t i = 0; i < n; i++)
        {
            char c = start[i];
            if (c >= 'A' && c <= 'Z')
                c = (char) (c - 'A' + 'a');
            low[i] = c;
        }
        low[n] = '\0';
        if (kw_stop(low, n) || kw_seen(seen, count, low, n))
            continue;
        memcpy(seen[count], low, n + 1);
        count++;
    }

    if (count == 0)
        return 0;

    for (size_t i = 0; i < count; i++)
    {
        size_t n    = strlen(seen[i]);
        size_t need = n + 4;
        if (pos + need >= cap)
            return 0;
        out[pos++] = (i == 0) ? '[' : ',';
        out[pos++] = '"';
        memcpy(out + pos, seen[i], n);
        pos += n;
        out[pos++] = '"';
    }
    if (pos + 2 >= cap)
        return 0;
    out[pos++] = ']';
    out[pos]   = '\0';
    return count;
}
