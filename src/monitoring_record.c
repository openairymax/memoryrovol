/**
 * @file monitoring_record.c
 * @brief MemoryRovol 监控子系统：四类采集入口（写/读/查询/错误）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.71：从 652 行 monitoring.c 迁出的数据采集单元。函数体逐行搬运，未改
 * 语义与加锁边界。
 */

#include "monitoring_internal.h"

/* ==================== 数据收集 ==================== */

airy_err_t airy_mr_monitoring_record_write(airy_mr_monitoring_t *monitoring,
                                                int                   layer,
                                                uint64_t              bytes,
                                                uint64_t              duration_ns)
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    layer_monitoring_data_t *data = &monitoring->layer_data[layer];
    data->write_count++;
    data->total_write_bytes += bytes;
    data->total_write_time_ns += duration_ns;

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_read(airy_mr_monitoring_t *monitoring,
                                               int                   layer,
                                               uint64_t              bytes,
                                               uint64_t              duration_ns)
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    layer_monitoring_data_t *data = &monitoring->layer_data[layer];
    data->read_count++;
    data->total_read_bytes += bytes;
    data->total_read_time_ns += duration_ns;

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_query(airy_mr_monitoring_t *monitoring,
                                                uint64_t              duration_ns,
                                                uint64_t              recall_items,
                                                int                   cache_hit)
{
    if (!monitoring)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);

    retrieval_monitoring_data_t *data = &monitoring->retrieval_data;
    data->query_count++;
    data->total_query_time_ns += duration_ns;
    data->total_recall_items += recall_items;
    if (cache_hit)
    {
        data->cache_hit_count++;
    }

    airy_mr_mutex_unlock(monitoring->lock);
    return AIRY_SUCCESS;
}

airy_err_t airy_mr_monitoring_record_error(airy_mr_monitoring_t *monitoring,
                                                int                   layer,
                                                const char           *error_msg __attribute__((unused)))
{
    if (!monitoring || layer < 0 || layer > 3)
        return AIRY_EINVAL;

    airy_mr_mutex_lock(monitoring->lock);
    monitoring->layer_data[layer].error_count++;
    airy_mr_mutex_unlock(monitoring->lock);

    AIRY_LOG_ERROR("Error recorded in layer %d", layer);
    return AIRY_SUCCESS;
}
