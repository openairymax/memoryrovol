/**
 * @file memoryrovol.c
 * @brief MemoryRovol 内部共享工具（importance 打分、写前去重）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * @details
 * MemoryRovol 是 AgentRT 的四层演化记忆系统：
 * - L1 原始卷：存储原始记忆数据，支持异步写入
 * - L2 特征层：特征提取、向量索引、相似度检索
 * - L3 结构层：关系抽取、知识图谱构建
 * - L4 模式层：模式挖掘、规则发现
 *
 * 演化过程遵循《工程控制论》的反馈闭环原则。
 * 每次演化都会触发特征提取、关系构建、模式挖掘和遗忘裁剪。
 *
 * §45.59：本文件自本版起只承载跨实现单元共享的内部工具——写入路径的
 * importance 打分与写前去重。公共 API 按职责分散在 lifecycle/ write/
 * evolve/ read/ introspect/ l3 各单元，跨单元约定集中在
 * memoryrovol_internal.h。
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"

#include "layer1_raw.h"
#include "layer2_feature.h"
#ifndef MEMORYROVOL_OSS
    #include "forgetting/forgetting_internal.h"
    #include "layer3_structure/layer3_internal.h"
    #include "layer4_pattern/layer4_internal.h"
#endif
#include "airy_rt.h"
#include "license.h"
#include "platform.h"

extern void airy_sleep_ms(unsigned int ms);
#include "retrieval.h"

#include <stdlib.h>
#include <time.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* === C8: 元数据 DB 文件路径持久化所需的目录创建 === */
#include <errno.h>
#ifdef _WIN32
    #include <direct.h>
    #include <sys/stat.h>
    #define MEMORYROV_MKDIR_ONE(path) _mkdir(path)
#else
    #include <sys/stat.h>
    #include <unistd.h>
    #define MEMORYROV_MKDIR_ONE(path) mkdir(path, 0755)
#endif


/* ==================== 内部工具函数 ==================== */

/**
 * @brief 字节序列包含检测（跨平台）
 *
 * L1 读取的内容是带长度的二进制缓冲（非 NUL 终止），strstr/memmem 均按
 * C 字符串语义扫描会越界读；memmem 在 Windows 上无标准实现。此处以
 * (ptr, len) 显式长度语义实现，GNU/Linux/macOS/Windows 行为一致。
 *
 * @param haystack    被搜索缓冲区（可含内嵌 NUL）
 * @param hay_len     被搜索缓冲区长度
 * @param needle      搜索的字节序列
 * @param needle_len  搜索序列长度
 * @return 1 包含，0 不包含
 */
/* 除 L3 图谱外，写入路径的 importance 打分同样使用该函数，两模式都有调用点；
 * §45.59 起跨实现单元可见（声明在 memoryrovol_internal.h）。 */
int airy_mr_contains(const void *haystack, size_t hay_len,
                             const void *needle, size_t needle_len)
{
    const unsigned char *h = (const unsigned char *) haystack;
    const unsigned char *n = (const unsigned char *) needle;
    if (!h || !n || needle_len == 0 || hay_len < needle_len)
        return 0;
    for (size_t i = 0; i + needle_len <= hay_len; i++)
    {
        if (memcmp(h + i, n, needle_len) == 0)
            return 1;
    }
    return 0;
}

/* ==================== 写入路径 importance 打分 ==================== */

/** @brief 内容语义标签 -> importance 规则（按数组顺序优先匹配） */
typedef struct
{
    const char *tag;
    double      score;
} mr_imp_rule_t;

static const mr_imp_rule_t g_mr_imp_rules[] = {
    { "evaluation", 0.90 }, { "decision", 0.90 }, { "preference", 0.90 },
    { "constraint", 0.90 }, { "fact",     0.90 },
    { "heartbeat",  0.30 }, { "debug",    0.30 }, { "trace",      0.30 },
    { "log",        0.30 },
};

/** @brief 未命中规则时的默认 importance */
#define MR_IMP_DEFAULT 0.60
/** @brief 内容过短（信号不足）时的 importance 扣减 */
#define MR_IMP_PENALTY 0.10
#define MR_IMP_MIN_LEN 32u

/**
 * @brief 由写入元数据与内容长度生成确定性 importance
 *
 * 元数据是调用方声明的语义标签（如 orchestrator 阶段、metacognition
 * 评估），据其归类可让遗忘曲线区分长期知识（决策/偏好/约束）与过程
 * 噪声（心跳/调试/日志）。结果恒小于 1.0；同一输入必得同一分值。
 */
double airy_mr_imp_score(const char *meta, size_t len)
{
    double score    = MR_IMP_DEFAULT;
    size_t meta_len = meta ? strlen(meta) : 0;

    for (size_t i = 0; i < sizeof(g_mr_imp_rules) / sizeof(g_mr_imp_rules[0]); i++)
    {
        const mr_imp_rule_t *rule = &g_mr_imp_rules[i];
        if (airy_mr_contains(meta, meta_len, rule->tag, strlen(rule->tag)))
        {
            score = rule->score;
            break;
        }
    }

    if (len < MR_IMP_MIN_LEN)
        score -= MR_IMP_PENALTY;

    return score;
}
/* 写时去重阈值：与库内既有记录向量相似度 >= 该值时视为重复写入
 * （同一回合/同一思考步被反复落盘的自我回灌），跳过本次写入，从存储
 * 层根治记忆污染（2.4.2.1）。取 0.95 保守值：仅拦截近乎原文重复，
 * 不误伤正常新增；嵌入不可用（检索失败）时去重为尽力而为，不阻塞写入。
 */
#define MR_DEDUP_SIM_THRESHOLD 0.95f
/* 写前查重：用 L2 向量检索与库内最相近的一条记录比对。命中近重复时
 * 置 *is_dup=1 并通过 *out_existing_id（可空）返回既有 record_id。
 * 仅在 L2 特征层可用且检索成功时生效。 */
airy_err_t airy_mr_dedup_check(airy_mr_handle_t *handle,
                                       const char *content, size_t content_len,
                                       int *is_dup, char **out_existing_id)
{
    *is_dup = 0;
    if (out_existing_id)
        *out_existing_id = NULL;
    if (!handle->l2_feature || !content || content_len == 0)
        return AIRY_SUCCESS;

    char *q = (char *) AIRY_MALLOC(content_len + 1);
    if (!q)
        return AIRY_ENOMEM;
    AIRY_MEMCPY_SAFE(q, content, content_len, content_len + 1);
    q[content_len] = '\0';

    char  **ids    = NULL;
    float  *scores = NULL;
    size_t  cnt    = 0;
    airy_err_t err = airy_mr_l2_search(handle->l2_feature, q, 1, &ids, &scores, &cnt);
    AIRY_FREE(q);
    if (err != AIRY_SUCCESS)
        return AIRY_SUCCESS; /* 检索失败不阻塞写入（尽力而为） */

    if (cnt > 0 && ids && ids[0] && scores && scores[0] >= MR_DEDUP_SIM_THRESHOLD)
    {
        *is_dup = 1;
        if (out_existing_id)
        {
            *out_existing_id = AIRY_STRDUP(ids[0]);
            if (!*out_existing_id)
            {
                for (size_t i = 0; i < cnt; i++)
                    AIRY_FREE(ids[i]);
                AIRY_FREE(ids);
                AIRY_FREE(scores);
                return AIRY_ENOMEM;
            }
        }
    }

    for (size_t i = 0; i < cnt; i++)
        AIRY_FREE(ids[i]);
    AIRY_FREE(ids);
    AIRY_FREE(scores);
    return AIRY_SUCCESS;
}
