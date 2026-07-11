/**
 * @file logger.h
 * @brief 日志系统接口定义（用于 MemoryRovol 模块）
 * @copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 提供统一的日志记录接口，支持不同日志级别和输出目标。
 * 日志级别值与 AgentRT 标准对齐（TERMINOLOGY.md v4.0 / logging_system.md）：
 *   ERROR=1（最高优先级）→ WARN=2 → INFO=3 → DEBUG=4（最低优先级）
 *
 * 此模块使用 corekern 模块的错误处理基础设施。
 */

#ifndef AIRY_LOGGER_H
#define AIRY_LOGGER_H

#include "error.h"

#ifdef __cplusplus
extern "C"
{
#endif

/* ==================== 日志级别定义 ==================== */

/**
 * @brief 日志级别枚举 — 与 AgentRT 标准对齐（syslog 风格，数值越小越重要）
 */
#ifndef AIRY_LOG_LEVEL_T_DEFINED
    #define AIRY_LOG_LEVEL_T_DEFINED
    typedef enum airy_mr_log_level_e
    {
        AIRY_LOG_ERROR = 1, /**< 错误信息，需要立即处理（最高优先级） */
        AIRY_LOG_WARN  = 2, /**< 警告信息，可能需要关注 */
        AIRY_LOG_INFO  = 3, /**< 一般信息，正常运行状态 */
        AIRY_LOG_DEBUG = 4  /**< 调试信息，仅开发阶段使用（最低优先级） */
    } airy_mr_log_level_t;
#endif

/* ==================== 日志宏接口 ==================== */

/**
 * @brief 输出调试日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 *
 * 仅在调试构建中输出，生产环境不产生任何代码。
 */
#ifndef NDEBUG
    #define LOG_DEBUG(fmt, ...) AIRY_LOG_DEBUG(fmt, ##__VA_ARGS__)
#else
    #define LOG_DEBUG(fmt, ...) ((void) 0)
#endif

/**
 * @brief 输出信息日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#define LOG_INFO(fmt, ...) AIRY_LOG_INFO(fmt, ##__VA_ARGS__)

/**
 * @brief 输出警告日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#define LOG_WARN(fmt, ...) AIRY_LOG_WARN(fmt, ##__VA_ARGS__)

/**
 * @brief 输出错误日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#define LOG_ERROR(fmt, ...) AIRY_LOG_ERROR(fmt, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LOGGER_H */