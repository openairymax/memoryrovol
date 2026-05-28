/**
 * @file prune.c
 * @brief 遗忘裁剪实现（联�?L2 删除�?
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "../include/layer1_raw.h"
#include "../include/layer2_feature.h"
#include "agentos.h"
#include "forgetting_internal.h"
#include "license.h"

#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"

agentos_error_t agentos_forgetting_prune(agentos_forgetting_engine_t *engine, uint32_t *out_pruned_count)
{

    if (!MR_LICENSE_CHECK(AGENTOS_FEATURE_FORGETTING))
        return AGENTOS_ELICENSE;
    if (!engine)
        return AGENTOS_EINVAL;

    agentos_mutex_lock(engine->lock);

    if (!engine->meta_db)
    {
        agentos_mutex_unlock(engine->lock);
        if (out_pruned_count)
            *out_pruned_count = 0;
        return AGENTOS_SUCCESS;
    }

    char          **all_ids = NULL;
    size_t          count   = 0;
    agentos_error_t err     = agentos_layer1_raw_list_ids(engine->layer1, &all_ids, &count);
    if (err != AGENTOS_SUCCESS)
    {
        agentos_mutex_unlock(engine->lock);
        return err;
    }

    uint32_t pruned = 0;
    for (size_t i = 0; i < count; i++)
    {
        float weight = 0.0f;
        if (agentos_forgetting_get_weight(engine, all_ids[i], &weight) == AGENTOS_SUCCESS)
        {
            if (weight < engine->manager.threshold)
            {
                if (engine->layer2)
                {
                    agentos_layer2_feature_remove(engine->layer2, all_ids[i]);
                }
                if (agentos_layer1_raw_delete(engine->layer1, all_ids[i]) == AGENTOS_SUCCESS)
                {
                    pruned++;
                }
            }
        }
    }

    agentos_free_string_array(all_ids, count);
    agentos_mutex_unlock(engine->lock);
    if (out_pruned_count)
        *out_pruned_count = pruned;
    return AGENTOS_SUCCESS;
}
