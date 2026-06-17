/**
 * @file layer3_structure.h
 * @brief L3 结构层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_LAYER3_STRUCTURE_H
#define AGENTOS_LAYER3_STRUCTURE_H

#include "agentos.h"

#include <stddef.h>
#include <stdint.h>

#ifndef AGENTOS_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
    #define AGENTOS_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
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
        AGENTOS_RELATION_BEFORE = 0,
        AGENTOS_RELATION_AFTER,
        AGENTOS_RELATION_CAUSES,
        AGENTOS_RELATION_ENABLED_BY,
        AGENTOS_RELATION_MEMBERS_OF,
        AGENTOS_RELATION_SIMILAR_TO,
        AGENTOS_RELATION_ANY = 0xFF
    } agentos_relation_type_t;

    /**
     * @brief 关系边
     */
    typedef struct agentos_relation
    {
        char                    *from_id;
        char                    *to_id;
        agentos_relation_type_t  type;
        float                    weight;
        char                    *metadata_json;
        struct agentos_relation *next;
    } agentos_relation_t;

    typedef struct agentos_binder
    {
        void            *data;
        agentos_mutex_t *lock;
        char            *name;
        uint32_t         dimension;
        float           *Q;
        int              use_complex;
        int              q_repetitions; /**< 绑定重复次数（控制VSA卷积绑定强度，默认1） */
        void (*bind_matrices)(struct agentos_binder *self, const float *input, float *output);
    } agentos_binder_t;

    agentos_error_t agentos_binder_bind(agentos_binder_t *binder,
                                        const float     **vectors,
                                        size_t            count,
                                        float           **out_result);

    /**
     * @brief 初始化Binder的Q矩阵为随机正交矩阵
     *
     * 使用高斯随机矩阵 + Gram-Schmidt正交化生成随机正交矩阵。
     * 在首次使用Binder之前调用，确保VSA绑定/解绑操作的正交性。
     */
    agentos_error_t agentos_binder_init_random_Q(agentos_binder_t *binder);

    void agentos_binder_cleanup(void);

    typedef struct agentos_unbinder
    {
        agentos_binder_t *binder;
        agentos_mutex_t  *lock;
    } agentos_unbinder_t;

    typedef struct agentos_sequence_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        agentos_mutex_t  *lock;
        float           **position_vectors;
        uint32_t          max_len;
        agentos_binder_t *binder;
        int               position_encoding;
    } agentos_sequence_encoder_t;

    typedef struct agentos_relation_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        agentos_mutex_t  *lock;
        sqlite3          *db;
        char             *db_path;
        float            *role_subject;
        float            *role_predicate;
        float            *role_object;
        agentos_binder_t *binder;
    } agentos_relation_encoder_t;

    typedef struct agentos_layer3_structure_config
    {
        uint32_t    max_nodes;
        uint32_t    max_edges;
        float       similarity_threshold;
        const char *storage_path;
        const char *db_path;
    } agentos_layer3_structure_config_t;

    /**
     * @brief 知识图谱句柄
     */
    typedef struct agentos_knowledge_graph agentos_knowledge_graph_t;

    /**
     * @brief 创建知识图谱
     */
    agentos_error_t agentos_knowledge_graph_create(agentos_knowledge_graph_t **out);

    /**
     * @brief 销毁知识图谱
     */
    void agentos_knowledge_graph_destroy(agentos_knowledge_graph_t *kg);

    /**
     * @brief 添加实体
     */
    agentos_error_t agentos_knowledge_graph_add_entity(agentos_knowledge_graph_t *kg, const char *entity_id);

    /**
     * @brief 添加关系
     */
    agentos_error_t agentos_knowledge_graph_add_relation(agentos_knowledge_graph_t *kg,
                                                         const char                *from_id,
                                                         const char                *to_id,
                                                         agentos_relation_type_t    type,
                                                         float                      weight);

    /**
     * @brief 查询关系
     */
    agentos_error_t agentos_knowledge_graph_query(agentos_knowledge_graph_t *kg,
                                                  const char                *entity_id,
                                                  agentos_relation_type_t    relation_type,
                                                  char                    ***out_related_ids,
                                                  size_t                    *out_count);

    /**
     * @brief 查找最短路径
     */
    agentos_error_t agentos_knowledge_graph_find_path(agentos_knowledge_graph_t *kg,
                                                      const char                *from_id,
                                                      const char                *to_id,
                                                      char                    ***out_path,
                                                      size_t                    *out_path_length);

    agentos_error_t agentos_knowledge_graph_stats(agentos_knowledge_graph_t *kg,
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
    agentos_error_t agentos_knowledge_graph_validate_edge(agentos_knowledge_graph_t *kg,
                                                          const char                *from_id,
                                                          const char                *to_id,
                                                          agentos_relation_type_t    type,
                                                          float                      weight);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_LAYER3_STRUCTURE_H */
