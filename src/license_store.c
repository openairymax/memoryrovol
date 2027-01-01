/**
 * @file license_store.c
 * @brief MemoryRovol License 状态持久化（路径解析、原子写、有界读取）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * trial 与 metering 共用同一套数据目录与落盘原语，避免各自维护路径拼接
 * 和直接 fopen 覆盖导致崩溃截断。显式配置入口为 MEMORYROVOL_DATA_DIR，
 * 未配置时按平台标准数据目录回落。
 */

#include "license_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

static const char *store_base(char *buf, size_t size)
{
    const char *env = getenv("MEMORYROVOL_DATA_DIR");
    if (env && env[0])
        return env;
#ifdef _WIN32
    env = getenv("PROGRAMDATA");
    if (env && env[0]) {
        snprintf(buf, size, "%s\\MemoryRovol", env);
        return buf;
    }
    env = getenv("LOCALAPPDATA");
    if (env && env[0]) {
        snprintf(buf, size, "%s\\MemoryRovol", env);
        return buf;
    }
    buf[0] = '\0';
    return buf;
#else
    env = getenv("XDG_DATA_HOME");
    if (env && env[0]) {
        snprintf(buf, size, "%s/memoryrovol", env);
        return buf;
    }
    env = getenv("HOME");
    if (env && env[0]) {
        snprintf(buf, size, "%s/.local/share/memoryrovol", env);
        return buf;
    }
    env = getenv("TMPDIR");
    if (env && env[0]) {
        snprintf(buf, size, "%s/memoryrovol-%lu", env, (unsigned long)getuid());
        return buf;
    }
    buf[0] = '\0';
    return buf;
#endif
}

int lic_store_path(const char *name, char *out, size_t out_size)
{
    if (!name || !name[0] || !out || out_size < 16)
        return -1;
    char base[400];
    const char *root = store_base(base, sizeof(base));
    if (!root || !root[0])
        return -1;
#ifdef _WIN32
    int n = snprintf(out, out_size, "%s\\%s", root, name);
#else
    int n = snprintf(out, out_size, "%s/%s", root, name);
#endif
    return (n > 0 && (size_t)n < out_size) ? 0 : -1;
}

static int store_existing_dir(const char *dir, int leaf)
{
#ifdef _WIN32
    struct _stat st;
    (void)leaf;
    return (_stat(dir, &st) == 0 && (st.st_mode & _S_IFDIR)) ? 0 : -1;
#else
    struct stat st;
    if (leaf) {
        if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
            return -1;
        if (st.st_uid != geteuid() || (st.st_mode & 0022) != 0)
            return -1;
        return 0;
    }
    return (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
#endif
}

static int store_mkdir_one(const char *dir, int leaf)
{
#ifdef _WIN32
    if (_mkdir(dir) == 0)
        return 0;
#else
    if (mkdir(dir, 0700) == 0)
        return 0;
#endif
    return (errno == EEXIST) ? store_existing_dir(dir, leaf) : -1;
}

static int store_mkdirs(const char *path)
{
    char tmp[512];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp))
        return -1;
    AIRY_MEMCPY(tmp, path, len + 1);
    for (size_t i = 1; i < len; i++) {
        char c = tmp[i];
#ifdef _WIN32
        if (c != '\\' && c != '/')
            continue;
        if (i == 2 && tmp[1] == ':')
            continue;
#else
        if (c != '/')
            continue;
#endif
        tmp[i] = '\0';
        if (tmp[0] && store_mkdir_one(tmp, 0) != 0)
            return -1;
        tmp[i] = c;
    }
    return store_mkdir_one(tmp, 1);
}

int lic_store_read(const char *path, char *buf, size_t cap, size_t *out_len)
{
    if (!path || !buf || cap == 0 || !out_len)
        return -2;
    *out_len = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return (errno == ENOENT) ? -1 : -2;
    size_t n = fread(buf, 1, cap, fp);
    int extra = fgetc(fp);
    int err = ferror(fp);
    fclose(fp);
    if (err || extra != EOF || n == 0 || n >= cap)
        return -2;
    buf[n] = '\0';
    *out_len = n;
    return 0;
}

#ifndef _WIN32
#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
int lic_store_sync(int fd)
{
    return fsync(fd);
}
#endif

int lic_store_write(const char *path, const char *data, size_t len)
{
    if (!path || !data || len == 0)
        return -1;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sep = strrchr(dir, '/');
#ifdef _WIN32
    char *wsep = strrchr(dir, '\\');
    if (wsep && (!sep || wsep > sep))
        sep = wsep;
#endif
    if (!sep)
        return -1;
    *sep = '\0';
    if (store_mkdirs(dir) != 0)
        return -1;

    char tmp[560];
#ifdef _WIN32
    unsigned long pid = (unsigned long)GetCurrentProcessId();
    snprintf(tmp, sizeof(tmp), "%s.tmp.%lu", path, pid);
    FILE *fp = fopen(tmp, "wb");
    if (!fp)
        return -1;
#else
    unsigned long pid = (unsigned long)getpid();
    int tmpfd = -1;
    for (unsigned int i = 0; i < 64; i++) {
        snprintf(tmp, sizeof(tmp), "%s.tmp.%lu.%u", path, pid, i);
        tmpfd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (tmpfd >= 0)
            break;
        if (errno != EEXIST)
            return -1;
    }
    if (tmpfd < 0)
        return -1;
    FILE *fp = fdopen(tmpfd, "wb");
    if (!fp) {
        close(tmpfd);
        unlink(tmp);
        return -1;
    }
#endif
    int ok = (fwrite(data, 1, len, fp) == len);
    if (ok && fflush(fp) != 0)
        ok = 0;
    int fd = fileno(fp);
    if (ok && fd >= 0) {
#ifdef _WIN32
        if (_commit(fd) != 0)
            ok = 0;
#else
        if (lic_store_sync(fd) != 0)
            ok = 0;
#endif
    } else if (ok) {
        ok = 0;
    }
    if (fclose(fp) != 0)
        ok = 0;
    if (!ok) {
        remove(tmp);
        return -1;
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp);
        return -1;
    }
#else
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    const char *slash = strrchr(path, '/');
    char dirbuf[4096];
    if (!slash) {
        snprintf(dirbuf, sizeof(dirbuf), ".");
    } else {
        size_t dlen = (size_t)(slash - path);
        if (dlen == 0)
            dlen = 1;
        if (dlen >= sizeof(dirbuf))
            return -1;
        memcpy(dirbuf, path, dlen);
        dirbuf[dlen] = '\0';
    }
    int dfd = open(dirbuf, O_RDONLY | O_DIRECTORY);
    if (dfd < 0)
        return -1;
    int synced = (lic_store_sync(dfd) == 0);
    if (close(dfd) != 0)
        synced = 0;
    if (!synced)
        return -1;
#endif
    return 0;
}
