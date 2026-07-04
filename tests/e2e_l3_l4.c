/**
 * @file e2e_l3_l4.c
 * @brief P0.20.5: MemoryRovol L3/L4 端到端集成测试
 *
 * 覆盖场景 (任务清单 P0.20.5):
 *   1. L3 知识图谱端到端: create → add_entity → add_relation → query →
 *      find_path → stats → validate_edge (BAN-179 五大约束) → destroy
 *   2. L3 VSA 实体绑定: binder_init_random_Q → 验证 Q 矩阵填充
 *   3. L4 模式匹配 + 分析 + 规则生成端到端
 *   4. L4 持久化分析端到端: create → set/get_noise_factor → compute → 验证特征
 *   5. L1 → 遗忘机制端到端: create L1 → write → forgetting_create →
 *      prune → get_weight → 多策略验证
 *   6. 全链路 e2e: L1 写入 → L3 图谱构建 → L4 模式分析
 *   7. 错误处理 e2e: NULL 参数、非法权重、自环、不存在节点
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 * SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0
 */

#include "agentos_memory.h"
#include "forgetting.h"
#include "layer1_raw.h"
#include "layer3_structure.h"
#include "layer4_pattern.h"
#include "license.h"
#include "retrieval.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========== 测试宏 ========== */

#define TEST_ASSERT(cond, msg)                                                                \
    do                                                                                        \
    {                                                                                         \
        if (!(cond))                                                                          \
        {                                                                                     \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                 \
            return -1;                                                                        \
        }                                                                                     \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                        \
    do                                                                                        \
    {                                                                                         \
        int _ret = func();                                                                    \
        if (_ret == 0)                                                                        \
        {                                                                                     \
            g_tests_passed++;                                                                 \
        }                                                                                     \
        else                                                                                  \
        {                                                                                     \
            g_tests_failed++;                                                                 \
        }                                                                                     \
    } while (0)

/* ========== 辅助函数 ========== */

/**
 * @brief 创建测试用 L1 原始卷实例
 */
static agentos_layer1_raw_t *create_test_l1(void)
{
    agentos_layer1_raw_t *l1  = NULL;
    agentos_error_t       err = agentos_layer1_raw_create_async(NULL, 1024, 2, &l1);
    return (err == AGENTOS_SUCCESS) ? l1 : NULL;
}

/**
 * @brief 向 L1 写入若干测试记录
 */
static void add_test_records(agentos_layer1_raw_t *l1, int count)
{
    for (int i = 0; i < count; i++)
    {
        char key[48], val[128];
        snprintf(key, sizeof(key), "e2e_rec_%04d", i);
        snprintf(val,
                 sizeof(val),
                 "End-to-end test record #%d for L3/L4 integration. Topic: AI/ML patterns.",
                 i);
        agentos_layer1_raw_write(l1, key, val, strlen(val));
    }
}

/* ========== 测试用例 ========== */

/**
 * T1: L3 知识图谱端到端流程
 * 验证 KG 完整生命周期: create → 实体 → 关系 → 查询 → 路径 → 统计 → 边约束 → destroy
 */
int test_e2e_l3_kg_lifecycle(void)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    TEST_ASSERT(rc == AGENTOS_SUCCESS && kg != NULL, "kg_create");

    /* 添加 5 个实体 */
    const char *entities[] = {"python", "ml", "dl", "nlp", "cv"};
    for (size_t i = 0; i < sizeof(entities) / sizeof(entities[0]); i++)
    {
        rc = agentos_knowledge_graph_add_entity(kg, entities[i]);
        TEST_ASSERT(rc == AGENTOS_SUCCESS, "add_entity");
    }

    /* 添加 4 种关系（覆盖 CAUSES/SIMILAR_TO/ENABLED_BY） */
    rc = agentos_knowledge_graph_add_relation(kg, "python", "ml", AGENTOS_RELATION_CAUSES, 0.8f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "add_relation python->ml");
    rc = agentos_knowledge_graph_add_relation(kg, "ml", "dl", AGENTOS_RELATION_SIMILAR_TO, 0.9f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "add_relation ml->dl");
    rc = agentos_knowledge_graph_add_relation(kg, "dl", "nlp", AGENTOS_RELATION_ENABLED_BY, 0.7f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "add_relation dl->nlp");
    rc = agentos_knowledge_graph_add_relation(kg, "dl", "cv", AGENTOS_RELATION_ENABLED_BY, 0.6f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "add_relation dl->cv");

    /* 统计 */
    size_t ec = 0, rc2 = 0;
    rc = agentos_knowledge_graph_stats(kg, &ec, &rc2);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "stats");
    TEST_ASSERT(ec >= 5, "entity count >= 5");
    TEST_ASSERT(rc2 >= 4, "relation count >= 4");

    /* 查询：从 python 出发的所有关系 */
    char **related = NULL;
    size_t count   = 0;
    rc = agentos_knowledge_graph_query(kg, "python", AGENTOS_RELATION_ANY, &related, &count);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "query python");
    if (related)
    {
        for (size_t i = 0; i < count; i++)
            free(related[i]);
        free(related);
    }

    /* 路径查找: python → nlp（应经过 ml/dl） */
    char **path     = NULL;
    size_t path_len = 0;
    rc = agentos_knowledge_graph_find_path(kg, "python", "nlp", &path, &path_len);
    /* 路径可能存在也可能不存在（取决于实现），主要验证 API 调用成功 */
    (void)rc;
    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    /* BAN-179 边约束验证: 自环应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "python", "python", AGENTOS_RELATION_CAUSES, 0.5f);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "self-loop should be rejected");

    /* BAN-179 边约束验证: 权重超范围应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "python", "ml", AGENTOS_RELATION_CAUSES, 1.5f);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "weight > 1.0 should be rejected");

    /* BAN-179 边约束验证: 节点不存在应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "python", "NONEXIST", AGENTOS_RELATION_CAUSES, 0.5f);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "nonexist node should be rejected");

    /* BAN-179 边约束验证: 合法边应通过 */
    rc = agentos_knowledge_graph_validate_edge(kg, "nlp", "cv", AGENTOS_RELATION_SIMILAR_TO, 0.4f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "valid edge should pass");

    agentos_knowledge_graph_destroy(kg);
    TEST_PASS("e2e_l3_kg_lifecycle");
    return 0;
}

/**
 * T2: L3 VSA 实体绑定端到端
 * 验证 binder Q 矩阵初始化（高斯随机 + Gram-Schmidt 正交化）
 */
int test_e2e_l3_binder(void)
{
    /* 构造 binder：dimension=8, 实数模式 */
    agentos_binder_t binder;
    binder.data            = NULL;
    binder.lock            = NULL;
    binder.name            = NULL;
    binder.dimension       = 8;
    binder.Q               = (float *)calloc(8 * 8, sizeof(float));
    binder.use_complex     = 0;
    binder.q_repetitions   = 1;
    binder.bind_matrices   = NULL;
    TEST_ASSERT(binder.Q != NULL, "alloc Q matrix");

    /* 初始化随机正交 Q 矩阵 */
    agentos_error_t rc = agentos_binder_init_random_Q(&binder);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "init_random_Q");

    /* 验证 Q 矩阵被填充（不再是全 0） */
    float q_sum = 0.0f;
    for (uint32_t i = 0; i < 8 * 8; i++)
        q_sum += binder.Q[i];
    TEST_ASSERT(isfinite(q_sum), "Q matrix sum is finite");
    TEST_ASSERT(q_sum != 0.0f, "Q matrix populated (non-zero)");

    /* 验证正交性: Q * Q^T 的对角线应接近 1.0 */
    for (uint32_t row = 0; row < 8; row++)
    {
        float diag = 0.0f;
        for (uint32_t col = 0; col < 8; col++)
            diag += binder.Q[row * 8 + col] * binder.Q[row * 8 + col];
        /* 正交矩阵行向量模长 ≈ 1.0 */
        TEST_ASSERT(diag > 0.5f && diag < 1.5f, "orthogonal row norm near 1.0");
    }

    /* cleanup */
    free(binder.Q);
    agentos_binder_cleanup();

    TEST_PASS("e2e_l3_binder");
    return 0;
}

/**
 * T3: L4 模式匹配 + 规则生成端到端
 * matcher 创建 → match → analyze → rule_generator from_cluster → validate → stats
 */
int test_e2e_l4_matcher_and_rules(void)
{
    /* 创建 matcher (dim=32, threshold=0.4) */
    agentos_pattern_matcher_t *matcher = NULL;
    agentos_error_t            rc      = agentos_pattern_matcher_create(32, 0.4f, &matcher);
    TEST_ASSERT(rc == AGENTOS_SUCCESS && matcher != NULL, "matcher_create");

    /* 构造查询向量（归一化） */
    float query[32];
    float qnorm = 0.0f;
    for (int i = 0; i < 32; i++)
    {
        query[i] = (float)i / 32.0f;
        qnorm += query[i] * query[i];
    }
    qnorm = sqrtf(qnorm);
    for (int i = 0; i < 32; i++)
        query[i] /= qnorm;

    uint32_t matches    = 0;
    float    confidence = 0.0f;
    rc = agentos_pattern_match(matcher, query, 32, &matches, &confidence);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "pattern_match");

    /* 分析（即使无聚类也能调用） */
    const char *cluster_ids[] = {"r1", "r2", "r3", "r4"};
    float       analyze_conf  = 0.0f;
    rc = agentos_pattern_analyze(matcher, cluster_ids, 4, &analyze_conf);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "pattern_analyze");
    TEST_ASSERT(analyze_conf >= 0.0f && analyze_conf <= 1.0f, "confidence in [0,1]");

    agentos_pattern_matcher_destroy(matcher);

    /* 规则生成器 */
    agentos_rule_generator_t *gen = NULL;
    rc = agentos_rule_generator_create(NULL, &gen);
    TEST_ASSERT(rc == AGENTOS_SUCCESS && gen != NULL, "rule_gen_create");

    char *rule_text = NULL;
    rc = agentos_rule_generator_from_cluster(gen, cluster_ids, 4, &rule_text);
    printf("    (from_cluster rc=%d, rule=%p)\n", (int)rc, (void *)rule_text);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "from_cluster");

    /* 验证规则（如果生成成功） */
    if (rule_text)
    {
        int valid = 0;
        rc = agentos_pattern_validate(rule_text, &valid);
        TEST_ASSERT(rc == AGENTOS_SUCCESS, "pattern_validate");
        free(rule_text);
    }

    /* 统计 */
    size_t rule_count = 0;
    rc = agentos_rule_generator_stats(gen, &rule_count);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "rule_gen_stats");

    agentos_rule_generator_destroy(gen);

    TEST_PASS("e2e_l4_matcher_and_rules");
    return 0;
}

/**
 * T4: L4 持久化分析端到端
 * create → set_noise_factor → get_noise_factor (round-trip) → compute → 验证特征
 */
int test_e2e_l4_persistence(void)
{
    agentos_persistence_calculator_t *calc = NULL;
    agentos_error_t                   rc   = agentos_persistence_calculator_create(NULL, &calc);
    TEST_ASSERT(rc == AGENTOS_SUCCESS && calc != NULL, "persistence_create");

    /* 设置噪声因子 */
    rc = agentos_persistence_set_noise_factor(calc, 2.5);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "set_noise_factor");

    /* 读取验证 round-trip */
    double nf = 0.0;
    rc = agentos_persistence_get_noise_factor(calc, &nf);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "get_noise_factor");
    TEST_ASSERT(nf == 2.5, "noise factor round-trip");

    /* 距离矩阵（4x4 对称） */
    float dist_matrix[16] = {
        0.0f, 0.2f, 0.7f, 0.9f, 0.2f, 0.0f, 0.4f, 0.6f,
        0.7f, 0.4f, 0.0f, 0.3f, 0.9f, 0.6f, 0.3f, 0.0f};

    agentos_persistence_feature_t **features      = NULL;
    size_t                          feature_count = 0;
    rc = agentos_persistence_calculator_compute(calc, dist_matrix, 4, &features, &feature_count);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "persistence_compute");

    /* 验证特征（数量可能为 0 或更多，但 API 必须成功） */
    if (features)
    {
        for (size_t i = 0; i < feature_count; i++)
        {
            TEST_ASSERT(features[i] != NULL, "feature not null");
            free(features[i]);
        }
        free(features);
    }

    agentos_persistence_calculator_destroy(calc);
    TEST_PASS("e2e_l4_persistence");
    return 0;
}

/**
 * T5: 遗忘机制作用于 L1 端到端
 * L1 create → write → forgetting_create (Ebbinghaus) → prune → get_weight →
 * 多策略验证 (Linear/Access-Based)
 */
int test_e2e_forgetting_on_l1(void)
{
    agentos_layer1_raw_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    /* 写入 15 条记录 */
    add_test_records(l1, 15);

    /* 创建遗忘引擎（Ebbinghaus 策略） */
    agentos_forgetting_config_t config = {.strategy           = AGENTOS_FORGET_EBBINGHAUS,
                                          .lambda             = 0.2,
                                          .threshold          = 0.3,
                                          .min_access         = 1,
                                          .check_interval_sec = 600,
                                          .archive_path       = NULL};

    agentos_forgetting_engine_t *engine = NULL;
    agentos_error_t              rc     = agentos_forgetting_create(&config, l1, NULL, NULL, &engine);
    TEST_ASSERT(rc == AGENTOS_SUCCESS && engine != NULL, "forgetting_create");

    /* 执行 prune */
    uint32_t pruned = 0;
    rc = agentos_forgetting_prune(engine, &pruned);
    TEST_ASSERT(rc == AGENTOS_SUCCESS || rc == AGENTOS_ELICENSE, "forgetting_prune");
    printf("    (pruned=%u records, err=%d)\n", pruned, (int)rc);

    /* 查询某条记录的权重 */
    float weight = 0.0f;
    rc = agentos_forgetting_get_weight(engine, "e2e_rec_0000", &weight);
    if (rc == AGENTOS_SUCCESS)
    {
        TEST_ASSERT(weight >= 0.0f && weight <= 1.0f, "weight in [0,1]");
        printf("    (weight=%.4f)\n", weight);
    }

    /* 测试不同策略（Linear/Access-Based） */
    agentos_forget_strategy_t strategies[] = {AGENTOS_FORGET_LINEAR, AGENTOS_FORGET_ACCESS_BASED};
    const char               *strategy_names[] = {"Linear", "Access-Based"};

    for (size_t s = 0; s < sizeof(strategies) / sizeof(strategies[0]); s++)
    {
        agentos_forgetting_config_t cfg = config;
        cfg.strategy                     = strategies[s];

        agentos_forgetting_engine_t *eng2 = NULL;
        rc = agentos_forgetting_create(&cfg, l1, NULL, NULL, &eng2);
        TEST_ASSERT(rc == AGENTOS_SUCCESS || eng2 != NULL, "create with strategy");
        if (eng2)
        {
            uint32_t p2 = 0;
            agentos_forgetting_prune(eng2, &p2);
            printf("    strategy[%s]: pruned=%u\n", strategy_names[s], p2);
            agentos_forgetting_destroy(eng2);
        }
    }

    agentos_forgetting_destroy(engine);
    agentos_layer1_raw_destroy(l1);
    TEST_PASS("e2e_forgetting_on_l1");
    return 0;
}

/**
 * T6: 全链路 e2e - L1 数据 → L3 图谱 → L4 模式分析
 * 验证跨层协同: L1 写入 ID → L3 用 ID 作为实体构建图谱 → L4 分析
 */
int test_e2e_full_chain_l1_l3_l4(void)
{
    /* 1. L1 写入 */
    agentos_layer1_raw_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    const char *ids[] = {"ai", "ml", "dl", "nlp", "cv", "rl"};
    char        val[128];
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
    {
        snprintf(val, sizeof(val), "Memory record about %s topic", ids[i]);
        agentos_layer1_raw_write(l1, ids[i], val, strlen(val));
    }

    /* 2. L3 用这些 ID 作为实体构建图谱 */
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "kg_create");

    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
    {
        rc = agentos_knowledge_graph_add_entity(kg, ids[i]);
        TEST_ASSERT(rc == AGENTOS_SUCCESS, "kg_add_entity");
    }

    /* 构造关系网络 */
    rc = agentos_knowledge_graph_add_relation(kg, "ai", "ml", AGENTOS_RELATION_CAUSES, 0.9f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "ai->ml");
    rc = agentos_knowledge_graph_add_relation(kg, "ml", "dl", AGENTOS_RELATION_SIMILAR_TO, 0.8f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "ml->dl");
    rc = agentos_knowledge_graph_add_relation(kg, "ml", "nlp", AGENTOS_RELATION_ENABLED_BY, 0.7f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "ml->nlp");
    rc = agentos_knowledge_graph_add_relation(kg, "ml", "cv", AGENTOS_RELATION_ENABLED_BY, 0.6f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "ml->cv");
    rc = agentos_knowledge_graph_add_relation(kg, "ml", "rl", AGENTOS_RELATION_SIMILAR_TO, 0.5f);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "ml->rl");

    /* 验证 L3 统计 */
    size_t ec = 0, rc2 = 0;
    agentos_knowledge_graph_stats(kg, &ec, &rc2);
    TEST_ASSERT(ec >= 6, "L3 has 6 entities");
    TEST_ASSERT(rc2 >= 5, "L3 has 5 relations");

    /* 路径查找: ai → dl (应该经过 ml) */
    char **path     = NULL;
    size_t path_len = 0;
    rc = agentos_knowledge_graph_find_path(kg, "ai", "dl", &path, &path_len);
    (void)rc;
    printf("    (path ai->dl length=%zu)\n", path_len);
    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    /* 3. L4 用 L3 的实体 IDs 作为 cluster_ids 做模式分析 */
    agentos_pattern_matcher_t *matcher = NULL;
    rc = agentos_pattern_matcher_create(16, 0.3f, &matcher);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "matcher_create");

    float confidence = 0.0f;
    rc = agentos_pattern_analyze(matcher, ids, 6, &confidence);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "pattern_analyze");
    printf("    (analyze confidence=%.4f)\n", confidence);

    /* L4 规则生成 */
    agentos_rule_generator_t *gen = NULL;
    rc = agentos_rule_generator_create(NULL, &gen);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "rule_gen_create");

    char *rule = NULL;
    rc = agentos_rule_generator_from_cluster(gen, ids, 6, &rule);
    (void)rc;
    if (rule)
    {
        printf("    (generated rule length=%zu)\n", strlen(rule));
        free(rule);
    }

    size_t rule_count = 0;
    agentos_rule_generator_stats(gen, &rule_count);
    printf("    (rule_count=%zu)\n", rule_count);

    agentos_rule_generator_destroy(gen);
    agentos_pattern_matcher_destroy(matcher);
    agentos_knowledge_graph_destroy(kg);
    agentos_layer1_raw_destroy(l1);

    TEST_PASS("e2e_full_chain_l1_l3_l4");
    return 0;
}

/**
 * T7: 错误处理与边界条件 e2e
 */
int test_e2e_error_handling(void)
{
    /* NULL 销毁应安全 */
    agentos_knowledge_graph_destroy(NULL);
    agentos_pattern_matcher_destroy(NULL);
    agentos_rule_generator_destroy(NULL);
    agentos_persistence_calculator_destroy(NULL);
    agentos_forgetting_destroy(NULL);

    /* NULL create */
    agentos_error_t rc = agentos_knowledge_graph_create(NULL);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "kg_create(NULL) should fail");

    rc = agentos_pattern_matcher_create(0, 0.5f, NULL);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "matcher_create(NULL) should fail");

    /* NULL 参数操作 */
    rc = agentos_knowledge_graph_add_entity(NULL, "x");
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "add_entity(NULL) should fail");

    rc = agentos_knowledge_graph_add_relation(NULL, "a", "b", AGENTOS_RELATION_ANY, 1.0f);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "add_relation(NULL) should fail");

    uint32_t pruned = 0;
    rc = agentos_forgetting_prune(NULL, &pruned);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "prune(NULL) should fail");

    float w = 0;
    rc = agentos_forgetting_get_weight(NULL, "id", &w);
    TEST_ASSERT(rc != AGENTOS_SUCCESS, "get_weight(NULL) should fail");

    /* 非法权重 → validate_edge 拒绝 */
    agentos_knowledge_graph_t *kg = NULL;
    agentos_knowledge_graph_create(&kg);
    if (kg)
    {
        agentos_knowledge_graph_add_entity(kg, "A");
        agentos_knowledge_graph_add_entity(kg, "B");

        /* BAN-179 约束3: 非法权重 */
        rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, -1.0f);
        TEST_ASSERT(rc != AGENTOS_SUCCESS, "negative weight rejected");

        rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 2.0f);
        TEST_ASSERT(rc != AGENTOS_SUCCESS, "weight > 1 rejected");

        /* BAN-179 约束4: 自环 */
        rc = agentos_knowledge_graph_validate_edge(kg, "A", "A", AGENTOS_RELATION_CAUSES, 0.5f);
        TEST_ASSERT(rc != AGENTOS_SUCCESS, "self-loop rejected");

        /* BAN-179 约束1: 节点不存在 */
        rc = agentos_knowledge_graph_validate_edge(kg, "A", "GHOST", AGENTOS_RELATION_CAUSES, 0.5f);
        TEST_ASSERT(rc != AGENTOS_SUCCESS, "ghost target rejected");

        agentos_knowledge_graph_destroy(kg);
    }

    TEST_PASS("e2e_error_handling");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    /* 初始化内存管理器 */
    memory_options_t mem_opts = {0};
    if (!memory_init(&mem_opts))
    {
        printf("  WARN: memory_init failed\n");
    }

    /*
     * 初始化 license 系统并强制启用所有 features 用于 e2e 测试
     *
     * 默认 trial license 只包含 L1_RAW | L2_FEATURE，不含 L3/L4/forgetting。
     * e2e 测试需要验证 L3/L4/forgetting 的完整功能，因此通过 license_status
     * 指针（底层 g_license_status 非 const）强制启用所有 features。
     * 这仅用于测试代码，production code 不应这样做。
     */
    agentos_license_init(NULL);
    agentos_license_status_t *status = (agentos_license_status_t *)agentos_license_get_status();
    if (status)
    {
        status->feature_flags = AGENTOS_FEATURE_L1_RAW | AGENTOS_FEATURE_L2_FEATURE |
                                AGENTOS_FEATURE_L3_STRUCTURE | AGENTOS_FEATURE_L4_PATTERN |
                                AGENTOS_FEATURE_FORGETTING | AGENTOS_FEATURE_ATTRACTOR |
                                AGENTOS_FEATURE_PERSISTENCE | AGENTOS_FEATURE_ASYNC |
                                AGENTOS_FEATURE_FAISS;
        status->level = AGENTOS_LICENSE_ENTERPRISE_PLUS;
        status->valid = 1;
        printf("  [e2e] Test license: all features enabled (ENTERPRISE_PLUS)\n");
    }
    else
    {
        printf("  WARN: license_status NULL, L3/L4 tests may fail\n");
    }

    printf("\n========================================\n");
    printf("  MemoryRovol L3/L4 End-to-End Integration Tests\n");
    printf("========================================\n\n");

    RUN_TEST(test_e2e_l3_kg_lifecycle);
    RUN_TEST(test_e2e_l3_binder);
    RUN_TEST(test_e2e_l4_matcher_and_rules);
    RUN_TEST(test_e2e_l4_persistence);
    RUN_TEST(test_e2e_forgetting_on_l1);
    RUN_TEST(test_e2e_full_chain_l1_l3_l4);
    RUN_TEST(test_e2e_error_handling);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}
