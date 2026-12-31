/**
 * @file async_storage_utils.c
 * @brief L1 原始卷异步存储工具函数实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "async_storage_utils.h"

#include "airy_rt.h"
#include "atomic_compat.h"
#include "logger.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <direct.h>
    #include <io.h>
    #include <process.h>
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <sys/types.h>
    #include <unistd.h>
#endif

airy_err_t async_storage_ensure_directory_exists(const char *path)
{
    if (!path)
        return AIRY_EINVAL;

#ifdef _WIN32
    if (_mkdir(path) != 0 && errno != EEXIST)
    {
        AIRY_LOG_ERROR("Failed to create directory %s: %d", path, errno);
        return AIRY_EFAIL;
    }
#else
    if (mkdir(path, 0755) != 0 && errno != EEXIST)
    {
        AIRY_LOG_ERROR("Failed to create directory %s: %d", path, errno);
        return AIRY_EFAIL;
    }
#endif

    return AIRY_SUCCESS;
}

airy_err_t async_storage_build_file_path(const char *storage_path, const char *id, char *file_path, size_t max_len)
{
    if (!storage_path || !id || !file_path)
        return AIRY_EINVAL;

    for (const char *p = id; *p; p++)
    {
        if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' ||
            *p == '|')
        {
            AIRY_LOG_ERROR("Invalid character in record ID: %s", id);
            return AIRY_EINVAL;
        }
    }
    if (strstr(id, "..") != NULL)
    {
        AIRY_LOG_ERROR("Path traversal attempt in record ID: %s", id);
        return AIRY_EINVAL;
    }

    int written = snprintf(file_path, max_len, "%s/%s.raw", storage_path, id);
    if (written < 0 || (size_t) written >= max_len)
    {
        AIRY_LOG_ERROR("File path too long: %s/%s.raw", storage_path, id);
        return AIRY_EINVAL;
    }

    return AIRY_SUCCESS;
}

#ifndef _WIN32
static void sync_parent_dir(const char *file_path)
{
    char dir[MAX_FILE_PATH];
    const char *slash = strrchr(file_path, '/');
    if (!slash)
    {
        dir[0] = '.';
        dir[1] = '\0';
    }
    else
    {
        size_t n = (size_t)(slash - file_path);
        if (n == 0)
        {
            dir[0] = '/';
            dir[1] = '\0';
        }
        else
        {
            if (n >= sizeof(dir))
                return;
            memcpy(dir, file_path, n);
            dir[n] = '\0';
        }
    }
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return;
    (void) fsync(fd);
    close(fd);
}
#endif

airy_err_t async_storage_safe_write_file(const char *file_path, const void *data, size_t data_len)
{
    if (!file_path || !data)
        return AIRY_EINVAL;

    static int temp_seq = 0;
#ifdef _WIN32
    unsigned long pid = (unsigned long) GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long) getpid();
#endif
    int seq = atomic_fetch_add(&temp_seq, 1);
    char temp_path[MAX_FILE_PATH];
    int  written = snprintf(temp_path, sizeof(temp_path), "%s.tmp.%lu.%d", file_path, pid, seq);
    if (written < 0 || (size_t) written >= sizeof(temp_path))
    {
        return AIRY_EINVAL;
    }

    FILE *f = fopen(temp_path, "wb");
    if (!f)
    {
        AIRY_LOG_ERROR("Failed to open temp file %s: %d", temp_path, errno);
        return AIRY_EFAIL;
    }

    size_t written_bytes = fwrite(data, 1, data_len, f);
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

    if (written_bytes != data_len || flush_rc != 0 || sync_rc != 0 || close_rc != 0)
    {
        AIRY_LOG_ERROR("Failed to write temp file %s: wrote %zu of %zu bytes", temp_path, written_bytes, data_len);
        remove(temp_path);
        return AIRY_EFAIL;
    }

#ifdef _WIN32
    if (MoveFileExA(temp_path, file_path, MOVEFILE_REPLACE_EXISTING) == 0)
    {
        AIRY_LOG_ERROR("Failed to rename temp file %s to %s: %lu", temp_path, file_path, GetLastError());
        remove(temp_path);
        return AIRY_EFAIL;
    }
#else
    if (rename(temp_path, file_path) != 0)
    {
        AIRY_LOG_ERROR("Failed to rename temp file %s to %s: %d", temp_path, file_path, errno);
        remove(temp_path);
        return AIRY_EFAIL;
    }
    sync_parent_dir(file_path);
#endif

    return AIRY_SUCCESS;
}

airy_err_t async_storage_safe_read_file(const char *file_path, void **out_data, size_t *out_len)
{
    if (!file_path || !out_data || !out_len)
        return AIRY_EINVAL;

    FILE *f = fopen(file_path, "rb");
    if (!f)
    {
        if (errno == ENOENT)
        {
            return AIRY_ENOTFOUND;
        }
        AIRY_LOG_ERROR("Failed to open file %s: %d", file_path, errno);
        return AIRY_EFAIL;
    }

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size < 0)
    {
        fclose(f);
        AIRY_LOG_ERROR("Failed to get file size %s: %d", file_path, errno);
        return AIRY_EFAIL;
    }

    void *data = AIRY_MALLOC((size_t) file_size);
    if (!data)
    {
        fclose(f);
        AIRY_LOG_ERROR("Failed to allocate memory for file %s: size=%ld", file_path, file_size);
        return AIRY_ENOMEM;
    }

    size_t read_bytes = fread(data, 1, (size_t) file_size, f);
    fclose(f);

    if (read_bytes != (size_t) file_size)
    {
        AIRY_FREE(data);
        AIRY_LOG_ERROR("Failed to read file %s: read %zu of %ld bytes", file_path, read_bytes, file_size);
        return AIRY_EFAIL;
    }

    *out_data = data;
    *out_len  = (size_t) file_size;

    return AIRY_SUCCESS;
}

airy_err_t async_storage_safe_delete_file(const char *file_path)
{
    if (!file_path)
        return AIRY_EINVAL;

    if (remove(file_path) != 0)
    {
        if (errno == ENOENT)
        {
            return AIRY_ENOTFOUND;
        }
        AIRY_LOG_ERROR("Failed to delete file %s: %d", file_path, errno);
        return AIRY_EFAIL;
    }

    return AIRY_SUCCESS;
}
