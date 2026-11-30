/**
 * @file monitoring.c
 * @brief MemoryRovol 监控与可观测性子系统 - 精简版
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 监控子系统提供四层记忆架构的全面可观测性，支持生产级 99.999% 可靠性标准。
 * 基于 monitoring_metrics 模块构建。
 */

#include "airy_rt.h"

#include "config.h"
#include "forgetting.h"
#include "layer1_raw.h"
#include "layer2_feature.h"
#include "layer3_structure.h"
#include "layer4_pattern.h"
#include "logger.h"
#include "memoryrovol.h"
#include "monitoring_metrics.h"
#include "platform.h"
#include "retrieval.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 基础库兼容性层 */
#include "memory_compat.h"
#include "string_compat.h"

/* ==================== 常量定义 ==================== */

#define MAX_METRICS 256
#define MONITORING_RETENTION_SECONDS 3600
#define DEFAULT_MONITORING_INTERVAL_MS 5000
#define HEALTH_CHECK_TIMEOUT_MS 3000
#define WARNING_HIGH_LATENCY_MS 1000
#define WARNING_ERROR_RATE_PERCENT 5.0
#define WARNING_MEMORY_USAGE_PERCENT 80.0

/* ==================== 数据结构 ==================== */

/**
 * @brief 层监控数据
 */
typedef struct layer_monitoring_data
{
    uint64_t write_count;
    uint64_t read_count;
    uint64_t delete_count;
    uint64_t total_write_bytes;
    uint64_t total_read_bytes;
    uint64_t total_write_time_ns;
    uint64_t total_read_time_ns;
    uint64_t error_count;
    uint64_t current_items;
    uint64_t max_items;
    uint64_t last_cleanup_ns;
} layer_monitoring_data_t;

/**
 * @brief 检索监控数据
 */
typedef struct retrieval_monitoring_data
{
    uint64_t query_count;
    uint64_t cache_hit_count;
    uint64_t total_query_time_ns;
    uint64_t total_recall_items;
    uint64_t rerank_count;
    uint64_t mount_count;
    uint64_t attractor_count;
    double   avg_precision;
    double   avg_recall;
} retrieval_monitoring_data_t;

/**
 * @brief 演化监控数据
 */
typedef struct evolution_monitoring_data
{
    uint64_t evolve_count;
    uint64_t pattern_mined_count;
    uint64_t rules_generated_count;
    uint64_t total_evolve_time_ns;
    uint64_t last_evolve_ns;
    uint64_t patterns_current;
    uint64_t rules_current;
    uint64_t cluster_count;
    uint64_t outlier_count;
} evolution_monitoring_data_t;

/**
 * @brief 资源监控数据
 */
typedef struct resource_monitoring_data
{
    uint64_t memory_usage_bytes;
    uint64_t disk_usage_bytes;
    uint64_t max_memory_bytes;
    uint64_t max_disk_bytes;
    uint32_t thread_count;
    uint32_t active_threads;
    uint64_t total_allocations;
    uint64_t total_deallocations;
    uint64_t open_file_handles;
} resource_monitoring_data_t;

/**
 * @brief 健康状态
 */
typedef enum
{
    HEALTH_STATUS_HEALTHY = 0,
    HEALTH_STATUS_DEGRADED,
    HEALTH_STATUS_CRITICAL,
    HEALTH_STATUS_DEAD
} health_status_t;

/**
 * @brief 监控管理器结构
 */
struct airy_mr_monitoring
{
    char                       *monitoring_id;
    metrics_collector_t        *metrics;
    layer_monitoring_data_t     layer_data[4];
    retrieval_monitoring_data_t retrieval_data;
    evolution_monitoring_data_t evolution_data;
    resource_monitoring_data_t  resource_data;
    health_status_t             health_status;
    uint64_t                    last_health_check_ns;
    uint64_t                    monitoring_interval_ms;
    airy_mr_mutex_t            *lock;
    airy_mr_observability_t    *obs;
    int                         is_running;
    int                         thread_started;
    airy_thread_t               monitoring_thread;
};
typedef struct airy_mr_monitoring airy_mr_monitoring_t;

static airy_err_t airy_mr_monitoring_stop(airy_mr_monitoring_t *monitoring);

/* ==================== 工具函数 ==================== */

static uint64_t get_timestamp_ns(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t) ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

static double calculate_health_score(const airy_mr_monitoring_t *monitoring)
{
    if (!monitoring)
        return 0.0;

    double score = 1.0;

    uint64_t total_ops    = 0;
    uint64_t total_errors = 0;
    for (int i = 0; i < 4; i++)
    {
        total_ops += monitoring->layer_data[i].write_count + monitoring->layer_data[i].read_count;
        total_errors += monitoring->layer_data[i].error_count;
    }
    if (total_ops > 0)
    {
        double error_rate = (double) total_errors / (double) total_ops;
        score -= error_rate * 0.5;
    }

    if (monitoring->resource_data.max_memory_bytes > 0)
    {
        double mem_usage =
            (double) monitoring->resource_data.memory_usage_bytes / (double) monitoring->resource_data.max_memory_bytes;
        if (mem_usage > 0.8)
        {
            score -= (mem_usage - 0.8) * 2.0;
        }
    }

    if (monitoring->retrieval_data.query_count > 0)
    {
        double avg_latency =
            (double) monitoring->retrieval_data.total_query_time_ns / (double) monitoring->retrieval_data.query_count;
        if (avg_latency > (double) WARNING_HIGH_LATENCY_MS * 1000000.0)
        {
            score -= 0.1;
        }
    }

    if (score < 0.0)
        score = 0.0;
    if (score > 1.0)
        score = 1.0;
    return score;
}

/* ==================== 监控管理器 ==================== */

airy_err_t airy_mr_monitoring_create(const char *monitoring_id, airy_mr_monitoring_t **out_monitoring)
{
    if (!monitoring_id || !out_monitoring)
        return AIRY_EINVAL;

    airy_mr_monitoring_t *monitoring = (airy_mr_monitoring_t *) AIRY_CALLOC(1, sizeof(airy_mr_monitoring_t));
    if (!monitoring)
        return AIRY_ENOMEM;

    monitoring->monitoring_id = AIRY_STRDUP(monitoring_id);
    monitoring->metrics       = monitoring_metrics_create();
    monitoring->lock          = airy_mr_mutex_create();

    if (!monitoring->monitoring_id || !monitoring->metrics || !monitoring->lock)
    {
        if (monitoring->monitoring_id)
            AIRY_FREE(monitoring->monitoring_id);
        if (monitoring->metrics)
            monitoring_metrics_destroy(monitoring->metrics);
        if (monitoring->lock)
            airy_mr_mutex_free(monitoring->lock);
        AIRY_FREE(monitoring);
        return AIRY_ENOMEM;
    }

    monitoring->monitoring_interval_ms = DEFAULT_MONITORING_INTERVAL_MS;
    monitoring->health_status          = HEALTH_STATUS_HEALTHY;
    monitoring->is_running             = 0;

    /* 初始化层数据 */
    for (int i = 0; i < 4; i++)
    {
        monitoring->layer_data[i].max_items = 1000000;
    }

    /* 初始化资源数据 */
    monitoring->resource_data.max_memory_bytes = 8ULL * 1024 * 1024 * 1024;   /* 8GB */
    monitoring->resource_data.max_disk_bytes   = 100ULL * 1024 * 1024 * 1024; /* 100GB */

    AIRY_LOG_INFO("Monitoring manager created: %s", monitoring_id);
    *out_monitoring = monitoring;
    return AIRY_SUCCESS;
}

void airy_mr_monitoring_destroy(airy_mr_monitoring_t *monitoring)
{
    if (!monitoring)
        return;

    airy_mr_monitoring_stop(monitoring);

    if (monitoring->obs)
    {
        airy_mr_observability_destroy(monitoring->obs);
    }
    if (monitoring->metrics)
    {
        monitoring_metrics_destroy(monitoring->metrics);
    }
    if (monitoring->monitoring_id)
    {
        AIRY_FREE(monitoring->monitoring_id);
    }
    if (monitoring->lock)
    {
        airy_mr_mutex_free(monitoring->lock);
    }

    AIRY_FREE(monitoring);
    AIRY_LOG_INFO("Monitoring manager destroyed");
}

static void *monitoring_thread_fn(void *arg)
{
    airy_mr_monitoring_t *monitoring = (airy_mr_monitoring_t *) arg;

    while (1)
    {
        uint64_t interval = monitoring->monitoring_interval_ms;
        uint64_t slept    = 0;

        if (interval == 0)
            interval = DEFAULT_MONITORING_INTERVAL_MS;

        /* 分片休眠，便于 stop 快速 join，避免长时间阻塞。 */
        while (slept < interval)
        {
            uint64_t step = (interval - slept) < 100 ? (interval - slept) : 100;
            airy_sleep_ms((uint32_t) step);
            slept += step;

            int running;
            airy_mr_mutex_lock(monitoring->lock);
            running = monitoring->is_running;
            airy_mr_mutex_unlock(monitoring->lock);
            if (!running)
                return NULL;
        }

        airy_mr_mutex_lock(monitoring->lock);
        monitoring->last_health_check_ns = get_timestamp_ns();
        double score = calculate_health_score(monitoring);
        monitoring->health_status    = score < 0.5   ? HEALTH_STATUS_CRITICAL
                                       : score < 0.8 ? HEALTH_STATUS_DEGRADED
                                                     : HEALTH_STATUS_HEALTHY;
        airy_mr_mutex_unlock(monitoring->lock);
    }

    return NULL;
}

airy_err_t airy_mr_monitoring_start(airy_mr_monitoring_t *monitoring)
{
    if (!monitoring)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);
    if (monitoring->is_running && monitoring->thread_started)
    {
        airy_mr_mutex_unlock(monitoring->lock);
        return AIRY_SUCCESS;
    }
    monitoring->is_running    = 1;
    monitoring->thread_started = 1;
    airy_mr_mutex_unlock(monitoring->lock);

    if (airy_thread_create(&monitoring->monitoring_thread, monitoring_thread_fn, monitoring) != 0)
    {
        airy_mr_mutex_lock(monitoring->lock);
        monitoring->is_running     = 0;
        monitoring->thread_started = 0;
        airy_mr_mutex_unlock(monitoring->lock);
        AIRY_LOG_ERROR("Monitoring thread create failed");
        return AIRY_ENOMEM;
    }

    AIRY_LOG_INFO("Monitoring started");
    return AIRY_SUCCESS;
}

static airy_err_t airy_mr_monitoring_stop(airy_mr_monitoring_t *monitoring)
{
    if (!monitoring)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);
    int started = monitoring->thread_started;
    monitoring->is_running = 0;
    airy_mr_mutex_unlock(monitoring->lock);

    if (started)
    {
        airy_thread_join(monitoring->monitoring_thread, NULL);
        airy_mr_mutex_lock(monitoring->lock);
        monitoring->thread_started = 0;
        airy_mr_mutex_unlock(monitoring->lock);
    }

    AIRY_LOG_INFO("Monitoring stopped");
    return AIRY_SUCCESS;
}

/* ==================== 数据收集 ==================== */

airy_err_t airy_mr_monitoring_record_write(airy_mr_monitoring_t *monitoring,
                                                int                   layer,
                                                uint64_t              bytes,
                                                uint64_t              duration_ns)
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    layer_monitoring_data_t *data = &monitoring->layer_data[layer];
    data->write_count++;
    data->total_write_bytes += bytes;
    data->total_write_time_ns += duration_ns;

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_read(airy_mr_monitoring_t *monitoring,
                                               int                   layer,
                                               uint64_t              bytes,
                                               uint64_t              duration_ns)
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    layer_monitoring_data_t *data = &monitoring->layer_data[layer];
    data->read_count++;
    data->total_read_bytes += bytes;
    data->total_read_time_ns += duration_ns;

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_query(airy_mr_monitoring_t *monitoring,
                                                uint64_t              duration_ns,
                                                uint64_t              recall_items,
                                                int                   cache_hit)
{
    if (!monitoring)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    retrieval_monitoring_data_t *data = &monitoring->retrieval_data;
    data->query_count++;
    data->total_query_time_ns += duration_ns;
    data->total_recall_items += recall_items;
    if (cache_hit)
    {
        data->cache_hit_count++;
    }

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_error(airy_mr_monitoring_t *monitoring,
                                                int                   layer,
                                                const char           *error_msg __attribute__((unused)))
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);
    monitoring->layer_data[layer].error_count++;
    airy_mr_mutex_unlock(monitoring->lock);

    AIRY_LOG_ERROR("Error recorded in layer %d", layer);
    return AIRY_SUCCESS;
}

/* ==================== 健康检查 ==================== */

airy_err_t airy_mr_monitoring_health_check(airy_mr_monitoring_t *monitoring, char **out_json)
{
    if (!monitoring || !out_json)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    monitoring->last_health_check_ns = get_timestamp_ns();

    /* 计算健康分数 */
    double health_score = calculate_health_score(monitoring);

    health_status_t status = HEALTH_STATUS_HEALTHY;
    if (health_score < 0.5)
    {
        status = HEALTH_STATUS_CRITICAL;
    }
    else if (health_score < 0.8)
    {
        status = HEALTH_STATUS_DEGRADED;
    }

    monitoring->health_status = status;

    char *json = (char *) AIRY_MALLOC(512);
    if (!json)
    {
        airy_mr_mutex_unlock(monitoring->lock);
        return AIRY_ENOMEM;
    }

    const char *status_str = "unknown";
    switch (status)
    {
    case HEALTH_STATUS_HEALTHY:
        status_str = "healthy";
        break;
    case HEALTH_STATUS_DEGRADED:
        status_str = "degraded";
        break;
    case HEALTH_STATUS_CRITICAL:
        status_str = "critical";
        break;
    case HEALTH_STATUS_DEAD:
        status_str = "dead";
        break;
    }

    snprintf(json,
             512,
             "{\"status\":\"%s\",\"score\":%.2f,\"timestamp\":%llu}",
             status_str,
             health_score,
             (unsigned long long) monitoring->last_health_check_ns);

    *out_json = json;
    airy_mr_mutex_unlock(monitoring->lock);

    return AIRY_SUCCESS;
}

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
