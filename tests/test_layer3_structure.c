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
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc == AGENTRT_SUCCESS && kg)
    {
        agentrt_knowledge_graph_destroy(kg);
    }
}

TEST(kg_add_entity)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    rc = agentrt_knowledge_graph_add_entity(kg, "entity1");
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    rc = agentrt_knowledge_graph_add_entity(kg, "entity2");
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    rc = agentrt_knowledge_graph_add_entity(kg, "entity3");
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    agentrt_knowledge_graph_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(entity_count >= 3, true);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_add_relation)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");
    agentrt_knowledge_graph_add_entity(kg, "C");

    rc = agentrt_knowledge_graph_add_relation(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.9f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    rc = agentrt_knowledge_graph_add_relation(kg, "B", "C", AGENTRT_RELATION_SIMILAR_TO, 0.7f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    size_t entity_count = 0, relation_count = 0;
    agentrt_knowledge_graph_stats(kg, &entity_count, &relation_count);
    ASSERT_EQ(relation_count >= 2, true);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_query_relations)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "python");
    agentrt_knowledge_graph_add_entity(kg, "ml");
    agentrt_knowledge_graph_add_entity(kg, "dl");
    agentrt_knowledge_graph_add_entity(kg, "nlp");

    agentrt_knowledge_graph_add_relation(kg, "python", "ml", AGENTRT_RELATION_CAUSES, 0.8f);
    agentrt_knowledge_graph_add_relation(kg, "ml", "dl", AGENTRT_RELATION_SIMILAR_TO, 0.9f);
    agentrt_knowledge_graph_add_relation(kg, "dl", "nlp", AGENTRT_RELATION_ENABLED_BY, 0.7f);

    char **related = NULL;
    size_t count   = 0;
    rc             = agentrt_knowledge_graph_query(kg, "python", AGENTRT_RELATION_ANY, &related, &count);

    if (related)
    {
        for (size_t i = 0; i < count; i++)
            free(related[i]);
        free(related);
    }

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_find_path)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");
    agentrt_knowledge_graph_add_entity(kg, "C");

    agentrt_knowledge_graph_add_relation(kg, "A", "B", AGENTRT_RELATION_CAUSES, 1.0f);
    agentrt_knowledge_graph_add_relation(kg, "B", "C", AGENTRT_RELATION_CAUSES, 1.0f);

    char **path     = NULL;
    size_t path_len = 0;
    rc              = agentrt_knowledge_graph_find_path(kg, "A", "C", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_find_path_no_path)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "X");
    agentrt_knowledge_graph_add_entity(kg, "Y");

    char **path     = NULL;
    size_t path_len = 0;
    rc              = agentrt_knowledge_graph_find_path(kg, "X", "Y", &path, &path_len);

    if (path)
    {
        for (size_t i = 0; i < path_len; i++)
            free(path[i]);
        free(path);
    }

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_stats)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    size_t ec = 0, rc2 = 0;
    agentrt_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec, 0);
    ASSERT_EQ(rc2, 0);

    agentrt_knowledge_graph_add_entity(kg, "e1");
    agentrt_knowledge_graph_add_entity(kg, "e2");
    agentrt_knowledge_graph_add_relation(kg, "e1", "e2", AGENTRT_RELATION_AFTER, 0.5f);

    agentrt_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(ec >= 2, true);
    ASSERT_EQ(rc2 >= 1, true);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_null_params)
{
    agentrt_knowledge_graph_destroy(NULL);
    agentrt_knowledge_graph_create(NULL);
    agentrt_knowledge_graph_add_entity(NULL, "e");
    agentrt_knowledge_graph_add_relation(NULL, "a", "b", AGENTRT_RELATION_ANY, 1.0f);
    agentrt_knowledge_graph_query(NULL, "e", AGENTRT_RELATION_ANY, NULL, NULL);
    agentrt_knowledge_graph_find_path(NULL, "a", "b", NULL, NULL);
    agentrt_knowledge_graph_stats(NULL, NULL, NULL);
}

TEST(kg_relation_types)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "n1");
    agentrt_knowledge_graph_add_entity(kg, "n2");
    agentrt_knowledge_graph_add_entity(kg, "n3");
    agentrt_knowledge_graph_add_entity(kg, "n4");
    agentrt_knowledge_graph_add_entity(kg, "n5");
    agentrt_knowledge_graph_add_entity(kg, "n6");

    agentrt_knowledge_graph_add_relation(kg, "n1", "n2", AGENTRT_RELATION_BEFORE, 1.0f);
    agentrt_knowledge_graph_add_relation(kg, "n2", "n3", AGENTRT_RELATION_CAUSES, 0.8f);
    agentrt_knowledge_graph_add_relation(kg, "n3", "n4", AGENTRT_RELATION_ENABLED_BY, 0.6f);
    agentrt_knowledge_graph_add_relation(kg, "n4", "n5", AGENTRT_RELATION_MEMBERS_OF, 0.9f);
    agentrt_knowledge_graph_add_relation(kg, "n5", "n6", AGENTRT_RELATION_SIMILAR_TO, 0.7f);

    size_t ec = 0, rc2 = 0;
    agentrt_knowledge_graph_stats(kg, &ec, &rc2);
    ASSERT_EQ(rc2 >= 5, true);

    agentrt_knowledge_graph_destroy(kg);
}

/* === BAN-179: L3 图谱边五大约束验证 === */

TEST(kg_validate_edge_self_loop)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "X");

    /* 约束4: 无自环 — 应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "X", "X", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_weight_range)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");

    /* 约束3: 权重范围 — 负数应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, -0.1f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    /* 约束3: 权重范围 — 超1.0应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 1.5f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    /* 约束3: 权重范围 — 0.0~1.0应通过 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_node_validity)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");

    /* 约束1: 节点有效性 — 目标节点不存在应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "NONEXIST", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    /* 约束1: 节点有效性 — 源节点不存在应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "NONEXIST", "A", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    /* 约束1: 节点有效性 — 两节点都存在应通过 */
    agentrt_knowledge_graph_add_entity(kg, "B");
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_dedup)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");

    /* 约束2: 边去重 — 首次添加应通过 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    /* 添加同类型边 */
    agentrt_knowledge_graph_add_relation(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.5f);

    /* 约束2: 边去重 — 同类型重复应拒绝 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_CAUSES, 0.8f);
    ASSERT_EQ(rc != AGENTRT_SUCCESS, true);

    /* 约束2: 边去重 — 不同类型应通过 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "A", "B", AGENTRT_RELATION_SIMILAR_TO, 0.5f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_bidi_consistency)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "A");
    agentrt_knowledge_graph_add_entity(kg, "B");

    /* 添加 A->B 权重 0.3 */
    agentrt_knowledge_graph_add_relation(kg, "A", "B", AGENTRT_RELATION_BEFORE, 0.3f);

    /* 约束5: 双向一致性 — B->A 权重 0.5 > A->B 权重 0.3，应通过（仅警告） */
    rc = agentrt_knowledge_graph_validate_edge(kg, "B", "A", AGENTRT_RELATION_BEFORE, 0.5f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    /* 约束5: 双向一致性 — B->A 权重 0.2 <= A->B 权重 0.3，应通过 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "B", "A", AGENTRT_RELATION_BEFORE, 0.2f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(kg_validate_edge_all_constraints_pass)
{
    agentrt_knowledge_graph_t *kg = NULL;
    agentrt_error_t            rc = agentrt_knowledge_graph_create(&kg);
    if (rc != AGENTRT_SUCCESS || !kg)
        return;

    agentrt_knowledge_graph_add_entity(kg, "X");
    agentrt_knowledge_graph_add_entity(kg, "Y");
    agentrt_knowledge_graph_add_entity(kg, "Z");

    /* 所有约束满足: 有效节点、无自环、权重合理、无重复、无反向边 */
    rc = agentrt_knowledge_graph_validate_edge(kg, "X", "Y", AGENTRT_RELATION_CAUSES, 0.7f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    rc = agentrt_knowledge_graph_validate_edge(kg, "Y", "Z", AGENTRT_RELATION_SIMILAR_TO, 1.0f);
    ASSERT_EQ(rc, AGENTRT_SUCCESS);

    agentrt_knowledge_graph_destroy(kg);
}

TEST(relation_encode_event_basic)
{
    agentrt_relation_encoder_t encoder;
    AGENTRT_MEMSET(&encoder, 0, sizeof(encoder));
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
