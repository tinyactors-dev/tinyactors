/* What the measurement shares between its translation units: the counting
 * allocator's totals (count.c) and the probe of a Tinyscript realm
 * (probe.c), which reads the runtime's private header. */
#ifndef TA_MEMORY_COUNT_H
#define TA_MEMORY_COUNT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    size_t bytes;  /* malloc chunks: usable size plus glibc's 8 B header */
    size_t blocks;
} ta_memory_heap;

ta_memory_heap ta_memory_heap_now(void);

/* A realm's workspace in use, from its private state. */
typedef struct {
    size_t header;  /* the session's record, slots and globals */
    size_t heap;    /* the managed arena's bump pointer: live objects and garbage */
    size_t handles; /* the object handle table at the workspace's end */
} ta_memory_realm;

struct ta_tinyscript_invocation;
ta_memory_realm ta_memory_realm_of(const struct ta_tinyscript_invocation *realm);
size_t ta_memory_realm_bytes(const struct ta_tinyscript_invocation *realm);
/* Every block a realm holds from its executor's allocator: record, main and overflow blocks. */
size_t ta_memory_realm_reserved(const struct ta_tinyscript_invocation *realm);
size_t ta_memory_invocation_bytes(void);
/* A realm's blocks as they stand: its record block, its main block and what of it is live (payloads
 * and handles), and its overflow blocks. */
typedef struct { size_t record, main, live, overflow; } ta_memory_blocks;
ta_memory_blocks ta_memory_realm_blocks(const struct ta_tinyscript_invocation *realm);

/* What the adapter's calls add to a realm while `ta_memory_calls_watch` is
 * set (during the datamodel's create), by the export's name ("create": the
 * chart's expression functions, "$tsData": its data declarations) or by the
 * host call in parentheses ("(bind_global)", "(write_slot)"). */
enum { TA_MEMORY_CALLS = 32, TA_MEMORY_NAME_BYTES = 32 };
typedef struct {
    uint32_t count;
    char names[TA_MEMORY_CALLS][TA_MEMORY_NAME_BYTES];
    int64_t bytes[TA_MEMORY_CALLS];
    uint64_t times[TA_MEMORY_CALLS];
} ta_memory_calls;

void ta_memory_calls_watch(int on);
const ta_memory_calls *ta_memory_calls_now(void);

#endif
