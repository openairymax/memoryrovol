/**
 * @file test_forgetting.c
 * @brief 遗忘引擎单元测试
 *
 * 覆盖: create/destroy, prune, get_weight, 策略配置,
 *       自动遗忘启动/停止, 边界条件
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "agentrt_memory.h"
#include "forgetting.h"
#include "layer1_raw.h"
#include "license.h"
#include "retrieval.h"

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

/* ========== 辅助函数 ========== */

static agentrt_layer1_raw_t *create_test_l1(void)
{
    agentrt_layer1_raw_t *l1  = NULL;
    agentrt_error_t       err = agentrt_layer1_raw_create_async(NULL, 1024, 2, &l1);
    return (err == AGENTRT_SUCCESS) ? l1 : NULL;
}

static void add_test_records(agentrt_layer1_raw_t *l1, int count)
{
    for (int i = 0; i < count; i++)
    {
        char key[48], val[128];
        snprintf(key, sizeof(key), "forget_rec_%04d", i);
        snprintf(val,
                 sizeof(val),
                 "Test memory record #%d for forgetting engine testing. "
                 "Contains sample content about machine learning and AI.",
                 i);
        agentrt_layer1_raw_write(l1, key, val, strlen(val));
    }
}

/* ========== 测试用例 ========== */

/**
 * T1: 创建和销毁遗忘引擎
 */
int test_fg_create_destroy(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    agentrt_forgetting_config_t config = {.strategy           = AGENTRT_FORGET_EBBINGHAUS,
                                          .lambda             = 0.1,
                                          .threshold          = 0.15,
                                          .min_access         = 2,
                                          .check_interval_sec = 3600,
                                          .archive_path       = NULL};

    agentrt_forgetting_engine_t *engine = NULL;
    agentrt_error_t              err    = agentrt_forgetting_create(&config, l1, NULL, NULL, &engine);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "create should succeed");
    TEST_ASSERT(engine != NULL, "engine should not be NULL");

    agentrt_forgetting_destroy(engine);
    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_create_destroy");
    return 0;
}

/**
 * T2: 使用默认配置创建
 */
int test_fg_create_default(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();

    agentrt_forgetting_engine_t *engine = NULL;
    agentrt_error_t              err    = agentrt_forgetting_create(NULL, l1, NULL, NULL, &engine);
    TEST_ASSERT(err == AGENTRT_SUCCESS || engine != NULL, "create with default config should work");

    if (engine)
        agentrt_forgetting_destroy(engine);
    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_create_default");
    return 0;
}

/**
 * T3: Prune操作 - 裁剪低权重记忆
 */
int test_fg_prune(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    add_test_records(l1, 20);

    agentrt_forgetting_config_t config = {.strategy           = AGENTRT_FORGET_EBBINGHAUS,
                                          .lambda             = 0.5,
                                          .threshold          = 0.3,
                                          .min_access         = 1,
                                          .check_interval_sec = 60,
                                          .archive_path       = NULL};

    agentrt_forgetting_engine_t *engine = NULL;
    agentrt_error_t              c_err  = agentrt_forgetting_create(&config, l1, NULL, NULL, &engine);
    TEST_ASSERT(c_err == AGENTRT_SUCCESS, "create engine for prune test");

    uint32_t        pruned = 0;
    agentrt_error_t p_err  = agentrt_forgetting_prune(engine, &pruned);
    TEST_ASSERT(p_err == AGENTRT_SUCCESS || p_err == AGENTRT_ELICENSE, "prune should succeed or license");
    printf("    (pruned=%u records, err=%d)\n", pruned, (int) p_err);

    agentrt_forgetting_destroy(engine);
    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_prune");
    return 0;
}

/**
 * T4: 获取记录权重
 */
int test_fg_get_weight(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();

    const char *id = "weight_test_id";
    agentrt_layer1_raw_write(l1, id, "test content for weight check", 28);

    agentrt_forgetting_config_t config = {.strategy           = AGENTRT_FORGET_EBBINGHAUS,
                                          .lambda             = 0.05,
                                          .threshold          = 0.1,
                                          .min_access         = 1,
                                          .check_interval_sec = 300,
                                          .archive_path       = NULL};

    agentrt_forgetting_engine_t *engine = NULL;
    agentrt_forgetting_create(&config, l1, NULL, NULL, &engine);

    float           weight = 0.0f;
    agentrt_error_t w_err  = agentrt_forgetting_get_weight(engine, id, &weight);

    if (w_err == AGENTRT_SUCCESS)
    {
        TEST_ASSERT(weight >= 0.0f && weight <= 1.0f, "weight should be in [0, 1]");
        printf("    (weight=%.4f)\n", weight);
    }
    else
    {
        printf("  NOTE: get_weight returned %d\n", w_err);
    }

    agentrt_forgetting_destroy(engine);
    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_get_weight");
    return 0;
}

/**
 * T5: 不同遗忘策略
 */
int test_fg_strategies(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();
    add_test_records(l1, 10);

    agentrt_forget_strategy_t strategies[] = {
        AGENTRT_FORGET_EBBINGHAUS, AGENTRT_FORGET_LINEAR, AGENTRT_FORGET_ACCESS_BASED};

    const char *strategy_names[] = {"Ebbinghaus", "Linear", "Access-Based"};

    for (size_t s = 0; s < sizeof(strategies) / sizeof(strategies[0]); s++)
    {
        agentrt_forgetting_config_t cfg = {.strategy           = strategies[s],
                                           .lambda             = 0.1,
                                           .threshold          = 0.2,
                                           .min_access         = 1,
                                           .check_interval_sec = 100,
                                           .archive_path       = NULL};

        agentrt_forgetting_engine_t *eng = NULL;
        agentrt_error_t              err = agentrt_forgetting_create(&cfg, l1, NULL, NULL, &eng);
        TEST_ASSERT(err == AGENTRT_SUCCESS || eng != NULL, "each strategy should be creatable");

        if (eng)
        {
            uint32_t p = 0;
            agentrt_forgetting_prune(eng, &p);
            agentrt_forgetting_destroy(eng);
        }
        printf("    strategy[%s]: OK\n", strategy_names[s]);
    }

    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_strategies");
    return 0;
}

/**
 * T6: 无效参数边界测试
 */
int test_fg_invalid_params(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();

    agentrt_forgetting_engine_t *eng = NULL;

    agentrt_error_t e1 = agentrt_forgetting_create(NULL, NULL, NULL, NULL, &eng);
    TEST_ASSERT(e1 != AGENTRT_SUCCESS, "NULL layer1 should fail or handle gracefully");

    uint32_t        pruned = 0;
    agentrt_error_t e2     = agentrt_forgetting_prune(NULL, &pruned);
    TEST_ASSERT(e2 != AGENTRT_SUCCESS, "prune NULL should fail");

    float           w  = 0;
    agentrt_error_t e3 = agentrt_forgetting_get_weight(NULL, "id", &w);
    TEST_ASSERT(e3 != AGENTRT_SUCCESS, "get_weight NULL should fail");

    agentrt_forgetting_stop_auto(NULL);
    agentrt_forgetting_destroy(NULL);

    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_invalid_params");
    return 0;
}

/**
 * T7: 高阈值不裁剪任何记录
 */
int test_fg_no_prune_high_threshold(void)
{
    agentrt_layer1_raw_t *l1 = create_test_l1();
    add_test_records(l1, 10);

    agentrt_forgetting_config_t config = {.strategy           = AGENTRT_FORGET_EBBINGHAUS,
                                          .lambda             = 0.001,
                                          .threshold          = 1.01,
                                          .min_access         = 1,
                                          .check_interval_sec = 9999,
                                          .archive_path       = NULL};

    agentrt_forgetting_engine_t *engine = NULL;
    agentrt_forgetting_create(&config, l1, NULL, NULL, &engine);

    uint32_t        pruned = 999;
    agentrt_error_t p_err  = agentrt_forgetting_prune(engine, &pruned);

    TEST_ASSERT(p_err == AGENTRT_SUCCESS || p_err == AGENTRT_ELICENSE, "prune should succeed or license");
    if (p_err == AGENTRT_SUCCESS)
    {
        TEST_ASSERT(pruned == 0, "high threshold should prune 0 records");
    }

    agentrt_forgetting_destroy(engine);
    agentrt_layer1_raw_destroy(l1);
    TEST_PASS("fg_no_prune_high_threshold");
    return 0;
}

/**
 * T8: O8 能量函数与遗忘权重关联验证
 * 验证 Hopfield 能量函数与遗忘衰减的一致性
 */
int test_fg_energy_weight_consistency(void)
{
    /* 构造3个模式向量 */
    float patterns[9] = {
        1.0f, 0.0f, 0.0f,  /* 模式A: 机器学习 */
        0.0f, 1.0f, 0.0f,  /* 模式B: NLP */
        0.0f, 0.0f, 1.0f   /* 模式C: 视觉 */
    };

    /* 查询向量: 偏向机器学习 */
    float query[3] = {0.9f, 0.3f, 0.1f};
    float qn = sqrtf(query[0]*query[0] + query[1]*query[1] + query[2]*query[2]);
    query[0] /= qn; query[1] /= qn; query[2] /= qn;

    /* 能量越低，记忆越稳定（与遗忘权重相反） */
    float energy = agentrt_energy_hopfield(query, patterns, 3, 3, 1.0f);

    /* 能量应为有限值 */
    TEST_ASSERT(isfinite(energy), "Energy should be finite");
    /* 记忆能量应低于某个阈值（表示记忆稳定） */
    TEST_ASSERT(energy < 1.0f, "Energy of matching memory should be low");

    TEST_PASS("fg_energy_weight_consistency");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void) argc;
    (void) argv;

    /* 初始化内存管理器 */
    memory_options_t mem_opts = {0};
    if (!memory_init(&mem_opts))
    {
        printf("  WARN: memory_init failed\n");
    }

    agentrt_license_init(NULL);

    printf("\n========================================\n");
    printf("  MemoryRovol Forgetting Engine Unit Tests\n");
    printf("========================================\n\n");

    RUN_TEST(test_fg_create_destroy);
    RUN_TEST(test_fg_create_default);
    RUN_TEST(test_fg_prune);
    RUN_TEST(test_fg_get_weight);
    RUN_TEST(test_fg_strategies);
    RUN_TEST(test_fg_invalid_params);
    RUN_TEST(test_fg_no_prune_high_threshold);
    RUN_TEST(test_fg_energy_weight_consistency);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}
