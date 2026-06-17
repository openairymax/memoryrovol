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
 *   AGENTOS_LOG_LEVEL_ERROR = 1  （最高优先级，始终输出）
 *   AGENTOS_LOG_LEVEL_WARN  = 2
 *   AGENTOS_LOG_LEVEL_INFO  = 3  （默认级别）
 *   AGENTOS_LOG_LEVEL_DEBUG = 4  （最低优先级，仅调试）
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

/* 日志级别定义 — 与 AgentRT 标准对齐（ERROR=1 最重要，DEBUG=4 最详细） */
#define AGENTOS_LOG_LEVEL_ERROR 1
#define AGENTOS_LOG_LEVEL_WARN  2
#define AGENTOS_LOG_LEVEL_INFO  3
#define AGENTOS_LOG_LEVEL_DEBUG 4

/* 最小日志级别过滤（默认 INFO，即输出 ERROR/WARN/INFO，过滤 DEBUG） */
static int g_min_log_level = AGENTOS_LOG_LEVEL_INFO;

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
    case AGENTOS_LOG_LEVEL_DEBUG: return "DEBUG";
    case AGENTOS_LOG_LEVEL_INFO:  return "INFO";
    case AGENTOS_LOG_LEVEL_WARN:  return "WARN";
    case AGENTOS_LOG_LEVEL_ERROR: return "ERROR";
    default:                       return "NONE";
    }
}

/**
 * @brief 设置最小日志级别
 * @param level 最小日志级别（低于此级别的日志将被过滤）
 */
void agentos_log_set_level(int level)
{
    g_min_log_level = level;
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
void agentos_log_write(int level, const char *file, int line,
                       const char *fmt, ...)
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
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg_buf, sizeof(msg_buf), fmt, args);
    va_end(args);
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
