/**
 * @file test_l4_rules_persist.c
 * @brief L4 规则快照往返：evolve 产出规则后重建句柄可回放，损坏快照按空集启动。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "config.h"
#include "license.h"
#include "layer1_raw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TEST_ASSERT(cond, msg)                                                                \
    do                                                                                        \
    {                                                                                         \
        if (!(cond))                                                                          \
        {                                                                                     \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                  \
            return -1;                                                                        \
        }                                                                                     \
    } while (0)

static void enable_all_features(void)
{
    airy_mr_license_status_t *st;

    airy_mr_license_init(NULL);
    st = (airy_mr_license_status_t *) airy_mr_license_get_status();
    if (!st)
        return;
    st->feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE |
                        AIRY_FEATURE_L3_STRUCTURE | AIRY_FEATURE_L4_PATTERN |
                        AIRY_FEATURE_FORGETTING | AIRY_FEATURE_ATTRACTOR |
                        AIRY_FEATURE_PERSISTENCE | AIRY_FEATURE_ASYNC | AIRY_FEATURE_FAISS;
    st->level         = AIRY_LICENSE_ENTERPRISE_PLUS;
    st->valid         = 1;
}

static int write_records(airy_mr_handle_t *h)
{
    static const char *recs[] = {
        "deployment checklist: rotate api keys before release",
        "deployment checklist: rotate api keys and restart gateway",
        "deployment checklist: rotate api keys then verify health",
        "deployment checklist: rotate api keys and check metrics",
        "deployment checklist: rotate api keys and drain queue",
        "deployment checklist: rotate api keys before publish",
    };
    int ok = 0;

    for (size_t i = 0; i < sizeof(recs) / sizeof(recs[0]); i++)
    {
        if (airy_mr_add_memory(h, recs[i], strlen(recs[i])) == AIRY_SUCCESS)
            ok++;
    }
    return ok;
}

static size_t rule_count(airy_mr_handle_t *h)
{
    char  **rules = NULL;
    size_t  n     = 0;

    if (airy_mr_get_rules(h, &rules, &n) != AIRY_SUCCESS)
        return 0;
    if (rules)
        airy_mr_free_string_array(rules, n);
    return n;
}

static int test_round_trip(void)
{
    airy_mr_config_t *cfg = NULL;
    airy_mr_handle_t *h   = NULL;
    char              bad[640];
    FILE             *f;
    size_t            n1;
    size_t            n2;

    TEST_ASSERT(airy_mr_config_default(&cfg) == AIRY_SUCCESS && cfg, "config default");
    TEST_ASSERT(airy_mr_init(cfg, &h) == AIRY_SUCCESS && h, "init first handle");
    TEST_ASSERT(write_records(h) >= 6, "write records");
    (void) airy_mr_evolve(h, 1);
    n1 = rule_count(h);
    printf("  INFO: rules after evolve=%zu\n", n1);
    TEST_ASSERT(n1 > 0, "evolve produced L4 rules");
    airy_mr_destroy(h);
    h = NULL;

    TEST_ASSERT(airy_mr_init(cfg, &h) == AIRY_SUCCESS && h, "init second handle");
    n2 = rule_count(h);
    printf("  INFO: rules after restart=%zu\n", n2);
    TEST_ASSERT(n2 == n1, "restart replays persisted rules");
    airy_mr_destroy(h);
    h = NULL;

    snprintf(bad, sizeof(bad), "%s/rules.db", cfg->pattern_storage_path);
    f = fopen(bad, "wb");
    TEST_ASSERT(f != NULL, "open snapshot for corruption");
    TEST_ASSERT(fwrite("GARBAGE", 1, 7, f) == 7, "write corrupt snapshot");
    fclose(f);
    TEST_ASSERT(airy_mr_init(cfg, &h) == AIRY_SUCCESS && h, "init after corrupt snapshot");
    TEST_ASSERT(rule_count(h) == 0, "corrupt snapshot starts empty");
    airy_mr_destroy(h);
    airy_mr_config_free(cfg);
    return 0;
}

int main(void)
{
    char home[256];
    int  ret;

    snprintf(home, sizeof(home), "/tmp/mr_l4_persist_%d", (int) getpid());
    mkdir(home, 0700);
    setenv("AIRY_HOME", home, 1);
    enable_all_features();

    ret = test_round_trip();
    printf("%s: test_l4_rules_persist\n", ret == 0 ? "PASS" : "FAIL");
    return ret == 0 ? 0 : 1;
}
