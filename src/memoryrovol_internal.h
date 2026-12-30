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

/* === FIX F4: 挂载器接口（实现在 src/retrieval/mount.c） ===
 * §45.59 拆件后由 init/handle/introspect 三个单元共用，故契约上收到此。 */
typedef struct airy_mr_mounter airy_mr_mounter_t;
airy_err_t airy_mr_mounter_create(airy_mr_l1_t *layer1,
                                  void *token_counter,
                                  size_t token_limit,
                                  airy_mr_mounter_t **out_mounter);
void       airy_mr_mounter_destroy(airy_mr_mounter_t *mounter);
airy_err_t airy_mr_mounter_mount(airy_mr_mounter_t *mounter,
                                 const char *record_id,
                                 const char *context,
                                 char **out_content);
airy_err_t airy_mr_mounter_unmount(airy_mr_mounter_t *mounter, const char *record_id);
airy_err_t airy_mr_mounter_list(airy_mr_mounter_t *mounter, char ***out_ids, size_t *out_count);

/* ==================== 跨实现单元的内部常量 ====================
 * §45.59：memoryrovol.c 按职责拆为 lifecycle/ write/ evolve/ read/
 * introspect/ l3 六族单元后，下列常量被两个以上单元消费，故唯一持有处
 * 上收到本头文件，禁止在各单元内复制第二份。
 */

/** @brief 默认内存上下文窗口 token 限制 */
#define DEFAULT_MOUNT_TOKEN_LIMIT 128000

/** @brief 默认演化批次大小（L4 规则挖掘的采样上限） */
#define EVOLVE_BATCH_SIZE 100

/** @brief 默认遗忘阈值 */
#define DEFAULT_FORGET_THRESHOLD 0.1

/** @brief 默认衰减率（艾宾浩斯曲线） */
#define DEFAULT_FORGET_LAMBDA 0.1

/** @brief 最大存储规则数 */
#define MAX_STORED_RULES 128

/* 检索最低相似度阈值（2.4.2.2）：L2 余弦相似度低于该值的命中视为无关
 * 噪声，从结果中剔除，避免把不相关记忆注入上下文误导模型。取 0.10 而非
 * 更高值：本地 BM25-TFIDF 嵌入对短中文查询的余弦得分天然偏低（实测
 * 相关命中约 0.15~0.5），阈值过高会误伤中文召回；0.10 与认知引擎注入
 * 侧的噪声门限（cognition/engine.c 的 0.1 过滤）保持一致。 */
#define MR_QUERY_MIN_SCORE 0.10f

/* ==================== 跨实现单元的内部工具 ==================== */

/** @brief 带显式长度的字节序列包含检测（实现见 memoryrovol.c） */
int airy_mr_contains(const void *haystack, size_t hay_len,
                     const void *needle, size_t needle_len);

/** @brief 由写入元数据与内容长度生成确定性 importance（实现见 memoryrovol.c） */
double airy_mr_imp_score(const char *meta, size_t len);

/** @brief 写前查重：命中近重复时置 *is_dup=1 并返回既有 record_id */
airy_err_t airy_mr_dedup_check(airy_mr_handle_t *handle,
                               const char *content, size_t content_len,
                               int *is_dup, char **out_existing_id);

/** @brief 解析元数据 DB 路径（config 优先，否则派生自 L1 存储域）并确保父目录存在
 *  @note 返回的路径须由调用方 AIRY_FREE；实现见 lifecycle/init.c */
char *airy_mr_meta_db_path(const char *config_metadata_db_path, airy_mr_l1_t *l1_raw);

#ifndef MEMORYROVOL_OSS
/** @brief 解析 L3 图谱持久化路径并绑定回放（实现见 lifecycle/init.c） */
char *mr_l3_store_path(airy_mr_l1_t *l1_raw);
void  mr_l3_attach(airy_mr_handle_t *handle);
airy_err_t airy_mr_kg_bind_store(airy_mr_kg_t *kg, const char *path);
#endif

#ifndef MEMORYROVOL_OSS
/** @brief 解析 L4 规则目录（config 优先，否则派生自 L1 存储域）并确保目录存在
 *  @note 返回路径须由调用方 AIRY_FREE；实现见 lifecycle/pattern_store.c */
char *mr_pat_path(const char *cfg_path, airy_mr_l1_t *l1_raw);
/** @brief 保存/加载 L4 规则快照（实现见 lifecycle/pattern_store.c） */
airy_err_t mr_l4_save(airy_mr_handle_t *handle);
airy_err_t mr_l4_load(airy_mr_handle_t *handle);
#endif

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
    char                             *pattern_store_path; /**< L4 规则快照目录 */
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

#ifndef MEMORYROVOL_OSS
/** @brief 检索期 L4 规则重排（实现见 read/l4_rank.c） */
airy_err_t mr_l4_rank(airy_mr_handle_t *handle, const char *query,
                      char **ids, float *scores, size_t count);
#endif

#ifdef __cplusplus
}
#endif

#endif /* MEMORYROVOL_INTERNAL_H */