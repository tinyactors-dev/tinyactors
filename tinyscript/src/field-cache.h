/* The property caches both executors read and fill: the register loop (interpreter.c) and the
 * WebAssembly runtime's direct exports (tools/wasm-runtime/runtime.c). One implementation of each
 * lookup, fill and validity test, so the two cannot answer a read differently. The fills live in
 * field-cache.c; the lookups are inline, for the executors' fast paths. */
#ifndef TA_FIELD_CACHE_H
#define TA_FIELD_CACHE_H

#include "runtime.h"

/* array_fields' value for "length": the array's own length, read from the array. */
static const uint64_t TA_ARRAY_LENGTH_MARK = UINT64_MAX;

/* Whether a string reference names a literal of the program or of the built-ins, not a string the
 * heap made, so the same reference always names the same text: the caches key on it. */
static inline bool ta_static_name(int32_t name)
{
    return name >= 0 || name < TA_ERROR_NAME_REFERENCE;
}

/* A name whose value the field cache must not hold, since it changes without a write the cache
 * sees: "length" or "lastIndex" (tail, UTF-16). Its length rules out most names before a compare. */
static inline bool ta_live_name(ta_bytes tail)
{
    static const char length[] = "length", last_index[] = "lastIndex";
    if (tail.length == 2 * (sizeof length - 1)) return ta_equals_ascii(tail, (ta_bytes){(const uint8_t *)length, sizeof length - 1});
    return tail.length == 2 * (sizeof last_index - 1) &&
           ta_equals_ascii(tail, (ta_bytes){(const uint8_t *)last_index, sizeof last_index - 1});
}

/* The epoch of an inherited answer for records of layout (0: a record found to lack the name) whose
 * prototype is parent: the program's when the layout and the chain are every session's. */
static inline uint32_t ta_inherited_epoch(const ta_hot_state *hot, const ta_inherited_read *answer)
{
    return answer->layout == 0 || ta_literal_layout(answer->layout) ? ta_answer_epoch(hot, answer->prototype, answer->value)
                                                                    : hot->field_epoch;
}

/* The inherited cache's set of two ways for a layout, a prototype and a name. */
static inline ta_inherited_read *ta_inherited_set(ta_tinyscript_executor *state, const ta_inherited_read *query)
{
    uint32_t index = ta_layout_cache_index(query->layout ^ query->prototype * UINT32_C(0x9E3779B1), query->name);
    return &state->hot.inherited[index & (TA_INHERITED_CACHE_SIZE - 2u)];
}

/* The answer a set holds for the query's layout, prototype and name, or NULL. */
static inline const ta_inherited_read *ta_inherited_find(const ta_hot_state *hot, const ta_inherited_read *set,
                                                          const ta_inherited_read *query)
{
    for (unsigned way = 0; way < 2; ++way)
        if (set[way].layout == query->layout && set[way].prototype == query->prototype && set[way].name == query->name &&
            ta_cache_epoch_valid(hot, set[way].epoch)) return &set[way];
    return NULL;
}

/* Whether a value of the kind is a Map, a Set, a WeakMap or a WeakSet, a table whose methods its
 * prototype's chain holds. */
static inline bool ta_collection_kind(uint8_t kind)
{
    return kind == TA_MAP || kind == TA_SET || kind == TA_WEAK_MAP || kind == TA_WEAK_SET;
}

/* Whether parent's chain reaches a Proxy or a module namespace (whose traps or exports answer), or
 * is too deep to tell. */
bool ta_chain_reaches_proxy(const ta_tinyscript_executor *state, ta_binary64 parent);

/* A Map's, Set's, WeakMap's or WeakSet's method by name, while it has no own properties, or 0: a
 * native's word is never 0. */
uint64_t ta_collection_cached_method(const ta_tinyscript_executor *state, ta_binary64 receiver, int32_t name);

/* A string's length in code units; false when the reference names no string. */
bool ta_string_length_of(const ta_tinyscript_executor *state, ta_binary64 receiver, double *length);

/* What a named read of a receiver that is not a record found: receiver[name] was result. */
typedef struct { ta_binary64 receiver; int32_t name; ta_binary64 result; } ta_named_answer;

/* Remembers a named read's answer for every receiver of its kind that would read it alike: an
 * array's length or inherited built-in, a native's own or inherited field, a string's inherited
 * built-in, a collection's method. Anything else is not remembered. */
void ta_named_cache_fill(ta_tinyscript_executor *state, const ta_named_answer *answer);

/* The cached answer of read's receiver[name], name a static string, for an array, a native, a
 * string or a collection (ta_named_cache_fill), into read's result; false when there is none and
 * the general read must answer. */
static inline bool ta_named_cache_read(const ta_tinyscript_executor *state, ta_named_answer *read)
{
    ta_binary64 receiver = read->receiver;
    int32_t name = read->name;
    uint64_t *value = &read->result.bits;
    uint8_t kind = ta_tag_kind(receiver.bits);
    const ta_hot_state *hot = ta_hot_view(state);
    bool length = name == TA_FIELD_LENGTH; /* The compiler names "length" by the built-in key. */
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, (double)(uint32_t)receiver.bits);
        if (array == NULL) return false;
        /* An array's length is a data property no definition can replace. */
        if (length) {
            *value = ta_pack_value(TA_NUMBER, (double)array->length).bits;
            return true;
        }
        uint32_t slot = ta_array_cache_index(name);
        if (!ta_cache_epoch_valid(hot, hot->array_fields[slot].epoch) || hot->array_fields[slot].name != name) return false;
        uint64_t cached = hot->array_fields[slot].value;
        if (cached == TA_ARRAY_LENGTH_MARK) {
            *value = ta_pack_value(TA_NUMBER, (double)array->length).bits;
            return true;
        }
        if (array->sparse || array->prototype.bits != 0) return false;
        *value = cached;
        return true;
    }
    if (kind == TA_NATIVE) {
        if (hot->builtins_patched) return false;
        uint32_t id = (uint32_t)receiver.bits;
        uint32_t slot = ((id * UINT32_C(2654435761)) ^ (uint32_t)name) & 63u;
        if (state->native_fields[slot].native != id || state->native_fields[slot].name != name ||
            !ta_native_field_valid(state, state->native_fields[slot].epoch) || state->native_fields[slot].value == 0) return false;
        *value = state->native_fields[slot].value;
        return true;
    }
    if (kind == TA_STRING) {
        if (length) {
            double units;
            if (!ta_string_length_of(state, receiver, &units)) return false;
            *value = ta_pack_value(TA_NUMBER, units).bits;
            return true;
        }
        uint32_t slot = ta_array_cache_index(name);
        if (!ta_cache_epoch_valid(hot, hot->string_fields[slot].epoch) || hot->string_fields[slot].name != name) return false;
        *value = hot->string_fields[slot].value;
        return true;
    }
    if (ta_collection_kind(kind)) {
        uint64_t method = ta_collection_cached_method(state, receiver, name);
        if (method == 0) return false;
        *value = method;
        return true;
    }
    return false;
}

/* A guest function's field, read from its properties record once it has one: the record holds its
 * name, length and prototype from the start (ta_guest_function_record), so its own fields and its
 * chain's answer as a record's do (ta_read_field). False before the record is made, and for an
 * accessor or a Proxy's chain: the general read answers them, with the function as the receiver. */
static inline bool ta_function_field_read(ta_tinyscript_executor *state, ta_named_answer *read)
{
    if (ta_tag_kind(read->receiver.bits) != TA_FUNCTION) return false;
    const ta_record *record = ta_cached_function_record(state, read->receiver);
    if (record == NULL) return false;
    ta_field_read field = {.object = record->identity, .name = read->name};
    if (!ta_read_field(state, &field) || ta_tag_kind(field.value) == TA_ACCESSOR || field.value == ta_proxy_on_chain()) return false;
    read->result.bits = field.value;
    return true;
}

/* An array's own element at an index its dense storage holds, unless it is an accessor; false for a
 * sparse array, a hole past the end or a fractional or negative index, which the chain may answer. */
static inline bool ta_own_element(const ta_array *array, double index, uint64_t *value)
{
    if (array->sparse || !(index >= 0 && index < (double)array->count) || (double)(uint32_t)index != index) return false;
    uint64_t element = array->values[(uint32_t)index];
    if (__builtin_expect(ta_tag_kind(element) == TA_ACCESSOR, 0)) return false;
    *value = element;
    return true;
}

/* The record's own data field at the slot the compiler predicted for name, a shaped record's
 * inline; NULL when the slot holds another key, an accessor or a built-in getter's marker. */
static inline const uint64_t *ta_predicted_slot(const ta_record *record, uint32_t slot, int32_t name)
{
    if (__builtin_expect(record->field_count != TA_RECORD_SHAPED, 0)) return ta_guarded_own_slot(record, slot, name);
    const ta_record_shape *shape = record->compact.shape;
    if (slot >= shape->count || shape->keys[slot].type != TA_STRING || shape->keys[slot].value != name) return NULL;
    const uint64_t *value = slot < TA_SHAPE_INLINE ? &record->compact.values[slot] : &record->compact.overflow[slot - TA_SHAPE_INLINE];
    return ta_tag_kind(*value) != 0 && ta_tag_kind(*value) != TA_ACCESSOR ? value : NULL;
}

/* receiver[key] = value on an array that answers it alone: an own element its dense storage
 * holds, overwritten (a dense array's elements are writable data, none read-only while the session
 * made no read-only index), the element just past the stored ones, or its length by the built-in
 * name and a valid length. False for anything else, and for an array that may be a prototype,
 * whose elements others inherit: the general write decides. */
typedef struct { ta_binary64 receiver, key, value; } ta_element_write;
static inline bool ta_cached_element_write(ta_tinyscript_executor *state, const ta_element_write *store)
{
    if (ta_tag_kind(store->receiver.bits) != TA_ARRAY) return false;
    uint32_t reference = (uint32_t)store->receiver.bits;
    const ta_object *object = ta_session_object_at(state, reference, TA_OBJECT_ARRAY);
    const ta_array *existing = object ? object->value.array : NULL;
    if (existing == NULL || existing->sparse || existing->is_prototype || existing->has_own_accessors) return false;
    uint8_t key_kind = ta_tag_kind(store->key.bits);
    if (key_kind == TA_NUMBER) {
        double index = store->key.number;
        if (!(index >= 0 && index <= (double)existing->count) || (double)(uint32_t)index != index || ta_has_read_only_index(state))
            return false;
        uint32_t position = (uint32_t)index;
        /* The element just past the stored ones (the end, or the first of the holes before a
         * longer length), within the room the array has, of an array the realm's Array.prototype
         * heads the chain of, when that chain is known to hold no index accessor and no Proxy
         * (ta_elements_plain, which a push's walk remembers): no setter runs, and the general
         * write would add it alike. */
        if (position == existing->count &&
            (position >= existing->capacity || existing->prototype.bits != 0 || existing->nonextensible ||
             (position == existing->length && existing->length_read_only) || !ta_elements_plain(state, store->receiver)))
            return false;
        ta_array *array = ta_writable_array(state, existing, reference);
        if (array == NULL) return false;
        array->values[position] = store->value.bits;
        if (position == array->count) {
            ++array->count;
            if (position == array->length) ++array->length;
        }
        return true;
    }
    /* The compiler names "length" by the built-in key; a dense array has no permanent element, so
     * any valid length resizes it. */
    if (key_kind != TA_STRING || (int32_t)(uint32_t)store->key.bits != TA_FIELD_LENGTH || ta_tag_kind(store->value.bits) != TA_NUMBER ||
        existing->length_read_only || !ta_array_length_number(store->value.number)) return false;
    ta_array *array = ta_writable_array(state, existing, reference);
    return array != NULL && ta_array_resize(array, (uint32_t)store->value.number);
}

/* Whether the record is shaped and its layout holds name, a static string; the layout cache then
 * remembers the slot, unless it holds an accessor. */
bool ta_note_layout_slot(ta_tinyscript_executor *state, const ta_record *record, int32_t name);

/* record.name = value where record has name as an own writable data
 * field that the layout cache or its pairs find without a search: written, and the field cache
 * told. False when the general write must decide (a new field, a setter, a read-only key). */
typedef struct { ta_record *record; int32_t name; uint64_t value; } ta_field_store;
static inline bool ta_cached_field_write(ta_tinyscript_executor *state, const ta_field_store *store)
{
    ta_record *record = store->record;
    int32_t name = store->name;
    /* An image's record is every session's: the general write copies it first (ta_writable_record). */
    if (ta_typed_indices(record) || record->builtin_namespace || record->identity > TA_IMAGE_BASE) return false;
    if (record->field_count == TA_RECORD_SHAPED) {
        uint32_t identity = record->compact.shape->identity;
        uint32_t index = ta_layout_cache_index(identity, name);
        if (state->layout_fields[index].layout != identity || state->layout_fields[index].name != name ||
            !ta_layout_entry_valid(state, identity, state->layout_fields[index].epoch)) return false;
        uint32_t slot = state->layout_fields[index].slot;
        const ta_key *key = &record->compact.shape->keys[slot];
        uint64_t *field = slot < TA_SHAPE_INLINE ? &record->compact.values[slot] : &record->compact.overflow[slot - TA_SHAPE_INLINE];
        if (__builtin_expect(key->read_only || key->host_owned || ta_tag_kind(*field) == TA_ACCESSOR, 0)) return false;
        *field = store->value;
    } else if (record->field_count < TA_RECORD_TABLE) {
        /* The pair that holds name, written where it is found: a miss (an add) leaves the loop at once. */
        for (uint32_t k = 0; k < record->field_count; ++k) {
            ta_map_pair *pair = &ta_record_pairs(record)[k];
            if (pair->key.type != TA_STRING || (int32_t)pair->key.value != name) continue;
            if (pair->key.read_only || pair->key.host_owned || ta_tag_kind(pair->value) == TA_ACCESSOR) return false;
            pair->value = store->value;
            ta_invalidate_record_fields(state, record);
            return true;
        }
        return false;
    } else return false;
    ta_invalidate_record_fields(state, record);
    return true;
}

#endif
