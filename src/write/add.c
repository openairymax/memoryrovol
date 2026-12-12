/**
 * @file add.c
 * @brief 语义写入入口：许可与配额门禁、写前去重、三层按序落盘
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * L1 落盘成功而 L2/L3 注册失败时按写入顺序回滚，避免出现卷内有、索引无的悬空记录。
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

airy_err_t airy_mr_add_memory(airy_mr_handle_t *handle,
                                             const char                 *content,
                                             size_t                      content_len)
{
    if (!handle || !content || content_len == 0 || !handle->initialized)
    {
        return AIRY_EINVAL;
    }

    if (airy_mr_license_is_trial())
    {
        if (airy_mr_license_trial_expired())
            return AIRY_ELICENSE;
        if (airy_mr_license_trial_check_write() < 0)
            return AIRY_ELICENSE;
        airy_mr_license_trial_delay();
    }

    if (airy_mr_license_is_revoked())
        return AIRY_ELICENSE;

    if (airy_mr_metering_check_quota(AIRY_METER_RECORDS) < 0)
        return AIRY_ELICENSE;

    /* 2.4.2.1：写前查重——与库内近重复的内容不再落盘（同一回合反复
     * 写入/自我回灌从存储层直接拦截），返回成功（幂等语义）。 */
    int dedup_is_dup = 0;
    airy_err_t dedup_err =
        airy_mr_dedup_check(handle, content, content_len, &dedup_is_dup, NULL);
    if (dedup_err != AIRY_SUCCESS)
        return dedup_err;
    if (dedup_is_dup)
        return AIRY_SUCCESS;

    char                     id[64];
    static volatile uint64_t id_counter = 0;

#ifdef AIRY_HAS_UUID
    airy_uuid_error_t uuid_err = airy_uuid_with_prefix("mem_", id, sizeof(id));
    if (uuid_err != AIRY_UUID_SUCCESS)
    {
        snprintf(id,
                 sizeof(id),
                 "mem_%lu_%zu_%llu",
                 (unsigned long) time(NULL),
                 (size_t) handle,
                 (unsigned long long) ++id_counter);
    }
#else
    snprintf(id,
             sizeof(id),
             "mem_%lu_%zu_%llu",
             (unsigned long) time(NULL),
             (size_t) handle,
             (unsigned long long) ++id_counter);
#endif

    /* 写入 L1 原始卷 */
    uint64_t   t_write = airy_time_monotonic_ns();
    airy_err_t err     = airy_mr_l1_write(handle->l1_raw, id, content, content_len);
    if (err != AIRY_SUCCESS)
    {
        airy_mr_monitoring_record_error(handle->monitoring, 0, "l1_write");
        return err;
    }
    airy_mr_monitoring_record_write(
        handle->monitoring, 0, (uint64_t) content_len, airy_time_monotonic_ns() - t_write);

    err = airy_mr_l2_add(handle->l2_feature, id, content);
    if (err != AIRY_SUCCESS)
    {
        airy_mr_l1_delete(handle->l1_raw, id);
        return err;
    }

#ifndef MEMORYROVOL_OSS
    if (handle->l3_struct)
    {
        err = airy_mr_kg_add_entity(handle->l3_struct, id);
        if (err != AIRY_SUCCESS)
        {
            airy_mr_l2_remove(handle->l2_feature, id);
            airy_mr_l1_delete(handle->l1_raw, id);
            return err;
        }
    }
#endif

    airy_mr_metering_increment(AIRY_METER_RECORDS, 1);
    airy_mr_metering_increment(AIRY_METER_STORAGE_BYTES, (uint64_t) content_len);

    return AIRY_SUCCESS;
}

