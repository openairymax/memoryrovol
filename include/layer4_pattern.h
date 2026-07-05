/**
 * @file layer4_pattern.h
 * @brief L4 模式层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_LAYER4_PATTERN_H
#define AGENTRT_LAYER4_PATTERN_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 规则生成器句柄
     */
    typedef struct agentrt_rule_generator agentrt_rule_generator_t;

    /**
     * @brief LLM服务句柄（不透明指针）
     */
    typedef struct agentrt_llm_service agentrt_llm_service_t;

    /**
     * @brief 模式匹配器句柄
     */
    typedef struct agentrt_pattern_matcher agentrt_pattern_matcher_t;

    typedef struct agentrt_persistence_calculator agentrt_persistence_calculator_t;

    /**
     * @brief 持久化特征点
     */
    typedef struct agentrt_persistence_feature
    {
        int    dimension;
        double birth;
        double death;
        double persistence;
    } agentrt_persistence_feature_t;

    /**
     * @brief 特征收集器
     */
    typedef struct feature_collector
    {
        agentrt_persistence_feature_t **features;
        size_t                          count;
        size_t                          capacity;
    } feature_collector_t;

    /* ========== 规则生成器 API ========== */

    agentrt_error_t agentrt_rule_generator_create(void *llm_service, agentrt_rule_generator_t **out_gen);

    void agentrt_rule_generator_destroy(agentrt_rule_generator_t *gen);

    agentrt_error_t agentrt_rule_generator_from_cluster(agentrt_rule_generator_t *gen,
                                                        const char              **cluster_ids,
                                                        size_t                    count,
                                                        char                    **out_rule);

    agentrt_error_t agentrt_rule_generator_stats(agentrt_rule_generator_t *gen, size_t *out_rule_count);

    /* ========== 模式匹配器 API ========== */

    agentrt_error_t agentrt_pattern_matcher_create(uint32_t                    dimension,
                                                   float                       threshold,
                                                   agentrt_pattern_matcher_t **out_matcher);

    void agentrt_pattern_matcher_destroy(agentrt_pattern_matcher_t *matcher);

    agentrt_error_t agentrt_pattern_match(agentrt_pattern_matcher_t *matcher,
                                          const float               *query_vector,
                                          uint32_t                   query_dim,
                                          uint32_t                  *out_matches,
                                          float                     *out_best_similarity);

    agentrt_error_t agentrt_pattern_analyze(agentrt_pattern_matcher_t *matcher,
                                            const char               **cluster_ids,
                                            size_t                     count,
                                            float                     *out_confidence);

    agentrt_error_t agentrt_pattern_validate(const char *rule_text, int *out_valid);

    /* ========== 持久化分析 API ========== */

    agentrt_error_t agentrt_persistence_calculator_create(const void                        *manager,
                                                          agentrt_persistence_calculator_t **out_calc);

    void agentrt_persistence_calculator_destroy(agentrt_persistence_calculator_t *calc);

    agentrt_error_t agentrt_persistence_calculator_compute(agentrt_persistence_calculator_t *calc,
                                                       const float                     *distance_matrix,
                                                       size_t                           count,
                                                       agentrt_persistence_feature_t  ***out_features,
                                                       size_t                           *out_count);

    /**
     * @brief 设置持久同调噪声因子（控制 Tukey's fence 阈值灵敏度）
     * @param calc 持久性计算器（非NULL）
     * @param noise_factor 噪声因子（默认 3.0，典型范围 1.0-5.0）
     *                    值越大 → 容忍更多噪声 → 更多特征；值越小 → 更严格 → 更少特征
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_persistence_set_noise_factor(agentrt_persistence_calculator_t *calc,
                                                         double                            noise_factor);

    /**
     * @brief 获取当前噪声因子
     * @param calc 持久性计算器（非NULL）
     * @param out_noise_factor [out] 输出当前噪声因子
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_persistence_get_noise_factor(agentrt_persistence_calculator_t *calc,
                                                         double                           *out_noise_factor);

    void collector_add(feature_collector_t *col, int dim, double birth, double death);

    /* ========== 模式发现 API ========== */

    typedef struct miner_pattern_info
    {
        int    cluster_id;
        size_t size;
    } miner_pattern_info_t;

    agentrt_error_t miner_discover_patterns(const int *labels, size_t n,
                                              size_t top_k,
                                              miner_pattern_info_t **out_patterns,
                                              size_t *out_count);

    /* ========== 文件持久化 I/O API ========== */

    agentrt_error_t agentrt_persistence_save(const char *file,
                                             const void *data,
                                             size_t      len);

    agentrt_error_t agentrt_persistence_load(const char  *file,
                                             void       **out_data,
                                             size_t      *out_len);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_LAYER4_PATTERN_H */
