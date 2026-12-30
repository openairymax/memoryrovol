/**
 * @file graph_internal.h
 * @brief L3 知识图谱内部契约（graph 单元族私有，不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.64：原 1444 行 graph.c 按职责拆为四单元（每件 < 500 行）：
 *   graph.c           哈希表、创建/销毁、实体查找、加实体
 *   graph_relation.c  加关系、边校验、实体邻域查询
 *   graph_path.c      路径查找与 BFS 状态机
 *   graph_query.c     统计、多跳邻域、置信度传播
 *
 * 三个内部单元要读实体链表与哈希表，故在此收拢节点类型与图谱结构定义；
 * 对外契约仍是 include/layer3_structure.h，本文件只服务本目录四个 .c。
 */
#ifndef AIRY_MROVOL_GRAPH_INTERNAL_H
#define AIRY_MROVOL_GRAPH_INTERNAL_H

#include "layer3_internal.h"

#include <stddef.h>

/**
 * @brief 哈希表条目：entity_id -> 数组索引
 */
typedef struct hash_entry
{
    char  *key;      /**< entity_id 字符串 */
    size_t value;    /**< entities 数组中的索引 */
    int    occupied; /**< 是否已占用 */
} hash_entry_t;

/**
 * @brief 实体节点
 */
typedef struct entity_node
{
    char               *id;
    airy_mr_relation_t *relations;
    size_t              relation_count;
    struct entity_node *next;
} entity_node_t;

/**
 * @brief 知识图谱结构
 */
struct airy_mr_knowledge_graph
{
    entity_node_t  **entities;
    size_t           entity_count;
    size_t           capacity;
    hash_entry_t    *hash_table;      /**< 哈希表：entity_id -> entity_index */
    size_t           hash_table_size; /**< 哈希表容量 */
    size_t           hash_entries;    /**< 哈希表条目数 */
    airy_mr_mutex_t *mutex;
    char            *store_path;      /**< 持久化数据库路径（NULL 表示纯内存） */
    int              store_ready;     /**< 持久化就绪标志 */
};

/* graph_store.c 提供：绑定持久化存储并回放既有图、增量写入实体/关系。 */
airy_err_t airy_mr_kg_bind_store(airy_mr_kg_t *kg, const char *path);
void       kg_store_entity(airy_mr_kg_t *kg, const char *id);
void       kg_store_relation(airy_mr_kg_t *kg, const char *from_id, const char *to_id,
                             airy_mr_relation_type_t type, float weight);

/* graph.c 提供：按 id 取实体节点（未命中返回 NULL） */
entity_node_t *kg_find_entity(airy_mr_kg_t *kg, const char *entity_id);

/* graph.c 提供：按 id 取实体下标（未命中返回 SIZE_MAX） */
size_t kg_find_index(airy_mr_kg_t *kg, const char *entity_id);

#endif /* AIRY_MROVOL_GRAPH_INTERNAL_H */
