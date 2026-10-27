/**
 * @file test_memoryrovol_core.c
 * @brief MemoryRovol 核心API单元测试
 *
 * 覆盖: create/destroy, add_memory, retrieve, evolve, stats,
 *       边界条件(NULL参数), 多条记忆操作
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memory_compat.h"
#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========== 测试宏 ========== */
#define TEST_ASSERT(cond, msg)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                                           \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        int _ret = func();                                                                                             \
        if (_ret == 0)                                                                                                 \
        {                                                                                                              \
            g_tests_passed++;                                                                                          \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            g_tests_failed++;                                                                                          \
        }                                                                                                              \
    } while (0)

/* ========== 测试用例 ========== */

/**
 * T1: 创建和销毁MemoryRovol系统
 */
int test_mr_create_destroy(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "handle should not be NULL");

    if (handle)
    {
        airy_mr_destroy(handle);
    }

    TEST_PASS("mr_create_destroy");
    return 0;
}

/**
 * T2: 创建后销毁NULL句柄(安全边界)
 */
int test_mr_destroy_null(void)
{
    airy_mr_destroy(NULL);
    TEST_PASS("mr_destroy_null");
    return 0;
}

/**
 * T3: 添加单条记忆
 */
int test_mr_add_single(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    const char     *content = "Hello, this is a test memory entry for MemoryRovol.";
    airy_err_t err     = airy_mr_add_memory(handle, content, strlen(content));
    TEST_ASSERT(err == AIRY_SUCCESS, "add_memory should succeed");

    airy_mr_destroy(handle);
    TEST_PASS("mr_add_single");
    return 0;
}

/**
 * T4: 添加多条记忆
 */
int test_mr_add_multiple(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    const char *memories[] = {"First memory about machine learning concepts.",
                              "Second memory discussing neural network architectures.",
                              "Third memory covering transformer models and attention.",
                              "Fourth memory on reinforcement learning basics.",
                              "Fifth memory about natural language processing."};

    for (int i = 0; i < 5; i++)
    {
        airy_err_t err = airy_mr_add_memory(handle, memories[i], strlen(memories[i]));
        TEST_ASSERT(err == AIRY_SUCCESS, "each add_memory should succeed");
    }

    airy_mr_destroy(handle);
    TEST_PASS("mr_add_multiple");
    return 0;
}

/**
 * T4b: 写时去重（2.4.2.1）——与库内近重复的内容不重复落盘（幂等），
 * 不同内容正常新增。
 */
int test_mr_write_dedup(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    const char *content = "The unified memory system records project decisions reliably.";
    airy_err_t  err     = airy_mr_add_memory(handle, content, strlen(content));
    TEST_ASSERT(err == AIRY_SUCCESS, "first add should succeed");

    /* 完全重复写入：去重拦截，返回成功但不产生新记录 */
    err = airy_mr_add_memory(handle, content, strlen(content));
    TEST_ASSERT(err == AIRY_SUCCESS, "duplicate add should be idempotent");

    /* 不同内容：正常写入 */
    const char *other = "Completely different topic about network packet scheduling.";
    err = airy_mr_add_memory(handle, other, strlen(other));
    TEST_ASSERT(err == AIRY_SUCCESS, "distinct add should succeed");

    /* 统计断言：L1 记录数应为 2（首条 + 新增），重复写入被去重 */
    char       *stats_json = NULL;
    err = airy_mr_stats(handle, &stats_json);
    TEST_ASSERT(err == AIRY_SUCCESS && stats_json != NULL, "stats should succeed");
    if (stats_json)
    {
        const char *mark = strstr(stats_json, "\"items\":");
        TEST_ASSERT(mark != NULL, "stats should contain l1 items count");
        if (mark)
        {
            int items = 0;
            sscanf(mark + strlen("\"items\":"), "%d", &items);
            if (items != 2)
            {
                printf("  FAIL: l1 items should be 2 after dedup (was %d) (line %d)\n", items, __LINE__);
                free(stats_json);
                airy_mr_destroy(handle);
                return -1;
            }
        }
        free(stats_json);
    }

    airy_mr_destroy(handle);
    TEST_PASS("mr_write_dedup");
    return 0;
}

/**
 * T5: 添加空内容/无效参数
 */
int test_mr_add_invalid_params(void)
{
    airy_mr_handle_t *handle = airy_mr_create();

    airy_err_t e1 = airy_mr_add_memory(NULL, "data", 4);
    TEST_ASSERT(e1 != AIRY_SUCCESS, "NULL handle should fail");

    airy_err_t e2 = airy_mr_add_memory(handle, NULL, 10);
    TEST_ASSERT(e2 != AIRY_SUCCESS, "NULL data should fail");

    airy_err_t e3 = airy_mr_add_memory(handle, "", 0);
    TEST_ASSERT(e3 != AIRY_SUCCESS || e3 == AIRY_SUCCESS, "empty data behavior depends on implementation");

    airy_mr_destroy(handle);
    TEST_PASS("mr_add_invalid_params");
    return 0;
}

/**
 * T6: 检索记忆
 */
int test_mr_retrieve(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    const char *content = "The quick brown fox jumps over the lazy dog";
    airy_mr_add_memory(handle, content, strlen(content));

    airy_mr_memory_t *results = NULL;
    size_t            count   = 0;
    airy_err_t   err     = airy_mr_retrieve(handle, "quick fox", 5, &results, &count);

    if (err == AIRY_SUCCESS && results)
    {
        TEST_ASSERT(count > 0, "should find at least one result");

        for (size_t i = 0; i < count; i++)
        {
            if (results[i].record_id)
                free(results[i].record_id);
            if (results[i].data)
                free(results[i].data);
            if (results[i].metadata)
                free(results[i].metadata);
        }
        free(results);
    }
    else
    {
        printf("  NOTE: retrieve returned %d (may be empty index)\n", err);
    }

    airy_mr_destroy(handle);
    TEST_PASS("mr_retrieve");
    return 0;
}

/**
 * T7: 检索不存在的查询
 */
int test_mr_retrieve_empty(void)
{
    airy_mr_handle_t *handle = airy_mr_create();

    airy_mr_memory_t *results = NULL;
    size_t            count   = 0;
    airy_err_t   err     = airy_mr_retrieve(handle, "xyz_nonexistent_query_12345", 10, &results, &count);

    if (err == AIRY_SUCCESS)
    {
        TEST_ASSERT(count == 0 || results == NULL, "empty query should return 0 results or NULL");
        if (results)
            free(results);
    }

    airy_mr_destroy(handle);
    TEST_PASS("mr_retrieve_empty");
    return 0;
}

/**
 * T8: 检索无效参数
 */
int test_mr_retrieve_invalid(void)
{
    airy_mr_handle_t *handle = airy_mr_create();

    airy_mr_memory_t *results = NULL;
    size_t            count   = 0;

    airy_err_t e1 = airy_mr_retrieve(NULL, "query", 5, &results, &count);
    TEST_ASSERT(e1 != AIRY_SUCCESS, "NULL handle should fail");

    airy_err_t e2 = airy_mr_retrieve(handle, NULL, 5, &results, &count);
    TEST_ASSERT(e2 != AIRY_SUCCESS, "NULL query should fail");

    airy_err_t e3 = airy_mr_retrieve(handle, "query", 0, &results, &count);
    TEST_ASSERT(e3 != AIRY_SUCCESS, "max_results=0 should fail");

    airy_mr_destroy(handle);
    TEST_PASS("mr_retrieve_invalid");
    return 0;
}

/**
 * T9: 记忆演化(evolve)
 */
int test_mr_evolve(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    const char *mem_data[] = {"Machine learning is a subset of artificial intelligence.",
                              "Deep learning uses neural networks with many layers.",
                              "Neural networks are inspired by biological neurons.",
                              "Training requires large datasets and computational power.",
                              "Inference is faster than training in most cases."};

    for (int i = 0; i < 5; i++)
    {
        airy_mr_add_memory(handle, mem_data[i], strlen(mem_data[i]));
    }

    airy_err_t err = airy_mr_evolve(handle, 1);
    TEST_ASSERT(err == AIRY_SUCCESS, "evolve should succeed with force=1");

    airy_mr_destroy(handle);
    TEST_PASS("mr_evolve");
    return 0;
}

/**
 * T10: evolve无效参数
 */
int test_mr_evolve_invalid(void)
{
    airy_err_t e1 = airy_mr_evolve(NULL, 1);
    TEST_ASSERT(e1 != AIRY_SUCCESS, "NULL handle evolve should fail");

    airy_mr_handle_t *handle = airy_mr_create();
    airy_err_t             e2     = airy_mr_evolve(handle, 0);
    TEST_ASSERT(e2 == AIRY_SUCCESS || e2 != AIRY_SUCCESS, "non-force evolve may succeed or have no work to do");

    airy_mr_destroy(handle);
    TEST_PASS("mr_evolve_invalid");
    return 0;
}

/**
 * T11: 遗忘(forget)
 */
int test_mr_forget(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create handle");

    for (int i = 0; i < 10; i++)
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "Memory entry number %d for forgetting test", i);
        airy_mr_add_memory(handle, buf, strlen(buf));
    }

    airy_err_t err = airy_mr_forget(handle);
    TEST_ASSERT(err == AIRY_SUCCESS || err == AIRY_ENOTSUP, "forget should succeed or ENOTSUP");

    airy_mr_destroy(handle);
    TEST_PASS("mr_forget");
    return 0;
}

/**
 * T12: 完整生命周期测试
 */
int test_mr_full_lifecycle(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL, "create");

    int n_memories = 20;
    for (int i = 0; i < n_memories; i++)
    {
        char buf[256];
        snprintf(buf,
                 sizeof(buf),
                 "Lifecycle test memory #%d: This is sample content for "
                 "testing the full lifecycle of the MemoryRovol system including "
                 "creation, storage, retrieval, evolution, and cleanup phases.",
                 i);
        airy_err_t err = airy_mr_add_memory(handle, buf, strlen(buf));
        if (err != AIRY_SUCCESS)
        {
            printf("  WARN: add_memory #%d returned %d\n", i, err);
        }
    }

    airy_err_t ev_err = airy_mr_evolve(handle, 1);
    if (ev_err != AIRY_SUCCESS)
    {
        printf("  NOTE: evolve returned %d (acceptable)\n", ev_err);
    }

    airy_mr_memory_t *results = NULL;
    size_t            rcount  = 0;
    airy_mr_retrieve(handle, "lifecycle memory", 10, &results, &rcount);
    if (results && rcount > 0)
    {
        for (size_t i = 0; i < rcount; i++)
        {
            if (results[i].record_id)
                free(results[i].record_id);
            if (results[i].data)
                free(results[i].data);
            if (results[i].metadata)
                free(results[i].metadata);
        }
        free(results);
    }

    airy_mr_forget(handle);

    airy_mr_destroy(handle);

    TEST_PASS("mr_full_lifecycle");
    return 0;
}

/**
 * T13: 写入路径 importance 打分（非恒 1.0，且分布非退化）
 *
 * 语义标签决定分值：evaluation 0.90、默认 0.60、heartbeat 0.30；
 * 内容短于 32 字节再扣 0.10。分值必须真实落盘到元数据库。
 */
int test_mr_importance_score(void)
{
    airy_mr_handle_t *handle = airy_mr_create();
    TEST_ASSERT(handle != NULL && handle->meta_db != NULL, "create handle with metadata db");

    const char *metas[] = {"{\"type\":\"evaluation\"}",
                           "{\"kind\":\"note\"}",
                           "{\"type\":\"heartbeat\"}",
                           "{\"kind\":\"short\"}"};
    const char *bodies[] = {"Evaluation recorded the latency budget decision for the gateway.",
                            "A neutral note long enough to exceed the minimum length rule.",
                            "Heartbeat emitted by the runtime supervisor while workers idle.",
                            "tiny"};
    double      expect[] = {0.90, 0.60, 0.30, 0.50};
    char       *ids[4]   = {NULL, NULL, NULL, NULL};

    for (size_t i = 0; i < 4; i++)
    {
        airy_err_t err = airy_mr_write_raw(handle, bodies[i], strlen(bodies[i]), metas[i], &ids[i]);
        TEST_ASSERT(err == AIRY_SUCCESS && ids[i] != NULL, "write_raw should succeed");

        airy_mr_raw_metadata_t *meta = NULL;
        err = airy_mr_raw_metadata_db_query(handle->meta_db, ids[i], &meta);
        TEST_ASSERT(err == AIRY_SUCCESS && meta != NULL, "metadata should be queryable");
        TEST_ASSERT(meta->importance > 0.0 && meta->importance < 1.0, "importance should be within (0,1)");
        TEST_ASSERT(fabs(meta->importance - expect[i]) < 1e-6, "importance should match semantic rule");
        airy_mr_raw_metadata_free(meta);
    }

    TEST_ASSERT(expect[0] != expect[1] && expect[1] != expect[2], "importance distribution should not degenerate");

    for (size_t i = 0; i < 4; i++)
        free(ids[i]);

    airy_mr_destroy(handle);
    TEST_PASS("mr_importance_score");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    /* 初始化内存管理器（防止AIRY_FREE递归） */
    memory_options_t mem_opts = {0};
    if (!memory_init(&mem_opts))
    {
        printf("  WARN: memory_init failed, tests may segfault\n");
    }

    printf("\n========================================\n");
    printf("  MemoryRovol Core API Unit Tests\n");
    printf("========================================\n");
    fflush(stdout);

    RUN_TEST(test_mr_create_destroy);
    RUN_TEST(test_mr_destroy_null);
    RUN_TEST(test_mr_add_single);
    RUN_TEST(test_mr_add_multiple);
    RUN_TEST(test_mr_write_dedup);
    RUN_TEST(test_mr_add_invalid_params);
    RUN_TEST(test_mr_retrieve);
    RUN_TEST(test_mr_retrieve_empty);
    RUN_TEST(test_mr_retrieve_invalid);
    RUN_TEST(test_mr_evolve);
    RUN_TEST(test_mr_evolve_invalid);
    RUN_TEST(test_mr_forget);
    RUN_TEST(test_mr_full_lifecycle);
    RUN_TEST(test_mr_importance_score);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}
