/**
 * @file memory_swap_test.h
 * @brief MemorySwap 单元测试辅助头文件
 *
 * 仅在 MEMORYROVOL_TESTING 宏定义时可用。暴露内部函数供单元测试调用。
 * 外部代码不应包含此头文件。
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_MEMORY_SWAP_TEST_H
#define AGENTOS_MEMORY_SWAP_TEST_H

#include "memory_swap.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /**
     * @brief 测试钩子：调用内部 compute_swap_score
     *
     * 允许单元测试以可控参数直接调用评分函数，验证数学正确性。
     */
    double test_compute_swap_score(agentos_memory_tier_state_t *state,
                                   const agentos_tier_config_t *config,
                                   uint64_t                     now_ns);

    /**
     * @brief 测试钩子：调用内部 determine_target_tier
     */
    agentos_memory_tier_t test_determine_target_tier(double                    score,
                                                      const agentos_tier_config_t *config);

    /**
     * @brief 测试钩子：调用内部 config_set_defaults
     */
    void test_config_set_defaults(agentos_tier_config_t *config);

    /**
     * @brief 测试钩子：获取 manager 指针（用于验证不透明类型的内部状态）
     */
    agentos_memory_swap_manager_t *test_get_manager_ptr(agentos_memory_swap_manager_t *mgr);

#ifdef __cplusplus
}
#endif

#endif /* AGENTOS_MEMORY_SWAP_TEST_H */