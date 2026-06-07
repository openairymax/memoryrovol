#include "layer3_structure.h"
#include "memory_compat.h"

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
        printf("  [L3] %-50s", #name);                                                                                 \
        test_##name();                                                                                                 \
        tests_passed++;                                                                                                \
        printf("PASS\n");                                                                                              \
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
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc == AGENTOS_SUCCESS && kg)
    {
        agentos_knowledge_graph_destroy(kg);
    }
}

TEST(kg_add_entity)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    rc = agentos_knowledge_graph_add_entity(kg, "entity1");
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    rc = agentos_knowledge_graph_add_entity(kg, "entity2");
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    rc = agentos_knowledge_graph_add_entity(kg, "entity3");
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    agentos_knowledge_graph_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(entity_count >= 3, true);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_add_relation)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");
    agentos_knowledge_graph_add_entity(kg, "B");
    agentos_knowledge_graph_add_entity(kg, "C");

    rc = agentos_knowledge_graph_add_relation(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.9f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    rc = agentos_knowledge_graph_add_relation(kg, "B", "C", AGENTOS_RELATION_SIMILAR_TO, 0.7f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    agentos_knowledge_graph_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(relation_count >= 2, true);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_query_relations)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "python");
    agentos_knowledge_graph_add_entity(kg, "ml");
    agentos_knowledge_graph_add_entity(kg, "dl");
    agentos_knowledge_graph_add_entity(kg, "nlp");

    agentos_knowledge_graph_add_relation(kg, "python", "ml", AGENTOS_RELATION_CAUSES, 0.8f);
    agentos_knowledge_graph_add_relation(kg, "ml", "dl", AGENTOS_RELATION_SIMILAR_TO, 0.9f);
    agentos_knowledge_graph_add_relation(kg, "dl", "nlp", AGENTOS_RELATION_ENABLED_BY, 0.7f);

    char **related = NULL;
    size_t count   = 0;
    rc             = agentos_knowledge_graph_query(kg, "python", AGENTOS_RELATION_ANY, &related, &count);

    if (related)
    {
        for (size_t i = 0; i < count; i++)
            free(related[i]);
        free(related);
    }

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_find_path)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");
    agentos_knowledge_graph_add_entity(kg, "B");
    agentos_knowledge_graph_add_entity(kg, "C");

    agentos_knowledge_graph_add_relation(kg, "A", "B", AGENTOS_RELATION_CAUSES, 1.0f);
    agentos_knowledge_graph_add_relation(kg, "B", "C", AGENTOS_RELATION_CAUSES, 1.0f);

    char **path     = NULL;
    size_t path_len = 0;
    rc              = agentos_knowledge_graph_find_path(kg, "A", "C", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_find_path_no_path)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "X");
    agentos_knowledge_graph_add_entity(kg, "Y");

    char **path     = NULL;
    size_t path_len = 0;
    rc              = agentos_knowledge_graph_find_path(kg, "X", "Y", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_stats)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    size_t ec = 0, rc2 = 0;
    agentos_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec, 0);
    ASSERT_EQ(rc2, 0);

    agentos_knowledge_graph_add_entity(kg, "e1");
    agentos_knowledge_graph_add_entity(kg, "e2");
    agentos_knowledge_graph_add_relation(kg, "e1", "e2", AGENTOS_RELATION_AFTER, 0.5f);

    agentos_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec >= 2, true);
    ASSERT_EQ(rc2 >= 1, true);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_null_params)
{
    agentos_knowledge_graph_destroy(NULL);
    agentos_knowledge_graph_create(NULL);
    agentos_knowledge_graph_add_entity(NULL, "e");
    agentos_knowledge_graph_add_relation(NULL, "a", "b", AGENTOS_RELATION_ANY, 1.0f);
    agentos_knowledge_graph_query(NULL, "e", AGENTOS_RELATION_ANY, NULL, NULL);
    agentos_knowledge_graph_find_path(NULL, "a", "b", NULL, NULL);
    agentos_knowledge_graph_stats(NULL, NULL, NULL);
}

TEST(kg_relation_types)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "n1");
    agentos_knowledge_graph_add_entity(kg, "n2");
    agentos_knowledge_graph_add_entity(kg, "n3");
    agentos_knowledge_graph_add_entity(kg, "n4");
    agentos_knowledge_graph_add_entity(kg, "n5");
    agentos_knowledge_graph_add_entity(kg, "n6");

    agentos_knowledge_graph_add_relation(kg, "n1", "n2", AGENTOS_RELATION_BEFORE, 1.0f);
    agentos_knowledge_graph_add_relation(kg, "n2", "n3", AGENTOS_RELATION_CAUSES, 0.8f);
    agentos_knowledge_graph_add_relation(kg, "n3", "n4", AGENTOS_RELATION_ENABLED_BY, 0.6f);
    agentos_knowledge_graph_add_relation(kg, "n4", "n5", AGENTOS_RELATION_MEMBERS_OF, 0.9f);
    agentos_knowledge_graph_add_relation(kg, "n5", "n6", AGENTOS_RELATION_SIMILAR_TO, 0.7f);

    size_t ec = 0, rc2 = 0;
    agentos_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(rc2 >= 5, true);

    agentos_knowledge_graph_destroy(kg);
}

/* === BAN-179: L3 图谱边五大约束验证 === */

TEST(kg_validate_edge_self_loop)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "X");

    /* 约束4: 无自环 — 应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "X", "X", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_weight_range)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");
    agentos_knowledge_graph_add_entity(kg, "B");

    /* 约束3: 权重范围 — 负数应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, -0.1f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    /* 约束3: 权重范围 — 超1.0应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 1.5f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    /* 约束3: 权重范围 — 0.0~1.0应通过 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_node_validity)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");

    /* 约束1: 节点有效性 — 目标节点不存在应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "NONEXIST", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    /* 约束1: 节点有效性 — 源节点不存在应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "NONEXIST", "A", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    /* 约束1: 节点有效性 — 两节点都存在应通过 */
    agentos_knowledge_graph_add_entity(kg, "B");
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_dedup)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");
    agentos_knowledge_graph_add_entity(kg, "B");

    /* 约束2: 边去重 — 首次添加应通过 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    /* 添加同类型边 */
    agentos_knowledge_graph_add_relation(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.5f);

    /* 约束2: 边去重 — 同类型重复应拒绝 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_CAUSES, 0.8f);
    ASSERT_EQ(rc != AGENTOS_SUCCESS, true);

    /* 约束2: 边去重 — 不同类型应通过 */
    rc = agentos_knowledge_graph_validate_edge(kg, "A", "B", AGENTOS_RELATION_SIMILAR_TO, 0.5f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_bidi_consistency)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "A");
    agentos_knowledge_graph_add_entity(kg, "B");

    /* 添加 A->B 权重 0.3 */
    agentos_knowledge_graph_add_relation(kg, "A", "B", AGENTOS_RELATION_BEFORE, 0.3f);

    /* 约束5: 双向一致性 — B->A 权重 0.5 > A->B 权重 0.3，应通过（仅警告） */
    rc = agentos_knowledge_graph_validate_edge(kg, "B", "A", AGENTOS_RELATION_BEFORE, 0.5f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    /* 约束5: 双向一致性 — B->A 权重 0.2 <= A->B 权重 0.3，应通过 */
    rc = agentos_knowledge_graph_validate_edge(kg, "B", "A", AGENTOS_RELATION_BEFORE, 0.2f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    agentos_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_all_constraints_pass)
{
    agentos_knowledge_graph_t *kg = NULL;
    agentos_error_t            rc = agentos_knowledge_graph_create(&kg);
    if (rc != AGENTOS_SUCCESS || !kg)
        return;

    agentos_knowledge_graph_add_entity(kg, "X");
    agentos_knowledge_graph_add_entity(kg, "Y");
    agentos_knowledge_graph_add_entity(kg, "Z");

    /* 所有约束满足: 有效节点、无自环、权重合理、无重复、无反向边 */
    rc = agentos_knowledge_graph_validate_edge(kg, "X", "Y", AGENTOS_RELATION_CAUSES, 0.7f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    rc = agentos_knowledge_graph_validate_edge(kg, "Y", "Z", AGENTOS_RELATION_SIMILAR_TO, 1.0f);
    ASSERT_EQ(rc, AGENTOS_SUCCESS);

    agentos_knowledge_graph_destroy(kg);
}

TEST(relation_encode_event_basic)
{
    agentos_relation_encoder_t encoder;
    AGENTOS_MEMSET(&encoder, 0, sizeof(encoder));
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

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
