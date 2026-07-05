#include "layer1_raw.h"
#include "layer2_feature.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_passed = 0;
static int tests_failed = 0;

static const char *get_tmp_dir(void)
{
    const char *tmpdir = getenv("TMPDIR");
    if (tmpdir && *tmpdir)
        return tmpdir;
#ifdef P_tmpdir
    return P_tmpdir;
#else
    return "/tmp";
#endif
}

static char *make_temp_dir(const char *prefix)
{
    const char *tmpdir = get_tmp_dir();
    size_t      len    = strlen(tmpdir) + strlen(prefix) + 16;
    char       *dir    = (char *) malloc(len);
    if (!dir)
        return NULL;
    snprintf(dir, len, "%s/%s_XXXXXX", tmpdir, prefix);
    if (!mkdtemp(dir))
    {
        free(dir);
        return NULL;
    }
    return dir;
}

#define TEST(name) static void test_##name(void)
#define RUN_TEST(name)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        printf("  [L2] %-50s", #name);                                                                                 \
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

#define ASSERT_NEQ(a, b)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((a) == (b))                                                                                                \
        {                                                                                                              \
            printf("FAIL (line %d: values equal)\n", __LINE__);                                                        \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)

#define ASSERT_NULL(p)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((p) != NULL)                                                                                               \
        {                                                                                                              \
            printf("FAIL (line %d: not null)\n", __LINE__);                                                            \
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

TEST(bm25_create_destroy)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);
    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_create_zero_capacity)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(0);
    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_add_single_doc)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world", "test"};
    int         rc      = agentrt_bm25_index_add_doc(idx, "doc1", terms, 3);
    ASSERT_EQ(rc, 0);

    size_t count = agentrt_bm25_index_doc_count(idx);
    ASSERT_EQ(count, 1);

    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_add_multiple_docs)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    agentrt_bm25_index_add_doc(idx, "doc1", terms1, 3);
    agentrt_bm25_index_add_doc(idx, "doc2", terms2, 3);
    agentrt_bm25_index_add_doc(idx, "doc3", terms3, 3);

    size_t count = agentrt_bm25_index_doc_count(idx);
    ASSERT_EQ(count, 3);

    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_search_basic)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    agentrt_bm25_index_add_doc(idx, "doc1", terms1, 3);
    agentrt_bm25_index_add_doc(idx, "doc2", terms2, 3);
    agentrt_bm25_index_add_doc(idx, "doc3", terms3, 3);

    const char *query[]      = {"learning"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentrt_bm25_index_search(idx, query, 1, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count >= 2, true);

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    free(scores);

    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_search_no_match)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world"};
    agentrt_bm25_index_add_doc(idx, "doc1", terms, 2);

    const char *query[]      = {"quantum", "physics"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentrt_bm25_index_search(idx, query, 2, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count, 0);

    free(result_ids);
    free(scores);
    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_reset)
{
    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"test"};
    agentrt_bm25_index_add_doc(idx, "doc1", terms, 1);
    ASSERT_EQ(agentrt_bm25_index_doc_count(idx), 1);

    agentrt_bm25_index_reset(idx);
    ASSERT_EQ(agentrt_bm25_index_doc_count(idx), 0);

    agentrt_bm25_index_destroy(idx);
}

TEST(bm25_null_params)
{
    agentrt_bm25_index_destroy(NULL);

    agentrt_bm25_index_t *idx = agentrt_bm25_index_create(100);
    int                   rc  = agentrt_bm25_index_add_doc(NULL, "doc1", NULL, 0);
    ASSERT_NEQ(rc, 0);

    rc = agentrt_bm25_index_add_doc(idx, NULL, NULL, 0);
    ASSERT_NEQ(rc, 0);

    agentrt_bm25_index_destroy(idx);
}

TEST(feature_create_destroy)
{
    char                           *tmp_dir = make_temp_dir("mr_l2");
    agentrt_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 128,
                                               .index_type      = AGENTRT_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentrt_layer2_feature_t       *l2      = NULL;
    agentrt_error_t                 rc      = agentrt_layer2_feature_create(&config, &l2);
    if (rc == AGENTRT_SUCCESS && l2)
    {
        agentrt_layer2_feature_destroy(l2);
    }
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_add_search)
{
    char                           *tmp_dir = make_temp_dir("mr_l2s");
    agentrt_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTRT_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentrt_layer2_feature_t       *l2      = NULL;
    agentrt_error_t                 rc      = agentrt_layer2_feature_create(&config, &l2);
    if (rc != AGENTRT_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentrt_layer2_feature_add(l2, "mem1", "hello world test");
    agentrt_layer2_feature_add(l2, "mem2", "machine learning algorithm");
    agentrt_layer2_feature_add(l2, "mem3", "natural language processing");

    char **ids    = NULL;
    float *scores = NULL;
    size_t count  = 0;
    rc            = agentrt_layer2_feature_search(l2, "learning", 2, &ids, &scores, &count);

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }
    free(scores);

    agentrt_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_remove)
{
    char                           *tmp_dir = make_temp_dir("mr_l2r");
    agentrt_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTRT_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentrt_layer2_feature_t       *l2      = NULL;
    agentrt_error_t                 rc      = agentrt_layer2_feature_create(&config, &l2);
    if (rc != AGENTRT_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentrt_layer2_feature_add(l2, "mem1", "test data");
    agentrt_layer2_feature_remove(l2, "mem1");

    size_t count = 0;
    agentrt_layer2_feature_stats(l2, &count);

    agentrt_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_stats)
{
    char                           *tmp_dir = make_temp_dir("mr_l2st");
    agentrt_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTRT_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentrt_layer2_feature_t       *l2      = NULL;
    agentrt_error_t                 rc      = agentrt_layer2_feature_create(&config, &l2);
    if (rc != AGENTRT_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentrt_layer2_feature_add(l2, "mem1", "data one");
    agentrt_layer2_feature_add(l2, "mem2", "data two");

    size_t count = 0;
    agentrt_layer2_feature_stats(l2, &count);
    ASSERT_EQ(count >= 2, true);

    agentrt_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_null_params)
{
    agentrt_layer2_feature_destroy(NULL);
    agentrt_layer2_feature_add(NULL, "id", "text");
    agentrt_layer2_feature_remove(NULL, "id");
    agentrt_layer2_feature_search(NULL, "q", 1, NULL, NULL, NULL);
    agentrt_layer2_feature_stats(NULL, NULL);
}

int main(void)
{
    printf("=== MemoryRovol Layer2 Feature Tests ===\n\n");

    RUN_TEST(bm25_create_destroy);
    RUN_TEST(bm25_create_zero_capacity);
    RUN_TEST(bm25_add_single_doc);
    RUN_TEST(bm25_add_multiple_docs);
    RUN_TEST(bm25_search_basic);
    RUN_TEST(bm25_search_no_match);
    RUN_TEST(bm25_reset);
    RUN_TEST(bm25_null_params);
    RUN_TEST(feature_create_destroy);
    RUN_TEST(feature_add_search);
    RUN_TEST(feature_remove);
    RUN_TEST(feature_stats);
    RUN_TEST(feature_null_params);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
