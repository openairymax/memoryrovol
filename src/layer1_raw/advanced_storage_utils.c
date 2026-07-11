/**
 * @file advanced_storage_utils.c
 * @brief L1 增强存储工具函数实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "advanced_storage_utils.h"

#include "airy_rt.h"
#include "logger.h"

#include <stdio.h>
#include <string.h>

/* 基础库兼容性层 */
#include "memory_compat.h"

/* 压缩库 */
#include <zstd.h>

/* 加密库 */
#include <openssl/evp.h>

/* ==================== 哈希函数 ==================== */

airy_err_t advanced_storage_generate_hash(const void *data, size_t data_len, char **out_hash)
{
    if (!data || data_len == 0 || !out_hash)
        return AIRY_EINVAL;

    EVP_MD_CTX *mdctx = EVP_MD_CTX_new();
    if (!mdctx)
    {
        AIRY_LOG_ERROR("Failed to create EVP_MD_CTX");
        return AIRY_ENOMEM;
    }

    if (EVP_DigestInit_ex(mdctx, EVP_sha256(), NULL) != 1)
    {
        AIRY_LOG_ERROR("Failed to initialize digest");
        EVP_MD_CTX_free(mdctx);
        return AIRY_EINVAL;
    }

    if (EVP_DigestUpdate(mdctx, data, data_len) != 1)
    {
        AIRY_LOG_ERROR("Failed to update digest");
        EVP_MD_CTX_free(mdctx);
        return AIRY_EINVAL;
    }

    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int  hash_len = 0;
    if (EVP_DigestFinal_ex(mdctx, hash, &hash_len) != 1)
    {
        AIRY_LOG_ERROR("Failed to finalize digest");
        EVP_MD_CTX_free(mdctx);
        return AIRY_EINVAL;
    }

    EVP_MD_CTX_free(mdctx);

    /* 转换为十六进制字符串 */
    char *hex_hash = (char *) AIRY_MALLOC(hash_len * 2 + 1);
    if (!hex_hash)
    {
        AIRY_LOG_ERROR("Failed to allocate hex hash buffer");
        return AIRY_ENOMEM;
    }

    for (unsigned int i = 0; i < hash_len; i++)
    {
        snprintf(hex_hash + i * 2, 3, "%02x", hash[i]);
    }
    hex_hash[hash_len * 2] = '\0';

    *out_hash = hex_hash;
    return AIRY_SUCCESS;
}

int advanced_storage_verify_hash(const void *data, size_t data_len, const char *expected_hash)
{
    if (!data || !expected_hash)
        return 0;

    char           *actual_hash = NULL;
    airy_err_t err         = advanced_storage_generate_hash(data, data_len, &actual_hash);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to generate integrity hash for verification");
        return 0;
    }

    int result = (strcmp(actual_hash, expected_hash) == 0);
    AIRY_FREE(actual_hash);

    if (!result)
    {
        AIRY_LOG_WARN("Data integrity verification failed");
    }

    return result;
}

/* ==================== 压缩函数 ==================== */

airy_err_t advanced_storage_compress(const void             *data,
                                          size_t                  data_len,
                                          compression_algorithm_t algorithm,
                                          int                     level,
                                          void                  **out_compressed,
                                          size_t                 *out_compressed_len)
{
    if (!data || data_len == 0 || !out_compressed || !out_compressed_len)
    {
        return AIRY_EINVAL;
    }

    /* 对于小数据，直接复制而不压缩 */
    if (data_len < 128)
    {
        void *copy = AIRY_MALLOC(data_len);
        if (!copy)
            return AIRY_ENOMEM;
        AIRY_MEMCPY_SAFE(copy, data, data_len, data_len);
        *out_compressed     = copy;
        *out_compressed_len = data_len;
        return AIRY_SUCCESS;
    }

    switch (algorithm)
    {
    case COMPRESSION_ZSTD:
    {
        size_t max_compressed_size = ZSTD_compressBound(data_len);
        void  *compressed          = AIRY_MALLOC(max_compressed_size);
        if (!compressed)
            return AIRY_ENOMEM;

        size_t compressed_size = ZSTD_compress(compressed, max_compressed_size, data, data_len, level);
        if (ZSTD_isError(compressed_size))
        {
            AIRY_FREE(compressed);
            AIRY_LOG_ERROR("ZSTD compression failed: %s", ZSTD_getErrorName(compressed_size));
            return AIRY_EINVAL;
        }

        /* 重新分配内存以节省空间 */
        void *optimized = AIRY_REALLOC(compressed, compressed_size);
        if (!optimized)
        {
            AIRY_FREE(compressed);
            return AIRY_ENOMEM;
        }

        *out_compressed     = optimized;
        *out_compressed_len = compressed_size;
        break;
    }

    case COMPRESSION_NONE:
    default:
    {
        void *copy = AIRY_MALLOC(data_len);
        if (!copy)
            return AIRY_ENOMEM;
        AIRY_MEMCPY_SAFE(copy, data, data_len, data_len);
        *out_compressed     = copy;
        *out_compressed_len = data_len;
        break;
    }
    }

    return AIRY_SUCCESS;
}

airy_err_t advanced_storage_decompress(const void             *compressed_data,
                                            size_t                  compressed_len,
                                            compression_algorithm_t algorithm,
                                            size_t                  original_len,
                                            void                  **out_data,
                                            size_t                 *out_data_len)
{
    if (!compressed_data || compressed_len == 0 || !out_data || !out_data_len)
    {
        return AIRY_EINVAL;
    }

    switch (algorithm)
    {
    case COMPRESSION_ZSTD:
    {
        size_t decompressed_size =
            original_len > 0 ? original_len : ZSTD_getFrameContentSize(compressed_data, compressed_len);
        if (decompressed_size == ZSTD_CONTENTSIZE_ERROR || decompressed_size == ZSTD_CONTENTSIZE_UNKNOWN)
        {
            if (compressed_len > SIZE_MAX / 4)
                return AIRY_EINVAL;
            decompressed_size = compressed_len * 4;
        }

        void *decompressed = AIRY_MALLOC(decompressed_size);
        if (!decompressed)
            return AIRY_ENOMEM;

        size_t actual_size = ZSTD_decompress(decompressed, decompressed_size, compressed_data, compressed_len);
        if (ZSTD_isError(actual_size))
        {
            AIRY_FREE(decompressed);
            AIRY_LOG_ERROR("ZSTD decompression failed: %s", ZSTD_getErrorName(actual_size));
            return AIRY_EINVAL;
        }

        /* 重新分配内存以节省空间 */
        void *optimized = AIRY_REALLOC(decompressed, actual_size);
        if (!optimized)
        {
            AIRY_FREE(decompressed);
            return AIRY_ENOMEM;
        }

        *out_data     = optimized;
        *out_data_len = actual_size;
        break;
    }

    case COMPRESSION_NONE:
    default:
    {
        void *copy = AIRY_MALLOC(compressed_len);
        if (!copy)
            return AIRY_ENOMEM;
        AIRY_MEMCPY_SAFE(copy, compressed_data, compressed_len, compressed_len);
        *out_data     = copy;
        *out_data_len = compressed_len;
        break;
    }
    }

    return AIRY_SUCCESS;
}

/* ==================== 加密函数 ==================== */

airy_err_t advanced_storage_encrypt(const void            *plaintext,
                                         size_t                 plaintext_len,
                                         encryption_algorithm_t algorithm,
                                         const uint8_t         *key,
                                         size_t                 key_len,
                                         const uint8_t         *iv,
                                         size_t                 iv_len,
                                         void                 **out_ciphertext,
                                         size_t                *out_ciphertext_len,
                                         uint8_t              **out_tag,
                                         size_t                *out_tag_len)
{
    if (!plaintext || plaintext_len == 0 || !key || !iv || !out_ciphertext || !out_ciphertext_len)
    {
        return AIRY_EINVAL;
    }

    if (algorithm == ENCRYPTION_NONE)
    {
        void *copy = AIRY_MALLOC(plaintext_len);
        if (!copy)
            return AIRY_ENOMEM;
        AIRY_MEMCPY_SAFE(copy, plaintext, plaintext_len, plaintext_len);
        *out_ciphertext     = copy;
        *out_ciphertext_len = plaintext_len;
        if (out_tag)
            *out_tag = NULL;
        if (out_tag_len)
            *out_tag_len = 0;
        return AIRY_SUCCESS;
    }

    if (algorithm == ENCRYPTION_AES_256_GCM)
    {
        if (key_len != 32)
        {
            AIRY_LOG_ERROR("AES-256-GCM requires 32-byte key");
            return AIRY_EINVAL;
        }
        if (iv_len != 12)
        {
            AIRY_LOG_ERROR("AES-256-GCM requires 12-byte IV");
            return AIRY_EINVAL;
        }

        EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
        if (!ctx)
        {
            AIRY_LOG_ERROR("Failed to create EVP_CIPHER_CTX");
            return AIRY_ENOMEM;
        }

        /* 初始化加密操作 */
        if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, iv) != 1)
        {
            AIRY_LOG_ERROR("Failed to initialize encryption");
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }

        /* 分配密文缓冲区（明文长度 + 块大小） */
        size_t ciphertext_len = plaintext_len + EVP_CIPHER_CTX_block_size(ctx);
        void  *ciphertext     = AIRY_MALLOC(ciphertext_len);
        if (!ciphertext)
        {
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_ENOMEM;
        }

        int len = 0;
        if (EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext, plaintext_len) != 1)
        {
            AIRY_LOG_ERROR("Failed to encrypt data");
            AIRY_FREE(ciphertext);
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }
        ciphertext_len = len;

        /* 完成加密 */
        if (EVP_EncryptFinal_ex(ctx, (unsigned char *) ciphertext + len, &len) != 1)
        {
            AIRY_LOG_ERROR("Failed to finalize encryption");
            AIRY_FREE(ciphertext);
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }
        ciphertext_len += len;

        /* 获取认证标签 */
        uint8_t *tag     = NULL;
        size_t   tag_len = 16; /* GCM 标签长度 */
        if (out_tag && out_tag_len)
        {
            tag = (uint8_t *) AIRY_MALLOC(tag_len);
            if (!tag)
            {
                AIRY_FREE(ciphertext);
                EVP_CIPHER_CTX_free(ctx);
                return AIRY_ENOMEM;
            }

            if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, tag_len, tag) != 1)
            {
                AIRY_LOG_ERROR("Failed to get authentication tag");
                AIRY_FREE(ciphertext);
                AIRY_FREE(tag);
                EVP_CIPHER_CTX_free(ctx);
                return AIRY_EINVAL;
            }

            *out_tag     = tag;
            *out_tag_len = tag_len;
        }

        EVP_CIPHER_CTX_free(ctx);

        /* 重新分配内存以节省空间 */
        void *optimized = AIRY_REALLOC(ciphertext, ciphertext_len);
        if (!optimized)
        {
            AIRY_FREE(ciphertext);
            if (tag)
            {
                AIRY_FREE(tag);
                *out_tag = NULL;
            }
            return AIRY_ENOMEM;
        }

        *out_ciphertext     = optimized;
        *out_ciphertext_len = ciphertext_len;
        return AIRY_SUCCESS;
    }

    AIRY_LOG_ERROR("Unsupported encryption algorithm: %d", algorithm);
    return AIRY_ENOTSUP;
}

airy_err_t advanced_storage_decrypt(const void            *ciphertext,
                                         size_t                 ciphertext_len,
                                         encryption_algorithm_t algorithm,
                                         const uint8_t         *key,
                                         size_t                 key_len,
                                         const uint8_t         *iv,
                                         size_t                 iv_len,
                                         const uint8_t         *tag,
                                         size_t                 tag_len,
                                         void                 **out_plaintext,
                                         size_t                *out_plaintext_len)
{
    if (!ciphertext || ciphertext_len == 0 || !key || !iv || !out_plaintext || !out_plaintext_len)
    {
        return AIRY_EINVAL;
    }

    if (algorithm == ENCRYPTION_NONE)
    {
        void *copy = AIRY_MALLOC(ciphertext_len);
        if (!copy)
            return AIRY_ENOMEM;
        AIRY_MEMCPY_SAFE(copy, ciphertext, ciphertext_len, ciphertext_len);
        *out_plaintext     = copy;
        *out_plaintext_len = ciphertext_len;
        return AIRY_SUCCESS;
    }

    if (algorithm == ENCRYPTION_AES_256_GCM)
    {
        if (key_len != 32)
        {
            AIRY_LOG_ERROR("AES-256-GCM requires 32-byte key");
            return AIRY_EINVAL;
        }
        if (iv_len != 12)
        {
            AIRY_LOG_ERROR("AES-256-GCM requires 12-byte IV");
            return AIRY_EINVAL;
        }
        if (!tag || tag_len != 16)
        {
            AIRY_LOG_ERROR("AES-256-GCM requires 16-byte tag");
            return AIRY_EINVAL;
        }

        EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
        if (!ctx)
        {
            AIRY_LOG_ERROR("Failed to create EVP_CIPHER_CTX");
            return AIRY_ENOMEM;
        }

        /* 初始化解密操作 */
        if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, iv) != 1)
        {
            AIRY_LOG_ERROR("Failed to initialize decryption");
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }

        /* 设置认证标签 */
        if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, tag_len, (void *) tag) != 1)
        {
            AIRY_LOG_ERROR("Failed to set authentication tag");
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }

        /* 分配明文缓冲区 */
        size_t plaintext_len = ciphertext_len + EVP_CIPHER_CTX_block_size(ctx);
        void  *plaintext     = AIRY_MALLOC(plaintext_len);
        if (!plaintext)
        {
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_ENOMEM;
        }

        int len = 0;
        if (EVP_DecryptUpdate(ctx, plaintext, &len, ciphertext, ciphertext_len) != 1)
        {
            AIRY_LOG_ERROR("Failed to decrypt data");
            AIRY_FREE(plaintext);
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EINVAL;
        }
        plaintext_len = len;

        /* 完成解密 */
        int final_len = 0;
        if (EVP_DecryptFinal_ex(ctx, (unsigned char *) plaintext + len, &final_len) != 1)
        {
            AIRY_LOG_ERROR("Failed to finalize decryption or authentication failed");
            AIRY_FREE(plaintext);
            EVP_CIPHER_CTX_free(ctx);
            return AIRY_EAUTH; /* 认证失败 */
        }
        plaintext_len += final_len;

        EVP_CIPHER_CTX_free(ctx);

        /* 重新分配内存以节省空间 */
        void *optimized = AIRY_REALLOC(plaintext, plaintext_len);
        if (!optimized)
        {
            AIRY_FREE(plaintext);
            return AIRY_ENOMEM;
        }

        *out_plaintext     = optimized;
        *out_plaintext_len = plaintext_len;
        return AIRY_SUCCESS;
    }

    AIRY_LOG_ERROR("Unsupported encryption algorithm: %d", algorithm);
    return AIRY_ENOTSUP;
}
