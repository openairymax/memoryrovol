/**
 * @file retrieval.h
 * @brief 检索系统接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_RETRIEVAL_H
#define AGENTRT_RETRIEVAL_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 检索结果
     */
    typedef struct agentrt_retrieval_result
    {
        char *record_id;
        float score;
        char *metadata;
    } agentrt_retrieval_result_t;

    /**
     * @brief 检索配置
     */
    typedef struct agentrt_retrieval_config
    {
        uint32_t cache_size;
        uint32_t rerank_top_k;
        int      enable_attractor;
        uint32_t max_iterations;
        float    tolerance;
        float    beta;
    } agentrt_retrieval_config_t;

    typedef struct agentrt_feature_vector
    {
        size_t dim;
        float *data;
    } agentrt_feature_vector_t;

    void agentrt_feature_vector_free(agentrt_feature_vector_t *vec);

    agentrt_error_t agentrt_layer2_feature_get_vector(void *layer2, const char *id, agentrt_feature_vector_t **out_vec);

    /* 前向声明：吸引子网络类型（定义在 retrieval/attractor.c） */
    struct agentrt_attractor_network;
    typedef struct agentrt_attractor_network agentrt_attractor_network_t;

    /* 前向声明：L2特征层类型 */
    struct agentrt_layer2_feature;
    typedef struct agentrt_layer2_feature agentrt_layer2_feature_t;

    agentrt_error_t agentrt_attractor_network_create(agentrt_layer2_feature_t         *layer2,
                                                     const agentrt_retrieval_config_t *manager,
                                                     agentrt_attractor_network_t     **out_net);

    void agentrt_attractor_network_destroy(agentrt_attractor_network_t *net);

    agentrt_error_t agentrt_attractor_network_retrieve(agentrt_attractor_network_t *net,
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
    float agentrt_energy_hopfield(const float *state, const float *patterns, size_t n, size_t dim, float beta);

    /* 前向声明：检索缓存类型（定义在 retrieval/cache.c） */
    struct agentrt_retrieval_cache;
    typedef struct agentrt_retrieval_cache agentrt_retrieval_cache_t;

    /**
     * @brief 执行检索
     */
    agentrt_error_t agentrt_retrieval_search(const char                  *query,
                                             uint32_t                     limit,
                                             agentrt_retrieval_result_t **out_results,
                                             size_t                      *out_count);

    /**
     * @brief 释放检索结果
     */
    void agentrt_retrieval_results_free(agentrt_retrieval_result_t *results, size_t count);

    typedef struct agentrt_reranker    agentrt_reranker_t;
    typedef struct agentrt_llm_service agentrt_llm_service_t;
    typedef struct agentrt_layer1_raw  agentrt_layer1_raw_t;

    agentrt_error_t agentrt_reranker_create(agentrt_llm_service_t *llm,
                                            agentrt_layer1_raw_t  *layer1,
                                            agentrt_reranker_t   **out_reranker);

    void agentrt_reranker_destroy(agentrt_reranker_t *reranker);

    agentrt_error_t agentrt_reranker_rerank(agentrt_reranker_t         *reranker,
                                            agentrt_retrieval_result_t *results,
                                            size_t                      count,
                                            const char                 *query);

    agentrt_error_t agentrt_reranker_rrf(agentrt_reranker_t          *reranker,
                                         agentrt_retrieval_result_t **result_lists,
                                         const size_t                *list_counts,
                                         size_t                       num_lists,
                                         uint32_t                     k,
                                         agentrt_retrieval_result_t **out_fused,
                                         size_t                      *out_fused_count);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_RETRIEVAL_H */
