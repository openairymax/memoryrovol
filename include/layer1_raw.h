/**
 * @file layer1_raw.h
 * @brief L1 原始卷接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LAYER1_RAW_H
#define AIRY_LAYER1_RAW_H

#include "airy_rt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief L1 原始卷句柄
     */
    typedef struct airy_mr_layer1_raw airy_mr_l1_t;

    /**
     * @brief L1 配置
     */
    typedef struct airy_mr_l1_config
    {
        const char *storage_path;
        uint32_t    queue_size;
        uint32_t    async_workers;
    } airy_mr_l1_config_t;

    /**
     * @brief 创建异步L1原始卷
     */
    airy_err_t airy_mr_l1_create_async(const char            *path,
                                                    uint32_t               queue_size,
                                                    uint32_t               workers,
                                                    airy_mr_l1_t **out);

    /**
     * @brief 销毁L1原始卷
     */
    void airy_mr_l1_destroy(airy_mr_l1_t *l1);

    /**
     * @brief 写入数据
     */
    airy_err_t airy_mr_l1_write(airy_mr_l1_t *l1, const char *id, const void *data, size_t len);

    /**
     * @brief 读取数据
     *
     * 返回的缓冲区保证 NUL 终止（分配 len+1 字节，末尾置 '\0'），
     * 供调用者按 C 字符串安全使用；实际数据长度仍由 *out_len 给出
     * （不含终止符）。调用者负责 AIRY_FREE(*out_data)。
     */
    airy_err_t airy_mr_l1_read(airy_mr_l1_t *l1, const char *id, void **out_data, size_t *out_len);

    /**
     * @brief 删除数据（软删除：rename .dat → .tombstone，保留原始数据）
     *
     * C3 持久化修复：删除后 read 返回 ENOENT、list_ids 不再列出该记录，
     * 但物理数据保留为 .tombstone 以支持归档/审计/恢复。幂等：对已删除
     * 记录再次调用返回 SUCCESS。需物理释放空间请用 airy_mr_l1_purge。
     */
    airy_err_t airy_mr_l1_delete(airy_mr_l1_t *l1, const char *id);

    /**
     * @brief 查询记录是否已被软删除（tombstone 存在）
     * @return AIRY_SUCCESS 表示已删除；AIRY_ENOENT 表示未删除或从未存在
     */
    airy_err_t airy_mr_l1_is_deleted(airy_mr_l1_t *l1, const char *id);

    /**
     * @brief 物理清除记录（删除 .dat 与 .tombstone），释放磁盘空间
     *
     * 供归档/遗忘引擎在确认数据已安全归档后调用，以真正回收存储空间。
     * @return AIRY_SUCCESS 至少删除了一个文件；AIRY_ENOENT 无任何文件存在
     */
    airy_err_t airy_mr_l1_purge(airy_mr_l1_t *l1, const char *id);

    /**
     * @brief 获取 L1 原始卷的存储根路径（用于派生元数据 DB 等同域文件路径）
     * @return 非 NULL 指针指向内部 storage_path（所有权归 L1 句柄，调用者不得释放）
     */
    const char *airy_mr_l1_get_storage_path(airy_mr_l1_t *l1);

    /**
     * @brief 列出所有ID
     */
    airy_err_t airy_mr_l1_list_ids(airy_mr_l1_t *l1, char ***out_ids, size_t *out_count);

    /**
     * @brief 刷新缓冲区
     */
    airy_err_t airy_mr_l1_flush(airy_mr_l1_t *l1, uint32_t timeout_ms);

    /**
     * @brief 释放字符串数组
     */
    void airy_mr_free_string_array(char **arr, size_t count);

    typedef struct airy_mr_raw_metadata
    {
        char    *record_id;
        char    *source;
        char    *content_type;
        uint64_t created_ns;
        uint64_t modified_ns;
        uint64_t last_access;
        size_t   data_size;
        size_t   data_len;
        uint32_t access_count;
        double   importance;
        char    *trace_id;
        char    *tags_json;
        char   **tags;
        size_t   tag_count;
        uint64_t timestamp;
    } airy_mr_raw_metadata_t;

    /**
     * @brief importance 参考基准
     *
     * 写入路径按内容生成的 importance 落在 (0, 1)；取值等于基准时遗忘
     * 衰减保持原状，高于基准的记忆获得保护，低于基准不加速遗忘。
     */
    #define AIRY_MR_IMP_BASE 0.60

    typedef struct airy_mr_raw_metadata_db airy_mr_raw_metadata_db_t;

    airy_err_t airy_mr_raw_metadata_db_open(const char *path, airy_mr_raw_metadata_db_t **out_db);

    void airy_mr_raw_metadata_db_close(airy_mr_raw_metadata_db_t *db_handle);

    airy_err_t airy_mr_raw_metadata_db_upsert(airy_mr_raw_metadata_db_t    *db_handle,
                                                   const airy_mr_raw_metadata_t *meta);

    airy_err_t airy_mr_raw_metadata_db_query(airy_mr_raw_metadata_db_t *db_handle,
                                                  const char                *record_id,
                                                  airy_mr_raw_metadata_t   **out_meta);

    airy_err_t airy_mr_raw_metadata_db_query_time(airy_mr_raw_metadata_db_t *db_handle,
                                                       uint64_t                   start_time,
                                                       uint64_t                   end_time,
                                                       char                    ***out_record_ids,
                                                       size_t                    *out_count);

    void airy_mr_raw_metadata_free(airy_mr_raw_metadata_t *meta);

    airy_err_t airy_mr_raw_metadata_db_create(const char *db_path, airy_mr_raw_metadata_db_t **out_db);

    void airy_mr_raw_metadata_db_destroy(airy_mr_raw_metadata_db_t *db_handle);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LAYER1_RAW_H */
