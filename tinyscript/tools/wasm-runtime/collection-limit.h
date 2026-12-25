/* Scheduling only: the caller supplies the live size after a successful collection, or the
 * unchanged used size after a failed attempt. No allocation or choice of safe point lives here. */
#ifndef TA_WASM_COLLECTION_LIMIT_H
#define TA_WASM_COLLECTION_LIMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TA_HOST_COLLECT_MINIMUM = 2 * 1024 * 1024,
    TA_HOST_COLLECT_PRESSURE_MAXIMUM = 8 * 1024 * 1024,
    TA_HOST_COLLECT_FINAL_GROWTH = 64 * 1024,
};

typedef struct {
    size_t used, capacity;
    size_t allocated; /* Payload growth since the previous collection attempt. */
    bool collected;
} ta_host_collection_size;

static inline size_t ta_host_collection_limit(const ta_host_collection_size *size)
{
    size_t growth = TA_HOST_COLLECT_MINIMUM;
    if (size->collected) {
        /* A large live heap amortizes its tracing over proportional growth. A burst between safe
         * points gets extra runway, but cannot permanently raise a small heap's target. */
        size_t pressure = size->allocated / 2;
        if (pressure > TA_HOST_COLLECT_PRESSURE_MAXIMUM) pressure = TA_HOST_COLLECT_PRESSURE_MAXIMUM;
        if (growth < pressure) growth = pressure;
        if (growth < size->used) growth = size->used;
        /* Leave half the remaining gap for collector scratch. Near the ceiling, stop reducing
         * the interval: an impossible collection must not turn every intrinsic into a retry. */
        size_t gap = size->capacity > size->used ? (size->capacity - size->used) / 2 : 0;
        if (gap < TA_HOST_COLLECT_FINAL_GROWTH) gap = TA_HOST_COLLECT_FINAL_GROWTH;
        if (growth > gap) growth = gap;
    }
    /* Failure backs off by 2 MiB rather than treating the uncollected heap as a live-size sample.
     * The target may exceed capacity when no useful retry fits; allocation still refuses normally. */
    return growth > SIZE_MAX - size->used ? SIZE_MAX : size->used + growth;
}

#endif
