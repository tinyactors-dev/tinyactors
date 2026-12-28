/* Built-in Array: element instructions, array-likes, copying, searching and mutation, species
 * results. */
#include "builtin.h"

/* A bounded lookahead lets a numeric fold consume dense elements directly.
 * A hole or a different value type leaves the cursor for the JS callback. */
bool ta_array_number_span(ta_tinyscript_executor *state)
{
    ta_binary64 reverse = ta_pop_slot(state);
    ta_binary64 index = ta_pop_slot(state), list = ta_pop_slot(state);
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || ta_tag_kind(index.bits) != TA_NUMBER || ta_tag_kind(reverse.bits) != TA_BOOLEAN)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (array->sparse || !(index.number >= 0 && index.number < array->count)) return ta_push(state, 0);
    uint32_t first = (uint32_t)index.number;
    if (first != index.number) return ta_push(state, 0);
    bool backward = ta_unpack_scalar(reverse) != 0;
    uint32_t limit = backward ? first + 1 : array->count - first;
    if (limit > 64) limit = 64;
    uint32_t n = 0;
    while (n < limit && ta_tag_kind(ta_array_slots(array)[backward ? first - n : first + n]) == TA_NUMBER) ++n;
    return ta_push(state, n);
}

/* Whether an array has an own numeric property: its dense elements, or a sparse table's indices. */
static bool ta_array_has_numeric_key(const ta_array *array)
{
    if (!array->sparse) return array->count != 0;
    const ta_ordered_table *table = array->sparse;
    if (table->dense) return table->size != 0;
    for (uint32_t i = 0; i < table->used; ++i)
        if (table->entries[i].key.type && ta_numeric_key(&table->entries[i].key)) return true;
    return false;
}

/* Whether the running realm's array iteration and native push are pristine, without running guest
 * code, allocating the candidate array or iterator, or performing an observable lookup. The
 * intrinsic Array.prototype, %IteratorPrototype% and %ArrayIteratorPrototype% must still be the
 * realm's own objects over Object.prototype, with no own numeric properties (indexed getters,
 * setters or data), no own return on the iterator chain, and the native @@iterator, next and push
 * data values. A prototype not materialized is pristine: its future creation is intrinsic. This is
 * a snapshot of the realm only; callers prove the candidate is a fresh private dense array with
 * implicit prototype and no own hooks, and reject user effects before the last dependent operation. */
static bool ta_array_pristine_uncached(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    const ta_record *root = hot->root;
    uint32_t array_handle = ta_well_known_id(state, TA_WELL_KNOWN_ARRAY_PROTOTYPE);
    uint32_t base_handle = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE);
    uint32_t array_iterator_handle = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!root) return !array_handle && !base_handle && !array_iterator_handle && !hot->program_array_prototype;
    if (root->prototype.bits != ta_record_ref(NULL).bits || ta_record_has_numeric_key(root)) return false;
    ta_key return_key = ta_return_key();
    uint64_t raw = 0;
    if (ta_record_own(root, &return_key, &raw)) return false;
    if (!array_handle && hot->program_array_prototype) return false;
    if (array_handle) {
        const ta_array *array_prototype = ta_array_at(state, array_handle);
        if (!array_prototype || array_prototype->prototype.bits != ta_record_ref(root).bits ||
            ta_array_has_numeric_key(array_prototype)) return false;
        ta_key iterator_key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
        ta_key push_key = ta_native_key(TA_NATIVE_ARRAY_APPEND);
        if (!ta_array_own(array_prototype, &iterator_key, &raw) ||
            raw != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits ||
            !ta_array_own(array_prototype, &push_key, &raw) ||
            raw != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_APPEND).bits) return false;
    }
    const ta_record *base = NULL;
    if (base_handle) {
        base = ta_record_at(state, base_handle);
        if (!base || base->prototype.bits != ta_record_ref(root).bits ||
            base->indices != TA_INDICES_NONE || ta_record_own(base, &return_key, &raw)) return false;
    }
    if (array_iterator_handle) {
        const ta_record *array_iterator = ta_record_at(state, array_iterator_handle);
        if (!base || !array_iterator || array_iterator->prototype.bits != ta_record_ref(base).bits) return false;
        ta_array_iterator_facts facts;
        ta_array_iterator_facts_get(state, &facts);
        if (!facts.next || facts.returning || facts.keyed) return false;
    }
    return true;
}

/* The objects the array_pristine snapshot reads. */
typedef struct { const ta_record *root; uint32_t array, base, species; } ta_array_pristine_objects;

/* Whether every object the snapshot reads may be remembered: the image's copy on a write, and a
 * session record or array must be marked a prototype so a write to it moves field_epoch. */
static bool ta_array_pristine_cacheable(ta_tinyscript_executor *state, const ta_array_pristine_objects *objects)
{
    const ta_record *root = objects->root;
    if (root && !ta_image_handle(root->identity) && !root->is_prototype) return false;
    if (objects->array && !ta_image_handle(objects->array)) {
        const ta_array *prototype = ta_array_at(state, objects->array);
        if (!prototype || !prototype->is_prototype) return false;
    }
    if (objects->base && !ta_image_handle(objects->base)) {
        const ta_record *prototype = ta_record_at(state, objects->base);
        if (!prototype || !prototype->is_prototype) return false;
    }
    if (objects->species && !ta_image_handle(objects->species)) {
        const ta_record *prototype = ta_record_at(state, objects->species);
        if (!prototype || !prototype->is_prototype) return false;
    }
    return true;
}

static bool ta_array_pristine(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    const ta_record *root = hot->root;
    uint32_t root_id = root ? root->identity : 0;
    uint32_t array_handle = ta_well_known_id(state, TA_WELL_KNOWN_ARRAY_PROTOTYPE);
    uint32_t base_handle = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE);
    uint32_t array_iterator_handle = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    uint32_t program_array = hot->program_array_prototype;
    if (hot->array_pristine.root == root_id && hot->array_pristine.array == array_handle &&
        hot->array_pristine.base == base_handle && hot->array_pristine.species == array_iterator_handle &&
        hot->array_pristine.program_array == program_array && ta_cache_epoch_valid(hot, hot->array_pristine.epoch))
        return hot->array_pristine.pristine;
    bool pristine = ta_array_pristine_uncached(state);
    if (ta_array_pristine_cacheable(state, &(ta_array_pristine_objects){root, array_handle, base_handle, array_iterator_handle})) {
        bool shared = (!root || ta_image_handle(root->identity)) && (!array_handle || ta_image_handle(array_handle)) &&
            (!base_handle || ta_image_handle(base_handle)) && (!array_iterator_handle || ta_image_handle(array_iterator_handle));
        hot->array_pristine.root = root_id;
        hot->array_pristine.array = array_handle;
        hot->array_pristine.base = base_handle;
        hot->array_pristine.species = array_iterator_handle;
        hot->array_pristine.program_array = program_array;
        hot->array_pristine.epoch = shared ? hot->shared_epoch : hot->field_epoch;
        hot->array_pristine.pristine = pristine;
    }
    return pristine;
}

bool ta_array_instruction(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ARRAY_PRISTINE) return ta_push(state, ta_array_pristine(state) ? 1 : 0);
    if (intrinsic == TA_INTRINSIC_ARRAY_NEW) {
        ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
        if (array == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *array = (ta_array){0};
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_IS_ARRAY) {
        ta_binary64 value = ta_pop_slot(state);
        if (ta_tag_kind(value.bits) != TA_ARRAY) return ta_push(state, 0);
        return ta_array_at(state, ta_unpack_scalar(value)) ? ta_push(state, 1) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_UNPACK) {
        ta_binary64 tagged = ta_pop_slot(state);
        double ref = ta_unpack_scalar(tagged);
        if (ta_tag_kind(tagged.bits) != TA_ARRAY || !ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ref);
    }
    ta_map_pair pair = {0};
    double index = 0;
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SINGLE) pair.value = ta_pop_slot(state).bits;
    if (intrinsic == TA_INTRINSIC_ARRAY_READ || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) index = ta_pop(state);
    double ref = ta_pop(state);
    const ta_array *array = ta_array_at(state, ref);
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_LENGTH) return ta_push(state, array->length);
    if (intrinsic == TA_INTRINSIC_ARRAY_READ)
        return ta_push_slot(state, (ta_binary64){.bits = ta_array_element(state, array, index)});
    if (intrinsic == TA_INTRINSIC_ARRAY_HAS) {
        ta_key key = ta_index_key(ta_pop(state));
        return ta_push(state, ta_array_lookup(state, (ta_array_key){array, &key}, &(uint64_t){0}));
    }
    ta_array *writable = ta_writable_array(state, array, ref);
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (intrinsic == TA_INTRINSIC_ARRAY_POP) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        if (writable->length) {
            ta_key key = ta_index_key(writable->length - 1);
            ta_array_lookup(state, (ta_array_key){writable, &key}, &value);
            const ta_key *attributes = ta_array_stored_key(writable, &key);
            if (attributes && attributes->permanent)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a permanent array element");
            if (ta_array_delete(writable, &key, ta_heap_arena(state)) < 0)
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        if (writable->length_read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
        if (writable->length) --writable->length;
        if (writable->is_prototype) ta_invalidate_fields(state);
        return ta_push_slot(state, (ta_binary64){.bits = value});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_SINGLE) {
        if (ta_tag_kind(pair.value) == TA_NUMBER) {
            double length = (ta_binary64){.bits = pair.value}.number;
            if (!ta_array_set_length(state, writable, length)) return false;
            ta_drop(state, 1);
            return ta_push(state, ref);
        }
        intrinsic = TA_INTRINSIC_ARRAY_APPEND;
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) return ta_array_set_length(state, writable, index);
    if (intrinsic == TA_INTRINSIC_ARRAY_WRITE) {
        pair.key = ta_index_key(index);
        if (ta_has_read_only_index(state) && !ta_array_has(writable, &pair.key) &&
            ta_readonly_property(state, ta_pack_value(TA_ARRAY, ref), &pair.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only array property");
        if (!ta_array_put(state, writable, &pair)) return false;
        if (index >= writable->length && index < UINT32_MAX && (uint32_t)index == index)
            writable->length = (uint32_t)index + 1;
        return ta_push_slot(state, (ta_binary64){.bits = pair.value});
    }
    if (writable->length == UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND) {
        pair.key = ta_index_key(writable->length);
        if (!ta_array_put(state, writable, &pair)) return false;
    }
    ++writable->length;
    return ta_push(state, ref);
}

bool ta_generic_array_iterator(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t mode)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array iterator requires a receiver");
    if (kind == TA_ARRAY) {
        if (!ta_push_slot(state, receiver) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
    } else {
        /* Borrowed array iterators read the receiver's current length on next,
         * including UTF-16 indices on primitive strings. */
        ta_iterator *it = ta_allocate(ta_heap_arena(state), sizeof *it, _Alignof(ta_iterator));
        if (!it) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *it = (ta_iterator){.receiver = ta_unpack_scalar(receiver), .source = kind, .mode = (uint8_t)mode,
            .array_like = true, .current = ta_tag_prefix(TA_VOID)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = it}) || !ta_realm_iterator(state)) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
}

bool ta_array_from_arguments(ta_tinyscript_executor *state, ta_native_arguments args, bool constructor)
{
    uint32_t length = args.count, count = args.count;
    if (constructor && count == 1 && ta_tag_kind(args.values[0].bits) == TA_NUMBER) {
        double n = args.values[0].number;
        if (!(n >= 0 && n <= UINT32_MAX) || (uint32_t)n != n)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        length = (uint32_t)n;
        count = 0;
    }
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *array = (ta_array){.length = length, .count = count, .capacity = count};
    if (count) {
        array->values = ta_allocate(ta_heap_arena(state), (size_t)count * sizeof(uint64_t), _Alignof(uint64_t));
        if (!array->values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        for (uint32_t i = 0; i < count; ++i) ta_array_slots(array)[i] = args.values[i].bits;
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* ToLength of the "length" property read->raw holds on read->receiver's chain: a getter runs
 * (a retry replays its answer). */
static bool ta_length_field(ta_tinyscript_executor *state, ta_getter_read read, uint64_t *length)
{
    ta_binary64 field = {.bits = read.raw};
    read.reason = "a built-in reading a length getter";
    if (ta_tag_kind(field.bits) == TA_ACCESSOR && !ta_replay_getter(state, &read, &field)) return false;
    double n;
    if (!ta_require_number(state, field, &n)) return false;
    *length = !(n > 0) ? 0 : n >= 9007199254740991.0 ? UINT64_C(9007199254740991) : (uint64_t)n;
    return true;
}

bool ta_array_like_length(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *length)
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
        *length = ta_native_method_at(id)->arity;
    } else {
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : ta_object_prototype(state);
        if (record && ta_typed_indices(record)) { /* A typed array: its length, as TypedArrayLength reads it. */
            const ta_byte_box *box = (const ta_byte_box *)record;
            *length = box->bytes.length / ta_element_size(box->type);
            return true;
        }
        ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
        ta_binary64 field = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, (ta_record_key){record, &key}, &field.bits);
        return ta_length_field(state, (ta_getter_read){field.bits, receiver, NULL}, length);
    }
    return true;
}

/* LengthOfArrayLike for a restartable method that reads it once: a retry after a guest conversion
 * of an argument gets the length read first (d-native-coercion-replay). */
static bool ta_kept_length(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *length)
{
    const ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_accessor_descriptor pair;
    /* Get(O, "length") on a typed array: TypedArrayLength unless a "length" of its own or of its
     * chain shadows %TypedArray%.prototype.length. */
    if (record && ta_typed_indices(record) && ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw) &&
        !(ta_tag_kind(raw) == TA_ACCESSOR && ta_accessor_pair(state, raw, &pair) &&
          pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_LENGTH).bits)) {
        if (!ta_length_field(state, (ta_getter_read){raw, receiver, NULL}, length)) return false;
    } else if (!ta_array_like_length(state, receiver, length)) return false;
    double kept = (double)*length;
    if (!ta_replay_snapshot(state, &kept)) return false;
    *length = (uint64_t)kept;
    return true;
}

/* ToObject of a receiver: a Boolean, Number, BigInt or Symbol boxes, so its length and indices
 * come from its wrapper's chain. A string stays primitive: its code units are its indices. */
static bool ta_boxed_receiver(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    uint8_t kind = ta_tag_kind(receiver->bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (ta_object_type(kind) || kind == TA_STRING) return true;
    if (!ta_box_object(state, *receiver, TA_BOX_TO_OBJECT)) return false;
    *receiver = ta_pop_slot(state);
    return true;
}

/* Returns the receiver a method changed in place, as the object ToObject made of it. */
static bool ta_push_receiver(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) == TA_STRING) return ta_box_object(state, receiver, TA_BOX_TO_OBJECT);
    return ta_push_slot(state, receiver);
}

/* Read a canonical integer index, including inherited data and UTF-16 code
 * units. The caller has already checked the bounds against ToLength. */
bool ta_array_like_index(ta_tinyscript_executor *state, ta_index_read read, uint64_t *out)
{
    ta_binary64 receiver = read.receiver;
    uint64_t index = read.index;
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
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ref) : ta_object_prototype(state);
        ta_key key = ta_index_key((double)index);
        *out = ta_tag_prefix(TA_VOID);
        if (record && ta_typed_indices(record)) { /* A typed array's element, never its chain's (10.4.5.4). */
            if (!ta_typed_get(state, (ta_typed_element){record, &key}, out)) return false;
        } else ta_record_lookup(state, (ta_record_key){record, &key}, out);
    }
    if (!read.getter && ta_tag_kind(*out) == TA_ACCESSOR) return ta_unsupported(state, "a built-in reading an index getter");
    return true;
}

/* These methods use Get semantics, including for holes. The replacement
 * supplied to with() completely bypasses the read at that index. */
bool ta_array_copy_or_at(ta_tinyscript_executor *state, const ta_array_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    uint64_t length;
    if (!ta_boxed_receiver(state, &receiver) || !ta_kept_length(state, receiver, &length)) return false;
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
            return ta_array_like_index(state, (ta_index_read){.receiver = receiver, .index = index}, &item.bits) && ta_push_slot(state, item);
        }
    }
    ta_replay_close(state); /* Each element is read in turn: a retry would read the earlier ones again. */
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (length > SIZE_MAX / sizeof(uint64_t)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t count = (uint32_t)length;
    *array = (ta_array){.length = count, .count = count, .capacity = count};
    if (count) {
        uint64_t *items = ta_allocate(ta_heap_arena(state), (size_t)count * sizeof *items, _Alignof(uint64_t));
        if (!items) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        array->values = items;
        for (uint32_t i = 0; i < count; ++i) {
            if (id == TA_NATIVE_ARRAY_WITH && i == index) items[i] = args.count > 1 ? args.values[1].bits : undef.bits;
            else if (!ta_array_like_index(state, (ta_index_read){.receiver = receiver, .index = id == TA_NATIVE_ARRAY_WITH ? i : count - i - 1}, items + i))
                return false;
        }
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

bool ta_array_search_equal(ta_tinyscript_executor *state, ta_search_match *match)
{
    ta_binary64 left = match->target, right = match->element;
    bool includes = match->includes, *equal = &match->equal;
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
static ta_binary64 ta_data_parent(ta_tinyscript_executor *state, ta_binary64 owner)
{
    ta_binary64 parent = ta_parent_ref(state, owner);
    while (!(uint32_t)parent.bits && ta_tag_kind(parent.bits) != TA_NULL) parent = ta_parent_ref(state, parent);
    return ta_tag_kind(parent.bits) == TA_NULL ? ta_pack_value(TA_VOID, 0) : parent;
}

/* A walk up a receiver's prototype chain, up to (not including) owner. */
typedef struct { ta_binary64 receiver, owner; } ta_chain_walk;

static bool ta_shadowed_index(ta_tinyscript_executor *state, ta_chain_walk walk, const ta_key *key)
{
    ta_binary64 receiver = walk.receiver, owner = walk.owner;
    while (receiver.bits != owner.bits) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_ARRAY && ta_array_has(ta_array_at(state, ta_unpack_scalar(receiver)), key)) return true;
        if (kind == TA_RECORD && ta_own_key(ta_record_at(state, ta_unpack_scalar(receiver)), key)) return true;
        receiver = ta_data_parent(state, receiver);
    }
    return false;
}

static bool ta_array_search(ta_tinyscript_executor *state, const ta_array_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    bool reverse = id == TA_NATIVE_ARRAY_LAST_INDEX_OF;
    bool includes = id == TA_NATIVE_ARRAY_INCLUDES;
    ta_binary64 miss = includes ? ta_pack_value(TA_BOOLEAN, 0) : ta_pack_value(TA_NUMBER, -1);
    uint64_t length;
    if (!ta_boxed_receiver(state, &receiver) || !ta_kept_length(state, receiver, &length)) return false;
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
    ta_replay_close(state); /* The elements are read in turn: a retry would read the earlier ones again. */
    if (first == end) return ta_push_slot(state, miss);
    ta_binary64 target = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint64_t present = 0, best = end;
    ta_binary64 owner = receiver;
    while (ta_tag_kind(owner.bits) != TA_VOID) {
        ta_own_source data = {0};
        if (!ta_own_source_for(state, owner, &data)) {
            if (ta_tag_kind(owner.bits) != TA_FUNCTION) return ta_own_source_refused(state, owner, "an array search over a module namespace object");
        }
        bool ordered = data.dense || ta_tag_kind(owner.bits) == TA_STRING;
        uint64_t low = ordered ? first : 0, high = ordered ? (end < data.slots ? end : data.slots) : (uint64_t)data.named + data.slots;
        for (uint64_t i = low; i < high; ++i) {
            uint64_t cursor = reverse && ordered ? high - 1 - (i - low) : i;
            ta_map_pair item;
            if (!ta_own_slot_value(state, (ta_own_position){&data, (uint32_t)(ordered ? cursor + data.named : cursor)}, &item)) return false;
            double key = item.key.value;
            if (item.key.type != TA_NUMBER || !(key >= (double)first && key < (double)end) || (double)(uint64_t)key != key) continue;
            if (ta_shadowed_index(state, (ta_chain_walk){.receiver = receiver, .owner = owner}, &item.key)) continue;
            if (ta_tag_kind(item.value) == TA_ACCESSOR) return ta_unsupported(state, "an array search over an index getter");
            ++present;
            ta_search_match match = {.target = target, .element = {.bits = item.value}, .includes = includes};
            if (!ta_array_search_equal(state, &match)) return false;
            if (!match.equal) continue;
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
bool ta_array_mutate(ta_tinyscript_executor *state, const ta_array_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    uint8_t kind = ta_tag_kind(receiver.bits);
    const ta_array *source_array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    const ta_record *source_record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (kind == TA_STRING || kind == TA_FUNCTION || kind == TA_NATIVE)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot change read-only length");
    if (!source_array && !source_record && ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);

    const double safe = 9007199254740991.0;
    ta_key length_key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t initial;
    if (!ta_kept_length(state, receiver, &initial)) return false;
    /* pop's Get(O, len - 1) may run a getter, inherited or own: a retry replays its answer. */
    ta_list_item last = {.receiver = receiver, .index = (double)initial - 1, .value = ta_pack_value(TA_VOID, 0)};
    if (id == TA_NATIVE_ARRAY_POP && initial != 0 && !ta_list_read(state, &last)) return false;
    ta_replay_close(state);
    /* Taken after the length and the element: a getter may call an import, whose boundary
     * is a safe point where the heap moves. Nothing below runs guest code. */
    ta_array *array = NULL;
    ta_record *record = NULL;
    if (source_array && !(array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(receiver)), ta_unpack_scalar(receiver))))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (source_record && !(record = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(receiver)))))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    double length = (double)initial;
    ta_binary64 result = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_ARRAY_APPEND) {
        if (length > safe - args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
        /* An array whose chain is plain and no read-only index in the session: the indices past its
         * end meet no setter and are writable, so none is looked up. */
        bool plain = false;
        if (array && !ta_has_read_only_index(state) && !ta_array_chain_plain(state, receiver, &plain)) return false;
        for (uint32_t i = 0; i < args.count; ++i) {
            ta_map_pair item = {.key = ta_index_key(length), .value = args.values[i].bits};
            if (!plain && ta_readonly_property(state, receiver, &item.key))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only index");
            uint64_t held;
            if (!plain && ta_has_guest_accessors(state) && ta_chain_lookup(state, (ta_key_query){receiver, &item.key}, &held) &&
                ta_tag_kind(held) == TA_ACCESSOR) return ta_unsupported(state, "a built-in calling an index setter");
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
        if (!ta_push(state, ta_unpack_scalar(receiver)) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_POP)) return false;
        ta_drop(state, 1); /* The instruction's own read, which sees no getter: the one above answers. */
        return ta_push_slot(state, last.value);
    } else if (record && length != 0) {
        ta_key key = ta_index_key(--length);
        result = last.value;
        bool deleted;
        if (!ta_delete_own(state, (ta_key_query){receiver, &key}, &deleted)) return false;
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

/* The generic algorithms of Array.prototype (ECMA-262 23.1.3). Each reads and writes its
 * receiver through HasProperty, Get, Set and DeletePropertyOrThrow on integer keys; a guest
 * accessor or a guest comparator would call guest code from C, which d-native-reentry rules
 * out, so either is UNSUPPORTED here. Indices and lengths are integral doubles up to 2^53-1. */

bool ta_list_read(ta_tinyscript_executor *state, ta_list_item *item)
{
    item->present = false;
    item->value = ta_pack_value(TA_VOID, 0);
    ta_binary64 receiver = item->receiver;
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(receiver), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (item->index >= (double)(text.units.length / 2)) return true;
        item->present = true;
        return ta_array_like_index(state, (ta_index_read){.receiver = receiver, .index = (uint64_t)item->index}, &item->value.bits);
    }
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!array->sparse && item->index < array->count) {
            item->present = true;
            item->value.bits = ta_array_slots(array)[(uint32_t)item->index];
            return ta_tag_kind(item->value.bits) != TA_ACCESSOR ||
                ta_replay_getter(state, &(ta_getter_read){item->value.bits, item->receiver, "a built-in reading an index getter"}, &item->value);
        }
    } else if (kind != TA_RECORD) return true;
    ta_key key = ta_index_key(item->index);
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (record && ta_typed_indices(record)) { /* A typed array's element, never its chain's (10.4.5.4). */
        item->present = ta_typed_valid_index(record, &key);
        return ta_typed_get(state, (ta_typed_element){record, &key}, &item->value.bits);
    }
    uint64_t raw;
    if (!ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw)) return true;
    if (ta_tag_kind(raw) == 0) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    item->present = true;
    item->value.bits = raw;
    return ta_tag_kind(raw) != TA_ACCESSOR ||
        ta_replay_getter(state, &(ta_getter_read){raw, item->receiver, "a built-in reading an index getter"}, &item->value);
}

/* Set(O, key, value, true): a refused write is a TypeError. */
static bool ta_list_put(ta_tinyscript_executor *state, ta_binary64 receiver, ta_map_pair pair)
{
    ta_binary64 key = pair.key.type == TA_NUMBER ? (ta_binary64){.number = pair.key.value} :
        ta_pack_value(TA_STRING, pair.key.value);
    ta_binary64 values[3] = {receiver, key, {.bits = pair.value}};
    if (!ta_reflect_property(state, (ta_reflect_call){TA_NATIVE_STATIC_REFLECT_SET, {values, 3}}, NULL)) return false;
    if (ta_unpack_scalar(ta_pop_slot(state)) == 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a read-only property");
    return true;
}

static bool ta_list_write(ta_tinyscript_executor *state, const ta_list_item *item)
{
    return ta_list_put(state, item->receiver, (ta_map_pair){.key = ta_index_key(item->index), .value = item->value.bits});
}

static bool ta_list_remove(ta_tinyscript_executor *state, const ta_list_item *item)
{
    return ta_delete_property(state, (ta_property_query){item->receiver, (ta_binary64){.number = item->index}}, true) &&
        (ta_drop(state, 1), true);
}

static bool ta_list_set_length(ta_tinyscript_executor *state, ta_binary64 receiver, double length)
{
    return ta_list_put(state, receiver, (ta_map_pair){.key = ta_fixed_key(TA_FIELD_LENGTH),
        .value = ta_pack_value(TA_NUMBER, length).bits});
}

/* Moves the element at item->index to `to`, or deletes `to` when item->index is a hole. */
static bool ta_list_move(ta_tinyscript_executor *state, ta_list_item *item, double to)
{
    if (!ta_list_read(state, item)) return false;
    item->index = to;
    return item->present ? ta_list_write(state, item) : ta_list_remove(state, item);
}

/* ToIntegerOrInfinity of `value`, as a position in 0..length: a negative one counts from the
 * end, undefined is `fallback`. */
typedef struct { ta_binary64 value; double length, fallback, result; } ta_list_position;

static bool ta_relative_position(ta_tinyscript_executor *state, ta_list_position *position)
{
    if (ta_tag_kind(position->value.bits) == TA_VOID) { position->result = position->fallback; return true; }
    double n;
    if (!ta_require_number(state, position->value, &n)) return false;
    n = n != n ? 0 : ta_round_integral(TA_OP_F64_TRUNC, n);
    position->result = n < 0 ? (n + position->length < 0 ? 0 : n + position->length) : n > position->length ? position->length : n;
    return true;
}

/* A receiver's ToObject and length. Primitives box, so writes fail as on a wrapper. */
static bool ta_list_receiver(ta_tinyscript_executor *state, ta_binary64 *receiver, double *length)
{
    if (!ta_boxed_receiver(state, receiver)) return false;
    uint64_t count;
    if (!ta_kept_length(state, *receiver, &count)) return false;
    *length = (double)count;
    return true;
}

/* The receiver as a dense array whose elements are its own values 0..length-1, which a
 * method may change in place; NULL for every other receiver. */
static ta_array *ta_packed_array(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_ARRAY) return NULL;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
    if (!array || array->sparse || array->count != array->length || array->nonextensible ||
        array->length_read_only || array->has_own_accessors) return NULL;
    return ta_writable_array(state, array, ta_unpack_scalar(receiver));
}

static bool ta_new_list(ta_tinyscript_executor *state, ta_binary64 *list)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *list = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

/* A property of an object for ArraySpeciesCreate, undefined when absent. A guest getter is
 * UNSUPPORTED; the intrinsic species getter answers its receiver. */
static bool ta_species_field(ta_tinyscript_executor *state, ta_binary64 *object, const ta_key *key)
{
    ta_binary64 holder = *object;
    if (!ta_function_properties(state, &holder)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == 0) {
        ta_accessor_descriptor accessor;
        if (!ta_accessor_pair(state, raw, &accessor) ||
            ta_running_native(state, accessor.get).bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits)
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        return true; /* get [Symbol.species] returns this */
    }
    object->bits = raw;
    return true;
}

/* ArraySpeciesCreate (10.4.2.3): %Array% unless the receiver is an array whose constructor
 * names another species. Constructing that species would run guest code: UNSUPPORTED. *list is
 * the receiver on entry and the new list of `length` on success. */
static bool ta_species_list(ta_tinyscript_executor *state, ta_binary64 *list, double length)
{
    ta_binary64 receiver = *list;
    ta_binary64 constructor = receiver;
    if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        ta_key name = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
        if (!ta_species_field(state, &constructor, &name)) return false;
        if (ta_other_realm_array(state, constructor)) constructor = ta_pack_value(TA_VOID, 0);
        uint8_t kind = ta_tag_kind(constructor.bits);
        if (ta_object_type(kind)) {
            ta_key species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            if (!ta_species_field(state, &constructor, &species)) return false;
            if (ta_tag_kind(constructor.bits) == TA_NULL) constructor = ta_pack_value(TA_VOID, 0);
        } else if (kind != TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array species constructor is not an object");
        if (ta_tag_kind(constructor.bits) != TA_VOID &&
            ta_running_native(state, constructor).bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits)
            return ta_require_constructor(state, constructor) && ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    }
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    return ta_new_list(state, list);
}

/* CreateDataPropertyOrThrow on a list this operation made. */
static bool ta_list_define(ta_tinyscript_executor *state, const ta_list_item *item)
{
    if (!ta_push_slot(state, item->receiver) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, item->index)) ||
        !ta_push_slot(state, item->value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

static bool ta_list_finish(ta_tinyscript_executor *state, ta_binary64 list, double length)
{
    return ta_list_set_length(state, list, length) && ta_push_slot(state, list);
}

/* join (23.1.3.18): a string per element, null and undefined empty, gathered on the value stack in
 * levels (ta_join_levels). */

static bool ta_list_join(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 separator)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    double comma = (double)INT32_MIN + 1 + ',';
    if (ta_tag_kind(separator.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (ta_tag_kind(separator.bits) != TA_VOID) {
        if (!ta_value_string(state, separator)) return false;
        comma = ta_pop(state);
    }
    /* Each element is read and converted in turn: a retry would read the earlier ones again. */
    ta_replay_close(state);
    uint32_t first = ta_stack_depth(state);
    ta_join_levels levels = {0};
    for (double k = 0; k < length; ++k) {
        uint32_t before = ta_stack_depth(state);
        if (k > 0 && !ta_push(state, comma)) return false;
        ta_list_item item = {.receiver = receiver, .index = k};
        if (!ta_list_read(state, &item)) return false;
        uint8_t kind = ta_tag_kind(item.value.bits);
        if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (kind != TA_VOID && kind != TA_NULL && !ta_value_string(state, item.value)) return false;
        if (!ta_join_levels_settle(state, &levels, ta_stack_depth(state) - before)) return false;
    }
    return ta_join_text_parts(state, first);
}

/* Function or its kin called with more arguments than the frame holds (d-wide-spread): the call's
 * own list, which no guest code sees, becomes its parameters joined with commas, as
 * CreateDynamicFunction joins them (20.2.1.1.1 steps 8-11), then its body; the result is its new
 * length, 2. Join converts each parameter as ToString does, in order; undefined and null, which join
 * writes as empty, refuse, and so do more parameters than a function can have. */
bool ta_function_parameter_list(ta_tinyscript_executor *state, ta_binary64 list)
{
    ta_array *packed = ta_packed_array(state, list);
    if (!packed || packed->length < 2) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t length = packed->length;
    if (length - 1 > TA_SOURCE_PARAMETERS) return ta_unsupported(state, "a function with more than 27 parameters");
    for (uint32_t i = 0; i + 1 < length; ++i) {
        uint8_t kind = ta_tag_kind(ta_array_slots(packed)[i]);
        if (kind == TA_VOID || kind == TA_NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    /* The body and then the joined parameters wait on the value stack, where the collector sees them.
     * Setting the length leaves the length there too. */
    if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_slots(packed)[length - 1]}) ||
        !ta_array_set_length(state, packed, length - 1)) return false;
    ta_pop(state);
    if (!ta_list_join(state, list, ta_pack_value(TA_VOID, 0))) return false;
    packed = ta_packed_array(state, list); /* Joining may have moved it. */
    if (!packed || !ta_array_set_length(state, packed, 0)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_pop(state);
    for (unsigned i = 0; i < 2; ++i) {
        ta_binary64 value = ta_pop_slot(state); /* The parameters, then the body. */
        if (!ta_push(state, ta_unpack_scalar(list)) || !ta_push_slot(state, value) ||
            !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
        ta_pop(state);
    }
    return ta_push(state, 2);
}

/* toString (23.1.3.36): join when `join` is the built-in, Object.prototype.toString when it is
 * not callable. */
static bool ta_list_to_string(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    ta_binary64 object = receiver;
    if (!ta_function_properties(state, &object)) return false;
    ta_key key = ta_native_key(TA_NATIVE_PROTO_ARRAY_JOIN);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (ta_object_type(ta_tag_kind(object.bits))) ta_chain_lookup(state, (ta_key_query){object, &key}, &raw);
    else if (kind == TA_STRING || kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_BIGINT || kind == TA_SYMBOL)
        raw = ta_pack_value(TA_VOID, 0).bits; /* Their prototypes have no join. */
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == 0) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (raw == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_TYPEDARRAY_JOIN).bits)
        return ta_typedarray_method(state, &(ta_typedarray_call){TA_NATIVE_PROTO_TYPEDARRAY_JOIN, receiver, {0}});
    if (raw == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ARRAY_JOIN).bits)
        return ta_list_join(state, receiver, ta_pack_value(TA_VOID, 0));
    if (ta_callable((ta_binary64){.bits = raw})) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_borrowed_tag(state, receiver);
}

static bool ta_list_reverse(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_replay_close(state);
    ta_array *packed = ta_packed_array(state, receiver);
    if (packed) {
        uint64_t *values = ta_array_slots(packed);
        for (uint32_t low = 0, high = packed->length; low + 1 < high; ++low, --high) {
            uint64_t swap = values[low];
            values[low] = values[high - 1];
            values[high - 1] = swap;
        }
        return ta_push_receiver(state, receiver);
    }
    for (double lower = 0, middle = ta_round_integral(TA_OP_F64_TRUNC, length / 2); lower < middle; ++lower) {
        ta_list_item low = {.receiver = receiver, .index = lower}, high = {.receiver = receiver, .index = length - lower - 1};
        if (!ta_list_read(state, &low) || !ta_list_read(state, &high)) return false;
        ta_binary64 swap = low.value;
        bool present = low.present;
        low.value = high.value;
        high.value = swap;
        if (high.present ? !ta_list_write(state, &low) : !ta_list_remove(state, &low)) return false;
        if (present ? !ta_list_write(state, &high) : !ta_list_remove(state, &high)) return false;
    }
    return ta_push_receiver(state, receiver);
}

/* Moves elements start..length-1 by `shift` places (negative: towards zero), in the order
 * that never overwrites an element before it moves. */
typedef struct { ta_binary64 receiver; double start, length, shift; } ta_list_shift;

static bool ta_list_shift_tail(ta_tinyscript_executor *state, const ta_list_shift *move)
{
    double count = move->length - move->start;
    for (double n = 0; n < count; ++n) {
        double from = move->shift < 0 ? move->start + n : move->length - 1 - n;
        if (!ta_list_move(state, &(ta_list_item){.receiver = move->receiver, .index = from}, from + move->shift)) return false;
    }
    return true;
}

/* The indices of a list from `first` up to, not including, `last`. */
typedef struct { ta_binary64 receiver; double first, last; } ta_list_range;

/* Deletes the indices of the range, highest first. */
static bool ta_list_truncate(ta_tinyscript_executor *state, ta_list_range range)
{
    for (double k = range.last; k > range.first; --k) {
        ta_list_item item = {.receiver = range.receiver, .index = k - 1};
        if (!ta_list_remove(state, &item)) return false;
    }
    return true;
}

static bool ta_grow_packed(ta_tinyscript_executor *state, ta_array *array, uint32_t length)
{
    if (length <= array->capacity) return true;
    uint32_t capacity = length < UINT32_MAX / 2 ? length + length / 2 : length;
    uint64_t *values = ta_allocate(ta_heap_arena(state), (size_t)capacity * sizeof *values, _Alignof(uint64_t));
    if (!values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < array->count; ++i) values[i] = ta_array_slots(array)[i];
    array->values = values;
    array->capacity = capacity;
    return true;
}

/* splice on a packed array whose prototype chain holds no index accessor or read-only index:
 * the elements move in place, and the result holds the removed ones. */
typedef struct { uint32_t start, removed; ta_native_arguments items; } ta_packed_splice;

static bool ta_splice_packed(ta_tinyscript_executor *state, ta_array *array, const ta_packed_splice *splice)
{
    uint32_t old = array->length, added = splice->items.count;
    if ((uint64_t)old - splice->removed + added > UINT32_MAX)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    uint32_t length = old - splice->removed + added;
    if (!ta_grow_packed(state, array, length)) return false;
    uint64_t *values = ta_array_slots(array) + splice->start;
    uint32_t tail = old - splice->start - splice->removed;
    if (added < splice->removed)
        for (uint32_t i = 0; i < tail; ++i) values[added + i] = values[splice->removed + i];
    else if (added > splice->removed)
        for (uint32_t i = tail; i > 0; --i) values[added + i - 1] = values[splice->removed + i - 1];
    for (uint32_t i = 0; i < added; ++i) values[i] = splice->items.values[i].bits;
    array->count = array->length = length;
    /* Nothing to invalidate, even when the array is a prototype: no cache keeps an index or a length
     * (ta_read_field_miss, ta_bc_cache_slow_result), so an element write does not invalidate either. */
    return true;
}

static bool ta_packed_splice_allowed(const ta_tinyscript_executor *state, const ta_array *array, uint32_t added)
{
    return array && (!added || (!ta_has_guest_accessors(state) && !ta_has_read_only_index(state))) &&
        (array->prototype.bits == 0 || array->prototype.bits == ta_pack_value(TA_ARRAY, ta_well_known_id(state, TA_WELL_KNOWN_ARRAY_PROTOTYPE)).bits);
}

static bool ta_list_shift_first(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_replay_close(state);
    ta_array *packed = ta_packed_array(state, receiver);
    if (packed && packed->length) {
        ta_binary64 first = {.bits = ta_array_slots(packed)[0]};
        return ta_splice_packed(state, packed, &(ta_packed_splice){0, 1, {NULL, 0}}) && ta_push_slot(state, first);
    }
    if (length == 0) return ta_list_set_length(state, receiver, 0) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_list_item first = {.receiver = receiver, .index = 0};
    if (!ta_list_read(state, &first) || !ta_list_shift_tail(state, &(ta_list_shift){receiver, 1, length, -1}) ||
        !ta_list_truncate(state, (ta_list_range){.receiver = receiver, .first = length - 1, .last = length}) || !ta_list_set_length(state, receiver, length - 1)) return false;
    return ta_push_slot(state, first.value);
}

static bool ta_list_unshift(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_replay_close(state);
    ta_array *packed = ta_packed_array(state, receiver);
    if (packed && ta_packed_splice_allowed(state, packed, args.count))
        return ta_splice_packed(state, packed, &(ta_packed_splice){0, 0, args}) &&
            ta_push_slot(state, ta_pack_value(TA_NUMBER, packed->length));
    if (args.count) {
        if (length + args.count > 9007199254740991.0)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
        if (!ta_list_shift_tail(state, &(ta_list_shift){receiver, 0, length, args.count})) return false;
        for (uint32_t i = 0; i < args.count; ++i) {
            ta_list_item item = {.receiver = receiver, .index = i, .value = args.values[i]};
            if (!ta_list_write(state, &item)) return false;
        }
    }
    return ta_list_set_length(state, receiver, length + args.count) &&
        ta_push_slot(state, ta_pack_value(TA_NUMBER, length + args.count));
}

static ta_binary64 ta_argument(ta_native_arguments args, uint32_t index)
{
    return index < args.count ? args.values[index] : ta_pack_value(TA_VOID, 0);
}

/* Copies the present elements first..last-1 of `source` to `list` from `at` on. */
typedef struct { ta_binary64 source, list; double first, last, at; } ta_list_copy;

static bool ta_list_copy_range(ta_tinyscript_executor *state, const ta_list_copy *copy)
{
    for (double k = copy->first, n = copy->at; k < copy->last; ++k, ++n) {
        ta_list_item item = {.receiver = copy->source, .index = k};
        if (!ta_list_read(state, &item)) return false;
        if (!item.present) continue;
        item.receiver = copy->list;
        item.index = n;
        if (!ta_list_define(state, &item)) return false;
    }
    return true;
}

static bool ta_list_slice(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_list_position start = {ta_argument(args, 0), length, 0, 0}, end = {ta_argument(args, 1), length, length, 0};
    if (!ta_relative_position(state, &start) || !ta_relative_position(state, &end)) return false;
    ta_replay_close(state);
    double count = end.result > start.result ? end.result - start.result : 0;
    ta_binary64 list = receiver;
    if (!ta_species_list(state, &list, count)) return false;
    return ta_list_copy_range(state, &(ta_list_copy){receiver, list, start.result, end.result, 0}) &&
        ta_list_finish(state, list, count);
}

/* The start and delete count of splice and toSpliced (23.1.3.31 steps 3 to 8). */
typedef struct { double length, start, removed; } ta_splice_range;

static bool ta_splice_bounds(ta_tinyscript_executor *state, ta_native_arguments args, ta_splice_range *range)
{
    ta_list_position start = {ta_argument(args, 0), range->length, 0, 0};
    if (!ta_relative_position(state, &start)) return false;
    range->start = start.result;
    if (args.count == 0) range->removed = 0;
    else if (args.count == 1) range->removed = range->length - range->start;
    else {
        double n;
        if (!ta_require_number(state, args.values[1], &n)) return false;
        n = n != n ? 0 : ta_round_integral(TA_OP_F64_TRUNC, n);
        range->removed = n < 0 ? 0 : n > range->length - range->start ? range->length - range->start : n;
    }
    return true;
}

static bool ta_list_splice(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    ta_splice_range range = {0};
    if (!ta_list_receiver(state, &receiver, &range.length) || !ta_splice_bounds(state, args, &range)) return false;
    ta_replay_close(state);
    ta_native_arguments items = {args.values + (args.count > 2 ? 2 : args.count), args.count > 2 ? args.count - 2 : 0};
    if (range.length + items.count - range.removed > 9007199254740991.0)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
    ta_binary64 removed = receiver;
    if (!ta_species_list(state, &removed, range.removed)) return false;
    ta_array *packed = ta_packed_array(state, receiver);
    /* Its range is from the length read first: an array a conversion resized takes the general path. */
    if (packed && packed->length == range.length && ta_packed_splice_allowed(state, packed, items.count)) {
        ta_array *result = ta_new_array_at(state, ta_unpack_scalar(removed));
        if (range.removed > 0) {
            ta_native_arguments taken = {(const ta_binary64 *)packed->values + (uint32_t)range.start, (uint32_t)range.removed};
            if (!ta_splice_packed(state, result, &(ta_packed_splice){0, 0, taken})) return false;
        }
        return ta_splice_packed(state, packed, &(ta_packed_splice){(uint32_t)range.start, (uint32_t)range.removed, items}) &&
            ta_push_slot(state, removed);
    }
    if (!ta_list_copy_range(state, &(ta_list_copy){receiver, removed, range.start, range.start + range.removed, 0}) ||
        !ta_list_set_length(state, removed, range.removed)) return false;
    double shift = (double)items.count - range.removed, tail = range.start + range.removed;
    if (shift < 0) {
        if (!ta_list_shift_tail(state, &(ta_list_shift){receiver, tail, range.length, shift}) ||
            !ta_list_truncate(state, (ta_list_range){.receiver = receiver, .first = range.length + shift, .last = range.length})) return false;
    } else if (shift > 0 && !ta_list_shift_tail(state, &(ta_list_shift){receiver, tail, range.length, shift})) return false;
    for (uint32_t i = 0; i < items.count; ++i) {
        ta_list_item item = {.receiver = receiver, .index = range.start + i, .value = items.values[i]};
        if (!ta_list_write(state, &item)) return false;
    }
    return ta_list_set_length(state, receiver, range.length + shift) && ta_push_slot(state, removed);
}

static bool ta_list_to_spliced(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    ta_splice_range range = {0};
    if (!ta_list_receiver(state, &receiver, &range.length) || !ta_splice_bounds(state, args, &range)) return false;
    ta_replay_close(state);
    uint32_t added = args.count > 2 ? args.count - 2 : 0;
    double length = range.length + added - range.removed;
    if (length > 9007199254740991.0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    ta_binary64 list;
    if (!ta_new_list(state, &list)) return false;
    double n = 0;
    for (double k = 0; k < length; ++k, ++n) {
        ta_list_item item = {.receiver = receiver};
        if (k >= range.start && k < range.start + added) item.value = args.values[2 + (uint32_t)(k - range.start)];
        else {
            item.index = k < range.start ? k : k - added + range.removed;
            if (!ta_list_read(state, &item)) return false;
        }
        item.receiver = list;
        item.index = k;
        if (!ta_list_define(state, &item)) return false;
    }
    return ta_push_slot(state, list);
}

static bool ta_list_fill(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_list_position start = {ta_argument(args, 1), length, 0, 0}, end = {ta_argument(args, 2), length, length, 0};
    if (!ta_relative_position(state, &start) || !ta_relative_position(state, &end)) return false;
    ta_replay_close(state);
    ta_array *packed = ta_packed_array(state, receiver);
    if (packed && end.result <= packed->length) {
        for (uint32_t k = (uint32_t)start.result; k < (uint32_t)end.result; ++k) ta_array_slots(packed)[k] = ta_argument(args, 0).bits;
        return ta_push_receiver(state, receiver);
    }
    for (double k = start.result; k < end.result; ++k) {
        ta_list_item item = {.receiver = receiver, .index = k, .value = ta_argument(args, 0)};
        if (!ta_list_write(state, &item)) return false;
    }
    return ta_push_receiver(state, receiver);
}

static bool ta_list_copy_within(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    double length;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    ta_list_position target = {ta_argument(args, 0), length, 0, 0}, start = {ta_argument(args, 1), length, 0, 0},
        end = {ta_argument(args, 2), length, length, 0};
    if (ta_tag_kind(target.value.bits) == TA_VOID) target.value = ta_pack_value(TA_NUMBER, 0);
    if (ta_tag_kind(start.value.bits) == TA_VOID) start.value = ta_pack_value(TA_NUMBER, 0);
    if (!ta_relative_position(state, &target) || !ta_relative_position(state, &start) || !ta_relative_position(state, &end))
        return false;
    ta_replay_close(state);
    double count = end.result - start.result;
    if (length - target.result < count) count = length - target.result;
    bool backward = start.result < target.result && target.result < start.result + count;
    for (double n = 0; n < count; ++n) {
        double offset = backward ? count - 1 - n : n;
        if (!ta_list_move(state, &(ta_list_item){.receiver = receiver, .index = start.result + offset}, target.result + offset)) return false;
    }
    return ta_push_receiver(state, receiver);
}

/* flat (23.1.3.13): FlattenIntoArray with an explicit stack of the arrays being read, doubled as
 * the arrays nest deeper (the heap's limit is the embedder's cap). */
typedef struct { ta_binary64 source; double next, length, depth; } ta_flat_level;
typedef struct { ta_flat_level *levels; unsigned capacity; } ta_flat_stack;

static bool ta_flat_grow(ta_tinyscript_executor *state, ta_flat_stack *stack)
{
    unsigned capacity = stack->capacity ? stack->capacity * 2 : 16;
    if (capacity < stack->capacity) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_flat_level *levels = ta_allocate(ta_heap_arena(state), (size_t)capacity * sizeof *levels, _Alignof(ta_flat_level));
    if (!levels) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned i = 0; i < stack->capacity; ++i) levels[i] = stack->levels[i];
    *stack = (ta_flat_stack){levels, capacity};
    return true;
}

static bool ta_list_flat(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    double length, depth = 1;
    if (!ta_list_receiver(state, &receiver, &length)) return false;
    if (ta_tag_kind(ta_argument(args, 0).bits) != TA_VOID) {
        if (!ta_require_number(state, args.values[0], &depth)) return false;
        depth = depth != depth || depth < 0 ? 0 : ta_round_integral(TA_OP_F64_TRUNC, depth);
    }
    ta_binary64 list = receiver;
    if (!ta_species_list(state, &list, 0)) return false;
    ta_flat_stack stack = {0};
    if (!ta_flat_grow(state, &stack)) return false;
    ta_flat_level *levels = stack.levels;
    unsigned top = 0;
    levels[0] = (ta_flat_level){receiver, 0, length, depth};
    double n = 0;
    for (;;) {
        ta_flat_level *level = &levels[top];
        if (level->next >= level->length) {
            if (top-- == 0) break;
            continue;
        }
        ta_list_item item = {.receiver = level->source, .index = level->next++};
        if (!ta_list_read(state, &item)) return false;
        if (!item.present) continue;
        if (level->depth > 0 && ta_tag_kind(item.value.bits) == TA_ARRAY) {
            double inner, deeper = level->depth - 1;
            if (!ta_list_receiver(state, &item.value, &inner)) return false;
            if (top + 1 == stack.capacity) {
                if (!ta_flat_grow(state, &stack)) return false;
                levels = stack.levels;
            }
            levels[top + 1] = (ta_flat_level){item.value, 0, inner, deeper};
            ++top;
            continue;
        }
        if (n >= 9007199254740991.0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
        item.receiver = list;
        item.index = n++;
        if (!ta_list_define(state, &item)) return false;
    }
    return ta_push_slot(state, list);
}

/* SortCompare without a comparator (23.1.3.30.2): by the UTF-16 code units of each element's
 * string; each sort entry keeps its value and its string's reference. */
typedef struct { uint64_t value; double text; } ta_sort_entry;

static bool ta_sort_before(const ta_tinyscript_executor *state, const ta_sort_entry *left, const ta_sort_entry *right)
{
    ta_string_view a, b;
    if (!ta_string_view_at(state, left->text, &a) || !ta_string_view_at(state, right->text, &b)) return false;
    size_t common = a.units.length < b.units.length ? a.units.length : b.units.length;
    for (size_t i = 0; i < common; i += 2) {
        unsigned x = a.units.data[i] | (unsigned)a.units.data[i + 1] << 8, y = b.units.data[i] | (unsigned)b.units.data[i + 1] << 8;
        if (x != y) return x < y;
    }
    return a.units.length < b.units.length;
}

/* A stable bottom-up merge sort of `count` entries, using `scratch` of the same size. */
typedef struct { ta_sort_entry *entries, *scratch; uint32_t count; } ta_sort_run;

static void ta_merge_sort(const ta_tinyscript_executor *state, ta_sort_run *run)
{
    ta_sort_entry *from = run->entries, *to = run->scratch;
    for (uint32_t width = 1; width < run->count; width *= 2) {
        for (uint32_t low = 0; low < run->count; low += 2 * width) {
            uint32_t middle = low + width < run->count ? low + width : run->count;
            uint32_t high = middle + width < run->count ? middle + width : run->count;
            uint32_t i = low, j = middle, k = low;
            while (i < middle && j < high) to[k++] = ta_sort_before(state, &from[j], &from[i]) ? from[j++] : from[i++];
            while (i < middle) to[k++] = from[i++];
            while (j < high) to[k++] = from[j++];
        }
        ta_sort_entry *swap = from;
        from = to;
        to = swap;
    }
    if (from != run->entries)
        for (uint32_t i = 0; i < run->count; ++i) run->entries[i] = from[i];
}

/* SortIndexedProperties: the present elements (or, for toSorted, every element), undefined
 * last. `kept` counts the values sorted, `undefined` the undefined ones after them. */
typedef struct { ta_binary64 receiver, comparator; double length; bool holes; ta_sort_entry *entries; uint32_t kept, undefined; } ta_sort_request;

static bool ta_sort_values(ta_tinyscript_executor *state, ta_sort_request *sort)
{
    uint8_t kind = ta_tag_kind(sort->comparator.bits);
    if (kind != TA_VOID && !ta_callable(sort->comparator))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The comparison function must be callable or undefined");
    if (kind != TA_VOID) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (sort->length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    uint32_t length = (uint32_t)sort->length;
    ta_sort_entry *entries = length ? ta_allocate(ta_heap_arena(state), 2 * (size_t)length * sizeof *entries, _Alignof(ta_sort_entry)) : NULL;
    if (length && !entries) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    sort->entries = entries;
    sort->kept = sort->undefined = 0;
    for (uint32_t k = 0; k < length; ++k) {
        ta_list_item item = {.receiver = sort->receiver, .index = k};
        if (!ta_list_read(state, &item)) return false;
        if (sort->holes && !item.present) continue;
        if (ta_tag_kind(item.value.bits) == TA_VOID) { ++sort->undefined; continue; }
        if (ta_tag_kind(item.value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, item.value)) return false;
        entries[sort->kept++] = (ta_sort_entry){item.value.bits, ta_pop(state)};
    }
    ta_merge_sort(state, &(ta_sort_run){entries, entries + length, sort->kept});
    return true;
}

static bool ta_list_sort(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 comparator)
{
    uint8_t kind = ta_tag_kind(comparator.bits);
    if (kind != TA_VOID && !ta_callable(comparator))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The comparison function must be callable or undefined");
    ta_sort_request sort = {.receiver = receiver, .comparator = comparator, .holes = true};
    if (!ta_list_receiver(state, &receiver, &sort.length)) return false;
    ta_replay_close(state);
    sort.receiver = receiver;
    if (!ta_sort_values(state, &sort)) return false;
    double k = 0;
    for (uint32_t i = 0; i < sort.kept; ++i, ++k) {
        ta_list_item item = {.receiver = receiver, .index = k, .value = {.bits = sort.entries[i].value}};
        if (!ta_list_write(state, &item)) return false;
    }
    for (uint32_t i = 0; i < sort.undefined; ++i, ++k) {
        ta_list_item item = {.receiver = receiver, .index = k, .value = ta_pack_value(TA_VOID, 0)};
        if (!ta_list_write(state, &item)) return false;
    }
    return ta_list_truncate(state, (ta_list_range){.receiver = receiver, .first = k, .last = sort.length}) && ta_push_receiver(state, receiver);
}

static bool ta_list_to_sorted(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 comparator)
{
    uint8_t kind = ta_tag_kind(comparator.bits);
    if (kind != TA_VOID && !ta_callable(comparator))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The comparison function must be callable or undefined");
    ta_sort_request sort = {.comparator = comparator};
    if (!ta_list_receiver(state, &receiver, &sort.length)) return false;
    ta_replay_close(state);
    if (sort.length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    sort.receiver = receiver;
    if (!ta_sort_values(state, &sort)) return false;
    ta_binary64 list;
    if (!ta_new_list(state, &list)) return false;
    for (uint32_t i = 0; i < sort.kept + sort.undefined; ++i) {
        ta_list_item item = {.receiver = list, .index = i,
            .value = i < sort.kept ? (ta_binary64){.bits = sort.entries[i].value} : ta_pack_value(TA_VOID, 0)};
        if (!ta_list_define(state, &item)) return false;
    }
    return ta_push_slot(state, list);
}

/* IsConcatSpreadable (23.1.3.2.1): Symbol.isConcatSpreadable when defined, else IsArray. A
 * guest getter for it is UNSUPPORTED. */
static bool ta_concat_spreadable(ta_tinyscript_executor *state, ta_binary64 item, bool *spread)
{
    uint8_t kind = ta_tag_kind(item.bits);
    *spread = false;
    if (!ta_object_type(kind)) return true;
    ta_binary64 holder = item;
    if (!ta_function_properties(state, &holder)) return false;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_ISCONCATSPREADABLE);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == 0) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (ta_tag_kind(raw) == TA_VOID) {
        *spread = kind == TA_ARRAY;
        return true;
    }
    if (!ta_push_slot(state, (ta_binary64){.bits = raw}) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *spread = ta_pop(state) != 0;
    return true;
}

/* The positions a concat may skip: from a run of absent ones to the next index present on the
 * item's chain. ta_list_read finds an element only in an array's or a record's data, so the
 * least index at or past from among the chain's own keys is the next one it can find. */
typedef struct {
    double from, length;
    double next;    /* The least present index at or past from; length when there is none. */
    uint64_t slots; /* The own slots the scan visited: what the next scan may cost. */
} ta_concat_gap;

/* Scans the chain of item for gap->next. False, with nothing set, when an owner is no array or
 * plain record (a string or byte box, a function, ...): the caller then steps through the gap. */
static bool ta_concat_next(ta_tinyscript_executor *state, ta_binary64 item, ta_concat_gap *gap)
{
    double next = gap->length;
    uint64_t slots = 0;
    for (ta_binary64 owner = item; ta_tag_kind(owner.bits) != TA_VOID; owner = ta_data_parent(state, owner)) {
        uint8_t kind = ta_tag_kind(owner.bits);
        ta_own_source source = {0};
        if (kind == TA_ARRAY) {
            const ta_array *array = ta_array_at(state, ta_unpack_scalar(owner));
            if (!array) return false;
            ta_array_own_source(array, &source);
        } else if (kind == TA_RECORD) {
            const ta_record *record = ta_record_at(state, ta_unpack_scalar(owner));
            if (!record || record->indices != TA_INDICES_NONE) return false;
            ta_record_own_source(record, &source);
        } else return false;
        if (source.dense) {
            /* Every position below the dense array's count is an own index. */
            if (gap->from < (double)source.slots && gap->from < next) next = gap->from;
            ++slots;
            continue;
        }
        for (uint32_t i = 0; i < source.named + source.slots; ++i) {
            ta_map_pair pair = ta_own_slot(&source, i);
            double key = pair.key.value;
            if (pair.key.type == TA_NUMBER && key >= gap->from && key < next && (double)(uint64_t)key == key) next = key;
        }
        slots += (uint64_t)source.named + source.slots + 1;
    }
    gap->next = next;
    gap->slots = slots;
    return true;
}

/* concat (23.1.3.2). The lengths are read in a first pass, which no guest code can observe, so
 * a result past 2^32-1 is refused before its elements are copied one by one. A run of absent
 * positions longer than the item's chain has own slots skips to the next present index, so a
 * sparse array of length 2^32-1 is copied in the time of its elements: each scan costs no more
 * than the steps before it, so the copy takes at most twice the steps it would without. */
static bool ta_list_concat(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (!ta_object_type(kind)) {
        if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
        receiver = ta_pop_slot(state);
    }
    ta_binary64 list = receiver;
    if (!ta_species_list(state, &list, 0)) return false;
    double total = 0;
    for (uint32_t pass = 0; pass < 2; ++pass) {
        double n = 0;
        for (uint32_t i = 0; i <= args.count; ++i) {
            ta_binary64 item = i ? args.values[i - 1] : receiver;
            bool spread;
            if (!ta_concat_spreadable(state, item, &spread)) return false;
            if (!spread) {
                if (pass && !ta_list_define(state, &(ta_list_item){.receiver = list, .index = n, .value = item})) return false;
                if (++n > 9007199254740991.0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
                continue;
            }
            double length;
            if (!ta_list_receiver(state, &item, &length)) return false;
            if (n + length > 9007199254740991.0)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
            /* absent: the run of absent positions; budget: the run that pays for a scan (the first
             * absent one pays for the first); 0 after a scan that could not see the chain. */
            uint64_t absent = 0, budget = 1;
            for (double k = 0; pass && k < length; ++k) {
                ta_list_item element = {.receiver = item, .index = k};
                if (!ta_list_read(state, &element)) return false;
                if (!element.present) {
                    if (budget == 0 || ++absent < budget) continue;
                    ta_concat_gap gap = {.from = k + 1, .length = length};
                    if (!ta_concat_next(state, item, &gap)) {
                        budget = 0;
                        continue;
                    }
                    absent = 0;
                    budget = gap.slots;
                    k = gap.next - 1;
                    continue;
                }
                absent = 0;
                element.receiver = list;
                element.index = n + k;
                if (!ta_list_define(state, &element)) return false;
            }
            n += length;
        }
        total = n;
        if (total > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    }
    return ta_list_finish(state, list, total);
}

bool ta_array_method(ta_tinyscript_executor *state, const ta_array_call *call)
{
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    switch (call->id) {
        case TA_NATIVE_PROTO_ARRAY_JOIN: return ta_list_join(state, receiver, ta_argument(args, 0));
        case TA_NATIVE_PROTO_ARRAY_TOSTRING: return ta_list_to_string(state, receiver);
        case TA_NATIVE_PROTO_ARRAY_REVERSE: return ta_list_reverse(state, receiver);
        case TA_NATIVE_PROTO_ARRAY_SHIFT: return ta_list_shift_first(state, receiver);
        case TA_NATIVE_PROTO_ARRAY_UNSHIFT: return ta_list_unshift(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_SLICE: return ta_list_slice(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_SPLICE: return ta_list_splice(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_TOSPLICED: return ta_list_to_spliced(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_FILL: return ta_list_fill(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_COPYWITHIN: return ta_list_copy_within(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_FLAT: return ta_list_flat(state, receiver, args);
        case TA_NATIVE_PROTO_ARRAY_SORT: return ta_list_sort(state, receiver, ta_argument(args, 0));
        case TA_NATIVE_PROTO_ARRAY_TOSORTED: return ta_list_to_sorted(state, receiver, ta_argument(args, 0));
        case TA_NATIVE_PROTO_ARRAY_CONCAT: return ta_list_concat(state, receiver, args);
        /* Only builtins/array.ts (arrWide) runs these: the native call routes every one there. */
        case TA_NATIVE_PROTO_ARRAY_FLATMAP: case TA_NATIVE_PROTO_ARRAY_TOLOCALESTRING:
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        default: return ta_array_search(state, call);
    }
}

/* GetIterator(iterable, sync) when the iterable's @@iterator is a built-in whose iterator
 * advances in C: arrays, strings, Map, Set and their iterators. Any other method is guest code,
 * UNSUPPORTED here. A missing method leaves *iterator undefined. */
bool ta_native_iterator(ta_tinyscript_executor *state, ta_binary64 iterable, ta_binary64 *iterator)
{
    *iterator = ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(iterable.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not iterable");
    if (!ta_push_slot(state, iterable) || !ta_push_slot(state, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    ta_binary64 method = ta_running_native(state, ta_pop_slot(state));
    uint8_t method_kind = ta_tag_kind(method.bits);
    if (method_kind == TA_VOID || method_kind == TA_NULL) return true;
    if (!ta_callable(method)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.iterator is not a function");
    if (method_kind != TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    uint32_t id = (uint32_t)method.bits;
    if (id == TA_NATIVE_ARRAY_VALUES || id == TA_NATIVE_ARRAY_KEYS || id == TA_NATIVE_ARRAY_ENTRIES) {
        uint32_t mode = id == TA_NATIVE_ARRAY_KEYS ? TA_ITER_KEYS : id == TA_NATIVE_ARRAY_ENTRIES ? TA_ITER_ENTRIES : TA_ITER_VALUES;
        if (!ta_generic_array_iterator(state, iterable, mode)) return false;
    } else if (id == TA_NATIVE_PROTO_ITERATOR_ITERATOR && kind == TA_ITERATOR) {
        *iterator = iterable;
        return true;
    } else if (id == TA_NATIVE_PROTO_STRING_ITERATOR || id == TA_NATIVE_PROTO_MAP_ENTRIES || id == TA_NATIVE_PROTO_SET_ENTRIES ||
               id == TA_NATIVE_PROTO_MAP_KEYS || id == TA_NATIVE_PROTO_MAP_VALUES || id == TA_NATIVE_PROTO_SET_VALUES) {
        uint16_t owner = ta_native_method_at(id)->owner;
        if (owner == TA_STRING) {
            if (!ta_value_string(state, iterable)) return false;
            iterable = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (owner != kind) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection iterator receiver");
        unsigned mode = owner == TA_STRING ? TA_ITER_DEFAULT : id == TA_NATIVE_PROTO_MAP_KEYS ? TA_ITER_KEYS :
            id == TA_NATIVE_PROTO_SET_ENTRIES || id == TA_NATIVE_PROTO_MAP_ENTRIES ? TA_ITER_ENTRIES : TA_ITER_VALUES;
        if (!ta_push_slot(state, iterable) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
        if (!ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)))) return false;
    } else return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *iterator = ta_pop_slot(state);
    return true;
}

/* IteratorStepValue on an iterator ta_native_iterator made: false in *more once it is done. */
bool ta_native_iterator_step(ta_tinyscript_executor *state, ta_binary64 iterator, ta_list_step *step)
{
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(iterator));
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    /* An index getter and a proxy's trap are guest calls: only a guest frame's step makes them (d-native-reentry). */
    if (ta_array_step_by_driver(state, it)) return ta_unsupported(state, "a built-in stepping an array iterator over a Proxy");
    if (it->source == TA_REGEXPSTRING && ta_regexp_string_guest(state, it))
        return ta_unsupported(state, "a built-in stepping a RegExp String Iterator over a program's exec");
    if (!ta_iterator_advance(state, it))
        return ta_iterator_getter(it) && ta_unsupported(state, "a built-in stepping over an index getter");
    step->more = !it->done;
    step->value.bits = it->done ? ta_tag_prefix(0) : it->current;
    return true;
}

bool ta_native_iterator_guest(ta_tinyscript_executor *state, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_STRING || kind == TA_MAP || kind == TA_SET) {
        /* A string's, a Map's or a Set's @@iterator the program replaced (on the prototype, or the
         * collection's own) is guest code. A failed read leaves the walk to bytecode too. */
        ta_binary64 holder = value;
        if (kind == TA_STRING) {
            if (!ta_get_primitive_prototype(state, kind)) return true;
            holder = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (!ta_function_properties(state, &holder) || (ta_tag_kind(holder.bits) == kind && !ta_parent_of(state, value, &holder)))
            return true;
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
        uint64_t method = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){holder, &key}, &method);
        uint32_t expected = kind == TA_STRING ? TA_NATIVE_PROTO_STRING_ITERATOR : kind == TA_MAP ? TA_NATIVE_PROTO_MAP_ENTRIES : TA_NATIVE_PROTO_SET_VALUES;
        return method != ta_pack_value(TA_NATIVE, expected).bits;
    }
    const ta_object *object = kind == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(value)) : NULL;
    return object && ta_regexp_string_guest(state, object->value.iterator);
}

bool ta_from_makes_array(const ta_tinyscript_executor *state, ta_binary64 constructor)
{
    uint8_t kind = ta_tag_kind(constructor.bits);
    /* In a guest realm a bare Array is the program realm's: a constructor of another realm. */
    bool array = constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits && !ta_running_realm(state);
    return !(kind == TA_FUNCTION || ta_source_constructor(constructor) || (kind == TA_NATIVE && !array &&
        (uint32_t)constructor.bits < TA_NATIVE_COUNT && ta_constructors[ta_constructor_slots[(uint32_t)constructor.bits]].constructible));
}

/* A pattern given to String.prototype.match or replace that is a RegExp whose lastIndex is a number
 * and whose Symbol.match or Symbol.replace, exec, flags and flag getters are the built-in ones
 * (ta_regexp_protocol_plain): the native runs the call in C (ta_pattern_protocol), calling no guest
 * code. */
static bool ta_plain_pattern(ta_tinyscript_executor *state, const ta_visitor_call *call, bool *plain)
{
    uint32_t id = call->id;
    ta_binary64 pattern = call->frame[2];
    *plain = false;
    if (ta_tag_kind(pattern.bits) != TA_RECORD || !ta_plain_regexp(state, pattern)) return true;
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(pattern));
    if (!record || ta_record_pairs(record)[0].key.type != TA_STRING ||
        ta_record_pairs(record)[0].key.value != (double)TA_FIELD_LAST_INDEX || ta_tag_kind(ta_record_pairs(record)[0].value) != TA_NUMBER)
        return true;
    uint32_t native = id == TA_NATIVE_PROTO_STRING_MATCH ? TA_NATIVE_PROTO_REGEXP_MATCH : TA_NATIVE_PROTO_REGEXP_REPLACE;
    ta_key key = ta_protocol_key(id == TA_NATIVE_PROTO_STRING_MATCH ? TA_WELL_KNOWN_MATCH : TA_WELL_KNOWN_REPLACE);
    uint64_t method = ta_tag_prefix(TA_VOID);
    if (!ta_chain_lookup(state, (ta_key_query){pattern, &key}, &method) || method != ta_pack_value(TA_NATIVE, native).bits) return true;
    return ta_regexp_protocol_plain(state, &(ta_method_call){native, pattern, ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0)}, plain);
}

/* Whether a member whose arguments may convert in guest code runs in bytecode (builtins/array.ts,
 * arrWide), and its arguments there: flatMap and toLocaleString always, the rest when an argument is
 * an object or a Symbol. The natives answer the rest. */
bool ta_visitor_route(ta_tinyscript_executor *state, ta_visitor_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0];
    ta_binary64 first = call->count ? call->frame[2] : undefined, second = call->count > 1 ? call->frame[3] : undefined;
    call->route = true;
    call->list = receiver;
    call->callback = first;
    call->option = second;
    switch (call->id) {
        case TA_NATIVE_GLOBAL_STRING: /* String(value): ToString of an object; a Symbol stays with the native. */
            call->route = call->count && ta_object_type(ta_tag_kind(first.bits));
            call->list = first;
            return true;
        case TA_NATIVE_GLOBAL_NUMBER: /* Number(value): ToPrimitive of an object can call a guest method. */
            call->route = call->count && ta_object_type(ta_tag_kind(first.bits));
            call->list = first;
            return true;
        case TA_NATIVE_STATIC_MATH_MAX: case TA_NATIVE_STATIC_MATH_MIN: case TA_NATIVE_STATIC_MATH_HYPOT:
            /* Every argument is converted, in order, before any is used: with an object among them the
             * guest body converts them all, on guest frames; primitives stay with the native. */
            call->route = false;
            for (uint32_t i = 0; i < call->count && !call->route; ++i)
                call->route = ta_object_type(ta_tag_kind(call->frame[2 + i].bits));
            if (!call->route) return true;
            if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
            call->list = ta_pop_slot(state);
            return true;
        case TA_NATIVE_ARRAY_INDEX_OF: case TA_NATIVE_ARRAY_LAST_INDEX_OF:
            /* An array-like receiver's length, or an object fromIndex, converts with ToNumber, which can
             * call a guest valueOf: the guest body searches; an array with a primitive fromIndex stays native. */
            call->route = ta_tag_kind(receiver.bits) == TA_RECORD || (call->count > 1 && ta_object_type(ta_tag_kind(second.bits))) ||
                (ta_tag_kind(receiver.bits) == TA_ARRAY && ta_has_guest_accessors(state)); /* an element may be a getter */
            if (!call->route) return true;
            if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 3, call->count ? call->count - 1 : 0}, false))
                return false;
            call->option = ta_pop_slot(state);
            return true;
        case TA_NATIVE_PROTO_NUMBER_TOFIXED: case TA_NATIVE_PROTO_NUMBER_TOPRECISION:
        case TA_NATIVE_PROTO_NUMBER_TOEXPONENTIAL:
            /* thisNumberValue comes first; then the guest body converts an object argument. */
            call->route = ta_object_type(ta_tag_kind(first.bits));
            if (!call->route) return true;
            call->list = receiver;
            return ta_primitive_receiver(state, &call->list, TA_NUMBER);
        case TA_NATIVE_PROTO_STRING_CONCAT: case TA_NATIVE_STATIC_STRING_FROMCHARCODE:
        case TA_NATIVE_STATIC_STRING_FROMCODEPOINT: case TA_NATIVE_STATIC_STRING_RAW: {
            /* Each argument is converted in order (ToString, or ToNumber for the code points); the guest
             * body takes them as one array. raw's template is its own argument: Get on it can call a getter. */
            bool raw = call->id == TA_NATIVE_STATIC_STRING_RAW, concat = call->id == TA_NATIVE_PROTO_STRING_CONCAT;
            uint8_t kind = ta_tag_kind(receiver.bits);
            call->route = (concat && (kind == TA_SYMBOL || ta_object_type(kind))) ||
                (raw && call->count && ta_object_type(ta_tag_kind(first.bits)));
            for (uint32_t i = 0; i < call->count && !call->route; ++i) {
                kind = ta_tag_kind(call->frame[2 + i].bits);
                call->route = kind == TA_SYMBOL || ta_object_type(kind);
            }
            if (!call->route) return true;
            uint32_t skip = raw && call->count ? 1 : 0;
            if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2 + skip, call->count - skip}, false)) return false;
            ta_binary64 rest = ta_pop_slot(state);
            if (raw) call->list = first;
            if (raw || concat) call->callback = rest;
            else call->list = rest;
            return true;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_TOLOCALESTRING: {
            /* ValidateTypedArray and its length, read once (ECMA-402 19.5.1): the guest body takes
             * the locales and options as one array and the length as its option. */
            double length = ta_typed_length(state, receiver);
            if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
            if (ta_detached_view(state, receiver)) return ta_detached_error(state);
            if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count < 2 ? call->count : 2}, false)) return false;
            call->callback = ta_pop_slot(state);
            call->option = (ta_binary64){.number = length};
            return true;
        }
        case TA_NATIVE_PROTO_STRING_TOLOCALELOWERCASE: case TA_NATIVE_PROTO_STRING_TOLOCALEUPPERCASE:
        case TA_NATIVE_PROTO_STRING_LOCALECOMPARE: {
            /* The receiver, and localeCompare's that, convert in guest code; the locales and options
             * are Intl's to read (an array or an Intl.Locale is no string to convert). */
            uint8_t kinds[2] = {ta_tag_kind(receiver.bits), call->id == TA_NATIVE_PROTO_STRING_LOCALECOMPARE ? ta_tag_kind(first.bits) : TA_VOID};
            call->route = kinds[0] == TA_SYMBOL || ta_object_type(kinds[0]) || kinds[1] == TA_SYMBOL || ta_object_type(kinds[1]);
            if (!call->route || call->id != TA_NATIVE_PROTO_STRING_LOCALECOMPARE) return true;
            /* localeCompare(that, locales, options): the guest body takes the last two as one array. */
            if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 3, call->count ? call->count - 1 : 0}, false))
                return false;
            call->option = ta_pop_slot(state);
            return true;
        }
        default: break;
    }
    if (ta_native_method_at(call->id)->owner == TA_STRING) {
        /* A String method converts its receiver and arguments in guest code only when one of
         * them is an object or a Symbol (ToPrimitive can call a guest method; ToString(Symbol)
         * throws); primitives stay with the native kernel. */
        uint8_t kinds[3] = {ta_tag_kind(receiver.bits), ta_tag_kind(first.bits), ta_tag_kind(second.bits)};
        call->route = false;
        for (unsigned i = 0; i < 3; ++i)
            if (kinds[i] == TA_SYMBOL || ta_object_type(kinds[i])) call->route = true;
        /* A plain RegExp given to match or replace stays with the native, as the hot pattern calls of
         * real code do, unless the receiver or the replacement needs guest code. */
        bool plain = false;
        if (call->route && (call->id == TA_NATIVE_PROTO_STRING_MATCH || call->id == TA_NATIVE_PROTO_STRING_REPLACE) &&
            kinds[0] != TA_SYMBOL && !ta_object_type(kinds[0]) && kinds[2] != TA_SYMBOL && !ta_object_type(kinds[2]) &&
            !ta_plain_pattern(state, call, &plain)) return false;
        call->route = call->route && !plain;
        return true;
    }
    switch (call->id) {
        case TA_NATIVE_PROTO_REGEXP_MATCH: case TA_NATIVE_PROTO_REGEXP_REPLACE: {
            /* RegExp's @@match and @@replace run in guest code when they would call a guest
             * function: an exec that is not the built-in one (or a getter of it), a replacement
             * function, or ToString of an object argument. */
            ta_key key = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
            uint64_t method;
            call->route = ta_object_type(ta_tag_kind(receiver.bits)) &&
                ((ta_chain_lookup(state, (ta_key_query){receiver, &key}, &method) &&
                  method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits &&
                  (ta_callable((ta_binary64){.bits = method}) || ta_tag_kind(method) == TA_ACCESSOR)) ||
                 ta_tag_kind(first.bits) == TA_SYMBOL || ta_object_type(ta_tag_kind(first.bits)) ||
                 (call->id == TA_NATIVE_PROTO_REGEXP_REPLACE &&
                  (ta_tag_kind(second.bits) == TA_SYMBOL || ta_object_type(ta_tag_kind(second.bits)))));
            return true;
        }
        case TA_NATIVE_STATIC_ARRAY_FROM: /* arrFrom in bytecode takes every call that needs guest code (native.c). */
            call->route = false;
            return true;
        default: break;
    }
    if (!call->route) return true;
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (!ta_object_type(kind)) {
        if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
        call->list = ta_pop_slot(state);
    }
    return true;
}

bool ta_array_from(ta_tinyscript_executor *state, const ta_array_call *call)
{
    ta_binary64 constructor = call->receiver;
    ta_native_arguments args = call->args;
    ta_binary64 items = ta_argument(args, 0), mapping = ta_argument(args, 1);
    if (ta_tag_kind(mapping.bits) != TA_VOID) {
        if (!ta_callable(mapping)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array.from: the mapping function is not callable");
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    }
    if (!ta_from_makes_array(state, constructor)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_binary64 iterator, list;
    if (!ta_native_iterator(state, items, &iterator) || !ta_new_list(state, &list)) return false;
    if (ta_tag_kind(iterator.bits) != TA_VOID) {
        double k = 0;
        for (;;) {
            ta_list_step step;
            if (!ta_native_iterator_step(state, iterator, &step)) return false;
            if (!step.more) break;
            if (k >= 9007199254740991.0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array.from: too many elements");
            if (!ta_list_define(state, &(ta_list_item){.receiver = list, .index = k++, .value = step.value})) return false;
        }
        return ta_list_finish(state, list, k);
    }
    double length;
    if (!ta_list_receiver(state, &items, &length)) return false;
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    for (double k = 0; k < length; ++k) {
        ta_list_item item = {.receiver = items, .index = k};
        if (!ta_list_read(state, &item)) return false;
        item.receiver = list;
        if (!ta_list_define(state, &item)) return false;
    }
    return ta_list_finish(state, list, length);
}

bool ta_bc_array_join(ta_tinyscript_executor *state, ta_bc_binary_op *op)
{
    const ta_array *array = ta_array_at(state, (double)(uint32_t)op->left.bits);
    if (!array || array->sparse || array->length != array->count || array->has_own_accessors)
        return false;
    uint32_t count = array->length;
    static const uint8_t comma_units[2] = {',', 0};
    ta_bytes separator = {comma_units, sizeof comma_units};
    ta_string_view sep_view;
    uint8_t sep_kind = ta_tag_kind(op->right.bits);
    if (sep_kind == TA_STRING) {
        if (!ta_string_view_at(state, ta_unpack_scalar(op->right), &sep_view)) return false;
        separator = sep_view.units;
    } else if (sep_kind != TA_VOID) {
        return false; /* The native converts it, even for an empty array (23.1.3.18 step 4). */
    }
    if (count == 0u) {
        op->result = ta_pack_value(TA_STRING, (double)INT32_MIN);
        return true;
    }
    const uint64_t *values = ta_array_slots(array);
    if (count == 1u) {
        uint8_t first_kind = ta_tag_kind(values[0]);
        if (first_kind == TA_STRING) { op->result.bits = values[0]; return true; }
        if (first_kind == TA_VOID || first_kind == TA_NULL) {
            op->result = ta_pack_value(TA_STRING, (double)INT32_MIN);
            return true;
        }
        return false;
    }
    size_t total = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (i > 0u) {
            if (separator.length > SIZE_MAX - total) return false;
            total += separator.length;
        }
        uint8_t kind = ta_tag_kind(values[i]);
        if (kind == TA_STRING) {
            ta_string_view view;
            if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = values[i]}), &view)) return false;
            if (view.units.length > SIZE_MAX - total) return false;
            total += view.units.length;
        } else if (kind != TA_VOID && kind != TA_NULL) {
            return false;
        }
    }
    if (total == 0u) {
        op->result = ta_pack_value(TA_STRING, (double)INT32_MIN);
        return true;
    }
    if (total > UINT32_MAX) return false;
    ta_hot_state *hot = ta_hot(state);
    size_t needed = total + sizeof(ta_object) + 128u;
    if (hot->managed.capacity - hot->managed.used < needed) return false;
    uint8_t *units = ta_allocate(&hot->managed, total, 1);
    if (!units) return false;
    size_t cursor = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (i > 0u && separator.length > 0u) {
            ta_copy(units + cursor, separator.data, separator.length);
            cursor += separator.length;
        }
        if (ta_tag_kind(values[i]) == TA_STRING) {
            ta_string_view view;
            if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = values[i]}), &view)) return false;
            if (view.units.length > 0u) {
                ta_copy(units + cursor, view.units.data, view.units.length);
                cursor += view.units.length;
            }
        }
    }
    uint32_t id = hot->free_head;
    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
    hot->objects[-(ptrdiff_t)id] = ta_flat_string(units, (uint32_t)total);
    op->result = ta_pack_value(TA_STRING, -(double)id);
    return true;
}


/* The privileged intrinsics of the block 384 to 447, the leaves of the Array, TypedArray, Iterator,
 * collection and DisposableStack built-ins in bytecode (builtins/NAME.ts), each named in the
 * specification's wasm-intrinsics. */
/* Math.sumPrecise (21.3.2.34) as Shewchuk's exact summation over non-overlapping partials: the
 * partials an internal array of numbers, the overflow count (multiples of 2^1024), the state. */
enum { TA_SUM_EMPTY, TA_SUM_FINITE, TA_SUM_NOT_A_NUMBER, TA_SUM_PLUS_INFINITY, TA_SUM_MINUS_INFINITY };
typedef struct { ta_binary64 partials; double overflow; unsigned state; } ta_sum;
static const double ta_sum_half_max = 8.98846567431158e+307; /* 2^1023 */

static double ta_sum_magnitude(double value)
{
    return value < 0 ? -value : value;
}

static double ta_sum_partial(const ta_tinyscript_executor *state, const ta_array *partials, uint32_t index)
{
    return ((ta_binary64){.bits = ta_array_element(state, partials, index)}).number;
}

static bool ta_sum_store(ta_tinyscript_executor *state, ta_array *partials, const ta_map_pair *pair)
{
    return ta_array_put(state, partials, pair) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* One value into the partials: x + each partial as an exact (hi, lo), the nonzero los kept in order,
 * an overflow to infinity taken out as a multiple of 2^1024. */
static bool ta_sum_add(ta_tinyscript_executor *state, ta_sum *sum, double value)
{
    unsigned now = sum->state;
    if (now == TA_SUM_NOT_A_NUMBER) return true;
    if (value != value) now = TA_SUM_NOT_A_NUMBER;
    else if (value - value != 0) /* An infinity. */
        now = now == (value > 0 ? TA_SUM_MINUS_INFINITY : TA_SUM_PLUS_INFINITY) ? TA_SUM_NOT_A_NUMBER :
            value > 0 ? TA_SUM_PLUS_INFINITY : TA_SUM_MINUS_INFINITY;
    else if (now < TA_SUM_NOT_A_NUMBER && (value != 0 || 1 / value > 0)) { /* -0 adds nothing. */
        now = TA_SUM_FINITE;
        ta_array *partials = ta_new_array_at(state, ta_unpack_scalar(sum->partials));
        if (!partials) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        uint32_t count = partials->length, used = 0;
        double x = value;
        for (uint32_t i = 0; i < count; ++i) {
            double y = ta_sum_partial(state, partials, i);
            if (ta_sum_magnitude(x) < ta_sum_magnitude(y)) { double swap = x; x = y; y = swap; }
            double hi = x + y, lo = y - (hi - x);
            if (hi - hi != 0) {
                double sign = hi > 0 ? 1 : -1;
                sum->overflow += sign;
                x = (x - sign * ta_sum_half_max) - sign * ta_sum_half_max;
                if (ta_sum_magnitude(x) < ta_sum_magnitude(y)) { double swap = x; x = y; y = swap; }
                hi = x + y;
                lo = y - (hi - x);
            }
            if (lo != 0 && !ta_sum_store(state, partials, &(ta_map_pair){.key = ta_index_key(used++), .value = ((ta_binary64){.number = lo}).bits}))
                return false;
            x = hi;
        }
        if (x != 0 && !ta_sum_store(state, partials, &(ta_map_pair){.key = ta_index_key(used++), .value = ((ta_binary64){.number = x}).bits}))
            return false;
        ta_array_resize(partials, used); /* The partials past the kept ones dropped; none is permanent. */
    }
    sum->state = now;
    return true;
}

/* The partials' sum rounded once, with the overflow's multiples of 2^1024 in it. */
static bool ta_sum_result(ta_tinyscript_executor *state, const ta_sum *sum, double *result)
{
    double infinity = ta_binary64_infinity();
    if (sum->state != TA_SUM_FINITE) {
        *result = sum->state == TA_SUM_NOT_A_NUMBER ? ta_binary64_nan() : sum->state == TA_SUM_PLUS_INFINITY ? infinity :
            sum->state == TA_SUM_MINUS_INFINITY ? -infinity : -0.0;
        return true;
    }
    const ta_array *partials = ta_array_at(state, ta_unpack_scalar(sum->partials));
    if (!partials) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double overflow = sum->overflow, hi = 0, lo = 0;
    int64_t n = (int64_t)partials->length - 1;
    double pending = 0; /* A lo the overflow's rounding gave back, read as the partial above n. */
    bool has_pending = false;
    if (overflow != 0) {
        double next = n >= 0 ? ta_sum_partial(state, partials, (uint32_t)n) : 0;
        --n;
        if (overflow > 1 || overflow < -1 || (overflow > 0 && next > 0) || (overflow < 0 && next < 0)) {
            *result = overflow > 0 ? infinity : -infinity;
            return true;
        }
        double big = overflow * ta_sum_half_max, half = next / 2;
        hi = big + half;
        lo = (half - (hi - big)) * 2;
        double below = n >= 0 ? ta_sum_partial(state, partials, (uint32_t)n) : 0;
        if (hi * 2 == infinity) {
            *result = hi == ta_sum_half_max && lo == -9.9792015476736e+291 && n >= 0 && below < 0 ? 1.7976931348623157e+308 : infinity;
            return true;
        }
        if (hi * 2 == -infinity) {
            *result = hi == -ta_sum_half_max && lo == 9.9792015476736e+291 && n >= 0 && below > 0 ? -1.7976931348623157e+308 : -infinity;
            return true;
        }
        if (lo != 0) { pending = lo; has_pending = true; lo = 0; }
        hi *= 2;
    }
    /* The partials from the top: partials[n] then lower, the pending lo first when there is one. */
    double partial_at_n = 0;
    for (;;) {
        double y;
        if (has_pending) { y = pending; has_pending = false; }
        else if (n >= 0) { y = ta_sum_partial(state, partials, (uint32_t)n); --n; }
        else break;
        double x = hi;
        hi = x + y;
        lo = y - (hi - x);
        if (lo != 0) break;
    }
    if (n >= 0) partial_at_n = ta_sum_partial(state, partials, (uint32_t)n);
    if (n >= 0 && ((lo < 0 && partial_at_n < 0) || (lo > 0 && partial_at_n > 0))) {
        double y = lo * 2, x = hi + y;
        if (y == x - hi) hi = x;
    }
    *result = hi;
    return true;
}

/* math_sum_list(values) (builtins/iterator.ts, iterSum): the exact sum of an internal list of Numbers. */
static bool ta_sum_list_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 values = ta_pop_slot(state);
    if (ta_tag_kind(values.bits) != TA_ARRAY) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, values) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_sum sum = {ta_pack_value(TA_ARRAY, ta_pop(state)), 0, TA_SUM_EMPTY};
    if (!ta_push_slot(state, sum.partials)) return false; /* Both lists kept reachable while the sum runs. */
    for (uint32_t i = 0;; ++i) {
        const ta_array *list = ta_array_at(state, ta_unpack_scalar(values));
        if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= list->length) break;
        if (!ta_sum_add(state, &sum, ((ta_binary64){.bits = ta_array_element(state, list, i)}).number)) return false;
    }
    double result;
    if (!ta_sum_result(state, &sum, &result)) return false;
    ta_drop(state, 2);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
}

bool ta_arrays_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    switch (intrinsic) {
    case TA_INTRINSIC_DISP_LIST: return ta_disposable_list_intrinsic(state);
    case TA_INTRINSIC_DISP_SUPPRESSED: return ta_disposable_suppressed_intrinsic(state);
    case TA_INTRINSIC_ARR_SYMBOL: /* arr_symbol(id): the well-known symbol whose id (ta_well_known_id) is given. */
        return ta_push_slot(state, ta_pack_value(TA_SYMBOL, (int32_t)ta_pop_slot(state).number));
    case TA_INTRINSIC_ARR_RANGE_ERROR: { /* arr_range_error(message): throws a RangeError of the running realm. */
        ta_binary64 message = ta_pop_slot(state);
        if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_RANGEERROR, {&message, 1}, ta_pack_value(TA_VOID, 0)})) return false;
        return ta_throw_pending(state, ta_pop_slot(state));
    }
    case TA_INTRINSIC_ARR_IS_CONSTRUCTOR: { /* arr_is_constructor(value): IsConstructor. */
        ta_binary64 value = ta_pop_slot(state);
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_callable(value) && ta_constructs(state, value)));
    }
    case TA_INTRINSIC_ARR_JOINING: /* arr_joining(value): arrElements joins it below (ta_array_joining). */
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_array_joining(state, ta_pop_slot(state))));
    case TA_INTRINSIC_ARR_OTHER_REALM_ARRAY: /* arr_other_realm_array(value): another realm's %Array% (ta_other_realm_array). */
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_other_realm_array(state, ta_pop_slot(state))));
    case TA_INTRINSIC_TA_VIEW_DEFAULT: return ta_view_default_intrinsic(state);
    case TA_INTRINSIC_TA_TYPED_CREATE: return ta_typed_create_intrinsic(state);
    case TA_INTRINSIC_TA_TYPED_CHECK: return ta_typed_check_intrinsic(state);
    case TA_INTRINSIC_TA_TYPED_COPY: return ta_typed_copy_intrinsic(state);
    case TA_INTRINSIC_MATH_SUM_LIST: return ta_sum_list_intrinsic(state);
    case TA_INTRINSIC_TA_VIEW_CHECK: return ta_view_check_intrinsic(state);
    case TA_INTRINSIC_TA_VIEW_COPY: return ta_view_copy_intrinsic(state);
    case TA_INTRINSIC_ARR_KIND: /* arr_kind(value): its tag's kind (TA_PROXY, TA_ARRAY, ...), as a number. */
        return ta_push_slot(state, (ta_binary64){.number = ta_tag_kind(ta_pop_slot(state).bits)});
    case TA_INTRINSIC_ARR_NATIVE: { /* arr_native(path): the realm's static built-in of that path ("Reflect.defineProperty"). */
        ta_string_view path;
        if (!ta_string_view_at(state, ta_unpack_scalar(ta_pop_slot(state)), &path)) return false;
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i)
            if (ta_equals_ascii(path.units, ta_text(ta_static_functions[i].path)))
                return ta_push_realm_native(state, ta_static_functions[i].id);
        /* The prototype methods and constructors the built-ins call as the realm's, never as the program's. */
        static const struct { const char *path; uint16_t id; } methods[] = {
            {"Object.prototype.toString", TA_NATIVE_TOSTRING}, {"Object.prototype.isPrototypeOf", TA_NATIVE_ISPROTOTYPEOF},
            {"RegExp", TA_NATIVE_GLOBAL_REGEXP}, {"Number", TA_NATIVE_GLOBAL_NUMBER},
        };
        for (size_t i = 0; i < sizeof methods / sizeof methods[0]; ++i)
            if (ta_equals_ascii(path.units, ta_text(methods[i].path))) return ta_push_realm_native(state, methods[i].id);
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    default:
        if ((intrinsic >= TA_INTRINSIC_COLL_SET_VALUE && intrinsic <= TA_INTRINSIC_COLL_SET_PUT) || intrinsic == TA_INTRINSIC_COLL_GROUP ||
            intrinsic == TA_INTRINSIC_COLL_ENTRY || intrinsic == TA_INTRINSIC_COLL_PUT)
            return ta_collection_intrinsic(state, intrinsic);
        if (intrinsic >= TA_INTRINSIC_ARR_ITER_READ && intrinsic <= TA_INTRINSIC_ARR_ITER_ANSWER) return ta_array_iterator_intrinsic(state, intrinsic);
        if (intrinsic >= TA_INTRINSIC_ITER_HELPER_MAKE && intrinsic <= TA_INTRINSIC_ITER_RESULT) return ta_iterator_helper_intrinsic(state, intrinsic);
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
