/**
 * @file graph_path.c
 * @brief L3 知识图谱路径查找与 BFS 单元
 * Copyright (c) 2026 SPHARX Ltd. All Rights Reserved.
 *
 * 自 graph.c 拆出的单元（§45.64），逐字搬运，契约与行为不变。
 */

#include "graph_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <string.h>
/* BFS 路径长度上限（本单元私有：只在 BFS 搜索与重建中使用） */
#define MAX_PATH_LENGTH 100

/* ========== BFS 路径节点 ========== */
/**
 * @brief BFS路径节点（用于路径查找）
 */
typedef struct
{
    char *id;
    char *prev;
} path_node_t;

/**
 * @brief BFS 搜索核心逻辑
 */
static airy_err_t perform_bfs_search(
    airy_mr_kg_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, int *in_queue, char **queue);

/**
 * @brief 从BFS结果重构路径
 */
static char **reconstruct_path_from_bfs(
    airy_mr_kg_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, size_t *path_len);

/**
 * @brief BFS 查找最短路径
 */
airy_err_t airy_mr_kg_find_path(
    airy_mr_kg_t *kg, const char *from_id, const char *to_id, char ***out_path, size_t *out_path_length)
{
    if (!kg || !from_id || !to_id || !out_path || !out_path_length)
    {
        AIRY_LOG_ERROR("airy_mr_kg_find_path: NULL parameter (kg=%p, from_id=%p, to_id=%p, out_path=%p, out_path_length=%p)",
                          (void*)kg, (void*)from_id, (void*)to_id, (void*)out_path, (void*)out_path_length);
        return AIRY_EINVAL;
    }
    if (!MR_LICENSE_CHECK(AIRY_FEATURE_L3_STRUCTURE))
        return AIRY_ELICENSE;

    if (strcmp(from_id, to_id) == 0)
    {
        *out_path = (char **) AIRY_CALLOC(1, sizeof(char *));
        if (!*out_path)
            return AIRY_ENOMEM;
        (*out_path)[0] = AIRY_STRDUP(from_id);
        if (!(*out_path)[0])
        {
            AIRY_FREE(*out_path);
            *out_path = NULL;
            return AIRY_ENOMEM;
        }
        *out_path_length = 1;
        return AIRY_SUCCESS;
    }

    airy_mr_mutex_lock(kg->mutex);

    size_t start_idx = kg_find_index(kg, from_id);
    size_t end_idx   = kg_find_index(kg, to_id);

    if (start_idx == SIZE_MAX || end_idx == SIZE_MAX)
    {
        airy_mr_mutex_unlock(kg->mutex);
        return AIRY_ENOENT;
    }

    path_node_t *visited  = (path_node_t *) AIRY_CALLOC(kg->entity_count, sizeof(path_node_t));
    int         *in_queue = (int *) AIRY_CALLOC(kg->entity_count, sizeof(int));
    char       **queue    = (char **) AIRY_CALLOC(kg->entity_count, sizeof(char *));

    if (!visited || !in_queue || !queue)
    {
        AIRY_LOG_ERROR("airy_mr_kg_find_path: failed to allocate BFS arrays (entity_count=%zu)", kg->entity_count);
        airy_mr_mutex_unlock(kg->mutex);
        AIRY_FREE(visited);
        AIRY_FREE(in_queue);
        AIRY_FREE(queue);
        return AIRY_ENOMEM;
    }

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        in_queue[i]     = 0;
        visited[i].id   = NULL;
        visited[i].prev = NULL;
    }

    airy_err_t err = perform_bfs_search(kg, start_idx, end_idx, visited, in_queue, queue);

    if (err == AIRY_SUCCESS)
    {
        *out_path = reconstruct_path_from_bfs(kg, start_idx, end_idx, visited, out_path_length);
        if (!*out_path)
        {
            err = AIRY_ENOMEM;
        }
    }
    else
    {
        *out_path        = NULL;
        *out_path_length = 0;
    }

    for (size_t i = 0; i < kg->entity_count; i++)
    {
        if (visited[i].id)
            AIRY_FREE(visited[i].id);
        if (visited[i].prev)
            AIRY_FREE(visited[i].prev);
    }
    AIRY_FREE(visited);
    AIRY_FREE(in_queue);
    AIRY_FREE(queue);

    airy_mr_mutex_unlock(kg->mutex);

    return err;
}

/**
 * @brief 初始化BFS搜索状态
 */
static airy_err_t initialize_bfs_state(
    airy_mr_kg_t *kg, size_t start_idx, char **queue, int *in_queue, path_node_t *visited)
{
    char *start_id = AIRY_STRDUP(kg->entities[start_idx]->id);
    if (!start_id)
    {
        return AIRY_ENOMEM;
    }

    queue[0]            = start_id;
    in_queue[start_idx] = 1;

    visited[start_idx].id = AIRY_STRDUP(kg->entities[start_idx]->id);
    if (!visited[start_idx].id)
    {
        AIRY_FREE(start_id);
        return AIRY_ENOMEM;
    }

    return AIRY_SUCCESS;
}

/**
 * @brief 探索当前节点的邻居
 */
static int explore_neighbors(airy_mr_kg_t *kg,
                             size_t                     current_idx,
                             size_t                     end_idx,
                             int                       *in_queue,
                             path_node_t               *visited,
                             char                     **queue,
                             size_t                    *queue_back,
                             const char                *current)
{
    entity_node_t      *node  = kg->entities[current_idx];
    airy_mr_relation_t *rel   = node->relations;
    int                 found = 0;

    while (rel && !found)
    {
        size_t neighbor_idx = kg_find_index(kg, rel->to_id);
        if (neighbor_idx != SIZE_MAX && !in_queue[neighbor_idx])
        {
            char *neighbor_id = AIRY_STRDUP(rel->to_id);
            if (!neighbor_id)
            {
                rel = rel->next;
                continue;
            }

            queue[(*queue_back)++] = neighbor_id;
            in_queue[neighbor_idx] = 1;

            visited[neighbor_idx].id   = AIRY_STRDUP(rel->to_id);
            visited[neighbor_idx].prev = AIRY_STRDUP(current);
            if (!visited[neighbor_idx].id || !visited[neighbor_idx].prev)
            {
                if (visited[neighbor_idx].id)
                {
                    AIRY_FREE(visited[neighbor_idx].id);
                    visited[neighbor_idx].id = NULL;
                }
                if (visited[neighbor_idx].prev)
                {
                    AIRY_FREE(visited[neighbor_idx].prev);
                    visited[neighbor_idx].prev = NULL;
                }
                rel = rel->next;
                continue;
            }

            if (neighbor_idx == end_idx)
            {
                found = 1;
            }
        }
        rel = rel->next;
    }

    return found;
}

/**
 * @brief 处理BFS队列中的当前节点
 */
static int process_current_node(airy_mr_kg_t *kg,
                                size_t                     end_idx,
                                int                       *in_queue,
                                path_node_t               *visited,
                                char                     **queue,
                                size_t                    *queue_front,
                                size_t                    *queue_back,
                                char                      *current)
{
    (void)queue_front;
    size_t current_idx = kg_find_index(kg, current);

    if (current_idx == SIZE_MAX)
    {
        AIRY_FREE(current);
        return 0;
    }

    int found = explore_neighbors(kg, current_idx, end_idx, in_queue, visited, queue, queue_back, current);

    AIRY_FREE(current);
    return found;
}

/**
 * @brief BFS 搜索核心逻辑实现
 */
static airy_err_t perform_bfs_search(
    airy_mr_kg_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, int *in_queue, char **queue)
{
    size_t queue_front = 0, queue_back = 0;
    int    found = 0;

    airy_err_t init_err = initialize_bfs_state(kg, start_idx, queue, in_queue, visited);
    if (init_err != AIRY_SUCCESS)
    {
        return init_err;
    }

    queue_back = 1;

    while (queue_front < queue_back && !found)
    {
        char *current = queue[queue_front++];
        found         = process_current_node(kg, end_idx, in_queue, visited, queue, &queue_front, &queue_back, current);
    }

    if (found)
    {
        return AIRY_SUCCESS;
    }
    return AIRY_ENOENT;
}

/**
 * @brief 从终点回溯提取路径到临时数组
 */
static size_t extract_path_to_temp(
    airy_mr_kg_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, char **temp_path)
{
    char  *current = AIRY_STRDUP(kg->entities[end_idx]->id);
    size_t idx     = 0;

    if (!current)
    {
        return 0;
    }

    while (current && strcmp(current, kg->entities[start_idx]->id) != 0)
    {
        if (idx >= MAX_PATH_LENGTH)
        {
            AIRY_FREE(current);
            goto cleanup;
        }

        size_t current_idx = kg_find_index(kg, current);
        if (current_idx == SIZE_MAX || !visited[current_idx].id || strcmp(visited[current_idx].id, current) != 0)
        {
            AIRY_FREE(current);
            goto cleanup;
        }

        char *node_copy = AIRY_STRDUP(current);
        if (!node_copy)
        {
            AIRY_FREE(current);
            goto cleanup;
        }
        temp_path[idx++] = node_copy;

        char *prev = visited[current_idx].prev;
        AIRY_FREE(current);

        if (prev)
        {
            current = AIRY_STRDUP(prev);
            if (!current)
            {
                goto cleanup;
            }
        }
        else
        {
            current = NULL;
        }
    }

    if (current && strcmp(current, kg->entities[start_idx]->id) == 0)
    {
        if (idx < MAX_PATH_LENGTH)
        {
            char *start_copy = AIRY_STRDUP(kg->entities[start_idx]->id);
            if (!start_copy)
            {
                AIRY_FREE(current);
                goto cleanup;
            }
            temp_path[idx++] = start_copy;
        }
        AIRY_FREE(current);
    }
    else if (current)
    {
        AIRY_FREE(current);
    }

    return idx;

cleanup:
    /* 清理已分配的字符串 */
    for (size_t i = 0; i < idx; i++)
    {
        if (temp_path[i])
        {
            AIRY_FREE(temp_path[i]);
            temp_path[i] = NULL;
        }
    }
    return 0;
}

/**
 * @brief 构建反转后的最终路径
 */
static char **build_reversed_path(char **temp_path, size_t idx, size_t *path_len)
{
    if (idx == 0)
    {
        *path_len = 0;
        return NULL;
    }

    char **path = (char **) AIRY_CALLOC(idx, sizeof(char *));
    if (!path)
    {
        *path_len = 0;
        return NULL;
    }

    for (size_t i = 0; i < idx; i++)
    {
        path[i] = temp_path[idx - 1 - i];
    }

    *path_len = idx;
    return path;
}

/**
 * @brief 从BFS结果重构路径实现
 */
static char **reconstruct_path_from_bfs(
    airy_mr_kg_t *kg, size_t start_idx, size_t end_idx, path_node_t *visited, size_t *path_len)
{
    char **path = NULL;
    *path_len   = 0;

    char **temp_path = (char **) AIRY_CALLOC(MAX_PATH_LENGTH, sizeof(char *));
    if (!temp_path)
    {
        return NULL;
    }

    size_t idx = extract_path_to_temp(kg, start_idx, end_idx, visited, temp_path);
    if (idx == 0)
    {
        AIRY_FREE(temp_path);
        return NULL;
    }

    path = build_reversed_path(temp_path, idx, path_len);

    AIRY_FREE(temp_path);
    return path;
}
