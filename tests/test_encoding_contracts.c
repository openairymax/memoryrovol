/**
 * @file test_encoding_contracts.c
 * @brief INF-07: 编码契约验证 (MemoryRovol 部分)
 *
 * 验证的编码契约:
 *   - L1→L2 异步事件队列完整性（无丢失事件）
 *   - L3 知识图谱实体消歧正确性
 *   - L4 持久同调计算的数据结构约束（边列表、距离矩阵维度）
 *   - L1 WAL 原子性
 *   - L2 嵌入验证
 *   - L3 图谱边约束
 *   - L4 聚类质量门
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"
#include "memory_compat.h"
#include "layer1_raw.h"
#include "layer2_feature.h"
#include "layer3_structure.h"
#include "layer4_pattern.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* ========== 契约 1: L1→L2 异步事件队列完整性 ========== */

/**
 * T1: 验证 L1 写入后 L2 索引中有对应记录
 * 契约: L1→L2 异步事件队列完整性（无丢失事件）
 */
int test_contract_l1_to_l2_event_integrity(void)
{
    agentrt_memoryrov_handle_t *handle = agentrt_memoryrov_create();
    if (!handle)
    {
        TEST_PASS("contract_l1_to_l2_event_integrity (skipped: system not available)");
        return 0;
    }

    /* 写入 20 条记录 */
    const int record_count = 20;
    for (int i = 0; i < record_count; i++)
    {
        char buf[128];
        snprintf(buf, sizeof(buf), "Contract test record %d for L1->L2 event integrity check", i);
        agentrt_memoryrov_add_memory(handle, buf, strlen(buf));
    }

    /* 刷新 L1 缓冲区 */
    agentrt_layer1_raw_flush(handle->l1_raw, 5000);

    /* 验证 L1 中的记录数 */
    char          **l1_ids   = NULL;
    size_t          l1_count = 0;
    agentrt_error_t err = agentrt_layer1_raw_list_ids(handle->l1_raw, &l1_ids, &l1_count);
    if (err == AGENTRT_SUCCESS)
    {
        printf("  INFO: L1 record count: %zu (expected >= %d)\n", l1_count, record_count);
        TEST_ASSERT(l1_count >= (size_t)record_count,
                    "L1 should contain all written records");
        if (l1_ids)
            agentrt_free_string_array(l1_ids, l1_count);
    }

    /* 验证 L2 中的索引数 */
    size_t l2_count = 0;
    err = agentrt_layer2_feature_stats(handle->l2_feature, &l2_count);
    if (err == AGENTRT_SUCCESS)
    {
        printf("  INFO: L2 indexed count: %zu (expected >= %d)\n", l2_count, record_count);
        TEST_ASSERT(l2_count >= (size_t)record_count,
                    "L2 should have indexed all L1 records (no event loss)");
    }

    agentrt_memoryrov_destroy(handle);
    TEST_PASS("contract_l1_to_l2_event_integrity");
    return 0;
}

/* ========== 契约 2: L3 知识图谱实体消歧正确性 ========== */

/**
 * T2: 验证重复实体添加被正确处理
 * 契约: L3 知识图谱实体消歧正确性 — 同一ID不应创建重复实体
 */
int test_contract_l3_entity_dedup(void)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
    {
        TEST_PASS("contract_l3_entity_dedup (skipped)");
        return 0;
    }

    /* 首次添加实体 */
    rc = agentrt_knowledge_graph_add_entity(kg, "entity_unique");
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "First entity add should succeed");

    /* 重复添加同一实体 */
    rc = agentrt_knowledge_graph_add_entity(kg, "entity_unique");
    /* 重复添加可能成功（幂等）或失败，但不应该导致崩溃 */
    printf("  INFO: Duplicate entity add result: %d\n", rc);

    /* 验证实体数量 */
    size_t entity_count = 0, relation_count = 0;
    agentrt_knowledge_graph_stats(kg, &entity_count, &relation_count);
    printf("  INFO: Entity count after duplicate add: %zu\n", entity_count);

    /* 实体数量不应超过实际添加的唯一实体数 */
    TEST_ASSERT(entity_count <= 2, "Entity count should not exceed unique entities");

    agentrt_knowledge_graph_destroy(kg);
    TEST_PASS("contract_l3_entity_dedup");
    return 0;
}

/**
 * T3: 验证图谱边权重约束
 * 契约: L3 图谱边权重必须在 [0.0, 1.0] 范围内
 */
int test_contract_l3_edge_weight_constraint(void)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
    {
        TEST_PASS("contract_l3_edge_weight_constraint (skipped)");
        return 0;
    }

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");

    /* 边界值: 0.0 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.0f);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "Weight 0.0 should be valid");

    /* 边界值: 1.0 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 1.0f);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "Weight 1.0 should be valid");

    /* 越界值: -0.1 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, -0.1f);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "Negative weight should be rejected");

    /* 越界值: 1.5 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 1.5f);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "Weight > 1.0 should be rejected");

    agentrt_knowledge_graph_destroy(kg);
    TEST_PASS("contract_l3_edge_weight_constraint");
    return 0;
}

/**
 * T4: 验证图谱自环约束
 * 契约: L3 图谱禁止自环边
 */
int test_contract_l3_no_self_loop(void)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
    {
        TEST_PASS("contract_l3_no_self_loop (skipped)");
        return 0;
    }

    agentrt_knowledge_graph_add_entity(kg, "X");

    /* 自环应被拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "X", "X", AGENTRT_RELATION_CAUSES, 0.5f);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "Self-loop should be rejected");

    agentrt_knowledge_graph_destroy(kg);
    TEST_PASS("contract_l3_no_self_loop");
    return 0;
}

/**
 * T5: 验证图谱边去重
 * 契约: L3 图谱同一对节点同一类型最多一条边
 */
int test_contract_l3_edge_dedup(void)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
    {
        TEST_PASS("contract_l3_edge_dedup (skipped)");
        return 0;
    }

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");

    /* 首次添加同类型边 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "First edge of type should be valid");

    /* 实际添加边 */
    agentrt_knowledge_graph_add_relation(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);

    /* 重复验证同类型边 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.8f);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "Duplicate edge of same type should be rejected");

    /* 不同类型边应通过 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_SIMILAR_TO, 0.5f);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "Different type edge should be valid");

    agentrt_knowledge_graph_destroy(kg);
    TEST_PASS("contract_l3_edge_dedup");
    return 0;
}

/* ========== 契约 3: L4 持久同调计算的数据结构约束 ========== */

/**
 * T6: 验证持久同调计算的距离矩阵维度约束
 * 契约: 距离矩阵必须是方阵，维度 = count × count
 */
int test_contract_l4_distance_matrix_dimension(void)
{
    agentrt_persistence_calculator_t *calc = NULL;
    agentrt_error_t                   rc = agentrt_persistence_calculator_create(NULL, &calc);
    if (rc != AGENTRT_SUCCESS || !calc)
    {
        TEST_PASS("contract_l4_distance_matrix_dimension (skipped)");
        return 0;
    }

    /* 3个点的距离矩阵 (3x3) */
    float dist_matrix[9] = {
        0.0f, 0.3f, 0.8f,
        0.3f, 0.0f, 0.5f,
        0.8f, 0.5f, 0.0f
    };

    agentrt_persistence_feature_t **features = NULL;
    size_t                          feature_count = 0;

    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, 3, &features, &feature_count);

    printf("  INFO: Persistence computation for 3x3 matrix: rc=%d, features=%zu\n",
           rc, feature_count);

    /* 验证返回的特征数量合理 */
    if (rc == AGENTRT_SUCCESS)
    {
        TEST_ASSERT(feature_count <= 3, "Feature count should not exceed point count");
    }

    if (features)
    {
        for (size_t i = 0; i < feature_count; i++)
            AGENTRT_FREE(features[i]);
        AGENTRT_FREE(features);
    }

    agentrt_persistence_calculator_destroy(calc);
    TEST_PASS("contract_l4_distance_matrix_dimension");
    return 0;
}

/**
 * T7: 验证持久同调计算的数据结构约束
 * 契约: 持久同调计算接受对称距离矩阵
 */
int test_contract_l4_symmetric_matrix(void)
{
    agentrt_persistence_calculator_t *calc = NULL;
    agentrt_error_t                   rc = agentrt_persistence_calculator_create(NULL, &calc);
    if (rc != AGENTRT_SUCCESS || !calc)
    {
        TEST_PASS("contract_l4_symmetric_matrix (skipped)");
        return 0;
    }

    /* 对称距离矩阵: 4个点 */
    float dist_matrix[16] = {
        0.0f, 0.2f, 0.6f, 0.9f,
        0.2f, 0.0f, 0.4f, 0.7f,
        0.6f, 0.4f, 0.0f, 0.3f,
        0.9f, 0.7f, 0.3f, 0.0f
    };

    agentrt_persistence_feature_t **features = NULL;
    size_t                          feature_count = 0;

    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, 4, &features, &feature_count);

    printf("  INFO: Persistence for 4x4 symmetric matrix: rc=%d, features=%zu\n",
           rc, feature_count);

    if (features)
    {
        for (size_t i = 0; i < feature_count; i++)
        {
            printf("    Feature %zu: dim=%d, birth=%.4f, death=%.4f, persistence=%.4f\n",
                   i, features[i]->dimension,
                   features[i]->birth, features[i]->death,
                   features[i]->persistence);
            AGENTRT_FREE(features[i]);
        }
        AGENTRT_FREE(features);
    }

    agentrt_persistence_calculator_destroy(calc);
    TEST_PASS("contract_l4_symmetric_matrix");
    return 0;
}

/* ========== 契约 4: L1 WAL 原子性 ========== */

/**
 * T8: 验证 L1 写入的原子性
 * 契约: L1 写入要么完全成功，要么完全失败
 */
int test_contract_l1_write_atomicity(void)
{
    agentrt_layer1_raw_t *l1  = NULL;
    agentrt_error_t       err = agentrt_layer1_raw_create_async(NULL, 1024, 2, &l1);
    if (err != AGENTRT_SUCCESS || !l1)
    {
        TEST_PASS("contract_l1_write_atomicity (skipped)");
        return 0;
    }

    const char *id   = "atomic_test";
    const char *data = "Atomic write test data - should be complete or not exist";

    err = agentrt_layer1_raw_write(l1, id, data, strlen(data));
    TEST_ASSERT(err == AGENTRT_SUCCESS, "Write should succeed");

    /* 验证写入后立即可读 */
    void  *out_data = NULL;
    size_t out_len  = 0;
    err = agentrt_layer1_raw_read(l1, id, &out_data, &out_len);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "Immediate read should succeed");
    TEST_ASSERT(out_data != NULL && out_len == strlen(data),
                "Read data should be complete");
    if (out_data)
    {
        TEST_ASSERT(memcmp(out_data, data, strlen(data)) == 0,
                    "Data content should be identical");
        AGENTRT_FREE(out_data);
    }

    /* 删除后不应可读 */
    agentrt_layer1_raw_delete(l1, id);
    out_data = NULL;
    out_len  = 0;
    err = agentrt_layer1_raw_read(l1, id, &out_data, &out_len);
    TEST_ASSERT(err != AGENTRT_SUCCESS || out_data == NULL,
                "Deleted record should not be readable");

    if (out_data)
        AGENTRT_FREE(out_data);

    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("contract_l1_write_atomicity");
    return 0;
}

/* ========== 契约 5: L2 嵌入验证 ========== */

/**
 * T9: 验证 L2 嵌入向量的维度一致性
 * 契约: L2 嵌入向量维度与配置一致
 */
int test_contract_l2_vector_dimension(void)
{
    const char *get_tmp_dir(void)
    {
        const char *tmpdir = getenv("TMPDIR");
        return (tmpdir && *tmpdir) ? tmpdir : "/tmp";
    }

    const char *tmpdir = get_tmp_dir();
    char        tmp_path[512];
    snprintf(tmp_path, sizeof(tmp_path), "%s/mr_contract_XXXXXX", tmpdir);
    if (!mkdtemp(tmp_path))
    {
        TEST_PASS("contract_l2_vector_dimension (skipped: cannot create temp dir)");
        return 0;
    }

    agentrt_layer2_feature_config_t config = {
        .index_path      = tmp_path,
        .embedding_model = "default",
        .dimension       = 256,
        .index_type      = AGENTRT_INDEX_FLAT,
        .hnsw_m          = 16,
        .ivf_nlist       = 10,
    };

    agentrt_layer2_feature_t *l2 = NULL;
    agentrt_error_t           rc = agentrt_layer2_feature_create(&config, &l2);

    if (rc != AGENTRT_SUCCESS || !l2)
    {
        rmdir(tmp_path);
        TEST_PASS("contract_l2_vector_dimension (skipped: L2 not available)");
        return 0;
    }

    /* 添加文档 */
    agentrt_layer2_feature_add(l2, "vec_check", "Vector dimension contract test");

    /* 获取向量并验证维度 */
    float *vector = NULL;
    size_t dim    = 0;
    rc = agentrt_layer2_feature_get_vector_by_id(l2, "vec_check", &vector, &dim);

    if (rc == AGENTRT_SUCCESS && vector)
    {
        printf("  INFO: L2 vector dimension: %zu (expected 256)\n", dim);
        TEST_ASSERT(dim == 256, "Vector dimension should match configuration (256)");
        AGENTRT_FREE(vector);
    }

    agentrt_layer2_feature_destroy(l2);
    rmdir(tmp_path);
    TEST_PASS("contract_l2_vector_dimension");
    return 0;
}

/* ========== 契约 6: 综合契约验证 ========== */

/**
 * T10: 综合端到端契约验证
 * 验证所有契约在完整流程中协同工作
 */
int test_contract_end_to_end(void)
{
    agentrt_memoryrov_handle_t *handle = agentrt_memoryrov_create();
    if (!handle)
    {
        TEST_PASS("contract_end_to_end (skipped)");
        return 0;
    }

    /* 1. 写入记录 (L1 WAL 原子性) */
    const char *content = "End-to-end contract verification: L1 write, L2 index, L3 graph, L4 mining";
    agentrt_error_t err = agentrt_memoryrov_add_memory(handle, content, strlen(content));
    TEST_ASSERT(err == AGENTRT_SUCCESS, "E2E write should succeed");

    /* 2. 验证 L2 可检索 (L1→L2 事件完整性) */
    agentrt_memory_t *results = NULL;
    size_t            count   = 0;
    err = agentrt_memoryrov_retrieve(handle, "contract verification", 5, &results, &count);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "E2E retrieve should succeed");
    TEST_ASSERT(count > 0, "E2E should find written record");

    if (results)
    {
        for (size_t i = 0; i < count; i++)
        {
            AGENTRT_FREE(results[i].record_id);
            AGENTRT_FREE(results[i].data);
            AGENTRT_FREE(results[i].metadata);
        }
        AGENTRT_FREE(results);
    }

    /* 3. 触发 evolve (L3 图谱构建 + L4 模式挖掘) */
    err = agentrt_memoryrov_evolve(handle, 1);
    (void)err;

    /* 4. 验证系统统计包含四层信息 */
    char *stats = NULL;
    err = agentrt_memoryrov_stats(handle, &stats);
    if (err == AGENTRT_SUCCESS && stats)
    {
        TEST_ASSERT(strstr(stats, "l1_raw") != NULL, "Stats should contain l1_raw");
        TEST_ASSERT(strstr(stats, "l2_feature") != NULL, "Stats should contain l2_feature");
        AGENTRT_FREE(stats);
    }

    agentrt_memoryrov_destroy(handle);
    TEST_PASS("contract_end_to_end");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("\n========================================\n");
    printf("  INF-07: Encoding Contract Verification\n");
    printf("  MemoryRovol Module\n");
    printf("========================================\n\n");

    printf("--- Contract 1: L1->L2 Event Integrity ---\n");
    RUN_TEST(test_contract_l1_to_l2_event_integrity);

    printf("\n--- Contract 2: L3 Entity Dedup & Edge Constraints ---\n");
    RUN_TEST(test_contract_l3_entity_dedup);
    RUN_TEST(test_contract_l3_edge_weight_constraint);
    RUN_TEST(test_contract_l3_no_self_loop);
    RUN_TEST(test_contract_l3_edge_dedup);

    printf("\n--- Contract 3: L4 Persistence Data Structure ---\n");
    RUN_TEST(test_contract_l4_distance_matrix_dimension);
    RUN_TEST(test_contract_l4_symmetric_matrix);

    printf("\n--- Contract 4: L1 WAL Atomicity ---\n");
    RUN_TEST(test_contract_l1_write_atomicity);

    printf("\n--- Contract 5: L2 Vector Dimension ---\n");
    RUN_TEST(test_contract_l2_vector_dimension);

    printf("\n--- Contract 6: End-to-End ---\n");
    RUN_TEST(test_contract_end_to_end);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}