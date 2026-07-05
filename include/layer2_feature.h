/**
 * @file layer2_feature.h
 * @brief L2 特征层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_LAYER2_FEATURE_H
#define AGENTRT_LAYER2_FEATURE_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief L2 特征层句柄
     */
    typedef struct agentrt_layer2_feature agentrt_layer2_feature_t;

    /**
     * @brief 索引类型
     */
    typedef enum
    {
        AGENTRT_INDEX_HNSW = 0,
        AGENTRT_INDEX_IVF,
        AGENTRT_INDEX_FLAT
    } agentrt_index_type_t;

    /**
     * @brief L2 配置
     */
    typedef struct agentrt_layer2_feature_config
    {
        const char          *index_path;
        const char          *embedding_model;
        uint32_t             dimension;
        agentrt_index_type_t index_type;
        uint32_t             hnsw_m;
        uint32_t             ivf_nlist;
    } agentrt_layer2_feature_config_t;

    /**
     * @brief 创建L2特征层
     */
    agentrt_error_t agentrt_layer2_feature_create(const agentrt_layer2_feature_config_t *manager,
                                                  agentrt_layer2_feature_t             **out);

    /**
     * @brief 销毁L2特征层
     */
    void agentrt_layer2_feature_destroy(agentrt_layer2_feature_t *l2);

    /**
     * @brief 添加特征向量
     */
    agentrt_error_t agentrt_layer2_feature_add(agentrt_layer2_feature_t *l2, const char *id, const char *text);

    /**
     * @brief 删除特征向量
     */
    agentrt_error_t agentrt_layer2_feature_remove(agentrt_layer2_feature_t *l2, const char *id);

    /**
     * @brief 搜索相似向量
     */
    agentrt_error_t agentrt_layer2_feature_search(agentrt_layer2_feature_t *l2,
                                                  const char               *query,
                                                  uint32_t                  k,
                                                  char                   ***out_ids,
                                                  float                   **out_scores,
                                                  size_t                   *out_count);

    agentrt_error_t agentrt_layer2_feature_stats(agentrt_layer2_feature_t *l2, size_t *out_count);

    agentrt_error_t agentrt_layer2_feature_get_vector_by_id(agentrt_layer2_feature_t *l2,
                                                            const char               *id,
                                                            float                   **out_vector,
                                                            size_t                   *out_dim);

    typedef struct agentrt_bm25_index agentrt_bm25_index_t;

    agentrt_bm25_index_t *agentrt_bm25_index_create(size_t capacity);
    void                  agentrt_bm25_index_destroy(agentrt_bm25_index_t *index);
    int                   agentrt_bm25_index_add_doc(agentrt_bm25_index_t *index,
                                                     const char           *doc_id,
                                                     const char          **terms,
                                                     size_t                term_count);
    int                   agentrt_bm25_index_search(const agentrt_bm25_index_t *index,
                                                    const char                **query_terms,
                                                    size_t                      query_count,
                                                    size_t                      max_results,
                                                    char                     ***out_doc_ids,
                                                    double                    **out_scores,
                                                    size_t                     *out_count);
    size_t                agentrt_bm25_index_doc_count(const agentrt_bm25_index_t *index);
    void                  agentrt_bm25_index_reset(agentrt_bm25_index_t *index);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_LAYER2_FEATURE_H */
