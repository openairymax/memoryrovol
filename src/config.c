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

#ifdef AIRY_HAS_CJSON
    #include <cjson/cJSON.h>
#endif

/**
 * @brief 构建 memoryrovol 运行时数据子路径（AIRY_HOME 感知）。
 *
 * 遵循「运行时数据路径收敛约定」（2026-08-08）：全部运行时产物
 * 收敛于 AIRY_HOME（默认 $HOME/.airymaxrt，env AIRY_HOME 覆盖），
 * 禁止写入源码树或任意 CWD。解析优先级与 platform 层一致：
 *   1. $AIRY_HOME/data/memoryrovol/<sub>
 *   2. $HOME/.airymaxrt/data/memoryrovol/<sub>
 *   3. data/memoryrovol/<sub>（无 HOME 极端环境的最后兜底）
 * @param sub 子目录/文件名（如 "raw"、"index"）
 * @return AIRY_STRDUP 的新串，调用者负责释放；失败返回 NULL
 */
static char *config_data_path(const char *sub)
{
    char buf[AIRY_PATH_MAX];
    const char *home = getenv("AIRY_HOME");
    const char *user_home;

    if (home && home[0] != '\0') {
        snprintf(buf, sizeof(buf), "%s/%s/memoryrovol/%s",
                 home, AIRY_HOME_SUBDIR_DATA, sub);
    } else {
        user_home = getenv("HOME");
        if (user_home && user_home[0] != '\0') {
            snprintf(buf, sizeof(buf), "%s/%s/%s/memoryrovol/%s",
                     user_home, AIRY_DEFAULT_HOME_DIR, AIRY_HOME_SUBDIR_DATA, sub);
        } else {
            snprintf(buf, sizeof(buf), "%s/memoryrovol/%s",
                     AIRY_HOME_SUBDIR_DATA, sub);
        }
    }

    if (buf[0] == '\0')
        return NULL;
    return AIRY_STRDUP(buf);
}

static airy_err_t config_set_defaults(airy_mr_config_t *cfg)
{
    if (!cfg)
        return AIRY_EINVAL;

    cfg->raw_storage_path = config_data_path("raw");
    if (!cfg->raw_storage_path)
        goto fail;
    cfg->index_path = config_data_path("index");
    if (!cfg->index_path)
        goto fail;
    cfg->relation_db_path = config_data_path("relation.db");
    if (!cfg->relation_db_path)
        goto fail;
    cfg->pattern_storage_path = config_data_path("patterns");
    if (!cfg->pattern_storage_path)
        goto fail;
    cfg->embedding_model = AIRY_STRDUP("default");
    if (!cfg->embedding_model)
        goto fail;
    cfg->llm_model = AIRY_STRDUP("default");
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

    return AIRY_SUCCESS;

fail:
    airy_mr_config_free(cfg);
    return AIRY_ENOMEM;
}

airy_err_t airy_mr_config_load(const char *file_path, airy_mr_config_t **out_config)
{

    if (!file_path || !out_config)
        return AIRY_EINVAL;

    {
        FILE *check_fp = fopen(file_path, "r");
        if (!check_fp)
            return AIRY_EIO;
        fclose(check_fp);
    }

    *out_config = (airy_mr_config_t *) AIRY_CALLOC(1, sizeof(airy_mr_config_t));
    if (!*out_config)
        return AIRY_ENOMEM;

    airy_err_t err = config_set_defaults(*out_config);
    if (err != AIRY_SUCCESS)
    {
        AIRY_FREE(*out_config);
        *out_config = NULL;
        return err;
    }

#ifdef AIRY_HAS_CJSON
    FILE *fp = fopen(file_path, "r");
    if (!fp)
    {
        AIRY_LOG_WARN("Config file not found: %s", file_path);
        AIRY_FREE(*out_config);
        *out_config = NULL;
        return AIRY_EIO;
    }

    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);

    if (fsize <= 0 || fsize > 1024 * 1024)
    {
        fclose(fp);
        AIRY_LOG_WARN("Invalid config file size: %ld", fsize);
        airy_mr_config_free(*out_config);
        AIRY_FREE(*out_config);
        *out_config = NULL;
        return AIRY_EIO;
    }

    char *json_str = (char *) AIRY_MALLOC((size_t) fsize + 1);
    if (!json_str)
    {
        fclose(fp);
        return AIRY_ENOMEM;
    }

    size_t nread    = fread(json_str, 1, (size_t) fsize, fp);
    json_str[nread] = '\0';
    fclose(fp);

    cJSON *root = cJSON_Parse(json_str);
    AIRY_FREE(json_str);

    if (!root)
    {
        AIRY_LOG_WARN("Failed to parse JSON config: %s", file_path);
        airy_mr_config_free(*out_config);
        AIRY_FREE(*out_config);
        *out_config = NULL;
        return AIRY_EINVAL;
    }

    cJSON *item;

    item = cJSON_GetObjectItem(root, "raw_storage_path");
    if (item && cJSON_IsString(item))
    {
        AIRY_FREE((*out_config)->raw_storage_path);
        (*out_config)->raw_storage_path = AIRY_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "index_path");
    if (item && cJSON_IsString(item))
    {
        AIRY_FREE((*out_config)->index_path);
        (*out_config)->index_path = AIRY_STRDUP(item->valuestring);
    }

    /* === C8: 解析 metadata_db_path（元数据 DB 持久化路径）=== */
    item = cJSON_GetObjectItem(root, "metadata_db_path");
    if (item && cJSON_IsString(item))
    {
        AIRY_FREE((*out_config)->metadata_db_path);
        (*out_config)->metadata_db_path = AIRY_STRDUP(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "embedding_model");
    if (item && cJSON_IsString(item))
    {
        AIRY_FREE((*out_config)->embedding_model);
        (*out_config)->embedding_model = AIRY_STRDUP(item->valuestring);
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
    AIRY_LOG_INFO("cJSON not available, using default config for: %s", file_path);
#endif

    return AIRY_SUCCESS;
}

void airy_mr_config_free(airy_mr_config_t *cfg)
{
    if (!cfg)
        return;

    AIRY_FREE(cfg->raw_storage_path);
    AIRY_FREE(cfg->index_path);
    AIRY_FREE(cfg->relation_db_path);
    AIRY_FREE(cfg->pattern_storage_path);
    AIRY_FREE(cfg->metadata_db_path);
    AIRY_FREE(cfg->embedding_model);
    AIRY_FREE(cfg->llm_model);
    AIRY_MEMSET(cfg, 0, sizeof(airy_mr_config_t));
    AIRY_FREE(cfg);
}

airy_err_t airy_mr_config_default(airy_mr_config_t **out_config)
{

    if (!out_config)
        return AIRY_EINVAL;

    *out_config = (airy_mr_config_t *) AIRY_CALLOC(1, sizeof(airy_mr_config_t));
    if (!*out_config)
        return AIRY_ENOMEM;

    return config_set_defaults(*out_config);
}
