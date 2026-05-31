/**
 * @file persistence_io.c
 * @brief 文件持久化 I/O — 二进制模式数据的保存与加载 (STUB-04)
 *
 * 提供将任意二进制数据写入文件和从文件读取的功能。
 * 不依赖拓扑持久性引擎 (Ripser)，是独立的文件 I/O 层。
 *
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "agentos.h"
#include "layer4_pattern.h"

#include "memory_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

agentos_error_t agentos_persistence_save(const char *file,
                                         const void *data,
                                         size_t      len)
{
    if (!file || !data || len == 0)
        return AGENTOS_EINVAL;

    FILE *fp = fopen(file, "wb");
    if (!fp)
        return AGENTOS_EIO;

    size_t written = fwrite(data, 1, len, fp);
    fclose(fp);

    if (written != len)
        return AGENTOS_EIO;

    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_persistence_load(const char  *file,
                                         void       **out_data,
                                         size_t      *out_len)
{
    if (!file || !out_data || !out_len)
        return AGENTOS_EINVAL;

    *out_data = NULL;
    *out_len  = 0;

    FILE *fp = fopen(file, "rb");
    if (!fp)
        return AGENTOS_ENOENT;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0)
    {
        fclose(fp);
        return AGENTOS_EIO;
    }

    size_t size = (size_t)fsize;
    void  *buf  = AGENTOS_MALLOC(size);
    if (!buf)
    {
        fclose(fp);
        return AGENTOS_ENOMEM;
    }

    size_t nread = fread(buf, 1, size, fp);
    fclose(fp);

    if (nread != size)
    {
        AGENTOS_FREE(buf);
        return AGENTOS_EIO;
    }

    *out_data = buf;
    *out_len  = size;

    return AGENTOS_SUCCESS;
}