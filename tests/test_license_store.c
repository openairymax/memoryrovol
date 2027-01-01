/**
 * @file test_license_store.c
 * @brief License 存储原子写与 fsync 失败注入单元测试
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */
#include "../src/license_internal.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_sync_calls;
static int g_fail_call;

int lic_store_sync(int fd)
{
    g_sync_calls++;
    if (g_sync_calls == g_fail_call)
        return -1;
    return fsync(fd);
}

static int count_entries(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            n++;
    }
    closedir(d);
    return n;
}

static int test_write_ok(const char *path)
{
    char buf[64];
    size_t len = 0;
    if (lic_store_write(path, "one", 3) != 0)
        return -1;
    if (lic_store_read(path, buf, sizeof(buf), &len) != 0 || len != 3 ||
        memcmp(buf, "one", 3) != 0)
        return -1;
    return 0;
}

static int test_file_sync_fails(const char *path)
{
    char buf[64];
    size_t len = 0;
    g_sync_calls = 0;
    g_fail_call = 1;
    if (lic_store_write(path, "two", 3) != -1)
        return -1;
    g_fail_call = 0;
    if (lic_store_read(path, buf, sizeof(buf), &len) != 0 || len != 3 ||
        memcmp(buf, "one", 3) != 0)
        return -1;
    return 0;
}

static int test_dir_sync_fails(const char *path)
{
    g_sync_calls = 0;
    g_fail_call = 2;
    if (lic_store_write(path, "three", 5) != -1)
        return -1;
    g_fail_call = 0;
    return 0;
}

int main(void)
{
    char dir[] = "/tmp/airy-lic-XXXXXX";
    if (!mkdtemp(dir)) {
        printf("FAIL: mkdtemp\n");
        return 1;
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/state.bin", dir);
    int rc = test_write_ok(path);
    if (rc == 0)
        rc = test_file_sync_fails(path);
    if (rc == 0)
        rc = test_dir_sync_fails(path);
    if (rc == 0 && count_entries(dir) != 1) {
        printf("FAIL: temp file left behind\n");
        rc = -1;
    }
    if (rc == 0)
        printf("PASS: test_license_store\n");
    else
        printf("FAIL: test_license_store\n");
    unlink(path);
    rmdir(dir);
    return rc == 0 ? 0 : 1;
}
