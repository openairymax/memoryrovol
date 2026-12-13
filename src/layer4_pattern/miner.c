/**
 * @file miner.c
 * @brief 模式挖掘器（基于持久同调和聚类）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.70：原 806 行单文件按职责拆为五单元。本单元保留实例生命周期
 * （创建/销毁）与数据源设置；挖掘流水线见 miner_mine.c，三步计算原语见
 * miner_cluster.c，规则生成见 miner_rules.c，自动挖掘线程见 miner_auto.c。
 * 上下文结构体、默认配置宏与跨单元原型收拢在 miner_internal.h。
 */

#include "miner_internal.h"

/* ==================== 公共接口 ==================== */

airy_err_t airy_mr_pattern_miner_create(const airy_mr_l4_config_t *manager,
                                             airy_mr_l4_t             **out_miner)
{

    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L4_PATTERN))
        return AIRY_ELICENSE;
    if (!out_miner)
    {
        AIRY_LOG_ERROR("airy_mr_pattern_miner_create: NULL output parameter");
        return AIRY_EINVAL;
    }

    airy_mr_l4_t *miner = (airy_mr_l4_t *) AIRY_CALLOC(1, sizeof(airy_mr_l4_t));
    if (!miner)
    {
        AIRY_LOG_ERROR("Failed to allocate pattern miner");
        return AIRY_ENOMEM;
    }

    // 设置配置
    if (manager)
    {
        miner->manager = *manager;
    }
    else
    {
        miner->manager.min_cluster_size      = DEFAULT_MIN_CLUSTER_SIZE;
        miner->manager.persistence_threshold = DEFAULT_PERSISTENCE_THRESHOLD;
        miner->manager.mining_interval_sec   = DEFAULT_MINING_INTERVAL;
        miner->manager.pattern_storage_path  = NULL;
    }

    // 创建子组件
    airy_err_t err;

    err = airy_mr_persistence_create(NULL, &miner->pers_calc);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create persistence calculator");
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_clustering_create("hdbscan", "{\"min_cluster_size\":5}", &miner->cluster_engine);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create clustering engine");
        airy_mr_persistence_destroy(miner->pers_calc);
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_rule_gen_create(NULL, &miner->rule_gen);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create rule generator");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        AIRY_FREE(miner);
        return err;
    }

    err = airy_mr_pattern_validator_create(NULL, &miner->validator);
    if (err != AIRY_SUCCESS)
    {
        AIRY_LOG_ERROR("Failed to create pattern validator");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        airy_mr_rule_gen_destroy(miner->rule_gen);
        AIRY_FREE(miner);
        return err;
    }

    miner->lock = airy_mr_mutex_create();
    if (!miner->lock)
    {
        AIRY_LOG_ERROR("Failed to create mutex");
        airy_mr_persistence_destroy(miner->pers_calc);
        airy_mr_clustering_destroy(miner->cluster_engine);
        airy_mr_rule_gen_destroy(miner->rule_gen);
        airy_mr_pattern_validator_destroy(miner->validator);
        AIRY_FREE(miner);
        return AIRY_ENOMEM;
    }

    *out_miner = miner;
    return AIRY_SUCCESS;
}

void airy_mr_pattern_miner_destroy(airy_mr_l4_t *miner)
{
    if (!miner)
        return;

    airy_mr_pattern_miner_stop_auto(miner);

    airy_mr_mutex_lock(miner->lock);

    if (miner->pers_calc)
        airy_mr_persistence_destroy(miner->pers_calc);
    if (miner->cluster_engine)
        airy_mr_clustering_destroy(miner->cluster_engine);
    if (miner->rule_gen)
        airy_mr_rule_gen_destroy(miner->rule_gen);
    if (miner->validator)
        airy_mr_pattern_validator_destroy(miner->validator);

    if (miner->last_discovered_patterns)
    {
        for (size_t i = 0; i < miner->last_discovered_count; i++)
        {
            airy_mr_pattern_free(miner->last_discovered_patterns[i]);
        }
        AIRY_FREE(miner->last_discovered_patterns);
    }
    if (miner->manager.pattern_storage_path)
        AIRY_FREE(miner->manager.pattern_storage_path);

    airy_mr_mutex_unlock(miner->lock);
    airy_mr_mutex_free(miner->lock);
    AIRY_FREE(miner);
}

/* ==================== 设置数据源回调 ==================== */

void airy_mr_pattern_miner_set_data_source(airy_mr_l4_t *miner,
                                           void                     *ctx,
                                           airy_err_t (*get_vectors)(void *, float **, char ***, size_t *))
{

    if (!miner)
        return;
    airy_mr_mutex_lock(miner->lock);
    miner->data_source_ctx  = ctx;
    miner->get_vectors_func = get_vectors;
    airy_mr_mutex_unlock(miner->lock);
}
