/*
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 * SPDX-FileCopyrightText: 2026 SPHARX Ltd.
 * SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0
 *
 * MemoryRovol License Signing Tool (R-09-61)
 *
 * 使用 RSA-4096 私钥对许可证 JSON 进行 SHA-256 签名，
 * 生成可供 MemoryRovol 离线验证的许可证文件。
 *
 * 用法:
 *   license_signer <config.json> <private_key.pem> <output.lic>
 *
 * 输入 config.json 格式:
 *   {
 *     "license_id": "MRV-2026-0001",
 *     "customer":    "Example Corp",
 *     "type":         "enterprise",
 *     "expires_at":   "1735689600"
 *   }
 *
 * 输出 .lic 文件格式:
 *   {
 *     "license_id": "MRV-2026-0001",
 *     "customer":    "Example Corp",
 *     "type":         "enterprise",
 *     "expires_at":   "1735689600",
 *     "signature":    "<base64-encoded RSA-4096 SHA-256 signature>"
 *   }
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef AGENTOS_USE_OPENSSL
    #include <openssl/bio.h>
    #include <openssl/buffer.h>
    #include <openssl/err.h>
    #include <openssl/evp.h>
    #include <openssl/pem.h>
#endif

#define LICENSE_SIGNER_VERSION "1.0.0"
#define MAX_LICENSE_SIZE (64 * 1024)

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "MemoryRovol License Signing Tool v%s\n"
            "Usage: %s <config.json> <private_key.pem> <output.lic>\n"
            "\n"
            "Arguments:\n"
            "  config.json      License configuration (license_id, customer, type, expires_at)\n"
            "  private_key.pem  RSA-4096 private key in PEM format\n"
            "  output.lic       Output signed license file path\n"
            "\n"
            "License types:\n"
            "  trial           14-day trial, L1+L2 only, 100 records max, 3s write delay\n"
            "  pro             L1+L2+L3+Forgetting\n"
            "  enterprise      L1+L2+L3+L4+Forgetting+Attractor+Persistence+Async\n"
            "  enterprise_plus  All features unlocked\n"
            "\n"
            "Example:\n"
            "  %s license_config.json ../secrets/memoryrovol_private.pem customer.lic\n",
            LICENSE_SIGNER_VERSION,
            prog,
            prog);
}

static char *read_file(const char *path, long *out_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
    {
        fprintf(stderr, "ERROR: Cannot open file: %s\n", path);
        return NULL;
    }

    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (size <= 0 || size > MAX_LICENSE_SIZE)
    {
        fprintf(stderr, "ERROR: File too large or empty: %s (%ld bytes)\n", path, size);
        fclose(fp);
        return NULL;
    }

    char *data = (char *) malloc((size_t) size + 1);
    if (!data)
    {
        fprintf(stderr, "ERROR: Memory allocation failed\n");
        fclose(fp);
        return NULL;
    }

    size_t read_bytes = fread(data, 1, (size_t) size, fp);
    fclose(fp);
    data[read_bytes] = '\0';

    if (out_size)
        *out_size = (long) read_bytes;
    return data;
}

static int validate_config(const char *json, size_t len)
{
    if (!json || len < 10)
        return 0;

    const char *required[] = {"license_id", "customer", "type", "expires_at"};
    for (int i = 0; i < 4; i++)
    {
        if (!strstr(json, required[i]))
        {
            fprintf(stderr, "ERROR: Missing required field: \"%s\"\n", required[i]);
            return 0;
        }
    }

    const char *type_pos = strstr(json, "type");
    if (type_pos)
    {
        const char *valid_types[] = {"trial", "pro", "enterprise", "enterprise_plus", "enterprise+"};
        int         found         = 0;
        for (int i = 0; i < 5; i++)
        {
            if (strstr(type_pos, valid_types[i]))
            {
                found = 1;
                break;
            }
        }
        if (!found)
        {
            fprintf(stderr, "ERROR: Invalid license type\n");
            return 0;
        }
    }

    return 1;
}

static char *base64_encode(const unsigned char *data, size_t len)
{
#ifdef AGENTOS_USE_OPENSSL
    BIO *b64 = BIO_new(BIO_f_base64());
    BIO *mem = BIO_new(BIO_s_mem());
    b64      = BIO_push(b64, mem);
    BIO_set_flags(b64, BIO_FLAGS_BASE64_NO_NL);
    BIO_write(b64, data, (int) len);
    BIO_flush(b64);

    BUF_MEM *bptr;
    BIO_get_mem_ptr(b64, &bptr);
    char *result = (char *) malloc(bptr->length + 1);
    if (result)
    {
        memcpy(result, bptr->data, bptr->length);
        result[bptr->length] = '\0';
    }
    BIO_free_all(b64);
    return result;
#else
    static const char *table   = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t             out_len = ((len + 2) / 3) * 4;
    char              *out     = (char *) malloc(out_len + 1);
    if (!out)
        return NULL;

    size_t i, j;
    for (i = 0, j = 0; i < len; i += 3)
    {
        unsigned int val = (unsigned int) ((unsigned char) data[i]) << 16;
        if (i + 1 < len)
            val |= (unsigned int) ((unsigned char) data[i + 1]) << 8;
        if (i + 2 < len)
            val |= (unsigned int) ((unsigned char) data[i + 2]);

        out[j++] = table[(val >> 18) & 0x3F];
        out[j++] = table[(val >> 12) & 0x3F];
        out[j++] = (i + 1 < len) ? table[(val >> 6) & 0x3F] : '=';
        out[j++] = (i + 2 < len) ? table[val & 0x3F] : '=';
    }
    out[j] = '\0';
    return out;
#endif
}

static int sign_license(
    const char *json_data, size_t json_len, const char *pem_path, unsigned char **out_sig, size_t *out_sig_len)
{
#ifdef AGENTOS_USE_OPENSSL
    FILE *key_fp = fopen(pem_path, "r");
    if (!key_fp)
    {
        fprintf(stderr, "ERROR: Cannot open private key: %s\n", pem_path);
        return -1;
    }

    EVP_PKEY *pkey = PEM_read_PrivateKey(key_fp, NULL, NULL, NULL);
    fclose(key_fp);

    if (!pkey)
    {
        fprintf(stderr, "ERROR: Failed to read RSA private key from: %s\n", pem_path);
        ERR_print_errors_fp(stderr);
        return -2;
    }

    EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
    if (!mdctx)
    {
        EVP_PKEY_free(pkey);
        return -3;
    }

    int            ret     = -4;
    size_t         sig_len = 0;
    unsigned char *sig     = NULL;

    if (EVP_DigestSignInit(mdctx, NULL, EVP_sha256(), NULL, pkey) == 1 &&
        EVP_DigestSignUpdate(mdctx, json_data, json_len) == 1)
    {

        if (EVP_DigestSignFinal(mdctx, NULL, &sig_len) == 1)
        {
            sig = (unsigned char *) OPENSSL_malloc(sig_len);
            if (sig && EVP_DigestSignFinal(mdctx, sig, &sig_len) == 1)
            {
                *out_sig     = sig;
                *out_sig_len = sig_len;
                ret          = 0;
            }
            else
            {
                OPENSSL_free(sig);
            }
        }
    }

    EVP_MD_CTX_free(mdctx);
    EVP_PKEY_free(pkey);

    if (ret != 0)
    {
        fprintf(stderr, "ERROR: Signing failed\n");
        ERR_print_errors_fp(stderr);
    }
    return ret;
#else
    (void) json_data;
    (void) json_len;
    (void) pem_path;
    (void) out_sig;
    (void) out_sig_len;
    fprintf(stderr, "ERROR: This tool requires OpenSSL. Rebuild with -DAGENTOS_USE_OPENSSL.\n");
    return -99;
#endif
}

static int write_license(const char *path, const char *json_data, size_t json_len, const char *signature_b64)
{
    FILE *fp = fopen(path, "w");
    if (!fp)
    {
        fprintf(stderr, "ERROR: Cannot write output file: %s\n", path);
        return -1;
    }

    size_t sig_start = 0;
    for (size_t i = json_len - 1; i > 0; i--)
    {
        if (json_data[i] == '}')
        {
            sig_start = i;
            break;
        }
    }

    fwrite(json_data, 1, sig_start, fp);
    fprintf(fp, ",\n  \"signature\": \"%s\"\n}", signature_b64);

    fclose(fp);
    printf("SUCCESS: Signed license written to: %s\n", path);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4)
    {
        print_usage(argv[0]);
        return 1;
    }

    const char *config_path = argv[1];
    const char *key_path    = argv[2];
    const char *output_path = argv[3];

    long  config_size = 0;
    char *config_data = read_file(config_path, &config_size);
    if (!config_data)
        return 2;

    if (!validate_config(config_data, (size_t) config_size))
    {
        free(config_data);
        return 3;
    }

    printf("INFO: Signing license config (%ld bytes)...\n", config_size);

    unsigned char *signature = NULL;
    size_t         sig_len   = 0;

    if (sign_license(config_data, (size_t) config_size, key_path, &signature, &sig_len) != 0)
    {
        free(config_data);
        return 4;
    }

    printf("INFO: Signature generated: %zu bytes\n", sig_len);

    char *sig_b64 = base64_encode(signature, sig_len);
    if (!sig_b64)
    {
        fprintf(stderr, "ERROR: Base64 encoding failed\n");
#ifdef AGENTOS_USE_OPENSSL
        OPENSSL_free(signature);
#endif
        free(config_data);
        return 5;
    }

    printf("INFO: Signature (Base64): %s\n", sig_b64);

    int result = write_license(output_path, config_data, (size_t) config_size, sig_b64);

    free(sig_b64);
#ifdef AGENTOS_USE_OPENSSL
    OPENSSL_free(signature);
#else
    free(signature);
#endif
    free(config_data);

    return result;
}
