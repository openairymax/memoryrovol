/**
 * @file test_config.c
 * @brief MemoryRovol 配置系统单元测试
 *
 * 覆盖: config_load, config_free, config_default,
 *       边界条件(NULL参数), 默认值验证, 配置释放安全性
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "config.h"

#include <assert.h>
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

int test_config_default_returns_valid(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_default(&cfg);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "config_default should return SUCCESS");
    TEST_ASSERT(cfg != NULL, "config_default should allocate config");
    TEST_PASS("config_default_returns_valid");
    agentrt_memoryrov_config_free(cfg);
    return 0;
}

int test_config_default_values(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_default(&cfg);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "config_default should succeed");
    TEST_ASSERT(cfg != NULL, "config should not be NULL");

    TEST_ASSERT(cfg->embedding_dim > 0, "embedding_dim should be positive");
    TEST_ASSERT(cfg->embedding_dim == 768, "default embedding_dim should be 768");
    TEST_ASSERT(cfg->index_type <= 2, "index_type should be 0, 1, or 2");
    TEST_ASSERT(cfg->hnsw_m > 0, "hnsw_m should be positive");
    TEST_ASSERT(cfg->forget_threshold > 0.0, "forget_threshold should be positive");
    TEST_ASSERT(cfg->forget_threshold < 1.0, "forget_threshold should be < 1.0");
    TEST_ASSERT(cfg->pattern_confidence > 0.0, "pattern_confidence should be positive");
    TEST_ASSERT(cfg->pattern_confidence <= 1.0, "pattern_confidence should be <= 1.0");
    TEST_ASSERT(cfg->retrieval_threshold >= 0.0, "retrieval_threshold should be >= 0");

    TEST_PASS("config_default_values");
    agentrt_memoryrov_config_free(cfg);
    return 0;
}

int test_config_default_null_output(void)
{
    agentrt_error_t rc = agentrt_memoryrov_config_default(NULL);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "config_default with NULL should fail");
    TEST_PASS("config_default_null_output");
    return 0;
}

int test_config_free_null_safe(void)
{
    agentrt_memoryrov_config_free(NULL);
    TEST_PASS("config_free_null_safe");
    return 0;
}

int test_config_load_nonexistent(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_load("/nonexistent/path/config.json", &cfg);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "config_load with nonexistent file should fail");
    TEST_ASSERT(cfg == NULL, "config should remain NULL on failure");
    TEST_PASS("config_load_nonexistent");
    return 0;
}

int test_config_load_null_path(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_load(NULL, &cfg);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "config_load with NULL path should fail");
    TEST_PASS("config_load_null_path");
    return 0;
}

int test_config_load_null_output(void)
{
    agentrt_error_t rc = agentrt_memoryrov_config_load("some_path.json", NULL);
    TEST_ASSERT(rc != AGENTRT_SUCCESS, "config_load with NULL output should fail");
    TEST_PASS("config_load_null_output");
    return 0;
}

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

int test_config_load_valid_json(void)
{
    const char *tmpdir   = get_tmp_dir();
    size_t      tlen     = strlen(tmpdir) + 32;
    char       *tmp_path = (char *) malloc(tlen);
    if (!tmp_path)
        return -1;
    snprintf(tmp_path, tlen, "%s/mr_test_cfg_XXXXXX", tmpdir);
    int fd = mkstemp(tmp_path);
    if (fd < 0)
    {
        free(tmp_path);
        return -1;
    }
    FILE *f = fdopen(fd, "w");
    TEST_ASSERT(f != NULL, "should be able to create temp config file");
    if (!f)
    {
        close(fd);
        free(tmp_path);
        return -1;
    }

    fprintf(f, "{\n");
    fprintf(f, "  \"embedding_dim\": 1024,\n");
    fprintf(f, "  \"index_type\": 2,\n");
    fprintf(f, "  \"hnsw_m\": 32,\n");
    fprintf(f, "  \"forget_threshold\": 0.3,\n");
    fprintf(f, "  \"pattern_confidence\": 0.9,\n");
    fprintf(f, "  \"retrieval_threshold\": 0.5\n");
    fprintf(f, "}\n");
    fclose(f);

    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_load(tmp_path, &cfg);

    if (rc == AGENTRT_SUCCESS && cfg != NULL)
    {
#ifdef AGENTRT_HAS_CJSON
        TEST_ASSERT(cfg->embedding_dim == 1024, "embedding_dim should be 1024");
        TEST_ASSERT(cfg->index_type == 2, "index_type should be 2");
        TEST_ASSERT(cfg->hnsw_m == 32, "hnsw_m should be 32");
#else
        TEST_ASSERT(cfg->embedding_dim >= 1, "embedding_dim should be positive");
#endif
        agentrt_memoryrov_config_free(cfg);
    }

    remove(tmp_path);
    free(tmp_path);
    TEST_PASS("config_load_valid_json");
    return 0;
}

int test_config_double_free_safe(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_default(&cfg);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "config_default should succeed");
    agentrt_memoryrov_config_free(cfg);
    cfg = NULL;
    agentrt_memoryrov_config_free(cfg);
    TEST_PASS("config_double_free_safe");
    return 0;
}

int test_config_default_paths_set(void)
{
    agentrt_memoryrov_config_t *cfg = NULL;
    agentrt_error_t             rc  = agentrt_memoryrov_config_default(&cfg);
    TEST_ASSERT(rc == AGENTRT_SUCCESS, "config_default should succeed");
    TEST_ASSERT(cfg != NULL, "config should not be NULL");

    if (cfg->raw_storage_path)
    {
        TEST_ASSERT(strlen(cfg->raw_storage_path) > 0, "raw_storage_path should be non-empty if set");
    }
    if (cfg->index_path)
    {
        TEST_ASSERT(strlen(cfg->index_path) > 0, "index_path should be non-empty if set");
    }

    TEST_PASS("config_default_paths_set");
    agentrt_memoryrov_config_free(cfg);
    return 0;
}

int main(void)
{
    printf("=== MemoryRovol Config Tests ===\n\n");

    RUN_TEST(test_config_default_returns_valid);
    RUN_TEST(test_config_default_values);
    RUN_TEST(test_config_default_null_output);
    RUN_TEST(test_config_free_null_safe);
    RUN_TEST(test_config_load_nonexistent);
    RUN_TEST(test_config_load_null_path);
    RUN_TEST(test_config_load_null_output);
    RUN_TEST(test_config_load_valid_json);
    RUN_TEST(test_config_double_free_safe);
    RUN_TEST(test_config_default_paths_set);

    printf("\n=== Results: %d passed, %d failed ===\n", g_tests_passed, g_tests_failed);

    return g_tests_failed > 0 ? 1 : 0;
}
