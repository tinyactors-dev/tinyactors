/* The collector: tracing and compaction over an invocation's handles and payloads. Only the heap
 * and the run loop include this header; built-ins reach the heap through builtin.h. */
#ifndef TA_TINYSCRIPT_HEAP_H
#define TA_TINYSCRIPT_HEAP_H

#include "builtin.h"

/* Handles count down from end, starting at one. Only the occupied payload
 * prefix moves. No collector operation calls guest code. */
typedef struct {
    ta_arena payload;
    ta_object *end;
    uint32_t count, free_head;
    const ta_record *root;
    ta_ordered_table *symbols;
} ta_heap;

typedef struct {
    ta_heap heap;
    ta_arena scratch;
    uint8_t *marked;
    uint32_t *live;
    uint32_t count;
} ta_heap_trace;

/* Zero denotes an image-resident identity or an empty weak reference. */
static inline uint32_t ta_weak_id(uint8_t kind, int32_t reference)
{
    if (kind == TA_NATIVE || kind == TA_VOID || (kind == TA_SYMBOL && reference < 0)) return 0;
    if (kind == TA_FUNCTION) return reference < 0 ? 0u - (uint32_t)reference : 0;
    return (uint32_t)reference;
}

bool ta_heap_begin(ta_heap_trace *trace, ta_heap heap, ta_buffer scratch);
void ta_heap_root(ta_heap_trace *trace, ta_binary64 word);
bool ta_heap_compact(ta_heap_trace *trace);

#endif
