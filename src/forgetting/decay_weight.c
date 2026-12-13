/**
 * @file decay_weight.c
 * @brief 三种遗忘权重原语（艾宾浩斯、线性年龄、访问次数）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.73：从 620 行的 decay.c 拆出。四条函数都是纯计算，不触引擎状态、
 * 不加锁；艾宾浩斯与访问次数两条被 get_weight 与 prune 批量路径共用，
 * 因此去 static 入内部头并缩短命名。mr_age_sec 与 mr_decay_scale 的
 * 公开原型原本就在 forgetting_internal.h，位置不变。
 */

#include "../include/layer1_raw.h"
#include "forgetting_internal.h"

/**
 * @brief importance 对衰减速度的缩放系数
 *
 * 返回值为 lambda 的乘数：基准及以下返回 1.0（维持原有衰减速度），
 * 高于基准按 AIRY_MR_IMP_BASE / importance 减慢衰减。该方向保证
 * 重要记忆存活更久，且任何取值都不会加速遗忘。
 */
double mr_decay_scale(double importance)
{
    if (!(importance > AIRY_MR_IMP_BASE))
        return 1.0;
    return AIRY_MR_IMP_BASE / importance;
}

/**
 * 艾宾浩斯遗忘曲线：R = exp(-λ * t)  (t 单位为秒)
 *
 * === O12: 使用预计算查表法替代 exp() 调用 ===
 * 通过线性插值查表，避免每次调用 libm exp() 的开销。
 * 对于高频调用的遗忘权重计算场景，可显著降低 CPU 占用。
 */
double mr_age_sec(uint64_t last_access, uint64_t now)
{
    if (last_access == 0 || last_access > now)
        return 0.0;
    return (double) (now - last_access) / 1e9;
}

double mr_ebbinghaus(double lambda, uint64_t last_access, uint64_t now)
{
    double age_sec = mr_age_sec(last_access, now); /* 纳秒转秒，防下溢 */
    return exp_table_lookup(lambda * age_sec);
}

/**
 * 基于访问次数的遗忘：权重 = min(1.0, access_count / min_access)
 *
 * min_access == 0 表示不设最小访问门槛（与 prune.c 批量路径一致），
 * 此时全部记录保留；此前返回 0.0 会让每条记录都低于阈值而被全量裁剪。
 */
double mr_access_w(uint32_t access_count, uint32_t min_access)
{
    if (min_access == 0)
        return 1.0;
    return (access_count >= min_access) ? 1.0 : (double) access_count / (double) min_access;
}
