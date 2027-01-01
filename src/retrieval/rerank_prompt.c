/**
 * @file rerank_prompt.c
 * @brief 构造交叉编码器重排序 prompt：喂标题与正文摘要，id 仅作标识
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "rerank_internal.h"

#include <stdio.h>
#include <string.h>

#define RERANK_TITLE_LIMIT 120
#define RERANK_BODY_LIMIT 256
#define RERANK_ID_LIMIT 64

static size_t clip_copy(char *dst, size_t cap, const char *src, size_t limit)
{
    size_t n = 0;
    while (n < limit && n + 1 < cap && src[n]) {
        char c = src[n];
        dst[n++] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    return n;
}

static size_t clip_trim(char *dst, size_t n, int cut)
{
    if (cut) {
        while (n > 0 && ((unsigned char)dst[n - 1] & 0xC0) == 0x80)
            n--;
        if (n > 0 && ((unsigned char)dst[n - 1] & 0xC0) == 0xC0)
            n--;
    }
    while (n > 0 && dst[n - 1] == ' ')
        n--;
    dst[n] = '\0';
    return n;
}

static size_t clip_utf8(char *dst, size_t cap, const char *src, size_t limit)
{
    if (!dst || !cap)
        return 0;
    if (!src)
        src = "";
    size_t n = clip_copy(dst, cap, src, limit);
    return clip_trim(dst, n, src[n] != '\0');
}

int airy_mr_rerank_prompt(char       *out,
                          size_t      cap,
                          const char *query,
                          const char *id,
                          const char *title,
                          const char *body)
{
    char title_buf[RERANK_TITLE_LIMIT + 1];
    char body_buf[RERANK_BODY_LIMIT + 1];
    char id_buf[RERANK_ID_LIMIT + 1];
    int  n;

    if (!out || cap == 0)
        return -1;
    clip_utf8(title_buf, sizeof(title_buf), title, RERANK_TITLE_LIMIT);
    clip_utf8(body_buf, sizeof(body_buf), body, RERANK_BODY_LIMIT);
    clip_utf8(id_buf, sizeof(id_buf), id, RERANK_ID_LIMIT);
    if (!title_buf[0])
        snprintf(title_buf, sizeof(title_buf), "(untitled)");
    if (!body_buf[0])
        snprintf(body_buf, sizeof(body_buf), "(no content)");
    n = snprintf(out,
                 cap,
                 "Rate the relevance of this document to the query on a scale of 0 to 1.\n"
                 "Query: %s\n"
                 "Title: %s\n"
                 "Document ID: %s\n"
                 "Excerpt: %s\n"
                 "Respond with ONLY a single number between 0 and 1, nothing else.",
                 query ? query : "",
                 title_buf,
                 id_buf,
                 body_buf);
    if (n <= 0 || (size_t)n >= cap)
        return -1;
    return n;
}
