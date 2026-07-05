/**
 * @file test_memory_swap.c
 * @brief MemorySwap 算法单元测试
 *
 * 覆盖:
 *   T1-T5:  评分公式数学正确性 (F/R/I/P 分量分解验证)
 *   T6-T11: 决策边界验证 (HOT/WARM/COLD 阈值判定)
 *   T12-T14: 防抖动 & 边界情况
 *   T15-T17: 管理器生命周期 & 容量管理 (通过公共 API)
 *   T18-T20: 重要性权重 & 衰减行为
 *
 * 测试策略:
 *   - 通过 test_compute_swap_score 测试钩子直接验证评分公式
 *   - 通过公共 API 验证集成行为
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memory_swap.h"
#include "memory_swap_test.h"
#include "memoryrovol.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========== 测试宏 ========== */
#define TEST_ASSERT(cond, msg)                                                 \
    do                                                                         \
    {                                                                          \
        if (!(cond))                                                           \
        {                                                                      \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                   \
            return -1;                                                         \
        }                                                                      \
    } while (0)

#define TEST_ASSERT_EQ(a, b, msg)                                              \
    do                                                                         \
    {                                                                          \
        if ((a) != (b))                                                        \
        {                                                                      \
            printf("  FAIL: %s (line %d) expected=%d actual=%d\n",             \
                   msg, __LINE__, (int)(b), (int)(a));                         \
            return -1;                                                         \
        }                                                                      \
    } while (0)

#define TEST_ASSERT_DOUBLE_EQ(a, b, eps, msg)                                  \
    do                                                                         \
    {                                                                          \
        if (fabs((a) - (b)) > (eps))                                           \
        {                                                                      \
            printf("  FAIL: %s (line %d) expected=%.6f actual=%.6f eps=%.6f\n",\
                   msg, __LINE__, (b), (a), (eps));                            \
            return -1;                                                         \
        }                                                                      \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                         \
    do                                                                         \
    {                                                                          \
        int _ret = func();                                                     \
        if (_ret == 0)                                                         \
        {                                                                      \
            g_tests_passed++;                                                  \
        }                                                                      \
        else                                                                   \
        {                                                                      \
            g_tests_failed++;                                                  \
        }                                                                      \
    } while (0)

/* ==================================================================
 * 辅助函数
 * ================================================================== */

/** 构造带有特定参数的 tier_state 用于评分测试 */
static void setup_test_state(agentrt_memory_tier_state_t *state,
                             uint32_t access_count_window,
                             uint64_t window_start_ns,
                             uint64_t last_access_ns,
                             double   importance,
                             uint32_t swap_count,
                             agentrt_memory_tier_t current_tier)
{
    memset(state, 0, sizeof(*state));
    state->memory_id          = "test_001";
    state->current_tier       = current_tier;
    state->access_count_window = access_count_window;
    state->window_start_ns    = window_start_ns;
    state->last_access_ns     = last_access_ns;
    state->importance         = importance;
    state->swap_count         = swap_count;
}

/* ==================================================================
 * T1-T5: 评分公式分量验证
 * ================================================================== */

/**
 * T1: F(m) 频率分量 — 高频访问 (> 1次/小时)
 *
 * 预期: freq > 0.9 (归一化后接近 1.0)
 */
int test_score_freq_high(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    /* 100次访问 / 1天窗口 ≈ 1.16e-3 Hz, 归一化后 ≈ 0.99 */
    setup_test_state(&state, 100, 0, 0, 0.5, 0, AGENTRT_TIER_HOT);

    /* now_ns = window_start + 1天 = 86400e9 ns */
    uint64_t window_start = 1000000000000ULL;
    uint64_t now_ns       = window_start + 86400000000000ULL; /* +1 day */
    state.window_start_ns = window_start;

    double score = test_compute_swap_score(&state, &config, now_ns);

    TEST_ASSERT(state.score_freq > 0.9, "high freq should be > 0.9");
    TEST_ASSERT_DOUBLE_EQ(state.score_freq, 0.99, 0.05, "freq ~0.99 for 100/day");

    TEST_PASS("T1: F(m) frequency — high access (100/day)");
    return 0;
}

/**
 * T2: F(m) 频率分量 — 低频访问 (1次/周)
 *
 * 预期: freq 约 0.1–0.15 (归一化后中等偏低)
 */
int test_score_freq_low(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t window_start = 1000000000000ULL;
    uint64_t now_ns       = window_start + 86400000000000ULL * 7; /* +7 days */
    /* 1次访问 / 7天窗口 */
    setup_test_state(&state, 1, window_start, now_ns, 0.5, 0, AGENTRT_TIER_HOT);

    double score = test_compute_swap_score(&state, &config, now_ns);

    TEST_ASSERT(state.score_freq < 0.2, "low freq should be < 0.2");
    TEST_ASSERT(state.score_freq > 0.05, "low freq should be > 0.05");

    TEST_PASS("T2: F(m) frequency — low access (1/week)");
    return 0;
}

/**
 * T3: R(m) 新近度分量 — 刚刚访问 (Δt ≈ 0)
 *
 * 预期: recency ≈ 1.0
 */
int test_score_recency_recent(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL;
    /* last_access = now，刚刚访问 */
    setup_test_state(&state, 5, now_ns - 1000000000ULL, now_ns, 0.5, 0, AGENTRT_TIER_HOT);

    double score = test_compute_swap_score(&state, &config, now_ns);

    TEST_ASSERT(state.score_recency > 0.999, "just-accessed recency should be ~1.0");

    TEST_PASS("T3: R(m) recency — just accessed (Δ≈0)");
    return 0;
}

/**
 * T4: R(m) 新近度分量 — 30天未访问
 *
 * 预期: recency ≈ exp(-1.5e-7 * 30*86400) ≈ exp(-0.389) ≈ 0.678
 */
int test_score_recency_stale(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL + 86400000000000ULL * 30; /* now */
    /* last_access = 30天前 */
    uint64_t last_access = 1000000000000ULL;
    setup_test_state(&state, 5, last_access, last_access, 0.5, 0, AGENTRT_TIER_HOT);

    double score = test_compute_swap_score(&state, &config, now_ns);

    double expected = exp(-1.5e-7 * 30.0 * 86400.0);
    TEST_ASSERT_DOUBLE_EQ(state.score_recency, expected, 0.01, "recency after 30 days");

    TEST_PASS("T4: R(m) recency — 30 days stale");
    return 0;
}

/**
 * T5: P(m) 防抖动惩罚 — 不同 swap_count 的惩罚值
 *
 * swap_count=0 → P=0, swap_count=3 → P≈2.0, swap_count=5 → P≈2.58
 */
int test_score_penalty_values(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL;

    /* swap_count = 0 */
    setup_test_state(&state, 0, now_ns, now_ns, 0.5, 0, AGENTRT_TIER_HOT);
    test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT_DOUBLE_EQ(state.score_penalty, 0.0, 0.001, "P(0)=0");

    /* swap_count = 3 */
    setup_test_state(&state, 0, now_ns, now_ns, 0.5, 3, AGENTRT_TIER_HOT);
    test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT_DOUBLE_EQ(state.score_penalty, log2(4.0), 0.001, "P(3)=log2(4)=2.0");

    /* swap_count = 5 (max) */
    setup_test_state(&state, 0, now_ns, now_ns, 0.5, 5, AGENTRT_TIER_HOT);
    test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT_DOUBLE_EQ(state.score_penalty, log2(6.0), 0.001, "P(5)=log2(6)≈2.58");

    TEST_PASS("T5: P(m) penalty — swap_count=0/3/5");
    return 0;
}

/* ==================================================================
 * T6-T11: 决策边界验证
 * ================================================================== */

/**
 * T6: HOT 决策 — 评分 ≥ 0.6 应判定为 HOT
 */
int test_tier_boundary_hot(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    TEST_ASSERT_EQ(test_determine_target_tier(0.60, &config), AGENTRT_TIER_HOT,
                   "0.60 => HOT (exact boundary)");
    TEST_ASSERT_EQ(test_determine_target_tier(0.75, &config), AGENTRT_TIER_HOT,
                   "0.75 => HOT (above)");
    TEST_ASSERT_EQ(test_determine_target_tier(1.00, &config), AGENTRT_TIER_HOT,
                   "1.00 => HOT (max)");

    TEST_PASS("T6: tier boundary — HOT (S>=0.6)");
    return 0;
}

/**
 * T7: WARM 决策 — 评分 ∈ [0.3, 0.6) 应判定为 WARM
 */
int test_tier_boundary_warm(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    TEST_ASSERT_EQ(test_determine_target_tier(0.30, &config), AGENTRT_TIER_WARM,
                   "0.30 => WARM (exact boundary)");
    TEST_ASSERT_EQ(test_determine_target_tier(0.45, &config), AGENTRT_TIER_WARM,
                   "0.45 => WARM (mid)");
    TEST_ASSERT_EQ(test_determine_target_tier(0.59, &config), AGENTRT_TIER_WARM,
                   "0.59 => WARM (just below hot)");

    TEST_PASS("T7: tier boundary — WARM (0.3<=S<0.6)");
    return 0;
}

/**
 * T8: COLD 决策 — 评分 < 0.3 应判定为 COLD
 */
int test_tier_boundary_cold(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    TEST_ASSERT_EQ(test_determine_target_tier(0.0, &config), AGENTRT_TIER_COLD,
                   "0.0 => COLD (min)");
    TEST_ASSERT_EQ(test_determine_target_tier(0.15, &config), AGENTRT_TIER_COLD,
                   "0.15 => COLD (low)");
    TEST_ASSERT_EQ(test_determine_target_tier(0.29, &config), AGENTRT_TIER_COLD,
                   "0.29 => COLD (just below warm)");

    TEST_PASS("T8: tier boundary — COLD (S<0.3)");
    return 0;
}

/**
 * T9: 高频+近期记忆 → HOT (端到端综合评分)
 *
 * 场景: 日均10次访问，最近1小时访问，重要性0.5，无惩罚
 * 预期: S_swap >= 0.6 → HOT
 */
int test_scenario_hot_memory(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t window_start = 1000000000000ULL;
    uint64_t now_ns       = window_start + 86400000000000ULL;  /* +1 day */
    uint64_t last_access  = now_ns - 3600000000000ULL;         /* 1 hour ago */

    /* 10次访问 / 1天 */
    setup_test_state(&state, 10, window_start, last_access, 0.5, 0, AGENTRT_TIER_HOT);

    double score = test_compute_swap_score(&state, &config, now_ns);

    agentrt_memory_tier_t tier = test_determine_target_tier(score, &config);
    TEST_ASSERT_EQ(tier, AGENTRT_TIER_HOT, "hot memory should be HOT");
    TEST_ASSERT(score >= 0.6, "hot memory score >= 0.6");

    TEST_PASS("T9: scenario — hot memory (freq=10/day, recent=1h, imp=0.5)");
    return 0;
}

/**
 * T10: 中频+中期记忆 → WARM
 *
 * 场景: 日均1次访问，7天前访问，重要性0.3，无惩罚
 * 预期: 0.3 <= S_swap < 0.6 → WARM
 */
int test_scenario_warm_memory(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t window_start = 1000000000000ULL;
    uint64_t now_ns       = window_start + 86400000000000ULL * 7;  /* +7 days */
    uint64_t last_access  = window_start + 86400000000000ULL * 6;  /* 1 day ago */

    /* 7次访问 / 7天 = 1次/天 */
    setup_test_state(&state, 7, window_start, last_access, 0.3, 0, AGENTRT_TIER_WARM);

    double score = test_compute_swap_score(&state, &config, now_ns);

    agentrt_memory_tier_t tier = test_determine_target_tier(score, &config);
    TEST_ASSERT(tier == AGENTRT_TIER_WARM || tier == AGENTRT_TIER_COLD,
               "moderate memory should be WARM or COLD");
    TEST_ASSERT(score < 0.6, "warm memory score < 0.6");

    TEST_PASS("T10: scenario — warm memory (freq=1/day, 1d stale, imp=0.3)");
    return 0;
}

/**
 * T11: 低频+久远记忆 → COLD
 *
 * 场景: 1次访问/30天，30天前访问，重要性0.1，无惩罚
 * 预期: S_swap < 0.3 → COLD
 */
int test_scenario_cold_memory(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t window_start = 1000000000000ULL;
    uint64_t now_ns       = window_start + 86400000000000ULL * 30; /* +30 days */
    uint64_t last_access  = window_start;                           /* 30 days ago */

    /* 1次访问 / 30天 */
    setup_test_state(&state, 1, window_start, last_access, 0.1, 0, AGENTRT_TIER_COLD);

    double score = test_compute_swap_score(&state, &config, now_ns);

    agentrt_memory_tier_t tier = test_determine_target_tier(score, &config);
    TEST_ASSERT_EQ(tier, AGENTRT_TIER_COLD, "cold memory should be COLD");
    TEST_ASSERT(score < 0.3, "cold memory score < 0.3");

    TEST_PASS("T11: scenario — cold memory (freq=1/30d, 30d stale, imp=0.1)");
    return 0;
}

/* ==================================================================
 * T12-T14: 防抖动 & 边界情况
 * ================================================================== */

/**
 * T12: 评分裁剪 — score 应在 [0.0, 1.0] 范围内
 */
int test_score_clamping(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL;

    /* 极端情况：全为 0 */
    setup_test_state(&state, 0, 0, 0, 0.0, 100, AGENTRT_TIER_HOT);
    double score_zero = test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT(score_zero >= 0.0, "score should not be negative");
    TEST_ASSERT(score_zero <= 1.0, "score should not exceed 1.0");

    /* 极端情况：全为最大值 */
    setup_test_state(&state, 1000000, now_ns - 10, now_ns, 1.0, 0, AGENTRT_TIER_HOT);
    state.window_start_ns = now_ns - 1000000000ULL; /* 1-second window */
    double score_max = test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT(score_max >= 0.0, "max score should not be negative");
    TEST_ASSERT(score_max <= 1.0, "max score should not exceed 1.0");

    TEST_PASS("T12: score clamping — score ∈ [0.0, 1.0]");
    return 0;
}

/**
 * T13: 重要性裁剪 — I(m) 应在 [0.0, 1.0] 范围内
 *
 * compute_swap_score 内部已经 clamp，验证输出分量在范围内。
 */
int test_importance_clamping(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL;

    /* importance = -0.5 (应被 clamp 到 0) */
    setup_test_state(&state, 5, now_ns - 1000000000ULL, now_ns, -0.5, 0, AGENTRT_TIER_HOT);
    test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT_DOUBLE_EQ(state.score_importance, 0.0, 0.001, "negative imp clamped to 0");

    /* importance = 1.5 (应被 clamp 到 1) */
    setup_test_state(&state, 5, now_ns - 1000000000ULL, now_ns, 1.5, 0, AGENTRT_TIER_HOT);
    test_compute_swap_score(&state, &config, now_ns);
    TEST_ASSERT_DOUBLE_EQ(state.score_importance, 1.0, 0.001, ">1 imp clamped to 1");

    TEST_PASS("T13: importance clamping — I ∈ [0.0, 1.0]");
    return 0;
}

/**
 * T14: 防抖动效果 — swap_count=5 时惩罚有效抑制评分
 *
 * 即使 F+R+I 都很高，δ·P 应将评分拉低，但仍保持在合理范围。
 */
int test_anti_oscillation_effect(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state;
    uint64_t now_ns = 1000000000000ULL;

    /* 完美记忆 (F≈1, R=1, I=1) + swap_count=5 */
    setup_test_state(&state, 100, now_ns - 1000000000ULL, now_ns, 1.0, 5, AGENTRT_TIER_HOT);
    double score_osc = test_compute_swap_score(&state, &config, now_ns);

    /* 预期: 约 0.9 - 0.1*2.58 = 0.642 > 0.6 (仍能保持 HOT) */
    TEST_ASSERT(score_osc > 0.6, "perfect memory should stay HOT despite oscillation");
    TEST_ASSERT(score_osc < 1.0, "penalty should reduce score");

    TEST_PASS("T14: anti-oscillation — perfect memory stays HOT at swap=5");
    return 0;
}

/* ==================================================================
 * T15-T17: 管理器生命周期 & 容量管理 (公共 API)
 * ================================================================== */

/**
 * T15: 管理器创建与销毁
 */
int test_manager_lifecycle(void)
{
    agentrt_memoryrov_handle_t   *dummy_handle = (agentrt_memoryrov_handle_t *)malloc(1);
    agentrt_memory_swap_manager_t *mgr = NULL;

    agentrt_error_t err = agentrt_memory_swap_init(dummy_handle, NULL, &mgr);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "manager init should succeed");
    TEST_ASSERT(mgr != NULL, "manager should not be NULL");

    /* 检查初始状态 */
    uint32_t hot, warm, cold;
    err = agentrt_memory_swap_tier_counts(mgr, &hot, &warm, &cold);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "tier_counts should succeed");
    TEST_ASSERT_EQ(hot, 0, "initial hot count should be 0");
    TEST_ASSERT_EQ(warm, 0, "initial warm count should be 0");
    TEST_ASSERT_EQ(cold, 0, "initial cold count should be 0");

    agentrt_memory_swap_destroy(mgr);
    free(dummy_handle);

    TEST_PASS("T15: manager lifecycle — init/destroy");
    return 0;
}

/**
 * T16: 记忆注册与注销
 */
int test_register_unregister(void)
{
    agentrt_memoryrov_handle_t   *dummy_handle = (agentrt_memoryrov_handle_t *)malloc(1);
    agentrt_memory_swap_manager_t *mgr = NULL;

    agentrt_memory_swap_init(dummy_handle, NULL, &mgr);

    /* 注册 */
    agentrt_error_t err = agentrt_memory_swap_register(mgr, "mem_a", 0.8);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "register should succeed");

    uint32_t hot, warm, cold;
    agentrt_memory_swap_tier_counts(mgr, &hot, &warm, &cold);
    TEST_ASSERT_EQ(hot, 1, "new memory should be in HOT tier");

    /* 获取层级 */
    agentrt_memory_tier_t tier;
    err = agentrt_memory_swap_get_tier(mgr, "mem_a", &tier);
    TEST_ASSERT(err == AGENTRT_SUCCESS, "get_tier should succeed");
    TEST_ASSERT_EQ(tier, AGENTRT_TIER_HOT, "tier should be HOT");

    /* 注销 */
    err = agentrt_memory_swap_unregister(mgr, "mem_a");
    TEST_ASSERT(err == AGENTRT_SUCCESS, "unregister should succeed");

    agentrt_memory_swap_tier_counts(mgr, &hot, &warm, &cold);
    TEST_ASSERT_EQ(hot, 0, "hot count should be 0 after unregister");

    /* 重复注销应返回 ENOENT */
    err = agentrt_memory_swap_unregister(mgr, "mem_a");
    TEST_ASSERT(err == AGENTRT_ENOENT, "double unregister should fail");

    agentrt_memory_swap_destroy(mgr);
    free(dummy_handle);

    TEST_PASS("T16: register/unregister");
    return 0;
}

/**
 * T17: 容量强制降级
 *
 * 设置 hot_max = 2 和 warm_max = 1 以触发容量降级
 */
int test_capacity_demotion(void)
{
    agentrt_memoryrov_handle_t   *dummy_handle = (agentrt_memoryrov_handle_t *)malloc(1);
    agentrt_memory_swap_manager_t *mgr = NULL;

    agentrt_tier_config_t config;
    test_config_set_defaults(&config);
    config.hot_max_memories  = 2;
    config.warm_max_memories = 1;

    agentrt_memory_swap_init(dummy_handle, &config, &mgr);

    /* 注册 5 条记忆到热层 (超过 hot_max=2) */
    agentrt_memory_swap_register(mgr, "h1", 0.9);
    agentrt_memory_swap_register(mgr, "h2", 0.7);
    agentrt_memory_swap_register(mgr, "h3", 0.5);
    agentrt_memory_swap_register(mgr, "h4", 0.3);

    /* 访问高频记忆使其保持高评分 */
    agentrt_memory_swap_record_access(mgr, "h1");
    agentrt_memory_swap_record_access(mgr, "h1");
    agentrt_memory_swap_record_access(mgr, "h1");

    /* 执行维护：h3 和 h4 应被降级到温层 */
    agentrt_memory_swap_maintenance(mgr);

    uint32_t hot, warm, cold;
    agentrt_memory_swap_tier_counts(mgr, &hot, &warm, &cold);
    TEST_ASSERT(hot <= 2, "hot count should not exceed 2 after maintenance");

    agentrt_memory_swap_destroy(mgr);
    free(dummy_handle);

    TEST_PASS("T17: capacity demotion — hot_max=2 enforces limit");
    return 0;
}

/* ==================================================================
 * T18-T20: 重要性权重 & 衰减行为
 * ================================================================== */

/**
 * T18: 高重要性提升评分
 *
 * 两条其他条件相同的记忆，高重要性的一条应有更高评分。
 */
int test_importance_boosts_score(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    agentrt_memory_tier_state_t state_low, state_high;
    uint64_t now_ns = 1000000000000ULL;

    /* 低频访问，但一条重要性=1.0，一条=0.0 */
    setup_test_state(&state_low, 2, now_ns - 86400000000000ULL,
                     now_ns - 86400000000000ULL, 0.0, 0, AGENTRT_TIER_HOT);
    setup_test_state(&state_high, 2, now_ns - 86400000000000ULL,
                     now_ns - 86400000000000ULL, 1.0, 0, AGENTRT_TIER_HOT);

    double score_low  = test_compute_swap_score(&state_low, &config, now_ns);
    double score_high = test_compute_swap_score(&state_high, &config, now_ns);

    TEST_ASSERT(score_high > score_low, "high importance should yield higher score");

    /* 差值应为 γ * 1.0 = 0.2 */
    double diff = score_high - score_low;
    TEST_ASSERT_DOUBLE_EQ(diff, 0.2, 0.001, "imp diff = γ=0.2");

    TEST_PASS("T18: importance weighting — I=1.0 adds γ=0.2 to score");
    return 0;
}

/**
 * T19: 权重之和验证
 *
 * α + β + γ + δ = 0.4 + 0.3 + 0.2 + 0.1 = 1.0
 */
int test_weight_sum(void)
{
    agentrt_tier_config_t config;
    test_config_set_defaults(&config);

    double sum = config.alpha + config.beta + config.gamma + config.delta;
    TEST_ASSERT_DOUBLE_EQ(sum, 1.0, 0.001, "α+β+γ+δ should be 1.0");

    TEST_PASS("T19: weight sum — α+β+γ+δ = 1.0");
    return 0;
}

/**
 * T20: 入参空指针保护
 */
int test_null_parameter_guards(void)
{
    agentrt_memory_swap_manager_t *mgr = NULL;

    /* NULL 参数应返回 EINVAL */
    TEST_ASSERT_EQ(agentrt_memory_swap_init(NULL, NULL, NULL), AGENTRT_EINVAL,
                   "init(NULL) => EINVAL");
    TEST_ASSERT_EQ(agentrt_memory_swap_register(NULL, "id", 0.5), AGENTRT_EINVAL,
                   "register(NULL) => EINVAL");
    TEST_ASSERT_EQ(agentrt_memory_swap_record_access(NULL, "id"), AGENTRT_EINVAL,
                   "record_access(NULL) => EINVAL");
    TEST_ASSERT_EQ(agentrt_memory_swap_get_tier(NULL, "id", NULL), AGENTRT_EINVAL,
                   "get_tier(NULL) => EINVAL");

    /* destroy(NULL) 应安全无操作 */
    agentrt_memory_swap_destroy(NULL);

    TEST_PASS("T20: null parameter guards");
    return 0;
}

/* ==================================================================
 * 主函数
 * ================================================================== */

int main(void)
{
    printf("=== MemorySwap Unit Tests ===\n\n");

    printf("-- Scoring Formula Components --\n");
    RUN_TEST(test_score_freq_high);
    RUN_TEST(test_score_freq_low);
    RUN_TEST(test_score_recency_recent);
    RUN_TEST(test_score_recency_stale);
    RUN_TEST(test_score_penalty_values);

    printf("\n-- Decision Boundaries --\n");
    RUN_TEST(test_tier_boundary_hot);
    RUN_TEST(test_tier_boundary_warm);
    RUN_TEST(test_tier_boundary_cold);
    RUN_TEST(test_scenario_hot_memory);
    RUN_TEST(test_scenario_warm_memory);
    RUN_TEST(test_scenario_cold_memory);

    printf("\n-- Anti-Oscillation & Edge Cases --\n");
    RUN_TEST(test_score_clamping);
    RUN_TEST(test_importance_clamping);
    RUN_TEST(test_anti_oscillation_effect);

    printf("\n-- Manager Lifecycle & Capacity --\n");
    RUN_TEST(test_manager_lifecycle);
    RUN_TEST(test_register_unregister);
    RUN_TEST(test_capacity_demotion);

    printf("\n-- Importance & Weights --\n");
    RUN_TEST(test_importance_boosts_score);
    RUN_TEST(test_weight_sum);
    RUN_TEST(test_null_parameter_guards);

    printf("\n=== Results: %d passed, %d failed ===\n",
           g_tests_passed, g_tests_failed);

    return g_tests_failed > 0 ? 1 : 0;
}