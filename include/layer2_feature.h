/**
 * @file layer2_feature.h
 * @brief L2 特征层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LAYER2_FEATURE_H
#define AIRY_LAYER2_FEATURE_H

#include "airy_rt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief L2 特征层句柄
     */
    typedef struct airy_mr_layer2_feature airy_mr_l2_t;

    /**
     * @brief 索引类型
     */
    typedef enum
    {
        AIRY_INDEX_HNSW = 0,
        AIRY_INDEX_IVF,
        AIRY_INDEX_FLAT
    } airy_mr_index_type_t;

    /**
     * @brief L2 配置
     */
    typedef struct airy_mr_l2_config
    {
        const char          *index_path;
        const char          *embedding_model;
        uint32_t             dimension;
        airy_mr_index_type_t index_type;
        uint32_t             hnsw_m;
        uint32_t             ivf_nlist;
    } airy_mr_l2_config_t;

    /**
     * @brief 创建L2特征层
     */
    airy_err_t airy_mr_l2_create(const airy_mr_l2_config_t *manager,
                                                  airy_mr_l2_t             **out);

    /**
     * @brief 销毁L2特征层
     */
    void airy_mr_l2_destroy(airy_mr_l2_t *l2);

    /**
     * @brief 添加特征向量
     */
    airy_err_t airy_mr_l2_add(airy_mr_l2_t *l2, const char *id, const char *text);

    /**
     * @brief 删除特征向量
     */
    airy_err_t airy_mr_l2_remove(airy_mr_l2_t *l2, const char *id);

    /**
     * @brief 搜索相似向量
     */
    airy_err_t airy_mr_l2_search(airy_mr_l2_t *l2,
                                                  const char               *query,
                                                  uint32_t                  k,
                                                  char                   ***out_ids,
                                                  float                   **out_scores,
                                                  size_t                   *out_count);

    airy_err_t airy_mr_l2_stats(airy_mr_l2_t *l2, size_t *out_count);

    airy_err_t airy_mr_l2_get_vector_by_id(airy_mr_l2_t *l2,
                                                            const char               *id,
                                                            float                   **out_vector,
                                                            size_t                   *out_dim);

    typedef struct airy_mr_bm25_index airy_mr_bm25_t;

    airy_mr_bm25_t *airy_mr_bm25_create(size_t capacity);
    void                  airy_mr_bm25_destroy(airy_mr_bm25_t *index);
    int                   airy_mr_bm25_add_doc(airy_mr_bm25_t *index,
                                                     const char           *doc_id,
                                                     const char          **terms,
                                                     size_t                term_count);
    int                   airy_mr_bm25_search(const airy_mr_bm25_t *index,
                                                    const char                **query_terms,
                                                    size_t                      query_count,
                                                    size_t                      max_results,
                                                    char                     ***out_doc_ids,
                                                    double                    **out_scores,
                                                    size_t                     *out_count);
    size_t                airy_mr_bm25_doc_count(const airy_mr_bm25_t *index);
    void                  airy_mr_bm25_reset(airy_mr_bm25_t *index);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LAYER2_FEATURE_H */
