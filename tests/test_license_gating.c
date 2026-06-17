/**
 * @file test_license_gating.c
 * @brief License 门控和 Trial 限制测试
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "license.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

#define TEST(name) static void test_##name(void)
#define RUN_TEST(name)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        printf("  [LIC] %-50s", #name);                                                                                \
        test_##name();                                                                                                 \
        tests_passed++;                                                                                                \
        printf("PASS\n");                                                                                              \
    } while (0)

#define ASSERT_NOT_NULL(p)                                                                                             \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((p) == NULL)                                                                                               \
        {                                                                                                              \
            printf("FAIL (line %d: unexpected NULL)\n", __LINE__);                                                     \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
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

#define ASSERT_TRUE(c)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            printf("FAIL (line %d: condition false)\n", __LINE__);                                                     \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)

TEST(license_init_unlicensed)
{
    int rc = agentos_license_init("/nonexistent/license.lic");
    ASSERT_TRUE(rc == 0);

    const agentos_license_status_t *status = agentos_license_get_status();
    ASSERT_NOT_NULL(status);
    ASSERT_TRUE(status->level == AGENTOS_LICENSE_TRIAL);
    ASSERT_TRUE(status->valid == 0);
}

TEST(license_trial_mode)
{
    agentos_license_init(NULL);

    ASSERT_TRUE(agentos_license_is_trial() == 1);

    ASSERT_TRUE(agentos_license_check_feature(AGENTOS_FEATURE_L1_RAW) == 1);
    ASSERT_TRUE(agentos_license_check_feature(AGENTOS_FEATURE_L2_FEATURE) == 1);
}

TEST(license_trial_write_limit)
{
    agentos_license_init(NULL);

    for (uint32_t i = 0; i < AGENTOS_TRIAL_MAX_RECORDS; i++)
    {
        int rc = agentos_license_trial_check_write();
        ASSERT_EQ(rc, 0);
    }

    int rc = agentos_license_trial_check_write();
    ASSERT_TRUE(rc != 0);
}

TEST(license_feature_flags_trial)
{
    agentos_license_init(NULL);

    const agentos_license_status_t *status = agentos_license_get_status();
    ASSERT_NOT_NULL(status);

    ASSERT_TRUE(status->feature_flags & AGENTOS_FEATURE_L1_RAW);
    ASSERT_TRUE(status->feature_flags & AGENTOS_FEATURE_L2_FEATURE);
}

TEST(license_shutdown)
{
    agentos_license_init(NULL);
    agentos_license_shutdown();

    const agentos_license_status_t *status = agentos_license_get_status();
    ASSERT_TRUE(status == NULL);
}

TEST(license_reload_nonexistent)
{
    int rc = agentos_license_reload("/nonexistent/license.lic");
    ASSERT_TRUE(rc == 0);
}

int main(void)
{
    printf("=== License Gating Tests ===\n\n");

    RUN_TEST(license_init_unlicensed);
    RUN_TEST(license_trial_mode);
    RUN_TEST(license_trial_write_limit);
    RUN_TEST(license_feature_flags_trial);
    RUN_TEST(license_shutdown);
    RUN_TEST(license_reload_nonexistent);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
