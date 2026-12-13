/**
 * @file monitoring.c
 * @brief MemoryRovol 监控与可观测性子系统 - 精简版
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 监控子系统提供四层记忆架构的全面可观测性，支持生产级 99.999% 可靠性标准。
 * 基于 monitoring_metrics 模块构建。
 *
 * §45.71：原 652 行单文件按职责拆为四单元。本单元保留实例生命周期与采集线程
 * （创建/销毁/启动/停止、分片休眠的健康巡检线程）；数据采集见
 * monitoring_record.c，健康评分与健康检查见 monitoring_health.c，统计报告与
 * 阈值预警见 monitoring_stats.c。结构与阈值常量收拢在 monitoring_internal.h。
 */

#include "monitoring_internal.h"

static airy_err_t airy_mr_monitoring_stop(airy_mr_monitoring_t *monitoring);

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
        monitoring->last_health_check_ns = mr_mon_now_ns();
        double score = mr_mon_score(monitoring);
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
