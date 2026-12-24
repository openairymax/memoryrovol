#include "error.h"
#include "memoryrovol.h"
#include "platform.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* 每个测试进程使用独立且随进程号隔离的持久化目录，避免 trial/metering
 * 状态在重复 ctest 运行或测试二进制之间相互影响。 */
static char g_test_data_dir[256];

static void test_data_clean(void)
{
    if (!g_test_data_dir[0])
        return;
    char path[320];
    snprintf(path, sizeof(path), "%s/.trial_marker", g_test_data_dir);
    unlink(path);
    snprintf(path, sizeof(path), "%s/metering.state", g_test_data_dir);
    unlink(path);
    rmdir(g_test_data_dir);
}

__attribute__((constructor)) static void test_isolate(void)
{
    const char *base = getenv("TMPDIR");
    if (!base || !base[0])
        base = "/tmp";
    snprintf(g_test_data_dir, sizeof(g_test_data_dir), "%s/memoryrovol-test-%ld", base,
             (long)getpid());
    if (mkdir(g_test_data_dir, 0700) == 0 || access(g_test_data_dir, F_OK) == 0) {
        setenv("MEMORYROVOL_DATA_DIR", g_test_data_dir, 1);
        atexit(test_data_clean);
    }
}

/* IRON-2 修复（2026-07-05）：删除 airy_mr_rule_gen_from_cluster 桩函数。
 *
 * 原桩函数直接返回 AIRY_ENOTSUP (-11)，屏蔽了 src/layer4_pattern/layer4_pattern.c
 * 中的真实实现，导致 e2e_l3_l4 T3 测试报告假错误（rc=-11）。
 * 真实实现在 airy_mr_memoryrovol 库中，测试通过 target_link_libraries 链接。
 * 删除此桩后，测试将调用真实的 rule generator（含 fallback JSON 生成路径）。
 *
 * 保留下方的平台/内存统计 stub：独立构建模式下不链接 atoms/corekern，
 * airy_sleep_ms / airy_time_monotonic_ns / airy_mr_stats_record_*
 * 需要这些实现才能通过链接。树内构建时 -Wl,--allow-multiple-definition 允许
 * 真实实现覆盖这些 stub。
 */

void airy_sleep_ms(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

uint64_t airy_time_monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

/* Memory stats stubs for standalone test builds */
void airy_mr_stats_record_alloc(size_t bytes)
{
    (void) bytes;
}

void airy_mr_stats_record_dealloc(size_t bytes)
{
    (void) bytes;
}

void airy_mr_stats_record_oom(void)
{
}
