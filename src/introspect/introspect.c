/**
 * @file introspect.c
 * @brief 可观测面：分层统计、上下文挂载、L4 规则读取
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 统计输出为扁平 JSON，监控段并入公开统计，使计数是否真的在动可在生产侧核对。
 *
 * §45.59：memoryrovol.c 按职责拆分（单文件 SLOC < 500）。公共契约仍由
 * memoryrovol.h 单一持有；跨单元的内部约定集中在 memoryrovol_internal.h。
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include "layer1_raw.h"
#include "layer2_feature.h"
#ifndef MEMORYROVOL_OSS
    #include "forgetting/forgetting_internal.h"
    #include "layer3_structure/layer3_internal.h"
    #include "layer4_pattern/layer4_internal.h"
#endif
#include "airy_rt.h"
#include "license.h"
#include "platform.h"

extern void airy_sleep_ms(unsigned int ms);
#include "retrieval.h"

#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

airy_err_t airy_mr_stats(airy_mr_handle_t *handle, char **out_stats)
{
    if (!handle || !out_stats || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    size_t          l1_count = 0;
    char          **l1_ids   = NULL;
    airy_err_t err      = airy_mr_l1_list_ids(handle->l1_raw, &l1_ids, &l1_count);
    if (err != AIRY_SUCCESS)
    {
        l1_count = 0;
    }
    if (l1_ids)
    {
        airy_mr_free_string_array(l1_ids, l1_count);
    }

    size_t l2_count = 0;
    if (handle->l2_feature)
    {
        airy_mr_l2_stats(handle->l2_feature, &l2_count);
    }

    size_t l3_entity_count   = 0;
    size_t l3_relation_count = 0;
#ifndef MEMORYROVOL_OSS
    if (handle->l3_struct)
    {
        airy_mr_kg_stats(handle->l3_struct, &l3_entity_count, &l3_relation_count);
    }
#endif

    size_t l4_rule_count = 0;
#ifndef MEMORYROVOL_OSS
    if (handle->l4_pattern)
    {
        airy_mr_rule_gen_stats(handle->l4_pattern, &l4_rule_count);
    }
#endif

    char buf[1024];
    int  len = snprintf(buf,
                       sizeof(buf),
                       "{\"l1_raw\":{\"items\":%zu},"
                        "\"l2_feature\":{\"indexed\":%zu},"
                        "\"l3_structure\":{\"entities\":%zu,\"relations\":%zu},"
                        "\"l4_pattern\":{\"rules\":%zu}}",
                       l1_count,
                       l2_count,
                       l3_entity_count,
                       l3_relation_count,
                       l4_rule_count);

    if (len < 0 || len >= (int) sizeof(buf))
    {
        return AIRY_EOVERFLOW;
    }

    /* 监控段并入公开统计。此前 health/record 数据只活在句柄内部结构里，
     * 消费者（bridge → mem_d）看不到，巡检结果等于不可观测；同时也让
     * 「计数是否真的在动」可在生产侧直接核对。 */
    char *mon = NULL;
    if (handle->monitoring &&
        airy_mr_monitoring_get_stats(handle->monitoring, &mon) == AIRY_SUCCESS && mon)
    {
        size_t need = (size_t) (len - 1) + strlen(mon) + sizeof(",\"monitoring\":}");
        char  *out  = (char *) AIRY_MALLOC(need);
        if (!out)
        {
            AIRY_FREE(mon);
            return AIRY_ENOMEM;
        }
        snprintf(out, need, "%.*s,\"monitoring\":%s}", len - 1, buf, mon);
        AIRY_FREE(mon);
        *out_stats = out;
        return AIRY_SUCCESS;
    }

    *out_stats = AIRY_STRDUP(buf);
    if (!*out_stats)
        return AIRY_ENOMEM;

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_mount(airy_mr_handle_t *handle, const char *record_id, const char *context)
{
    if (!handle || !record_id || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX F4: 使用 mounter 模块进行正确的挂载管理 === */
    if (handle->mounter)
    {
        char           *content = NULL;
        airy_err_t err     = airy_mr_mounter_mount(handle->mounter, record_id, context, &content);
        if (content)
            AIRY_FREE(content); /* 挂载成功，内部已管理 */
        if (err == AIRY_SUCCESS || err == AIRY_ERESOURCE)
        {
            /* ERESOURCE: 窗口已满但挂载已记录，后续通过retrieve使用 */
            AIRY_LOG_INFO("mount: %s token_limit=%d status=%d", record_id, (err == AIRY_SUCCESS), err);
        }
        return err;
    }
#endif

    /* 降级路径：无 mounter 时，仅更新元数据 */
    void           *data = NULL;
    size_t          len  = 0;
    airy_err_t err  = airy_mr_l1_read(handle->l1_raw, record_id, &data, &len);
    if (err != AIRY_SUCCESS)
    {
        return err;
    }
    AIRY_FREE(data);

    if (context && context[0] && handle->meta_db)
    {
        airy_mr_raw_metadata_t *existing = NULL;
        airy_mr_raw_metadata_db_query(handle->meta_db, record_id, &existing);
        if (existing)
        {
            if (existing->source)
                AIRY_FREE(existing->source);
            existing->source = AIRY_STRDUP(context);
            existing->access_count++;
            existing->last_access = airy_time_current_ns();
            airy_mr_raw_metadata_db_upsert(handle->meta_db, existing);
            airy_mr_raw_metadata_free(existing);
        }
    }

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_get_rules(airy_mr_handle_t *handle,
                                            char                    ***out_rules,
                                            size_t                    *out_count)
{
    if (!handle || !out_rules || !out_count || !handle->initialized)
        return AIRY_EINVAL;

#ifndef MEMORYROVOL_OSS
    if (!handle->l4_rule_lock)
    {
        *out_rules = NULL;
        *out_count = 0;
        return AIRY_SUCCESS;
    }

    airy_mr_mutex_lock(handle->l4_rule_lock);
    size_t count = handle->l4_rule_count;
    if (count == 0 || !handle->l4_rules)
    {
        airy_mr_mutex_unlock(handle->l4_rule_lock);
        *out_rules = NULL;
        *out_count = 0;
        return AIRY_SUCCESS;
    }

    char **rules = (char **) AIRY_CALLOC(count, sizeof(char *));
    if (!rules)
    {
        airy_mr_mutex_unlock(handle->l4_rule_lock);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < count; i++)
    {
        rules[i] = AIRY_STRDUP(handle->l4_rules[i]);
        if (!rules[i])
        {
            for (size_t j = 0; j < i; j++)
                AIRY_FREE(rules[j]);
            AIRY_FREE(rules);
            airy_mr_mutex_unlock(handle->l4_rule_lock);
            return AIRY_ENOMEM;
        }
    }
    airy_mr_mutex_unlock(handle->l4_rule_lock);

    *out_rules = rules;
    *out_count = count;
    return AIRY_SUCCESS;
#else
    /* OSS 版不包含 L4 规则引擎：没有规则可返回，也不能以空集冒充成功。 */
    AIRY_LOG_WARN("airy_mr_get_rules: L4 rule engine not available in OSS build");
    *out_rules = NULL;
    *out_count = 0;
    return AIRY_ENOTSUP;
#endif
}

