/**
 * @file memoryrovol_provider.c
 * @brief MemoryRovol 商业提供商适配器
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 将 MemoryRovol 的 C FFI 接口适配为 agentos_memory_provider_t。
 * 通过 __attribute__((constructor)) 自动注册。
 * 链接 MemoryRovol .a 后 AgentRT 启动日志显示
 * "using MemoryRovol (commercial)"。
 */

#include "license.h"
#include "memory_compat.h"
#include "memory_provider.h"
#include "memoryrovol.h"
#include "logging_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef AGENTOS_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

typedef struct memoryrovol_provider_impl
{
    agentos_memoryrov_handle_t *handle;
    agentos_memory_stats_t      stats;
} memoryrovol_provider_impl_t;

static agentos_error_t mr_provider_init(agentos_memory_provider_t *provider,
                                        const char                *config_path __attribute__((unused)))
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;

    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    impl->handle                      = agentos_memoryrov_create();
    if (!impl->handle)
        return AGENTOS_ENOMEM;

    LOG_INFO("[AgentRT] using MemoryRovol (commercial) - full L1+L2+L3+L4");
    return AGENTOS_SUCCESS;
}

static void mr_provider_destroy(agentos_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (impl->handle)
    {
        agentos_memoryrov_destroy(impl->handle);
        impl->handle = NULL;
    }
    AGENTOS_FREE(impl);
    provider->impl = NULL;
}

static agentos_error_t mr_write_raw(
    agentos_memory_provider_t *provider, const void *data, size_t len, const char *metadata_json, char **out_record_id)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_write_raw(impl->handle, data, len, metadata_json, out_record_id);
}

static agentos_error_t mr_get_raw(agentos_memory_provider_t *provider,
                                  const char                *record_id,
                                  void                     **out_data,
                                  size_t                    *out_len)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_get_raw(impl->handle, record_id, out_data, out_len);
}

static agentos_error_t mr_delete_raw(agentos_memory_provider_t *provider, const char *record_id)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_delete_raw(impl->handle, record_id);
}

static agentos_error_t mr_query(agentos_memory_provider_t *provider,
                                const char                *query_text,
                                uint32_t                   limit,
                                char                    ***out_record_ids,
                                float                    **out_scores,
                                size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_query(impl->handle, query_text, limit, out_record_ids, out_scores, out_count);
}

static agentos_error_t mr_retrieve(agentos_memory_provider_t *provider,
                                   const char                *query_text,
                                   uint32_t                   limit,
                                   char                    ***out_record_ids,
                                   float                    **out_scores,
                                   size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_query(impl->handle, query_text, limit, out_record_ids, out_scores, out_count);
}

static agentos_error_t mr_evolve(agentos_memory_provider_t *provider, int force)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    if (!agentos_license_check_feature(AGENTOS_FEATURE_FORGETTING))
        return AGENTOS_ELICENSE;
    if (agentos_license_is_revoked())
        return AGENTOS_ELICENSE;
    if (agentos_metering_check_quota(AGENTOS_METER_FORGETTING_OPS) < 0)
        return AGENTOS_ELICENSE;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    agentos_error_t err = agentos_memoryrov_evolve(impl->handle, force);
    if (err == AGENTOS_SUCCESS)
        agentos_metering_increment(AGENTOS_METER_FORGETTING_OPS, 1);
    return err;
}

static agentos_error_t mr_forget(agentos_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    if (!agentos_license_check_feature(AGENTOS_FEATURE_FORGETTING))
        return AGENTOS_ELICENSE;
    if (agentos_license_is_revoked())
        return AGENTOS_ELICENSE;
    if (agentos_metering_check_quota(AGENTOS_METER_FORGETTING_OPS) < 0)
        return AGENTOS_ELICENSE;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    agentos_error_t err = agentos_memoryrov_forget(impl->handle);
    if (err == AGENTOS_SUCCESS)
        agentos_metering_increment(AGENTOS_METER_FORGETTING_OPS, 1);
    return err;
}

static agentos_error_t mr_stats(agentos_memory_provider_t *provider, agentos_memory_stats_t *out_stats)
{
    if (!provider || !provider->impl || !out_stats)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;

    char *rov_stats = NULL;
    if (impl->handle)
    {
        agentos_memoryrov_stats(impl->handle, &rov_stats);
    }

    AGENTOS_MEMSET(out_stats, 0, sizeof(*out_stats));
    snprintf(out_stats->provider_name, sizeof(out_stats->provider_name), "memoryrovol");
    snprintf(out_stats->provider_version, sizeof(out_stats->provider_version), "2.0.0");

    if (rov_stats)
    {
#ifdef AGENTOS_HAS_CJSON
        cJSON *root = cJSON_Parse(rov_stats);
        if (root)
        {
            cJSON *item;
            item = cJSON_GetObjectItem(root, "total_records");
            if (item && cJSON_IsNumber(item))
                out_stats->total_records = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "total_bytes");
            if (item && cJSON_IsNumber(item))
                out_stats->total_bytes = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "l1_count");
            if (item && cJSON_IsNumber(item))
                out_stats->l1_count = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "l2_indexed");
            if (item && cJSON_IsNumber(item))
                out_stats->l2_indexed = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "l3_relations");
            if (item && cJSON_IsNumber(item))
                out_stats->l3_relations = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "l4_patterns");
            if (item && cJSON_IsNumber(item))
                out_stats->l4_patterns = (uint64_t) item->valuedouble;
            item = cJSON_GetObjectItem(root, "index_utilization");
            if (item && cJSON_IsNumber(item))
                out_stats->index_utilization = item->valuedouble;
            cJSON_Delete(root);
        }
#endif
        AGENTOS_FREE(rov_stats);
    }

    return AGENTOS_SUCCESS;
}

static agentos_error_t mr_mount(agentos_memory_provider_t *provider, const char *record_id, const char *context)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    return agentos_memoryrov_mount(impl->handle, record_id, context);
}

static agentos_error_t mr_sync_push(agentos_memory_provider_t *provider, const char *record_id)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    if (!record_id)
        return AGENTOS_EINVAL;

    if (!provider->sync_target)
        return AGENTOS_ENOTSUP;

    void           *data     = NULL;
    size_t          data_len = 0;
    agentos_error_t err      = agentos_memoryrov_get_raw(impl->handle, record_id, &data, &data_len);
    if (err != AGENTOS_SUCCESS || !data)
        return err;

    char *target_id = NULL;
    err             = provider->sync_target->write_raw(provider->sync_target, data, data_len, NULL, &target_id);
    AGENTOS_FREE(data);
    AGENTOS_FREE(target_id);
    return err;
}

static agentos_error_t mr_sync_pull(agentos_memory_provider_t *provider,
                                    const char                *filter_json,
                                    char                    ***out_record_ids,
                                    size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTOS_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTOS_ENOTINIT;
    if (!out_record_ids || !out_count)
        return AGENTOS_EINVAL;

    if (!provider->sync_target)
        return AGENTOS_ENOTSUP;

    char          **source_ids   = NULL;
    float          *scores       = NULL;
    size_t          source_count = 0;
    agentos_error_t err          = provider->sync_target->query(
        provider->sync_target, filter_json ? filter_json : "*", 100, &source_ids, &scores, &source_count);
    if (err != AGENTOS_SUCCESS)
    {
        agentos_memory_provider_free_query_results(source_ids, scores, source_count);
        return err;
    }

    size_t pulled     = 0;
    char **pulled_ids = (char **) AGENTOS_CALLOC(source_count, sizeof(char *));
    if (!pulled_ids)
    {
        agentos_memory_provider_free_query_results(source_ids, scores, source_count);
        return AGENTOS_ENOMEM;
    }

    for (size_t i = 0; i < source_count; i++)
    {
        void  *data     = NULL;
        size_t data_len = 0;
        err             = provider->sync_target->get_raw(provider->sync_target, source_ids[i], &data, &data_len);
        if (err != AGENTOS_SUCCESS || !data)
        {
            AGENTOS_FREE(data);
            continue;
        }
        char *new_id __attribute__((unused)) = NULL;
        err          = agentos_memoryrov_add_memory(impl->handle, (const char *) data, data_len);
        AGENTOS_FREE(data);
        if (err == AGENTOS_SUCCESS)
        {
            pulled_ids[pulled] = source_ids[i];
            source_ids[i]      = NULL;
            pulled++;
        }
    }

    agentos_memory_provider_free_query_results(source_ids, scores, source_count);
    *out_record_ids = pulled_ids;
    *out_count      = pulled;
    return AGENTOS_SUCCESS;
}

static int mr_has_active_sync(agentos_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return 0;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    return impl->handle ? 1 : 0;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor(65535))) static void memoryrovol_provider_auto_register(void)
{
    static agentos_memory_provider_t provider;
    memoryrovol_provider_impl_t     *impl =
        (memoryrovol_provider_impl_t *) AGENTOS_CALLOC(1, sizeof(memoryrovol_provider_impl_t));
    if (!impl)
        return;

    AGENTOS_MEMSET(&provider, 0, sizeof(provider));

    provider.name    = "memoryrovol";
    provider.version = "0.1.0";
    provider.impl    = impl;

    provider.capabilities.l1_raw     = 1;
    provider.capabilities.l2_feature = 1;

    if (agentos_license_check_feature(AGENTOS_FEATURE_L3_STRUCTURE))
    {
        provider.capabilities.l3_structure = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_L4_PATTERN))
    {
        provider.capabilities.l4_pattern = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_FORGETTING))
    {
        provider.capabilities.forgetting = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_ATTRACTOR))
    {
        provider.capabilities.attractor = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_PERSISTENCE))
    {
        provider.capabilities.persistence = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_FAISS))
    {
        provider.capabilities.faiss = 1;
    }
    if (agentos_license_check_feature(AGENTOS_FEATURE_ASYNC))
    {
        provider.capabilities.async_ops = 1;
    }

    provider.init            = mr_provider_init;
    provider.destroy         = mr_provider_destroy;
    provider.write_raw       = mr_write_raw;
    provider.get_raw         = mr_get_raw;
    provider.delete_raw      = mr_delete_raw;
    provider.query           = mr_query;
    provider.retrieve        = mr_retrieve;
    provider.evolve          = mr_evolve;
    provider.forget          = mr_forget;
    provider.stats           = mr_stats;
    provider.mount           = mr_mount;
    provider.sync_push       = mr_sync_push;
    provider.sync_pull       = mr_sync_pull;
    provider.has_active_sync = mr_has_active_sync;

    if (provider.init(&provider, NULL) == AGENTOS_SUCCESS)
    {
        agentos_memory_provider_t *builtin = agentos_builtin_provider_create();
        if (builtin)
        {
            provider.sync_target = builtin;
            builtin->sync_target = &provider;
        }
        agentos_memory_provider_register(&provider);
    }
}
#endif
