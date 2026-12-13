/**
 * @file embedder_backend.c
 * @brief L2 嵌入器本地后端：BM25+TF-IDF、hash、SentenceTransformers、ONNX
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.66：自 embedder.c 拆出的本地嵌入单元。四个后端逐行搬运：BM25 语料
 * 统计仍写入实例（持 lock），hash 后端仍是唯一零外部依赖兜底，ONNX 未装配
 * 时回退到 hash。降级裁决与实例生命周期仍归 embedder.c。
 */

#include "embedder.h"

#include "embedder_internal.h"
#include "logging_compat.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* === P3.13: BM25+TF-IDF 纯 C 语义嵌入（零外部依赖）===
 *
 * 算法：字符 n-gram → hash 到维度 → BM25 TF 饱和 → 语料感知 IDF → L2 归一化
 *
 * 相比 generate_local_embedding（无状态 hash）的改进：
 *   1. BM25 TF 饱和（k1=1.2）：tf 影响 sub-linear，避免高频词主导
 *   2. 语料感知 IDF：罕见词权重更高（信息论基础），常见词权重趋近 0
 *   3. 长度归一化（b=0.75）：BM25 文档长度惩罚，平衡长短文本
 *
 * 语料统计在每次嵌入后更新，使 IDF 随语料增长自适应。线程安全。
 * 1.0.1 升级路径：通过 embedder_interface_t 替换为 ONNX 神经嵌入。
 */

/* BM25 标准参数（Robertson & Zaragoza, 2009）*/
#define BM25_K1            1.2f  /* TF 饱和参数：控制词频影响增长速率 */
#define BM25_B             0.75f /* 长度归一化参数：0=不归一化，1=完全归一化 */
#define BM25_AVGDL_DEFAULT 50.0  /* 无语料时默认平均文档长度（token 数）*/

size_t l2e_bm25(const char *text, float **out_embedding, int dimension, embedder_instance_t *inst)
{
    if (!text || dimension <= 0 || !inst)
    {
        AIRY_LOG_ERROR("generate_bm25_tfidf_embedding: invalid parameter (text=%p, dim=%d, inst=%p)",
                          (const void*)text, dimension, (void*)inst);
        return 0;
    }

    float *emb = (float *) AIRY_CALLOC((size_t) dimension, sizeof(float));
    if (!emb)
    {
        AIRY_LOG_ERROR("generate_bm25_tfidf_embedding: emb allocation failed (dim=%d)", dimension);
        return 0;
    }

    size_t text_len = strlen(text);
    if (text_len == 0)
    {
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* 1. 临时 TF 计数 + seen 标记（每文档每维度只计一次 doc_freq）*/
    uint32_t *tf   = (uint32_t *) AIRY_CALLOC((size_t) dimension, sizeof(uint32_t));
    uint8_t  *seen = (uint8_t  *) AIRY_CALLOC((size_t) dimension, sizeof(uint8_t));
    if (!tf || !seen)
    {
        AIRY_LOG_ERROR("generate_bm25_tfidf_embedding: tf/seen allocation failed (dim=%d)", dimension);
        AIRY_FREE(emb);
        AIRY_FREE(tf);
        AIRY_FREE(seen);
        return 0;
    }

    size_t dl = 0; /* 文档长度（n-gram 数）*/

    /* 2. 字符 trigram + bigram 提取，hash 到维度（hashing trick，与 local 一致）*/
    for (size_t i = 0; i < text_len; i++)
    {
        unsigned char c = (unsigned char) text[i];
        if (c <= 32) /* 跳过空白/控制字符 */
            continue;

        /* Trigram hashing（主特征槽）*/
        unsigned int hash = c;
        if (i + 1 < text_len)
            hash = hash * 31 + (unsigned char) text[i + 1];
        if (i + 2 < text_len)
            hash = hash * 31 + (unsigned char) text[i + 2];
        size_t slot = (size_t)(hash) % (size_t) dimension;
        tf[slot]++;
        seen[slot] = 1;
        dl++;

        /* Bigram secondary slot（辅助特征）*/
        unsigned int hash2 = c * 37;
        if (i + 1 < text_len)
            hash2 += (unsigned char) text[i + 1] * 41;
        size_t slot2 = (size_t)(hash2) % (size_t) dimension;
        if (slot2 != slot)
        {
            tf[slot2]++;
            seen[slot2] = 1;
            dl++;
        }
    }

    if (dl == 0)
    {
        AIRY_FREE(tf);
        AIRY_FREE(seen);
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* 3. 读取语料统计 + 计算 BM25 加权（持 lock 保证统计一致性）*/
    airy_mr_mutex_lock(inst->lock);

    uint64_t N            = inst->bm25_total_docs;
    uint64_t total_tokens = inst->bm25_total_tokens;
    double   avgdl        = (N > 0 && total_tokens > 0)
                         ? (double) total_tokens / (double) N
                         : BM25_AVGDL_DEFAULT;

    for (int i = 0; i < dimension; i++)
    {
        if (tf[i] == 0)
            continue;

        /* BM25 TF 饱和：tf * (k1 + 1) / (tf + k1 * (1 - b + b * dl / avgdl))
         * sub-linear 增长，避免高频词主导嵌入方向 */
        float tf_f    = (float) tf[i];
        float bm25_tf = tf_f * (BM25_K1 + 1.0f)
                        / (tf_f + BM25_K1 * (1.0f - BM25_B + BM25_B * (float) dl / (float) avgdl));

        /* BM25 IDF：log(1 + (N - n + 0.5) / (n + 0.5))
         * +1 平滑确保始终非负；n=0 时 IDF 最大（罕见词高权重）*/
        uint32_t n   = inst->bm25_doc_freq ? inst->bm25_doc_freq[i] : 0;
        double   idf = log(1.0 + ((double) N - (double) n + 0.5) / ((double) n + 0.5));
        if (idf < 0.0)
            idf = 0.0; /* 安全钳位（+1 平滑后理论上不会出现，防御式编程）*/

        emb[i] = bm25_tf * (float) idf;
    }

    /* 4. 更新语料统计（本文档已处理完毕，写入全局统计）*/
    inst->bm25_total_docs++;
    inst->bm25_total_tokens += (uint64_t) dl;
    if (inst->bm25_doc_freq)
    {
        for (int i = 0; i < dimension; i++)
        {
            if (seen[i])
                inst->bm25_doc_freq[i]++;
        }
    }

    airy_mr_mutex_unlock(inst->lock);

    AIRY_FREE(tf);
    AIRY_FREE(seen);

    /* 5. L2 归一化（与 local 一致，确保余弦相似度可比）*/
    float norm = 0.0f;
    for (int i = 0; i < dimension; i++)
        norm += emb[i] * emb[i];
    if (norm > 0.0f)
    {
        float inv_norm = 1.0f / sqrtf(norm);
        for (int i = 0; i < dimension; i++)
            emb[i] *= inv_norm;
    }

    *out_embedding = emb;
    return (size_t) dimension;
}

size_t l2e_local(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

    float *emb = (float *) AIRY_CALLOC(dimension, sizeof(float));
    if (!emb)
        return 0;

    size_t text_len = strlen(text);
    if (text_len == 0)
    {
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* TF-IDF inspired local embedding: hash-based feature extraction */
    for (size_t i = 0; i < text_len; i++)
    {
        unsigned char c = (unsigned char) text[i];
        if (c <= 32)
            continue;

        size_t slot = (size_t) (c * 31 + (i > 0 ? (unsigned char) text[i - 1] : 0)) % (size_t) dimension;

        /* Trigram hashing for better feature capture */
        unsigned int hash = c;
        if (i + 1 < text_len)
            hash = hash * 31 + (unsigned char) text[i + 1];
        if (i + 2 < text_len)
            hash = hash * 31 + (unsigned char) text[i + 2];
        slot = (size_t) (hash) % (size_t) dimension;

        emb[slot] += 1.0f;

        /* Secondary slot for bigram */
        unsigned int hash2 = c * 37;
        if (i + 1 < text_len)
            hash2 += (unsigned char) text[i + 1] * 41;
        size_t slot2 = (size_t) (hash2) % (size_t) dimension;
        if (slot2 != slot)
            emb[slot2] += 0.5f;
    }

    /* L2 normalization */
    float norm = 0.0f;
    for (int i = 0; i < dimension; i++)
    {
        norm += emb[i] * emb[i];
    }
    if (norm > 0.0f)
    {
        float inv_norm = 1.0f / sqrtf(norm);
        for (int i = 0; i < dimension; i++)
        {
            emb[i] *= inv_norm;
        }
    }

    *out_embedding = emb;
    return (size_t) dimension;
}

size_t l2e_sentence(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

    AIRY_LOG_WARN("Sentence-Transformers model not loaded, using hash-based fallback (no semantic quality)");

    float *emb = (float *) AIRY_CALLOC(dimension, sizeof(float));
    if (!emb)
        return 0;

    size_t text_len = strlen(text);
    if (text_len == 0)
    {
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* Multi-granularity hashing for sentence-level features */
    /* Word-level features */
    int word_count = 0;
    for (size_t i = 0; i < text_len; i++)
    {
        if (text[i] == ' ' || text[i] == '\n' || text[i] == '\t')
        {
            word_count++;
        }
    }
    word_count++;

    /* Sentence structure features */
    int sentence_count = 0;
    for (size_t i = 0; i < text_len; i++)
    {
        if (text[i] == '.' || text[i] == '!' || text[i] == '?')
        {
            sentence_count++;
        }
    }
    if (sentence_count == 0)
        sentence_count = 1;

    /* Character n-gram hashing (3,4,5-grams) */
    for (int n = 3; n <= 5; n++)
    {
        for (size_t i = 0; i + (size_t) n <= text_len; i++)
        {
            unsigned int hash = 5381;
            for (int j = 0; j < n; j++)
            {
                hash = ((hash << 5) + hash) + (unsigned char) text[i + j];
            }
            size_t slot   = (size_t) (hash) % (size_t) dimension;
            float  weight = 1.0f / (float) n;
            emb[slot] += weight;
        }
    }

    /* Global features: word count, sentence count, avg word length */
    size_t meta_slot = 0;
    emb[meta_slot] += (float) word_count * 0.01f;
    meta_slot = (meta_slot + 1) % (size_t) dimension;
    emb[meta_slot] += (float) sentence_count * 0.05f;
    meta_slot = (meta_slot + 1) % (size_t) dimension;
    emb[meta_slot] += (text_len > 0) ? (float) text_len / (float) word_count * 0.01f : 0.0f;

    /* L2 normalization */
    float norm = 0.0f;
    for (int i = 0; i < dimension; i++)
    {
        norm += emb[i] * emb[i];
    }
    if (norm > 0.0f)
    {
        float inv_norm = 1.0f / sqrtf(norm);
        for (int i = 0; i < dimension; i++)
        {
            emb[i] *= inv_norm;
        }
    }

    *out_embedding = emb;
    return (size_t) dimension;
}

size_t l2e_onnx(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

#ifdef AIRY_HAS_ONNXRUNTIME
    if (g_embedder && g_embedder->model_path)
    {
        OrtEnv            *env     = NULL;
        OrtSession        *session = NULL;
        OrtSessionOptions *opts    = NULL;

        const OrtApi *ort = OrtGetApiBase()->GetApi(ORT_API_VERSION);
        if (!ort)
            goto onnx_fallback;

        if (ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "memoryrovol", &env) != NULL)
            goto onnx_fallback;
        if (ort->CreateSessionOptions(&opts) != NULL)
            goto onnx_fallback;
        if (ort->SetIntraOpNumThreads(opts, 1) != NULL)
            goto onnx_fallback;
        if (ort->CreateSession(env, g_embedder->model_path, opts, &session) != NULL)
            goto onnx_fallback;

        size_t      text_len       = strlen(text);
        const char *input_names[]  = {"input_ids"};
        const char *output_names[] = {"last_hidden_state"};

        OrtValue *input_tensor  = NULL;
        int64_t   input_shape[] = {1, (int64_t) text_len};
        int64_t  *input_ids     = (int64_t *) AIRY_CALLOC(text_len, sizeof(int64_t));
        if (!input_ids)
            goto onnx_fallback;

        for (size_t i = 0; i < text_len; i++)
        {
            input_ids[i] = (int64_t) (unsigned char) text[i];
        }

        OrtMemoryInfo *mem_info = NULL;
        if (ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != NULL)
        {
            AIRY_FREE(input_ids);
            goto onnx_fallback;
        }

        if (ort->CreateTensorWithDataAsOrtValue(mem_info,
                                                input_ids,
                                                text_len * sizeof(int64_t),
                                                input_shape,
                                                2,
                                                ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64,
                                                &input_tensor) != NULL)
        {
            AIRY_FREE(input_ids);
            ort->ReleaseMemoryInfo(mem_info);
            goto onnx_fallback;
        }

        AIRY_FREE(input_ids);
        ort->ReleaseMemoryInfo(mem_info);

        OrtValue *output_tensor = NULL;
        if (ort->Run(session,
                     NULL,
                     input_names,
                     (const OrtValue *const *) &input_tensor,
                     1,
                     output_names,
                     1,
                     &output_tensor) != NULL)
        {
            ort->ReleaseValue(input_tensor);
            goto onnx_fallback;
        }

        float *output_data = NULL;
        ort->GetTensorMutableData(output_tensor, (void **) &output_data);
        if (!output_data)
        {
            ort->ReleaseValue(input_tensor);
            ort->ReleaseValue(output_tensor);
            goto onnx_fallback;
        }

        float *emb = (float *) airy_mr_malloc_array(dimension, sizeof(float));
        if (emb)
        {
            AIRY_MEMCPY_SAFE(emb, output_data, dimension * sizeof(float), dimension * sizeof(float));

            float norm = 0.0f;
            for (int i = 0; i < dimension; i++)
                norm += emb[i] * emb[i];
            if (norm > 0.0f)
            {
                float inv_norm = 1.0f / sqrtf(norm);
                for (int i = 0; i < dimension; i++)
                    emb[i] *= inv_norm;
            }
            *out_embedding = emb;
        }

        ort->ReleaseValue(input_tensor);
        ort->ReleaseValue(output_tensor);
        ort->ReleaseSession(session);
        ort->ReleaseSessionOptions(opts);
        ort->ReleaseEnv(env);

        return emb ? (size_t) dimension : 0;
    }

onnx_fallback:
    if (session)
        ort->ReleaseSession(session);
    if (opts)
        ort->ReleaseSessionOptions(opts);
    if (env)
        ort->ReleaseEnv(env);
#endif

    AIRY_LOG_WARN("ONNX Runtime not available, using local hash fallback");
    return l2e_local(text, out_embedding, dimension);
}
