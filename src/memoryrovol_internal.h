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

/*
 * 监控子系统内部契约（实现见 src/monitoring.c）。
 * O-79 把 create/start/destroy 接进了句柄生命周期，但四条 record 接口
 * 全仓零调用：巡检线程每轮数着恒为零的计数，健康分恒 1.0，指标收集器
 * 建了又销毁、从无写入。契约集中声明在此，数据面按下列口径喂数：
 *   write = L1 落盘一次；read = 显式按 id 读一次；
 *   query = 检索入口一次（recall_items 为过滤后的返回条数）。
 */
airy_err_t airy_mr_monitoring_create(const char *monitoring_id,
                                     struct airy_mr_monitoring **out_monitoring);
airy_err_t airy_mr_monitoring_start(struct airy_mr_monitoring *monitoring);
void       airy_mr_monitoring_destroy(struct airy_mr_monitoring *monitoring);
airy_err_t airy_mr_monitoring_get_stats(struct airy_mr_monitoring *monitoring, char **out_stats);
airy_err_t airy_mr_monitoring_record_write(struct airy_mr_monitoring *monitoring,
                                           int                        layer,
                                           uint64_t                   bytes,
                                           uint64_t                   duration_ns);
airy_err_t airy_mr_monitoring_record_read(struct airy_mr_monitoring *monitoring,
                                          int                        layer,
                                          uint64_t                   bytes,
                                          uint64_t                   duration_ns);
airy_err_t airy_mr_monitoring_record_query(struct airy_mr_monitoring *monitoring,
                                           uint64_t                   duration_ns,
                                           uint64_t                   recall_items,
                                           int                        cache_hit);
airy_err_t airy_mr_monitoring_record_error(struct airy_mr_monitoring *monitoring,
                                           int                        layer,
                                           const char                *error_msg);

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