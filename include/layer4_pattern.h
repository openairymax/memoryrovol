/**
 * @file layer4_pattern.h
 * @brief L4 模式层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LAYER4_PATTERN_H
#define AIRY_LAYER4_PATTERN_H

#include "airy_rt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 规则生成器句柄
     */
    typedef struct airy_mr_rule_generator airy_mr_rule_gen_t;

    /**
     * @brief LLM服务句柄（不透明指针）
     */
    typedef struct airy_llm_service airy_llm_service_t;

    /**
     * @brief 模式匹配器句柄
     */
    typedef struct airy_mr_pattern_matcher airy_mr_pattern_matcher_t;

    typedef struct airy_mr_persistence_calculator airy_mr_persistence_t;

    /**
     * @brief 持久化特征点
     */
    typedef struct airy_mr_persistence_feature
    {
        int    dimension;
        double birth;
        double death;
        double persistence;
    } airy_mr_persistence_feature_t;

    /**
     * @brief 特征收集器
     */
    typedef struct feature_collector
    {
        airy_mr_persistence_feature_t **features;
        size_t                          count;
        size_t                          capacity;
    } feature_collector_t;

    /* ========== 规则生成器 API ========== */

    airy_err_t airy_mr_rule_gen_create(void *llm_service, airy_mr_rule_gen_t **out_gen);

    void airy_mr_rule_gen_destroy(airy_mr_rule_gen_t *gen);

    airy_err_t airy_mr_rule_gen_from_cluster(airy_mr_rule_gen_t *gen,
                                                        const char              **cluster_ids,
                                                        size_t                    count,
                                                        char                    **out_rule);

    airy_err_t airy_mr_rule_gen_stats(airy_mr_rule_gen_t *gen, size_t *out_rule_count);

    /* ========== 模式匹配器 API ========== */

    airy_err_t airy_mr_pattern_matcher_create(uint32_t                    dimension,
                                                   float                       threshold,
                                                   airy_mr_pattern_matcher_t **out_matcher);

    void airy_mr_pattern_matcher_destroy(airy_mr_pattern_matcher_t *matcher);

    airy_err_t airy_mr_pattern_match(airy_mr_pattern_matcher_t *matcher,
                                          const float               *query_vector,
                                          uint32_t                   query_dim,
                                          uint32_t                  *out_matches,
                                          float                     *out_best_similarity);

    airy_err_t airy_mr_pattern_analyze(airy_mr_pattern_matcher_t *matcher,
                                            const char               **cluster_ids,
                                            size_t                     count,
                                            float                     *out_confidence);

    airy_err_t airy_mr_pattern_validate(const char *rule_text, int *out_valid);

    /* ========== 持久化分析 API ========== */

    airy_err_t airy_mr_persistence_create(const void                        *manager,
                                                          airy_mr_persistence_t **out_calc);

    void airy_mr_persistence_destroy(airy_mr_persistence_t *calc);

    airy_err_t airy_mr_persistence_compute(airy_mr_persistence_t *calc,
                                                       const float                     *distance_matrix,
                                                       size_t                           count,
                                                       airy_mr_persistence_feature_t  ***out_features,
                                                       size_t                           *out_count);

    /**
     * @brief 设置持久同调噪声因子（控制 Tukey's fence 阈值灵敏度）
     * @param calc 持久性计算器（非NULL）
     * @param noise_factor 噪声因子（默认 3.0，典型范围 1.0-5.0）
     *                    值越大 → 容忍更多噪声 → 更多特征；值越小 → 更严格 → 更少特征
     * @return airy_err_t
     */
    airy_err_t airy_mr_persistence_set_noise_factor(airy_mr_persistence_t *calc,
                                                         double                            noise_factor);

    /**
     * @brief 获取当前噪声因子
     * @param calc 持久性计算器（非NULL）
     * @param out_noise_factor [out] 输出当前噪声因子
     * @return airy_err_t
     */
    airy_err_t airy_mr_persistence_get_noise_factor(airy_mr_persistence_t *calc,
                                                         double                           *out_noise_factor);

    void collector_add(feature_collector_t *col, int dim, double birth, double death);

    /* ========== 模式发现 API ========== */

    typedef struct miner_pattern_info
    {
        int    cluster_id;
        size_t size;
    } miner_pattern_info_t;

    airy_err_t miner_discover_patterns(const int *labels, size_t n,
                                              size_t top_k,
                                              miner_pattern_info_t **out_patterns,
                                              size_t *out_count);

    /* ========== 文件持久化 I/O API ========== */

    airy_err_t airy_mr_persistence_save(const char *file,
                                             const void *data,
                                             size_t      len);

    airy_err_t airy_mr_persistence_load(const char  *file,
                                             void       **out_data,
                                             size_t      *out_len);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LAYER4_PATTERN_H */
