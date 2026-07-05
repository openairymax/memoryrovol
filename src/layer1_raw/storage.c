/**
 * @file layer1_raw.c
 * @brief L1 原始卷实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/layer1_raw.h"
#include "logger.h"
#include "memory_compat.h"
#include "platform.h"
#include "string_compat.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <direct.h>
    #include <io.h>
    #include <process.h>
    #include <sys/stat.h>
    #define mkdir(path) _mkdir(path)
    #define getpid _getpid
#else
    #include <sys/stat.h>
    #include <unistd.h>
#endif

#define DEFAULT_QUEUE_SIZE 1024
#define DEFAULT_WORKERS 4

static int is_path_component_safe(const char *id)
{
    if (!id || !*id)
        return 0;
    for (const char *p = id; *p; p++)
    {
        if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' ||
            *p == '|')
        {
            return 0;
        }
    }
    if (strstr(id, "..") != NULL)
        return 0;
    return 1;
}

/**
 * @brief 递归创建目录（C8 配套：修复 create_async 提供路径时不创建目录的潜在缺陷）
 *
 * 逐级 mkdir 各层级，EEXIST 静默忽略；最终 stat 验证目录确实存在。
 * 支持 POSIX 与 Windows（含盘符前缀如 "C:/data/..."）。
 */
static agentrt_error_t ensure_dir_recursive(const char *path)
{
    if (!path || !*path)
        return AGENTRT_EINVAL;

    char    tmp[512];
    size_t  len = strlen(path);
    if (len >= sizeof(tmp))
    {
        LOG_ERROR("ensure_dir_recursive: path too long (len=%zu)", len);
        return AGENTRT_ENAMETOOLONG;
    }
    snprintf(tmp, sizeof(tmp), "%s", path);

    /* 去除尾部分隔符 */
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\'))
    {
        tmp[--len] = '\0';
    }

    /* 逐级创建：遇到分隔符临时截断并 mkdir 该层级（已存在静默忽略）*/
    for (char *p = tmp + 1; *p; p++)
    {
        if (*p == '/' || *p == '\\')
        {
            char save = *p;
            *p        = '\0';
#ifdef _WIN32
            _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            *p = save;
        }
    }

    /* 创建最终层级 */
#ifdef _WIN32
    _mkdir(tmp);
#else
    mkdir(tmp, 0755);
#endif

    /* 验证最终目录确实存在且为目录 */
    struct stat st;
    if (stat(tmp, &st) != 0)
    {
        LOG_ERROR("ensure_dir_recursive: mkdir failed (path=%s, errno=%d)", tmp, errno);
        return AGENTRT_EIO;
    }
    if (!S_ISDIR(st.st_mode))
    {
        LOG_ERROR("ensure_dir_recursive: path exists but not a directory (path=%s)", tmp);
        return AGENTRT_ENOTDIR;
    }
    return AGENTRT_SUCCESS;
}

/**
 * @brief L1 原始卷内部结构
 */
typedef struct agentrt_layer1_raw_inner
{
    char              storage_path[256];
    uint32_t          queue_size;
    uint32_t          async_workers;
    void             *queue;
    agentrt_mutex_t   mutex;
    agentrt_cond_t    cond;
    int               shutdown;
    agentrt_thread_t *workers;
} agentrt_layer1_raw_inner_t;

struct agentrt_layer1_raw
{
    agentrt_layer1_raw_inner_t *inner;
};

/**
 * @brief 队列条目
 */
typedef struct queue_entry
{
    char               *id;
    void               *data;
    size_t              len;
    struct queue_entry *next;
} queue_entry_t;

typedef struct async_queue
{
    queue_entry_t  *head;
    queue_entry_t  *tail;
    size_t          count;
    size_t          max_size;
    agentrt_mutex_t mutex;
    agentrt_cond_t  cond;
    int             shutdown;
} async_queue_t;

agentrt_error_t agentrt_layer1_raw_create_async(const char            *path,
                                                uint32_t               queue_size,
                                                uint32_t               workers,
                                                agentrt_layer1_raw_t **out)
{
    if (!out)
    {
        LOG_ERROR("agentrt_layer1_raw_create_async: out is NULL");
        return AGENTRT_EINVAL;
    }

    agentrt_layer1_raw_t *l1 = (agentrt_layer1_raw_t *) AGENTRT_CALLOC(1, sizeof(agentrt_layer1_raw_t));
    if (!l1)
    {
        LOG_ERROR("agentrt_layer1_raw_create_async: failed to allocate l1 (path=%s)", path ? path : "(null)");
        return AGENTRT_ENOMEM;
    }

    l1->inner = (agentrt_layer1_raw_inner_t *) AGENTRT_CALLOC(1, sizeof(agentrt_layer1_raw_inner_t));
    if (!l1->inner)
    {
        LOG_ERROR("agentrt_layer1_raw_create_async: failed to allocate inner (path=%s)", path ? path : "(null)");
        AGENTRT_FREE(l1);
        return AGENTRT_ENOMEM;
    }

    if (path && *path)
    {
        snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path), "%s", path);
        /* === C8 配套 FIX: 提供路径时递归创建目录（修复此前仅 snprintf 不 mkdir 的潜在缺陷）===
         * 此前 path 非空时仅记录路径而不创建目录，导致后续 write 在目录缺失时失败。
         * 现递归 mkdir 确保 storage_path 可用，并为同域 metadata.db 提供父目录。 */
        agentrt_error_t dir_err = ensure_dir_recursive(l1->inner->storage_path);
        if (dir_err != AGENTRT_SUCCESS)
        {
            LOG_ERROR("agentrt_layer1_raw_create_async: ensure_dir_recursive failed (path=%s, err=%d)", path,
                      dir_err);
            AGENTRT_FREE(l1->inner);
            AGENTRT_FREE(l1);
            return dir_err;
        }
    }
    else
    {
        /* === S17 FIX: 使用PID+原子计数器确保每次创建唯一的存储目录 === */
        static volatile uint64_t l1_instance_counter = 0;
        uint64_t instance_id = __atomic_add_fetch(&l1_instance_counter, 1, __ATOMIC_RELAXED);
        long     pid         = (long) getpid();

        const char *tmpdir = getenv("TMPDIR");
        if (tmpdir && *tmpdir)
        {
            snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path),
                     "%s/agentrt_l1_test_%ld_%llu", tmpdir, pid, (unsigned long long)instance_id);
        }
#ifdef P_tmpdir
        else
        {
            snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path),
                     "%s/agentrt_l1_test_%ld_%llu", P_tmpdir, pid, (unsigned long long)instance_id);
        }
#else
        else
        {
            snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path),
                     AGENTRT_TMP_DIR "/agentrt_l1_test_%ld_%llu", pid, (unsigned long long)instance_id);
        }
#endif

#ifdef _WIN32
        _mkdir(l1->inner->storage_path);
#else
        mkdir(l1->inner->storage_path, 0755);
#endif
    }

    l1->inner->queue_size    = queue_size > 0 ? queue_size : DEFAULT_QUEUE_SIZE;
    l1->inner->async_workers = workers > 0 ? workers : DEFAULT_WORKERS;
    l1->inner->shutdown      = 0;

    agentrt_mutex_init(&l1->inner->mutex);
    agentrt_cond_init(&l1->inner->cond);

    *out = l1;
    return AGENTRT_SUCCESS;
}

void agentrt_layer1_raw_destroy(agentrt_layer1_raw_t *l1)
{
    if (!l1)
        return;
    if (l1->inner)
    {
        l1->inner->shutdown = 1;
        agentrt_cond_broadcast(&l1->inner->cond);

        const char *path = l1->inner->storage_path;
        if (path && *path && strstr(path, "agentrt_l1_test_") != NULL)
        {
            DIR *dir = opendir(path);
            if (dir)
            {
                struct dirent *entry;
                while ((entry = readdir(dir)) != NULL)
                {
                    if (entry->d_name[0] == '.')
                        continue;
                    char fpath[600];
                    snprintf(fpath, sizeof(fpath), "%s/%s", path, entry->d_name);
                    unlink(fpath);
                }
                closedir(dir);
                rmdir(path);
            }
        }

        agentrt_mutex_destroy(&l1->inner->mutex);
        agentrt_cond_destroy(&l1->inner->cond);
        AGENTRT_FREE(l1->inner);
    }
    AGENTRT_FREE(l1);
}

const char *agentrt_layer1_raw_get_storage_path(agentrt_layer1_raw_t *l1)
{
    if (!l1 || !l1->inner)
        return NULL;
    return l1->inner->storage_path;
}

agentrt_error_t agentrt_layer1_raw_write(agentrt_layer1_raw_t *l1, const char *id, const void *data, size_t len)
{
    if (!l1 || !id || !data)
    {
        LOG_ERROR("agentrt_layer1_raw_write: NULL parameter (l1=%p, id=%p, data=%p)", (void*)l1, (void*)id, (void*)data);
        return AGENTRT_EINVAL;
    }
    if (!is_path_component_safe(id))
    {
        LOG_WARN("agentrt_layer1_raw_write: unsafe path component id=%s", id);
        return AGENTRT_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    FILE *fp = fopen(filepath, "wb");
    if (!fp)
    {
        LOG_ERROR("agentrt_layer1_raw_write: failed to open file for writing (path=%s, id=%s)", filepath, id);
        return AGENTRT_EIO;
    }

    size_t written = fwrite(data, 1, len, fp);
    if (written != len)
    {
        LOG_ERROR("agentrt_layer1_raw_write: incomplete write (id=%s, expected=%zu, written=%zu)", id, len, written);
        fclose(fp);
        return AGENTRT_EIO;
    }

    /* === C4 FIX: fflush + fsync 确保数据落盘，满足 ACC-DT10 耐久性要求 ===
     * fflush 将 C 库缓冲刷入内核，fsync 将内核页缓存强制写回物理存储介质。
     * 两者任一失败均视为写入失败（EIO），杜绝"写成功但崩溃后丢失"的伪成功。 */
    if (fflush(fp) != 0)
    {
        LOG_ERROR("agentrt_layer1_raw_write: fflush failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        fclose(fp);
        return AGENTRT_EIO;
    }

    int fd = fileno(fp);
    if (fd < 0)
    {
        LOG_ERROR("agentrt_layer1_raw_write: fileno failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        fclose(fp);
        return AGENTRT_EIO;
    }

#ifdef _WIN32
    int sync_rc = _commit(fd);
#else
    int sync_rc = fsync(fd);
#endif
    fclose(fp);

    if (sync_rc != 0)
    {
        LOG_ERROR("agentrt_layer1_raw_write: fsync/_commit failed (id=%s, path=%s, errno=%d)", id, filepath, errno);
        return AGENTRT_EIO;
    }

    /* === C3 配套: 写入新版本时清除可能遗留的旧 tombstone，确保"写入即复活"语义 ===
     * 若该 id 此前被软删除（.tombstone 存在），新写入的 .dat 已成为有效记录，
     * 此时 is_deleted 必须返回"未删除"，故清除 tombstone（不存在时 remove 静默失败）。 */
    char tombstone_path[512];
    snprintf(tombstone_path, sizeof(tombstone_path), "%s/%s.tombstone", l1->inner->storage_path, id);
    (void) remove(tombstone_path);

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer1_raw_read(agentrt_layer1_raw_t *l1, const char *id, void **out_data, size_t *out_len)
{
    if (!l1 || !id || !out_data)
    {
        LOG_ERROR("agentrt_layer1_raw_read: NULL parameter (l1=%p, id=%p, out_data=%p)", (void*)l1, (void*)id, (void*)out_data);
        return AGENTRT_EINVAL;
    }
    if (!is_path_component_safe(id))
    {
        LOG_WARN("agentrt_layer1_raw_read: unsafe path component id=%s", id);
        return AGENTRT_EINVAL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s.dat", l1->inner->storage_path, id);

    FILE *fp = fopen(filepath, "rb");
    if (!fp)
    {
        LOG_ERROR("agentrt_layer1_raw_read: failed to open file for reading (path=%s, id=%s)", filepath, id);
        return AGENTRT_ENOENT;
    }

    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (len <= 0)
    {
        fclose(fp);
        if (len < 0)
            LOG_ERROR("agentrt_layer1_raw_read: ftell failed (id=%s, path=%s)", id, filepath);
        else
            LOG_WARN("agentrt_layer1_raw_read: empty file (id=%s, path=%s)", id, filepath);
        return len < 0 ? AGENTRT_EIO : AGENTRT_ENOENT;
    }

    void *data = AGENTRT_MALLOC((size_t) len);
    if (!data)
    {
        LOG_ERROR("agentrt_layer1_raw_read: allocation failed (id=%s, size=%ld)", id, len);
        fclose(fp);
        return AGENTRT_ENOMEM;
    }

    size_t read_len = fread(data, 1, len, fp);
    fclose(fp);

    if (read_len != (size_t) len)
    {
        LOG_ERROR("agentrt_layer1_raw_read: incomplete read (id=%s, expected=%ld, actual=%zu)", id, len, read_len);
        AGENTRT_FREE(data);
        return AGENTRT_EIO;
    }

    *out_data = data;
    if (out_len)
        *out_len = len;

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer1_raw_delete(agentrt_layer1_raw_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        LOG_ERROR("agentrt_layer1_raw_delete: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AGENTRT_EINVAL;
    }
    if (!is_path_component_safe(id))
    {
        LOG_WARN("agentrt_layer1_raw_delete: unsafe path component id=%s", id);
        return AGENTRT_EINVAL;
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
        return AGENTRT_SUCCESS;
    }

    int saved_errno = errno;
    /* rename 失败：若 tombstone 已存在则视为幂等成功；否则记录不存在 */
    struct stat st;
    if (stat(tombstone, &st) == 0)
    {
        return AGENTRT_SUCCESS;
    }

    LOG_ERROR("agentrt_layer1_raw_delete: failed to tombstone record (id=%s, path=%s, errno=%d)", id, filepath,
              saved_errno);
    return AGENTRT_ENOENT;
}

agentrt_error_t agentrt_layer1_raw_is_deleted(agentrt_layer1_raw_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        LOG_ERROR("agentrt_layer1_raw_is_deleted: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AGENTRT_EINVAL;
    }
    if (!is_path_component_safe(id))
    {
        LOG_WARN("agentrt_layer1_raw_is_deleted: unsafe path component id=%s", id);
        return AGENTRT_EINVAL;
    }

    char tombstone[512];
    snprintf(tombstone, sizeof(tombstone), "%s/%s.tombstone", l1->inner->storage_path, id);

    struct stat st;
    if (stat(tombstone, &st) == 0)
    {
        return AGENTRT_SUCCESS; /* 已软删除 */
    }
    return AGENTRT_ENOENT; /* 未删除（或从未存在） */
}

agentrt_error_t agentrt_layer1_raw_purge(agentrt_layer1_raw_t *l1, const char *id)
{
    if (!l1 || !id)
    {
        LOG_ERROR("agentrt_layer1_raw_purge: NULL parameter (l1=%p, id=%p)", (void*)l1, (void*)id);
        return AGENTRT_EINVAL;
    }
    if (!is_path_component_safe(id))
    {
        LOG_WARN("agentrt_layer1_raw_purge: unsafe path component id=%s", id);
        return AGENTRT_EINVAL;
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
        LOG_WARN("agentrt_layer1_raw_purge: no file removed (id=%s, path=%s)", id, filepath);
        return AGENTRT_ENOENT;
    }
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer1_raw_list_ids(agentrt_layer1_raw_t *l1, char ***out_ids, size_t *out_count)
{
    if (!l1 || !out_ids || !out_count)
    {
        LOG_ERROR("agentrt_layer1_raw_list_ids: NULL parameter (l1=%p, out_ids=%p, out_count=%p)", (void*)l1, (void*)out_ids, (void*)out_count);
        return AGENTRT_EINVAL;
    }

    *out_ids   = NULL;
    *out_count = 0;

    const char *path = l1->inner->storage_path;
    if (!path || !*path)
        return AGENTRT_SUCCESS;

#ifndef _WIN32
    DIR *dir = opendir(path);
    if (!dir)
    {
        LOG_WARN("agentrt_layer1_raw_list_ids: failed to open directory (path=%s)", path);
        return AGENTRT_SUCCESS;
    }

    size_t capacity = 32;
    size_t count    = 0;
    if (capacity > SIZE_MAX / sizeof(char *)) {
        LOG_ERROR("agentrt_layer1_raw_list_ids: capacity overflow (capacity=%zu)", capacity);
        closedir(dir);
        return AGENTRT_EOVERFLOW;
    }
    char **ids      = (char **) AGENTRT_MALLOC(capacity * sizeof(char *));
    if (!ids)
    {
        LOG_ERROR("agentrt_layer1_raw_list_ids: failed to allocate id array (capacity=%zu)", capacity);
        closedir(dir);
        return AGENTRT_ENOMEM;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        const char *name     = entry->d_name;
        size_t      name_len = strlen(name);
        if (name_len < 5)
            continue;
        if (strcmp(name + name_len - 4, ".dat") != 0)
            continue;

        char *id = (char *) AGENTRT_MALLOC(name_len - 3);
        if (!id)
        {
            LOG_WARN("agentrt_layer1_raw_list_ids: failed to allocate id string (name=%s)", name);
            continue;
        }
        AGENTRT_MEMCPY_SAFE(id, name, name_len - 4, name_len - 3);
        id[name_len - 4] = '\0';

        if (!is_path_component_safe(id))
        {
            AGENTRT_FREE(id);
            continue;
        }

        if (count >= capacity)
        {
            capacity *= 2;
            char **new_ids = (char **) AGENTRT_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                LOG_WARN("agentrt_layer1_raw_list_ids: realloc failed (capacity=%zu)", capacity);
                AGENTRT_FREE(id);
                break;
            }
            ids = new_ids;
        }
        ids[count++] = id;
    }

    closedir(dir);
    *out_ids   = ids;
    *out_count = count;
#else
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s\\*.dat", path);
    WIN32_FIND_DATAA find_data;
    HANDLE           hFind = FindFirstFileA(pattern, &find_data);
    if (hFind == INVALID_HANDLE_VALUE)
        return AGENTRT_SUCCESS;

    size_t capacity = 32;
    size_t count    = 0;
    char **ids = NULL;
    SAFE_MALLOC_ARRAY(ids, capacity, sizeof(char *));

    do
    {
        const char *name     = find_data.cFileName;
        size_t      name_len = strlen(name);
        if (name_len < 5)
            continue;

        char *id = (char *) AGENTRT_MALLOC(name_len - 3);
        if (!id)
        {
            LOG_WARN("agentrt_layer1_raw_list_ids: failed to allocate id string (name=%s)", name);
            continue;
        }
        AGENTRT_MEMCPY_SAFE(id, name, name_len - 4, name_len - 3);
        id[name_len - 4] = '\0';

        if (!is_path_component_safe(id))
        {
            AGENTRT_FREE(id);
            continue;
        }

        if (count >= capacity)
        {
            capacity *= 2;
            char **new_ids = (char **) AGENTRT_REALLOC(ids, capacity * sizeof(char *));
            if (!new_ids)
            {
                LOG_WARN("agentrt_layer1_raw_list_ids: realloc failed (capacity=%zu)", capacity);
                AGENTRT_FREE(id);
                break;
            }
            ids = new_ids;
        }
        ids[count++] = id;
    } while (FindNextFileA(hFind, &find_data));

    FindClose(hFind);
    *out_ids   = ids;
    *out_count = count;
#endif

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_layer1_raw_flush(agentrt_layer1_raw_t *l1, uint32_t timeout_ms)
{
    if (!l1)
    {
        LOG_ERROR("agentrt_layer1_raw_flush: l1 is NULL");
        return AGENTRT_EINVAL;
    }

    agentrt_mutex_lock(&l1->inner->mutex);

    if (l1->inner->queue)
    {
        async_queue_t *q        = (async_queue_t *) l1->inner->queue;
        uint64_t       deadline = 0;
        if (timeout_ms > 0)
        {
            deadline = agentrt_time_ms() + timeout_ms;
        }

        while (q->count > 0)
        {
            if (timeout_ms > 0)
            {
                uint64_t now = agentrt_time_ms();
                if (now >= deadline)
                {
                    LOG_WARN("agentrt_layer1_raw_flush: timed out (timeout_ms=%u, remaining=%zu)", timeout_ms, q->count);
                    agentrt_mutex_unlock(&l1->inner->mutex);
                    return AGENTRT_ETIMEDOUT;
                }
            }
            agentrt_mutex_unlock(&l1->inner->mutex);
            struct timespec wait_ts = {.tv_sec = 0, .tv_nsec = 10000000L};
            nanosleep(&wait_ts, NULL);
            agentrt_mutex_lock(&l1->inner->mutex);
        }
    }

    agentrt_mutex_unlock(&l1->inner->mutex);
    return AGENTRT_SUCCESS;
}

void agentrt_free_string_array(char **arr, size_t count)
{
    if (!arr)
        return;
    for (size_t i = 0; i < count; i++)
    {
        if (arr[i])
            AGENTRT_FREE(arr[i]);
    }
    AGENTRT_FREE(arr);
}
