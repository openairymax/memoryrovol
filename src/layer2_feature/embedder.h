/**
 * @file embedder.h
 * @brief L2 特征层嵌入器接口（多后端：OpenAI/DeepSeek/ONNX/Local）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AIRY_EMBEDDER_H
#define AIRY_EMBEDDER_H

#include "airy_rt.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum
    {
        AIRY_EMBEDDER_LOCAL = 0,
        AIRY_EMBEDDER_OPENAI,
        AIRY_EMBEDDER_DEEPSEEK,
        AIRY_EMBEDDER_SENTENCE_TRANSFORMERS,
        AIRY_EMBEDDER_ONNX_RUNTIME,
        /**
         * @brief BM25+TF-IDF 纯 C 语义嵌入（P3.13）
         *
         * 默认后端：字符 n-gram + BM25 TF 饱和（k1=1.2, b=0.75）+
         * 语料感知 IDF 加权 + L2 归一化。零外部依赖，~300 行。
         * hash（LOCAL）保留为降级后端，降级时 out_degraded=1（ACC-DT14）。
         * 1.0.1 可通过替换后端升级为 ONNX 神经嵌入。
         */
        AIRY_EMBEDDER_BM25_TFIDF
    } airy_mr_embedder_type_t;

    typedef struct airy_mr_embedder_config
    {
        airy_mr_embedder_type_t type;
        const char             *api_key;
        const char             *base_url;
        int                     dimension;
        const char             *model_path;
        int                     enable_fallback;
        float                   timeout_sec;
    } airy_mr_embedder_config_t;

    airy_err_t airy_mr_embedder_init(const char *api_key, const char *base_url, int dimension);

    airy_err_t airy_mr_embedder_init_ex(const airy_mr_embedder_config_t *config);

    airy_err_t airy_mr_embedder_set_type(airy_mr_embedder_type_t type);

    airy_mr_embedder_type_t airy_mr_embedder_get_type(void);

    airy_err_t airy_mr_embedder_embed(const char *text, float **out_embedding, size_t *out_dim);

    /**
     * @brief 扩展嵌入接口（带降级标记，ACC-DT14）
     * @param text 输入文本
     * @param out_embedding 输出嵌入向量（调用方负责 AIRY_FREE）
     * @param out_dim 输出维度
     * @param out_degraded 输出降级标记：1=hash 降级（非语义），0=正常（可为 NULL）
     * @return AIRY_SUCCESS 或错误码
     */
    airy_err_t airy_mr_embedder_embed_ex(const char *text,
                                              float          **out_embedding,
                                              size_t           *out_dim,
                                              int              *out_degraded);

    void airy_mr_embedder_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif
