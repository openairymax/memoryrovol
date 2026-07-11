/**
 * @file async_storage_engine.c
 * @brief L1 原始卷异步存储引擎（生产级）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 生产级异步存储引擎，支持99.999%可靠性标准。
 * 本文件是主入口，整合了 I/O 操作和队列管理模块。
 *
 * 核心特性：
 * 1. 批量异步写入：支持高吞吐量批量操作
 * 2. 错误恢复机制：写入失败自动重试
 * 3. 监控指标收集：实时性能指标
 * 4. 可观测性集成：与AgentRT可观测性子系统集成
 *
 * 架构：
 * - layer1_raw_io.c/h: 文件 I/O 操作
 * - layer1_raw_queue.c/h: 队列管理
 * - async_storage_engine.c: 主引擎逻辑（本文件）
 */

#include "../include/layer1_raw.h"
#include "airy_rt.h"
#include "id_utils.h"
#include "layer1_raw_internal.h"
#include "layer1_raw_io.h"
#include "layer1_raw_queue.h"
#include "logger.h"
#include "observability_compat.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <windows.h>
#else
    #include "platform.h"
#endif

#define DEFAULT_WORKER_THREADS 8
#define MONITORING_INTERVAL_MS 5000
#define HEALTH_CHECK_TIMEOUT_MS 3000

typedef struct worker_context
{
    int                      worker_id;
    async_queue_t           *queue;
    char                    *storage_path;
    int                      running;
    uint64_t                 processed_count;
    uint64_t                 success_count;
    uint64_t                 failure_count;
    uint64_t                 total_processing_time_ns;
    airy_mr_observability_t *obs;
} worker_context_t;

typedef struct storage_engine_inner
{
    char                        storage_path[MAX_FILE_PATH_LENGTH];
    async_queue_t              *queue;
    worker_context_t          **workers;
    size_t                      worker_count;
    uint64_t                    total_writes;
    uint64_t                    successful_writes;
    uint64_t                    failed_writes;
    uint64_t                    total_write_time_ns;
    uint64_t                    peak_queue_depth;
    uint64_t                    queue_full_errors;
    int                         healthy;
    char                       *last_error;
    uint64_t                    last_error_time_ns;
    airy_mr_observability_t    *obs;
    airy_mr_resource_manager_t *resource_manager;
    char                       *engine_id;

#ifdef _WIN32
    HANDLE *worker_threads;
#else
    airy_thread_t *worker_threads;
#endif

    int shutdown;
} storage_engine_inner_t;

#ifdef _WIN32
static DWORD WINAPI worker_thread_func(LPVOID param)
{
#else
static void *worker_thread_func(void *param)
{
#endif
    worker_context_t *ctx = (worker_context_t *) param;
    if (!ctx)
    {
#ifdef _WIN32
        return 0;
#else
        return NULL;
#endif
    }

    AIRY_LOG_INFO("Storage worker thread started: %d", ctx->worker_id);

    while (ctx->running)
    {
        write_request_t *request = async_queue_dequeue(ctx->queue, 100);
        if (!request)
        {
            if (!ctx->running)
                break;
            continue;
        }

        uint64_t        start_time_ns = airy_mr_get_monotonic_time_ns();
        airy_err_t result        = AIRY_SUCCESS;

        char file_path[MAX_FILE_PATH_LENGTH];
        if (layer1_raw_build_file_path(ctx->storage_path, request->id, file_path, sizeof(file_path)) == AIRY_SUCCESS)
        {
            result = layer1_raw_safe_write_file(
                file_path, request->data, request->data_len, request->retry_count > 0 ? request->retry_count : 5);
        }
        else
        {
            result = AIRY_EINVAL;
        }

        uint64_t end_time_ns        = airy_mr_get_monotonic_time_ns();
        uint64_t processing_time_ns = end_time_ns - start_time_ns;

        ctx->processed_count++;
        ctx->total_processing_time_ns += processing_time_ns;

        if (result == AIRY_SUCCESS)
        {
            ctx->success_count++;
            if (ctx->obs)
            {
                airy_mr_observability_increment_counter(ctx->obs, "storage_write_success_total", 1);
                airy_mr_observability_record_histogram(
                    ctx->obs, "storage_write_duration_seconds", (double) processing_time_ns / 1e9);
            }
        }
        else
        {
            ctx->failure_count++;
            if (ctx->obs)
            {
                airy_mr_observability_increment_counter(ctx->obs, "storage_write_failure_total", 1);
            }
            AIRY_LOG_WARN("Worker %d failed to write record %s: error=%d", ctx->worker_id, request->id, result);
        }

        if (request->id)
            AIRY_FREE(request->id);
        if (request->data)
            AIRY_FREE(request->data);
        AIRY_FREE(request);
    }

    AIRY_LOG_INFO("Storage worker thread stopped: %d", ctx->worker_id);

#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

/* ==================== 资源管理辅助函数 ==================== */

static void rollback_workers(storage_engine_inner_t *inner, size_t up_to)
{
    if (!inner || !inner->workers)
        return;
    for (size_t i = 0; i < up_to; i++)
    {
        if (inner->workers[i])
        {
            inner->workers[i]->running = 0;
        }
    }
#ifdef _WIN32
    if (inner->worker_threads)
    {
        for (size_t i = 0; i < up_to; i++)
        {
            if (inner->worker_threads[i])
            {
                WaitForSingleObject(inner->worker_threads[i], 5000);
                CloseHandle(inner->worker_threads[i]);
                inner->worker_threads[i] = NULL;
            }
        }
    }
#else
    if (inner->worker_threads)
    {
        for (size_t i = 0; i < up_to; i++)
        {
            if (inner->worker_threads[i])
            {
                airy_thread_join(inner->worker_threads[i], NULL);
            }
        }
    }
#endif
    for (size_t i = 0; i < up_to; i++)
    {
        if (inner->workers[i])
        {
            if (inner->workers[i]->storage_path)
                AIRY_FREE(inner->workers[i]->storage_path);
            AIRY_FREE(inner->workers[i]);
            inner->workers[i] = NULL;
        }
    }
}

static void cleanup_engine_resources(airy_mr_l1_t *engine)
{
    if (!engine || !engine->inner)
        return;
    if (engine->inner->obs)
        airy_mr_observability_destroy(engine->inner->obs);
    if (engine->inner->worker_threads)
        AIRY_FREE(engine->inner->worker_threads);
    if (engine->inner->workers)
        AIRY_FREE(engine->inner->workers);
    if (engine->inner->queue)
        async_queue_destroy(engine->inner->queue);
    if (engine->inner->engine_id)
        AIRY_FREE(engine->inner->engine_id);
    if (engine->inner->last_error)
        AIRY_FREE(engine->inner->last_error);
    AIRY_FREE(engine->inner);
    AIRY_FREE(engine);
}

airy_err_t airy_mr_l1_create_production(const airy_mr_l1_config_t *config,
                                                     airy_mr_l1_t             **out_engine)
{

    if (!config || !out_engine || !config->storage_path)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: invalid parameters (config=%p, out_engine=%p, storage_path=%p)",
                          (const void*)config, (void*)out_engine, config ? (const void*)config->storage_path : NULL);
        return AIRY_EINVAL;
    }

    airy_mr_l1_t *engine = (airy_mr_l1_t *) AIRY_CALLOC(1, sizeof(airy_mr_l1_t));
    if (!engine)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to allocate engine (path=%s)", config->storage_path);
        return AIRY_ENOMEM;
    }

    engine->inner = (storage_engine_inner_t *) AIRY_CALLOC(1, sizeof(storage_engine_inner_t));
    if (!engine->inner)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to allocate inner (path=%s)", config->storage_path);
        AIRY_FREE(engine);
        return AIRY_ENOMEM;
    }

    AIRY_STRNCPY_TERM(engine->inner->storage_path, config->storage_path, sizeof(engine->inner->storage_path));
    engine->inner->storage_path[sizeof(engine->inner->storage_path) - 1] = '\0';

    airy_err_t dir_result = layer1_raw_ensure_directory_exists(config->storage_path);
    if (dir_result != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to create storage directory (path=%s, error=%d)", config->storage_path, dir_result);
        AIRY_FREE(engine->inner);
        AIRY_FREE(engine);
        return dir_result;
    }

    size_t queue_capacity = config->queue_size > 0 ? config->queue_size : DEFAULT_ASYNC_QUEUE_SIZE;
    engine->inner->queue  = async_queue_create(queue_capacity);
    if (!engine->inner->queue)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to create async queue (capacity=%zu, path=%s)", queue_capacity, config->storage_path);
        AIRY_FREE(engine->inner);
        AIRY_FREE(engine);
        return AIRY_ENOMEM;
    }

    size_t worker_count         = config->async_workers > 0 ? config->async_workers : DEFAULT_WORKER_THREADS;
    engine->inner->worker_count = worker_count;

    engine->inner->workers = (worker_context_t **) AIRY_CALLOC(worker_count, sizeof(worker_context_t *));
    if (!engine->inner->workers)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to allocate workers array (count=%zu, path=%s)", worker_count, config->storage_path);
        async_queue_destroy(engine->inner->queue);
        AIRY_FREE(engine->inner);
        AIRY_FREE(engine);
        return AIRY_ENOMEM;
    }

#ifdef _WIN32
    engine->inner->worker_threads = (HANDLE *) AIRY_CALLOC(worker_count, sizeof(HANDLE));
#else
    engine->inner->worker_threads = (airy_thread_t *) AIRY_CALLOC(worker_count, sizeof(airy_thread_t));
#endif

    if (!engine->inner->worker_threads)
    {
        AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to allocate worker_threads array (count=%zu, path=%s)", worker_count, config->storage_path);
        AIRY_FREE(engine->inner->workers);
        async_queue_destroy(engine->inner->queue);
        AIRY_FREE(engine->inner);
        AIRY_FREE(engine);
        return AIRY_ENOMEM;
    }

    engine->inner->obs = airy_mr_observability_create();
    if (!engine->inner->obs)
    {
        AIRY_LOG_WARN("Failed to create observability for async storage engine, metrics disabled");
    }
    else
    {
        airy_mr_observability_register_metric(
            engine->inner->obs, "storage_write_total", AIRY_METRIC_COUNTER, "Total writes");
        airy_mr_observability_register_metric(
            engine->inner->obs, "storage_write_success_total", AIRY_METRIC_COUNTER, "Successful writes");
        airy_mr_observability_register_metric(
            engine->inner->obs, "storage_write_failure_total", AIRY_METRIC_COUNTER, "Failed writes");
    }

    engine->inner->engine_id = airy_mr_generate_uuid();
    if (!engine->inner->engine_id)
    {
        engine->inner->engine_id = AIRY_STRDUP("storage_engine_default");
    }

    engine->inner->healthy  = 1;
    engine->inner->shutdown = 0;

    size_t created_count = 0;
    for (size_t i = 0; i < worker_count; i++)
    {
        worker_context_t *worker = (worker_context_t *) AIRY_CALLOC(1, sizeof(worker_context_t));
        if (!worker)
        {
            AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to allocate worker %zu (path=%s)", i, config->storage_path);
            rollback_workers(engine->inner, created_count);
            cleanup_engine_resources(engine);
            return AIRY_ENOMEM;
        }

        worker->worker_id                = (int) i;
        worker->queue                    = engine->inner->queue;
        worker->storage_path             = AIRY_STRDUP(config->storage_path);
        worker->running                  = 1;
        worker->processed_count          = 0;
        worker->success_count            = 0;
        worker->failure_count            = 0;
        worker->total_processing_time_ns = 0;
        worker->obs                      = engine->inner->obs;

        engine->inner->workers[i] = worker;

#ifdef _WIN32
        engine->inner->worker_threads[i] = CreateThread(NULL, 0, worker_thread_func, worker, 0, NULL);
        if (!engine->inner->worker_threads[i])
        {
            AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to create worker thread %zu (path=%s)", i, config->storage_path);
            AIRY_FREE(worker->storage_path);
            AIRY_FREE(worker);
            rollback_workers(engine->inner, created_count);
            cleanup_engine_resources(engine);
            return AIRY_EIO;
        }
#else
        if (airy_thread_create(&engine->inner->worker_threads[i], worker_thread_func, worker) != 0)
        {
            AIRY_LOG_ERROR("airy_mr_l1_create_production: failed to create worker thread %zu (path=%s)", i, config->storage_path);
            AIRY_FREE(worker->storage_path);
            AIRY_FREE(worker);
            rollback_workers(engine->inner, created_count);
            cleanup_engine_resources(engine);
            return AIRY_EIO;
        }
#endif
        created_count++;
    }

    engine->inner->worker_count = worker_count;

    AIRY_LOG_INFO("Production storage engine created: %s (workers: %zu, queue: %zu)",
                     engine->inner->engine_id,
                     worker_count,
                     queue_capacity);

    *out_engine = engine;
    return AIRY_SUCCESS;
}

void airy_mr_l1_destroy_production(airy_mr_l1_t *engine)
{
    if (!engine || !engine->inner)
        return;

    AIRY_LOG_INFO("Destroying production storage engine: %s", engine->inner->engine_id);

    engine->inner->shutdown = 1;
    engine->inner->healthy  = 0;

    for (size_t i = 0; i < engine->inner->worker_count; i++)
    {
        if (engine->inner->workers[i])
        {
            engine->inner->workers[i]->running = 0;
        }
    }

    /* 先 join 等待所有工作线程退出，再销毁队列，避免 use-after-free */
#ifdef _WIN32
    if (engine->inner->worker_threads)
    {
        WaitForMultipleObjects((DWORD) engine->inner->worker_count, engine->inner->worker_threads, TRUE, 5000);
        for (size_t i = 0; i < engine->inner->worker_count; i++)
        {
            if (engine->inner->worker_threads[i])
            {
                CloseHandle(engine->inner->worker_threads[i]);
            }
        }
    }
#else
    if (engine->inner->worker_threads)
    {
        for (size_t i = 0; i < engine->inner->worker_count; i++)
        {
            if (engine->inner->worker_threads[i])
            {
                airy_thread_join(engine->inner->worker_threads[i], NULL);
            }
        }
    }
#endif

    async_queue_destroy(engine->inner->queue);
    engine->inner->queue = NULL;

    if (engine->inner->workers)
    {
        for (size_t i = 0; i < engine->inner->worker_count; i++)
        {
            if (engine->inner->workers[i])
            {
                if (engine->inner->workers[i]->storage_path)
                {
                    AIRY_FREE(engine->inner->workers[i]->storage_path);
                }
                AIRY_FREE(engine->inner->workers[i]);
            }
        }
        AIRY_FREE(engine->inner->workers);
    }

    if (engine->inner->worker_threads)
    {
        AIRY_FREE(engine->inner->worker_threads);
    }

    if (engine->inner->obs)
    {
        airy_mr_observability_destroy(engine->inner->obs);
    }

    if (engine->inner->engine_id)
    {
        AIRY_FREE(engine->inner->engine_id);
    }

    if (engine->inner->last_error)
    {
        AIRY_FREE(engine->inner->last_error);
    }

    AIRY_FREE(engine->inner);
    AIRY_FREE(engine);

    AIRY_LOG_INFO("Production storage engine destroyed");
}

airy_err_t airy_mr_l1_write_async_production(
    airy_mr_l1_t *engine, const char *id, const void *data, size_t len, uint8_t priority, uint32_t timeout_ms)
{

    if (!engine || !engine->inner || !id || !data || len == 0)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: invalid parameters (engine=%p, id=%p, data=%p, len=%zu)",
                          (void*)engine, (void*)id, (void*)data, len);
        return AIRY_EINVAL;
    }

    if (!engine->inner->healthy)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: engine unhealthy (id=%s)", id);
        return AIRY_EIO;
    }

    /* 资源配额检查 - I/O 操作 */
    if (engine->inner->resource_manager)
    {
        airy_err_t quota_err = airy_mr_resource_check_memory(engine->inner->resource_manager, len);
        if (quota_err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("Resource quota exceeded for write: %zu bytes requested", len);
            return AIRY_EDQUOT;
        }

        /* 记录 I/O 使用 */
        airy_mr_resource_record_io(engine->inner->resource_manager);
    }

    write_request_t *request = (write_request_t *) AIRY_CALLOC(1, sizeof(write_request_t));
    if (!request)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: failed to allocate request (id=%s, len=%zu)", id, len);
        return AIRY_ENOMEM;
    }

    request->id = AIRY_STRDUP(id);
    if (!request->id)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: failed to duplicate id (id=%s)", id);
        AIRY_FREE(request);
        return AIRY_ENOMEM;
    }

    request->data = AIRY_MALLOC(len);
    if (!request->data)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: failed to allocate data buffer (id=%s, len=%zu)", id, len);
        AIRY_FREE(request->id);
        AIRY_FREE(request);
        return AIRY_ENOMEM;
    }

    AIRY_MEMCPY_SAFE(request->data, data, len, len);
    request->data_len     = len;
    request->timestamp_ns = airy_mr_get_monotonic_time_ns();
    request->retry_count  = 0;
    request->priority     = priority;
    request->flags        = 0;
    request->next         = NULL;

    airy_err_t result = async_queue_enqueue(engine->inner->queue, request, timeout_ms);
    if (result != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("airy_mr_l1_write_async_production: failed to enqueue request (id=%s, error=%d, timeout_ms=%u)", id, result, timeout_ms);
        AIRY_FREE(request->data);
        AIRY_FREE(request->id);
        AIRY_FREE(request);
        return result;
    }

    engine->inner->total_writes++;

    size_t current_depth = async_queue_get_count(engine->inner->queue);
    if (current_depth > engine->inner->peak_queue_depth)
    {
        engine->inner->peak_queue_depth = current_depth;
    }

    return AIRY_SUCCESS;
}
