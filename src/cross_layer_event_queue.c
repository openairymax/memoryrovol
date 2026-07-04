/* SPDX-License-Identifier: LicenseRef-SPHARX-MemoryRovol-EULA-1.0 */
/*
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * cross_layer_event_queue.c - Cross-Layer Event Queue Implementation
 * 
 * 编码契约: 基于发布-订阅模式的事件队列，实现 MemoryRovol 四层间的解耦通信。
 * 各层通过 event_queue_push 发布事件，通过 event_queue_subscribe 订阅事件。
 */

#include "cross_layer_event.h"

#include <stdlib.h>
#include <string.h>
#include "memory_compat.h"
#include "error.h"
#include <time.h>

/* ==========================================================================
 *  内部数据结构
 * ========================================================================== */

#define MAX_EVENTS        1024
#define MAX_SUBSCRIBERS   64

/* 事件队列节点 */
typedef struct event_node {
    cross_layer_event_t *event;
    struct event_node    *next;
} event_node_t;

/* 订阅者 */
typedef struct {
    int                          subscription_id;
    cross_layer_event_type_t    event_type;
    cross_layer_event_callback_t callback;
    void                        *user_data;
    bool                         active;
} subscriber_t;

/* 全局状态 */
static struct {
    bool            initialized;
    event_node_t   *head;
    event_node_t   *tail;
    size_t          count;
    size_t          max_size;
    subscriber_t    subscribers[MAX_SUBSCRIBERS];
    size_t          subscriber_count;
    int             next_subscription_id;
    uint64_t        sequence_counter;
    agentos_mutex_t *lock;  /* 互斥锁 - 保护队列操作 */
} g_event_queue = {0};

/* ==========================================================================
 *  实现
 * ========================================================================== */

int cross_layer_event_init(size_t max_queue_size)
{
    if (g_event_queue.initialized)
        return AGENTOS_SUCCESS;

    AGENTOS_MEMSET(&g_event_queue, 0, sizeof(g_event_queue));
    g_event_queue.max_size = max_queue_size > 0 ? max_queue_size : MAX_EVENTS;
    g_event_queue.next_subscription_id = 1;

    g_event_queue.lock = agentos_mutex_create();
    if (!g_event_queue.lock)
        return AGENTOS_ENOMEM;

    g_event_queue.initialized = true;

    return AGENTOS_SUCCESS;
}

void cross_layer_event_cleanup(void)
{
    if (!g_event_queue.initialized)
        return;

    /* 清空事件队列 */
    event_node_t *node = g_event_queue.head;
    while (node)
    {
        event_node_t *next = node->next;
        if (node->event)
        {
            if (node->event->payload && node->event->payload_free_fn)
                node->event->payload_free_fn(node->event->payload);
            AGENTOS_FREE(node->event);
        }
        AGENTOS_FREE(node);
        node = next;
    }

    agentos_mutex_t *saved_lock = g_event_queue.lock;
    AGENTOS_MEMSET(&g_event_queue, 0, sizeof(g_event_queue));

    if (saved_lock)
    {
        agentos_mutex_free(saved_lock);
    }
}

cross_layer_event_t *cross_layer_event_create(cross_layer_event_type_t type,
                                              cross_layer_source_layer_t source,
                                              const char *record_id,
                                              void *payload,
                                              size_t payload_size,
                                              void (*payload_free_fn)(void *))
{
    cross_layer_event_t *event = (cross_layer_event_t *)AGENTOS_CALLOC(1, sizeof(cross_layer_event_t));
    if (!event)
        return NULL;

    event->type          = type;
    event->source_layer  = source;
    event->timestamp_ms  = (uint64_t)time(NULL) * 1000;
    event->payload       = payload;
    event->payload_size  = payload_size;
    event->payload_free_fn = payload_free_fn;

    if (record_id)
    {
        AGENTOS_STRNCPY_TERM(event->record_id, record_id, sizeof(event->record_id));
    }

    return event;
}

void cross_layer_event_destroy(cross_layer_event_t *event)
{
    if (!event)
        return;

    if (event->payload && event->payload_free_fn)
        event->payload_free_fn(event->payload);

    AGENTOS_FREE(event);
}

int event_queue_push(cross_layer_event_t *event)
{
    if (!g_event_queue.initialized || !event)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(g_event_queue.lock);

    if (g_event_queue.count >= g_event_queue.max_size)
    {
        /* 队列已满，丢弃最旧的事件 */
        event_node_t *old = g_event_queue.head;
        if (old)
        {
            g_event_queue.head = old->next;
            if (!g_event_queue.head)
                g_event_queue.tail = NULL;
            if (old->event)
                cross_layer_event_destroy(old->event);
            AGENTOS_FREE(old);
            g_event_queue.count--;
        }
    }

    event_node_t *node = (event_node_t *)AGENTOS_CALLOC(1, sizeof(event_node_t));
    if (!node)
    {
        agentos_mutex_unlock(g_event_queue.lock);
        return AGENTOS_ENOMEM;
    }

    event->sequence_id = ++g_event_queue.sequence_counter;
    node->event = event;

    if (g_event_queue.tail)
    {
        g_event_queue.tail->next = node;
        g_event_queue.tail = node;
    }
    else
    {
        g_event_queue.head = node;
        g_event_queue.tail = node;
    }
    g_event_queue.count++;

    agentos_mutex_unlock(g_event_queue.lock);
    return AGENTOS_SUCCESS;
}

int event_queue_subscribe(cross_layer_event_type_t event_type,
                          cross_layer_event_callback_t callback,
                          void *user_data)
{
    if (!g_event_queue.initialized || !callback)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(g_event_queue.lock);

    if (g_event_queue.subscriber_count >= MAX_SUBSCRIBERS)
    {
        agentos_mutex_unlock(g_event_queue.lock);
        return AGENTOS_ENOMEM;
    }

    size_t idx = g_event_queue.subscriber_count++;
    g_event_queue.subscribers[idx].subscription_id = g_event_queue.next_subscription_id++;
    g_event_queue.subscribers[idx].event_type      = event_type;
    g_event_queue.subscribers[idx].callback        = callback;
    g_event_queue.subscribers[idx].user_data       = user_data;
    g_event_queue.subscribers[idx].active          = true;

    int sub_id = g_event_queue.subscribers[idx].subscription_id;
    agentos_mutex_unlock(g_event_queue.lock);
    return sub_id;
}

int event_queue_unsubscribe(int subscription_id)
{
    if (!g_event_queue.initialized)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(g_event_queue.lock);

    for (size_t i = 0; i < g_event_queue.subscriber_count; i++)
    {
        if (g_event_queue.subscribers[i].subscription_id == subscription_id)
        {
            g_event_queue.subscribers[i].active = false;
            agentos_mutex_unlock(g_event_queue.lock);
            return AGENTOS_SUCCESS;
        }
    }

    agentos_mutex_unlock(g_event_queue.lock);
    return AGENTOS_EINVAL;
}

int event_queue_process(int max_events)
{
    if (!g_event_queue.initialized)
        return AGENTOS_EINVAL;

    int processed = 0;

    agentos_mutex_lock(g_event_queue.lock);

    while (g_event_queue.head && (max_events == 0 || processed < max_events))
    {
        event_node_t *node = g_event_queue.head;
        g_event_queue.head = node->next;
        if (!g_event_queue.head)
            g_event_queue.tail = NULL;
        g_event_queue.count--;

        if (node->event)
        {
            /* 分发事件到所有匹配的订阅者 */
            for (size_t i = 0; i < g_event_queue.subscriber_count; i++)
            {
                subscriber_t *sub = &g_event_queue.subscribers[i];
                if (sub->active && sub->callback &&
                    (sub->event_type == node->event->type || sub->event_type == 0))
                {
                    sub->callback(node->event, sub->user_data);
                }
            }
            cross_layer_event_destroy(node->event);
        }
        AGENTOS_FREE(node);
        processed++;
    }

    agentos_mutex_unlock(g_event_queue.lock);
    return processed;
}