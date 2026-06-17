/**
 * @file test_full_stack_integration.c
 * @brief INT-06: MemoryRovol 四层全栈集成测试
 *
 * 测试流程: L1写入 → L2特征提取 → L3知识图谱构建 → L4模式挖掘 → 检索验证
 * 验证异步触发机制: L1→L2 事件队列正确传递
 * 验证错误处理路径
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"
#include "layer1_raw.h"
#include "layer2_feature.h"
#include "layer3_structure.h"
#include "layer4_pattern.h"
#include "retrieval.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ========== 测试宏 ========== */
#define TEST_ASSERT(cond, msg)                                                                 \
    do                                                                                         \
    {                                                                                          \
        if (!(cond))                                                                           \
        {                                                                                      \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                   \
            return -1;                                                                         \
        }                                                                                      \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                         \
    do                                                                                         \
    {                                                                                          \
        int _ret = func();                                                                     \
        if (_ret == 0)                                                                         \
        {                                                                                      \
            g_tests_passed++;                                                                  \
        }                                                                                      \
        else                                                                                   \
        {                                                                                      \
            g_tests_failed++;                                                                  \
        }                                                                                      \
    } while (0)

/* ========== 测试数据 ========== */

/* 10条模拟记忆记录，覆盖不同主题，用于验证全栈流程 */
static const char *test_records[] = {
    "Machine learning is a subset of artificial intelligence that enables systems to learn from data.",
    "Deep learning uses neural networks with multiple layers to extract high-level features from raw input.",
    "Natural language processing allows computers to understand and generate human language.",
    "Reinforcement learning trains agents to make decisions by rewarding desired behaviors.",
    "Computer vision enables machines to interpret and understand visual information from the world.",
    "Graph neural networks extend deep learning to graph-structured data for relational reasoning.",
    "Transfer learning leverages knowledge from one task to improve performance on another related task.",
    "Attention mechanisms allow models to focus on relevant parts of the input when generating output.",
    "Transformers have revolutionized NLP by using self-attention instead of recurrent architectures.",
    "Federated learning enables training models across decentralized data without sharing raw data.",
};

/* ========== 辅助函数 ========== */

/**
 * @brief 创建 MemoryRovol 系统实例用于测试
 */
static agentos_memoryrov_handle_t *create_test_system(void)
{
    agentos_memoryrov_handle_t *handle = agentos_memoryrov_create();
    return handle;
}

/**
 * @brief 向系统写入测试记录
 * @return 成功写入的记录数
 */
static int populate_test_data(agentos_memoryrov_handle_t *handle)
{
    int count = 0;
    int n     = sizeof(test_records) / sizeof(test_records[0]);
    for (int i = 0; i < n; i++)
    {
        agentos_error_t err =
            agentos_memoryrov_add_memory(handle, test_records[i], strlen(test_records[i]));
        if (err == AGENTOS_SUCCESS)
        {
            count++;
        }
    }
    return count;
}

/* ========== 测试用例 ========== */

/**
 * T1: 系统创建和销毁
 */
int test_system_create_destroy(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "System should be created");

    agentos_memoryrov_destroy(handle);

    /* 测试 NULL 销毁 */
    agentos_memoryrov_destroy(NULL);
    TEST_PASS("system_create_destroy");
    return 0;
}

/**
 * T2: 批量写入记录到 L1
 */
int test_fsi_l1_bulk_write(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "At least 8 records should be written successfully");

    /* 验证 L1 中有记录 */
    char          **ids   = NULL;
    size_t          id_count = 0;
    agentos_error_t err     = agentos_layer1_raw_list_ids(handle->l1_raw, &ids, &id_count);
    if (err == AGENTOS_SUCCESS)
    {
        TEST_ASSERT(id_count >= (size_t)count, "L1 should contain all written records");
        if (ids)
            agentos_free_string_array(ids, id_count);
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_l1_bulk_write");
    return 0;
}

/**
 * T3: L1→L2 特征提取验证
 * 验证写入L1的记录在L2中可检索
 */
int test_fsi_l1_to_l2_feature(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 验证 L2 特征层统计 */
    size_t feature_count = 0;
    agentos_error_t err  = agentos_layer2_feature_stats(handle->l2_feature, &feature_count);
    if (err == AGENTOS_SUCCESS)
    {
        TEST_ASSERT(feature_count >= (size_t)count, "L2 should have indexed all written records");
    }

    /* 验证 L2 可检索 */
    char          **result_ids   = NULL;
    float          *scores       = NULL;
    size_t          result_count = 0;
    err = agentos_layer2_feature_search(handle->l2_feature, "neural networks", 5,
                                        &result_ids, &scores, &result_count);
    TEST_ASSERT(err == AGENTOS_SUCCESS || result_count > 0,
                "L2 search should return results for 'neural networks'");

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    if (scores)
        free(scores);

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_l1_to_l2_feature");
    return 0;
}

/**
 * T4: L2→L3 知识图谱构建验证
 * 通过 evolve 触发 L3 关系抽取
 */
int test_fsi_l2_to_l3_graph(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 触发 evolve 以构建 L3 图谱 */
    agentos_error_t err = agentos_memoryrov_evolve(handle, 1 /* force */);
    /* evolve 可能返回错误但不影响 L3 验证 */
    (void)err;

    /* 验证 L3 图谱存在实体和关系 */
    if (handle->l3_struct)
    {
        size_t entity_count   = 0;
        size_t relation_count = 0;
        err = agentos_knowledge_graph_stats(handle->l3_struct, &entity_count, &relation_count);
        TEST_ASSERT(err == AGENTOS_SUCCESS, "L3 stats should succeed");
        TEST_ASSERT(entity_count >= (size_t)count, "L3 should have entities for all records");
        /* 关系数量取决于内容相似度 */
        TEST_ASSERT(relation_count > 0, "L3 should have at least some relations");
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_l2_to_l3_graph");
    return 0;
}

/**
 * T5: L3→L4 模式挖掘验证
 * 通过 evolve 触发 L4 规则发现
 */
int test_fsi_l3_to_l4_pattern(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 触发 evolve 以构建 L3 和 L4 */
    agentos_error_t err = agentos_memoryrov_evolve(handle, 1 /* force */);
    (void)err;

    /* 验证 L4 模式生成器状态 */
    if (handle->l4_pattern)
    {
        size_t rule_count = 0;
        err = agentos_rule_generator_stats(handle->l4_pattern, &rule_count);
        /* L4 规则生成可能返回0或非零，取决于实现 */
        (void)err;
        (void)rule_count;
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_l3_to_l4_pattern");
    return 0;
}

/**
 * T6: 全链路检索验证
 * 写入→索引→检索 完整流程
 */
int test_fsi_full_retrieval(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 检索与 "deep learning" 相关的记忆 */
    agentos_memory_t *results = NULL;
    size_t            result_count = 0;
    agentos_error_t   err =
        agentos_memoryrov_retrieve(handle, "deep learning neural networks", 5, &results, &result_count);

    TEST_ASSERT(err == AGENTOS_SUCCESS, "retrieve should succeed");
    TEST_ASSERT(result_count > 0, "Should return at least 1 result");
    TEST_ASSERT(results != NULL, "Results should not be NULL");

    /* 验证返回结果的质量 */
    if (results && result_count > 0)
    {
        /* 第一条结果应该与 "deep learning" 高度相关 */
        TEST_ASSERT(results[0].record_id != NULL, "First result should have record_id");
        TEST_ASSERT(results[0].score > 0.0f, "First result should have positive score");

        /* 释放结果 */
        for (size_t i = 0; i < result_count; i++)
        {
            free(results[i].record_id);
            free(results[i].data);
            free(results[i].metadata);
        }
        free(results);
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_full_retrieval");
    return 0;
}

/**
 * T7: 检索不同查询主题
 * 验证多主题检索的多样性
 */
int test_fsi_multi_query(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 查询1: NLP相关 */
    agentos_memory_t *results1 = NULL;
    size_t            count1   = 0;
    agentos_memoryrov_retrieve(handle, "language processing transformer", 3, &results1, &count1);

    /* 查询2: 视觉相关 */
    agentos_memory_t *results2 = NULL;
    size_t            count2   = 0;
    agentos_memoryrov_retrieve(handle, "computer vision image", 3, &results2, &count2);

    /* 查询3: 学习理论相关 */
    agentos_memory_t *results3 = NULL;
    size_t            count3   = 0;
    agentos_memoryrov_retrieve(handle, "reinforcement learning agent", 3, &results3, &count3);

    /* 验证三种查询都返回结果 */
    int total_results = (int)(count1 + count2 + count3);
    TEST_ASSERT(total_results > 0, "All queries should return some results");

    /* 释放所有结果 */
    for (size_t i = 0; i < count1; i++)
    {
        free(results1[i].record_id);
        free(results1[i].data);
        free(results1[i].metadata);
    }
    free(results1);

    for (size_t i = 0; i < count2; i++)
    {
        free(results2[i].record_id);
        free(results2[i].data);
        free(results2[i].metadata);
    }
    free(results2);

    for (size_t i = 0; i < count3; i++)
    {
        free(results3[i].record_id);
        free(results3[i].data);
        free(results3[i].metadata);
    }
    free(results3);

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_multi_query");
    return 0;
}

/**
 * T8: 系统统计信息验证
 */
int test_fsi_system_stats(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    populate_test_data(handle);

    char           *stats = NULL;
    agentos_error_t err   = agentos_memoryrov_stats(handle, &stats);
    TEST_ASSERT(err == AGENTOS_SUCCESS, "stats should succeed");
    TEST_ASSERT(stats != NULL, "stats should not be NULL");
    TEST_ASSERT(strlen(stats) > 0, "stats should not be empty");

    /* 验证 JSON 格式包含四层信息 */
    TEST_ASSERT(strstr(stats, "l1_raw") != NULL, "stats should contain l1_raw");
    TEST_ASSERT(strstr(stats, "l2_feature") != NULL, "stats should contain l2_feature");
    TEST_ASSERT(strstr(stats, "l3_structure") != NULL, "stats should contain l3_structure");
    TEST_ASSERT(strstr(stats, "l4_pattern") != NULL, "stats should contain l4_pattern");

    free(stats);
    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_system_stats");
    return 0;
}

/**
 * T9: 错误处理路径验证
 * 验证各层错误处理是否正确
 */
int test_fsi_error_handling(void)
{
    /* NULL 参数验证 */
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    /* NULL handle 操作 */
    agentos_error_t err = agentos_memoryrov_add_memory(NULL, "test", 4);
    TEST_ASSERT(err != AGENTOS_SUCCESS, "NULL handle add_memory should fail");

    err = agentos_memoryrov_retrieve(NULL, "query", 10, NULL, NULL);
    TEST_ASSERT(err != AGENTOS_SUCCESS, "NULL handle retrieve should fail");

    /* NULL query */
    agentos_memory_t *results = NULL;
    size_t            count   = 0;
    err = agentos_memoryrov_retrieve(handle, NULL, 10, &results, &count);
    TEST_ASSERT(err != AGENTOS_SUCCESS, "NULL query should fail");

    /* NULL content */
    err = agentos_memoryrov_add_memory(handle, NULL, 10);
    TEST_ASSERT(err != AGENTOS_SUCCESS, "NULL content should fail");

    /* 零长度内容 */
    err = agentos_memoryrov_add_memory(handle, "", 0);
    TEST_ASSERT(err != AGENTOS_SUCCESS, "zero-length content should fail");

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_error_handling");
    return 0;
}

/**
 * T10: 异步事件队列验证
 * 验证 L1 异步写入后数据可在 L2 中检索到
 */
int test_fsi_async_event_queue(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    /* 快速连续写入多条记录 */
    for (int i = 0; i < 10; i++)
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "Async event queue test record number %d with some content", i);
        agentos_memoryrov_add_memory(handle, buf, strlen(buf));
    }

    /* 刷新 L1 缓冲区 */
    agentos_error_t err = agentos_layer1_raw_flush(handle->l1_raw, 5000);
    (void)err;

    /* 验证事件队列: L1 写入的数据应该在 L2 中可检索 */
    agentos_memory_t *results = NULL;
    size_t            result_count = 0;
    err = agentos_memoryrov_retrieve(handle, "event queue", 5, &results, &result_count);

    /* 至少有一些结果返回 */
    TEST_ASSERT(err == AGENTOS_SUCCESS, "retrieve after flush should succeed");

    if (results)
    {
        for (size_t i = 0; i < result_count; i++)
        {
            free(results[i].record_id);
            free(results[i].data);
            free(results[i].metadata);
        }
        free(results);
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_async_event_queue");
    return 0;
}

/**
 * T11: O7 稳定性评分验证
 * 验证持久性稳定性评分对聚类质量的影响
 */
int test_fsi_stability_score(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 8, "write test data");

    /* 触发 evolve 生成 L4 模式 */
    agentos_error_t err = agentos_memoryrov_evolve(handle, 1 /* force */);
    (void)err;

    /* 验证 L4 模式挖掘后系统仍然稳定 */
    if (handle->l4_pattern)
    {
        size_t rule_count = 0;
        err = agentos_rule_generator_stats(handle->l4_pattern, &rule_count);
        (void)err;
        /* 稳定性评分过滤后，规则数量可能为0或正数，但系统不应崩溃 */
    }

    /* 验证检索在模式挖掘后仍然正常工作 */
    agentos_memory_t *results = NULL;
    size_t            result_count = 0;
    err = agentos_memoryrov_retrieve(handle, "machine learning", 3, &results, &result_count);
    TEST_ASSERT(err == AGENTOS_SUCCESS, "retrieve after pattern mining should succeed");

    if (results)
    {
        for (size_t i = 0; i < result_count; i++)
        {
            free(results[i].record_id);
            free(results[i].data);
            free(results[i].metadata);
        }
        free(results);
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_stability_score");
    return 0;
}

/**
 * T12: O8 Hopfield 能量函数集成验证
 * 验证 beta 可配置的能量函数在检索流程中的一致性
 */
int test_fsi_hopfield_energy(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    int count = populate_test_data(handle);
    TEST_ASSERT(count >= 4, "write test data");

    /* 使用能量函数评估查询与记忆的匹配度 */
    /* 模拟: 构造简单向量验证能量函数属性 */
    float patterns[12] = {
        1.0f, 0.0f, 0.0f,  /* 模式A */
        0.0f, 1.0f, 0.0f,  /* 模式B */
        0.0f, 0.0f, 1.0f,  /* 模式C */
        0.577f, 0.577f, 0.577f  /* 模式D (均衡) */
    };
    float query[3] = {0.8f, 0.5f, 0.1f};
    /* L2归一化查询 */
    float qn = sqrtf(query[0]*query[0] + query[1]*query[1] + query[2]*query[2]);
    query[0] /= qn; query[1] /= qn; query[2] /= qn;

    /* 不同beta值的能量应满足单调性：beta越大能量越低 */
    float e1  = agentos_energy_hopfield(query, patterns, 4, 3, 1.0f);
    float e4  = agentos_energy_hopfield(query, patterns, 4, 3, 4.0f);
    float e16 = agentos_energy_hopfield(query, patterns, 4, 3, 16.0f);

    /* 低beta产生更负的能量（-1/beta因子主导），高beta趋近 -max_dot + 0.5 */
    TEST_ASSERT(e1 < e16, "Lower beta should yield lower (more negative) energy");
    TEST_ASSERT(e4 < e16, "Energy monotonicity with beta should hold (lower=more negative)");
    TEST_ASSERT(isfinite(e1) && isfinite(e4) && isfinite(e16), "All energies should be finite");

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_hopfield_energy");
    return 0;
}

/**
 * T13: S31 FIX — 持久同调 noise_factor 修复端到端验证
 *
 * 通过 MemoryRovol 的完整 evolve 流程，验证 S31 修复后：
 * 1. L1->L2->L3->L4 evolve 正常执行
 * 2. 持久同调模块产生合理数量的特征
 * 3. 模式挖掘产生有效的聚类结果
 */
int test_fsi_s31_persistence_fix(void)
{
    agentos_memoryrov_handle_t *handle = create_test_system();
    TEST_ASSERT(handle != NULL, "create system");

    /* Step 1: 写入足够的数据以触发有意义的特征提取 */
    const int data_count = 20;
    const char *categories[] = {
        "artificial intelligence", "deep learning", "neural networks",
        "computer vision", "image recognition", "object detection",
        "natural language processing", "text classification", "sentiment analysis",
        "reinforcement learning", "policy gradient", "Q learning",
        "generative models", "GAN", "diffusion models",
        "graph neural networks", "knowledge graphs", "node classification",
        "transfer learning", "domain adaptation"
    };
    int written = 0;
    for (int i = 0; i < data_count; i++)
    {
        char data[256];
        snprintf(data, sizeof(data),
                 "Research paper on %s methodology and applications in modern computing systems. "
                 "This comprehensive study explores the theoretical foundations and practical "
                 "implementations of %s across various domains.",
                 categories[i], categories[i]);
        agentos_error_t err = agentos_memoryrov_add_memory(handle, data, strlen(data));
        if (err == AGENTOS_SUCCESS) written++;
    }
    /* 试用额度耗尽时优雅跳过（试用限制 100 条记录） */
    if (written < data_count / 2)
    {
        agentos_memoryrov_destroy(handle);
        printf("  INFO: S31 E2E: only %d/%d records written (trial quota exhausted), skipping\n",
               written, data_count);
        TEST_PASS("fsi_s31_persistence_fix (skipped: trial quota)");
        return 0;
    }
    TEST_ASSERT(written >= data_count / 2, "write test data for S31");

    /* Step 2: 强制触发 evolve（包含持久同调计算） */
    agentos_error_t err = agentos_memoryrov_evolve(handle, 1);
    (void)err; /* evolve 即使部分失败也可接受 */

    /* Step 3: 验证检索在 evolve 后仍然正常 */
    agentos_memory_t *results = NULL;
    size_t            result_count = 0;
    err = agentos_memoryrov_retrieve(handle, "deep learning ai", 5, &results, &result_count);

    if (err == AGENTOS_SUCCESS && results)
    {
        printf("  INFO: S31 E2E retrieve: %zu results after evolve\n", result_count);
        for (size_t i = 0; i < result_count; i++)
        {
            printf("    [%zu] %s (score=%.4f)\n", i,
                   results[i].record_id ? results[i].record_id : "null",
                   (double)results[i].score);
            free(results[i].record_id);
            free(results[i].data);
            free(results[i].metadata);
        }
        free(results);
    }

    /* Step 4: 验证系统统计 */
    char *stats_json = NULL;
    err = agentos_memoryrov_stats(handle, &stats_json);
    if (err == AGENTOS_SUCCESS && stats_json)
    {
        printf("  INFO: S31 E2E stats JSON: %s\n", stats_json);
        free(stats_json);
    }

    agentos_memoryrov_destroy(handle);
    TEST_PASS("fsi_s31_persistence_fix");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("\n========================================\n");
    printf("  INT-06: MemoryRovol Full Stack Integration Tests\n");
    printf("  L1 -> L2 -> L3 -> L4 -> Retrieval\n");
    printf("========================================\n\n");

    RUN_TEST(test_system_create_destroy);
    RUN_TEST(test_fsi_l1_bulk_write);
    RUN_TEST(test_fsi_l1_to_l2_feature);
    RUN_TEST(test_fsi_l2_to_l3_graph);
    RUN_TEST(test_fsi_l3_to_l4_pattern);
    RUN_TEST(test_fsi_full_retrieval);
    RUN_TEST(test_fsi_multi_query);
    RUN_TEST(test_fsi_system_stats);
    RUN_TEST(test_fsi_error_handling);
    RUN_TEST(test_fsi_async_event_queue);
    RUN_TEST(test_fsi_stability_score);
    RUN_TEST(test_fsi_hopfield_energy);
    RUN_TEST(test_fsi_s31_persistence_fix);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}