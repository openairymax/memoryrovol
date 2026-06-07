/**
 * @file memoryrovol_internal.h
 * @brief MemoryRovol 内部结构定义（仅供测试和内部模块使用）
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#ifndef MEMORYROVOL_INTERNAL_H
#define MEMORYROVOL_INTERNAL_H

#include "memoryrovol.h"
#include "layer1_raw.h"
#include "layer2_feature.h"

#ifndef MEMORYROVOL_OSS
#include "layer3_structure.h"
#include "layer4_pattern.h"
#include "forgetting.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief MemoryRovol 系统句柄结构（内部可见）
 */
struct agentos_memoryrov_handle {
    agentos_layer1_raw_t     *l1_raw;     /**< L1 原始卷 */
    agentos_layer2_feature_t *l2_feature; /**< L2 特征层 */
#ifndef MEMORYROVOL_OSS
    agentos_knowledge_graph_t   *l3_struct;  /**< L3 结构层（知识图谱） */
    agentos_rule_generator_t    *l4_pattern; /**< L4 模式层（规则生成器） */
    agentos_forgetting_engine_t *forgetting; /**< 遗忘模块 */
#else
    void *l3_struct;
    void *l4_pattern;
    void *forgetting;
#endif
    agentos_raw_metadata_db_t *meta_db;     /**< 元数据数据库 */
    int                        initialized; /**< 初始化标志 */
};

#ifdef __cplusplus
}
#endif

#endif /* MEMORYROVOL_INTERNAL_H */