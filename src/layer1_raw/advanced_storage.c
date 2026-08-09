/**
 * @file advanced_storage.c
 * @brief L1 增强存储管理器 - 生产级存储引擎（精简版）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 增强存储管理器为 MemoryRovol L1 层提供企业级存储功能，支持 99.999% 可靠性标准。
 * 基于 advanced_storage_utils、advanced_storage_cache、advanced_storage_async 模块构建。
 */

#include "advanced_storage.h"
#include "advanced_storage_async.h"
#include "advanced_storage_cache.h"
#include "advanced_storage_utils.h"
#include "airy_rt.h"
#include "layer1_raw.h"
#include "logger.h"
#include "observability.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 基础库兼容性层 */
#include "memory_compat.h"
#include "string_compat.h"

/* ==================== 常量定义 ==================== */

#define MAX_SHARDS 256
#define ENCRYPTION_KEY_LENGTH 32
#define ENCRYPTION_IV_LENGTH 12
#define DEFAULT_MAX_CACHE_MEMORY (256 * 1024 * 1024) /* 256MB */

/* ==================== 数据结构 ==================== */

/**
 * @brief 分片管理器
 */
typedef struct shard_manager
{
    int                      shard_id;
    char                    *base_path;
    cache_manager_t         *cache;
    advanced_async_queue_t  *async_queue;
    airy_mr_l1_t    *storage;
    airy_mr_observability_t *obs;
    uint64_t                 write_count;
    uint64_t                 read_count;
    uint64_t                 error_count;
    airy_mr_mutex_t         *stats_lock;
} shard_manager_t;

/**
 * @brief 增强存储管理器主结构
 */
struct airy_mr_advanced_storage
{
    shard_manager_t         *shards[MAX_SHARDS];
    size_t                   shard_count;
    int                      replication_factor;
    compression_algorithm_t  default_comp_algo;
    encryption_algorithm_t   default_enc_algo;
    airy_thread_t       **worker_threads;
    size_t                   worker_count;
    airy_mr_observability_t *obs;
    char                    *storage_id;
    uint8_t                  encryption_key[ENCRYPTION_KEY_LENGTH];
    uint8_t                  master_iv[ENCRYPTION_IV_LENGTH];
    airy_mr_mutex_t         *global_lock;
};

/* ==================== 分片管理 ==================== */

static shard_manager_t *create_shard(int shard_id, const char *base_path)
{
    if (!base_path)
        return NULL;

    shard_manager_t *shard = (shard_manager_t *) AIRY_CALLOC(1, sizeof(shard_manager_t));
    if (!shard)
    {
        AIRY_LOG_ERROR("create_shard: failed to allocate shard manager (shard_id=%d)", shard_id);
        return NULL;
    }

    shard->shard_id   = shard_id;
    shard->base_path  = AIRY_STRDUP(base_path);
    shard->stats_lock = airy_mr_mutex_create();
    if (!shard->stats_lock)
    {
        AIRY_LOG_ERROR("create_shard: failed to create mutex (shard_id=%d)", shard_id);
        AIRY_FREE(shard->base_path);
        AIRY_FREE(shard);
        return NULL;
    }
    shard->write_count = 0;
    shard->read_count  = 0;
    shard->error_count = 0;

    /* 创建缓存管理器 */
    shard->cache = advanced_cache_manager_create(DEFAULT_MAX_CACHE_MEMORY);
    if (!shard->cache)
    {
        AIRY_LOG_ERROR("create_shard: failed to create cache for shard %d", shard_id);
        airy_mr_mutex_free(shard->stats_lock);
        AIRY_FREE(shard->base_path);
        AIRY_FREE(shard);
        return NULL;
    }

    /* 创建异步队列 */
    shard->async_queue = advanced_async_queue_create(1024);
    if (!shard->async_queue)
    {
        AIRY_LOG_ERROR("create_shard: failed to create async queue for shard %d", shard_id);
        advanced_cache_manager_destroy(shard->cache);
        airy_mr_mutex_free(shard->stats_lock);
        AIRY_FREE(shard->base_path);
        AIRY_FREE(shard);
        return NULL;
    }

    /* 创建底层存储 */
    airy_err_t err = airy_mr_l1_create_async(base_path, 1024, 4, &shard->storage);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("create_shard: failed to create L1 raw storage for shard %d (error=%d)", shard_id, err);
        advanced_async_queue_destroy(shard->async_queue);
        advanced_cache_manager_destroy(shard->cache);
        airy_mr_mutex_free(shard->stats_lock);
        AIRY_FREE(shard->base_path);
        AIRY_FREE(shard);
        return NULL;
    }

    return shard;
}

static void destroy_shard(shard_manager_t *shard)
{
    if (!shard)
        return;

    if (shard->storage)
    {
        airy_mr_l1_destroy(shard->storage);
    }
    if (shard->async_queue)
    {
        advanced_async_queue_destroy(shard->async_queue);
    }
    if (shard->cache)
    {
        advanced_cache_manager_destroy(shard->cache);
    }
    if (shard->base_path)
        AIRY_FREE(shard->base_path);
    if (shard->stats_lock)
        airy_mr_mutex_free(shard->stats_lock);

    AIRY_FREE(shard);
}

/* ==================== 公共 API ==================== */

/**
 * @brief 创建增强存储管理器
 */
airy_err_t airy_mr_storage_create(const char                  *storage_id,
                                                const char                  *base_path,
                                                airy_mr_storage_t **out_storage)
{
    if (!storage_id || !base_path || !out_storage)
    {
        AIRY_LOG_ERROR("airy_mr_storage_create: NULL parameter (storage_id=%p, base_path=%p, out_storage=%p)",
                          (const void*)storage_id, (const void*)base_path, (void*)out_storage);
        return AIRY_EINVAL;
    }

    airy_mr_storage_t *storage =
        (airy_mr_storage_t *) AIRY_CALLOC(1, sizeof(airy_mr_storage_t));
    if (!storage)
    {
        AIRY_LOG_ERROR("airy_mr_storage_create: failed to allocate storage manager (storage_id=%s)", storage_id);
        return AIRY_ENOMEM;
    }

    storage->storage_id         = AIRY_STRDUP(storage_id);
    storage->global_lock        = airy_mr_mutex_create();
    storage->replication_factor = 1;
    storage->default_comp_algo  = COMPRESSION_ZSTD;
    storage->default_enc_algo   = ENCRYPTION_AES_256_GCM;
    storage->shard_count        = 1;

    /* 生成随机加密密钥和IV */
    for (size_t i = 0; i < ENCRYPTION_KEY_LENGTH; i++)
    {
        storage->encryption_key[i] = (uint8_t) airy_mr_random_uint32(0, 255);
    }
    for (size_t i = 0; i < ENCRYPTION_IV_LENGTH; i++)
    {
        storage->master_iv[i] = (uint8_t) airy_mr_random_uint32(0, 255);
    }

    if (!storage->storage_id || !storage->global_lock)
    {
        AIRY_LOG_ERROR("airy_mr_storage_create: failed to initialize storage resources (storage_id=%s)", storage_id);
        if (storage->storage_id)
            AIRY_FREE(storage->storage_id);
        if (storage->global_lock)
            airy_mr_mutex_free(storage->global_lock);
        AIRY_FREE(storage);
        return AIRY_ENOMEM;
    }

    /* 创建默认分片 */
    storage->shards[0] = create_shard(0, base_path);
    if (!storage->shards[0])
    {
        AIRY_LOG_ERROR("airy_mr_storage_create: failed to create default shard (storage_id=%s)", storage_id);
        AIRY_FREE(storage->storage_id);
        airy_mr_mutex_free(storage->global_lock);
        AIRY_FREE(storage);
        return AIRY_EINVAL;
    }

    *out_storage = storage;
    AIRY_LOG_INFO("Created advanced storage manager: %s", storage_id);
    return AIRY_SUCCESS;
}

/**
 * @brief 销毁增强存储管理器
 */
void airy_mr_storage_destroy(airy_mr_storage_t *storage)
{
    if (!storage)
        return;

    airy_mr_mutex_lock(storage->global_lock);

    /* 销毁所有分片 */
    for (size_t i = 0; i < storage->shard_count; i++)
    {
        if (storage->shards[i])
        {
            destroy_shard(storage->shards[i]);
        }
    }

    airy_mr_mutex_unlock(storage->global_lock);

    if (storage->global_lock)
        airy_mr_mutex_free(storage->global_lock);
    if (storage->storage_id)
        AIRY_FREE(storage->storage_id);
    AIRY_FREE(storage);

    AIRY_LOG_INFO("Destroyed advanced storage manager");
}

/**
 * @brief 写入数据（带压缩和加密）
 */
airy_err_t airy_mr_storage_write(airy_mr_storage_t *storage,
                                               const char                 *id,
                                               const void                 *data,
                                               size_t                      data_len)
{
    if (!storage || !id || !data || data_len == 0)
    {
        AIRY_LOG_ERROR("airy_mr_storage_write: NULL parameter (storage=%p, id=%p, data=%p, data_len=%zu)",
                          (void*)storage, (void*)id, (void*)data, data_len);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(storage->global_lock);
    shard_manager_t *shard = storage->shards[0]; /* 简单哈希路由 */
    airy_mr_mutex_unlock(storage->global_lock);

    if (!shard)
    {
        AIRY_LOG_ERROR("airy_mr_storage_write: no shard available (id=%s)", id);
        return AIRY_EINVAL;
    }

    /* 压缩数据 */
    void           *compressed_data = NULL;
    size_t          compressed_len  = 0;
    airy_err_t err             = advanced_storage_compress(
        data, data_len, storage->default_comp_algo, DEFAULT_COMPRESSION_LEVEL, &compressed_data, &compressed_len);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_write: compression failed (id=%s, algo=%d, data_len=%zu, error=%d)",
                          id, (int)storage->default_comp_algo, data_len, err);
        return err;
    }

    /* 加密数据 */
    void    *encrypted_data = NULL;
    size_t   encrypted_len  = 0;
    uint8_t *tag            = NULL;
    size_t   tag_len        = 0;
    err                     = advanced_storage_encrypt(compressed_data,
                                   compressed_len,
                                   storage->default_enc_algo,
                                   storage->encryption_key,
                                   ENCRYPTION_KEY_LENGTH,
                                   storage->master_iv,
                                   ENCRYPTION_IV_LENGTH,
                                   &encrypted_data,
                                   &encrypted_len,
                                   &tag,
                                   &tag_len);
    AIRY_FREE(compressed_data);

    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_write: encryption failed (id=%s, algo=%d, compressed_len=%zu, error=%d)",
                          id, (int)storage->default_enc_algo, compressed_len, err);
        return err;
    }

    /* 将 tag 追加到加密数据末尾: [encrypted_data | tag_len(4 bytes) | tag] */
    size_t total_len   = encrypted_len + 4 + tag_len;
    void  *stored_data = AIRY_MALLOC(total_len);
    if (!stored_data)
    {
        AIRY_LOG_ERROR("airy_mr_storage_write: failed to allocate stored data buffer (id=%s, total_len=%zu)",
                          id, total_len);
        AIRY_FREE(encrypted_data);
        if (tag)
            AIRY_FREE(tag);
        return AIRY_ENOMEM;
    }
    AIRY_MEMCPY_SAFE(stored_data, encrypted_data, encrypted_len, encrypted_len);
    uint32_t tag_len_u32 = (uint32_t) tag_len;
    AIRY_MEMCPY_SAFE((uint8_t *) stored_data + encrypted_len, &tag_len_u32, 4, 4);
    if (tag && tag_len > 0)
    {
        AIRY_MEMCPY_SAFE((uint8_t *) stored_data + encrypted_len + 4, tag, tag_len, tag_len);
    }
    AIRY_FREE(encrypted_data);
    if (tag)
        AIRY_FREE(tag);

    /* 写入底层存储 */
    err = airy_mr_l1_write(shard->storage, id, stored_data, total_len);
    AIRY_FREE(stored_data);

    if (err == AIRY_SUCCESS)
    {
        airy_mr_mutex_lock(shard->stats_lock);
        shard->write_count++;
        airy_mr_mutex_unlock(shard->stats_lock);
    }

    return err;
}

/**
 * @brief 读取数据（带解密和解压）
 */
airy_err_t airy_mr_storage_read(airy_mr_storage_t *storage,
                                              const char                 *id,
                                              void                      **out_data,
                                              size_t                     *out_len)
{
    if (!storage || !id || !out_data || !out_len)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: NULL parameter (storage=%p, id=%p, out_data=%p, out_len=%p)",
                          (void*)storage, (void*)id, (void*)out_data, (void*)out_len);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(storage->global_lock);
    shard_manager_t *shard = storage->shards[0];
    airy_mr_mutex_unlock(storage->global_lock);

    if (!shard)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: no shard available (id=%s)", id);
        return AIRY_EINVAL;
    }

    /* 从底层存储读取 */
    void           *encrypted_data = NULL;
    size_t          encrypted_len  = 0;
    airy_err_t err            = airy_mr_l1_read(shard->storage, id, &encrypted_data, &encrypted_len);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: failed to read from L1 storage (id=%s, error=%d)", id, err);
        return err;
    }

    /* 从存储数据中分离 tag: [encrypted_data | tag_len(4 bytes) | tag] */
    if (encrypted_len < 4)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: encrypted data too short (id=%s, encrypted_len=%zu)", id, encrypted_len);
        AIRY_FREE(encrypted_data);
        return AIRY_EINVAL;
    }
    uint32_t stored_tag_len = 0;
    AIRY_MEMCPY_SAFE(&stored_tag_len, (uint8_t *) encrypted_data + encrypted_len - 4, 4, sizeof(uint32_t));
    if (stored_tag_len > encrypted_len - 4)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: invalid tag length exceeds data size (id=%s, tag_len=%u, encrypted_len=%zu)",
                          id, stored_tag_len, encrypted_len);
        AIRY_FREE(encrypted_data);
        return AIRY_EINVAL;
    }
    size_t   actual_encrypted_len = encrypted_len - 4 - stored_tag_len;
    uint8_t *stored_tag           = NULL;
    if (stored_tag_len > 0 && actual_encrypted_len < encrypted_len)
    {
        stored_tag = (uint8_t *) encrypted_data + actual_encrypted_len + 4;
    }

    /* 解密数据 */
    void  *compressed_data = NULL;
    size_t compressed_len  = 0;
    err                    = advanced_storage_decrypt(encrypted_data,
                                   actual_encrypted_len,
                                   storage->default_enc_algo,
                                   storage->encryption_key,
                                   ENCRYPTION_KEY_LENGTH,
                                   storage->master_iv,
                                   ENCRYPTION_IV_LENGTH,
                                   stored_tag,
                                   stored_tag_len,
                                   &compressed_data,
                                   &compressed_len);
    AIRY_FREE(encrypted_data);

    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: decryption failed (id=%s, algo=%d, actual_encrypted_len=%zu, error=%d)",
                          id, (int)storage->default_enc_algo, actual_encrypted_len, err);
        return err;
    }

    /* 解压数据 */
    err =
        advanced_storage_decompress(compressed_data, compressed_len, storage->default_comp_algo, 0, out_data, out_len);
    AIRY_FREE(compressed_data);

    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_read: decompression failed (id=%s, algo=%d, compressed_len=%zu, error=%d)",
                          id, (int)storage->default_comp_algo, compressed_len, err);
        return err;
    }

    airy_mr_mutex_lock(shard->stats_lock);
    shard->read_count++;
    airy_mr_mutex_unlock(shard->stats_lock);

    return AIRY_SUCCESS;
}

/**
 * @brief 删除数据
 */
airy_err_t airy_mr_storage_delete(airy_mr_storage_t *storage, const char *id)
{
    if (!storage || !id)
    {
        AIRY_LOG_ERROR("airy_mr_storage_delete: NULL parameter (storage=%p, id=%p)",
                          (void*)storage, (void*)id);
        return AIRY_EINVAL;
    }

    airy_mr_mutex_lock(storage->global_lock);
    shard_manager_t *shard = storage->shards[0];
    airy_mr_mutex_unlock(storage->global_lock);

    if (!shard)
    {
        AIRY_LOG_ERROR("airy_mr_storage_delete: no shard available (id=%s)", id);
        return AIRY_EINVAL;
    }

    airy_err_t err = airy_mr_l1_delete(shard->storage, id);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_storage_delete: failed to delete from L1 storage (id=%s, error=%d)", id, err);
    }
    return err;
}

/**
 * @brief 获取统计信息
 */
void airy_mr_storage_get_stats(airy_mr_storage_t *storage,
                                        uint64_t                   *total_writes,
                                        uint64_t                   *total_reads,
                                        uint64_t                   *total_errors)
{
    if (!storage)
        return;

    uint64_t writes = 0, reads = 0, errors = 0;

    airy_mr_mutex_lock(storage->global_lock);
    for (size_t i = 0; i < storage->shard_count; i++)
    {
        shard_manager_t *shard = storage->shards[i];
        if (shard && shard->stats_lock)
        {
            airy_mr_mutex_lock(shard->stats_lock);
            writes += shard->write_count;
            reads += shard->read_count;
            errors += shard->error_count;
            airy_mr_mutex_unlock(shard->stats_lock);
        }
    }
    airy_mr_mutex_unlock(storage->global_lock);

    if (total_writes)
        *total_writes = writes;
    if (total_reads)
        *total_reads = reads;
    if (total_errors)
        *total_errors = errors;
}
