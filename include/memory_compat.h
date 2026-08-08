/**
 * @file memory_compat.h
 * @brief MemoryRovol 统一基础库兼容层
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 为 MemoryRovol 源码提供统一的基础库兼容转发：
 * - AIRY_MEM* 内存宏：复用 AgentRT 统一内存模块（airy_memory.h），
 *   其宏基于 __builtin_* 与 airy_malloc/airy_calloc/airy_realloc/airy_free，
 *   满足 AIRY_COMPLIANCE_STRICT 下的 banned_functions 毒化约束；
 * - AIRY_LOG* 日志宏与指标空实现：由 observability_compat.h 提供；
 * - airy_mr_mutex_t 互斥锁与 airy_thread_t 线程：包装 AgentRT 平台抽象
 *   （platform.h 的 airy_mtx_* / airy_thread_*）。
 */

#ifndef AIRY_MR_MEMORY_COMPAT_H
#define AIRY_MR_MEMORY_COMPAT_H

#include "airy_memory.h"
#include "observability_compat.h"
#include "platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 互斥锁兼容（包装 airy_mtx_*） ==================== */

typedef airy_mtx_t airy_mr_mutex_t;

/** @brief 初始化互斥锁（对应值语义的 airy_mr_mutex_t） */
static inline int airy_mr_mutex_init(airy_mr_mutex_t *mutex)
{
    return airy_mtx_init(mutex);
}

/** @brief 销毁互斥锁 */
static inline int airy_mr_mutex_destroy(airy_mr_mutex_t *mutex)
{
    airy_mtx_destroy(mutex);
    return 0;
}

/** @brief 加锁 */
static inline int airy_mr_mutex_lock(airy_mr_mutex_t *mutex)
{
    return airy_mtx_lock(mutex);
}

/** @brief 尝试加锁 */
static inline int airy_mr_mutex_trylock(airy_mr_mutex_t *mutex)
{
    return airy_mtx_trylock(mutex);
}

/** @brief 解锁 */
static inline int airy_mr_mutex_unlock(airy_mr_mutex_t *mutex)
{
    return airy_mtx_unlock(mutex);
}

/** @brief 创建互斥锁（堆分配，配合 airy_mr_mutex_free 使用） */
static inline airy_mr_mutex_t *airy_mr_mutex_create(void)
{
    return airy_mtx_create();
}

/** @brief 释放堆分配的互斥锁 */
static inline void airy_mr_mutex_free(airy_mr_mutex_t *mutex)
{
    airy_mtx_free(mutex);
}

/* ==================== 内存分配兼容别名 ==================== */

/**
 * @brief 带溢出检查的安全数组分配（agentrt 提供 airy_malloc_array，
 *        memoryrovol 源码沿用 airy_mr_ 前缀命名）
 */
static inline void *airy_mr_malloc_array(size_t count, size_t element_size)
{
    return airy_malloc_array(count, element_size);
}

#ifdef __cplusplus
}
#endif

#endif /* AIRY_MR_MEMORY_COMPAT_H */
