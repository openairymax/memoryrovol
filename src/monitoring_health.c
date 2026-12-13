/**
 * @file monitoring_health.c
 * @brief MemoryRovol 监控子系统：健康评分与健康检查
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.71：从 652 行 monitoring.c 迁出的健康单元。函数体逐行搬运，未改语义；
 * 时间戳与评分函数去 static 并改名为 mr_mon_now_ns/mr_mon_score，供采集线程
 * 与健康检查共用。
 */

#include "monitoring_internal.h"

/* ==================== 工具函数 ==================== */

uint64_t mr_mon_now_ns(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t) ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

double mr_mon_score(const airy_mr_monitoring_t *monitoring)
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

/* ==================== 健康检查 ==================== */

airy_err_t airy_mr_monitoring_health_check(airy_mr_monitoring_t *monitoring, char **out_json)
{
    if (!monitoring || !out_json)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    monitoring->last_health_check_ns = mr_mon_now_ns();

    /* 计算健康分数 */
    double health_score = mr_mon_score(monitoring);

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
