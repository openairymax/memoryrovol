/**
 * @file retrieval.h
 * @brief 检索系统接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_RETRIEVAL_H
#define AGENTOS_RETRIEVAL_H

#include "agentos.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 检索结果
     */
    typedef struct agentos_retrieval_result
    {
        char *record_id;
        float score;
        char *metadata;
    } agentos_retrieval_result_t;

    /**
     * @brief 检索配置
     */
    typedef struct agentos_retrieval_config
    {
        uint32_t cache_size;
        uint32_t rerank_top_k;
        int      enable_attractor;
        uint32_t max_iterations;
        float    tolerance;
        float    beta;
    } agentos_retrieval_config_t;

    typedef struct agentos_feature_vector
    {
        size_t dim;
        float *data;
    } agentos_feature_vector_t;

    void agentos_feature_vector_free(agentos_feature_vector_t *vec);

    agentos_error_t agentos_layer2_feature_get_vector(void *layer2, const char *id, agentos_feature_vector_t **out_vec);

    /* 前向声明：吸引子网络类型（定义在 retrieval/attractor.c） */
    struct agentos_attractor_network;
    typedef struct agentos_attractor_network agentos_attractor_network_t;

    /* 前向声明：L2特征层类型 */
    struct agentos_layer2_feature;
    typedef struct agentos_layer2_feature agentos_layer2_feature_t;

    agentos_error_t agentos_attractor_network_create(agentos_layer2_feature_t         *layer2,
                                                     const agentos_retrieval_config_t *manager,
                                                     agentos_attractor_network_t     **out_net);

    void agentos_attractor_network_destroy(agentos_attractor_network_t *net);

    agentos_error_t agentos_attractor_network_retrieve(agentos_attractor_network_t *net,
                                                       const float                 *query_vector,
                                                       const char                 **candidate_ids,
                                                       size_t                       candidate_count,
                                                       char                       **out_best_id,
                                                       float                       *out_confidence);

    /**
     * @brief 现代 Hopfield 网络能量函数
     *
     * E = -beta^{-1} * log( sum_i exp(beta * dot(xi_i, x)) ) + 0.5 * ||x||^2
     *
     * @param state    当前状态向量 (L2归一化)
     * @param patterns 存储模式矩阵
     * @param n        模式数量
     * @param dim      向量维度
     * @param beta     逆温度参数 (beta > 0)
     * @return 能量值 (越低越稳定)
     */
    float agentos_energy_hopfield(const float *state, const float *patterns, size_t n, size_t dim, float beta);

    /* 前向声明：检索缓存类型（定义在 retrieval/cache.c） */
    struct agentos_retrieval_cache;
    typedef struct agentos_retrieval_cache agentos_retrieval_cache_t;

    /**
     * @brief 执行检索
     */
    agentos_error_t agentos_retrieval_search(const char                  *query,
                                             uint32_t                     limit,
                                             agentos_retrieval_result_t **out_results,
                                             size_t                      *out_count);

    /**
     * @brief 释放检索结果
     */
    void agentos_retrieval_results_free(agentos_retrieval_result_t *results, size_t count);

    typedef struct agentos_reranker    agentos_reranker_t;
    typedef struct agentos_llm_service agentos_llm_service_t;
    typedef struct agentos_layer1_raw  agentos_layer1_raw_t;

    agentos_error_t agentos_reranker_create(agentos_llm_service_t *llm,
                                            agentos_layer1_raw_t  *layer1,
                                            agentos_reranker_t   **out_reranker);

    void agentos_reranker_destroy(agentos_reranker_t *reranker);

    agentos_error_t agentos_reranker_rerank(agentos_reranker_t         *reranker,
                                            agentos_retrieval_result_t *results,
                                            size_t                      count,
                                            const char                 *query);

    agentos_error_t agentos_reranker_rrf(agentos_reranker_t          *reranker,
                                         agentos_retrieval_result_t **result_lists,
                                         const size_t                *list_counts,
                                         size_t                       num_lists,
                                         uint32_t                     k,
                                         agentos_retrieval_result_t **out_fused,
                                         size_t                      *out_fused_count);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_RETRIEVAL_H */
