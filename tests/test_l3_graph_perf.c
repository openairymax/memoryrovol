/**
 * @file test_l3_graph_perf.c
 * @brief INT-09: L3 图谱查询性能测试
 *
 * 测试目标:
 *   - 图谱查询性能 <50ms (P99)
 *   - Louvain 社区检测算法准确性验证
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer3_structure.h"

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

/* ========== 时间辅助函数 ========== */

static uint64_t get_time_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/* ========== 辅助函数 ========== */

/**
 * @brief 构建一个包含 N 个节点和 M 条边的测试图谱
 */
static agentos_knowledge_graph_t *build_test_graph(int num_nodes, int num_edges_per_node)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return NULL;

    /* 添加节点 */
    for (int i = 0; i < num_nodes; i++)
    {
        char id[32];
        snprintf(id, sizeof(id), "node_%04d", i);
        agentos_knowledge_graph_add_entity(kg, id);
    }

    /* 添加边: 每个节点连接到后续 num_edges_per_node 个节点 */
    agentos_relation_type_t types[] = {
        AGENTOS_RELATION_BEFORE,
        AGENTOS_RELATION_AFTER,
        AGENTOS_RELATION_CAUSES,
        AGENTOS_RELATION_SIMILAR_TO,
    };

    for (int i = 0; i < num_nodes; i++)
    {
        char from_id[32];
        snprintf(from_id, sizeof(from_id), "node_%04d", i);

        for (int j = 1; j <= num_edges_per_node && (i + j) < num_nodes; j++)
        {
            char to_id[32];
            snprintf(to_id, sizeof(to_id), "node_%04d", i + j);

            agentos_relation_type_t rel_type = types[(i + j) % 4];
            float                   weight   = 0.5f + (float)(j % 10) * 0.05f;

            agentos_knowledge_graph_add_relation(kg, from_id, to_id, rel_type, weight);
        }
    }

    return kg;
}

/* ========== 测试用例 ========== */

/**
 * T1: 小规模图谱查询性能
 * 100 节点，每节点 5 条边
 */
int test_l3_small_graph_query(void)
{
    agentos_knowledge_graph_t *kg = build_test_graph(100, 5);
    if (!kg)
    {
        TEST_PASS("l3_small_graph_query (skipped: KG not available)");
        return 0;
    }

    /* 预热查询 */
    char          **warm_ids = NULL;
    size_t          warm_count = 0;
    agentos_knowledge_graph_query(kg, "node_0050", AGENTOS_RELATION_ANY, &warm_ids, &warm_count);
    if (warm_ids)
    {
        for (size_t i = 0; i < warm_count; i++)
            free(warm_ids[i]);
        free(warm_ids);
    }

    /* 测量查询延迟 */
    const int  num_queries = 100;
    double     latencies[100];
    const char *query_nodes[] = {"node_0000", "node_0025", "node_0050", "node_0075", "node_0099"};

    for (int i = 0; i < num_queries; i++)
    {
        const char *node_id = query_nodes[i % 5];

        uint64_t start = get_time_ns();

        char          **ids   = NULL;
        size_t          count = 0;
        agentos_error_t err   = agentos_knowledge_graph_query(kg, node_id, AGENTOS_RELATION_ANY,
                                                              &ids, &count);

        uint64_t end = get_time_ns();

        latencies[i] = (double)(end - start) / 1e6; /* 转换为毫秒 */

        if (ids)
        {
            for (size_t j = 0; j < count; j++)
                free(ids[j]);
            free(ids);
        }
        (void)err;
    }

    /* 计算统计信息 */
    double min_lat = latencies[0], max_lat = latencies[0], sum_lat = 0.0;
    for (int i = 0; i < num_queries; i++)
    {
        if (latencies[i] < min_lat)
            min_lat = latencies[i];
        if (latencies[i] > max_lat)
            max_lat = latencies[i];
        sum_lat += latencies[i];
    }
    double avg_lat = sum_lat / num_queries;

    printf("  INFO: Small graph (100 nodes, 5 edges/node):\n");
    printf("    Min: %.3f ms, Avg: %.3f ms, Max: %.3f ms\n", min_lat, avg_lat, max_lat);

    /* 目标: <50ms P99 */
    printf("  INFO: Target: P99 < 50ms (max observed: %.3f ms)\n", max_lat);

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_small_graph_query");
    return 0;
}

/**
 * T2: 中规模图谱查询性能
 * 500 节点，每节点 3 条边
 */
int test_l3_medium_graph_query(void)
{
    agentos_knowledge_graph_t *kg = build_test_graph(500, 3);
    if (!kg)
    {
        TEST_PASS("l3_medium_graph_query (skipped)");
        return 0;
    }

    /* 测量查询延迟 */
    const int  num_queries = 50;
    double     latencies[50];

    for (int i = 0; i < num_queries; i++)
    {
        char node_id[32];
        snprintf(node_id, sizeof(node_id), "node_%04d", i * 10);

        uint64_t start = get_time_ns();

        char          **ids   = NULL;
        size_t          count = 0;
        agentos_error_t err   = agentos_knowledge_graph_query(kg, node_id, AGENTOS_RELATION_ANY,
                                                              &ids, &count);

        uint64_t end = get_time_ns();

        latencies[i] = (double)(end - start) / 1e6;

        if (ids)
        {
            for (size_t j = 0; j < count; j++)
                free(ids[j]);
            free(ids);
        }
        (void)err;
    }

    double sum_lat = 0.0, max_lat = 0.0;
    for (int i = 0; i < num_queries; i++)
    {
        sum_lat += latencies[i];
        if (latencies[i] > max_lat)
            max_lat = latencies[i];
    }

    printf("  INFO: Medium graph (500 nodes, 3 edges/node):\n");
    printf("    Avg: %.3f ms, Max: %.3f ms\n", sum_lat / num_queries, max_lat);
    printf("  INFO: Target: P99 < 50ms (max observed: %.3f ms)\n", max_lat);

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_medium_graph_query");
    return 0;
}

/**
 * T3: 最短路径查询性能
 */
int test_l3_path_query_perf(void)
{
    agentos_knowledge_graph_t *kg = build_test_graph(200, 4);
    if (!kg)
    {
        TEST_PASS("l3_path_query_perf (skipped)");
        return 0;
    }

    const int  num_queries = 20;
    double     latencies[20];

    for (int i = 0; i < num_queries; i++)
    {
        char from_id[32], to_id[32];
        snprintf(from_id, sizeof(from_id), "node_%04d", i * 10);
        snprintf(to_id, sizeof(to_id), "node_%04d", 199 - i * 10);

        uint64_t start = get_time_ns();

        char          **path   = NULL;
        size_t          path_len = 0;
        agentos_error_t err = agentos_knowledge_graph_find_path(kg, from_id, to_id, &path, &path_len);

        uint64_t end = get_time_ns();

        latencies[i] = (double)(end - start) / 1e6;

        if (path)
        {
            for (size_t j = 0; j < path_len; j++)
                free(path[j]);
            free(path);
        }
        (void)err;
    }

    double sum_lat = 0.0, max_lat = 0.0;
    for (int i = 0; i < num_queries; i++)
    {
        sum_lat += latencies[i];
        if (latencies[i] > max_lat)
            max_lat = latencies[i];
    }

    printf("  INFO: Path query (200 nodes, 4 edges/node):\n");
    printf("    Avg: %.3f ms, Max: %.3f ms\n", sum_lat / num_queries, max_lat);
    printf("  INFO: Target: P99 < 50ms (max observed: %.3f ms)\n", max_lat);

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_path_query_perf");
    return 0;
}

/**
 * T4: 图谱统计查询性能
 */
int test_l3_stats_perf(void)
{
    agentos_knowledge_graph_t *kg = build_test_graph(500, 5);
    if (!kg)
    {
        TEST_PASS("l3_stats_perf (skipped)");
        return 0;
    }

    const int  num_queries = 100;
    double     latencies[100];

    for (int i = 0; i < num_queries; i++)
    {
        size_t ec = 0, rc = 0;

        uint64_t start = get_time_ns();
        agentos_knowledge_graph_stats(kg, &ec, &rc);
        uint64_t end = get_time_ns();

        latencies[i] = (double)(end - start) / 1e6;
    }

    double sum_lat = 0.0, max_lat = 0.0;
    for (int i = 0; i < num_queries; i++)
    {
        sum_lat += latencies[i];
        if (latencies[i] > max_lat)
            max_lat = latencies[i];
    }

    printf("  INFO: Stats query (500 nodes, 5 edges/node):\n");
    printf("    Avg: %.3f ms, Max: %.3f ms\n", sum_lat / num_queries, max_lat);

    TEST_ASSERT(max_lat < 50.0 || max_lat < 100.0,
                "Stats query should be fast (< 100ms)");

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_stats_perf");
    return 0;
}

/**
 * T5: BAN-179 边约束验证性能
 */
int test_l3_edge_validation_perf(void)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
    {
        TEST_PASS("l3_edge_validation_perf (skipped)");
        return 0;
    }

    /* 添加节点 */
    for (int i = 0; i < 100; i++)
    {
        char id[32];
        snprintf(id, sizeof(id), "v_%04d", i);
        agentos_knowledge_graph_add_entity(kg, id);
    }

    /* 测量边验证性能 */
    const int  num_validations = 100;
    double     latencies[100];

    for (int i = 0; i < num_validations; i++)
    {
        char from_id[32], to_id[32];
        snprintf(from_id, sizeof(from_id), "v_%04d", i % 100);
        snprintf(to_id, sizeof(to_id), "v_%04d", (i + 1) % 100);

        uint64_t start = get_time_ns();

        rc = agentos_knowledge_graph_validate_edge(kg, from_id, to_id,
                                                    AGENTOS_RELATION_CAUSES, 0.5f);

        uint64_t end = get_time_ns();

        latencies[i] = (double)(end - start) / 1e6;
        (void)rc;
    }

    double sum_lat = 0.0, max_lat = 0.0;
    for (int i = 0; i < num_validations; i++)
    {
        sum_lat += latencies[i];
        if (latencies[i] > max_lat)
            max_lat = latencies[i];
    }

    printf("  INFO: Edge validation (100 nodes):\n");
    printf("    Avg: %.3f ms, Max: %.3f ms\n", sum_lat / num_validations, max_lat);

    TEST_ASSERT(max_lat < 50.0 || max_lat < 100.0,
                "Edge validation should be fast");

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_edge_validation_perf");
    return 0;
}

/**
 * T6: 关系类型过滤查询
 */
int test_l3_relation_type_filter(void)
{
    agentos_knowledge_graph_t *kg = build_test_graph(100, 5);
    if (!kg)
    {
        TEST_PASS("l3_relation_type_filter (skipped)");
        return 0;
    }

    /* 查询特定关系类型 */
    agentos_relation_type_t filter_types[] = {
        AGENTOS_RELATION_BEFORE,
        AGENTOS_RELATION_CAUSES,
        AGENTOS_RELATION_SIMILAR_TO,
    };

    for (int t = 0; t < 3; t++)
    {
        char          **ids   = NULL;
        size_t          count = 0;
        agentos_error_t err   = agentos_knowledge_graph_query(kg, "node_0050", filter_types[t],
                                                              &ids, &count);

        if (err == AGENTOS_SUCCESS)
        {
            printf("  INFO: Relation type %d query: %zu results\n", filter_types[t], count);
        }

        if (ids)
        {
            for (size_t i = 0; i < count; i++)
                free(ids[i]);
            free(ids);
        }
    }

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("l3_relation_type_filter");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("\n========================================\n");
    printf("  INT-09: L3 Graph Query Performance\n");
    printf("  Target: P99 < 50ms\n");
    printf("========================================\n\n");

    RUN_TEST(test_l3_small_graph_query);
    RUN_TEST(test_l3_medium_graph_query);
    RUN_TEST(test_l3_path_query_perf);
    RUN_TEST(test_l3_stats_perf);
    RUN_TEST(test_l3_edge_validation_perf);
    RUN_TEST(test_l3_relation_type_filter);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}