/**
 * @file layer3_structure.h
 * @brief L3 结构层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_LAYER3_STRUCTURE_H
#define AGENTRT_LAYER3_STRUCTURE_H

#include "agentrt.h"

#include <stddef.h>
#include <stdint.h>

#ifndef AGENTRT_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
    #define AGENTRT_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
typedef struct sqlite3 sqlite3;
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 关系类型
     */
    typedef enum
    {
        AGENTRT_RELATION_BEFORE = 0,
        AGENTRT_RELATION_AFTER,
        AGENTRT_RELATION_CAUSES,
        AGENTRT_RELATION_ENABLED_BY,
        AGENTRT_RELATION_MEMBERS_OF,
        AGENTRT_RELATION_SIMILAR_TO,
        AGENTRT_RELATION_ANY = 0xFF
    } agentrt_relation_type_t;

    /**
     * @brief 关系边
     */
    typedef struct agentrt_relation
    {
        char                    *from_id;
        char                    *to_id;
        agentrt_relation_type_t  type;
        float                    weight;
        char                    *metadata_json;
        struct agentrt_relation *next;
    } agentrt_relation_t;

    typedef struct agentrt_binder
    {
        void            *data;
        agentrt_mutex_t *lock;
        char            *name;
        uint32_t         dimension;
        float           *Q;
        int              use_complex;
        int              q_repetitions; /**< 绑定重复次数（控制VSA卷积绑定强度，默认1） */
        void (*bind_matrices)(struct agentrt_binder *self, const float *input, float *output);
    } agentrt_binder_t;

    agentrt_error_t agentrt_binder_bind(agentrt_binder_t *binder,
                                        const float     **vectors,
                                        size_t            count,
                                        float           **out_result);

    /**
     * @brief 初始化Binder的Q矩阵为随机正交矩阵
     *
     * 使用高斯随机矩阵 + Gram-Schmidt正交化生成随机正交矩阵。
     * 在首次使用Binder之前调用，确保VSA绑定/解绑操作的正交性。
     */
    agentrt_error_t agentrt_binder_init_random_Q(agentrt_binder_t *binder);

    void agentrt_binder_cleanup(void);

    typedef struct agentrt_unbinder
    {
        agentrt_binder_t *binder;
        agentrt_mutex_t  *lock;
    } agentrt_unbinder_t;

    typedef struct agentrt_sequence_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        agentrt_mutex_t  *lock;
        float           **position_vectors;
        uint32_t          max_len;
        agentrt_binder_t *binder;
        int               position_encoding;
    } agentrt_sequence_encoder_t;

    typedef struct agentrt_relation_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        agentrt_mutex_t  *lock;
        sqlite3          *db;
        char             *db_path;
        float            *role_subject;
        float            *role_predicate;
        float            *role_object;
        agentrt_binder_t *binder;
    } agentrt_relation_encoder_t;

    typedef struct agentrt_layer3_structure_config
    {
        uint32_t    max_nodes;
        uint32_t    max_edges;
        float       similarity_threshold;
        const char *storage_path;
        const char *db_path;
    } agentrt_layer3_structure_config_t;

    /**
     * @brief 知识图谱句柄
     */
    typedef struct agentrt_knowledge_graph agentrt_knowledge_graph_t;

    /**
     * @brief 创建知识图谱
     */
    agentrt_error_t agentrt_knowledge_graph_create(agentrt_knowledge_graph_t **out);

    /**
     * @brief 销毁知识图谱
     */
    void agentrt_knowledge_graph_destroy(agentrt_knowledge_graph_t *kg);

    /**
     * @brief 添加实体
     */
    agentrt_error_t agentrt_knowledge_graph_add_entity(agentrt_knowledge_graph_t *kg, const char *entity_id);

    /**
     * @brief 添加关系
     */
    agentrt_error_t agentrt_knowledge_graph_add_relation(agentrt_knowledge_graph_t *kg,
                                                         const char                *from_id,
                                                         const char                *to_id,
                                                         agentrt_relation_type_t    type,
                                                         float                      weight);

    /**
     * @brief 查询关系
     */
    agentrt_error_t agentrt_knowledge_graph_query(agentrt_knowledge_graph_t *kg,
                                                  const char                *entity_id,
                                                  agentrt_relation_type_t    relation_type,
                                                  char                    ***out_related_ids,
                                                  size_t                    *out_count);

    /**
     * @brief 查找最短路径
     */
    agentrt_error_t agentrt_knowledge_graph_find_path(agentrt_knowledge_graph_t *kg,
                                                      const char                *from_id,
                                                      const char                *to_id,
                                                      char                    ***out_path,
                                                      size_t                    *out_path_length);

    agentrt_error_t agentrt_knowledge_graph_stats(agentrt_knowledge_graph_t *kg,
                                                  size_t                    *out_entity_count,
                                                  size_t                    *out_relation_count);

    /**
     * @brief 验证图谱边是否满足 BAN-179 五大约束
     *
     * 五大约束:
     *   1. 节点有效性: 边的两端节点必须存在于节点表中
     *   2. 边去重: 同一对节点之间最多一条同类型边
     *   3. 权重范围: 边权重必须在 [0.0, 1.0] 范围内
     *   4. 无自环: 禁止节点到自身的边
     *   5. 双向一致性: 如果 A→B 存在边，B→A 的权重必须 <= A→B
     */
    agentrt_error_t agentrt_knowledge_graph_validate_edge(agentrt_knowledge_graph_t *kg,
                                                          const char                *from_id,
                                                          const char                *to_id,
                                                          agentrt_relation_type_t    type,
                                                          float                      weight);

#ifdef __cplusplus
}
#endif

#endif /* AGENTRT_LAYER3_STRUCTURE_H */
