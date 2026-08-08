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

/* ==================== 日志宏接口 ==================== */
/*
 * AIRY_LOG_ERROR/AIRY_LOG_WARN/AIRY_LOG_INFO/AIRY_LOG_DEBUG 是函数式宏，
 * 由 observability_compat.h（独立构建）或 AgentRT observability 头文件（嵌入构建）
 * 以 #ifndef 保护定义。本头文件仅提供 LOG_* 快捷宏。
 */

/**
 * @brief 输出调试日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 *
 * 仅在调试构建中输出，生产环境不产生任何代码。
 * #ifndef 保护：嵌入 AgentRT 构建时 logging.h 已定义同名宏。
 */
#ifndef LOG_DEBUG
#ifndef NDEBUG
    #define LOG_DEBUG(fmt, ...) AIRY_LOG_DEBUG(fmt, ##__VA_ARGS__)
#else
    #define LOG_DEBUG(fmt, ...) ((void) 0)
#endif
#endif

/**
 * @brief 输出信息日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#ifndef LOG_INFO
#define LOG_INFO(fmt, ...) AIRY_LOG_INFO(fmt, ##__VA_ARGS__)
#endif

/**
 * @brief 输出警告日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#ifndef LOG_WARN
#define LOG_WARN(fmt, ...) AIRY_LOG_WARN(fmt, ##__VA_ARGS__)
#endif

/**
 * @brief 输出错误日志
 * @param fmt 格式字符串
 * @param ... 可变参数列表
 */
#ifndef LOG_ERROR
#define LOG_ERROR(fmt, ...) AIRY_LOG_ERROR(fmt, ##__VA_ARGS__)
#endif

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LOGGER_H */