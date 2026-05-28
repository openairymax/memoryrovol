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
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);
    agentos_bm25_index_destroy(idx);
}

TEST(bm25_create_zero_capacity)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(0);
    agentos_bm25_index_destroy(idx);
}

TEST(bm25_add_single_doc)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world", "test"};
    int         rc      = agentos_bm25_index_add_doc(idx, "doc1", terms, 3);
    ASSERT_EQ(rc, 0);

    size_t count = agentos_bm25_index_doc_count(idx);
    ASSERT_EQ(count, 1);

    agentos_bm25_index_destroy(idx);
}

TEST(bm25_add_multiple_docs)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    agentos_bm25_index_add_doc(idx, "doc1", terms1, 3);
    agentos_bm25_index_add_doc(idx, "doc2", terms2, 3);
    agentos_bm25_index_add_doc(idx, "doc3", terms3, 3);

    size_t count = agentos_bm25_index_doc_count(idx);
    ASSERT_EQ(count, 3);

    agentos_bm25_index_destroy(idx);
}

TEST(bm25_search_basic)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    agentos_bm25_index_add_doc(idx, "doc1", terms1, 3);
    agentos_bm25_index_add_doc(idx, "doc2", terms2, 3);
    agentos_bm25_index_add_doc(idx, "doc3", terms3, 3);

    const char *query[]      = {"learning"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentos_bm25_index_search(idx, query, 1, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count >= 2, true);

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    free(scores);

    agentos_bm25_index_destroy(idx);
}

TEST(bm25_search_no_match)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world"};
    agentos_bm25_index_add_doc(idx, "doc1", terms, 2);

    const char *query[]      = {"quantum", "physics"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentos_bm25_index_search(idx, query, 2, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count, 0);

    free(result_ids);
    free(scores);
    agentos_bm25_index_destroy(idx);
}

TEST(bm25_reset)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"test"};
    agentos_bm25_index_add_doc(idx, "doc1", terms, 1);
    ASSERT_EQ(agentos_bm25_index_doc_count(idx), 1);

    agentos_bm25_index_reset(idx);
    ASSERT_EQ(agentos_bm25_index_doc_count(idx), 0);

    agentos_bm25_index_destroy(idx);
}

TEST(bm25_null_params)
{
    agentos_bm25_index_destroy(NULL);

    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    int                   rc  = agentos_bm25_index_add_doc(NULL, "doc1", NULL, 0);
    ASSERT_NEQ(rc, 0);

    rc = agentos_bm25_index_add_doc(idx, NULL, NULL, 0);
    ASSERT_NEQ(rc, 0);

    agentos_bm25_index_destroy(idx);
}

TEST(feature_create_destroy)
{
    char                           *tmp_dir = make_temp_dir("mr_l2");
    agentos_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 128,
                                               .index_type      = AGENTOS_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentos_layer2_feature_t       *l2      = NULL;
    agentos_error_t                 rc      = agentos_layer2_feature_create(&config, &l2);
    if (rc == AGENTOS_SUCCESS && l2)
    {
        agentos_layer2_feature_destroy(l2);
    }
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_add_search)
{
    char                           *tmp_dir = make_temp_dir("mr_l2s");
    agentos_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTOS_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentos_layer2_feature_t       *l2      = NULL;
    agentos_error_t                 rc      = agentos_layer2_feature_create(&config, &l2);
    if (rc != AGENTOS_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentos_layer2_feature_add(l2, "mem1", "hello world test");
    agentos_layer2_feature_add(l2, "mem2", "machine learning algorithm");
    agentos_layer2_feature_add(l2, "mem3", "natural language processing");

    char **ids    = NULL;
    float *scores = NULL;
    size_t count  = 0;
    rc            = agentos_layer2_feature_search(l2, "learning", 2, &ids, &scores, &count);

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }
    free(scores);

    agentos_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_remove)
{
    char                           *tmp_dir = make_temp_dir("mr_l2r");
    agentos_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTOS_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentos_layer2_feature_t       *l2      = NULL;
    agentos_error_t                 rc      = agentos_layer2_feature_create(&config, &l2);
    if (rc != AGENTOS_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentos_layer2_feature_add(l2, "mem1", "test data");
    agentos_layer2_feature_remove(l2, "mem1");

    size_t count = 0;
    agentos_layer2_feature_stats(l2, &count);

    agentos_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_stats)
{
    char                           *tmp_dir = make_temp_dir("mr_l2st");
    agentos_layer2_feature_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AGENTOS_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    agentos_layer2_feature_t       *l2      = NULL;
    agentos_error_t                 rc      = agentos_layer2_feature_create(&config, &l2);
    if (rc != AGENTOS_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    agentos_layer2_feature_add(l2, "mem1", "data one");
    agentos_layer2_feature_add(l2, "mem2", "data two");

    size_t count = 0;
    agentos_layer2_feature_stats(l2, &count);
    ASSERT_EQ(count >= 2, true);

    agentos_layer2_feature_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_null_params)
{
    agentos_layer2_feature_destroy(NULL);
    agentos_layer2_feature_add(NULL, "id", "text");
    agentos_layer2_feature_remove(NULL, "id");
    agentos_layer2_feature_search(NULL, "q", 1, NULL, NULL, NULL);
    agentos_layer2_feature_stats(NULL, NULL);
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
