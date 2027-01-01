#include "layer1_raw.h"
#include "layer2_feature.h"
#include "layer2_feature/embedder_internal.h"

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
#define RUN_TEST(name)                                                                                              \
    do                                                                                                              \
    {                                                                                                               \
        int _failed_before = tests_failed;                                                                          \
        printf("  [L2] %-50s", #name);                                                                              \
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
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);
    airy_mr_bm25_destroy(idx);
}

TEST(bm25_create_zero_capacity)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(0);
    airy_mr_bm25_destroy(idx);
}

TEST(bm25_add_single_doc)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world", "test"};
    int         rc      = airy_mr_bm25_add_doc(idx, "doc1", terms, 3);
    ASSERT_EQ(rc, 0);

    size_t count = airy_mr_bm25_doc_count(idx);
    ASSERT_EQ(count, 1);

    airy_mr_bm25_destroy(idx);
}

TEST(bm25_add_multiple_docs)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    airy_mr_bm25_add_doc(idx, "doc1", terms1, 3);
    airy_mr_bm25_add_doc(idx, "doc2", terms2, 3);
    airy_mr_bm25_add_doc(idx, "doc3", terms3, 3);

    size_t count = airy_mr_bm25_doc_count(idx);
    ASSERT_EQ(count, 3);

    airy_mr_bm25_destroy(idx);
}

TEST(bm25_search_basic)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms1[] = {"machine", "learning", "algorithm"};
    const char *terms2[] = {"deep", "learning", "neural"};
    const char *terms3[] = {"natural", "language", "processing"};

    airy_mr_bm25_add_doc(idx, "doc1", terms1, 3);
    airy_mr_bm25_add_doc(idx, "doc2", terms2, 3);
    airy_mr_bm25_add_doc(idx, "doc3", terms3, 3);

    const char *query[]      = {"learning"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = airy_mr_bm25_search(idx, query, 1, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count >= 2, true);

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    free(scores);

    airy_mr_bm25_destroy(idx);
}

TEST(bm25_search_no_match)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"hello", "world"};
    airy_mr_bm25_add_doc(idx, "doc1", terms, 2);

    const char *query[]      = {"quantum", "physics"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = airy_mr_bm25_search(idx, query, 2, 10, &result_ids, &scores, &result_count);
    ASSERT_EQ(rc, 0);
    ASSERT_EQ(result_count, 0);

    free(result_ids);
    free(scores);
    airy_mr_bm25_destroy(idx);
}

TEST(bm25_reset)
{
    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    ASSERT_NOT_NULL(idx);

    const char *terms[] = {"test"};
    airy_mr_bm25_add_doc(idx, "doc1", terms, 1);
    ASSERT_EQ(airy_mr_bm25_doc_count(idx), 1);

    airy_mr_bm25_reset(idx);
    ASSERT_EQ(airy_mr_bm25_doc_count(idx), 0);

    airy_mr_bm25_destroy(idx);
}

TEST(bm25_null_params)
{
    airy_mr_bm25_destroy(NULL);

    airy_mr_bm25_t *idx = airy_mr_bm25_create(100);
    int                   rc  = airy_mr_bm25_add_doc(NULL, "doc1", NULL, 0);
    ASSERT_NEQ(rc, 0);

    rc = airy_mr_bm25_add_doc(idx, NULL, NULL, 0);
    ASSERT_NEQ(rc, 0);

    airy_mr_bm25_destroy(idx);
}

TEST(feature_create_destroy)
{
    char                           *tmp_dir = make_temp_dir("mr_l2");
    airy_mr_l2_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 128,
                                               .index_type      = AIRY_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    airy_mr_l2_t       *l2      = NULL;
    airy_err_t                 rc      = airy_mr_l2_create(&config, &l2);
    if (rc == AIRY_SUCCESS && l2)
    {
        airy_mr_l2_destroy(l2);
    }
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_add_search)
{
    char                           *tmp_dir = make_temp_dir("mr_l2s");
    airy_mr_l2_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AIRY_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    airy_mr_l2_t       *l2      = NULL;
    airy_err_t                 rc      = airy_mr_l2_create(&config, &l2);
    if (rc != AIRY_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    airy_mr_l2_add(l2, "mem1", "hello world test");
    airy_mr_l2_add(l2, "mem2", "machine learning algorithm");
    airy_mr_l2_add(l2, "mem3", "natural language processing");

    char **ids    = NULL;
    float *scores = NULL;
    size_t count  = 0;
    rc            = airy_mr_l2_search(l2, "learning", 2, &ids, &scores, &count);

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }
    free(scores);

    airy_mr_l2_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_remove)
{
    char                           *tmp_dir = make_temp_dir("mr_l2r");
    airy_mr_l2_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AIRY_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    airy_mr_l2_t       *l2      = NULL;
    airy_err_t                 rc      = airy_mr_l2_create(&config, &l2);
    if (rc != AIRY_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    airy_mr_l2_add(l2, "mem1", "test data");
    airy_mr_l2_remove(l2, "mem1");

    size_t count = 0;
    airy_mr_l2_stats(l2, &count);

    airy_mr_l2_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_stats)
{
    char                           *tmp_dir = make_temp_dir("mr_l2st");
    airy_mr_l2_config_t config  = {.index_path      = tmp_dir,
                                               .embedding_model = "default",
                                               .dimension       = 64,
                                               .index_type      = AIRY_INDEX_FLAT,
                                               .hnsw_m          = 16,
                                               .ivf_nlist       = 10};
    airy_mr_l2_t       *l2      = NULL;
    airy_err_t                 rc      = airy_mr_l2_create(&config, &l2);
    if (rc != AIRY_SUCCESS || !l2)
    {
        rmdir(tmp_dir);
        free(tmp_dir);
        return;
    }

    airy_mr_l2_add(l2, "mem1", "data one");
    airy_mr_l2_add(l2, "mem2", "data two");

    size_t count = 0;
    airy_mr_l2_stats(l2, &count);
    ASSERT_EQ(count >= 2, true);

    airy_mr_l2_destroy(l2);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_index_persist)
{
    char *tmp_dir = make_temp_dir("mr_l2p");
    ASSERT_NOT_NULL(tmp_dir);
    airy_mr_l2_config_t config = {.index_path = tmp_dir,
                                  .embedding_model = "default",
                                  .dimension = 32,
                                  .index_type = AIRY_INDEX_HNSW,
                                  .hnsw_m = 8,
                                  .ivf_nlist = 10};
    airy_mr_l2_t *l2 = NULL;
    airy_err_t rc = airy_mr_l2_create(&config, &l2);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(l2);
    ASSERT_EQ(airy_mr_l2_add(l2, "mem1", "alpha beta gamma"), AIRY_SUCCESS);
    ASSERT_EQ(airy_mr_l2_add(l2, "mem2", "delta epsilon zeta"), AIRY_SUCCESS);
    airy_mr_l2_destroy(l2);

    l2 = NULL;
    rc = airy_mr_l2_create(&config, &l2);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_NOT_NULL(l2);
    size_t count = 0;
    ASSERT_EQ(airy_mr_l2_stats(l2, &count), AIRY_SUCCESS);
    ASSERT_EQ(count, 2);
    char **ids = NULL;
    float *scores = NULL;
    size_t found = 0;
    rc = airy_mr_l2_search(l2, "alpha beta", 1, &ids, &scores, &found);
    ASSERT_EQ(rc, AIRY_SUCCESS);
    ASSERT_EQ(found >= 1, true);
    if (ids) {
        for (size_t i = 0; i < found; i++)
            free(ids[i]);
        free(ids);
    }
    free(scores);
    airy_mr_l2_destroy(l2);
    char path[512];
    snprintf(path, sizeof(path), "%s/hnsw.idx", tmp_dir);
    remove(path);
    rmdir(tmp_dir);
    free(tmp_dir);
}

TEST(feature_null_params)
{
    airy_mr_l2_destroy(NULL);
    airy_mr_l2_add(NULL, "id", "text");
    airy_mr_l2_remove(NULL, "id");
    airy_mr_l2_search(NULL, "q", 1, NULL, NULL, NULL);
    airy_mr_l2_stats(NULL, NULL);
}

TEST(embedder_body_exact_len)
{
    const char *esc = "a\"b\\c";
    const char *fmt1 = "{\"input\":\"%s\",\"model\":\"text-embedding-ada-002\"}";
    const char *fmt2 = "{\"input\":\"%s\",\"model\":\"embedding\"}";
    char *body = l2e_build_body(fmt1, esc);
    ASSERT_EQ(body != NULL, 1);
    ASSERT_EQ(strlen(body), strlen(fmt1) - 2 + strlen(esc));
    ASSERT_EQ(strstr(body, esc) != NULL, 1);
    free(body);
    body = l2e_build_body(fmt2, esc);
    ASSERT_EQ(body != NULL, 1);
    ASSERT_EQ(strlen(body), strlen(fmt2) - 2 + strlen(esc));
    free(body);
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
    RUN_TEST(feature_index_persist);
    RUN_TEST(feature_null_params);
    RUN_TEST(embedder_body_exact_len);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
