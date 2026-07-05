/**
 * @file test_license.c
 * @brief MemoryRovol License 离线验证系统单元测试
 *
 * 覆盖: license_init, license_shutdown, license_get_status,
 *       license_check_feature, license_reload,
 *       Trial模式验证, 功能标志位检查, Trial限制,
 *       CRC32校验, 边界条件
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "license.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ASSERT(cond, msg)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                                           \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        int _ret = func();                                                                                             \
        if (_ret == 0)                                                                                                 \
        {                                                                                                              \
            g_tests_passed++;                                                                                          \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            g_tests_failed++;                                                                                          \
        }                                                                                                              \
    } while (0)

int test_license_init_no_file(void)
{
    int rc = agentrt_license_init(NULL);
    TEST_ASSERT(rc == 0, "license_init with NULL path should succeed (use default)");

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL after init");

    TEST_PASS("license_init_no_file");
    agentrt_license_shutdown();
    return 0;
}

int test_license_init_nonexistent_file(void)
{
    int rc = agentrt_license_init("/nonexistent/license.lic");
    TEST_ASSERT(rc == 0, "license_init with nonexistent file should still succeed (Trial mode)");

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL");
    TEST_ASSERT(status->level == AGENTRT_LICENSE_TRIAL, "without license file, level should be TRIAL");

    TEST_PASS("license_init_nonexistent_file");
    agentrt_license_shutdown();
    return 0;
}

int test_license_trial_mode_features(void)
{
    agentrt_license_init(NULL);

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL");

    TEST_ASSERT(status->level == AGENTRT_LICENSE_TRIAL, "default level should be TRIAL");

    int l1 = agentrt_license_check_feature(AGENTRT_FEATURE_L1_RAW);
    int l2 = agentrt_license_check_feature(AGENTRT_FEATURE_L2_FEATURE);
    TEST_ASSERT(l1 == 1, "L1 should be available in Trial");
    TEST_ASSERT(l2 == 1, "L2 should be available in Trial");

    int l3 = agentrt_license_check_feature(AGENTRT_FEATURE_L3_STRUCTURE);
    int l4 = agentrt_license_check_feature(AGENTRT_FEATURE_L4_PATTERN);
    int fg = agentrt_license_check_feature(AGENTRT_FEATURE_FORGETTING);
    TEST_ASSERT(l3 == 0, "L3 should NOT be available in Trial");
    TEST_ASSERT(l4 == 0, "L4 should NOT be available in Trial");
    TEST_ASSERT(fg == 0, "FORGETTING should NOT be available in Trial");

    TEST_PASS("license_trial_mode_features");
    agentrt_license_shutdown();
    return 0;
}

int test_license_check_feature_individual(void)
{
    agentrt_license_init(NULL);

    TEST_ASSERT(agentrt_license_check_feature(AGENTRT_FEATURE_L1_RAW) == 1, "L1_RAW should be available");
    TEST_ASSERT(agentrt_license_check_feature(AGENTRT_FEATURE_L2_FEATURE) == 1, "L2_FEATURE should be available");

    TEST_PASS("license_check_feature_individual");
    agentrt_license_shutdown();
    return 0;
}

int test_license_get_status_after_init(void)
{
    agentrt_license_init(NULL);

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL");
    TEST_ASSERT(status->valid == 1 || status->valid == 0, "valid should be 0 or 1");
    TEST_ASSERT(status->level <= AGENTRT_LICENSE_ENTERPRISE_PLUS, "level should be within valid range");

    TEST_PASS("license_get_status_after_init");
    agentrt_license_shutdown();
    return 0;
}

int test_license_shutdown_safe(void)
{
    agentrt_license_init(NULL);
    agentrt_license_shutdown();
    agentrt_license_shutdown();
    TEST_PASS("license_shutdown_safe");
    return 0;
}

int test_license_reload_null(void)
{
    agentrt_license_init(NULL);

    int rc = agentrt_license_reload(NULL);
    TEST_ASSERT(rc == 0, "license_reload with NULL should succeed");

    TEST_PASS("license_reload_null");
    agentrt_license_shutdown();
    return 0;
}

int test_license_reload_nonexistent(void)
{
    agentrt_license_init(NULL);

    int rc = agentrt_license_reload("/nonexistent/license.lic");
    TEST_ASSERT(rc == 0, "license_reload with nonexistent should succeed (Trial fallback)");

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL after reload");
    TEST_ASSERT(status->level == AGENTRT_LICENSE_TRIAL, "level should be TRIAL after reload with no file");

    TEST_PASS("license_reload_nonexistent");
    agentrt_license_shutdown();
    return 0;
}

int test_license_feature_flags_combined(void)
{
    agentrt_license_init(NULL);

    uint32_t basic_features = AGENTRT_FEATURE_L1_RAW | AGENTRT_FEATURE_L2_FEATURE;
    int      has_basic      = agentrt_license_check_feature(basic_features);
    TEST_ASSERT(has_basic == 1, "should have L1+L2 combined features");

    uint32_t advanced_features = AGENTRT_FEATURE_L3_STRUCTURE | AGENTRT_FEATURE_L4_PATTERN;
    int      has_advanced      = agentrt_license_check_feature(advanced_features);
    TEST_ASSERT(has_advanced == 0, "should NOT have L3+L4 combined features in Trial");

    TEST_PASS("license_feature_flags_combined");
    agentrt_license_shutdown();
    return 0;
}

int test_license_status_fields(void)
{
    agentrt_license_init(NULL);

    const agentrt_license_status_t *status = agentrt_license_get_status();
    TEST_ASSERT(status != NULL, "status should not be NULL");
    TEST_ASSERT(status->checked_at > 0, "checked_at should be set");
    TEST_ASSERT(status->feature_flags != 0, "feature_flags should be non-zero");

    TEST_PASS("license_status_fields");
    agentrt_license_shutdown();
    return 0;
}

int test_license_is_trial(void)
{
    agentrt_license_init(NULL);

    int is_trial = agentrt_license_is_trial();
    TEST_ASSERT(is_trial == 1, "should be in Trial mode without license file");

    TEST_PASS("license_is_trial");
    agentrt_license_shutdown();
    return 0;
}

int test_license_trial_check_write(void)
{
    agentrt_license_init(NULL);

    int is_trial = agentrt_license_is_trial();
    TEST_ASSERT(is_trial == 1, "should be in Trial mode");

    for (uint32_t i = 0; i < AGENTRT_TRIAL_MAX_RECORDS; i++)
    {
        int rc = agentrt_license_trial_check_write();
        TEST_ASSERT(rc == 0, "trial write should succeed within limit");
    }

    int rc = agentrt_license_trial_check_write();
    TEST_ASSERT(rc == AGENTRT_ELICENSE, "trial write should fail after max records reached");

    TEST_PASS("license_trial_check_write");
    agentrt_license_shutdown();
    return 0;
}

int test_license_elicense_code(void)
{
    TEST_ASSERT(AGENTRT_ELICENSE == -16, "AGENTRT_ELICENSE should be -16");
    TEST_PASS("license_elicense_code");
    return 0;
}

int test_license_trial_constants(void)
{
    TEST_ASSERT(AGENTRT_TRIAL_MAX_RECORDS == 100, "Trial max records should be 100");
    TEST_ASSERT(AGENTRT_TRIAL_DELAY_SEC == 3, "Trial delay should be 3 seconds");
    TEST_ASSERT(AGENTRT_TRIAL_DURATION_DAYS == 14, "Trial duration should be 14 days");
    TEST_PASS("license_trial_constants");
    return 0;
}

int test_license_check_before_init(void)
{
    agentrt_license_shutdown();

    int result = agentrt_license_check_feature(AGENTRT_FEATURE_L1_RAW);
    TEST_ASSERT(result == 0, "feature check before init should return 0");

    TEST_PASS("license_check_before_init");
    return 0;
}

int main(void)
{
    printf("=== MemoryRovol License Tests ===\n\n");

    RUN_TEST(test_license_init_no_file);
    RUN_TEST(test_license_init_nonexistent_file);
    RUN_TEST(test_license_trial_mode_features);
    RUN_TEST(test_license_check_feature_individual);
    RUN_TEST(test_license_get_status_after_init);
    RUN_TEST(test_license_shutdown_safe);
    RUN_TEST(test_license_reload_null);
    RUN_TEST(test_license_reload_nonexistent);
    RUN_TEST(test_license_feature_flags_combined);
    RUN_TEST(test_license_status_fields);
    RUN_TEST(test_license_is_trial);
    RUN_TEST(test_license_trial_check_write);
    RUN_TEST(test_license_elicense_code);
    RUN_TEST(test_license_trial_constants);
    RUN_TEST(test_license_check_before_init);

    printf("\n=== Results: %d passed, %d failed ===\n", g_tests_passed, g_tests_failed);

    return g_tests_failed > 0 ? 1 : 0;
}
