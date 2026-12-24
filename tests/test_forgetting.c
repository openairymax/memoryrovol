/**
 * @file test_forgetting.c
 * @brief 遗忘引擎单元测试
 *
 * 覆盖: create/destroy, prune, get_weight, 策略配置,
 *       自动遗忘启动/停止, 边界条件
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "forgetting.h"
#include "layer1_raw.h"
#include "license.h"
#include "retrieval.h"
#include "airy_rt.h"

#include <math.h>
#include <stdint.h>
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

/* 确认遗忘引擎的授权门禁：未授权时创建必须返回 ELICENSE 且不产出引擎。
 * 返回值 1 表示已覆盖未授权分支，调用方可直接结束用例；0 表示已授权继续完整契约。 */
static int fg_gate_unlicensed(airy_mr_l1_t *l1, const char *name)
{
    if (airy_mr_license_check_feature(AIRY_FEATURE_FORGETTING))
        return 0;
    airy_mr_forgetting_config_t cfg = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                       .lambda             = 0.1,
                                       .threshold          = 0.15,
                                       .min_access         = 1,
                                       .check_interval_sec = 3600,
                                       .archive_path       = NULL};
    airy_mr_forgetting_engine_t *engine = NULL;
    airy_err_t              err = airy_mr_forgetting_create(&cfg, l1, NULL, NULL, &engine);
    if (err != AIRY_ELICENSE || engine != NULL)
    {
        printf("  FAIL: %s unlicensed gate (err=%d engine=%p) line %d\n", name, (int) err,
               (void *) engine, __LINE__);
        airy_mr_forgetting_destroy(engine);
        return -1;
    }
    void *rdata = NULL;
    size_t rlen = 0;
    err = airy_mr_forgetting_revive((airy_mr_forgetting_engine_t *) (uintptr_t) 1, "rec_a",
                                    &rdata, &rlen);
    if (err != AIRY_ELICENSE || rdata != NULL || rlen != 0)
    {
        printf("  FAIL: %s unlicensed revive (err=%d) line %d\n", name, (int) err, __LINE__);
        return -1;
    }
    printf("  PASS: %s (unlicensed gate)\n", name);
    return 1;
}

static airy_mr_l1_t *create_test_l1(void)
{
    airy_mr_l1_t *l1  = NULL;
    airy_err_t       err = airy_mr_l1_create_async(NULL, 1024, 2, &l1);
    return (err == AIRY_SUCCESS) ? l1 : NULL;
}

static void add_test_records(airy_mr_l1_t *l1, int count)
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
        airy_mr_l1_write(l1, key, val, strlen(val));
    }
}

/* ========== 测试用例 ========== */

/**
 * T1: 创建和销毁遗忘引擎
 */
int test_fg_create_destroy(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    {
        int _gate = fg_gate_unlicensed(l1, "fg_create_destroy");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }
    airy_mr_forgetting_config_t config = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                          .lambda             = 0.1,
                                          .threshold          = 0.15,
                                          .min_access         = 2,
                                          .check_interval_sec = 3600,
                                          .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    airy_err_t              err    = airy_mr_forgetting_create(&config, l1, NULL, NULL, &engine);
    TEST_ASSERT(err == AIRY_SUCCESS, "create should succeed");
    TEST_ASSERT(engine != NULL, "engine should not be NULL");

    airy_mr_forgetting_destroy(engine);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_create_destroy");
    return 0;
}

/**
 * T2: 使用默认配置创建
 */
int test_fg_create_default(void)
{
    airy_mr_l1_t *l1 = create_test_l1();

    {
        int _gate = fg_gate_unlicensed(l1, "fg_create_default");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }
    airy_mr_forgetting_engine_t *engine = NULL;
    airy_err_t              err    = airy_mr_forgetting_create(NULL, l1, NULL, NULL, &engine);
    TEST_ASSERT(err == AIRY_SUCCESS || engine != NULL, "create with default config should work");

    if (engine)
        airy_mr_forgetting_destroy(engine);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_create_default");
    return 0;
}

/**
 * T3: Prune操作 - 裁剪低权重记忆
 */
int test_fg_prune(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");

    {
        int _gate = fg_gate_unlicensed(l1, "fg_prune");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }
    add_test_records(l1, 20);

    airy_mr_forgetting_config_t config = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                          .lambda             = 0.5,
                                          .threshold          = 0.3,
                                          .min_access         = 1,
                                          .check_interval_sec = 60,
                                          .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    airy_err_t              c_err  = airy_mr_forgetting_create(&config, l1, NULL, NULL, &engine);
    TEST_ASSERT(c_err == AIRY_SUCCESS, "create engine for prune test");

    uint32_t        pruned = 0;
    airy_err_t p_err  = airy_mr_forgetting_prune(engine, &pruned);
    TEST_ASSERT(p_err == AIRY_SUCCESS || p_err == AIRY_ELICENSE, "prune should succeed or license");
    printf("    (pruned=%u records, err=%d)\n", pruned, (int) p_err);

    airy_mr_forgetting_destroy(engine);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_prune");
    return 0;
}

/**
 * T4: 获取记录权重
 */
int test_fg_get_weight(void)
{
    airy_mr_l1_t *l1 = create_test_l1();

    const char *id = "weight_test_id";
    airy_mr_l1_write(l1, id, "test content for weight check", 28);

    airy_mr_forgetting_config_t config = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                          .lambda             = 0.05,
                                          .threshold          = 0.1,
                                          .min_access         = 1,
                                          .check_interval_sec = 300,
                                          .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    airy_mr_forgetting_create(&config, l1, NULL, NULL, &engine);

    float           weight = 0.0f;
    airy_err_t w_err  = airy_mr_forgetting_get_weight(engine, id, &weight);

    if (w_err == AIRY_SUCCESS)
    {
        TEST_ASSERT(weight >= 0.0f && weight <= 1.0f, "weight should be in [0, 1]");
        printf("    (weight=%.4f)\n", weight);
    }
    else
    {
        printf("  NOTE: get_weight returned %d\n", w_err);
    }

    airy_mr_forgetting_destroy(engine);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_get_weight");
    return 0;
}

/**
 * T4b: 单调钟时间戳跨重启后的年龄计算不得下溢
 */
int test_fg_age_underflow(void)
{
    extern double mr_age_sec(uint64_t last_access, uint64_t now);

    TEST_ASSERT(mr_age_sec(2000ULL, 1000ULL) == 0.0, "future stamp must clamp to zero age");
    TEST_ASSERT(mr_age_sec(0ULL, 1000ULL) == 0.0, "unset stamp must clamp to zero age");
    TEST_ASSERT(fabs(mr_age_sec(1000ULL, 3000001000ULL) - 3.0) < 1e-9, "normal age in seconds");

    TEST_PASS("fg_age_underflow");
    return 0;
}

/**
 * T5: 不同遗忘策略
 */
int test_fg_strategies(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    {
        int _gate = fg_gate_unlicensed(l1, "fg_strategies");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }
    add_test_records(l1, 10);
    airy_mr_forget_strategy_t strategies[] = {
        AIRY_FORGET_EBBINGHAUS, AIRY_FORGET_LINEAR, AIRY_FORGET_ACCESS_BASED};

    const char *strategy_names[] = {"Ebbinghaus", "Linear", "Access-Based"};

    for (size_t s = 0; s < sizeof(strategies) / sizeof(strategies[0]); s++)
    {
        airy_mr_forgetting_config_t cfg = {.strategy           = strategies[s],
                                           .lambda             = 0.1,
                                           .threshold          = 0.2,
                                           .min_access         = 1,
                                           .check_interval_sec = 100,
                                           .archive_path       = NULL};

        airy_mr_forgetting_engine_t *eng = NULL;
        airy_err_t              err = airy_mr_forgetting_create(&cfg, l1, NULL, NULL, &eng);
        TEST_ASSERT(err == AIRY_SUCCESS || eng != NULL, "each strategy should be creatable");

        if (eng)
        {
            uint32_t p = 0;
            airy_mr_forgetting_prune(eng, &p);
            airy_mr_forgetting_destroy(eng);
        }
        printf("    strategy[%s]: OK\n", strategy_names[s]);
    }

    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_strategies");
    return 0;
}

/**
 * T5b: min_access == 0 表示不设访问门槛，权重必须为 1（不得全量裁剪）
 */
int test_fg_access_min_zero(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    {
        int _gate = fg_gate_unlicensed(l1, "fg_access_min_zero");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }

    airy_mr_forgetting_config_t cfg = {.strategy           = AIRY_FORGET_ACCESS_BASED,
                                       .lambda             = 0.1,
                                       .threshold          = 0.5,
                                       .min_access         = 0,
                                       .check_interval_sec = 100,
                                       .archive_path       = NULL};

    airy_mr_forgetting_engine_t *eng = NULL;
    airy_err_t err = airy_mr_forgetting_create(&cfg, l1, NULL, NULL, &eng);
    TEST_ASSERT(err == AIRY_SUCCESS && eng != NULL, "engine should be created");

    const char *id = "record-min-zero";
    airy_mr_l1_write(l1, id, "record for disabled access threshold", 36);

    float      w  = -1.0f;
    airy_err_t ge = airy_mr_forgetting_get_weight(eng, id, &w);
    TEST_ASSERT(ge == AIRY_SUCCESS, "get_weight should succeed");
    TEST_ASSERT(w == 1.0f, "min_access=0 must retain records");

    airy_mr_forgetting_destroy(eng);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_access_min_zero");
    return 0;
}

/**
 * T6: 无效参数边界测试
 */
int test_fg_invalid_params(void)
{
    airy_mr_l1_t *l1 = create_test_l1();

    airy_mr_forgetting_engine_t *eng = NULL;

    airy_err_t e1 = airy_mr_forgetting_create(NULL, NULL, NULL, NULL, &eng);
    TEST_ASSERT(e1 != AIRY_SUCCESS, "NULL layer1 should fail or handle gracefully");

    uint32_t        pruned = 0;
    airy_err_t e2     = airy_mr_forgetting_prune(NULL, &pruned);
    TEST_ASSERT(e2 != AIRY_SUCCESS, "prune NULL should fail");

    float           w  = 0;
    airy_err_t e3 = airy_mr_forgetting_get_weight(NULL, "id", &w);
    TEST_ASSERT(e3 != AIRY_SUCCESS, "get_weight NULL should fail");

    airy_mr_forgetting_stop_auto(NULL);
    airy_mr_forgetting_destroy(NULL);

    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_invalid_params");
    return 0;
}

/**
 * T7: 高阈值不裁剪任何记录
 */
int test_fg_no_prune_high_threshold(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    {
        int _gate = fg_gate_unlicensed(l1, "fg_no_prune_high_threshold");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }
    add_test_records(l1, 10);
    airy_mr_forgetting_config_t config = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                          .lambda             = 0.001,
                                          .threshold          = 1.01,
                                          .min_access         = 1,
                                          .check_interval_sec = 9999,
                                          .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    airy_mr_forgetting_create(&config, l1, NULL, NULL, &engine);

    uint32_t        pruned = 999;
    airy_err_t p_err  = airy_mr_forgetting_prune(engine, &pruned);

    TEST_ASSERT(p_err == AIRY_SUCCESS || p_err == AIRY_ELICENSE, "prune should succeed or license");
    if (p_err == AIRY_SUCCESS)
    {
        TEST_ASSERT(pruned == 0, "high threshold should prune 0 records");
    }

    airy_mr_forgetting_destroy(engine);
    airy_mr_l1_destroy(l1);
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
    float energy = airy_mr_energy_hopfield(query, patterns, 3, 3, 1.0f);

    /* 能量应为有限值 */
    TEST_ASSERT(isfinite(energy), "Energy should be finite");
    /* 记忆能量应低于某个阈值（表示记忆稳定） */
    TEST_ASSERT(energy < 1.0f, "Energy of matching memory should be low");

    TEST_PASS("fg_energy_weight_consistency");
    return 0;
}

/**
 * T9: importance 参与衰减（W5）
 *
 * 同一时间年龄下，高 importance 记录的遗忘权重更高；importance 不高于
 * 基准时保持原有衰减速度（只保护、不加速遗忘）。
 */
int test_fg_importance_protect(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");
    {
        int _gate = fg_gate_unlicensed(l1, "fg_importance_protect");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }

    const char *storage = airy_mr_l1_get_storage_path(l1);
    TEST_ASSERT(storage != NULL && *storage != '\0', "storage path should be available");

    char db_path[512];
    snprintf(db_path, sizeof(db_path), "%s/importance.db", storage);

    airy_mr_raw_metadata_db_t *db = NULL;
    airy_err_t                err = airy_mr_raw_metadata_db_create(db_path, &db);
    TEST_ASSERT(err == AIRY_SUCCESS && db != NULL, "create metadata db");

    const char *ids[]   = {"imp_high", "imp_base", "imp_low"};
    double      imps[]  = {0.90, AIRY_MR_IMP_BASE, 0.30};
    /* 与生产写入端一致：持久化时间戳取墙钟，年龄也按墙钟计。
     * 单调钟在开机不足 60s 的宿主上会无符号下溢成"未来"时间戳。 */
    uint64_t    access  = airy_time_current_ns() - 60ULL * 1000000000ULL;

    for (size_t i = 0; i < 3; i++)
    {
        airy_mr_raw_metadata_t meta;
        memset(&meta, 0, sizeof(meta));
        meta.record_id   = (char *) ids[i];
        meta.created_ns  = access;
        meta.modified_ns = access;
        meta.last_access = access;
        meta.data_len    = 64;
        meta.data_size   = 64;
        meta.importance  = imps[i];
        TEST_ASSERT(airy_mr_raw_metadata_db_upsert(db, &meta) == AIRY_SUCCESS, "upsert metadata");
    }

    airy_mr_forgetting_config_t cfg = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                       .lambda             = 0.05,
                                       .threshold          = 0.1,
                                       .min_access         = 1,
                                       .check_interval_sec = 300,
                                       .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    err = airy_mr_forgetting_create(&cfg, l1, NULL, db, &engine);
    TEST_ASSERT(err == AIRY_SUCCESS && engine != NULL, "create engine with metadata db");

    float w_high = 0.0f, w_base = 0.0f, w_low = 0.0f;
    TEST_ASSERT(airy_mr_forgetting_get_weight(engine, ids[0], &w_high) == AIRY_SUCCESS, "weight high");
    TEST_ASSERT(airy_mr_forgetting_get_weight(engine, ids[1], &w_base) == AIRY_SUCCESS, "weight base");
    TEST_ASSERT(airy_mr_forgetting_get_weight(engine, ids[2], &w_low) == AIRY_SUCCESS, "weight low");

    TEST_ASSERT(w_high > w_base, "high importance should decay slower");
    TEST_ASSERT(fabsf(w_low - w_base) < 1e-6f, "below-base importance keeps original decay");
    printf("    (high=%.4f base=%.4f low=%.4f)\n", w_high, w_base, w_low);

    airy_mr_forgetting_destroy(engine);
    airy_mr_raw_metadata_db_destroy(db);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_importance_protect");
    return 0;
}

/**
 * T10: 旧版单调钟时间戳（低于墙钟下限）按"年龄未知"保留
 *
 * 旧版把单调钟纳秒落盘；升级后按墙钟求年龄会把它们判成数十年前并一次性
 * 裁剪。此处断言这类记录权重为 1（保留），而同期真实墙钟老记录照常衰减。
 */
int test_fg_legacy_stamp(void)
{
    airy_mr_l1_t *l1 = create_test_l1();
    TEST_ASSERT(l1 != NULL, "create L1");
    {
        int _gate = fg_gate_unlicensed(l1, "fg_legacy_stamp");
        if (_gate < 0)
            return -1;
        if (_gate > 0)
        {
            airy_mr_l1_destroy(l1);
            return 0;
        }
    }

    const char *storage = airy_mr_l1_get_storage_path(l1);
    TEST_ASSERT(storage != NULL && *storage != '\0', "storage path should be available");

    char db_path[512];
    snprintf(db_path, sizeof(db_path), "%s/legacy.db", storage);

    airy_mr_raw_metadata_db_t *db = NULL;
    airy_err_t                err = airy_mr_raw_metadata_db_create(db_path, &db);
    TEST_ASSERT(err == AIRY_SUCCESS && db != NULL, "create metadata db");

    uint64_t now     = airy_time_current_ns();
    const char *legacy = "stamp_legacy";
    const char *fresh  = "stamp_fresh";

    airy_mr_raw_metadata_t meta;
    memset(&meta, 0, sizeof(meta));
    meta.record_id   = (char *) legacy;
    meta.created_ns  = meta.modified_ns = meta.last_access = 1234567890ULL;
    meta.data_len    = 32;
    meta.data_size   = 32;
    meta.importance  = AIRY_MR_IMP_BASE;
    TEST_ASSERT(airy_mr_raw_metadata_db_upsert(db, &meta) == AIRY_SUCCESS, "upsert legacy stamp");

    memset(&meta, 0, sizeof(meta));
    meta.record_id   = (char *) fresh;
    meta.created_ns  = meta.modified_ns = meta.last_access = now - 120ULL * 1000000000ULL;
    meta.data_len    = 32;
    meta.data_size   = 32;
    meta.importance  = AIRY_MR_IMP_BASE;
    TEST_ASSERT(airy_mr_raw_metadata_db_upsert(db, &meta) == AIRY_SUCCESS, "upsert wall stamp");

    airy_mr_forgetting_config_t cfg = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                       .lambda             = 0.05,
                                       .threshold          = 0.1,
                                       .min_access         = 1,
                                       .check_interval_sec = 300,
                                       .archive_path       = NULL};

    airy_mr_forgetting_engine_t *engine = NULL;
    err = airy_mr_forgetting_create(&cfg, l1, NULL, db, &engine);
    TEST_ASSERT(err == AIRY_SUCCESS && engine != NULL, "create engine with metadata db");

    float w_legacy = 0.0f, w_fresh = 0.0f;
    TEST_ASSERT(airy_mr_forgetting_get_weight(engine, legacy, &w_legacy) == AIRY_SUCCESS, "legacy weight");
    TEST_ASSERT(airy_mr_forgetting_get_weight(engine, fresh, &w_fresh) == AIRY_SUCCESS, "fresh weight");
    TEST_ASSERT(fabsf(w_legacy - 1.0f) < 1e-6f, "legacy monotonic stamp must be kept");
    TEST_ASSERT(w_legacy > w_fresh, "real wall-clock age must still decay");

    airy_mr_forgetting_destroy(engine);
    airy_mr_raw_metadata_db_destroy(db);
    airy_mr_l1_destroy(l1);
    TEST_PASS("fg_legacy_stamp");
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

    airy_mr_license_init(NULL);

    printf("\n========================================\n");
    printf("  MemoryRovol Forgetting Engine Unit Tests\n");
    printf("========================================\n\n");

    RUN_TEST(test_fg_create_destroy);
    RUN_TEST(test_fg_create_default);
    RUN_TEST(test_fg_prune);
    RUN_TEST(test_fg_get_weight);
    RUN_TEST(test_fg_age_underflow);
    RUN_TEST(test_fg_strategies);
    RUN_TEST(test_fg_access_min_zero);
    RUN_TEST(test_fg_invalid_params);
    RUN_TEST(test_fg_no_prune_high_threshold);
    RUN_TEST(test_fg_energy_weight_consistency);
    RUN_TEST(test_fg_importance_protect);
    RUN_TEST(test_fg_legacy_stamp);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}
