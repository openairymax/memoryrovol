#include "layer4_pattern.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) static void test_##name(void)
#define RUN_TEST(name)                                                 \
    do {                                                               \
        int _failed_before = tests_failed;                             \
        printf("  [MINER] %-50s", #name);                              \
        test_##name();                                                 \
        if (tests_failed > _failed_before)                             \
            printf("FAIL\n");                                          \
        else {                                                         \
            tests_passed++;                                            \
            printf("PASS\n");                                          \
        }                                                              \
    } while (0)

#define ASSERT_EQ(a, b)                                                \
    do {                                                               \
        if ((a) != (b)) {                                              \
            printf("FAIL (line %d: %ld != %ld)\n",                     \
                   __LINE__, (intptr_t)(a), (intptr_t)(b));            \
            tests_failed++;                                            \
            return;                                                    \
        }                                                              \
    } while (0)

#define ASSERT_NOT_NULL(p)                                             \
    do {                                                               \
        if ((p) == NULL) {                                             \
            printf("FAIL (line %d: null)\n", __LINE__);                \
            tests_failed++;                                            \
            return;                                                    \
        }                                                              \
    } while (0)

#define ASSERT_TRUE(cond)                                              \
    do {                                                               \
        if (!(cond)) {                                                 \
            printf("FAIL (line %d: assertion failed)\n", __LINE__);    \
            tests_failed++;                                            \
            return;                                                    \
        }                                                              \
    } while (0)

/* ======================== 测试用例 ======================== */

TEST(basic_two_clusters)
{
    int labels[] = {0, 0, 0, 1, 1, 0, 0, 1, 0, 0};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 10, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)2);

    ASSERT_EQ(patterns[0].cluster_id, 0);
    ASSERT_EQ(patterns[0].size, (size_t)7);
    ASSERT_EQ(patterns[1].cluster_id, 1);
    ASSERT_EQ(patterns[1].size, (size_t)3);

    free(patterns);
}

TEST(topk_truncation)
{
    int labels[] = {0, 0, 0, 2, 2, 1, 1, 3, 3, 3};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 10, 2,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)2);

    ASSERT_EQ(patterns[0].size, (size_t)3);
    ASSERT_EQ(patterns[1].size, (size_t)3);

    free(patterns);
}

TEST(single_cluster_all_same)
{
    int labels[] = {5, 5, 5, 5, 5};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 5, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)1);

    ASSERT_EQ(patterns[0].cluster_id, 5);
    ASSERT_EQ(patterns[0].size, (size_t)5);

    free(patterns);
}

TEST(null_params_reject)
{
    int                  labels[] = {0, 1, 0};
    miner_pattern_info_t *patterns = NULL;
    size_t               count    = 0;

    airy_err_t rc = miner_discover_patterns(NULL, 3, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_EINVAL);

    rc = miner_discover_patterns(labels, 3, 0, NULL, &count);
    ASSERT_EQ(rc, AIRY_EINVAL);

    rc = miner_discover_patterns(labels, 3, 0, &patterns, NULL);
    ASSERT_EQ(rc, AIRY_EINVAL);
}

TEST(descending_order)
{
    int labels[] = {3, 3, 1, 2, 2, 2, 1, 1, 1, 0,
                    3, 3, 3, 2, 1, 0, 3, 3, 1, 1};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 20, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)4);

    ASSERT_TRUE(patterns[0].size >= patterns[1].size);
    ASSERT_TRUE(patterns[1].size >= patterns[2].size);
    ASSERT_TRUE(patterns[2].size >= patterns[3].size);

    size_t total = 0;
    for (size_t i = 0; i < count; i++)
        total += patterns[i].size;
    ASSERT_EQ(total, (size_t)20);

    free(patterns);
}

TEST(topk_greater_than_count)
{
    int labels[] = {0, 1, 0, 1, 0};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 5, 100,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)2);

    free(patterns);
}

TEST(negative_labels_ignored)
{
    int labels[] = {-1, 0, 0, -1, 0, 1, 1, -1, 0, 1};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 10, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)2);

    ASSERT_EQ(patterns[0].cluster_id, 0);
    ASSERT_EQ(patterns[0].size, (size_t)4);

    free(patterns);
}

TEST(topk_zero_returns_all)
{
    int labels[] = {4, 4, 1, 2, 3, 1, 2, 2, 4, 1,
                    3, 3, 4, 1, 2, 3, 4, 4, 2, 1};

    miner_pattern_info_t *patterns = NULL;
    size_t                count    = 0;

    airy_err_t rc = miner_discover_patterns(labels, 20, 0,
                                                  &patterns, &count);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(patterns);
    ASSERT_EQ(count, (size_t)4);

    free(patterns);
}

/* ======================== 主入口 ======================== */

int main(void)
{
    printf("test_miner: 模式发现单元测试\n");
    printf("====================================\n");

    RUN_TEST(basic_two_clusters);
    RUN_TEST(topk_truncation);
    RUN_TEST(single_cluster_all_same);
    RUN_TEST(null_params_reject);
    RUN_TEST(descending_order);
    RUN_TEST(topk_greater_than_count);
    RUN_TEST(negative_labels_ignored);
    RUN_TEST(topk_zero_returns_all);

    printf("====================================\n");
    printf("结果: %d passed, %d failed\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}