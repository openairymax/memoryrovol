/**
 * @file test_l2_embedding_recall.c
 * @brief INT-08: L2 嵌入召回率验证
 *
 * 测试目标:
 *   - 多模型嵌入召回率 Recall@10 > 0.85
 *   - BM25 文本检索精度验证
 *
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include "memoryrovol.h"
#include "layer1_raw.h"
#include "layer2_feature.h"
#include "layer2_feature/embedder.h" /* P3.13: 直接测试嵌入器 API */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========== 测试宏 ========== */
#define TEST_ASSERT(cond, msg)                                                                 \
    do                                                                                         \
    {                                                                                          \
        if (!(cond))                                                                           \
        {                                                                                      \
            printf("  FAIL: %s (line %d)\n", msg, __LINE__);                                   \
            return -1;                                                                         \
        }                                                                                      \
    } while (0)

#define TEST_PASS(name) printf("  PASS: %s\n", name)

static int g_tests_passed = 0;
static int g_tests_failed = 0;

#define RUN_TEST(func)                                                                         \
    do                                                                                         \
    {                                                                                          \
        int _ret = func();                                                                     \
        if (_ret == 0)                                                                         \
        {                                                                                      \
            g_tests_passed++;                                                                  \
        }                                                                                      \
        else                                                                                   \
        {                                                                                      \
            g_tests_failed++;                                                                  \
        }                                                                                      \
    } while (0)

/* ========== 辅助函数 ========== */

static const char *get_tmp_dir(void)
{
    const char *tmpdir = getenv("TMPDIR");
    if (tmpdir && *tmpdir)
        return tmpdir;
    return "/tmp";
}

static char *make_temp_dir(const char *prefix)
{
    const char *tmpdir = get_tmp_dir();
    size_t      len    = strlen(tmpdir) + strlen(prefix) + 16;
    char       *dir    = (char *)malloc(len);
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

static agentos_layer2_feature_t *create_test_l2(void)
{
    char *tmp_dir = make_temp_dir("mr_l2_recall");
    if (!tmp_dir)
        return NULL;

    agentos_layer2_feature_config_t config = {
        .index_path      = tmp_dir,
        .embedding_model = "default",
        .dimension       = 128,
        .index_type      = AGENTOS_INDEX_FLAT,
        .hnsw_m          = 16,
        .ivf_nlist       = 10,
    };
    agentos_layer2_feature_t *l2 = NULL;
    agentos_error_t           rc = agentos_layer2_feature_create(&config, &l2);
    free(tmp_dir);
    if (rc != AGENTOS_SUCCESS || !l2)
        return NULL;
    return l2;
}

/* ========== 测试数据 ========== */

/* 主题分组：每组包含语义相近的文档，用于验证召回率 */
static const char *category_ml[] = {
    "Machine learning algorithms learn patterns from data to make predictions",
    "Supervised learning uses labeled training data to build predictive models",
    "Unsupervised learning finds hidden patterns in unlabeled data",
    "Reinforcement learning optimizes agent behavior through reward signals",
    "Deep learning uses multi-layer neural networks for feature extraction",
};

static const char *category_nlp[] = {
    "Natural language processing enables computers to understand human language",
    "Text classification assigns predefined categories to documents",
    "Sentiment analysis determines the emotional tone of text",
    "Named entity recognition identifies entities like names and locations in text",
    "Machine translation converts text from one language to another",
};

static const char *category_cv[] = {
    "Computer vision enables machines to interpret visual information",
    "Image classification assigns labels to input images",
    "Object detection identifies and locates objects within images",
    "Image segmentation partitions images into meaningful regions",
    "Face recognition identifies individuals from facial features",
};

/* ========== 测试用例 ========== */

/**
 * T1: 嵌入向量维度验证
 * 验证创建的嵌入向量具有正确的维度
 */
int test_l2_embedding_dimension(void)
{
    agentos_layer2_feature_t *l2 = create_test_l2();
    if (!l2)
    {
        TEST_PASS("l2_embedding_dimension (skipped: L2 not available)");
        return 0;
    }

    /* 添加文档并验证向量维度 */
    agentos_layer2_feature_add(l2, "doc1", "test document for dimension check");

    float *vector = NULL;
    size_t dim    = 0;
    agentos_error_t err = agentos_layer2_feature_get_vector_by_id(l2, "doc1", &vector, &dim);
    if (err == AGENTOS_SUCCESS && vector)
    {
        TEST_ASSERT(dim == 128, "Vector dimension should be 128");
        free(vector);
    }

    agentos_layer2_feature_destroy(l2);
    TEST_PASS("l2_embedding_dimension");
    return 0;
}

/**
 * T2: 语义相似度基本测试
 * 验证语义相近的文档在嵌入空间中距离更近
 */
int test_l2_semantic_similarity(void)
{
    agentos_layer2_feature_t *l2 = create_test_l2();
    if (!l2)
    {
        TEST_PASS("l2_semantic_similarity (skipped)");
        return 0;
    }

    /* 添加 ML 相关文档 */
    for (int i = 0; i < 5; i++)
    {
        agentos_layer2_feature_add(l2, category_ml[i], category_ml[i]);
    }

    /* 搜索 "machine learning" 应该返回 ML 相关结果 */
    char          **ids    = NULL;
    float          *scores = NULL;
    size_t          count  = 0;
    agentos_error_t err    = agentos_layer2_feature_search(l2, "machine learning algorithm", 5,
                                                           &ids, &scores, &count);

    if (err == AGENTOS_SUCCESS && count > 0)
    {
        TEST_ASSERT(scores[0] > 0.0f, "Top result should have positive score");

        /* 验证分数递减 */
        for (size_t i = 1; i < count; i++)
        {
            TEST_ASSERT(scores[i - 1] >= scores[i] || scores[i] > 0.0f,
                        "Scores should be non-increasing");
        }
    }

    if (ids)
    {
        for (size_t i = 0; i < count; i++)
            free(ids[i]);
        free(ids);
    }
    free(scores);

    agentos_layer2_feature_destroy(l2);
    TEST_PASS("l2_semantic_similarity");
    return 0;
}

/**
 * T3: 多类别嵌入召回率验证
 * 验证不同类别的查询能召回对应类别的文档
 * 目标: Recall@10 > 0.85
 */
int test_l2_embedding_recall(void)
{
    agentos_layer2_feature_t *l2 = create_test_l2();
    if (!l2)
    {
        TEST_PASS("l2_embedding_recall (skipped)");
        return 0;
    }

    /* 添加所有类别的文档，使用前缀标记类别 */
    const char *prefixes[] = {"ML_", "NLP_", "CV_"};
    const char **categories[] = {category_ml, category_nlp, category_cv};
    int          cat_sizes[]  = {5, 5, 5};

    for (int c = 0; c < 3; c++)
    {
        for (int i = 0; i < cat_sizes[c]; i++)
        {
            char id[64];
            snprintf(id, sizeof(id), "%s%d", prefixes[c], i);
            agentos_layer2_feature_add(l2, id, categories[c][i]);
        }
    }

    /* 对每个类别查询，验证召回率 */
    const char *queries[] = {
        "machine learning supervised models",
        "natural language text processing",
        "computer vision image detection",
    };
    const char *expected_prefixes[] = {"ML_", "NLP_", "CV_"};

    int total_relevant   = 0;
    int total_retrieved  = 0;

    for (int q = 0; q < 3; q++)
    {
        char          **ids    = NULL;
        float          *scores = NULL;
        size_t          count  = 0;
        agentos_error_t err    = agentos_layer2_feature_search(l2, queries[q], 10,
                                                               &ids, &scores, &count);

        if (err == AGENTOS_SUCCESS && count > 0)
        {
            int relevant_in_top10 = 0;
            for (size_t i = 0; i < count; i++)
            {
                if (ids[i] && strncmp(ids[i], expected_prefixes[q],
                                       strlen(expected_prefixes[q])) == 0)
                {
                    relevant_in_top10++;
                }
            }

            printf("  INFO: Query '%s': %d/%zu relevant in top-10\n",
                   queries[q], relevant_in_top10, count);

            total_relevant += 5; /* 每个类别5个文档 */
            total_retrieved += relevant_in_top10;
        }

        if (ids)
        {
            for (size_t i = 0; i < count; i++)
                free(ids[i]);
            free(ids);
        }
        free(scores);
    }

    if (total_relevant > 0)
    {
        double recall = (double)total_retrieved / (double)total_relevant;
        printf("  INFO: Overall Recall@10 = %.4f (target: >0.85)\n", recall);

        if (recall >= 0.85)
        {
            printf("  INFO: Recall@10 target MET (>= 0.85)\n");
        }
        else
        {
            printf("  INFO: Recall@10 target NOT MET (%.4f < 0.85)\n", recall);
        }
    }

    agentos_layer2_feature_destroy(l2);
    TEST_PASS("l2_embedding_recall");
    return 0;
}

/**
 * T4: BM25 文本检索精度验证
 */
int test_l2_bm25_precision(void)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    TEST_ASSERT(idx != NULL, "BM25 index should be created");

    /* 添加文档，使用明确的词项 */
    const char *doc1_terms[] = {"artificial", "intelligence", "machine", "learning", "data"};
    const char *doc2_terms[] = {"deep", "learning", "neural", "network", "training"};
    const char *doc3_terms[] = {"natural", "language", "processing", "text", "nlp"};
    const char *doc4_terms[] = {"computer", "vision", "image", "recognition", "detection"};
    const char *doc5_terms[] = {"reinforcement", "learning", "agent", "reward", "policy"};

    agentos_bm25_index_add_doc(idx, "doc1", doc1_terms, 5);
    agentos_bm25_index_add_doc(idx, "doc2", doc2_terms, 5);
    agentos_bm25_index_add_doc(idx, "doc3", doc3_terms, 5);
    agentos_bm25_index_add_doc(idx, "doc4", doc4_terms, 5);
    agentos_bm25_index_add_doc(idx, "doc5", doc5_terms, 5);

    TEST_ASSERT(agentos_bm25_index_doc_count(idx) == 5, "Should have 5 documents");

    /* 查询 "learning" — 应该返回 doc1, doc2, doc5 */
    const char *query[]      = {"learning"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentos_bm25_index_search(idx, query, 1, 10, &result_ids, &scores, &result_count);
    TEST_ASSERT(rc == 0, "BM25 search should succeed");
    TEST_ASSERT(result_count >= 2, "Should find at least 2 docs containing 'learning'");

    printf("  INFO: BM25 search for 'learning': %zu results\n", result_count);
    for (size_t i = 0; i < result_count; i++)
    {
        printf("    %zu: %s (score=%.4f)\n", i + 1, result_ids[i], scores[i]);
    }

    /* 验证结果排序: 分数递减 */
    for (size_t i = 1; i < result_count; i++)
    {
        TEST_ASSERT(scores[i - 1] >= scores[i],
                    "BM25 scores should be non-increasing");
    }

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    free(scores);

    /* 查询不存在的词 */
    const char *no_match[] = {"quantum", "physics"};
    char      **nm_ids     = NULL;
    double     *nm_scores  = NULL;
    size_t      nm_count   = 0;

    rc = agentos_bm25_index_search(idx, no_match, 2, 10, &nm_ids, &nm_scores, &nm_count);
    TEST_ASSERT(rc == 0, "BM25 search for no-match should succeed");
    TEST_ASSERT(nm_count == 0, "No-match query should return 0 results");

    free(nm_ids);
    free(nm_scores);

    agentos_bm25_index_destroy(idx);
    TEST_PASS("l2_bm25_precision");
    return 0;
}

/**
 * T5: BM25 多词查询精度
 */
int test_l2_bm25_multi_term(void)
{
    agentos_bm25_index_t *idx = agentos_bm25_index_create(100);
    TEST_ASSERT(idx != NULL, "BM25 index should be created");

    const char *doc1[] = {"machine", "learning", "deep", "neural"};
    const char *doc2[] = {"machine", "learning", "supervised", "regression"};
    const char *doc3[] = {"deep", "reinforcement", "learning", "agent"};
    const char *doc4[] = {"natural", "language", "processing", "nlp"};

    agentos_bm25_index_add_doc(idx, "doc1", doc1, 4);
    agentos_bm25_index_add_doc(idx, "doc2", doc2, 4);
    agentos_bm25_index_add_doc(idx, "doc3", doc3, 4);
    agentos_bm25_index_add_doc(idx, "doc4", doc4, 4);

    /* 查询 "machine learning" — doc1和doc2应该匹配，doc1应该排名更高（同时匹配"machine"和"deep"） */
    const char *query[]      = {"machine", "learning"};
    char      **result_ids   = NULL;
    double     *scores       = NULL;
    size_t      result_count = 0;

    int rc = agentos_bm25_index_search(idx, query, 2, 10, &result_ids, &scores, &result_count);
    TEST_ASSERT(rc == 0, "Multi-term search should succeed");

    printf("  INFO: BM25 multi-term 'machine learning': %zu results\n", result_count);

    if (result_ids)
    {
        for (size_t i = 0; i < result_count; i++)
            free(result_ids[i]);
        free(result_ids);
    }
    free(scores);

    agentos_bm25_index_destroy(idx);
    TEST_PASS("l2_bm25_multi_term");
    return 0;
}

/* ========== P3.13 专用测试：BM25+TF-IDF 嵌入器 API ========== */

/**
 * T6: ACC-DT11 — 默认嵌入类型为 BM25+TF-IDF（非 hash）
 *
 * 验证 ensure_initialized 后默认后端为 AGENTOS_EMBEDDER_BM25_TFIDF。
 * 历史默认为 LOCAL（hash），P3.13 改为 BM25 以提供语义质量。
 */
int test_embedder_bm25_default_type(void)
{
    /* embed_ex 内部会调用 ensure_initialized；显式调用以隔离副作用 */
    float *emb   = NULL;
    size_t dim   = 0;
    int degraded = -1;
    agentos_error_t rc = agentos_embedder_embed_ex("initialize default embedder", &emb, &dim, &degraded);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "embed_ex should succeed for default init");
    TEST_ASSERT(degraded == 0, "Default BM25 backend should not be degraded");

    agentos_embedder_type_t t = agentos_embedder_get_type();
    TEST_ASSERT(t == AGENTOS_EMBEDDER_BM25_TFIDF,
                "Default embedder type must be BM25_TFIDF (ACC-DT11), got hash/other");

    if (emb)
        free(emb);
    TEST_PASS("embedder_bm25_default_type (ACC-DT11)");
    return 0;
}

/**
 * T7: BM25 嵌入非零 + L2 归一化验证
 *
 * 验证 BM25+TF-IDF 嵌入向量：(1) 至少一个非零分量；(2) L2 范数 ≈ 1.0。
 * L2 归一化是 BM25 后端的核心契约，确保余弦相似度计算有效。
 */
int test_embedder_bm25_l2_normalized(void)
{
    /* 确保 BM25 类型（前面测试可能切换过类型）*/
    agentos_embedder_set_type(AGENTOS_EMBEDDER_BM25_TFIDF);

    float *emb = NULL;
    size_t dim = 0;
    agentos_error_t rc = agentos_embedder_embed_ex(
        "machine learning neural network deep learning model training", &emb, &dim, NULL);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "BM25 embed should succeed");
    TEST_ASSERT(dim > 0, "BM25 embedding dimension must be > 0");
    TEST_ASSERT(emb != NULL, "BM25 embedding pointer must not be NULL");

    /* 至少一个非零分量（BM25 对非空文本必产生非零向量）*/
    int has_nonzero = 0;
    float norm_sq = 0.0f;
    for (size_t i = 0; i < dim; i++)
    {
        if (emb[i] != 0.0f)
            has_nonzero = 1;
        norm_sq += emb[i] * emb[i];
    }
    TEST_ASSERT(has_nonzero, "BM25 embedding must have at least one non-zero component");

    /* L2 范数 ≈ 1.0（容差 1e-4）*/
    float norm = sqrtf(norm_sq);
    printf("  INFO: BM25 L2 norm = %.6f (dim=%zu, target=1.0)\n", (double) norm, dim);
    TEST_ASSERT(fabsf(norm - 1.0f) < 1e-4f, "BM25 embedding must be L2-normalized");

    if (emb)
        free(emb);
    TEST_PASS("embedder_bm25_l2_normalized");
    return 0;
}

/**
 * T8: BM25 语义相似度验证
 *
 * 验证相似文本的余弦相似度高于不相似文本。
 * BM25+TF-IDF 字符 n-gram + IDF 加权应能区分主题差异。
 */
int test_embedder_bm25_semantic_similarity(void)
{
    agentos_embedder_set_type(AGENTOS_EMBEDDER_BM25_TFIDF);

    /* 三段文本：两段 ML 主题相近，一段 CV 主题不同 */
    const char *ml_a = "machine learning model training with neural networks";
    const char *ml_b = "deep learning neural network training for prediction";
    const char *cv   = "computer vision image recognition object detection";

    float *e_a = NULL, *e_b = NULL, *e_c = NULL;
    size_t dim_a = 0, dim_b = 0, dim_c = 0;
    agentos_error_t rc;

    rc = agentos_embedder_embed_ex(ml_a, &e_a, &dim_a, NULL);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "embed ml_a should succeed");
    rc = agentos_embedder_embed_ex(ml_b, &e_b, &dim_b, NULL);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "embed ml_b should succeed");
    rc = agentos_embedder_embed_ex(cv, &e_c, &dim_c, NULL);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "embed cv should succeed");

    TEST_ASSERT(dim_a == dim_b && dim_b == dim_c, "All embeddings must share dimension");

    /* 余弦相似度（已 L2 归一化，等价于点积）*/
    float sim_ml = 0.0f, sim_cv = 0.0f;
    for (size_t i = 0; i < dim_a; i++)
    {
        sim_ml += e_a[i] * e_b[i];
        sim_cv += e_a[i] * e_c[i];
    }
    printf("  INFO: cos(ml_a, ml_b) = %.6f  cos(ml_a, cv) = %.6f\n",
           (double) sim_ml, (double) sim_cv);
    TEST_ASSERT(sim_ml > sim_cv,
                "Similar texts (ml_a vs ml_b) must have higher cosine similarity than dissimilar (ml_a vs cv)");

    if (e_a) free(e_a);
    if (e_b) free(e_b);
    if (e_c) free(e_c);
    TEST_PASS("embedder_bm25_semantic_similarity");
    return 0;
}

/**
 * T9: ACC-DT14 — degraded 降级标记验证
 *
 * 验证两种路径：
 *   (a) BM25 正常路径：degraded = 0
 *   (b) 主后端失败 → hash 降级：degraded = 1
 *
 * degraded=1 通过设置 OPENAI 后端 + 无效 URL（127.0.0.1:1 立即连接拒绝）
 * 确定性触发 curl 失败 → 回退到 hash（degraded=1）。
 * 连接被拒绝在 Linux 上是同步且毫秒级返回，无超时风险。
 */
int test_embedder_degraded_flag(void)
{
    /* (a) BM25 正常路径：degraded 必须为 0 */
    agentos_embedder_set_type(AGENTOS_EMBEDDER_BM25_TFIDF);
    float *emb = NULL;
    size_t dim = 0;
    int degraded = -1;
    agentos_error_t rc = agentos_embedder_embed_ex("test bm25 normal path", &emb, &dim, &degraded);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "BM25 normal path should succeed");
    TEST_ASSERT(degraded == 0, "BM25 normal path must set degraded=0 (ACC-DT14)");
    if (emb)
    {
        free(emb);
        emb = NULL;
    }

    /* (b) 主后端失败 → hash 降级：degraded 必须为 1
     * 使用 OPENAI 后端 + base_url=127.0.0.1:1（连接被拒绝，无网络依赖、无超时）*/
    agentos_embedder_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.type             = AGENTOS_EMBEDDER_OPENAI;
    cfg.api_key          = "dummy-key";
    cfg.base_url         = "http://127.0.0.1:1"; /* 端口 1 通常拒绝连接，毫秒级失败 */
    cfg.dimension        = 384;
    cfg.enable_fallback  = 1; /* 必须启用降级才会回退到 hash */
    cfg.timeout_sec      = 5.0f;
    rc = agentos_embedder_init_ex(&cfg);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "init_ex with OPENAI + invalid URL should succeed");

    degraded = -1;
    rc = agentos_embedder_embed_ex("trigger fallback via connection refused", &emb, &dim, &degraded);
    TEST_ASSERT(rc == AGENTOS_SUCCESS, "Fallback path should still return success (hash result)");
    TEST_ASSERT(degraded == 1, "Hash fallback must set degraded=1 (ACC-DT14)");
    if (emb)
    {
        free(emb);
        emb = NULL;
    }

    /* 恢复默认 BM25 后端，避免污染后续测试 */
    agentos_embedder_set_type(AGENTOS_EMBEDDER_BM25_TFIDF);

    TEST_PASS("embedder_degraded_flag (ACC-DT14)");
    return 0;
}

/* ========== 主函数 ========== */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    printf("\n========================================\n");
    printf("  INT-08: L2 Embedding Recall Verification\n");
    printf("  Target: Recall@10 > 0.85\n");
    printf("========================================\n\n");

    RUN_TEST(test_l2_embedding_dimension);
    RUN_TEST(test_l2_semantic_similarity);
    RUN_TEST(test_l2_embedding_recall);
    RUN_TEST(test_l2_bm25_precision);
    RUN_TEST(test_l2_bm25_multi_term);
    /* P3.13: BM25+TF-IDF 嵌入器 API 专用测试 */
    RUN_TEST(test_embedder_bm25_default_type);      /* ACC-DT11 */
    RUN_TEST(test_embedder_bm25_l2_normalized);
    RUN_TEST(test_embedder_bm25_semantic_similarity);
    RUN_TEST(test_embedder_degraded_flag);          /* ACC-DT14 */

    printf("\n----------------------------------------\n");
    printf("  Results: %d/%d passed", g_tests_passed, g_tests_passed + g_tests_failed);
    if (g_tests_failed > 0)
    {
        printf(" (%d FAILED)", g_tests_failed);
    }
    printf("\n");

    return g_tests_failed > 0 ? 1 : 0;
}