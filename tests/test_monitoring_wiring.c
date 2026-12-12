/**
 * @file test_monitoring_wiring.c
 * @brief 监控数据面接线回归测试
 *
 * 覆盖 O-79 遗留缺陷：monitoring.c 的 create/start/destroy 已接入句柄
 * 生命周期，但 record_write/record_read/record_query 全仓零调用——巡检
 * 线程每轮统计的是恒为零的计数，健康分恒 1.0，缺陷在运行期不可见。
 * 本用例断言数据面确实喂数：落盘、按 id 读、检索三条路径各自计数。
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memory_compat.h"
#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                                           \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)

/* 从监控统计 JSON 中取出 "key":N 的数值；缺失返回 UINT64_MAX 便于断言失败 */
static unsigned long long field_of(const char *json, const char *key)
{
    char  pat[64];
    char *hit;

    if (!json || !key)
        return ~0ULL;
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    hit = strstr(json, pat);
    if (!hit)
        return ~0ULL;
    return strtoull(hit + strlen(pat), NULL, 10);
}

/**
 * T1: 句柄持有监控实例（创建成功才可能有数据面）
 */
int test_monitor_attached(void)
{
    airy_mr_handle_t *handle = airy_mr_create();

    CHECK(handle != NULL, "handle should not be NULL");
    CHECK(handle->monitoring != NULL, "monitoring must be attached to the handle");
    airy_mr_destroy(handle);
    return 0;
}

/**
 * T2: 三条数据面路径各自计数（写/读/查）
 */
int test_record_paths(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    char             *stats  = NULL;
    char             *data   = NULL;
    size_t            len    = 0;
    char            **ids    = NULL;
    float            *scores = NULL;
    size_t            count  = 0;

    CHECK(handle != NULL, "handle should not be NULL");
    CHECK(handle->monitoring != NULL, "monitoring must be attached to the handle");

    CHECK(airy_mr_add_memory(handle, "alpha memory entry", 19) == AIRY_SUCCESS, "add #1");
    CHECK(airy_mr_add_memory(handle, "beta memory entry", 18) == AIRY_SUCCESS, "add #2");
    CHECK(airy_mr_add_memory(handle, "gamma memory entry", 19) == AIRY_SUCCESS, "add #3");

    CHECK(airy_mr_monitoring_get_stats(handle->monitoring, &stats) == AIRY_SUCCESS, "get stats");
    CHECK(field_of(stats, "total_writes") == 3ULL, "writes must equal the three persisted records");
    free(stats);
    stats = NULL;

    CHECK(airy_mr_get_raw(handle, "missing-record-id", (void **) &data, &len) != AIRY_SUCCESS,
          "unknown id must fail");

    /* 用查询拿到的真实 id 走一遍按 id 读 */
    CHECK(airy_mr_query(handle, "alpha memory entry", 3, &ids, &scores, &count) == AIRY_SUCCESS,
          "query must succeed");
    CHECK(count > 0, "query must return at least one hit");

    CHECK(airy_mr_get_raw(handle, ids[0], (void **) &data, &len) == AIRY_SUCCESS, "read back hit");
    CHECK(data != NULL && len > 0, "read must yield payload");

    CHECK(airy_mr_monitoring_get_stats(handle->monitoring, &stats) == AIRY_SUCCESS, "get stats #2");
    CHECK(field_of(stats, "total_reads") == 1ULL, "reads must count only the successful by-id read");
    CHECK(field_of(stats, "queries") == 1ULL, "queries must count the recall call");
    CHECK(field_of(stats, "total_errors") == 1ULL, "the failed by-id read must be counted as error");
    free(stats);
    stats = NULL;

    /* 公开统计必须带监控段，否则计数再准也无人可见 */
    CHECK(airy_mr_stats(handle, &stats) == AIRY_SUCCESS, "public stats must succeed");
    CHECK(strstr(stats, "\"monitoring\"") != NULL, "public stats must carry monitoring section");
    CHECK(field_of(strstr(stats, "\"monitoring\""), "total_writes") == 3ULL,
          "monitoring writes must be visible through the public stats");

    free(stats);
    free(data);
    for (size_t i = 0; i < count; i++)
        free(ids[i]);
    free(ids);
    free(scores);
    airy_mr_destroy(handle);
    return 0;
}

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    /* 与其它用例一致：先初始化内存管理器，避免 AIRY_FREE 递归 */
    memory_options_t mem_opts = {0};
    if (!memory_init(&mem_opts))
        printf("  WARN: memory_init failed, tests may segfault\n");

    printf("\n========================================\n");
    printf("  MemoryRovol Monitoring Wiring Tests\n");
    printf("========================================\n");
    fflush(stdout);

    if (test_monitor_attached() == 0)
        g_pass++;
    else
        g_fail++;
    if (test_record_paths() == 0)
        g_pass++;
    else
        g_fail++;

    printf("\n  Results: %d/%d passed\n", g_pass, g_pass + g_fail);
    return g_fail > 0 ? 1 : 0;
}
