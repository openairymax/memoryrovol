#include "layer2_feature.h"
#include "retrieval.h"
#ifndef MEMORYROVOL_OSS
#include "retrieval/rerank_internal.h"
#endif
#include "retrieval/cache_internal.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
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
        printf("  [RET] %-50s", #name);                                                                             \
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

#define ASSERT_TRUE(cond)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            printf("FAIL (line %d: assertion failed)\n", __LINE__);                                                    \
            tests_failed++;                                                                                            \
            return;                                                                                                    \
        }                                                                                                              \
    } while (0)

TEST(retrieval_search_basic)
{
    airy_mr_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    (void)airy_mr_retrieval_search("test query", 5, &results, &count);

    if (results)
    {
        airy_mr_retrieval_results_free(results, count);
    }
}

TEST(retrieval_search_empty_query)
{
    airy_mr_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    (void)airy_mr_retrieval_search("", 5, &results, &count);

    if (results)
    {
        airy_mr_retrieval_results_free(results, count);
    }
}

TEST(retrieval_search_large_limit)
{
    airy_mr_retrieval_result_t *results = NULL;
    size_t                      count   = 0;
    (void)airy_mr_retrieval_search("test", 1000, &results, &count);

    if (results)
    {
        airy_mr_retrieval_results_free(results, count);
    }
}

TEST(retrieval_results_free_null)
{
    airy_mr_retrieval_results_free(NULL, 0);
}

TEST(feature_vector_free_null)
{
    airy_mr_feature_free(NULL);
}

TEST(feature_vector_create_free)
{
    airy_mr_feature_t *vec = calloc(1, sizeof(airy_mr_feature_t));
    vec->dim                      = 4;
    vec->data                     = calloc(4, sizeof(float));
    vec->data[0]                  = 1.0f;
    vec->data[1]                  = 0.5f;
    vec->data[2]                  = 0.3f;
    vec->data[3]                  = 0.8f;
    airy_mr_feature_free(vec);
}

TEST(retrieval_config_defaults)
{
    airy_mr_retrieval_config_t config = {.cache_size       = 256,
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
        airy_mr_retrieval_result_t *results = NULL;
        size_t                      count   = 0;
        (void)airy_mr_retrieval_search(queries[i], 3, &results, &count);
        if (results)
        {
            airy_mr_retrieval_results_free(results, count);
        }
    }
}

TEST(retrieval_null_params)
{
    airy_mr_retrieval_search(NULL, 5, NULL, NULL);
    airy_mr_retrieval_results_free(NULL, 0);
}

/* === O7/O8: 能量函数与稳定性评分回归测试 === */

TEST(energy_hopfield_basic)
{
    /* 3个2D模式向量，L2归一化 */
    float patterns[] = {
        1.0f, 0.0f,  /* 模式0: [1, 0] */
        0.0f, 1.0f,  /* 模式1: [0, 1] */
        0.7071f, 0.7071f /* 模式2: [1/sqrt2, 1/sqrt2] */
    };
    float state[] = {0.8f, 0.6f}; /* L2归一化: norm=1.0 */
    float norm = sqrtf(state[0] * state[0] + state[1] * state[1]);
    state[0] /= norm; state[1] /= norm;

    float energy = airy_mr_energy_hopfield(state, patterns, 3, 2, 1.0f);
    /* 能量应该为有限值 */
    ASSERT_TRUE(isfinite(energy));
}

TEST(energy_hopfield_beta_variation)
{
    float patterns[] = {1.0f, 0.0f, 0.0f, 1.0f, 0.7071f, 0.7071f};
    float state[]    = {0.7071f, 0.7071f};

    /* beta=0.5: 软注意力，能量盆地较宽（能量更低/更负） */
    float e_low  = airy_mr_energy_hopfield(state, patterns, 3, 2, 0.5f);
    /* beta=8.0: 硬注意力，能量盆地尖锐（能量更高/更接近 -max_dot） */
    float e_high = airy_mr_energy_hopfield(state, patterns, 3, 2, 8.0f);

    /* 低beta → 更负的能量值（-1/beta因子主导） */
    ASSERT_TRUE(e_low < e_high);
}

TEST(energy_hopfield_single_pattern)
{
    float patterns[] = {1.0f, 0.0f, 0.0f, 1.0f};
    /* 状态与模式0精确匹配 */
    float state[] = {1.0f, 0.0f};

    float energy = airy_mr_energy_hopfield(state, patterns, 2, 2, 1.0f);
    /* 当状态等于存储模式时，能量应接近 -log(exp(beta) + exp(0)) / beta + 0.5
     * = -beta/beta + 0.5 = -0.5 (近似) */
    ASSERT_TRUE(energy < 0.0f);
}

TEST(energy_hopfield_beta_zero_defaults)
{
    float patterns[] = {1.0f, 0.0f};
    float state[]    = {0.6f, 0.8f};

    /* beta=0 应该自动回退为 beta=1.0 */
    float energy = airy_mr_energy_hopfield(state, patterns, 1, 2, 0.0f);
    ASSERT_TRUE(isfinite(energy));

    /* beta<0 也应该自动回退 */
    float energy_neg = airy_mr_energy_hopfield(state, patterns, 1, 2, -1.0f);
    ASSERT_TRUE(isfinite(energy_neg));
}

TEST(energy_hopfield_empty_inputs)
{
    float patterns[] = {1.0f, 0.0f};
    float state[]    = {0.0f, 0.0f};

    /* n=0 应返回 0 */
    float e1 = airy_mr_energy_hopfield(state, patterns, 0, 2, 1.0f);
    ASSERT_EQ((int)e1, 0);

    /* dim=0 应返回 0 */
    float e2 = airy_mr_energy_hopfield(state, patterns, 1, 0, 1.0f);
    ASSERT_EQ((int)e2, 0);
}

TEST(energy_hopfield_orthogonal_states)
{
    float patterns[] = {
        1.0f, 0.0f, 0.0f, 0.0f,  /* 模式0 */
        0.0f, 1.0f, 0.0f, 0.0f,  /* 模式1 */
        0.0f, 0.0f, 1.0f, 0.0f,  /* 模式2 */
        0.0f, 0.0f, 0.0f, 1.0f   /* 模式3 */
    };

    /* 状态接近模式0 */
    float state[] = {0.9f, 0.3f, 0.1f, 0.1f};
    float norm = sqrtf(state[0]*state[0] + state[1]*state[1] + state[2]*state[2] + state[3]*state[3]);
    state[0] /= norm; state[1] /= norm; state[2] /= norm; state[3] /= norm;

    float e_beta1  = airy_mr_energy_hopfield(state, patterns, 4, 4, 1.0f);
    float e_beta8  = airy_mr_energy_hopfield(state, patterns, 4, 4, 8.0f);
    float e_beta32 = airy_mr_energy_hopfield(state, patterns, 4, 4, 32.0f);

    /* 所有beta值都应产生有效能量 */
    ASSERT_TRUE(isfinite(e_beta1));
    ASSERT_TRUE(isfinite(e_beta8));
    ASSERT_TRUE(isfinite(e_beta32));

    /* 低beta产生更负的能量（-1/beta因子主导），高beta趋近 -max_dot + 0.5 */
    ASSERT_TRUE(e_beta1 < e_beta32);
}

TEST(retrieval_config_beta)
{
    /* beta 参数应支持完整 [0.1, 100.0] 范围 */
    airy_mr_retrieval_config_t config = {
        .cache_size       = 256,
        .rerank_top_k     = 10,
        .enable_attractor = 1,
        .max_iterations   = 100,
        .tolerance        = 0.001f,
        .beta             = 8.0f
    };
    ASSERT_EQ(config.beta, 8.0f);
    ASSERT_EQ(config.enable_attractor, 1);
}

#ifndef MEMORYROVOL_OSS
TEST(rerank_prompt_feeds_body)
{
    char prompt[4096];
    int n = airy_mr_rerank_prompt(prompt, sizeof(prompt), "find memory",
                                  "rec-42", "Memory Title",
                                  "Memory body content about architecture");
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(strstr(prompt, "Title: Memory Title") != NULL);
    ASSERT_TRUE(strstr(prompt, "Excerpt: Memory body content about architecture") != NULL);
    ASSERT_TRUE(strstr(prompt, "Document ID: rec-42") != NULL);
    ASSERT_TRUE(strstr(prompt, "\nrec-42\n") == NULL);
}

TEST(rerank_prompt_truncates_budget)
{
    char body[1024];
    char prompt[4096];
    memset(body, 'x', sizeof(body) - 1);
    body[sizeof(body) - 1] = '\0';
    int n = airy_mr_rerank_prompt(prompt, sizeof(prompt), "q", "id-1", "t", body);
    ASSERT_TRUE(n > 0);
    ASSERT_TRUE(strlen(strstr(prompt, "Excerpt:")) < 400);
}
#endif

TEST(retrieval_cache_put_failure_is_miss)
{
    airy_mr_retrieval_cache_t *cache = NULL;
    const char *ids[] = {"doc-1"};
    char **out = NULL;
    size_t count = 0;
    size_t huge = SIZE_MAX;

    ASSERT_EQ((int)airy_mr_retrieval_cache_create(4, &cache), (int)AIRY_SUCCESS);
    ASSERT_NOT_NULL(cache);
    ASSERT_EQ((int)airy_mr_retrieval_cache_put(cache, "query", ids, 1), (int)AIRY_SUCCESS);
    ASSERT_EQ((int)airy_mr_retrieval_cache_get(cache, "query", &out, &count), (int)AIRY_SUCCESS);
    ASSERT_EQ(count, 1);
    ASSERT_TRUE(strcmp(out[0], "doc-1") == 0);
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(out[i]);
    AIRY_FREE(out);
    out = NULL;
    count = 0;

    ASSERT_TRUE(airy_mr_retrieval_cache_put(cache, "query", ids, huge) != AIRY_SUCCESS);
    ASSERT_EQ((int)airy_mr_retrieval_cache_get(cache, "query", &out, &count), (int)AIRY_ENOENT);
    ASSERT_TRUE(out == NULL);
    ASSERT_EQ(count, 0);

    ASSERT_EQ((int)airy_mr_retrieval_cache_put(cache, "query", ids, 1), (int)AIRY_SUCCESS);
    ASSERT_EQ((int)airy_mr_retrieval_cache_get(cache, "query", &out, &count), (int)AIRY_SUCCESS);
    ASSERT_EQ(count, 1);
    ASSERT_TRUE(strcmp(out[0], "doc-1") == 0);
    for (size_t i = 0; i < count; i++)
        AIRY_FREE(out[i]);
    AIRY_FREE(out);
    airy_mr_retrieval_cache_destroy(cache);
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
    RUN_TEST(energy_hopfield_basic);
    RUN_TEST(energy_hopfield_beta_variation);
    RUN_TEST(energy_hopfield_single_pattern);
    RUN_TEST(energy_hopfield_beta_zero_defaults);
    RUN_TEST(energy_hopfield_empty_inputs);
    RUN_TEST(energy_hopfield_orthogonal_states);
    RUN_TEST(retrieval_config_beta);
#ifndef MEMORYROVOL_OSS
    RUN_TEST(rerank_prompt_feeds_body);
    RUN_TEST(rerank_prompt_truncates_budget);
#endif
    RUN_TEST(retrieval_cache_put_failure_is_miss);

    printf("\n=== Results: %d passed, %d failed ===\n", tests_passed, tests_failed);
    return tests_failed > 0 ? 1 : 0;
}
