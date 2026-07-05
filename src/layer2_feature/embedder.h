/**
 * @file embedder.h
 * @brief L2 特征层嵌入器接口（多后端：OpenAI/DeepSeek/ONNX/Local）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTRT_EMBEDDER_H
#define AGENTRT_EMBEDDER_H

#include "agentrt.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum
    {
        AGENTRT_EMBEDDER_LOCAL = 0,
        AGENTRT_EMBEDDER_OPENAI,
        AGENTRT_EMBEDDER_DEEPSEEK,
        AGENTRT_EMBEDDER_SENTENCE_TRANSFORMERS,
        AGENTRT_EMBEDDER_ONNX_RUNTIME,
        /**
         * @brief BM25+TF-IDF 纯 C 语义嵌入（P3.13）
         *
         * 默认后端：字符 n-gram + BM25 TF 饱和（k1=1.2, b=0.75）+
         * 语料感知 IDF 加权 + L2 归一化。零外部依赖，~300 行。
         * hash（LOCAL）保留为降级后端，降级时 out_degraded=1（ACC-DT14）。
         * 1.0.1 可通过替换后端升级为 ONNX 神经嵌入。
         */
        AGENTRT_EMBEDDER_BM25_TFIDF
    } agentrt_embedder_type_t;

    typedef struct agentrt_embedder_config
    {
        agentrt_embedder_type_t type;
        const char             *api_key;
        const char             *base_url;
        int                     dimension;
        const char             *model_path;
        int                     enable_fallback;
        float                   timeout_sec;
    } agentrt_embedder_config_t;

    agentrt_error_t agentrt_embedder_init(const char *api_key, const char *base_url, int dimension);

    agentrt_error_t agentrt_embedder_init_ex(const agentrt_embedder_config_t *config);

    agentrt_error_t agentrt_embedder_set_type(agentrt_embedder_type_t type);

    agentrt_embedder_type_t agentrt_embedder_get_type(void);

    agentrt_error_t agentrt_embedder_embed(const char *text, float **out_embedding, size_t *out_dim);

    /**
     * @brief 扩展嵌入接口（带降级标记，ACC-DT14）
     * @param text 输入文本
     * @param out_embedding 输出嵌入向量（调用方负责 AGENTRT_FREE）
     * @param out_dim 输出维度
     * @param out_degraded 输出降级标记：1=hash 降级（非语义），0=正常（可为 NULL）
     * @return AGENTRT_SUCCESS 或错误码
     */
    agentrt_error_t agentrt_embedder_embed_ex(const char *text,
                                              float          **out_embedding,
                                              size_t           *out_dim,
                                              int              *out_degraded);

    void agentrt_embedder_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif
