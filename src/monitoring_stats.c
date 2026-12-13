/**
 * @file monitoring_stats.c
 * @brief MemoryRovol 监控子系统：统计报告与阈值预警
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.71：从 652 行 monitoring.c 迁出的统计单元。函数体逐行搬运，未改语义与
 * JSON 字段名。
 */

#include "monitoring_internal.h"

/* ==================== 统计报告 ==================== */

airy_err_t airy_mr_monitoring_get_stats(airy_mr_monitoring_t *monitoring, char **out_stats)
{
    if (!monitoring || !out_stats)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    char *stats = (char *) AIRY_MALLOC(1024);
    if (!stats)
    {
        airy_mr_mutex_unlock(monitoring->lock);
        return AIRY_ENOMEM;
    }

    /* 汇总各层数据 */
    uint64_t total_writes = 0, total_reads = 0, total_errors = 0;
    for (int i = 0; i < 4; i++)
    {
        total_writes += monitoring->layer_data[i].write_count;
        total_reads += monitoring->layer_data[i].read_count;
        total_errors += monitoring->layer_data[i].error_count;
    }

    snprintf(stats,
             1024,
             "{\"layer_stats\":{"
             "\"total_writes\":%llu,\"total_reads\":%llu,\"total_errors\":%llu},"
             "\"retrieval_stats\":{"
             "\"queries\":%llu,\"cache_hits\":%llu,\"avg_latency_ns\":%.0f},"
             "\"resource_stats\":{"
             "\"memory_bytes\":%llu,\"disk_bytes\":%llu}}",
             (unsigned long long) total_writes,
             (unsigned long long) total_reads,
             (unsigned long long) total_errors,
             (unsigned long long) monitoring->retrieval_data.query_count,
             (unsigned long long) monitoring->retrieval_data.cache_hit_count,
             monitoring->retrieval_data.query_count > 0
                 ? (double) monitoring->retrieval_data.total_query_time_ns / monitoring->retrieval_data.query_count
                 : 0.0,
             (unsigned long long) monitoring->resource_data.memory_usage_bytes,
             (unsigned long long) monitoring->resource_data.disk_usage_bytes);

    *out_stats = stats;
    airy_mr_mutex_unlock(monitoring->lock);

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_get_layer_stats(airy_mr_monitoring_t *monitoring, int layer, char **out_stats)
{
    if (!monitoring || !out_stats || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    layer_monitoring_data_t *data = &monitoring->layer_data[layer];

    char *stats = (char *) AIRY_MALLOC(512);
    if (!stats)
    {
        airy_mr_mutex_unlock(monitoring->lock);
        return AIRY_ENOMEM;
    }

    snprintf(stats,
             512,
             "{\"writes\":%llu,\"reads\":%llu,\"errors\":%llu,"
             "\"write_bytes\":%llu,\"read_bytes\":%llu}",
             (unsigned long long) data->write_count,
             (unsigned long long) data->read_count,
             (unsigned long long) data->error_count,
             (unsigned long long) data->total_write_bytes,
             (unsigned long long) data->total_read_bytes);

    *out_stats = stats;
    airy_mr_mutex_unlock(monitoring->lock);

    return AIRY_SUCCESS;
}

/* ==================== 预警管理 ==================== */

airy_err_t airy_mr_monitoring_check_thresholds(airy_mr_monitoring_t *monitoring, char **out_warnings)
{
    if (!monitoring || !out_warnings)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    /* 检查内存使用率 */
    double memory_usage = 0.0;
    if (monitoring->resource_data.max_memory_bytes > 0)
    {
        memory_usage = (double) monitoring->resource_data.memory_usage_bytes /
                       (double) monitoring->resource_data.max_memory_bytes * 100.0;
    }

    /* 检查错误率 */
    uint64_t total_ops    = 0;
    uint64_t total_errors = 0;
    for (int i = 0; i < 4; i++)
    {
        total_ops += monitoring->layer_data[i].write_count + monitoring->layer_data[i].read_count;
        total_errors += monitoring->layer_data[i].error_count;
    }
    double error_rate = total_ops > 0 ? (double) total_errors / (double) total_ops * 100.0 : 0.0;

    /* 生成警告 */
    if (memory_usage > WARNING_MEMORY_USAGE_PERCENT || error_rate > WARNING_ERROR_RATE_PERCENT)
    {
        char *warnings = (char *) AIRY_MALLOC(512);
        if (!warnings)
        {
            airy_mr_mutex_unlock(monitoring->lock);
            return AIRY_ENOMEM;
        }

        snprintf(warnings,
                 512,
                 "{\"warnings\":["
                 "{\"type\":\"memory\",\"usage\":%.1f,\"threshold\":%.1f},"
                 "{\"type\":\"error_rate\",\"rate\":%.2f,\"threshold\":%.1f}"
                 "]}",
                 memory_usage,
                 WARNING_MEMORY_USAGE_PERCENT,
                 error_rate,
                 WARNING_ERROR_RATE_PERCENT);

        *out_warnings = warnings;
    }
    else
    {
        *out_warnings = AIRY_STRDUP("{\"warnings\":[]}");
        if (!*out_warnings)
        {
            airy_mr_mutex_unlock(monitoring->lock);
            return AIRY_ENOMEM;
        }
    }

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}
