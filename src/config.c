/**
 * @file config.c
 * @brief MemoryRovol 配置管理实现
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 提供 JSON 配置加载、默认配置生成和配置资源释放功能。
 * 支持 HNSW 索引（768维默认）和艾宾浩斯遗忘策略。
 */

#include "../include/config.h"

#include "memory_compat.h"
#include "string_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef AGENTOS_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

static agentos_error_t config_set_defaults(agentos_memoryrov_config_t *cfg)
{
    if (!cfg)
        return AGENTOS_EINVAL;

    cfg->raw_storage_path = AGENTOS_STRDUP("./data/memoryrovol/raw");
    if (!cfg->raw_storage_path)
        goto fail;
    cfg->index_path = AGENTOS_STRDUP("./data/memoryrovol/index");
    if (!cfg->index_path)
        goto fail;
    cfg->relation_db_path = AGENTOS_STRDUP("./data/memoryrovol/relation.db");
    if (!cfg->relation_db_path)
        goto fail;
    cfg->pattern_storage_path = AGENTOS_STRDUP("./data/memoryrovol/patterns");
    if (!cfg->pattern_storage_path)
        goto fail;
    cfg->embedding_model = AGENTOS_STRDUP("default");
    if (!cfg->embedding_model)
        goto fail;
    cfg->llm_model = AGENTOS_STRDUP("default");
    if (!cfg->llm_model)
        goto fail;

    cfg->embedding_dim = 768;
    cfg->index_type    = 2;
    cfg->hnsw_m        = 16;
    cfg->ivf_nlist     = 100;

    cfg->binder_q    = 8;
    cfg->use_complex = 0;

    cfg->pattern_min_support   = 3;
    cfg->pattern_confidence    = 0.65;
    cfg->pattern_mine_interval = 300;

    cfg->retrieval_max_candidates = 50;
    cfg->retrieval_threshold      = 0.3f;
    cfg->attractor_iterations     = 10;
    cfg->attractor_damping        = 1.0f;

    cfg->forget_strategy       = 0;
    cfg->forget_lambda         = 0.1;
    cfg->forget_threshold      = 0.3;
    cfg->forget_check_interval = 3600;

    return AGENTOS_SUCCESS;

fail:
    agentos_memoryrov_config_free(cfg);
    return AGENTOS_ENOMEM;
}

agentos_error_t agentos_memoryrov_config_load(const char *file_path, agentos_memoryrov_config_t **out_config)
{

    if (!file_path || !out_config)
        return AGENTOS_EINVAL;

    {
        FILE *check_fp = fopen(file_path, "r");
        if (!check_fp)
            return AGENTOS_EIO;
        fclose(check_fp);
    }

    *out_config = (agentos_memoryrov_config_t *) AGENTOS_CALLOC(1, sizeof(agentos_memoryrov_config_t));
    if (!*out_config)
        return AGENTOS_ENOMEM;

    agentos_error_t err = config_set_defaults(*out_config);
    if (err != AGENTOS_SUCCESS)
    {
        AGENTOS_FREE(*out_config);
        *out_config = NULL;
        return err;
    }

#ifdef AGENTOS_HAS_CJSON
    FILE *fp = fopen(file_path, "r");
    if (!fp)
    {
        AGENTOS_LOG_WARN("Config file not found: %s", file_path);
        AGENTOS_FREE(*out_config);
        *out_config = NULL;
        return AGENTOS_EIO;
    }

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0 || fsize > 1024 * 1024)
    {
        fclose(fp);
        AGENTOS_LOG_WARN("Invalid config file size: %ld", fsize);
        agentos_memoryrov_config_free(*out_config);
        AGENTOS_FREE(*out_config);
        *out_config = NULL;
        return AGENTOS_EIO;
    }

    char *json_str = (char *) AGENTOS_MALLOC((size_t) fsize + 1);
    if (!json_str)
    {
        fclose(fp);
        return AGENTOS_ENOMEM;
    }

    size_t nread    = fread(json_str, 1, (size_t) fsize, fp);
    json_str[nread] = '\0';
    fclose(fp);

    cJSON *root = cJSON_Parse(json_str);
    AGENTOS_FREE(json_str);

    if (!root)
    {
        AGENTOS_LOG_WARN("Failed to parse JSON config: %s", file_path);
        agentos_memoryrov_config_free(*out_config);
        AGENTOS_FREE(*out_config);
        *out_config = NULL;
        return AGENTOS_EINVAL;
    }

    cJSON *item;

    item = cJSON_GetObjectItem(root, "raw_storage_path");
    if (item && cJSON_IsString(item))
    {
        AGENTOS_FREE((*out_config)->raw_storage_path);
        (*out_config)->raw_storage_path = AGENTOS_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "index_path");
    if (item && cJSON_IsString(item))
    {
        AGENTOS_FREE((*out_config)->index_path);
        (*out_config)->index_path = AGENTOS_STRDUP(item->valuestring);
    }

    /* === C8: 解析 metadata_db_path（元数据 DB 持久化路径）=== */
    item = cJSON_GetObjectItem(root, "metadata_db_path");
    if (item && cJSON_IsString(item))
    {
        AGENTOS_FREE((*out_config)->metadata_db_path);
        (*out_config)->metadata_db_path = AGENTOS_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "embedding_model");
    if (item && cJSON_IsString(item))
    {
        AGENTOS_FREE((*out_config)->embedding_model);
        (*out_config)->embedding_model = AGENTOS_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "embedding_dim");
    if (item && cJSON_IsNumber(item))
    {
        (*out_config)->embedding_dim = (uint32_t) item->valuedouble;
    }

    item = cJSON_GetObjectItem(root, "index_type");
    if (item && cJSON_IsNumber(item))
    {
        (*out_config)->index_type = (uint32_t) item->valuedouble;
    }

    item = cJSON_GetObjectItem(root, "hnsw_m");
    if (item && cJSON_IsNumber(item))
    {
        (*out_config)->hnsw_m = (uint32_t) item->valuedouble;
    }

    item = cJSON_GetObjectItem(root, "forget_lambda");
    if (item && cJSON_IsNumber(item))
    {
        (*out_config)->forget_lambda = item->valuedouble;
    }

    item = cJSON_GetObjectItem(root, "forget_threshold");
    if (item && cJSON_IsNumber(item))
    {
        (*out_config)->forget_threshold = item->valuedouble;
    }

    cJSON_Delete(root);
#else
    AGENTOS_LOG_INFO("cJSON not available, using default config for: %s", file_path);
#endif

    return AGENTOS_SUCCESS;
}

void agentos_memoryrov_config_free(agentos_memoryrov_config_t *cfg)
{
    if (!cfg)
        return;

    AGENTOS_FREE(cfg->raw_storage_path);
    AGENTOS_FREE(cfg->index_path);
    AGENTOS_FREE(cfg->relation_db_path);
    AGENTOS_FREE(cfg->pattern_storage_path);
    AGENTOS_FREE(cfg->metadata_db_path);
    AGENTOS_FREE(cfg->embedding_model);
    AGENTOS_FREE(cfg->llm_model);
    AGENTOS_MEMSET(cfg, 0, sizeof(agentos_memoryrov_config_t));
    AGENTOS_FREE(cfg);
}

agentos_error_t agentos_memoryrov_config_default(agentos_memoryrov_config_t **out_config)
{

    if (!out_config)
        return AGENTOS_EINVAL;

    *out_config = (agentos_memoryrov_config_t *) AGENTOS_CALLOC(1, sizeof(agentos_memoryrov_config_t));
    if (!*out_config)
        return AGENTOS_ENOMEM;

    return config_set_defaults(*out_config);
}
