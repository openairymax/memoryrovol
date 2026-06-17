/**
 * @file embedder.h
 * @brief L2 特征层嵌入器接口（多后端：OpenAI/DeepSeek/ONNX/Local）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#ifndef AGENTOS_EMBEDDER_H
#define AGENTOS_EMBEDDER_H

#include "agentos.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum
    {
        AGENTOS_EMBEDDER_LOCAL = 0,
        AGENTOS_EMBEDDER_OPENAI,
        AGENTOS_EMBEDDER_DEEPSEEK,
        AGENTOS_EMBEDDER_SENTENCE_TRANSFORMERS,
        AGENTOS_EMBEDDER_ONNX_RUNTIME
    } agentos_embedder_type_t;

    typedef struct agentos_embedder_config
    {
        agentos_embedder_type_t type;
        const char             *api_key;
        const char             *base_url;
        int                     dimension;
        const char             *model_path;
        int                     enable_fallback;
        float                   timeout_sec;
    } agentos_embedder_config_t;

    agentos_error_t agentos_embedder_init(const char *api_key, const char *base_url, int dimension);

    agentos_error_t agentos_embedder_init_ex(const agentos_embedder_config_t *config);

    agentos_error_t agentos_embedder_set_type(agentos_embedder_type_t type);

    agentos_embedder_type_t agentos_embedder_get_type(void);

    agentos_error_t agentos_embedder_embed(const char *text, float **out_embedding, size_t *out_dim);

    void agentos_embedder_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif
