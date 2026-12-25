/**
 * @file index_internal.h
 * @brief L2 HNSW 索引内部契约（index 单元族私有，不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.65：原 996 行 index.c 按职责拆为三单元（每件 < 500 行）：
 *   index.c        airy_mr_l2_* 公共 API 与文本嵌入生成
 *   index_hnsw.c   单层导航：余弦相似度、随机层级、启发式邻居选择、双向边
 *   index_build.c  HNSW 图创建/销毁、插入与 KNN 检索
 *
 * 三单元共享 HNSW 节点/索引布局与 l2 句柄字段，故在此收拢；
 * 对外契约仍是 include/layer2_feature.h，本文件只服务本目录三个 .c。
 */
#ifndef AIRY_MROVOL_INDEX_INTERNAL_H
#define AIRY_MROVOL_INDEX_INTERNAL_H

#include "../include/layer2_feature.h"

#include "logger.h"
#include "memory_compat.h"
#include "platform.h"
#include "string_compat.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_HNSW_M 16
#define DEFAULT_EF_CONSTRUCTION 200
#define DEFAULT_EF_SEARCH 100

typedef struct hnsw_node
{
    char               *id;
    float              *vector;
    float               norm;
    uint32_t            level;
    struct hnsw_node ***neighbors;
    size_t             *neighbor_counts;
    size_t             *neighbor_capacities;
    int                 deleted;
} hnsw_node_t;

typedef struct hnsw_index
{
    hnsw_node_t     **nodes;
    size_t            node_count;
    size_t            capacity;
    uint32_t          dimension;
    uint32_t          m;
    uint32_t          m_max;
    uint32_t          ef_construction;
    uint32_t          ef_search;
    struct hnsw_node *entry_point;
    uint32_t          max_level;
    airy_mr_mutex_t   mutex;
} hnsw_index_t;

struct airy_mr_layer2_feature
{
    hnsw_index_t        *hnsw;
    airy_mr_index_type_t index_type;
    char                 index_path[256];
    char                 embedding_model[128];
    uint32_t             dimension;
    uint32_t             m;
};

/* index_hnsw.c 提供：随机层级抽样（几何分布） */
uint32_t l2h_level(uint32_t m);

/* index_hnsw.c 提供：单层贪心导航，输出候选节点与相似度 */
void l2h_search(hnsw_index_t  *index,
                const float   *query,
                float          query_norm_sq,
                hnsw_node_t   *entry,
                uint32_t       level,
                uint32_t       ef,
                hnsw_node_t ***out_candidates,
                float        **out_dists,
                size_t        *out_count);

/* index_hnsw.c 提供：HNSW 论文 Algorithm 4 启发式邻居选择（含剪枝） */
size_t l2h_select(hnsw_node_t  *query_node,
                  float         query_norm_sq,
                  hnsw_node_t **candidates,
                  float        *candidate_dists,
                  size_t        candidate_count,
                  hnsw_node_t **result,
                  size_t        max_neighbors,
                  hnsw_index_t *index);

/* index_hnsw.c 提供：建立双向邻接边 */
void l2h_edge_add(hnsw_node_t *a, hnsw_node_t *b, uint32_t level, uint32_t m_max);

/* index_build.c 提供：建/销索引、插入向量、KNN 检索 */
hnsw_index_t *l2h_new(uint32_t dimension, uint32_t m);
void          l2h_free(hnsw_index_t *index);
airy_err_t    l2h_add(hnsw_index_t *index, const char *id, const float *vector);
airy_err_t    l2h_knn(hnsw_index_t *index,
                      const float  *query,
                      uint32_t      k,
                      char       ***out_ids,
                      float       **out_scores,
                      size_t       *out_count);

/* index_store.c 提供：目录级索引快照存取（index_path 持久化） */
airy_err_t    l2h_save(hnsw_index_t *index, const char *dir);
airy_err_t    l2h_load(hnsw_index_t *index, const char *dir);

#endif /* AIRY_MROVOL_INDEX_INTERNAL_H */
