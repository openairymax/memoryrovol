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

/*
 * 日志宏唯一入口为 AIRY_LOG_ERROR/WARN/INFO/DEBUG，由 observability_compat.h
 * （独立构建）或 AgentRT observability 头文件（嵌入构建）以 #ifndef 保护定义。
 * 旧 LOG_* 快捷宏已收敛移除，新增调用只允许使用 AIRY_LOG_*。
 */

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LOGGER_H */