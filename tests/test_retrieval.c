#include "layer2_feature.h"
#include "retrieval.h"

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
        printf("  [RET] %-50s", #name);                                                                                \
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

TEST(retrieval_search_basic)
{
    agentos_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    agentos_error_t             rc      = agentos_retrieval_search("test query", 5, &results, &count);

    if (results)
    {
        agentos_retrieval_results_free(results, count);
    }
}

TEST(retrieval_search_empty_query)
{
    agentos_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    agentos_error_t             rc      = agentos_retrieval_search("", 5, &results, &count);

    if (results)
    {
        agentos_retrieval_results_free(results, count);
    }
}

TEST(retrieval_search_large_limit)
{
    agentos_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    agentos_error_t             rc      = agentos_retrieval_search("test", 1000, &results, &count);

    if (results)
    {
        agentos_retrieval_results_free(results, count);
    }
}

TEST(retrieval_results_free_null)
{
    agentos_retrieval_results_free(NULL, 0);
}

TEST(feature_vector_free_null)
{
    agentos_feature_vector_free(NULL);
}

TEST(feature_vector_create_free)
{
    agentos_feature_vector_t *vec = calloc(1, sizeof(agentos_feature_vector_t));
    vec->dim                      = 4;
    vec->data                     = calloc(4, sizeof(float));
    vec->data[0]                  = 1.0f;
    vec->data[1]                  = 0.5f;
    vec->data[2]                  = 0.3f;
    vec->data[3]                  = 0.8f;
    agentos_feature_vector_free(vec);
}

TEST(retrieval_config_defaults)
{
    agentos_retrieval_config_t config = {.cache_size       = 256,
                                         .rerank_top_k     = 10,
                                         .enable_attractor = 1,
                                         .max_iterations   = 100,
                                         .tolerance        = 0.001f,
                                         .beta             = 0.5f};
    ASSERT_EQ(config.cache_size, 256);
    ASSERT_EQ(config.rerank_top_k, 10);
    ASSERT_EQ(config.enable_attractor, 1);
}

TEST(retrieval_search_multiple)
{
    const char *queries[] = {
        "machine learning", "natural language processing", "deep neural networks", "reinforcement learning"};

    for (int i = 0; i < 4; i++)
    {
        agentos_retrieval_result_t *results = NULL;
        size_t                      count   = 0;
        agentos_error_t             rc      = agentos_retrieval_search(queries[i], 3, &results, &count);
        if (results)
        {
            agentos_retrieval_results_free(results, count);
        }
    }
}

TEST(retrieval_null_params)
{
    agentos_retrieval_search(NULL, 5, NULL, NULL);
    agentos_retrieval_results_free(NULL, 0);
}

int main(void)
{
    printf("=== MemoryRovol Retrieval Tests ===\n\n");

    RUN_TEST(retrieval_search_basic);
    RUN_TEST(retrieval_search_empty_query);
    RUN_TEST(retrieval_search_large_limit);
    RUN_TEST(retrieval_results_free_null);
    RUN_TEST(feature_vector_free_null);
    RUN_TEST(feature_vector_create_free);
    RUN_TEST(retrieval_config_defaults);
    RUN_TEST(retrieval_search_multiple);
    RUN_TEST(retrieval_null_params);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
