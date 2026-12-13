/**
 * @file memory_pool_defrag.c
 * @brief 内存池碎片整理实现（O15）：把地址相邻的空闲块合并为一个大块
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 空闲链按「最近释放者在前」插入，天然无序；相邻空闲块在链上相距很远，所以
 * 只做「把块搬回空闲链」的压缩并不能降低碎片，必须按地址配对合并。本文件
 * 只做这一件事：收集、按地址排序、合并相邻块、重建双向链。
 */

#include "memory_pool.h"

#include "airy_rt.h"

#include <stdint.h>

static uint64_t free_block_count_locked(memory_pool_t *pool)
{
    uint64_t count = 0;
    for (memory_block_header_t *block = pool->free_list; block; block = block->next)
        count++;
    return count;
}

uint64_t memory_pool_get_free_block_count(memory_pool_t *pool)
{
    if (!pool)
        return 0;
    if (pool->lock)
        airy_mr_mutex_lock(pool->lock);
    uint64_t count = free_block_count_locked(pool);
    if (pool->lock)
        airy_mr_mutex_unlock(pool->lock);
    return count;
}

/* 按基地址插入排序。空闲链是短链（几十块量级），插入排序不必额外分配顺序表，
 * 也避免为排序引入比较函数指针这类不必要的抽象。 */
static void sort_by_addr(memory_block_header_t **items, uint64_t count)
{
    for (uint64_t i = 1; i < count; i++)
    {
        memory_block_header_t *item = items[i];
        uintptr_t             key  = (uintptr_t) item;
        uint64_t              j    = i;
        while (j > 0 && (uintptr_t) items[j - 1] > key)
        {
            items[j] = items[j - 1];
            j--;
        }
        items[j] = item;
    }
}

/* 合并后在 items[0..kept] 上重建双向链；首尾按位置置 NULL，中间互相指向。
 * 重建而不是逐块摘链，是因为空闲链的 prev 指针在各插入点并未统一维护，
 * 依赖它做摘除会把链改成环。 */
static void relink_free_list(memory_pool_t *pool, memory_block_header_t **items, uint64_t kept)
{
    for (uint64_t i = 0; i <= kept; i++)
    {
        items[i]->prev = (i == 0) ? NULL : items[i - 1];
        items[i]->next = (i == kept) ? NULL : items[i + 1];
    }
    pool->free_list = items[0];
}

int memory_pool_defragment(memory_pool_t *pool)
{
    if (!pool)
        return AIRY_EINVAL;
    if (pool->lock)
        airy_mr_mutex_lock(pool->lock);

    uint64_t               count = free_block_count_locked(pool);
    int                    merged = 0;
    memory_block_header_t **items = NULL;

    if (count > 1)
        items = (memory_block_header_t **) AIRY_MALLOC(count * sizeof(*items));

    if (items)
    {
        uint64_t n = 0;
        for (memory_block_header_t *block = pool->free_list; block; block = block->next)
            items[n++] = block;

        sort_by_addr(items, n);

        uint64_t kept = 0;
        for (uint64_t i = 1; i < n; i++)
        {
            uint8_t *tail = (uint8_t *) items[kept] + items[kept]->size;
            if (tail == (uint8_t *) items[i])
            {
                items[kept]->size += items[i]->size;
                merged++;
            }
            else
            {
                items[++kept] = items[i];
            }
        }

        relink_free_list(pool, items, kept);
        AIRY_FREE(items);
    }

    if (pool->lock)
        airy_mr_mutex_unlock(pool->lock);
    return merged;
}
