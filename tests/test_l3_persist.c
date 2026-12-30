/**
 * @file test_l3_persist.c
 * @brief L3 图谱持久化：实体与关系落盘后重建图谱可回放，损坏库回落内存态。
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "layer3_structure.h"
#include "license.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, msg)                                                                     \
    do                                                                                       \
    {                                                                                        \
        if (!(cond))                                                                         \
        {                                                                                    \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                 \
            return -1;                                                                       \
        }                                                                                    \
    } while (0)

static void enable_all(void)
{
    airy_mr_license_status_t *st;

    airy_mr_license_init(NULL);
    st = (airy_mr_license_status_t *)airy_mr_license_get_status();
    if (!st)
        return;
    st->feature_flags = AIRY_FEATURE_L1_RAW | AIRY_FEATURE_L2_FEATURE |
                        AIRY_FEATURE_L3_STRUCTURE | AIRY_FEATURE_L4_PATTERN;
    st->level         = AIRY_LICENSE_ENTERPRISE_PLUS;
    st->valid         = 1;
}

static int test_round_trip(void)
{
    char          path[256];
    airy_mr_kg_t *kg = NULL;
    size_t        ents = 0, rels = 0;
    char        **related = NULL;
    size_t        count = 0;

    snprintf(path, sizeof(path), "/tmp/mr_l3_persist_%ld.db", (long)getpid());
    unlink(path);

    CHECK(airy_mr_kg_create(&kg) == AIRY_SUCCESS && kg, "create source kg");
    CHECK(airy_mr_kg_bind_store(kg, path) == AIRY_SUCCESS, "bind store");
    CHECK(airy_mr_kg_add_entity(kg, "alpha") == AIRY_SUCCESS, "add alpha");
    CHECK(airy_mr_kg_add_entity(kg, "beta") == AIRY_SUCCESS, "add beta");
    CHECK(airy_mr_kg_add_relation(kg, "alpha", "beta", AIRY_RELATION_CAUSES, 0.8f) ==
              AIRY_SUCCESS,
          "add relation");
    airy_mr_kg_destroy(kg);
    kg = NULL;

    CHECK(airy_mr_kg_create(&kg) == AIRY_SUCCESS && kg, "create reloaded kg");
    CHECK(airy_mr_kg_bind_store(kg, path) == AIRY_SUCCESS, "rebind store");
    CHECK(airy_mr_kg_stats(kg, &ents, &rels) == AIRY_SUCCESS, "stats");
    CHECK(ents == 2 && rels == 1, "counts restored");
    CHECK(airy_mr_kg_query(kg, "alpha", AIRY_RELATION_ANY, &related, &count) == AIRY_SUCCESS,
          "query restored edge");
    CHECK(count == 1 && related && strcmp(related[0], "beta") == 0, "edge target restored");
    for (size_t i = 0; i < count; i++)
        free(related[i]);
    free(related);
    airy_mr_kg_destroy(kg);
    unlink(path);
    return 0;
}

static int test_corrupt_fallback(void)
{
    char          path[256];
    airy_mr_kg_t *kg = NULL;
    FILE         *fp;

    snprintf(path, sizeof(path), "/tmp/mr_l3_corrupt_%ld.db", (long)getpid());
    fp = fopen(path, "wb");
    CHECK(fp != NULL, "create corrupt file");
    fputs("not a sqlite database", fp);
    fclose(fp);

    CHECK(airy_mr_kg_create(&kg) == AIRY_SUCCESS && kg, "create kg");
    CHECK(airy_mr_kg_bind_store(kg, path) == AIRY_SUCCESS, "bind corrupt falls back");
    CHECK(airy_mr_kg_add_entity(kg, "gamma") == AIRY_SUCCESS, "memory add works");
    airy_mr_kg_destroy(kg);
    unlink(path);
    return 0;
}

int main(void)
{
    enable_all();
    if (test_round_trip() != 0)
        return 1;
    if (test_corrupt_fallback() != 0)
        return 1;
    printf("test_l3_persist: PASS\n");
    return 0;
}
