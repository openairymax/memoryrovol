/**
 * @file graph_store.c
 * @brief L3 知识图谱 sqlite 持久化：启动回放、实体与关系增量落盘
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "graph_internal.h"
#include "license.h"
#include "logger.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <sqlite3.h>
#include <string.h>

static sqlite3 *kg_db_open(const char *path)
{
    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK)
    {
        if (db)
            sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 2000);
    const char *schema =
        "CREATE TABLE IF NOT EXISTS kg_entities(id TEXT PRIMARY KEY);"
        "CREATE TABLE IF NOT EXISTS kg_relations(from_id TEXT, to_id TEXT, type INTEGER,"
        "weight REAL, PRIMARY KEY(from_id, to_id, type));";
    char *err = NULL;
    if (sqlite3_exec(db, schema, NULL, NULL, &err) != SQLITE_OK)
    {
        AIRY_LOG_WARN("L3 graph store schema failed: %s", err ? err : "unknown");
        sqlite3_free(err);
        sqlite3_close(db);
        return NULL;
    }
    return db;
}

static int kg_load_entities(sqlite3 *db, airy_mr_kg_t *kg)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id FROM kg_entities ORDER BY rowid", -1, &st, NULL) != SQLITE_OK)
        return -1;
    while (sqlite3_step(st) == SQLITE_ROW)
    {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        if (id && *id)
            (void)airy_mr_kg_add_entity(kg, id);
    }
    sqlite3_finalize(st);
    return 0;
}

static int kg_load_relations(sqlite3 *db, airy_mr_kg_t *kg)
{
    sqlite3_stmt *st = NULL;
    const char   *sql = "SELECT from_id, to_id, type, weight FROM kg_relations";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return -1;
    while (sqlite3_step(st) == SQLITE_ROW)
    {
        const char *from = (const char *)sqlite3_column_text(st, 0);
        const char *to   = (const char *)sqlite3_column_text(st, 1);
        int         type = sqlite3_column_int(st, 2);
        double      w    = sqlite3_column_double(st, 3);
        if (from && *from && to && *to && w >= 0.0 && w <= 1.0)
            (void)airy_mr_kg_add_relation(kg, from, to, (airy_mr_relation_type_t)type, (float)w);
    }
    sqlite3_finalize(st);
    return 0;
}

airy_err_t airy_mr_kg_bind_store(airy_mr_kg_t *kg, const char *path)
{
    if (!kg || !path || !*path)
        return AIRY_EINVAL;
    char *dup = AIRY_STRDUP(path);
    if (!dup)
        return AIRY_ENOMEM;
    AIRY_FREE(kg->store_path);
    kg->store_path  = dup;
    kg->store_ready = 0;

    sqlite3 *db = kg_db_open(path);
    if (!db)
    {
        AIRY_LOG_WARN("L3 graph store unavailable, keep in-memory: %s", path);
        return AIRY_SUCCESS;
    }
    int ok = kg_load_entities(db, kg);
    if (ok == 0)
        ok = kg_load_relations(db, kg);
    sqlite3_close(db);
    if (ok != 0)
    {
        AIRY_LOG_WARN("L3 graph snapshot corrupt, keep in-memory: %s", path);
        return AIRY_SUCCESS;
    }
    kg->store_ready = 1;
    return AIRY_SUCCESS;
}

void kg_store_entity(airy_mr_kg_t *kg, const char *id)
{
    if (!kg || !kg->store_ready || !kg->store_path || !id || !*id)
        return;
    sqlite3 *db = kg_db_open(kg->store_path);
    if (!db)
        return;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO kg_entities(id) VALUES(?1)", -1, &st, NULL) ==
        SQLITE_OK)
    {
        sqlite3_bind_text(st, 1, id, -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(st);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
}

void kg_store_relation(airy_mr_kg_t *kg, const char *from_id, const char *to_id,
                       airy_mr_relation_type_t type, float weight)
{
    if (!kg || !kg->store_ready || !kg->store_path || !from_id || !to_id)
        return;
    sqlite3 *db = kg_db_open(kg->store_path);
    if (!db)
        return;
    sqlite3_stmt *st = NULL;
    const char   *sql = "INSERT OR REPLACE INTO kg_relations(from_id, to_id, type, weight)"
                        " VALUES(?1, ?2, ?3, ?4)";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK)
    {
        sqlite3_bind_text(st, 1, from_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, to_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 3, (int)type);
        sqlite3_bind_double(st, 4, (double)weight);
        (void)sqlite3_step(st);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
}
