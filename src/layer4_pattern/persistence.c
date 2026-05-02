/**
 * @file persistence.c
 * @brief L4 模式层持久性计算器（基于Ripser�?
 * @copyright (c) 2026 SPHARX. All Rights Reserved.
 */

#include "layer4_internal.h"
#include "persistence.h"
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "memory_compat.h"
#include "string_compat.h"
#include <string.h>
#include <math.h>

#ifdef HAVE_RIPSER
#include <ripser.h>
#endif

typedef struct {
    agentos_persistence_feature_t** features;
    size_t count;
    size_t capacity;
} feature_collector_t;

#ifdef HAVE_RIPSER
static void ripser_callback(double birth, double death, int dim, void* user) {
    feature_collector_t* col = (feature_collector_t*)user;
    collector_add(col, dim, birth, death);
}
#endif

/**
 * @brief 向特征收集器添加一个持久化特征点（birth-death 对）
 *
 * @param col 特征收集器指针
 * @param dim 拓扑维度
 * @param birth 出生时间
 * @param death 死亡时间（持久化特征 death > birth）
 */
void collector_add(feature_collector_t* col, int dim, double birth, double death) {
    if (!col || dim < 0 || death <= birth) return;

    if (col->count >= col->capacity) {
        size_t new_cap = col->capacity == 0 ? 16 : col->capacity * 2;
        agentos_persistence_feature_t** new_features = (agentos_persistence_feature_t**)
            AGENTOS_REALLOC(col->features, new_cap * sizeof(agentos_persistence_feature_t*));
        if (!new_features) return;
        col->features = new_features;
        col->capacity = new_cap;
    }

    agentos_persistence_feature_t* feat = (agentos_persistence_feature_t*)
        AGENTOS_CALLOC(1, sizeof(agentos_persistence_feature_t));
    if (!feat) return;

    feat->dimension = dim;
    feat->birth = birth;
    feat->death = death;
    feat->persistence = death - birth;

    col->features[col->count] = feat;
    col->count++;
}

agentos_error_t agentos_persistence_calculator_create(
    const void* manager,
    agentos_persistence_calculator_t** out_calc) {

    if (!out_calc) return AGENTOS_EINVAL;
    agentos_persistence_calculator_t* calc = (agentos_persistence_calculator_t*)AGENTOS_CALLOC(1, sizeof(agentos_persistence_calculator_t));
    if (!calc) return AGENTOS_ENOMEM;

    calc->noise_factor = 3.0;
    calc->max_dim = 2;
    calc->lock = agentos_mutex_create();
    if (!calc->lock) {
        AGENTOS_FREE(calc);
        return AGENTOS_ENOMEM;
    }

    *out_calc = calc;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_calculator_destroy(agentos_persistence_calculator_t* calc) {
    if (!calc) return;
    if (calc->lock) agentos_mutex_destroy(calc->lock);
    AGENTOS_FREE(calc);
}

agentos_error_t agentos_persistence_calculator_compute(
    agentos_persistence_calculator_t* calc,
    const float* distance_matrix,
    size_t n,
    agentos_persistence_feature_t*** out_features,
    size_t* out_count) {

    if (!calc || !distance_matrix || n == 0 || !out_features || !out_count)
        return AGENTOS_EINVAL;

    feature_collector_t collector = {0};

#ifdef HAVE_RIPSER
    // 配置Ripser
    ripser_parameters params;
    params.coeff = 2;
    params.maxdim = calc->max_dim;
    params.threshold = 1e30;
    params.do_cocycles = 0;
    params.do_barcodes = 0;

    // 调用Ripser
    ripser_diagrams(distance_matrix, n, &params, ripser_callback, &collector);
#else
    *out_features = NULL;
    *out_count = 0;
    return AGENTOS_ENOTSUP;
#endif

    *out_features = collector.features;
    *out_count = collector.count;
    return AGENTOS_SUCCESS;
}

void agentos_persistence_features_free(
    agentos_persistence_feature_t** features,
    size_t count) {

    if (!features) return;
    for (size_t i = 0; i < count; i++) AGENTOS_FREE(features[i]);
    AGENTOS_FREE(features);
}

double agentos_persistence_noise_threshold(
    agentos_persistence_calculator_t* calc,
    const float* distances,
    size_t count) {

    if (!calc || !distances || count == 0) return 0.1;

    double sum = 0;
    for (size_t i = 0; i < count; i++) sum += distances[i];
    double mean = sum / count;
    double var = 0;
    for (size_t i = 0; i < count; i++) var += (distances[i] - mean) * (distances[i] - mean);
    double std = sqrt(var / count);
    return mean + calc->noise_factor * std;
}
