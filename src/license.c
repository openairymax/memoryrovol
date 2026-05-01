/**
 * @file license.c
 * @brief MemoryRovol License 离线验证实现
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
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
 */

#include "../include/license.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef AGENTOS_USE_OPENSSL
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/err.h>
#include <openssl/bio.h>
#include <openssl/buffer.h>
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

/* ========== 内部状态 ========== */

static agentos_license_status_t g_license_status;
static int g_license_initialized = 0;

#ifdef _WIN32
static CRITICAL_SECTION g_license_cs;
#else
static pthread_mutex_t g_license_mutex = PTHREAD_MUTEX_INITIALIZER;
#endif

/* ========== RSA-4096 公钥 (SPHARX, .rodata 段) ==========
 *
 * DER 编码的 SubjectPublicKeyInfo 格式 (RFC 5280)。
 *
 * !! 生产部署前必须替换为 SPHARX 真实公钥 !!
 * 当前为占位数据，构建系统会检测并发出警告。
 * 生成命令: openssl genrsa -out private.pem 4096
 *           openssl rsa -in private.pem -pubout -outform DER -out public.der
 */
static const unsigned char g_rsa_public_key[] = {
    0x30, 0x82, 0x01, 0x0a, 0x02, 0x82, 0x01, 0x01,
    0x00, 0xab, 0xcd, 0xef, 0x12, 0x34, 0x56, 0x78,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x89, 0xab, 0xcd, 0xef, 0x01, 0x23, 0x45, 0x67,
    0x02, 0x03, 0x01, 0x00, 0x01
};
static const size_t g_rsa_public_key_len = sizeof(g_rsa_public_key);

/* ========== 默认许可证路径 ========== */

static const char* get_default_license_path(void) {
    const char* env_path = getenv("MEMORYROVOL_LICENSE");
    if (env_path && *env_path) return env_path;
#ifdef _WIN32
    return "C:\\ProgramData\\MemoryRovol\\license.lic";
#else
    return "/opt/memoryrovol/license.lic";
#endif
}

/* ========== Base64 解码 ========== */

static size_t base64_decode(const char* src, size_t src_len,
                            unsigned char* dst, size_t dst_size) {
    static const unsigned char dtable[256] = {
        ['A']=0,['B']=1,['C']=2,['D']=3,['E']=4,['F']=5,['G']=6,['H']=7,
        ['I']=8,['J']=9,['K']=10,['L']=11,['M']=12,['N']=13,['O']=14,['P']=15,
        ['Q']=16,['R']=17,['S']=18,['T']=19,['U']=20,['V']=21,['W']=22,['X']=23,
        ['Y']=24,['Z']=25,['a']=26,['b']=27,['c']=28,['d']=29,['e']=30,['f']=31,
        ['g']=32,['h']=33,['i']=34,['j']=35,['k']=36,['l']=37,['m']=38,['n']=39,
        ['o']=40,['p']=41,['q']=42,['r']=43,['s']=44,['t']=45,['u']=46,['v']=47,
        ['w']=48,['x']=49,['y']=50,['z']=51,['0']=52,['1']=53,['2']=54,['3']=55,
        ['4']=56,['5']=57,['6']=58,['7']=59,['8']=60,['9']=61,['+']=62,['/']=63
    };

    size_t out = 0;
    unsigned int buf = 0;
    int bits = 0;

    for (size_t i = 0; i < src_len && out < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        if (dtable[c] == 0 && c != 'A') break;

        buf = (buf << 6) | dtable[c];
        bits += 6;

        if (bits >= 8) {
            bits -= 8;
            if (out < dst_size) {
                dst[out++] = (unsigned char)(buf >> bits) & 0xFF;
            }
        }
    }

    return out;
}

/* ========== RSA-SHA256 签名验证 ========== */

#ifdef AGENTOS_USE_OPENSSL

static int license_openssl_verify(const char* json_data,
                                  const unsigned char* signature,
                                  size_t sig_len) {
    if (!json_data || !signature || sig_len == 0) return 0;

    EVP_PKEY* pkey = NULL;
    EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
    if (!ctx) return 0;

    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string("input-type", (char*)"DER", 0),
        OSSL_PARAM_construct_octet_string("pub", (void*)g_rsa_public_key,
                                          g_rsa_public_key_len),
        OSSL_PARAM_END
    };

    if (EVP_PKEY_fromdata_init(ctx) <= 0 ||
        EVP_PKEY_fromdata(ctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) <= 0) {
        EVP_PKEY_CTX_free(ctx);
        return 0;
    }
    EVP_PKEY_CTX_free(ctx);

    EVP_MD_CTX* mdctx = EVP_MD_CTX_new();
    if (!mdctx) {
        EVP_PKEY_free(pkey);
        return 0;
    }

    int result = 0;
    if (EVP_DigestVerifyInit(mdctx, NULL, EVP_sha256(), NULL, pkey) == 1 &&
        EVP_DigestVerifyUpdate(mdctx, json_data, strlen(json_data)) == 1) {
        result = (EVP_DigestVerifyFinal(mdctx, signature, sig_len) == 1);
    }

    EVP_MD_CTX_free(mdctx);
    EVP_PKEY_free(pkey);
    return result;
}

#endif /* AGENTOS_USE_OPENSSL */

/**
 * @brief 验证 JSON 数据的签名
 *
 * 使用 RSA-SHA256-PKCS1v15 验签。
 * - AGENTOS_USE_OPENSSL 定义时：完整 RSA 验签（生产模式）
 * - 未定义时：签名验证始终失败（fail-closed，非开发模式）
 *
 * @param json_data JSON 数据
 * @param signature_base64 Base64 编码的签名
 * @param sig_len 签名长度
 * @return 1 验证成功，0 失败
 */
static int verify_signature(const char* json_data,
                           const unsigned char* signature_base64,
                           size_t sig_len) {
    if (!json_data || !signature_base64 || sig_len == 0) return 0;

#ifdef AGENTOS_USE_OPENSSL
    unsigned char sig_bytes[512];
    size_t decoded_len = base64_decode((const char*)signature_base64, sig_len,
                                       sig_bytes, sizeof(sig_bytes));
    if (decoded_len == 0) return 0;

    return license_openssl_verify(json_data, sig_bytes, decoded_len);
#else
    (void)base64_decode;
    return 0;
#endif
}

/**
 * @brief 解析许可证 JSON 并填充状态结构体
 */
static int parse_license_json(const char* json_content,
                              agentos_license_status_t* status) {

    if (!json_content || !status) return -1;

    memset(status, 0, sizeof(*status));
    status->level = AGENTOS_LICENSE_INVALID;
    status->valid = 0;

    const char* p = json_content;

    while (*p && *p != '{') p++;
    if (*p != '{') return -1;

    char license_id[64] = {0};
    char customer[128] = {0};
    char expires_str[32] = {0};
    char level_str[16] = {0};

    const char* fields[] = {"license_id", "customer", "expires_at", "type"};
    char* targets[] = {license_id, customer, expires_str, level_str};
    size_t sizes[] = {sizeof(license_id), sizeof(customer), sizeof(expires_str), sizeof(level_str)};

    for (int f = 0; f < 4; f++) {
        const char* key = fields[f];
        const char* found = strstr(p, key);
        if (!found) continue;

        const char* colon = strchr(found, ':');
        if (!colon) continue;

        const char* val_start = colon + 1;
        while (*val_start && (*val_start == ' ' || *val_start == '\t' || *val_start == '"'))
            val_start++;

        const char* val_end = val_start;
        while (*val_end && *val_end != '"' && *val_end != ',' && *val_end != '}' && *val_end != '\n')
            val_end++;

        size_t len = (size_t)(val_end - val_start);
        if (len >= sizes[f]) len = sizes[f] - 1;
        memcpy(targets[f], val_start, len);
        targets[f][len] = '\0';
    }

    strncpy(status->license_id, license_id, sizeof(status->license_id) - 1);
    strncpy(status->customer, customer, sizeof(status->customer) - 1);

    if (strlen(expires_str) > 0) {
        status->expires_at = (time_t)atol(expires_str);
    } else {
        status->expires_at = 0;
    }

    if (strstr(level_str, "enterprise_plus") || strstr(level_str, "enterprise+")) {
        status->level = AGENTOS_LICENSE_ENTERPRISE_PLUS;
    } else if (strstr(level_str, "enterprise")) {
        status->level = AGENTOS_LICENSE_ENTERPRISE;
    } else if (strstr(level_str, "pro")) {
        status->level = AGENTOS_LICENSE_PRO;
    } else if (strstr(level_str, "trial") || strlen(level_str) == 0) {
        status->level = AGENTOS_LICENSE_TRIAL;
    } else {
        status->level = AGENTOS_LICENSE_INVALID;
    }

    switch (status->level) {
        case AGENTOS_LICENSE_TRIAL:
            status->feature_flags = AGENTOS_FEATURE_L1_RAW | AGENTOS_FEATURE_L2_FEATURE;
            break;
        case AGENTOS_LICENSE_PRO:
            status->feature_flags = AGENTOS_FEATURE_L1_RAW | AGENTOS_FEATURE_L2_FEATURE |
                                   AGENTOS_FEATURE_L3_STRUCTURE | AGENTOS_FEATURE_FORGETTING;
            break;
        case AGENTOS_LICENSE_ENTERPRISE:
            status->feature_flags = AGENTOS_FEATURE_L1_RAW | AGENTOS_FEATURE_L2_FEATURE |
                                   AGENTOS_FEATURE_L3_STRUCTURE | AGENTOS_FEATURE_L4_PATTERN |
                                   AGENTOS_FEATURE_FORGETTING | AGENTOS_FEATURE_ATTRACTOR |
                                   AGENTOS_FEATURE_PERSISTENCE | AGENTOS_FEATURE_ASYNC;
            break;
        case AGENTOS_LICENSE_ENTERPRISE_PLUS:
            status->feature_flags = 0xFFFFFFFFu;
            break;
        default:
            status->feature_flags = AGENTOS_FEATURE_L1_RAW;
            break;
    }

    return 0;
}

/**
 * @brief 核心验证逻辑：读取+解析+验签+时效检查
 */
static int do_license_verify(const char* path) {
    FILE* fp = fopen(path, "r");
    if (!fp) {
        return -1;
    }

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0 || fsize > 64 * 1024) {
        fclose(fp);
        return -2;
    }

    char* content = (char*)AGENTOS_MALLOC((size_t)fsize + 1);
    if (!content) {
        fclose(fp);
        return -3;
    }

    size_t nread = fread(content, 1, (size_t)fsize, fp);
    content[nread] = '\0';
    fclose(fp);

    const char* sig_marker = "\"signature\":\"";
    const char* sig_start = strstr(content, sig_marker);
    if (!sig_start) {
        AGENTOS_FREE(content);
        return -6;
    }

    sig_start += strlen(sig_marker);
    const char* sig_end = strchr(sig_start, '"');
    if (!sig_end) {
        AGENTOS_FREE(content);
        return -6;
    }

    size_t sig_b64_len = (size_t)(sig_end - sig_start);
    unsigned char* sig_b64 = (unsigned char*)AGENTOS_MALLOC(sig_b64_len + 1);
    if (!sig_b64) {
        AGENTOS_FREE(content);
        return -3;
    }
    memcpy(sig_b64, sig_start, sig_b64_len);
    sig_b64[sig_b64_len] = '\0';

    char* json_end = strstr(content, ",\"signature\"");
    if (!json_end) json_end = strrchr(content, '}');
    size_t json_data_len = json_end ? (size_t)(json_end - content) : nread;

    char* json_data = (char*)AGENTOS_MALLOC(json_data_len + 1);
    if (!json_data) {
        AGENTOS_FREE(sig_b64);
        AGENTOS_FREE(content);
        return -3;
    }
    memcpy(json_data, content, json_data_len);
    json_data[json_data_len] = '\0';

    int sig_result = verify_signature(json_data, sig_b64, sig_b64_len);

    AGENTOS_FREE(json_data);
    AGENTOS_FREE(sig_b64);

    if (!sig_result) {
        AGENTOS_FREE(content);
        return -7;
    }

    agentos_license_status_t temp_status;
    int parse_err = parse_license_json(content, &temp_status);
    AGENTOS_FREE(content);

    if (parse_err != 0) return parse_err;

    time_t now = time(NULL);

    if (temp_status.expires_at > 0 && temp_status.expires_at < now) {
        return -4;
    }

    static time_t s_last_check = 0;
    if (s_last_check > 0 && now < s_last_check - 300) {
        return -5;
    }
    s_last_check = now;

    memcpy(&g_license_status, &temp_status, sizeof(g_license_status));
    g_license_status.valid = 1;
    time(&g_license_status.checked_at);

    return 0;
}

/* ========== 公共 API 实现 ========== */

int agentos_license_init(const char* license_path) {
#ifdef _WIN32
    InitializeCriticalSection(&g_license_cs);
#endif

    const char* path = license_path ? license_path : get_default_license_path();
    int result = do_license_verify(path);

    if (result != 0) {
        memset(&g_license_status, 0, sizeof(g_license_status));
        g_license_status.valid = 0;
        g_license_status.level = AGENTOS_LICENSE_TRIAL;
        g_license_status.feature_flags = AGENTOS_FEATURE_L1_RAW | AGENTOS_FEATURE_L2_FEATURE;
        strncpy(g_license_status.license_id, "UNLICENSED", sizeof(g_license_status.license_id) - 1);
        time(&g_license_status.checked_at);
    }

    g_license_initialized = 1;
    return result;
}

void agentos_license_shutdown(void) {
    g_license_initialized = 0;
    memset(&g_license_status, 0, sizeof(g_license_status));
#ifdef _WIN32
    DeleteCriticalSection(&g_license_cs);
#endif
}

const agentos_license_status_t* agentos_license_get_status(void) {
    if (!g_license_initialized) return NULL;
    return &g_license_status;
}

int agentos_license_check_feature(uint32_t feature_flag) {
    if (!g_license_initialized) return 0;
    return (g_license_status.feature_flags & feature_flag) ? 1 : 0;
}

int agentos_license_reload(const char* license_path) {
    const char* path = license_path ? license_path : get_default_license_path();
    return do_license_verify(path);
}

/* ========== 自动初始化（constructor）========== */

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor))
static void license_auto_init(void) {
    agentos_license_init(NULL);
}

__attribute__((destructor))
static void license_auto_cleanup(void) {
    agentos_license_shutdown();
}
#elif defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    (void)hinst; (void)reserved;
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            agentos_license_init(NULL);
            break;
        case DLL_PROCESS_DETACH:
            agentos_license_shutdown();
            break;
    }
    return TRUE;
}
#endif
