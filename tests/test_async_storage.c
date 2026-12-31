/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */

/**
 * @file test_async_storage.c
 * @brief 异步存储原子写并发用例
 */

#include "airy_rt.h"
#include "layer1_raw/async_storage_utils.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define TEST_RMDIR(path) _rmdir(path)
#else
#include <unistd.h>
#define TEST_RMDIR(path) rmdir(path)
#endif

#define WRITERS 20
#define PAD_LEN 1024

typedef struct
{
    const char *path;
    char       *payload;
    size_t      len;
    int         rc;
} writer_arg_t;

static void *writer_thread(void *arg)
{
    writer_arg_t *w = (writer_arg_t *) arg;
    w->rc = async_storage_safe_write_file(w->path, w->payload, w->len);
    return NULL;
}

int main(void)
{
    const char *dir = "mr_async_store_tmp";
    const char  *path = "mr_async_store_tmp/target.raw";
    (void) TEST_RMDIR(dir);
    if (async_storage_ensure_directory_exists(dir) != AIRY_SUCCESS)
    {
        printf("FAIL: create dir\n");
        return 1;
    }

    writer_arg_t args[WRITERS];
    airy_thread_t threads[WRITERS];
    char         *payloads[WRITERS];
    memset(args, 0, sizeof(args));
    memset(payloads, 0, sizeof(payloads));

    for (int i = 0; i < WRITERS; i++)
    {
        size_t cap = (size_t) PAD_LEN + 128;
        char  *buf = (char *) malloc(cap);
        if (!buf)
        {
            printf("FAIL: alloc\n");
            return 1;
        }
        int pad = snprintf(buf, cap, "{\"writer\":%d,\"pad\":\"", i);
        if (pad < 0)
        {
            free(buf);
            printf("FAIL: format\n");
            return 1;
        }
        for (int j = 0; j < PAD_LEN; j++)
            buf[pad++] = (char)('a' + (i % 26));
        int n = snprintf(buf + pad, cap - (size_t) pad, "\",\"end\":%d}", 1000 + i);
        if (n < 0)
        {
            free(buf);
            printf("FAIL: format\n");
            return 1;
        }
        buf[pad + n] = '\0';
        payloads[i] = buf;
        args[i].path = path;
        args[i].payload = buf;
        args[i].len = strlen(buf);
        args[i].rc = -1;
        if (airy_thread_create(&threads[i], writer_thread, &args[i]) != 0)
        {
            printf("FAIL: thread create %d\n", i);
            return 1;
        }
    }

    for (int i = 0; i < WRITERS; i++)
        airy_thread_join(threads[i], NULL);

    int rc = 0;
    for (int i = 0; i < WRITERS; i++)
    {
        if (args[i].rc != AIRY_SUCCESS)
        {
            printf("FAIL: writer %d rc=%d\n", i, args[i].rc);
            rc = 1;
        }
    }

    void  *out = NULL;
    size_t out_len = 0;
    if (async_storage_safe_read_file(path, &out, &out_len) != AIRY_SUCCESS)
    {
        printf("FAIL: read result\n");
        rc = 1;
    }
    else
    {
        int matched = 0;
        for (int i = 0; i < WRITERS; i++)
        {
            size_t len = strlen(payloads[i]);
            if (out_len == len && memcmp(out, payloads[i], len) == 0)
            {
                matched = 1;
                break;
            }
        }
        if (!matched)
        {
            printf("FAIL: corrupted final payload (len=%zu)\n", out_len);
            rc = 1;
        }
        else
        {
            printf("PASS: concurrent atomic writes intact\n");
        }
        if (out)
            AIRY_FREE(out);
    }

    for (int i = 0; i < WRITERS; i++)
        free(payloads[i]);
    (void) remove(path);
    (void) TEST_RMDIR(dir);
    return rc;
}
