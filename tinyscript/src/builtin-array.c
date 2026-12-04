/* Built-in Array: element instructions, array-likes, copying, searching and mutation, species
 * results. */
#include "runtime.h"

/* A bounded lookahead lets a numeric fold consume dense elements directly.
 * A hole or a different value type leaves the cursor for the JS callback. */
bool ta_array_number_span(ta_tinyscript_invocation *state)
{
    ta_binary64 reverse = state->values[--state->value_count];
    ta_binary64 index = state->values[--state->value_count], list = state->values[--state->value_count];
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || ta_tag_kind(index.bits) != TA_NUMBER || ta_tag_kind(reverse.bits) != TA_BOOLEAN)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!array->elements.dense || !(index.number >= 0 && index.number < array->elements.size)) return ta_push(state, 0);
    uint32_t first = (uint32_t)index.number;
    if (first != index.number) return ta_push(state, 0);
    bool backward = ta_unpack_scalar(reverse) != 0;
    uint32_t limit = backward ? first + 1 : array->elements.size - first;
    if (limit > 64) limit = 64;
    uint32_t n = 0;
    while (n < limit && ta_tag_kind(array->elements.values[backward ? first - n : first + n]) == TA_NUMBER) ++n;
    return ta_push(state, n);
}

bool ta_array_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ARRAY_NEW) {
        ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
        if (array == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *array = (ta_array){.elements = {.mapped = true, .dense = true}};
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_IS_ARRAY) {
        ta_binary64 value = state->values[--state->value_count];
        if (ta_tag_kind(value.bits) != TA_ARRAY) return ta_push(state, 0);
        return ta_array_at(state, ta_unpack_scalar(value)) ? ta_push(state, 1) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_UNPACK) {
        ta_binary64 tagged = state->values[--state->value_count];
        double ref = ta_unpack_scalar(tagged);
        if (ta_tag_kind(tagged.bits) != TA_ARRAY || !ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ref);
    }
    ta_map_pair pair = {0};
    double index = 0;
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SINGLE) pair.value = state->values[--state->value_count].bits;
    if (intrinsic == TA_INTRINSIC_ARRAY_READ || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) index = ta_pop(state);
    double ref = ta_pop(state);
    ta_array *array = ta_array_at(state, ref);
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_POP) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        if (array->length) {
            ta_key key = ta_index_key(array->length - 1);
            ta_array_lookup(state, array, &key, &value);
            const ta_key *attributes = ta_stored_key(&array->elements, &key);
            if (attributes && attributes->permanent)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a permanent array element");
            if (ta_map_delete(&array->elements, &key, &state->managed) < 0)
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        if (array->length_read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
        if (array->length) --array->length;
        return ta_push_slot(state, (ta_binary64){.bits = value});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_SINGLE) {
        if (ta_tag_kind(pair.value) == TA_NUMBER) {
            double length = (ta_binary64){.bits = pair.value}.number;
            if (!ta_array_set_length(state, array, length)) return false;
            --state->value_count;
            return ta_push(state, ref);
        }
        intrinsic = TA_INTRINSIC_ARRAY_APPEND;
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_LENGTH) return ta_push(state, array->length);
    if (intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) return ta_array_set_length(state, array, index);
    if (intrinsic == TA_INTRINSIC_ARRAY_HAS) {
        ta_key key = ta_index_key(ta_pop(state));
        return ta_push(state, ta_array_lookup(state, array, &key, &(uint64_t){0}));
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_WRITE) {
        pair.key = ta_index_key(index);
        if (state->has_read_only_fields && !ta_set_has(&array->elements, &pair.key) &&
            ta_readonly_property(state, ta_pack_value(TA_ARRAY, ref), &pair.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only array property");
        if (!ta_array_put(state, array, &pair)) return false;
        if (index >= array->length && index < UINT32_MAX && (uint32_t)index == index)
            array->length = (uint32_t)index + 1;
        return ta_push_slot(state, (ta_binary64){.bits = pair.value});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_READ)
        return ta_push_slot(state, (ta_binary64){.bits = ta_array_element(state, array, index)});
    if (array->length == UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND) {
        pair.key = ta_index_key(array->length);
        if (!ta_array_put(state, array, &pair)) return false;
    }
    ++array->length;
    return ta_push(state, ref);
}

bool ta_generic_array_iterator(ta_tinyscript_invocation *state, ta_binary64 receiver, uint32_t mode)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array iterator requires a receiver");
    if (kind == TA_ARRAY) {
        if (!ta_push_slot(state, receiver) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
    } else {
        /* Borrowed array iterators read the receiver's current length on next,
         * including UTF-16 indices on primitive strings. */
        ta_iterator *it = ta_allocate(&state->managed, sizeof *it, _Alignof(ta_iterator));
        if (!it) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *it = (ta_iterator){.receiver = ta_unpack_scalar(receiver), .source = kind, .mode = (uint8_t)mode,
            .array_like = true, .current = ta_tag_prefix(TA_VOID)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = it})) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
}

bool ta_array_from_arguments(ta_tinyscript_invocation *state, ta_native_arguments args, bool constructor)
{
    uint32_t length = args.count, count = args.count;
    if (constructor && count == 1 && ta_tag_kind(args.values[0].bits) == TA_NUMBER) {
        double n = args.values[0].number;
        if (!(n >= 0 && n <= UINT32_MAX) || (uint32_t)n != n)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        length = (uint32_t)n;
        count = 0;
    }
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *array = (ta_array){.length = length, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count}};
    if (count) {
        array->elements.values = ta_allocate(&state->managed, (size_t)count * sizeof(uint64_t), _Alignof(uint64_t));
        if (!array->elements.values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        for (uint32_t i = 0; i < count; ++i) array->elements.values[i] = args.values[i].bits;
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

bool ta_array_like_length(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t *length)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = array->length;
    } else if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(receiver), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = text.units.length / 2;
    } else if (kind == TA_NATIVE) {
        uint32_t id = (uint32_t)receiver.bits;
        if (!id || id >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = ta_native_methods[id].arity;
    } else {
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : state->root;
        ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
        ta_binary64 field = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, record, &key, &field.bits);
        double n;
        if (!ta_require_number(state, field, &n)) return false;
        *length = !(n > 0) ? 0 : n >= 9007199254740991.0 ? UINT64_C(9007199254740991) : (uint64_t)n;
    }
    return true;
}

/* Read a canonical integer index, including inherited data and UTF-16 code
 * units. The caller has already checked the bounds against ToLength. */
bool ta_array_like_index(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t index, uint64_t *out)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    if (kind == TA_ARRAY) *out = ta_array_element(state, ta_array_at(state, ref), (double)index);
    else if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text) || index >= text.units.length / 2)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        const uint8_t *unit = text.units.data + (size_t)index * 2;
        *out = ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + unit[0] + (uint32_t)unit[1] * 256).bits;
    } else {
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ref) : state->root;
        ta_key key = ta_index_key((double)index);
        *out = ta_tag_prefix(TA_VOID);
        ta_record_lookup(state, record, &key, out);
    }
    return true;
}

/* These methods use Get semantics, including for holes. The replacement
 * supplied to with() completely bypasses the read at that index. */
bool ta_array_copy_or_at(ta_tinyscript_invocation *state, unsigned id,
                                ta_binary64 receiver, ta_native_arguments args)
{
    uint64_t length;
    if (!ta_array_like_length(state, receiver, &length)) return false;
    uint64_t index = 0;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    if (id != TA_NATIVE_ARRAY_TO_REVERSED) {
        double n;
        if (!ta_require_number(state, args.count ? args.values[0] : undef, &n)) return false;
        if (n != n) n = 0;
        if (!length || n >= (double)length || n <= -(double)length - 1) {
            if (id == TA_NATIVE_ARRAY_AT) return ta_push_slot(state, undef);
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Replacement index is out of range");
        }
        index = n <= -1 ? length - (uint64_t)(-n) : n >= 1 ? (uint64_t)n : 0;
        if (id == TA_NATIVE_ARRAY_AT) {
            ta_binary64 item;
            return ta_array_like_index(state, receiver, index, &item.bits) && ta_push_slot(state, item);
        }
    }
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (length > SIZE_MAX / sizeof(uint64_t)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t count = (uint32_t)length;
    *array = (ta_array){.length = count, .elements = {.mapped = true, .dense = true,
        .used = count, .size = count, .capacity = count}};
    if (count) {
        uint64_t *items = ta_allocate(&state->managed, (size_t)count * sizeof *items, _Alignof(uint64_t));
        if (!items) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        array->elements.values = items;
        for (uint32_t i = 0; i < count; ++i) {
            if (id == TA_NATIVE_ARRAY_WITH && i == index) items[i] = args.count > 1 ? args.values[1].bits : undef.bits;
            else if (!ta_array_like_index(state, receiver, id == TA_NATIVE_ARRAY_WITH ? i : count - i - 1, items + i))
                return false;
        }
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

static bool ta_array_search_equal(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right,
                                  bool includes, bool *equal)
{
    uint8_t kind = ta_tag_kind(left.bits);
    if (kind != ta_tag_kind(right.bits)) { *equal = false; return true; }
    if (kind == TA_NUMBER) {
        *equal = left.number == right.number || (includes && left.number != left.number && right.number != right.number);
        return true;
    }
    if (left.bits == right.bits) { *equal = true; return true; }
    if (kind != TA_STRING && kind != TA_BIGINT) { *equal = false; return true; }
    if (!ta_push_slot(state, left) || !ta_push_slot(state, right) || !ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL)) return false;
    *equal = ta_pop(state) != 0;
    return true;
}

/* Data-only objects have no observable reads. Visit sparse storage instead
 * of stepping through up to 2^53 absent positions. A nearer descriptor
 * shadows its prototype even when the stored value is undefined. */
static ta_binary64 ta_data_parent(ta_tinyscript_invocation *state, ta_binary64 owner)
{
    ta_binary64 parent = ta_parent_ref(state, owner);
    while (!(uint32_t)parent.bits && ta_tag_kind(parent.bits) != TA_NULL) parent = ta_parent_ref(state, parent);
    return ta_tag_kind(parent.bits) == TA_NULL ? ta_pack_value(TA_VOID, 0) : parent;
}

static bool ta_shadowed_index(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 owner, const ta_key *key)
{
    while (receiver.bits != owner.bits) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_ARRAY && ta_set_has(&ta_array_at(state, ta_unpack_scalar(receiver))->elements, key)) return true;
        if (kind == TA_RECORD && ta_record_own(ta_record_at(state, ta_unpack_scalar(receiver)), key, &(uint64_t){0})) return true;
        receiver = ta_data_parent(state, receiver);
    }
    return false;
}

bool ta_array_search(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_native_arguments args)
{
    bool reverse = id == TA_NATIVE_ARRAY_LAST_INDEX_OF;
    bool includes = id == TA_NATIVE_ARRAY_INCLUDES;
    ta_binary64 miss = includes ? ta_pack_value(TA_BOOLEAN, 0) : ta_pack_value(TA_NUMBER, -1);
    uint64_t length;
    if (!ta_array_like_length(state, receiver, &length)) return false;
    if (!length) return ta_push_slot(state, miss);
    uint64_t first = 0, end = length;
    if (args.count > 1) {
        double n;
        if (!ta_require_number(state, args.values[1], &n)) return false;
        if (n != n) n = 0;
        /* Clamp before converting so infinities and wide inputs never reach
         * a C integer cast. Negative fractions above -1 start at zero. */
        if (reverse && n <= -(double)length - 1) return ta_push_slot(state, miss);
        uint64_t k = n >= (double)length ? length : n <= -(double)length ? 0 :
            n <= -1 ? length - (uint64_t)(-n) : n >= 1 ? (uint64_t)n : 0;
        if (reverse) end = k < length ? k + 1 : length;
        else first = k;
    }
    if (first == end) return ta_push_slot(state, miss);
    ta_binary64 target = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint64_t present = 0, best = end;
    ta_binary64 owner = receiver;
    while (ta_tag_kind(owner.bits) != TA_VOID) {
        ta_own_source data = {0};
        if (!ta_own_source_for(state, owner, &data)) {
            if (ta_tag_kind(owner.bits) != TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        bool ordered = (data.table && data.table->dense) || ta_tag_kind(owner.bits) == TA_STRING;
        uint64_t low = ordered ? first : 0, high = ordered ? (end < data.slots ? end : data.slots) : (uint64_t)data.named + data.slots;
        for (uint64_t i = low; i < high; ++i) {
            uint64_t cursor = reverse && ordered ? high - 1 - (i - low) : i;
            ta_map_pair item = ta_own_slot(&data, (uint32_t)(ordered ? cursor + data.named : cursor));
            double key = item.key.value;
            if (item.key.type != TA_NUMBER || !(key >= (double)first && key < (double)end) || (double)(uint64_t)key != key) continue;
            if (ta_shadowed_index(state, receiver, owner, &item.key)) continue;
            ++present;
            bool matched;
            if (!ta_array_search_equal(state, target, (ta_binary64){.bits = item.value}, includes, &matched)) return false;
            if (!matched) continue;
            if (includes) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
            if (best == end || (reverse ? key > (double)best : key < (double)best)) best = (uint64_t)key;
            if (best == (reverse ? end - 1 : first) || (ordered && owner.bits == receiver.bits && high == end))
                return ta_push_slot(state, ta_pack_value(TA_NUMBER, (double)best));
        }
        /* Every position in this part of dense storage is an own property. */
        if (ordered && owner.bits == receiver.bits && high == end) break;
        owner = ta_data_parent(state, owner);
    }
    if (includes && ta_tag_kind(target.bits) == TA_VOID && present < end - first)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
    return ta_push_slot(state, best == end ? miss : ta_pack_value(TA_NUMBER, (double)best));
}

/* Array methods are generic. Borrowed calls on an ordinary object use its
 * ToLength and inherited data properties. Only arrays enforce uint32 length. */
bool ta_array_mutate(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                            ta_native_arguments args)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (kind == TA_STRING || kind == TA_FUNCTION || kind == TA_NATIVE)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot change read-only length");
    if (!array && !record && ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);

    const double safe = 9007199254740991.0;
    ta_key length_key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t initial;
    if (!ta_array_like_length(state, receiver, &initial)) return false;
    double length = (double)initial;
    ta_binary64 result = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_ARRAY_APPEND) {
        if (length > safe - args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
        for (uint32_t i = 0; i < args.count; ++i) {
            ta_map_pair item = {.key = ta_index_key(length), .value = args.values[i].bits};
            if (ta_readonly_property(state, receiver, &item.key))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only index");
            if (array) {
                if (!ta_array_put(state, array, &item)) return false;
                if (length < UINT32_MAX) array->length = (uint32_t)length + 1;
            } else if (record) {
                if (!ta_put_data_field(state, record, &item)) return false;
            }
            ++length;
        }
        if (array && array->length_read_only)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
        if (array && length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        result = ta_pack_value(TA_NUMBER, length);
    } else if (array) {
        return ta_push(state, ta_unpack_scalar(receiver)) && ta_array_instruction(state, TA_INTRINSIC_ARRAY_POP);
    } else if (record && length != 0) {
        ta_key key = ta_index_key(--length);
        ta_record_lookup(state, record, &key, &result.bits);
        bool deleted;
        if (!ta_delete_own(state, receiver, &key, &deleted)) return false;
        if (!deleted) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a non-configurable property");
    }
    if (record) {
        if (ta_readonly_property(state, receiver, &length_key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only length");
        ta_map_pair field = {.key = length_key, .value = ta_pack_value(TA_NUMBER, length).bits};
        if (!ta_put_data_field(state, record, &field)) return false;
        ta_invalidate_fields(state);
    }
    return ta_push_slot(state, result);
}

/* The default fast case never runs a getter. Any observable lookup resumes in
 * the guest implementation, in constructor-then-species order. */
bool ta_default_array_species(const ta_tinyscript_invocation *state, ta_binary64 list)
{
    if (ta_tag_kind(list.bits) != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return false;
    if (array->elements.dense && !array->prototype.bits && !state->array_prototype) return true;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    uint64_t value;
    if (!ta_array_lookup(state, array, &constructor, &value) || value == ta_pack_value(TA_VOID, 0).bits) return true;
    if (value != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) return false;
    uint32_t id = state->constructor_properties[TA_CTOR_ARRAY];
    if (!id) return true;
    ta_key species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    ta_accessor_descriptor getter;
    return ta_record_own(ta_record_at(state, id), &species, &value) && ta_accessor_pair(state, value, &getter) &&
           getter.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits;
}

bool ta_define_array_result(ta_tinyscript_invocation *state)
{
    ta_binary64 v = state->values[--state->value_count], k = state->values[--state->value_count];
    ta_binary64 target = state->values[--state->value_count];
    if (ta_tag_kind(k.bits) != TA_NUMBER || k.number < 0 || !ta_object_type(ta_tag_kind(target.bits)))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key key = ta_index_key(k.number);
    ta_array *a = ta_tag_kind(target.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(target)) : NULL;
    if (a && ta_array_index(&key) && (a->elements.dense || !ta_set_has(&a->elements, &key))) {
        if (!ta_array_put(state, a, &(ta_map_pair){.key = key, .value = v.bits})) return false;
        if (k.number >= a->length) a->length = (uint32_t)k.number + 1;
    } else {
        const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
        ta_descriptor_input d = {.fields = (1u << TA_DESC_VALUE) | (1u << TA_DESC_WRITABLE) |
                (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE),
            .values = {[TA_DESC_VALUE] = v, [TA_DESC_WRITABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_ENUMERABLE] = yes}};
        if (!ta_apply_descriptor(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, key, d)) return false;
        --state->value_count;
    }
    return ta_push_slot(state, v);
}
