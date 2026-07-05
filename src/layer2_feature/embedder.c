/**
 * @file embedder.c
 * @brief L2 特征层嵌入器：支持OpenAI、DeepSeek、Sentence Transformers
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 */

#include <curl/curl.h>

#include "embedder.h"

#include "../../include/layer2_feature.h"
#include "logging_compat.h"
#include "memory_compat.h"
#include "string_compat.h"

#include <cjson/cJSON.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct embedding_entry
{
    char                   *key;
    float                  *vector;
    size_t                  dim;
    struct embedding_entry *next;
} embedding_entry_t;

/* ==================== 常量定义 ==================== */

/* JSON转义相关常量 */
#define ESCAPE_TABLE_SIZE 256
#define UNICODE_ESCAPE_LEN 6   /* \uXXXX 的长度 */
#define UNICODE_SNPRINTF_BUF 7 /* snprintf缓冲区大小（6+1） */

/* 嵌入器类型
 * FIX S6: 必须与 embedder.h 中 agentrt_embedder_type_t 顺序完全一致
 *   AGENTRT_EMBEDDER_LOCAL = 0
 *   AGENTRT_EMBEDDER_OPENAI = 1
 *   AGENTRT_EMBEDDER_DEEPSEEK = 2
 *   AGENTRT_EMBEDDER_SENTENCE_TRANSFORMERS = 3
 *   AGENTRT_EMBEDDER_ONNX_RUNTIME = 4
 *   AGENTRT_EMBEDDER_BM25_TFIDF = 5  (P3.13)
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

/* 内存缓冲区（用于 HTTP 响应） */
typedef struct memory_buffer
{
    char  *data;
    size_t size;
} memory_buffer_t;

/* 回调函数：收集HTTP响应数据 */
static size_t write_callback(void *contents, size_t size, size_t nmemb, void *userp)
{
    size_t           realsize = size * nmemb;
    memory_buffer_t *mem      = (memory_buffer_t *) userp;
    char            *ptr      = (char *) AGENTRT_REALLOC(mem->data, mem->size + realsize + 1);
    if (!ptr)
    {
        return 0;
    }
    mem->data = ptr;
    AGENTRT_MEMCPY_SAFE(&(mem->data[mem->size]), contents, realsize, realsize);
    mem->size += realsize;
    mem->data[mem->size] = 0;
    return realsize;
}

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
    agentrt_mutex_t *lock;
    /* === P3.13: BM25+TF-IDF 语料统计（语料感知 IDF 权重）===
     * doc_freq[i] = 包含维度 i 的文档数（用于 IDF 计算）
     * total_docs / total_tokens 用于 avgdl 估计
     * 统计在每次 BM25 嵌入后更新（线程安全，持 lock）*/
    uint32_t        *bm25_doc_freq;
    uint64_t         bm25_total_docs;
    uint64_t         bm25_total_tokens;
} embedder_instance_t;

static embedder_instance_t *g_embedder = NULL;

static agentrt_mutex_t *g_init_lock   = NULL;
static volatile int     g_initialized = 0;

/**
 * @brief JSON字符串转义（防止注入）
 *
 * 转义字符：", \, /, 退格, 换页, 换行, 回车, 制表符, 控制字符(0x00-0x1F)
 * @param src 原始字符串
 * @param out 输出缓冲区（需由调用者释放）
 * @return 转义后的字符串长度，失败返回 -1
 */
static ssize_t json_escape_string(const char *src, char **out)
{
    if (!src || !out)
        return AGENTRT_EINVAL;

    // 转义查找表：每个字符的转义长度和转义字符串
    static const struct
    {
        const char *escape; // 转义序列，NULL表示直接复制或Unicode转义
        int         len;    // 转义后的长度
    } escape_table[ESCAPE_TABLE_SIZE] = {
        ['"']  = {"\\\"", 2},
        ['\\'] = {"\\\\", 2},
        ['\b'] = {"\\b", 2},
        ['\f'] = {"\\f", 2},
        ['\n'] = {"\\n", 2},
        ['\r'] = {"\\r", 2},
        ['\t'] = {"\\t", 2},
        // 控制字符(0x00-0x1F)由特殊逻辑处理，len=6, escape=NULL
    };

    size_t len         = strlen(src);
    size_t escaped_len = 0;

    // 第一阶段：计算转义后的总长度
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char) src[i];
        if (c < 0x20)
        {
            // 控制字符使用Unicode转义：\uXXXX (6个字符)
            escaped_len += UNICODE_ESCAPE_LEN;
        }
        else if (escape_table[c].len > 0)
        {
            // 特殊转义字符
            escaped_len += escape_table[c].len;
        }
        else
        {
            // 普通字符直接复制
            escaped_len += 1;
        }
    }

    char *escaped = (char *) AGENTRT_MALLOC(escaped_len + 1);
    if (!escaped)
        return AGENTRT_EINVAL;

    size_t pos = 0;
    // 第二阶段：填充转义后的字符串
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char) src[i];
        if (c < 0x20)
        {
            // 控制字符：生成Unicode转义序列
            pos += snprintf(escaped + pos, UNICODE_SNPRINTF_BUF, "\\u%04x", c);
        }
        else if (escape_table[c].len > 0 && escape_table[c].escape != NULL)
        {
            // 特殊转义字符：复制转义序列
            const char *esc     = escape_table[c].escape;
            size_t      esc_len = escape_table[c].len;
            for (size_t j = 0; j < esc_len; j++)
            {
                escaped[pos++] = esc[j];
            }
        }
        else
        {
            // 普通字符：直接复制
            escaped[pos++] = (char) c;
        }
    }
    escaped[pos] = '\0';
    *out         = escaped;
    return (ssize_t) pos;
}

/* 确保初始化 */
static void ensure_initialized(void)
{
    if (__atomic_load_n(&g_initialized, __ATOMIC_ACQUIRE))
        return;

    static agentrt_mutex_t *local_lock = NULL;
    if (!local_lock)
    {
        agentrt_mutex_t *new_lock = agentrt_mutex_create();
        if (!new_lock)
            return;
        if (!__atomic_compare_exchange_n(&g_init_lock, &local_lock, new_lock, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        {
            agentrt_mutex_free(new_lock);
        }
        else
        {
            local_lock = g_init_lock;
        }
    }
    agentrt_mutex_lock(g_init_lock);

    if (!g_embedder)
    {
        g_embedder = (embedder_instance_t *) AGENTRT_CALLOC(1, sizeof(embedder_instance_t));
        if (g_embedder)
        {
            /* === P3.13: 默认使用 BM25+TF-IDF 语义嵌入（取代 hash）===
             * S18 FIX 沿用：无 API 密钥时使用本地计算（BM25 零外部依赖）。
             * hash（LOCAL）保留为降级后端，enable_fallback=1 时自动降级。*/
            g_embedder->type            = EMBEDDER_BM25_TFIDF;
            g_embedder->dimension       = 384;
            g_embedder->enable_fallback = 1;
            g_embedder->lock            = agentrt_mutex_create();
            /* 分配 BM25 语料统计数组（IDF 计算所需，384 维 * 4 字节 = 1.5KB）*/
            g_embedder->bm25_doc_freq   = (uint32_t *) AGENTRT_CALLOC(384, sizeof(uint32_t));
            g_embedder->bm25_total_docs  = 0;
            g_embedder->bm25_total_tokens = 0;
            __atomic_store_n(&g_initialized, 1, __ATOMIC_RELEASE);
        }
    }
    else
    {
        __atomic_store_n(&g_initialized, 1, __ATOMIC_RELEASE);
    }

    agentrt_mutex_unlock(g_init_lock);
}

/* 生成 OpenAI 嵌入请求 */
static size_t generate_openai_embedding(const char *text, float **out_embedding)
{
    ensure_initialized();

    if (!g_embedder || !text)
        return 0;

    CURL *curl = curl_easy_init();
    if (!curl)
        return 0;

    memory_buffer_t chunk = {0};
    chunk.data            = (char *) AGENTRT_MALLOC(1);
    if (!chunk.data)
    {
        curl_easy_cleanup(curl);
        return 0;
    }

    char *escaped_text = NULL;
    if (json_escape_string(text, &escaped_text) < 0)
    {
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    char *json_data;
    /* 计算所需缓冲区大小：固定部分43字符 + escaped_text长度 + 1个空终止符 */
    size_t json_len = 43 + strlen(escaped_text) + 1;
    json_data       = (char *) AGENTRT_MALLOC(json_len);
    if (!json_data)
    {
        AGENTRT_FREE(escaped_text);
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }
    int ret = snprintf(json_data, json_len, "{\"input\":\"%s\",\"model\":\"text-embedding-ada-002\"}", escaped_text);
    AGENTRT_FREE(escaped_text);
    if (ret < 0 || (size_t) ret >= json_len)
    {
        AGENTRT_FREE(json_data);
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    struct curl_slist *headers = NULL;
    headers                    = curl_slist_append(headers, "Content-Type: application/json");
    char auth_header[256];
    snprintf(
        auth_header, sizeof(auth_header), "Authorization: Bearer %s", g_embedder->api_key ? g_embedder->api_key : "");
    headers = curl_slist_append(headers, auth_header);
    explicit_bzero(auth_header, sizeof(auth_header));

    curl_easy_setopt(curl, CURLOPT_URL, g_embedder->base_url ? g_embedder->base_url : "https://api.openai.com/v1");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_data);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *) &chunk);

    CURLcode res = curl_easy_perform(curl);

    AGENTRT_FREE(json_data);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK)
    {
        AGENTRT_LOG_ERROR("generate_openai_embedding: CURL request failed (curl_code=%d, url=%s)",
                          res, g_embedder->base_url ? g_embedder->base_url : "https://api.openai.com/v1");
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    /* 简单解析 JSON（实际应用中应使用完整 JSON 解析器） */
    cJSON *root = cJSON_Parse(chunk.data);
    if (!root)
    {
        AGENTRT_LOG_ERROR("generate_openai_embedding: JSON parse failed (response_len=%zu)", chunk.size);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!data || !cJSON_IsArray(data))
    {
        AGENTRT_LOG_ERROR("generate_openai_embedding: missing or invalid 'data' array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    cJSON *embedding_obj = cJSON_GetArrayItem(data, 0);
    if (!embedding_obj)
    {
        AGENTRT_LOG_ERROR("generate_openai_embedding: empty data array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }
    cJSON *embedding_arr = cJSON_GetObjectItem(embedding_obj, "embedding");
    if (!embedding_arr || !cJSON_IsArray(embedding_arr))
    {
        AGENTRT_LOG_ERROR("generate_openai_embedding: missing or invalid 'embedding' array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    size_t count = (size_t) cJSON_GetArraySize(embedding_arr);
    if (count > SIZE_MAX / sizeof(float)) {
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }
    float *emb   = (float *) agentrt_malloc_array(count, sizeof(float));

    if (emb)
    {
        for (size_t i = 0; i < count; i++)
        {
            cJSON *val = cJSON_GetArrayItem(embedding_arr, i);
            emb[i]     = val ? (float) val->valuedouble : 0.0f;
        }
        *out_embedding = emb;
    }

    cJSON_Delete(root);
    AGENTRT_FREE(chunk.data);

    return emb ? count : 0;
}

/* 生成 DeepSeek 嵌入 */
static size_t generate_deepseek_embedding(const char *text, float **out_embedding)
{
    ensure_initialized();

    if (!g_embedder || !text)
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: NULL parameter (g_embedder=%p, text=%p)",
                          (void*)g_embedder, (void*)text);
        return 0;
    }

    CURL *curl = curl_easy_init();
    if (!curl)
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: curl_easy_init failed");
        return 0;
    }

    memory_buffer_t chunk = {0};
    chunk.data            = (char *) AGENTRT_MALLOC(1);
    if (!chunk.data)
    {
        curl_easy_cleanup(curl);
        return 0;
    }

    char *escaped_text = NULL;
    if (json_escape_string(text, &escaped_text) < 0)
    {
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    char *json_data;
    /* 计算所需缓冲区大小：固定部分28字符 + escaped_text长度 + 1个空终止符 */
    size_t json_len = 28 + strlen(escaped_text) + 1;
    json_data       = (char *) AGENTRT_MALLOC(json_len);
    if (!json_data)
    {
        AGENTRT_FREE(escaped_text);
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }
    int ret = snprintf(json_data, json_len, "{\"input\":\"%s\",\"model\":\"embedding\"}", escaped_text);
    AGENTRT_FREE(escaped_text);
    if (ret < 0 || (size_t) ret >= json_len)
    {
        AGENTRT_FREE(json_data);
        AGENTRT_FREE(chunk.data);
        curl_easy_cleanup(curl);
        return 0;
    }

    struct curl_slist *headers = NULL;
    headers                    = curl_slist_append(headers, "Content-Type: application/json");
    char auth_header[256];
    snprintf(
        auth_header, sizeof(auth_header), "Authorization: Bearer %s", g_embedder->api_key ? g_embedder->api_key : "");
    headers = curl_slist_append(headers, auth_header);
    explicit_bzero(auth_header, sizeof(auth_header));

    curl_easy_setopt(curl, CURLOPT_URL, g_embedder->base_url ? g_embedder->base_url : "https://api.deepseek.com/v1");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_data);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *) &chunk);

    CURLcode res = curl_easy_perform(curl);

    AGENTRT_FREE(json_data);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK)
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: CURL request failed (curl_code=%d, url=%s)",
                          res, g_embedder->base_url ? g_embedder->base_url : "https://api.deepseek.com/v1");
        if (chunk.data)
            AGENTRT_FREE(chunk.data);
        return 0;
    }

    cJSON *root = cJSON_Parse(chunk.data);
    if (!root)
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: JSON parse failed (response_len=%zu)", chunk.size);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    cJSON *data = cJSON_GetObjectItem(root, "data");
    if (!data || !cJSON_IsArray(data))
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: missing or invalid 'data' array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    cJSON *embedding_obj = cJSON_GetArrayItem(data, 0);
    if (!embedding_obj)
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: empty data array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }
    cJSON *embedding_arr = cJSON_GetObjectItem(embedding_obj, "embedding");
    if (!embedding_arr || !cJSON_IsArray(embedding_arr))
    {
        AGENTRT_LOG_ERROR("generate_deepseek_embedding: missing or invalid 'embedding' array in response");
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }

    size_t count = (size_t) cJSON_GetArraySize(embedding_arr);
    if (count > SIZE_MAX / sizeof(float))
    {
        cJSON_Delete(root);
        AGENTRT_FREE(chunk.data);
        return 0;
    }
    float *emb   = (float *) agentrt_malloc_array(count, sizeof(float));

    if (emb)
    {
        for (size_t i = 0; i < count; i++)
        {
            cJSON *val = cJSON_GetArrayItem(embedding_arr, i);
            emb[i]     = val ? (float) val->valuedouble : 0.0f;
        }
        *out_embedding = emb;
    }

    cJSON_Delete(root);
    AGENTRT_FREE(chunk.data);

    return emb ? count : 0;
}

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

static size_t generate_bm25_tfidf_embedding(const char           *text,
                                            float               **out_embedding,
                                            int                   dimension,
                                            embedder_instance_t  *inst)
{
    if (!text || dimension <= 0 || !inst)
    {
        AGENTRT_LOG_ERROR("generate_bm25_tfidf_embedding: invalid parameter (text=%p, dim=%d, inst=%p)",
                          (const void*)text, dimension, (void*)inst);
        return 0;
    }

    float *emb = (float *) AGENTRT_CALLOC((size_t) dimension, sizeof(float));
    if (!emb)
    {
        AGENTRT_LOG_ERROR("generate_bm25_tfidf_embedding: emb allocation failed (dim=%d)", dimension);
        return 0;
    }

    size_t text_len = strlen(text);
    if (text_len == 0)
    {
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* 1. 临时 TF 计数 + seen 标记（每文档每维度只计一次 doc_freq）*/
    uint32_t *tf   = (uint32_t *) AGENTRT_CALLOC((size_t) dimension, sizeof(uint32_t));
    uint8_t  *seen = (uint8_t  *) AGENTRT_CALLOC((size_t) dimension, sizeof(uint8_t));
    if (!tf || !seen)
    {
        AGENTRT_LOG_ERROR("generate_bm25_tfidf_embedding: tf/seen allocation failed (dim=%d)", dimension);
        AGENTRT_FREE(emb);
        AGENTRT_FREE(tf);
        AGENTRT_FREE(seen);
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
        AGENTRT_FREE(tf);
        AGENTRT_FREE(seen);
        *out_embedding = emb;
        return (size_t) dimension;
    }

    /* 3. 读取语料统计 + 计算 BM25 加权（持 lock 保证统计一致性）*/
    agentrt_mutex_lock(inst->lock);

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

    agentrt_mutex_unlock(inst->lock);

    AGENTRT_FREE(tf);
    AGENTRT_FREE(seen);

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

static size_t generate_local_embedding(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

    float *emb = (float *) AGENTRT_CALLOC(dimension, sizeof(float));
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

static size_t generate_sentence_transformers_embedding(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

    AGENTRT_LOG_WARN("Sentence-Transformers model not loaded, using hash-based fallback (no semantic quality)");

    float *emb = (float *) AGENTRT_CALLOC(dimension, sizeof(float));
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

static size_t generate_onnx_embedding(const char *text, float **out_embedding, int dimension)
{
    if (!text || dimension <= 0)
        return 0;

#ifdef AGENTRT_HAS_ONNXRUNTIME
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
        int64_t  *input_ids     = (int64_t *) AGENTRT_CALLOC(text_len, sizeof(int64_t));
        if (!input_ids)
            goto onnx_fallback;

        for (size_t i = 0; i < text_len; i++)
        {
            input_ids[i] = (int64_t) (unsigned char) text[i];
        }

        OrtMemoryInfo *mem_info = NULL;
        if (ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info) != NULL)
        {
            AGENTRT_FREE(input_ids);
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
            AGENTRT_FREE(input_ids);
            ort->ReleaseMemoryInfo(mem_info);
            goto onnx_fallback;
        }

        AGENTRT_FREE(input_ids);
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

        float *emb = (float *) agentrt_malloc_array(dimension, sizeof(float));
        if (emb)
        {
            AGENTRT_MEMCPY_SAFE(emb, output_data, dimension * sizeof(float), dimension * sizeof(float));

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

    AGENTRT_LOG_WARN("ONNX Runtime not available, using local hash fallback");
    return generate_local_embedding(text, out_embedding, dimension);
}

/* 公共 API */
agentrt_error_t agentrt_embedder_init(const char *api_key, const char *base_url, int dimension)
{
    ensure_initialized();

    if (!g_embedder)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_init: global embedder not initialized");
        return AGENTRT_ENOMEM;
    }

    if (api_key)
    {
        if (g_embedder->api_key)
            AGENTRT_FREE(g_embedder->api_key);
        g_embedder->api_key = AGENTRT_STRDUP(api_key);
    }

    if (base_url)
    {
        if (g_embedder->base_url)
            AGENTRT_FREE(g_embedder->base_url);
        g_embedder->base_url = AGENTRT_STRDUP(base_url);
    }

    if (dimension > 0)
    {
        g_embedder->dimension = dimension;
    }

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_embedder_embed_ex(const char *text,
                                           float      **out_embedding,
                                           size_t      *out_dim,
                                           int         *out_degraded)
{
    if (!text || !out_embedding || !out_dim)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_embed_ex: NULL parameter (text=%p, out_embedding=%p, out_dim=%p)",
                          (void*)text, (void*)out_embedding, (void*)out_dim);
        return AGENTRT_EINVAL;
    }

    if (out_degraded)
        *out_degraded = 0; /* 默认未降级；hash 降级时置 1（ACC-DT14）*/

    ensure_initialized();

    if (!g_embedder)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_embed_ex: global embedder not initialized");
        return AGENTRT_ENOMEM;
    }

    size_t dim = 0;
    float *emb = NULL;

    switch (g_embedder->type)
    {
    case EMBEDDER_OPENAI:
        dim = generate_openai_embedding(text, &emb);
        break;
    case EMBEDDER_DEEPSEEK:
        dim = generate_deepseek_embedding(text, &emb);
        break;
    case EMBEDDER_SENTENCE_TRANSFORMERS:
        dim = generate_sentence_transformers_embedding(text, &emb, g_embedder->dimension);
        break;
    case EMBEDDER_ONNX_RUNTIME:
        dim = generate_onnx_embedding(text, &emb, g_embedder->dimension);
        break;
    case EMBEDDER_BM25_TFIDF:
        /* P3.13: BM25+TF-IDF 语义嵌入（默认后端）*/
        dim = generate_bm25_tfidf_embedding(text, &emb, g_embedder->dimension, g_embedder);
        break;
    case EMBEDDER_LOCAL:
    default:
        dim = generate_local_embedding(text, &emb, g_embedder->dimension);
        break;
    }

    /* 降级：主后端失败且非 LOCAL 时回退到 hash（标记 degraded=1，ACC-DT14）*/
    if ((dim == 0 || !emb) && g_embedder->enable_fallback && g_embedder->type != EMBEDDER_LOCAL)
    {
        AGENTRT_LOG_WARN("Embedder backend %d failed, falling back to local hash (degraded)", g_embedder->type);
        dim = generate_local_embedding(text, &emb, g_embedder->dimension);
        if (out_degraded)
            *out_degraded = 1;
    }

    if (dim == 0 || !emb)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_embed_ex: embedding generation failed (type=%d, dim=%zu, emb=%p)",
                          g_embedder ? (int)g_embedder->type : -1, dim, (void*)emb);
        return AGENTRT_EINVAL;
    }

    *out_embedding = emb;
    *out_dim       = dim;

    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_embedder_embed(const char *text, float **out_embedding, size_t *out_dim)
{
    /* 兼容包装：不关心降级标记，委托至 embed_ex */
    return agentrt_embedder_embed_ex(text, out_embedding, out_dim, NULL);
}

void agentrt_embedder_cleanup(void)
{
    if (g_embedder)
    {
        if (g_embedder->api_key)
        {
            AGENTRT_FREE(g_embedder->api_key);
            g_embedder->api_key = NULL;
        }
        if (g_embedder->base_url)
        {
            AGENTRT_FREE(g_embedder->base_url);
            g_embedder->base_url = NULL;
        }
        if (g_embedder->model_path)
        {
            AGENTRT_FREE(g_embedder->model_path);
            g_embedder->model_path = NULL;
        }
        /* P3.13: 释放 BM25 语料统计 */
        if (g_embedder->bm25_doc_freq)
        {
            AGENTRT_FREE(g_embedder->bm25_doc_freq);
            g_embedder->bm25_doc_freq = NULL;
        }
        g_embedder->bm25_total_docs   = 0;
        g_embedder->bm25_total_tokens = 0;
        if (g_embedder->lock)
        {
            agentrt_mutex_free(g_embedder->lock);
            g_embedder->lock = NULL;
        }
        AGENTRT_FREE(g_embedder);
        g_embedder = NULL;
    }

    if (g_init_lock)
    {
        agentrt_mutex_free(g_init_lock);
        g_init_lock = NULL;
    }

    __atomic_store_n(&g_initialized, 0, __ATOMIC_RELEASE);
}

agentrt_error_t agentrt_embedder_init_ex(const agentrt_embedder_config_t *config)
{
    if (!config)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_init_ex: NULL config parameter");
        return AGENTRT_EINVAL;
    }

    ensure_initialized();
    if (!g_embedder)
    {
        AGENTRT_LOG_ERROR("agentrt_embedder_init_ex: global embedder not initialized");
        return AGENTRT_ENOMEM;
    }

    agentrt_mutex_lock(g_embedder->lock);

    int old_dim = g_embedder->dimension;
    g_embedder->type            = (embedder_type_t) config->type;
    g_embedder->dimension       = config->dimension > 0 ? config->dimension : 384;
    g_embedder->enable_fallback = config->enable_fallback;
    g_embedder->timeout_sec     = config->timeout_sec > 0 ? config->timeout_sec : 30.0f;

    /* P3.13: BM25 语料统计管理 — 维度变化或首次启用 BM25 时（重新）分配 */
    if (g_embedder->type == EMBEDDER_BM25_TFIDF)
    {
        if (!g_embedder->bm25_doc_freq || g_embedder->dimension != old_dim)
        {
            if (g_embedder->bm25_doc_freq)
                AGENTRT_FREE(g_embedder->bm25_doc_freq);
            g_embedder->bm25_doc_freq = (uint32_t *) AGENTRT_CALLOC((size_t) g_embedder->dimension, sizeof(uint32_t));
            if (!g_embedder->bm25_doc_freq)
            {
                AGENTRT_LOG_ERROR("agentrt_embedder_init_ex: bm25_doc_freq allocation failed (dim=%d)", g_embedder->dimension);
                /* 非致命：BM25 函数内会容忍 NULL doc_freq（IDF 退化为常数）*/
            }
            g_embedder->bm25_total_docs   = 0;
            g_embedder->bm25_total_tokens = 0;
        }
    }

    if (config->api_key)
    {
        if (g_embedder->api_key)
            AGENTRT_FREE(g_embedder->api_key);
        g_embedder->api_key = AGENTRT_STRDUP(config->api_key);
    }

    if (config->base_url)
    {
        if (g_embedder->base_url)
            AGENTRT_FREE(g_embedder->base_url);
        g_embedder->base_url = AGENTRT_STRDUP(config->base_url);
    }

    if (config->model_path)
    {
        if (g_embedder->model_path)
            AGENTRT_FREE(g_embedder->model_path);
        g_embedder->model_path = AGENTRT_STRDUP(config->model_path);
    }

    agentrt_mutex_unlock(g_embedder->lock);
    return AGENTRT_SUCCESS;
}

agentrt_error_t agentrt_embedder_set_type(agentrt_embedder_type_t type)
{
    ensure_initialized();
    if (!g_embedder)
        return AGENTRT_ENOMEM;

    agentrt_mutex_lock(g_embedder->lock);
    g_embedder->type = (embedder_type_t) type;

    /* P3.13: 切换到 BM25 时确保语料统计已分配 */
    if (g_embedder->type == EMBEDDER_BM25_TFIDF && !g_embedder->bm25_doc_freq)
    {
        g_embedder->bm25_doc_freq = (uint32_t *) AGENTRT_CALLOC((size_t) g_embedder->dimension, sizeof(uint32_t));
        if (!g_embedder->bm25_doc_freq)
            AGENTRT_LOG_ERROR("agentrt_embedder_set_type: bm25_doc_freq allocation failed (dim=%d)", g_embedder->dimension);
        g_embedder->bm25_total_docs   = 0;
        g_embedder->bm25_total_tokens = 0;
    }

    agentrt_mutex_unlock(g_embedder->lock);

    return AGENTRT_SUCCESS;
}

agentrt_embedder_type_t agentrt_embedder_get_type(void)
{
    if (!g_embedder)
        return AGENTRT_EMBEDDER_LOCAL;
    return (agentrt_embedder_type_t) g_embedder->type;
}
