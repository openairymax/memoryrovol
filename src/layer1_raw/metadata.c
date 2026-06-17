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
typedef struct agentos_raw_metadata_db
{
    sqlite3         *db;
    agentos_mutex_t *lock;
} agentos_raw_metadata_db_t;

/**
 * @brief 创建元数据数据库实例
 * @param db_path 数据库文件路径
 * @param out_db 输出数据库句柄
 * @return agentos_error_t
 */
agentos_error_t agentos_raw_metadata_db_create(const char *db_path, agentos_raw_metadata_db_t **out_db)
{

    if (!db_path || !out_db)
    {
        LOG_ERROR("agentos_raw_metadata_db_create: NULL parameter (db_path=%p, out_db=%p)", (const void*)db_path, (void*)out_db);
        return AGENTOS_EINVAL;
    }

    agentos_raw_metadata_db_t *db_handle =
        (agentos_raw_metadata_db_t *) AGENTOS_MALLOC(sizeof(agentos_raw_metadata_db_t));
    if (!db_handle)
    {
        LOG_ERROR("agentos_raw_metadata_db_create: allocation failed (db_path=%s)", db_path ? db_path : "(null)");
        return AGENTOS_ENOMEM;
    }
    AGENTOS_MEMSET(db_handle, 0, sizeof(agentos_raw_metadata_db_t));

    int rc = sqlite3_open(db_path, &db_handle->db);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentos_raw_metadata_db_create: sqlite3_open failed (db_path=%s, rc=%d, err=%s)", db_path, rc, sqlite3_errmsg(db_handle->db));
        AGENTOS_FREE(db_handle);
        return AGENTOS_EIO;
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
        LOG_ERROR("agentos_raw_metadata_db_create: sqlite3_exec failed (db_path=%s, rc=%d, err=%s)", db_path, rc, errmsg ? errmsg : "(null)");
        sqlite3_close(db_handle->db);
        AGENTOS_FREE(db_handle);
        if (errmsg)
            sqlite3_free(errmsg);
        return AGENTOS_EIO;
    }

    db_handle->lock = agentos_mutex_create();
    if (!db_handle->lock)
    {
        LOG_ERROR("agentos_raw_metadata_db_create: mutex creation failed (db_path=%s)", db_path);
        sqlite3_close(db_handle->db);
        AGENTOS_FREE(db_handle);
        return AGENTOS_ENOMEM;
    }

    *out_db = db_handle;
    return AGENTOS_SUCCESS;
}

void agentos_raw_metadata_db_destroy(agentos_raw_metadata_db_t *db_handle)
{
    if (!db_handle)
        return;
    if (db_handle->lock)
        agentos_mutex_destroy(db_handle->lock);
    if (db_handle->db)
        sqlite3_close(db_handle->db);
    AGENTOS_FREE(db_handle);
}

agentos_error_t agentos_raw_metadata_db_open(const char *path, agentos_raw_metadata_db_t **out_db)
{
    return agentos_raw_metadata_db_create(path, out_db);
}

void agentos_raw_metadata_db_close(agentos_raw_metadata_db_t *db_handle)
{
    agentos_raw_metadata_db_destroy(db_handle);
}

/**
 * @brief 插入或更新元数据记录
 */
agentos_error_t agentos_raw_metadata_db_upsert(agentos_raw_metadata_db_t *db_handle, const agentos_raw_metadata_t *meta)
{

    if (!db_handle || !meta || !meta->record_id)
    {
        LOG_ERROR("agentos_raw_metadata_db_upsert: NULL parameter (db_handle=%p, meta=%p, record_id=%p)",
                  (void*)db_handle, (const void*)meta, meta ? (const void*)meta->record_id : NULL);
        return AGENTOS_EINVAL;
    }

    agentos_mutex_lock(db_handle->lock);

    const char *upsert_sql = "INSERT OR REPLACE INTO raw_metadata "
                             "(record_id, timestamp, data_len, access_count, last_access, source, trace_id, tags) "
                             "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";

    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, upsert_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentos_raw_metadata_db_upsert: sqlite3_prepare_v2 failed (record_id=%s, rc=%d, err=%s)",
                  meta->record_id, rc, sqlite3_errmsg(db_handle->db));
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_EIO;
    }

    sqlite3_bind_text(stmt, 1, meta->record_id, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64) meta->timestamp);
    sqlite3_bind_int(stmt, 3, (int) meta->data_len);
    sqlite3_bind_int(stmt, 4, (int) meta->access_count);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64) meta->last_access);
    sqlite3_bind_text(stmt, 6, meta->source, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 7, meta->trace_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 8, meta->tags_json, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    agentos_mutex_unlock(db_handle->lock);

    if (rc != SQLITE_DONE)
    {
        LOG_ERROR("agentos_raw_metadata_db_upsert: sqlite3_step failed (record_id=%s, rc=%d)", meta->record_id, rc);
        return AGENTOS_EIO;
    }
    return AGENTOS_SUCCESS;
}

/**
 * @brief 根据记录ID查询元数�?
 */
agentos_error_t agentos_raw_metadata_db_get(agentos_raw_metadata_db_t *db_handle,
                                            const char                *record_id,
                                            agentos_raw_metadata_t   **out_meta)
{

    if (!db_handle || !record_id || !out_meta)
    {
        LOG_ERROR("agentos_raw_metadata_db_get: NULL parameter (db_handle=%p, record_id=%p, out_meta=%p)",
                  (void*)db_handle, (const void*)record_id, (void*)out_meta);
        return AGENTOS_EINVAL;
    }

    agentos_mutex_lock(db_handle->lock);

    const char *select_sql = "SELECT timestamp, data_len, access_count, last_access, source, trace_id, tags "
                             "FROM raw_metadata WHERE record_id = ?;";

    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, select_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentos_raw_metadata_db_get: sqlite3_prepare_v2 failed (record_id=%s, rc=%d, err=%s)",
                  record_id, rc, sqlite3_errmsg(db_handle->db));
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_EIO;
    }

    sqlite3_bind_text(stmt, 1, record_id, -1, SQLITE_STATIC);

    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW)
    {
        LOG_WARN("agentos_raw_metadata_db_get: record not found (record_id=%s, rc=%d)", record_id, rc);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOENT;
    }

    agentos_raw_metadata_t *meta = (agentos_raw_metadata_t *) AGENTOS_MALLOC(sizeof(agentos_raw_metadata_t));
    if (!meta)
    {
        LOG_ERROR("agentos_raw_metadata_db_get: allocation failed for meta (record_id=%s)", record_id);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOMEM;
    }
    AGENTOS_MEMSET(meta, 0, sizeof(agentos_raw_metadata_t));

    meta->record_id = AGENTOS_STRDUP(record_id);
    if (!meta->record_id)
    {
        AGENTOS_FREE(meta);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOMEM;
    }
    meta->timestamp             = (uint64_t) sqlite3_column_int64(stmt, 0);
    meta->data_len              = (uint32_t) sqlite3_column_int(stmt, 1);
    meta->access_count          = (uint32_t) sqlite3_column_int(stmt, 2);
    meta->last_access           = (uint64_t) sqlite3_column_int64(stmt, 3);
    const unsigned char *source = sqlite3_column_text(stmt, 4);
    if (source)
    {
        meta->source = AGENTOS_STRDUP((const char *) source);
        if (!meta->source)
        {
            if (meta->record_id)
                AGENTOS_FREE(meta->record_id);
            AGENTOS_FREE(meta);
            sqlite3_finalize(stmt);
            agentos_mutex_unlock(db_handle->lock);
            return AGENTOS_ENOMEM;
        }
    }
    const unsigned char *trace = sqlite3_column_text(stmt, 5);
    if (trace)
    {
        meta->trace_id = AGENTOS_STRDUP((const char *) trace);
        if (!meta->trace_id)
        {
            if (meta->source)
                AGENTOS_FREE(meta->source);
            if (meta->record_id)
                AGENTOS_FREE(meta->record_id);
            AGENTOS_FREE(meta);
            sqlite3_finalize(stmt);
            agentos_mutex_unlock(db_handle->lock);
            return AGENTOS_ENOMEM;
        }
    }
    const unsigned char *tags = sqlite3_column_text(stmt, 6);
    if (tags)
    {
        meta->tags_json = AGENTOS_STRDUP((const char *) tags);
        if (!meta->tags_json)
        {
            if (meta->trace_id)
                AGENTOS_FREE(meta->trace_id);
            if (meta->source)
                AGENTOS_FREE(meta->source);
            if (meta->record_id)
                AGENTOS_FREE(meta->record_id);
            AGENTOS_FREE(meta);
            sqlite3_finalize(stmt);
            agentos_mutex_unlock(db_handle->lock);
            return AGENTOS_ENOMEM;
        }
    }

    sqlite3_finalize(stmt);
    agentos_mutex_unlock(db_handle->lock);

    *out_meta = meta;
    return AGENTOS_SUCCESS;
}

/**
 * @brief 按条件查询元数据（示例：按时间范围）
 */
agentos_error_t agentos_raw_metadata_db_query_time(agentos_raw_metadata_db_t *db_handle,
                                                   uint64_t                   start_time,
                                                   uint64_t                   end_time,
                                                   char                    ***out_record_ids,
                                                   size_t                    *out_count)
{

    if (!db_handle || !out_record_ids || !out_count)
    {
        LOG_ERROR("agentos_raw_metadata_db_query_time: NULL parameter (db_handle=%p, out_record_ids=%p, out_count=%p)",
                  (void*)db_handle, (void*)out_record_ids, (void*)out_count);
        return AGENTOS_EINVAL;
    }

    agentos_mutex_lock(db_handle->lock);

    const char   *sql  = "SELECT record_id FROM raw_metadata WHERE timestamp BETWEEN ? AND ? ORDER BY timestamp;";
    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentos_raw_metadata_db_query_time: sqlite3_prepare_v2 failed (rc=%d, err=%s)",
                  rc, sqlite3_errmsg(db_handle->db));
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_EIO;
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
            char **new_ids = (char **) AGENTOS_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                LOG_ERROR("agentos_raw_metadata_db_query_time: realloc failed (capacity=%zu)", capacity);
                for (size_t i = 0; i < count; i++)
                    AGENTOS_FREE(ids[i]);
                AGENTOS_FREE(ids);
                sqlite3_finalize(stmt);
                agentos_mutex_unlock(db_handle->lock);
                return AGENTOS_ENOMEM;
            }
            ids = new_ids;
        }
        const unsigned char *text   = sqlite3_column_text(stmt, 0);
        char                *copied = AGENTOS_STRDUP((const char *) text);
        if (!copied)
        {
            LOG_ERROR("agentos_raw_metadata_db_query_time: STRDUP failed for record id");
            for (size_t j = 0; j < count; j++)
                AGENTOS_FREE(ids[j]);
            AGENTOS_FREE(ids);
            sqlite3_finalize(stmt);
            agentos_mutex_unlock(db_handle->lock);
            return AGENTOS_ENOMEM;
        }
        ids[count++] = copied;
    }

    sqlite3_finalize(stmt);
    agentos_mutex_unlock(db_handle->lock);

    *out_record_ids = ids;
    *out_count      = count;
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_raw_metadata_db_query(agentos_raw_metadata_db_t *db_handle,
                                              const char                *record_id,
                                              agentos_raw_metadata_t   **out_meta)
{

    if (!db_handle || !record_id || !out_meta)
    {
        LOG_ERROR("agentos_raw_metadata_db_query: NULL parameter (db_handle=%p, record_id=%p, out_meta=%p)",
                  (void*)db_handle, (const void*)record_id, (void*)out_meta);
        return AGENTOS_EINVAL;
    }

    *out_meta = NULL;

    agentos_mutex_lock(db_handle->lock);

    const char *sql = "SELECT record_id, timestamp, source, content_type, "
                      "created_ns, modified_ns, last_access, data_size, "
                      "data_len, access_count, importance, trace_id, tags_json "
                      "FROM raw_metadata WHERE record_id=?;";

    sqlite3_stmt *stmt = NULL;
    int           rc   = sqlite3_prepare_v2(db_handle->db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK)
    {
        LOG_ERROR("agentos_raw_metadata_db_query: sqlite3_prepare_v2 failed (record_id=%s, rc=%d, err=%s)",
                  record_id, rc, sqlite3_errmsg(db_handle->db));
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_EIO;
    }

    sqlite3_bind_text(stmt, 1, record_id, -1, SQLITE_TRANSIENT);

    if (sqlite3_step(stmt) != SQLITE_ROW)
    {
        LOG_WARN("agentos_raw_metadata_db_query: record not found (record_id=%s)", record_id);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOENT;
    }

    agentos_raw_metadata_t *meta = (agentos_raw_metadata_t *) AGENTOS_CALLOC(1, sizeof(agentos_raw_metadata_t));
    if (!meta)
    {
        LOG_ERROR("agentos_raw_metadata_db_query: allocation failed for meta (record_id=%s)", record_id);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOMEM;
    }

    meta->record_id    = AGENTOS_STRDUP((const char *) sqlite3_column_text(stmt, 0));
    meta->timestamp    = (uint64_t) sqlite3_column_int64(stmt, 1);
    meta->source       = AGENTOS_STRDUP(
        sqlite3_column_text(stmt, 2) ? (const char *) sqlite3_column_text(stmt, 2) : "");
    meta->content_type = AGENTOS_STRDUP(
        sqlite3_column_text(stmt, 3) ? (const char *) sqlite3_column_text(stmt, 3) : "");
    meta->created_ns   = (uint64_t) sqlite3_column_int64(stmt, 4);
    meta->modified_ns  = (uint64_t) sqlite3_column_int64(stmt, 5);
    meta->last_access  = (uint64_t) sqlite3_column_int64(stmt, 6);
    meta->data_size    = (size_t) sqlite3_column_int64(stmt, 7);
    meta->data_len     = (size_t) sqlite3_column_int64(stmt, 8);
    meta->access_count = (uint32_t) sqlite3_column_int(stmt, 9);
    meta->importance   = sqlite3_column_double(stmt, 10);
    meta->trace_id     = AGENTOS_STRDUP(
        sqlite3_column_text(stmt, 11) ? (const char *) sqlite3_column_text(stmt, 11) : "");
    meta->tags_json    = AGENTOS_STRDUP(
        sqlite3_column_text(stmt, 12) ? (const char *) sqlite3_column_text(stmt, 12) : "");

    if (!meta->record_id || !meta->source || !meta->content_type || !meta->trace_id || !meta->tags_json)
    {
        LOG_ERROR("agentos_raw_metadata_db_query: STRDUP failed for meta fields (record_id=%s)", record_id);
        agentos_raw_metadata_free(meta);
        sqlite3_finalize(stmt);
        agentos_mutex_unlock(db_handle->lock);
        return AGENTOS_ENOMEM;
    }

    sqlite3_finalize(stmt);
    agentos_mutex_unlock(db_handle->lock);
    *out_meta = meta;
    return AGENTOS_SUCCESS;
}

void agentos_raw_metadata_free(agentos_raw_metadata_t *meta)
{
    if (!meta)
        return;

    if (meta->record_id)
        AGENTOS_FREE(meta->record_id);
    if (meta->source)
        AGENTOS_FREE(meta->source);
    if (meta->content_type)
        AGENTOS_FREE(meta->content_type);
    if (meta->trace_id)
        AGENTOS_FREE(meta->trace_id);
    if (meta->tags_json)
        AGENTOS_FREE(meta->tags_json);
    if (meta->tags)
    {
        for (size_t i = 0; i < meta->tag_count; i++)
        {
            if (meta->tags[i])
                AGENTOS_FREE(meta->tags[i]);
        }
        AGENTOS_FREE(meta->tags);
    }

    AGENTOS_FREE(meta);
}
