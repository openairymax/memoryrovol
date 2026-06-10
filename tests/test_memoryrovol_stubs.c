#include "error.h"
#include "layer4_pattern.h"
#include "memoryrovol.h"
#include "platform.h"

#include <stddef.h>
#include <time.h>
#include <unistd.h>

agentos_error_t agentos_rule_generator_from_cluster(agentos_rule_generator_t *gen,
                                                    const char              **cluster_ids,
                                                    size_t                    count,
                                                    char                    **out_rule)
{
    (void) gen;
    (void) cluster_ids;
    (void) count;
    if (out_rule)
        *out_rule = NULL;
    return AGENTOS_ENOTSUP;
}

void agentos_task_sleep(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

uint64_t agentos_time_monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ULL + (uint64_t) ts.tv_nsec;
}

/* Memory stats stubs for standalone test builds */
void agentos_mem_stats_record_alloc(size_t bytes)
{
    (void) bytes;
}

void agentos_mem_stats_record_dealloc(size_t bytes)
{
    (void) bytes;
}

void agentos_mem_stats_record_oom(void)
{
}
