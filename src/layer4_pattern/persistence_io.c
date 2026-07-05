/**
 * @file persistence_io.c
 * @brief 文件持久化 I/O — 二进制模式数据的保存与加载
 *
 * 提供将任意二进制数据写入文件和从文件读取的功能。
 * 不依赖拓扑持久性引擎 (Ripser)，是独立的文件 I/O 层。
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "agentrt.h"
#include "layer4_pattern.h"

#include "memory_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

agentrt_error_t agentrt_persistence_save(const char *file,
                                         const void *data,
                                         size_t      len)
{
    if (!file || !data || len == 0)
        return AGENTRT_EINVAL;

    FILE *fp = fopen(file, "wb");
    if (!fp)
        return AGENTRT_EIO;

    size_t written = fwrite(data, 1, len, fp);
    fclose(fp);

    if (written != len)
        return AGENTRT_EIO;

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_persistence_load(const char  *file,
                                         void       **out_data,
                                         size_t      *out_len)
{
    if (!file || !out_data || !out_len)
        return AGENTRT_EINVAL;

    *out_data = NULL;
    *out_len  = 0;

    FILE *fp = fopen(file, "rb");
    if (!fp)
        return AGENTRT_ENOENT;

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0)
    {
        fclose(fp);
        return AGENTRT_EIO;
    }

    size_t size = (size_t)fsize;
    void  *buf  = AGENTRT_MALLOC(size);
    if (!buf)
    {
        fclose(fp);
        return AGENTRT_ENOMEM;
    }

    size_t nread = fread(buf, 1, size, fp);
    fclose(fp);

    if (nread != size)
    {
        AGENTRT_FREE(buf);
        return AGENTRT_EIO;
    }

    *out_data = buf;
    *out_len  = size;

    return AGENTRT_SUCCESS;
}