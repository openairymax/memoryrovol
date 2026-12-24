/**
 * @file license.c
 * @brief MemoryRovol License 离线验证实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 实现基于 RSA-4096 公钥的许可证离线验证系统。
 * 支持 4 级分层授权（Trial/Pro/Enterprise/Enterprise+）。
 * 通过 __attribute__((constructor)) 在 main() 前自动初始化。
 *
 * 安全特性：
 * - 全程无网络调用，数据始终在本地
 * - RSA-4096 SHA-256 签名验证（OpenSSL EVP API）
 * - 时间倒流检测（防止系统时间回拨）
 * - CRC 防篡改校验
 * - 无环境变量绕过（fail-closed 安全模型）
 *
 * §45.63：本文件只保留入口与公共 API（init/shutdown/reload/状态查询）及
 * 进程级许可证状态定义；解析验签、试用期、吊销、计量分居四单元，
 * 跨单元契约见 license_internal.h。
 */

#include "../include/license.h"
#include "license_internal.h"

#include "memory_compat.h"
#include "string_compat.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef AIRY_USE_OPENSSL
    #include <openssl/bio.h>
    #include <openssl/buffer.h>
    #include <openssl/err.h>
    #include <openssl/evp.h>
    #include <openssl/pem.h>
#endif

#include "platform.h"

/* ========== 内部状态 ========== */

airy_mr_license_status_t g_license_status;
int                      g_license_initialized = 0;

airy_mr_mutex_t g_license_mutex;

/* ========== 默认许可证路径 ========== */

static const char *get_default_license_path(void)
{
    const char *env_path = getenv("MEMORYROVOL_LICENSE");
    if (env_path && *env_path)
        return env_path;
#ifdef _WIN32
    {
        const char *progdata = getenv("PROGRAMDATA");
        if (progdata && *progdata)
        {
            static char path[512];
            snprintf(path, sizeof(path), "%s\\MemoryRovol\\license.lic", progdata);
            return path;
        }
        return "license.lic";
    }
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0])
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/memoryrovol/license.lic", xdg);
        return path;
    }
    const char *home = getenv("HOME");
    if (home && home[0])
    {
        static char path[512];
        snprintf(path, sizeof(path), "%s/.config/memoryrovol/license.lic", home);
        return path;
    }
    return "license.lic";
#endif
}

/* ========== 公共 API 实现 ========== */

static void lic_fallback(void)
{
    AIRY_MEMSET(&g_license_status, 0, sizeof(g_license_status));
    g_license_status.valid         = 0;
    g_license_status.level         = AIRY_LICENSE_TRIAL;
    g_license_status.feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE;
    AIRY_STRNCPY_TERM(g_license_status.license_id, "UNLICENSED", sizeof(g_license_status.license_id));
    g_license_status.license_id[sizeof(g_license_status.license_id) - 1] = '\0';
    time(&g_license_status.checked_at);
}

static void lic_revoke(void)
{
    AIRY_MEMSET(&g_license_status, 0, sizeof(g_license_status));
    g_license_status.valid         = 0;
    g_license_status.level         = AIRY_LICENSE_INVALID;
    g_license_status.feature_flags = 0;
    AIRY_STRNCPY_TERM(g_license_status.license_id, "REVOKED", sizeof(g_license_status.license_id));
    g_license_status.license_id[sizeof(g_license_status.license_id) - 1] = '\0';
    time(&g_license_status.checked_at);
}

int airy_mr_license_init(const char *license_path)
{
    airy_mr_mutex_init(&g_license_mutex);

    const char *path   = license_path ? license_path : get_default_license_path();
    int         result = license_do_verify(path);

    if (result != 0)
    {
        AIRY_MEMSET(&g_license_status, 0, sizeof(g_license_status));
#ifdef MEMORYROVOL_FULL_LOCAL
        /* 本地开发全功能模式（MEMORYROVOL_FULL_LOCAL=ON）：
         * 无许可证文件时解锁全部功能，供 agentrt 本地源码构建使用。
         * 生产/发行构建不定义该宏（默认 fail-closed），保持商业许可语义。 */
        g_license_status.valid         = 1;
        g_license_status.level         = AIRY_LICENSE_ENTERPRISE_PLUS;
        g_license_status.feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE |
                                         AIRY_FEATURE_L3_STRUCTURE | AIRY_FEATURE_L4_PATTERN |
                                         AIRY_FEATURE_FORGETTING | AIRY_FEATURE_ATTRACTOR |
                                         AIRY_FEATURE_PERSISTENCE | AIRY_FEATURE_ASYNC |
                                         AIRY_FEATURE_FAISS;
        AIRY_STRNCPY_TERM(g_license_status.license_id, "LOCAL-DEV-FULL", sizeof(g_license_status.license_id));
        g_license_status.license_id[sizeof(g_license_status.license_id) - 1] = '\0';
#else
        lic_fallback();
#endif
    }

    g_license_initialized = 1;

    const char *crl_path = getenv("MEMORYROVOL_CRL_PATH");
    if (crl_path && *crl_path)
    {
        airy_mr_license_load_crl(crl_path);
    }

    const char *ocsp_url = getenv("MEMORYROVOL_OCSP_URL");
    if (ocsp_url && *ocsp_url)
    {
        airy_mr_license_set_ocsp_url(ocsp_url);
    }

    if (g_license_status.valid)
    {
        airy_mr_revocation_result_t rev_result;
        if (airy_mr_license_check_revocation(&rev_result) == 0 && rev_result.status == AIRY_REVOCATION_REVOKED)
            lic_revoke();
    }

    airy_mr_metering_init();

    const char *metering_path = getenv("MEMORYROVOL_METERING_PATH");
    if (metering_path && *metering_path)
    {
        license_metering_bind_persist(metering_path);
        airy_mr_metering_restore(metering_path);
    }

    return 0;
}

void airy_mr_license_shutdown(void)
{
    airy_mr_metering_shutdown();
    license_crl_release();
    g_license_initialized = 0;
    AIRY_MEMSET(&g_license_status, 0, sizeof(g_license_status));
    airy_mr_mutex_destroy(&g_license_mutex);
}

const airy_mr_license_status_t *airy_mr_license_get_status(void)
{
    if (!g_license_initialized)
        return NULL;
    return &g_license_status;
}

int airy_mr_license_check_feature(uint32_t feature_flag)
{
    if (!g_license_initialized)
        return 0;
    return (g_license_status.feature_flags & feature_flag) ? 1 : 0;
}

int airy_mr_license_is_trial(void)
{
    if (!g_license_initialized)
        return 1;
    return (g_license_status.level == AIRY_LICENSE_TRIAL) ? 1 : 0;
}

int airy_mr_license_reload(const char *license_path)
{
    const char *path = license_path ? license_path : get_default_license_path();
    int         rc   = license_do_verify(path);
    if (rc != 0)
        lic_fallback();

    airy_mr_revocation_result_t rev_result;
    if (airy_mr_license_check_revocation(&rev_result) == 0 && rev_result.status == AIRY_REVOCATION_REVOKED)
        lic_revoke();

    return 0;
}

/* ========== 自动初始化（constructor）========== */

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor(101))) static void license_auto_init(void)
{
    airy_mr_license_init(NULL);
}

__attribute__((destructor(101))) static void license_auto_cleanup(void)
{
    airy_mr_license_shutdown();
}
#elif defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE hinst __attribute__((unused)), DWORD reason, LPVOID reserved __attribute__((unused)))
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        airy_mr_license_init(NULL);
        break;
    case DLL_PROCESS_DETACH:
        airy_mr_license_shutdown();
        break;
    }
    return TRUE;
}
#endif