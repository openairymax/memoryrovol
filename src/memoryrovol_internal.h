/**
 * @file memoryrovol_internal.h
 * @brief MemoryRovol 内部结构定义（仅供测试和内部模块使用）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef MEMORYROVOL_INTERNAL_H
#define MEMORYROVOL_INTERNAL_H

#include "memoryrovol.h"
#include "layer1_raw.h"
#include "layer2_feature.h"

#ifndef MEMORYROVOL_OSS
#include "layer3_structure.h"
#include "layer4_pattern.h"
#include "forgetting.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 前向声明：挂载器、吸引子网络、重排序器类型
 * 必须在 struct 体外声明（C 标准不允许在 struct 体内出现无成员名的声明）
 */
struct airy_mr_mounter;
struct airy_mr_attractor_network;
struct airy_mr_reranker;
struct airy_mr_monitoring;

/**
 * @brief MemoryRovol 系统句柄结构（内部可见）
 */
struct airy_mr_handle {
    airy_mr_l1_t     *l1_raw;     /**< L1 原始卷 */
    airy_mr_l2_t *l2_feature; /**< L2 特征层 */
#ifndef MEMORYROVOL_OSS
    airy_mr_kg_t        *l3_struct;     /**< L3 结构层（知识图谱） */
    airy_mr_rule_gen_t         *l4_pattern;    /**< L4 模式层（规则生成器） */
    airy_mr_forgetting_engine_t      *forgetting;    /**< 遗忘模块 */
    char                            **l4_rules;      /**< L4 已存储规则列表 */
    size_t                            l4_rule_count; /**< L4 已存储规则数 */
    airy_mr_mutex_t                  *l4_rule_lock;  /**< L4 规则列表互斥锁 */
    struct airy_mr_mounter           *mounter;       /**< 记忆挂载器 */
    struct airy_mr_attractor_network *attractor;     /**< 吸引子网络检索器 */
    struct airy_mr_reranker          *reranker;       /**< 重排序器 */
#else
    void *l3_struct;
    void *l4_pattern;
    void *forgetting;
#endif
    airy_mr_raw_metadata_db_t *meta_db;     /**< 元数据数据库 */
    struct airy_mr_monitoring *monitoring;  /**< 健康巡检（O-79，线程运行中） */
    int                        initialized; /**< 初始化标志 */
};

#ifdef __cplusplus
}
#endif

#endif /* MEMORYROVOL_INTERNAL_H */