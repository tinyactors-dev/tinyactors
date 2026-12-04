/* The measurement's view of a Tinyscript realm: what its workspace holds,
 * read from the runtime's private state (src/runtime.h), and what each of
 * the adapter's calls adds to it while a session is created. The program
 * links with -Wl,--wrap= for ta_tinyscript_call, ta_tinyscript_run,
 * ta_tinyscript_bind_global, ta_tinyscript_write_slot and
 * ta_tinyscript_write_cbor_slot, so the adapter's calls come here first;
 * the library's calls of its own functions do not. */
#include "runtime.h"
#include "count.h"

ta_tinyscript_status __real_ta_tinyscript_call(ta_tinyscript_invocation *realm,
                                               const ta_tinyscript_call_request *request);
ta_tinyscript_status __real_ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                              ta_tinyscript_outcome *outcome);
ta_tinyscript_status __real_ta_tinyscript_bind_global(ta_tinyscript_invocation *realm,
                                                      uint32_t name_slot, uint32_t value_slot);
ta_tinyscript_status __real_ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot,
                                                     const ta_tinyscript_value *value);
ta_tinyscript_status __real_ta_tinyscript_write_cbor_slot(ta_tinyscript_invocation *realm,
                                                          const ta_tinyscript_cbor_write *request);
ta_tinyscript_status __wrap_ta_tinyscript_call(ta_tinyscript_invocation *realm,
                                               const ta_tinyscript_call_request *request);
ta_tinyscript_status __wrap_ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                              ta_tinyscript_outcome *outcome);
ta_tinyscript_status __wrap_ta_tinyscript_bind_global(ta_tinyscript_invocation *realm,
                                                      uint32_t name_slot, uint32_t value_slot);
ta_tinyscript_status __wrap_ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot,
                                                     const ta_tinyscript_value *value);
ta_tinyscript_status __wrap_ta_tinyscript_write_cbor_slot(ta_tinyscript_invocation *realm,
                                                          const ta_tinyscript_cbor_write *request);

static struct {
    int watching, running;
    char pending[TA_MEMORY_NAME_BYTES];
    ta_memory_calls calls;
} probe;

/* The session's heap as it stands: in its executor while it is the one swapped in, else in what
 * its record keeps (a session at rest) or in the session part it parked (the first bytes of
 * ta_hot_state, at parked_at). */
typedef struct { const uint8_t *data; size_t used; uint32_t object_count; } heap_view;

static heap_view heap_of(const ta_tinyscript_invocation *realm) {
    const ta_tinyscript_executor *executor = realm->executor;
    const ta_hot_state *hot = executor->current == realm ? &executor->hot :
        realm->parked ? (const ta_hot_state *)(const void *)realm->parked_at : NULL;
    if (hot) return (heap_view){hot->managed.data, hot->managed.used, hot->object_count};
    return (heap_view){realm->spill.main, realm->kept.used, realm->kept.object_count};
}

ta_memory_realm ta_memory_realm_of(const ta_tinyscript_invocation *realm) {
    heap_view heap = heap_of(realm);
    return (ta_memory_realm){
        .header = realm->record_bytes ? realm->record_bytes : (size_t)(heap.data - (const uint8_t *)realm),
        .heap = heap.used,
        .handles = (size_t)heap.object_count * sizeof(ta_object),
    };
}

size_t ta_memory_realm_bytes(const ta_tinyscript_invocation *realm) {
    ta_memory_realm parts = ta_memory_realm_of(realm);
    return parts.header + parts.heap + parts.handles;
}

size_t ta_memory_realm_reserved(const ta_tinyscript_invocation *realm) { return realm->spill.total; }

ta_memory_blocks ta_memory_realm_blocks(const ta_tinyscript_invocation *realm) {
    ta_memory_realm parts = ta_memory_realm_of(realm);
    return (ta_memory_blocks){.record = realm->record_bytes, .main = realm->spill.main_bytes,
        .live = parts.heap + parts.handles,
        .overflow = realm->spill.total - realm->spill.main_bytes - realm->record_bytes};
}

size_t ta_memory_invocation_bytes(void) { return sizeof(ta_tinyscript_invocation); } /* the session's record */

static void copy_name(char *out, const uint8_t *name, size_t length) {
    if (length >= TA_MEMORY_NAME_BYTES) length = TA_MEMORY_NAME_BYTES - 1;
    for (size_t i = 0; i < length; ++i) out[i] = (char)name[i];
    out[length] = 0;
}

static int same_name(const char *a, const char *b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

/* Adds what one call added to the realm to the call's bucket; a run
 * continues the call before it and is not counted as a call of its own. */
static void add(const char *name, const ta_tinyscript_invocation *realm, size_t before) {
    int continued = name == probe.pending && probe.running;
    int64_t added = (int64_t)ta_memory_realm_bytes(realm) - (int64_t)before;
    ta_memory_calls *calls = &probe.calls;
    uint32_t i = 0;
    while (i < calls->count && !same_name(calls->names[i], name)) ++i;
    if (i == calls->count) {
        if (calls->count == TA_MEMORY_CALLS) return;
        copy_name(calls->names[i], (const uint8_t *)name, TA_MEMORY_NAME_BYTES);
        ++calls->count;
    }
    calls->bytes[i] += added;
    if (!continued) ++calls->times[i];
}

ta_tinyscript_status __wrap_ta_tinyscript_call(ta_tinyscript_invocation *realm,
                                               const ta_tinyscript_call_request *request) {
    probe.pending[0] = 0;
    if (request) copy_name(probe.pending, request->name.data, request->name.length);
    if (!probe.watching || !realm) return __real_ta_tinyscript_call(realm, request);
    size_t before = ta_memory_realm_bytes(realm);
    ta_tinyscript_status status = __real_ta_tinyscript_call(realm, request);
    add(probe.pending, realm, before);
    return status;
}

ta_tinyscript_status __wrap_ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                              ta_tinyscript_outcome *outcome) {
    if (!probe.watching || !invocation) return __real_ta_tinyscript_run(invocation, fuel, outcome);
    size_t before = ta_memory_realm_bytes(invocation);
    ta_tinyscript_status status = __real_ta_tinyscript_run(invocation, fuel, outcome);
    probe.running = 1;
    add(probe.pending, invocation, before);
    probe.running = 0;
    return status;
}

ta_tinyscript_status __wrap_ta_tinyscript_bind_global(ta_tinyscript_invocation *realm,
                                                      uint32_t name_slot, uint32_t value_slot) {
    if (!probe.watching || !realm) return __real_ta_tinyscript_bind_global(realm, name_slot, value_slot);
    size_t before = ta_memory_realm_bytes(realm);
    ta_tinyscript_status status = __real_ta_tinyscript_bind_global(realm, name_slot, value_slot);
    add("(bind_global)", realm, before);
    return status;
}

ta_tinyscript_status __wrap_ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot,
                                                     const ta_tinyscript_value *value) {
    if (!probe.watching || !realm) return __real_ta_tinyscript_write_slot(realm, slot, value);
    size_t before = ta_memory_realm_bytes(realm);
    ta_tinyscript_status status = __real_ta_tinyscript_write_slot(realm, slot, value);
    add("(write_slot)", realm, before);
    return status;
}

ta_tinyscript_status __wrap_ta_tinyscript_write_cbor_slot(ta_tinyscript_invocation *realm,
                                                          const ta_tinyscript_cbor_write *request) {
    if (!probe.watching || !realm) return __real_ta_tinyscript_write_cbor_slot(realm, request);
    size_t before = ta_memory_realm_bytes(realm);
    ta_tinyscript_status status = __real_ta_tinyscript_write_cbor_slot(realm, request);
    add("(write_cbor_slot)", realm, before);
    return status;
}

void ta_memory_calls_watch(int on) { probe.watching = on; }

const ta_memory_calls *ta_memory_calls_now(void) { return &probe.calls; }
