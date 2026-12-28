/* The heap's object model: object references, records, shapes and layouts, property tables, keys,
 * strings as objects, array storage and object literals. */
#include "runtime.h"

bool ta_managed_store(ta_tinyscript_executor *invocation, const ta_bigint *value)
{
    if (value == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    return ta_store_object(invocation, (ta_object){.kind = TA_OBJECT_BIGINT, .value.bigint = value});
}

/* Nonnegative string references address literal records in the image. Negative
 * references encode one code point or address an invocation-owned prefix. */
bool ta_string_view_beyond(const ta_tinyscript_executor *invocation, double reference, ta_string_view *view)
{
    if (ta_program_literal_ref(reference)) {
        *view = (ta_string_view){0};
        return ta_literal_utf16_at(invocation->session.program->data, (uint32_t)reference, &view->units);
    }
    if (reference <= (double)INT32_MIN + 0x110000) {
        uint32_t encoded = (uint32_t)(reference - (double)INT32_MIN);
        uint32_t unit = encoded == 0 ? 0 : encoded - 1;
        size_t length = encoded == 0 ? 0u : 2u;
        if (unit >= 0x10000) {
            uint32_t offset = unit - 0x10000;
            uint32_t low = 0xdc00 + (offset & 1023);
            view->single[2] = (uint8_t)low;
            view->single[3] = (uint8_t)(low >> 8);
            unit = 0xd800 + (offset >> 10);
            length = 4;
        }
        view->single[0] = (uint8_t)unit;
        view->single[1] = (uint8_t)(unit >> 8);
        view->units = (ta_bytes){view->single, length};
        view->storage = NULL;
        return true;
    }
    if (reference >= (double)TA_NAME_REFERENCE && reference < (double)(TA_NAME_REFERENCE + TA_NAME_COUNT)) {
        *view = (ta_string_view){.units = ta_type_name_units((unsigned)(reference - (double)TA_NAME_REFERENCE))};
        return true;
    }
    if (reference > (double)TA_ERROR_NAME_REFERENCE && reference < (double)(TA_ERROR_NAME_REFERENCE + TA_ERROR_COUNT)) {
        unsigned i = (unsigned)(reference - (double)TA_ERROR_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_error_names[i].units, ta_error_names[i].length}};
        return true;
    }
    if (reference >= (double)TA_MATH_NAME_REFERENCE &&
        reference < (double)TA_MATH_NAME_REFERENCE + (int32_t)(sizeof ta_math_constants / sizeof ta_math_constants[0])) {
        unsigned i = (unsigned)(reference - (double)TA_MATH_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_math_constants[i].units, ta_math_constants[i].length}};
        return true;
    }
    if (reference >= (double)TA_FIELD_LENGTH && reference < (double)TA_ERROR_NAME_REFERENCE) {
        unsigned i = (unsigned)(reference - (double)TA_FIELD_LENGTH);
        *view = (ta_string_view){.units = {ta_field_names[i].units, ta_field_names[i].length}};
        return true;
    }
    if (reference == (double)TA_PROTO_NAME_REFERENCE) {
        *view = (ta_string_view){.units = {ta_proto_name, sizeof ta_proto_name}};
        return true;
    }
    if (reference > (double)TA_NATIVE_NAME_REFERENCE && reference < (double)(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_NATIVE_NAME_REFERENCE);
        const ta_native_method *method = ta_native_method_at(id);
        *view = (ta_string_view){.units = {method->units, method->length}};
        return true;
    }
    if (reference > (double)TA_SYMBOL_MEMBER_REFERENCE && reference < (double)(TA_SYMBOL_MEMBER_REFERENCE + TA_SYMBOL_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_SYMBOL_MEMBER_REFERENCE);
        size_t prefix = 2 * (sizeof "Symbol." - 1);
        *view = (ta_string_view){.units = {ta_well_known_symbols[id].units + prefix, ta_well_known_symbols[id].length - prefix}};
        return true;
    }
    if (reference > (double)TA_SYMBOL_NAME_REFERENCE && reference < (double)(TA_SYMBOL_NAME_REFERENCE + TA_SYMBOL_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_SYMBOL_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_well_known_symbols[id].units, ta_well_known_symbols[id].length}};
        return true;
    }
    if (reference < 0) {
        const ta_object *object = ta_object_at(invocation, -reference, TA_OBJECT_STRING);
        if (!object) return false;
        if (object->flags & TA_OBJECT_FLAT) {
            view->units = (ta_bytes){object->value.string.data, object->value.string.length};
            view->storage = NULL;
        } else {
            ta_buffer *storage = object->value.string.storage;
            view->units = (ta_bytes){storage->data, object->value.string.length};
            view->storage = storage;
        }
        return true;
    }
    *view = (ta_string_view){0};
    if (ta_linked_literal_ref(reference)) return ta_linked_literal(invocation, (uint32_t)reference, &view->units);
    return ta_builtins_literal_ref(reference) && ta_builtins_literal((uint32_t)reference, &view->units);
}

uint32_t ta_shape_find(const ta_record_shape *shape, const ta_key *key)
{
    for (uint32_t i = 0; i < shape->count; ++i)
        if (ta_same_property(&shape->keys[i], key)) return i;
    return shape->count;
}

uint32_t ta_layout_bucket(uint32_t parent, uint32_t name)
{
    return (parent * 13 + name / 2) % TA_LAYOUT_BUCKETS;
}

/* Indexes the session's layouts in the executor's buckets, from its handles: once a session is
 * swapped in, at its first new layout. */
static void ta_index_layouts(ta_tinyscript_executor *state)
{
    ta_zero(state->layout_buckets, sizeof state->layout_buckets);
    state->layouts_indexed = true;
    for (uint32_t id = state->session.layout_head; id;) {
        ta_record_shape *layout = state->hot.objects[-(ptrdiff_t)id].value.shape;
        uint32_t bucket = ta_layout_bucket(layout->parent, (uint32_t)(int32_t)layout->keys[layout->count - 1].value);
        layout->bucket_next = state->layout_buckets[bucket];
        state->layout_buckets[bucket] = layout->identity;
        id = layout->list_next;
    }
}

/* A layout's key carries its attributes, so two layouts that differ only in them are two layouts. */
static bool ta_same_attributes(const ta_key *left, const ta_key *right)
{
    return left->hidden == right->hidden && left->read_only == right->read_only && left->permanent == right->permanent;
}

/* Index transitions weakly. A live child owns its parent layout; the index
 * itself never keeps a descriptor or any of its instances alive. */
const ta_record_shape *ta_extend_shape(ta_tinyscript_executor *state, const ta_record_shape *parent,
                                              const ta_key *key)
{
    uint32_t prefix = parent ? parent->identity : 0;
    uint32_t position = parent ? parent->count : 0;
    uint32_t name = (uint32_t)(int32_t)key->value;
    uint32_t bucket = ta_layout_bucket(prefix, name);
    if (!state->layouts_indexed) ta_index_layouts(state);
    for (uint32_t id = state->layout_buckets[bucket]; id;) {
        const ta_record_shape *existing = state->hot.objects[-(ptrdiff_t)id].value.shape;
        if (existing->parent == prefix && existing->keys[position].value == key->value && existing->keys[position].type == key->type &&
            ta_same_attributes(&existing->keys[position], key))
            return existing;
        id = existing->bucket_next;
    }
    size_t bytes = sizeof(ta_record_shape) + (position + 1) * sizeof(ta_key);
    ta_record_shape *shape = ta_allocate(&state->hot.managed, bytes, _Alignof(ta_record_shape));
    if (!shape || !ta_store_object(state, (ta_object){.kind = TA_OBJECT_LAYOUT, .value.shape = shape})) return NULL;
    shape->identity = (uint32_t)ta_pop(state);
    shape->count = position + 1;
    shape->parent = prefix;
    if (parent) ta_copy(shape->keys, parent->keys, position * sizeof *shape->keys);
    shape->keys[position] = *key;
    shape->bucket_next = state->layout_buckets[bucket];
    state->layout_buckets[bucket] = shape->identity;
    shape->list_next = state->session.layout_head;
    state->session.layout_head = shape->identity;
    return shape;
}

bool ta_text_index(ta_bytes units, const ta_key *key)
{
    return key->type == TA_NUMBER && key->value >= 0 && key->value < (double)(units.length / 2) &&
        (double)(size_t)key->value == key->value;
}

ta_binary64 ta_unit_value(ta_bytes units, size_t index)
{
    const uint8_t *unit = units.data + 2 * index;
    return ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + unit[0] + (uint32_t)unit[1] * 256);
}

/* A typed array's element: writable and enumerable; reported as not configurable, since [[Delete]]
 * refuses it (10.4.5.6), though its descriptor says configurable (10.4.5.1). */
static bool ta_byte_index(const ta_byte_box *box, const ta_key *key)
{
    double count = (double)(box->bytes.length / ta_element_size(box->type));
    return key->type == TA_NUMBER && key->value >= 0 && key->value < count && (double)(size_t)key->value == key->value;
}

/* A String or typed array object's own integer index: its unit or its element. */
static __attribute__((noinline)) bool ta_exotic_index(const ta_record *r, const ta_key *key, uint64_t *value)
{
    if (r->indices == TA_INDICES_STRING) {
        ta_bytes units = ((const ta_string_box *)r)->units;
        if (!ta_text_index(units, key)) return false;
        *value = ta_unit_value(units, (size_t)key->value).bits;
        return true;
    }
    const ta_byte_box *box = (const ta_byte_box *)r;
    if (r->indices == TA_INDICES_BIGINT || !ta_byte_index(box, key)) return false; /* A BigInt allocates: the caller claims it. */
    *value = ta_pack_value(TA_NUMBER, ta_element_number(box->bytes.data + (size_t)key->value * ta_element_size(box->type), box->type)).bits;
    return true;
}

const ta_key *ta_own_key(const ta_record *record, const ta_key *key)
{
    if (__builtin_expect(record->indices != TA_INDICES_NONE, 0)) {
        static const ta_key text = {.type = TA_NUMBER, .read_only = true, .permanent = true}, byte = {.type = TA_NUMBER, .permanent = true};
        if (record->indices == TA_INDICES_STRING ? ta_text_index(((const ta_string_box *)record)->units, key) :
            ta_byte_index((const ta_byte_box *)record, key)) return record->indices == TA_INDICES_STRING ? &text : &byte;
    }
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        uint32_t i = ta_shape_find(shape, key);
        return i < shape->count ? shape->keys + i : NULL;
    }
    if (record->field_count == TA_RECORD_TABLE) return ta_stored_key(record->table, key);
    for (uint32_t i = 0; i < record->field_count; ++i)
        if (ta_same_property(&ta_record_pairs(record)[i].key, key)) return &ta_record_pairs(record)[i].key;
    return NULL;
}

bool ta_record_own(const ta_record *r, const ta_key *key, uint64_t *value)
{
    if (__builtin_expect(r->indices != TA_INDICES_NONE, 0) && ta_exotic_index(r, key, value)) return true;
    if (r->field_count == TA_RECORD_SHAPED) {
        uint32_t i = ta_shape_find(r->compact.shape, key);
        if (i == r->compact.shape->count) return false;
        *value = ta_field_value(r, i);
        return true;
    }
    if (r->field_count == TA_RECORD_TABLE) return ta_map_get(r->table, key, value);
    for (uint32_t i = 0; i < r->field_count; ++i) {
        if (!ta_same_property(&ta_record_pairs(r)[i].key, key)) continue;
        *value = ta_record_pairs(r)[i].value;
        return true;
    }
    return false;
}

/* Whether a record has an own numeric property, data or accessor: a named index on a prototype
 * intercepts array reads and writes. Reads the record's own storage; no lookup runs guest code. */
bool ta_record_has_numeric_key(const ta_record *record)
{
    if (record->indices != TA_INDICES_NONE) return true;
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        for (uint32_t i = 0; i < shape->count; ++i)
            if (ta_numeric_key(&shape->keys[i])) return true;
        return false;
    }
    if (record->field_count == TA_RECORD_TABLE) {
        const ta_ordered_table *table = record->table;
        if (table->dense) return table->size != 0;
        for (uint32_t i = 0; i < table->used; ++i)
            if (table->entries[i].key.type && ta_numeric_key(&table->entries[i].key)) return true;
        return false;
    }
    for (uint32_t i = 0; i < record->field_count; ++i)
        if (ta_numeric_key(&ta_record_pairs(record)[i].key)) return true;
    return false;
}

bool ta_record_take_table(ta_record *r, const ta_ordered_table *table, ta_arena *arena)
{
    ta_ordered_table *own = ta_allocate(arena, sizeof *own, _Alignof(ta_ordered_table));
    if (!own) return false;
    *own = *table;
    r->table = own;
    r->field_count = TA_RECORD_TABLE;
    return true;
}

bool ta_record_take_pairs(ta_record *r, ta_map_pairs pairs, ta_arena *arena)
{
    if (pairs.count == TA_INLINE_FIELDS) {
        ta_map_pair *block = ta_allocate(arena, TA_INLINE_FIELDS * sizeof *block, _Alignof(ta_map_pair));
        if (!block) return false;
        block[0] = pairs.items[0];
        block[1] = pairs.items[1];
        r->pairs = block;
    } else if (pairs.count) r->pair = pairs.items[0];
    r->field_count = (uint8_t)pairs.count;
    return true;
}

bool ta_record_store(ta_record *r, const ta_map_pair *pair, ta_store_mode storage)
{
    ta_arena *arena = storage.arena;
    bool define = storage.define;
    if (r->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = r->compact.shape;
        uint32_t i = ta_shape_find(shape, &pair->key);
        if (i < shape->count && (!define || (ta_same_attributes(&shape->keys[i], &pair->key) && ta_tag_kind(pair->value) != TA_ACCESSOR))) {
            *ta_field_address(r, i) = pair->value;
            return true;
        }
        /* A small record leaves its layout for pairs, as it held them before it learned one. */
        uint32_t count = shape->count + (i == shape->count);
        if (count <= TA_INLINE_FIELDS) {
            ta_map_pair pairs[TA_INLINE_FIELDS];
            for (uint32_t k = 0; k < shape->count; ++k) pairs[k] = (ta_map_pair){shape->keys[k], ta_field_value(r, k)};
            pairs[i] = *pair;
            return ta_record_take_pairs(r, (ta_map_pairs){pairs, count}, arena);
        }
        ta_ordered_table table = {.mapped = true};
        for (i = 0; i < shape->count; ++i) {
            ta_map_pair previous = {.key = shape->keys[i], .value = ta_field_value(r, i)};
            if (!ta_map_put(&table, &previous, arena)) return false;
        }
        return ta_map_define(&table, pair, arena) && ta_record_take_table(r, &table, arena);
    }
    if (r->field_count == TA_RECORD_TABLE)
        return define ? ta_map_define(r->table, pair, arena) : ta_map_put(r->table, pair, arena);
    for (uint32_t i = 0; i < r->field_count; ++i) {
        if (!ta_same_property(&ta_record_pairs(r)[i].key, &pair->key)) continue;
        if (define) ta_record_pairs(r)[i].key = pair->key;
        ta_record_pairs(r)[i].value = pair->value;
        return true;
    }
    if (r->field_count == 0) {
        r->pair = *pair;
        r->field_count = 1;
        return true;
    }
    if (r->field_count == 1) {
        /* The second pair moves both to a block of their own. */
        ta_map_pair *pairs = ta_allocate(arena, TA_INLINE_FIELDS * sizeof *pairs, _Alignof(ta_map_pair));
        if (!pairs) return false;
        pairs[0] = r->pair;
        pairs[1] = *pair;
        r->pairs = pairs;
        r->field_count = TA_INLINE_FIELDS;
        return true;
    }
    ta_ordered_table table = {.mapped = true};
    for (uint32_t i = 0; i < TA_INLINE_FIELDS; ++i)
        if (!ta_map_put(&table, &r->pairs[i], arena)) return false;
    return ta_map_put(&table, pair, arena) && ta_record_take_table(r, &table, arena);
}

/* A key a layout holds: an image-backed string of a data property, its attributes with it (a
 * hidden, read-only or permanent one, as Object.defineProperty makes), or a class's private field
 * or brand, a private symbol no reflection lists, so its place among the keys is no order. */
static bool ta_layout_field(const ta_key *key)
{
    if (key->type == TA_STRING) return key->value >= 0 && !key->host_owned && !key->immutable_binding;
    return key->type == TA_SYMBOL && key->private_name && !key->read_only && !key->permanent;
}

const ta_record_shape *ta_shape_step_to(const ta_tinyscript_executor *state, const ta_record_shape *shape, const ta_key *key)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)state;
    (void)shape;
    (void)key;
    return NULL;
#else
    const ta_shape_step *step = &state->hot.shape_steps[ta_layout_cache_index(shape->identity, (int32_t)key->value)];
    if (step->from != shape->identity || step->name != (int32_t)key->value || !ta_layout_field(key)) return NULL;
    const ta_object *held = ta_session_object_at(state, step->to, TA_OBJECT_LAYOUT);
    if (!held || held->value.shape->parent != shape->identity || held->value.shape->count != shape->count + 1) return NULL;
    /* A layout key's value names its string (or private symbol) alone: equal values are one key, and
     * unequal ones only miss the step. */
    const ta_key *last = &held->value.shape->keys[shape->count];
    return last->type == key->type && last->value == key->value && ta_same_attributes(last, key) ? held->value.shape : NULL;
#endif
}

#ifndef TA_DEBUG_CACHE_ORACLE
/* Whether a layout's key is this key, its attributes with it. */
static bool ta_same_layout_key(const ta_key *held, const ta_key *key)
{
    return held->type == key->type && held->value == key->value && ta_same_attributes(held, key);
}
#endif

/* The layout of one key, through the step the empty layout (identity 0) takes on it, which it
 * remembers: a record whose inline pair takes a layout at its second field finds it here. */
static const ta_record_shape *ta_first_shape(ta_tinyscript_executor *state, const ta_key *key)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    return ta_extend_shape(state, NULL, key);
#else
    ta_shape_step *step = &state->hot.shape_steps[ta_layout_cache_index(0, (int32_t)key->value)];
    if (step->from == 0 && step->name == (int32_t)key->value) {
        const ta_object *held = ta_session_object_at(state, step->to, TA_OBJECT_LAYOUT);
        const ta_record_shape *shape = held ? held->value.shape : NULL;
        if (shape && shape->parent == 0 && shape->count == 1 && ta_same_layout_key(&shape->keys[0], key)) return shape;
    }
    const ta_record_shape *shape = ta_extend_shape(state, NULL, key);
    if (shape) *step = (ta_shape_step){0, shape->identity, (int32_t)key->value};
    return shape;
#endif
}

/* The layout of first then second through the two steps remembered for them, or NULL when either
 * is not: a record's promotion from its inline pair, with one layout looked up. */
static const ta_record_shape *ta_remembered_pair_shape(const ta_tinyscript_executor *state, const ta_key *first, const ta_key *second)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)state;
    (void)first;
    (void)second;
    return NULL;
#else
    const ta_shape_step *root = &state->hot.shape_steps[ta_layout_cache_index(0, (int32_t)first->value)];
    if (root->from != 0 || root->name != (int32_t)first->value) return NULL;
    const ta_shape_step *step = &state->hot.shape_steps[ta_layout_cache_index(root->to, (int32_t)second->value)];
    if (step->from != root->to || step->name != (int32_t)second->value) return NULL;
    const ta_object *held = ta_session_object_at(state, step->to, TA_OBJECT_LAYOUT);
    const ta_record_shape *shape = held ? held->value.shape : NULL;
    return shape && shape->parent == root->to && shape->count == 2 && ta_same_layout_key(&shape->keys[0], first) &&
        ta_same_layout_key(&shape->keys[1], second) ? shape : NULL;
#endif
}

/* A record's first field fits its inline pair; it takes a shared layout at its second layout key,
 * so its reads take the shaped path and it needs no block of two pairs. One that holds two pairs
 * (a key no layout holds came first) learns a layout at its third. */
bool ta_put_data_field(ta_tinyscript_executor *state, ta_record *record, const ta_map_pair *pair)
{
    if (__builtin_expect((record->indices | record->nonextensible) != 0, 0)) { /* One test for both. */
        if (ta_typed_indices(record) && ta_numeric_key(&pair->key)) return ta_typedarray_store(state, record, pair);
        if (record->nonextensible && !ta_own_key(record, &pair->key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a property to a non-extensible object");
    }
    const ta_record_shape *shape = NULL, *next = NULL;
    ta_shape_step *step = NULL;
    if (ta_layout_field(&pair->key) && !state->hot.importing_data) {
        if (record->field_count == TA_RECORD_SHAPED) {
            shape = record->compact.shape;
            step = &state->hot.shape_steps[ta_layout_cache_index(shape->identity, (int32_t)pair->key.value)];
            next = ta_shape_step_to(state, shape, &pair->key);
            uint32_t i = next ? shape->count : ta_shape_find(shape, &pair->key);
            if (i < shape->count) {
                *ta_field_address(record, i) = pair->value;
                /* The layout holds the name at slot i: the next write or read of it by that name finds
                 * the slot (ta_cached_field_write, ta_read_field). An add teaches nothing: the layout
                 * it makes is taught by its first overwrite, here. */
                if (pair->key.type == TA_STRING && !ta_typed_indices(record)) {
                    int32_t name = (int32_t)pair->key.value;
                    uint32_t index = ta_layout_cache_index(shape->identity, name);
                    state->layout_fields[index].layout = shape->identity;
                    state->layout_fields[index].name = name;
                    state->layout_fields[index].slot = i;
                    state->layout_fields[index].epoch = state->layout_epoch;
                }
                return true;
            }
        } else if (record->field_count == 1 && ta_layout_field(&record->pair.key) && !ta_same_property(&record->pair.key, &pair->key)) {
            next = ta_remembered_pair_shape(state, &record->pair.key, &pair->key);
            if (next) { /* Both values fit the record's words (TA_SHAPE_INLINE), the inline pair's read first. */
                uint64_t first = record->pair.value;
                record->compact.values[0] = first;
                record->compact.values[1] = pair->value;
                record->compact.overflow = NULL;
                record->compact.shape = next;
                record->field_count = TA_RECORD_SHAPED;
                return true;
            }
            shape = ta_first_shape(state, &record->pair.key);
            if (!shape) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            step = &state->hot.shape_steps[ta_layout_cache_index(shape->identity, (int32_t)pair->key.value)];
            next = ta_shape_step_to(state, shape, &pair->key);
        } else if (record->field_count == TA_INLINE_FIELDS &&
                   ta_layout_field(&ta_record_pairs(record)[0].key) && ta_layout_field(&ta_record_pairs(record)[1].key) &&
                   !ta_own_key(record, &pair->key)) {
            shape = ta_extend_shape(state, NULL, &ta_record_pairs(record)[0].key);
            if (shape) shape = ta_extend_shape(state, shape, &ta_record_pairs(record)[1].key);
            if (!shape) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    if (shape && shape->count < TA_SHAPE_FIELDS) {
        if (!next) {
            next = ta_extend_shape(state, shape, &pair->key);
            if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (step) *step = (ta_shape_step){shape->identity, next->identity, (int32_t)pair->key.value};
        }
        if (record->field_count == 1) {
            /* The inline pair shares the record's words with the values: its value is read first. */
            uint64_t first = record->pair.value;
            record->compact.values[0] = first;
            record->compact.overflow = NULL;
        } else if (record->field_count == TA_INLINE_FIELDS) {
            uint64_t first = ta_record_pairs(record)[0].value, second = ta_record_pairs(record)[1].value;
            record->compact.values[0] = first;
            record->compact.values[1] = second;
        }
        if (shape->count >= TA_SHAPE_INLINE) {
            uint32_t capacity = ta_overflow_capacity(shape->count);
            if (shape->count == TA_SHAPE_INLINE + capacity) {
                uint32_t next_capacity = ta_overflow_capacity(next->count);
                uint64_t *values = ta_allocate(&state->hot.managed, next_capacity * sizeof *values, _Alignof(uint64_t));
                if (!values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (capacity) ta_copy(values, record->compact.overflow, capacity * sizeof *values);
                record->compact.overflow = values;
            }
        }
        *ta_field_address(record, shape->count) = pair->value;
        record->compact.shape = next;
        record->field_count = TA_RECORD_SHAPED;
        return true;
    }
    return ta_record_put(record, pair, &state->hot.managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

ta_binary64 ta_function_proto_ref(void)
{
    return ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE);
}
/* The zero handle denotes an unmaterialized intrinsic prototype during
 * internal walks. Guest-visible results are materialized by ta_parent_of. */
ta_binary64 ta_parent_ref(const ta_tinyscript_executor *state, ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    uint32_t ref = (uint32_t)object.bits;
    const ta_object *proxy = ta_proxy_object(state, object);
    if (proxy) /* Its target's (d-proxy-slice): where a getPrototypeOf trap could run, the caller refuses. */
        return ta_tag_kind(proxy->value.proxy.handler.bits) != TA_NULL ? ta_parent_ref(state, proxy->value.proxy.target) : ta_pack_value(TA_NULL, 0);
    if (ta_callable(object)) {
        const ta_record *record = ta_cached_function_record(state, object);
        if (record) return record->prototype;
        if (kind == TA_FUNCTION && !ta_bound_at(state, object)) { /* A generator's or async function's, without its record yet. */
            ta_binary64 parent = ta_function_kind_parent(state, object);
            if (parent.bits) return parent;
        }
        if (kind == TA_NATIVE && ref < TA_NATIVE_COUNT && ta_constructors[ta_constructor_slots[ref]].error > TA_ERROR_ERROR)
            return ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ERROR);
        if (ta_source_constructor(object)) /* %AsyncFunction% and its kin inherit from Function itself. */
            return ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_FUNCTION);
        if (object.bits != ta_function_proto_ref().bits) return ta_function_proto_ref();
    }
    /* An iterator's or a collection's implicit parent is the program realm's intrinsic, whichever
     * realm runs: one a guest realm makes names its own (ta_realm_iterator, ta_realm_collection). */
    const uint32_t *well_known = state->hot.well_known;
    bool guest = __builtin_expect(state->session.guest_realm != 0, 0);
    if (kind == TA_ITERATOR) {
        const ta_iterator *it = ta_iterator_object(state, ref)->value.iterator;
        if (it->properties) return ta_record_at(state, it->properties)->prototype;
        uint32_t species = TA_WELL_KNOWN_ITERATOR_SPECIES + ta_iterator_family(it);
        uint32_t parent = guest ? ta_program_well_known(state, species) : well_known[species];
        if (parent) return ta_pack_value(TA_RECORD, parent);
        parent = guest ? ta_program_well_known(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE) : well_known[TA_WELL_KNOWN_ITERATOR_PROTOTYPE];
        if (parent) return ta_pack_value(TA_RECORD, parent);
    }
    if (kind == TA_RECORD) return ref ? ta_record_at(state, ref)->prototype : ta_pack_value(TA_NULL, 0);
    if (kind == TA_ARRAY && ref) {
        const ta_array *array = ta_array_at(state, ref);
        return (ta_binary64){.bits = ta_array_parent(state, array)};
    }
    if (ta_side_properties_type(kind)) {
        const uint32_t *properties = ta_side_properties(state, object);
        if (properties && *properties) return ta_record_at(state, *properties)->prototype;
        /* A collection's parent is its constructor's prototype, built with the image heap. */
        for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot) {
            if (ta_constructors[slot].kind != kind) continue;
            uint32_t id = TA_WELL_KNOWN_CONSTRUCTOR + slot;
            uint32_t constructor = guest ? ta_program_well_known(state, id) : well_known[id];
            if (!constructor) continue;
            ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
            uint64_t prototype;
            if (ta_record_own(ta_record_at(state, constructor), &key, &prototype)) return (ta_binary64){.bits = prototype};
        }
    }
    if (kind == TA_NAMESPACE) return ta_pack_value(TA_NULL, 0);
    return ta_pack_value(TA_RECORD, state->hot.root ? state->hot.root->identity : 0);
}

/* A dense array made sparse: a table of its own holds elements 0..count-1, in order, with room
 * for the key that made it sparse, and the array keeps only the table. */
static bool ta_array_spread(ta_array *array, ta_arena *arena)
{
    ta_ordered_table *table = ta_allocate(arena, sizeof *table, _Alignof(ta_ordered_table));
    if (!table) return false;
    *table = (ta_ordered_table){.mapped = true};
    if (array->count) {
        if (!ta_map_prepare_indexed(table, (ta_indexed_table_spec){array->count, 1}, arena)) return false;
        ta_copy(table->values, array->values, (size_t)array->count * sizeof *table->values);
    }
    array->sparse = table;
    array->values = NULL;
    array->count = array->capacity = 0;
    return true;
}

bool ta_array_prepare_indexed(ta_array *array, ta_indexed_table_spec spec, ta_arena *arena)
{
    ta_ordered_table *table = ta_allocate(arena, sizeof *table, _Alignof(ta_ordered_table));
    if (!table || !ta_map_prepare_indexed(table, spec, arena)) return false;
    array->sparse = table;
    array->values = NULL;
    array->count = array->capacity = 0;
    return true;
}

bool ta_array_store(ta_array *array, const ta_map_pair *pair, ta_store_mode storage)
{
    if (!array->sparse) {
        uint32_t index = ta_dense_index(&pair->key, array->count);
        /* A put keeps an element's attributes, and a dense one has none; a definition with any
         * makes the array sparse. */
        bool plain = !storage.define || (!pair->key.hidden && !pair->key.read_only && !pair->key.permanent &&
            ta_tag_kind(pair->value) != TA_ACCESSOR);
        if (index < array->count && plain) {
            array->values[index] = pair->value;
            return true;
        }
        if (index == array->count && plain && index < UINT32_MAX) {
            if (array->count == array->capacity) {
                if (array->capacity > UINT32_MAX / 2) return false;
                uint32_t capacity = array->capacity ? array->capacity * 2 : 8;
                if (capacity > ta_arena_room(storage.arena) / sizeof *array->values) return false;
                uint64_t *values = ta_allocate(storage.arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t));
                if (!values) return false;
                if (array->count) ta_copy(values, array->values, (size_t)array->count * sizeof *values);
                array->values = values;
                array->capacity = capacity;
            }
            array->values[array->count++] = pair->value;
            return true;
        }
        if (!ta_array_spread(array, storage.arena)) return false;
    }
    return storage.define ? ta_map_define(array->sparse, pair, storage.arena) : ta_map_put(array->sparse, pair, storage.arena);
}

int ta_array_delete(ta_array *array, const ta_key *key, ta_arena *arena)
{
    if (!array->sparse) {
        uint32_t index = ta_dense_index(key, array->count);
        if (index >= array->count) return 0;
        if (index == array->count - 1) {
            --array->count;
            return 1;
        }
        if (!ta_array_spread(array, arena)) return -1;
    }
    return ta_map_delete(array->sparse, key, arena);
}

/* Where a lookup writes the value it finds, and the object on the chain that holds it (or NULL). */
typedef struct { uint64_t *value; ta_binary64 *holder; } ta_chain_found;

static bool ta_chain_find(const ta_tinyscript_executor *state, ta_key_query query, ta_chain_found into)
{
    ta_binary64 object = query.receiver;
    const ta_key *key = query.key;
    uint64_t *value = into.value;
    ta_binary64 *holder = into.holder;
    for (; ta_tag_kind(object.bits) != TA_NULL; object = ta_parent_ref(state, object)) {
        bool found = false;
        uint32_t id = (uint32_t)object.bits;
        /* A Proxy's properties are its traps' (d-proxy-slice): no lookup reads them. The receiver itself
         * has none here (its callers run its traps); one met as a parent gives the mark the general path
         * gives to the proxy (ta_proxy_on_chain), and the natives that would meet one refuse. */
        /* A module namespace met as a parent answers by its exports, as a Proxy by its traps. */
        if (ta_proxy_object(state, object) || (ta_tag_kind(object.bits) == TA_NAMESPACE && object.bits != query.receiver.bits)) {
            if (object.bits == query.receiver.bits) return false;
            *value = ta_proxy_on_chain();
            if (holder) *holder = object;
            return true;
        }
        if (ta_tag_kind(object.bits) == TA_ARRAY) {
            if (id) found = ta_array_own(ta_array_at(state, id), key, value);
            else {
                ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
                unsigned native = key->type == TA_SYMBOL && (int32_t)key->bits == TA_WELL_KNOWN_ITERATOR ? TA_NATIVE_ARRAY_VALUES :
                    ta_same_property(key, &constructor) ? TA_NATIVE_GLOBAL_ARRAY : ta_member_function(state, TA_ARRAY, key);
                if (native) { *value = ta_pack_value(TA_NATIVE, native).bits; found = true; }
            }
        } else if (ta_tag_kind(object.bits) == TA_ITERATOR) {
            const ta_iterator *it = ta_iterator_object(state, id)->value.iterator;
            found = it->properties && ta_record_own(ta_record_at(state, it->properties), key, value);
        } else if (ta_callable(object)) {
            const ta_record *storage = ta_cached_function_record(state, object);
            found = storage && ta_record_own(storage, key, value);
        } else if (ta_side_properties_type(ta_tag_kind(object.bits))) {
            const uint32_t *properties = ta_side_properties(state, object);
            found = properties && *properties && ta_record_own(ta_record_at(state, *properties), key, value);
        } else if (id) {
            const ta_record *record = ta_record_at(state, id);
            found = record && ta_record_own(record, key, value);
            /* A typed array answers every numeric key itself (10.4.5), never its chain: an element
             * it holds as a BigInt, or an index it does not hold, is for its [[Get]], [[Set]] or
             * [[HasProperty]], which the general path runs from the mark a Proxy gives. */
            if (!found && record && __builtin_expect(ta_typed_indices(record), 0) && ta_numeric_key(key)) {
                *value = ta_proxy_on_chain();
                found = true;
            }
        } else if (key->type == TA_STRING && ta_equal(key->tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name})) {
            *value = ta_tag_prefix(0);
            found = true;
        } else {
            ta_binary64 word;
            found = ta_inherited_method(state, (ta_property_reference){TA_RECORD, key}, &word);
            if (found) *value = word.bits;
        }
        if (found) { if (holder) *holder = object; return true; }
    }
    return false;
}

bool ta_chain_lookup(const ta_tinyscript_executor *state, ta_key_query query, uint64_t *value)
{
    return ta_chain_find(state, query, (ta_chain_found){value, NULL});
}

bool ta_chain_holder(const ta_tinyscript_executor *state, ta_key_query query, ta_binary64 *holder)
{
    uint64_t value;
    return ta_chain_find(state, query, (ta_chain_found){&value, holder});
}

bool ta_array_lookup(const ta_tinyscript_executor *state, ta_array_key query, uint64_t *value)
{
    const ta_array *array = query.array;
    const ta_key *key = query.key;
    if (ta_array_own(array, key, value)) return true;
    ta_binary64 parent = array->prototype.bits ? array->prototype : ta_pack_value(TA_ARRAY, ta_implicit_array_prototype(state));
    return ta_chain_lookup(state, (ta_key_query){parent, key}, value) || ta_proxy_parent(state, parent, value);
}

uint64_t ta_array_element(const ta_tinyscript_executor *state, const ta_array *array, double index)
{
    /* Consecutive own indices occupy the value vector directly. Only a
     * missing own element needs a property key and prototype traversal. */
    if (!array->sparse && index >= 0 && index < array->count &&
        (uint32_t)index == index) return array->values[(uint32_t)index];
    uint64_t word = ta_tag_prefix(TA_VOID);
    ta_key key = ta_index_key(index);
    ta_array_lookup(state, (ta_array_key){array, &key}, &word);
    return word;
}

bool ta_array_index(const ta_key *key)
{
    return key->type == TA_NUMBER && key->value >= 0 && key->value < UINT32_MAX &&
        (uint32_t)key->value == key->value;
}

bool ta_array_put(ta_tinyscript_executor *state, ta_array *array, const ta_map_pair *pair)
{
    if (array->length_read_only && ta_array_index(&pair->key) && pair->key.value >= array->length)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot extend an array with read-only length");
    if (array->nonextensible && !ta_array_has(array, &pair->key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a property to a non-extensible array");
    const ta_key *stored = ta_array_stored_key(array, &pair->key);
    if (stored && stored->read_only)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only array property");
    if (!ta_array_store(array, pair, (ta_store_mode){&state->hot.managed, false}))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (array->is_prototype) ta_invalidate_fields(state);
    return true;
}

/* ArraySetLength deletes from the highest index down. The highest permanent
 * index determines the final length when a shrink can only partly succeed. */
bool ta_array_resize(ta_array *array, uint32_t requested)
{
    uint32_t length = requested;
    ta_ordered_table *elements = array->sparse;
    if (length < array->length) {
        if (!elements) {
            if (array->count > length) array->count = length;
        } else {
            for (uint32_t i = 0; i < elements->used; ++i) {
                const ta_key *key = &elements->entries[i].key;
                if (key->permanent && ta_array_index(key) && key->value >= length)
                    length = (uint32_t)key->value + 1;
            }
            for (uint32_t i = 0; i < elements->used; ++i) {
                const ta_key *key = &elements->entries[i].key;
                if (ta_array_index(key) && key->value >= length) ta_set_delete(elements, key);
            }
        }
    }
    array->length = length;
    return length == requested;
}

bool ta_array_length_number(double value)
{
    return value >= 0 && value <= UINT32_MAX && (uint32_t)value == value;
}

bool ta_array_set_length(ta_tinyscript_executor *state, ta_array *array, double value)
{
    if (array->length_read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
    if (!ta_array_length_number(value)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (!ta_array_resize(array, (uint32_t)value))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a permanent array element");
    if (array->is_prototype) ta_invalidate_fields(state);
    return ta_push(state, value);
}

void ta_string_key_units(ta_key *key, ta_bytes units)
{
    if (units.length > 4) key->tail = units;
    else {
        key->bits = (uint64_t)units.length << 32;
        for (size_t i = 0; i < units.length; ++i) key->bits |= (uint64_t)units.data[i] << (8 * i);
    }
}

bool ta_make_key(const ta_tinyscript_executor *state, ta_key *key)
{
    uint8_t type = key->type;
    double value = key->value;
    if (type == TA_NUMBER) {
        if (value == 0) key->value = 0;
        else if (value != value) key->value = ta_binary64_nan();
        key->bits = (ta_binary64){.number = key->value}.bits;
        key->hash = ta_key_hash_scalar(TA_NUMBER, key->bits);
        return true;
    }
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return false;
    switch (type) {
        case TA_BOOLEAN:
            if (value != 0 && value != 1) return false;
            key->bits = (uint32_t)value;
            key->hash = ta_key_hash_scalar(TA_BOOLEAN, key->bits);
            return true;
        case TA_NULL: case TA_VOID:
            if (value != 0) return false;
            key->hash = ta_key_hash_scalar(type, 0);
            return true;
        case TA_STRING: {
            if (value < 0 && value >= -(double)state->hot.object_count) {
                uint32_t id = (uint32_t)(-(int32_t)value);
                ta_object *object = state->hot.objects - id;
                if (object->kind != TA_OBJECT_STRING) return false;
                ta_string_prefix *prefix = &object->value.string;
                ta_string_key_units(key, (ta_bytes){ta_string_bytes(object), prefix->length});
                if (!prefix->hash) prefix->hash = ta_key_hash_compute(key);
                key->hash = prefix->hash;
                return true;
            }
            ta_string_view view;
            if (!ta_string_view_at(state, value, &view)) return false;
            ta_string_key_units(key, view.units);
            key->hash = ta_key_hash_compute(key);
            return true;
        }
        case TA_BIGINT: {
            const ta_bigint *integer = ta_bigint_at(state, value);
            if (integer == NULL) return false;
            key->bits = integer->negative;
            key->tail = (ta_bytes){(const uint8_t *)integer->limbs, (size_t)integer->count * sizeof(uint32_t)};
            key->hash = ta_key_hash_compute(key);
            return true;
        }
        case TA_SYMBOL: {
            ta_symbol symbol;
            if (!ta_read_symbol(state, value, &symbol)) return false;
            key->bits = (uint32_t)(int32_t)value;
            key->hash = ta_key_hash_scalar(TA_SYMBOL, key->bits);
            return true;
        }
        case TA_ITERATOR:
            if (!ta_iterator_object(state, value)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_FUNCTION:
            if (!ta_guest_function_value(state, value)) return false;
            key->bits = (uint32_t)(int32_t)value;
            return true;
        case TA_NATIVE:
            if (value <= 0 || value >= (double)TA_NATIVE_COUNT) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_RECORD:
            if (!ta_record_at(state, value)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_NAMESPACE:
            if (!ta_object_at(state, value, TA_OBJECT_NAMESPACE)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_PROXY:
            if (!ta_object_at(state, value, TA_OBJECT_PROXY)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_WEAK_REF:
            if (!ta_object_at(state, value, TA_OBJECT_WEAK_REF)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_ARRAY:
            if (ta_array_at(state, value) == NULL) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP:
            if (ta_table_at(state, value, key->type) == NULL) return false;
            key->bits = (uint32_t)value;
            return true;
        default: return false;
    }
}

/* A native toString returns three contiguous text fragments. Retain the
 * receiver until the enclosing conversion writes the UTF-16 result once. */


ta_key ta_protocol_key(int id)
{
    uint32_t bits = (uint32_t)id;
    return (ta_key){.type = TA_SYMBOL, .bits = bits, .value = id, .hash = ta_key_hash_scalar(TA_SYMBOL, bits)};
}

/* The key of the iterator protocol's return method, which has no fixed field slot. */
ta_key ta_return_key(void)
{
    static const uint8_t units[] = {'r', 0, 'e', 0, 't', 0, 'u', 0, 'r', 0, 'n', 0};
    ta_key key = {.type = TA_STRING, .tail = {units, sizeof units}};
    key.hash = ta_key_hash_compute(&key);
    return key;
}

bool ta_is_native_name(const ta_key *key, unsigned id)
{
    ta_key name = ta_native_key(id);
    return ta_same_property(key, &name);
}

ta_key ta_fixed_attributes(int32_t reference, bool writable, bool configurable)
{
    ta_key key = ta_fixed_key(reference);
    key.read_only = !writable;
    key.permanent = !configurable;
    return key;
}

static ta_record *ta_record_storage(ta_tinyscript_executor *state, const ta_record *proto)
{
    ta_record *obj = ta_allocate(&state->hot.managed, sizeof *obj, _Alignof(ta_record));
    if (!obj) { ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); return NULL; }
    obj->prototype = ta_record_ref(proto);
    if (proto && proto != state->hot.root) ta_mark_prototype(state, obj->prototype);
    obj->indices = TA_INDICES_NONE;
    obj->nonextensible = obj->has_own_accessors = obj->builtin_namespace = obj->is_prototype = false;
    return obj;
}

bool ta_new_record(ta_tinyscript_executor *state, const ta_record *proto, const ta_map_pair *first)
{
    ta_record *obj = ta_record_storage(state, proto);
    if (!obj) return false;
    obj->field_count = first != NULL;
    if (first) ta_record_pairs(obj)[0] = *first;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = obj});
}

bool ta_new_boxed_record(ta_tinyscript_executor *state, const ta_record *proto, ta_binary64 primitive)
{
    bool string = ta_tag_kind(primitive.bits) == TA_STRING;
    ta_boxed_record *box = ta_allocate(&state->hot.managed, string ? sizeof(ta_string_box) : sizeof *box, _Alignof(ta_boxed_record));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_boxed_record){.ordinary.prototype = ta_record_ref(proto), .primitive = primitive};
    if (proto && proto != state->hot.root) ta_mark_prototype(state, box->ordinary.prototype);
    if (string) {
        ta_string_box *wrapper = (ta_string_box *)box;
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(primitive), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        wrapper->units = text.units;
        if (text.units.data == text.single) {
            ta_copy(wrapper->immediate, text.single, text.units.length);
            wrapper->units.data = wrapper->immediate;
        }
        box->ordinary.indices = TA_INDICES_STRING;
        ta_map_pair length = {.key = ta_fixed_key(TA_FIELD_LENGTH), .value = ta_pack_value(TA_NUMBER, (double)(text.units.length / 2)).bits};
        length.key.read_only = true;
        ta_note_read_only_field(state);
        length.key.permanent = true;
        length.key.hidden = true;
        if (!ta_record_put(&box->ordinary, &length, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
        .value.ordinary = {.record = &box->ordinary, .boxed = true}});
}

bool ta_ensure_root(ta_tinyscript_executor *state)
{
    if (state->hot.root) return true;
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *root = ta_new_record_at(state, ta_pop(state));
    ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT).bits};
    constructor.key.hidden = true;
    if (!ta_record_put(root, &constructor, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_map_pair accessor = {.key = {.type = TA_STRING, .value = TA_PROTO_NAME_REFERENCE, .tail = {ta_proto_name, sizeof ta_proto_name}, .hidden = true},
        .value = ta_tag_prefix(0)};
    if (!ta_record_put(root, &accessor, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned id = 1; id <= TA_NATIVE_PROPERTYISENUMERABLE; ++id) {
        ta_map_pair method = {.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id).bits};
        method.key.hidden = true;
        if (!ta_record_put(root, &method, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    static const uint16_t later[] = {TA_NATIVE_PROTO_OBJECT_TOLOCALESTRING, TA_NATIVE_OBJECT_DEFINEGETTER,
        TA_NATIVE_OBJECT_DEFINESETTER, TA_NATIVE_OBJECT_LOOKUPGETTER, TA_NATIVE_OBJECT_LOOKUPSETTER};
    for (unsigned at = 0; at < sizeof later / sizeof later[0]; ++at) {
        ta_map_pair method = {.key = ta_native_key(later[at]), .value = ta_pack_value(TA_NATIVE, later[at]).bits};
        method.key.hidden = true;
        if (!ta_record_put(root, &method, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    root->is_prototype = true;
    state->hot.root = root;
    return true;
}

bool ta_construct_literal(ta_tinyscript_executor *state, unsigned count)
{
    uint32_t base = state->hot.value_count - count - 1;
    uint32_t descriptor = (uint32_t)(int32_t)state->hot.values[base].number;
    if (descriptor >= state->session.module->layout_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_record_shape *shape = state->session.module->literal_layouts[descriptor];
    if (shape->count != count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_ensure_root(state)) return false;
    ta_record *record = ta_record_storage(state, state->hot.root);
    if (!record) return false;
    if (count == 1) { /* One field fits the record's inline pair; more take the literal's layout. */
        record->pair = (ta_map_pair){.key = shape->keys[0], .value = state->hot.values[base + 1].bits};
        record->field_count = 1;
    } else {
        if (count > TA_SHAPE_INLINE) {
            size_t bytes = ta_overflow_capacity(count) * sizeof(uint64_t);
            record->compact.overflow = ta_allocate(&state->hot.managed, bytes, _Alignof(uint64_t));
            if (!record->compact.overflow) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        record->compact.shape = shape;
        for (unsigned i = 0; i < count; ++i) *ta_field_address(record, i) = state->hot.values[base + 1 + i].bits;
        record->field_count = TA_RECORD_SHAPED;
    }
    state->hot.value_count = base;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = record});
}

bool ta_literal_operation(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_OBJECT_ROOT || intrinsic == TA_INTRINSIC_OBJECT_LITERAL || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD) {
        if (!ta_ensure_root(state)) return false;
        if (intrinsic == TA_INTRINSIC_OBJECT_ROOT) return ta_push(state, state->hot.root->identity);
        if (intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD) {
            ta_map_pair pair = {.value = state->hot.values[--state->hot.value_count].bits};
            int32_t name = (int32_t)ta_pop(state);
            if (!ta_property_key(state, ta_pack_value(TA_STRING, name), &pair.key)) return false;
            if (!ta_new_record(state, state->hot.root, &pair)) return false;
            double ref = state->hot.values[state->hot.value_count - 1].number;
            return ta_install_home(state, (ta_binary64){.bits = pair.value}, ta_pack_value(TA_RECORD, ref));
        }
        return ta_new_record(state, state->hot.root, NULL);
    }
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    if (intrinsic == TA_INTRINSIC_PROPERTY_NAME) {
        if (ta_object_type(ta_tag_kind(value.bits))) {
            ta_key key;
            if (!ta_property_key(state, value, &key)) return false;
            value = ta_pack_value(key.type, key.value);
        }
        return ta_push_slot(state, value);
    }
    ta_binary64 name = state->hot.values[--state->hot.value_count];
    double ref = ta_pop(state);
    const ta_record *literal = ta_record_at(state, ref);
    if (!literal) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_OBJECT_LITERAL_PROTO) {
        uint8_t kind = ta_tag_kind(value.bits);
        if ((kind == TA_NULL || ta_object_type(kind)) && !ta_change_parent(state, ta_record_ref(literal), value)) return false;
    } else {
        if (intrinsic == TA_INTRINSIC_OBJECT_DEFINE_NAMED && !ta_name_new_function(state, value, (ta_function_naming){.key = name})) return false;
        ta_map_pair pair = {.value = value.bits};
        if (!ta_property_key(state, name, &pair.key)) return false;
        /* A later data definition replaces a getter-only descriptor with a
         * writable data property; an ordinary assignment would keep its flags. */
        ta_record *record = ta_writable_record(state, literal);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        uint64_t prior;
        if (state->hot.has_guest_accessors && ta_record_own(record, &pair.key, &prior) && ta_tag_kind(prior) == TA_ACCESSOR) {
            if (!ta_record_define(record, &pair, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_put_data_field(state, record, &pair)) return false;
        if (!ta_install_home(state, value, ta_record_ref(record))) return false;
        ta_invalidate_record_fields(state, record);
    }
    return ta_push(state, ref);
}

ta_ordered_table *ta_symbol_registry(ta_tinyscript_executor *state)
{
    if (!state->session.symbols) {
        state->session.symbols = ta_allocate(&state->hot.managed, sizeof *state->session.symbols, _Alignof(ta_ordered_table));
        if (!state->session.symbols) {
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return NULL;
        }
        *state->session.symbols = (ta_ordered_table){.mapped = true};
    }
    return state->session.symbols;
}

/* A native function's [[Extensible]] (d-native-flags-sessions): a session holds a set of the ids it
 * made non-extensible, made at the first, so a session that never closes one pays a handle. */
bool ta_native_extensible(const ta_tinyscript_executor *state, uint32_t native)
{
    if (!state->session.nonextensible_natives) return true;
    const ta_object *set = ta_handle_slot(state, state->session.nonextensible_natives);
    ta_key key = ta_index_key(native);
    uint64_t value;
    return !ta_map_get(set->value.table, &key, &value);
}

bool ta_close_native(ta_tinyscript_executor *state, uint32_t native)
{
    ta_arena *arena = &state->hot.managed;
    if (!state->session.nonextensible_natives) {
        ta_ordered_table *set = ta_allocate(arena, sizeof *set, _Alignof(ta_ordered_table));
        if (!set) return false;
        *set = (ta_ordered_table){.mapped = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = set})) return false;
        state->session.nonextensible_natives = (uint32_t)ta_pop(state);
    }
    ta_map_pair pair = {.key = ta_index_key(native), .value = ta_pack_value(TA_BOOLEAN, 1).bits};
    return ta_map_put(ta_handle_slot(state, state->session.nonextensible_natives)->value.table, &pair, arena);
}

/* The layout of { value, done }, made once and kept until a collection forgets it. */
const ta_record_shape *ta_iterator_result_layout(ta_tinyscript_executor *state)
{
    if (!state->session.iterator_result_layout) {
        ta_key value = ta_fixed_key(TA_FIELD_VALUE), done = ta_fixed_key(TA_FIELD_DONE);
        const ta_record_shape *shape = ta_extend_shape(state, NULL, &value);
        if (shape) shape = ta_extend_shape(state, shape, &done);
        if (!shape) {
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return NULL;
        }
        state->session.iterator_result_layout = shape->identity;
    }
    return ta_handle_slot(state, state->session.iterator_result_layout)->value.shape;
}
