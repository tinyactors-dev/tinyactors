/* The collector: tracing and compaction over an invocation's handles and payloads. Only the heap
 * and the run loop include this header; built-ins reach the heap through builtin.h. */
#ifndef TA_TINYSCRIPT_HEAP_H
#define TA_TINYSCRIPT_HEAP_H

#include "builtin.h"

/* A block of payloads beside the heap's main block: an overflow block a session took when an
 * allocation did not fit its gap (realm.c). */
typedef struct { uint8_t *data; size_t bytes; } ta_heap_block;

/* Handles count down from end, starting at one. Only the occupied payload
 * prefix moves. No collector operation calls guest code. */
typedef struct {
    ta_arena payload;
    ta_object *end;
    uint32_t count, free_head;
    const ta_record *root;
    ta_ordered_table *symbols;
    const ta_heap_block *overflow; /* Payloads may also lie in these blocks. */
    uint32_t overflow_count;
} ta_heap;

/* Each entry describes an actual allocation, never a borrowed slice. Shared
 * string prefixes can name the same allocation. Destinations are offsets from the
 * block the payloads move to. */
typedef struct {
    uintptr_t old, dest;
    size_t bytes;
    unsigned align;
    bool string_buffer;
} ta_heap_range;

typedef struct {
    ta_heap_range *ranges;
    size_t count, capacity;
    uintptr_t begin, end;
    const ta_heap_block *blocks;
    uint32_t block_count;
    uintptr_t base; /* Where destinations are counted from once applied. */
} ta_move_plan;

typedef struct {
    ta_heap heap;
    ta_arena scratch;
    uint8_t *marked;
    uint32_t *live;
    uint32_t count;
    ta_move_plan plan;
    size_t live_bytes;   /* The live payloads, packed: known after ta_heap_plan. */
    uint32_t live_high;  /* The highest live handle: handles above it are dropped. */
} ta_heap_trace;

/* Zero denotes an image-resident identity or an empty weak reference. */
static inline uint32_t ta_weak_id(uint8_t kind, int32_t reference)
{
    if (kind == TA_NATIVE || kind == TA_VOID || (kind == TA_SYMBOL && reference < 0)) return 0;
    if (kind == TA_FUNCTION) return reference < 0 ? 0u - (uint32_t)reference : 0;
    return (uint32_t)reference;
}

bool ta_heap_begin(ta_heap_trace *trace, ta_heap heap, ta_buffer scratch);
/* Marks every handle in use, for a heap all of whose handles are roots (the image heap's). */
void ta_heap_keep_all(ta_heap_trace *trace);
void ta_heap_root(ta_heap_trace *trace, ta_binary64 word);
/* Marks from the roots and plans every live payload's place: false when the scratch runs out,
 * with nothing changed. */
bool ta_heap_plan(ta_heap_trace *trace);
/* Moves the planned payloads to destination (NULL: down within the main block), sweeps the dead
 * handles and fixes every reference. trace->heap.payload then describes the destination: its
 * capacity is the caller's to set when the payloads left the main block. */
bool ta_heap_apply(ta_heap_trace *trace, uint8_t *destination);
bool ta_heap_compact(ta_heap_trace *trace);

#endif
