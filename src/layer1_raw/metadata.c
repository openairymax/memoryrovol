/**
 * @file metadata.c
 * @brief L1 元数据索引（SQLite 实现�?
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer1_raw.h"
#include "logger.h"

#include <stdio.h>
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <sqlite3.h>
#include <string.h>

/**
 * @brief 元数据数据库结构
 */
typedef struct agentrt_raw_metadata_db
{
    sqlite3         *db;
    agentrt_mutex_t *lock;
} agentrt_raw_metadata_db_t;

/**
 * @brief 创建元数据数据库实例
 * @param db_path 数据库文件路径
 * @param out_db 输出数据库句柄
 * @return agentrt_error_t
 */
agentrt_error_t agentrt_raw_metadata_db_create(const char *db_path, agentrt_raw_metadata_db_t **out_db)
{

    if (!db_path || !out_db)
    {
        LOG_ERROR("agentrt_raw_metadata_db_create: NULL parameter (db_path=%p, out_db=%p)", (const void*)db_path, (void*)out_db);
        return AGENTRT_EINVAL;
    }

    agentrt_raw_metadata_db_t *db_handle =
        (agentrt_raw_metadata_db_t *) AGENTRT_MALLOC(sizeof(agentrt_raw_metadata_db_t));
    if (!db_handle)
    {
        LOG_ERROR("agentrt_raw_metadata_db_create: allocation failed (db_path=%s)", db_path ? db_path : "(null)");
        return AGENTRT_ENOMEM;
    }
    AGENTRT_MEMSET(db_handle, 0, sizeof(agentrt_raw_metadata_db_t));

    int rc = sqlite3_open(db_path, &db_handle->db);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentrt_raw_metadata_db_create: sqlite3_open failed (db_path=%s, rc=%d, err=%s)", db_path, rc, sqlite3_errmsg(db_handle->db));
        AGENTRT_FREE(db_handle);
        return AGENTRT_EIO;
    }

    // 创建表
    const char *create_sql = "CREATE TABLE IF NOT EXISTS raw_metadata ("
                             "record_id TEXT PRIMARY KEY,"
                             "timestamp INTEGER,"
                             "data_len INTEGER,"
                             "access_count INTEGER DEFAULT 0,"
                             "last_access INTEGER,"
                             "source TEXT,"
                             "trace_id TEXT,"
                             "tags TEXT,"
                             "content_type TEXT,"
                             "created_ns INTEGER,"
                             "modified_ns INTEGER,"
                             "data_size INTEGER,"
                             "importance REAL DEFAULT 1.0,"
                             "tags_json TEXT"
                             ");"
                             "CREATE INDEX IF NOT EXISTS idx_timestamp ON raw_metadata(timestamp);"
                             "CREATE INDEX IF NOT EXISTS idx_source ON raw_metadata(source);"
                             "CREATE INDEX IF NOT EXISTS idx_trace ON raw_metadata(trace_id);";

    char *errmsg = NULL;
    rc           = sqlite3_exec(db_handle->db, create_sql, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentrt_raw_metadata_db_create: sqlite3_exec failed (db_path=%s, rc=%d, err=%s)", db_path, rc, errmsg ? errmsg : "(null)");
        sqlite3_close(db_handle->db);
        AGENTRT_FREE(db_handle);
        if (errmsg)
            sqlite3_free(errmsg);
        return AGENTRT_EIO;
    }

    db_handle->lock = agentrt_mutex_create();
    if (!db_handle->lock)
    {
        LOG_ERROR("agentrt_raw_metadata_db_create: mutex creation failed (db_path=%s)", db_path);
        sqlite3_close(db_handle->db);
        AGENTRT_FREE(db_handle);
        return AGENTRT_ENOMEM;
    }

    *out_db = db_handle;
    return AGENTRT_SUCCESS;
}

void agentrt_raw_metadata_db_destroy(agentrt_raw_metadata_db_t *db_handle)
{
    if (!db_handle)
        return;
    if (db_handle->lock)
        agentrt_mutex_free(db_handle->lock);
    if (db_handle->db)
        sqlite3_close(db_handle->db);
    AGENTRT_FREE(db_handle);
}

agentrt_error_t agentrt_raw_metadata_db_open(const char *path, agentrt_raw_metadata_db_t **out_db)
{
    return agentrt_raw_metadata_db_create(path, out_db);
}

void agentrt_raw_metadata_db_close(agentrt_raw_metadata_db_t *db_handle)
{
    agentrt_raw_metadata_db_destroy(db_handle);
}

/**
 * @brief 插入或更新元数据记录
 */
agentrt_error_t agentrt_raw_metadata_db_upsert(agentrt_raw_metadata_db_t *db_handle, const agentrt_raw_metadata_t *meta)
{

    if (!db_handle || !meta || !meta->record_id)
    {
        LOG_ERROR("agentrt_raw_metadata_db_upsert: NULL parameter (db_handle=%p, meta=%p, record_id=%p)",
                  (void*)db_handle, (const void*)meta, meta ? (const void*)meta->record_id : NULL);
        return AGENTRT_EINVAL;
    }

    agentrt_mutex_lock(db_handle->lock);

    /* 零债务修复：写入全部 14 列，消除历史只写 8 列的简化实现。
     * 缺失列 content_type/created_ns/modified_ns/data_size/importance/tags_json
     * 此前依赖 schema DEFAULT 或 NULL，导致 query 读出默认值而非写入值。*/
    const char *upsert_sql = "INSERT OR REPLACE INTO raw_metadata "
                             "(record_id, timestamp, data_len, access_count, last_access, "
                             "source, trace_id, tags, content_type, created_ns, modified_ns, "
                             "data_size, importance, tags_json) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, upsert_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentrt_raw_metadata_db_upsert: sqlite3_prepare_v2 failed (record_id=%s, rc=%d, err=%s)",
                  meta->record_id, rc, sqlite3_errmsg(db_handle->db));
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_EIO;
    }

    sqlite3_bind_text(stmt, 1, meta->record_id, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64) meta->timestamp);
    sqlite3_bind_int(stmt, 3, (int) meta->data_len);
    sqlite3_bind_int(stmt, 4, (int) meta->access_count);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64) meta->last_access);
    sqlite3_bind_text(stmt, 6, meta->source, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 7, meta->trace_id, -1, SQLITE_STATIC);
    /* tags 列：与 tags_json 同值（数组形式 tags[] 的序列化由调用方负责，此处保持兼容）*/
    sqlite3_bind_text(stmt, 8, meta->tags_json, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 9, meta->content_type, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 10, (sqlite3_int64) meta->created_ns);
    sqlite3_bind_int64(stmt, 11, (sqlite3_int64) meta->modified_ns);
    sqlite3_bind_int64(stmt, 12, (sqlite3_int64) meta->data_size);
    sqlite3_bind_double(stmt, 13, meta->importance);
    sqlite3_bind_text(stmt, 14, meta->tags_json, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    agentrt_mutex_unlock(db_handle->lock);

    if (rc != SQLITE_DONE)
    {
        LOG_ERROR("agentrt_raw_metadata_db_upsert: sqlite3_step failed (record_id=%s, rc=%d)", meta->record_id, rc);
        return AGENTRT_EIO;
    }
    return AGENTRT_SUCCESS;
}

/**
 * @brief 根据记录ID查询元数�?
 */
agentrt_error_t agentrt_raw_metadata_db_get(agentrt_raw_metadata_db_t *db_handle,
                                            const char                *record_id,
                                            agentrt_raw_metadata_t   **out_meta)
{
    /* 零债务修复：get 与 query 语义等价（按 record_id 检索完整元数据）。
     * 历史实现仅 SELECT 7 列（简化），未读 content_type/created_ns/modified_ns/
     * data_size/importance/tags_json，与 query 的 13 列完整读取不一致。
     * 统一委托至 query，消除重复实现与字段缺失缺陷。*/
    return agentrt_raw_metadata_db_query(db_handle, record_id, out_meta);
}

/**
 * @brief 按条件查询元数据（示例：按时间范围）
 */
agentrt_error_t agentrt_raw_metadata_db_query_time(agentrt_raw_metadata_db_t *db_handle,
                                                   uint64_t                   start_time,
                                                   uint64_t                   end_time,
                                                   char                    ***out_record_ids,
                                                   size_t                    *out_count)
{

    if (!db_handle || !out_record_ids || !out_count)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query_time: NULL parameter (db_handle=%p, out_record_ids=%p, out_count=%p)",
                  (void*)db_handle, (void*)out_record_ids, (void*)out_count);
        return AGENTRT_EINVAL;
    }

    agentrt_mutex_lock(db_handle->lock);

    const char   *sql  = "SELECT record_id FROM raw_metadata WHERE timestamp BETWEEN ? AND ? ORDER BY timestamp;";
    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query_time: sqlite3_prepare_v2 failed (rc=%d, err=%s)",
                  rc, sqlite3_errmsg(db_handle->db));
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_EIO;
    }

    sqlite3_bind_int64(stmt, 1, (sqlite3_int64) start_time);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64) end_time);

    size_t capacity = 16;
    size_t count    = 0;
    /* SEC-03: overflow check for capacity * sizeof(char *) */
    char **ids = NULL;
    SAFE_MALLOC_ARRAY(ids, capacity, sizeof(char *));

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        if (count >= capacity)
        {
            capacity *= 2;
            char **new_ids = (char **) AGENTRT_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                LOG_ERROR("agentrt_raw_metadata_db_query_time: realloc failed (capacity=%zu)", capacity);
                for (size_t i = 0; i < count; i++)
                    AGENTRT_FREE(ids[i]);
                AGENTRT_FREE(ids);
                sqlite3_finalize(stmt);
                agentrt_mutex_unlock(db_handle->lock);
                return AGENTRT_ENOMEM;
            }
            ids = new_ids;
        }
        const unsigned char *text   = sqlite3_column_text(stmt, 0);
        char                *copied = AGENTRT_STRDUP((const char *) text);
        if (!copied)
        {
            LOG_ERROR("agentrt_raw_metadata_db_query_time: STRDUP failed for record id");
            for (size_t j = 0; j < count; j++)
                AGENTRT_FREE(ids[j]);
            AGENTRT_FREE(ids);
            sqlite3_finalize(stmt);
            agentrt_mutex_unlock(db_handle->lock);
            return AGENTRT_ENOMEM;
        }
        ids[count++] = copied;
    }

    sqlite3_finalize(stmt);
    agentrt_mutex_unlock(db_handle->lock);

    *out_record_ids = ids;
    *out_count      = count;
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_raw_metadata_db_query(agentrt_raw_metadata_db_t *db_handle,
                                              const char                *record_id,
                                              agentrt_raw_metadata_t   **out_meta)
{

    if (!db_handle || !record_id || !out_meta)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query: NULL parameter (db_handle=%p, record_id=%p, out_meta=%p)",
                  (void*)db_handle, (const void*)record_id, (void*)out_meta);
        return AGENTRT_EINVAL;
    }

    *out_meta = NULL;

    agentrt_mutex_lock(db_handle->lock);

    const char *sql = "SELECT record_id, timestamp, source, content_type, "
                      "created_ns, modified_ns, last_access, data_size, "
                      "data_len, access_count, importance, trace_id, tags_json "
                      "FROM raw_metadata WHERE record_id=?;";

    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query: sqlite3_prepare_v2 failed (record_id=%s, rc=%d, err=%s)",
                  record_id, rc, sqlite3_errmsg(db_handle->db));
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_EIO;
    }

    sqlite3_bind_text(stmt, 1, record_id, -1, SQLITE_TRANSIENT);

    if (sqlite3_step(stmt) != SQLITE_ROW)
    {
        LOG_WARN("agentrt_raw_metadata_db_query: record not found (record_id=%s)", record_id);
        sqlite3_finalize(stmt);
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_ENOENT;
    }

    agentrt_raw_metadata_t *meta = (agentrt_raw_metadata_t *) AGENTRT_CALLOC(1, sizeof(agentrt_raw_metadata_t));
    if (!meta)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query: allocation failed for meta (record_id=%s)", record_id);
        sqlite3_finalize(stmt);
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_ENOMEM;
    }

    meta->record_id    = AGENTRT_STRDUP((const char *) sqlite3_column_text(stmt, 0));
    meta->timestamp    = (uint64_t) sqlite3_column_int64(stmt, 1);
    meta->source       = AGENTRT_STRDUP(
        sqlite3_column_text(stmt, 2) ? (const char *) sqlite3_column_text(stmt, 2) : "");
    meta->content_type = AGENTRT_STRDUP(
        sqlite3_column_text(stmt, 3) ? (const char *) sqlite3_column_text(stmt, 3) : "");
    meta->created_ns   = (uint64_t) sqlite3_column_int64(stmt, 4);
    meta->modified_ns  = (uint64_t) sqlite3_column_int64(stmt, 5);
    meta->last_access  = (uint64_t) sqlite3_column_int64(stmt, 6);
    meta->data_size    = (size_t) sqlite3_column_int64(stmt, 7);
    meta->data_len     = (size_t) sqlite3_column_int64(stmt, 8);
    meta->access_count = (uint32_t) sqlite3_column_int(stmt, 9);
    meta->importance   = sqlite3_column_double(stmt, 10);
    meta->trace_id     = AGENTRT_STRDUP(
        sqlite3_column_text(stmt, 11) ? (const char *) sqlite3_column_text(stmt, 11) : "");
    meta->tags_json    = AGENTRT_STRDUP(
        sqlite3_column_text(stmt, 12) ? (const char *) sqlite3_column_text(stmt, 12) : "");

    if (!meta->record_id || !meta->source || !meta->content_type || !meta->trace_id || !meta->tags_json)
    {
        LOG_ERROR("agentrt_raw_metadata_db_query: STRDUP failed for meta fields (record_id=%s)", record_id);
        agentrt_raw_metadata_free(meta);
        sqlite3_finalize(stmt);
        agentrt_mutex_unlock(db_handle->lock);
        return AGENTRT_ENOMEM;
    }

    sqlite3_finalize(stmt);
    agentrt_mutex_unlock(db_handle->lock);
    *out_meta = meta;
    return AGENTRT_SUCCESS;
}

void agentrt_raw_metadata_free(agentrt_raw_metadata_t *meta)
{
    if (!meta)
        return;

    if (meta->record_id)
        AGENTRT_FREE(meta->record_id);
    if (meta->source)
        AGENTRT_FREE(meta->source);
    if (meta->content_type)
        AGENTRT_FREE(meta->content_type);
    if (meta->trace_id)
        AGENTRT_FREE(meta->trace_id);
    if (meta->tags_json)
        AGENTRT_FREE(meta->tags_json);
    if (meta->tags)
    {
        for (size_t i = 0; i < meta->tag_count; i++)
        {
            if (meta->tags[i])
                AGENTRT_FREE(meta->tags[i]);
        }
        AGENTRT_FREE(meta->tags);
    }

    AGENTRT_FREE(meta);
}
