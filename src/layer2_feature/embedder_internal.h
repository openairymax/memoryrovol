/**
 * @file embedder_internal.h
 * @brief L2 嵌入器内部契约（embedder 单元族私有，不对外暴露）
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * §45.66：原 1206 行 embedder.c 按「后端归属」拆为三单元（G24：每件 < 500 行）：
 *   embedder.c         进程级单例、惰性初始化与公共 API（init/embed/cleanup）
 *   embedder_http.c    远端后端：OpenAI 与 DeepSeek（curl + cJSON 解析）
 *   embedder_backend.c 本地后端：BM25+TF-IDF、hash、SentenceTransformers、ONNX
 *
 * 三单元共享嵌入器实例布局与后端类型枚举，故在此收拢；
 * 对外契约仍是 include/embedder.h 与 include/layer2_feature.h，
 * 本文件只服务本目录三个 .c。
 */
#ifndef AIRY_MROVOL_EMBEDDER_INTERNAL_H
#define AIRY_MROVOL_EMBEDDER_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

#include "memory_compat.h"

char *l2e_build_body(const char *fmt, const char *escaped);

typedef struct embedding_entry
{
    char                   *key;
    float                  *vector;
    size_t                  dim;
    struct embedding_entry *next;
} embedding_entry_t;

/* 嵌入器类型
 * FIX S6: 必须与 embedder.h 中 airy_mr_embedder_type_t 顺序完全一致
 *   AIRY_EMBEDDER_LOCAL = 0
 *   AIRY_EMBEDDER_OPENAI = 1
 *   AIRY_EMBEDDER_DEEPSEEK = 2
 *   AIRY_EMBEDDER_SENTENCE_TRANSFORMERS = 3
 *   AIRY_EMBEDDER_ONNX_RUNTIME = 4
 *   AIRY_EMBEDDER_BM25_TFIDF = 5  (P3.13)
 */
typedef enum
{
    EMBEDDER_LOCAL = 0,
    EMBEDDER_OPENAI,
    EMBEDDER_DEEPSEEK,
    EMBEDDER_SENTENCE_TRANSFORMERS,
    EMBEDDER_ONNX_RUNTIME,
    EMBEDDER_BM25_TFIDF
} embedder_type_t;

/* 嵌入器实例 */
typedef struct embedder_instance
{
    embedder_type_t  type;
    char            *api_key;
    char            *base_url;
    int              dimension;
    char            *model_path;
    int              enable_fallback;
    float            timeout_sec;
    airy_mr_mutex_t *lock;
    /* === P3.13: BM25+TF-IDF 语料统计（语料感知 IDF 权重）===
     * doc_freq[i] = 包含维度 i 的文档数（用于 IDF 计算）
     * total_docs / total_tokens 用于 avgdl 估计
     * 统计在每次 BM25 嵌入后更新（线程安全，持 lock）*/
    uint32_t        *bm25_doc_freq;
    uint64_t         bm25_total_docs;
    uint64_t         bm25_total_tokens;
} embedder_instance_t;

/* embedder.c 持有：进程级单例。跨单元只读共享，写入侧一律持 lock */
extern embedder_instance_t *g_embedder;

/* embedder.c 提供：惰性初始化单例（幂等；即原 ensure_initialized）*/
void l2e_boot(void);

/* embedder_http.c 提供：远端嵌入（失败返回 0，降级由公共 API 决定）*/
size_t l2e_openai(const char *text, float **out_embedding);
size_t l2e_deepseek(const char *text, float **out_embedding);

/* embedder_backend.c 提供：本地嵌入（成功返回 dimension，失败返回 0）*/
size_t l2e_bm25(const char *text, float **out_embedding, int dimension, embedder_instance_t *inst);
size_t l2e_local(const char *text, float **out_embedding, int dimension);
size_t l2e_sentence(const char *text, float **out_embedding, int dimension);
size_t l2e_onnx(const char *text, float **out_embedding, int dimension);

#endif /* AIRY_MROVOL_EMBEDDER_INTERNAL_H */
