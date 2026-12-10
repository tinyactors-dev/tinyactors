/* The collector: tracing and compaction over an invocation's handles and payloads. Only the heap
 * and the run loop include this header; built-ins reach the heap through builtin.h. */
#ifndef TA_TINYSCRIPT_HEAP_H
#define TA_TINYSCRIPT_HEAP_H

#include "builtin.h"

/* A block of payloads beside the heap's main block: an overflow block a session took when an
 * allocation did not fit its gap (realm.c). */
typedef struct { uint8_t *data; size_t bytes; } ta_heap_block;

/* The literal references of an entry of code compiled at run time (linked.c): ranges ascending by
 * base and disjoint. The trace sets seen on each range a traced string names, so a session keeps
 * the code whose literals its values hold (d-linked-images). */
typedef struct { uint32_t base, length; bool seen; } ta_heap_literal_range;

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
    ta_heap_block pinned; /* Payloads a young collection leaves in place (ta_heap_keep_pinned). */
    ta_heap_literal_range *literals; /* The executor's code compiled at run time, if any. */
    uint32_t literal_count;
    /* A session that has held shared memory: the sweep releases each dead TA_OBJECT_SHARED handle's
     * block to it (d-shared-memory). NULL for every other heap. */
    const ta_tinyscript_shared_memory *shared;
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
    uintptr_t moving; /* Payloads of the main block at or above it move: begin, or past the pinned ones. */
    uint32_t pinned_block; /* The block whose payloads stay, or UINT32_MAX (ta_heap_keep_pinned). */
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
    size_t pinned_live;  /* The live payloads in heap.pinned: known after ta_heap_plan. */
    bool linear;         /* Planned without ranges[] for linear out-of-place copying. */
    /* Where a linear plan applied in place copies the payloads first: live_bytes of the caller's, or
     * NULL for the scratch's. */
    uint8_t *staging;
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
/* Marks from the roots and bounds live_bytes linearly without collecting or sorting ranges[],
 * for out-of-place copying into a fresh destination block (falling back to ranges[] if applied
 * in place); pinned_live is an estimate, each object counted where its payload starts. */
bool ta_heap_plan_linear(ta_heap_trace *trace);
/* Moves the planned payloads to destination (NULL: down within the main block), sweeps the dead
 * handles and fixes every reference. trace->heap.payload then describes the destination: its
 * capacity is the caller's to set when the payloads left the main block. */
bool ta_heap_apply(ta_heap_trace *trace, uint8_t *destination);
/* After ta_heap_plan or ta_heap_plan_linear, a young collection: the payloads in heap.pinned stay
 * where they are and only the others move, packed, to the destination ta_heap_apply is given;
 * live_bytes then counts those others only. False when the scratch has no room for the ranges a
 * linear plan leaves out, with nothing changed. */
bool ta_heap_keep_pinned(ta_heap_trace *trace);
bool ta_heap_compact(ta_heap_trace *trace);

#endif
