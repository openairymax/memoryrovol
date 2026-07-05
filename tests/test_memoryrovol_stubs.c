#include "error.h"
#include "memoryrovol.h"
#include "platform.h"

#include <stddef.h>
#include <time.h>
#include <unistd.h>

/* IRON-2 修复（2026-07-05）：删除 agentrt_rule_generator_from_cluster 桩函数。
 *
 * 原桩函数直接返回 AGENTRT_ENOTSUP (-11)，屏蔽了 src/layer4_pattern/layer4_pattern.c
 * 中的真实实现，导致 e2e_l3_l4 T3 测试报告假错误（rc=-11）。
 * 真实实现在 agentrt_memoryrovol 库中，测试通过 target_link_libraries 链接。
 * 删除此桩后，测试将调用真实的 rule generator（含 fallback JSON 生成路径）。
 *
 * 保留下方的平台/内存统计 stub：独立构建模式下不链接 atoms/corekern，
 * agentrt_task_sleep / agentrt_time_monotonic_ns / agentrt_mem_stats_record_*
 * 需要这些实现才能通过链接。树内构建时 -Wl,--allow-multiple-definition 允许
 * 真实实现覆盖这些 stub。
 */

void agentrt_task_sleep(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

uint64_t agentrt_time_monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

/* Memory stats stubs for standalone test builds */
void agentrt_mem_stats_record_alloc(size_t bytes)
{
    (void) bytes;
}

void agentrt_mem_stats_record_dealloc(size_t bytes)
{
    (void) bytes;
}

void agentrt_mem_stats_record_oom(void)
{
}
