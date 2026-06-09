/**
 * @file layer4_pattern.h
 * @brief L4 模式层接口
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#ifndef AGENTOS_LAYER4_PATTERN_H
#define AGENTOS_LAYER4_PATTERN_H

#include "agentos.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 规则生成器句柄
     */
    typedef struct agentos_rule_generator agentos_rule_generator_t;

    /**
     * @brief LLM服务句柄（不透明指针）
     */
    typedef struct agentos_llm_service agentos_llm_service_t;

    /**
     * @brief 模式匹配器句柄
     */
    typedef struct agentos_pattern_matcher agentos_pattern_matcher_t;

    typedef struct agentos_persistence_calculator agentos_persistence_calculator_t;

    /**
     * @brief 持久化特征点
     */
    typedef struct agentos_persistence_feature
    {
        int    dimension;
        double birth;
        double death;
        double persistence;
    } agentos_persistence_feature_t;

    /**
     * @brief 特征收集器
     */
    typedef struct feature_collector
    {
        agentos_persistence_feature_t **features;
        size_t                          count;
        size_t                          capacity;
    } feature_collector_t;

    /* ========== 规则生成器 API ========== */

    agentos_error_t agentos_rule_generator_create(void *llm_service, agentos_rule_generator_t **out_gen);

    void agentos_rule_generator_destroy(agentos_rule_generator_t *gen);

    agentos_error_t agentos_rule_generator_from_cluster(agentos_rule_generator_t *gen,
                                                        const char              **cluster_ids,
                                                        size_t                    count,
                                                        char                    **out_rule);

    agentos_error_t agentos_rule_generator_stats(agentos_rule_generator_t *gen, size_t *out_rule_count);

    /* ========== 模式匹配器 API ========== */

    agentos_error_t agentos_pattern_matcher_create(uint32_t                    dimension,
                                                   float                       threshold,
                                                   agentos_pattern_matcher_t **out_matcher);

    void agentos_pattern_matcher_destroy(agentos_pattern_matcher_t *matcher);

    agentos_error_t agentos_pattern_match(agentos_pattern_matcher_t *matcher,
                                          const float               *query_vector,
                                          uint32_t                   query_dim,
                                          uint32_t                  *out_matches,
                                          float                     *out_best_similarity);

    agentos_error_t agentos_pattern_analyze(agentos_pattern_matcher_t *matcher,
                                            const char               **cluster_ids,
                                            size_t                     count,
                                            float                     *out_confidence);

    agentos_error_t agentos_pattern_validate(const char *rule_text, int *out_valid);

    /* ========== 持久化分析 API ========== */

    agentos_error_t agentos_persistence_calculator_create(const void                        *manager,
                                                          agentos_persistence_calculator_t **out_calc);

    void agentos_persistence_calculator_destroy(agentos_persistence_calculator_t *calc);

    agentos_error_t agentos_persistence_calculator_compute(agentos_persistence_calculator_t *calc,
                                                       const float                     *distance_matrix,
                                                       size_t                           count,
                                                       agentos_persistence_feature_t  ***out_features,
                                                       size_t                           *out_count);

    /**
     * @brief 设置持久同调噪声因子（控制 Tukey's fence 阈值灵敏度）
     * @param calc 持久性计算器（非NULL）
     * @param noise_factor 噪声因子（默认 3.0，典型范围 1.0-5.0）
     *                    值越大 → 容忍更多噪声 → 更多特征；值越小 → 更严格 → 更少特征
     * @return agentos_error_t
     */
    agentos_error_t agentos_persistence_set_noise_factor(agentos_persistence_calculator_t *calc,
                                                         double                            noise_factor);

    /**
     * @brief 获取当前噪声因子
     * @param calc 持久性计算器（非NULL）
     * @param out_noise_factor [out] 输出当前噪声因子
     * @return agentos_error_t
     */
    agentos_error_t agentos_persistence_get_noise_factor(agentos_persistence_calculator_t *calc,
                                                         double                           *out_noise_factor);

    void collector_add(feature_collector_t *col, int dim, double birth, double death);

    /* ========== 模式发现 API (STUB-03) ========== */

    typedef struct miner_pattern_info
    {
        int    cluster_id;
        size_t size;
    } miner_pattern_info_t;

    agentos_error_t miner_discover_patterns(const int *labels, size_t n,
                                              size_t top_k,
                                              miner_pattern_info_t **out_patterns,
                                              size_t *out_count);

    /* ========== 文件持久化 API (STUB-04) ========== */

    agentos_error_t agentos_persistence_save(const char *file,
                                             const void *data,
                                             size_t      len);

    agentos_error_t agentos_persistence_load(const char  *file,
                                             void       **out_data,
                                             size_t      *out_len);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_LAYER4_PATTERN_H */
