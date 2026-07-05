/**
 * @file layer1_raw_io.c
 * @brief L1 原始卷文件 I/O 操作实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer1_raw_io.h"

#include "agentrt.h"
#include "logger.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <direct.h>
    #include <io.h>
    #include <windows.h>
    #define mkdir(path) _mkdir(path)
#else
    #include <fcntl.h>
    #include <sys/stat.h>
    #include <sys/types.h>
    #include <unistd.h>
#endif

static void perform_exponential_backoff(uint8_t attempt)
{
    uint32_t delay_ms = INITIAL_RETRY_DELAY_MS << attempt;
    if (delay_ms > MAX_RETRY_DELAY_MS)
    {
        delay_ms = MAX_RETRY_DELAY_MS;
    }

#ifdef _WIN32
    Sleep(delay_ms);
#else
    struct timespec ts;
    ts.tv_sec  = delay_ms / 1000;
    ts.tv_nsec = (delay_ms % 1000) * 1000000;
    nanosleep(&ts, NULL);
#endif
}

static void delete_file_safely(const char *file_path)
{
    if (!file_path)
        return;

#ifdef _WIN32
    DeleteFileA(file_path);
#else
    unlink(file_path);
#endif
}

agentrt_error_t layer1_raw_ensure_directory_exists(const char *path)
{
    if (!path)
    {
        AGENTRT_LOG_ERROR("layer1_raw_ensure_directory_exists: path is NULL");
        return AGENTRT_EINVAL;
    }

#ifdef _WIN32
    char  buffer[MAX_FILE_PATH_LENGTH];
    char *p = buffer;

    AGENTRT_STRNCPY_TERM(buffer, path, sizeof(buffer));
    buffer[sizeof(buffer) - 1] = '\0';

    while (*p != '\0')
    {
        while (*p != '\0' && *p != '\\' && *p != '/')
            p++;

        char save = *p;
        *p        = '\0';

        if (buffer[0] != '\0' && !(strlen(buffer) == 2 && buffer[1] == ':'))
        {
            if (_access(buffer, 0) != 0)
            {
                if (_mkdir(buffer) != 0 && errno != EEXIST)
                {
                    AGENTRT_LOG_ERROR("layer1_raw_ensure_directory_exists: mkdir failed (path=%s, errno=%d)", buffer, errno);
                    return AGENTRT_EIO;
                }
            }
        }

        if (save != '\0')
        {
            *p = save;
            p++;
        }
    }
#else
    struct stat st;
    if (stat(path, &st) != 0)
    {
        if (mkdir(path, 0755) != 0 && errno != EEXIST)
        {
            AGENTRT_LOG_ERROR("layer1_raw_ensure_directory_exists: mkdir failed (path=%s, errno=%d)", path, errno);
            return AGENTRT_EIO;
        }
    }
    else if (!S_ISDIR(st.st_mode))
    {
        AGENTRT_LOG_ERROR("layer1_raw_ensure_directory_exists: path exists but is not a directory (path=%s)", path);
        return AGENTRT_ENOTDIR;
    }
#endif

    return AGENTRT_SUCCESS;
}

agentrt_error_t layer1_raw_build_file_path(const char *storage_path, const char *id, char *buffer, size_t buffer_size)
{
    if (!storage_path || !id || !buffer)
    {
        AGENTRT_LOG_ERROR("layer1_raw_build_file_path: NULL parameter (storage_path=%p, id=%p, buffer=%p)",
                          (const void*)storage_path, (const void*)id, (void*)buffer);
        return AGENTRT_EINVAL;
    }

    if (buffer_size == 0)
    {
        AGENTRT_LOG_ERROR("layer1_raw_build_file_path: buffer_size is 0");
        return AGENTRT_EINVAL;
    }

    for (const char *p = id; *p != '\0'; p++)
    {
        if (*p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' ||
            *p == '|')
        {
            AGENTRT_LOG_WARN("layer1_raw_build_file_path: invalid character in record ID (id=%s)", id);
            return AGENTRT_EINVAL;
        }
    }

    int written = snprintf(buffer, buffer_size, "%s%s%s.dat", storage_path, PATH_SEPARATOR, id);

    if (written < 0 || (size_t) written >= buffer_size)
    {
        AGENTRT_LOG_ERROR("layer1_raw_build_file_path: path too long (storage_path=%s, id=%s, buffer_size=%zu)", storage_path, id, buffer_size);
        return AGENTRT_ENAMETOOLONG;
    }

    return AGENTRT_SUCCESS;
}

agentrt_error_t layer1_raw_safe_write_file(const char *file_path,
                                           const void *data,
                                           size_t      data_len,
                                           uint8_t     retry_count)
{
    if (!file_path || !data || data_len == 0)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: invalid parameters (file_path=%p, data=%p, data_len=%zu)",
                          (const void*)file_path, (const void*)data, data_len);
        return AGENTRT_EINVAL;
    }

    agentrt_error_t result         = AGENTRT_EIO;
    uint8_t         actual_retries = retry_count > 0 ? retry_count : MAX_WRITE_RETRIES;

    for (uint8_t attempt = 0; attempt <= actual_retries; attempt++)
    {
        FILE *fp = NULL;

#ifdef _WIN32
        fp = fopen(file_path, "wb");
#else
        int fd = open(file_path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (fd >= 0)
        {
            fp = fdopen(fd, "wb");
        }
#endif

        if (!fp)
        {
            if (attempt < actual_retries)
            {
                perform_exponential_backoff(attempt);
                continue;
            }
            AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: failed to open file for writing (path=%s, attempt=%u/%u)", file_path, attempt + 1, actual_retries + 1);
            return AGENTRT_EIO;
        }

        size_t         total_written = 0;
        const uint8_t *data_ptr      = (const uint8_t *) data;
        int            write_failed  = 0;

        while (total_written < data_len)
        {
            size_t to_write = data_len - total_written;
            if (to_write > FILE_WRITE_BUFFER_SIZE)
            {
                to_write = FILE_WRITE_BUFFER_SIZE;
            }

            size_t written = fwrite(data_ptr + total_written, 1, to_write, fp);
            if (written != to_write)
            {
                fclose(fp);
                write_failed = 1;
                break;
            }

            total_written += written;
        }

        if (write_failed)
        {
            if (attempt < actual_retries)
            {
                delete_file_safely(file_path);
                perform_exponential_backoff(attempt);
                continue;
            }
            AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: failed to write to file (path=%s, written=%zu/%zu, attempt=%u/%u)", file_path, total_written, data_len, attempt + 1, actual_retries + 1);
            return AGENTRT_EIO;
        }

        if (fflush(fp) != 0)
        {
            fclose(fp);
            if (attempt < actual_retries)
            {
                delete_file_safely(file_path);
                perform_exponential_backoff(attempt);
                continue;
            }
            AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: failed to flush file (path=%s, attempt=%u/%u)", file_path, attempt + 1, actual_retries + 1);
            return AGENTRT_EIO;
        }

        /* === C4 FIX: fsync 落盘，满足 ACC-DT10 耐久性要求 ===
         * fflush 仅将用户态缓冲刷入内核，fsync 强制将页缓存写回物理介质，
         * 确保崩溃后数据不丢失。失败时进入重试（与 fflush 一致）。 */
        int sync_fd = fileno(fp);
        if (sync_fd < 0)
        {
            fclose(fp);
            AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: fileno failed (path=%s, errno=%d)", file_path, errno);
            return AGENTRT_EIO;
        }

#ifdef _WIN32
        int sync_rc = _commit(sync_fd);
#else
        int sync_rc = fsync(sync_fd);
#endif
        if (sync_rc != 0)
        {
            fclose(fp);
            if (attempt < actual_retries)
            {
                delete_file_safely(file_path);
                perform_exponential_backoff(attempt);
                continue;
            }
            AGENTRT_LOG_ERROR("layer1_raw_safe_write_file: fsync/_commit failed (path=%s, errno=%d, attempt=%u/%u)",
                              file_path, errno, attempt + 1, actual_retries + 1);
            return AGENTRT_EIO;
        }

        fclose(fp);

#ifdef _WIN32
        WIN32_FILE_ATTRIBUTE_DATA file_info;
        if (GetFileAttributesExA(file_path, GetFileExInfoStandard, &file_info))
        {
            LARGE_INTEGER size;
            size.HighPart = file_info.nFileSizeHigh;
            size.LowPart  = file_info.nFileSizeLow;
            if (size.QuadPart == (LONGLONG) data_len)
            {
                result = AGENTRT_SUCCESS;
                break;
            }
        }
#else
        struct stat st;
        if (stat(file_path, &st) == 0 && st.st_size == (off_t) data_len)
        {
            result = AGENTRT_SUCCESS;
            break;
        }
#endif

        if (attempt < actual_retries)
        {
            delete_file_safely(file_path);
            perform_exponential_backoff(attempt);
        }
        else
        {
            result = AGENTRT_EIO;
        }
    }

    return result;
}

agentrt_error_t layer1_raw_safe_read_file(const char *file_path, void **out_data, size_t *out_len)
{
    if (!file_path || !out_data || !out_len)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: NULL parameter (file_path=%p, out_data=%p, out_len=%p)",
                          (const void*)file_path, (void*)out_data, (void*)out_len);
        return AGENTRT_EINVAL;
    }

    FILE *fp = NULL;

#ifdef _WIN32
    fp = fopen(file_path, "rb");
#else
    int fd = open(file_path, O_RDONLY);
    if (fd >= 0)
    {
        fp = fdopen(fd, "rb");
    }
#endif

    if (!fp)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: failed to open file for reading (path=%s)", file_path);
        return AGENTRT_ENOENT;
    }

    if (fseek(fp, 0, SEEK_END) != 0)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: fseek to end failed (path=%s)", file_path);
        fclose(fp);
        return AGENTRT_EIO;
    }

    long file_size = ftell(fp);
    if (file_size < 0)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: ftell failed (path=%s)", file_path);
        fclose(fp);
        return AGENTRT_EIO;
    }

    if (fseek(fp, 0, SEEK_SET) != 0)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: fseek to start failed (path=%s)", file_path);
        fclose(fp);
        return AGENTRT_EIO;
    }

    if (file_size == 0)
    {
        fclose(fp);
        *out_data = NULL;
        *out_len  = 0;
        return AGENTRT_SUCCESS;
    }

    void *data = AGENTRT_MALLOC((size_t) file_size);
    if (!data)
    {
        AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: allocation failed (path=%s, size=%ld)", file_path, file_size);
        fclose(fp);
        return AGENTRT_ENOMEM;
    }

    size_t total_read = 0;
    while (total_read < (size_t) file_size)
    {
        size_t to_read = (size_t) file_size - total_read;
        if (to_read > FILE_WRITE_BUFFER_SIZE)
        {
            to_read = FILE_WRITE_BUFFER_SIZE;
        }

        size_t read = fread((uint8_t *) data + total_read, 1, to_read, fp);
        if (read != to_read)
        {
            AGENTRT_LOG_ERROR("layer1_raw_safe_read_file: incomplete read (path=%s, expected=%zu, actual=%zu)", file_path, to_read, read);
            AGENTRT_FREE(data);
            fclose(fp);
            return AGENTRT_EIO;
        }

        total_read += read;
    }

    fclose(fp);

    *out_data = data;
    *out_len  = (size_t) file_size;

    return AGENTRT_SUCCESS;
}
