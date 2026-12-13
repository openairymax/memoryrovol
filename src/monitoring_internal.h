/**
 * @file monitoring_internal.h
 * @brief MemoryRovol 监控子系统内部类型与跨单元契约（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.71：原 652 行 monitoring.c 按职责拆为四单元。监控数据结构、阈值常量、
 * 管理器布局与两个跨单元工具函数原型集中在本头文件；对外契约仍是
 * include/monitoring.h（本轮零改动）。
 */

#ifndef AIRY_MR_MONITORING_INTERNAL_H
#define AIRY_MR_MONITORING_INTERNAL_H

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

/* 跨单元工具（定义见 monitoring_health.c 与 monitoring.c） */
uint64_t mr_mon_now_ns(void);
double   mr_mon_score(const airy_mr_monitoring_t *monitoring);

#endif /* AIRY_MR_MONITORING_INTERNAL_H */
