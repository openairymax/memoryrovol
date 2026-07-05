/**
 * @file memoryrovol_provider.c
 * @brief MemoryRovol 商业提供商适配器
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 将 MemoryRovol 的 C FFI 接口适配为 agentrt_memory_provider_t。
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
#ifdef AGENTRT_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

typedef struct memoryrovol_provider_impl
{
    agentrt_memoryrov_handle_t *handle;
    agentrt_memory_stats_t      stats;
} memoryrovol_provider_impl_t;

static agentrt_error_t mr_provider_init(agentrt_memory_provider_t *provider,
                                        const char                *config_path __attribute__((unused)))
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;

    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    impl->handle                      = agentrt_memoryrov_create();
    if (!impl->handle)
        return AGENTRT_ENOMEM;

    LOG_INFO("[AgentRT] using MemoryRovol (commercial) - full L1+L2+L3+L4");
    return AGENTRT_SUCCESS;
}

static void mr_provider_destroy(agentrt_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (impl->handle)
    {
        agentrt_memoryrov_destroy(impl->handle);
        impl->handle = NULL;
    }
    AGENTRT_FREE(impl);
    provider->impl = NULL;
}

static agentrt_error_t mr_write_raw(
    agentrt_memory_provider_t *provider, const void *data, size_t len, const char *metadata_json, char **out_record_id)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_write_raw(impl->handle, data, len, metadata_json, out_record_id);
}

static agentrt_error_t mr_get_raw(agentrt_memory_provider_t *provider,
                                  const char                *record_id,
                                  void                     **out_data,
                                  size_t                    *out_len)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_get_raw(impl->handle, record_id, out_data, out_len);
}

static agentrt_error_t mr_delete_raw(agentrt_memory_provider_t *provider, const char *record_id)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_delete_raw(impl->handle, record_id);
}

static agentrt_error_t mr_query(agentrt_memory_provider_t *provider,
                                const char                *query_text,
                                uint32_t                   limit,
                                char                    ***out_record_ids,
                                float                    **out_scores,
                                size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_query(impl->handle, query_text, limit, out_record_ids, out_scores, out_count);
}

static agentrt_error_t mr_retrieve(agentrt_memory_provider_t *provider,
                                   const char                *query_text,
                                   uint32_t                   limit,
                                   char                    ***out_record_ids,
                                   float                    **out_scores,
                                   size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_query(impl->handle, query_text, limit, out_record_ids, out_scores, out_count);
}

static agentrt_error_t mr_evolve(agentrt_memory_provider_t *provider, int force)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    if (!agentrt_license_check_feature(AGENTRT_FEATURE_FORGETTING))
        return AGENTRT_ELICENSE;
    if (agentrt_license_is_revoked())
        return AGENTRT_ELICENSE;
    if (agentrt_metering_check_quota(AGENTRT_METER_FORGETTING_OPS) < 0)
        return AGENTRT_ELICENSE;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    agentrt_error_t err = agentrt_memoryrov_evolve(impl->handle, force);
    if (err == AGENTRT_SUCCESS)
        agentrt_metering_increment(AGENTRT_METER_FORGETTING_OPS, 1);
    return err;
}

static agentrt_error_t mr_forget(agentrt_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    if (!agentrt_license_check_feature(AGENTRT_FEATURE_FORGETTING))
        return AGENTRT_ELICENSE;
    if (agentrt_license_is_revoked())
        return AGENTRT_ELICENSE;
    if (agentrt_metering_check_quota(AGENTRT_METER_FORGETTING_OPS) < 0)
        return AGENTRT_ELICENSE;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    agentrt_error_t err = agentrt_memoryrov_forget(impl->handle);
    if (err == AGENTRT_SUCCESS)
        agentrt_metering_increment(AGENTRT_METER_FORGETTING_OPS, 1);
    return err;
}

static agentrt_error_t mr_stats(agentrt_memory_provider_t *provider, agentrt_memory_stats_t *out_stats)
{
    if (!provider || !provider->impl || !out_stats)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;

    char *rov_stats = NULL;
    if (impl->handle)
    {
        agentrt_memoryrov_stats(impl->handle, &rov_stats);
    }

    AGENTRT_MEMSET(out_stats, 0, sizeof(*out_stats));
    snprintf(out_stats->provider_name, sizeof(out_stats->provider_name), "memoryrovol");
    snprintf(out_stats->provider_version, sizeof(out_stats->provider_version), "2.0.0");

    if (rov_stats)
    {
#ifdef AGENTRT_HAS_CJSON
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
        AGENTRT_FREE(rov_stats);
    }

    return AGENTRT_SUCCESS;
}

static agentrt_error_t mr_mount(agentrt_memory_provider_t *provider, const char *record_id, const char *context)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    return agentrt_memoryrov_mount(impl->handle, record_id, context);
}

static agentrt_error_t mr_sync_push(agentrt_memory_provider_t *provider, const char *record_id)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    if (!record_id)
        return AGENTRT_EINVAL;

    if (!provider->sync_target)
        return AGENTRT_ENOTSUP;

    void           *data     = NULL;
    size_t          data_len = 0;
    agentrt_error_t err      = agentrt_memoryrov_get_raw(impl->handle, record_id, &data, &data_len);
    if (err != AGENTRT_SUCCESS || !data)
        return err;

    char *target_id = NULL;
    err             = provider->sync_target->write_raw(provider->sync_target, data, data_len, NULL, &target_id);
    AGENTRT_FREE(data);
    AGENTRT_FREE(target_id);
    return err;
}

static agentrt_error_t mr_sync_pull(agentrt_memory_provider_t *provider,
                                    const char                *filter_json,
                                    char                    ***out_record_ids,
                                    size_t                    *out_count)
{
    if (!provider || !provider->impl)
        return AGENTRT_EINVAL;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    if (!impl->handle)
        return AGENTRT_ENOTINIT;
    if (!out_record_ids || !out_count)
        return AGENTRT_EINVAL;

    if (!provider->sync_target)
        return AGENTRT_ENOTSUP;

    char          **source_ids   = NULL;
    float          *scores       = NULL;
    size_t          source_count = 0;
    agentrt_error_t err          = provider->sync_target->query(
        provider->sync_target, filter_json ? filter_json : "*", 100, &source_ids, &scores, &source_count);
    if (err != AGENTRT_SUCCESS)
    {
        agentrt_memory_provider_free_query_results(source_ids, scores, source_count);
        return err;
    }

    size_t pulled     = 0;
    char **pulled_ids = (char **) AGENTRT_CALLOC(source_count, sizeof(char *));
    if (!pulled_ids)
    {
        agentrt_memory_provider_free_query_results(source_ids, scores, source_count);
        return AGENTRT_ENOMEM;
    }

    for (size_t i = 0; i < source_count; i++)
    {
        void  *data     = NULL;
        size_t data_len = 0;
        err             = provider->sync_target->get_raw(provider->sync_target, source_ids[i], &data, &data_len);
        if (err != AGENTRT_SUCCESS || !data)
        {
            AGENTRT_FREE(data);
            continue;
        }
        char *new_id __attribute__((unused)) = NULL;
        err          = agentrt_memoryrov_add_memory(impl->handle, (const char *) data, data_len);
        AGENTRT_FREE(data);
        if (err == AGENTRT_SUCCESS)
        {
            pulled_ids[pulled] = source_ids[i];
            source_ids[i]      = NULL;
            pulled++;
        }
    }

    agentrt_memory_provider_free_query_results(source_ids, scores, source_count);
    *out_record_ids = pulled_ids;
    *out_count      = pulled;
    return AGENTRT_SUCCESS;
}

static int mr_has_active_sync(agentrt_memory_provider_t *provider)
{
    if (!provider || !provider->impl)
        return 0;
    memoryrovol_provider_impl_t *impl = (memoryrovol_provider_impl_t *) provider->impl;
    return impl->handle ? 1 : 0;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((constructor(65535))) static void memoryrovol_provider_auto_register(void)
{
    static agentrt_memory_provider_t provider;
    memoryrovol_provider_impl_t     *impl =
        (memoryrovol_provider_impl_t *) AGENTRT_CALLOC(1, sizeof(memoryrovol_provider_impl_t));
    if (!impl)
        return;

    AGENTRT_MEMSET(&provider, 0, sizeof(provider));

    provider.name    = "memoryrovol";
    provider.version = "0.1.0";
    provider.impl    = impl;

    provider.capabilities.l1_raw     = 1;
    provider.capabilities.l2_feature = 1;

    if (agentrt_license_check_feature(AGENTRT_FEATURE_L3_STRUCTURE))
    {
        provider.capabilities.l3_structure = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_L4_PATTERN))
    {
        provider.capabilities.l4_pattern = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_FORGETTING))
    {
        provider.capabilities.forgetting = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_ATTRACTOR))
    {
        provider.capabilities.attractor = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_PERSISTENCE))
    {
        provider.capabilities.persistence = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_FAISS))
    {
        provider.capabilities.faiss = 1;
    }
    if (agentrt_license_check_feature(AGENTRT_FEATURE_ASYNC))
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

    if (provider.init(&provider, NULL) == AGENTRT_SUCCESS)
    {
        agentrt_memory_provider_t *builtin = agentrt_builtin_provider_create();
        if (builtin)
        {
            provider.sync_target = builtin;
            builtin->sync_target = &provider;
        }
        agentrt_memory_provider_register(&provider);
    }
}
#endif
