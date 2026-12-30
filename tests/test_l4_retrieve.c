/**
 * @file test_l4_retrieve.c
 * @brief L4 规则参与检索：关键字命中查询后按 action 提升/抑制候选并重排
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "memoryrovol_internal.h"
#include "config.h"
#include "license.h"
#include "memory_compat.h"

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

static int set_rule(airy_mr_handle_t *h, const char *rule)
{
#ifndef MEMORYROVOL_OSS
    airy_mr_mutex_lock(h->l4_rule_lock);
    for (size_t i = 0; i < h->l4_rule_count; i++)
        AIRY_FREE(h->l4_rules[i]);
    h->l4_rule_count = 0;
    if (rule)
    {
        h->l4_rules[0] = AIRY_STRDUP(rule);
        if (!h->l4_rules[0])
        {
            airy_mr_mutex_unlock(h->l4_rule_lock);
            return -1;
        }
        h->l4_rule_count = 1;
    }
    airy_mr_mutex_unlock(h->l4_rule_lock);
    return 0;
#else
    (void) h;
    (void) rule;
    return -1;
#endif
}

static float score_of(airy_mr_handle_t *h, const char *query, const char *needle)
{
    airy_mr_memory_t *res   = NULL;
    size_t            n     = 0;
    float             score = -1.0f;

    if (airy_mr_retrieve(h, query, 5, &res, &n) != AIRY_SUCCESS)
        return -1.0f;
    for (size_t i = 0; i < n; i++)
    {
        const char *txt = (const char *) res[i].data;
        if (txt && strstr(txt, needle))
        {
            score = res[i].score;
            break;
        }
    }
    if (res)
    {
        for (size_t i = 0; i < n; i++)
        {
            AIRY_FREE(res[i].record_id);
            AIRY_FREE(res[i].data);
            AIRY_FREE(res[i].metadata);
        }
        AIRY_FREE(res);
    }
    return score;
}

static int test_rule_ranking(airy_mr_handle_t *h)
{
    static const char *recs[] = {
        "deploy checklist rotate api keys",
        "garden notes water tomatoes",
        "quarterly budget spreadsheet review",
    };
    const char *prio = "{\"name\":\"prio-deploy\",\"condition\":{\"keyword_presence\":[\"deploy\"]},"
                       "\"action\":\"prioritize\",\"confidence\":0.9}";
    const char *arch = "{\"name\":\"arch-deploy\",\"condition\":{\"keyword_presence\":{\"deploy\":true}},"
                       "\"action\":\"archive\",\"confidence\":0.9}";
    float       base;
    float       up;
    float       down;
    float       bad;

    for (size_t i = 0; i < sizeof(recs) / sizeof(recs[0]); i++)
    {
        TEST_ASSERT(airy_mr_add_memory(h, recs[i], strlen(recs[i])) == AIRY_SUCCESS, "add record");
    }

    base = score_of(h, "deploy", "deploy checklist");
    TEST_ASSERT(base >= 0.0f, "baseline retrieve finds deploy record");
    printf("  INFO: baseline score=%.4f\n", base);

    TEST_ASSERT(set_rule(h, prio) == 0, "inject prioritize rule");
    up = score_of(h, "deploy", "deploy checklist");
    TEST_ASSERT(up > base, "prioritize rule boosts matching record");
    printf("  INFO: prioritize score=%.4f\n", up);

    TEST_ASSERT(set_rule(h, arch) == 0, "inject archive rule");
    down = score_of(h, "deploy", "deploy checklist");
    TEST_ASSERT(down < base, "archive rule demotes matching record");
    printf("  INFO: archive score=%.4f\n", down);

    TEST_ASSERT(set_rule(h, "{not-json") == 0, "inject malformed rule");
    bad = score_of(h, "deploy", "deploy checklist");
    TEST_ASSERT(bad >= 0.0f && bad <= 1.0f, "malformed rule leaves retrieval valid");
    TEST_ASSERT(bad >= base, "malformed rule does not demote");
    TEST_ASSERT(set_rule(h, NULL) == 0, "clear rules");
    return 0;
}

static int test_evolve_keywords(airy_mr_handle_t *h)
{
#ifndef MEMORYROVOL_OSS
    char  **rules = NULL;
    size_t  n     = 0;
    int     found = 0;

    TEST_ASSERT(airy_mr_evolve(h, 1) == AIRY_SUCCESS, "evolve succeeds");
    TEST_ASSERT(airy_mr_get_rules(h, &rules, &n) == AIRY_SUCCESS, "get rules");
    for (size_t i = 0; i < n; i++)
    {
        if (rules[i] && strstr(rules[i], "\"keyword_presence\""))
            found = 1;
    }
    if (rules)
        airy_mr_free_string_array(rules, n);
    TEST_ASSERT(found, "evolved rules carry keyword_presence");
#else
    (void) h;
#endif
    return 0;
}

int main(void)
{
    airy_mr_config_t *cfg = NULL;
    airy_mr_handle_t *h   = NULL;
    char              home[256];
    int               ret;

    snprintf(home, sizeof(home), "/tmp/mr_l4_retrieve_%d", (int) getpid());
    mkdir(home, 0700);
    setenv("AIRY_HOME", home, 1);
    enable_all_features();

    TEST_ASSERT(airy_mr_config_default(&cfg) == AIRY_SUCCESS && cfg, "config default");
    TEST_ASSERT(airy_mr_init(cfg, &h) == AIRY_SUCCESS && h, "init handle");

    ret = test_rule_ranking(h);
    if (ret == 0)
        ret = test_evolve_keywords(h);

    airy_mr_destroy(h);
    airy_mr_config_free(cfg);
    printf("%s: test_l4_retrieve\n", ret == 0 ? "PASS" : "FAIL");
    return ret == 0 ? 0 : 1;
}
