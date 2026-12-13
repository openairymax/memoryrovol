/**
 * @file test_memory_pool_defrag.c
 * @brief 内存池碎片整理单元测试（O15）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 判据：碎片来自「地址相邻的空闲块没有合并」，所以整理必须让空闲块数下降、
 * 最大空闲块变大，并且合并后的空间仍能承接一次更大的分配。只断言「函数返回
 * 成功」无法区分真的合并与什么都不做。
 */

#include "memory_pool.h"

#include <assert.h>
#include <stdio.h>

#define DEFRAG_BLOCK_SIZE 4096

static void test_count_and_merge(void)
{
    memory_pool_t *pool = memory_pool_create(1, "defrag-pool", 1u << 20);
    assert(pool != NULL);

    assert(memory_pool_get_free_block_count(pool) == 1);

    void *a = memory_pool_alloc(pool, DEFRAG_BLOCK_SIZE);
    void *b = memory_pool_alloc(pool, DEFRAG_BLOCK_SIZE);
    void *c = memory_pool_alloc(pool, DEFRAG_BLOCK_SIZE);
    assert(a != NULL && b != NULL && c != NULL);

    memory_pool_free(pool, a);
    memory_pool_free(pool, b);
    memory_pool_free(pool, c);

    uint64_t before_blocks = memory_pool_get_free_block_count(pool);
    double   before_frag   = memory_pool_get_fragmentation_ratio(pool);
    assert(before_blocks >= 3);
    assert(before_frag > 0.0);

    int merged = memory_pool_defragment(pool);
    assert(merged >= 2);

    uint64_t after_blocks = memory_pool_get_free_block_count(pool);
    double   after_frag   = memory_pool_get_fragmentation_ratio(pool);
    assert(after_blocks < before_blocks);
    assert(after_frag <= before_frag);

    void *whole = memory_pool_alloc(pool, DEFRAG_BLOCK_SIZE * 3);
    assert(whole != NULL);
    memory_pool_free(pool, whole);

    memory_pool_destroy(pool);
}

static void test_idempotent(void)
{
    memory_pool_t *pool = memory_pool_create(2, "defrag-idem", 1u << 18);
    assert(pool != NULL);

    void *a = memory_pool_alloc(pool, 1024);
    void *b = memory_pool_alloc(pool, 1024);
    assert(a != NULL && b != NULL);
    memory_pool_free(pool, a);
    memory_pool_free(pool, b);

    memory_pool_defragment(pool);
    uint64_t settled = memory_pool_get_free_block_count(pool);

    assert(memory_pool_defragment(pool) == 0);
    assert(memory_pool_get_free_block_count(pool) == settled);

    memory_pool_destroy(pool);
}

static void test_null_guards(void)
{
    assert(memory_pool_get_free_block_count(NULL) == 0);
    assert(memory_pool_defragment(NULL) == AIRY_EINVAL);
}

int main(void)
{
    test_count_and_merge();
    test_idempotent();
    test_null_guards();

    printf("test_memory_pool_defrag: PASS\n");
    return 0;
}
