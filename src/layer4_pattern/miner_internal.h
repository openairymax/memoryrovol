/**
 * @file miner_internal.h
 * @brief 模式挖掘器内部类型与跨单元契约（不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：原 806 行 miner.c 按职责拆为五单元。上下文结构体、默认配置宏与
 * 四个跨单元辅助函数原型集中在本头文件；对外契约不涉及本头（miner 系列
 * 函数目前只在模块内部使用，include/layer4_pattern.h 未声明）。
 */

#ifndef AIRY_LAYER4_MINER_INTERNAL_H
#define AIRY_LAYER4_MINER_INTERNAL_H

#include "airy_rt.h"
#include "clustering.h"
#include "layer4_internal.h"
#include "license.h"
#include "logger.h"
#include "persistence.h"
#include "rules.h"
#include "validator.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <string.h>

#ifndef MINER_DEFAULT_EMBEDDING_DIM
    #define MINER_DEFAULT_EMBEDDING_DIM 384
#endif
#include "platform.h"

#include <math.h>
#include <time.h>
#include <unistd.h>

#ifdef HAVE_RIPSER
    #include <ripser.h>
#endif

#ifdef HAVE_HDBSCAN
    #include <hdbscan/hdbscan.h>
#endif

/* 默认配置 */
#define DEFAULT_MIN_CLUSTER_SIZE 5
#define DEFAULT_PERSISTENCE_THRESHOLD 0.1
#define DEFAULT_MINING_INTERVAL 3600

struct airy_mr_l4_config
{
    int    auto_mining;
    int    mining_interval_sec;
    double min_persistence;
    double persistence_threshold;
    int    min_cluster_size;
    char  *pattern_storage_path;
    char   data_source[128];
};
typedef struct airy_mr_l4_config airy_mr_l4_config_t;

struct airy_mr_layer4_pattern
{
    airy_mr_persistence_t *pers_calc;
    airy_mr_clustering_t      *cluster_engine;
    airy_mr_rule_gen_t         *rule_gen;
    airy_mr_pattern_validator_t      *validator;
    airy_mr_mutex_t                  *lock;
    airy_mr_l4_config_t   manager;
    airy_thread_t                  auto_thread;
    int                               auto_running;
    void                             *data_source_ctx;
    airy_err_t (*get_vectors_func)(void *ctx, float **out_vectors, char ***out_ids, size_t *out_count);
    airy_mr_pattern_t **last_discovered_patterns;
    size_t              last_discovered_count;
};
typedef struct airy_mr_layer4_pattern airy_mr_l4_t;

/* 跨单元辅助函数（定义见 miner_cluster.c 与 miner_rules.c） */
float *mr_miner_dist(const float *vectors, size_t count, size_t dim);
airy_err_t mr_miner_pers(airy_mr_l4_t                        *miner,
                         const float                         *distance_matrix,
                         size_t                               count,
                         airy_mr_persistence_feature_t    ***out_features,
                         size_t                              *out_count);
airy_err_t mr_miner_clu(airy_mr_l4_t *miner,
                        const float  *vectors,
                        size_t        count,
                        int         **out_labels,
                        float       **out_centroids,
                        int          *out_num_clusters);
airy_err_t mr_miner_rule(airy_mr_l4_t     *miner,
                         const float     *vectors,
                         const char     **vector_ids,
                         size_t           count,
                         const int       *labels,
                         int              num_clusters,
                         airy_mr_pattern_t ***out_patterns,
                         size_t          *out_count);

/* 定义见 miner_mine.c 与 miner_auto.c，跨单元调用 */
airy_err_t airy_mr_pattern_miner_mine(airy_mr_l4_t *miner,
                                      const float           *vectors,
                                      const char           **vector_ids,
                                      size_t                 count,
                                      airy_mr_pattern_t   ***out_patterns,
                                      size_t                *out_count);
void airy_mr_pattern_miner_stop_auto(airy_mr_l4_t *miner);

#endif /* AIRY_LAYER4_MINER_INTERNAL_H */
