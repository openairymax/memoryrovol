/**
 * @file logging_stub.c
 * @brief MemoryRovol 独立构建的日志系统最小存根实现
 * @copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 当 MemoryRovol 作为独立模块构建（不嵌入 AgentRT 完整项目）时，
 * AgentRT 的 observability 系统不可用。本模块提供最小存根实现，
 * 将日志输出重定向到 stderr。
 *
 * 日志级别值与 AgentRT 标准对齐（TERMINOLOGY.md v4.0 / logging_system.md）：
 *   AIRY_LOG_LEVEL_ERROR = 1  （最高优先级，始终输出）
 *   AIRY_LOG_LEVEL_WARN  = 2
 *   AIRY_LOG_LEVEL_INFO  = 3  （默认级别）
 *   AIRY_LOG_LEVEL_DEBUG = 4  （最低优先级，仅调试）
 *
 * 过滤语义：level <= g_min_log_level 时输出（syslog 风格，数值越小越重要）
 *
 * BAN-70 EXEMPT: 本文件是日志系统的底层实现，使用 write() 系统调用
 * 替代 fprintf/vfprintf，避免缓冲区交错问题，同时满足 BAN-70 合规要求。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* AgentRT 日志接口声明（log_level_t / log_write / log_write_va / LOG_* 宏） */
#include "logging.h"

/*
 * airy_memory.h 中 AIRY_MALLOC/AIRY_FREE 宏引用的内存统计挂钩。
 * AgentRT 仓内未提供实现（无任何调用方），memoryrovol 独立构建时
 * 提供空实现，保证链接完整。
 */
void airy_mem_stats_record_alloc(size_t bytes)
{
    (void)bytes;
}

void airy_mem_stats_record_dealloc(size_t bytes)
{
    (void)bytes;
}

/*
 * monitoring.c 声明引用的线程销毁接口。monitoring 线程当前由
 * airy_mr_monitoring_start() 以标志位方式运行（未实际创建线程），
 * 此处提供空实现保证链接完整。
 */
void airy_thread_destroy(void *thread)
{
    (void)thread;
}

/* 日志级别定义 — 与 AgentRT 标准对齐（ERROR=1 最重要，DEBUG=4 最详细） */
#define AIRY_LOG_LEVEL_ERROR 1
#define AIRY_LOG_LEVEL_WARN  2
#define AIRY_LOG_LEVEL_INFO  3
#define AIRY_LOG_LEVEL_DEBUG 4

/* 最小日志级别过滤（默认 INFO，即输出 ERROR/WARN/INFO，过滤 DEBUG） */
static int g_min_log_level = AIRY_LOG_LEVEL_INFO;

/* 线程安全：使用简单自旋锁避免日志交错 */
static volatile int g_log_lock = 0;

static void log_lock_acquire(void)
{
    while (__sync_lock_test_and_set(&g_log_lock, 1)) {
        /* spin */
    }
}

static void log_lock_release(void)
{
    __sync_lock_release(&g_log_lock);
}

static const char *level_str(int level)
{
    switch (level) {
    case AIRY_LOG_LEVEL_DEBUG: return "DEBUG";
    case AIRY_LOG_LEVEL_INFO:  return "INFO";
    case AIRY_LOG_LEVEL_WARN:  return "WARN";
    case AIRY_LOG_LEVEL_ERROR: return "ERROR";
    default:                       return "NONE";
    }
}

/**
 * @brief 设置最小日志级别
 * @param level 最小日志级别（低于此级别的日志将被过滤）
 */
void airy_mr_log_set_level(int level)
{
    g_min_log_level = level;
}

/**
 * @brief 格式化并写入日志（va_list 版本，内部共用）
 *
 * @param level 日志级别（memoryrovol syslog 风格，数值越小越重要）
 * @param file  源文件名
 * @param line  源文件行号
 * @param fmt   格式字符串
 * @param args  可变参数列表
 */
static void airy_mr_log_vwrite(int level, const char *file, int line,
                               const char *fmt, va_list args)
{
    /* 级别过滤（syslog 风格：数值越小越重要，level > min_level 时被过滤） */
    if (level > g_min_log_level) {
        return;
    }

    /* 时间戳 */
    char time_buf[32];
    time_t now = time(NULL);
    struct tm tm_buf;
    struct tm *tm = localtime_r(&now, &tm_buf);
    if (tm) {
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm);
    } else {
        time_buf[0] = '\0';
    }

    /* 格式化用户消息 */
    char msg_buf[1024];
    vsnprintf(msg_buf, sizeof(msg_buf), fmt, args);
    msg_buf[sizeof(msg_buf) - 1] = '\0';

    /* 组装完整日志行 */
    char line_buf[1280];
    int len;
    if (file && line > 0) {
        len = snprintf(line_buf, sizeof(line_buf),
                       "[%s] [%s] [%s:%d] %s\n",
                       time_buf, level_str(level), file, line, msg_buf);
    } else {
        len = snprintf(line_buf, sizeof(line_buf),
                       "[%s] [%s] %s\n",
                       time_buf, level_str(level), msg_buf);
    }

    if (len > 0 && (size_t)len < sizeof(line_buf)) {
        /* 线程安全写入 */
        log_lock_acquire();
        write(STDERR_FILENO, line_buf, (size_t)len);
        log_lock_release();
    }
}

/**
 * @brief 写入日志（独立构建存根实现）
 *
 * 使用 write() 系统调用替代 fprintf，确保：
 * 1. BAN-70 合规（不使用 printf/fprintf）
 * 2. 线程安全（单次 write 原子输出）
 * 3. 无缓冲区交错问题
 *
 * @param level 日志级别
 * @param file  源文件名
 * @param line  源文件行号
 * @param fmt   格式字符串
 * @param ...   可变参数
 */
void airy_mr_log_write(int level, const char *file, int line,
                       const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    airy_mr_log_vwrite(level, file, line, fmt, args);
    va_end(args);
}

/**
 * @brief AgentRT 日志接口（logging.h 声明）— 级别映射后转发
 *
 * agentrt 级别（DEBUG=0 最低）→ memoryrovol 级别（ERROR=1 最高）：
 *   DEBUG(0)→4  INFO(1)→3  WARN(2)→2  ERROR(3)/FATAL(4)→1
 */
void log_write(log_level_t level, const char *module, int line,
               const char *fmt, ...)
{
    int mapped = (level >= LOG_LEVEL_ERROR)
        ? AIRY_LOG_LEVEL_ERROR
        : (AIRY_LOG_LEVEL_DEBUG - (int)level);

    va_list args;
    va_start(args, fmt);
    airy_mr_log_vwrite(mapped, module, line, fmt, args);
    va_end(args);
}

void log_write_va(log_level_t level, const char *module, int line,
                  const char *fmt, va_list args)
{
    int mapped = (level >= LOG_LEVEL_ERROR)
        ? AIRY_LOG_LEVEL_ERROR
        : (AIRY_LOG_LEVEL_DEBUG - (int)level);

    airy_mr_log_vwrite(mapped, module, line, fmt, args);
}

/**
 * @brief AgentRT 统一日志接口（observability/logger.h 声明）— 级别映射后转发
 *
 * agentrt 级别（0=DEBUG 1=INFO 2=WARN 3=ERROR 4=FATAL，越大越严重）
 * → memoryrovol 级别（1=ERROR 2=WARN 3=INFO 4=DEBUG，越小越重要）：
 *   0→4  1→3  2→2  3→1  4→1
 * 使用数字字面量映射，避免与 logger.h/stub 两套 AIRY_LOG_LEVEL_* 宏
 * 值语义歧义。
 */
void airy_log_write(int level, const char *file, int line,
                    const char *fmt, ...)
{
    int mapped = (level >= 3) ? 1 : (4 - level);

    va_list args;
    va_start(args, fmt);
    airy_mr_log_vwrite(mapped, file, line, fmt, args);
    va_end(args);
}

void airy_log_write_va(int level, const char *file, int line,
                       const char *fmt, va_list args)
{
    int mapped = (level >= 3) ? 1 : (4 - level);

    airy_mr_log_vwrite(mapped, file, line, fmt, args);
}
