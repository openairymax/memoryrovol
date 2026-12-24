/**
 * @file persistence_io.c
 * @brief 文件持久化 I/O — 二进制模式数据的保存与加载
 *
 * 提供将任意二进制数据写入文件和从文件读取的功能。
 * 不依赖拓扑持久性引擎 (Ripser)，是独立的文件 I/O 层。
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "airy_rt.h"
#include "layer4_pattern.h"

#include "memory_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

airy_err_t airy_mr_persistence_save(const char *file,
                                         const void *data,
                                         size_t      len)
{
    if (!file || !data || len == 0)
        return AIRY_EINVAL;

    char tmp[1024];
    if (strlen(file) + 5 >= sizeof(tmp))
        return AIRY_EINVAL;
    snprintf(tmp, sizeof(tmp), "%s.tmp", file);

    FILE *fp = fopen(tmp, "wb");
    if (!fp)
        return AIRY_EIO;

    size_t written = fwrite(data, 1, len, fp);
    int flush_rc = fflush(fp);
    int sync_fd = fileno(fp);
    int sync_rc = -1;
    if (sync_fd >= 0) {
#ifdef _WIN32
        sync_rc = _commit(sync_fd);
#else
        sync_rc = fsync(sync_fd);
#endif
    }
    int close_rc = fclose(fp);

    if (written != len || flush_rc != 0 || sync_rc != 0 || close_rc != 0) {
        remove(tmp);
        return AIRY_EIO;
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp, file, MOVEFILE_REPLACE_EXISTING)) {
        remove(tmp);
        return AIRY_EIO;
    }
#else
    if (rename(tmp, file) != 0) {
        remove(tmp);
        return AIRY_EIO;
    }
#endif

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_persistence_load(const char  *file,
                                         void       **out_data,
                                         size_t      *out_len)
{
    if (!file || !out_data || !out_len)
        return AIRY_EINVAL;

    *out_data = NULL;
    *out_len  = 0;

    FILE *fp = fopen(file, "rb");
    if (!fp)
        return AIRY_ENOENT;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0)
    {
        fclose(fp);
        return AIRY_EIO;
    }

    size_t size = (size_t)fsize;
    void  *buf  = AIRY_MALLOC(size);
    if (!buf)
    {
        fclose(fp);
        return AIRY_ENOMEM;
    }

    size_t nread = fread(buf, 1, size, fp);
    fclose(fp);

    if (nread != size)
    {
        AIRY_FREE(buf);
        return AIRY_EIO;
    }

    *out_data = buf;
    *out_len  = size;

    return AIRY_SUCCESS;
}