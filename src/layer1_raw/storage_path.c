/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/**
 * @file storage_path.c
 * @brief L1 原始卷：路径校验、目录创建与实例生命周期
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.68：自 storage.c 拆出。承载 id 的路径分量校验、逐级建目录、
 * 实例创建/销毁与存储路径查询。两个原静态辅助函数改为跨单元入口
 * l1s_safe_id / l1s_mkdirs（≤15 字节），函数体逐行搬运。
 */

#include "storage_internal.h"

int l1s_safe_id(const char *id)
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
airy_err_t l1s_mkdirs(const char *path)
{
    if (!path || !*path)
        return AIRY_EINVAL;

    char    tmp[512];
    size_t  len = strlen(path);
    if (len >= sizeof(tmp))
    {
        AIRY_LOG_ERROR("l1s_mkdirs: path too long (len=%zu)", len);
        return AIRY_ENAMETOOLONG;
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
        AIRY_LOG_ERROR("l1s_mkdirs: mkdir failed (path=%s, errno=%d)", tmp, errno);
        return AIRY_EIO;
    }
    if (!S_ISDIR(st.st_mode))
    {
        AIRY_LOG_ERROR("l1s_mkdirs: path exists but not a directory (path=%s)", tmp);
        return AIRY_ENOTDIR;
    }
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_l1_create_async(const char            *path,
                                                uint32_t               queue_size,
                                                uint32_t               workers,
                                                airy_mr_l1_t **out)
{
    if (!out)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_async: out is NULL");
        return AIRY_EINVAL;
    }

    airy_mr_l1_t *l1 = (airy_mr_l1_t *) AIRY_CALLOC(1, sizeof(airy_mr_l1_t));
    if (!l1)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_async: failed to allocate l1 (path=%s)", path ? path : "(null)");
        return AIRY_ENOMEM;
    }

    l1->inner = (airy_mr_l1_inner_t *) AIRY_CALLOC(1, sizeof(airy_mr_l1_inner_t));
    if (!l1->inner)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_async: failed to allocate inner (path=%s)", path ? path : "(null)");
        AIRY_FREE(l1);
        return AIRY_ENOMEM;
    }

    if (path && *path)
    {
        snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path), "%s", path);
        /* === C8 配套 FIX: 提供路径时递归创建目录（修复此前仅 snprintf 不 mkdir 的潜在缺陷）===
         * 此前 path 非空时仅记录路径而不创建目录，导致后续 write 在目录缺失时失败。
         * 现递归 mkdir 确保 storage_path 可用，并为同域 metadata.db 提供父目录。 */
        airy_err_t dir_err = l1s_mkdirs(l1->inner->storage_path);
        if (dir_err != AIRY_SUCCESS)
        {
            AIRY_LOG_ERROR("airy_mr_l1_create_async: l1s_mkdirs failed (path=%s, err=%d)", path,
                      dir_err);
            AIRY_FREE(l1->inner);
            AIRY_FREE(l1);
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
                     "%s/airy_mr_l1_test_%ld_%llu", tmpdir, pid, (unsigned long long)instance_id);
        }
#ifdef P_tmpdir
        else
        {
            snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path),
                     "%s/airy_mr_l1_test_%ld_%llu", P_tmpdir, pid, (unsigned long long)instance_id);
        }
#else
        else
        {
            snprintf(l1->inner->storage_path, sizeof(l1->inner->storage_path),
                     AIRY_TMP_DIR "/airy_mr_l1_test_%ld_%llu", pid, (unsigned long long)instance_id);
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

    airy_mr_mutex_init(&l1->inner->mutex);
    airy_cond_init(&l1->inner->cond);

    *out = l1;
    return AIRY_SUCCESS;
}

void airy_mr_l1_destroy(airy_mr_l1_t *l1)
{
    if (!l1)
        return;
    if (l1->inner)
    {
        l1->inner->shutdown = 1;
        airy_cond_broadcast(&l1->inner->cond);

        const char *path = l1->inner->storage_path;
        if (path && *path && strstr(path, "airy_mr_l1_test_") != NULL)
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

        airy_mr_mutex_destroy(&l1->inner->mutex);
        airy_cond_destroy(&l1->inner->cond);
        AIRY_FREE(l1->inner);
    }
    AIRY_FREE(l1);
}

const char *airy_mr_l1_get_storage_path(airy_mr_l1_t *l1)
{
    if (!l1 || !l1->inner)
        return NULL;
    return l1->inner->storage_path;
}
