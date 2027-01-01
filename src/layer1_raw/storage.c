/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file storage.c
 * @brief L1 原始卷：单条记录的写入、读取、软删除与物理清除
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.68：原 714 行单文件按职责拆为三单元。本单元保留数据面单条记录
 * 操作：write（含 fflush+fsync 耐久性与 tombstone 复活语义）、read、
 * delete（软删）、is_deleted（墓碑查询）、purge（物理清除）。
 * 实例生命周期与路径辅助见 storage_path.c，批量枚举与刷盘见
 * storage_scan.c。对外契约 include/layer1_raw.h 零改动。
 */

#include "storage_internal.h"

airy_err_t airy_mr_l1_write(airy_mr_l1_t *l1, const char *id, const void *data, size_t len)
{
    if (!l1 || !id || !data)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: NULL parameter (l1=%p, id=%p, data=%p)", (void*)l1, (void*)id, (void*)data);
        return AIRY_EINVAL;
    }
    if (!l1s_safe_id(id))
    {
        AIRY_LOG_WARN("airy_mr_l1_write: unsafe path component id=%s", id);
        return AIRY_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    FILE *fp = fopen(filepath, "wb");
    if (!fp)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: failed to open file for writing (path=%s, id=%s)", filepath, id);
        return AIRY_EIO;
    }

    size_t written = fwrite(data, 1, len, fp);
    if (written != len)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: incomplete write (id=%s, expected=%zu, written=%zu)", id, len, written);
        fclose(fp);
        return AIRY_EIO;
    }

    /* === C4 FIX: fflush + fsync 确保数据落盘，满足 ACC-DT10 耐久性要求 ===
     * fflush 将 C 库缓冲刷入内核，fsync 将内核页缓存强制写回物理存储介质。
     * 两者任一失败均视为写入失败（EIO），杜绝"写成功但崩溃后丢失"的伪成功。 */
    if (fflush(fp) != 0)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: fflush failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        fclose(fp);
        return AIRY_EIO;
    }

    int fd = fileno(fp);
    if (fd < 0)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: fileno failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        fclose(fp);
        return AIRY_EIO;
    }

#ifdef _WIN32
    int sync_rc = _commit(fd);
#else
    int sync_rc = fsync(fd);
#endif
    fclose(fp);

    if (sync_rc != 0)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write: fsync/_commit failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        return AIRY_EIO;
    }

    /* === C3 配套: 写入新版本时清除可能遗留的旧 tombstone，确保"写入即复活"语义 ===
     * 若该 id 此前被软删除（.tombstone 存在），新写入的 .dat 已成为有效记录，
     * 此时 is_deleted 必须返回"未删除"，故清除 tombstone（不存在时 remove 静默失败）。 */
    char tombstone_path[512];
    snprintf(tombstone_path, sizeof(tombstone_path), "%s/%s.tombstone", l1->inner->storage_path, id);
    (void) remove(tombstone_path);

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_l1_read(airy_mr_l1_t *l1, const char *id, void **out_data, size_t *out_len)
{
    if (!l1 || !id || !out_data)
    {
        AIRY_LOG_ERROR("airy_mr_l1_read: NULL parameter (l1=%p, id=%p, out_data=%p)", (void*)l1, (void*)id, (void*)out_data);
        return AIRY_EINVAL;
    }
    if (!l1s_safe_id(id))
    {
        AIRY_LOG_WARN("airy_mr_l1_read: unsafe path component id=%s", id);
        return AIRY_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    FILE *fp = fopen(filepath, "rb");
    if (!fp)
    {
        AIRY_LOG_ERROR("airy_mr_l1_read: failed to open file for reading (path=%s, id=%s)", filepath, id);
        return AIRY_ENOENT;
    }

    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (len <= 0)
    {
        fclose(fp);
        if (len < 0)
            AIRY_LOG_ERROR("airy_mr_l1_read: ftell failed (id=%s, path=%s)", id, filepath);
        else
            AIRY_LOG_WARN("airy_mr_l1_read: empty file (id=%s, path=%s)", id, filepath);
        return len < 0 ? AIRY_EIO : AIRY_ENOENT;
    }

    /* 分配 len+1 并追加 NUL 终止符：L1 内容是文本记忆，多数调用方按
     * C 字符串处理（strlen/strstr/embedder 等）。契约见 layer1_raw.h。 */
    void *data = AIRY_MALLOC((size_t) len + 1);
    if (!data)
    {
        AIRY_LOG_ERROR("airy_mr_l1_read: allocation failed (id=%s, size=%ld)", id, len);
        fclose(fp);
        return AIRY_ENOMEM;
    }

    size_t read_len = fread(data, 1, len, fp);
    fclose(fp);

    if (read_len != (size_t) len)
    {
        AIRY_LOG_ERROR("airy_mr_l1_read: incomplete read (id=%s, expected=%ld, actual=%zu)", id, len, read_len);
        AIRY_FREE(data);
        return AIRY_EIO;
    }
    ((char *) data)[len] = '\0';

    *out_data = data;
    if (out_len)
        *out_len = len;

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_l1_delete(airy_mr_l1_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        AIRY_LOG_ERROR("airy_mr_l1_delete: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AIRY_EINVAL;
    }
    if (!l1s_safe_id(id))
    {
        AIRY_LOG_WARN("airy_mr_l1_delete: unsafe path component id=%s", id);
        return AIRY_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    char tombstone[512];
    snprintf(tombstone, sizeof(tombstone), "%s/%s.tombstone", l1->inner->storage_path, id);

    /* === C3 FIX: 软删除（tombstone），rename .dat → .tombstone（ACC-DT09）===
     * 保留原始数据以支持归档/审计/恢复；read 与 list_ids 自然适配
     *（.dat 不存在 → read 返回 ENOENT；list_ids 仅过滤 .dat 后缀）。
     * 幂等：若 .tombstone 已存在则再次 delete 返回 SUCCESS。 */
    if (rename(filepath, tombstone) == 0)
    {
        return AIRY_SUCCESS;
    }

    int saved_errno = errno;
    /* rename 失败：若 tombstone 已存在则视为幂等成功；否则记录不存在 */
    struct stat st;
    if (stat(tombstone, &st) == 0)
    {
        return AIRY_SUCCESS;
    }

    AIRY_LOG_ERROR("airy_mr_l1_delete: failed to tombstone record (id=%s, path=%s, errno=%d)", id, filepath,
              saved_errno);
    return AIRY_ENOENT;
}

airy_err_t airy_mr_l1_is_deleted(airy_mr_l1_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        AIRY_LOG_ERROR("airy_mr_l1_is_deleted: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AIRY_EINVAL;
    }
    if (!l1s_safe_id(id))
    {
        AIRY_LOG_WARN("airy_mr_l1_is_deleted: unsafe path component id=%s", id);
        return AIRY_EINVAL;
    }

    char tombstone[512];
    snprintf(tombstone, sizeof(tombstone), "%s/%s.tombstone", l1->inner->storage_path, id);

    struct stat st;
    if (stat(tombstone, &st) == 0)
    {
        return AIRY_SUCCESS; /* 已软删除 */
    }
    return AIRY_ENOENT; /* 未删除（或从未存在） */
}

airy_err_t airy_mr_l1_purge(airy_mr_l1_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        AIRY_LOG_ERROR("airy_mr_l1_purge: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AIRY_EINVAL;
    }
    if (!l1s_safe_id(id))
    {
        AIRY_LOG_WARN("airy_mr_l1_purge: unsafe path component id=%s", id);
        return AIRY_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    char tombstone[512];
    snprintf(tombstone, sizeof(tombstone), "%s/%s.tombstone", l1->inner->storage_path, id);

    /* === C3 配套: 物理清除 .dat 与 .tombstone，释放磁盘空间（供 archive.c 使用）=== */
    int removed_any = 0;
    if (remove(filepath) == 0)
        removed_any = 1;
    if (remove(tombstone) == 0)
        removed_any = 1;

    if (!removed_any)
    {
        AIRY_LOG_WARN("airy_mr_l1_purge: no file removed (id=%s, path=%s)", id, filepath);
        return AIRY_ENOENT;
    }
    return AIRY_SUCCESS;
}

