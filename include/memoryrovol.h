/**
 * @file memoryrovol.h
 * @brief MemoryRovol 系统主接口头文件
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_MEMORYROV_H
#define AGENTRT_MEMORYROV_H

#include "agentrt.h"
#include "config.h"
#include "forgetting.h"

#include <observability_compat.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief MemoryRovol 系统句柄（不透明指针）
     */
    typedef struct agentrt_memoryrov_handle agentrt_memoryrov_handle_t;

    /**
     * @brief 记忆记录结构体
     *
     * 表示从记忆系统中检索到的一条记忆记录，
     * 包含原始数据、元数据和相关性分数。
     */
    typedef struct agentrt_memory
    {
        char  *record_id;  /**< 记录唯一标识符 */
        void  *data;       /**< 原始数据指针 */
        size_t data_len;   /**< 数据长度 */
        char  *metadata;   /**< 元数据（JSON格式） */
        float  score;      /**< 相关性分数（0.0-1.0） */
        time_t created_at; /**< 创建时间戳 */
        time_t updated_at; /**< 最后更新时间戳 */
    } agentrt_memory_t;

    /**
     * @brief 初始化 MemoryRovol 系统
     * @param manager [in] 配置参数（如果为 NULL 则使用默认配置）
     * @param out_handle [out] 输出系统句柄
     * @ownership 调用者负责释放 out_handle
     * @threadsafe 是（可多次调用，但建议单次初始化）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_init(const agentrt_memoryrov_config_t *manager,
                                           agentrt_memoryrov_handle_t      **out_handle);

    /**
     * @brief 销毁 MemoryRovol 系统，释放所有资源
     * @param handle [in] 系统句柄
     * @ownership 释放 handle 及其内部所有资源
     * @threadsafe 否（销毁后不能再使用该句柄）
     * @reentrant 否
     */
    void agentrt_memoryrov_cleanup(agentrt_memoryrov_handle_t *handle);

    /**
     * @brief 执行记忆进化（模式挖掘、固化等）
     * @param handle [in] 系统句柄（非NULL）
     * @param force [in] 强制立即执行（忽略周期设置）
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_evolve(agentrt_memoryrov_handle_t *handle, int force);

    /**
     * @brief 获取系统统计信息（JSON 格式）
     * @param handle [in] 系统句柄（非NULL）
     * @param out_stats [out] 输出 JSON 字符串（需调用者释放）
     * @ownership 调用者负责释放 out_stats
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_stats(agentrt_memoryrov_handle_t *handle, char **out_stats);

    /* ==================== 高层封装接口（供 syscall 层使用） ==================== */

    /**
     * @brief 写入原始记忆数据
     * @param handle [in] 系统句柄（非NULL）
     * @param data [in] 原始数据（非NULL）
     * @param len [in] 数据长度
     * @param metadata [in] 元数据（JSON字符串，可为NULL）
     * @param out_record_id [out] 输出分配的唯一记录ID
     * @ownership 调用者负责释放 out_record_id
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_write_raw(
        agentrt_memoryrov_handle_t *handle, const void *data, size_t len, const char *metadata, char **out_record_id);

    /**
     * @brief 读取原始记忆数据
     * @param handle [in] 系统句柄（非NULL）
     * @param record_id [in] 记录ID（非NULL）
     * @param out_data [out] 输出数据
     * @param out_len [out] 输出数据长度
     * @ownership 调用者负责释放 out_data
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_get_raw(agentrt_memoryrov_handle_t *handle,
                                              const char                 *record_id,
                                              void                      **out_data,
                                              size_t                     *out_len);

    /**
     * @brief 删除原始记忆数据
     * @param handle [in] 系统句柄（非NULL）
     * @param record_id [in] 记录ID（非NULL）
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_delete_raw(agentrt_memoryrov_handle_t *handle, const char *record_id);

    /**
     * @brief 查询记忆（语义搜索）
     * @param handle [in] 系统句柄（非NULL）
     * @param query [in] 查询字符串（非NULL）
     * @param limit [in] 返回结果数量上限
     * @param out_record_ids [out] 输出记录ID数组
     * @param out_scores [out] 输出相关性分数数组
     * @param out_count [out] 输出结果数量
     * @ownership 调用者负责释放 out_record_ids 和 out_scores
     * @threadsafe 是（内部使用锁保护）
     * @reentrant 否
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_query(agentrt_memoryrov_handle_t *handle,
                                            const char                 *query,
                                            uint32_t                    limit,
                                            char                     ***out_record_ids,
                                            float                     **out_scores,
                                            size_t                     *out_count);

    /**
     * @brief 创建 MemoryRovol 系统实例
     * @return 系统句柄指针，失败返回 NULL
     * @ownership 调用者负责通过 agentrt_memoryrov_destroy 释放
     */
    agentrt_memoryrov_handle_t *agentrt_memoryrov_create(void);

    /**
     * @brief 销毁 MemoryRovol 系统实例
     * @param handle [in] 系统句柄（可为 NULL）
     */
    void agentrt_memoryrov_destroy(agentrt_memoryrov_handle_t *handle);

    agentrt_error_t agentrt_memoryrov_mount(agentrt_memoryrov_handle_t *handle,
                                            const char                 *record_id,
                                            const char                 *context);

    /**
     * @brief 添加记忆条目
     * @param handle [in] 系统句柄（非 NULL）
     * @param content [in] 记忆内容（非 NULL）
     * @param content_len [in] 内容长度
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_add_memory(agentrt_memoryrov_handle_t *handle,
                                                 const char                 *content,
                                                 size_t                      content_len);

    /**
     * @brief 检索记忆
     * @param handle [in] 系统句柄（非 NULL）
     * @param query [in] 查询字符串（非 NULL）
     * @param limit [in] 返回结果数量上限
     * @param out_results [out] 输出结果数组（需调用者释放）
     * @param out_count [out] 输出结果数量
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_retrieve(agentrt_memoryrov_handle_t *handle,
                                               const char                 *query,
                                               size_t                      limit,
                                               agentrt_memory_t          **out_results,
                                               size_t                     *out_count);

    agentrt_error_t agentrt_memoryrov_forget(agentrt_memoryrov_handle_t *handle);

    /**
     * @brief 获取 L4 模式层生成的所有规则
     * @param handle [in] 系统句柄（非 NULL）
     * @param out_rules [out] 输出规则文本数组（需调用者释放每条规则）
     * @param out_count [out] 输出规则数量
     * @return agentrt_error_t
     */
    agentrt_error_t agentrt_memoryrov_get_rules(agentrt_memoryrov_handle_t *handle,
                                                char                    ***out_rules,
                                                size_t                    *out_count);

    /* ==================== L3 结构层公共 API ==================== */

    /**
     * @brief 绑定实体到 L3 知识图谱并添加关系
     * @param handle [in] 系统句柄（非 NULL）
     * @param record_id [in] 记录/实体 ID（非 NULL），作为 KG 节点
     * @param entity_type [in] 实体类型标签（可为 NULL，当前 KG 不持久化类型，
     *                         仅供调用方语义标注；未来可扩展为节点元数据）
     * @param relations_json [in] 关系 JSON 数组（可为 NULL 或空数组，表示仅注册实体）。
     *         格式：[{"to":"rec_002","type":"BEFORE","weight":0.8}, ...]
     *         type 取值：BEFORE/AFTER/CAUSES/ENABLED_BY/MEMBERS_OF/SIMILAR_TO
     *         weight 范围 [0.0, 1.0]，缺省 1.0
     * @threadsafe 是（内部使用 KG 锁）
     * @return agentrt_error_t；OSS 模式（L3 未编译）返回 AGENTRT_ENOTSUP
     */
    agentrt_error_t agentrt_memoryrov_l3_bind_entity(agentrt_memoryrov_handle_t *handle,
                                                     const char                 *record_id,
                                                     const char                 *entity_type,
                                                     const char                 *relations_json);

    /**
     * @brief 查询实体在 L3 知识图谱中的所有关联实体
     * @param handle [in] 系统句柄（非 NULL）
     * @param entity_id [in] 实体 ID（非 NULL）
     * @param out_json [out] 输出 JSON 数组字符串（如 ["rec_002","rec_003"]），
     *         需调用者通过 AGENTRT_FREE 释放
     * @threadsafe 是（内部使用 KG 锁）
     * @return agentrt_error_t；实体不存在返回 AGENTRT_ENOENT；
     *         OSS 模式（L3 未编译）返回 AGENTRT_ENOTSUP
     */
    agentrt_error_t agentrt_memoryrov_l3_query_relations(agentrt_memoryrov_handle_t *handle,
                                                         const char                 *entity_id,
                                                         char                      **out_json);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_MEMORYROV_H */
