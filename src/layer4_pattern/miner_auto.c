/**
 * @file miner_auto.c
 * @brief 模式挖掘器：自动挖掘线程与启停控制
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：从 806 行 miner.c 迁出的自动挖掘单元。函数体逐行搬运，未改语义；
 * 线程函数保持 static，启停函数仍为非静态（原文件的对外可见性不变）。
 */

#include "miner_internal.h"

static void *auto_miner_thread_func(void *arg)
{
    airy_mr_l4_t *miner = (airy_mr_l4_t *) arg;

    while (miner->auto_running)
    {
        // 等待配置的间隔
        sleep(miner->manager.mining_interval_sec);

        if (!miner->auto_running)
            break;

        // 需要获取向量数据
        if (!miner->get_vectors_func)
        {
            AIRY_LOG_WARN("No vector source set for auto mining");
            continue;
        }

        float          *vectors = NULL;
        char          **ids     = NULL;
        size_t          count   = 0;
        airy_err_t err     = miner->get_vectors_func(miner->data_source_ctx, &vectors, &ids, &count);
        if (err != AIRY_SUCCESS)
        {
            AIRY_LOG_ERROR("Failed to get vectors for auto mining");
            continue;
        }

        if (count == 0)
        {
            if (vectors)
                AIRY_FREE(vectors);
            if (ids)
            {
                for (size_t i = 0; i < count; i++)
                    AIRY_FREE(ids[i]);
                AIRY_FREE(ids);
            }
            continue;
        }

        airy_mr_pattern_t **patterns      = NULL;
        size_t              pattern_count = 0;
        err = airy_mr_pattern_miner_mine(miner, vectors, (const char **) ids, count, &patterns, &pattern_count);
        if (err == AIRY_SUCCESS && pattern_count > 0)
        {
            AIRY_LOG_INFO("Auto mining discovered %zu patterns", pattern_count);
            airy_mr_mutex_lock(miner->lock);
            if (miner->last_discovered_patterns)
            {
                airy_mr_patterns_free(miner->last_discovered_patterns, miner->last_discovered_count);
            }
            miner->last_discovered_patterns = patterns;
            miner->last_discovered_count    = pattern_count;
            airy_mr_mutex_unlock(miner->lock);
        }

        AIRY_FREE(vectors);
        for (size_t i = 0; i < count; i++)
            AIRY_FREE(ids[i]);
        AIRY_FREE(ids);
    }
    return NULL;
}

airy_err_t airy_mr_pattern_miner_start_auto(airy_mr_l4_t *miner)
{
    if (!miner)
        return AIRY_EINVAL;
    if (miner->manager.mining_interval_sec == 0)
    {
        AIRY_LOG_WARN("Auto mining interval is 0, not starting thread");
        return AIRY_SUCCESS;
    }
    if (miner->auto_running)
        return AIRY_SUCCESS;

    miner->auto_running = 1;
    if (airy_thread_create(&miner->auto_thread, auto_miner_thread_func, miner) != 0)
    {
        miner->auto_running = 0;
        AIRY_LOG_ERROR("Failed to create auto mining thread");
        return AIRY_ENOMEM;
    }
    return AIRY_SUCCESS;
}

void airy_mr_pattern_miner_stop_auto(airy_mr_l4_t *miner)
{
    if (!miner || !miner->auto_running)
        return;
    miner->auto_running = 0;
    airy_thread_join(miner->auto_thread, NULL);
}
