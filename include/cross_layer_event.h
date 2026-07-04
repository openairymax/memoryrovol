/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/*
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * cross_layer_event.h - Cross-Layer Event Queue Communication
 * 
 * 编码契约: 层级间通过事件队列通信，禁止直接调用跨层函数。
 * 事件总线的发布-订阅模式解耦 MemoryRovol 四层架构。
 */

#ifndef MEMORYROVOL_CROSS_LAYER_EVENT_H
#define MEMORYROVOL_CROSS_LAYER_EVENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 *  事件类型定义
 * ========================================================================== */

typedef enum {
    /* L1 → L2: 原始数据存储事件 */
    AGENTOS_EVENT_RECORD_APPENDED  = 0x01,

    /* L2 → L3: 嵌入向量计算完成 */
    AGENTOS_EVENT_EMBEDDING_CREATED = 0x02,

    /* L3 → L4: 图结构更新 */
    AGENTOS_EVENT_STRUCTURE_UPDATED = 0x03,

    /* L4 → 调度: 聚类结果可用 */
    AGENTOS_EVENT_PATTERN_ANALYZED  = 0x04,

    /* 系统事件 */
    AGENTOS_EVENT_SYSTEM_SHUTDOWN   = 0xF0,
    AGENTOS_EVENT_SYSTEM_ERROR      = 0xF1
} cross_layer_event_type_t;

/* 事件来源层级 */
typedef enum {
    AGENTOS_LAYER_L1 = 1,
    AGENTOS_LAYER_L2 = 2,
    AGENTOS_LAYER_L3 = 3,
    AGENTOS_LAYER_L4 = 4
} cross_layer_source_layer_t;

/* ==========================================================================
 *  事件数据结构
 * ========================================================================== */

typedef struct {
    cross_layer_event_type_t  type;          /* 事件类型 */
    cross_layer_source_layer_t source_layer; /* 事件来源层级 */
    uint64_t                   timestamp_ms; /* 事件时间戳 */
    uint64_t                   sequence_id;  /* 事件序列号 */
    char                       record_id[64];/* 关联的记录 ID */
    void                      *payload;      /* 事件负载数据 */
    size_t                     payload_size; /* 负载大小 */
    void                     (*payload_free_fn)(void *); /* 负载释放函数 */
} cross_layer_event_t;

/* ==========================================================================
 *  事件回调类型
 * ========================================================================== */

typedef void (*cross_layer_event_callback_t)(const cross_layer_event_t *event, void *user_data);

/* ==========================================================================
 *  公共 API
 * ========================================================================== */

/**
 * @brief 初始化跨层事件队列
 * @param max_queue_size 最大队列大小 (0 = 无限制)
 * @return 0 成功, 负数失败
 */
int cross_layer_event_init(size_t max_queue_size);

/**
 * @brief 清理跨层事件队列
 */
void cross_layer_event_cleanup(void);

/**
 * @brief 发布事件到事件队列
 * @param event 事件 (所有权转移至队列)
 * @return 0 成功, 负数失败
 */
int event_queue_push(cross_layer_event_t *event);

/**
 * @brief 订阅特定类型的事件
 * @param event_type 事件类型
 * @param callback   回调函数
 * @param user_data  用户数据
 * @return 订阅 ID (>= 0 成功, 负数失败)
 */
int event_queue_subscribe(cross_layer_event_type_t event_type,
                          cross_layer_event_callback_t callback,
                          void *user_data);

/**
 * @brief 取消订阅
 * @param subscription_id 订阅 ID
 * @return 0 成功, 负数失败
 */
int event_queue_unsubscribe(int subscription_id);

/**
 * @brief 处理事件队列中的事件 (分发至订阅者)
 * @param max_events 单次处理的最大事件数 (0 = 处理所有)
 * @return 已处理的事件数
 */
int event_queue_process(int max_events);

/**
 * @brief 创建事件
 * @param type   事件类型
 * @param source 来源层级
 * @param record_id 关联记录 ID
 * @param payload 负载数据 (所有权转移)
 * @param payload_size 负载大小
 * @param payload_free_fn 负载释放函数
 * @return 新事件 (调用者拥有所有权)
 */
cross_layer_event_t *cross_layer_event_create(cross_layer_event_type_t type,
                                              cross_layer_source_layer_t source,
                                              const char *record_id,
                                              void *payload,
                                              size_t payload_size,
                                              void (*payload_free_fn)(void *));

/**
 * @brief 销毁事件
 * @param event 事件
 */
void cross_layer_event_destroy(cross_layer_event_t *event);

#ifdef __cplusplus
}
#endif

#endif /* MEMORYROVOL_CROSS_LAYER_EVENT_H */