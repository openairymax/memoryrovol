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

#ifdef AGENTRT_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

static agentrt_error_t config_set_defaults(agentrt_memoryrov_config_t *cfg)
{
    if (!cfg)
        return AGENTRT_EINVAL;

    cfg->raw_storage_path = AGENTRT_STRDUP("./data/memoryrovol/raw");
    if (!cfg->raw_storage_path)
        goto fail;
    cfg->index_path = AGENTRT_STRDUP("./data/memoryrovol/index");
    if (!cfg->index_path)
        goto fail;
    cfg->relation_db_path = AGENTRT_STRDUP("./data/memoryrovol/relation.db");
    if (!cfg->relation_db_path)
        goto fail;
    cfg->pattern_storage_path = AGENTRT_STRDUP("./data/memoryrovol/patterns");
    if (!cfg->pattern_storage_path)
        goto fail;
    cfg->embedding_model = AGENTRT_STRDUP("default");
    if (!cfg->embedding_model)
        goto fail;
    cfg->llm_model = AGENTRT_STRDUP("default");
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

    return AGENTRT_SUCCESS;

fail:
    agentrt_memoryrov_config_free(cfg);
    return AGENTRT_ENOMEM;
}

agentrt_error_t agentrt_memoryrov_config_load(const char *file_path, agentrt_memoryrov_config_t **out_config)
{

    if (!file_path || !out_config)
        return AGENTRT_EINVAL;

    {
        FILE *check_fp = fopen(file_path, "r");
        if (!check_fp)
            return AGENTRT_EIO;
        fclose(check_fp);
    }

    *out_config = (agentrt_memoryrov_config_t *) AGENTRT_CALLOC(1, sizeof(agentrt_memoryrov_config_t));
    if (!*out_config)
        return AGENTRT_ENOMEM;

    agentrt_error_t err = config_set_defaults(*out_config);
    if (err != AGENTRT_SUCCESS)
    {
        AGENTRT_FREE(*out_config);
        *out_config = NULL;
        return err;
    }

#ifdef AGENTRT_HAS_CJSON
    FILE *fp = fopen(file_path, "r");
    if (!fp)
    {
        AGENTRT_LOG_WARN("Config file not found: %s", file_path);
        AGENTRT_FREE(*out_config);
        *out_config = NULL;
        return AGENTRT_EIO;
    }

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0 || fsize > 1024 * 1024)
    {
        fclose(fp);
        AGENTRT_LOG_WARN("Invalid config file size: %ld", fsize);
        agentrt_memoryrov_config_free(*out_config);
        AGENTRT_FREE(*out_config);
        *out_config = NULL;
        return AGENTRT_EIO;
    }

    char *json_str = (char *) AGENTRT_MALLOC((size_t) fsize + 1);
    if (!json_str)
    {
        fclose(fp);
        return AGENTRT_ENOMEM;
    }

    size_t nread    = fread(json_str, 1, (size_t) fsize, fp);
    json_str[nread] = '\0';
    fclose(fp);

    cJSON *root = cJSON_Parse(json_str);
    AGENTRT_FREE(json_str);

    if (!root)
    {
        AGENTRT_LOG_WARN("Failed to parse JSON config: %s", file_path);
        agentrt_memoryrov_config_free(*out_config);
        AGENTRT_FREE(*out_config);
        *out_config = NULL;
        return AGENTRT_EINVAL;
    }

    cJSON *item;

    item = cJSON_GetObjectItem(root, "raw_storage_path");
    if (item && cJSON_IsString(item))
    {
        AGENTRT_FREE((*out_config)->raw_storage_path);
        (*out_config)->raw_storage_path = AGENTRT_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "index_path");
    if (item && cJSON_IsString(item))
    {
        AGENTRT_FREE((*out_config)->index_path);
        (*out_config)->index_path = AGENTRT_STRDUP(item->valuestring);
    }

    /* === C8: 解析 metadata_db_path（元数据 DB 持久化路径）=== */
    item = cJSON_GetObjectItem(root, "metadata_db_path");
    if (item && cJSON_IsString(item))
    {
        AGENTRT_FREE((*out_config)->metadata_db_path);
        (*out_config)->metadata_db_path = AGENTRT_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "embedding_model");
    if (item && cJSON_IsString(item))
    {
        AGENTRT_FREE((*out_config)->embedding_model);
        (*out_config)->embedding_model = AGENTRT_STRDUP(item->valuestring);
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
    AGENTRT_LOG_INFO("cJSON not available, using default config for: %s", file_path);
#endif

    return AGENTRT_SUCCESS;
}

void agentrt_memoryrov_config_free(agentrt_memoryrov_config_t *cfg)
{
    if (!cfg)
        return;

    AGENTRT_FREE(cfg->raw_storage_path);
    AGENTRT_FREE(cfg->index_path);
    AGENTRT_FREE(cfg->relation_db_path);
    AGENTRT_FREE(cfg->pattern_storage_path);
    AGENTRT_FREE(cfg->metadata_db_path);
    AGENTRT_FREE(cfg->embedding_model);
    AGENTRT_FREE(cfg->llm_model);
    AGENTRT_MEMSET(cfg, 0, sizeof(agentrt_memoryrov_config_t));
    AGENTRT_FREE(cfg);
}

agentrt_error_t agentrt_memoryrov_config_default(agentrt_memoryrov_config_t **out_config)
{

    if (!out_config)
        return AGENTRT_EINVAL;

    *out_config = (agentrt_memoryrov_config_t *) AGENTRT_CALLOC(1, sizeof(agentrt_memoryrov_config_t));
    if (!*out_config)
        return AGENTRT_ENOMEM;

    return config_set_defaults(*out_config);
}
