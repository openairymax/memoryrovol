/**
 * @file layer3_structure.h
 * @brief L3 结构层接口
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_LAYER3_STRUCTURE_H
#define AIRY_LAYER3_STRUCTURE_H

#include "airy_rt.h"
#include "memory_compat.h"

#include <stddef.h>
#include <stdint.h>

#ifndef AIRY_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
    #define AIRY_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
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
        AIRY_RELATION_BEFORE = 0,
        AIRY_RELATION_AFTER,
        AIRY_RELATION_CAUSES,
        AIRY_RELATION_ENABLED_BY,
        AIRY_RELATION_MEMBERS_OF,
        AIRY_RELATION_SIMILAR_TO,
        AIRY_RELATION_ANY = 0xFF
    } airy_mr_relation_type_t;

    /**
     * @brief 关系边
     */
    typedef struct airy_mr_relation
    {
        char                    *from_id;
        char                    *to_id;
        airy_mr_relation_type_t  type;
        float                    weight;
        char                    *metadata_json;
        struct airy_mr_relation *next;
    } airy_mr_relation_t;

    typedef struct airy_mr_binder
    {
        void            *data;
        airy_mr_mutex_t *lock;
        char            *name;
        uint32_t         dimension;
        float           *Q;
        int              use_complex;
        int              q_repetitions; /**< 绑定重复次数（控制VSA卷积绑定强度，默认1） */
        void (*bind_matrices)(struct airy_mr_binder *self, const float *input, float *output);
    } airy_mr_binder_t;

    airy_err_t airy_mr_binder_bind(airy_mr_binder_t *binder,
                                        const float     **vectors,
                                        size_t            count,
                                        float           **out_result);

    /**
     * @brief 初始化Binder的Q矩阵为随机正交矩阵
     *
     * 使用高斯随机矩阵 + Gram-Schmidt正交化生成随机正交矩阵。
     * 在首次使用Binder之前调用，确保VSA绑定/解绑操作的正交性。
     */
    airy_err_t airy_mr_binder_init_random_Q(airy_mr_binder_t *binder);

    void airy_mr_binder_cleanup(void);

    typedef struct airy_mr_unbinder
    {
        airy_mr_binder_t *binder;
        airy_mr_mutex_t  *lock;
    } airy_mr_unbinder_t;

    typedef struct airy_mr_sequence_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        airy_mr_mutex_t  *lock;
        float           **position_vectors;
        uint32_t          max_len;
        airy_mr_binder_t *binder;
        int               position_encoding;
    } airy_mr_sequence_encoder_t;

    typedef struct airy_mr_relation_encoder
    {
        void             *model;
        uint32_t          dimension;
        char             *model_path;
        airy_mr_mutex_t  *lock;
        sqlite3          *db;
        char             *db_path;
        float            *role_subject;
        float            *role_predicate;
        float            *role_object;
        airy_mr_binder_t *binder;
    } airy_mr_relation_encoder_t;

    typedef struct airy_mr_l3_config
    {
        uint32_t    max_nodes;
        uint32_t    max_edges;
        float       similarity_threshold;
        const char *storage_path;
        const char *db_path;
    } airy_mr_l3_config_t;

    /**
     * @brief 知识图谱句柄
     */
    typedef struct airy_mr_knowledge_graph airy_mr_kg_t;

    /**
     * @brief 创建知识图谱
     */
    airy_err_t airy_mr_kg_create(airy_mr_kg_t **out);

    /**
     * @brief 绑定 sqlite 持久化并回放既有图（损坏时回落内存态）
     */
    airy_err_t airy_mr_kg_bind_store(airy_mr_kg_t *kg, const char *path);

    /**
     * @brief 销毁知识图谱
     */
    void airy_mr_kg_destroy(airy_mr_kg_t *kg);

    /**
     * @brief 添加实体
     */
    airy_err_t airy_mr_kg_add_entity(airy_mr_kg_t *kg, const char *entity_id);

    /**
     * @brief 添加关系
     */
    airy_err_t airy_mr_kg_add_relation(airy_mr_kg_t *kg,
                                                         const char                *from_id,
                                                         const char                *to_id,
                                                         airy_mr_relation_type_t    type,
                                                         float                      weight);

    /**
     * @brief 查询关系
     */
    airy_err_t airy_mr_kg_query(airy_mr_kg_t *kg,
                                                  const char                *entity_id,
                                                  airy_mr_relation_type_t    relation_type,
                                                  char                    ***out_related_ids,
                                                  size_t                    *out_count);

    /**
     * @brief 查找最短路径
     */
    airy_err_t airy_mr_kg_find_path(airy_mr_kg_t *kg,
                                                      const char                *from_id,
                                                      const char                *to_id,
                                                      char                    ***out_path,
                                                      size_t                    *out_path_length);

    airy_err_t airy_mr_kg_stats(airy_mr_kg_t *kg,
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
    airy_err_t airy_mr_kg_validate_edge(airy_mr_kg_t *kg,
                                                          const char                *from_id,
                                                          const char                *to_id,
                                                          airy_mr_relation_type_t    type,
                                                          float                      weight);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_LAYER3_STRUCTURE_H */
