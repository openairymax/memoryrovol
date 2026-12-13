/**
 * @file license_trial.c
 * @brief MemoryRovol Trial 期限标记与写入配额单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 标记文件带 CRC32 校验，用于在无许可证（TRIAL）时落实试用期与写入上限；
 * 标记路径按平台回落（PROGRAMDATA/TMP → XDG_DATA_HOME/HOME/TMPDIR）。
 */

#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform.h"

/* ========== Trial 期限标记与写入配额 ========== */

static uint32_t g_trial_write_count = 0;
static time_t   g_trial_first_run   = 0;

static const char *get_trial_marker_path(void)
{
#ifdef _WIN32
    {
        const char *progdata = getenv("PROGRAMDATA");
        if (progdata && *progdata)
        {
            static char path[512];
            snprintf(path, sizeof(path), "%s\\MemoryRovol\\.trial_marker", progdata);
            return path;
        }
        const char *tmpdir = getenv("TMP");
        if (tmpdir && *tmpdir)
        {
            static char path[512];
            snprintf(path, sizeof(path), "%s\\memoryrovol\\.trial_marker", tmpdir);
            return path;
        }
        return ".trial_marker";
    }
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0])
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/memoryrovol/.trial_marker", xdg);
        return path;
    }
    const char *home = getenv("HOME");
    if (home && home[0])
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/.local/share/memoryrovol/.trial_marker", home);
        return path;
    }
    const char *tmpdir = getenv("TMPDIR");
    if (tmpdir && tmpdir[0])
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/memoryrovol/.trial_marker", tmpdir);
        return path;
    }
    #ifdef P_tmpdir
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/memoryrovol/.trial_marker", P_tmpdir);
        return path;
    }
    #else
    {
        static char path[512];
        const char *tmp = "/tmp";
        snprintf(path, sizeof(path), "%s/memoryrovol/.trial_marker", tmp);
        return path;
    }
    #endif
#endif
}

static void load_trial_marker(void)
{
    if (g_trial_first_run > 0)
        return;
    const char *path = get_trial_marker_path();
    FILE       *fp   = fopen(path, "r");
    if (fp)
    {
        char buf[96] = {0};
        if (fgets(buf, sizeof(buf), fp))
        {
            char *newline = strchr(buf, '\n');
            if (newline)
                *newline = '\0';
            char *colon = strchr(buf, ':');
            if (colon)
            {
                *colon              = '\0';
                uint32_t stored_crc = (uint32_t) strtoul(colon + 1, NULL, 16);
                uint32_t actual_crc = license_crc32((const unsigned char *) buf, strlen(buf));
                if (stored_crc == actual_crc)
                {
                    g_trial_first_run = (time_t) strtoull(buf, NULL, 10);
                }
            }
            else
            {
                g_trial_first_run = (time_t) strtoull(buf, NULL, 10);
            }
        }
        fclose(fp);
    }
    if (g_trial_first_run == 0)
    {
        g_trial_first_run = time(NULL);
        fp                = fopen(path, "w");
        if (fp)
        {
            char data[64];
            char line_buf[128];
            snprintf(data, sizeof(data), "%llu", (unsigned long long) g_trial_first_run);
            uint32_t crc = license_crc32((const unsigned char *) data, strlen(data));
            snprintf(line_buf, sizeof(line_buf), "%s:%08x\n", data, crc);
            fputs(line_buf, fp);
            fclose(fp);
        }
    }
}

int airy_mr_license_trial_expired(void)
{
    if (!airy_mr_license_is_trial())
        return 0;
    load_trial_marker();
    time_t now          = time(NULL);
    double elapsed_days = difftime(now, g_trial_first_run) / 86400.0;
    return (elapsed_days > AIRY_TRIAL_DURATION_DAYS) ? 1 : 0;
}

uint32_t airy_mr_license_trial_record_count(void)
{
    return g_trial_write_count;
}

int airy_mr_license_trial_check_write(void)
{
    if (!airy_mr_license_is_trial())
        return 0;
    if (airy_mr_license_trial_expired())
        return AIRY_ELICENSE;
    if (g_trial_write_count >= AIRY_TRIAL_MAX_RECORDS)
        return AIRY_ELICENSE;
    g_trial_write_count++;
    return 0;
}

void airy_mr_license_trial_delay(void)
{
    if (!airy_mr_license_is_trial())
        return;
    if (getenv("MEMORYROVOL_TESTING"))
        return;
#ifdef _WIN32
    Sleep(AIRY_TRIAL_DELAY_SEC * 1000);
#else
    struct timespec ts;
    ts.tv_sec  = AIRY_TRIAL_DELAY_SEC;
    ts.tv_nsec = 0;
    nanosleep(&ts, NULL);
#endif
}