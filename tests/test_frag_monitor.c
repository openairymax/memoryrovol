/**
 * @file test_frag_monitor.c
 * @brief FRAG Monitor 单元测试
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "frag_monitor.h"
#include "error.h"
#include "memory_pool.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int test_create_destroy(void)
{
    memory_pool_t pool = {0};
    pool.pool_name     = "test-pool";

    frag_monitor_t *fm = frag_monitor_create(&pool);
    assert(fm != NULL);
    assert(fm->pool == &pool);
    assert(fm->enabled == true);
    assert(fm->warn_threshold == FRAG_MONITOR_DEFAULT_WARN_THRESHOLD);
    assert(fm->critical_threshold == FRAG_MONITOR_DEFAULT_CRITICAL_THRESHOLD);

    frag_monitor_destroy(fm);
    return 0;
}

static int test_create_null(void)
{
    frag_monitor_t *fm = frag_monitor_create(NULL);
    assert(fm == NULL);
    return 0;
}

static int test_set_thresholds(void)
{
    memory_pool_t   pool = {0};
    frag_monitor_t *fm   = frag_monitor_create(&pool);
    assert(fm != NULL);

    int ret = frag_monitor_set_thresholds(fm, 0.30, 0.70);
    assert(ret == 0);
    assert(fm->warn_threshold == 0.30);
    assert(fm->critical_threshold == 0.70);

    ret = frag_monitor_set_thresholds(fm, 0.50, 0.30);
    assert(ret == AGENTOS_EINVAL);

    ret = frag_monitor_set_thresholds(fm, 1.5, 2.0);
    assert(ret == AGENTOS_EINVAL);

    ret = frag_monitor_set_thresholds(fm, -0.1, 0.5);
    assert(ret == AGENTOS_EINVAL);

    frag_monitor_destroy(fm);
    return 0;
}

static int test_set_interval(void)
{
    memory_pool_t   pool = {0};
    frag_monitor_t *fm   = frag_monitor_create(&pool);
    assert(fm != NULL);

    int ret = frag_monitor_set_check_interval(fm, 60);
    assert(ret == 0);
    assert(fm->check_interval_sec == 60);

    ret = frag_monitor_set_check_interval(fm, 0);
    assert(ret == AGENTOS_EINVAL);

    frag_monitor_destroy(fm);
    return 0;
}

static int test_get_stats_null(void)
{
    const frag_monitor_stats_t *stats = frag_monitor_get_stats(NULL);
    assert(stats == NULL);
    return 0;
}

static int test_reset_stats(void)
{
    memory_pool_t pool = {0};
    pool.pool_name     = "reset-pool";
    frag_monitor_t *fm = frag_monitor_create(&pool);
    assert(fm != NULL);

    fm->stats.count     = 10;
    fm->stats.min_ratio = 0.1;
    fm->stats.max_ratio = 0.5;
    fm->alert_count     = 5;
    fm->critical_count  = 2;

    frag_monitor_reset_stats(fm);
    assert(fm->stats.count == 0);
    assert(fm->alert_count == 0);
    assert(fm->critical_count == 0);

    frag_monitor_destroy(fm);
    return 0;
}

static int test_alert_counters(void)
{
    memory_pool_t   pool = {0};
    frag_monitor_t *fm   = frag_monitor_create(&pool);
    assert(fm != NULL);

    assert(frag_monitor_get_alert_count(fm) == 0);
    assert(frag_monitor_get_critical_count(fm) == 0);
    assert(frag_monitor_get_alert_count(NULL) == 0);
    assert(frag_monitor_get_critical_count(NULL) == 0);

    frag_monitor_destroy(fm);
    return 0;
}

static int test_is_healthy(void)
{
    memory_pool_t   pool = {0};
    frag_monitor_t *fm   = frag_monitor_create(&pool);
    assert(fm != NULL);

    assert(frag_monitor_is_healthy(NULL) == false);

    assert(frag_monitor_is_healthy(fm) == true);

    fm->stats.count          = 1;
    fm->stats.head           = 1;
    fm->stats.frag_ratios[0] = 0.10;
    assert(frag_monitor_is_healthy(fm) == true);

    fm->stats.frag_ratios[0] = 0.40;
    assert(frag_monitor_is_healthy(fm) == false);

    frag_monitor_destroy(fm);
    return 0;
}

int main(void)
{
    int failures = 0;

    printf("[TEST] frag_monitor_create/destroy... ");
    if (test_create_destroy() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor_create(NULL)... ");
    if (test_create_null() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor thresholds... ");
    if (test_set_thresholds() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor interval... ");
    if (test_set_interval() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor stats NULL... ");
    if (test_get_stats_null() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor reset... ");
    if (test_reset_stats() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor counters... ");
    if (test_alert_counters() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("[TEST] frag_monitor is_healthy... ");
    if (test_is_healthy() != 0)
    {
        printf("FAILED\n");
        failures++;
    }
    else
        printf("PASSED\n");

    printf("\nfrag_monitor tests: %d failures\n", failures);
    return failures;
}
