/**
 * @file l3_bind.c
 * @brief L3 结构层公共 API：实体绑定与关系查询
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 关系 JSON 非法或关系添加失败时返回错误，但已注册实体不回滚；无 cJSON 时返回
 * AIRY_ENOTSUP 而非静默成功。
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

/* ==================== L3 结构层公共 API（C2: bridge 暴露 L3 bind_entity） ====================
 *
 * 此前 bridge 的 memoryrovol_l3_bind_entity / memoryrovol_l3_query_relations
 * 返回 ENOTSUP 桩（layer3_structure 为内部模块，无公共包装从 handle 暴露）。
 * 本节新增公共 API，内部转调 airy_mr_kg_* KG API，消除桩函数。
 */

#ifndef MEMORYROVOL_OSS
#ifdef AIRY_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

/* 关系类型字符串 → 枚举映射。未匹配时返回 AIRY_RELATION_ANY（调用方据weight建边）。 */
static airy_mr_relation_type_t l3_parse_relation_type(const char *type_str)
{
    if (!type_str)
        return AIRY_RELATION_ANY;
    if (strcmp(type_str, "BEFORE") == 0)
        return AIRY_RELATION_BEFORE;
    if (strcmp(type_str, "AFTER") == 0)
        return AIRY_RELATION_AFTER;
    if (strcmp(type_str, "CAUSES") == 0)
        return AIRY_RELATION_CAUSES;
    if (strcmp(type_str, "ENABLED_BY") == 0)
        return AIRY_RELATION_ENABLED_BY;
    if (strcmp(type_str, "MEMBERS_OF") == 0)
        return AIRY_RELATION_MEMBERS_OF;
    if (strcmp(type_str, "SIMILAR_TO") == 0)
        return AIRY_RELATION_SIMILAR_TO;
    return AIRY_RELATION_ANY;
}

#ifdef AIRY_HAS_CJSON
/* 遍历关系数组；重复关系按幂等成功处理，其余失败返回首个错误码。 */
static airy_err_t l3_add_rels(airy_mr_handle_t *handle, const char *record_id,
                              cJSON *rels, int *added, int *failed)
{
    airy_err_t first_err = AIRY_SUCCESS;
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, rels)
    {
        cJSON *to_node = cJSON_GetObjectItem(item, "to");
        cJSON *type_node = cJSON_GetObjectItem(item, "type");
        cJSON *weight_node = cJSON_GetObjectItem(item, "weight");
        const char *to_id;
        airy_mr_relation_type_t rel_type = AIRY_RELATION_ANY;
        float weight = 1.0f;
        airy_err_t add_err;
        airy_err_t rel_err;

        if (!to_node || !cJSON_IsString(to_node) || !to_node->valuestring ||
            !to_node->valuestring[0])
        {
            (*failed)++;
            if (first_err == AIRY_SUCCESS)
                first_err = AIRY_EINVAL;
            continue;
        }
        to_id = to_node->valuestring;
        if (type_node && cJSON_IsString(type_node))
            rel_type = l3_parse_relation_type(type_node->valuestring);
        if (weight_node && cJSON_IsNumber(weight_node))
            weight = (float)weight_node->valuedouble;

        add_err = airy_mr_kg_add_entity(handle->l3_struct, to_id);
        if (add_err != AIRY_SUCCESS && add_err != AIRY_EEXIST)
        {
            AIRY_LOG_DEBUG("l3_bind_entity: target add_entity '%s' failed (err=%d)",
                           to_id, (int)add_err);
            (*failed)++;
            if (first_err == AIRY_SUCCESS)
                first_err = add_err;
            continue;
        }

        rel_err = airy_mr_kg_add_relation(
            handle->l3_struct, record_id, to_id, rel_type, weight);
        if (rel_err == AIRY_SUCCESS || rel_err == AIRY_EEXIST)
            (*added)++;
        else
        {
            (*failed)++;
            if (first_err == AIRY_SUCCESS)
                first_err = rel_err;
        }
    }
    return first_err;
}
#endif

airy_err_t airy_mr_l3_bind_entity(airy_mr_handle_t *handle,
                                                 const char                 *record_id,
                                                 const char                 *entity_type,
                                                 const char                 *relations_json)
{
    if (!handle || !handle->initialized || !record_id)
        return AIRY_EINVAL;

    if (!handle->l3_struct)
        return AIRY_ENOTSUP;

    (void)entity_type; /* 当前 KG 无类型字段，保留供未来扩展 */

    /* 1. 注册实体节点 */
    airy_err_t err = airy_mr_kg_add_entity(handle->l3_struct, record_id);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_WARN("l3_bind_entity: add_entity failed for '%s' (err=%d)", record_id, (int)err);
        return err;
    }

    /* 2. 无关系 JSON 或为空 — 仅注册实体，成功返回 */
    if (!relations_json || !relations_json[0])
        return AIRY_SUCCESS;

#ifdef AIRY_HAS_CJSON
    cJSON *rels = cJSON_Parse(relations_json);
    if (!rels)
    {
        AIRY_LOG_WARN("l3_bind_entity: relations_json parse failed for '%s' — "
                         "entity registered but relations rejected", record_id);
        return AIRY_EINVAL; /* 实体已注册，关系解析失败不回滚 */
    }

    if (!cJSON_IsArray(rels))
    {
        AIRY_LOG_WARN("l3_bind_entity: relations_json not an array for '%s'", record_id);
        cJSON_Delete(rels);
        return AIRY_EINVAL;
    }

    int added = 0;
    int failed = 0;
    airy_err_t res = l3_add_rels(handle, record_id, rels, &added, &failed);
    cJSON_Delete(rels);
    if (res != AIRY_SUCCESS)
        AIRY_LOG_WARN("l3_bind_entity: '%s' %d/%d relations rejected", record_id,
                      failed, added + failed);
    AIRY_LOG_INFO("l3_bind_entity: '%s' registered, %d relations added, %d failed",
                     record_id, added, failed);
    return res;
#else
    /* 请求关系但无法解析：显式报错，不能把未生效的关系静默当成功。 */
    AIRY_LOG_WARN("l3_bind_entity: cJSON unavailable — entity '%s' registered "
                     "but relations_json not parsed", record_id);
    return AIRY_ENOTSUP;
#endif
}

airy_err_t airy_mr_l3_query_relations(airy_mr_handle_t *handle,
                                                     const char                 *entity_id,
                                                     char                      **out_json)
{
    if (!handle || !handle->initialized || !entity_id || !out_json)
        return AIRY_EINVAL;

    *out_json = NULL;

    if (!handle->l3_struct)
        return AIRY_ENOTSUP;

    char **related_ids = NULL;
    size_t count = 0;
    airy_err_t err = airy_mr_kg_query(
        handle->l3_struct, entity_id, AIRY_RELATION_ANY, &related_ids, &count);

    if (err == AIRY_ENOENT)
    {
        /* 实体不存在 — 返回空数组 JSON */
        *out_json = AIRY_STRDUP("[]");
        return AIRY_ENOENT;
    }
    if (err != AIRY_SUCCESS)
        return err;

    /* 构建 JSON 数组：["id1","id2",...]。先计算所需缓冲区大小。 */
    size_t total_len = 4; /* "[]" + nul */
    for (size_t i = 0; i < count; i++)
    {
        if (related_ids[i])
            total_len += strlen(related_ids[i]) + 4; /* "..." + , */
    }

    char *buf = (char *)AIRY_MALLOC(total_len);
    if (!buf)
    {
        for (size_t i = 0; i < count; i++)
            AIRY_FREE(related_ids[i]);
        AIRY_FREE(related_ids);
        return AIRY_ENOMEM;
    }

    size_t pos = 0;
    pos += snprintf(buf + pos, total_len - pos, "[");
    for (size_t i = 0; i < count; i++)
    {
        if (!related_ids[i])
            continue;
        const char *sep = (pos > 1) ? "," : "";
        pos += snprintf(buf + pos, total_len - pos, "%s\"%s\"", sep, related_ids[i]);
    }
    pos += snprintf(buf + pos, total_len - pos, "]");

    /* 释放 KG query 输出 */
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(related_ids[i]);
    AIRY_FREE(related_ids);

    *out_json = buf;
    return AIRY_SUCCESS;
}
#else
/* OSS 模式：L3 未编译，返回 ENOTSUP */
airy_err_t airy_mr_l3_bind_entity(airy_mr_handle_t *handle,
                                                 const char                 *record_id,
                                                 const char                 *entity_type,
                                                 const char                 *relations_json)
{
    (void)handle;
    (void)record_id;
    (void)entity_type;
    (void)relations_json;
    return AIRY_ENOTSUP;
}

airy_err_t airy_mr_l3_query_relations(airy_mr_handle_t *handle,
                                                     const char                 *entity_id,
                                                     char                      **out_json)
{
    (void)handle;
    (void)entity_id;
    if (out_json)
        *out_json = NULL;
    return AIRY_ENOTSUP;
}
#endif

