/* Realms and the host API: opening realms and invocations, slots and calls, values crossing the
 * host boundary, CBOR exchange, results, host replies and collection. */
#include "runtime.h"

static ta_tinyscript_status ta_import_value(ta_tinyscript_executor *state, uint8_t expected,
                                            const ta_tinyscript_value *value);
typedef struct { ta_bytes message; ta_buffer scratch; } ta_cbor_import;
static ta_tinyscript_status ta_import_cbor(ta_tinyscript_executor *realm, ta_cbor_import source, ta_binary64 *value);
static ta_tinyscript_status ta_utf8_string_value(ta_tinyscript_executor *state, ta_bytes bytes, ta_binary64 *value);

/* The CBOR exchanges' arguments, with the engine's scratch they are read or written through. */
typedef struct { uint32_t slot; ta_bytes message; ta_buffer scratch; } ta_slot_write;
typedef struct { uint32_t slot; ta_buffer scratch; } ta_slot_read;
typedef struct { ta_buffer scratch; ta_buffer *refused; } ta_globals_read;
typedef struct { ta_bytes message; ta_buffer scratch; } ta_globals_write;

static ta_tinyscript_invocation *ta_spill_session(ta_arena_spill *spill)
{
    return (ta_tinyscript_invocation *)(void *)((uint8_t *)spill - offsetof(ta_tinyscript_invocation, spill));
}

/* A session's heap blocks come from its executor's allocator. */
static ta_tinyscript_allocator *ta_spill_allocator(ta_arena_spill *spill)
{
    return &ta_spill_session(spill)->executor->allocator;
}

/* A session's overflow: its executor's, since only the running session allocates. */
static ta_heap_overflow *ta_spill_overflow(ta_arena_spill *spill)
{
    return &ta_spill_session(spill)->executor->session.overflow;
}

/* The bytes of the blocks a heap took since its last collection: all but its record, main block and
 * tail. */
static size_t ta_spill_taken(ta_arena_spill *spill)
{
    return spill->total - spill->main_bytes - ta_spill_session(spill)->record_bytes -
        (spill->tail ? spill->tail->bytes : 0);
}

/* Whether a safe point settles the running session's heap now that it took a block: always, but for
 * a session packed at its last park, which waits for its next park while its overflow stays within
 * TA_HEAP_PACKED_OVERFLOW. */
static bool ta_settle_soon(const ta_tinyscript_executor *executor, ta_arena_spill *spill)
{
    return !executor->session.packed || ta_spill_taken(spill) > TA_HEAP_PACKED_OVERFLOW;
}

enum { TA_OVERFLOW_HEADER = (sizeof(ta_overflow) + 7u) & ~7u };

/* ta_allocate's slow path for a heap from the allocator: the newest overflow block, or a new one of
 * at least the request and at least the main block. Nothing moves, so every pointer a built-in holds
 * stays valid; the next safe point compacts the blocks into one. */
void *ta_spill_allocate(ta_arena *arena, size_t count, size_t alignment)
{
    ta_arena_spill *spill = arena->spill;
    ta_heap_overflow *overflow = ta_spill_overflow(spill);
    if (!overflow->closed) { /* The gap left stays the handles' until the next collection. */
        overflow->closed = true;
        overflow->floor = arena->used;
        arena->used = arena->capacity;
    }
    void *result = overflow->room.data ? ta_allocate(&overflow->room, count, alignment) : NULL;
    if (result) return result;
    if (count > SIZE_MAX - TA_OVERFLOW_HEADER - alignment) return NULL;
    size_t need = TA_OVERFLOW_HEADER + count + alignment;
    /* At least the main block, and at least every block taken since the last collection, so a
     * burst takes a few doubling blocks rather than many small ones. */
    size_t bytes = need > spill->main_bytes ? need : spill->main_bytes;
    if (bytes < spill->total - spill->main_bytes) bytes = spill->total - spill->main_bytes;
    size_t left = spill->ceiling - spill->total;
    if (bytes > left) bytes = need;
    if (bytes > left) return NULL;
    ta_overflow *block = ta_spill_allocator(spill)->allocate(ta_spill_allocator(spill)->context, bytes, 8);
    if (!block) return NULL;
    *block = (ta_overflow){overflow->blocks, bytes, (uint8_t *)block};
    overflow->blocks = block;
    spill->total += (uint32_t)bytes; /* At most left: the ceiling bounds it. */
    overflow->room = (ta_arena){(uint8_t *)block + TA_OVERFLOW_HEADER, bytes - TA_OVERFLOW_HEADER, 0, NULL};
    ta_tinyscript_invocation *session = ta_spill_session(spill);
    if (session->executor->current == session && ta_settle_soon(session->executor, spill))
        session->executor->session.collect_below = SIZE_MAX; /* Settle next. */
    return ta_allocate(&overflow->room, count, alignment);
}

/* Handles and linear memory outgrew the main block between safe points: they move to the top of a
 * new main block (doubling, within the ceiling), and the old one stays as a block of payloads, its
 * header at its free end, until the next safe point compacts them all. Payloads never move here. */
static bool ta_spill_relocate(ta_arena *arena, size_t bytes)
{
    ta_arena_spill *spill = arena->spill;
    ta_tinyscript_executor *state = ta_spill_session(spill)->executor;
    size_t memory = state->session.program->memory_writable ? (size_t)state->session.pages * TA_PAGE_BYTES : 0;
    uint32_t count = state->hot.object_count;
    size_t handles = (size_t)count * sizeof(ta_object), keep = handles + memory;
    if (bytes > SIZE_MAX / 4 - keep - TA_HEAP_MINIMUM_FREE) return false;
    size_t need = keep + bytes + TA_HEAP_MINIMUM_FREE; /* The collection sizes it afterwards. */
    size_t total = (size_t)spill->main_bytes * 2;
    if (total < need) total = need;
    size_t left = spill->ceiling - spill->total;
    if (total > left) total = left - left % 8;
    if (total < keep + bytes) return false;
    spill->spare_handles = true;
    uint8_t *old = spill->main;
    uintptr_t header = ((uintptr_t)(old + spill->main_bytes) - sizeof(ta_overflow)) & ~(uintptr_t)7;
    /* A main block without handles or linear memory may have payloads up to its end (a packed
     * block's room for one handle taken by a payload): its header goes in an overflow block. */
    bool full = header < (uintptr_t)(old + (state->session.overflow.closed ? state->session.overflow.floor : arena->used));
    ta_overflow *retired = full ? ta_spill_allocate(arena, sizeof(ta_overflow), _Alignof(ta_overflow)) :
        (ta_overflow *)header;
    if (!retired) return false;
    uint8_t *block = ta_spill_allocator(spill)->allocate(ta_spill_allocator(spill)->context, total, 8);
    if (!block) return false;
    ta_object *objects = (ta_object *)(void *)(block + total - memory);
    ta_copy(objects - count, state->hot.objects - count, handles);
    if (memory) ta_copy(objects, state->hot.objects, memory);
    *retired = (ta_overflow){state->session.overflow.blocks, spill->main_bytes, old};
    state->session.overflow.blocks = retired;
    if (spill->pinned_main && !full) { /* The pinned payloads stay where they are, in the block retired. */
        spill->tail = retired;
    } else if (spill->pinned_main) { /* A tail keeps its header: the next park moves every payload. */
        spill->pinned_used = 0;
    }
    spill->pinned_main = false;
    spill->main = block;
    spill->main_bytes = (uint32_t)total; /* At most left: the ceiling bounds it. */
    spill->total += (uint32_t)total;
    state->session.overflow.closed = false;
    *arena = (ta_arena){block, (size_t)((uint8_t *)(objects - count) - block), 0, spill};
    state->hot.objects = objects;
    state->session.workspace_start = block;
    state->session.workspace_end = block + total;
    if (ta_settle_soon(state, spill)) state->session.collect_below = SIZE_MAX; /* Settle next. */
    return true;
}

__attribute__((noinline)) bool ta_spill_lower_top(ta_arena *arena, size_t bytes)
{
    ta_arena_spill *spill = arena->spill;
    if (!spill) return false;
    ta_heap_overflow *overflow = ta_spill_overflow(spill);
    if (overflow->closed) {
        /* A built-in that gave back its last bytes reopened the gap below its top: payloads end
         * there now. */
        size_t low = arena->used < arena->capacity && arena->used > overflow->floor ? arena->used : overflow->floor;
        if (bytes <= arena->capacity - low) {
            overflow->floor = low;
            arena->capacity -= bytes;
            arena->used = arena->capacity;
            return true;
        }
    }
    if (!ta_spill_relocate(arena, bytes)) return false;
    arena->capacity -= bytes;
    return true;
}

enum {
    TA_KEPT_READ_ONLY_FIELDS = 1, TA_KEPT_GUEST_ACCESSORS = 2, TA_KEPT_HOST_GLOBALS = 4,
    TA_KEPT_STARTED = 8, TA_KEPT_RESULT = 32, TA_KEPT_WORKSPACE = 64, TA_KEPT_PACKED = 128,
};

static const char ta_default_input[] = "undefined";

/* The session's slots and globals, which follow its record (ta_open_state). */
static ta_binary64 *ta_session_slots(ta_tinyscript_invocation *session, const ta_tinyscript_module *module);

/* A session at rest between events: everything ta_session_kept leaves out is empty, derived from
 * its heap's main block, or the module's. */
/* Whether the heap's blocks are its main block and at most its tail, as at rest. */
static bool ta_heap_packed(const ta_tinyscript_executor *executor)
{
    const ta_overflow *blocks = executor->session.overflow.blocks;
    return !executor->session.overflow.closed &&
        (!blocks || (blocks == executor->hot.managed.spill->tail && !blocks->next));
}

/* Queued promise jobs (d-jobs-between-events) are not in ta_session_kept: a session holding them
 * parks whole. */
static bool ta_at_rest(const ta_tinyscript_executor *executor)
{
    uint32_t status = executor->hot.status;
    return ta_heap_packed(executor) &&
        (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_DONE || status == TA_TINYSCRIPT_THROWN) &&
        !executor->hot.value_count && !executor->session.frame_count && !executor->hot.pending_error &&
        !executor->hot.importing_data && !executor->session.effect_truth_result && !executor->session.effect_result &&
        !executor->session.effect_date_result && !executor->session.promise_jobs && !executor->session.pending_requests && !executor->session.rejections_queued &&
        executor->session.resume_kind == TA_TINYSCRIPT_NEXT &&
        !executor->session.cli_arguments.count && !executor->session.effect.request && !executor->session.effect.instructions &&
        !executor->session.effect.message.length && executor->session.input.data == (const uint8_t *)ta_default_input;
}

static void ta_keep(const ta_tinyscript_executor *executor, ta_tinyscript_invocation *session)
{
    ta_session_kept *kept = &session->kept;
    if (!executor->hot.managed.spill) {
        session->workspace.heap = executor->hot.managed.data;
        session->workspace.start = executor->session.workspace_start;
        session->workspace.end = executor->session.workspace_end;
    }
    const ta_hot_state *hot = &executor->hot;
    *kept = (ta_session_kept){.module = executor->session.program, .root = hot->root, .symbols = executor->session.symbols,
        .result_bits = executor->session.result_bits, .next_request = executor->session.next_request,
        .result_number = executor->session.effect.number, .used = (uint32_t)hot->managed.used,
        .capacity = (uint32_t)hot->managed.capacity, /* A heap's capacity is at most TA_HEAP_CEILING. */
        /* Settle next (SIZE_MAX) keeps its meaning as UINT32_MAX: the gap is always below it. */
        .collect_below = executor->session.collect_below > UINT32_MAX ? UINT32_MAX : (uint32_t)executor->session.collect_below, .object_count = hot->object_count, .free_head = hot->free_head,
        .slot_count = executor->session.slot_count, .pages = executor->session.pages, .kept_head = executor->session.kept_head,
        .initializing = executor->session.initializing, .nonextensible_natives = executor->session.nonextensible_natives,
        .iterator_result_layout = executor->session.iterator_result_layout,
        .overrides = executor->session.overrides, .layout_head = executor->session.layout_head,
        .read_only_mask = hot->read_only_mask, .status = (uint8_t)hot->status, .result_type = executor->session.result_type,
        .flags = (uint8_t)((hot->has_read_only_fields ? TA_KEPT_READ_ONLY_FIELDS : 0) |
            (hot->has_guest_accessors ? TA_KEPT_GUEST_ACCESSORS : 0) | (executor->session.host_globals ? TA_KEPT_HOST_GLOBALS : 0) |
            (executor->session.started ? TA_KEPT_STARTED : 0) |
            (executor->session.effect.has_result ? TA_KEPT_RESULT : 0) | (hot->managed.spill ? 0 : TA_KEPT_WORKSPACE) |
            (executor->session.packed ? TA_KEPT_PACKED : 0)),
        .builtins_patched = hot->builtins_patched,
        .has_proxies = hot->has_proxies,
        .has_prototype_proxies = hot->has_prototype_proxies,
        .has_shared = hot->has_shared,
        .has_read_only_index = hot->has_read_only_index};
}

/* The executor's session part from a session at rest. */
static void ta_unkeep(ta_tinyscript_executor *executor, ta_tinyscript_invocation *session)
{
    const ta_session_kept *kept = &session->kept;
    const ta_tinyscript_module *module = kept->module;
    ta_zero(executor, TA_SESSION_HOT_BYTES);
    executor->session = (ta_session_rest){0};
    ta_hot_state *hot = &executor->hot;
    bool workspace = kept->flags & TA_KEPT_WORKSPACE;
    uint8_t *main = workspace ? session->workspace.heap : session->spill.main;
    executor->session.workspace_start = workspace ? session->workspace.start : main;
    executor->session.workspace_end = workspace ? session->workspace.end : main + session->spill.main_bytes;
    size_t memory = module->memory_writable ? (size_t)kept->pages * TA_PAGE_BYTES : 0;
    hot->status = kept->status;
    hot->objects = (ta_object *)(void *)(executor->session.workspace_end - memory);
    hot->object_count = kept->object_count;
    hot->free_head = kept->free_head;
    hot->has_read_only_fields = kept->flags & TA_KEPT_READ_ONLY_FIELDS;
    hot->has_read_only_index = kept->has_read_only_index;
    hot->read_only_mask = kept->read_only_mask;
    hot->has_guest_accessors = kept->flags & TA_KEPT_GUEST_ACCESSORS;
    hot->builtins_patched = kept->builtins_patched;
    hot->has_proxies = kept->has_proxies;
    hot->has_prototype_proxies = kept->has_prototype_proxies;
    hot->has_shared = kept->has_shared;
    hot->image_top = module->image.top;
    hot->image_count = module->image.count;
    hot->root = kept->root;
    hot->managed = (ta_arena){main, kept->capacity, kept->used, workspace ? NULL : &session->spill};
    if (!workspace) executor->session.overflow.blocks = session->spill.tail;
    if (module->table_count) {
        hot->image_slots = module->tables[0].slots;
        hot->image_slot_count = module->tables[0].length;
    }
    executor->session.module = executor->session.program = module;
    executor->session.slots = ta_session_slots(session, module);
    executor->session.slot_count = kept->slot_count;
    executor->session.globals = module->mutable_globals ? executor->session.slots + kept->slot_count : NULL;
    executor->session.result_bits = kept->result_bits;
    executor->session.effect.has_result = (kept->flags & TA_KEPT_RESULT) != 0;
    executor->session.effect.number = kept->result_number;
    executor->session.result_type = kept->result_type;
    executor->session.next_request = kept->next_request;
    executor->session.input = (ta_bytes){(const uint8_t *)ta_default_input, sizeof ta_default_input - 1};
    executor->session.pages = kept->pages;
    executor->session.collect_below = kept->collect_below;
    executor->session.kept_head = kept->kept_head;
    executor->session.host_globals = kept->flags & TA_KEPT_HOST_GLOBALS;
    executor->session.started = kept->flags & TA_KEPT_STARTED;
    executor->session.initializing = kept->initializing;
    executor->session.symbols = kept->symbols;
    executor->session.nonextensible_natives = kept->nonextensible_natives;
    executor->session.resume_kind = TA_TINYSCRIPT_NEXT;
    executor->session.call_overflow = 0;
    executor->session.iterator_result_layout = kept->iterator_result_layout;
    executor->session.overrides = kept->overrides;
    ta_load_override_mask(executor);
    executor->session.layout_head = kept->layout_head;
    executor->session.packed = kept->flags & TA_KEPT_PACKED;
}

/* A session parked with no frames or values gives its heap's gap back (d-heap-sizing-small): when
 * the gap is above max(held / 4, TA_HEAP_PACK_MINIMUM) or the heap took overflow blocks, a
 * collection packs the main block to its live bytes and pins them. Its next run takes overflow
 * blocks for what it allocates (ta_settle_soon), and its next park moves only the payloads beside the
 * pinned ones, into one tail (ta_collect_young, d-pinned-main). */
static void ta_pack_parked(ta_tinyscript_executor *executor)
{
    ta_arena *heap = &executor->hot.managed;
    if (!heap->spill || executor->hot.value_count || executor->session.frame_count) return;
    size_t memory = executor->session.program->memory_writable ? (size_t)executor->session.pages * TA_PAGE_BYTES : 0;
    size_t held = heap->used + executor->hot.object_count * sizeof(ta_object) + memory;
    size_t gap = heap->spill->main_bytes > held ? heap->spill->main_bytes - held : 0;
    size_t bound = held < TA_HEAP_PACK_HEADROOM_MIN
        ? (held / 4 > TA_HEAP_PACK_MINIMUM ? held / 4 : TA_HEAP_PACK_MINIMUM)
        : TA_HEAP_PACK_ACTIVE_GAP + TA_HEAP_PACK_ACTIVE_GAP / 2;
    if (ta_heap_packed(executor) && !heap->spill->pressed && gap <= bound) return;
    executor->packing = true;
    ta_heap_settle(executor);
    executor->packing = false;
}

/* Writes the executor's current session back into its record: what a session at rest keeps, or the
 * executor's whole session part with its live values and frames above its heap's bump pointer, or
 * in a block of their own from the allocator when they do not fit there. False when neither has
 * room. */
static bool ta_park(ta_tinyscript_executor *executor)
{
    ta_tinyscript_invocation *session = executor->current;
    const ta_image_heap *image = &executor->session.program->image;
    /* A session parked in another guest realm keeps the program's ids in its tail and root, and
     * the realm it was in, which ta_swap_in enters again (p4-realms). */
    uint16_t guest_realm = executor->session.guest_realm;
    if (__builtin_expect(guest_realm != 0, 0) && !ta_guest_realm_switch(executor, 0)) return false;
    executor->session.guest_realm = guest_realm;
    for (uint32_t i = 0; i < image->session_well_known_count; ++i)
        session->well_known[i] = executor->hot.well_known[image->session_well_known[i]];
    session->kept.parked_block = false;
    /* The outcome's message is a view valid until the next call into the executor, which this is:
     * the session runs again with it empty, never pointing at bytes another session wrote since. */
    executor->session.effect.message = (ta_bytes){0};
    ta_pack_parked(executor);
    if (ta_at_rest(executor)) {
        ta_keep(executor, session);
        session->parked = 0;
        executor->current = NULL;
        return true;
    }
    size_t values = executor->hot.value_count * sizeof *executor->hot.values;
    /* The frames, each frame's locals, and where the next locals go. */
    size_t frames = executor->session.frame_count * sizeof(ta_frame) + 2 * sizeof(ta_binary64 *);
    for (uint32_t i = 0; i < executor->session.frame_count; ++i)
        frames += ta_frame_at(executor, i)->function->frame_width * sizeof(ta_binary64);
    size_t bytes = TA_SESSION_HOT_BYTES + sizeof executor->session + values + frames;
    ta_arena *heap = &executor->hot.managed;
    uint8_t *parked = heap->data + heap->used;
    if (bytes > heap->capacity - heap->used) {
        ta_tinyscript_allocator *allocator = &executor->allocator;
        if (!heap->spill) return false; /* A heap in a caller's workspace has no allocator. */
        parked = allocator->allocate(allocator->context, bytes, 8);
        if (!parked) return false;
        session->kept.parked_block = true;
    }
    ta_copy(parked, executor, TA_SESSION_HOT_BYTES);
    ta_copy(parked + TA_SESSION_HOT_BYTES, &executor->session, sizeof executor->session);
    parked += TA_SESSION_HOT_BYTES + sizeof executor->session;
    ta_copy(parked, executor->hot.values, values);
    uint8_t *at = parked + values;
    for (uint32_t i = 0; i < executor->session.frame_count; ++i, at += sizeof(ta_frame))
        ta_copy(at, ta_frame_at(executor, i), sizeof(ta_frame));
    for (uint32_t i = 0; i < executor->session.frame_count; ++i) {
        const ta_frame *frame = ta_frame_at(executor, i);
        ta_copy(at, frame->locals, frame->function->frame_width * sizeof(ta_binary64));
        at += frame->function->frame_width * sizeof(ta_binary64);
    }
    ta_copy(at, &executor->local_top, sizeof executor->local_top);
    ta_copy(at + sizeof executor->local_top, &executor->local_end, sizeof executor->local_end);
    session->parked_at = parked - TA_SESSION_HOT_BYTES - sizeof executor->session;
    session->parked = (uint32_t)bytes; /* The executor's session part, its values and frames. */
    executor->current = NULL;
    return true;
}

/* The caches name one session's handles, layouts and image: they start empty for the next.
 * Image keys belong to the immutable module image, so switching between sessions of the same
 * module keeps them warm. */
static void ta_clear_session_layouts(ta_tinyscript_executor *executor)
{
    if (++executor->layout_epoch == 0) {
        ta_zero(executor->layout_fields, sizeof executor->layout_fields);
        ta_zero(executor->image_overrides, sizeof executor->image_overrides);
        executor->layout_epoch = 1;
    }
}

/* The session's answers go (field_epoch); the program's (program_epoch) stay while the same
 * program's sessions take turns, and are the next session's too when it sees the image as built. */
static void ta_clear_caches(ta_tinyscript_executor *executor, bool same_module)
{
    ta_invalidate_fields(executor);
    if (same_module) {
        ta_clear_session_layouts(executor);
    } else {
        ta_new_program_epoch(executor);
        for (unsigned i = 0; i < TA_IMAGE_KEY_CACHE; ++i) executor->hot.image_keys[i].name = -1;
        ta_zero(executor->layout_fields, sizeof executor->layout_fields);
        ta_zero(executor->image_overrides, sizeof executor->image_overrides);
        ta_zero(executor->native_fields, sizeof executor->native_fields);
        ta_zero(executor->hot.namespace_reads, sizeof executor->hot.namespace_reads);
        executor->layout_epoch = 1;
    }
    executor->layouts_indexed = false;
}

/* Guest realms (p4-realms). The table is an array of realm records, the program's first; a record is
 * an array of the realm's well-known ids, then its root, each tagged so the collector traces it. Every
 * realm's function registry holds the table under ta_guest_realms_key, a key no function's record
 * takes, so whichever realm is current reaches it. */
/* After the ids and the root, an array of the realm's function object for each native (VOID for a
 * native it holds none of; ta_realm_natives_own); the program's record has none. */
enum { TA_GUEST_REALM_ROOT = TA_WELL_KNOWN_COUNT, TA_GUEST_REALM_NATIVES, TA_GUEST_REALM_WORDS };

static ta_key ta_guest_realms_key(void)
{
    return ta_index_key(-0.5);
}

static uint32_t ta_guest_realm_table(const ta_tinyscript_executor *state)
{
    uint32_t registry = ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY);
    ta_key key = ta_guest_realms_key();
    uint64_t word;
    if (!registry || !ta_record_own(ta_record_at(state, registry), &key, &word)) return 0;
    return (uint32_t)word;
}

uint32_t ta_guest_realm_count(const ta_tinyscript_executor *state)
{
    uint32_t table = ta_guest_realm_table(state);
    const ta_array *realms = table ? ta_array_at(state, table) : NULL;
    return realms && !realms->sparse ? realms->count : 0;
}

/* The handle of a realm's record; 0 for one the table lacks. */
static uint32_t ta_guest_realm_handle(const ta_tinyscript_executor *state, ta_guest_realm_query query)
{
    const ta_array *table = query.id ? ta_array_at(state, query.id) : NULL;
    if (!table || table->sparse || query.realm >= table->count) return 0;
    uint32_t handle = (uint32_t)ta_array_slots(table)[query.realm];
    const ta_array *record = ta_array_at(state, handle);
    return record && !record->sparse && record->count == TA_GUEST_REALM_WORDS ? handle : 0;
}

/* The record of a realm, writable (a session array is never copied); NULL for one the table lacks. */
static ta_array *ta_guest_realm_record(ta_tinyscript_executor *state, ta_guest_realm_query query)
{
    uint32_t handle = ta_guest_realm_handle(state, query);
    return handle ? ta_writable_array(state, ta_array_at(state, handle), handle) : NULL;
}

uint32_t ta_program_well_known(const ta_tinyscript_executor *state, uint32_t id)
{
    if (__builtin_expect(!state->session.guest_realm, 1)) return state->hot.well_known[id];
    /* The program realm's record holds its ids as they were when another realm became current, and
     * only the running realm makes intrinsics, so they are its ids still. */
    uint32_t handle = ta_guest_realm_handle(state, (ta_guest_realm_query){0, ta_guest_realm_table(state)});
    return handle ? (uint32_t)ta_array_slots(ta_array_at(state, handle))[id] : 0;
}

static void ta_guest_realm_save(const ta_tinyscript_executor *state, ta_array *record)
{
    for (uint32_t i = 0; i < TA_WELL_KNOWN_COUNT; ++i)
        ta_array_slots(record)[i] = ta_pack_value(TA_RECORD, state->hot.well_known[i]).bits;
    ta_array_slots(record)[TA_GUEST_REALM_ROOT] = ta_record_ref(state->hot.root).bits;
}

static void ta_guest_realm_load(ta_tinyscript_executor *state, const ta_array *record)
{
    for (uint32_t i = 0; i < TA_WELL_KNOWN_COUNT; ++i) state->hot.well_known[i] = (uint32_t)ta_array_slots(record)[i];
    uint64_t root = ta_array_slots(record)[TA_GUEST_REALM_ROOT];
    state->hot.root = ta_tag_kind(root) == TA_RECORD ? ta_record_at(state, (uint32_t)root) : NULL;
    ta_clear_caches(state, true);
    ta_zero(state->native_fields, sizeof state->native_fields); /* A native's record is its realm's. */
}

bool ta_guest_realm_switch(ta_tinyscript_executor *state, uint32_t target)
{
    if (target == state->session.guest_realm) return true;
    uint32_t table = ta_guest_realm_table(state);
    ta_array *from = ta_guest_realm_record(state, (ta_guest_realm_query){state->session.guest_realm, table});
    const ta_array *to = ta_guest_realm_record(state, (ta_guest_realm_query){target, table});
    if (!from || !to) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_guest_realm_save(state, from);
    ta_guest_realm_load(state, to);
    /* The program realm's Array.prototype stays an implicit prototype's while another realm runs. */
    if (!target) state->hot.program_array_prototype = 0;
    else if (!state->session.guest_realm) state->hot.program_array_prototype = (uint32_t)ta_array_slots(from)[TA_WELL_KNOWN_ARRAY_PROTOTYPE];
    state->session.guest_realm = (uint16_t)target;
    state->hot.guest_intrinsics = target != 0;
    ta_refresh_shared_epoch(state);
    return true;
}

uint32_t ta_guest_realm_well_known(ta_tinyscript_executor *state, ta_guest_realm_query query)
{
    if (query.realm == state->session.guest_realm) return query.id < TA_WELL_KNOWN_COUNT ? state->hot.well_known[query.id] : 0;
    const ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){query.realm, ta_guest_realm_table(state)});
    return record && query.id < TA_WELL_KNOWN_COUNT ? (uint32_t)ta_array_slots(record)[query.id] : 0;
}

uint32_t ta_constructor_realm_root(ta_tinyscript_executor *state, ta_binary64 constructor)
{
    uint32_t realm = state->linked ? ta_function_realm(state, constructor) : state->session.guest_realm;
    if (realm == state->session.guest_realm) return 0;
    const ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){realm, ta_guest_realm_table(state)});
    return record ? (uint32_t)ta_array_slots(record)[TA_GUEST_REALM_ROOT] : 0;
}

uint32_t ta_running_realm(const ta_tinyscript_executor *state)
{
    return state->session.guest_realm;
}

void ta_realm_array_prototype(const ta_tinyscript_executor *state, ta_array *array)
{
    uint32_t prototype = state->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE];
    if (__builtin_expect(state->session.guest_realm != 0, 0) && prototype) array->prototype = ta_pack_value(TA_ARRAY, prototype);
}

/* An error of a kind with a message, made as a value in the running realm. */
typedef struct { uint32_t kind; const char *message; } ta_error_made;

static bool ta_error_value(ta_tinyscript_executor *state, const ta_error_made *error, ta_binary64 *value)
{
    if (!ta_ascii_value(state, ta_text(error->message))) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_push(state, error->kind) || !ta_push_slot(state, text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    *value = ta_pack_value(TA_RECORD, ta_pop(state));
    return true;
}

/* The constructor's frame is the top one; when the call crossed realms, the bridge below it gives
 * the caller's realm back, where the error is made. A built-in's frames (a driver's) may lie between:
 * the first frame below them is the one that tells. */
bool ta_construct_error(ta_tinyscript_executor *state, unsigned kind, const char *message)
{
    const ta_frame *below = NULL;
    for (uint32_t depth = state->session.frame_count; depth >= 2 && below == NULL; --depth) {
        const ta_frame *candidate = ta_frame_at(state, depth - 2);
        if (candidate->function != &ta_driver_function) below = candidate;
    }
    uint32_t running = state->session.guest_realm;
    if (!below || below->function != &ta_bridge_function || below->guest_realm == running)
        return ta_language_error(state, kind, message);
    ta_binary64 value;
    if (!ta_guest_realm_switch(state, below->guest_realm)) return false;
    bool made = ta_error_value(state, &(ta_error_made){kind, message}, &value);
    if (!ta_guest_realm_switch(state, running) || !made) return false;
    return ta_throw_pending(state, value);
}

ta_binary64 ta_realm_intrinsic(ta_tinyscript_executor *state, uint32_t native, uint32_t realm)
{
    ta_binary64 shared = ta_pack_value(TA_NATIVE, native);
    if (__builtin_expect(!realm, 1)) return shared;
    const ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){realm, ta_guest_realm_table(state)});
    uint64_t list = record ? ta_array_slots(record)[TA_GUEST_REALM_NATIVES] : 0;
    const ta_array *natives = ta_tag_kind(list) == TA_ARRAY ? ta_array_at(state, (uint32_t)list) : NULL;
    if (!natives || natives->sparse || native >= natives->count) return shared;
    uint64_t word = ta_array_slots(natives)[native];
    return ta_tag_kind(word) == TA_FUNCTION ? (ta_binary64){.bits = word} : shared;
}

bool ta_push_realm_native(ta_tinyscript_executor *state, uint32_t native)
{
    uint32_t realm = state->session.guest_realm;
    ta_binary64 held = ta_realm_intrinsic(state, native, realm);
    if (!realm || ta_tag_kind(held.bits) == TA_FUNCTION) return ta_push_slot(state, held);
    ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){realm, ta_guest_realm_table(state)});
    uint64_t list = record ? ta_array_slots(record)[TA_GUEST_REALM_NATIVES] : 0;
    if (ta_tag_kind(list) != TA_ARRAY) return ta_push_slot(state, held);
    if (!ta_make_realm_native(state, native, realm)) return false;
    /* Read again: making the function object may have moved the array. */
    ta_array *natives = ta_writable_array(state, ta_array_at(state, (uint32_t)list), (uint32_t)list);
    if (!natives || natives->sparse || native >= natives->count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_array_slots(natives)[native] = ta_peek(state, 0)->bits;
    /* Its record's [[Prototype]], a native (%Function%, %Error%, %Function.prototype%), is the realm's
     * function object for it, as the realm's build left those it walked (ta_realm_natives_own). */
    const ta_bound_function *made = ta_bound_at(state, *ta_peek(state, 0));
    const ta_record *properties = made ? ta_record_at(state, made->properties) : NULL;
    if (!properties) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(properties->prototype.bits) != TA_NATIVE) return true;
    uint32_t handle = properties->identity;
    if (!ta_push_realm_native(state, (uint32_t)properties->prototype.bits)) return false;
    ta_record *writable = ta_writable_record(state, ta_record_at(state, handle));
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    writable->prototype = ta_pop_slot(state);
    return true;
}

uint32_t ta_well_known_realm(ta_tinyscript_executor *state, uint32_t id, uint32_t handle)
{
    if (handle && id < TA_WELL_KNOWN_COUNT && state->hot.well_known[id] == handle) return state->session.guest_realm;
    uint32_t table = ta_guest_realm_table(state);
    const ta_array *realms = handle && id < TA_WELL_KNOWN_COUNT && table ? ta_array_at(state, table) : NULL;
    for (uint32_t realm = 0; realms && !realms->sparse && realm < realms->count; ++realm) {
        if (realm == state->session.guest_realm) continue;
        const ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){realm, table});
        if (record && (uint32_t)ta_array_slots(record)[id] == handle) return realm;
    }
    return state->session.guest_realm;
}

bool ta_enter_realm(ta_tinyscript_executor *state, uint32_t realm, uint32_t *previous)
{
    *previous = state->session.guest_realm;
    return ta_guest_realm_switch(state, realm);
}

bool ta_enter_function_realm(ta_tinyscript_executor *state, ta_binary64 function, uint32_t *previous)
{
    /* A guest realm's built-in is its own even in a session that never compiled code. */
    return ta_enter_realm(state, ta_function_realm(state, function), previous);
}

bool ta_leave_function_realm(ta_tinyscript_executor *state, uint32_t previous)
{
    return ta_guest_realm_switch(state, previous);
}

/* A realm record of the current realm's ids and its natives' array, and the realms key in its
 * function registry. */
static bool ta_guest_realm_enrol(ta_tinyscript_executor *state, uint32_t *table, ta_binary64 natives)
{
    ta_binary64 words[TA_GUEST_REALM_WORDS] = {0};
    words[TA_GUEST_REALM_NATIVES] = natives;
    if (!ta_array_from_arguments(state, (ta_native_arguments){words, TA_GUEST_REALM_WORDS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    if (!*table) {
        if (!ta_array_from_arguments(state, (ta_native_arguments){&record, 1}, false)) return false;
        *table = (uint32_t)ta_pop_slot(state).bits;
    } else {
        ta_array *realms = ta_writable_array(state, ta_array_at(state, *table), *table);
        if (!realms || realms->count >= UINT16_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_map_pair entry = {.key = ta_index_key(realms->count), .value = record.bits};
        if (!ta_array_put(state, realms, &entry)) return false;
        realms->length = realms->count;
    }
    ta_record *registry = ta_get_function_registry(state);
    ta_map_pair entry = {.key = ta_guest_realms_key(), .value = ta_pack_value(TA_ARRAY, *table).bits};
    if (!registry || !ta_record_put(registry, &entry, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_array *made = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(record)), ta_unpack_scalar(record));
    if (!made) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_guest_realm_save(state, made);
    return true;
}

/* The first handle of a new realm's build, its index, each native's function object of the realm
 * made so far (VOID for none yet), and whether the record walked holds an accessor made. */
typedef struct { uint32_t first, realm; ta_binary64 *made; bool accessors; } ta_realm_natives;

/* A word of the new realm's objects: a shared native becomes the realm's function object for it. */
static bool ta_realm_native_word(ta_tinyscript_executor *state, ta_realm_natives *natives, uint64_t *word)
{
    if (ta_tag_kind(*word) != TA_NATIVE) return true;
    uint32_t native = (uint32_t)*word;
    if (!native || native >= TA_NATIVE_COUNT) return true;
    if (ta_tag_kind(natives->made[native].bits) != TA_FUNCTION) {
        if (!ta_make_realm_native(state, native, natives->realm)) return false;
        natives->made[native] = ta_pop_slot(state);
    }
    *word = natives->made[native].bits;
    return true;
}

/* A property's value: a native, as a word is; a virtual accessor (__proto__, a RegExp flag's getter)
 * becomes an accessor of the realm's natives, so its getter is the realm's too. */
static bool ta_realm_native_value(ta_tinyscript_executor *state, ta_realm_natives *natives, uint64_t *word)
{
    ta_accessor_descriptor accessor;
    if (ta_tag_kind(*word) != 0 || !ta_accessor_pair(state, *word, &accessor)) return ta_realm_native_word(state, natives, word);
    if (!ta_realm_native_word(state, natives, &accessor.get.bits) || !ta_realm_native_word(state, natives, &accessor.set.bits) ||
        !ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
    *word = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
    natives->accessors = true;
    return true;
}

/* Every value of a table of properties or elements. */
static bool ta_realm_native_table(ta_tinyscript_executor *state, ta_realm_natives *natives, ta_ordered_table *table)
{
    for (uint32_t i = 0; table->mapped && i < table->used; ++i)
        if ((table->dense || table->entries[i].key.type) && !ta_realm_native_value(state, natives, &table->values[i])) return false;
    return true;
}

/* Every value word of a record: its prototype and its properties' values, in each of its forms. A
 * word is read again after each change, as making a function object may add a record. */
static bool ta_realm_native_record(ta_tinyscript_executor *state, ta_realm_natives *natives, ta_record *record)
{
    natives->accessors = false;
    if (!ta_realm_native_word(state, natives, &record->prototype.bits)) return false;
    if (record->field_count == TA_RECORD_SHAPED) {
        for (uint32_t i = 0; i < record->compact.shape->count; ++i)
            if (!ta_realm_native_value(state, natives, ta_field_address(record, i))) return false;
    } else if (record->field_count == TA_RECORD_TABLE) {
        if (!ta_realm_native_table(state, natives, record->table)) return false;
    } else {
        for (uint32_t i = 0; i < record->field_count; ++i)
            if (!ta_realm_native_value(state, natives, &ta_record_pairs(record)[i].value)) return false;
    }
    if (natives->accessors) record->has_own_accessors = true; /* Its virtual accessors are real ones now. */
    return true;
}

/* A new realm's built-ins become its own (p4-realms): every native its records and accessors hold,
 * so other.Array !== Array and a call of one runs in the realm. The walk takes the handles the build
 * made, which follow the last one, and those the walk makes itself (a native's record). Natives made
 * later in the realm take theirs from the array the walk leaves on the stack (ta_realm_intrinsic). */
static bool ta_realm_natives_own(ta_tinyscript_executor *state, ta_realm_natives *natives)
{
    natives->made = ta_allocate(ta_heap_arena(state), TA_NATIVE_COUNT * sizeof *natives->made, _Alignof(ta_binary64));
    if (!natives->made) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t native = 0; native < TA_NATIVE_COUNT; ++native) natives->made[native] = ta_pack_value(TA_VOID, 0);
    for (uint32_t id = natives->first; id <= state->hot.object_count; ++id) {
        ta_object *object = &state->hot.objects[-(ptrdiff_t)id];
        if (object->kind == TA_OBJECT_RECORD) {
            if (!ta_realm_native_record(state, natives, object->value.ordinary.record)) return false;
        } else if (object->kind == TA_OBJECT_ARRAY) { /* Array.prototype is an array. */
            ta_array *array = object->value.array;
            if (array->sparse) {
                if (!ta_realm_native_table(state, natives, array->sparse)) return false;
            } else for (uint32_t i = 0; i < array->count; ++i)
                if (!ta_realm_native_value(state, natives, &ta_array_slots(object->value.array)[i])) return false;
        } else if (object->kind == TA_OBJECT_ACCESSOR) {
            ta_accessor_descriptor accessor = object->value.accessor;
            if (!ta_realm_native_word(state, natives, &accessor.get.bits) || !ta_realm_native_word(state, natives, &accessor.set.bits))
                return false;
            state->hot.objects[-(ptrdiff_t)id].value.accessor = accessor;
        }
    }
    return ta_array_from_arguments(state, (ta_native_arguments){natives->made, TA_NATIVE_COUNT}, false);
}

bool ta_guest_realm_create(ta_tinyscript_executor *state, uint32_t *realm)
{
    uint32_t table = ta_guest_realm_table(state), caller = state->session.guest_realm;
    if (!table && (caller || !ta_guest_realm_enrol(state, &table, ta_pack_value(TA_VOID, 0))))
        return caller ? ta_runtime_error(state, TA_TINYSCRIPT_TRAP) : false;
    ta_array *from = ta_guest_realm_record(state, (ta_guest_realm_query){caller, table});
    if (!from) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_guest_realm_save(state, from);
    /* A pristine realm: every intrinsic made again, in the session's heap. Bare names now read the
     * running realm's global (ta_read_intrinsic_binding), not the shared natives. */
    ta_zero(state->hot.well_known, sizeof state->hot.well_known);
    state->hot.root = NULL;
    ta_note_builtins_patched(state);
    ta_clear_caches(state, true);
    ta_zero(state->native_fields, sizeof state->native_fields);
    uint32_t depth = state->hot.value_count, free_head = state->hot.free_head;
    state->hot.free_head = 0; /* The build's handles follow the last one, for the walk. */
    ta_realm_natives natives = {state->hot.object_count + 1, ta_array_at(state, table)->count, NULL, false};
    bool built = ta_build_intrinsics(state) && ta_global_object(state) && state->hot.value_count == depth + 1;
    state->hot.value_count = depth;
    built = built && ta_realm_natives_own(state, &natives);
    state->hot.free_head = free_head;
    built = built && ta_guest_realm_enrol(state, &table, ta_pop_slot(state));
    *realm = built ? ta_array_at(state, table)->count - 1 : 0;
    const ta_array *back = ta_guest_realm_record(state, (ta_guest_realm_query){caller, table});
    if (!back) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_guest_realm_load(state, back);
    return built;
}

ta_tinyscript_executor *ta_swap_in(ta_tinyscript_invocation *session)
{
    ta_tinyscript_executor *executor = session->executor;
    /* The current session stays as it is: parking it would collect its heap under the caches. */
    if (executor->current == session) return executor;
    const ta_tinyscript_module *previous = executor->session.program;
    if (executor->current && !ta_park(executor)) return NULL;
    if (session->parked) {
        const uint8_t *parked = session->parked_at;
        ta_copy(executor, parked, TA_SESSION_HOT_BYTES);
        parked += TA_SESSION_HOT_BYTES;
        ta_copy(&executor->session, parked, sizeof executor->session);
        parked += sizeof executor->session;
        size_t values = executor->hot.value_count * sizeof *executor->hot.values;
        ta_copy(executor->hot.values, parked, values);
        /* The frames and their locals go back where they were: the executor's segments stay until
         * it closes. */
        const uint8_t *at = parked + values;
        for (uint32_t i = 0; i < executor->session.frame_count; ++i, at += sizeof(ta_frame))
            ta_copy(ta_frame_at(executor, i), at, sizeof(ta_frame));
        for (uint32_t i = 0; i < executor->session.frame_count; ++i) {
            const ta_frame *frame = ta_frame_at(executor, i);
            ta_copy(frame->locals, at, frame->function->frame_width * sizeof(ta_binary64));
            at += frame->function->frame_width * sizeof(ta_binary64);
        }
        ta_copy(&executor->local_top, at, sizeof executor->local_top);
        ta_copy(&executor->local_end, at + sizeof executor->local_top, sizeof executor->local_end);
        if (session->kept.parked_block)
            executor->allocator.release(executor->allocator.context, session->parked_at, session->parked);
        session->kept.parked_block = false;
        session->parked = 0;
    } else {
        ta_unkeep(executor, session);
        ta_clear_frames(executor); /* At rest: no frames, and its next locals start at the inline segment. */
    }
    const ta_image_heap *image = &executor->session.program->image;
    ta_copy(executor->hot.well_known, image->well_known, sizeof executor->hot.well_known);
    for (uint32_t i = 0; i < image->session_well_known_count; ++i)
        executor->hot.well_known[image->session_well_known[i]] = session->well_known[i];
    ta_clear_caches(executor, previous != NULL && previous == executor->session.program);
    executor->current = session;
    if (__builtin_expect(executor->session.guest_realm != 0, 0)) {
        uint16_t guest_realm = executor->session.guest_realm;
        executor->session.guest_realm = 0;
        if (!ta_guest_realm_switch(executor, guest_realm)) return NULL;
    }
    return executor;
}

static ta_tinyscript_executor *ta_executor_in(ta_arena *arena)
{
    ta_tinyscript_executor *executor = ta_allocate(arena, sizeof *executor, _Alignof(ta_tinyscript_executor));
    if (executor) {
        executor->current = NULL;
        executor->session.module = executor->session.program = NULL;
        for (unsigned i = 0; i < TA_IMAGE_KEY_CACHE; ++i) executor->hot.image_keys[i].name = -1;
        ta_zero(executor->hot.fields, sizeof executor->hot.fields);
        ta_zero(executor->hot.cached_records, sizeof executor->hot.cached_records);
        executor->hot.cached_sets = 0;
        ta_load_native_routes(executor);
        ta_zero_epoch_caches(&executor->hot);
        ta_zero(executor->hot.namespace_reads, sizeof executor->hot.namespace_reads);
        executor->hot.field_epoch = 1;
        executor->hot.program_epoch = ta_program_epoch_first;
        executor->hot.shared_epoch = executor->hot.field_epoch; /* No session yet: ta_clear_caches sets it. */
        ta_zero(executor->layout_fields, sizeof executor->layout_fields);
        ta_zero(executor->native_fields, sizeof executor->native_fields);
        ta_zero(executor->image_overrides, sizeof executor->image_overrides);
        executor->layout_epoch = 1;
        executor->layouts_indexed = false;
        executor->packing = executor->pressure = false;
        executor->thrown.owner = NULL; /* no throw recorded yet: ta_unwind compares it */
        executor->thrown.bits = 0;
        executor->thrown.below[0].function = NULL;
        executor->allocator = (ta_tinyscript_allocator){0};
        executor->linked = NULL;
        executor->external_call = NULL; /* A native run's: the wasm-host runtime sets its own. */
        executor->drain_heap_limit = 0;
        executor->host_roots = NULL;
        executor->host_root_count = 0;
        executor->replay = NULL;
        executor->realms = 0;
        executor->frame_chunks = NULL;
        executor->rest_base = executor->rest_top = executor->rest_end = NULL;
        executor->effect_packet = (ta_buffer){0};
        executor->host_packet = executor->host_scratch = (ta_buffer){0};
        executor->host_owned = 0;
        executor->local_chunks = NULL;
        executor->local_chunk_count = executor->local_chunk_capacity = 0;
        executor->regexp_stack = NULL;
        executor->regexp_stack_words = 0;
        ta_clear_frames(executor);
        executor->frame_chunk_count = executor->frame_chunk_capacity = executor->frame_limit = 0;
        executor->native.journal.pausable = executor->native.journal.replaying = false;
    }
    return executor;
}

/* Whether two of the caller's buffers share a byte. */
static bool ta_buffers_overlap(ta_buffer a, ta_buffer b)
{
    uintptr_t p = (uintptr_t)a.data, q = (uintptr_t)b.data;
    return p && q && a.capacity && b.capacity && p < q + b.capacity && q < p + a.capacity;
}

/* The bytes a host buffer of the engine request's takes from the allocator: none when it has data, or
 * without an allocator; else its capacity. */
static size_t ta_host_buffer_bytes(const ta_tinyscript_engine_request *request, ta_buffer buffer)
{
    if (buffer.data || !request->allocator.allocate) return 0;
    return buffer.capacity;
}

/* Whether a host buffer of the engine request's resolves to some bytes: its own, or a block of the
 * allocator's. A host hook needs both, so that its reports never stop a run with LIMIT for want of
 * them. */
static bool ta_host_buffer_given(const ta_tinyscript_engine_request *request, ta_buffer buffer)
{
    return buffer.capacity && (buffer.data || request->allocator.allocate);
}

enum { TA_HOST_HOOKS_KNOWN = TA_TINYSCRIPT_HOOK_PROMISE_REJECTION | TA_TINYSCRIPT_HOOK_COMPILE_STRINGS };

enum { TA_HOST_PACKET_OWNED = 1, TA_HOST_SCRATCH_OWNED = 2 };

static void ta_release_host_buffers(ta_tinyscript_executor *engine)
{
    ta_tinyscript_allocator *allocator = &engine->allocator;
    if (engine->host_owned & TA_HOST_PACKET_OWNED)
        allocator->release(allocator->context, engine->host_packet.data, engine->host_packet.capacity);
    if (engine->host_owned & TA_HOST_SCRATCH_OWNED)
        allocator->release(allocator->context, engine->host_scratch.data, engine->host_scratch.capacity);
    engine->host_owned = 0;
    engine->host_packet = engine->host_scratch = (ta_buffer){0};
}

ta_tinyscript_version_number ta_tinyscript_version(void)
{
    return (ta_tinyscript_version_number){TA_TINYSCRIPT_VERSION_MAJOR, TA_TINYSCRIPT_VERSION_MINOR, TA_TINYSCRIPT_VERSION_PATCH};
}

uint32_t ta_tinyscript_host_protocol_version(void)
{
    enum { host_protocol_version = 1 }; /* spec/host-protocol.xml's version. */
    return host_protocol_version;
}

ta_tinyscript_status ta_tinyscript_engine_open(const ta_tinyscript_engine_request *request,
                                               ta_tinyscript_engine **engine)
{
    if (!engine) return TA_TINYSCRIPT_INVALID;
    *engine = NULL;
    ta_tinyscript_executor **executor = engine;
    const ta_tinyscript_shared_memory *shared = request ? &request->shared : NULL;
    if (!request || !request->workspace.data || !request->allocator.allocate != !request->allocator.release ||
        !shared->create != !shared->open || !shared->create != !shared->release ||
        ta_buffers_overlap(request->host_packet, request->host_scratch) ||
        ta_buffers_overlap(request->host_packet, request->workspace) ||
        ta_buffers_overlap(request->host_scratch, request->workspace) ||
        (request->host_hooks & ~(uint32_t)TA_HOST_HOOKS_KNOWN) ||
        (request->host_hooks && (!ta_host_buffer_given(request, request->host_packet) ||
                                 !ta_host_buffer_given(request, request->host_scratch))))
        return TA_TINYSCRIPT_INVALID;
    ta_arena arena = {request->workspace.data, request->workspace.capacity, 0, NULL};
    *executor = ta_executor_in(&arena);
    if (!*executor) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_allocator allocator = request->allocator;
    size_t packet = ta_host_buffer_bytes(request, request->host_packet);
    size_t scratch = ta_host_buffer_bytes(request, request->host_scratch);
    (*executor)->host_packet = packet ? (ta_buffer){allocator.allocate(allocator.context, packet, 8), packet, 0} :
        request->host_packet.data ? request->host_packet : (ta_buffer){0};
    (*executor)->host_scratch = scratch ? (ta_buffer){allocator.allocate(allocator.context, scratch, 8), scratch, 0} :
        request->host_scratch.data ? request->host_scratch : (ta_buffer){0};
    (*executor)->allocator = allocator;
    (*executor)->host_owned = (uint8_t)((packet && (*executor)->host_packet.data ? TA_HOST_PACKET_OWNED : 0) |
        (scratch && (*executor)->host_scratch.data ? TA_HOST_SCRATCH_OWNED : 0));
    if ((packet && !(*executor)->host_packet.data) || (scratch && !(*executor)->host_scratch.data)) {
        ta_release_host_buffers(*executor);
        *executor = NULL;
        return TA_TINYSCRIPT_LIMIT;
    }
    (*executor)->rest_base = (*executor)->rest_top = arena.data + arena.used;
    (*executor)->rest_end = arena.data + arena.capacity;
    (*executor)->allocator = request->allocator;
    (*executor)->shared = request->shared;
    (*executor)->track_rejections = (request->host_hooks & TA_TINYSCRIPT_HOOK_PROMISE_REJECTION) != 0;
    (*executor)->vet_compile = (request->host_hooks & TA_TINYSCRIPT_HOOK_COMPILE_STRINGS) != 0;
    (*executor)->compile_cache_bytes = request->allocator.allocate ? request->compile_cache_bytes : 0;
    /* Two frames per guest call (the callee's and the call's return). */
    uint32_t depth = request->max_call_depth;
    (*executor)->frame_limit = depth == 0 ? 0 : depth > UINT32_MAX / 4 ? UINT32_MAX / 2 : depth * 2 + 2;
    return TA_TINYSCRIPT_OK;
}

/* A session record: its fixed part and the well-known ids it keeps of its own. */
static size_t ta_session_bytes(const ta_tinyscript_module *module)
{
    return sizeof(ta_tinyscript_invocation) + module->image.session_well_known_count * sizeof(uint32_t);
}

static ta_binary64 *ta_session_slots(ta_tinyscript_invocation *session, const ta_tinyscript_module *module)
{
    uintptr_t at = (uintptr_t)session + ta_session_bytes(module);
    return (ta_binary64 *)(at + (-at & (uintptr_t)(_Alignof(ta_binary64) - 1)));
}

typedef struct {
    ta_tinyscript_executor *executor; /* NULL: the record arena holds one of its own. */
    ta_bytes input;
    ta_wire_join cli_arguments;
    /* An offload's arguments (a u32 count, then each as a u32 length and its bytes, little-endian),
     * copied with the request's input into the record, which are borrowed for the call only; NULL
     * for a session that borrows them. */
    const ta_bytes *owned;
    ta_arena record;   /* The session record, its slots and globals; and its heap, without heap. */
    uint8_t *heap;     /* A block of the allocator's for the heap, or NULL. */
    size_t heap_bytes;
} ta_session_setup;

static uint32_t ta_little32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* The record's bytes for copies of the input and the encoded arguments (checked by the reload). */
static size_t ta_owned_bytes(const ta_tinyscript_session_request *request, ta_bytes arguments)
{
    uint32_t count = arguments.length >= 4 ? ta_little32(arguments.data) : 0;
    return request->input.length + arguments.length + 16 + (size_t)count * sizeof(ta_bytes);
}

static bool ta_own_inputs(ta_arena *arena, const ta_tinyscript_session_request *request, ta_session_setup *setup)
{
    if (request->input.data) {
        uint8_t *input = ta_allocate(arena, request->input.length, 1);
        if (!input) return false;
        ta_copy(input, request->input.data, request->input.length);
        setup->input = (ta_bytes){input, request->input.length};
    }
    ta_bytes encoded = *setup->owned;
    uint32_t count = ta_little32(encoded.data);
    if (!count) return true;
    ta_bytes *arguments = ta_allocate(arena, count * sizeof *arguments, _Alignof(ta_bytes));
    uint8_t *copy = ta_allocate(arena, encoded.length, 1);
    if (!arguments || !copy) return false;
    ta_copy(copy, encoded.data, encoded.length);
    size_t at = 4;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t length = ta_little32(copy + at);
        arguments[i] = (ta_bytes){copy + at + 4, length};
        at += 4 + (size_t)length;
    }
    setup->cli_arguments = (ta_wire_join){arguments, count};
    return true;
}

/* Opens a session and leaves it swapped in. */
static ta_tinyscript_status ta_open_state(const ta_tinyscript_session_request *request, ta_session_setup setup,
                                          ta_tinyscript_invocation **invocation)
{
    const ta_tinyscript_module *module = request->program;
    uint32_t slot_count = request->slot_count;
    ta_arena arena = setup.record;
    ta_tinyscript_executor *state = setup.executor ? setup.executor : ta_executor_in(&arena);
    ta_tinyscript_invocation *session = ta_allocate(&arena, ta_session_bytes(request->program), _Alignof(ta_tinyscript_invocation));
    if (state == NULL || session == NULL) return TA_TINYSCRIPT_LIMIT;
    if (state->current && !ta_park(state)) return TA_TINYSCRIPT_LIMIT;
    session->executor = state; /* Its saved state is written when it is parked. */
    session->parked = 0;
    session->parked_at = NULL;
    session->kept.parked_block = false;
    session->record_bytes = 0;
    session->time_zone = request->time_zone;
    session->spill = (ta_arena_spill){0};
    if (slot_count > (arena.capacity - arena.used) / sizeof *state->session.slots) return TA_TINYSCRIPT_LIMIT;
    const ta_tinyscript_module *previous = state->session.program;
    ta_zero(state, TA_SESSION_HOT_BYTES);
    state->session = (ta_session_rest){0};
    state->session.workspace_start = setup.heap ? setup.heap : setup.record.data;
    state->session.slots = ta_allocate(&arena, slot_count * sizeof *state->session.slots, _Alignof(ta_binary64));
    if (!state->session.slots) return TA_TINYSCRIPT_LIMIT;
    state->session.slot_count = slot_count;
    for (uint32_t i = 0; i < slot_count; ++i) state->session.slots[i].bits = ta_tag_prefix(TA_VOID);
    if (module->mutable_globals) {
        if (module->mutable_globals > (arena.capacity - arena.used) / sizeof *state->session.globals) return TA_TINYSCRIPT_LIMIT;
        state->session.globals = ta_allocate(&arena, module->mutable_globals * sizeof *state->session.globals, _Alignof(ta_binary64));
        if (!state->session.globals) return TA_TINYSCRIPT_LIMIT;
        for (uint32_t i = 0; i < module->global_count; ++i) {
            const ta_global *global = &module->globals[i];
            if (global->slot) state->session.globals[global->slot - 1] = global->initial;
        }
    }
    if (setup.owned && !ta_own_inputs(&arena, request, &setup)) return TA_TINYSCRIPT_LIMIT;
    ta_bytes input = setup.input;
    state->session.cli_arguments = setup.cli_arguments;
    state->session.module = state->session.program = module;
    /* A new session's handles and layouts are none of the last one's, as at a swap. */
    ta_clear_caches(state, previous != NULL && previous == module);
    ta_copy(state->hot.well_known, module->image.well_known, sizeof state->hot.well_known);
    state->hot.root = module->image.root;
    state->hot.has_guest_accessors = module->image.has_guest_accessors;
    state->hot.image_top = module->image.top;
    state->hot.image_count = module->image.count;
    if (module->table_count) {
        state->hot.image_slots = module->tables[0].slots;
        state->hot.image_slot_count = module->tables[0].length;
    }
    state->session.result_type = TA_VOID;
    state->hot.status = TA_TINYSCRIPT_OK;
    state->session.next_request = 1;
    state->session.resume_kind = TA_TINYSCRIPT_NEXT;
    uint8_t *heap = setup.heap ? setup.heap : arena.data + arena.used;
    size_t heap_bytes = setup.heap ? setup.heap_bytes : arena.capacity - arena.used;
    /* A heap in a caller's workspace uses at most TA_HEAP_CEILING of it: the session record counts it in 32 bits. */
    if (heap_bytes > TA_HEAP_CEILING) heap_bytes = TA_HEAP_CEILING;
    uintptr_t end = (uintptr_t)(heap + heap_bytes);
    size_t padding = end % _Alignof(ta_object);
    if (padding > heap_bytes) return TA_TINYSCRIPT_LIMIT;
    state->hot.managed = (ta_arena){heap, heap_bytes - padding, 0, NULL};
    state->hot.objects = (ta_object *)(end - padding);
    state->session.collect_below = module->explicit_abi ? state->hot.managed.capacity / 2 : 0;
    for (unsigned i = 0; i < TA_IMAGE_KEY_CACHE; ++i) state->hot.image_keys[i].name = -1;
    state->session.input = input.data ? input : (ta_bytes){(const uint8_t *)ta_default_input, sizeof ta_default_input - 1};
    state->session.workspace_end = (uint8_t *)state->hot.objects;
    if (!ta_grow_memory(state, module->pages)) return TA_TINYSCRIPT_LIMIT;
    if (module->memory_writable) {
        for (uint32_t i = 0; i < module->segment_count; ++i)
            ta_linear_copy(state, module->segments[i].offset, module->segments[i].bytes);
        if (module->input_memory) {
            uint8_t length[4];
            for (unsigned i = 0; i < 4; ++i) length[i] = (uint8_t)(state->session.input.length >> (8 * i));
            ta_linear_copy(state, TA_INPUT_ADDRESS, (ta_bytes){length, 4});
            ta_linear_copy(state, TA_INPUT_ADDRESS + 4, state->session.input);
        }
    }
    state->current = session;
    *invocation = session;
    return TA_TINYSCRIPT_OK;
}

/* A realm whose heap is the allocator's: a record block that never moves (the session, its slots
 * and globals) and a main heap block the safe points resize. The ceiling counts every block. */
static ta_tinyscript_status ta_open_growing(const ta_tinyscript_session_request *request, const ta_bytes *owned,
                                             ta_tinyscript_invocation **realm)
{
    ta_tinyscript_executor *executor = request->engine;
    ta_tinyscript_allocator allocator = executor->allocator;
    const ta_tinyscript_module *module = request->program;
    if (!allocator.allocate) return TA_TINYSCRIPT_INVALID;
    /* The record, its slots aligned after it (the allocator's blocks are 8-aligned), and globals. */
    size_t record = ((ta_session_bytes(module) + 7) & ~(size_t)7) + ((size_t)request->slot_count + module->mutable_globals) * 8 +
        (owned ? ta_owned_bytes(request, *owned) : 0);
    size_t heap = TA_HEAP_INITIAL + (module->memory_writable ? (size_t)module->pages * TA_PAGE_BYTES : 0);
    /* The embedder's cap, or none for capacity 0: then only what the session record counts bounds it. */
    size_t cap = request->workspace.capacity;
    size_t ceiling = cap && cap < TA_HEAP_CEILING ? cap : TA_HEAP_CEILING;
    if (record > ceiling || heap > ceiling - record) return TA_TINYSCRIPT_LIMIT;
    uint8_t *record_block = allocator.allocate(allocator.context, record, 8);
    uint8_t *heap_block = record_block ? allocator.allocate(allocator.context, heap, 8) : NULL;
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    if (heap_block) status = ta_open_state(request, (ta_session_setup){.executor = executor, .input = request->input,
        .cli_arguments = {request->cli_arguments, request->cli_argument_count}, .owned = owned,
        .record = {record_block, record, 0, NULL}, .heap = heap_block, .heap_bytes = heap}, realm);
    if (status != TA_TINYSCRIPT_OK) {
        if (heap_block) allocator.release(allocator.context, heap_block, heap);
        if (record_block) allocator.release(allocator.context, record_block, record);
        *realm = NULL;
        return status;
    }
    ta_tinyscript_invocation *session = *realm;
    session->record_bytes = (uint32_t)record; /* record + heap is at most the ceiling. */
    session->spill = (ta_arena_spill){.main = heap_block, .main_bytes = (uint32_t)heap,
        .total = (uint32_t)(record + heap), .ceiling = (uint32_t)ceiling};
    executor->hot.managed.spill = &session->spill;
    executor->session.collect_below = TA_HEAP_INITIAL / 4;
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_session_open(const ta_tinyscript_session_request *request, const ta_bytes *owned,
                                           ta_tinyscript_session **session)
{
    if (!session) return TA_TINYSCRIPT_INVALID;
    *session = NULL;
    if (!request || !request->program || !request->engine ||
        (request->input.length != 0 && request->input.data == NULL) || request->input.length > TA_PAGE_BYTES - 4 ||
        (request->cli_argument_count != 0 && request->cli_arguments == NULL) ||
        ta_buffers_overlap(request->workspace, request->engine->host_packet) ||
        ta_buffers_overlap(request->workspace, request->engine->host_scratch)) return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < request->cli_argument_count; ++i)
        if (request->cli_arguments[i].length != 0 && request->cli_arguments[i].data == NULL) return TA_TINYSCRIPT_INVALID;
    ta_buffer workspace = request->workspace;
    ta_tinyscript_status status = !workspace.data ? ta_open_growing(request, owned, session) :
        ta_open_state(request, (ta_session_setup){.executor = request->engine, .input = request->input,
            .cli_arguments = {request->cli_arguments, request->cli_argument_count}, .owned = owned,
            .record = {workspace.data, workspace.capacity, 0, NULL}}, session);
    if (status != TA_TINYSCRIPT_OK) return status;
    ++request->engine->realms;
    (*session)->executor->session.fresh = true;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_session_open(const ta_tinyscript_session_request *request,
                                                ta_tinyscript_session **session)
{
    return ta_session_open(request, NULL, session);
}

ta_tinyscript_status ta_session_open_owned(const ta_tinyscript_session_request *request, ta_bytes arguments,
                                           ta_tinyscript_session **session)
{
    return ta_session_open(request, &arguments, session);
}

bool ta_input_is_default(const ta_tinyscript_executor *state)
{
    return state->session.input.data == (const uint8_t *)ta_default_input;
}

void ta_session_reloaded(ta_tinyscript_executor *state)
{
    ta_clear_session_layouts(state);
    ta_load_override_mask(state);
    ta_invalidate_fields(state);
    state->layouts_indexed = false;
    state->session.iterator_result_layout = 0;
    /* compiler.allow approvals name the source engine's compile cache entries: asked again here,
     * once the overrides make the session's copy of the registry the one it reads. */
    ta_compile_vets_forget(state);
}

ta_tinyscript_time_zone ta_realm_time_zone(const ta_tinyscript_executor *state)
{
    const ta_tinyscript_time_zone *zone = state->current ? state->current->time_zone : NULL;
    return zone ? *zone : (ta_tinyscript_time_zone){0};
}

ta_tinyscript_status ta_tinyscript_engine_close(ta_tinyscript_engine *engine)
{
    ta_tinyscript_executor *executor = engine;
    if (!executor) return TA_TINYSCRIPT_INVALID;
    /* A session still open may hold code the cache owns (a parked one is not current). */
    if (executor->current || executor->realms || (executor->linked && executor->linked->link_count)) return TA_TINYSCRIPT_INVALID;
    if (executor->linked) ta_linked_close(executor);
    ta_release_frames(executor);
    ta_release_host_buffers(executor);
    return TA_TINYSCRIPT_OK;
}

/* A shared memory block as a new TA_OBJECT_SHARED handle holding the reference the caller took,
 * pushed; the session is marked as holding shared memory (d-shared-memory). ta_release_shared gives
 * a handle's block back when the handle is TA_OBJECT_SHARED, and does nothing otherwise. */
static void ta_release_shared(ta_tinyscript_executor *state, uint32_t id)
{
    const ta_object *object = state->hot.objects - id;
    if (object->kind == TA_OBJECT_SHARED) state->shared.release(state->shared.context, object->value.shared);
}

static bool ta_new_shared(ta_tinyscript_executor *state, ta_tinyscript_shared_block *block)
{
    state->hot.has_shared = true;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_SHARED, .value.shared = block});
}

/* The block as a handle, which holds the reference just taken; a handle that cannot be made gives
 * it back. */
static bool ta_hold_shared(ta_tinyscript_executor *state, ta_tinyscript_shared_block *block, uint32_t *store)
{
    if (!ta_new_shared(state, block)) {
        state->shared.release(state->shared.context, block);
        return false;
    }
    *store = (uint32_t)ta_pop(state);
    return true;
}

bool ta_new_shared_block(ta_tinyscript_executor *state, const ta_tinyscript_shared_request *request, uint32_t *store)
{
    if (!state->shared.create) return ta_unsupported(state, "SharedArrayBuffer needs the host's shared memory (ta_tinyscript_shared_memory)");
    ta_tinyscript_shared_block *block = state->shared.create(state->shared.context, request);
    if (!block) return ta_language_error(state, TA_ERROR_RANGEERROR, "Array buffer allocation failed");
    return ta_hold_shared(state, block, store);
}

bool ta_open_shared(ta_tinyscript_executor *state, uint64_t id, uint32_t *store)
{
    ta_tinyscript_shared_block *block = state->shared.open ? state->shared.open(state->shared.context, id) : NULL;
    return block && ta_hold_shared(state, block, store);
}

/* Whether a session has held shared memory, read where its state lies: the executor while it is
 * current, its parked copy, or what it keeps at rest. */
static bool ta_session_has_shared(const ta_tinyscript_invocation *realm)
{
    if (realm->executor->current == realm) return realm->executor->hot.has_shared;
    if (realm->parked) return ((const ta_hot_state *)(const void *)realm->parked_at)->has_shared;
    return realm->kept.has_shared;
}

ta_tinyscript_status ta_tinyscript_session_close(ta_tinyscript_session *realm)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    /* Every shared block the session still holds goes back to the host first; a session that cannot
     * be swapped in to read its handles stays open (INVALID: the session the engine runs could not park). */
    if (ta_session_has_shared(realm)) {
        ta_tinyscript_executor *state = ta_swap_in(realm);
        if (!state) return TA_TINYSCRIPT_INVALID;
        for (uint32_t id = state->hot.object_count; id > 0; --id) ta_release_shared(state, id);
        state->hot.has_shared = false;
    }
    ta_tinyscript_executor *executor = realm->executor;
    if (executor->realms) --executor->realms;
    if (executor->linked) ta_linked_forget(executor, realm);
    ta_heap_overflow overflow = {0};
    /* Where its overflow blocks are listed: the executor's while it is current, its parked copy,
     * or, at rest, its tail. Tested once: closing a current realm clears executor->current. */
    bool current = executor->current == realm;
    if (current) {
        overflow = executor->session.overflow;
        executor->current = NULL;
    } else if (realm->parked) {
        ta_copy(&overflow, realm->parked_at + TA_SESSION_HOT_BYTES + offsetof(ta_session_rest, overflow),
            sizeof overflow);
    }
    /* With no session current, the program the executor names may be closed and another made at its
     * address: the next session's program is then not the last one's, nor are its answers. */
    if (!executor->current) {
        executor->session.module = executor->session.program = NULL;
        ta_new_program_epoch(executor);
    }
    if (!realm->record_bytes) return TA_TINYSCRIPT_OK;
    ta_arena_spill spill = realm->spill;
    if (!current && !realm->parked) overflow.blocks = spill.tail;
    ta_tinyscript_allocator allocator = executor->allocator;
    void *context = allocator.context;
    for (ta_overflow *block = overflow.blocks, *next; block; block = next) {
        next = block->next;
        allocator.release(context, block->start, block->bytes);
    }
    allocator.release(context, spill.main, spill.main_bytes);
    if (realm->kept.parked_block) allocator.release(context, realm->parked_at, realm->parked);
    allocator.release(context, realm, realm->record_bytes);
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_import_concrete_value(ta_tinyscript_executor *state, uint8_t expected,
                                            const ta_tinyscript_value *value)
{
    if (value->bytes.length != 0 && value->bytes.data == NULL) return TA_TINYSCRIPT_INVALID;
    double scalar = 0;
    switch (expected) {
        case TA_F32:
            if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE) return TA_TINYSCRIPT_INVALID;
            return ta_push_slot(state, (ta_binary64){.bits = ta_demote_f64(value->number)}) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        case TA_I64: {
            if (value->kind != TA_TINYSCRIPT_I64_VALUE || value->bytes.length != 8) return TA_TINYSCRIPT_INVALID;
            uint64_t bits = 0;
            for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)value->bytes.data[i] << (8 * i);
            return ta_push_slot(state, (ta_binary64){.bits = bits}) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        }
        case TA_NUMBER:
            if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE) return TA_TINYSCRIPT_INVALID;
            scalar = value->number;
            break;
        case TA_BOOLEAN:
            scalar = value->number;
            if (state->session.program->scalar_abi) {
                if (value->kind != TA_TINYSCRIPT_BOOLEAN_VALUE || (scalar != 0 && scalar != 1))
                    return TA_TINYSCRIPT_INVALID;
            } else if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE || !(scalar >= INT32_MIN && scalar <= INT32_MAX) ||
                       (double)(int32_t)scalar != scalar) return TA_TINYSCRIPT_INVALID;
            scalar = (double)(int32_t)scalar;
            break;
        case TA_NULL:
            if (value->kind != TA_TINYSCRIPT_NULL_VALUE) return TA_TINYSCRIPT_INVALID;
            scalar = 0;
            break;
        case TA_BIGINT: {
            bool negative = value->kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE;
            if ((!negative && value->kind != TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE) ||
                (value->bytes.length != 0 && value->bytes.data[0] == 0)) return TA_TINYSCRIPT_INVALID;
            ta_bigint *v = ta_bigint_decode(&state->hot.managed, value->bytes,
                negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE);
            return ta_managed_store(state, v) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->hot.status;
        }
        case TA_STRING: {
            ta_bytes bytes = value->bytes;
            if (value->kind != TA_TINYSCRIPT_STRING_VALUE || (bytes.length & 1u) != 0) return TA_TINYSCRIPT_INVALID;
            if (bytes.length / 2 > INT32_MAX) return TA_TINYSCRIPT_LIMIT;
            if (bytes.length <= 2) {
                scalar = INT32_MIN;
                if (bytes.length == 2) scalar += 1u + bytes.data[0] + ((uint32_t)bytes.data[1] << 8);
                break;
            }
            uint8_t *copy = ta_allocate(&state->hot.managed, bytes.length, 1);
            if (copy == NULL) return TA_TINYSCRIPT_LIMIT;
            ta_copy(copy, bytes.data, bytes.length);
            return ta_store_object(state, ta_flat_string(copy, (uint32_t)bytes.length)) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->hot.status;
        }
        default: return TA_TINYSCRIPT_INVALID;
    }
    return ta_push(state, scalar) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->hot.status;
}

static ta_tinyscript_status ta_import_value(ta_tinyscript_executor *state, uint8_t expected,
                                            const ta_tinyscript_value *value)
{
    if (expected != TA_DYNAMIC) return ta_import_concrete_value(state, expected, value);
    uint8_t kind;
    switch (value->kind) {
        case TA_TINYSCRIPT_NUMBER_VALUE: kind = TA_NUMBER; break;
        case TA_TINYSCRIPT_BOOLEAN_VALUE: kind = TA_BOOLEAN; break;
        case TA_TINYSCRIPT_NULL_VALUE: kind = TA_NULL; break;
        case TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE: case TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE: kind = TA_BIGINT; break;
        case TA_TINYSCRIPT_STRING_VALUE: kind = TA_STRING; break;
        case TA_TINYSCRIPT_UNDEFINED_VALUE:
            return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        default: return TA_TINYSCRIPT_INVALID;
    }
    ta_tinyscript_status status = ta_import_concrete_value(state, kind, value);
    if (status == TA_TINYSCRIPT_OK) {
        ta_binary64 *top = &state->hot.values[state->hot.value_count - 1];
        *top = ta_pack_value(kind, top->number);
    }
    return status;
}

/* A terminal call has no resumable stack. Its result and the realm's
 * slots remain observable until the next successful call. A run its fuel
 * stopped (YIELD) is abandoned here, before anything else touches the
 * realm: its frames and values go as a thrown exception unwinds them, but
 * no guest code runs (no finally block, no iterator's return), a native it
 * paused is dropped, and a generator whose body was on the stack reads as
 * completed (ta_generator_resume). What the run wrote stays. A stopped
 * module start leaves the start failed (TRAP), as a trap in it does. */
static void ta_abandon(ta_tinyscript_executor *realm)
{
    ta_clear_frames(realm);
    realm->hot.value_count = 0;
    realm->hot.pending = 0;
    realm->hot.pending_error = 0;
    ta_native_journal_end(realm);
    realm->session.promise_draining = false;
    realm->session.fuel_credit = 0;
    realm->session.module = realm->session.program;
    ta_guest_realm_home(realm);
    realm->session.effect = (ta_tinyscript_outcome){0};
    realm->session.pending_intrinsic = 0;
    realm->session.effect_truth_result = false;
    realm->session.effect_result = 0;
    realm->session.effect_date_result = 0;
    realm->session.effect_intl_result = false;
    realm->session.effect_atomics = 0;
    realm->session.compile_vet = TA_VET_NONE;
    realm->session.compile_vet_failed = 0;
    realm->session.resume_kind = TA_TINYSCRIPT_NEXT;
    realm->session.result_type = TA_VOID;
    realm->session.result_bits = 0;
    realm->hot.status = realm->session.initializing ? TA_TINYSCRIPT_TRAP : TA_TINYSCRIPT_OK;
}

static bool ta_between_calls(ta_tinyscript_executor *realm)
{
    /* A run paused on a notification, a start waiting on async replies, or a run that ended short of
     * room (LIMIT) is abandoned as one its fuel stopped is. */
    if (realm && (realm->hot.status == TA_TINYSCRIPT_YIELD || realm->hot.status == TA_TINYSCRIPT_NOTIFY ||
                  realm->hot.status == TA_TINYSCRIPT_WAITING || realm->hot.status == TA_TINYSCRIPT_LIMIT))
        ta_abandon(realm);
    return realm && (realm->hot.status == TA_TINYSCRIPT_OK || realm->hot.status == TA_TINYSCRIPT_DONE ||
                     realm->hot.status == TA_TINYSCRIPT_THROWN || realm->hot.status == TA_TINYSCRIPT_TRAP);
}

/* ta_tinyscript_cancel: any call in flight is abandoned; a session between calls stays as it is. */
static ta_tinyscript_status ta_executor_cancel(ta_tinyscript_executor *realm)
{
    if (realm->hot.status == TA_TINYSCRIPT_EFFECT || realm->hot.status == TA_TINYSCRIPT_SUSPENDED) ta_abandon(realm);
    return ta_between_calls(realm) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
}

static ta_tinyscript_status ta_executor_write_slot(ta_tinyscript_executor *realm, uint32_t slot,
                                              const ta_tinyscript_value *value)
{
    ta_heap_safe_point(realm);
    if (!ta_between_calls(realm) || slot >= realm->session.slot_count) return TA_TINYSCRIPT_INVALID;
    if (!value) {
        realm->session.slots[slot].bits = ta_tag_prefix(TA_VOID);
        return TA_TINYSCRIPT_OK;
    }
    /* A primitive import allocates at most one handle, as its final step.
     * Reserve a stack lane up front, so failure cannot consume a handle. */
    size_t used = realm->hot.managed.used;
    uint32_t previous = realm->hot.status;
    realm->hot.value_count = 0;
    ta_tinyscript_status status = ta_import_value(realm, TA_DYNAMIC, value);
    if (status == TA_TINYSCRIPT_OK) realm->session.slots[slot] = realm->hot.values[0];
    else realm->hot.managed.used = used;
    realm->hot.value_count = 0;
    realm->hot.status = previous;
    return status;
}

/* Whether a session value suits argument i of function: its source type, any for a dynamic one. */
static bool ta_argument_fits(const ta_prepared_function *function, uint32_t i, ta_binary64 value)
{
    uint8_t expected = function->source_signature ? function->source_signature[i + 1] : function->type->arguments[i];
    if (expected == TA_F32) expected = TA_NUMBER;
    if (expected == TA_ITER_RESULT) expected = TA_RECORD;
    return expected == TA_DYNAMIC || ta_tag_kind(value.bits) == expected;
}

/* A session value as argument i's WebAssembly lane. */
static ta_binary64 ta_argument_lane(const ta_prepared_function *function, uint32_t i, ta_binary64 value)
{
    uint8_t lane = function->type->arguments[i];
    if (lane == TA_F32) return (ta_binary64){.bits = ta_demote_f64(value.number)};
    return lane == TA_I64 ? value : (ta_binary64){.number = ta_unpack_scalar(value)};
}

/* The arguments of a call on the value stack, from the request's one source: slots (checked before
 * any is placed, so placing cannot fail), values (imported as their lanes take them), or cbor_args
 * (each item imported through the engine's scratch, then checked as a slot's value is). */
static ta_tinyscript_status ta_place_arguments(ta_tinyscript_executor *realm, const ta_tinyscript_call_request *request,
                                               const ta_prepared_function *function)
{
    uint32_t count = request->argument_count;
    if (count == 0) return TA_TINYSCRIPT_OK;
    if (request->slots) {
        for (uint32_t i = 0; i < count; ++i)
            if (request->slots[i] >= realm->session.slot_count || !ta_argument_fits(function, i, realm->session.slots[request->slots[i]]))
                return TA_TINYSCRIPT_INVALID;
        for (uint32_t i = 0; i < count; ++i) realm->hot.values[i] = ta_argument_lane(function, i, realm->session.slots[request->slots[i]]);
        realm->hot.value_count = count;
        return TA_TINYSCRIPT_OK;
    }
    if (request->values) {
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t type = function->source_signature ? function->source_signature[i + 1] : function->type->arguments[i];
            ta_tinyscript_status status = ta_import_value(realm, type, &request->values[i]);
            if (status != TA_TINYSCRIPT_OK) return status;
        }
        return TA_TINYSCRIPT_OK;
    }
    ta_bytes items = request->cbor_args;
    uint64_t length;
    if (!ta_cbor_read_head(&items, TA_CBOR_ARRAY, &length) || length != count) return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < count; ++i) {
        ta_bytes rest = items;
        if (!ta_cbor_skip(&rest)) return TA_TINYSCRIPT_INVALID;
        ta_binary64 value;
        ta_tinyscript_status status = ta_import_cbor(realm,
            (ta_cbor_import){{items.data, (size_t)(rest.data - items.data)}, realm->host_scratch}, &value);
        if (status != TA_TINYSCRIPT_OK) return status;
        if (!ta_argument_fits(function, i, value)) return TA_TINYSCRIPT_INVALID;
        realm->hot.values[realm->hot.value_count++] = ta_argument_lane(function, i, value);
        items = rest;
    }
    return items.length ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK;
}

/* Whether argument i of function accepts a JS Array (for passing CLI arguments to main(args)). */
static bool ta_argument_accepts_array(const ta_prepared_function *function, uint32_t i)
{
    uint8_t expected = function->source_signature ? function->source_signature[i + 1] : function->type->arguments[i];
    return expected == TA_ARRAY || expected == TA_DYNAMIC;
}

/* Builds a JS string[] array from the session's cli_arguments and places it as main's argument 0. */
static ta_tinyscript_status ta_place_cli_arguments(ta_tinyscript_executor *realm, const ta_prepared_function *function)
{
    ta_arena saved = realm->hot.managed;
    const ta_record *root = realm->hot.root;
    uint32_t count = realm->hot.object_count, free_head = realm->hot.free_head, previous = realm->hot.status;
    realm->hot.importing_data = true;
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    ta_binary64 array = {0};
    if (!ta_array_instruction(realm, TA_INTRINSIC_ARRAY_NEW)) {
        status = realm->hot.status == previous ? TA_TINYSCRIPT_LIMIT : (ta_tinyscript_status)realm->hot.status;
    } else {
        double ref = ta_pop(realm);
        array = ta_pack_value(TA_ARRAY, ref);
        for (uint32_t i = 0; i < realm->session.cli_arguments.count; ++i) {
            ta_binary64 item;
            status = ta_utf8_string_value(realm, realm->session.cli_arguments.parts[i], &item);
            if (status != TA_TINYSCRIPT_OK) break;
            if (!ta_push(realm, ref) || !ta_push_slot(realm, item) ||
                !ta_array_instruction(realm, TA_INTRINSIC_ARRAY_APPEND)) {
                status = realm->hot.status == previous ? TA_TINYSCRIPT_LIMIT : (ta_tinyscript_status)realm->hot.status;
                break;
            }
            --realm->hot.value_count;
        }
    }
    realm->hot.importing_data = false;
    for (uint32_t id = free_head; id != realm->hot.free_head;) {
        ta_object *item = realm->hot.objects - id;
        uint32_t next = item->kept_next;
        item->kept_next = 0;
        if (status != TA_TINYSCRIPT_OK) *item = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = next};
        id = next;
    }
    if (status != TA_TINYSCRIPT_OK) {
        realm->hot.managed = saved;
        realm->hot.object_count = count;
        realm->hot.free_head = free_head;
        realm->hot.root = root;
        realm->hot.value_count = 0;
        realm->hot.status = previous;
        return status;
    }
    realm->hot.values[0] = ta_argument_lane(function, 0, array);
    realm->hot.value_count = 1;
    realm->hot.status = previous;
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_executor_call(ta_tinyscript_executor *realm, const ta_tinyscript_call_request *request)
{
    ta_heap_safe_point(realm);
    if (!ta_between_calls(realm) || !request || (request->name.length && !request->name.data)) return TA_TINYSCRIPT_INVALID;
    uint32_t sources = (request->slots != NULL) + (request->values != NULL) + (request->cbor_args.data != NULL);
    if (request->argument_count ? sources != 1 : sources > 1) return TA_TINYSCRIPT_INVALID;
    /* A trap in linked code ends the run with no bridge to restore the program (d-linked-images). */
    realm->session.module = realm->session.program;
    ta_guest_realm_home(realm);
    /* An image without tinyscript's export ABI takes only values (its raw lanes). */
    if (!realm->session.module->explicit_abi && !request->values && request->argument_count) return TA_TINYSCRIPT_UNSUPPORTED;
    if (realm->session.initializing) return (ta_tinyscript_status)realm->hot.status;
    /* An empty name runs the module start alone. */
    const ta_prepared_function *function = ta_find_export(realm->session.module, request->name);
    bool cli_array = request->argument_count == 0 && sources == 0 && function != NULL &&
        realm->session.fresh && realm->session.module->explicit_abi &&
        ta_equal(request->name, ta_text("main")) && function->type->count == 1 &&
        ta_argument_accepts_array(function, 0);
    if ((request->name.length && !function) || (!cli_array && (function ? function->type->count : 0) != request->argument_count))
        return TA_TINYSCRIPT_INVALID;
    ta_clear_frames(realm);
    realm->hot.value_count = 0;
    uint32_t previous = realm->hot.status;
    ta_tinyscript_status placed = !function ? TA_TINYSCRIPT_OK :
        cli_array ? ta_place_cli_arguments(realm, function) : ta_place_arguments(realm, request, function);
    if (placed != TA_TINYSCRIPT_OK) {
        realm->hot.value_count = 0;
        realm->hot.status = previous;
        return placed;
    }
    realm->session.result_type = !function ? TA_VOID : function->source_signature ? function->source_signature[0] : function->type->result;
    realm->session.result_bits = 0;
    realm->session.effect = (ta_tinyscript_outcome){0};
    /* The session request's input and command-line arguments are its first call's. */
    if (!realm->session.fresh) {
        realm->session.input = (ta_bytes){(const uint8_t *)ta_default_input, sizeof ta_default_input - 1};
        realm->session.cli_arguments = (ta_wire_join){0};
    }
    realm->session.fresh = false;
    realm->session.resume_kind = TA_TINYSCRIPT_NEXT;
    realm->hot.status = TA_TINYSCRIPT_YIELD;
    return ta_enter_export(realm, function) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
}

/* The jobs a drain left queued (d-jobs-between-events), run as a call of their own: the promise
 * driver starts with no export's outcome below it, and its end is the call's DONE, with no result. */
static ta_tinyscript_status ta_executor_run_jobs(ta_tinyscript_executor *realm)
{
    ta_heap_safe_point(realm);
    if (!ta_between_calls(realm)) return TA_TINYSCRIPT_INVALID;
    realm->session.module = realm->session.program;
    ta_guest_realm_home(realm);
    if (realm->session.initializing) return (ta_tinyscript_status)realm->hot.status;
    if (!realm->session.promise_jobs && !realm->session.rejections_queued) return TA_TINYSCRIPT_DONE;
    uint32_t previous = realm->hot.status;
    /* The preceding call's result stays the realm's once the jobs ran: it waits below the driver as an
     * export's outcome does, so an async main's promise is read after the timers that settle it. */
    ta_promise_outcome kept = {{.bits = realm->session.result_bits}, previous == TA_TINYSCRIPT_DONE && realm->session.effect.has_result, false,
                               realm->session.result_type};
    if (!kept.has_result) kept = (ta_promise_outcome){ta_pack_value(TA_VOID, 0), false, false, TA_VOID};
    const ta_tinyscript_outcome effect = realm->session.effect;
    const uint8_t lane = realm->session.result_type;
    const uint64_t bits = realm->session.result_bits;
    ta_clear_frames(realm);
    realm->hot.value_count = 0;
    realm->session.result_type = TA_VOID;
    realm->session.result_bits = 0;
    realm->session.effect = (ta_tinyscript_outcome){0};
    realm->session.input = (ta_bytes){(const uint8_t *)ta_default_input, sizeof ta_default_input - 1};
    realm->session.cli_arguments = (ta_wire_join){0};
    realm->session.resume_kind = TA_TINYSCRIPT_NEXT;
    realm->hot.status = TA_TINYSCRIPT_YIELD;
    if (ta_promise_drain(realm, &kept)) return TA_TINYSCRIPT_OK;
    /* Nothing ran: the realm stays between calls, its jobs queued and its result kept. */
    ta_clear_frames(realm);
    realm->hot.value_count = 0;
    realm->session.promise_draining = false;
    realm->hot.status = previous;
    realm->session.effect = effect;
    realm->session.result_type = lane;
    realm->session.result_bits = bits;
    return TA_TINYSCRIPT_LIMIT;
}

static ta_tinyscript_status ta_executor_save_result(ta_tinyscript_executor *realm, uint32_t slot)
{
    if (!realm || (realm->hot.status != TA_TINYSCRIPT_DONE && realm->hot.status != TA_TINYSCRIPT_THROWN) || slot >= realm->session.slot_count) return TA_TINYSCRIPT_INVALID;
    if (realm->session.result_type == TA_I64) return TA_TINYSCRIPT_UNSUPPORTED;
    ta_binary64 value = ta_terminal_value(realm);
    /* Check host-facing results even for hand-authored WASM carrying ABI
     * metadata. Never pin a stale handle that could gain a new identity. */
    uint32_t terminal_status = realm->hot.status;
    if (!ta_push_slot(realm, value) || !ta_value_test(realm, TA_INTRINSIC_VALUE_TRUTH)) {
        realm->hot.value_count = 0;
        realm->hot.status = terminal_status;
        return TA_TINYSCRIPT_TRAP;
    }
    --realm->hot.value_count;
    realm->session.slots[slot] = value;
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_executor_bind_global(ta_tinyscript_executor *realm, uint32_t name_slot, uint32_t value_slot)
{
    ta_heap_safe_point(realm);
    if (!ta_between_calls(realm) || name_slot >= realm->session.slot_count || value_slot >= realm->session.slot_count ||
        ta_tag_kind(realm->session.slots[name_slot].bits) != TA_STRING) return TA_TINYSCRIPT_INVALID;
    uint32_t previous = realm->hot.status;
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    realm->hot.value_count = 0;
    ta_map_pair field = {.value = realm->session.slots[value_slot].bits};
    if (!ta_global_object(realm) || !ta_property_key(realm, realm->session.slots[name_slot], &field.key)) {
        status = realm->hot.status;
    } else {
        const ta_record *global = ta_record_at(realm, ta_pop(realm));
        const ta_key *stored = ta_own_key(global, &field.key);
        if ((!stored && global->nonextensible) || (stored && !stored->host_owned)) status = TA_TINYSCRIPT_INVALID;
        else {
            field.key.hidden = true;
            field.key.host_owned = true;
            ta_record *writable = ta_writable_record(realm, global);
            if (writable && ta_record_put(writable, &field, &realm->hot.managed)) {
                realm->session.host_globals = true;
                ta_invalidate_fields(realm);
            } else status = TA_TINYSCRIPT_LIMIT;
        }
    }
    realm->hot.value_count = 0;
    realm->hot.status = previous;
    return status;
}

static ta_tinyscript_status ta_utf8_string_value(ta_tinyscript_executor *state, ta_bytes bytes, ta_binary64 *value)
{
    if (bytes.length > SIZE_MAX / 2 || bytes.length > INT32_MAX) return TA_TINYSCRIPT_LIMIT;
    /* A short text the module spells as a literal is that literal, as JSON.parse's strings are: no
     * handle, and nothing for the next collection to trace or move. An event's field names are. */
    enum { TA_CBOR_LITERAL_BYTES = 32 };
    if (bytes.length > 1 && bytes.length <= TA_CBOR_LITERAL_BYTES) {
        uint8_t stack[2 * TA_CBOR_LITERAL_BYTES];
        ta_buffer decoded = {stack, sizeof stack, 0};
        uint32_t offset;
        if (ta_tinyscript_decode_utf8(bytes, &decoded) == TA_TINYSCRIPT_OK && decoded.length > 2 &&
            ta_module_literal_find(state, (ta_bytes){stack, decoded.length}, &offset)) {
            *value = ta_pack_value(TA_STRING, (double)offset);
            return TA_TINYSCRIPT_OK;
        }
    }
    ta_buffer units = {.capacity = bytes.length * 2};
    units.data = ta_allocate(&state->hot.managed, units.capacity, 1);
    if (!units.data) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_status status = ta_tinyscript_decode_utf8(bytes, &units);
    if (status != TA_TINYSCRIPT_OK) return status;
    if (units.length <= 2) {
        double ref = INT32_MIN;
        if (units.length) ref += 1u + units.data[0] + ((uint32_t)units.data[1] << 8);
        *value = ta_pack_value(TA_STRING, ref);
        ta_arena_trim(&state->hot.managed, units.data + units.capacity, units.capacity);
        return TA_TINYSCRIPT_OK;
    }
    ta_arena_trim(&state->hot.managed, units.data + units.capacity, units.capacity - units.length);
    if (!ta_store_object(state, ta_flat_string(units.data, (uint32_t)units.length)))
        return state->hot.status;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_cbor_text_value(ta_tinyscript_executor *state, ta_bytes *input, ta_binary64 *value)
{
    ta_bytes bytes;
    if (!ta_cbor_read_span(input, TA_CBOR_TEXT, &bytes)) return TA_TINYSCRIPT_INVALID;
    return ta_utf8_string_value(state, bytes, value);
}

static ta_tinyscript_status ta_cbor_scalar(ta_tinyscript_executor *state, ta_bytes *input, ta_binary64 *value)
{
    uint8_t head = input->data[0], major = head >> 5;
    if (major == TA_CBOR_TEXT) return ta_cbor_text_value(state, input, value);
    if (major < TA_CBOR_BYTES) {
        uint64_t magnitude;
        if (!ta_cbor_read_head(input, major, &magnitude)) return TA_TINYSCRIPT_INVALID;
        if (magnitude <= UINT64_C(9007199254740991) - major) {
            value->number = major ? -1.0 - (double)magnitude : (double)magnitude;
            return TA_TINYSCRIPT_OK;
        }
        uint8_t bytes[8];
        for (unsigned i = 0; i < 8; ++i) bytes[7 - i] = (uint8_t)(magnitude >> (8 * i));
        if (!ta_managed_store(state, ta_bigint_decode(&state->hot.managed, (ta_bytes){bytes, sizeof bytes},
                major ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))) return state->hot.status;
        *value = ta_pack_value(TA_BIGINT, ta_pop(state));
        return TA_TINYSCRIPT_OK;
    }
    if (head >= 0xf4 && head <= 0xf7) {
        *value = ta_pack_value(head == 0xf7 ? TA_VOID : head == 0xf6 ? TA_NULL : TA_BOOLEAN, head == 0xf5);
        ++input->data;
        --input->length;
        return TA_TINYSCRIPT_OK;
    }
    if (head == 0xf9 || head == 0xfa) {
        unsigned n = head == 0xf9 ? 2 : 4;
        if (input->length <= n) return TA_TINYSCRIPT_INVALID;
        uint32_t bits = 0;
        for (unsigned i = 0; i < n; ++i) bits = (bits << 8) | input->data[1 + i];
        input->data += n + 1;
        input->length -= n + 1;
        double number;
        if (n == 4) number = ta_promote_f32(bits);
        else {
            unsigned exp = (bits >> 10) & 31, fraction = bits & 1023;
            if (!exp) number = fraction * 0x1p-24;
            else if (exp == 31) number = fraction ? ta_binary64_nan() : ta_binary64_infinity();
            else number = ta_promote_f32(((exp + 112) << 23) | (fraction << 13));
            if (bits & 0x8000) number = -number;
        }
        *value = ta_pack_value(TA_NUMBER, number);
        return TA_TINYSCRIPT_OK;
    }
    if (major == TA_CBOR_BYTES) {
        /* A byte string is a new Uint8Array of its bytes. */
        ta_bytes bytes;
        if (!ta_cbor_read_span(input, TA_CBOR_BYTES, &bytes)) return TA_TINYSCRIPT_INVALID;
        if (bytes.length > UINT32_MAX) return TA_TINYSCRIPT_LIMIT;
        ta_byte_box *made = ta_new_byte_array(state, (double)bytes.length, ta_pack_value(TA_VOID, 0));
        if (!made) return state->hot.status == TA_TINYSCRIPT_YIELD ? TA_TINYSCRIPT_LIMIT : state->hot.status;
        if (bytes.length) ta_copy((uint8_t *)(uintptr_t)made->bytes.data, bytes.data, bytes.length);
        *value = ta_pop_slot(state);
        return TA_TINYSCRIPT_OK;
    }
    if (major == TA_CBOR_TAG) {
        /* The shared tag over [id]: the host's block as a SharedArrayBuffer. */
        ta_bytes rest = *input;
        uint64_t tag, count, id;
        if (ta_cbor_read_head(&rest, TA_CBOR_TAG, &tag) && tag == TA_CBOR_TAG_SHARED) {
            if (!ta_cbor_read_head(&rest, TA_CBOR_ARRAY, &count) || count != 1 || !ta_cbor_read_head(&rest, TA_CBOR_UNSIGNED, &id))
                return TA_TINYSCRIPT_INVALID;
            if (!ta_shared_buffer_open(state, id)) return TA_TINYSCRIPT_INVALID;
            *input = rest;
            *value = ta_pop_slot(state);
            return TA_TINYSCRIPT_OK;
        }
    }
    ta_wire_value scalar;
    if (head != TA_CBOR_FLOAT64 && major != TA_CBOR_TAG) return TA_TINYSCRIPT_UNSUPPORTED;
    if (!ta_wire_value_read(input, &scalar)) return TA_TINYSCRIPT_INVALID;
    if (scalar.kind == TA_WIRE_NUMBER) *value = ta_pack_value(TA_NUMBER, scalar.number);
    else {
        if (!ta_managed_store(state, ta_bigint_decode(&state->hot.managed, scalar.bytes,
                scalar.kind == TA_WIRE_BIGINT_NEGATIVE ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))) return state->hot.status;
        *value = ta_pack_value(TA_BIGINT, ta_pop(state));
    }
    return TA_TINYSCRIPT_OK;
}

typedef struct ta_data_input_frame {
    struct ta_data_input_frame *parent;
    size_t mark;
    uint32_t remaining;
    ta_binary64 container;
    ta_map_pair field;
} ta_data_input_frame;

/* A CBOR message and the arena its frames take. */
typedef struct { ta_bytes input; ta_arena scratch; } ta_cbor_parse;

static ta_tinyscript_status ta_cbor_tree(ta_tinyscript_executor *state, ta_cbor_parse parse, ta_binary64 *value)
{
    ta_bytes input = parse.input;
    ta_arena scratch = parse.scratch;
    ta_data_input_frame *frame = NULL;
    for (;;) {
        if (frame && ta_tag_kind(frame->container.bits) == TA_RECORD) {
            ta_binary64 key;
            ta_tinyscript_status status = ta_cbor_text_value(state, &input, &key);
            if (status != TA_TINYSCRIPT_OK) return status;
            if (!ta_property_key(state, key, &frame->field.key)) return state->hot.status;
            const ta_record *r = ta_record_at(state, ta_unpack_scalar(frame->container));
            if (ta_record_own(r, &frame->field.key, &frame->field.value)) return TA_TINYSCRIPT_INVALID;
        }
        if (!input.length) return TA_TINYSCRIPT_INVALID;
        uint8_t major = input.data[0] >> 5;
        if (major == TA_CBOR_MAP || major == TA_CBOR_ARRAY) {
            uint64_t n;
            if (!ta_cbor_read_head(&input, major, &n) || n > input.length / (major == TA_CBOR_MAP ? 2 : 1))
                return TA_TINYSCRIPT_INVALID;
            if (n > UINT32_MAX) return TA_TINYSCRIPT_LIMIT;
            if (major == TA_CBOR_MAP ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_LITERAL) :
                                      !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return state->hot.status;
            *value = ta_pack_value(major == TA_CBOR_MAP ? TA_RECORD : TA_ARRAY, ta_pop(state));
            if (n) {
                size_t mark = scratch.used;
                ta_data_input_frame *next = ta_allocate(&scratch, sizeof *next, _Alignof(ta_data_input_frame));
                if (!next) return TA_TINYSCRIPT_LIMIT;
                *next = (ta_data_input_frame){.parent = frame, .mark = mark, .remaining = (uint32_t)n, .container = *value};
                frame = next;
                continue;
            }
        } else {
            ta_tinyscript_status status = ta_cbor_scalar(state, &input, value);
            if (status != TA_TINYSCRIPT_OK) return status;
        }
        while (frame) {
            double ref = ta_unpack_scalar(frame->container);
            if (ta_tag_kind(frame->container.bits) == TA_RECORD) {
                frame->field.value = value->bits;
                if (!ta_record_put(ta_new_record_at(state, ref), &frame->field, &state->hot.managed)) return TA_TINYSCRIPT_LIMIT;
            } else {
                if (!ta_push(state, ref) || !ta_push_slot(state, *value) ||
                    !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return state->hot.status;
                --state->hot.value_count;
            }
            if (--frame->remaining) break;
            *value = frame->container;
            scratch.used = frame->mark;
            frame = frame->parent;
        }
        if (!frame) return input.length ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK;
    }
}

/* Reused handles retain their old free-list links until the slot commits.
 * A short buffer or malformed nested value can therefore unwind every new
 * allocation without tracing the heap or touching existing guest objects. */
/* A CBOR message to read into the heap, and the scratch its frames take. */

static ta_tinyscript_status ta_import_cbor(ta_tinyscript_executor *realm, ta_cbor_import source, ta_binary64 *value)
{
    ta_bytes message = source.message;
    ta_buffer scratch = source.scratch;
    ta_arena saved = realm->hot.managed;
    const ta_record *root = realm->hot.root;
    uint32_t count = realm->hot.object_count, free_head = realm->hot.free_head, previous = realm->hot.status;
    uint32_t base = realm->hot.value_count;
    realm->hot.importing_data = true;
    uint8_t empty;
    ta_arena frames = {scratch.data ? scratch.data : &empty, scratch.capacity, 0, NULL};
    ta_tinyscript_status status = ta_cbor_tree(realm, (ta_cbor_parse){message, frames}, value);
    realm->hot.importing_data = false;
    /* A refused import gives back the shared blocks it opened: in handles past the old count, or
     * reused from the free list (d-shared-memory). */
    if (status != TA_TINYSCRIPT_OK && realm->hot.has_shared)
        for (uint32_t id = realm->hot.object_count; id > count; --id) ta_release_shared(realm, id);
    for (uint32_t id = free_head; id != realm->hot.free_head;) {
        ta_object *item = realm->hot.objects - id;
        uint32_t next = item->kept_next;
        item->kept_next = 0;
        if (status != TA_TINYSCRIPT_OK) {
            if (realm->hot.has_shared) ta_release_shared(realm, id);
            *item = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = next};
        }
        id = next;
    }
    if (status != TA_TINYSCRIPT_OK) {
        realm->hot.managed = saved;
        realm->hot.object_count = count;
        realm->hot.free_head = free_head;
        realm->hot.root = root;
    }
    realm->hot.value_count = base;
    realm->hot.status = previous;
    return status;
}

static ta_tinyscript_status ta_executor_write_cbor_slot(ta_tinyscript_executor *realm,
                                                  const ta_slot_write *request)
{
    ta_heap_safe_point(realm);
    if (!request) return TA_TINYSCRIPT_INVALID;
    uint32_t slot = request->slot;
    ta_bytes message = request->message;
    ta_buffer scratch = request->scratch;
    if (!ta_between_calls(realm) || slot >= realm->session.slot_count || !message.length || !message.data ||
        (scratch.capacity && !scratch.data)) return TA_TINYSCRIPT_INVALID;
    ta_binary64 value;
    ta_tinyscript_status status = ta_import_cbor(realm, (ta_cbor_import){message, scratch}, &value);
    if (status == TA_TINYSCRIPT_OK) realm->session.slots[slot] = value;
    return status;
}

static ta_tinyscript_status ta_cbor_write_scalar(ta_tinyscript_executor *state, ta_writer *out, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, scalar, &text)) return TA_TINYSCRIPT_INVALID;
        return ta_cbor_write_text(out, text.units);
    }
    if (kind == TA_BOOLEAN) ta_write_byte(out, scalar != 0 ? 0xf5 : 0xf4);
    else if (kind == TA_VOID || kind == TA_NULL) ta_write_byte(out, kind == TA_VOID ? 0xf7 : 0xf6);
    else if (kind == TA_NUMBER) {
        if (scalar >= -9007199254740991.0 && scalar <= 9007199254740991.0 &&
            (double)(int64_t)scalar == scalar && value.bits != (UINT64_C(1) << 63)) {
            ta_cbor_head(out, scalar < 0 ? TA_CBOR_NEGATIVE : TA_CBOR_UNSIGNED, (uint64_t)(scalar < 0 ? -1.0 - scalar : scalar));
        } else ta_wire_value_write(out, &(ta_wire_value){.kind = TA_WIRE_NUMBER, .number = scalar}, NULL);
    } else if (kind == TA_BIGINT) {
        const ta_bigint *integer = ta_bigint_at(state, scalar);
        uint8_t bytes[TA_BIGINT_BYTES];
        ta_buffer buf = {bytes, sizeof bytes, 0};
        if (!integer || !ta_bigint_encode(integer, &buf, integer->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))
            return TA_TINYSCRIPT_INVALID;
        ta_wire_value_write(out, &(ta_wire_value){.kind = integer->negative ? TA_WIRE_BIGINT_NEGATIVE : TA_WIRE_BIGINT_POSITIVE,
                                                  .bytes = {bytes, buf.length}}, NULL);
    } else return TA_TINYSCRIPT_UNSUPPORTED;
    return ta_writer_full(out) ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

typedef struct ta_data_output_frame {
    struct ta_data_output_frame *parent;
    size_t mark;
    ta_own_source fields;
    const ta_array *array;
    uint32_t handle, index, slots;
} ta_data_output_frame;

ta_tinyscript_status ta_export_cbor(ta_tinyscript_executor *realm, ta_cbor_export source, ta_buffer *output)
{
    ta_binary64 value = source.value;
    ta_buffer scratch = source.scratch;
    uint8_t empty;
    ta_arena frames = {scratch.data ? scratch.data : &empty, scratch.capacity, 0, NULL};
    ta_buffer encoded = *output;
    ta_writer writer = {&encoded, false, source.counting};
    ta_data_output_frame *frame = NULL;
    uint8_t *active = NULL;
    for (;;) {
        uint8_t kind = ta_tag_kind(value.bits);
        /* A Uint8Array is a byte string of the bytes it views; another typed array is outside the
         * value table. */
        const ta_byte_box *box = kind == TA_RECORD ? ta_byte_array_at(realm, value) : NULL;
        /* A SharedArrayBuffer is its block's id under the shared tag, in a request only; a view over
         * one is never copied (d-shared-memory). */
        const ta_tinyscript_shared_block *block = kind == TA_RECORD && realm->hot.has_shared ? ta_shared_buffer_of(realm, value) : NULL;
        if (block) {
            if (!source.shared) return TA_TINYSCRIPT_UNSUPPORTED;
            ta_cbor_head(&writer, TA_CBOR_TAG, TA_CBOR_TAG_SHARED);
            ta_cbor_head(&writer, TA_CBOR_ARRAY, 1);
            ta_cbor_head(&writer, TA_CBOR_UNSIGNED, block->id);
            if (ta_writer_full(&writer)) return TA_TINYSCRIPT_LIMIT;
        } else if (box) {
            if (box->type != TA_ELEMENT_UINT8 || ta_shared_store(realm, box->store)) return TA_TINYSCRIPT_UNSUPPORTED;
            ta_cbor_head(&writer, TA_CBOR_BYTES, box->bytes.length);
            if (box->bytes.length) ta_write(&writer, box->bytes);
            if (ta_writer_full(&writer)) return TA_TINYSCRIPT_LIMIT;
        } else if (kind == TA_RECORD || kind == TA_ARRAY) {
            uint32_t id = (uint32_t)ta_unpack_scalar(value);
            uint32_t index = ta_handle_index(realm, id);
            if (!active) {
                size_t bytes = (size_t)ta_handle_bound(realm) / 8 + 1;
                active = ta_allocate(&frames, bytes, 1);
                if (!active) return TA_TINYSCRIPT_LIMIT;
                ta_zero(active, bytes);
            }
            if (!index || index >= ta_handle_bound(realm)) return TA_TINYSCRIPT_INVALID;
            uint8_t bit = (uint8_t)(1u << (index % 8));
            if (active[index / 8] & bit) return TA_TINYSCRIPT_UNSUPPORTED;
            active[index / 8] |= bit;
            size_t mark = frames.used;
            ta_data_output_frame *next = ta_allocate(&frames, sizeof *next, _Alignof(ta_data_output_frame));
            if (!next) return TA_TINYSCRIPT_LIMIT;
            *next = (ta_data_output_frame){.parent = frame, .mark = mark, .handle = index};
            frame = next;
            if (kind == TA_ARRAY) {
                frame->array = ta_array_at(realm, id);
                if (!frame->array) return TA_TINYSCRIPT_INVALID;
                frame->slots = frame->array->length;
                ta_cbor_head(&writer, TA_CBOR_ARRAY, frame->slots);
            } else {
                /* A promise's state is not data: the value table refuses it (d-session-values). */
                if (ta_promise_is(realm, value)) return TA_TINYSCRIPT_UNSUPPORTED;
                if (!ta_own_source_for(realm, value, &frame->fields)) return TA_TINYSCRIPT_INVALID;
                frame->slots = frame->fields.named + frame->fields.slots;
                uint32_t count = 0;
                for (uint32_t i = 0; i < frame->slots; ++i) {
                    ta_map_pair p = ta_own_slot(&frame->fields, i);
                    if (p.key.private_name) return TA_TINYSCRIPT_UNSUPPORTED; /* A class instance's private element. */
                    if (p.key.hidden || !p.key.type) continue;
                    if (p.key.type == TA_SYMBOL) return TA_TINYSCRIPT_UNSUPPORTED;
                    ++count;
                }
                ta_cbor_head(&writer, TA_CBOR_MAP, count);
            }
            if (ta_writer_full(&writer)) return TA_TINYSCRIPT_LIMIT;
        } else {
            ta_tinyscript_status status = ta_cbor_write_scalar(realm, &writer, value);
            if (status != TA_TINYSCRIPT_OK) return status;
        }
        while (frame) {
            if (frame->index == frame->slots) {
                active[frame->handle / 8] &= (uint8_t)~(1u << (frame->handle % 8));
                frames.used = frame->mark;
                frame = frame->parent;
                continue;
            }
            uint32_t i = frame->index++;
            if (frame->array) {
                ta_key key = ta_index_key(i);
                value = ta_pack_value(TA_VOID, 0);
                ta_array_get(frame->array, &key, &value.bits);
            } else {
                ta_map_pair p = ta_own_slot(&frame->fields, i);
                if (!p.key.type || p.key.hidden) continue;
                if (p.key.type == TA_NUMBER) {
                    uint8_t digits[32];
                    size_t n = ta_number_ascii(p.key.value, digits);
                    ta_cbor_head(&writer, TA_CBOR_TEXT, n);
                    ta_write(&writer, (ta_bytes){digits, n});
                    if (ta_writer_full(&writer)) return TA_TINYSCRIPT_LIMIT;
                } else {
                    ta_tinyscript_status status = ta_cbor_write_scalar(realm, &writer, ta_pack_value(TA_STRING, p.key.value));
                    if (status != TA_TINYSCRIPT_OK) return status;
                }
                value.bits = p.value;
            }
            break;
        }
        if (!frame) break;
    }
    output->length = encoded.length;
    return TA_TINYSCRIPT_OK;
}

/* The answer to an export its output was too short for: counted again, LIMIT with the size it needs
 * in output->length; LIMIT with 0 when the engine's scratch, which no larger output helps, ran out;
 * or the refusal the count found past where the output ended (UNSUPPORTED for a function, say). */
static ta_tinyscript_status ta_export_limit(ta_tinyscript_executor *realm, ta_cbor_export source, ta_buffer *output)
{
    ta_buffer counted = {0};
    source.counting = true;
    ta_tinyscript_status status = ta_export_cbor(realm, source, &counted);
    output->length = status == TA_TINYSCRIPT_OK ? ta_counted(&counted) : 0;
    return status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_LIMIT : status;
}

static ta_tinyscript_status ta_executor_read_cbor_slot(ta_tinyscript_executor *realm,
                                                 const ta_slot_read *request, ta_buffer *output)
{
    if (!request) return TA_TINYSCRIPT_INVALID;
    uint32_t slot = request->slot;
    ta_buffer scratch = request->scratch;
    if (!ta_between_calls(realm) || slot >= realm->session.slot_count || !output || (output->capacity && !output->data) ||
        (scratch.capacity && !scratch.data)) return TA_TINYSCRIPT_INVALID;
    ta_buffer packet = {output->data, output->capacity, 0};
    const ta_cbor_export source = {realm->session.slots[slot], scratch, false, false};
    ta_tinyscript_status status = ta_export_cbor(realm, source, &packet);
    if (status == TA_TINYSCRIPT_OK) output->length = packet.length;
    return status == TA_TINYSCRIPT_LIMIT ? ta_export_limit(realm, source, output) : status;
}

/* ---- a session's globals as values (d-session-values, d-session-globals) ----------------------
 * {"g": the global object's own properties a session made, enumerable, writable and configurable (or
 * declared), "l": the script environment's lexical bindings as [kind] or [kind, value], "a": any other
 * own data property that differs from the image's global, as [attributes, value], "d": the image
 * global's properties the session deleted}; "a" and "d" only when not empty, so a blob keeps only
 * what differs from the image. A global that a function declaration made, still holding a function,
 * is left out: the script's declare entry makes it again. */

typedef enum { TA_GLOBALS_PROPERTIES, TA_GLOBALS_LEXICALS, TA_GLOBALS_ATTRIBUTED, TA_GLOBALS_DELETED, TA_GLOBALS_PARTS } ta_globals_part;
static const char ta_globals_names[TA_GLOBALS_PARTS] = {'g', 'l', 'a', 'd'};

/* An "a" entry's attributes, a property's flags as bits. */
enum { TA_GLOBAL_ENUMERABLE = 1, TA_GLOBAL_WRITABLE = 2, TA_GLOBAL_CONFIGURABLE = 4, TA_GLOBAL_ATTRIBUTES = 7 };

/* The records a session's globals live in: the global object, the script environment, and the
 * image's global as prepare built it (NULL when the global is not the image's). */
typedef struct {
    const ta_record *global, *environment, *image;
} ta_globals_records;

/* One part being written: where, with the request's scratch and the buffer for a refused name. */
typedef struct {
    ta_globals_part part;
    ta_writer *writer;
    ta_buffer scratch;
    ta_buffer *refused;
} ta_globals_output;

/* The message being read, and the request's scratch for each value's import. */
typedef struct {
    ta_bytes *message;
    ta_buffer scratch;
} ta_globals_input;

static ta_globals_records ta_session_globals(const ta_tinyscript_executor *realm)
{
    uint32_t global = ta_well_known_id(realm, TA_WELL_KNOWN_GLOBAL_OBJECT);
    uint32_t environment = ta_well_known_id(realm, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT);
    return (ta_globals_records){global ? ta_record_at(realm, global) : NULL,
                                environment ? ta_record_at(realm, environment) : NULL,
                                global ? ta_image_original_record(realm, global) : NULL};
}

static unsigned ta_global_attributes(const ta_key *key)
{
    return (key->hidden ? 0u : TA_GLOBAL_ENUMERABLE) | (key->read_only ? 0u : TA_GLOBAL_WRITABLE) |
        (key->permanent ? 0u : TA_GLOBAL_CONFIGURABLE);
}

/* The part a property of the global object belongs to, TA_GLOBALS_PARTS for none: a built-in the
 * session left as the image has it, a host-owned global, a function a function declaration made. */
static ta_globals_part ta_global_part(const ta_globals_records *records, const ta_map_pair *pair)
{
    if (!pair->key.type || pair->key.host_owned || pair->key.private_name) return TA_GLOBALS_PARTS;
    uint64_t marker;
    bool declared = records->environment && ta_record_own(records->environment, &pair->key, &marker);
    if (declared && marker == ta_function_marker() && ta_callable((ta_binary64){.bits = pair->value})) return TA_GLOBALS_PARTS;
    if (!records->image) return pair->key.hidden ? TA_GLOBALS_PARTS : TA_GLOBALS_PROPERTIES;
    const ta_key *original = ta_own_key(records->image, &pair->key);
    uint64_t value;
    if (original && ta_record_own(records->image, &pair->key, &value) && value == pair->value &&
        ta_global_attributes(original) == ta_global_attributes(&pair->key)) return TA_GLOBALS_PARTS;
    if (!original && !pair->key.hidden && !pair->key.read_only && (!pair->key.permanent || declared)) return TA_GLOBALS_PROPERTIES;
    return TA_GLOBALS_ATTRIBUTED;
}

/* A pair of the part's record (ta_globals_record) that the part holds. */
static bool ta_global_state(const ta_globals_records *records, ta_globals_part part, const ta_map_pair *pair)
{
    if (!pair->key.type) return false;
    if (part == TA_GLOBALS_LEXICALS) return ta_environment_lexical(pair->value);
    if (part == TA_GLOBALS_DELETED)
        return !pair->key.host_owned && !pair->key.private_name && !ta_own_key(records->global, &pair->key);
    return ta_global_part(records, pair) == part;
}

/* The record a part's pairs come from: the image's global for the deleted ones, once the session
 * has a global of its own. */
static const ta_record *ta_globals_record(const ta_globals_records *records, ta_globals_part part)
{
    if (part == TA_GLOBALS_LEXICALS) return records->environment;
    if (part == TA_GLOBALS_DELETED) return records->image && records->global && records->image != records->global ? records->image : NULL;
    return records->global;
}

/* How many pairs a part holds. */
static uint32_t ta_globals_count(const ta_globals_records *records, ta_globals_part part)
{
    const ta_record *record = ta_globals_record(records, part);
    if (!record) return 0;
    ta_own_source fields = {0};
    ta_record_own_source(record, &fields);
    uint32_t count = 0;
    for (uint32_t i = 0; i < fields.named + fields.slots; ++i) {
        ta_map_pair pair = ta_own_slot(&fields, i);
        count += ta_global_state(records, part, &pair);
    }
    return count;
}

/* The UTF-8 name of a binding that cannot be stored when it fits, and its length either way. */
static void ta_refuse_global(ta_tinyscript_executor *realm, const ta_key *key, ta_buffer *refused)
{
    if (!refused) return;
    uint8_t digits[32];
    ta_string_view view;
    refused->length = 0;
    if (key->type == TA_NUMBER) {
        size_t n = ta_number_ascii(key->value, digits);
        if (n <= refused->capacity) ta_copy(refused->data, digits, n);
        refused->length = n;
    } else if (key->type == TA_STRING && ta_string_view_at(realm, key->value, &view)) {
        size_t n = 0;
        for (size_t i = 0; i < view.units.length;) {
            uint32_t point = ta_next_codepoint(view.units, &i);
            n += point < 128 ? 1 : point < 2048 ? 2 : point < 65536 ? 3 : 4;
        }
        ta_buffer name = {refused->data, refused->capacity, 0};
        if (n <= refused->capacity) (void)ta_tinyscript_encode_utf8(view.units, &name);
        refused->length = n;
    }
}

/* A binding's name as CBOR text, as ta_export_cbor writes a record's key. */
static ta_tinyscript_status ta_global_name(ta_tinyscript_executor *realm, ta_writer *writer, const ta_key *key)
{
    if (key->type == TA_NUMBER) {
        uint8_t digits[32];
        size_t n = ta_number_ascii(key->value, digits);
        ta_cbor_head(writer, TA_CBOR_TEXT, n);
        ta_write(writer, (ta_bytes){digits, n});
        return ta_writer_full(writer) ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
    }
    if (key->type != TA_STRING) return TA_TINYSCRIPT_UNSUPPORTED;
    return ta_cbor_write_scalar(realm, writer, ta_pack_value(TA_STRING, key->value));
}

/* One value at the end of the writer's buffer, as ta_tinyscript_read_cbor_slot writes it. */
static ta_tinyscript_status ta_global_value(ta_tinyscript_executor *realm, ta_writer *writer, ta_cbor_export value)
{
    ta_buffer *encoded = writer->output;
    /* By a counting writer, the value is counted on its own and its count added. */
    ta_buffer rest = writer->counting ? (ta_buffer){0} :
        (ta_buffer){encoded->data + encoded->length, encoded->capacity - encoded->length, 0};
    value.counting = writer->counting;
    ta_tinyscript_status status = ta_export_cbor(realm, value, &rest);
    if (status == TA_TINYSCRIPT_OK && writer->counting) {
        writer->failed = true;
        ta_write_counted(writer, rest.length);
    } else if (status == TA_TINYSCRIPT_OK) encoded->length += rest.length;
    return status;
}

/* One part: its name, then a map of its pairs ("d": an array of names). */
static ta_tinyscript_status ta_write_globals_part(ta_tinyscript_executor *realm, const ta_globals_records *records,
                                                  ta_globals_output *out)
{
    const ta_record *record = ta_globals_record(records, out->part);
    ta_own_source fields = {0};
    if (record) ta_record_own_source(record, &fields);
    uint32_t slots = fields.named + fields.slots;
    ta_cbor_head(out->writer, TA_CBOR_TEXT, 1);
    ta_write(out->writer, (ta_bytes){(const uint8_t *)&ta_globals_names[out->part], 1});
    ta_cbor_head(out->writer, out->part == TA_GLOBALS_DELETED ? TA_CBOR_ARRAY : TA_CBOR_MAP, ta_globals_count(records, out->part));
    for (uint32_t i = 0; i < slots && !ta_writer_full(out->writer); ++i) {
        ta_map_pair pair = ta_own_slot(&fields, i);
        if (!ta_global_state(records, out->part, &pair)) continue;
        ta_tinyscript_status status = ta_global_name(realm, out->writer, &pair.key);
        if (out->part == TA_GLOBALS_DELETED) {
            if (status != TA_TINYSCRIPT_OK) return status;
            continue;
        }
        if (status == TA_TINYSCRIPT_OK && out->part == TA_GLOBALS_LEXICALS) {
            bool bound = pair.value != ta_tag_prefix(0);
            bool constant = pair.key.immutable_binding;
            ta_cbor_head(out->writer, TA_CBOR_ARRAY, bound ? 2 : 1);
            ta_cbor_head(out->writer, TA_CBOR_TEXT, constant ? 5 : 3);
            ta_write(out->writer, (ta_bytes){(const uint8_t *)(constant ? "const" : "let"), constant ? 5 : 3});
            if (!bound) continue;
        }
        if (status == TA_TINYSCRIPT_OK && out->part == TA_GLOBALS_ATTRIBUTED) {
            ta_cbor_head(out->writer, TA_CBOR_ARRAY, 2);
            ta_cbor_head(out->writer, TA_CBOR_UNSIGNED, ta_global_attributes(&pair.key));
        }
        if (status == TA_TINYSCRIPT_OK && !ta_writer_full(out->writer))
            status = ta_global_value(realm, out->writer, (ta_cbor_export){{.bits = pair.value}, out->scratch, false, false});
        if (status == TA_TINYSCRIPT_UNSUPPORTED || status == TA_TINYSCRIPT_INVALID) ta_refuse_global(realm, &pair.key, out->refused);
        if (status != TA_TINYSCRIPT_OK) return status;
    }
    return ta_writer_full(out->writer) ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

/* The map read_globals writes, into encoded from its start. */
static ta_tinyscript_status ta_write_globals(ta_tinyscript_executor *realm, const ta_globals_read *request, ta_writer *writer)
{
    ta_globals_records records = ta_session_globals(realm);
    bool written[TA_GLOBALS_PARTS];
    unsigned parts = 0;
    for (unsigned part = 0; part < TA_GLOBALS_PARTS; ++part) {
        written[part] = part <= TA_GLOBALS_LEXICALS || ta_globals_count(&records, (ta_globals_part)part);
        parts += written[part];
    }
    ta_cbor_head(writer, TA_CBOR_MAP, parts);
    for (unsigned part = 0; part < TA_GLOBALS_PARTS; ++part) {
        if (!written[part]) continue;
        ta_tinyscript_status status = ta_write_globals_part(realm, &records,
            &(ta_globals_output){(ta_globals_part)part, writer, request->scratch, request->refused});
        if (status != TA_TINYSCRIPT_OK) return status;
    }
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_executor_read_globals(ta_tinyscript_executor *realm, const ta_globals_read *request,
                                                     ta_buffer *output)
{
    if (!request || !ta_between_calls(realm) || !output || (output->capacity && !output->data) ||
        (request->scratch.capacity && !request->scratch.data) ||
        (request->refused && request->refused->capacity && !request->refused->data)) return TA_TINYSCRIPT_INVALID;
    /* A promise an in-flight async request holds is no state a snapshot can carry. */
    if (realm->session.pending_requests) return TA_TINYSCRIPT_INVALID;
    /* Nor a shared memory block, which other sessions write: a session that has held one stays
     * resident (d-shared-memory). */
    if (realm->hot.has_shared) return TA_TINYSCRIPT_INVALID;
    ta_buffer encoded = {output->data, output->capacity, 0};
    ta_tinyscript_status status = ta_write_globals(realm, request, &(ta_writer){&encoded, false, false});
    if (status == TA_TINYSCRIPT_OK) output->length = encoded.length;
    if (status != TA_TINYSCRIPT_LIMIT) return status;
    /* Counted again: the size the map needs, 0 when the scratch ran out, or a refusal past the output's end. */
    ta_buffer counted = {0};
    status = ta_write_globals(realm, request, &(ta_writer){&counted, false, true});
    output->length = status == TA_TINYSCRIPT_OK ? ta_counted(&counted) : 0;
    return status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_LIMIT : status;
}

/* A binding's name from the message as its property key, its text in the realm's heap. */
static ta_tinyscript_status ta_read_global_name(ta_tinyscript_executor *realm, ta_bytes *input, ta_key *key)
{
    ta_binary64 name;
    ta_tinyscript_status status = ta_cbor_text_value(realm, input, &name);
    if (status != TA_TINYSCRIPT_OK) return status;
    return ta_property_key(realm, name, key) ? TA_TINYSCRIPT_OK : realm->hot.status;
}

/* The next value of the message, imported, as ta_tinyscript_write_cbor_slot imports one. */
static ta_tinyscript_status ta_read_global_value(ta_tinyscript_executor *realm, ta_globals_input *in, ta_binary64 *value)
{
    ta_bytes item = *in->message;
    if (!ta_cbor_skip(in->message)) return TA_TINYSCRIPT_INVALID;
    item.length = (size_t)(in->message->data - item.data);
    return ta_import_cbor(realm, (ta_cbor_import){item, in->scratch}, value);
}

/* A global property, written as the guest would: an existing built-in or host-owned one refused. */
static ta_tinyscript_status ta_write_global_property(ta_tinyscript_executor *realm, ta_globals_input *in)
{
    ta_map_pair field = {0};
    ta_tinyscript_status status = ta_read_global_name(realm, in->message, &field.key);
    ta_binary64 value;
    if (status == TA_TINYSCRIPT_OK) status = ta_read_global_value(realm, in, &value);
    if (status != TA_TINYSCRIPT_OK) return status;
    field.value = value.bits;
    if (!ta_global_object(realm)) return realm->hot.status;
    const ta_record *global = ta_record_at(realm, ta_pop(realm));
    const ta_key *stored = ta_own_key(global, &field.key);
    if (stored) {
        if (stored->hidden || stored->host_owned || stored->read_only) return TA_TINYSCRIPT_INVALID;
        field.key = *stored;
    } else if (global->nonextensible) return TA_TINYSCRIPT_INVALID;
    ta_record *writable = ta_writable_record(realm, global);
    if (!writable || !ta_record_put(writable, &field, &realm->hot.managed)) return TA_TINYSCRIPT_LIMIT;
    ta_invalidate_fields(realm);
    return TA_TINYSCRIPT_OK;
}

/* A global property with its attributes ("a"), defined as Object.defineProperty would on a global
 * a fresh realm gives: a host-owned one, or a non-configurable one with other attributes, refused. */
static ta_tinyscript_status ta_write_global_attributed(ta_tinyscript_executor *realm, ta_globals_input *in)
{
    ta_map_pair field = {0};
    ta_tinyscript_status status = ta_read_global_name(realm, in->message, &field.key);
    uint64_t parts, attributes;
    if (status != TA_TINYSCRIPT_OK) return status;
    if (!ta_cbor_read_head(in->message, TA_CBOR_ARRAY, &parts) || parts != 2 ||
        !ta_cbor_read_head(in->message, TA_CBOR_UNSIGNED, &attributes) || attributes > TA_GLOBAL_ATTRIBUTES) return TA_TINYSCRIPT_INVALID;
    ta_binary64 value;
    status = ta_read_global_value(realm, in, &value);
    if (status != TA_TINYSCRIPT_OK) return status;
    field.value = value.bits;
    field.key.hidden = !(attributes & TA_GLOBAL_ENUMERABLE);
    field.key.read_only = !(attributes & TA_GLOBAL_WRITABLE);
    field.key.permanent = !(attributes & TA_GLOBAL_CONFIGURABLE);
    if (!ta_global_object(realm)) return realm->hot.status;
    const ta_record *global = ta_record_at(realm, ta_pop(realm));
    const ta_key *stored = ta_own_key(global, &field.key);
    if (stored ? stored->host_owned || (stored->permanent && ta_global_attributes(stored) != attributes) : global->nonextensible)
        return TA_TINYSCRIPT_INVALID;
    ta_record *writable = ta_writable_record(realm, global);
    if (!writable || !ta_record_define(writable, &field, &realm->hot.managed)) return TA_TINYSCRIPT_LIMIT;
    ta_invalidate_fields(realm);
    return TA_TINYSCRIPT_OK;
}

/* A global the session deleted ("d"): gone from the global again; one a fresh realm cannot delete
 * (non-configurable, host-owned) refused. */
static ta_tinyscript_status ta_write_global_deleted(ta_tinyscript_executor *realm, ta_globals_input *in)
{
    ta_key key = {0};
    ta_tinyscript_status status = ta_read_global_name(realm, in->message, &key);
    if (status != TA_TINYSCRIPT_OK) return status;
    if (!ta_global_object(realm)) return realm->hot.status;
    ta_binary64 global = ta_pack_value(TA_RECORD, ta_pop(realm));
    const ta_key *stored = ta_own_key(ta_record_at(realm, ta_unpack_scalar(global)), &key);
    if (!stored) return TA_TINYSCRIPT_OK;
    if (stored->host_owned) return TA_TINYSCRIPT_INVALID;
    bool deleted = false;
    if (!ta_delete_own(realm, (ta_key_query){global, &key}, &deleted)) return realm->hot.status == TA_TINYSCRIPT_LIMIT ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID;
    return deleted ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
}

/* A lexical binding's value: the binding, of that kind, made by the script's declare entry. */
static ta_tinyscript_status ta_write_global_lexical(ta_tinyscript_executor *realm, ta_globals_input *in)
{
    ta_map_pair field = {0};
    ta_tinyscript_status status = ta_read_global_name(realm, in->message, &field.key);
    uint64_t parts;
    ta_bytes kind;
    if (status != TA_TINYSCRIPT_OK) return status;
    if (!ta_cbor_read_head(in->message, TA_CBOR_ARRAY, &parts) || parts < 1 || parts > 2 ||
        !ta_cbor_read_span(in->message, TA_CBOR_TEXT, &kind)) return TA_TINYSCRIPT_INVALID;
    bool constant = ta_equal(kind, ta_text("const"));
    if (!constant && !ta_equal(kind, ta_text("let"))) return TA_TINYSCRIPT_INVALID;
    const ta_record *environment = ta_session_globals(realm).environment;
    uint64_t current;
    if (!environment || !ta_record_own(environment, &field.key, &current) || current != ta_tag_prefix(0) ||
        ta_own_key(environment, &field.key)->immutable_binding != constant) return TA_TINYSCRIPT_INVALID;
    if (parts == 1) return TA_TINYSCRIPT_OK;
    ta_binary64 value;
    status = ta_read_global_value(realm, in, &value);
    if (status != TA_TINYSCRIPT_OK) return status;
    /* The import may have moved records: take the environment again. */
    environment = ta_session_globals(realm).environment;
    field.key = *ta_own_key(environment, &field.key);
    field.value = value.bits;
    ta_record *writable = ta_writable_record(realm, environment);
    return writable && ta_record_put(writable, &field, &realm->hot.managed) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
}

static ta_tinyscript_status ta_executor_write_globals(ta_tinyscript_executor *realm, const ta_globals_write *request)
{
    ta_heap_safe_point(realm);
    if (!request || !ta_between_calls(realm) || !request->message.length || !request->message.data ||
        (request->scratch.capacity && !request->scratch.data)) return TA_TINYSCRIPT_INVALID;
    ta_bytes message = request->message;
    uint64_t parts;
    if (!ta_cbor_read_head(&message, TA_CBOR_MAP, &parts) || parts > TA_GLOBALS_PARTS) return TA_TINYSCRIPT_INVALID;
    uint32_t previous = realm->hot.status;
    realm->hot.value_count = 0;
    ta_globals_input in = {&message, request->scratch};
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    for (uint64_t part = 0; part < parts && status == TA_TINYSCRIPT_OK; ++part) {
        ta_bytes name;
        uint64_t count;
        unsigned kind = TA_GLOBALS_PARTS;
        if (ta_cbor_read_span(&message, TA_CBOR_TEXT, &name) && name.length == 1)
            for (unsigned k = 0; k < TA_GLOBALS_PARTS; ++k) kind = name.data[0] == ta_globals_names[k] ? k : kind;
        if (kind == TA_GLOBALS_PARTS ||
            !ta_cbor_read_head(&message, kind == TA_GLOBALS_DELETED ? TA_CBOR_ARRAY : TA_CBOR_MAP, &count) || count > message.length) {
            status = TA_TINYSCRIPT_INVALID;
            break;
        }
        for (uint64_t i = 0; i < count && status == TA_TINYSCRIPT_OK; ++i)
            status = kind == TA_GLOBALS_PROPERTIES ? ta_write_global_property(realm, &in) :
                kind == TA_GLOBALS_LEXICALS ? ta_write_global_lexical(realm, &in) :
                kind == TA_GLOBALS_ATTRIBUTED ? ta_write_global_attributed(realm, &in) : ta_write_global_deleted(realm, &in);
    }
    if (status == TA_TINYSCRIPT_OK && message.length) status = TA_TINYSCRIPT_INVALID;
    realm->hot.value_count = 0;
    realm->hot.status = previous;
    return status;
}

static ta_tinyscript_status ta_result_bytes(ta_bytes bytes, ta_buffer *storage, ta_tinyscript_value *value)
{
    storage->length = bytes.length;
    if (bytes.length > storage->capacity) return TA_TINYSCRIPT_LIMIT;
    ta_copy(storage->data, bytes.data, bytes.length);
    value->bytes = (ta_bytes){storage->data, bytes.length};
    return TA_TINYSCRIPT_OK;
}

/* A value the host reads: its representation (kind, TA_DYNAMIC for a tagged word), the number lane
 * and the word's bits, and where it goes: the value, its bytes in storage. */
typedef struct {
    uint8_t kind;
    double number;
    uint64_t bits;
    ta_tinyscript_buffer *storage;
    ta_tinyscript_value *value;
} ta_result_word;

/* The value as ta_tinyscript_value gives it: a primitive, its bytes in storage; UNSUPPORTED for an
 * object or a symbol. */
static ta_tinyscript_status ta_read_word(const ta_tinyscript_executor *invocation, const ta_result_word *word)
{
    ta_tinyscript_buffer *storage = word->storage;
    ta_tinyscript_value *value = word->value;
    double result = word->number;
    uint8_t kind = word->kind;
    if (kind == TA_DYNAMIC) {
        ta_binary64 tagged = {.bits = word->bits};
        kind = ta_tag_kind(tagged.bits);
        result = ta_unpack_scalar(tagged);
        if (kind == TA_VOID)
            return result == 0 ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_TRAP;
    }
    if (ta_object_type(kind) || kind == TA_SYMBOL)
        return ta_identity_valid(invocation, kind, result) ? TA_TINYSCRIPT_UNSUPPORTED : TA_TINYSCRIPT_TRAP;
    switch (kind) {
        case TA_I64: {
            uint8_t bytes[8];
            for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(word->bits >> (8 * i));
            value->kind = TA_TINYSCRIPT_I64_VALUE;
            return ta_result_bytes((ta_bytes){bytes, sizeof bytes}, storage, value);
        }
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(invocation, result, &view)) return TA_TINYSCRIPT_TRAP;
            value->kind = TA_TINYSCRIPT_STRING_VALUE;
            return ta_result_bytes(view.units, storage, value);
        }
        case TA_BIGINT: {
            const ta_bigint *integer = ta_bigint_at(invocation, result);
            if (integer == NULL) return TA_TINYSCRIPT_TRAP;
            uint8_t digits[TA_BIGINT_BYTES];
            ta_buffer encoded = {digits, sizeof digits, 0};
            if (!ta_bigint_encode(integer, &encoded, integer->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))
                return TA_TINYSCRIPT_LIMIT;
            value->kind = integer->negative ? TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE : TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE;
            return ta_result_bytes((ta_bytes){digits, encoded.length}, storage, value);
        }
        case TA_NULL:
            if (result != 0) return TA_TINYSCRIPT_TRAP;
            value->kind = TA_TINYSCRIPT_NULL_VALUE;
            return TA_TINYSCRIPT_OK;
        case TA_BOOLEAN:
            if (invocation->session.program->scalar_abi) {
                if (result != 0 && result != 1) return TA_TINYSCRIPT_TRAP;
                value->kind = TA_TINYSCRIPT_BOOLEAN_VALUE;
                value->number = result;
                return TA_TINYSCRIPT_OK;
            }
            break;
        case TA_NUMBER: case TA_F32: break;
        default: return TA_TINYSCRIPT_TRAP;
    }
    value->kind = TA_TINYSCRIPT_NUMBER_VALUE;
    value->number = result;
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_executor_read_result(const ta_tinyscript_executor *invocation,
                                              ta_tinyscript_buffer *storage,
                                              ta_tinyscript_value *value)
{
    if (invocation == NULL || (invocation->hot.status != TA_TINYSCRIPT_DONE && invocation->hot.status != TA_TINYSCRIPT_THROWN && invocation->hot.status != TA_TINYSCRIPT_SUSPENDED) || value == NULL ||
        storage == NULL || (storage->capacity != 0 && storage->data == NULL)) return TA_TINYSCRIPT_INVALID;
    *value = (ta_tinyscript_value){0};
    storage->length = 0;
    if (!invocation->session.effect.has_result) return TA_TINYSCRIPT_OK;
    uint8_t kind = invocation->hot.status == TA_TINYSCRIPT_SUSPENDED ? (ta_tagged_yield(invocation) ? TA_DYNAMIC : TA_NUMBER) : invocation->session.result_type;
    return ta_read_word(invocation, &(ta_result_word){kind, invocation->session.effect.number, invocation->session.result_bits, storage, value});
}

/* The string a thrown object has, or inherits, under a fixed key, in the caller's view (a
 * one-character string's units are in the view itself): its UTF-16 units, empty when none. */
void ta_exception_text(const ta_tinyscript_executor *state, ta_exception_part part, ta_string_view *view)
{
    ta_key key = ta_fixed_key(part.field);
    ta_binary64 value;
    *view = (ta_string_view){0};
    if (ta_tag_kind(part.thrown.bits) != TA_RECORD || !ta_chain_lookup(state, (ta_key_query){part.thrown, &key}, &value.bits)) return;
    if (ta_tag_kind(value.bits) == TA_ACCESSOR) ta_exception_field(state, part.thrown, &value); /* A DOMException's. */
    if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), view)) *view = (ta_string_view){0};
}
/* The source position of a frame's instruction, in the module or in code compiled at run time;
 * false (and line 0) when it has none, as a driver's instructions have none. */
static bool ta_frame_position(const ta_tinyscript_executor *state, const ta_prepared_function *function, ta_throw_position *position)
{
    const ta_tinyscript_module *module = state->session.program;
    if (function == NULL) return false;
    if (function >= module->functions && function < module->functions + module->function_count) {
        position->function = (uint32_t)(function - module->functions);
        ta_bytes records = function->bc ? module->bc_position_records : module->position_records;
        if (!records.length || !ta_find_position(records, position)) return false;
    } else if (!ta_linked_position(state, function, position)) return false;
    return position->line != 0;
}


static ta_tinyscript_status ta_executor_read_exception(const ta_tinyscript_invocation *invocation,
                                                       ta_buffer *storage, ta_tinyscript_exception *exception)
{
    const ta_tinyscript_executor *state = invocation->executor;
    if (state->hot.status != TA_TINYSCRIPT_THROWN || exception == NULL || storage == NULL ||
        (storage->capacity != 0 && storage->data == NULL)) return TA_TINYSCRIPT_INVALID;
    *exception = (ta_tinyscript_exception){0};
    storage->length = 0;
    ta_binary64 thrown = {.bits = state->session.result_bits};
    if (state->session.result_type == TA_DYNAMIC && state->session.effect.has_result) {
        ta_string_view name_view, message_view;
        ta_exception_text(state, (ta_exception_part){thrown, TA_FIELD_NAME}, &name_view);
        ta_exception_text(state, (ta_exception_part){thrown, TA_FIELD_MESSAGE}, &message_view);
        ta_bytes name = name_view.units, message = message_view.units;
        storage->length = name.length + message.length;
        if (storage->length > storage->capacity) return TA_TINYSCRIPT_LIMIT;
        if (name.length) ta_copy(storage->data, name.data, name.length);
        if (message.length) ta_copy(storage->data + name.length, message.data, message.length);
        exception->name = (ta_bytes){storage->data, name.length};
        exception->message = (ta_bytes){storage->data + name.length, message.length};
    }
    if (state->thrown.owner != invocation || state->thrown.bits != state->session.result_bits || state->thrown.function == NULL)
        return TA_TINYSCRIPT_OK;
    /* Where it was thrown, or made (an error's, ta_error_site): the frame, else the first below it
     * with a source position. */
    ta_throw_position position = {.instruction = state->thrown.instruction};
    bool found = ta_frame_position(state, state->thrown.function, &position);
    for (uint32_t index = 0; !found && index < TA_ERROR_SITE_FRAMES; ++index) {
        position = (ta_throw_position){.instruction = state->thrown.below[index].instruction};
        found = ta_frame_position(state, state->thrown.below[index].function, &position);
    }
    if (!found) return TA_TINYSCRIPT_OK;
    exception->file = position.file;
    exception->line = position.line;
    exception->column = position.column;
    return TA_TINYSCRIPT_OK;
}

/* The settlement of the promise a DONE call returned (ta_tinyscript_read_settled). */
static ta_tinyscript_status ta_executor_read_settled(const ta_tinyscript_executor *state, ta_buffer *storage,
                                                    ta_tinyscript_settled *settled)
{
    if (state->hot.status != TA_TINYSCRIPT_DONE || settled == NULL || storage == NULL ||
        (storage->capacity != 0 && storage->data == NULL)) return TA_TINYSCRIPT_INVALID;
    *settled = (ta_tinyscript_settled){0};
    storage->length = 0;
    ta_promise_settlement settlement;
    /* The result as a tagged word: a dynamic result is one; a typed object's lane is its handle. */
    ta_binary64 result = {.bits = state->session.result_bits};
    if (state->session.result_type != TA_DYNAMIC) result = ta_object_type(state->session.result_type) ?
        ta_pack_value(state->session.result_type, state->session.effect.number) : ta_pack_value(TA_VOID, 0);
    if (!state->session.effect.has_result || !ta_promise_settled_state(state, result, &settlement)) return TA_TINYSCRIPT_INVALID;
    settled->state = settlement.state;
    if (settlement.state == TA_TINYSCRIPT_PROMISE_REJECTED) {
        /* The reason's name and message, as an uncaught exception's, before its value. */
        ta_string_view name_view, message_view;
        ta_exception_text(state, (ta_exception_part){settlement.result, TA_FIELD_NAME}, &name_view);
        ta_exception_text(state, (ta_exception_part){settlement.result, TA_FIELD_MESSAGE}, &message_view);
        ta_bytes name = name_view.units, message = message_view.units;
        size_t text = name.length + message.length;
        if (text > storage->capacity) {
            storage->length = text;
            return TA_TINYSCRIPT_LIMIT;
        }
        if (name.length) ta_copy(storage->data, name.data, name.length);
        if (message.length) ta_copy(storage->data + name.length, message.data, message.length);
        settled->reason_name = (ta_bytes){storage->data, name.length};
        settled->reason_message = (ta_bytes){storage->data + name.length, message.length};
        ta_tinyscript_buffer rest = {storage->data + text, storage->capacity - text, 0};
        ta_tinyscript_status status = ta_read_word(state, &(ta_result_word){TA_DYNAMIC, 0, settlement.result.bits, &rest,
            &settled->value});
        storage->length = text + rest.length;
        return status;
    }
    if (settlement.state != TA_TINYSCRIPT_PROMISE_FULFILLED) return TA_TINYSCRIPT_OK;
    return ta_read_word(state, &(ta_result_word){TA_DYNAMIC, 0, settlement.result.bits, storage, &settled->value});
}

/* Compacts down within the main block; its payloads end below the gap again. */
static bool ta_collect_in_place(ta_heap_overflow *overflow, ta_heap_trace *trace)
{
    if (!ta_heap_apply(trace, NULL)) return false;
    overflow->closed = false;
    return true;
}

/* A collection of a heap in blocks that the ceiling leaves no room to move into a new one: the live
 * payloads move down into the main block, below its live handles, when they fit there, staged in
 * the collection's scratch as an in-place collection's are (or, when it has no room, in a block
 * taken for the copy alone), and every overflow block goes back. Without it a heap whose blocks
 * reach the ceiling could never settle again, however little of it is live. False when they do not
 * fit or no staging block is to be had: the heap goes on in its blocks. */
static bool ta_collect_into_main(ta_tinyscript_executor *state, ta_heap_trace *trace)
{
    ta_arena_spill *spill = state->hot.managed.spill;
    uint8_t *start = trace->heap.payload.data;
    size_t below = (size_t)((uint8_t *)(trace->heap.end - trace->live_high) - start), bytes = trace->live_bytes;
    if (!trace->linear || bytes > below) return false;
    ta_tinyscript_allocator *allocator = ta_spill_allocator(spill);
    /* The collection's scratch first, which a settle borrows from the run's workspace. */
    uint8_t *scratch = bytes ? ta_allocate(&trace->scratch, bytes, 8) : NULL;
    uint8_t *staging = scratch || !bytes ? scratch : allocator->allocate(allocator->context, bytes, 8);
    if (bytes && !staging) return false;
    trace->staging = staging;
    bool moved = ta_heap_apply(trace, NULL);
    trace->staging = NULL;
    if (staging && !scratch) allocator->release(allocator->context, staging, bytes);
    if (!moved) return false;
    size_t freed = 0;
    for (ta_overflow *old = state->session.overflow.blocks, *next; old; old = next) {
        next = old->next;
        freed += old->bytes;
        allocator->release(allocator->context, old->start, old->bytes);
    }
    spill->total = (uint32_t)(spill->total - freed);
    state->session.overflow = (ta_heap_overflow){0};
    size_t gap = below - trace->live_bytes;
    state->session.collect_below = state->pressure || state->packing ? TA_HEAP_MINIMUM_FREE : gap / 2;
    return true;
}

/* A young collection at a park: the pinned payloads stay, and the others move into one exact block.
 * With the handles still in the pinned block (the main block), that block is the tail, of payloads
 * only; otherwise it is the new main block, of those payloads and the handles, and the pinned block
 * is the tail. Every other block goes back. */
static bool ta_collect_young(ta_tinyscript_executor *state, ta_heap_trace *trace)
{
    ta_arena_spill *spill = state->hot.managed.spill;
    ta_tinyscript_allocator *allocator = ta_spill_allocator(spill);
    size_t memory = state->session.program->memory_writable ? (size_t)state->session.pages * TA_PAGE_BYTES : 0;
    uint8_t *pinned = trace->heap.pinned.data;
    bool in_main = pinned == spill->main;
    size_t freed = in_main ? 0 : spill->main_bytes;
    ta_overflow *keep = NULL;
    for (ta_overflow *block = state->session.overflow.blocks; block; block = block->next) {
        if (block->start == pinned) keep = block;
        else freed += block->bytes;
    }
    if (!ta_heap_keep_pinned(trace)) return false;
    size_t young = trace->live_bytes;
    uint32_t high = trace->live_high;
    size_t handles = (size_t)high * sizeof(ta_object);
    size_t bytes = in_main ? (young ? TA_OVERFLOW_HEADER + young : 0)
                           : ((young + handles + memory + sizeof(ta_object) + 7) & ~(size_t)7);
    /* The new block is taken while the old ones are still held: the ceiling bounds both at once. */
    if (bytes > spill->ceiling - spill->total) return false;
    uint8_t *block = bytes ? allocator->allocate(allocator->context, bytes, 8) : NULL;
    if (bytes && !block) return false;
    uint8_t *destination = !block ? spill->main : in_main ? block + TA_OVERFLOW_HEADER : block;
    ta_object *old_objects = trace->heap.end;
    if (!ta_heap_apply(trace, destination)) {
        if (block) allocator->release(allocator->context, block, bytes);
        return false;
    }
    void *context = allocator->context;
    for (ta_overflow *old = state->session.overflow.blocks, *next; old; old = next) {
        next = old->next;
        if (old != keep) allocator->release(context, old->start, old->bytes);
    }
    if (in_main) {
        ta_overflow *tail = block ? (ta_overflow *)(void *)block : NULL;
        if (tail) *tail = (ta_overflow){NULL, bytes, block};
        spill->tail = tail;
        trace->heap.payload = (ta_arena){pinned, (size_t)((uint8_t *)(old_objects - high) - pinned),
                                         spill->pinned_used, spill};
    } else {
        ta_object *objects = (ta_object *)(void *)(block + bytes - memory);
        ta_copy(objects - high, old_objects - high, handles);
        if (memory) ta_copy(objects, old_objects, memory);
        allocator->release(context, spill->main, spill->main_bytes);
        keep->next = NULL;
        spill->tail = keep;
        spill->main = block;
        spill->main_bytes = (uint32_t)bytes; /* Within the ceiling, as total below. */
        trace->heap.end = objects;
        trace->heap.payload = (ta_arena){block, (size_t)((uint8_t *)(objects - high) - block), young, spill};
        state->hot.objects = objects;
        state->session.workspace_start = block;
        state->session.workspace_end = block + bytes;
    }
    spill->total = (uint32_t)(spill->total - freed + bytes);
    spill->oversized = false;
    spill->pressed_runs = 0;
    state->session.overflow = (ta_heap_overflow){.blocks = spill->tail};
    state->session.packed = true;
    state->session.collect_below = 0;
    return true;
}

/* Where a collection puts the live payloads. A caller's workspace: down in place. A heap from the
 * allocator (d-heap-sizing): the main block stays while it is the only block and its gap is at least
 * max(live / 4, 512) and at most its spare plus one rounding step; otherwise the live payloads move
 * into one new block of live plus its spare, rounded up to 256, within the ceiling, and the old
 * blocks go back. The spare is max(live / 2, 512), or live for a running heap whose gap is spent,
 * which then collects only once its next gap is down to 512 (d-heap-gap). */
static bool ta_collect_place(ta_tinyscript_executor *state, ta_heap_trace *trace)
{
    ta_arena_spill *spill = state->hot.managed.spill;
    if (!spill) return ta_heap_apply(trace, NULL);
    size_t memory = state->session.program->memory_writable ? (size_t)state->session.pages * TA_PAGE_BYTES : 0;
    size_t handles = (size_t)trace->live_high * sizeof(ta_object);
    size_t live = trace->live_bytes + handles + memory;
    if (trace->heap.pinned.bytes) { /* A park of a packed heap: young unless the pinned block decayed. */
        /* The pinned block's dead bytes: its payloads that died, and, once the handles left it, the
         * room they had at its top. */
        size_t held = trace->heap.pinned.bytes;
        bool found = trace->heap.pinned.data == spill->main;
        for (const ta_overflow *block = state->session.overflow.blocks; block && !found; block = block->next)
            if ((found = block->start == trace->heap.pinned.data)) held = block->bytes;
        size_t bound = live / 8 > TA_HEAP_PINNED_DEAD_MINIMUM ? live / 8 : TA_HEAP_PINNED_DEAD_MINIMUM;
        /* pinned_live is an estimate (an object counted whole, aligned, where its payload starts).
         * When it exceeds the block's bytes, payloads counted there reach past the block: the block
         * cannot be kept as it is, and the collection moves everything, as for one that decayed.
         * Once the plan keeps the pinned payloads, a young collection that fails leaves the heap
         * unsettled, in its blocks, as any collection that fails does. */
        if (found && trace->pinned_live <= held && held - trace->pinned_live <= bound) return ta_collect_young(state, trace);
    }
    spill->tail = NULL; /* What follows moves every payload: none stays pinned. */
    spill->pinned_used = 0;
    spill->pinned_main = false;
    /* The gap is sized from what is live: payloads and the handles in use. The free handles below the
     * highest live one stay in the block but are room already, which an allocation takes before the
     * gap; sized from them, a pressed spare outgrew the free list, the newest value took a handle on
     * top, and the table grew about 2.5 times at every collection (d-heap-gap-live). */
    size_t used = trace->live_bytes + (size_t)trace->count * sizeof(ta_object) + memory;
    size_t least = used / 4 > TA_HEAP_MINIMUM_FREE ? used / 4 : TA_HEAP_MINIMUM_FREE;
    /* What the ceiling leaves while every block is still held: the new block is taken before the old
     * ones go back, so the embedder's cap bounds the move's peak too. */
    size_t room = spill->ceiling - spill->total, held = spill->main_bytes;
    for (ta_overflow *block = state->session.overflow.blocks; block; block = block->next) held += block->bytes;
    size_t total = spill->main_bytes;
    /* A running heap whose gap is spent grows to twice its live bytes and uses all of its next gap
     * (d-heap-gap); every other collection keeps d-heap-sizing-small's band of live / 2, and a safe
     * point's at least TA_HEAP_ACTIVE_SPARE for a heap its park packs to its live bytes (below
     * TA_HEAP_PACK_HEADROOM_MIN). */
    size_t band = !state->packing && !state->pressure && used < TA_HEAP_PACK_HEADROOM_MIN ? TA_HEAP_ACTIVE_SPARE
                                                                                         : TA_HEAP_MINIMUM_FREE;
    size_t half = used / 2 > band ? used / 2 : band;
    size_t pressed_spare = used >= 65536 && used <= SIZE_MAX / 3 ? used * 3
        : used >= 8192 && used <= SIZE_MAX / 2 ? used * 2 : used;
    if (used >= TA_HEAP_PACK_HEADROOM_MIN && pressed_spare < TA_HEAP_PACK_ACTIVE_GAP)
        pressed_spare = TA_HEAP_PACK_ACTIVE_GAP;
    size_t spare = state->pressure && pressed_spare > half ? pressed_spare : half;
    /* A run that spends its gap again grows it again: each collection under pressure since the heap
     * was last packed doubles the spare, up to TA_HEAP_PRESSED_GROWTH times and TA_HEAP_PRESSED_GAP,
     * so a run that allocates much more than it keeps collects a few times, not once per spare. The
     * park packs the heap to its live bytes again, whatever the run grew it to (g-memory). */
    if (state->pressure && !state->packing)
        for (uint32_t run = 0; run < spill->pressed_runs && run < TA_HEAP_PRESSED_GROWTH && spare < TA_HEAP_PRESSED_GAP; ++run)
            spare *= 2;
    bool oversized = !state->session.overflow.blocks && total >= live + least && total - live > spare + TA_HEAP_ROUND;
    /* At rest or parked, an oversized block waits for a second collection that finds it so, since a
     * session alternating between two sizes would otherwise move its block at every collection
     * (d-heap-sizing-small); after a run that grew it under pressure it shrinks at once (d-heap-gap). */
    bool was_pressed = spill->pressed;
    bool resize = state->session.overflow.blocks || total < live + least || (oversized && (spill->oversized || was_pressed));
    if (state->pressure && !state->packing) {
        /* A running heap keeps a gap between half its spare and four times it, so a live size that
         * swings within a run neither shrinks the block back at its next collection nor collects
         * again after half a spare (d-heap-gap). */
        size_t gap = total > live ? total - live : 0;
        oversized = !state->session.overflow.blocks && gap / 4 > spare + TA_HEAP_ROUND;
        resize = state->session.overflow.blocks || total < live + least || gap < spare / 2 || oversized;
    }
    spill->oversized = oversized && !resize;
    if (resize) {
        total = live > SIZE_MAX - spare ? SIZE_MAX : live + spare;
        if (total <= SIZE_MAX - TA_HEAP_ROUND) total = (total + TA_HEAP_ROUND - 1) / TA_HEAP_ROUND * TA_HEAP_ROUND;
    }
    size_t active_bound = TA_HEAP_PACK_ACTIVE_GAP;
    spill->pressed = state->pressure && resize && total > spill->main_bytes;
    if (state->pressure && !state->packing && spill->pressed_runs < UINT8_MAX) ++spill->pressed_runs;
    uint32_t fresh = 0; /* New free handles a pack to live bytes makes above the others. */
    bool pin_pack = state->packing && used < TA_HEAP_PACK_HEADROOM_MIN;
    if (state->packing) {
        if (pin_pack) { /* Small idle sessions pack to live bytes with no gap (g-memory). */
            /* The free handles it keeps: those below its highest live one, then dead ones above it,
             * then new ones (spare_handles). */
            uint32_t free_below = trace->live_high - trace->count, dead_above = trace->heap.count - trace->live_high;
            uint32_t want = spill->spare_handles && free_below < TA_HEAP_PACK_FREE_HANDLES ? TA_HEAP_PACK_FREE_HANDLES - free_below : 0;
            uint32_t kept = dead_above < want ? dead_above : want;
            trace->live_high += kept;
            fresh = want - kept;
            live += (size_t)want * sizeof(ta_object);
            total = (live + sizeof(ta_object) + 7) & ~(size_t)7;
        } else {
            /* Larger active sessions keep a capped parked headroom (TA_HEAP_PACK_ACTIVE_GAP) inside
             * ta_pack_parked's synchronized 1.5x bound so subsequent events allocate into main without
             * overflowing or collecting on every park, while large sessions do not pin a 1x empty gap. */
            size_t headroom = active_bound;
            size_t target = live > SIZE_MAX - headroom ? SIZE_MAX : (live + headroom) & ~(size_t)7;
            if (!state->session.overflow.blocks && spill->main_bytes >= live + headroom / 2 + sizeof(ta_object) &&
                spill->main_bytes <= target + headroom / 2)
                total = spill->main_bytes;
            else
                total = target;
        }
        spill->oversized = false;
        spill->pressed = false;
        spill->pressed_runs = 0;
    }
    state->session.packed = pin_pack;
    if (pin_pack && trace->live_bytes <= UINT32_MAX) {
        spill->pinned_used = (uint32_t)trace->live_bytes;
        spill->pinned_main = true;
    }
    if (total > room) total = room - room % 8;
    if (total < live + sizeof(ta_object))
        return state->session.overflow.blocks ? ta_collect_into_main(state, trace) : ta_collect_in_place(&state->session.overflow, trace);
    size_t gap = total - live;
    state->session.collect_below = pin_pack ? 0 : state->packing || state->pressure ? TA_HEAP_MINIMUM_FREE : least < gap ? least : gap / 2;
    if (!state->session.overflow.blocks && total == spill->main_bytes) return ta_collect_in_place(&state->session.overflow, trace);
    /* A pack to live bytes whose main block still holds them, its handles in place, with no more
     * gap than its spare handles would take: the payloads move down into it and no block is taken.
     * An event that replaces values of the same size leaves its session's main block as it was. */
    if (pin_pack && !fresh && state->session.overflow.blocks && total <= spill->main_bytes &&
        spill->main_bytes - total <= TA_HEAP_PACK_FREE_HANDLES * sizeof(ta_object) && ta_collect_into_main(state, trace)) {
        if (trace->live_bytes <= UINT32_MAX) spill->pinned_used = (uint32_t)trace->live_bytes;
        state->session.collect_below = 0;
        return true;
    }
    uint8_t *block = ta_spill_allocator(spill)->allocate(ta_spill_allocator(spill)->context, total, 8);
    if (!block) return state->session.overflow.blocks ? ta_collect_into_main(state, trace) : ta_collect_in_place(&state->session.overflow, trace);
    ta_object *old_objects = trace->heap.end;
    if (!ta_heap_apply(trace, block)) {
        ta_spill_allocator(spill)->release(ta_spill_allocator(spill)->context, block, total);
        return false;
    }
    if (pin_pack && trace->live_bytes <= UINT32_MAX) spill->pinned_used = (uint32_t)trace->live_bytes;
    uint32_t high = trace->heap.count;
    ta_object *objects = (ta_object *)(void *)(block + total - memory);
    ta_copy(objects - high, old_objects - high, (size_t)high * sizeof(ta_object));
    if (memory) ta_copy(objects, old_objects, memory);
    for (; fresh; --fresh) {
        objects[-(ptrdiff_t)++high] = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = trace->heap.free_head};
        trace->heap.free_head = high;
    }
    trace->heap.count = high;
    trace->heap.end = objects;
    trace->heap.payload.capacity = (size_t)((uint8_t *)(objects - high) - block);
    void *context = ta_spill_allocator(spill)->context;
    for (ta_overflow *old = state->session.overflow.blocks, *next; old; old = next) {
        next = old->next;
        ta_spill_allocator(spill)->release(context, old->start, old->bytes);
    }
    ta_spill_allocator(spill)->release(context, spill->main, spill->main_bytes);
    spill->total = (uint32_t)(spill->total - held + total); /* total is at most room. */
    spill->main = block;
    spill->main_bytes = (uint32_t)total;
    state->session.overflow.blocks = NULL;
    state->session.overflow.room = (ta_arena){0};
    state->session.overflow.closed = false;
    state->hot.objects = objects;
    state->session.workspace_start = block;
    state->session.workspace_end = block + total;
    return true;
}

bool ta_collect_paused(ta_tinyscript_executor *state, ta_buffer scratch, ta_tinyscript_collection *result)
{
    ta_heap heap = {.payload = state->hot.managed, .end = state->hot.objects, .count = state->hot.object_count,
        .free_head = state->hot.free_head, .root = state->hot.root, .symbols = state->session.symbols,
        .shared = state->hot.has_shared ? &state->shared : NULL};
    const ta_arena_spill *spill = state->hot.managed.spill;
    if (spill && state->session.overflow.blocks) {
        uint32_t blocks = 0;
        for (const ta_overflow *block = state->session.overflow.blocks; block; block = block->next) ++blocks;
        ta_arena carve = {scratch.data, scratch.capacity, 0, NULL};
        ta_heap_block *overflow = ta_allocate(&carve, blocks * sizeof *overflow, _Alignof(ta_heap_block));
        if (!overflow) return false;
        blocks = 0;
        for (const ta_overflow *block = state->session.overflow.blocks; block; block = block->next)
            overflow[blocks++] = (ta_heap_block){block->start, block->bytes};
        heap.overflow = overflow;
        heap.overflow_count = blocks;
        scratch = (ta_buffer){scratch.data + carve.used, scratch.capacity - carve.used, 0};
    }
    if (spill && state->packing && spill->pinned_used)
        heap.pinned = (ta_heap_block){spill->pinned_main ? spill->main : spill->tail->start, spill->pinned_used};
    if (__builtin_expect(state->linked != NULL, 0)) ta_linked_collecting(state, &heap);
    /* Another guest realm's current ids go to its record, which the table roots (p4-realms). */
    if (__builtin_expect(state->session.guest_realm != 0, 0)) {
        ta_array *record = ta_guest_realm_record(state, (ta_guest_realm_query){state->session.guest_realm, ta_guest_realm_table(state)});
        if (!record) return false;
        ta_guest_realm_save(state, record);
    }
    ta_heap_trace trace;
    if (!ta_heap_begin(&trace, heap, scratch)) return false;
    /* The slots the image fills name its own objects, which are never traced (ta_mark_id): only the
     * slots a session keeps can name its heap. */
    const ta_image_heap *image = &state->session.program->image;
    for (uint32_t i = 0; i < image->session_well_known_count; ++i) {
        uint32_t id = state->hot.well_known[image->session_well_known[i]];
        if (id) ta_heap_root(&trace, ta_pack_value(TA_RECORD, id));
    }
    if (state->session.program->explicit_abi && state->session.program->mutable_globals) {
        for (uint32_t i = 0; i < state->session.program->global_count; ++i) {
            const ta_global *g = &state->session.program->globals[i];
            if (g->slot && (g->type == TA_I64 || g->type == TA_BOOLEAN)) ta_heap_root(&trace, state->session.globals[g->slot - 1]);
        }
    }
    for (uint32_t i = 0; i < state->session.slot_count; ++i)
        if (ta_tag_kind(state->session.slots[i].bits) != TA_NUMBER) ta_heap_root(&trace, state->session.slots[i]);
    if (state->session.overrides) ta_heap_root(&trace, (ta_binary64){.number = state->session.overrides});
    if (state->hot.pending) ta_heap_root(&trace, (ta_binary64){.number = state->hot.pending});
    if (state->session.promise_jobs) ta_heap_root(&trace, (ta_binary64){.number = state->session.promise_jobs});
    if (state->session.call_overflow) ta_heap_root(&trace, (ta_binary64){.number = state->session.call_overflow});
    if (state->session.pending_requests) ta_heap_root(&trace, (ta_binary64){.number = state->session.pending_requests});
    if (state->session.nonextensible_natives) ta_heap_root(&trace, (ta_binary64){.number = state->session.nonextensible_natives});
    for (uint32_t id = state->session.kept_head; id && id != UINT32_MAX; id = state->hot.objects[-(ptrdiff_t)id].kept_next)
        ta_heap_root(&trace, (ta_binary64){.number = id});
    for (uint32_t i = 0; i < state->session.frame_count; ++i) {
        const ta_frame *frame = ta_frame_at(state, i);
        for (uint32_t j = 0; j < frame->function->root_count; ++j) ta_heap_root(&trace, frame->locals[j]);
    }
    for (uint32_t i = 0; i < state->hot.value_count; ++i) ta_heap_root(&trace, state->hot.values[i]);
    for (size_t i = 0; i < state->host_root_count; ++i) ta_heap_root(&trace, (ta_binary64){.bits = state->host_roots[i]});
    if (ta_tagged_yield(state) || ((state->hot.status == TA_TINYSCRIPT_DONE || state->hot.status == TA_TINYSCRIPT_THROWN) && state->session.effect.has_result && state->session.result_type != TA_I64)) {
        ta_binary64 terminal = ta_terminal_value(state);
        if (ta_tag_kind(terminal.bits) != TA_NUMBER) ta_heap_root(&trace, terminal);
    }
    /* A park's young collection builds the ranges it keeps the pinned payloads with once it is
     * chosen (ta_heap_keep_pinned); every other collection copies linearly. */
    if (!ta_heap_plan_linear(&trace) || !ta_collect_place(state, &trace)) return false;
    state->layouts_indexed = true;
    ta_zero(state->layout_buckets, sizeof state->layout_buckets);
    if (state->session.layout_head != 0) {
        state->session.layout_head = 0;
        for (uint32_t i = 0; i < trace.count; ++i) {
            ta_object *obj = trace.heap.end - trace.live[i];
            if (obj->kind != TA_OBJECT_LAYOUT) continue;
            ta_record_shape *layout = obj->value.shape;
            uint32_t bucket = ta_layout_bucket(layout->parent, (uint32_t)(int32_t)layout->keys[layout->count - 1].value);
            layout->bucket_next = state->layout_buckets[bucket];
            state->layout_buckets[bucket] = layout->identity;
            layout->list_next = state->session.layout_head;
            state->session.layout_head = layout->identity;
        }
    }
    ta_clear_session_layouts(state);
    state->session.iterator_result_layout = 0;
    state->hot.managed = trace.heap.payload;
    state->hot.object_count = trace.heap.count;
    state->hot.free_head = trace.heap.free_head;
    state->hot.root = trace.heap.root;
    state->session.symbols = trace.heap.symbols;
    ta_invalidate_fields(state);
    if (__builtin_expect(state->linked != NULL, 0)) ta_linked_collected(state);
    *result = (ta_tinyscript_collection){
        .before_bytes = heap.payload.used + heap.count * sizeof(ta_object),
        .after_bytes = state->hot.managed.used + state->hot.object_count * sizeof(ta_object),
        .live_handles = trace.count};
    return true;
}


/* A collection at a safe point of a heap from the allocator, with scratch of the allocator's: every
 * handle's mark and place, up to five ranges a payload, the weak maps' waiting values. */
static size_t ta_collect_bytes(const ta_tinyscript_executor *state)
{
    const ta_arena_spill *spill = state->hot.managed.spill;
    size_t count = state->hot.object_count;
    uint32_t blocks = 0;
    for (const ta_overflow *block = state->session.overflow.blocks; block; block = block->next) ++blocks;
    /* A park that may collect young needs room for its ranges; a linear copy in place, for its
     * staging. */
    size_t ranges = state->packing && spill && spill->pinned_used ? (count * 5 + 8) * sizeof(ta_heap_range) : 0;
    size_t staging = !state->session.overflow.blocks ? state->hot.managed.used + count * 8 + 64 : 0;
    size_t extra = ranges > staging ? ranges : staging;
    return 256 + count * (1 + sizeof(uint32_t) + 2 * sizeof(void *) + 16) + extra + blocks * sizeof(ta_heap_block);
}

/* The free tail of the engine's own workspace, past the frames and locals it holds: scratch a
 * collection borrows. */
static ta_buffer ta_engine_tail(const ta_tinyscript_executor *state)
{
    uintptr_t aligned = ((uintptr_t)state->rest_top + 7u) & ~(uintptr_t)7u;
    if (state->rest_top == NULL || aligned > (uintptr_t)state->rest_end) return (ta_buffer){0};
    return (ta_buffer){(uint8_t *)aligned, (uintptr_t)state->rest_end - aligned, 0};
}

bool ta_heap_settle(ta_tinyscript_executor *state)
{
    ta_arena_spill *spill = state->hot.managed.spill;
    size_t bytes = ta_collect_bytes(state);
    size_t tail = ta_engine_tail(state).capacity;
    uintptr_t aligned = (uintptr_t)ta_engine_tail(state).data;
    bool borrowed = bytes <= tail;
    size_t capacity = borrowed ? tail : bytes;
    uint8_t *scratch = borrowed ? (uint8_t *)aligned
        : ta_spill_allocator(spill)->allocate(ta_spill_allocator(spill)->context, capacity, 8);
    bool settled = false;
    if (scratch) {
        ta_tinyscript_collection result;
        settled = ta_collect_paused(state, (ta_buffer){scratch, capacity, 0}, &result);
        if (!borrowed) ta_spill_allocator(spill)->release(ta_spill_allocator(spill)->context, scratch, capacity);
    }
    /* Unsettled, the heap goes on in its blocks; try again once the gap has halved. */
    if (!settled) state->session.collect_below = (state->hot.managed.capacity - state->hot.managed.used) / 2;
    return settled;
}

static ta_tinyscript_status ta_executor_end_job(ta_tinyscript_executor *state)
{
    if (!state || (state->hot.status != TA_TINYSCRIPT_SUSPENDED && state->hot.status != TA_TINYSCRIPT_DONE &&
                   state->hot.status != TA_TINYSCRIPT_THROWN)) return TA_TINYSCRIPT_INVALID;
    uint32_t id = state->session.kept_head;
    while (id && id != UINT32_MAX) {
        ta_object *object = state->hot.objects - id;
        id = object->kept_next;
        object->kept_next = 0;
    }
    state->session.kept_head = 0;
    return TA_TINYSCRIPT_OK;
}

/* ta_tinyscript_collect: the plan goes in the engine's free workspace, else a block of its allocator's
 * for the collection's length, else its host scratch; LIMIT when none has room. */
static ta_tinyscript_status ta_executor_collect(ta_tinyscript_executor *state, ta_tinyscript_collection *result)
{
    /* A module start waiting on async replies (WAITING) is a pause like the others: its replies are
     * still to come, so it is collected where it waits, never abandoned. */
    if (!state || !result ||
        (state->hot.status != TA_TINYSCRIPT_YIELD && state->hot.status != TA_TINYSCRIPT_EFFECT &&
         state->hot.status != TA_TINYSCRIPT_NOTIFY && state->hot.status != TA_TINYSCRIPT_SUSPENDED &&
         state->hot.status != TA_TINYSCRIPT_WAITING && !ta_between_calls(state)))
        return TA_TINYSCRIPT_INVALID;
    size_t bytes = ta_collect_bytes(state);
    ta_buffer scratch = ta_engine_tail(state);
    bool allocated = false;
    if (scratch.capacity < bytes && state->allocator.allocate) {
        scratch = (ta_buffer){state->allocator.allocate(state->allocator.context, bytes, 8), bytes, 0};
        allocated = scratch.data != NULL;
    }
    if (!allocated && scratch.capacity < bytes) scratch = state->host_scratch;
    bool collected = scratch.data && ta_collect_paused(state, scratch, result);
    if (allocated) state->allocator.release(state->allocator.context, scratch.data, bytes);
    if (!collected) return TA_TINYSCRIPT_LIMIT;
    /* A parked request's message is a view until the next call into the executor, this one: the
     * host has read or copied it before collecting, and the next run gives it back empty. */
    state->session.effect.message = (ta_bytes){0};
    return TA_TINYSCRIPT_OK;
}

/* A thrown reply (d-thrown-reply): the request throws the error the reply carries. The reply is
 * taken either way; an error no handler takes ends the run as THROWN at the next run. */
static ta_tinyscript_status ta_thrown_reply(ta_tinyscript_executor *invocation, ta_binary64 data)
{
    ta_tinyscript_outcome parked = invocation->session.effect;
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    invocation->session.effect = (ta_tinyscript_outcome){0};
    if (!ta_error_from_reply(invocation, data)) {
        /* Refused: the request stays parked, its message and id as they were. */
        ta_tinyscript_status status = (ta_tinyscript_status)invocation->hot.status;
        invocation->hot.status = TA_TINYSCRIPT_EFFECT;
        invocation->session.effect = parked;
        return status == TA_TINYSCRIPT_YIELD ? TA_TINYSCRIPT_LIMIT : status;
    }
    if (ta_throw_value(invocation, ta_pop_slot(invocation))) invocation->hot.status = TA_TINYSCRIPT_YIELD;
    return TA_TINYSCRIPT_OK;
}

/* A reply's value item, and whether it is thrown. */
typedef struct { ta_bytes value; bool thrown; } ta_reply_body;

/* The stack as a request parked it: its depth and the operand on top, which the reply's value takes
 * the place of (a subclass's Date prototype). */
typedef struct { uint32_t depth; ta_binary64 top; } ta_parked_stack;

/* A reply refused after its value was pushed: the request is parked again, its stack as it was. */
static ta_tinyscript_status ta_reply_refused(ta_tinyscript_executor *invocation, const ta_parked_stack *parked)
{
    ta_tinyscript_status status = (ta_tinyscript_status)invocation->hot.status;
    invocation->hot.status = TA_TINYSCRIPT_EFFECT;
    invocation->hot.value_count = parked->depth;
    if (parked->depth) invocation->hot.values[parked->depth - 1] = parked->top;
    return status;
}

/* The parked request's reply: its value is the request's result, or the error it throws. The flags
 * that say what the reply makes are cleared once it is made, so a refused reply can be sent again. */
static ta_tinyscript_status ta_complete_effect(ta_tinyscript_executor *invocation, const ta_reply_body *body)
{
    uint32_t intrinsic = invocation->session.pending_intrinsic;
    uint32_t depth = invocation->hot.value_count;
    ta_parked_stack parked = {depth, depth ? invocation->hot.values[depth - 1] : ta_pack_value(TA_VOID, 0)};
    if (intrinsic == TA_INTRINSIC_HOST_REQUEST) {
        if (invocation->hot.value_count == TA_VALUE_DEPTH) return TA_TINYSCRIPT_LIMIT;
        ta_binary64 value;
        ta_tinyscript_status status = ta_import_cbor(invocation, (ta_cbor_import){body->value, invocation->host_scratch}, &value);
        if (status != TA_TINYSCRIPT_OK) return status;
        /* intl.localeData: a thrown reply is no data, as null is (intl-host.c). */
        if (invocation->session.effect_intl_result) return ta_intl_reply(invocation, body->thrown ? ta_pack_value(TA_NULL, 0) : value);
        /* An Atomics request: only wait's may be thrown (its agent cannot suspend); the others' answers
         * are checked, and waitAsync's makes its result (atomics-host.c). */
        if (invocation->session.effect_atomics) {
            if (body->thrown && invocation->session.effect_atomics != TA_ATOMICS_WAIT) return TA_TINYSCRIPT_INVALID;
            ta_tinyscript_status answered = body->thrown ? ta_thrown_reply(invocation, value) : ta_atomics_reply(invocation, &value);
            if (answered != TA_TINYSCRIPT_OK) return answered;
            invocation->session.effect_atomics = 0;
            if (body->thrown) return TA_TINYSCRIPT_OK;
        }
        if (body->thrown) return ta_thrown_reply(invocation, value);
        invocation->hot.values[invocation->hot.value_count++] = value;
    } else {
        /* A built-in's reply is a scalar, never thrown. */
        ta_wire_value reply;
        ta_bytes input = body->value;
        if (body->thrown || !ta_wire_value_read(&input, &reply) || input.length != 0) return TA_TINYSCRIPT_INVALID;
        if (ta_intrinsics[intrinsic].type == TA_INTRINSIC_VOID_TO_NUMBER) {
            double number = reply.number;
            if (reply.kind != TA_WIRE_NUMBER) return TA_TINYSCRIPT_INVALID;
            if (intrinsic == TA_INTRINSIC_RANDOM_NEXT) {
                if (!(number >= 0 && number < 1)) return TA_TINYSCRIPT_INVALID;
                if (number == 0) number = 0;
            } else if (!(number >= -8640000000000000.0 && number <= 8640000000000000.0) ||
                       (double)(int64_t)number != number) {
                return TA_TINYSCRIPT_INVALID;
            }
            if (!ta_push(invocation, number) || (invocation->session.effect_date_result &&
                    !ta_date_from_clock(invocation, (enum ta_date_form)invocation->session.effect_date_result)))
                return ta_reply_refused(invocation, &parked);
        } else if (reply.kind != TA_WIRE_NULL) {
            return TA_TINYSCRIPT_INVALID;
        } else if (invocation->session.effect_result && !ta_push_slot(invocation, (ta_binary64){.bits = invocation->session.effect_result})) {
            return ta_reply_refused(invocation, &parked);
        }
    }
    if (invocation->session.effect_truth_result && !ta_boolean_result(invocation)) return ta_reply_refused(invocation, &parked);
    invocation->session.effect_date_result = 0;
    invocation->session.effect_result = 0;
    invocation->session.effect_truth_result = false;
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    invocation->session.effect = (ta_tinyscript_outcome){0};
    return TA_TINYSCRIPT_OK;
}

/* A reply for an in-flight async request (the host protocol): its value imported and the job
 * that settles its promise queued, for the end of the running call or ta_tinyscript_run_jobs. Not
 * while the run is paused on a notification; refused, with nothing changed, for an id not in
 * flight (unknown, or settled already). */
static ta_tinyscript_status ta_async_reply(ta_tinyscript_executor *invocation, const ta_wire_frame *frame)
{
    uint32_t status = invocation->hot.status;
    if (!invocation->session.pending_requests || frame->id > UINT32_MAX ||
        (status != TA_TINYSCRIPT_EFFECT && status != TA_TINYSCRIPT_YIELD && status != TA_TINYSCRIPT_WAITING && status != TA_TINYSCRIPT_DONE &&
         status != TA_TINYSCRIPT_THROWN && status != TA_TINYSCRIPT_OK)) return TA_TINYSCRIPT_INVALID;
    ta_ordered_table *pending = ta_handle_slot(invocation, invocation->session.pending_requests)->value.table;
    ta_key key = ta_index_key((double)frame->id);
    uint64_t functions;
    if (!ta_map_get(pending, &key, &functions)) return TA_TINYSCRIPT_INVALID;
    if (invocation->hot.value_count + 16 > TA_VALUE_DEPTH) return TA_TINYSCRIPT_LIMIT;
    ta_binary64 value;
    ta_tinyscript_status imported = ta_import_cbor(invocation, (ta_cbor_import){frame->value, invocation->host_scratch}, &value);
    if (imported != TA_TINYSCRIPT_OK) return imported;
    uint32_t values = invocation->hot.value_count;
    bool thrown = frame->kind == TA_WIRE_THROWN_REPLY;
    /* A rejection's reason is made as a thrown reply's error is (d-thrown-reply). */
    bool queued = !thrown || ta_error_from_reply(invocation, value);
    if (queued && thrown) value = ta_pop_slot(invocation);
    queued = queued && ta_promise_queue_settle(invocation, &(ta_settle_job){{.bits = functions}, value, thrown});
    invocation->hot.value_count = values;
    invocation->hot.status = status; /* A failure in the queue reports through the status; the run's stays. */
    if (!queued) return TA_TINYSCRIPT_LIMIT;
    if (ta_map_delete(pending, &key, &invocation->hot.managed) < 0) return TA_TINYSCRIPT_LIMIT;
    if (pending->size == 0) invocation->session.pending_requests = 0;
    return TA_TINYSCRIPT_OK;
}

/* compiler.allow's reply (HostEnsureCanCompileStrings, linked.c): true allows the parked compile once,
 * "cache" for the session, and the next run compiles it; false, or a thrown reply's error, makes the
 * call throw an EvalError of the running realm (or the reply's error), its operands dropped. Any
 * other value is INVALID, and nothing changes. */
static ta_tinyscript_status ta_compile_vet_reply(ta_tinyscript_executor *state, const ta_wire_frame *frame)
{
    static const uint8_t cache[] = {0x65, 'c', 'a', 'c', 'h', 'e'};
    bool thrown = frame->kind == TA_WIRE_THROWN_REPLY;
    ta_bytes value = frame->value;
    uint8_t answer = thrown ? TA_VET_NONE : value.length == 1 && value.data[0] == 0xf5 ? TA_VET_ONCE :
        ta_equal(value, (ta_bytes){cache, sizeof cache}) ? TA_VET_CACHE : TA_VET_NONE;
    if (!thrown && answer == TA_VET_NONE && !(value.length == 1 && value.data[0] == 0xf4)) return TA_TINYSCRIPT_INVALID;
    if (answer != TA_VET_NONE) {
        /* The compile stays paused (TA_ERROR_PAUSED); the next run resumes it allowed. */
        state->session.compile_vet = answer;
        state->session.effect = (ta_tinyscript_outcome){0};
        state->hot.status = TA_TINYSCRIPT_YIELD;
        return TA_TINYSCRIPT_OK;
    }
    if (state->hot.value_count + 16 > TA_VALUE_DEPTH) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_outcome parked = state->session.effect;
    state->hot.status = TA_TINYSCRIPT_YIELD;
    ta_binary64 error;
    bool made;
    if (thrown) {
        ta_tinyscript_status imported = ta_import_cbor(state, (ta_cbor_import){value, state->host_scratch}, &error);
        made = imported == TA_TINYSCRIPT_OK && ta_error_from_reply(state, error);
        if (made) error = ta_pop_slot(state);
    } else made = ta_error_value(state, &(ta_error_made){TA_ERROR_EVALERROR, "Code generation from strings disallowed for this context"}, &error);
    if (!made) {
        /* Refused: the request stays parked, its message and id as they were. */
        ta_tinyscript_status status = (ta_tinyscript_status)state->hot.status;
        state->hot.status = TA_TINYSCRIPT_EFFECT;
        state->session.effect = parked;
        return status == TA_TINYSCRIPT_YIELD ? TA_TINYSCRIPT_LIMIT : status;
    }
    /* A ShadowRealm's evaluate throws the denial as it is (its failed array marked). */
    uint32_t failed = state->session.compile_vet_failed;
    const ta_array *list = failed ? ta_array_at(state, (int32_t)failed) : NULL;
    ta_array *marked = list ? ta_writable_array(state, list, (int32_t)failed) : NULL;
    if (marked && !marked->sparse && marked->count) ta_array_slots(marked)[0] = ta_pack_value(TA_BOOLEAN, 1).bits;
    state->hot.value_count -= ta_compile_vet_operands(state);
    state->session.compile_vet = TA_VET_NONE;
    state->session.compile_vet_failed = 0;
    state->hot.pending_error = 0;
    state->session.effect = (ta_tinyscript_outcome){0};
    if (ta_throw_value(state, error)) state->hot.status = TA_TINYSCRIPT_YIELD;
    return TA_TINYSCRIPT_OK;
}

/* A reply, [2, id, value] or [3, id, error], is checked against the frame rules before anything
 * else reads it, and answers the parked request with its id, or an async request in flight. */
static ta_tinyscript_status ta_executor_reply(ta_tinyscript_executor *invocation, ta_bytes message)
{
    ta_heap_safe_point(invocation);
    if (!invocation) return TA_TINYSCRIPT_INVALID;
    ta_wire_frame frame;
    if (!ta_wire_read_frame(message, &frame) || ta_wire_frame_rules[frame.kind].direction != TA_WIRE_HOST_TO_ENGINE)
        return TA_TINYSCRIPT_INVALID;
    if (invocation->hot.status != TA_TINYSCRIPT_EFFECT || frame.id != invocation->session.effect.request)
        return ta_async_reply(invocation, &frame);
    if (__builtin_expect(invocation->session.compile_vet == TA_VET_ASKED, 0)) return ta_compile_vet_reply(invocation, &frame);
    return ta_complete_effect(invocation, &(ta_reply_body){frame.value, frame.kind == TA_WIRE_THROWN_REPLY});
}

static ta_tinyscript_status ta_executor_resume(ta_tinyscript_executor *invocation,
                                         const ta_tinyscript_resume_request *request)
{
    if (invocation == NULL || request == NULL || invocation->hot.status != TA_TINYSCRIPT_SUSPENDED ||
        invocation->session.effect.request != request->request || request->kind > TA_TINYSCRIPT_THROW ||
        (!request->value && request->cbor.length && !request->cbor.data))
        return TA_TINYSCRIPT_INVALID;
    /* The value, made in the heap: a value's copy, the CBOR's tree, or undefined. */
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (request->value) {
        ta_tinyscript_status imported = ta_import_value(invocation, TA_DYNAMIC, request->value);
        if (imported != TA_TINYSCRIPT_OK) return imported == TA_TINYSCRIPT_LIMIT ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID;
        value = ta_pop_slot(invocation);
    } else if (request->cbor.length) {
        ta_tinyscript_status imported = ta_import_cbor(invocation, (ta_cbor_import){request->cbor, invocation->host_scratch}, &value);
        if (imported != TA_TINYSCRIPT_OK) return imported;
    }
    bool guarded = invocation->session.pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED ||
                   invocation->session.pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE;
    if (request->kind == TA_TINYSCRIPT_NEXT || guarded) {
        /* The yield's value, tagged: a guarded yield returns or throws it where it is. */
        invocation->session.resume_kind = request->kind;
        if (!ta_push_slot(invocation, value)) return TA_TINYSCRIPT_LIMIT;
        invocation->session.effect = (ta_tinyscript_outcome){0};
        invocation->hot.status = TA_TINYSCRIPT_YIELD;
    } else {
        ta_clear_frames(invocation);
        invocation->hot.value_count = 0;
        bool number = ta_tag_kind(value.bits) == TA_NUMBER;
        invocation->session.result_type = number ? TA_NUMBER : TA_DYNAMIC;
        invocation->session.result_bits = value.bits;
        invocation->session.effect = (ta_tinyscript_outcome){.has_result = 1, .number = number ? ta_unpack_scalar(value) : 0};
        invocation->hot.status = request->kind == TA_TINYSCRIPT_RETURN ?
            TA_TINYSCRIPT_DONE : TA_TINYSCRIPT_THROWN;
    }
    return TA_TINYSCRIPT_OK;
}

/* Keeps a weak target alive until the end of the current job (WeakRef's KeepDuringJob). */
void ta_keep_alive(ta_tinyscript_executor *state, ta_binary64 target)
{
    uint32_t id = ta_weak_id(ta_tag_kind(target.bits), (int32_t)(uint32_t)target.bits);
    /* An image object lives as long as the module. */
    if (id && id <= state->hot.object_count && !state->hot.objects[-(ptrdiff_t)id].kept_next) {
        state->hot.objects[-(ptrdiff_t)id].kept_next = state->session.kept_head ? state->session.kept_head : UINT32_MAX;
        state->session.kept_head = id;
    }
}

/* The host API on a session. Each call runs on the session's executor, after swapping the session
 * in when another one is current (the separate slow path keeps the common one free of a call). A
 * session whose executor cannot park the session it runs now gets INVALID and stays as it was. */

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_write_slot(ta_tinyscript_invocation *realm, uint32_t slot, const ta_tinyscript_value *value)
{
    return ta_swap_in(realm) ? ta_executor_write_slot(realm->executor, slot, value) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot, const ta_tinyscript_value *value)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_write_slot(realm->executor, slot, value) : ta_swapped_write_slot(realm, slot, value);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_call(ta_tinyscript_invocation *realm, const ta_tinyscript_call_request *request)
{
    return ta_swap_in(realm) ? ta_executor_call(realm->executor, request) : TA_TINYSCRIPT_INVALID;
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_run_jobs(ta_tinyscript_invocation *realm)
{
    return ta_swap_in(realm) ? ta_executor_run_jobs(realm->executor) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_run_jobs(ta_tinyscript_invocation *realm)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    if (realm->executor->current == realm) return ta_executor_run_jobs(realm->executor);
    /* A session at rest holds no queued jobs and is between calls (ta_at_rest): it has none to run,
     * and is not swapped in for none. */
    if (!realm->parked && !realm->kept.initializing) return TA_TINYSCRIPT_DONE;
    return ta_swapped_run_jobs(realm);
}

ta_tinyscript_status ta_tinyscript_call(ta_tinyscript_invocation *realm, const ta_tinyscript_call_request *request)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_call(realm->executor, request) : ta_swapped_call(realm, request);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_save_result(ta_tinyscript_invocation *realm, uint32_t slot)
{
    return ta_swap_in(realm) ? ta_executor_save_result(realm->executor, slot) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_save_result(ta_tinyscript_invocation *realm, uint32_t slot)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_save_result(realm->executor, slot) : ta_swapped_save_result(realm, slot);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_bind_global(ta_tinyscript_invocation *realm, uint32_t name_slot, uint32_t value_slot)
{
    return ta_swap_in(realm) ? ta_executor_bind_global(realm->executor, name_slot, value_slot) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_bind_global(ta_tinyscript_invocation *realm, uint32_t name_slot, uint32_t value_slot)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_bind_global(realm->executor, name_slot, value_slot) : ta_swapped_bind_global(realm, name_slot, value_slot);
}

static ta_tinyscript_status ta_executor_read_result_cbor(ta_tinyscript_executor *realm, ta_buffer scratch, ta_buffer *output)
{
    uint32_t status = realm->hot.status;
    if ((status != TA_TINYSCRIPT_DONE && status != TA_TINYSCRIPT_SUSPENDED && status != TA_TINYSCRIPT_THROWN) ||
        !output || (output->capacity && !output->data) || (scratch.capacity && !scratch.data)) return TA_TINYSCRIPT_INVALID;
    /* A suspended yield's value is tagged or a Number, as ta_tinyscript_read_result reads it. */
    bool yielded = status == TA_TINYSCRIPT_SUSPENDED;
    if (!yielded && realm->session.result_type == TA_I64) return TA_TINYSCRIPT_UNSUPPORTED;
    ta_binary64 value = !yielded || ta_tagged_yield(realm) ? ta_terminal_value(realm) :
        realm->session.effect.has_result ? ta_pack_value(TA_NUMBER, realm->session.effect.number) : ta_pack_value(TA_VOID, 0);
    ta_promise_settlement settlement;
    /* A DONE call's fulfilled promise's value (read_settled's); any other promise is refused as not data. */
    if (status == TA_TINYSCRIPT_DONE && ta_promise_settled_state(realm, value, &settlement) &&
        settlement.state == TA_TINYSCRIPT_PROMISE_FULFILLED)
        value = settlement.result;
    ta_buffer packet = {output->data, output->capacity, 0};
    const ta_cbor_export source = {value, scratch, false, false};
    ta_tinyscript_status exported = ta_export_cbor(realm, source, &packet);
    if (exported == TA_TINYSCRIPT_OK) output->length = packet.length;
    return exported == TA_TINYSCRIPT_LIMIT ? ta_export_limit(realm, source, output) : exported;
}

/* The CBOR exchanges between calls: each enters its session (a swap unless it is current) and lays
 * its CBOR out in the engine's host scratch. */
ta_tinyscript_status ta_tinyscript_write_cbor_slot(ta_tinyscript_session *session, uint32_t slot, ta_bytes message)
{
    ta_tinyscript_executor *state = session ? ta_enter(session) : NULL;
    if (!session) return TA_TINYSCRIPT_INVALID;
    return state ? ta_executor_write_cbor_slot(state, &(ta_slot_write){slot, message, state->host_scratch}) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_read_cbor_slot(ta_tinyscript_session *session, uint32_t slot, ta_buffer *output)
{
    ta_tinyscript_executor *state = session ? ta_enter(session) : NULL;
    if (!session) return TA_TINYSCRIPT_INVALID;
    return state ? ta_executor_read_cbor_slot(state, &(ta_slot_read){slot, state->host_scratch}, output) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_read_result_cbor(ta_tinyscript_session *session, ta_buffer *output)
{
    ta_tinyscript_executor *state = session ? ta_enter(session) : NULL;
    if (!session) return TA_TINYSCRIPT_INVALID;
    return state ? ta_executor_read_result_cbor(state, state->host_scratch, output) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_read_globals(ta_tinyscript_session *session, ta_buffer *output, ta_buffer *refused)
{
    ta_tinyscript_executor *state = session ? ta_enter(session) : NULL;
    if (!session) return TA_TINYSCRIPT_INVALID;
    return state ? ta_executor_read_globals(state, &(ta_globals_read){state->host_scratch, refused}, output) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_write_globals(ta_tinyscript_session *session, ta_bytes message)
{
    ta_tinyscript_executor *state = session ? ta_enter(session) : NULL;
    if (!session) return TA_TINYSCRIPT_INVALID;
    return state ? ta_executor_write_globals(state, &(ta_globals_write){message, state->host_scratch}) : TA_TINYSCRIPT_INVALID;
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_end_job(ta_tinyscript_invocation *realm)
{
    return ta_swap_in(realm) ? ta_executor_end_job(realm->executor) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_end_job(ta_tinyscript_invocation *realm)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_end_job(realm->executor) : ta_swapped_end_job(realm);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_collect(ta_tinyscript_invocation *realm, ta_tinyscript_collection *result)
{
    return ta_swap_in(realm) ? ta_executor_collect(realm->executor, result) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_collect(ta_tinyscript_invocation *realm, ta_tinyscript_collection *result)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_collect(realm->executor, result) : ta_swapped_collect(realm, result);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_reply(ta_tinyscript_invocation *realm, ta_bytes message)
{
    return ta_swap_in(realm) ? ta_executor_reply(realm->executor, message) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_reply(ta_tinyscript_invocation *realm, ta_bytes message)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_reply(realm->executor, message) : ta_swapped_reply(realm, message);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_resume(ta_tinyscript_invocation *realm, const ta_tinyscript_resume_request *request)
{
    return ta_swap_in(realm) ? ta_executor_resume(realm->executor, request) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_resume(ta_tinyscript_invocation *realm, const ta_tinyscript_resume_request *request)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_resume(realm->executor, request) : ta_swapped_resume(realm, request);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_cancel(ta_tinyscript_invocation *realm)
{
    return ta_swap_in(realm) ? ta_executor_cancel(realm->executor) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_cancel(ta_tinyscript_invocation *realm)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_cancel(realm->executor) : ta_swapped_cancel(realm);
}

static __attribute__((noinline)) ta_tinyscript_status ta_swapped_run(ta_tinyscript_invocation *realm, uint64_t fuel, ta_tinyscript_outcome *outcome)
{
    return ta_swap_in(realm) ? ta_executor_run(realm->executor, fuel, outcome) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_run(ta_tinyscript_invocation *realm, uint64_t fuel, ta_tinyscript_outcome *outcome)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    return realm->executor->current == realm ? ta_executor_run(realm->executor, fuel, outcome) : ta_swapped_run(realm, fuel, outcome);
}

/* Reading a result swaps the session in, which changes its executor, not the session's state. */
ta_tinyscript_status ta_tinyscript_read_exception(const ta_tinyscript_invocation *invocation,
                                                 ta_tinyscript_buffer *storage, ta_tinyscript_exception *exception)
{
    if (!invocation) return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_invocation *session = (ta_tinyscript_invocation *)(uintptr_t)invocation;
    return ta_enter(session) ? ta_executor_read_exception(session, storage, exception) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_read_settled(const ta_tinyscript_invocation *invocation,
                                               ta_tinyscript_buffer *storage, ta_tinyscript_settled *settled)
{
    if (!invocation) return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_executor *state = ta_enter((ta_tinyscript_invocation *)(uintptr_t)invocation);
    return state ? ta_executor_read_settled(state, storage, settled) : TA_TINYSCRIPT_INVALID;
}

ta_tinyscript_status ta_tinyscript_read_result(const ta_tinyscript_invocation *invocation,
                                              ta_tinyscript_buffer *storage, ta_tinyscript_value *value)
{
    if (!invocation) return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_executor *state = ta_enter((ta_tinyscript_invocation *)(uintptr_t)invocation);
    return state ? ta_executor_read_result(state, storage, value) : TA_TINYSCRIPT_INVALID;
}
