/**
 * @file decay.c
 * @brief 遗忘衰减计算（基于艾宾浩斯曲线，支持自适应学习）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.73：原 620 行单文件按职责拆为四单元。本单元保留引擎生命周期
 * （创建/销毁、默认归档路径推导）、exp(-x) 预计算查表与自动裁剪线程；
 * 三种衰减权重原语见 decay_weight.c，单条记录的权重查询见 decay_get.c，
 * 自适应样本环与 lambda 调整见 decay_adaptive.c。引擎布局、
 * 自适应状态结构与跨单元原型收拢在 forgetting_internal.h。
 */

#include "../include/layer1_raw.h"
#include "../include/layer2_feature.h"
#include "../include/license.h"
#include "airy_rt.h"
#include "forgetting_internal.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* === O12: 预计算 exp(-x) 查表加速 ===
 * 覆盖 x ∈ [0, EXP_TABLE_MAX_X]，步长 EXP_TABLE_STEP。
 * exp(-20) ≈ 2e-9，超出范围的 x 直接返回 0.0。
 * 使用线性插值处理表内非精确值，误差 < 1e-6。 */
#define EXP_TABLE_MAX_X 20.0
#define EXP_TABLE_STEP  0.001
#define EXP_TABLE_SIZE  20001 /* ceil(EXP_TABLE_MAX_X / EXP_TABLE_STEP) + 1 */

static double g_exp_table[EXP_TABLE_SIZE];
static int    g_exp_table_initialized = 0;

static void exp_table_init(void)
{
    for (size_t i = 0; i < EXP_TABLE_SIZE; i++)
    {
        double x         = (double)i * EXP_TABLE_STEP;
        g_exp_table[i]   = exp(-x);
    }
    g_exp_table_initialized = 1;
}

/* 查表 exp(-x)，线性插值（供 decay.c / prune.c 共享） */
double exp_table_lookup(double x)
{
    if (x <= 0.0)
        return 1.0;
    if (x >= EXP_TABLE_MAX_X)
        return 0.0;

    double  idx_f   = x / EXP_TABLE_STEP;
    size_t  idx_lo  = (size_t)idx_f;
    size_t  idx_hi  = idx_lo + 1;
    double  frac    = idx_f - (double)idx_lo;

    return g_exp_table[idx_lo] * (1.0 - frac) + g_exp_table[idx_hi] * frac;
}

airy_err_t airy_mr_forgetting_create(const airy_mr_forgetting_config_t *manager,
                                          airy_mr_l1_t              *layer1,
                                          airy_mr_l2_t          *layer2,
                                          airy_mr_raw_metadata_db_t         *meta_db,
                                          airy_mr_forgetting_engine_t      **out_engine)
{

    if (!layer1 || !out_engine)
        return AIRY_EINVAL;

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_FORGETTING))
        return AIRY_ELICENSE;

    /* === O12: 确保 exp 查表已初始化（线程安全：多次调用幂等） === */
    if (!g_exp_table_initialized)
        exp_table_init();

    airy_mr_forgetting_engine_t *eng =
        (airy_mr_forgetting_engine_t *) AIRY_CALLOC(1, sizeof(airy_mr_forgetting_engine_t));
    if (!eng)
    {
        AIRY_LOG_ERROR("Failed to allocate forgetting engine");
        return AIRY_ENOMEM;
    }

    if (manager)
    {
        eng->manager = *manager;
    }
    else
    {
        eng->manager.strategy           = AIRY_FORGET_EBBINGHAUS;
        eng->manager.lambda             = 0.01;
        eng->manager.threshold          = 0.3;
        eng->manager.min_access         = 1;
        eng->manager.check_interval_sec = 3600;
#ifdef _WIN32
        {
            const char *progdata = getenv("PROGRAMDATA");
            if (progdata && *progdata)
            {
                char buf[512];
                snprintf(buf, sizeof(buf), "%s\\AgentRT\\archive", progdata);
                eng->manager.archive_path = AIRY_STRDUP(buf);
            }
            else
            {
                eng->manager.archive_path = AIRY_STRDUP("AgentRT\\archive");
            }
        }
#else
        {
            const char *xdg = getenv("XDG_DATA_HOME");
            if (xdg && *xdg)
            {
                char buf[512];
                snprintf(buf, sizeof(buf), "%s/agentos/archive", xdg);
                eng->manager.archive_path = AIRY_STRDUP(buf);
            }
            else
            {
                const char *home = getenv("HOME");
                if (home && *home)
                {
                    char buf[512];
                    snprintf(buf, sizeof(buf), "%s/.local/share/agentos/archive", home);
                    eng->manager.archive_path = AIRY_STRDUP(buf);
                }
                else
                {
                    eng->manager.archive_path = AIRY_STRDUP("agentos/archive");
                }
            }
        }
#endif
    }

    eng->layer1  = layer1;
    eng->layer2  = layer2;
    eng->meta_db = meta_db;
    eng->lock    = airy_mr_mutex_create();
    if (!eng->lock)
    {
        AIRY_FREE(eng);
        return AIRY_ENOMEM;
    }

    eng->adaptive = AIRY_CALLOC(1, sizeof(adaptive_state_t));
    if (!eng->adaptive)
    {
        airy_mr_mutex_free(eng->lock);
        AIRY_FREE(eng);
        return AIRY_ENOMEM;
    }
    mr_adapt_init(ADAPTIVE(eng));

    *out_engine = eng;
    return AIRY_SUCCESS;
}

void airy_mr_forgetting_destroy(airy_mr_forgetting_engine_t *engine)
{
    if (!engine)
        return;
    airy_mr_forgetting_stop_auto(engine);
    if (engine->adaptive)
        AIRY_FREE(engine->adaptive);
    if (engine->manager.archive_path)
    {
        char *p = (char *) engine->manager.archive_path;
        AIRY_FREE(p);
    }
    if (engine->lock)
        airy_mr_mutex_free(engine->lock);
    AIRY_FREE(engine);
}

/* 自动裁剪线程函数（在 prune.c 中实现） */
static void *auto_worker(void *arg)
{
    airy_mr_forgetting_engine_t *eng = (airy_mr_forgetting_engine_t *) arg;
    while (eng->auto_running)
    {
        airy_sleep_ms(eng->manager.check_interval_sec * 1000);
        airy_mr_forgetting_prune(eng, NULL);
    }
    return NULL;
}

airy_err_t airy_mr_forgetting_start_auto(airy_mr_forgetting_engine_t *engine)
{
    if (!engine)
        return AIRY_EINVAL;
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_FORGETTING))
        return AIRY_ELICENSE;
    if (engine->auto_running)
        return AIRY_SUCCESS;
    engine->auto_running = 1;
    if (airy_thread_create(&engine->auto_thread, auto_worker, engine) != 0)
    {
        engine->auto_running = 0;
        return AIRY_ENOMEM;
    }
    return AIRY_SUCCESS;
}

void airy_mr_forgetting_stop_auto(airy_mr_forgetting_engine_t *engine)
{
    if (!engine || !engine->auto_running)
        return;
    engine->auto_running = 0;
    airy_thread_join(engine->auto_thread, NULL);
}
