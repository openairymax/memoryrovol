/**
 * @file raw_ops.c
 * @brief 原始卷读写：按 id 直写直读、元数据落库、删除
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 元数据时间戳一律取墙钟：单调钟以本次开机为原点，跨重启会让遗忘引擎判定为未来访问。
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

airy_err_t airy_mr_write_raw(
    airy_mr_handle_t *handle, const void *data, size_t len, const char *metadata, char **out_record_id)
{
    if (!handle || !data || len == 0 || !out_record_id || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    if (airy_mr_license_is_trial())
    {
        if (airy_mr_license_trial_expired())
            return AIRY_ELICENSE;
        if (airy_mr_license_trial_check_write() < 0)
            return AIRY_ELICENSE;
        airy_sleep_ms(AIRY_TRIAL_DELAY_SEC * 1000);
    }

    if (airy_mr_license_is_revoked())
        return AIRY_ELICENSE;

    if (airy_mr_metering_check_quota(AIRY_METER_RECORDS) < 0)
        return AIRY_ELICENSE;

    /* 2.4.2.1：写前查重——与库内近重复的内容不再落盘，直接返回既有
     * record_id（幂等语义），从存储层根治记忆污染与自我回灌。 */
    int dedup_is_dup = 0;
    airy_err_t dedup_err =
        airy_mr_dedup_check(handle, (const char *) data, len, &dedup_is_dup, out_record_id);
    if (dedup_err != AIRY_SUCCESS)
        return dedup_err;
    if (dedup_is_dup)
        return AIRY_SUCCESS;

    char id[64];
#ifdef AIRY_HAS_UUID
    airy_uuid_error_t uuid_err = airy_uuid_with_prefix("raw_", id, sizeof(id));
    if (uuid_err != AIRY_UUID_SUCCESS)
    {
        snprintf(id, sizeof(id), "raw_%lu_%zu", (unsigned long) time(NULL), (size_t) handle);
    }
#else
    snprintf(id, sizeof(id), "raw_%lu_%zu", (unsigned long) time(NULL), (size_t) handle);
#endif
    uint64_t   t_write = airy_time_monotonic_ns();
    airy_err_t err     = airy_mr_l1_write(handle->l1_raw, id, (const char *) data, len);
    if (err != AIRY_SUCCESS)
    {
        airy_mr_monitoring_record_error(handle->monitoring, 0, "l1_write_raw");
        return err;
    }
    airy_mr_monitoring_record_write(
        handle->monitoring, 0, (uint64_t) len, airy_time_monotonic_ns() - t_write);
    *out_record_id = AIRY_STRDUP(id);
    if (!*out_record_id)
    {
        /* === C3 配套: 事务回滚用 purge 物理清除，避免遗留 tombstone === */
        airy_mr_l1_purge(handle->l1_raw, id);
        return AIRY_ENOMEM;
    }

    /* === FIX F1: 写入后同步索引到 L2 特征层 === */
    err = airy_mr_l2_add(handle->l2_feature, id, (const char *) data);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_WARN("write_raw: L2 index failed for %s (err=%d), record stored in L1 only", id, err);
    }

#ifndef MEMORYROVOL_OSS
    /* === FIX F1: 写入后同步注册到 L3 知识图谱 === */
    if (handle->l3_struct)
    {
        err = airy_mr_kg_add_entity(handle->l3_struct, id);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_WARN("write_raw: L3 entity registration failed for %s (err=%d)", id, err);
        }
    }
#endif

    if (metadata && metadata[0] && handle->meta_db)
    {
        airy_mr_raw_metadata_t meta;
        AIRY_MEMSET(&meta, 0, sizeof(meta));
        meta.record_id    = AIRY_STRDUP(id);
        meta.data_len     = len;
        meta.data_size    = len;
        meta.content_type = AIRY_STRDUP(metadata);
        /* 持久化时间戳必须是墙钟：单调钟以本次开机为原点，跨重启后
         * 旧值会大于新读数，遗忘引擎据此判定"未来访问"而永不过期。 */
        meta.created_ns   = airy_time_current_ns();
        meta.modified_ns  = meta.created_ns;
        meta.last_access  = meta.created_ns;
        meta.timestamp    = meta.created_ns;
        meta.access_count = 0;
        meta.importance   = airy_mr_imp_score(metadata, len);
        airy_mr_raw_metadata_db_upsert(handle->meta_db, &meta);
        AIRY_FREE(meta.record_id);
        AIRY_FREE(meta.content_type);
    }

    airy_mr_metering_increment(AIRY_METER_RECORDS, 1);
    airy_mr_metering_increment(AIRY_METER_STORAGE_BYTES, (uint64_t) len);

    return AIRY_SUCCESS;
}

airy_err_t airy_mr_get_raw(airy_mr_handle_t *handle,
                                          const char                 *record_id,
                                          void                      **out_data,
                                          size_t                     *out_len)
{
    if (!handle || !record_id || !out_data || !out_len || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    uint64_t   t_read = airy_time_monotonic_ns();
    airy_err_t err    = airy_mr_l1_read(handle->l1_raw, record_id, out_data, out_len);
    if (err != AIRY_SUCCESS)
    {
        airy_mr_monitoring_record_error(handle->monitoring, 0, "l1_read");
        return err;
    }
    airy_mr_monitoring_record_read(
        handle->monitoring, 0, (uint64_t) *out_len, airy_time_monotonic_ns() - t_read);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_delete_raw(airy_mr_handle_t *handle, const char *record_id)
{
    if (!handle || !record_id || !handle->initialized)
    {
        return AIRY_EINVAL;
    }
    return airy_mr_l1_delete(handle->l1_raw, record_id);
}

