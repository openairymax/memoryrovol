/**
 * @file decay_get.c
 * @brief 单条记录的遗忘权重查询
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.73：从 620 行的 decay.c 拆出。按元数据里的最后访问时间与 importance
 * 计算权重：策略取艾宾浩斯/线性/访问次数，元数据缺失时按「刚访问」保留。
 * 自适应样本只在启用时登记，本单元不修改 lambda（显式更新见
 * decay_adaptive.c 的 update_adaptive）。
 */

#include "../include/layer1_raw.h"
#include "airy_rt.h"
#include "forgetting_internal.h"

airy_err_t airy_mr_forgetting_get_weight(airy_mr_forgetting_engine_t *engine,
                                              const char                  *record_id,
                                              float                       *out_weight)
{

    if (!engine || !record_id || !out_weight)
        return AIRY_EINVAL;

    /* 与写入端同一时间域：元数据时间戳持久化为墙钟，年龄须按墙钟计。
     * 墙钟回拨时 mr_age_sec 归零（视为刚访问），不会误裁剪。 */
    uint64_t now    = airy_time_current_ns();
    double   weight = 1.0;

    float effective_lambda = engine->manager.lambda;

    if (engine->meta_db)
    {
        airy_mr_raw_metadata_t *meta = NULL;
        airy_err_t         err  = airy_mr_raw_metadata_db_query(engine->meta_db, record_id, &meta);
        if (err == AIRY_SUCCESS && meta)
        {
            /* === S22 FIX: 使用 last_access 而非 modified_ns 作为最后访问时间 ===
             * modified_ns 表示元数据最后修改时间，last_access 才是
             * 记录最后被访问/检索的时间。遗忘权重应基于访问热度，
             * 而非元数据修改频率。 */
            uint64_t last_access = meta->last_access > 0 ? meta->last_access
                                  : (meta->modified_ns > 0 ? meta->modified_ns : meta->created_ns);
            if (!mr_stamp_ok(last_access))
                last_access = now; /* 旧版单调钟时间戳：年龄未知，按刚访问保留 */

            /* importance 参与衰减：重要记忆的 lambda 更小，存活更久 */
            effective_lambda = (float) (engine->manager.lambda * mr_decay_scale(meta->importance));

            switch (engine->manager.strategy)
            {
            case AIRY_FORGET_EBBINGHAUS:
                weight = mr_ebbinghaus(effective_lambda, last_access, now);
                break;
            case AIRY_FORGET_LINEAR:
            {
                double age_sec = mr_age_sec(last_access, now);
                weight         = 1.0 - effective_lambda * age_sec;
                if (weight < 0)
                    weight = 0.0;
            }
            break;
            case AIRY_FORGET_ACCESS_BASED:
                weight = mr_access_w(meta->access_count, engine->manager.min_access);
                break;
            default:
                weight = 1.0;
                break;
            }

            *out_weight = (float) weight;

            if (ADAPTIVE(engine)->enabled)
            {
                int accessed = (weight > engine->manager.threshold) ? 1 : 0;
                mr_adapt_sample(ADAPTIVE(engine), record_id, (float) weight, accessed);
            }

            airy_mr_raw_metadata_free(meta);
            return AIRY_SUCCESS;
        }
    }

    switch (engine->manager.strategy)
    {
    case AIRY_FORGET_EBBINGHAUS:
    case AIRY_FORGET_LINEAR:
        weight = 1.0;
        break;
    case AIRY_FORGET_ACCESS_BASED:
        weight = mr_access_w(1, engine->manager.min_access);
        break;
    default:
        weight = 1.0;
        break;
    }

    *out_weight = (float) weight;
    return AIRY_SUCCESS;
}
