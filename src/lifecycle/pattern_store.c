/**
 * @file pattern_store.c
 * @brief L4 规则快照存取：evolve 产出的规则按目录落盘，句柄重建时回放。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * pattern_storage_path 此前只停留在配置结构体里：规则只在进程内 l4_rules
 * 数组存活，重启即丢。这里以单文件快照保存规则文本，写入采用临时文件
 * 改名避免半写覆盖旧快照；快照损坏或版本不符时告警并按空规则集启动。
 */

#include "memoryrovol_internal.h"

#ifndef MEMORYROVOL_OSS

#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define MR_PAT_MAGIC    "AIRYL4R1"
#define MR_PAT_VERSION  1u
#define MR_PAT_FILE     "rules.db"
#define MR_PAT_RULE_MAX 4096u
#define MR_PAT_PATH_MAX 512u

typedef struct
{
    char     magic[8];
    uint32_t version;
    uint32_t count;
} mr_pat_hdr_t;

static int mr_pat_file(const char *dir, const char *name, char *out, size_t cap)
{
    int n;

    if (!dir || !dir[0] || !out || cap == 0)
        return -1;
    n = snprintf(out, cap, "%s/%s", dir, name);
    return (n > 0 && (size_t) n < cap) ? 0 : -1;
}

static int mr_pat_mkdir(const char *dir)
{
    if (!dir || !dir[0])
        return -1;
#ifdef _WIN32
    if (_mkdir(dir) == 0)
        return 0;
#else
    if (mkdir(dir, 0700) == 0)
        return 0;
#endif
    return (errno == EEXIST) ? 0 : -1;
}

char *mr_pat_path(const char *cfg_path, airy_mr_l1_t *l1_raw)
{
    char *resolved = NULL;

    if (cfg_path && *cfg_path)
    {
        resolved = AIRY_STRDUP(cfg_path);
        if (!resolved)
            return NULL;
    }
    else
    {
        const char *storage = airy_mr_l1_get_storage_path(l1_raw);
        size_t      need;
        if (!storage || !*storage)
            return NULL;
        need     = strlen(storage) + 16;
        resolved = (char *) AIRY_MALLOC(need);
        if (!resolved)
            return NULL;
        snprintf(resolved, need, "%s/patterns", storage);
    }
    if (mr_pat_mkdir(resolved) != 0)
    {
        AIRY_LOG_WARN("mr_pat_path: cannot create pattern dir '%s' (errno=%d)", resolved, errno);
        AIRY_FREE(resolved);
        return NULL;
    }
    return resolved;
}

airy_err_t mr_l4_save(airy_mr_handle_t *handle)
{
    char          path[MR_PAT_PATH_MAX];
    char          tmp[MR_PAT_PATH_MAX + 8];
    mr_pat_hdr_t  hdr;
    FILE         *f;
    size_t        count;

    if (!handle || !handle->pattern_store_path || !handle->l4_rule_lock || !handle->l4_rules)
        return AIRY_SUCCESS;
    if (mr_pat_file(handle->pattern_store_path, MR_PAT_FILE, path, sizeof(path)) != 0 ||
        mr_pat_file(handle->pattern_store_path, MR_PAT_FILE ".tmp", tmp, sizeof(tmp)) != 0)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(handle->l4_rule_lock);
    count = handle->l4_rule_count;
    if (count > MAX_STORED_RULES)
        count = MAX_STORED_RULES;
    AIRY_MEMSET(&hdr, 0, sizeof(hdr));
    AIRY_MEMCPY(hdr.magic, MR_PAT_MAGIC, 8);
    hdr.version = MR_PAT_VERSION;
    hdr.count   = (uint32_t) count;

    f = fopen(tmp, "wb");
    if (!f)
    {
        airy_mr_mutex_unlock(handle->l4_rule_lock);
        AIRY_LOG_WARN("mr_l4_save: cannot open '%s'", tmp);
        return AIRY_EIO;
    }
    if (fwrite(&hdr, sizeof(hdr), 1, f) != 1)
    {
        fclose(f);
        remove(tmp);
        airy_mr_mutex_unlock(handle->l4_rule_lock);
        return AIRY_EIO;
    }
    for (size_t i = 0; i < count; i++)
    {
        const char *rule = handle->l4_rules[i];
        uint32_t    len  = rule ? (uint32_t) strlen(rule) : 0;
        if (len == 0 || len > MR_PAT_RULE_MAX ||
            fwrite(&len, sizeof(len), 1, f) != 1 ||
            fwrite(rule, 1, len, f) != len)
        {
            fclose(f);
            remove(tmp);
            airy_mr_mutex_unlock(handle->l4_rule_lock);
            return AIRY_EIO;
        }
    }
    airy_mr_mutex_unlock(handle->l4_rule_lock);
    int flush_rc = fflush(f);
    int fd = fileno(f);
    int sync_rc = -1;
    if (flush_rc == 0 && fd >= 0)
    {
#ifdef _WIN32
        sync_rc = _commit(fd);
#else
        sync_rc = fsync(fd);
#endif
    }
    int close_rc = fclose(f);
    if (flush_rc != 0 || sync_rc != 0 || close_rc != 0)
    {
        remove(tmp);
        return AIRY_EIO;
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        remove(tmp);
        return AIRY_EIO;
    }
#else
    if (rename(tmp, path) != 0)
    {
        remove(tmp);
        return AIRY_EIO;
    }
#endif
    return AIRY_SUCCESS;
}

airy_err_t mr_l4_load(airy_mr_handle_t *handle)
{
    char         path[MR_PAT_PATH_MAX];
    mr_pat_hdr_t hdr;
    char       **loaded;
    FILE        *f;
    size_t       n = 0;

    if (!handle || !handle->pattern_store_path || !handle->l4_rule_lock || !handle->l4_rules)
        return AIRY_SUCCESS;
    if (mr_pat_file(handle->pattern_store_path, MR_PAT_FILE, path, sizeof(path)) != 0)
        return AIRY_EINVAL;
    f = fopen(path, "rb");
    if (!f)
        return AIRY_ENOENT;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        memcmp(hdr.magic, MR_PAT_MAGIC, 8) != 0 ||
        hdr.version != MR_PAT_VERSION ||
        hdr.count > MAX_STORED_RULES)
    {
        fclose(f);
        AIRY_LOG_WARN("mr_l4_load: invalid or mismatched pattern snapshot '%s'", path);
        return AIRY_EINVAL;
    }
    loaded = (char **) AIRY_CALLOC(hdr.count ? hdr.count : 1, sizeof(char *));
    if (!loaded)
    {
        fclose(f);
        return AIRY_ENOMEM;
    }
    for (uint32_t i = 0; i < hdr.count; i++)
    {
        uint32_t len = 0;
        if (fread(&len, sizeof(len), 1, f) != 1 || len == 0 || len > MR_PAT_RULE_MAX)
        {
            for (size_t j = 0; j < n; j++)
                AIRY_FREE(loaded[j]);
            AIRY_FREE(loaded);
            fclose(f);
            AIRY_LOG_WARN("mr_l4_load: truncated pattern snapshot '%s'", path);
            return AIRY_EINVAL;
        }
        loaded[n] = (char *) AIRY_MALLOC(len + 1);
        if (!loaded[n] || fread(loaded[n], 1, len, f) != len)
        {
            if (loaded[n])
                AIRY_FREE(loaded[n]);
            for (size_t j = 0; j < n; j++)
                AIRY_FREE(loaded[j]);
            AIRY_FREE(loaded);
            fclose(f);
            AIRY_LOG_WARN("mr_l4_load: short read in pattern snapshot '%s'", path);
            return AIRY_EIO;
        }
        loaded[n][len] = '\0';
        n++;
    }
    fclose(f);

    airy_mr_mutex_lock(handle->l4_rule_lock);
    for (size_t i = 0; i < handle->l4_rule_count; i++)
        AIRY_FREE(handle->l4_rules[i]);
    handle->l4_rule_count = 0;
    for (size_t i = 0; i < n && i < MAX_STORED_RULES; i++)
    {
        handle->l4_rules[i] = loaded[i];
        handle->l4_rule_count++;
    }
    airy_mr_mutex_unlock(handle->l4_rule_lock);
    AIRY_FREE(loaded);
    return AIRY_SUCCESS;
}

#endif /* !MEMORYROVOL_OSS */
