/**
 * @file init.c
 * @brief MemoryRovol 句柄构造：配置归一、四层装配、L2 索引重建
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 未在 config 声明的路径一律派生自 L1 存储域；任一层装配失败即整体回收，不留半构造句柄。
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

/* === C8: 元数据 DB 文件路径持久化所需的目录创建 === */
#include <errno.h>
#ifdef _WIN32
    #include <direct.h>
    #include <sys/stat.h>
    #define MEMORYROV_MKDIR_ONE(path) _mkdir(path)
#else
    #include <sys/stat.h>
    #include <unistd.h>
    #define MEMORYROV_MKDIR_ONE(path) mkdir(path, 0755)
#endif

/**
 * @brief 确保文件路径的父目录存在（递归创建），C8 配套：metadata DB 文件路径持久化
 *
 * 截取最后一个分隔符之前的路径作为父目录，逐级 mkdir（EEXIST 静默忽略），
 * 最终 stat 验证目录确实存在。支持 POSIX 与 Windows。
 */
static airy_err_t ensure_parent_dir(const char *file_path)
{
    if (!file_path || !*file_path)
        return AIRY_EINVAL;

    char   tmp[512];
    size_t len = strlen(file_path);
    if (len >= sizeof(tmp))
    {
        AIRY_LOG_ERROR("ensure_parent_dir: path too long (len=%zu)", len);
        return AIRY_ENAMETOOLONG;
    }
    snprintf(tmp, sizeof(tmp), "%s", file_path);

    /* 找到最后一个路径分隔符，截断为父目录 */
    char *last_sep = NULL;
    for (char *p = tmp; *p; p++)
    {
        if (*p == '/' || *p == '\\')
            last_sep = p;
    }
    if (!last_sep)
        return AIRY_SUCCESS; /* 无父目录（相对当前目录）*/
    *last_sep = '\0';
    if (!*tmp)
        return AIRY_SUCCESS; /* 根目录，已存在 */

    /* 逐级递归 mkdir：遇到分隔符临时截断并创建该层级 */
    for (char *p = tmp + 1; *p; p++)
    {
        if (*p == '/' || *p == '\\')
        {
            char save = *p;
            *p        = '\0';
            MEMORYROV_MKDIR_ONE(tmp);
            *p        = save;
        }
    }
    MEMORYROV_MKDIR_ONE(tmp);

    struct stat st;
    if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode))
    {
        AIRY_LOG_ERROR("ensure_parent_dir: failed to create directory (path=%s, errno=%d)", tmp, errno);
        return AIRY_EIO;
    }
    return AIRY_SUCCESS;
}

/**
 * @brief 解析元数据 DB 路径（C8：优先 config，否则派生自 L1 存储路径），并确保父目录存在
 *
 * 替代原先硬编码的 ":memory:"，使元数据在进程退出后仍持久保留（ACC-DT12）。
 * @return 非 NULL 路径（调用者须 AIRY_FREE）；NULL 表示失败
 */
char *airy_mr_meta_db_path(const char *config_metadata_db_path, airy_mr_l1_t *l1_raw)
{
    const char *base     = config_metadata_db_path;
    char       *resolved = NULL;

    if (base && *base)
    {
        resolved = AIRY_STRDUP(base);
        if (!resolved)
        {
            AIRY_LOG_ERROR("airy_mr_meta_db_path: AIRY_STRDUP failed for config path");
            return NULL;
        }
    }
    else
    {
        /* 派生自 L1 存储路径：<storage_path>/metadata.db（同域，便于备份/迁移）*/
        const char *storage_path = airy_mr_l1_get_storage_path(l1_raw);
        if (!storage_path || !*storage_path)
        {
            AIRY_LOG_ERROR("airy_mr_meta_db_path: L1 storage path is empty");
            return NULL;
        }
        size_t need = strlen(storage_path) + 32;
        resolved = (char *) AIRY_MALLOC(need);
        if (!resolved)
        {
            AIRY_LOG_ERROR("airy_mr_meta_db_path: AIRY_MALLOC failed (need=%zu)", need);
            return NULL;
        }
        snprintf(resolved, need, "%s/metadata.db", storage_path);
    }

    airy_err_t dir_err = ensure_parent_dir(resolved);
    if (dir_err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_meta_db_path: ensure_parent_dir failed (path=%s, err=%d)", resolved, dir_err);
        AIRY_FREE(resolved);
        return NULL;
    }
    return resolved;
}

#ifndef MEMORYROVOL_OSS
char *mr_l3_store_path(airy_mr_l1_t *l1_raw)
{
    const char *storage_path = airy_mr_l1_get_storage_path(l1_raw);
    if (!storage_path || !*storage_path)
        return NULL;
    size_t need = strlen(storage_path) + 32;
    char  *path = (char *)AIRY_MALLOC(need);
    if (!path)
        return NULL;
    snprintf(path, need, "%s/l3_graph.db", storage_path);
    if (ensure_parent_dir(path) != AIRY_SUCCESS)
    {
        AIRY_FREE(path);
        return NULL;
    }
    return path;
}

void mr_l3_attach(airy_mr_handle_t *handle)
{
    if (!handle || !handle->l3_struct)
        return;
    char *path = mr_l3_store_path(handle->l1_raw);
    if (!path)
        return;
    if (airy_mr_kg_bind_store(handle->l3_struct, path) != AIRY_SUCCESS)
        AIRY_LOG_WARN("L3 graph store bind failed: %s", path);
    AIRY_FREE(path);
}
#endif

airy_err_t airy_mr_init(const airy_mr_config_t *manager,
                                       airy_mr_handle_t      **out_handle)
{
    if (!out_handle)
        return AIRY_EINVAL;

    airy_mr_handle_t *handle =
        (airy_mr_handle_t *) AIRY_CALLOC(1, sizeof(airy_mr_handle_t));
    if (!handle)
        return AIRY_ENOMEM;

    const char *raw_path              = NULL;
    const char *idx_path              = NULL;
    const char *metadata_db_path_cfg  = NULL; /* C8: config 提供的元数据 DB 路径 */
#ifndef MEMORYROVOL_OSS
    const char *pattern_path_cfg      = NULL; /* L4 规则快照目录（config 优先） */
#endif
    const char *emb_model             = "default";
    uint32_t    dimension             = 768;
    uint32_t    index_type            = AIRY_INDEX_HNSW;
    uint32_t    hnsw_m                = 16;
    uint32_t    ivf_nlist             = 100;
#ifndef MEMORYROVOL_OSS
    uint32_t    forget_strategy       = AIRY_FORGET_EBBINGHAUS;
    double      forget_lambda         = DEFAULT_FORGET_LAMBDA;
    double      forget_threshold      = DEFAULT_FORGET_THRESHOLD;
    uint32_t    forget_check_interval = 3600;
#endif

    if (manager)
    {
        if (manager->raw_storage_path)
            raw_path = manager->raw_storage_path;
        if (manager->index_path)
            idx_path = manager->index_path;
        if (manager->metadata_db_path)
            metadata_db_path_cfg = manager->metadata_db_path;
#ifndef MEMORYROVOL_OSS
        if (manager->pattern_storage_path)
            pattern_path_cfg = manager->pattern_storage_path;
#endif
        if (manager->embedding_model)
            emb_model = manager->embedding_model;
        if (manager->embedding_dim > 0)
            dimension = manager->embedding_dim;
        if (manager->index_type > 0)
            index_type = manager->index_type;
        if (manager->hnsw_m > 0)
            hnsw_m = manager->hnsw_m;
        if (manager->ivf_nlist > 0)
            ivf_nlist = manager->ivf_nlist;
        #ifndef MEMORYROVOL_OSS
        if (manager->forget_strategy > 0)
            forget_strategy = manager->forget_strategy;
        if (manager->forget_lambda > 0.0)
            forget_lambda = manager->forget_lambda;
        if (manager->forget_threshold > 0.0)
            forget_threshold = manager->forget_threshold;
        if (manager->forget_check_interval > 0)
            forget_check_interval = manager->forget_check_interval;
#endif
    }

    airy_err_t err = airy_mr_l1_create_async(raw_path, 1024, 4, &handle->l1_raw);
    if (err != AIRY_SUCCESS || !handle->l1_raw)
    {
        AIRY_FREE(handle);
        return AIRY_ENOMEM;
    }

    /* === C8: 解析元数据 DB 文件路径（替代硬编码 ":memory:"，ACC-DT12 持久化）=== */
    char *meta_db_path = airy_mr_meta_db_path(metadata_db_path_cfg, handle->l1_raw);
    if (!meta_db_path)
    {
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return AIRY_EIO;
    }

    airy_mr_l2_config_t l2_config = {.index_path      = idx_path,
                                                 .embedding_model = emb_model,
                                                 .dimension       = dimension,
                                                 .index_type      = index_type,
                                                 .hnsw_m          = hnsw_m,
                                                 .ivf_nlist       = ivf_nlist};
    err                                       = airy_mr_l2_create(&l2_config, &handle->l2_feature);
    if (err != AIRY_SUCCESS || !handle->l2_feature)
    {
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return AIRY_ENOMEM;
    }

#ifndef MEMORYROVOL_OSS
    if (!airy_mr_license_check_feature(AIRY_FEATURE_L3_STRUCTURE))
    {
        handle->l3_struct = NULL;
    }
    else
    {
        err = airy_mr_kg_create(&handle->l3_struct);
        if (err != AIRY_SUCCESS || !handle->l3_struct)
        {
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            AIRY_FREE(handle);
            return AIRY_ENOMEM;
        }
        mr_l3_attach(handle);
    }

    if (!airy_mr_license_check_feature(AIRY_FEATURE_L4_PATTERN))
    {
        handle->l4_pattern = NULL;
    }
    else
    {
        err = airy_mr_rule_gen_create(NULL, &handle->l4_pattern);
        if (err != AIRY_SUCCESS || !handle->l4_pattern)
        {
            if (handle->l3_struct)
                airy_mr_kg_destroy(handle->l3_struct);
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            AIRY_FREE(handle);
            return AIRY_ENOMEM;
        }
    }

    err = airy_mr_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    /* sqlite3_open 内部已复制路径，可立即释放，避免在后续错误路径中泄漏 */
    AIRY_FREE(meta_db_path);
    if (err != AIRY_SUCCESS || !handle->meta_db)
    {
        airy_mr_rule_gen_destroy(handle->l4_pattern);
        airy_mr_kg_destroy(handle->l3_struct);
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return AIRY_ENOMEM;
    }

    if (!airy_mr_license_check_feature(AIRY_FEATURE_FORGETTING))
    {
        handle->forgetting = NULL;
    }
    else
    {
        airy_mr_forgetting_config_t forget_config = {.strategy           = forget_strategy,
                                                     .lambda             = forget_lambda,
                                                     .threshold          = forget_threshold,
                                                     .min_access         = 1,
                                                     .check_interval_sec = forget_check_interval,
                                                     .archive_path       = NULL};
        err                                       = airy_mr_forgetting_create(
            &forget_config, handle->l1_raw, handle->l2_feature, handle->meta_db, &handle->forgetting);
        if (err != AIRY_SUCCESS || !handle->forgetting)
        {
            airy_mr_rule_gen_destroy(handle->l4_pattern);
            airy_mr_kg_destroy(handle->l3_struct);
            airy_mr_l2_destroy(handle->l2_feature);
            airy_mr_l1_destroy(handle->l1_raw);
            airy_mr_raw_metadata_db_destroy(handle->meta_db);
            AIRY_FREE(handle);
            return AIRY_ENOMEM;
        }
    }
#else
    handle->l3_struct  = NULL;
    handle->l4_pattern = NULL;
    handle->forgetting = NULL;
    err                = airy_mr_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    /* sqlite3_open 内部已复制路径，可立即释放，避免在后续错误路径中泄漏 */
    AIRY_FREE(meta_db_path);
    if (err != AIRY_SUCCESS || !handle->meta_db)
    {
        airy_mr_l2_destroy(handle->l2_feature);
        airy_mr_l1_destroy(handle->l1_raw);
        AIRY_FREE(handle);
        return AIRY_ENOMEM;
    }
#endif

    /* === FIX F2: 初始化 L4 规则存储 === */
#ifndef MEMORYROVOL_OSS
    handle->l4_rules      = (char **) AIRY_CALLOC(MAX_STORED_RULES, sizeof(char *));
    handle->l4_rule_count = 0;
    handle->l4_rule_lock  = airy_mr_mutex_create();
    handle->pattern_store_path = mr_pat_path(pattern_path_cfg, handle->l1_raw);
    if (handle->pattern_store_path && handle->l4_rules && handle->l4_rule_lock)
        (void) mr_l4_load(handle);

    /* === FIX F4: 初始化记忆挂载器（L3 授权能力，未授权不装配） === */
    if (airy_mr_license_check_feature(AIRY_FEATURE_L3_STRUCTURE))
    {
        err = airy_mr_mounter_create(handle->l1_raw, handle, DEFAULT_MOUNT_TOKEN_LIMIT, &handle->mounter);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("mounter creation failed (err=%d), mount will use fallback path", err);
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
        err                       = airy_mr_attractor_create(handle->l2_feature, &attr_cfg, &handle->attractor);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("attractor creation failed (err=%d)", err);
            handle->attractor = NULL;
        }
    }
    else
    {
        handle->attractor = NULL;
    }
#endif

    /* === L2-RECOVER: 从 L1 原始卷重建内存 HNSW 索引 ===
     * L1 已持久化（.dat + metadata.db），L2 HNSW 索引为纯内存结构且
     * 无磁盘持久化——进程重启后索引为空，查询必然 0 命中（"重启即
     * 失忆"的系统性根因）。此处遍历 L1 记录重新生成特征向量并入索引，
     * 恢复检索能力。embedding 失败仅跳过该条（L1 数据保留，不丢记忆）。
     */
    {
        char **ids = NULL;
        size_t count = 0;
        airy_err_t lerr = airy_mr_l1_list_ids(handle->l1_raw, &ids, &count);
        if (lerr == AIRY_SUCCESS && ids && count > 0) {
            size_t rebuilt = 0;
            for (size_t i = 0; i < count; i++) {
                void *data = NULL;
                size_t len = 0;
                if (airy_mr_l1_read(handle->l1_raw, ids[i], &data, &len) == AIRY_SUCCESS &&
                    data && len > 0) {
                    if (airy_mr_l2_add(handle->l2_feature, ids[i], (const char *)data) == AIRY_SUCCESS)
                        rebuilt++;
                    AIRY_FREE(data);
                }
            }
            AIRY_LOG_INFO("L2 index rebuilt from L1 raw (records=%zu rebuilt=%zu)",
                          count, rebuilt);
            airy_mr_free_string_array(ids, count);
        } else if (ids) {
            airy_mr_free_string_array(ids, count);
        }
    }

    /* O-79：启动健康巡检线程（此前只有标志位、无线程）。失败不阻断
     * 记忆主功能，但必须显式告警，且句柄回落为无监控态。 */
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

    *out_handle = handle;
    return AIRY_SUCCESS;
}

