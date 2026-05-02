/**
 * @file layer3_internal.h
 * @brief L3 结构层内部类型定义（不对外暴露）
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#ifndef AGENTOS_LAYER3_INTERNAL_H
#define AGENTOS_LAYER3_INTERNAL_H

#include "layer3_structure.h"
#include "agentos.h"
#include <stddef.h>
#include <stdint.h>

#ifndef AGENTOS_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
#define AGENTOS_LAYER3_STRUCTURE_SQLITE3_TYPEDEF
typedef struct sqlite3 sqlite3;
#endif

struct agentos_binder {
    void* data;
    agentos_mutex_t* lock;
    char* name;
    uint32_t dimension;
    float* Q;
    int use_complex;
    void (*bind_matrices)(struct agentos_binder* self, const float* input, float* output);
};

struct agentos_unbinder {
    agentos_binder_t* binder;
    agentos_mutex_t* lock;
};

struct agentos_sequence_encoder {
    void* model;
    uint32_t dimension;
    char* model_path;
    agentos_mutex_t* lock;
    float** position_vectors;
    uint32_t max_len;
    agentos_binder_t* binder;
    int position_encoding;
};

struct agentos_relation_encoder {
    void* model;
    uint32_t dimension;
    char* model_path;
    agentos_mutex_t* lock;
    sqlite3* db;
    char* db_path;
    float* role_subject;
    float* role_predicate;
    float* role_object;
    agentos_binder_t* binder;
};

typedef struct agentos_knowledge_graph_node {
    char* id;
    float* embedding;
    uint32_t embedding_dim;
    struct agentos_knowledge_graph_node* next;
} agentos_knowledge_graph_node_t;

typedef struct agentos_knowledge_graph_edge {
    char* from_id;
    char* to_id;
    agentos_relation_type_t type;
    float weight;
    struct agentos_knowledge_graph_edge* next;
} agentos_knowledge_graph_edge_t;

struct agentos_knowledge_graph {
    agentos_knowledge_graph_node_t* nodes;
    agentos_knowledge_graph_edge_t* edges;
    size_t node_count;
    size_t edge_count;
    uint32_t max_nodes;
    uint32_t max_edges;
    float similarity_threshold;
    agentos_mutex_t* lock;
};

#endif
