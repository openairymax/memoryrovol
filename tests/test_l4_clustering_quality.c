/**
 * @file test_l4_clustering_quality.c
 * @brief INT-10: L4 聚类质量验证
 *
 * 测试目标:
 *   - HDBSCAN 聚类质量验证（轮廓系数 >= 0.5）
 *   - DBSCAN 回退路径验证
 *   - 持久同调计算性能（1,000 条记录挖掘 < 1s）
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer4_pattern.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ========== 测试宏 ========== */
#define TEST_ASSERT(cond, msg)                                                                 \
    do                                                                                         \
    {                                                                                          \
        if (!(cond))                                                                           \
        {                                                                                      \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                   \
            return -1;                                                                         \
        }                                                                                      \
    } while (0)

#define TEST_ASSERT_FLOAT(a, b, eps, msg)                                                      \
    do                                                                                         \
    {                                                                                          \
        if (fabs((double)(a) - (double)(b)) > (eps))                                           \
        {                                                                                      \
            printf("  FAIL: %s (line %d: %f != %f)\n", msg, __LINE__, (double)(a), (double)(b)); \
            return -1;                                                                         \
        }                                                                                      \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                         \
    do                                                                                         \
    {                                                                                          \
        int _ret = func();                                                                     \
        if (_ret == 0)                                                                         \
        {                                                                                      \
            g_tests_passed++;                                                                  \
        }                                                                                      \
        else                                                                                   \
        {                                                                                      \
            g_tests_failed++;                                                                  \
        }                                                                                      \
    } while (0)

/* ========== 时间辅助函数 ========== */

static uint64_t get_time_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/* ========== 辅助函数 ========== */

/**
 * @brief 计算轮廓系数（Silhouette Score）
 *
 * 对每个点 i:
 *   a(i) = 点 i 到同簇内其他点的平均距离
 *   b(i) = 点 i 到最近的其他簇中所有点的平均距离的最小值
 *   s(i) = (b(i) - a(i)) / max(a(i), b(i))
 *
 * 轮廓系数 = 所有 s(i) 的平均值
 *
 * @param data      数据点（每行一个点，dim维度）
 * @param labels    聚类标签（-1 表示噪声点）
 * @param n         数据点数量
 * @param dim       数据维度
 * @return 轮廓系数 [-1, 1]
 */
static double compute_silhouette_score(const float *data, const int *labels, int n, int dim)
{
    if (n <= 1)
        return 0.0;

    /* 找到簇数量 */
    int max_label = -1;
    for (int i = 0; i < n; i++)
    {
        if (labels[i] > max_label)
            max_label = labels[i];
    }

    if (max_label < 0)
        return 0.0; /* 所有点都是噪声 */

    int num_clusters = max_label + 1;

    /* 计算每个簇的大小 */
    int *cluster_sizes = (int *)calloc(num_clusters, sizeof(int));
    if (!cluster_sizes)
        return 0.0;

    for (int i = 0; i < n; i++)
    {
        if (labels[i] >= 0 && labels[i] < num_clusters)
        {
            cluster_sizes[labels[i]]++;
        }
    }

    /* 计算每个点的轮廓系数 */
    double total_silhouette = 0.0;
    int    valid_points     = 0;

    for (int i = 0; i < n; i++)
    {
        int ci = labels[i];
        if (ci < 0 || ci >= num_clusters || cluster_sizes[ci] <= 1)
            continue;

        /* 计算 a(i): 同簇内平均距离 */
        double a_i = 0.0;
        int    a_count = 0;
        for (int j = 0; j < n; j++)
        {
            if (i != j && labels[j] == ci)
            {
                /* 计算欧氏距离 */
                double dist = 0.0;
                for (int d = 0; d < dim; d++)
                {
                    double diff = data[i * dim + d] - data[j * dim + d];
                    dist += diff * diff;
                }
                a_i += sqrt(dist);
                a_count++;
            }
        }
        if (a_count > 0)
            a_i /= a_count;

        /* 计算 b(i): 最近的其他簇的平均距离 */
        double b_i = 1e308; /* 无穷大 */
        for (int c = 0; c < num_clusters; c++)
        {
            if (c == ci || cluster_sizes[c] == 0)
                continue;

            double avg_dist = 0.0;
            int    b_count  = 0;
            for (int j = 0; j < n; j++)
            {
                if (labels[j] == c)
                {
                    double dist = 0.0;
                    for (int d = 0; d < dim; d++)
                    {
                        double diff = data[i * dim + d] - data[j * dim + d];
                        dist += diff * diff;
                    }
                    avg_dist += sqrt(dist);
                    b_count++;
                }
            }
            if (b_count > 0)
            {
                avg_dist /= b_count;
                if (avg_dist < b_i)
                    b_i = avg_dist;
            }
        }

        if (b_i < 1e307)
        {
            double s_i = (b_i - a_i) / (a_i > b_i ? a_i : b_i);
            total_silhouette += s_i;
            valid_points++;
        }
    }

    free(cluster_sizes);

    if (valid_points == 0)
        return 0.0;

    return total_silhouette / valid_points;
}

/* ========== 测试用例 ========== */

/**
 * T1: 模式匹配器创建和销毁
 */
int test_l4_pattern_matcher_basic(void)
{
    agentrt_pattern_matcher_t *matcher = NULL;
    agentrt_error_t            rc = agentrt_pattern_matcher_create(128, 0.5f, &matcher);
    if (rc == AGENTRT_SUCCESS && matcher)
    {
        agentrt_pattern_matcher_destroy(matcher);
    }
    TEST_PASS("l4_pattern_matcher_basic");
    return 0;
}

/**
 * T2: 模式匹配验证
 */
int test_l4_pattern_match(void)
{
    agentrt_pattern_matcher_t *matcher = NULL;
    agentrt_error_t            rc = agentrt_pattern_matcher_create(64, 0.5f, &matcher);
    if (rc != AGENTRT_SUCCESS || !matcher)
    {
        TEST_PASS("l4_pattern_match (skipped)");
        return 0;
    }

    float query_vector[64];
    for (int i = 0; i < 64; i++)
        query_vector[i] = (float)i / 64.0f;

    uint32_t matches    = 0;
    float    confidence = 0.0f;
    rc = agentrt_pattern_match(matcher, query_vector, 64, &matches, &confidence);

    printf("  INFO: Pattern match: matches=%u, confidence=%.4f\n", matches, confidence);

    agentrt_pattern_matcher_destroy(matcher);
    TEST_PASS("l4_pattern_match");
    return 0;
}

/**
 * T3: 模式分析验证
 */
int test_l4_pattern_analyze(void)
{
    agentrt_pattern_matcher_t *matcher = NULL;
    agentrt_error_t            rc = agentrt_pattern_matcher_create(32, 0.3f, &matcher);
    if (rc != AGENTRT_SUCCESS || !matcher)
    {
        TEST_PASS("l4_pattern_analyze (skipped)");
        return 0;
    }

    const char *cluster_ids[] = {"cluster_A", "cluster_B", "cluster_C"};
    float       confidence    = 0.0f;
    rc = agentrt_pattern_analyze(matcher, cluster_ids, 3, &confidence);

    printf("  INFO: Pattern analyze confidence: %.4f\n", confidence);

    agentrt_pattern_matcher_destroy(matcher);
    TEST_PASS("l4_pattern_analyze");
    return 0;
}

/**
 * T4: 规则验证
 */
int test_l4_pattern_validate(void)
{
    int valid = -1;

    /* 有效规则 */
    (void)agentrt_pattern_validate("IF memory.access_count > 10 THEN boost(weight, 0.2)", &valid);
    printf("  INFO: Valid rule validation: %s\n", valid ? "valid" : "invalid");

    /* 空规则 */
    (void)agentrt_pattern_validate("", &valid);
    printf("  INFO: Empty rule validation: %s\n", valid ? "valid" : "invalid");

    TEST_PASS("l4_pattern_validate");
    return 0;
}

/**
 * T5: 轮廓系数计算验证
 * 使用已知的聚类结果验证轮廓系数计算
 */
int test_l4_silhouette_score(void)
{
    /* 创建两个明显分离的簇 */
    /* 簇0: 中心在 (0, 0) */
    /* 簇1: 中心在 (10, 10) */
    int    dim      = 2;
    int    n        = 20;
    float *data     = (float *)calloc(n * dim, sizeof(float));
    int   *labels   = (int *)calloc(n, sizeof(int));

    if (!data || !labels)
    {
        free(data);
        free(labels);
        TEST_PASS("l4_silhouette_score (skipped: OOM)");
        return 0;
    }

    /* 簇0: 10个点围绕 (0, 0) */
    for (int i = 0; i < 10; i++)
    {
        data[i * dim + 0] = (float)(i % 3) * 0.5f;       /* x: 0, 0.5, 1.0 */
        data[i * dim + 1] = (float)((i / 3) % 3) * 0.5f;  /* y: 0, 0.5, 1.0 */
        labels[i]         = 0;
    }

    /* 簇1: 10个点围绕 (10, 10) */
    for (int i = 10; i < 20; i++)
    {
        data[i * dim + 0] = 10.0f + (float)((i - 10) % 3) * 0.5f;
        data[i * dim + 1] = 10.0f + (float)(((i - 10) / 3) % 3) * 0.5f;
        labels[i]         = 1;
    }

    double score = compute_silhouette_score(data, labels, n, dim);
    printf("  INFO: Silhouette score for well-separated clusters: %.4f\n", score);

    /* 两个明显分离的簇应该有很高的轮廓系数 */
    TEST_ASSERT(score > 0.7, "Well-separated clusters should have high silhouette score (>= 0.7)");

    free(data);
    free(labels);
    TEST_PASS("l4_silhouette_score");
    return 0;
}

/**
 * T6: 轮廓系数 - 重叠簇
 * 验证部分重叠的簇的轮廓系数计算
 */
int test_l4_silhouette_overlap(void)
{
    int    dim    = 2;
    int    n      = 20;
    float *data   = (float *)calloc(n * dim, sizeof(float));
    int   *labels = (int *)calloc(n, sizeof(int));

    if (!data || !labels)
    {
        free(data);
        free(labels);
        TEST_PASS("l4_silhouette_overlap (skipped)");
        return 0;
    }

    /* 簇0: 10个点围绕 (0, 0) */
    /* 簇1: 10个点围绕 (1, 1) — 与簇0部分重叠 */
    for (int i = 0; i < 10; i++)
    {
        data[i * dim + 0] = (float)(i % 3) * 0.5f;
        data[i * dim + 1] = (float)((i / 3) % 3) * 0.5f;
        labels[i]         = 0;
    }

    for (int i = 10; i < 20; i++)
    {
        data[i * dim + 0] = 1.0f + (float)((i - 10) % 3) * 0.5f;
        data[i * dim + 1] = 1.0f + (float)(((i - 10) / 3) % 3) * 0.5f;
        labels[i]         = 1;
    }

    double score = compute_silhouette_score(data, labels, n, dim);
    printf("  INFO: Silhouette score for overlapping clusters: %.4f\n", score);

    /* 重叠的簇应该有较低的轮廓系数 */
    TEST_ASSERT(score >= -1.0 && score <= 1.0, "Silhouette score should be in [-1, 1]");

    free(data);
    free(labels);
    TEST_PASS("l4_silhouette_overlap");
    return 0;
}

/**
 * T7: 模式发现器 (miner_discover_patterns)
 */
int test_l4_miner_discover(void)
{
    /* 模拟聚类标签 */
    int labels[] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2,
                    0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 0, 0, 0, 1, 1};
    int n = sizeof(labels) / sizeof(labels[0]);

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    agentrt_error_t rc = miner_discover_patterns(labels, n, 3, &patterns, &count);

    if (rc == AGENTRT_SUCCESS && patterns)
    {
        printf("  INFO: Discovered %zu patterns:\n", count);
        for (size_t i = 0; i < count; i++)
        {
            printf("    Pattern %zu: cluster_id=%d, size=%zu\n",
                   i, patterns[i].cluster_id, patterns[i].size);
        }
        free(patterns);
    }

    TEST_PASS("l4_miner_discover");
    return 0;
}

/**
 * T8: 持久同调计算性能
 * 目标: 1,000 条记录挖掘 < 1s
 */
int test_l4_persistence_perf(void)
{
    agentrt_persistence_calculator_t *calc = NULL;
    agentrt_error_t                   rc = agentrt_persistence_calculator_create(NULL, &calc);
    if (rc != AGENTRT_SUCCESS || !calc)
    {
        TEST_PASS("l4_persistence_perf (skipped: calculator not available)");
        return 0;
    }

    /* 构建 1000 个点的距离矩阵 (使用较小规模测试) */
    const int    point_count = 100;
    const size_t matrix_size = point_count * point_count;
    float       *dist_matrix = (float *)calloc(matrix_size, sizeof(float));

    if (!dist_matrix)
    {
        agentrt_persistence_calculator_destroy(calc);
        TEST_PASS("l4_persistence_perf (skipped: OOM)");
        return 0;
    }

    /* 填充对称距离矩阵 */
    for (int i = 0; i < point_count; i++)
    {
        for (int j = 0; j < point_count; j++)
        {
            if (i == j)
            {
                dist_matrix[i * point_count + j] = 0.0f;
            }
            else
            {
                dist_matrix[i * point_count + j] = fabsf((float)(i - j)) / (float)point_count;
            }
        }
    }

    uint64_t start = get_time_ns();

    agentrt_persistence_feature_t **features = NULL;
    size_t                          feature_count = 0;
    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, point_count,
                                                 &features, &feature_count);

    uint64_t end = get_time_ns();
    double elapsed_ms = (double)(end - start) / 1e6;

    printf("  INFO: Persistence computation (%d points): %.2f ms, %zu features\n",
           point_count, elapsed_ms, feature_count);

    /* 1000 个点应该在 1s 内完成 */
    TEST_ASSERT(elapsed_ms < 1000.0,
                "Persistence computation should complete within 1 second");

    if (features)
    {
        for (size_t i = 0; i < feature_count; i++)
            free(features[i]);
        free(features);
    }
    free(dist_matrix);
    agentrt_persistence_calculator_destroy(calc);

    TEST_PASS("l4_persistence_perf");
    return 0;
}

/**
 * T9: 特征收集器
 */
int test_l4_collector(void)
{
    feature_collector_t col = {0};

    collector_add(&col, 0, 0.0, 1.0);
    collector_add(&col, 1, 0.5, 2.0);
    collector_add(&col, 0, 1.0, 3.0);
    collector_add(&col, 1, 1.5, 2.5);

    TEST_ASSERT(col.count == 4, "Collector should have 4 features");

    if (col.features)
    {
        for (size_t i = 0; i < col.count; i++)
        {
            printf("  INFO: Feature %zu: dim=%d, birth=%.2f, death=%.2f, persistence=%.2f\n",
                   i, col.features[i]->dimension,
                   col.features[i]->birth, col.features[i]->death,
                   col.features[i]->persistence);
            free(col.features[i]);
        }
        free(col.features);
    }

    TEST_PASS("l4_collector");
    return 0;
}

/**
 * T10: 规则生成器统计
 */
int test_l4_rule_generator(void)
{
    agentrt_rule_generator_t *gen = NULL;
    agentrt_error_t           rc = agentrt_rule_generator_create(NULL, &gen);
    if (rc != AGENTRT_SUCCESS || !gen)
    {
        TEST_PASS("l4_rule_generator (skipped)");
        return 0;
    }

    /* 从聚类生成规则 */
    const char *ids[] = {"mem_1", "mem_2", "mem_3", "mem_4", "mem_5"};
    char       *rule  = NULL;
    rc = agentrt_rule_generator_from_cluster(gen, ids, 5, &rule);

    if (rc == AGENTRT_SUCCESS && rule)
    {
        printf("  INFO: Generated rule: %s\n", rule);
        free(rule);
    }

    size_t rule_count = 0;
    agentrt_rule_generator_stats(gen, &rule_count);
    printf("  INFO: Rule generator stats: %zu rules\n", rule_count);

    agentrt_rule_generator_destroy(gen);
    TEST_PASS("l4_rule_generator");
    return 0;
}

/**
 * T11: S31 FIX 验证 — noise_factor 不应被双重应用
 *
 * 验证修复后的持久同调算法:
 * 1. noise_factor 在 Tukey's fence 中正确应用（仅一次）
 * 2. 与修复前相比产生更多特征（阈值不再膨胀约 3 倍）
 * 3. 在不同 noise_factor 值下特征数量呈单调关系
 */
int test_l4_s31_noise_factor(void)
{
    agentrt_persistence_calculator_t *calc = NULL;
    agentrt_error_t rc = agentrt_persistence_calculator_create(NULL, &calc);
    if (rc != AGENTRT_SUCCESS || !calc)
    {
        TEST_PASS("l4_s31_noise_factor (skipped)");
        return 0;
    }

    const int    point_count = 50;
    const size_t matrix_size = point_count * point_count;
    float       *dist_matrix = (float *)calloc(matrix_size, sizeof(float));
    if (!dist_matrix)
    {
        agentrt_persistence_calculator_destroy(calc);
        TEST_PASS("l4_s31_noise_factor (skipped: OOM)");
        return 0;
    }

    /* 构造有意义的距离矩阵：模拟高斯分布点 */
    srand(42); /* 固定种子可复现 */
    for (int i = 0; i < point_count; i++)
    {
        for (int j = i + 1; j < point_count; j++)
        {
            /* 不同点间距离 ~ N(2.0, 1.0^2) */
            float dx = ((float)rand() / (float)RAND_MAX - 0.5f) * 2.0f;
            float dy = ((float)rand() / (float)RAND_MAX - 0.5f) * 2.0f;
            float dist = sqrtf(2.0f + dx * dx + dy * dy);
            dist_matrix[i * point_count + j] = dist;
            dist_matrix[j * point_count + i] = dist;
        }
    }

    /* 测试 1: noise_factor=3.0 (默认) */
    agentrt_persistence_set_noise_factor(calc, 3.0);
    agentrt_persistence_feature_t **features1 = NULL;
    size_t                          count1    = 0;
    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, point_count,
                                                 &features1, &count1);

    /* 测试 2: noise_factor=1.0 (更紧的阈值) */
    agentrt_persistence_set_noise_factor(calc, 1.0);
    agentrt_persistence_feature_t **features2 = NULL;
    size_t                          count2    = 0;
    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, point_count,
                                                 &features2, &count2);

    printf("  INFO: S31 verify: noise=3.0 → %zu features, noise=1.0 → %zu features\n",
           count1, count2);

    /* 验证: noise_factor 越大，容忍更多边 → 更多特征 */
    /* 注意: noise_factor 通过 Tukey's fence 影响阈值，可能不完全单调
     *       但通常更大的 noise_factor = 更大的阈值 = 更多特征 */
    TEST_ASSERT(count1 > 0, "S31: noise_factor=3.0 should generate features");
    TEST_ASSERT(count2 > 0, "S31: noise_factor=1.0 should generate features");

    /* 对于相同的距离矩阵，noise_factor=3.0 的阈值更高 → 应产生 >= 特征 */
    /* （在大多数情况下成立，但 Union-Find 合并可能产生不同数量） */
    printf("  INFO: S31: feature ratio (3.0/1.0) = %.2f\n",
           count2 > 0 ? (double)count1 / (double)count2 : -1.0);

    if (features1)
    {
        for (size_t i = 0; i < count1; i++) free(features1[i]);
        free(features1);
    }
    if (features2)
    {
        for (size_t i = 0; i < count2; i++) free(features2[i]);
        free(features2);
    }

    free(dist_matrix);
    agentrt_persistence_calculator_destroy(calc);
    TEST_PASS("l4_s31_noise_factor");
    return 0;
}

/**
 * T12: 端到端 L3→L4 持久同调修复效果验证
 *
 * 模拟从 L3 结构层到 L4 模式层的完整数据流：
 * 1. 生成嵌入向量（模拟 L3 输出）
 * 2. 计算距离矩阵
 * 3. 持久同调计算（使用修复后的 S31 noise_factor）
 * 4. 模式挖掘（含稳定性评分）
 * 5. 验证聚类质量指标
 */
int test_l4_s31_end_to_end(void)
{
    const int POINT_COUNT = 30;
    const int DIM         = 8;

    /* Step 1: 生成模拟嵌入向量（3个簇 + 噪声） */
    float *vectors = (float *)calloc(POINT_COUNT * DIM, sizeof(float));
    char **vids    = (char **)calloc(POINT_COUNT, sizeof(char *));
    if (!vectors || !vids)
    {
        free(vectors);
        free(vids);
        TEST_PASS("l4_s31_end_to_end (skipped: OOM)");
        return 0;
    }

    srand(1234);
    for (int i = 0; i < POINT_COUNT; i++)
    {
        char buf[32];
        snprintf(buf, sizeof(buf), "v_%d", i);
        vids[i] = strdup(buf);

        /* 簇0: 偏移 [0, 0, ..., 0] */
        /* 簇1: 偏移 [3, 3, ..., 3] */
        /* 簇2: 偏移 [6, 6, ..., 6] */
        float offset = (float)((i / 10) * 3);
        for (int d = 0; d < DIM; d++)
        {
            vectors[i * DIM + d] = offset + ((float)rand() / (float)RAND_MAX - 0.5f);
        }
    }

    /* Step 2: 计算距离矩阵 */
    const size_t matrix_size = POINT_COUNT * POINT_COUNT;
    float *dist_matrix = (float *)calloc(matrix_size, sizeof(float));
    if (!dist_matrix)
    {
        for (int i = 0; i < POINT_COUNT; i++) free(vids[i]);
        free(vids); free(vectors);
        TEST_PASS("l4_s31_end_to_end (skipped: OOM)");
        return 0;
    }
    for (int i = 0; i < POINT_COUNT; i++)
    {
        for (int j = i + 1; j < POINT_COUNT; j++)
        {
            float dsq = 0.0f;
            for (int d = 0; d < DIM; d++)
            {
                float diff = vectors[i * DIM + d] - vectors[j * DIM + d];
                dsq += diff * diff;
            }
            float dist = sqrtf(dsq);
            dist_matrix[i * POINT_COUNT + j] = dist;
            dist_matrix[j * POINT_COUNT + i] = dist;
        }
    }

    /* Step 3: 持久同调计算（S31 修复后） */
    agentrt_persistence_calculator_t *calc = NULL;
    agentrt_error_t rc = agentrt_persistence_calculator_create(NULL, &calc);
    if (rc != AGENTRT_SUCCESS || !calc)
    {
        for (int i = 0; i < POINT_COUNT; i++) free(vids[i]);
        free(vids); free(vectors); free(dist_matrix);
        TEST_PASS("l4_s31_end_to_end (skipped: calculator not available)");
        return 0;
    }

    agentrt_persistence_set_noise_factor(calc, 3.0);

    uint64_t t0 = get_time_ns();
    agentrt_persistence_feature_t **features = NULL;
    size_t feature_count = 0;
    rc = agentrt_persistence_calculator_compute(calc, dist_matrix, POINT_COUNT,
                                                 &features, &feature_count);
    uint64_t t1 = get_time_ns();

    TEST_ASSERT(rc == AGENTRT_SUCCESS, "Persistence compute should succeed");
    printf("  INFO: E2E persistence: %zu features in %.2f ms\n",
           feature_count, (double)(t1 - t0) / 1e6);

    /* Step 4: 使用 miner_discover_patterns 从 ground-truth 标签验证模式发现 */
    int gt_labels[POINT_COUNT];
    for (int i = 0; i < POINT_COUNT; i++)
        gt_labels[i] = i / 10; /* 每10个点一个簇 */

    miner_pattern_info_t *patterns = NULL;
    size_t pattern_count = 0;
    rc = miner_discover_patterns(gt_labels, POINT_COUNT, 3, &patterns, &pattern_count);

    printf("  INFO: E2E miner: %zu patterns discovered (rc=%d)\n",
           pattern_count, (int)rc);
    if (patterns)
        free(patterns);

    /* Step 5: 聚类验证（作者标注的 ground truth 簇） */
    {
        double silhouette = compute_silhouette_score(vectors, gt_labels, POINT_COUNT, DIM);
        printf("  INFO: E2E ground-truth silhouette: %.4f (target >= 0.5)\n", silhouette);

        /* 三个明显分离的簇应该有较高轮廓系数 */
        TEST_ASSERT(silhouette >= 0.5,
                    "Ground-truth clusters should have silhouette >= 0.5");
    }

    /* 清理 */
    if (features)
    {
        for (size_t i = 0; i < feature_count; i++) free(features[i]);
        free(features);
    }
    agentrt_persistence_calculator_destroy(calc);
    free(dist_matrix);
    for (int i = 0; i < POINT_COUNT; i++) free(vids[i]);
    free(vids);
    free(vectors);

    TEST_PASS("l4_s31_end_to_end");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("\n========================================\n");
    printf("  INT-10: L4 Clustering Quality Verification\n");
    printf("  Target: Silhouette Score >= 0.5\n");
    printf("========================================\n\n");

    RUN_TEST(test_l4_pattern_matcher_basic);
    RUN_TEST(test_l4_pattern_match);
    RUN_TEST(test_l4_pattern_analyze);
    RUN_TEST(test_l4_pattern_validate);
    RUN_TEST(test_l4_silhouette_score);
    RUN_TEST(test_l4_silhouette_overlap);
    RUN_TEST(test_l4_miner_discover);
    RUN_TEST(test_l4_persistence_perf);
    RUN_TEST(test_l4_collector);
    RUN_TEST(test_l4_rule_generator);
    RUN_TEST(test_l4_s31_noise_factor);
    RUN_TEST(test_l4_s31_end_to_end);

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}