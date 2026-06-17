/**
 * @file memory_swap.h
 * @brief MemorySwap 算法 — 热/温/冷三层记忆交换管理
 *
 * 借鉴操作系统虚拟内存的分页交换机制，将记忆按访问热度划分为
 * 热(Hot)、温(Warm)、冷(Cold) 三个存储层级，在不同层级之间
 * 自动迁移记忆数据。
 *
 * ### 交换评分公式
 * S_swap(m) = α·F(m) + β·R(m) + γ·I(m) - δ·P(m)
 *
 * 其中:
 *   F(m) = 访问频率 = access_count_window / window_duration_sec
 *   R(m) = 时间新近度 = exp(-λ·(t_now - t_last_access))
 *   I(m) = 固有重要性 (从 L1 元数据获取)
 *   P(m) = 防抖动惩罚 = log2(1 + swap_count)
 *
 * ### 层级判定
 *   S_swap >= HOT_THRESHOLD  → 热层
 *   S_swap >= WARM_THRESHOLD → 温层
 *   否则                     → 冷层
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_MEMORY_SWAP_H
#define AGENTOS_MEMORY_SWAP_H

#include "agentos.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* ==================================================================
     * 枚举与数据结构
     * ================================================================== */

    /** @brief 记忆存储层级 */
    typedef enum
    {
        AGENTOS_TIER_HOT  = 0, /**< 热层：全状态驻留，延迟 < 50ms */
        AGENTOS_TIER_WARM = 1, /**< 温层：索引驻留，数据按需加载，延迟 < 200ms */
        AGENTOS_TIER_COLD = 2  /**< 冷层：仅文件存储 + 最小索引，延迟 < 2s */
    } agentos_memory_tier_t;

    /** @brief 层级配置参数 */
    typedef struct agentos_tier_config
    {
        uint32_t hot_max_memories;        /**< 热层最大记忆数，默认 10000 */
        uint32_t warm_max_memories;       /**< 温层最大记忆数，默认 100000 */

        uint64_t hot_access_window_sec;   /**< 热层访问窗口，默认 604800 (7天) */
        uint64_t warm_access_window_sec;  /**< 温层访问窗口，默认 2592000 (30天) */

        double hot_threshold;             /**< 晋升热层的评分阈值，默认 0.6 */
        double warm_threshold;            /**< 晋升温层的评分阈值，默认 0.3 */

        double alpha;                     /**< 访问频率权重，默认 0.4 */
        double beta;                      /**< 时间新近度权重，默认 0.3 */
        double gamma;                     /**< 重要性权重，默认 0.2 */
        double delta;                     /**< 防抖动惩罚权重，默认 0.1 */

        double lambda_recency;            /**< 新近度衰减率 λ=1.5e-7 (半衰期≈53.5天) */
        uint32_t max_swap_oscillation;    /**< 防抖动最大振荡次数，默认 5 */
        uint64_t maintenance_interval_ns; /**< 维护间隔（纳秒），默认 3600秒 */
    } agentos_tier_config_t;

    /** @brief 单条记忆的层级状态 */
    typedef struct agentos_memory_tier_state
    {
        char                 *memory_id;           /**< 记忆 ID */
        agentos_memory_tier_t current_tier;        /**< 当前所处层级 */

        /* 访问统计 */
        uint32_t access_count_total;   /**< 总访问次数 */
        uint32_t access_count_window;  /**< 当前窗口内访问次数 */
        uint64_t first_access_ns;      /**< 首次访问时间 */
        uint64_t last_access_ns;       /**< 最近访问时间 */
        uint64_t window_start_ns;      /**< 当前统计窗口起始时间 */

        /* 交换状态 */
        uint64_t last_swap_ns;         /**< 上次交换时间 */
        uint32_t swap_count;           /**< 累计交换次数（防抖动） */
        int      swap_in_progress;     /**< 交换进行中标志 */

        /* 质量评分 */
        double importance;             /**< 从 L1 元数据同步 */
        double access_frequency;       /**< 访问频率 (次/秒) */
        double swap_score;             /**< 综合交换评分 S_swap */

        /* 评分分量分解（用于诊断和日志回溯） */
        double score_freq;             /**< 频率分量 F(m) */
        double score_recency;          /**< 新近度分量 R(m) */
        double score_importance;       /**< 重要性分量 I(m) */
        double score_penalty;          /**< 惩罚分量 P(m) (原始值，未乘δ) */

        /* 冷层文件信息 */
        char *cold_file_path;          /**< 冷层 L1 文件路径 */
    } agentos_memory_tier_state_t;

    /* 前向声明 */
    struct agentos_memoryrov_handle;
    typedef struct agentos_memoryrov_handle agentos_memoryrov_handle_t;

    /** @brief MemorySwap 管理器 */

    /**
     * @brief MemorySwap 管理器（不透明类型）
     *
     * 内部结构定义于 src/memory_swap.c，外部仅通过 API 访问。
     */
    typedef struct agentos_memory_swap_manager agentos_memory_swap_manager_t;

    /* ==================================================================
     * API — 管理器生命周期
     * ================================================================== */

    /**
     * @brief 创建 MemorySwap 管理器
     *
     * @param handle      MemoryRovol 句柄（用于访问各层子模块）
     * @param config      层级配置（NULL 则使用默认值）
     * @param out_manager [out] 输出管理器句柄
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_init(agentos_memoryrov_handle_t   *handle,
                                             const agentos_tier_config_t  *config,
                                             agentos_memory_swap_manager_t **out_manager);

    /**
     * @brief 销毁 MemorySwap 管理器
     * @param manager 管理器句柄（可安全传入 NULL）
     */
    void agentos_memory_swap_destroy(agentos_memory_swap_manager_t *manager);

    /* ==================================================================
     * API — 交换操作
     * ================================================================== */

    /**
     * @brief 手动将记忆迁移到目标层级
     *
     * 此操作受防抖动机制约束：若记忆在短时间内频繁迁移，
     * 且 swap_count >= MAX_SWAP_OSCILLATION，则拒绝迁移。
     *
     * @param manager     管理器句柄
     * @param memory_id   记忆 ID
     * @param target_tier 目标层级
     * @return AGENTOS_SUCCESS 或错误码 (AGENTOS_EBUSY 表示被防抖动拦截)
     */
    agentos_error_t agentos_memory_swap_migrate(agentos_memory_swap_manager_t *manager,
                                                const char                   *memory_id,
                                                agentos_memory_tier_t         target_tier);

    /**
     * @brief 获取记忆当前层级
     * @param manager   管理器句柄
     * @param memory_id 记忆 ID
     * @param out_tier  [out] 输出当前层级
     * @return AGENTOS_SUCCESS 或 AGENTOS_ENOENT (记忆未注册)
     */
    agentos_error_t agentos_memory_swap_get_tier(agentos_memory_swap_manager_t *manager,
                                                 const char                   *memory_id,
                                                 agentos_memory_tier_t        *out_tier);

    /* ==================================================================
     * API — 维护与统计
     * ================================================================== */

    /**
     * @brief 强制执行一次维护周期
     *
     * 维护操作包括:
     *   1. 更新所有记忆的访问统计和交换评分
     *   2. 容量检查：热/温层超出上限则降级
     *   3. 晋升检查：低层记忆评分达标则晋升
     *   4. 防抖动计数衰减
     *
     * @param manager 管理器句柄
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_maintenance(agentos_memory_swap_manager_t *manager);

    /**
     * @brief 获取各层当前记忆数量
     * @param manager  管理器句柄
     * @param out_hot  [out] 热层数量
     * @param out_warm [out] 温层数量
     * @param out_cold [out] 冷层数量
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_tier_counts(agentos_memory_swap_manager_t *manager,
                                                    uint32_t                     *out_hot,
                                                    uint32_t                     *out_warm,
                                                    uint32_t                     *out_cold);

    /**
     * @brief 获取交换统计信息
     * @param manager 管理器句柄
     * @param out_hot_count       [out] 热层记忆数
     * @param out_warm_count      [out] 温层记忆数
     * @param out_cold_count      [out] 冷层记忆数
     * @param out_total_swap_out  [out] 总 swap-out 次数
     * @param out_total_swap_in   [out] 总 swap-in 次数
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_stats(agentos_memory_swap_manager_t *manager,
                                              uint32_t                     *out_hot_count,
                                              uint32_t                     *out_warm_count,
                                              uint32_t                     *out_cold_count,
                                              uint64_t                     *out_total_swap_out,
                                              uint64_t                     *out_total_swap_in);

    /**
     * @brief 记录对记忆的访问（更新访问统计，可能触发层级变更）
     * @param manager   管理器句柄
     * @param memory_id 记忆 ID
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_record_access(agentos_memory_swap_manager_t *manager,
                                                      const char                    *memory_id);

    /**
     * @brief 为新写入记忆注册层级状态（默认进入热层）
     * @param manager   管理器句柄
     * @param memory_id 记忆 ID
     * @param importance 初始重要性 (0.0–1.0)
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_register(agentos_memory_swap_manager_t *manager,
                                                  const char                    *memory_id,
                                                  double                         importance);

    /**
     * @brief 注销记忆（被遗忘引擎删除时调用）
     * @param manager   管理器句柄
     * @param memory_id 记忆 ID
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_unregister(agentos_memory_swap_manager_t *manager,
                                                    const char                    *memory_id);

    /* ==================================================================
     * API — 诊断与调试
     * ================================================================== */

    /**
     * @brief 导出全部记忆层级状态的诊断快照（用于调试和监控）
     *
     * 快照包含每条记忆的评分分量分解、层级、访问统计和交换历史，
     * 格式为换行分隔的 JSON 行（NDJSON），每行一条记忆记录。
     *
     * 调用方负责释放返回的字符串（使用 AGENTOS_FREE）。
     *
     * @param manager    管理器句柄
     * @param out_dump   [out] 诊断快照字符串
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_dump_state(agentos_memory_swap_manager_t *manager,
                                                    char                          **out_dump);

    /**
     * @brief 获取上次维护周期的操作摘要
     *
     * @param manager          管理器句柄
     * @param out_promotions   [out] 晋升次数
     * @param out_demotions    [out] 降级次数
     * @param out_no_change    [out] 未变更数
     * @param out_osc_blocked  [out] 防抖动拦截数
     * @return AGENTOS_SUCCESS 或错误码
     */
    agentos_error_t agentos_memory_swap_maintenance_summary(agentos_memory_swap_manager_t *manager,
                                                             uint32_t *out_promotions,
                                                             uint32_t *out_demotions,
                                                             uint32_t *out_no_change,
                                                             uint32_t *out_osc_blocked);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_MEMORY_SWAP_H */