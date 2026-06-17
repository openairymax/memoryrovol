/**
 * @file memory_swap.c
 * @brief MemorySwap 算法实现 — 热/温/冷三层记忆交换管理
 *
 * ### 算法推理论证
 *
 * **1. 交换评分公式 S_swap(m) = α·F(m) + β·R(m) + γ·I(m) - δ·P(m)**
 *
 * 各分量的量纲分析:
 *   - F(m): 次/秒，归一化到 [0, 1] 通过除以典型热层频率 (1次/天≈1.16e-5次/秒)
 *   - R(m): exp(-λ·Δt)，天然在 (0, 1] 范围，λ=1.5e-7 (半衰期 τ≈53.5天)
 *   - I(m): 从 L1 元数据获取，已在 [0, 1]
 *   - P(m): log₂(1+swap_count)，0→无惩罚，5→约2.58，有限增长
 *
 * 权重约束: α+β+γ+δ = 1.0 (实际为 0.4+0.3+0.2+0.1)，保证 S_swap ∈ (-δ·P_max, 1.0]
 *
 * **2. 防抖动数学保证**
 *
 * 对数惩罚 P(m) = log₂(1 + swap_count) 具有以下性质:
 *   - 单调递增但增长递减 (对数增长)
 *   - swap_count = 0 → P = 0 (无惩罚)
 *   - swap_count = 5 → P ≈ 2.58 (最大惩罚 ≈ 0.258 经 δ 缩放)
 *   - 24小时内无再交换，swap_count 衰减为 max(0, swap_count-1)
 *
 * 因此，即使记忆质量完美 (S_no_penalty = 1.0)，在 swap_count = 5 时
 *   S_swap = 1.0 - 0.1 * 2.58 = 0.742 > HOT_THRESHOLD(0.6)
 * 不会因惩罚而错误降级，仅抑制过度振荡。
 *
 * **3. 容量守恒定理**
 *
 * 维护周期保证: hot_count + warm_count + cold_count = total_registered (记忆注册总数)
 * - 降级: hot_count--, warm_count++ (总数不变)
 * - 晋升: cold_count--, warm_count++ (总数不变)
 * - 注销: 对应层计数--，同时从状态数组移除
 * 无需全局同步即可维护计数一致性 (受 mutex 保护)
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "agentos.h"
#include "memory_compat.h"
#include "memory_swap.h"
#include "memoryrovol.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ==================================================================
 * 默认配置常量
 * ================================================================== */

/** 热层访问窗口 — 7 天的秒数 */
#define DEFAULT_HOT_WINDOW_SEC  604800

/** 温层访问窗口 — 30 天的秒数 */
#define DEFAULT_WARM_WINDOW_SEC 2592000

/** 维护间隔 — 3600 秒 = 1 小时 */
#define DEFAULT_MAINTENANCE_NS  3600000000000ULL

/**
 * 新近度衰减系数 λ = 1.5e-7
 * 半衰期 τ = ln(2)/λ ≈ 4,620,000 秒 ≈ 53.5 天
 * 选择较长的半衰期确保季度性使用的记忆不会因 recency 分量归零而被误判为冷数据。
 */
#define DEFAULT_LAMBDA_RECENCY  1.5e-7

/** 访问频率归一化参考 — 约 1 次/天的每秒频率 */
#define FREQ_REFERENCE_POINT    1.1574e-5

/* ==================================================================
 * 内部结构体（不透明类型）
 * ================================================================== */

struct agentos_memory_swap_manager
{
    agentos_memoryrov_handle_t  *handle;         /**< MemoryRovol 句柄 */
    agentos_tier_config_t        config;         /**< 层级配置 */

    agentos_memory_tier_state_t *tier_states;    /**< 状态数组（动态扩展） */
    size_t                       state_count;    /**< 当前状态数量 */
    size_t                       state_capacity; /**< 状态数组容量 */

    uint32_t hot_count;                          /**< 热层计数 */
    uint32_t warm_count;                         /**< 温层计数 */
    uint32_t cold_count;                         /**< 冷层计数 */

    uint64_t total_swap_out_count;               /**< 总降级次数 */
    uint64_t total_swap_in_count;                /**< 总晋升次数 */
    uint64_t last_maintenance_ns;                /**< 上次维护时间 */
    uint64_t maintenance_interval_ns;            /**< 维护间隔 */

    /* 最近一次维护周期摘要（用于诊断） */
    uint32_t last_maintenance_promotions;        /**< 上次维护晋升次数 */
    uint32_t last_maintenance_demotions;         /**< 上次维护降级次数 */
    uint32_t last_maintenance_no_change;         /**< 上次维护未变更数 */
    uint32_t last_maintenance_osc_blocked;       /**< 上次维护防抖动拦截数 */

    agentos_mutex_t *lock;                       /**< 线程安全锁 */
};

/* ==================================================================
 * 内部辅助函数
 * ================================================================== */

/**
 * @brief 设置默认层级配置
 * @param config [out] 配置结构体
 */
static void config_set_defaults(agentos_tier_config_t *config)
{
    config->hot_max_memories        = 10000;
    config->warm_max_memories       = 100000;
    config->hot_access_window_sec   = DEFAULT_HOT_WINDOW_SEC;
    config->warm_access_window_sec  = DEFAULT_WARM_WINDOW_SEC;
    config->hot_threshold           = 0.6;
    config->warm_threshold          = 0.3;
    config->alpha                   = 0.4;
    config->beta                    = 0.3;
    config->gamma                   = 0.2;
    config->delta                   = 0.1;
    config->lambda_recency          = DEFAULT_LAMBDA_RECENCY;
    config->max_swap_oscillation    = 5;
    config->maintenance_interval_ns = DEFAULT_MAINTENANCE_NS;
}

/**
 * @brief 将层级枚举转为可读字符串
 */
static const char *tier_str(agentos_memory_tier_t tier)
{
    switch (tier)
    {
        case AGENTOS_TIER_HOT:  return "HOT";
        case AGENTOS_TIER_WARM: return "WARM";
        case AGENTOS_TIER_COLD: return "COLD";
        default:                return "UNKNOWN";
    }
}

/**
 * @brief 在状态数组中查找指定 memory_id
 * @return 索引；若未找到返回 SIZE_MAX
 */
static size_t find_state_index(agentos_memory_swap_manager_t *manager,
                               const char                    *memory_id)
{
    for (size_t i = 0; i < manager->state_count; i++)
    {
        if (manager->tier_states[i].memory_id &&
            strcmp(manager->tier_states[i].memory_id, memory_id) == 0)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/**
 * @brief 计算单条记忆的交换评分
 *
 * ### 数学推导
 *
 * S_swap = α·F + β·R + γ·I - δ·P
 *
 * F(m) = min(1.0, access_count_window / (window_duration_sec * FREQ_REFERENCE_POINT))
 *       // 如果窗口时长太大（极端稀疏），用 FREQ_REFERENCE_POINT 作为参考
 *       // 归一化: F_e ﬀ = F / (1 + F) 确保不溢出
 *
 * R(m) = min(1.0, exp(-λ · Δt_sec))
 *       // Δt = 距离上次访问的秒数
 *       // λ = lambda_recency
 *
 * I(m) = clamp(importance, 0.0, 1.0)
 *
 * P(m) = log2(1.0 + swap_count)
 *       // 对数增长惩罚，防止抖动
 */
static double compute_swap_score(agentos_memory_tier_state_t *state,
                                 const agentos_tier_config_t *config,
                                 uint64_t                     now_ns)
{
    /* F(m): 访问频率 */
    double freq = 0.0;
    if (state->window_start_ns > 0)
    {
        uint64_t window_ns = now_ns - state->window_start_ns;
        if (window_ns > 0)
        {
            double window_sec = (double) window_ns / 1e9;
            freq              = (double) state->access_count_window / window_sec;
            /* 归一化: 使用 sigmoid 风格避免极端值 */
            freq = freq / (freq + FREQ_REFERENCE_POINT);
        }
    }

    /* R(m): 时间新近度 */
    double recency = 1.0;
    if (state->last_access_ns > 0)
    {
        uint64_t dt_ns  = now_ns - state->last_access_ns;
        double   dt_sec = (double) dt_ns / 1e9;
        recency         = exp(-config->lambda_recency * dt_sec);
        if (recency > 1.0) recency = 1.0;
    }

    /* I(m): 固有重要性 */
    double imp = state->importance;
    if (imp < 0.0) imp = 0.0;
    if (imp > 1.0) imp = 1.0;

    /* P(m): 防抖动惩罚 (原始值，未乘 δ) */
    double penalty = log2(1.0 + (double) state->swap_count);

    /* 综合评分 */
    double score = config->alpha * freq +
                   config->beta  * recency +
                   config->gamma * imp -
                   config->delta * penalty;

    if (score < 0.0) score = 0.0;
    if (score > 1.0) score = 1.0;

    /* 存储分量分解（用于日志回溯和诊断） */
    state->score_freq       = freq;
    state->score_recency    = recency;
    state->score_importance = imp;
    state->score_penalty    = penalty;

    AGENTOS_LOG_DEBUG("SwapScore[%s]: S=%.4f = α·F(%.4f) + β·R(%.4f) + γ·I(%.4f) - δ·P(%.4f) "
                      "| tier=%s access_count=%u window_ns=%lu last_access_delta_s=%.0f swap_count=%u",
                      state->memory_id ? state->memory_id : "?",
                      score, freq, recency, imp, penalty,
                      tier_str(state->current_tier),
                      (unsigned int)state->access_count_window,
                      (unsigned long)(state->window_start_ns > 0 ? now_ns - state->window_start_ns : 0),
                      state->last_access_ns > 0 ? (double)(now_ns - state->last_access_ns) / 1e9 : 0.0,
                      (unsigned int)state->swap_count);

    return score;
}

/**
 * @brief 根据评分判定目标层级
 */
static agentos_memory_tier_t determine_target_tier(double                    score,
                                                   const agentos_tier_config_t *config)
{
    if (score >= config->hot_threshold)
        return AGENTOS_TIER_HOT;
    if (score >= config->warm_threshold)
        return AGENTOS_TIER_WARM;
    return AGENTOS_TIER_COLD;
}

/**
 * @brief 执行层级迁移（内部操作，调用前已加锁）
 *
 * @return AGENTOS_SUCCESS 或错误码
 */
static agentos_error_t execute_migration(agentos_memory_swap_manager_t *manager,
                                         agentos_memory_tier_state_t   *state,
                                         agentos_memory_tier_t          target_tier,
                                         const char                    *trigger_reason)
{
    agentos_memory_tier_t old_tier = state->current_tier;

    if (old_tier == target_tier)
        return AGENTOS_SUCCESS; /* 无需迁移 */

    const char *direction = (target_tier < old_tier) ? "PROMOTE" :
                            (target_tier > old_tier) ? "DEMOTE"  : "NOOP";

    double weighted_freq    = manager->config.alpha * state->score_freq;
    double weighted_recency = manager->config.beta  * state->score_recency;
    double weighted_imp     = manager->config.gamma * state->score_importance;
    double weighted_penalty = manager->config.delta * state->score_penalty;

    AGENTOS_LOG_INFO("MemorySwap: %s %s [%s → %s] trigger=%s "
                     "S=%.4f (α·F=%.4f(%+.4f) β·R=%.4f(%+.4f) γ·I=%.4f(%+.4f) δ·P=%.4f(-%.4f)) "
                     "access_win=%u swap_hist=%u",
                     direction,
                     state->memory_id ? state->memory_id : "?",
                     tier_str(old_tier), tier_str(target_tier),
                     trigger_reason ? trigger_reason : "score",
                     state->swap_score,
                     weighted_freq, state->score_freq,
                     weighted_recency, state->score_recency,
                     weighted_imp, state->score_importance,
                     weighted_penalty, state->score_penalty,
                     (unsigned int)state->access_count_window,
                     (unsigned int)state->swap_count);

    AGENTOS_LOG_DEBUG("MigrationDetail[%s]: old=%s new=%s score=%.6f thresholds=[hot=%.2f warm=%.2f] "
                      "tier_counts=[h=%u w=%u c=%u] total_swaps=[in=%lu out=%lu]",
                      state->memory_id ? state->memory_id : "?",
                      tier_str(old_tier), tier_str(target_tier),
                      state->swap_score,
                      manager->config.hot_threshold, manager->config.warm_threshold,
                      manager->hot_count, manager->warm_count, manager->cold_count,
                      (unsigned long)manager->total_swap_in_count,
                      (unsigned long)manager->total_swap_out_count);

    /* 执行迁移 */
    switch (old_tier)
    {
        case AGENTOS_TIER_HOT:
            manager->hot_count--;
            if (target_tier == AGENTOS_TIER_WARM)
                manager->warm_count++;
            else /* HOT → COLD (直接跨层降级) */
                manager->cold_count++;
            break;

        case AGENTOS_TIER_WARM:
            manager->warm_count--;
            if (target_tier == AGENTOS_TIER_HOT)
                manager->hot_count++;
            else /* WARM → COLD */
                manager->cold_count++;
            break;

        case AGENTOS_TIER_COLD:
            manager->cold_count--;
            if (target_tier == AGENTOS_TIER_WARM)
                manager->warm_count++;
            else /* COLD → HOT */
                manager->hot_count++;
            break;
    }

    /* 更新统计数据 */
    if (target_tier < old_tier)
        manager->total_swap_in_count++;  /* 晋升 (0 < 1 < 2) */
    else
        manager->total_swap_out_count++; /* 降级 */

    /* 更新状态 */
    state->current_tier  = target_tier;
    state->last_swap_ns  = agentos_time_monotonic_ns();
    state->swap_count += 1;

    return AGENTOS_SUCCESS;
}

/**
 * @brief 衰减防抖动计数
 *
 * 连续 24 小时无再交换时，swap_count 衰减 1。
 */
static void decay_swap_counts(agentos_memory_swap_manager_t *manager, uint64_t now_ns)
{
    /** 24 小时的纳秒数 */
    static const uint64_t DECAY_INTERVAL_NS = 86400000000000ULL;

    for (size_t i = 0; i < manager->state_count; i++)
    {
        agentos_memory_tier_state_t *state = &manager->tier_states[i];
        if (!state->memory_id || state->swap_count == 0)
            continue;

        uint64_t elapsed = now_ns - state->last_swap_ns;
        if (elapsed >= DECAY_INTERVAL_NS)
        {
            uint32_t decay_periods = (uint32_t)(elapsed / DECAY_INTERVAL_NS);
            if (decay_periods > state->swap_count)
                state->swap_count = 0;
            else
                state->swap_count -= decay_periods;
            /* 更新时间戳避免同一周期多次衰减 */
            state->last_swap_ns = now_ns;
        }
    }
}

/* ==================================================================
 * 公共 API
 * ================================================================== */

agentos_error_t agentos_memory_swap_init(agentos_memoryrov_handle_t   *handle,
                                          const agentos_tier_config_t *config,
                                          agentos_memory_swap_manager_t **out_manager)
{
    if (!handle || !out_manager)
        return AGENTOS_EINVAL;

    agentos_memory_swap_manager_t *mgr =
        (agentos_memory_swap_manager_t *)AGENTOS_CALLOC(1, sizeof(agentos_memory_swap_manager_t));
    if (!mgr)
        return AGENTOS_ENOMEM;

    /* 配置 */
    if (config)
        mgr->config = *config;
    else
        config_set_defaults(&mgr->config);

    mgr->handle                 = handle;
    mgr->maintenance_interval_ns = mgr->config.maintenance_interval_ns;

    /* 初始状态数组容量 */
    mgr->state_capacity = 256;
    mgr->tier_states    = (agentos_memory_tier_state_t *)AGENTOS_CALLOC(
        mgr->state_capacity, sizeof(agentos_memory_tier_state_t));
    if (!mgr->tier_states)
    {
        AGENTOS_FREE(mgr);
        return AGENTOS_ENOMEM;
    }

    /* 互斥锁 */
    mgr->lock = agentos_mutex_create();
    if (!mgr->lock)
    {
        AGENTOS_FREE(mgr->tier_states);
        AGENTOS_FREE(mgr);
        return AGENTOS_ENOMEM;
    }

    *out_manager = mgr;
    return AGENTOS_SUCCESS;
}

void agentos_memory_swap_destroy(agentos_memory_swap_manager_t *manager)
{
    if (!manager)
        return;

    agentos_mutex_lock(manager->lock);

    /* 释放所有状态中的字符串 */
    for (size_t i = 0; i < manager->state_count; i++)
    {
        AGENTOS_FREE(manager->tier_states[i].memory_id);
        AGENTOS_FREE(manager->tier_states[i].cold_file_path);
    }

    AGENTOS_FREE(manager->tier_states);
    agentos_mutex_unlock(manager->lock);

    agentos_mutex_destroy(manager->lock);
    AGENTOS_FREE(manager);
}

agentos_error_t agentos_memory_swap_register(agentos_memory_swap_manager_t *manager,
                                              const char                    *memory_id,
                                              double                         importance)
{
    if (!manager || !memory_id)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    /* 检查是否已注册 */
    size_t existing = find_state_index(manager, memory_id);
    if (existing != SIZE_MAX)
    {
        /* 已注册，更新重要性 */
        manager->tier_states[existing].importance = importance;
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_SUCCESS;
    }

    /* 扩展数组容量 */
    if (manager->state_count >= manager->state_capacity)
    {
        size_t new_cap = manager->state_capacity * 2;
        agentos_memory_tier_state_t *new_states =
            (agentos_memory_tier_state_t *)AGENTOS_REALLOC(
                manager->tier_states, new_cap * sizeof(agentos_memory_tier_state_t));
        if (!new_states)
        {
            agentos_mutex_unlock(manager->lock);
            return AGENTOS_ENOMEM;
        }
        /* 零初始化新增部分 */
        AGENTOS_MEMSET(new_states + manager->state_capacity, 0,
                       (new_cap - manager->state_capacity) * sizeof(agentos_memory_tier_state_t));
        manager->tier_states    = new_states;
        manager->state_capacity = new_cap;
    }

    /* 初始化新状态 */
    uint64_t now_ns = agentos_time_monotonic_ns();
    agentos_memory_tier_state_t *state = &manager->tier_states[manager->state_count];

    state->memory_id       = AGENTOS_STRDUP(memory_id);
    state->current_tier    = AGENTOS_TIER_HOT;
    state->importance      = importance;
    state->first_access_ns = now_ns;
    state->last_access_ns  = now_ns;
    state->window_start_ns = now_ns;
    state->swap_score      = 0.0;
    state->cold_file_path  = NULL;

    manager->state_count++;
    manager->hot_count++;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_unregister(agentos_memory_swap_manager_t *manager,
                                                const char                    *memory_id)
{
    if (!manager || !memory_id)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    size_t idx = find_state_index(manager, memory_id);
    if (idx == SIZE_MAX)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_ENOENT;
    }

    agentos_memory_tier_state_t *state = &manager->tier_states[idx];

    /* 更新计数 */
    switch (state->current_tier)
    {
        case AGENTOS_TIER_HOT:  manager->hot_count--;  break;
        case AGENTOS_TIER_WARM: manager->warm_count--; break;
        case AGENTOS_TIER_COLD: manager->cold_count--; break;
    }

    /* 释放资源 */
    AGENTOS_FREE(state->memory_id);
    AGENTOS_FREE(state->cold_file_path);

    /* 将最后一个元素移到当前位置（紧凑化） */
    if (idx < manager->state_count - 1)
    {
        manager->tier_states[idx] = manager->tier_states[manager->state_count - 1];
    }
    AGENTOS_MEMSET(&manager->tier_states[manager->state_count - 1], 0, sizeof(agentos_memory_tier_state_t));
    manager->state_count--;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_record_access(agentos_memory_swap_manager_t *manager,
                                                   const char                    *memory_id)
{
    if (!manager || !memory_id)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    size_t idx = find_state_index(manager, memory_id);
    if (idx == SIZE_MAX)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_ENOENT;
    }

    agentos_memory_tier_state_t *state = &manager->tier_states[idx];
    uint64_t                     now_ns = agentos_time_monotonic_ns();

    uint64_t prev_last_access = state->last_access_ns;

    state->access_count_total++;
    state->access_count_window++;
    state->last_access_ns = now_ns;

    /* 检查是否需要滑动窗口 */
    if (state->window_start_ns == 0)
        state->window_start_ns = now_ns;

    uint64_t window_dur_ns = now_ns - state->window_start_ns;
    uint64_t window_cfg_ns;
    if (state->current_tier == AGENTOS_TIER_HOT)
        window_cfg_ns = manager->config.hot_access_window_sec * 1000000000ULL;
    else
        window_cfg_ns = manager->config.warm_access_window_sec * 1000000000ULL;

    if (window_dur_ns > window_cfg_ns)
    {
        /* 加权滑动窗口: 保留重叠区间的访问计数
         *
         * 数学推导:
         *   旧窗口: [now-window_dur, now], 新窗口: [now-window_cfg, now]
         *   重叠区间长度 = window_cfg - max(0, window_cfg - window_dur/2)
         *   当 window_dur >> window_cfg 时, 重叠 ≈ window_cfg/2
         *   重叠比例 = overlap / window_dur
         *
         * 假设访问均匀分布, 按重叠比例保留计数,
         * 同时用 floor(0.5) 作为最低保留比例（优于纯比例法的过分衰减） */
        uint32_t old_win_count     = state->access_count_window;
        double   overlap_ratio     = (double)(window_cfg_ns / 2) / (double)window_dur_ns;
        if (overlap_ratio > 0.5)
            overlap_ratio = 0.5; /* 上限: 不会比目前窗口的50%更多 */
        if (overlap_ratio < 0.1)
            overlap_ratio = 0.1; /* 下限: 即使窗口严重超期也保留一些历史 */
        state->access_count_window = (uint32_t)((double)old_win_count * overlap_ratio);
        state->window_start_ns     = now_ns - (window_cfg_ns / 2);

        AGENTOS_LOG_DEBUG("RecordAccess[%s]: window_slide tier=%s window_dur=%.1fh > cfg=%.1fh "
                          "access_count %u → %u (overlap_ratio=%.2f)",
                          memory_id, tier_str(state->current_tier),
                          (double)window_dur_ns / 3600e9,
                          (double)window_cfg_ns / 3600e9,
                          (unsigned int)old_win_count,
                          (unsigned int)state->access_count_window,
                          overlap_ratio);
    }

    /* 更新评分 */
    double prev_score = state->swap_score;
    state->swap_score = compute_swap_score(state, &manager->config, now_ns);

    AGENTOS_LOG_DEBUG("RecordAccess[%s]: tier=%s access#=%u win=%u "
                      "delta_t=%.1fs score %.4f→%.4f",
                      memory_id, tier_str(state->current_tier),
                      (unsigned int)state->access_count_total,
                      (unsigned int)state->access_count_window,
                      prev_last_access > 0 ? (double)(now_ns - prev_last_access) / 1e9 : 0.0,
                      prev_score, state->swap_score);

    /* 判断是否需要即时晋升 */
    if (state->current_tier == AGENTOS_TIER_COLD &&
        state->swap_score >= manager->config.warm_threshold)
    {
        /* 冷层→温层即时晋升 */
        AGENTOS_LOG_INFO("MemorySwap: INSTANT_PROMOTE cold→warm triggered by access "
                         "score=%.4f threshold=%.2f",
                         state->swap_score, manager->config.warm_threshold);
        execute_migration(manager, state, AGENTOS_TIER_WARM, "instant_access_cold");
    }
    else if (state->current_tier == AGENTOS_TIER_WARM &&
             state->swap_score >= manager->config.hot_threshold)
    {
        /* 温层→热层即时晋升 */
        AGENTOS_LOG_INFO("MemorySwap: INSTANT_PROMOTE warm→hot triggered by access "
                         "score=%.4f threshold=%.2f",
                         state->swap_score, manager->config.hot_threshold);
        execute_migration(manager, state, AGENTOS_TIER_HOT, "instant_access_warm");
    }

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_migrate(agentos_memory_swap_manager_t *manager,
                                             const char                   *memory_id,
                                             agentos_memory_tier_t         target_tier)
{
    if (!manager || !memory_id)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    size_t idx = find_state_index(manager, memory_id);
    if (idx == SIZE_MAX)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_ENOENT;
    }

    agentos_memory_tier_state_t *state = &manager->tier_states[idx];

    /* 防抖动检查 */
    if (state->swap_count >= manager->config.max_swap_oscillation &&
        state->current_tier != target_tier)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_EBUSY; /* 被防抖动拦截 */
    }

    agentos_error_t err = execute_migration(manager, state, target_tier, "manual_migrate");

    agentos_mutex_unlock(manager->lock);
    return err;
}

agentos_error_t agentos_memory_swap_get_tier(agentos_memory_swap_manager_t *manager,
                                              const char                   *memory_id,
                                              agentos_memory_tier_t        *out_tier)
{
    if (!manager || !memory_id || !out_tier)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    size_t idx = find_state_index(manager, memory_id);
    if (idx == SIZE_MAX)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_ENOENT;
    }

    *out_tier = manager->tier_states[idx].current_tier;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_maintenance(agentos_memory_swap_manager_t *manager)
{
    if (!manager)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    uint64_t now_ns = agentos_time_monotonic_ns();

    uint32_t promotions   = 0;
    uint32_t demotions    = 0;
    uint32_t no_change    = 0;
    uint32_t osc_blocked  = 0;

    /* === 1. 更新所有记忆的评分 === */
    for (size_t i = 0; i < manager->state_count; i++)
    {
        agentos_memory_tier_state_t *state = &manager->tier_states[i];
        if (!state->memory_id)
            continue;

        state->swap_score = compute_swap_score(state, &manager->config, now_ns);
    }

    /* === 2. 容量检查：热层 → 温层降级 === */
    while (manager->hot_count > manager->config.hot_max_memories)
    {
        /* 找到热层中评分最低的记忆 */
        double best_score   = 2.0;
        size_t victim_idx   = SIZE_MAX;

        for (size_t i = 0; i < manager->state_count; i++)
        {
            agentos_memory_tier_state_t *s = &manager->tier_states[i];
            if (s->memory_id && s->current_tier == AGENTOS_TIER_HOT &&
                s->swap_score < best_score)
            {
                best_score = s->swap_score;
                victim_idx = i;
            }
        }

        if (victim_idx == SIZE_MAX)
            break;

        AGENTOS_LOG_INFO("MemorySwap: CAPACITY_DEMOTE hot→warm (hot_count=%u > max=%u) victim=%s score=%.4f",
                         manager->hot_count, manager->config.hot_max_memories,
                         manager->tier_states[victim_idx].memory_id,
                         manager->tier_states[victim_idx].swap_score);

        execute_migration(manager, &manager->tier_states[victim_idx],
                          AGENTOS_TIER_WARM, "capacity_hot_full");
        demotions++;
    }

    /* === 3. 容量检查：温层 → 冷层降级 === */
    while (manager->warm_count > manager->config.warm_max_memories)
    {
        double best_score = 2.0;
        size_t victim_idx = SIZE_MAX;

        for (size_t i = 0; i < manager->state_count; i++)
        {
            agentos_memory_tier_state_t *s = &manager->tier_states[i];
            if (s->memory_id && s->current_tier == AGENTOS_TIER_WARM &&
                s->swap_score < best_score)
            {
                best_score = s->swap_score;
                victim_idx = i;
            }
        }

        if (victim_idx == SIZE_MAX)
            break;

        AGENTOS_LOG_INFO("MemorySwap: CAPACITY_DEMOTE warm→cold (warm_count=%u > max=%u) victim=%s score=%.4f",
                         manager->warm_count, manager->config.warm_max_memories,
                         manager->tier_states[victim_idx].memory_id,
                         manager->tier_states[victim_idx].swap_score);

        execute_migration(manager, &manager->tier_states[victim_idx],
                          AGENTOS_TIER_COLD, "capacity_warm_full");
        demotions++;
    }

    /* === 4. 晋升检查（冷→温，温→热） === */
    for (size_t i = 0; i < manager->state_count; i++)
    {
        agentos_memory_tier_state_t *state = &manager->tier_states[i];
        if (!state->memory_id)
            continue;

        /* 跳过已达防抖动上限的 */
        if (state->swap_count >= manager->config.max_swap_oscillation)
        {
            osc_blocked++;
            AGENTOS_LOG_DEBUG("MemorySwap: OSC_BLOCKED %s tier=%s swap_count=%u score=%.4f",
                              state->memory_id, tier_str(state->current_tier),
                              (unsigned int)state->swap_count, state->swap_score);
            continue;
        }

        agentos_memory_tier_t target =
            determine_target_tier(state->swap_score, &manager->config);

        if (target != state->current_tier)
        {
            if (target < state->current_tier)
                promotions++;
            else
                demotions++;

            execute_migration(manager, state, target, "score_based");
        }
        else
        {
            no_change++;
        }
    }

    /* === 5. 防抖动计数衰减 === */
    decay_swap_counts(manager, now_ns);

    /* === 6. 更新维护时间戳 === */
    manager->last_maintenance_ns = now_ns;

    /* 保存周期摘要 */
    manager->last_maintenance_promotions  = promotions;
    manager->last_maintenance_demotions   = demotions;
    manager->last_maintenance_no_change   = no_change;
    manager->last_maintenance_osc_blocked = osc_blocked;

    AGENTOS_LOG_INFO("MemorySwap: MAINTENANCE_CYCLE complete "
                     "| promoted=%u demoted=%u unchanged=%u osc_blocked=%u "
                     "| tier_distribution: hot=%u warm=%u cold=%u total=%zu",
                     promotions, demotions, no_change, osc_blocked,
                     manager->hot_count, manager->warm_count, manager->cold_count,
                     manager->state_count);

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_tier_counts(agentos_memory_swap_manager_t *manager,
                                                 uint32_t                     *out_hot,
                                                 uint32_t                     *out_warm,
                                                 uint32_t                     *out_cold)
{
    if (!manager || !out_hot || !out_warm || !out_cold)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    *out_hot  = manager->hot_count;
    *out_warm = manager->warm_count;
    *out_cold = manager->cold_count;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_stats(agentos_memory_swap_manager_t *manager,
                                           uint32_t                     *out_hot_count,
                                           uint32_t                     *out_warm_count,
                                           uint32_t                     *out_cold_count,
                                           uint64_t                     *out_total_swap_out,
                                           uint64_t                     *out_total_swap_in)
{
    if (!manager)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    if (out_hot_count)       *out_hot_count       = manager->hot_count;
    if (out_warm_count)      *out_warm_count      = manager->warm_count;
    if (out_cold_count)      *out_cold_count      = manager->cold_count;
    if (out_total_swap_out)  *out_total_swap_out  = manager->total_swap_out_count;
    if (out_total_swap_in)   *out_total_swap_in   = manager->total_swap_in_count;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_maintenance_summary(agentos_memory_swap_manager_t *manager,
                                                         uint32_t *out_promotions,
                                                         uint32_t *out_demotions,
                                                         uint32_t *out_no_change,
                                                         uint32_t *out_osc_blocked)
{
    if (!manager)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    if (out_promotions)  *out_promotions  = manager->last_maintenance_promotions;
    if (out_demotions)   *out_demotions   = manager->last_maintenance_demotions;
    if (out_no_change)   *out_no_change   = manager->last_maintenance_no_change;
    if (out_osc_blocked) *out_osc_blocked = manager->last_maintenance_osc_blocked;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_memory_swap_dump_state(agentos_memory_swap_manager_t *manager,
                                                char                          **out_dump)
{
    if (!manager || !out_dump)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(manager->lock);

    /* 估算所需缓冲区大小：每条记录约 300 字节 */
    size_t est_size = manager->state_count * 320 + 512;
    char  *buf      = (char *)AGENTOS_CALLOC(1, est_size);
    if (!buf)
    {
        agentos_mutex_unlock(manager->lock);
        return AGENTOS_ENOMEM;
    }

    size_t offset = 0;

    /* 头部摘要 */
    offset += (size_t)snprintf(buf + offset, est_size - offset,
        "# MemorySwap State Dump | total=%zu hot=%u warm=%u cold=%u "
        "swap_in=%lu swap_out=%lu\n",
        manager->state_count, manager->hot_count, manager->warm_count,
        manager->cold_count,
        (unsigned long)manager->total_swap_in_count,
        (unsigned long)manager->total_swap_out_count);

    /* 逐条记录（NDJSON 格式） */
    for (size_t i = 0; i < manager->state_count && offset < est_size - 256; i++)
    {
        agentos_memory_tier_state_t *s = &manager->tier_states[i];
        if (!s->memory_id)
            continue;

        uint64_t now_ns    = agentos_time_monotonic_ns();
        uint64_t age_ns    = now_ns - s->first_access_ns;
        uint64_t idle_ns   = (s->last_access_ns > 0) ? (now_ns - s->last_access_ns) : 0;

        offset += (size_t)snprintf(buf + offset, est_size - offset,
            "{\"id\":\"%s\",\"tier\":\"%s\","
            "\"score\":%.4f,\"F\":%.4f,\"R\":%.4f,\"I\":%.4f,\"P\":%.4f,"
            "\"access_total\":%u,\"access_window\":%u,"
            "\"age_days\":%.1f,\"idle_days\":%.1f,"
            "\"swap_count\":%u}\n",
            s->memory_id, tier_str(s->current_tier),
            s->swap_score, s->score_freq, s->score_recency,
            s->score_importance, s->score_penalty,
            (unsigned int)s->access_count_total,
            (unsigned int)s->access_count_window,
            (double)age_ns / 86400e9,
            (double)idle_ns / 86400e9,
            (unsigned int)s->swap_count);
    }

    *out_dump = buf;

    agentos_mutex_unlock(manager->lock);
    return AGENTOS_SUCCESS;
}

/* ==================================================================
 * 测试钩子（仅在 MEMORYROVOL_TESTING 宏定义时暴露内部函数）
 * ================================================================== */
#ifdef MEMORYROVOL_TESTING

double test_compute_swap_score(agentos_memory_tier_state_t *state,
                               const agentos_tier_config_t *config,
                               uint64_t                     now_ns)
{
    return compute_swap_score(state, config, now_ns);
}

agentos_memory_tier_t test_determine_target_tier(double                    score,
                                                  const agentos_tier_config_t *config)
{
    return determine_target_tier(score, config);
}

void test_config_set_defaults(agentos_tier_config_t *config)
{
    config_set_defaults(config);
}

agentos_memory_swap_manager_t *test_get_manager_ptr(agentos_memory_swap_manager_t *mgr)
{
    return mgr;
}

#endif /* MEMORYROVOL_TESTING */