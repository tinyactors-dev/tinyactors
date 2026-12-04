/* Built-in iterators: iterator records, advancing array, string, map and set iterators, iterator
 * prototypes. */
#include "runtime.h"

bool ta_string_iter_element(ta_tinyscript_invocation *state)
{
    double index = ta_pop(state);
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text) || !(index >= 0 && index < (double)(text.units.length / 2)) ||
        (uint32_t)index != index) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t cursor = (size_t)index * 2;
    return ta_push(state, (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor));
}

bool ta_iterator_make(ta_tinyscript_invocation *state)
{
    unsigned mode = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 source = state->hot.values[--state->hot.value_count];
    uint8_t kind = ta_tag_kind(source.bits);
    double ref = ta_unpack_scalar(source);
    bool empty = mode == TA_ITER_OPTIONAL && (kind == TA_VOID || kind == TA_NULL);
    if (mode == TA_ITER_OPTIONAL) mode = TA_ITER_DEFAULT;
    if (mode > TA_ITER_ENTRIES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (kind == TA_ITERATOR && mode == TA_ITER_DEFAULT)
        return ta_iterator_object(state, ref) ? ta_push(state, ref) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_collection_type(kind)) {
        ta_ordered_table *table = ta_table_at(state, ref, kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_table_observe(table, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (kind == TA_ARRAY) {
        if (!ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (kind == TA_STRING && mode == TA_ITER_DEFAULT) {
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (!empty) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode == TA_ITER_DEFAULT) mode = kind == TA_MAP ? TA_ITER_ENTRIES : TA_ITER_VALUES;
    ta_iterator *iterator = ta_allocate(&state->hot.managed, sizeof *iterator, _Alignof(ta_iterator));
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *iterator = (ta_iterator){.receiver = ref, .source = kind, .mode = (uint8_t)mode, .done = empty, .current = ta_tag_prefix(TA_VOID)};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = iterator});
}

bool ta_iterator_pair(ta_tinyscript_invocation *state, uint64_t key, uint64_t value)
{
    ta_array *array = ta_allocate(&state->hot.managed, sizeof *array, _Alignof(ta_array));
    uint64_t *elements = ta_allocate(&state->hot.managed, 2 * sizeof *elements, _Alignof(uint64_t));
    if (!array || !elements) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    elements[0] = key;
    elements[1] = value;
    *array = (ta_array){.length = 2,
        .elements = {.mapped = true, .dense = true, .size = 2, .used = 2, .capacity = 2, .values = elements}};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

unsigned ta_iterator_next_id(const ta_iterator *it)
{
    if (it->array_like) return TA_NATIVE_ARRAY_ITERATOR_NEXT;
    return it->source < sizeof ta_iterator_next_ids ? ta_iterator_next_ids[it->source] : 0;
}

bool ta_iterator_advance(ta_tinyscript_invocation *state, ta_iterator *it)
{
    if (it->done) return true;
    uint64_t key = 0, value = 0;
    if (it->array_like) {
        uint64_t length;
        if (!ta_array_like_length(state, ta_pack_value(it->source, it->receiver), &length)) return false;
        if (it->index >= length) it->done = true;
        else {
            key = ta_index_key((double)it->index).bits;
            if (it->mode != TA_ITER_KEYS &&
                !ta_array_like_index(state, ta_pack_value(it->source, it->receiver), it->index, &value)) return false;
            ++it->index;
        }
    } else if (it->source == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, it->receiver);
        if (it->index >= array->length) it->done = true;
        else {
            key = (ta_binary64){.number = (double)it->index}.bits;
            if (it->mode != TA_ITER_KEYS) value = ta_array_element(state, array, (double)it->index);
            ++it->index;
        }
    } else if (it->source == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, it->receiver, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        size_t cursor = (size_t)it->index * 2;
        if (cursor >= text.units.length) it->done = true;
        else {
            double character = (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor);
            value = ta_pack_value(TA_STRING, character).bits;
            it->index = (uint32_t)(cursor / 2);
        }
    } else {
        const ta_ordered_table *table = ta_table_at(state, it->receiver, it->source);
        uint32_t slot = ta_table_advance(table, &it->table);
        if (!slot) it->done = true;
        else {
            if (it->mode != TA_ITER_VALUES || it->source == TA_SET) {
                const ta_key *entry = &table->entries[slot - 1].key;
                key = ta_pack_value(entry->type, entry->value).bits;
            }
            if (it->mode != TA_ITER_KEYS) value = it->source == TA_MAP ? table->values[slot - 1] : key;
        }
    }
    if (it->done) it->current = ta_tag_prefix(TA_VOID);
    else if (it->mode == TA_ITER_ENTRIES) {
        if (!ta_iterator_pair(state, key, value)) return false;
        it->current = ta_pack_value(TA_ARRAY, ta_pop(state)).bits;
    } else it->current = it->mode == TA_ITER_KEYS ? key : value;
    return true;
}

static bool ta_iteration_record(ta_tinyscript_invocation *state, const ta_iterator *it)
{
    if (!state->iterator_result_layout) {
        ta_key value = ta_fixed_key(TA_FIELD_VALUE), done = ta_fixed_key(TA_FIELD_DONE);
        const ta_record_shape *shape = ta_extend_shape(state, NULL, &value);
        if (shape) shape = ta_extend_shape(state, shape, &done);
        if (!shape) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->iterator_result_layout = shape->identity;
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, state->hot.root, NULL)) return false;
    ta_record *record = ta_record_at(state, state->hot.values[state->hot.value_count - 1].number);
    record->field_count = TA_RECORD_SHAPED;
    record->compact.shape = state->hot.objects[-(ptrdiff_t)state->iterator_result_layout].value.shape;
    record->compact.values[0] = it->current;
    record->compact.values[1] = ta_pack_value(TA_BOOLEAN, it->done).bits;
    record->compact.overflow = NULL;
    return true;
}

bool ta_iter_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ITER_MAKE) return ta_iterator_make(state);
    double ref = ta_pop(state);
    if (intrinsic == TA_INTRINSIC_ITER_RESULT_DONE || intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE) {
        /* Old images specialized these reads. The done import returns i32
         * truth, whereas value returns the current tagged property. */
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_key key = ta_fixed_key(intrinsic == TA_INTRINSIC_ITER_RESULT_DONE ? TA_FIELD_DONE : TA_FIELD_VALUE);
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, record, &key, &value.bits);
        if (!ta_push_slot(state, value)) return false;
        return intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE || ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH);
    }
    const ta_object *object = ta_iterator_object(state, ref);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    if (!ta_iterator_advance(state, it)) return false;
    if (intrinsic == TA_INTRINSIC_ITER_STEP) return ta_push_slot(state, (ta_binary64){.bits = it->done ? ta_tag_prefix(0) : it->current});
    return ta_iteration_record(state, it);
}

/* Species prototypes are shared across iterators. Only guest-visible iterator
 * objects need a property record. Internal traversal needs just the cursor. */
unsigned ta_iterator_family(const ta_iterator *it)
{
    if (it->array_like || it->source == TA_ARRAY) return 0;
    if (it->source == TA_MAP) return 1;
    if (it->source == TA_SET) return 2;
    return 3;
}

bool ta_iterator_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver)
{
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(*receiver));
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    if (!it->properties) {
        if (!state->hot.well_known[TA_WELL_KNOWN_ITERATOR_PROTOTYPE]) {
            if (!ta_ensure_root(state) || !ta_new_record(state, state->hot.root, NULL)) return false;
            ta_record *base = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, base, ta_protocol_key(TA_WELL_KNOWN_ITERATOR),
                                 ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ITERATOR_ITERATOR))) return false;
            state->hot.well_known[TA_WELL_KNOWN_ITERATOR_PROTOTYPE] = base->identity;
        }
        unsigned family = ta_iterator_family(it);
        if (!state->hot.well_known[TA_WELL_KNOWN_ITERATOR_SPECIES + family]) {
            static const char *const labels[] = {"Array Iterator", "Map Iterator", "Set Iterator", "String Iterator"};
            if (!ta_new_record(state, ta_record_at(state, state->hot.well_known[TA_WELL_KNOWN_ITERATOR_PROTOTYPE]), NULL)) return false;
            ta_record *species = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, species, ta_fixed_key(TA_FIELD_NEXT),
                                 ta_pack_value(TA_NATIVE, ta_iterator_next_id(it))) ||
                !ta_ascii_value(state, ta_text(labels[family]))) return false;
            ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
            tag.read_only = true;
            if (!ta_hidden_field(state, species, tag, state->hot.values[--state->hot.value_count])) return false;
            state->hot.well_known[TA_WELL_KNOWN_ITERATOR_SPECIES + family] = species->identity;
        }
        if (!ta_new_record(state, ta_record_at(state, state->hot.well_known[TA_WELL_KNOWN_ITERATOR_SPECIES + family]), NULL)) return false;
        it->properties = (uint32_t)ta_pop(state);
    }
    *receiver = ta_pack_value(TA_RECORD, it->properties);
    return true;
}
