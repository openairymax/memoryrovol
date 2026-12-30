/**
 * @file handle.c
 * @brief MemoryRovol 句柄销毁与轻量构造
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 销毁顺序与构造严格反序：先停巡检线程（join）再拆下层，避免线程访问已释放层。
 *
 * §45.59：memoryrovol.c 按职责拆分（单文件 SLOC < 500）。公共契约仍由
 * memoryrovol.h 单一持有；跨单元的内部约定集中在 memoryrovol_internal.h。
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include "layer1_raw.h"
#include "layer2_feature.h"
#ifndef MEMORYROVOL_OSS
    #include "forgetting/forgetting_internal.h"
    #include "layer3_structure/layer3_internal.h"
    #include "layer4_pattern/layer4_internal.h"
#endif
#include "airy_rt.h"
#include "license.h"
#include "platform.h"

extern void airy_sleep_ms(unsigned int ms);
#include "retrieval.h"

#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void airy_mr_cleanup(airy_mr_handle_t *handle)
{
    airy_mr_destroy(handle);
}

airy_mr_handle_t *airy_mr_create(void)
{
    airy_mr_handle_t *handle =
        (airy_mr_handle_t *) AIRY_CALLOC(1, sizeof(airy_mr_handle_t));
    if (!handle)
    {
        return NULL;
    }

    airy_err_t err = airy_mr_l1_create_async(NULL, 1024, 4, &handle->l1_raw);
    if (err != AIRY_SUCCESS || !handle->l1_raw)
    {
        AIRY_FREE(handle);
        return NULL;
    }

    airy_mr_l2_config_t l2_config = {.index_path      = NULL,
                                                 .embedding_model = "default",
                                                 .dimension       = 768,
                                                 .index_type      = AIRY_INDEX_HNSW,
                                                 .hnsw_m          = 16,
                                                 .ivf_nlist       = 100};
    err                                       = airy_mr_l2_create(&l2_config, &handle->l2_feature);
    if (err != AIRY_SUCCESS || !handle->l2_feature)
    {
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return NULL;
    }

#ifndef MEMORYROVOL_OSS
    if (airy_mr_license_check_feature(AIRY_FEATURE_L3_STRUCTURE))
    {
        err = airy_mr_kg_create(&handle->l3_struct);
        if (err != AIRY_SUCCESS || !handle->l3_struct)
        {
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            AIRY_FREE(handle);
            return NULL;
        }
        mr_l3_attach(handle);
    }
    else
    {
        handle->l3_struct = NULL;
    }

    if (airy_mr_license_check_feature(AIRY_FEATURE_L4_PATTERN))
    {
        err = airy_mr_rule_gen_create(NULL, &handle->l4_pattern);
        if (err != AIRY_SUCCESS || !handle->l4_pattern)
        {
            airy_mr_kg_destroy(handle->l3_struct);
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            AIRY_FREE(handle);
            return NULL;
        }
    }
    else
    {
        handle->l4_pattern = NULL;
    }

    /* === C8: 解析元数据 DB 文件路径（无 config 时派生自 L1 存储路径，ACC-DT12 持久化）=== */
    char *meta_db_path = airy_mr_meta_db_path(NULL, handle->l1_raw);
    if (!meta_db_path)
    {
        airy_mr_rule_gen_destroy(handle->l4_pattern);
        airy_mr_kg_destroy(handle->l3_struct);
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return NULL;
    }
    err = airy_mr_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    AIRY_FREE(meta_db_path); /* sqlite3_open 内部已复制路径 */
    if (err != AIRY_SUCCESS || !handle->meta_db)
    {
        airy_mr_rule_gen_destroy(handle->l4_pattern);
        airy_mr_kg_destroy(handle->l3_struct);
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return NULL;
    }

    if (airy_mr_license_check_feature(AIRY_FEATURE_FORGETTING))
    {
        airy_mr_forgetting_config_t forget_config = {.strategy           = AIRY_FORGET_EBBINGHAUS,
                                                     .lambda             = DEFAULT_FORGET_LAMBDA,
                                                     .threshold          = DEFAULT_FORGET_THRESHOLD,
                                                     .min_access         = 1,
                                                     .check_interval_sec = 3600,
                                                     .archive_path       = NULL};
        err                                       = airy_mr_forgetting_create(
            &forget_config, handle->l1_raw, handle->l2_feature, handle->meta_db, &handle->forgetting);
        if (err != AIRY_SUCCESS || !handle->forgetting)
        {
            airy_mr_rule_gen_destroy(handle->l4_pattern);
            airy_mr_kg_destroy(handle->l3_struct);
            airy_mr_raw_metadata_db_destroy(handle->meta_db);
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            AIRY_FREE(handle);
            return NULL;
        }
    }
    else
    {
        handle->forgetting = NULL;
    }
#else
    handle->l3_struct  = NULL;
    handle->l4_pattern = NULL;
    handle->forgetting = NULL;
    /* === C8: 解析元数据 DB 文件路径（无 config 时派生自 L1 存储路径，ACC-DT12 持久化）=== */
    char *meta_db_path = airy_mr_meta_db_path(NULL, handle->l1_raw);
    if (!meta_db_path)
    {
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return NULL;
    }
    err                = airy_mr_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    AIRY_FREE(meta_db_path); /* sqlite3_open 内部已复制路径 */
    if (err != AIRY_SUCCESS || !handle->meta_db)
    {
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return NULL;
    }
#endif

    /* === FIX F2: 初始化 L4 规则存储 === */
#ifndef MEMORYROVOL_OSS
    handle->l4_rules      = (char **) AIRY_CALLOC(MAX_STORED_RULES, sizeof(char *));
    handle->l4_rule_count = 0;
    handle->l4_rule_lock  = airy_mr_mutex_create();
    handle->pattern_store_path = mr_pat_path(NULL, handle->l1_raw);
    if (handle->pattern_store_path && handle->l4_rules && handle->l4_rule_lock)
        (void) mr_l4_load(handle);

    /* === FIX F4: 初始化记忆挂载器（L3 授权能力，未授权不装配） === */
    if (airy_mr_license_check_feature(AIRY_FEATURE_L3_STRUCTURE))
    {
        airy_err_t mounterr = airy_mr_mounter_create(handle->l1_raw, handle, DEFAULT_MOUNT_TOKEN_LIMIT, &handle->mounter);
        if (mounterr != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("mounter creation failed (err=%d), mount will use fallback path", mounterr);
            handle->mounter = NULL;
        }
    }
    else
    {
        handle->mounter = NULL;
    }

    /* === FIX S4: 初始化吸引子网络（按授权位装配） === */
    if (airy_mr_license_check_feature(AIRY_FEATURE_ATTRACTOR))
    {
        airy_mr_retrieval_config_t attr_cfg;
        AIRY_MEMSET(&attr_cfg, 0, sizeof(attr_cfg));
        attr_cfg.enable_attractor = 1;
        attr_cfg.max_iterations   = 10;
        attr_cfg.tolerance        = 1e-6f;
        attr_cfg.beta             = 1.0f;
        airy_err_t attrerr   = airy_mr_attractor_create(handle->l2_feature, &attr_cfg, &handle->attractor);
        if (attrerr != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("attractor creation failed (err=%d)", attrerr);
            handle->attractor = NULL;
        }
    }
    else
    {
        handle->attractor = NULL;
    }
#endif

    /* O-79：轻量句柄同样启动健康巡检（与 airy_mr_init 同口径） */
    if (airy_mr_monitoring_create("memoryrovol", &handle->monitoring) == AIRY_SUCCESS &&
        airy_mr_monitoring_start(handle->monitoring) == AIRY_SUCCESS) {
        AIRY_LOG_INFO("memoryrovol health patrol started");
    } else {
        AIRY_LOG_WARN("monitoring subsystem unavailable — health patrol disabled");
        if (handle->monitoring) {
            airy_mr_monitoring_destroy(handle->monitoring);
            handle->monitoring = NULL;
        }
    }

    handle->initialized = 1;

    return handle;
}

void airy_mr_destroy(airy_mr_handle_t *handle)
{
    if (!handle)
    {
        return;
    }

    /* O-79：先停巡检线程（join），再拆下层结构，避免线程访问已释放层 */
    if (handle->monitoring)
    {
        airy_mr_monitoring_destroy(handle->monitoring);
        handle->monitoring = NULL;
    }

    if (handle->meta_db)
    {
        airy_mr_raw_metadata_db_destroy(handle->meta_db);
    }
#ifndef MEMORYROVOL_OSS
    if (handle->forgetting)
    {
        airy_mr_forgetting_destroy(handle->forgetting);
    }
    if (handle->l4_pattern)
    {
        airy_mr_rule_gen_destroy(handle->l4_pattern);
    }
    /* === FIX F2: 释放 L4 规则存储 === */
    if (handle->l4_rule_lock && handle->l4_rules && handle->pattern_store_path)
        (void) mr_l4_save(handle);
    if (handle->pattern_store_path)
        AIRY_FREE(handle->pattern_store_path);
    if (handle->l4_rules)
    {
        for (size_t i = 0; i < handle->l4_rule_count; i++)
        {
            AIRY_FREE(handle->l4_rules[i]);
        }
        AIRY_FREE(handle->l4_rules);
    }
    if (handle->l4_rule_lock)
    {
        airy_mr_mutex_free(handle->l4_rule_lock);
    }
    /* === FIX F4: 销毁挂载器 === */
    if (handle->mounter)
    {
        airy_mr_mounter_destroy(handle->mounter);
    }
    /* === FIX S4: 销毁吸引子网络 === */
    if (handle->attractor)
    {
        airy_mr_attractor_destroy(handle->attractor);
    }
    if (handle->l3_struct)
    {
        airy_mr_binder_cleanup();
        airy_mr_kg_destroy(handle->l3_struct);
    }
#endif
    if (handle->l2_feature)
    {
        airy_mr_l2_destroy(handle->l2_feature);
    }
    if (handle->l1_raw)
    {
        airy_mr_l1_destroy(handle->l1_raw);
    }

    handle->initialized = 0;
    AIRY_FREE(handle);
}

