/**
 * @file vector_store.h
 * @brief 向量持久化存储接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_VECTOR_STORE_H
#define AIRY_VECTOR_STORE_H

#include "airy_rt.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* 前向声明 */
    typedef struct airy_mr_vector_store airy_mr_vector_t;

    /**
     * @brief 向量存储配置
     */
    typedef struct airy_mr_vector_config
    {
        const char *db_path;   /**< SQLite 数据库路径 */
        size_t      dimension; /**< 向量维度 */
    } airy_mr_vector_config_t;

    /**
     * @brief 创建向量存储
     * @param manager 配置
     * @param out_store 输出存储句柄
     * @return airy_err_t
     */
    airy_err_t airy_mr_vector_create(const airy_mr_vector_config_t *manager,
                                                airy_mr_vector_t             **out_store);

    /**
     * @brief 销毁向量存储
     * @param store 存储句柄
     */
    void airy_mr_vector_destroy(airy_mr_vector_t *store);

    /**
     * @brief 存储向量
     * @param store 存储句柄
     * @param record_id 记录ID
     * @param vector 向量数据
     * @param dim 向量维度
     * @return airy_err_t
     */
    airy_err_t airy_mr_vector_put(airy_mr_vector_t *store,
                                             const char             *record_id,
                                             const float            *vector,
                                             size_t                  dim);

    /**
     * @brief 获取向量
     * @param store 存储句柄
     * @param record_id 记录ID
     * @param out_vector 输出向量（需调用者释放）
     * @param out_dim 输出维度
     * @return airy_err_t (AIRY_ENOENT 表示不存在)
     */
    airy_err_t airy_mr_vector_get(airy_mr_vector_t *store,
                                             const char             *record_id,
                                             float                 **out_vector,
                                             size_t                 *out_dim);

    /**
     * @brief 删除向量
     * @param store 存储句柄
     * @param record_id 记录ID
     * @return airy_err_t
     */
    airy_err_t airy_mr_vector_delete(airy_mr_vector_t *store, const char *record_id);

    /**
     * @brief 列出所有存储的ID
     * @param store 存储句柄
     * @param out_ids 输出ID数组（需调用者释放）
     * @param out_count 输出数量
     * @return airy_err_t
     */
    airy_err_t airy_mr_vector_list_ids(airy_mr_vector_t *store, char ***out_ids, size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_VECTOR_STORE_H */
