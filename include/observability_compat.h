/**
 * @file observability_compat.h
 * @brief MemoryRovol 可观测性兼容层（日志宏 + 指标空实现）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * MemoryRovol 独立构建（不嵌入 AgentRT 完整项目）时，外部可观测性后端
 * 不可用。本头文件提供：
 * - AIRY_LOG* 日志宏，转发到 memoryrovol 独立构建的 airy_mr_log_write()；
 * - airy_mr_observability_* 指标接口的空实现（create() 返回 NULL，
 *   调用方均已做 NULL 保护，指标静默禁用）。
 *
 * 嵌入 AgentRT 构建时由各自的完整实现/头文件覆盖（#ifndef 保护）。
 */

#ifndef AIRY_MR_OBSERVABILITY_COMPAT_H
#define AIRY_MR_OBSERVABILITY_COMPAT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 日志级别常量（syslog 风格，数值越小越重要） ==================== */
/* 与 src/logging_stub.c 保持一致 */
#ifndef AIRY_LOG_LEVEL_ERROR
#define AIRY_LOG_LEVEL_ERROR 1
#endif
#ifndef AIRY_LOG_LEVEL_WARN
#define AIRY_LOG_LEVEL_WARN 2
#endif
#ifndef AIRY_LOG_LEVEL_INFO
#define AIRY_LOG_LEVEL_INFO 3
#endif
#ifndef AIRY_LOG_LEVEL_DEBUG
#define AIRY_LOG_LEVEL_DEBUG 4
#endif

/**
 * @brief 写入日志（独立构建存根实现，见 logging_stub.c）
 * @param level 日志级别
 * @param file  源文件名（__FILE__）
 * @param line  源文件行号（__LINE__）
 * @param fmt   格式字符串
 */
void airy_mr_log_write(int level, const char *file, int line, const char *fmt, ...);

#ifndef AIRY_LOG_ERROR
#define AIRY_LOG_ERROR(fmt, ...) \
    airy_mr_log_write(AIRY_LOG_LEVEL_ERROR, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#endif
#ifndef AIRY_LOG_WARN
#define AIRY_LOG_WARN(fmt, ...) \
    airy_mr_log_write(AIRY_LOG_LEVEL_WARN, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#endif
#ifndef AIRY_LOG_INFO
#define AIRY_LOG_INFO(fmt, ...) \
    airy_mr_log_write(AIRY_LOG_LEVEL_INFO, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#endif
#ifndef AIRY_LOG_DEBUG
#define AIRY_LOG_DEBUG(fmt, ...) \
    airy_mr_log_write(AIRY_LOG_LEVEL_DEBUG, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#endif

/* ==================== 指标接口（空实现） ==================== */

/** @brief 指标收集器句柄（不透明） */
typedef struct airy_mr_observability airy_mr_observability_t;

/** @brief 指标类型 */
typedef enum {
    AIRY_METRIC_COUNTER = 0,   /**< 计数器（单调递增） */
    AIRY_METRIC_GAUGE   = 1,   /**< 仪表（可上下浮动） */
    AIRY_METRIC_HISTOGRAM = 2, /**< 直方图（耗时分布） */
} airy_mr_metric_type_t;

/** @brief 创建指标收集器（独立构建无后端，返回 NULL） */
static inline airy_mr_observability_t *airy_mr_observability_create(void)
{
    return NULL;
}

/** @brief 注册指标（空操作） */
static inline void airy_mr_observability_register_metric(
    airy_mr_observability_t *obs, const char *name,
    airy_mr_metric_type_t type, const char *desc)
{
    (void)obs;
    (void)name;
    (void)type;
    (void)desc;
}

/** @brief 计数器递增（空操作） */
static inline void airy_mr_observability_increment_counter(
    airy_mr_observability_t *obs, const char *name, double value)
{
    (void)obs;
    (void)name;
    (void)value;
}

/** @brief 记录直方图（空操作） */
static inline void airy_mr_observability_record_histogram(
    airy_mr_observability_t *obs, const char *name, double value)
{
    (void)obs;
    (void)name;
    (void)value;
}

/** @brief 销毁指标收集器（空操作） */
static inline void airy_mr_observability_destroy(airy_mr_observability_t *obs)
{
    (void)obs;
}

#ifdef __cplusplus
}
#endif

#endif /* AIRY_MR_OBSERVABILITY_COMPAT_H */
