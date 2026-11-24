#include "layer4_pattern.h"
#include "memory_compat.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) static void test_##name(void)
#define RUN_TEST(name)                                                                                              \
    do                                                                                                              \
    {                                                                                                               \
        int _failed_before = tests_failed;                                                                          \
        printf("  [L4] %-50s", #name);                                                                              \
        test_##name();                                                                                              \
        if (tests_failed > _failed_before)                                                                          \
            printf("FAIL\n");                                                                                      \
        else                                                                                                        \
        {                                                                                                           \
            tests_passed++;                                                                                         \
            printf("PASS\n");                                                                                      \
        }                                                                                                           \
    } while (0)

#define ASSERT_EQ(a, b)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((a) != (b))                                                                                                \
        {                                                                                                              \
            printf("FAIL (line %d: %d != %d)\n", __LINE__, (int) (a), (int) (b));                                      \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)

#define ASSERT_NOT_NULL(p)                                                                                             \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((p) == NULL)                                                                                               \
        {                                                                                                              \
            printf("FAIL (line %d: null)\n", __LINE__);                                                                \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)

TEST(pattern_matcher_create_destroy)
{
    airy_mr_pattern_matcher_t *matcher = NULL;
    airy_err_t            rc      = airy_mr_pattern_matcher_create(64, 0.5f, &matcher);
    if (rc == AIRY_SUCCESS && matcher)
    {
        airy_mr_pattern_matcher_destroy(matcher);
    }
}

TEST(pattern_matcher_match)
{
    airy_mr_pattern_matcher_t *matcher = NULL;
    airy_err_t            rc      = airy_mr_pattern_matcher_create(64, 0.5f, &matcher);
    if (rc != AIRY_SUCCESS || !matcher)
        return;

    float query[64];
    AIRY_MEMSET(query, 0, sizeof(query));
    for (int i = 0; i < 64; i++)
        query[i] = (float) i / 64.0f;

    uint32_t matches    = 0;
    float    confidence = 0.0f;
    rc                  = airy_mr_pattern_match(matcher, query, 64, &matches, &confidence);

    airy_mr_pattern_matcher_destroy(matcher);
}

TEST(pattern_matcher_analyze)
{
    airy_mr_pattern_matcher_t *matcher = NULL;
    airy_err_t            rc      = airy_mr_pattern_matcher_create(32, 0.3f, &matcher);
    if (rc != AIRY_SUCCESS || !matcher)
        return;

    const char *cluster_ids[] = {"c1", "c2", "c3"};
    float       confidence    = 0.0f;
    rc                        = airy_mr_pattern_analyze(matcher, cluster_ids, 3, &confidence);

    airy_mr_pattern_matcher_destroy(matcher);
}

TEST(pattern_validate)
{
    int valid = 0;
    (void)airy_mr_pattern_validate("IF memory.access_count > 10 THEN boost(weight, 0.2)", &valid);

    (void)airy_mr_pattern_validate("", &valid);

    (void)airy_mr_pattern_validate(NULL, &valid);
}

TEST(rule_generator_create_destroy)
{
    airy_mr_rule_gen_t *gen = NULL;
    airy_err_t           rc  = airy_mr_rule_gen_create(NULL, &gen);
    if (rc == AIRY_SUCCESS && gen)
    {
        airy_mr_rule_gen_destroy(gen);
    }
}

TEST(rule_generator_from_cluster)
{
    airy_mr_rule_gen_t *gen = NULL;
    airy_err_t           rc  = airy_mr_rule_gen_create(NULL, &gen);
    if (rc != AIRY_SUCCESS || !gen)
        return;

    const char *ids[] = {"m1", "m2", "m3"};
    char       *rule  = NULL;
    rc                = airy_mr_rule_gen_from_cluster(gen, ids, 3, &rule);

    if (rule)
        free(rule);
    airy_mr_rule_gen_destroy(gen);
}

TEST(rule_generator_stats)
{
    airy_mr_rule_gen_t *gen = NULL;
    airy_err_t           rc  = airy_mr_rule_gen_create(NULL, &gen);
    if (rc != AIRY_SUCCESS || !gen)
        return;

    size_t count = 0;
    rc           = airy_mr_rule_gen_stats(gen, &count);

    airy_mr_rule_gen_destroy(gen);
}

TEST(persistence_calculator_create_destroy)
{
    airy_mr_persistence_t *calc = NULL;
    airy_err_t                   rc   = airy_mr_persistence_create(NULL, &calc);
    if (rc == AIRY_SUCCESS && calc)
    {
        airy_mr_persistence_destroy(calc);
    }
}

TEST(persistence_calculator_compute)
{
    airy_mr_persistence_t *calc = NULL;
    airy_err_t                   rc   = airy_mr_persistence_create(NULL, &calc);
    if (rc != AIRY_SUCCESS || !calc)
        return;

    float dist_matrix[9] = {
        0.0f, 0.3f, 0.8f,
        0.3f, 0.0f, 0.5f,
        0.8f, 0.5f, 0.0f
    };
    airy_mr_persistence_feature_t **features      = NULL;
    size_t                          feature_count = 0;
    rc = airy_mr_persistence_compute(calc, dist_matrix, 3, &features, &feature_count);

    if (features)
    {
        for (size_t i = 0; i < feature_count; i++)
            free(features[i]);
        free(features);
    }

    airy_mr_persistence_destroy(calc);
}

TEST(collector_add)
{
    feature_collector_t col = {0};
    collector_add(&col, 1, 0.0, 1.0);
    collector_add(&col, 2, 0.5, 2.0);
    collector_add(&col, 3, 1.0, 3.0);

    ASSERT_EQ(col.count, 3);

    if (col.features)
    {
        for (size_t i = 0; i < col.count; i++)
            free(col.features[i]);
        free(col.features);
    }
}

TEST(null_params)
{
    airy_mr_pattern_matcher_destroy(NULL);
    airy_mr_rule_gen_destroy(NULL);
    airy_mr_persistence_destroy(NULL);
    airy_mr_pattern_match(NULL, NULL, 0, NULL, NULL);
    airy_mr_pattern_analyze(NULL, NULL, 0, NULL);
    airy_mr_pattern_validate(NULL, NULL);
    airy_mr_rule_gen_from_cluster(NULL, NULL, 0, NULL);
    airy_mr_rule_gen_stats(NULL, NULL);
    airy_mr_persistence_compute(NULL, NULL, 0, NULL, NULL);
}

int main(void)
{
    printf("=== MemoryRovol Layer4 Pattern Tests ===\n\n");

    RUN_TEST(pattern_matcher_create_destroy);
    RUN_TEST(pattern_matcher_match);
    RUN_TEST(pattern_matcher_analyze);
    RUN_TEST(pattern_validate);
    RUN_TEST(rule_generator_create_destroy);
    RUN_TEST(rule_generator_from_cluster);
    RUN_TEST(rule_generator_stats);
    RUN_TEST(persistence_calculator_create_destroy);
    RUN_TEST(persistence_calculator_compute);
    RUN_TEST(collector_add);
    RUN_TEST(null_params);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
