/**
 * @file index_store.c
 * @brief L2 HNSW 索引持久化：按目录落盘并在创建时重放有效向量。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * index_path 此前只保存在句柄里，重启后图结构全部丢失。这里以单文件
 * 快照保存维度、参数与未删除节点的 id/向量；加载走统一 l2h_add 重建，
 * 不复制第二份构图逻辑。快照损坏或参数不匹配时记录告警并按空索引启动，
 * 避免启动崩溃；写入采用临时文件加改名，防止半写文件覆盖旧快照。
 */

#include "index_internal.h"

#include <stdio.h>
#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define L2_STORE_MAGIC   "ARYHNSW1"
#define L2_STORE_VERSION 1u
#define L2_STORE_ID_MAX  4096u
#define L2_STORE_NODES_MAX 200000u
#define L2_STORE_PATH_MAX 512u

typedef struct {
    char     magic[8];
    uint32_t version;
    uint32_t dimension;
    uint32_t m;
    uint32_t count;
} l2_store_hdr_t;

static int store_path(const char *dir, const char *file, char *out, size_t cap)
{
    int n;

    if (!dir || !dir[0] || !out || cap == 0)
        return -1;
    n = snprintf(out, cap, "%s/%s", dir, file);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

airy_err_t l2h_save(hnsw_index_t *index, const char *dir)
{
    char path[L2_STORE_PATH_MAX];
    char tmp[L2_STORE_PATH_MAX + 8];
    l2_store_hdr_t hdr;
    FILE *f;
    size_t active = 0;

    if (!index || !dir || !dir[0])
        return AIRY_SUCCESS;
    if (store_path(dir, "hnsw.idx", path, sizeof(path)) != 0 ||
        store_path(dir, "hnsw.idx.tmp", tmp, sizeof(tmp)) != 0)
        return AIRY_EINVAL;
#if defined(_WIN32)
    (void)_mkdir(dir);
#else
    (void)mkdir(dir, 0700);
#endif

    airy_mr_mutex_lock(&index->mutex);
    for (size_t i = 0; i < index->node_count; i++) {
        if (index->nodes[i] && !index->nodes[i]->deleted)
            active++;
    }
    if (active > L2_STORE_NODES_MAX) {
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_EINVAL;
    }
    AIRY_MEMSET(&hdr, 0, sizeof(hdr));
    AIRY_MEMCPY(hdr.magic, L2_STORE_MAGIC, 8);
    hdr.version = L2_STORE_VERSION;
    hdr.dimension = index->dimension;
    hdr.m = index->m;
    hdr.count = (uint32_t)active;

    f = fopen(tmp, "wb");
    if (!f) {
        airy_mr_mutex_unlock(&index->mutex);
        AIRY_LOG_WARN("l2h_save: cannot open '%s'", tmp);
        return AIRY_EIO;
    }
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1) {
        fclose(f);
        remove(tmp);
        airy_mr_mutex_unlock(&index->mutex);
        return AIRY_EIO;
    }
    for (size_t i = 0; i < index->node_count; i++) {
        hnsw_node_t *node = index->nodes[i];
        uint32_t id_len;
        if (!node || node->deleted)
            continue;
        id_len = (uint32_t)strlen(node->id);
        if (id_len == 0 || id_len > L2_STORE_ID_MAX ||
            fwrite(&id_len, sizeof(id_len), 1, f) != 1 ||
            fwrite(node->id, 1, id_len, f) != id_len ||
            fwrite(node->vector, sizeof(float), index->dimension, f) != index->dimension) {
            fclose(f);
            remove(tmp);
            airy_mr_mutex_unlock(&index->mutex);
            return AIRY_EIO;
        }
    }
    airy_mr_mutex_unlock(&index->mutex);
    int flush_rc = fflush(f);
    int fd = fileno(f);
    int sync_rc = -1;
    if (flush_rc == 0 && fd >= 0) {
#if defined(_WIN32)
        sync_rc = _commit(fd);
#else
        sync_rc = fsync(fd);
#endif
    }
    int close_rc = fclose(f);
    if (flush_rc != 0 || sync_rc != 0 || close_rc != 0) {
        remove(tmp);
        return AIRY_EIO;
    }
#if defined(_WIN32)
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp);
        return AIRY_EIO;
    }
#else
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return AIRY_EIO;
    }
#endif
    return AIRY_SUCCESS;
}

airy_err_t l2h_load(hnsw_index_t *index, const char *dir)
{
    char path[L2_STORE_PATH_MAX];
    l2_store_hdr_t hdr;
    FILE *f;

    if (!index || !dir || !dir[0])
        return AIRY_SUCCESS;
    if (store_path(dir, "hnsw.idx", path, sizeof(path)) != 0)
        return AIRY_EINVAL;
    f = fopen(path, "rb");
    if (!f)
        return AIRY_ENOENT;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        memcmp(hdr.magic, L2_STORE_MAGIC, 8) != 0 ||
        hdr.version != L2_STORE_VERSION ||
        hdr.dimension != index->dimension ||
        hdr.m != index->m ||
        hdr.count > L2_STORE_NODES_MAX) {
        fclose(f);
        AIRY_LOG_WARN("l2h_load: invalid or mismatched index snapshot '%s'", path);
        return AIRY_EINVAL;
    }
    for (uint32_t i = 0; i < hdr.count; i++) {
        uint32_t id_len = 0;
        char id[L2_STORE_ID_MAX + 1];
        float *vec = (float *)AIRY_MALLOC(sizeof(float) * index->dimension);
        airy_err_t rc;
        if (!vec) {
            fclose(f);
            return AIRY_ENOMEM;
        }
        if (fread(&id_len, sizeof(id_len), 1, f) != 1 ||
            id_len == 0 || id_len > L2_STORE_ID_MAX ||
            fread(id, 1, id_len, f) != id_len ||
            fread(vec, sizeof(float), index->dimension, f) != index->dimension) {
            AIRY_FREE(vec);
            fclose(f);
            AIRY_LOG_WARN("l2h_load: truncated index snapshot '%s'", path);
            return AIRY_EINVAL;
        }
        id[id_len] = '\0';
        rc = l2h_add(index, id, vec);
        AIRY_FREE(vec);
        if (rc != AIRY_SUCCESS) {
            fclose(f);
            return rc;
        }
    }
    fclose(f);
    return AIRY_SUCCESS;
}
