/**
 * @file memoryrovol_bridge_api.c
 * @brief memoryrovol_* → airy_mr_* 兼容垫片
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * 早期 CoreLoopThree 的 memoryrovol_bridge.c 通过弱符号引用一组分层 API
 * （memoryrovol_init / memoryrovol_l1_* / l2_* / l3_* / l4_* 等）与
 * MemoryRovol 集成。MemoryRovol 公共 API 使用 airy_mr_* 扁平命名，
 * 与 bridge 期望的符号名不一致。
 *
 * 0.1.19 C3（记忆引擎双栈塌缩）已退役该 CoreLoopThree bridge：树内消费面
 * （rs_semantic_cache）现直接以 __attribute__((weak)) 引用 airy_mr_l2_*，
 * 经 airy_atoms INTERFACE 在链接期绑定。本文件因此仅作为供树外集成方保留的
 * 可选垫片——提供 memoryrovol_* 强符号并内部转调到 airy_mr_* API，树内已无
 * 消费者引用这些符号。
 *
 * 符号映射：
 *   memoryrovol_init          → airy_mr_config_load/default + init
 *   memoryrovol_shutdown      → airy_mr_destroy
 *   memoryrovol_l1_write      → airy_mr_write_raw
 *   memoryrovol_l1_read       → airy_mr_get_raw
 *   memoryrovol_l1_delete     → airy_mr_delete_raw
 *   memoryrovol_l2_index      → no-op（write_raw 内部自动触发 L2 嵌入）
 *   memoryrovol_l2_search     → airy_mr_query
 *   memoryrovol_l3_bind_entity    → airy_mr_l3_bind_entity（C2: KG 转调）
 *   memoryrovol_l3_query_relations→ airy_mr_l3_query_relations（C2: KG 转调）
 *   memoryrovol_l4_evolve     → airy_mr_evolve
 *   memoryrovol_l4_forget     → airy_mr_forget
 *   memoryrovol_get_stats     → airy_mr_stats（签名适配）
 *   memoryrovol_health_check  → 简单健康状态 JSON
 *   memoryrovol_sync_*        → no-op（MemoryRovol 无独立同步原语，写入即持久化）
 */

#include "config.h"
#include "memoryrovol.h"

#include "airy_rt.h"
/* memory_compat.h 定义 AIRY_MALLOC/CALLOC/FREE/STRDUP 等。本文件在
 * MemoryRovol 产品构建中未被 force-include 覆盖，需显式包含。 */
#include "memory_compat.h"

#include <stdlib.h>
#include <string.h>

/* ==================== 生命周期 ==================== */

int memoryrovol_init(const char *config_path, void **out_ctx)
{
    if (!out_ctx) return -1;
    *out_ctx = NULL;

    airy_mr_config_t *cfg = NULL;
    airy_err_t ret;

    if (config_path && *config_path) {
        ret = airy_mr_config_load(config_path, &cfg);
    } else {
        ret = airy_mr_config_default(&cfg);
    }
    if (ret != AIRY_SUCCESS || !cfg) {
        return (int)ret;
    }

    airy_mr_handle_t *handle = NULL;
    ret = airy_mr_init(cfg, &handle);
    airy_mr_config_free(cfg);

    if (ret != AIRY_SUCCESS || !handle) {
        return (int)ret;
    }

    *out_ctx = (void *)handle;
    return 0;
}

void memoryrovol_shutdown(void *ctx)
{
    if (!ctx) return;
    airy_mr_destroy((airy_mr_handle_t *)ctx);
}

/* ==================== L1: 原始数据写入/读取/删除 ==================== */

int memoryrovol_l1_write(void *ctx, const void *data, size_t len,
                         const char *metadata_json, char **out_record_id)
{
    if (!ctx) return -1;
    return (int)airy_mr_write_raw(
        (airy_mr_handle_t *)ctx, data, len, metadata_json, out_record_id);
}

int memoryrovol_l1_read(void *ctx, const char *record_id, void **out_data,
                        size_t *out_len)
{
    if (!ctx) return -1;
    return (int)airy_mr_get_raw(
        (airy_mr_handle_t *)ctx, record_id, out_data, out_len);
}

int memoryrovol_l1_delete(void *ctx, const char *record_id)
{
    if (!ctx) return -1;
    return (int)airy_mr_delete_raw(
        (airy_mr_handle_t *)ctx, record_id);
}

/* ==================== L2: 特征提取/向量索引 ==================== */

int memoryrovol_l2_index(void *ctx, const char *record_id, const void *data,
                         size_t len, const char *metadata_json)
{
    /* MemoryRovol 的 airy_mr_write_raw 内部自动触发 L2 嵌入索引
     * （见 memoryrovol.c 的 write_raw 实现）。此函数为 no-op，保留以满足
     * bridge 的分层 API 契约——bridge 在 l1_write 成功后会调用 l2_index，
     * 此处不再重复索引。 */
    (void)ctx;
    (void)record_id;
    (void)data;
    (void)len;
    (void)metadata_json;
    return 0;
}

int memoryrovol_l2_search(void *ctx, const char *query_text, uint32_t limit,
                          char ***out_ids, float **out_scores, size_t *out_count)
{
    if (!ctx) return -1;
    return (int)airy_mr_query(
        (airy_mr_handle_t *)ctx, query_text, limit,
        out_ids, out_scores, out_count);
}

/* ==================== L3: 结构绑定/知识图谱 ==================== */

int memoryrovol_l3_bind_entity(void *ctx, const char *record_id,
                               const char *entity_type, const char *relations_json)
{
    /* C2: 转调 MemoryRovol 公共 L3 API。此前为 ENOTSUP 桩（layer3_structure
     * 为内部模块，无公共包装）。现在 memoryrovol.h 暴露
     * airy_mr_l3_bind_entity，内部转调 KG API，消除桩函数。 */
    if (!ctx) return -1;
    return (int)airy_mr_l3_bind_entity(
        (airy_mr_handle_t *)ctx, record_id, entity_type, relations_json);
}

int memoryrovol_l3_query_relations(void *ctx, const char *entity_id,
                                   char **out_json)
{
    /* C2: 转调 MemoryRovol 公共 L3 API。 */
    if (!ctx) return -1;
    return (int)airy_mr_l3_query_relations(
        (airy_mr_handle_t *)ctx, entity_id, out_json);
}

/* ==================== L4: 模式识别/进化 ==================== */

int memoryrovol_l4_evolve(void *ctx, int force)
{
    if (!ctx) return -1;
    return (int)airy_mr_evolve(
        (airy_mr_handle_t *)ctx, force);
}

int memoryrovol_l4_forget(void *ctx)
{
    if (!ctx) return -1;
    return (int)airy_mr_forget(
        (airy_mr_handle_t *)ctx);
}

/* ==================== 统计/健康检查 ==================== */

int memoryrovol_get_stats(void *ctx, void *out_stats, size_t stats_size)
{
    if (!ctx || !out_stats || stats_size == 0) return -1;

    char *json = NULL;
    airy_err_t ret = airy_mr_stats(
        (airy_mr_handle_t *)ctx, &json);
    if (ret != AIRY_SUCCESS || !json) {
        return (int)ret;
    }

    /* 复制到调用方缓冲区（bridge 语义：out_stats 是固定大小缓冲区） */
    size_t len = strlen(json);
    if (len >= stats_size) len = stats_size - 1;
    __builtin_memcpy(out_stats, json, len);
    ((char *)out_stats)[len] = '\0';

    AIRY_FREE(json);
    return 0;
}

int memoryrovol_health_check(void *ctx, char **out_json)
{
    if (!ctx) return -1;
    if (out_json) {
        /* ctx 有效即视为健康（MemoryRovol 句柄由 init 成功创建） */
        *out_json = AIRY_STRDUP("{\"status\":\"ok\",\"provider\":\"memoryrovol\"}");
        if (!*out_json) return -1;
    }
    return 0;
}

/* ==================== 同步操作（HYBRID 模式） ==================== */

int memoryrovol_sync_push(void *ctx, const char *record_id)
{
    /* MemoryRovol 无独立同步原语——write_raw 即持久化到 L1 原始卷。
     * no-op 返回成功，bridge 据此认为同步完成。 */
    (void)ctx;
    (void)record_id;
    return 0;
}

int memoryrovol_sync_pull(void *ctx, const char *filter_json, char ***out_ids,
                          size_t *out_count)
{
    /* MemoryRovol 数据已本地持久化，无需拉取。返回空结果集。 */
    (void)ctx;
    (void)filter_json;
    if (out_count) *out_count = 0;
    if (out_ids) *out_ids = NULL;
    return 0;
}

int memoryrovol_has_active_sync(void *ctx)
{
    /* 无异步同步任务，始终返回 false（0） */
    (void)ctx;
    return 0;
}
