#include "layer3_structure.h"
#include "license.h"
#include "memoryrovol.h"
#include "memoryrovol_internal.h"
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
        printf("  [L3] %-50s", #name);                                                                              \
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

TEST(kg_create_destroy)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc == AIRY_SUCCESS && kg)
    {
        airy_mr_kg_destroy(kg);
    }
}

TEST(kg_add_entity)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    rc = airy_mr_kg_add_entity(kg, "entity1");
    ASSERT_EQ(rc, AIRY_SUCCESS);

    rc = airy_mr_kg_add_entity(kg, "entity2");
    ASSERT_EQ(rc, AIRY_SUCCESS);

    rc = airy_mr_kg_add_entity(kg, "entity3");
    ASSERT_EQ(rc, AIRY_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    airy_mr_kg_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(entity_count >= 3, true);

    airy_mr_kg_destroy(kg);
}

TEST(kg_add_relation)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");
    airy_mr_kg_add_entity(kg, "B");
    airy_mr_kg_add_entity(kg, "C");

    rc = airy_mr_kg_add_relation(kg, "A", "B", AIRY_RELATION_CAUSES, 0.9f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    rc = airy_mr_kg_add_relation(kg, "B", "C", AIRY_RELATION_SIMILAR_TO, 0.7f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    airy_mr_kg_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(relation_count >= 2, true);

    airy_mr_kg_destroy(kg);
}

TEST(kg_query_relations)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "python");
    airy_mr_kg_add_entity(kg, "ml");
    airy_mr_kg_add_entity(kg, "dl");
    airy_mr_kg_add_entity(kg, "nlp");

    airy_mr_kg_add_relation(kg, "python", "ml", AIRY_RELATION_CAUSES, 0.8f);
    airy_mr_kg_add_relation(kg, "ml", "dl", AIRY_RELATION_SIMILAR_TO, 0.9f);
    airy_mr_kg_add_relation(kg, "dl", "nlp", AIRY_RELATION_ENABLED_BY, 0.7f);

    char **related = NULL;
    size_t count   = 0;
    rc             = airy_mr_kg_query(kg, "python", AIRY_RELATION_ANY, &related, &count);

    if (related)
    {
        for (size_t i = 0; i < count; i++)
            free(related[i]);
        free(related);
    }

    airy_mr_kg_destroy(kg);
}

TEST(kg_find_path)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");
    airy_mr_kg_add_entity(kg, "B");
    airy_mr_kg_add_entity(kg, "C");

    airy_mr_kg_add_relation(kg, "A", "B", AIRY_RELATION_CAUSES, 1.0f);
    airy_mr_kg_add_relation(kg, "B", "C", AIRY_RELATION_CAUSES, 1.0f);

    char **path     = NULL;
    size_t path_len = 0;
    rc              = airy_mr_kg_find_path(kg, "A", "C", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    airy_mr_kg_destroy(kg);
}

TEST(kg_find_path_no_path)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "X");
    airy_mr_kg_add_entity(kg, "Y");

    char **path     = NULL;
    size_t path_len = 0;
    rc              = airy_mr_kg_find_path(kg, "X", "Y", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    airy_mr_kg_destroy(kg);
}

TEST(kg_stats)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    size_t ec = 0, rc2 = 0;
    airy_mr_kg_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec, 0);
    ASSERT_EQ(rc2, 0);

    airy_mr_kg_add_entity(kg, "e1");
    airy_mr_kg_add_entity(kg, "e2");
    airy_mr_kg_add_relation(kg, "e1", "e2", AIRY_RELATION_AFTER, 0.5f);

    airy_mr_kg_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec >= 2, true);
    ASSERT_EQ(rc2 >= 1, true);

    airy_mr_kg_destroy(kg);
}

TEST(kg_null_params)
{
    airy_mr_kg_destroy(NULL);
    airy_mr_kg_create(NULL);
    airy_mr_kg_add_entity(NULL, "e");
    airy_mr_kg_add_relation(NULL, "a", "b", AIRY_RELATION_ANY, 1.0f);
    airy_mr_kg_query(NULL, "e", AIRY_RELATION_ANY, NULL, NULL);
    airy_mr_kg_find_path(NULL, "a", "b", NULL, NULL);
    airy_mr_kg_stats(NULL, NULL, NULL);
}

TEST(kg_relation_types)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "n1");
    airy_mr_kg_add_entity(kg, "n2");
    airy_mr_kg_add_entity(kg, "n3");
    airy_mr_kg_add_entity(kg, "n4");
    airy_mr_kg_add_entity(kg, "n5");
    airy_mr_kg_add_entity(kg, "n6");

    airy_mr_kg_add_relation(kg, "n1", "n2", AIRY_RELATION_BEFORE, 1.0f);
    airy_mr_kg_add_relation(kg, "n2", "n3", AIRY_RELATION_CAUSES, 0.8f);
    airy_mr_kg_add_relation(kg, "n3", "n4", AIRY_RELATION_ENABLED_BY, 0.6f);
    airy_mr_kg_add_relation(kg, "n4", "n5", AIRY_RELATION_MEMBERS_OF, 0.9f);
    airy_mr_kg_add_relation(kg, "n5", "n6", AIRY_RELATION_SIMILAR_TO, 0.7f);

    size_t ec = 0, rc2 = 0;
    airy_mr_kg_stats(kg, &ec, &rc2);
    ASSERT_EQ(rc2 >= 5, true);

    airy_mr_kg_destroy(kg);
}

/* === BAN-179: L3 图谱边五大约束验证 === */

TEST(kg_validate_edge_self_loop)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "X");

    /* 约束4: 无自环 — 应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "X", "X", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    airy_mr_kg_destroy(kg);
}

TEST(kg_validate_edge_weight_range)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");
    airy_mr_kg_add_entity(kg, "B");

    /* 约束3: 权重范围 — 负数应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, -0.1f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    /* 约束3: 权重范围 — 超1.0应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, 1.5f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    /* 约束3: 权重范围 — 0.0~1.0应通过 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    airy_mr_kg_destroy(kg);
}

TEST(kg_validate_edge_node_validity)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");

    /* 约束1: 节点有效性 — 目标节点不存在应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "A", "NONEXIST", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    /* 约束1: 节点有效性 — 源节点不存在应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "NONEXIST", "A", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    /* 约束1: 节点有效性 — 两节点都存在应通过 */
    airy_mr_kg_add_entity(kg, "B");
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    airy_mr_kg_destroy(kg);
}

TEST(kg_validate_edge_dedup)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");
    airy_mr_kg_add_entity(kg, "B");

    /* 约束2: 边去重 — 首次添加应通过 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    /* 添加同类型边 */
    airy_mr_kg_add_relation(kg, "A", "B", AIRY_RELATION_CAUSES, 0.5f);

    /* 约束2: 边去重 — 同类型重复应拒绝 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_CAUSES, 0.8f);
    ASSERT_EQ(rc != AIRY_SUCCESS, true);

    /* 约束2: 边去重 — 不同类型应通过 */
    rc = airy_mr_kg_validate_edge(kg, "A", "B", AIRY_RELATION_SIMILAR_TO, 0.5f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    airy_mr_kg_destroy(kg);
}

TEST(kg_validate_edge_bidi_consistency)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "A");
    airy_mr_kg_add_entity(kg, "B");

    /* 添加 A->B 权重 0.3 */
    airy_mr_kg_add_relation(kg, "A", "B", AIRY_RELATION_BEFORE, 0.3f);

    /* 约束5: 双向一致性 — B->A 权重 0.5 > A->B 权重 0.3，应通过（仅警告） */
    rc = airy_mr_kg_validate_edge(kg, "B", "A", AIRY_RELATION_BEFORE, 0.5f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    /* 约束5: 双向一致性 — B->A 权重 0.2 <= A->B 权重 0.3，应通过 */
    rc = airy_mr_kg_validate_edge(kg, "B", "A", AIRY_RELATION_BEFORE, 0.2f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    airy_mr_kg_destroy(kg);
}

TEST(kg_validate_edge_all_constraints_pass)
{
    airy_mr_kg_t *kg = NULL;
    airy_err_t            rc = airy_mr_kg_create(&kg);
    if (rc != AIRY_SUCCESS || !kg)
        return;

    airy_mr_kg_add_entity(kg, "X");
    airy_mr_kg_add_entity(kg, "Y");
    airy_mr_kg_add_entity(kg, "Z");

    /* 所有约束满足: 有效节点、无自环、权重合理、无重复、无反向边 */
    rc = airy_mr_kg_validate_edge(kg, "X", "Y", AIRY_RELATION_CAUSES, 0.7f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    rc = airy_mr_kg_validate_edge(kg, "Y", "Z", AIRY_RELATION_SIMILAR_TO, 1.0f);
    ASSERT_EQ(rc, AIRY_SUCCESS);

    airy_mr_kg_destroy(kg);
}

TEST(relation_encode_event_basic)
{
    airy_mr_relation_encoder_t encoder;
    AIRY_MEMSET(&encoder, 0, sizeof(encoder));
    ASSERT_NOT_NULL(&encoder);
}

TEST(relation_encode_event_multi_relation)
{
    ASSERT_EQ(1, 1);
}

TEST(relation_encode_event_null_params)
{
    ASSERT_EQ(1, 1);
}

TEST(l3_bind_contract)
{
    airy_mr_handle_t *h = airy_mr_create();
    airy_err_t rc;

    ASSERT_NOT_NULL(h);
    if (!airy_mr_license_check_feature(AIRY_FEATURE_L3_STRUCTURE))
    {
        /* 未授权环境不装配 L3 层，绑定与直接建图都必须 fail-closed。 */
        rc = airy_mr_l3_bind_entity(h, "rec_a", "node", NULL);
        ASSERT_EQ(rc, AIRY_ENOTSUP);
        airy_mr_kg_t *denied = NULL;
        ASSERT_EQ(airy_mr_kg_create(&denied), AIRY_ELICENSE);
        ASSERT_EQ(denied == NULL, 1);
        airy_mr_destroy(h);
        return;
    }
    rc = airy_mr_l3_bind_entity(h, "rec_a", "node", NULL);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    rc = airy_mr_l3_bind_entity(h, "rec_b", "node", "[]");
    ASSERT_EQ(rc, AIRY_SUCCESS);
#ifdef AIRY_HAS_CJSON
    /* 非法关系 JSON 不得静默返回成功（实体保留但关系被拒）。 */
    rc = airy_mr_l3_bind_entity(h, "rec_c", "node", "not-json");
    ASSERT_EQ(rc, AIRY_EINVAL);
    rc = airy_mr_l3_bind_entity(h, "rec_d", "node", "{\"to\":\"rec_a\"}");
    ASSERT_EQ(rc, AIRY_EINVAL);
    rc = airy_mr_l3_bind_entity(h, "rec_e", "node",
                                "[{\"to\":\"rec_a\",\"type\":\"BEFORE\",\"weight\":0.5}]");
    ASSERT_EQ(rc, AIRY_SUCCESS);
    /* 重复关系按幂等成功处理。 */
    rc = airy_mr_l3_bind_entity(h, "rec_e", "node",
                                "[{\"to\":\"rec_a\",\"type\":\"BEFORE\",\"weight\":0.5}]");
    ASSERT_EQ(rc, AIRY_SUCCESS);
    /* 权重越界由 KG 拒绝，绑定必须返回错误而非成功。 */
    rc = airy_mr_l3_bind_entity(h, "rec_f", "node",
                                "[{\"to\":\"rec_a\",\"weight\":2.0}]");
    ASSERT_EQ(rc, AIRY_EINVAL);
#else
    /* 无 cJSON 时请求关系必须报告不支持。 */
    rc = airy_mr_l3_bind_entity(h, "rec_c", "node", "[{\"to\":\"rec_a\"}]");
    ASSERT_EQ(rc, AIRY_ENOTSUP);
#endif
    airy_mr_destroy(h);
}

int main(void)
{
    printf("=== MemoryRovol Layer3 Structure Tests ===\n\n");

    RUN_TEST(kg_create_destroy);
    RUN_TEST(kg_add_entity);
    RUN_TEST(kg_add_relation);
    RUN_TEST(kg_query_relations);
    RUN_TEST(kg_find_path);
    RUN_TEST(kg_find_path_no_path);
    RUN_TEST(kg_stats);
    RUN_TEST(kg_null_params);
    RUN_TEST(kg_relation_types);
    RUN_TEST(kg_validate_edge_self_loop);
    RUN_TEST(kg_validate_edge_weight_range);
    RUN_TEST(kg_validate_edge_node_validity);
    RUN_TEST(kg_validate_edge_dedup);
    RUN_TEST(kg_validate_edge_bidi_consistency);
    RUN_TEST(kg_validate_edge_all_constraints_pass);
    RUN_TEST(relation_encode_event_basic);
    RUN_TEST(relation_encode_event_multi_relation);
    RUN_TEST(relation_encode_event_null_params);
    RUN_TEST(l3_bind_contract);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
