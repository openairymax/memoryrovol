/**
 * @file test_vector_store.c
 * @brief MemoryRovol 向量存储单元测试
 *
 * 覆盖: vector_store_create/destroy, put/get/delete/list_ids,
 *       边界条件(NULL参数), 向量读写一致性, 删除验证, 空存储操作
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "vector_store.h"
#include "memory_compat.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TEST_ASSERT(cond, msg)                                                                                         \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                                           \
            return -1;                                                                                                 \
        }                                                                                                              \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        int _ret = func();                                                                                             \
        if (_ret == 0)                                                                                                 \
        {                                                                                                              \
            g_tests_passed++;                                                                                          \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            g_tests_failed++;                                                                                          \
        }                                                                                                              \
    } while (0)

#define TEST_DIM 8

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

static char *make_temp_db_path(void)
{
    const char *tmpdir = get_tmp_dir();
    size_t      len    = strlen(tmpdir) + 32;
    char       *path   = (char *) malloc(len);
    if (!path)
        return NULL;
    snprintf(path, len, "%s/mr_test_vs_XXXXXX", tmpdir);
    int fd = mkstemp(path);
    if (fd < 0)
    {
        free(path);
        return NULL;
    }
    close(fd);
    remove(path);
    return path;
}

static agentrt_vector_store_t *create_test_store(char **out_db_path)
{
    agentrt_vector_store_config_t config;
    AGENTRT_MEMSET(&config, 0, sizeof(config));
    char *db_path = make_temp_db_path();
    if (!db_path)
        return NULL;
    config.db_path   = db_path;
    config.dimension = TEST_DIM;

    agentrt_vector_store_t *store = NULL;
    agentrt_error_t         rc    = agentrt_vector_store_create(&config, &store);
    free(db_path);
    if (rc != AGENTRT_SUCCESS)
        return NULL;
    if (out_db_path)
        *out_db_path = NULL;
    return store;
}

int test_vs_create_destroy(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL after create");
    agentrt_vector_store_destroy(store);
    TEST_PASS("vs_create_destroy");
    return 0;
}

int test_vs_create_null_config(void)
{
    agentrt_vector_store_t *store = NULL;
    agentrt_error_t         rc    = agentrt_vector_store_create(NULL, &store);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "create with NULL config should fail");
    TEST_PASS("vs_create_null_config");
    return 0;
}

int test_vs_create_null_output(void)
{
    agentrt_vector_store_config_t config  = {0};
    char                         *db_path = make_temp_db_path();
    if (!db_path)
        return -1;
    config.db_path     = db_path;
    config.dimension   = TEST_DIM;
    agentrt_error_t rc = agentrt_vector_store_create(&config, NULL);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "create with NULL output should fail");
    free(db_path);
    TEST_PASS("vs_create_null_output");
    return 0;
}

int test_vs_destroy_null(void)
{
    agentrt_vector_store_destroy(NULL);
    TEST_PASS("vs_destroy_null");
    return 0;
}

int test_vs_put_get_basic(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float           input_vec[TEST_DIM] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f};
    agentrt_error_t rc                  = agentrt_vector_store_put(store, "test_id_1", input_vec, TEST_DIM);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "put should succeed");

    float *output_vec = NULL;
    size_t output_dim = 0;
    rc                = agentrt_vector_store_get(store, "test_id_1", &output_vec, &output_dim);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "get should succeed");
    TEST_ASSERT(output_vec != NULL, "output vector should not be NULL");
    TEST_ASSERT(output_dim == TEST_DIM, "output dimension should match input");

    if (output_vec && output_dim == TEST_DIM)
    {
        float max_diff = 0.0f;
        for (size_t i = 0; i < TEST_DIM; i++)
        {
            float diff = fabsf(output_vec[i] - input_vec[i]);
            if (diff > max_diff)
                max_diff = diff;
        }
        TEST_ASSERT(max_diff < 1e-5f, "vector values should match within tolerance");
    }

    free(output_vec);
    agentrt_vector_store_destroy(store);
    TEST_PASS("vs_put_get_basic");
    return 0;
}

int test_vs_get_nonexistent(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float          *output_vec = NULL;
    size_t          output_dim = 0;
    agentrt_error_t rc         = agentrt_vector_store_get(store, "nonexistent_id", &output_vec, &output_dim);
    TEST_ASSERT(rc == AGENTRT_ENOENT, "get nonexistent should return ENOENT");

    agentrt_vector_store_destroy(store);
    TEST_PASS("vs_get_nonexistent");
    return 0;
}

int test_vs_put_null_params(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float           vec[TEST_DIM] = {0};
    agentrt_error_t rc            = agentrt_vector_store_put(NULL, "id1", vec, TEST_DIM);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "put with NULL store should fail");

    rc = agentrt_vector_store_put(store, NULL, vec, TEST_DIM);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "put with NULL id should fail");

    rc = agentrt_vector_store_put(store, "id1", NULL, TEST_DIM);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "put with NULL vector should fail");

    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_put_null_params");
    return 0;
}

int test_vs_delete_basic(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float           vec[TEST_DIM] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};
    agentrt_error_t rc            = agentrt_vector_store_put(store, "del_test", vec, TEST_DIM);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "put should succeed");

    rc = agentrt_vector_store_delete(store, "del_test");
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "delete should succeed");

    float *output_vec = NULL;
    size_t output_dim = 0;
    rc                = agentrt_vector_store_get(store, "del_test", &output_vec, &output_dim);
    TEST_ASSERT(rc == AGENTRT_ENOENT, "get after delete should return ENOENT");

    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_delete_basic");
    return 0;
}

int test_vs_delete_nonexistent(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    agentrt_error_t rc = agentrt_vector_store_delete(store, "nonexistent");
    TEST_ASSERT(rc == AGENTRT_ENOENT || rc == AGENTRT_SUCCESS, "delete nonexistent should return ENOENT or SUCCESS");

    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_delete_nonexistent");
    return 0;
}

int test_vs_list_ids_empty(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    char          **ids   = NULL;
    size_t          count = 0;
    agentrt_error_t rc    = agentrt_vector_store_list_ids(store, &ids, &count);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "list_ids on empty store should succeed");
    TEST_ASSERT(count == 0, "empty store should have 0 ids");

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }

    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_list_ids_empty");
    return 0;
}

int test_vs_list_ids_after_puts(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float       vec[TEST_DIM] = {0};
    const char *test_ids[]    = {"id_alpha", "id_beta", "id_gamma"};
    for (int i = 0; i < 3; i++)
    {
        for (size_t d = 0; d < TEST_DIM; d++)
            vec[d] = (float) (i * TEST_DIM + d);
        agentrt_error_t rc = agentrt_vector_store_put(store, test_ids[i], vec, TEST_DIM);
        TEST_ASSERT(rc == AGENTRT_SUCCESS, "put should succeed");
    }

    char          **ids   = NULL;
    size_t          count = 0;
    agentrt_error_t rc    = agentrt_vector_store_list_ids(store, &ids, &count);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "list_ids should succeed");
    TEST_ASSERT(count == 3, "should have 3 ids after 3 puts");

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }

    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_list_ids_after_puts");
    return 0;
}

int test_vs_put_overwrite(void)
{
    agentrt_vector_store_t *store = create_test_store(NULL);
    TEST_ASSERT(store != NULL, "store should not be NULL");

    float vec1[TEST_DIM] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    float vec2[TEST_DIM] = {0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    agentrt_error_t rc = agentrt_vector_store_put(store, "overwrite_id", vec1, TEST_DIM);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "first put should succeed");

    rc = agentrt_vector_store_put(store, "overwrite_id", vec2, TEST_DIM);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "overwrite put should succeed");

    float *output_vec = NULL;
    size_t output_dim = 0;
    rc                = agentrt_vector_store_get(store, "overwrite_id", &output_vec, &output_dim);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "get after overwrite should succeed");

    if (output_vec && output_dim == TEST_DIM)
    {
        TEST_ASSERT(fabsf(output_vec[0] - 0.0f) < 1e-5f, "first element should be 0.0 after overwrite");
        TEST_ASSERT(fabsf(output_vec[1] - 1.0f) < 1e-5f, "second element should be 1.0 after overwrite");
    }

    free(output_vec);
    agentrt_vector_store_destroy(store);

    TEST_PASS("vs_put_overwrite");
    return 0;
}

int main(void)
{
    printf("=== MemoryRovol Vector Store Tests ===\n\n");

    RUN_TEST(test_vs_create_destroy);
    RUN_TEST(test_vs_create_null_config);
    RUN_TEST(test_vs_create_null_output);
    RUN_TEST(test_vs_destroy_null);
    RUN_TEST(test_vs_put_get_basic);
    RUN_TEST(test_vs_get_nonexistent);
    RUN_TEST(test_vs_put_null_params);
    RUN_TEST(test_vs_delete_basic);
    RUN_TEST(test_vs_delete_nonexistent);
    RUN_TEST(test_vs_list_ids_empty);
    RUN_TEST(test_vs_list_ids_after_puts);
    RUN_TEST(test_vs_put_overwrite);

    printf("\n=== Results: %d passed, %d failed ===\n", g_tests_passed, g_tests_failed);

    return g_tests_failed > 0 ? 1 : 0;
}
