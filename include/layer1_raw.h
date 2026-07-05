/**
 * @file layer1_raw.h
 * @brief L1 原始卷接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_LAYER1_RAW_H
#define AGENTRT_LAYER1_RAW_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief L1 原始卷句柄
     */
    typedef struct agentrt_layer1_raw agentrt_layer1_raw_t;

    /**
     * @brief L1 配置
     */
    typedef struct agentrt_layer1_raw_config
    {
        const char *storage_path;
        uint32_t    queue_size;
        uint32_t    async_workers;
    } agentrt_layer1_raw_config_t;

    /**
     * @brief 创建异步L1原始卷
     */
    agentrt_error_t agentrt_layer1_raw_create_async(const char            *path,
                                                    uint32_t               queue_size,
                                                    uint32_t               workers,
                                                    agentrt_layer1_raw_t **out);

    /**
     * @brief 销毁L1原始卷
     */
    void agentrt_layer1_raw_destroy(agentrt_layer1_raw_t *l1);

    /**
     * @brief 写入数据
     */
    agentrt_error_t agentrt_layer1_raw_write(agentrt_layer1_raw_t *l1, const char *id, const void *data, size_t len);

    /**
     * @brief 读取数据
     */
    agentrt_error_t agentrt_layer1_raw_read(agentrt_layer1_raw_t *l1, const char *id, void **out_data, size_t *out_len);

    /**
     * @brief 删除数据（软删除：rename .dat → .tombstone，保留原始数据）
     *
     * C3 持久化修复：删除后 read 返回 ENOENT、list_ids 不再列出该记录，
     * 但物理数据保留为 .tombstone 以支持归档/审计/恢复。幂等：对已删除
     * 记录再次调用返回 SUCCESS。需物理释放空间请用 agentrt_layer1_raw_purge。
     */
    agentrt_error_t agentrt_layer1_raw_delete(agentrt_layer1_raw_t *l1, const char *id);

    /**
     * @brief 查询记录是否已被软删除（tombstone 存在）
     * @return AGENTRT_SUCCESS 表示已删除；AGENTRT_ENOENT 表示未删除或从未存在
     */
    agentrt_error_t agentrt_layer1_raw_is_deleted(agentrt_layer1_raw_t *l1, const char *id);

    /**
     * @brief 物理清除记录（删除 .dat 与 .tombstone），释放磁盘空间
     *
     * 供归档/遗忘引擎在确认数据已安全归档后调用，以真正回收存储空间。
     * @return AGENTRT_SUCCESS 至少删除了一个文件；AGENTRT_ENOENT 无任何文件存在
     */
    agentrt_error_t agentrt_layer1_raw_purge(agentrt_layer1_raw_t *l1, const char *id);

    /**
     * @brief 获取 L1 原始卷的存储根路径（用于派生元数据 DB 等同域文件路径）
     * @return 非 NULL 指针指向内部 storage_path（所有权归 L1 句柄，调用者不得释放）
     */
    const char *agentrt_layer1_raw_get_storage_path(agentrt_layer1_raw_t *l1);

    /**
     * @brief 列出所有ID
     */
    agentrt_error_t agentrt_layer1_raw_list_ids(agentrt_layer1_raw_t *l1, char ***out_ids, size_t *out_count);

    /**
     * @brief 刷新缓冲区
     */
    agentrt_error_t agentrt_layer1_raw_flush(agentrt_layer1_raw_t *l1, uint32_t timeout_ms);

    /**
     * @brief 释放字符串数组
     */
    void agentrt_free_string_array(char **arr, size_t count);

    typedef struct agentrt_raw_metadata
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
    } agentrt_raw_metadata_t;

    typedef struct agentrt_raw_metadata_db agentrt_raw_metadata_db_t;

    agentrt_error_t agentrt_raw_metadata_db_open(const char *path, agentrt_raw_metadata_db_t **out_db);

    void agentrt_raw_metadata_db_close(agentrt_raw_metadata_db_t *db_handle);

    agentrt_error_t agentrt_raw_metadata_db_upsert(agentrt_raw_metadata_db_t    *db_handle,
                                                   const agentrt_raw_metadata_t *meta);

    agentrt_error_t agentrt_raw_metadata_db_query(agentrt_raw_metadata_db_t *db_handle,
                                                  const char                *record_id,
                                                  agentrt_raw_metadata_t   **out_meta);

    agentrt_error_t agentrt_raw_metadata_db_query_time(agentrt_raw_metadata_db_t *db_handle,
                                                       uint64_t                   start_time,
                                                       uint64_t                   end_time,
                                                       char                    ***out_record_ids,
                                                       size_t                    *out_count);

    void agentrt_raw_metadata_free(agentrt_raw_metadata_t *meta);

    agentrt_error_t agentrt_raw_metadata_db_create(const char *db_path, agentrt_raw_metadata_db_t **out_db);

    void agentrt_raw_metadata_db_destroy(agentrt_raw_metadata_db_t *db_handle);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_LAYER1_RAW_H */
