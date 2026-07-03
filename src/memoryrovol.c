/**
 * @file memoryrovol.c
 * @brief MemoryRovol 系统主接口实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * MemoryRovol 是 AgentRT 的四层演化记忆系统：
 * - L1 原始卷：存储原始记忆数据，支持异步写入
 * - L2 特征层：特征提取、向量索引、相似度检索
 * - L3 结构层：关系抽取、知识图谱构建
 * - L4 模式层：模式挖掘、规则发现
 *
 * 演化过程遵循《工程控制论》的反馈闭环原则。
 * 每次演化都会触发特征提取、关系构建、模式挖掘和遗忘裁剪。
 */

#include "memoryrovol.h"

#include "layer1_raw.h"
#include "layer2_feature.h"
#ifndef MEMORYROVOL_OSS
    #include "forgetting/forgetting_internal.h"
    #include "layer3_structure/layer3_internal.h"
    #include "layer4_pattern/layer4_internal.h"
#endif
#include "agentos.h"
#include "license.h"
#include "platform.h"

extern void agentos_sleep_ms(unsigned int ms);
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

/* === FIX F4: 前向声明 mounter 接口（实现在 src/retrieval/mount.c） === */
typedef struct agentos_mounter agentos_mounter_t;
extern agentos_error_t agentos_mounter_create(agentos_layer1_raw_t *layer1,
                                               void                 *token_counter,
                                               size_t                token_limit,
                                               agentos_mounter_t   **out_mounter);
extern void agentos_mounter_destroy(agentos_mounter_t *mounter);
extern agentos_error_t agentos_mounter_mount(agentos_mounter_t *mounter,
                                              const char        *record_id,
                                              const char        *context,
                                              char             **out_content);
extern agentos_error_t agentos_mounter_unmount(agentos_mounter_t *mounter, const char *record_id);
extern agentos_error_t agentos_mounter_list(agentos_mounter_t *mounter, char ***out_ids, size_t *out_count);

/** @brief 默认内存上下文窗口 token 限制 */
#define DEFAULT_MOUNT_TOKEN_LIMIT 128000

/* ==================== 内部常量 ==================== */

/** @brief 默认演化批次大小 */
#define EVOLVE_BATCH_SIZE 100

/** @brief 默认遗忘阈值 */
#define DEFAULT_FORGET_THRESHOLD 0.1

/** @brief 默认衰减率（艾宾浩斯曲线） */
#define DEFAULT_FORGET_LAMBDA 0.1

/** @brief 最大存储规则数 */
#define MAX_STORED_RULES 128

/* ==================== 句柄结构 ==================== */

/**
 * @brief MemoryRovol 系统句柄结构
 */
struct agentos_memoryrov_handle
{
    agentos_layer1_raw_t     *l1_raw;     /**< L1 原始卷 */
    agentos_layer2_feature_t *l2_feature; /**< L2 特征层 */
#ifndef MEMORYROVOL_OSS
    agentos_knowledge_graph_t   *l3_struct;  /**< L3 结构层（知识图谱） */
    agentos_rule_generator_t    *l4_pattern; /**< L4 模式层（规则生成器） */
    agentos_forgetting_engine_t *forgetting; /**< 遗忘模块 */
    char                       **l4_rules;   /**< L4 已存储规则列表 */
    size_t                       l4_rule_count;  /**< L4 已存储规则数 */
    agentos_mutex_t             *l4_rule_lock;   /**< L4 规则列表互斥锁 */
    agentos_mounter_t           *mounter;        /**< 记忆挂载器 */
    agentos_attractor_network_t *attractor;      /**< 吸引子网络检索器 */
    agentos_reranker_t          *reranker;       /**< 重排序器 */
#else
    void *l3_struct;
    void *l4_pattern;
    void *forgetting;
#endif
    agentos_raw_metadata_db_t *meta_db;     /**< 元数据数据库 */
    int                        initialized; /**< 初始化标志 */
};

/* ==================== 公共接口实现 ==================== */

/**
 * @brief 确保文件路径的父目录存在（递归创建），C8 配套：metadata DB 文件路径持久化
 *
 * 截取最后一个分隔符之前的路径作为父目录，逐级 mkdir（EEXIST 静默忽略），
 * 最终 stat 验证目录确实存在。支持 POSIX 与 Windows。
 */
static agentos_error_t ensure_parent_dir(const char *file_path)
{
    if (!file_path || !*file_path)
        return AGENTOS_EINVAL;

    char   tmp[512];
    size_t len = strlen(file_path);
    if (len >= sizeof(tmp))
    {
        AGENTOS_LOG_ERROR("ensure_parent_dir: path too long (len=%zu)", len);
        return AGENTOS_ENAMETOOLONG;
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
        return AGENTOS_SUCCESS; /* 无父目录（相对当前目录）*/
    *last_sep = '\0';
    if (!*tmp)
        return AGENTOS_SUCCESS; /* 根目录，已存在 */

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
        AGENTOS_LOG_ERROR("ensure_parent_dir: failed to create directory (path=%s, errno=%d)", tmp, errno);
        return AGENTOS_EIO;
    }
    return AGENTOS_SUCCESS;
}

/**
 * @brief 解析元数据 DB 路径（C8：优先 config，否则派生自 L1 存储路径），并确保父目录存在
 *
 * 替代原先硬编码的 ":memory:"，使元数据在进程退出后仍持久保留（ACC-DT12）。
 * @return 非 NULL 路径（调用者须 AGENTOS_FREE）；NULL 表示失败
 */
static char *resolve_metadata_db_path(const char *config_metadata_db_path, agentos_layer1_raw_t *l1_raw)
{
    const char *base     = config_metadata_db_path;
    char       *resolved = NULL;

    if (base && *base)
    {
        resolved = AGENTOS_STRDUP(base);
        if (!resolved)
        {
            AGENTOS_LOG_ERROR("resolve_metadata_db_path: AGENTOS_STRDUP failed for config path");
            return NULL;
        }
    }
    else
    {
        /* 派生自 L1 存储路径：<storage_path>/metadata.db（同域，便于备份/迁移）*/
        const char *storage_path = agentos_layer1_raw_get_storage_path(l1_raw);
        if (!storage_path || !*storage_path)
        {
            AGENTOS_LOG_ERROR("resolve_metadata_db_path: L1 storage path is empty");
            return NULL;
        }
        size_t need = strlen(storage_path) + 32;
        resolved = (char *) AGENTOS_MALLOC(need);
        if (!resolved)
        {
            AGENTOS_LOG_ERROR("resolve_metadata_db_path: AGENTOS_MALLOC failed (need=%zu)", need);
            return NULL;
        }
        snprintf(resolved, need, "%s/metadata.db", storage_path);
    }

    agentos_error_t dir_err = ensure_parent_dir(resolved);
    if (dir_err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("resolve_metadata_db_path: ensure_parent_dir failed (path=%s, err=%d)", resolved, dir_err);
        AGENTOS_FREE(resolved);
        return NULL;
    }
    return resolved;
}

agentos_error_t agentos_memoryrov_init(const agentos_memoryrov_config_t *manager,
                                       agentos_memoryrov_handle_t      **out_handle)
{
    if (!out_handle)
        return AGENTOS_EINVAL;

    agentos_memoryrov_handle_t *handle =
        (agentos_memoryrov_handle_t *) AGENTOS_CALLOC(1, sizeof(agentos_memoryrov_handle_t));
    if (!handle)
        return AGENTOS_ENOMEM;

    const char *raw_path              = NULL;
    const char *idx_path              = NULL;
    const char *metadata_db_path_cfg  = NULL; /* C8: config 提供的元数据 DB 路径 */
    const char *emb_model             = "default";
    uint32_t    dimension             = 768;
    uint32_t    index_type            = AGENTOS_INDEX_HNSW;
    uint32_t    hnsw_m                = 16;
    uint32_t    ivf_nlist             = 100;
#ifndef MEMORYROVOL_OSS
    uint32_t    forget_strategy       = AGENTOS_FORGET_EBBINGHAUS;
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

    agentos_error_t err = agentos_layer1_raw_create_async(raw_path, 1024, 4, &handle->l1_raw);
    if (err != AGENTOS_SUCCESS || !handle->l1_raw)
    {
        AGENTOS_FREE(handle);
        return AGENTOS_ENOMEM;
    }

    /* === C8: 解析元数据 DB 文件路径（替代硬编码 ":memory:"，ACC-DT12 持久化）=== */
    char *meta_db_path = resolve_metadata_db_path(metadata_db_path_cfg, handle->l1_raw);
    if (!meta_db_path)
    {
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return AGENTOS_EIO;
    }

    agentos_layer2_feature_config_t l2_config = {.index_path      = idx_path,
                                                 .embedding_model = emb_model,
                                                 .dimension       = dimension,
                                                 .index_type      = index_type,
                                                 .hnsw_m          = hnsw_m,
                                                 .ivf_nlist       = ivf_nlist};
    err                                       = agentos_layer2_feature_create(&l2_config, &handle->l2_feature);
    if (err != AGENTOS_SUCCESS || !handle->l2_feature)
    {
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return AGENTOS_ENOMEM;
    }

#ifndef MEMORYROVOL_OSS
    if (!agentos_license_check_feature(AGENTOS_FEATURE_L3_STRUCTURE))
    {
        handle->l3_struct = NULL;
    }
    else
    {
        err = agentos_knowledge_graph_create(&handle->l3_struct);
        if (err != AGENTOS_SUCCESS || !handle->l3_struct)
        {
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            AGENTOS_FREE(handle);
            return AGENTOS_ENOMEM;
        }
    }

    if (!agentos_license_check_feature(AGENTOS_FEATURE_L4_PATTERN))
    {
        handle->l4_pattern = NULL;
    }
    else
    {
        err = agentos_rule_generator_create(NULL, &handle->l4_pattern);
        if (err != AGENTOS_SUCCESS || !handle->l4_pattern)
        {
            if (handle->l3_struct)
                agentos_knowledge_graph_destroy(handle->l3_struct);
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            AGENTOS_FREE(handle);
            return AGENTOS_ENOMEM;
        }
    }

    err = agentos_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    /* sqlite3_open 内部已复制路径，可立即释放，避免在后续错误路径中泄漏 */
    AGENTOS_FREE(meta_db_path);
    if (err != AGENTOS_SUCCESS || !handle->meta_db)
    {
        agentos_rule_generator_destroy(handle->l4_pattern);
        agentos_knowledge_graph_destroy(handle->l3_struct);
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return AGENTOS_ENOMEM;
    }

    if (!agentos_license_check_feature(AGENTOS_FEATURE_FORGETTING))
    {
        handle->forgetting = NULL;
    }
    else
    {
        agentos_forgetting_config_t forget_config = {.strategy           = forget_strategy,
                                                     .lambda             = forget_lambda,
                                                     .threshold          = forget_threshold,
                                                     .min_access         = 1,
                                                     .check_interval_sec = forget_check_interval,
                                                     .archive_path       = NULL};
        err                                       = agentos_forgetting_create(
            &forget_config, handle->l1_raw, handle->l2_feature, handle->meta_db, &handle->forgetting);
        if (err != AGENTOS_SUCCESS || !handle->forgetting)
        {
            agentos_rule_generator_destroy(handle->l4_pattern);
            agentos_knowledge_graph_destroy(handle->l3_struct);
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            agentos_raw_metadata_db_destroy(handle->meta_db);
            AGENTOS_FREE(handle);
            return AGENTOS_ENOMEM;
        }
    }
#else
    handle->l3_struct  = NULL;
    handle->l4_pattern = NULL;
    handle->forgetting = NULL;
    err                = agentos_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    /* sqlite3_open 内部已复制路径，可立即释放，避免在后续错误路径中泄漏 */
    AGENTOS_FREE(meta_db_path);
    if (err != AGENTOS_SUCCESS || !handle->meta_db)
    {
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return AGENTOS_ENOMEM;
    }
#endif

    /* === FIX F2: 初始化 L4 规则存储 === */
#ifndef MEMORYROVOL_OSS
    handle->l4_rules      = (char **) AGENTOS_CALLOC(MAX_STORED_RULES, sizeof(char *));
    handle->l4_rule_count = 0;
    handle->l4_rule_lock  = agentos_mutex_create();

    /* === FIX F4: 初始化记忆挂载器 === */
    err = agentos_mounter_create(handle->l1_raw, handle, DEFAULT_MOUNT_TOKEN_LIMIT, &handle->mounter);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_WARN("mounter creation failed (err=%d), mount will use fallback path", err);
        handle->mounter = NULL;
    }

    /* === FIX S4: 初始化吸引子网络 === */
    {
        agentos_retrieval_config_t attr_cfg;
        AGENTOS_MEMSET(&attr_cfg, 0, sizeof(attr_cfg));
        attr_cfg.enable_attractor = 1;
        attr_cfg.max_iterations   = 10;
        attr_cfg.tolerance        = 1e-6f;
        attr_cfg.beta             = 1.0f;
        err                       = agentos_attractor_network_create(handle->l2_feature, &attr_cfg, &handle->attractor);
        if (err != AGENTOS_SUCCESS)
        {
            AGENTOS_LOG_WARN("attractor creation failed (err=%d)", err);
            handle->attractor = NULL;
        }
    }
#endif

    handle->initialized = 1;

    *out_handle = handle;
    return AGENTOS_SUCCESS;
}

void agentos_memoryrov_cleanup(agentos_memoryrov_handle_t *handle)
{
    agentos_memoryrov_destroy(handle);
}

agentos_memoryrov_handle_t *agentos_memoryrov_create(void)
{
    agentos_memoryrov_handle_t *handle =
        (agentos_memoryrov_handle_t *) AGENTOS_CALLOC(1, sizeof(agentos_memoryrov_handle_t));
    if (!handle)
    {
        return NULL;
    }

    agentos_error_t err = agentos_layer1_raw_create_async(NULL, 1024, 4, &handle->l1_raw);
    if (err != AGENTOS_SUCCESS || !handle->l1_raw)
    {
        AGENTOS_FREE(handle);
        return NULL;
    }

    agentos_layer2_feature_config_t l2_config = {.index_path      = NULL,
                                                 .embedding_model = "default",
                                                 .dimension       = 768,
                                                 .index_type      = AGENTOS_INDEX_HNSW,
                                                 .hnsw_m          = 16,
                                                 .ivf_nlist       = 100};
    err                                       = agentos_layer2_feature_create(&l2_config, &handle->l2_feature);
    if (err != AGENTOS_SUCCESS || !handle->l2_feature)
    {
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return NULL;
    }

#ifndef MEMORYROVOL_OSS
    if (agentos_license_check_feature(AGENTOS_FEATURE_L3_STRUCTURE))
    {
        err = agentos_knowledge_graph_create(&handle->l3_struct);
        if (err != AGENTOS_SUCCESS || !handle->l3_struct)
        {
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            AGENTOS_FREE(handle);
            return NULL;
        }
    }
    else
    {
        handle->l3_struct = NULL;
    }

    if (agentos_license_check_feature(AGENTOS_FEATURE_L4_PATTERN))
    {
        err = agentos_rule_generator_create(NULL, &handle->l4_pattern);
        if (err != AGENTOS_SUCCESS || !handle->l4_pattern)
        {
            agentos_knowledge_graph_destroy(handle->l3_struct);
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            AGENTOS_FREE(handle);
            return NULL;
        }
    }
    else
    {
        handle->l4_pattern = NULL;
    }

    /* === C8: 解析元数据 DB 文件路径（无 config 时派生自 L1 存储路径，ACC-DT12 持久化）=== */
    char *meta_db_path = resolve_metadata_db_path(NULL, handle->l1_raw);
    if (!meta_db_path)
    {
        agentos_rule_generator_destroy(handle->l4_pattern);
        agentos_knowledge_graph_destroy(handle->l3_struct);
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return NULL;
    }
    err = agentos_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    AGENTOS_FREE(meta_db_path); /* sqlite3_open 内部已复制路径 */
    if (err != AGENTOS_SUCCESS || !handle->meta_db)
    {
        agentos_rule_generator_destroy(handle->l4_pattern);
        agentos_knowledge_graph_destroy(handle->l3_struct);
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return NULL;
    }

    if (agentos_license_check_feature(AGENTOS_FEATURE_FORGETTING))
    {
        agentos_forgetting_config_t forget_config = {.strategy           = AGENTOS_FORGET_EBBINGHAUS,
                                                     .lambda             = DEFAULT_FORGET_LAMBDA,
                                                     .threshold          = DEFAULT_FORGET_THRESHOLD,
                                                     .min_access         = 1,
                                                     .check_interval_sec = 3600,
                                                     .archive_path       = NULL};
        err                                       = agentos_forgetting_create(
            &forget_config, handle->l1_raw, handle->l2_feature, handle->meta_db, &handle->forgetting);
        if (err != AGENTOS_SUCCESS || !handle->forgetting)
        {
            agentos_rule_generator_destroy(handle->l4_pattern);
            agentos_knowledge_graph_destroy(handle->l3_struct);
            agentos_raw_metadata_db_destroy(handle->meta_db);
            agentos_layer2_feature_destroy(handle->l2_feature);
            agentos_layer1_raw_destroy(handle->l1_raw);
            AGENTOS_FREE(handle);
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
    char *meta_db_path = resolve_metadata_db_path(NULL, handle->l1_raw);
    if (!meta_db_path)
    {
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return NULL;
    }
    err                = agentos_raw_metadata_db_create(meta_db_path, &handle->meta_db);
    AGENTOS_FREE(meta_db_path); /* sqlite3_open 内部已复制路径 */
    if (err != AGENTOS_SUCCESS || !handle->meta_db)
    {
        agentos_layer2_feature_destroy(handle->l2_feature);
        agentos_layer1_raw_destroy(handle->l1_raw);
        AGENTOS_FREE(handle);
        return NULL;
    }
#endif

    /* === FIX F2: 初始化 L4 规则存储 === */
#ifndef MEMORYROVOL_OSS
    handle->l4_rules      = (char **) AGENTOS_CALLOC(MAX_STORED_RULES, sizeof(char *));
    handle->l4_rule_count = 0;
    handle->l4_rule_lock  = agentos_mutex_create();

    /* === FIX F4: 初始化记忆挂载器 === */
    {
        agentos_error_t mounterr = agentos_mounter_create(handle->l1_raw, handle, DEFAULT_MOUNT_TOKEN_LIMIT, &handle->mounter);
        if (mounterr != AGENTOS_SUCCESS)
        {
            AGENTOS_LOG_WARN("mounter creation failed (err=%d), mount will use fallback path", mounterr);
            handle->mounter = NULL;
        }
    }

    /* === FIX S4: 初始化吸引子网络 === */
    {
        agentos_retrieval_config_t attr_cfg;
        AGENTOS_MEMSET(&attr_cfg, 0, sizeof(attr_cfg));
        attr_cfg.enable_attractor = 1;
        attr_cfg.max_iterations   = 10;
        attr_cfg.tolerance        = 1e-6f;
        attr_cfg.beta             = 1.0f;
        agentos_error_t attrerr   = agentos_attractor_network_create(handle->l2_feature, &attr_cfg, &handle->attractor);
        if (attrerr != AGENTOS_SUCCESS)
        {
            AGENTOS_LOG_WARN("attractor creation failed (err=%d)", attrerr);
            handle->attractor = NULL;
        }
    }
#endif

    handle->initialized = 1;

    return handle;
}

void agentos_memoryrov_destroy(agentos_memoryrov_handle_t *handle)
{
    if (!handle)
    {
        return;
    }

    if (handle->meta_db)
    {
        agentos_raw_metadata_db_destroy(handle->meta_db);
    }
#ifndef MEMORYROVOL_OSS
    if (handle->forgetting)
    {
        agentos_forgetting_destroy(handle->forgetting);
    }
    if (handle->l4_pattern)
    {
        agentos_rule_generator_destroy(handle->l4_pattern);
    }
    /* === FIX F2: 释放 L4 规则存储 === */
    if (handle->l4_rules)
    {
        for (size_t i = 0; i < handle->l4_rule_count; i++)
        {
            AGENTOS_FREE(handle->l4_rules[i]);
        }
        AGENTOS_FREE(handle->l4_rules);
    }
    if (handle->l4_rule_lock)
    {
        agentos_mutex_free(handle->l4_rule_lock);
    }
    /* === FIX F4: 销毁挂载器 === */
    if (handle->mounter)
    {
        agentos_mounter_destroy(handle->mounter);
    }
    /* === FIX S4: 销毁吸引子网络 === */
    if (handle->attractor)
    {
        agentos_attractor_network_destroy(handle->attractor);
    }
    if (handle->l3_struct)
    {
        agentos_binder_cleanup();
        agentos_knowledge_graph_destroy(handle->l3_struct);
    }
#endif
    if (handle->l2_feature)
    {
        agentos_layer2_feature_destroy(handle->l2_feature);
    }
    if (handle->l1_raw)
    {
        agentos_layer1_raw_destroy(handle->l1_raw);
    }

    handle->initialized = 0;
    AGENTOS_FREE(handle);
}

agentos_error_t agentos_memoryrov_add_memory(agentos_memoryrov_handle_t *handle,
                                             const char                 *content,
                                             size_t                      content_len)
{
    if (!handle || !content || content_len == 0 || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    if (agentos_license_is_trial())
    {
        if (agentos_license_trial_expired())
            return AGENTOS_ELICENSE;
        if (agentos_license_trial_check_write() < 0)
            return AGENTOS_ELICENSE;
        agentos_license_trial_delay();
    }

    if (agentos_license_is_revoked())
        return AGENTOS_ELICENSE;

    if (agentos_metering_check_quota(AGENTOS_METER_RECORDS) < 0)
        return AGENTOS_ELICENSE;

    char                     id[64];
    static volatile uint64_t id_counter = 0;

#ifdef AGENTOS_HAS_UUID
    agentos_uuid_error_t uuid_err = agentos_uuid_with_prefix("mem_", id, sizeof(id));
    if (uuid_err != AGENTOS_UUID_SUCCESS)
    {
        snprintf(id,
                 sizeof(id),
                 "mem_%lu_%zu_%llu",
                 (unsigned long) time(NULL),
                 (size_t) handle,
                 (unsigned long long) ++id_counter);
    }
#else
    snprintf(id,
             sizeof(id),
             "mem_%lu_%zu_%llu",
             (unsigned long) time(NULL),
             (size_t) handle,
             (unsigned long long) ++id_counter);
#endif

    /* 写入 L1 原始卷 */
    agentos_error_t err = agentos_layer1_raw_write(handle->l1_raw, id, content, content_len);
    if (err != AGENTOS_SUCCESS)
    {
        return err;
    }

    err = agentos_layer2_feature_add(handle->l2_feature, id, content);
    if (err != AGENTOS_SUCCESS)
    {
        agentos_layer1_raw_delete(handle->l1_raw, id);
        return err;
    }

#ifndef MEMORYROVOL_OSS
    if (handle->l3_struct)
    {
        err = agentos_knowledge_graph_add_entity(handle->l3_struct, id);
        if (err != AGENTOS_SUCCESS)
        {
            agentos_layer2_feature_remove(handle->l2_feature, id);
            agentos_layer1_raw_delete(handle->l1_raw, id);
            return err;
        }
    }
#endif

    agentos_metering_increment(AGENTOS_METER_RECORDS, 1);
    agentos_metering_increment(AGENTOS_METER_STORAGE_BYTES, (uint64_t) content_len);

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_evolve(agentos_memoryrov_handle_t *handle, int force)
{
#ifdef MEMORYROVOL_OSS
    (void)force;
#endif
    if (!handle || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    char          **ids   = NULL;
    size_t          count = 0;
    agentos_error_t err   = agentos_layer1_raw_list_ids(handle->l1_raw, &ids, &count);
    if (err != AGENTOS_SUCCESS || count == 0)
    {
        if (ids)
            agentos_free_string_array(ids, count);
        return (err == AGENTOS_SUCCESS) ? AGENTOS_SUCCESS : err;
    }

    /* === S2 FIX: 预加载所有内容到内存，避免 O(n²) 文件I/O === */
#ifndef MEMORYROVOL_OSS
    char  **contents = NULL;
    size_t *lens     = NULL;
    float **cached_vecs = NULL;
    size_t *cached_dims = NULL;
    if (handle->l3_struct)
    {
        contents = (char **) AGENTOS_CALLOC(count, sizeof(char *));
        lens     = (size_t *) AGENTOS_CALLOC(count, sizeof(size_t));
        if (contents && lens)
        {
            for (size_t i = 0; i < count; i++)
            {
                void  *data = NULL;
                size_t len  = 0;
                err         = agentos_layer1_raw_read(handle->l1_raw, ids[i], &data, &len);
                if (err == AGENTOS_SUCCESS && data)
                {
                    contents[i] = (char *) data;
                    lens[i]     = len;
                }
            }
        }
    }

    /* ========== L3 语义关系抽取 ========== */
    if (handle->l3_struct)
    {
        /* === A13 FIX: 预取所有L2向量到缓存，避免O(n²)次独立HNSW检索 === */
        float **cached_vecs = NULL;
        size_t *cached_dims = NULL;
        if (handle->l2_feature)
        {
            cached_vecs = (float **) AGENTOS_CALLOC(count, sizeof(float *));
            cached_dims = (size_t *) AGENTOS_CALLOC(count, sizeof(size_t));
            if (cached_vecs && cached_dims)
            {
                for (size_t k = 0; k < count; k++)
                {
                    if (!contents[k])
                        continue;
                    agentos_error_t verr =
                        agentos_layer2_feature_get_vector_by_id(handle->l2_feature, ids[k], &cached_vecs[k], &cached_dims[k]);
                    if (verr != AGENTOS_SUCCESS)
                    {
                        cached_vecs[k] = NULL;
                        cached_dims[k] = 0;
                    }
                }
            }
        }

        for (size_t i = 0; i < count; i++)
        {
            if (!contents[i])
                continue;

            /* 时序关系: 相邻记忆 */
            if (i > 0)
            {
                agentos_knowledge_graph_add_relation(
                    handle->l3_struct, ids[i - 1], ids[i], AGENTOS_RELATION_BEFORE, 1.0f);
            }

            /* 语义关系: 基于L2特征向量的余弦相似度 */
            for (size_t j = 0; j < count && j < i; j++)
            {
                if (!contents[j])
                    continue;

                /* === S3 FIX: 使用L2特征向量语义相似度替换memcmp ===
                 * === A13 FIX: 从预取缓存获取向量，避免O(n²)独立检索 === */
                float  similarity = 0.0f;
                float *vec_i      = cached_vecs ? cached_vecs[i] : NULL;
                float *vec_j      = cached_vecs ? cached_vecs[j] : NULL;
                size_t dim_i      = cached_dims ? cached_dims[i] : 0;
                size_t dim_j      = cached_dims ? cached_dims[j] : 0;

                /* 缓存未命中时回退到独立检索 */
                if (!vec_i && handle->l2_feature)
                {
                    agentos_layer2_feature_get_vector_by_id(handle->l2_feature, ids[i], &vec_i, &dim_i);
                }
                if (!vec_j && handle->l2_feature)
                {
                    agentos_layer2_feature_get_vector_by_id(handle->l2_feature, ids[j], &vec_j, &dim_j);
                }

                if (vec_i && vec_j && dim_i > 0 && dim_i == dim_j)
                {
                    /* 余弦相似度 */
                    float dot = 0.0f, norm_i = 0.0f, norm_j = 0.0f;
                    for (size_t d = 0; d < dim_i; d++)
                    {
                        dot   += vec_i[d] * vec_j[d];
                        norm_i += vec_i[d] * vec_i[d];
                        norm_j += vec_j[d] * vec_j[d];
                    }
                    if (norm_i > 0.0f && norm_j > 0.0f)
                    {
                        similarity = dot / (sqrtf(norm_i) * sqrtf(norm_j));
                    }
                }
                else
                {
                    /* 回退到关键词重叠度（向量不可用时） */
                    size_t overlap = 0;
                    size_t min_len = lens[i] < lens[j] ? lens[i] : lens[j];
                    if (min_len > 10)
                    {
                        size_t window = (min_len > 64) ? 64 : min_len;
                        for (size_t w = 0; w + window <= lens[i]; w += window / 2)
                        {
                            for (size_t v = 0; v + window <= lens[j]; v += window / 2)
                            {
                                if (memcmp(contents[i] + w, contents[j] + v, window) == 0)
                                {
                                    overlap++;
                                    break;
                                }
                            }
                        }
                        size_t max_windows = (lens[i] / (window / 2 + 1)) + 1;
                        similarity = (max_windows > 0) ? (float) overlap / (float) max_windows : 0.0f;
                    }
                }

                /* === A13 FIX: 仅释放在缓存之外独立获取的向量 === */
                /* 如果vec_i是从缓存获取的，不要释放；如果是fallback分配的，需要释放 */
                int free_vec_i = (cached_vecs && cached_vecs[i] == vec_i) ? 0 : 1;
                int free_vec_j = (cached_vecs && cached_vecs[j] == vec_j) ? 0 : 1;
                if (free_vec_i && vec_i) AGENTOS_FREE(vec_i);
                if (free_vec_j && vec_j) AGENTOS_FREE(vec_j);

                if (similarity > 0.3f)
                {
                    agentos_knowledge_graph_add_relation(
                        handle->l3_struct, ids[j], ids[i], AGENTOS_RELATION_SIMILAR_TO, similarity);
                }

                /* 包含关系: 长内容包含短内容 */
                if (lens[i] > lens[j] * 2 && lens[j] > 5)
                {
                    if (memmem(contents[i], lens[i], contents[j], lens[j]) != NULL)
                    {
                        agentos_knowledge_graph_add_relation(
                            handle->l3_struct, ids[j], ids[i], AGENTOS_RELATION_MEMBERS_OF, 0.9f);
                    }
                }

                /* === A4 FIX: 双向因果检测，避免对所有j<i创建错误因果边 ===
                 * 要求：cause侧含效果指示词(therefore/thus...)，effect侧含原因指示词(because/due to...) */
                {
                    int cause_markers_found = 0;
                    static const char *cause_indicators[] = {
                        "therefore", "thus", "hence", "so that", "leads to", "caused", "result", "consequently"};
                    for (size_t m = 0; m < sizeof(cause_indicators) / sizeof(cause_indicators[0]); m++)
                    {
                        if (strstr(contents[j], cause_indicators[m]) != NULL)
                        {
                            cause_markers_found = 1;
                            break;
                        }
                    }

                    int effect_markers_found = 0;
                    static const char *effect_indicators[] = {
                        "because", "due to", "since", "as a result", "owing to", "on account of"};
                    for (size_t m = 0; m < sizeof(effect_indicators) / sizeof(effect_indicators[0]); m++)
                    {
                        if (strstr(contents[i], effect_indicators[m]) != NULL)
                        {
                            effect_markers_found = 1;
                            break;
                        }
                    }

                    /* 只有双向都含因果标记时才创建因果边 */
                    if (cause_markers_found && effect_markers_found)
                    {
                        agentos_knowledge_graph_add_relation(
                            handle->l3_struct, ids[j], ids[i], AGENTOS_RELATION_CAUSES, 0.7f);
                    }
                    else if (cause_markers_found || effect_markers_found)
                    {
                        /* 单向标记仅以较低置信度创建 */
                        agentos_knowledge_graph_add_relation(
                            handle->l3_struct, ids[j], ids[i], AGENTOS_RELATION_CAUSES, 0.35f);
                    }
                }
            }
        }
    } /* end if (handle->l3_struct) */

    /* === A13 FIX: 释放预取的向量缓存（L3完成后，L4前释放） === */
    if (cached_vecs)
    {
        for (size_t k = 0; k < count; k++)
        {
            if (cached_vecs[k])
                AGENTOS_FREE(cached_vecs[k]);
        }
        AGENTOS_FREE(cached_vecs);
    }
    if (cached_dims)
        AGENTOS_FREE(cached_dims);
#else
    char  **contents = NULL;
    size_t *lens     = NULL;
#endif

    /* ========== L4 规则挖掘 ========== */
#ifndef MEMORYROVOL_OSS
    if (handle->l4_pattern && count >= 3)
    {
        /* === S26 FIX: 批次处理而非逐条O(n²)循环 ===
         * 从预加载的内容采样EVOLVE_BATCH_SIZE条进行规则挖掘 */
        size_t sample_count = (count < EVOLVE_BATCH_SIZE) ? count : EVOLVE_BATCH_SIZE;
        size_t step         = count / sample_count;
        if (step < 1) step = 1;

        for (size_t si = 0; si < sample_count; si++)
        {
            size_t i = si * step;
            if (i >= count) break;

            /* 优先使用已预加载的 contents，避免重复L1读取 */
            char  *item_data = NULL;
            if (contents && contents[i])
            {
                item_data = contents[i];
            }
            /* 回退到L1读取 */
            if (!item_data)
            {
                void  *raw_data = NULL;
                size_t raw_len  = 0;
                err = agentos_layer1_raw_read(handle->l1_raw, ids[i], &raw_data, &raw_len);
                if (err != AGENTOS_SUCCESS || !raw_data)
                    continue;
                item_data = (char *) raw_data;
            }

            /* 通过L2检索相似记忆 */
            char **sim_ids    = NULL;
            float *sim_scores = NULL;
            size_t sim_count  = 0;
            agentos_layer2_feature_search(
                handle->l2_feature, item_data, 5, &sim_ids, &sim_scores, &sim_count);

            if (sim_count >= 2)
            {
                const char **cluster_ids = (const char **) sim_ids;
                char        *rule_text   = NULL;
                agentos_rule_generator_from_cluster(handle->l4_pattern, cluster_ids, sim_count, &rule_text);
                if (rule_text && handle->l4_rule_lock)
                {
                    agentos_mutex_lock(handle->l4_rule_lock);
                    if (handle->l4_rule_count < MAX_STORED_RULES)
                    {
                        handle->l4_rules[handle->l4_rule_count] = rule_text;
                        handle->l4_rule_count++;
                        rule_text = NULL;
                    }
                    agentos_mutex_unlock(handle->l4_rule_lock);
                    if (rule_text)
                        AGENTOS_FREE(rule_text);
                }
                else if (rule_text)
                {
                    AGENTOS_FREE(rule_text);
                }
            }

            if (sim_ids)
            {
                for (size_t si2 = 0; si2 < sim_count; si2++)
                    AGENTOS_FREE(sim_ids[si2]);
                AGENTOS_FREE(sim_ids);
            }
            if (sim_scores)
                AGENTOS_FREE(sim_scores);

            /* 只释放非预加载的数据 */
            if (!contents || !contents[i])
                AGENTOS_FREE(item_data);
        }
    }
#endif

    /* 释放预加载内容 */
    if (contents)
    {
        for (size_t i = 0; i < count; i++)
        {
            if (contents[i])
                AGENTOS_FREE(contents[i]);
        }
        AGENTOS_FREE(contents);
    }
    if (lens)
        AGENTOS_FREE(lens);

    /* ========== 遗忘裁剪 ========== */
#ifndef MEMORYROVOL_OSS
    if (handle->forgetting && !force)
    {
        uint32_t pruned = 0;
        agentos_forgetting_prune(handle->forgetting, &pruned);
    }
#endif

    if (ids)
    {
        agentos_free_string_array(ids, count);
    }

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_retrieve(agentos_memoryrov_handle_t *handle,
                                           const char                 *query,
                                           size_t                      max_results,
                                           agentos_memory_t          **out_results,
                                           size_t                     *out_count)
{
    if (!handle || !query || !out_results || !out_count || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    if (max_results == 0)
    {
        *out_results = NULL;
        *out_count   = 0;
        return AGENTOS_EINVAL;
    }

    /* 使用 L2 特征层进行相似度检索 */
    char          **result_ids   = NULL;
    float          *scores       = NULL;
    size_t          result_count = 0;
    agentos_error_t err          = AGENTOS_SUCCESS;

    err = agentos_layer2_feature_search(
        handle->l2_feature, query, (uint32_t) max_results, &result_ids, &scores, &result_count);

    if (err != AGENTOS_SUCCESS || result_count == 0)
    {
        *out_results = NULL;
        *out_count   = 0;
        if (result_ids)
        {
            for (size_t i = 0; i < result_count; i++)
            {
                if (result_ids[i])
                    AGENTOS_FREE(result_ids[i]);
            }
            AGENTOS_FREE(result_ids);
        }
        if (scores)
            AGENTOS_FREE(scores);
        return err;
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX S4: L3 知识图谱扩展 ===
     * 对每个 L2 候选，查询 L3 图谱中相关实体，扩展检索广度
     */
    if (handle->l3_struct && result_count < max_results)
    {
        /* 收集扩展 ID，使用固定上限避免膨胀 */
        size_t  expand_limit = max_results * 2;
        char  **expanded_ids = (char **) AGENTOS_CALLOC(expand_limit, sizeof(char *));
        float  *expanded_scores =
            (float *) AGENTOS_CALLOC(expand_limit, sizeof(float));
        size_t expanded_count = 0;

        if (expanded_ids && expanded_scores)
        {
            /* 先复制原始结果 */
            for (size_t i = 0; i < result_count && expanded_count < expand_limit; i++)
            {
                expanded_ids[expanded_count]    = AGENTOS_STRDUP(result_ids[i]);
                expanded_scores[expanded_count] = scores[i];
                expanded_count++;
            }

            /* 对每个候选查询 L3 图谱 */
            for (size_t i = 0; i < result_count && expanded_count < expand_limit; i++)
            {
                char  **related_ids = NULL;
                size_t  related_count = 0;
                agentos_error_t kg_err =
                    agentos_knowledge_graph_query(handle->l3_struct, result_ids[i],
                                                   AGENTOS_RELATION_SIMILAR_TO,
                                                   &related_ids, &related_count);
                if (kg_err == AGENTOS_SUCCESS && related_ids && related_count > 0)
                {
                    for (size_t j = 0; j < related_count && expanded_count < expand_limit; j++)
                    {
                        if (!related_ids[j])
                            continue;
                        /* 去重检查 */
                        int dup = 0;
                        for (size_t k = 0; k < expanded_count; k++)
                        {
                            if (expanded_ids[k] && strcmp(expanded_ids[k], related_ids[j]) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                        {
                            expanded_ids[expanded_count]    = AGENTOS_STRDUP(related_ids[j]);
                            expanded_scores[expanded_count] = scores[i] * 0.7f; /* 图谱关系得分衰减 */
                            expanded_count++;
                        }
                    }
                    for (size_t j = 0; j < related_count; j++)
                        AGENTOS_FREE(related_ids[j]);
                    AGENTOS_FREE(related_ids);
                }
            }

            /* === FIX S4: 吸引子网络精排 === */
            if (handle->attractor && expanded_count > 1)
            {
                agentos_feature_vector_t *qvec = NULL;
                err = agentos_layer2_feature_get_vector(handle->l2_feature, query, &qvec);
                if (err == AGENTOS_SUCCESS && qvec && qvec->dim > 0)
                {
                    char   *best_id       = NULL;
                    float   best_conf     = 0.0f;
                    agentos_error_t attr_err = agentos_attractor_network_retrieve(
                        handle->attractor, qvec->data,
                        (const char **) expanded_ids, expanded_count,
                        &best_id, &best_conf);
                    if (attr_err == AGENTOS_SUCCESS && best_id)
                    {
                        /* 将吸引子最高分候选置顶 */
                        for (size_t i = 0; i < expanded_count; i++)
                        {
                            if (expanded_ids[i] && strcmp(expanded_ids[i], best_id) == 0)
                            {
                                expanded_scores[i] = best_conf > expanded_scores[i] ? best_conf : expanded_scores[i];
                                /* 冒泡到第一位 */
                                if (i > 0)
                                {
                                    char  *tmp_id  = expanded_ids[0];
                                    float  tmp_sc  = expanded_scores[0];
                                    expanded_ids[0]    = expanded_ids[i];
                                    expanded_scores[0] = expanded_scores[i];
                                    expanded_ids[i]    = tmp_id;
                                    expanded_scores[i] = tmp_sc;
                                }
                                break;
                            }
                        }
                        AGENTOS_FREE(best_id);
                    }
                    agentos_feature_vector_free(qvec);
                }
            }

            /* 用扩展结果替换原始结果 */
            for (size_t i = 0; i < result_count; i++)
                AGENTOS_FREE(result_ids[i]);
            AGENTOS_FREE(result_ids);
            AGENTOS_FREE(scores);
            result_ids   = expanded_ids;
            scores       = expanded_scores;
            result_count = expanded_count;
            /* 截断到 max_results */
            if (result_count > max_results)
            {
                for (size_t i = max_results; i < result_count; i++)
                {
                    AGENTOS_FREE(expanded_ids[i]);
                }
                result_count = max_results;
            }
        }
        else
        {
            /* 分配失败，释放并保持原结果 */
            if (expanded_ids)
                AGENTOS_FREE(expanded_ids);
            if (expanded_scores)
                AGENTOS_FREE(expanded_scores);
        }
    }
#endif  /* MEMORYROVOL_OSS */

    *out_results = (agentos_memory_t *) AGENTOS_CALLOC(result_count, sizeof(agentos_memory_t));
    if (!*out_results)
    {
        if (result_ids)
        {
            for (size_t i = 0; i < result_count; i++)
            {
                if (result_ids[i])
                    AGENTOS_FREE(result_ids[i]);
            }
            AGENTOS_FREE(result_ids);
        }
        if (scores)
            AGENTOS_FREE(scores);
        return AGENTOS_ENOMEM;
    }

    /* 填充结果 */
    for (size_t i = 0; i < result_count; i++)
    {
        (*out_results)[i].record_id = result_ids[i] ? AGENTOS_STRDUP(result_ids[i]) : NULL;
        if (!(*out_results)[i].record_id)
        {
            for (size_t j = 0; j < i; j++)
            {
                AGENTOS_FREE((*out_results)[j].record_id);
                AGENTOS_FREE((*out_results)[j].data);
            }
            AGENTOS_FREE(*out_results);
            *out_results = NULL;
            for (size_t k = 0; k < result_count; k++)
            {
                if (result_ids[k])
                    AGENTOS_FREE(result_ids[k]);
            }
            AGENTOS_FREE(result_ids);
            AGENTOS_FREE(scores);
            return AGENTOS_ENOMEM;
        }
        (*out_results)[i].score      = scores[i];
        (*out_results)[i].created_at = time(NULL);
        (*out_results)[i].updated_at = time(NULL);

        /* 从 L1 读取内容 */
        void           *data     = NULL;
        size_t          len      = 0;
        agentos_error_t read_err = agentos_layer1_raw_read(handle->l1_raw, result_ids[i], &data, &len);
        if (read_err == AGENTOS_SUCCESS && data)
        {
            (*out_results)[i].data     = data;
            (*out_results)[i].data_len = len;
            (*out_results)[i].metadata = NULL;
        }
        else
        {
            (*out_results)[i].data     = NULL;
            (*out_results)[i].data_len = 0;
            (*out_results)[i].metadata = NULL;
        }
    }

    *out_count = result_count;

    for (size_t i = 0; i < result_count; i++)
    {
        if (result_ids[i])
            AGENTOS_FREE(result_ids[i]);
    }
    AGENTOS_FREE(result_ids);
    AGENTOS_FREE(scores);

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_forget(agentos_memoryrov_handle_t *handle)
{
    if (!handle || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    if (!handle->forgetting)
        return AGENTOS_ENOTSUP;

#ifndef MEMORYROVOL_OSS
    uint32_t pruned_count = 0;
    return agentos_forgetting_prune(handle->forgetting, &pruned_count);
#else
    return AGENTOS_ENOTSUP;
#endif
}

agentos_error_t agentos_memoryrov_write_raw(
    agentos_memoryrov_handle_t *handle, const void *data, size_t len, const char *metadata, char **out_record_id)
{
    if (!handle || !data || len == 0 || !out_record_id || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    if (agentos_license_is_trial())
    {
        if (agentos_license_trial_expired())
            return AGENTOS_ELICENSE;
        if (agentos_license_trial_check_write() < 0)
            return AGENTOS_ELICENSE;
        agentos_sleep_ms(AGENTOS_TRIAL_DELAY_SEC * 1000);
    }

    if (agentos_license_is_revoked())
        return AGENTOS_ELICENSE;

    if (agentos_metering_check_quota(AGENTOS_METER_RECORDS) < 0)
        return AGENTOS_ELICENSE;

    char id[64];
#ifdef AGENTOS_HAS_UUID
    agentos_uuid_error_t uuid_err = agentos_uuid_with_prefix("raw_", id, sizeof(id));
    if (uuid_err != AGENTOS_UUID_SUCCESS)
    {
        snprintf(id, sizeof(id), "raw_%lu_%zu", (unsigned long) time(NULL), (size_t) handle);
    }
#else
    snprintf(id, sizeof(id), "raw_%lu_%zu", (unsigned long) time(NULL), (size_t) handle);
#endif
    agentos_error_t err = agentos_layer1_raw_write(handle->l1_raw, id, (const char *) data, len);
    if (err != AGENTOS_SUCCESS)
    {
        return err;
    }
    *out_record_id = AGENTOS_STRDUP(id);
    if (!*out_record_id)
    {
        /* === C3 配套: 事务回滚用 purge 物理清除，避免遗留 tombstone === */
        agentos_layer1_raw_purge(handle->l1_raw, id);
        return AGENTOS_ENOMEM;
    }

    /* === FIX F1: 写入后同步索引到 L2 特征层 === */
    err = agentos_layer2_feature_add(handle->l2_feature, id, (const char *) data);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_WARN("write_raw: L2 index failed for %s (err=%d), record stored in L1 only", id, err);
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX F1: 写入后同步注册到 L3 知识图谱 === */
    if (handle->l3_struct)
    {
        err = agentos_knowledge_graph_add_entity(handle->l3_struct, id);
        if (err != AGENTOS_SUCCESS)
        {
            AGENTOS_LOG_WARN("write_raw: L3 entity registration failed for %s (err=%d)", id, err);
        }
    }
#endif

    if (metadata && metadata[0] && handle->meta_db)
    {
        agentos_raw_metadata_t meta;
        AGENTOS_MEMSET(&meta, 0, sizeof(meta));
        meta.record_id    = AGENTOS_STRDUP(id);
        meta.data_len     = len;
        meta.data_size    = len;
        meta.content_type = AGENTOS_STRDUP(metadata);
        meta.created_ns   = agentos_time_ns();
        meta.modified_ns  = meta.created_ns;
        meta.last_access  = meta.created_ns;
        meta.timestamp    = meta.created_ns;
        meta.access_count = 0;
        meta.importance   = 1.0;
        agentos_raw_metadata_db_upsert(handle->meta_db, &meta);
        AGENTOS_FREE(meta.record_id);
        AGENTOS_FREE(meta.content_type);
    }

    agentos_metering_increment(AGENTOS_METER_RECORDS, 1);
    agentos_metering_increment(AGENTOS_METER_STORAGE_BYTES, (uint64_t) len);

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_get_raw(agentos_memoryrov_handle_t *handle,
                                          const char                 *record_id,
                                          void                      **out_data,
                                          size_t                     *out_len)
{
    if (!handle || !record_id || !out_data || !out_len || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }
    return agentos_layer1_raw_read(handle->l1_raw, record_id, out_data, out_len);
}

agentos_error_t agentos_memoryrov_delete_raw(agentos_memoryrov_handle_t *handle, const char *record_id)
{
    if (!handle || !record_id || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }
    return agentos_layer1_raw_delete(handle->l1_raw, record_id);
}

agentos_error_t agentos_memoryrov_query(agentos_memoryrov_handle_t *handle,
                                        const char                 *query,
                                        uint32_t                    limit,
                                        char                     ***out_record_ids,
                                        float                     **out_scores,
                                        size_t                     *out_count)
{
    if (!handle || !query || !out_record_ids || !out_scores || !out_count || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }
    if (limit == 0)
    {
        *out_record_ids = NULL;
        *out_scores     = NULL;
        *out_count      = 0;
        return AGENTOS_EINVAL;
    }

    agentos_error_t err = agentos_layer2_feature_search(
        handle->l2_feature, query, limit, out_record_ids, out_scores, out_count);
    if (err != AGENTOS_SUCCESS)
        return err;

#ifndef MEMORYROVOL_OSS
    /* === FIX S27: L3 知识图谱扩展 ===
     * 与 agentos_memoryrov_retrieve 保持一致，通过 L3 图谱
     * 扩展 L2 初步检索结果，提升召回广度。
     */
    if (handle->l3_struct && *out_count > 0 && *out_count < limit)
    {
        char  **expanded_ids    = (char **) AGENTOS_CALLOC(limit * 2, sizeof(char *));
        float  *expanded_scores = (float *) AGENTOS_CALLOC(limit * 2, sizeof(float));
        size_t  expanded_count  = 0;

        if (expanded_ids && expanded_scores)
        {
            /* 先复制原始结果 */
            for (size_t i = 0; i < *out_count && expanded_count < limit * 2; i++)
            {
                expanded_ids[expanded_count]    = AGENTOS_STRDUP((*out_record_ids)[i]);
                expanded_scores[expanded_count] = (*out_scores)[i];
                expanded_count++;
            }

            /* 对每个候选查询 L3 图谱 */
            for (size_t i = 0; i < *out_count && expanded_count < limit * 2; i++)
            {
                char  **related_ids   = NULL;
                size_t  related_count = 0;
                agentos_error_t kg_err =
                    agentos_knowledge_graph_query(handle->l3_struct,
                                                   (*out_record_ids)[i],
                                                   AGENTOS_RELATION_SIMILAR_TO,
                                                   &related_ids, &related_count);
                if (kg_err == AGENTOS_SUCCESS && related_ids && related_count > 0)
                {
                    for (size_t j = 0; j < related_count && expanded_count < limit * 2; j++)
                    {
                        if (!related_ids[j])
                            continue;
                        /* 去重 */
                        int dup = 0;
                        for (size_t k = 0; k < expanded_count; k++)
                        {
                            if (expanded_ids[k] &&
                                strcmp(expanded_ids[k], related_ids[j]) == 0)
                            {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                        {
                            expanded_ids[expanded_count]    = AGENTOS_STRDUP(related_ids[j]);
                            expanded_scores[expanded_count] = (*out_scores)[i] * 0.7f;
                            expanded_count++;
                        }
                    }
                    for (size_t j = 0; j < related_count; j++)
                        AGENTOS_FREE(related_ids[j]);
                    AGENTOS_FREE(related_ids);
                }
            }

            /* 用扩展结果替换原始结果 */
            for (size_t i = 0; i < *out_count; i++)
                AGENTOS_FREE((*out_record_ids)[i]);
            AGENTOS_FREE(*out_record_ids);
            AGENTOS_FREE(*out_scores);
            *out_record_ids = expanded_ids;
            *out_scores     = expanded_scores;
            *out_count      = expanded_count;

            /* 截断到 limit */
            if (*out_count > limit)
            {
                for (size_t i = limit; i < *out_count; i++)
                    AGENTOS_FREE(expanded_ids[i]);
                *out_count = limit;
            }
        }
        else
        {
            if (expanded_ids)
                AGENTOS_FREE(expanded_ids);
            if (expanded_scores)
                AGENTOS_FREE(expanded_scores);
        }
    }
#endif  /* MEMORYROVOL_OSS */

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_stats(agentos_memoryrov_handle_t *handle, char **out_stats)
{
    if (!handle || !out_stats || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

    size_t          l1_count = 0;
    char          **l1_ids   = NULL;
    agentos_error_t err      = agentos_layer1_raw_list_ids(handle->l1_raw, &l1_ids, &l1_count);
    if (err != AGENTOS_SUCCESS)
    {
        l1_count = 0;
    }
    if (l1_ids)
    {
        agentos_free_string_array(l1_ids, l1_count);
    }

    size_t l2_count = 0;
    if (handle->l2_feature)
    {
        agentos_layer2_feature_stats(handle->l2_feature, &l2_count);
    }

    size_t l3_entity_count   = 0;
    size_t l3_relation_count = 0;
#ifndef MEMORYROVOL_OSS
    if (handle->l3_struct)
    {
        agentos_knowledge_graph_stats(handle->l3_struct, &l3_entity_count, &l3_relation_count);
    }
#endif

    size_t l4_rule_count = 0;
#ifndef MEMORYROVOL_OSS
    if (handle->l4_pattern)
    {
        agentos_rule_generator_stats(handle->l4_pattern, &l4_rule_count);
    }
#endif

    char buf[1024];
    int  len = snprintf(buf,
                       sizeof(buf),
                       "{\"l1_raw\":{\"items\":%zu},"
                        "\"l2_feature\":{\"indexed\":%zu},"
                        "\"l3_structure\":{\"entities\":%zu,\"relations\":%zu},"
                        "\"l4_pattern\":{\"rules\":%zu}}",
                       l1_count,
                       l2_count,
                       l3_entity_count,
                       l3_relation_count,
                       l4_rule_count);

    if (len < 0 || len >= (int) sizeof(buf))
    {
        return AGENTOS_EOVERFLOW;
    }

    *out_stats = AGENTOS_STRDUP(buf);
    if (!*out_stats)
        return AGENTOS_ENOMEM;

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_mount(agentos_memoryrov_handle_t *handle, const char *record_id, const char *context)
{
    if (!handle || !record_id || !handle->initialized)
    {
        return AGENTOS_EINVAL;
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX F4: 使用 mounter 模块进行正确的挂载管理 === */
    if (handle->mounter)
    {
        char           *content = NULL;
        agentos_error_t err     = agentos_mounter_mount(handle->mounter, record_id, context, &content);
        if (content)
            AGENTOS_FREE(content); /* 挂载成功，内部已管理 */
        if (err == AGENTOS_SUCCESS || err == AGENTOS_ERESOURCE)
        {
            /* ERESOURCE: 窗口已满但挂载已记录，后续通过retrieve使用 */
            AGENTOS_LOG_INFO("mount: %s token_limit=%d status=%d", record_id, (err == AGENTOS_SUCCESS), err);
        }
        return err;
    }
#endif

    /* 降级路径：无 mounter 时，仅更新元数据 */
    void           *data = NULL;
    size_t          len  = 0;
    agentos_error_t err  = agentos_layer1_raw_read(handle->l1_raw, record_id, &data, &len);
    if (err != AGENTOS_SUCCESS)
    {
        return err;
    }
    AGENTOS_FREE(data);

    if (context && context[0] && handle->meta_db)
    {
        agentos_raw_metadata_t *existing = NULL;
        agentos_raw_metadata_db_query(handle->meta_db, record_id, &existing);
        if (existing)
        {
            if (existing->source)
                AGENTOS_FREE(existing->source);
            existing->source = AGENTOS_STRDUP(context);
            existing->access_count++;
            existing->last_access = agentos_time_ns();
            agentos_raw_metadata_db_upsert(handle->meta_db, existing);
            agentos_raw_metadata_free(existing);
        }
    }

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memoryrov_get_rules(agentos_memoryrov_handle_t *handle,
                                            char                    ***out_rules,
                                            size_t                    *out_count)
{
    if (!handle || !out_rules || !out_count || !handle->initialized)
        return AGENTOS_EINVAL;

#ifndef MEMORYROVOL_OSS
    if (!handle->l4_rule_lock)
    {
        *out_rules = NULL;
        *out_count = 0;
        return AGENTOS_SUCCESS;
    }

    agentos_mutex_lock(handle->l4_rule_lock);
    size_t count = handle->l4_rule_count;
    if (count == 0 || !handle->l4_rules)
    {
        agentos_mutex_unlock(handle->l4_rule_lock);
        *out_rules = NULL;
        *out_count = 0;
        return AGENTOS_SUCCESS;
    }

    char **rules = (char **) AGENTOS_CALLOC(count, sizeof(char *));
    if (!rules)
    {
        agentos_mutex_unlock(handle->l4_rule_lock);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < count; i++)
    {
        rules[i] = AGENTOS_STRDUP(handle->l4_rules[i]);
        if (!rules[i])
        {
            for (size_t j = 0; j < i; j++)
                AGENTOS_FREE(rules[j]);
            AGENTOS_FREE(rules);
            agentos_mutex_unlock(handle->l4_rule_lock);
            return AGENTOS_ENOMEM;
        }
    }
    agentos_mutex_unlock(handle->l4_rule_lock);

    *out_rules = rules;
    *out_count = count;
    return AGENTOS_SUCCESS;
#else
    *out_rules = NULL;
    *out_count = 0;
    return AGENTOS_SUCCESS;
#endif
}

/* ==================== L3 结构层公共 API（C2: bridge 暴露 L3 bind_entity） ====================
 *
 * 此前 bridge 的 memoryrovol_l3_bind_entity / memoryrovol_l3_query_relations
 * 返回 ENOTSUP 桩（layer3_structure 为内部模块，无公共包装从 handle 暴露）。
 * 本节新增公共 API，内部转调 agentos_knowledge_graph_* KG API，消除桩函数。
 */

#ifndef MEMORYROVOL_OSS
#ifdef AGENTOS_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

/* 关系类型字符串 → 枚举映射。未匹配时返回 AGENTOS_RELATION_ANY（调用方据weight建边）。 */
static agentos_relation_type_t l3_parse_relation_type(const char *type_str)
{
    if (!type_str)
        return AGENTOS_RELATION_ANY;
    if (strcmp(type_str, "BEFORE") == 0)
        return AGENTOS_RELATION_BEFORE;
    if (strcmp(type_str, "AFTER") == 0)
        return AGENTOS_RELATION_AFTER;
    if (strcmp(type_str, "CAUSES") == 0)
        return AGENTOS_RELATION_CAUSES;
    if (strcmp(type_str, "ENABLED_BY") == 0)
        return AGENTOS_RELATION_ENABLED_BY;
    if (strcmp(type_str, "MEMBERS_OF") == 0)
        return AGENTOS_RELATION_MEMBERS_OF;
    if (strcmp(type_str, "SIMILAR_TO") == 0)
        return AGENTOS_RELATION_SIMILAR_TO;
    return AGENTOS_RELATION_ANY;
}

agentos_error_t agentos_memoryrov_l3_bind_entity(agentos_memoryrov_handle_t *handle,
                                                 const char                 *record_id,
                                                 const char                 *entity_type,
                                                 const char                 *relations_json)
{
    if (!handle || !handle->initialized || !record_id)
        return AGENTOS_EINVAL;

    if (!handle->l3_struct)
        return AGENTOS_ENOTSUP;

    (void)entity_type; /* 当前 KG 无类型字段，保留供未来扩展 */

    /* 1. 注册实体节点 */
    agentos_error_t err = agentos_knowledge_graph_add_entity(handle->l3_struct, record_id);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_WARN("l3_bind_entity: add_entity failed for '%s' (err=%d)", record_id, (int)err);
        return err;
    }

    /* 2. 无关系 JSON 或为空 — 仅注册实体，成功返回 */
    if (!relations_json || !relations_json[0])
        return AGENTOS_SUCCESS;

#ifdef AGENTOS_HAS_CJSON
    cJSON *rels = cJSON_Parse(relations_json);
    if (!rels)
    {
        AGENTOS_LOG_WARN("l3_bind_entity: relations_json parse failed for '%s' — "
                         "entity registered but no relations added", record_id);
        return AGENTOS_SUCCESS; /* 实体已注册，关系解析失败不回滚 */
    }

    if (!cJSON_IsArray(rels))
    {
        AGENTOS_LOG_WARN("l3_bind_entity: relations_json not an array for '%s'", record_id);
        cJSON_Delete(rels);
        return AGENTOS_SUCCESS;
    }

    int added = 0;
    int failed = 0;
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, rels)
    {
        cJSON *to_node = cJSON_GetObjectItem(item, "to");
        cJSON *type_node = cJSON_GetObjectItem(item, "type");
        cJSON *weight_node = cJSON_GetObjectItem(item, "weight");

        if (!to_node || !cJSON_IsString(to_node) || !to_node->valuestring || !to_node->valuestring[0])
        {
            failed++;
            continue;
        }

        const char *to_id = to_node->valuestring;
        agentos_relation_type_t rel_type = AGENTOS_RELATION_ANY;
        if (type_node && cJSON_IsString(type_node))
            rel_type = l3_parse_relation_type(type_node->valuestring);

        float weight = 1.0f;
        if (weight_node && cJSON_IsNumber(weight_node))
            weight = (float)weight_node->valuedouble;

        /* 确保目标实体存在（KG 要求两端节点先注册） */
        agentos_error_t add_err = agentos_knowledge_graph_add_entity(handle->l3_struct, to_id);
        if (add_err != AGENTOS_SUCCESS && add_err != AGENTOS_EEXIST)
        {
            AGENTOS_LOG_DEBUG("l3_bind_entity: target add_entity '%s' failed (err=%d)", to_id, (int)add_err);
            failed++;
            continue;
        }

        agentos_error_t rel_err = agentos_knowledge_graph_add_relation(
            handle->l3_struct, record_id, to_id, rel_type, weight);
        if (rel_err == AGENTOS_SUCCESS)
            added++;
        else
            failed++;
    }

    cJSON_Delete(rels);
    AGENTOS_LOG_INFO("l3_bind_entity: '%s' registered, %d relations added, %d failed",
                     record_id, added, failed);
    return AGENTOS_SUCCESS;
#else
    /* 无 cJSON：实体已注册，但无法解析关系数组。记录警告但不失败
     * （实体注册本身是有效操作）。 */
    AGENTOS_LOG_WARN("l3_bind_entity: cJSON unavailable — entity '%s' registered "
                     "but relations_json not parsed", record_id);
    return AGENTOS_SUCCESS;
#endif
}

agentos_error_t agentos_memoryrov_l3_query_relations(agentos_memoryrov_handle_t *handle,
                                                     const char                 *entity_id,
                                                     char                      **out_json)
{
    if (!handle || !handle->initialized || !entity_id || !out_json)
        return AGENTOS_EINVAL;

    *out_json = NULL;

    if (!handle->l3_struct)
        return AGENTOS_ENOTSUP;

    char **related_ids = NULL;
    size_t count = 0;
    agentos_error_t err = agentos_knowledge_graph_query(
        handle->l3_struct, entity_id, AGENTOS_RELATION_ANY, &related_ids, &count);

    if (err == AGENTOS_ENOENT)
    {
        /* 实体不存在 — 返回空数组 JSON */
        *out_json = AGENTOS_STRDUP("[]");
        return AGENTOS_ENOENT;
    }
    if (err != AGENTOS_SUCCESS)
        return err;

    /* 构建 JSON 数组：["id1","id2",...]。先计算所需缓冲区大小。 */
    size_t total_len = 4; /* "[]" + nul */
    for (size_t i = 0; i < count; i++)
    {
        if (related_ids[i])
            total_len += strlen(related_ids[i]) + 4; /* "..." + , */
    }

    char *buf = (char *)AGENTOS_MALLOC(total_len);
    if (!buf)
    {
        for (size_t i = 0; i < count; i++)
            AGENTOS_FREE(related_ids[i]);
        AGENTOS_FREE(related_ids);
        return AGENTOS_ENOMEM;
    }

    size_t pos = 0;
    pos += snprintf(buf + pos, total_len - pos, "[");
    for (size_t i = 0; i < count; i++)
    {
        if (!related_ids[i])
            continue;
        const char *sep = (pos > 1) ? "," : "";
        pos += snprintf(buf + pos, total_len - pos, "%s\"%s\"", sep, related_ids[i]);
    }
    pos += snprintf(buf + pos, total_len - pos, "]");

    /* 释放 KG query 输出 */
    for (size_t i = 0; i < count; i++)
        AGENTOS_FREE(related_ids[i]);
    AGENTOS_FREE(related_ids);

    *out_json = buf;
    return AGENTOS_SUCCESS;
}
#else
/* OSS 模式：L3 未编译，返回 ENOTSUP */
agentos_error_t agentos_memoryrov_l3_bind_entity(agentos_memoryrov_handle_t *handle,
                                                 const char                 *record_id,
                                                 const char                 *entity_type,
                                                 const char                 *relations_json)
{
    (void)handle;
    (void)record_id;
    (void)entity_type;
    (void)relations_json;
    return AGENTOS_ENOTSUP;
}

agentos_error_t agentos_memoryrov_l3_query_relations(agentos_memoryrov_handle_t *handle,
                                                     const char                 *entity_id,
                                                     char                      **out_json)
{
    (void)handle;
    (void)entity_id;
    if (out_json)
        *out_json = NULL;
    return AGENTOS_ENOTSUP;
}
#endif
