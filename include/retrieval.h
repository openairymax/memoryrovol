/**
 * @file retrieval.h
 * @brief 检索系统接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_RETRIEVAL_H
#define AIRY_RETRIEVAL_H

#include "airy_rt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 检索结果
     */
    typedef struct airy_mr_retrieval_result
    {
        char *record_id;
        float score;
        char *metadata;
    } airy_mr_retrieval_result_t;

    /**
     * @brief 检索配置
     */
    typedef struct airy_mr_retrieval_config
    {
        uint32_t cache_size;
        uint32_t rerank_top_k;
        int      enable_attractor;
        uint32_t max_iterations;
        float    tolerance;
        float    beta;
    } airy_mr_retrieval_config_t;

    typedef struct airy_mr_feature_vector
    {
        size_t dim;
        float *data;
    } airy_mr_feature_t;

    void airy_mr_feature_free(airy_mr_feature_t *vec);

    airy_err_t airy_mr_l2_get_vector(void *layer2, const char *id, airy_mr_feature_t **out_vec);

    /* 前向声明：吸引子网络类型（定义在 retrieval/attractor.c） */
    struct airy_mr_attractor_network;
    typedef struct airy_mr_attractor_network airy_mr_attractor_t;

    /* 前向声明：L2特征层类型 */
    struct airy_mr_layer2_feature;
    typedef struct airy_mr_layer2_feature airy_mr_l2_t;

    airy_err_t airy_mr_attractor_create(airy_mr_l2_t         *layer2,
                                                     const airy_mr_retrieval_config_t *manager,
                                                     airy_mr_attractor_t     **out_net);

    void airy_mr_attractor_destroy(airy_mr_attractor_t *net);

    airy_err_t airy_mr_attractor_retrieve(airy_mr_attractor_t *net,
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
    float airy_mr_energy_hopfield(const float *state, const float *patterns, size_t n, size_t dim, float beta);

    /* 前向声明：检索缓存类型（定义在 retrieval/cache.c） */
    struct airy_mr_retrieval_cache;
    typedef struct airy_mr_retrieval_cache airy_mr_retrieval_cache_t;

    /**
     * @brief 执行检索
     */
    airy_err_t airy_mr_retrieval_search(const char                  *query,
                                             uint32_t                     limit,
                                             airy_mr_retrieval_result_t **out_results,
                                             size_t                      *out_count);

    /**
     * @brief 释放检索结果
     */
    void airy_mr_retrieval_results_free(airy_mr_retrieval_result_t *results, size_t count);

    typedef struct airy_mr_reranker    airy_mr_reranker_t;
    typedef struct airy_llm_service airy_llm_service_t;
    typedef struct airy_mr_layer1_raw  airy_mr_l1_t;

    airy_err_t airy_mr_reranker_create(airy_llm_service_t *llm,
                                            airy_mr_l1_t  *layer1,
                                            airy_mr_reranker_t   **out_reranker);

    void airy_mr_reranker_destroy(airy_mr_reranker_t *reranker);

    airy_err_t airy_mr_reranker_rerank(airy_mr_reranker_t         *reranker,
                                            airy_mr_retrieval_result_t *results,
                                            size_t                      count,
                                            const char                 *query);

    airy_err_t airy_mr_reranker_rrf(airy_mr_reranker_t          *reranker,
                                         airy_mr_retrieval_result_t **result_lists,
                                         const size_t                *list_counts,
                                         size_t                       num_lists,
                                         uint32_t                     k,
                                         airy_mr_retrieval_result_t **out_fused,
                                         size_t                      *out_fused_count);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RETRIEVAL_H */
