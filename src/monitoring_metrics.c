/**
 * @file monitoring_metrics.c
 * @brief 监控指标管理实现 - 指标收集、更新、查询
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "monitoring_metrics.h"

#include "airy_rt.h"
#include "memory_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 有界 JSON 转义（RFC 8259）：引号、反斜杠与 0x00-0x1F 控制字符必须转义。
 * 目标缓冲固定长度，超出即截断——导出侧只求不产生非法 JSON，不求全量。
 * 历史上此处声明了一个不存在的 extern json_escape_string（树内唯一同名
 * 实现是另一种签名），独立链接因此必然留下未定义符号。 */
static void esc_json(const char *src, char *dst, size_t dst_size)
{
    static const char hex[] = "0123456789abcdef";
    size_t            w     = 0;

    if (!dst || dst_size == 0)
        return;
    for (size_t r = 0; src && src[r] != '\0' && w + 1 < dst_size; r++)
    {
        unsigned char c    = (unsigned char) src[r];
        const char   *esc  = NULL;
        char          uni[7];
        size_t        need = 0;

        switch (c)
        {
        case '"':
            esc  = "\\\"";
            need = 2;
            break;
        case '\\':
            esc  = "\\\\";
            need = 2;
            break;
        case '\b':
            esc  = "\\b";
            need = 2;
            break;
        case '\f':
            esc  = "\\f";
            need = 2;
            break;
        case '\n':
            esc  = "\\n";
            need = 2;
            break;
        case '\r':
            esc  = "\\r";
            need = 2;
            break;
        case '\t':
            esc  = "\\t";
            need = 2;
            break;
        default:
            if (c < 0x20)
            {
                uni[0] = '\\';
                uni[1] = 'u';
                uni[2] = '0';
                uni[3] = '0';
                uni[4] = hex[c >> 4];
                uni[5] = hex[c & 0x0F];
                uni[6] = '\0';
                esc    = uni;
                need   = 6;
            }
            break;
        }
        if (!esc)
        {
            dst[w++] = (char) c;
            continue;
        }
        if (w + need >= dst_size)
            break;
        AIRY_MEMCPY(dst + w, esc, need);
        w += need;
    }
    dst[w] = '\0';
}

#define MAX_METRICS 256
#define MAX_NAME_LEN 128
#define MAX_DESC_LEN 256
#define MAX_UNIT_LEN 32

typedef struct metric_entry
{
    char          name[MAX_NAME_LEN];
    char          description[MAX_DESC_LEN];
    char          unit[MAX_UNIT_LEN];
    metric_type_t type;
    double        value;
    uint64_t      update_count;
} metric_entry_t;

struct metrics_collector
{
    metric_entry_t   entries[MAX_METRICS];
    size_t           count;
    airy_mr_mutex_t *lock;
};

metrics_collector_t *monitoring_metrics_create(void)
{
    metrics_collector_t *collector = (metrics_collector_t *) AIRY_CALLOC(1, sizeof(metrics_collector_t));
    if (!collector)
        return NULL;

    collector->count = 0;
    collector->lock  = airy_mr_mutex_create();
    if (!collector->lock)
    {
        AIRY_FREE(collector);
        return NULL;
    }

    return collector;
}

void monitoring_metrics_destroy(metrics_collector_t *collector)
{
    if (!collector)
        return;
    if (collector->lock)
        airy_mr_mutex_free(collector->lock);
    AIRY_FREE(collector);
}

static airy_err_t add_metric(
    metrics_collector_t *collector, const char *name, const char *description, const char *unit, metric_type_t type)
{
    if (!collector || !name)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(collector->lock);

    if (collector->count >= MAX_METRICS)
    {
        airy_mr_mutex_unlock(collector->lock);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < collector->count; i++)
    {
        if (strcmp(collector->entries[i].name, name) == 0)
        {
            airy_mr_mutex_unlock(collector->lock);
            return AIRY_EEXIST;
        }
    }

    metric_entry_t *entry = &collector->entries[collector->count];
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    snprintf(entry->description, sizeof(entry->description), "%s", description ? description : "");
    snprintf(entry->unit, sizeof(entry->unit), "%s", unit ? unit : "");
    entry->type         = type;
    entry->value        = 0.0;
    entry->update_count = 0;
    collector->count++;

    airy_mr_mutex_unlock(collector->lock);
    return AIRY_SUCCESS;
}

airy_err_t monitoring_add_counter(metrics_collector_t *collector,
                                       const char          *name,
                                       const char          *description,
                                       const char          *unit)
{
    return add_metric(collector, name, description, unit, METRIC_COUNTER);
}

airy_err_t monitoring_add_gauge(metrics_collector_t *collector,
                                     const char          *name,
                                     const char          *description,
                                     const char          *unit)
{
    return add_metric(collector, name, description, unit, METRIC_GAUGE);
}

airy_err_t monitoring_update_metric(metrics_collector_t *collector, const char *name, double value)
{
    if (!collector || !name)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(collector->lock);

    for (size_t i = 0; i < collector->count; i++)
    {
        if (strcmp(collector->entries[i].name, name) == 0)
        {
            if (collector->entries[i].type == METRIC_COUNTER)
            {
                collector->entries[i].value += value;
            }
            else
            {
                collector->entries[i].value = value;
            }
            collector->entries[i].update_count++;
            airy_mr_mutex_unlock(collector->lock);
            return AIRY_SUCCESS;
        }
    }

    airy_mr_mutex_unlock(collector->lock);
    return AIRY_ENOENT;
}

airy_err_t monitoring_get_metric(metrics_collector_t *collector, const char *name, double *out_value)
{
    if (!collector || !name || !out_value)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(collector->lock);

    for (size_t i = 0; i < collector->count; i++)
    {
        if (strcmp(collector->entries[i].name, name) == 0)
        {
            *out_value = collector->entries[i].value;
            airy_mr_mutex_unlock(collector->lock);
            return AIRY_SUCCESS;
        }
    }

    airy_mr_mutex_unlock(collector->lock);
    return AIRY_ENOENT;
}

airy_err_t monitoring_export_metrics_json(metrics_collector_t *collector, char **out_json)
{
    if (!collector || !out_json)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(collector->lock);

    size_t buf_size = 256 + collector->count * 512;
    char  *buf      = (char *) AIRY_MALLOC(buf_size);
    if (!buf)
    {
        airy_mr_mutex_unlock(collector->lock);
        return AIRY_ENOMEM;
    }

    size_t pos     = 0;
    int    written = snprintf(buf + pos, buf_size - pos, "{\"metrics\":[");
    if (written < 0)
    {
        AIRY_FREE(buf);
        airy_mr_mutex_unlock(collector->lock);
        return AIRY_EOVERFLOW;
    }
    pos += (size_t) written;

    for (size_t i = 0; i < collector->count; i++)
    {
        metric_entry_t *e        = &collector->entries[i];
        const char     *type_str = "unknown";
        switch (e->type)
        {
        case METRIC_COUNTER:
            type_str = "counter";
            break;
        case METRIC_GAUGE:
            type_str = "gauge";
            break;
        case METRIC_HISTOGRAM:
            type_str = "histogram";
            break;
        case METRIC_SUMMARY:
            type_str = "summary";
            break;
        }
        char esc_name[MAX_NAME_LEN * 2];
        char esc_desc[MAX_DESC_LEN * 2];
        char esc_unit[MAX_UNIT_LEN * 2];
        esc_json(e->name, esc_name, sizeof(esc_name));
        esc_json(e->description, esc_desc, sizeof(esc_desc));
        esc_json(e->unit, esc_unit, sizeof(esc_unit));
        written = snprintf(
            buf + pos,
            buf_size - pos,
            "%s{\"name\":\"%s\",\"type\":\"%s\",\"value\":%.6f,\"description\":\"%s\",\"unit\":\"%s\",\"updates\":%lu}",
            i > 0 ? "," : "",
            esc_name,
            type_str,
            e->value,
            esc_desc,
            esc_unit,
            (unsigned long) e->update_count);
        if (written < 0)
        {
            AIRY_FREE(buf);
            airy_mr_mutex_unlock(collector->lock);
            return AIRY_EOVERFLOW;
        }
        pos += (size_t) written;
        if (pos >= buf_size - 64)
            break;
    }

    written = snprintf(buf + pos, buf_size - pos, "],\"count\":%zu}", collector->count);
    if (written < 0)
    {
        AIRY_FREE(buf);
        airy_mr_mutex_unlock(collector->lock);
        return AIRY_EOVERFLOW;
    }

    airy_mr_mutex_unlock(collector->lock);
    *out_json = buf;
    return AIRY_SUCCESS;
}
