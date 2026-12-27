/* The fills of the property caches both executors share (field-cache.h). */
#include "field-cache.h"

bool ta_chain_reaches_proxy(const ta_tinyscript_executor *state, ta_binary64 parent)
{
    for (unsigned depth = 0; depth < 16u; ++depth) {
        uint8_t kind = ta_tag_kind(parent.bits);
        if (kind == 0 || kind == TA_NULL) return false;
        if (kind == TA_PROXY || kind == TA_NAMESPACE) return true; /* Its traps or its exports answer. */
        if (kind == TA_RECORD) {
            const ta_record *record = ta_record_at(state, (double)(uint32_t)parent.bits);
            if (!record) return true;
            parent = record->prototype;
        } else if (kind == TA_ARRAY) {
            const ta_array *array = ta_array_at(state, (double)(uint32_t)parent.bits);
            if (!array) return true;
            parent = array->prototype;
            if (parent.bits == 0) {
                if (!state->hot.root) return false;
                parent = state->hot.root->prototype;
            }
        } else {
            return true;
        }
    }
    return true;
}

uint64_t ta_collection_cached_method(const ta_tinyscript_executor *state, ta_binary64 receiver, int32_t name)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    uint32_t slot = ta_collection_cache_index(name, kind);
    if (!ta_cache_epoch_valid(&state->hot, state->hot.collection_fields[slot].epoch) ||
        state->hot.collection_fields[slot].name != name || state->hot.collection_fields[slot].kind != kind) return 0;
    const ta_object *obj = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_TABLE);
    return obj == NULL || obj->value.table->properties ? 0 : state->hot.collection_fields[slot].value;
}

bool ta_string_length_of(const ta_tinyscript_executor *state, ta_binary64 receiver, double *length)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(receiver), &view)) return false;
    *length = (double)(view.units.length / 2u);
    return true;
}

/* A native's field: an own property changes only as the realm's built-ins are patched; an inherited
 * one, from Function.prototype or Object.prototype, also on a prototype write (field_epoch). A
 * method, or a well-known symbol Symbol holds (Symbol.replace, read by every replace). */
static void ta_native_fill(ta_tinyscript_executor *state, const ta_named_answer *answer)
{
    if (state->hot.builtins_patched || !ta_program_literal_ref((double)answer->name) ||
        (ta_tag_kind(answer->result.bits) != TA_NATIVE && ta_tag_kind(answer->result.bits) != TA_SYMBOL)) return;
    uint32_t id = (uint32_t)answer->receiver.bits;
    uint32_t slot = ((id * UINT32_C(2654435761)) ^ (uint32_t)answer->name) & 63u;
    const ta_record *own = ta_cached_function_record(state, answer->receiver);
    ta_key key;
    uint64_t word;
    bool owned = own != NULL && ta_property_key(state, ta_pack_value(TA_STRING, answer->name), &key) &&
        ta_record_own(own, &key, &word) && word == answer->result.bits;
    state->native_fields[slot].native = id;
    state->native_fields[slot].name = answer->name;
    state->native_fields[slot].epoch = owned ? 0 : state->hot.field_epoch;
    state->native_fields[slot].value = answer->result.bits;
}

/* What a lookup of a chain found as a raw word (found, raw), against the value a read answered: the
 * same data property, or no such key (the value undefined) while no Proxy could answer it instead;
 * so no getter ran for the answer and the chain answers it again until a prototype is written. */
typedef struct { bool found; uint64_t raw, value; } ta_chain_answer;

static bool ta_chain_answered(const ta_tinyscript_executor *state, const ta_chain_answer *answer)
{
    if (answer->found) return answer->raw == answer->value;
    return answer->value == ta_tag_prefix(TA_VOID) && !state->hot.has_proxies;
}

/* An array's length, every session's answer; or what a plain dense array inherits, kept while its
 * chain holds it as a data property, or holds no such key, past no proxy: a dense array has no own
 * name (one makes it sparse). An index name ("0") is the array's own element, never an answer for
 * another array. */
static void ta_array_fill(ta_tinyscript_executor *state, const ta_named_answer *answer)
{
    const ta_array *array = ta_array_at(state, (double)(uint32_t)answer->receiver.bits);
    ta_key key;
    if (array == NULL || !ta_property_key(state, ta_pack_value(TA_STRING, answer->name), &key) || key.type != TA_STRING) return;
    uint32_t slot = ta_array_cache_index(answer->name);
    ta_string_view view;
    if (ta_string_view_at(state, (double)answer->name, &view) && ta_equals_ascii(view.units, ta_text("length"))) {
        state->hot.array_fields[slot].epoch = state->hot.shared_epoch;
        state->hot.array_fields[slot].name = answer->name;
        state->hot.array_fields[slot].value = TA_ARRAY_LENGTH_MARK;
        return;
    }
    if (array->sparse || array->prototype.bits != 0 || ta_tag_kind(answer->result.bits) == 0) return;
    uint32_t array_proto = ta_implicit_array_prototype(state);
    if (array_proto != 0 && ta_chain_reaches_proxy(state, ta_pack_value(TA_ARRAY, (double)array_proto))) return;
    if (state->hot.root != NULL && ta_chain_reaches_proxy(state, state->hot.root->prototype)) return;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    bool found = ta_array_lookup(state, (ta_array_key){array, &key}, &raw);
    if (!ta_chain_answered(state, &(ta_chain_answer){found, raw, answer->result.bits})) return;
    state->hot.array_fields[slot].epoch = ta_answer_epoch(&state->hot, array_proto, answer->result.bits);
    state->hot.array_fields[slot].name = answer->name;
    state->hot.array_fields[slot].value = answer->result.bits;
}

/* A string's own properties are its indices and length: any other name's answer came from
 * String.prototype's chain, kept when that chain holds it as a data property, or holds no such key,
 * past no proxy. */
static void ta_string_fill(ta_tinyscript_executor *state, const ta_named_answer *answer)
{
    if (ta_tag_kind(answer->result.bits) == 0) return;
    uint32_t string_proto = state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE];
    if (string_proto == 0 || ta_chain_reaches_proxy(state, ta_pack_value(TA_RECORD, (double)string_proto))) return;
    ta_key key;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, answer->name), &key) || key.type != TA_STRING || ta_live_name(key.tail)) return;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    bool found = ta_chain_lookup(state, (ta_key_query){ta_pack_value(TA_RECORD, (double)string_proto), &key}, &raw);
    if (!ta_chain_answered(state, &(ta_chain_answer){found, raw, answer->result.bits})) return;
    uint32_t slot = ta_array_cache_index(answer->name);
    state->hot.string_fields[slot].epoch = ta_answer_epoch(&state->hot, string_proto, answer->result.bits);
    state->hot.string_fields[slot].name = answer->name;
    state->hot.string_fields[slot].value = answer->result.bits;
}

/* A collection without own properties reads its prototype's chain, then its kind's intrinsic
 * method: kept when the chain holds the native as a data property, or nothing, past no proxy. Its
 * prototype is marked one, so a write there moves field_epoch. */
static void ta_collection_fill(ta_tinyscript_executor *state, const ta_named_answer *answer)
{
    uint8_t kind = ta_tag_kind(answer->receiver.bits);
    if (ta_tag_kind(answer->result.bits) != TA_NATIVE) return;
    const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(answer->receiver), kind);
    if (table == NULL || table->properties) return;
    ta_binary64 parent = ta_parent_ref(state, answer->receiver);
    if (ta_tag_kind(parent.bits) != TA_RECORD || ta_chain_reaches_proxy(state, parent)) return;
    ta_key key;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (!ta_property_key(state, ta_pack_value(TA_STRING, answer->name), &key) ||
        (ta_chain_lookup(state, (ta_key_query){parent, &key}, &raw) && raw != answer->result.bits)) return;
    ta_mark_prototype(state, parent);
    uint32_t slot = ta_collection_cache_index(answer->name, kind);
    /* Without own properties its prototype is its kind's intrinsic one (ta_parent_ref). */
    state->hot.collection_fields[slot].epoch = ta_answer_epoch(&state->hot, (uint32_t)parent.bits, answer->result.bits);
    state->hot.collection_fields[slot].name = answer->name;
    state->hot.collection_fields[slot].kind = kind;
    state->hot.collection_fields[slot].value = answer->result.bits;
}

void ta_named_cache_fill(ta_tinyscript_executor *state, const ta_named_answer *answer)
{
    if (!ta_static_name(answer->name)) return;
    uint8_t kind = ta_tag_kind(answer->receiver.bits);
    if (kind == TA_NATIVE) ta_native_fill(state, answer);
    else if (kind == TA_ARRAY) ta_array_fill(state, answer);
    else if (kind == TA_STRING) ta_string_fill(state, answer);
    else if (ta_collection_kind(kind)) ta_collection_fill(state, answer);
}

bool ta_note_layout_slot(ta_tinyscript_executor *state, const ta_record *record, int32_t name)
{
    if (!ta_static_name(name) || record->field_count != TA_RECORD_SHAPED || ta_typed_indices(record)) return false;
    ta_key key;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, name), &key)) return false;
    const ta_record_shape *shape = record->compact.shape;
    uint32_t slot = ta_shape_find(shape, &key);
    if (slot >= shape->count) return false;
    if (ta_tag_kind(ta_field_value(record, slot)) == TA_ACCESSOR) return true;
    uint32_t index = ta_layout_cache_index(shape->identity, name);
    state->layout_fields[index].layout = shape->identity;
    state->layout_fields[index].name = name;
    state->layout_fields[index].slot = slot;
    state->layout_fields[index].epoch = state->layout_epoch;
    return true;
}
