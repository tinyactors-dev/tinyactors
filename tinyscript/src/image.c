/* The image heap (d-image-heap): the intrinsics every session of a module reads, built once at
 * prepare and never written after; the dereference of an image handle, and the copy a session
 * makes of an image record or array before it changes one. */
#include "runtime.h"
#include "heap.h"

/* The slot of an image handle, ignoring the session's copies; NULL for any other id. */
static ta_object *ta_image_slot(const ta_tinyscript_executor *state, double id)
{
    const ta_image_heap *image = &state->session.program->image;
    if (!(id > (double)TA_IMAGE_BASE && id <= (double)TA_IMAGE_BASE + image->count) || (uint32_t)id != id) return NULL;
    return (ta_object *)(uintptr_t)(image->top - ((uint32_t)id - TA_IMAGE_BASE));
}

/* The image's own record of an image handle, as prepare built it, whatever copy the session made;
 * NULL for any other id. */
const ta_record *ta_image_original_record(const ta_tinyscript_executor *state, uint32_t id)
{
    const ta_object *slot = ta_image_slot(state, id);
    return slot && slot->kind == TA_OBJECT_RECORD ? slot->value.ordinary.record : NULL;
}

/* The session handle of the copy of an image handle, or 0. */
static uint32_t ta_override_slot(uint32_t id)
{
    return (id * UINT32_C(2654435761)) >> 26;
}

static uint32_t ta_override_of(const ta_tinyscript_executor *state, uint32_t id)
{
    if (!state->session.overrides) return 0;
    uint32_t slot = ta_override_slot(id);
    if (state->image_overrides[slot].image == id && state->image_overrides[slot].epoch == state->layout_epoch)
        return state->image_overrides[slot].copy;
    const ta_object *map = ta_handle_slot(state, state->session.overrides);
    ta_key key = ta_index_key(id);
    uint64_t value;
    uint32_t copy = ta_map_get(map->value.table, &key, &value) ? (uint32_t)value : 0;
    /* The cache is not state a lookup changes. */
    ta_tinyscript_executor *cache = (ta_tinyscript_executor *)(uintptr_t)state;
    cache->image_overrides[slot].image = id;
    cache->image_overrides[slot].copy = copy;
    cache->image_overrides[slot].epoch = state->layout_epoch;
    return copy;
}

ta_object *ta_image_object_at(const ta_tinyscript_executor *state, double id, ta_object_kind kind)
{
    ta_object *slot = ta_image_slot(state, id);
    if (!slot) return NULL;
    uint32_t copy = ta_override_of(state, (uint32_t)id);
    if (copy) slot = ta_handle_slot(state, copy);
    return slot->kind == kind ? slot : NULL;
}

/* The session handle of the copy of an image handle, or 0: a prototype link may still name the
 * image handle after the session copied it. */
uint32_t ta_image_copy(const ta_tinyscript_executor *state, uint32_t id)
{
    return ta_image_handle(id) ? ta_override_of(state, id) : 0;
}

uint32_t ta_handle_bound(const ta_tinyscript_executor *state)
{
    return state->hot.object_count + 1 + state->session.program->image.count;
}

/* Image handles first, so their indices stay put while the session makes handles. */
uint32_t ta_handle_index(const ta_tinyscript_executor *state, double id)
{
    if (id >= 1 && id <= state->hot.object_count && (uint32_t)id == id) return state->session.program->image.count + (uint32_t)id;
    return ta_image_slot(state, id) ? (uint32_t)id - TA_IMAGE_BASE : 0;
}

/* Records the session's copy (a tagged reference to its handle) of image handle id. */
static bool ta_add_override(ta_tinyscript_executor *state, uint32_t id, ta_binary64 copy)
{
    ta_arena *arena = &state->hot.managed;
    if (!state->session.overrides) {
        ta_ordered_table *map = ta_allocate(arena, sizeof *map, _Alignof(ta_ordered_table));
        if (!map) return false;
        *map = (ta_ordered_table){.mapped = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = map})) return false;
        state->session.overrides = (uint32_t)ta_pop(state);
    }
    ta_map_pair pair = {.key = ta_index_key(id), .value = copy.bits};
    if (!ta_map_put(ta_handle_slot(state, state->session.overrides)->value.table, &pair, arena)) return false;
    state->hot.override_mask |= UINT64_C(1) << (id & 63u);
    ta_refresh_shared_epoch(state);
    uint32_t slot = ta_override_slot(id);
    if (state->image_overrides[slot].image == id) state->image_overrides[slot].epoch = 0;
    return true;
}

/* The override mask (the hot state's) of the session's copies, from its overrides table. */
void ta_load_override_mask(ta_tinyscript_executor *state)
{
    state->hot.override_mask = 0;
    if (state->session.overrides) {
        const ta_ordered_table *map = ta_handle_slot(state, state->session.overrides)->value.table;
        for (uint32_t i = 0; i < map->used; ++i)
            state->hot.override_mask |= UINT64_C(1) << ((uint32_t)map->entries[i].key.value & 63u);
    }
    ta_refresh_shared_epoch(state);
}

/* A copy of a table's storage in the session's heap: the collector moves only what lies there. */
static bool ta_copy_table(ta_ordered_table *table, ta_arena *arena)
{
    size_t n = table->capacity;
    void **parts[] = {(void **)&table->values, (void **)&table->entries, (void **)&table->buckets, (void **)&table->ordinals};
    const size_t sizes[] = {n * sizeof *table->values, n * sizeof *table->entries, n * sizeof *table->buckets, n * sizeof *table->ordinals};
    const size_t aligns[] = {_Alignof(uint64_t), _Alignof(ta_key_entry), _Alignof(uint32_t), _Alignof(uint64_t)};
    for (unsigned i = 0; i < 4; ++i) {
        if (!*parts[i] || !sizes[i]) continue;
        void *copy = ta_allocate(arena, sizes[i], aligns[i]);
        if (!copy) return false;
        ta_copy(copy, *parts[i], sizes[i]);
        *parts[i] = copy;
    }
    return true;
}

/* Gives the copy a session handle, rebinds the image handle to it and forgets cached reads. */
static bool ta_bind_copy(ta_tinyscript_executor *state, ta_object entry, uint32_t id)
{
    entry.kept_next = 0;
    if (!ta_store_object(state, entry)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    if (!ta_add_override(state, id, ta_pack_value(entry.kind == TA_OBJECT_ARRAY ? TA_ARRAY : TA_RECORD, handle))) return false;
    ta_invalidate_fields(state);
    return true;
}

__attribute__((noinline)) ta_record *ta_writable_image_record(ta_tinyscript_executor *state, const ta_record *record)
{
    uint32_t id = record->identity;
    const ta_object *image = ta_image_slot(state, id);
    if (!image || image->value.ordinary.record != record) return (ta_record *)(uintptr_t)record; /* Already the copy. */
    ta_arena *arena = &state->hot.managed;
    size_t bytes = ta_record_size(image);
    ta_record *copy = ta_allocate(arena, bytes, _Alignof(ta_boxed_record));
    if (!copy) return NULL;
    ta_copy(copy, record, bytes);
    copy->is_prototype = true;
    /* Its blocks are the image's, which every session shares: the copy takes its own. */
    if (copy->field_count == TA_RECORD_TABLE) {
        ta_ordered_table *table = ta_allocate(arena, sizeof *table, _Alignof(ta_ordered_table));
        if (!table) return NULL;
        *table = *record->table;
        if (!ta_copy_table(table, arena)) return NULL;
        copy->table = table;
    }
    if (copy->field_count == TA_INLINE_FIELDS) {
        ta_map_pair *pairs = ta_allocate(arena, TA_INLINE_FIELDS * sizeof *pairs, _Alignof(ta_map_pair));
        if (!pairs) return NULL;
        ta_copy(pairs, record->pairs, TA_INLINE_FIELDS * sizeof *pairs);
        copy->pairs = pairs;
    }
    if (copy->field_count == TA_RECORD_SHAPED && copy->compact.shape->count > TA_SHAPE_INLINE) {
        size_t overflow = ta_overflow_capacity(copy->compact.shape->count) * sizeof(uint64_t);
        uint64_t *values = ta_allocate(arena, overflow, _Alignof(uint64_t));
        if (!values) return NULL;
        ta_copy(values, record->compact.overflow, overflow);
        copy->compact.overflow = values;
    }
    ta_object entry = *image;
    entry.value.ordinary.record = copy;
    if (!ta_bind_copy(state, entry, id)) return NULL;
    copy->identity = id; /* References keep naming the image handle. */
    if (state->hot.root == record) state->hot.root = copy;
    return copy;
}

__attribute__((noinline)) ta_array *ta_writable_image_array(ta_tinyscript_executor *state, const ta_array *array, uint32_t ref)
{
    const ta_object *image = ta_image_slot(state, ref);
    if (!image || image->value.array != array) return (ta_array *)(uintptr_t)array;
    ta_arena *arena = &state->hot.managed;
    ta_array *copy = ta_allocate(arena, sizeof *copy, _Alignof(ta_array));
    if (!copy) return NULL;
    *copy = *array;
    copy->is_prototype = true; /* The image's objects may be prototypes: not tracked (as its records). */
    if (copy->capacity) {
        copy->values = ta_allocate(arena, (size_t)copy->capacity * sizeof *copy->values, _Alignof(uint64_t));
        if (!copy->values) return NULL;
        ta_copy(copy->values, array->values, (size_t)copy->count * sizeof *copy->values);
    }
    if (array->sparse) {
        copy->sparse = ta_allocate(arena, sizeof *copy->sparse, _Alignof(ta_ordered_table));
        if (!copy->sparse) return NULL;
        *copy->sparse = *array->sparse;
        if (!ta_copy_table(copy->sparse, arena)) return NULL;
    }
    ta_object entry = *image;
    entry.value.array = copy;
    return ta_bind_copy(state, entry, ref) ? copy : NULL;
}

/* The filter of the read-only keys the image's records hold: a session starts with none of its
 * own, and a write checks the image's only for a key the filter may hold. */
static void ta_image_read_only_keys(ta_key_filter *keys, const ta_object *top, uint32_t count)
{
    for (uint32_t k = 1; k <= count; ++k) {
        const ta_object *slot = top - k;
        if (slot->kind != TA_OBJECT_RECORD) continue;
        const ta_record *record = slot->value.ordinary.record;
        if (record->indices == TA_INDICES_STRING && ((const ta_string_box *)record)->units.length) /* Its indices are read-only. */
            for (size_t word = 0; word < TA_KEY_FILTER_WORDS; ++word) keys->words[word] = UINT64_MAX;
        if (record->field_count == TA_RECORD_SHAPED) {
            for (uint32_t i = 0; i < record->compact.shape->count; ++i)
                if (record->compact.shape->keys[i].read_only) ta_key_filter_add(keys, &record->compact.shape->keys[i]);
        } else if (record->field_count == TA_RECORD_TABLE) {
            const ta_ordered_table *table = record->table;
            for (uint32_t i = 0; !table->dense && i < table->used; ++i)
                if (table->entries[i].key.read_only) ta_key_filter_add(keys, &table->entries[i].key);
        } else {
            for (uint32_t i = 0; i < record->field_count; ++i)
                if (ta_record_pairs(record)[i].key.read_only) ta_key_filter_add(keys, &ta_record_pairs(record)[i].key);
        }
    }
}

/* The builder: an executor without frames (the builtins it runs call no guest code) at the top of
 * the arena's free part, whose handles count from TA_IMAGE_BASE. Its heap lies below: payloads
 * from the arena's bump pointer up, handle slots from the executor down. Then the collector packs
 * the payloads (the tables' earlier storage was left behind as they grew), with the executor's
 * bytes for scratch, and the slots move down to the payloads. */
/* The families the session's program image left unbuilt, also while linked code runs beside it. */
unsigned ta_unbuilt_families(const ta_tinyscript_executor *state)
{
    return state->session.program->unbuilt_families;
}

bool ta_build_image(ta_tinyscript_module *module, ta_arena *arena)
{
    size_t executor_bytes = offsetof(ta_tinyscript_executor, frames);
    uintptr_t start = ((uintptr_t)(arena->data + arena->used) + 7u) & ~(uintptr_t)7u;
    uintptr_t limit = (uintptr_t)(arena->data + arena->capacity);
    if (limit < start || limit - start < executor_bytes + 4096) return false;
    uintptr_t at = (limit - executor_bytes) & ~(uintptr_t)(_Alignof(ta_tinyscript_executor) - 1);
    ta_tinyscript_executor *state = (ta_tinyscript_executor *)at;
    ta_zero(state, executor_bytes);
    uintptr_t end = at & ~(uintptr_t)(_Alignof(ta_object) - 1);
    state->session.module = state->session.program = module;
    state->hot.managed = (ta_arena){(uint8_t *)start, end - start, 0, NULL};
    /* Slot k of the builder's heap, below end, is handle TA_IMAGE_BASE + k. */
    state->hot.objects = (ta_object *)(end + (uintptr_t)TA_IMAGE_BASE * sizeof(ta_object));
    state->hot.object_count = TA_IMAGE_BASE;
    state->hot.status = TA_TINYSCRIPT_OK;
    for (unsigned i = 0; i < TA_IMAGE_KEY_CACHE; ++i) state->hot.image_keys[i].name = -1;
    if (module->table_count) {
        state->hot.image_slots = module->tables[0].slots;
        state->hot.image_slot_count = module->tables[0].length;
    }
    if (!ta_build_intrinsics(state) || state->hot.value_count) return false;
    ta_image_heap *image = &module->image;
    ta_copy(image->well_known, state->hot.well_known, sizeof image->well_known);
    image->has_guest_accessors = state->hot.has_guest_accessors;
    uint32_t count = state->hot.object_count - TA_IMAGE_BASE;
    ta_heap heap = {.payload = state->hot.managed, .end = (ta_object *)end, .count = count, .root = state->hot.root};
    /* The collector's scratch, its marks and its move plan: the builder's executor, dead now, or the
     * free part of the arena between the payloads and the slots when that is larger. */
    ta_buffer scratch = {(uint8_t *)state, executor_bytes, 0};
    uintptr_t gap = (start + state->hot.managed.used + 7u) & ~(uintptr_t)7u;
    uintptr_t slots_start = end - (uintptr_t)count * sizeof(ta_object);
    if (slots_start > gap && slots_start - gap > executor_bytes) scratch = (ta_buffer){(uint8_t *)gap, slots_start - gap, 0};
    ta_heap_trace trace;
    if (!ta_heap_begin(&trace, heap, scratch)) return false;
    ta_heap_keep_all(&trace);
    if (!ta_heap_plan(&trace) || !ta_heap_apply(&trace, NULL) || trace.heap.count != count) return false;
    uintptr_t payloads = (start + trace.heap.payload.used + _Alignof(ta_object) - 1) & ~(uintptr_t)(_Alignof(ta_object) - 1);
    ta_object *slots = (ta_object *)payloads;
    ta_copy(slots, (const ta_object *)end - count, (size_t)count * sizeof *slots); /* Down: front to back. */
    image->top = slots + count;
    image->count = count;
    image->root = trace.heap.root;
    ta_image_read_only_keys(&image->read_only_keys, image->top, count);
    for (uint32_t i = 0; i < TA_WELL_KNOWN_COUNT; ++i)
        if (!image->well_known[i] && !(module->unbuilt_families && ta_well_known_family(i) & module->unbuilt_families)) image->session_well_known[image->session_well_known_count++] = (uint8_t)i;
    arena->used = (size_t)((uint8_t *)(slots + count) - arena->data);
    return true;
}
