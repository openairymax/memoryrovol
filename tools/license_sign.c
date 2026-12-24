/**
 * @file license_sign.c
 * @brief MemoryRovol 许可证签发工具
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 使用方法:
 *   ./license_sign --key <private.pem> --level <trial|pro|enterprise|enterprise_plus> \
 *                   --customer <name> --expires <days> --output <license.lic>
 */

#include <getopt.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *level_names[] = {"trial", "pro", "enterprise", "enterprise_plus"};

static const uint32_t level_flags[] = {(1u << 0) | (1u << 1),
                                       (1u << 0) | (1u << 1) | (1u << 2) | (1u << 4),
                                       (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5) |
                                           (1u << 6) | (1u << 7),
                                       0xFFFFFFFF};

static int level_from_name(const char *name)
{
    for (int i = 0; i < 4; i++)
    {
        if (strcmp(name, level_names[i]) == 0)
            return i;
    }
    return -1;
}

static int json_escape(const char *src, char *dst, size_t cap)
{
    if (!src || !dst || cap == 0)
        return -1;
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *) src; *p; p++)
    {
        unsigned char c = *p;
        if (c == '"' || c == '\\')
        {
            if (o + 2 >= cap)
                return -1;
            dst[o++] = '\\';
            dst[o++] = (char) c;
        }
        else if (c < 0x20)
        {
            if (o + 6 >= cap)
                return -1;
            static const char hex[] = "0123456789abcdef";
            dst[o++] = '\\';
            dst[o++] = 'u';
            dst[o++] = '0';
            dst[o++] = '0';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 0x0F];
        }
        else
        {
            if (o + 1 >= cap)
                return -1;
            dst[o++] = (char) c;
        }
    }
    dst[o] = '\0';
    return 0;
}

static size_t base64_encode(const unsigned char *src, size_t src_len, char *dst, size_t dst_size)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t            out   = 0;
    unsigned int      buf   = 0;
    int               bits  = 0;

    for (size_t i = 0; i < src_len && out + 4 < dst_size; i++)
    {
        buf = (buf << 8) | src[i];
        bits += 8;
        while (bits >= 6 && out + 2 < dst_size)
        {
            bits -= 6;
            dst[out++] = b64[(buf >> bits) & 0x3F];
        }
    }
    if (bits > 0 && out + 2 < dst_size)
    {
        dst[out++] = b64[(buf << (6 - bits)) & 0x3F];
    }
    while (out % 4 != 0 && out < dst_size)
    {
        dst[out++] = '=';
    }
    dst[out] = '\0';
    return out;
}

int main(int argc, char *argv[])
{
    const char *key_path     = NULL;
    const char *level_str    = NULL;
    const char *customer     = "UNSPECIFIED";
    int         expires_days = 365;
    const char *output_path  = NULL;
    const char *license_id   = NULL;

    static struct option long_options[] = {{"key", required_argument, 0, 'k'},
                                           {"level", required_argument, 0, 'l'},
                                           {"customer", required_argument, 0, 'c'},
                                           {"expires", required_argument, 0, 'e'},
                                           {"output", required_argument, 0, 'o'},
                                           {"id", required_argument, 0, 'i'},
                                           {"help", no_argument, 0, 'h'},
                                           {0, 0, 0, 0}};

    int opt;
    while ((opt = getopt_long(argc, argv, "k:l:c:e:o:i:h", long_options, NULL)) != -1)
    {
        switch (opt)
        {
        case 'k':
            key_path = optarg;
            break;
        case 'l':
            level_str = optarg;
            break;
        case 'c':
            customer = optarg;
            break;
        case 'e':
            expires_days = atoi(optarg);
            break;
        case 'o':
            output_path = optarg;
            break;
        case 'i':
            license_id = optarg;
            break;
        case 'h':
            printf("Usage: %s --key <private.pem> --level <level> [options]\n", argv[0]);
            printf("Levels: trial, pro, enterprise, enterprise_plus\n");
            printf("Options:\n");
            printf("  --customer <name>   Customer name (default: UNSPECIFIED)\n");
            printf("  --expires <days>    Expiration in days from now (default: 365)\n");
            printf("  --output <path>     Output license file path\n");
            printf("  --id <license_id>   License ID (auto-generated if omitted)\n");
            return 0;
        default:
            fprintf(stderr, "Use --help for usage\n");
            return 1;
        }
    }

    if (!key_path || !level_str)
    {
        fprintf(stderr, "Error: --key and --level are required\n");
        return 1;
    }

    int level = level_from_name(level_str);
    if (level < 0)
    {
        fprintf(stderr, "Error: invalid level '%s'. Use: trial, pro, enterprise, enterprise_plus\n", level_str);
        return 1;
    }

    FILE *key_fp = fopen(key_path, "r");
    if (!key_fp)
    {
        fprintf(stderr, "Error: cannot open private key file: %s\n", key_path);
        return 1;
    }

    EVP_PKEY *pkey = PEM_read_PrivateKey(key_fp, NULL, NULL, NULL);
    fclose(key_fp);
    if (!pkey)
    {
        fprintf(stderr, "Error: failed to read private key (OpenSSL error)\n");
        ERR_print_errors_fp(stderr);
        return 1;
    }

    time_t now        = time(NULL);
    time_t expires_at = now + (time_t) expires_days * 86400;

    char lic_id_buf[64];
    if (!license_id)
    {
        snprintf(lic_id_buf, sizeof(lic_id_buf), "MR-%ld-%d", (long) now, level);
        license_id = lic_id_buf;
    }

    char esc_id[256];
    char esc_customer[512];
    if (json_escape(license_id, esc_id, sizeof(esc_id)) != 0 ||
        json_escape(customer, esc_customer, sizeof(esc_customer)) != 0)
    {
        fprintf(stderr, "Error: license fields too large or unsupported\n");
        EVP_PKEY_free(pkey);
        return 1;
    }

    char json_payload[4096];
    int  json_len = snprintf(json_payload,
                            sizeof(json_payload),
                            "{"
                             "\"license_id\":\"%s\","
                             "\"customer\":\"%s\","
                             "\"type\":\"%s\","
                             "\"issued_at\":%ld,"
                             "\"expires_at\":%ld"
                             "}",
                            esc_id,
                            esc_customer,
                            level_names[level],
                            (long) now,
                            (long) expires_at);

    if (json_len < 0 || (size_t) json_len >= sizeof(json_payload))
    {
        fprintf(stderr, "Error: license payload too large\n");
        EVP_PKEY_free(pkey);
        return 1;
    }

    EVP_MD_CTX *md_ctx = EVP_MD_CTX_new();
    if (!md_ctx)
    {
        EVP_PKEY_free(pkey);
        return 1;
    }

    if (EVP_DigestSignInit(md_ctx, NULL, EVP_sha256(), NULL, pkey) <= 0)
    {
        fprintf(stderr, "Error: DigestSignInit failed\n");
        EVP_MD_CTX_free(md_ctx);
        EVP_PKEY_free(pkey);
        return 1;
    }

    if (EVP_DigestSignUpdate(md_ctx, json_payload, (size_t) json_len) <= 0)
    {
        fprintf(stderr, "Error: DigestSignUpdate failed\n");
        EVP_MD_CTX_free(md_ctx);
        EVP_PKEY_free(pkey);
        return 1;
    }

    size_t sig_len = 0;
    if (EVP_DigestSignFinal(md_ctx, NULL, &sig_len) <= 0)
    {
        fprintf(stderr, "Error: DigestSignFinal (size query) failed\n");
        EVP_MD_CTX_free(md_ctx);
        EVP_PKEY_free(pkey);
        return 1;
    }

    unsigned char *signature = (unsigned char *) malloc(sig_len);
    if (!signature)
    {
        EVP_MD_CTX_free(md_ctx);
        EVP_PKEY_free(pkey);
        return 1;
    }

    if (EVP_DigestSignFinal(md_ctx, signature, &sig_len) <= 0)
    {
        fprintf(stderr, "Error: DigestSignFinal failed\n");
        free(signature);
        EVP_MD_CTX_free(md_ctx);
        EVP_PKEY_free(pkey);
        return 1;
    }

    EVP_MD_CTX_free(md_ctx);
    EVP_PKEY_free(pkey);

    char sig_b64[1024];
    char payload_b64[6144];
    base64_encode(signature, sig_len, sig_b64, sizeof(sig_b64));
    base64_encode((const unsigned char *) json_payload, (size_t) json_len, payload_b64, sizeof(payload_b64));
    free(signature);

    char output_buf[8192];
    int  output_len = snprintf(output_buf,
                              sizeof(output_buf),
                               "{\"payload\":\"%s\",\"signature\":\"%s\"}\n",
                              payload_b64,
                              sig_b64);

    if (output_len < 0 || (size_t) output_len >= sizeof(output_buf))
    {
        fprintf(stderr, "Error: output too large\n");
        return 1;
    }

    const char *out_path = output_path ? output_path : "license.lic";
    FILE       *out_fp   = fopen(out_path, "w");
    if (!out_fp)
    {
        fprintf(stderr, "Error: cannot open output file: %s\n", out_path);
        return 1;
    }
    fwrite(output_buf, 1, (size_t) output_len, out_fp);
    fclose(out_fp);

    printf("License signed successfully: %s\n", out_path);
    printf("  Level: %s (flags: 0x%08X)\n", level_names[level], level_flags[level]);
    printf("  Customer: %s\n", customer);
    printf("  License ID: %s\n", license_id);
    printf("  Expires: %ld (%d days from now)\n", (long) expires_at, expires_days);

    return 0;
}
