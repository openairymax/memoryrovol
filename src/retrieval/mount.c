/**
 * @file mount.c
 * @brief 挂载算子：将记忆按上下文窗口限制加载到工作记忆
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "../include/layer1_raw.h"
#include "../include/license.h"
#include "../include/retrieval.h"
#include "agentos.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <string.h>

struct agentos_token_counter
{
    void *impl;
};
typedef struct agentos_token_counter agentos_token_counter_t;

static size_t agentos_token_counter_count(void *counter __attribute__((unused)), const char *text)
{
    if (!text)
        return 0;
    size_t count   = 0;
    int    in_word = 0;
    for (const char *p = text; *p; p++)
    {
        if ((unsigned char) *p > 32)
        {
            if (!in_word)
            {
                count++;
                in_word = 1;
            }
        }
        else
        {
            in_word = 0;
        }
    }
    return count;
}

typedef struct mount_entry
{
    char               *record_id;
    char               *content;
    size_t              token_count;
    uint64_t            last_access;
    struct mount_entry *next;
    struct mount_entry *prev;  /**< O9: 双向链表前驱指针，支持 O(1) 尾部删除 */
} mount_entry_t;

struct agentos_mounter
{
    agentos_layer1_raw_t *layer1;        /**< 原始层，用于读取内容 */
    void                 *token_counter; /**< token 计数器（opaque handle）*/
    size_t                token_limit;   /**< 最大允许 token 数 */
    mount_entry_t        *mounted;       /**< 已挂载的记忆链表（头=最新） */
    mount_entry_t        *tail;          /**< O9: 链表尾指针（最旧=LRU候选项） */
    agentos_mutex_t      *lock;
};
typedef struct agentos_mounter agentos_mounter_t;

agentos_error_t agentos_mounter_create(agentos_layer1_raw_t *layer1,
                                       void                 *token_counter,
                                       size_t                token_limit,
                                       agentos_mounter_t   **out_mounter)
{

    if (!layer1 || !token_counter || token_limit == 0 || !out_mounter)
    {
        AGENTOS_LOG_ERROR("Invalid parameters to mounter_create");
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mounter_t *m = (agentos_mounter_t *) AGENTOS_CALLOC(1, sizeof(agentos_mounter_t));
    if (!m)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_create: failed to allocate mounter");
        return AGENTOS_ENOMEM;
    }

    m->layer1        = layer1;
    m->token_counter = token_counter;
    m->token_limit   = token_limit;
    m->lock          = agentos_mutex_create();
    if (!m->lock)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_create: failed to create mutex");
        AGENTOS_FREE(m);
        return AGENTOS_ENOMEM;
    }

    *out_mounter = m;
    return AGENTOS_SUCCESS;
}

void agentos_mounter_destroy(agentos_mounter_t *mounter)
{
    if (!mounter)
        return;
    agentos_mutex_lock(mounter->lock);
    mount_entry_t *e = mounter->mounted;
    while (e)
    {
        mount_entry_t *next = e->next;
        AGENTOS_FREE(e->record_id);
        AGENTOS_FREE(e->content);
        AGENTOS_FREE(e);
        e = next;
    }
    agentos_mutex_unlock(mounter->lock);
    agentos_mutex_destroy(mounter->lock);
    AGENTOS_FREE(mounter);
}

agentos_error_t agentos_mounter_mount(agentos_mounter_t *mounter,
                                      const char        *record_id,
                                      const char        *context,
                                      char             **out_content)
{

    (void)context;
    if (!mounter || !record_id || !out_content)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_mount: invalid parameters, mounter=%p record_id=%p out_content=%p",
                          (const void *)mounter, (const void *)record_id, (void *)out_content);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    // 从原始层读取数据
    void           *data = NULL;
    size_t          len  = 0;
    agentos_error_t err  = agentos_layer1_raw_read(mounter->layer1, record_id, &data, &len);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_mount: failed to read raw data for %s, err=%d", record_id, err);
        return err;
    }

    // 假设数据是文本，转换为字符串
    char *text = (char *) data;
    if (len == 0)
    {
        *out_content = AGENTOS_STRDUP("");
        AGENTOS_FREE(data);
        return AGENTOS_SUCCESS;
    }
    if (text[len - 1] != '\0')
    {
        char *new_text = (char *) AGENTOS_MALLOC(len + 1);
        if (!new_text)
        {
            AGENTOS_LOG_ERROR("agentos_mounter_mount: failed to allocate new_text, len=%zu", len);
            AGENTOS_FREE(data);
            return AGENTOS_ENOMEM;
        }
        AGENTOS_MEMCPY_SAFE(new_text, data, len, len + 1);
        new_text[len] = '\0';
        AGENTOS_FREE(data);
        data = NULL;
        text = new_text;
    }

    // 计算 token �?
    size_t tokens = agentos_token_counter_count(mounter->token_counter, text);

    // 检查是否超过限�?
    size_t current_tokens = 0;
    agentos_mutex_lock(mounter->lock);
    mount_entry_t *e = mounter->mounted;
    while (e)
    {
        current_tokens += e->token_count;
        e = e->next;
    }

    /* === O9: LRU淘汰 —— O(1) 尾指针移除 ===
     * 双向链表: head=最新插入, tail=最旧插入。
     * 由于挂载操作不涉及访问重排序，tail 即为 LRU 条目。
     * prev 指针使得尾部删除为 O(1)。 */
    while (current_tokens + tokens > mounter->token_limit && mounter->mounted)
    {
        mount_entry_t *lru = mounter->tail;
        if (!lru) break;
        current_tokens -= lru->token_count;
        /* O(1) 移除尾节点 */
        if (lru->prev)
        {
            lru->prev->next  = NULL;
            mounter->tail    = lru->prev;
        }
        else
        {
            /* 唯一节点 */
            mounter->mounted = NULL;
            mounter->tail    = NULL;
        }
        AGENTOS_FREE(lru->record_id);
        AGENTOS_FREE(lru->content);
        AGENTOS_FREE(lru);
    }

    if (current_tokens + tokens > mounter->token_limit)
    {
        /* 即使淘汰所有条目后仍超过限制（单个条目太大） */
        agentos_mutex_unlock(mounter->lock);
        AGENTOS_FREE(text);
        AGENTOS_LOG_WARN("agentos_mounter_mount: entry too large (%zu tokens) for token limit (%zu)", tokens, mounter->token_limit);
        return AGENTOS_ERESOURCE;
    }

    // 添加到挂载链?
    mount_entry_t *entry = (mount_entry_t *) AGENTOS_MALLOC(sizeof(mount_entry_t));
    if (!entry)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_mount: failed to allocate mount entry");
        agentos_mutex_unlock(mounter->lock);
        AGENTOS_FREE(text);
        return AGENTOS_ENOMEM;
    }
    entry->record_id   = AGENTOS_STRDUP(record_id);
    entry->content     = text; // 转移所有权
    entry->token_count = tokens;
    entry->last_access = agentos_time_monotonic_ns();
    /* O9: 双向链表，插入头部 */
    entry->next        = mounter->mounted;
    entry->prev        = NULL;
    if (mounter->mounted)
        mounter->mounted->prev = entry;
    mounter->mounted   = entry;
    if (!mounter->tail)
        mounter->tail = entry; /* 第一个节点，同时是尾 */
    agentos_mutex_unlock(mounter->lock);

    *out_content = AGENTOS_STRDUP(entry->content);
    return AGENTOS_SUCCESS;
}

agentos_error_t agentos_mounter_unmount(agentos_mounter_t *mounter, const char *record_id)
{

    if (!mounter || !record_id)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_unmount: invalid parameters, mounter=%p record_id=%p",
                          (const void *)mounter, (const void *)record_id);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(mounter->lock);
    /* O9: 双向链表 O(1) 移除 */
    mount_entry_t *e = mounter->mounted;
    while (e)
    {
        if (strcmp(e->record_id, record_id) == 0)
        {
            /* 更新前驱 */
            if (e->prev)
                e->prev->next = e->next;
            else
                mounter->mounted = e->next;
            /* 更新后继 */
            if (e->next)
                e->next->prev = e->prev;
            else
                mounter->tail = e->prev;
            AGENTOS_FREE(e->record_id);
            AGENTOS_FREE(e->content);
            AGENTOS_FREE(e);
            agentos_mutex_unlock(mounter->lock);
            return AGENTOS_SUCCESS;
        }
        e = e->next;
    }
    agentos_mutex_unlock(mounter->lock);
    return AGENTOS_ENOENT;
}

agentos_error_t agentos_mounter_list(agentos_mounter_t *mounter, char ***out_ids, size_t *out_count)
{

    if (!mounter || !out_ids || !out_count)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_list: invalid parameters, mounter=%p out_ids=%p out_count=%p",
                          (const void *)mounter, (void *)out_ids, (void *)out_count);
        return AGENTOS_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_L3_STRUCTURE))
        return AGENTOS_ELICENSE;

    agentos_mutex_lock(mounter->lock);
    size_t         count = 0;
    mount_entry_t *e     = mounter->mounted;
    while (e)
    {
        count++;
        e = e->next;
    }

    if (count > SIZE_MAX / sizeof(char *))
    {
        agentos_mutex_unlock(mounter->lock);
        return AGENTOS_EOVERFLOW;
    }
    char **ids = (char **) AGENTOS_MALLOC(count * sizeof(char *));
    if (!ids)
    {
        AGENTOS_LOG_ERROR("agentos_mounter_list: failed to allocate ids, count=%zu", count);
        agentos_mutex_unlock(mounter->lock);
        return AGENTOS_ENOMEM;
    }

    size_t i = 0;
    e        = mounter->mounted;
    while (e)
    {
        ids[i] = AGENTOS_STRDUP(e->record_id);
        if (!ids[i])
        {
            for (size_t j = 0; j < i; j++)
                AGENTOS_FREE(ids[j]);
            AGENTOS_FREE(ids);
            agentos_mutex_unlock(mounter->lock);
            return AGENTOS_ENOMEM;
        }
        i++;
        e = e->next;
    }
    agentos_mutex_unlock(mounter->lock);

    *out_ids   = ids;
    *out_count = count;
    return AGENTOS_SUCCESS;
}
