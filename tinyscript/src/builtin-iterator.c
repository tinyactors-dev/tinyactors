/* Built-in iterators: iterator records, advancing array, string, map and set iterators, iterator
 * prototypes. */
#include "builtin.h"

/* Whether a chain's parent may be remembered by ta_array_iterator_chain_native: the image's objects
 * copy on a write, and a session record or array must be marked a prototype so a write to it moves
 * field_epoch. */
static bool ta_array_iterator_parent_cacheable(ta_tinyscript_executor *state, uint64_t parent)
{
    uint32_t ref = (uint32_t)parent;
    if (ta_image_handle(ref)) return true;
    uint8_t kind = ta_tag_kind(parent);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ref);
        return array && array->is_prototype;
    }
    if (kind == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ref);
        return record && record->is_prototype;
    }
    return false;
}

/* Whether the chain from parent gives the intrinsic Array.prototype.values as @@iterator and
 * %ArrayIteratorPrototype%.next is the intrinsic step, cached while no prototype has been written
 * since (field_epoch, or shared_epoch when the chain and the iterator prototype are the image's). */
static bool ta_array_iterator_chain_native(ta_tinyscript_executor *state, uint64_t parent)
{
    ta_hot_state *hot = ta_hot(state);
    if (hot->array_iterator_chain.parent == parent && ta_cache_epoch_valid(hot, hot->array_iterator_chain.epoch))
        return hot->array_iterator_chain.native;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_binary64 holder = {.bits = parent};
    bool found = ta_chain_lookup(state, (ta_key_query){holder, &key}, &method) || ta_proxy_parent(state, holder, &method);
    bool native = found && method == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits;
    if (native) {
        ta_array_iterator_facts facts;
        ta_array_iterator_facts_get(state, &facts);
        native = facts.next;
    }
    if (ta_array_iterator_parent_cacheable(state, parent)) {
        uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
        bool shared = ta_image_handle((uint32_t)parent) && species && ta_image_handle(species);
        hot->array_iterator_chain.parent = parent;
        hot->array_iterator_chain.epoch = shared ? hot->shared_epoch : hot->field_epoch;
        hot->array_iterator_chain.native = native;
    }
    return native;
}

/* The running realm's %ArrayIteratorPrototype% facts, shared by guarded array iteration and
 * array_pristine: its own next is the intrinsic step, it has an own return and an own numeric key.
 * Not materialized means all intrinsic (next, no return, keyless); a handle with no record answers
 * all false. Remembered while no prototype has been written since (field_epoch, or shared_epoch when
 * the prototype is an image's); a session record is remembered only once marked a prototype. */
void ta_array_iterator_facts_get(ta_tinyscript_executor *state, ta_array_iterator_facts *facts)
{
    uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!species) {
        *facts = (ta_array_iterator_facts){true, false, false};
        return;
    }
    ta_hot_state *hot = ta_hot(state);
    if (hot->array_iterator.prototype == species && ta_cache_epoch_valid(hot, hot->array_iterator.epoch)) {
        *facts = (ta_array_iterator_facts){hot->array_iterator.next, hot->array_iterator.returning, hot->array_iterator.keyed};
        return;
    }
    const ta_record *prototype = ta_record_at(state, species);
    if (!prototype) {
        *facts = (ta_array_iterator_facts){false, false, false};
        return;
    }
    ta_key next = ta_fixed_key(TA_FIELD_NEXT), returning = ta_return_key();
    uint64_t raw = 0;
    bool next_native = ta_record_own(prototype, &next, &raw) && raw == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_ITERATOR_NEXT).bits;
    bool has_return = ta_record_own(prototype, &returning, &raw);
    bool keyed = ta_record_has_numeric_key(prototype);
    *facts = (ta_array_iterator_facts){next_native, has_return, keyed};
    if (ta_image_handle(species) || prototype->is_prototype) {
        hot->array_iterator.prototype = species;
        hot->array_iterator.epoch = ta_chain_epoch(hot, species);
        hot->array_iterator.next = next_native;
        hot->array_iterator.returning = has_return;
        hot->array_iterator.keyed = keyed;
    }
}

/* Whether an array's iteration is the native one: its @@iterator resolves to
 * %Array.prototype.values%, and %ArrayIteratorPrototype%.next is still the intrinsic step. No
 * guest code runs: an accessor, a proxy or a replaced method fails the comparison and takes the
 * ordinary protocol. A dense array has no own @@iterator; a sparse array's own is read first. */
bool ta_array_native_iteration(ta_tinyscript_executor *state, const ta_array *array)
{
    if (__builtin_expect(array->sparse != NULL, 0)) {
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (ta_array_own(array, &key, &method)) {
            if (method != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits) return false;
            ta_array_iterator_facts facts;
            ta_array_iterator_facts_get(state, &facts);
            return facts.next;
        }
    }
    return ta_array_iterator_chain_native(state, ta_array_parent(state, array));
}

bool ta_string_iter_element(ta_tinyscript_executor *state)
{
    double index = ta_pop(state);
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text) || !(index >= 0 && index < (double)(text.units.length / 2)) ||
        (uint32_t)index != index) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t cursor = (size_t)index * 2;
    return ta_push(state, (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor));
}

bool ta_iterator_make(ta_tinyscript_executor *state)
{
    unsigned mode = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 source = ta_pop_slot(state);
    uint8_t kind = ta_tag_kind(source.bits);
    double ref = ta_unpack_scalar(source);
    if (mode == TA_ITER_CLOSE_CHECK) {
        ta_generator_record *generator = kind == TA_RECORD ? ta_generator_at(state, ref) : NULL;
        if (generator && (generator->flags & TA_GEN_THREW)) {
            generator->flags &= (uint8_t)~TA_GEN_THREW;
            return ta_push(state, 0);
        }
        return ta_push(state, 1);
    }
    if (mode == TA_ITER_ARRAY_CHECK) {
        if (kind != TA_ARRAY) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        const ta_array *array = ta_array_at(state, ref);
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ta_array_native_iteration(state, array) ? 1 : 0);
    }
    if (mode == TA_ITER_FOR_OF) {
        if (kind == TA_RECORD) {
            const ta_generator_record *generator = ta_generator_at(state, ref);
            if (generator && !generator->async_state) {
                ta_key iter_key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), next_key = ta_fixed_key(TA_FIELD_NEXT);
                uint64_t iter_method = ta_tag_prefix(TA_VOID), next_method = ta_tag_prefix(TA_VOID);
                if (ta_chain_lookup(state, (ta_key_query){source, &iter_key}, &iter_method) &&
                    iter_method == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ITERATOR_ITERATOR).bits &&
                    ta_chain_lookup(state, (ta_key_query){source, &next_key}, &next_method) &&
                    next_method == ta_pack_value(TA_NATIVE, TA_NATIVE_GENERATOR_NEXT).bits)
                    return ta_push(state, -(double)(int32_t)ref - 2.0);
            }
        }
        mode = TA_ITER_PROTOCOL;
    }
    if (mode == TA_ITER_PROTOCOL) {
        if (kind != TA_STRING && kind != TA_ARRAY && kind != TA_ITERATOR && !ta_collection_type(kind)) return ta_push(state, 0);
        /* An array's @@iterator may be its own or a replaced Array.prototype's: GetIterator then
         * calls it, so only %Array.prototype.values% takes the built-in iterator. */
        if (kind == TA_ARRAY) {
            const ta_array *array = ta_array_at(state, ref);
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_array_native_iteration(state, array)) return ta_push(state, 0);
        }
        mode = TA_ITER_DEFAULT;
    }
    bool empty = mode == TA_ITER_OPTIONAL && (kind == TA_VOID || kind == TA_NULL);
    if (mode == TA_ITER_OPTIONAL) mode = TA_ITER_DEFAULT;
    if (mode > TA_ITER_ENTRIES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (kind == TA_ITERATOR && mode == TA_ITER_DEFAULT)
        return ta_iterator_object(state, ref) ? ta_push(state, ref) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_collection_type(kind)) {
        ta_ordered_table *table = ta_table_at(state, ref, kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_table_observe(table, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (kind == TA_ARRAY) {
        if (!ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (kind == TA_STRING && mode == TA_ITER_DEFAULT) {
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (!empty) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode == TA_ITER_DEFAULT) mode = kind == TA_MAP ? TA_ITER_ENTRIES : TA_ITER_VALUES;
    ta_iterator *iterator = ta_allocate(ta_heap_arena(state), sizeof *iterator, _Alignof(ta_iterator));
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *iterator = (ta_iterator){.receiver = ref, .source = kind, .mode = (uint8_t)mode, .done = empty, .current = ta_tag_prefix(TA_VOID)};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = iterator}) && ta_realm_iterator(state);
}

/* A built-in values Array Iterator positioned at index, for a proven-array for-of's close. The
 * guard already checked the array and its native iteration, so the source is an actual array and
 * the index is the loop's full-width next position (a Number, never truncated to an i32 mode). */
static bool ta_array_iterator_at(ta_tinyscript_executor *state)
{
    double index = ta_pop(state);
    ta_binary64 source = ta_pop_slot(state);
    double ref = ta_unpack_scalar(source);
    if (ta_tag_kind(source.bits) != TA_ARRAY || !ta_array_at(state, ref) ||
        !(index >= 0 && index <= (double)UINT32_MAX) || (double)(uint32_t)index != index)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *iterator = ta_allocate(ta_heap_arena(state), sizeof *iterator, _Alignof(ta_iterator));
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *iterator = (ta_iterator){.receiver = ref, .source = TA_ARRAY, .mode = TA_ITER_VALUES,
        .index = (uint64_t)index, .current = ta_tag_prefix(TA_VOID)};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = iterator}) && ta_realm_iterator(state);
}

bool ta_iterator_pair(ta_tinyscript_executor *state, uint64_t key, uint64_t value)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    uint64_t *elements = ta_allocate(ta_heap_arena(state), 2 * sizeof *elements, _Alignof(uint64_t));
    if (!array || !elements) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    elements[0] = key;
    elements[1] = value;
    *array = (ta_array){.length = 2, .count = 2, .capacity = 2, .values = elements};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

unsigned ta_iterator_next_id(const ta_iterator *it)
{
    if (it->array_like && it->source != TA_REGEXPSTRING) return TA_NATIVE_ARRAY_ITERATOR_NEXT;
    return it->source < sizeof ta_iterator_next_ids / sizeof ta_iterator_next_ids[0] ? ta_iterator_next_ids[it->source] : 0;
}

/* An array iterator's next element is an index getter: the step stops before it, holding its
 * accessor in current, and answers false with no error, so a step that cannot call it falls back
 * (the register step) or refuses (ta_iterator_getter). */
static bool ta_iterator_meets_getter(ta_iterator *it, uint64_t accessor)
{
    it->current = accessor;
    return false;
}

bool ta_iterator_getter(const ta_iterator *it)
{
    return !it->done && it->mode != TA_ITER_KEYS && ta_tag_kind(it->current) == TA_ACCESSOR;
}

bool ta_iterator_next_getter(ta_tinyscript_executor *state, ta_binary64 receiver, ta_index_getter *getter)
{
    *getter = (ta_index_getter){.result = true};
    const ta_object *object = ta_tag_kind(receiver.bits) == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(receiver)) : NULL;
    ta_iterator *it = object ? object->value.iterator : NULL;
    if (!it || it->done || it->mode == TA_ITER_KEYS || it->source == TA_REGEXPSTRING || (!it->array_like && it->source != TA_ARRAY))
        return true;
    ta_binary64 source = ta_pack_value(it->source, it->receiver);
    uint64_t length, value;
    if (!ta_array_like_length(state, source, &length)) return false;
    if (it->index >= length) return true;
    if (!ta_array_like_index(state, (ta_index_read){.receiver = source, .index = it->index, .getter = true}, &value)) return false;
    if (ta_tag_kind(value) != TA_ACCESSOR) return true;
    getter->accessor = value;
    getter->index = (double)it->index++;
    return true;
}

bool ta_iterator_advance(ta_tinyscript_executor *state, ta_iterator *it)
{
    if (it->done) return true;
    uint64_t key = 0, value = 0;
    if (it->array_like) {
        if (__builtin_expect(it->source == TA_REGEXPSTRING, 0)) return ta_regexp_string_next(state, it);
        /* A proxy's length and element are its traps', a length getter is guest code: false, with no
         * error and no getter taken, and the caller's step starts the driver (ta_array_step_by_driver). */
        if (__builtin_expect(ta_array_step_by_driver(state, it), 0)) return false;
        uint64_t length;
        if (!ta_array_like_length(state, ta_pack_value(it->source, it->receiver), &length)) return false;
        /* A typed array whose buffer was detached reads as empty, and its iterator throws (23.1.5.1). */
        if (!length && ta_detached_view(state, ta_pack_value(it->source, it->receiver))) return ta_detached_error(state);
        if (it->index >= length) it->done = true;
        else {
            key = ta_index_key((double)it->index).bits;
            if (it->mode != TA_ITER_KEYS &&
                !ta_array_like_index(state, (ta_index_read){.receiver = ta_pack_value(it->source, it->receiver), .index = it->index, .getter = true}, &value)) return false;
            if (__builtin_expect(ta_tag_kind(value) == TA_ACCESSOR, 0)) return ta_iterator_meets_getter(it, value);
            ++it->index;
        }
    } else if (it->source == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, it->receiver);
        if (it->index >= array->length) it->done = true;
        else {
            key = (ta_binary64){.number = (double)it->index}.bits;
            /* A dense element is its value unless the array was given an accessor (defineProperty);
             * a hole reads the prototype chain, where a getter may answer. */
            if (it->mode == TA_ITER_KEYS) {}
            else if (__builtin_expect(!array->sparse && it->index < array->count && !array->has_own_accessors, 1))
                value = array->values[it->index];
            else {
                value = ta_array_element(state, array, (double)it->index);
                if (ta_tag_kind(value) == TA_ACCESSOR) return ta_iterator_meets_getter(it, value);
            }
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

/* CreateIterResultObject (7.4.14): pushes the handle of { value, done }. */
bool ta_iteration_result(ta_tinyscript_executor *state, ta_binary64 value, bool done)
{
    const ta_record_shape *shape = ta_iterator_result_layout(state);
    if (!shape) return false;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_peek(state, 0)->number);
    record->field_count = TA_RECORD_SHAPED;
    record->compact.shape = shape;
    record->compact.values[0] = value.bits;
    record->compact.values[1] = ta_pack_value(TA_BOOLEAN, done).bits;
    record->compact.overflow = NULL;
    return true;
}

static bool ta_iteration_record(ta_tinyscript_executor *state, const ta_iterator *it)
{
    return ta_iteration_result(state, (ta_binary64){.bits = it->current}, it->done);
}

bool ta_iter_instruction(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ITER_MAKE) return ta_iterator_make(state);
    if (intrinsic == TA_INTRINSIC_ARRAY_ITERATOR_AT) return ta_array_iterator_at(state);
    double ref = ta_pop(state);
    if (intrinsic == TA_INTRINSIC_ITER_RESULT_DONE || intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE) {
        /* Old images specialized these reads. The done import returns i32
         * truth, whereas value returns the current tagged property. */
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_key key = ta_fixed_key(intrinsic == TA_INTRINSIC_ITER_RESULT_DONE ? TA_FIELD_DONE : TA_FIELD_VALUE);
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, (ta_record_key){record, &key}, &value.bits);
        if (!ta_push_slot(state, value)) return false;
        return intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE || ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH);
    }
    /* A for-of that follows the protocol holds 0, -1 or -2 for its built-in iterator (TA_ITER_PROTOCOL);
     * a sync generator fast path holds -(handle + 2) <= -3 (TA_ITER_FOR_OF). */
    if (intrinsic == TA_INTRINSIC_ITER_STEP) {
        if (ref <= -3)
            return ta_generator_resume(state, &(ta_generator_call){ta_pack_value(TA_RECORD, -(ref + 2.0)),
                ta_pack_value(TA_VOID, 0), TA_NATIVE_GENERATOR_NEXT, false, TA_RETURN_GENERATOR_VALUE});
        if (ref == 0 || ref == -1 || ref == -2) return ta_push_slot(state, (ta_binary64){.bits = ta_tag_prefix(0)});
    }
    const ta_object *object = ta_iterator_object(state, ref);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    if (__builtin_expect(it->array_like, 0) && ta_array_step_by_driver(state, it)) {
        /* Its length and element are Gets, the proxy's traps: a for-of's step runs them on the driver.
         * ta_call_native answers a next() call before it comes here. */
        if (intrinsic != TA_INTRINSIC_ITER_STEP) return ta_unsupported(state, "an array iterator's next() over a Proxy, outside a call");
        return ta_array_step_start(state, &(ta_array_step){ta_pack_value(TA_ITERATOR, ref), TA_ARRAY_STEP_VALUE, false, TA_RETURN_PLAIN});
    }
    if (__builtin_expect(it->source == TA_REGEXPSTRING, 0) && ta_regexp_string_guest(state, it)) {
        /* The matcher's exec is the program's: a for-of's step calls it in bytecode. ta_call_native
         * answers a next() call before it comes here. */
        if (intrinsic != TA_INTRINSIC_ITER_STEP) return ta_unsupported(state, "a RegExp String Iterator's next() over a program's exec, outside a call");
        return ta_regexp_step_start(state, ta_pack_value(TA_ITERATOR, ref));
    }
    if (!ta_iterator_advance(state, it)) {
        if (!ta_iterator_getter(it)) return false;
        /* An index getter (CreateArrayIterator's Get): the step takes it, and its result is the value.
         * ta_call_native answers a guest next() before it comes here. */
        if (intrinsic != TA_INTRINSIC_ITER_STEP) return ta_unsupported(state, "an iterator's next() over an index getter");
        ta_index_getter getter = {.accessor = it->current, .index = (double)it->index++};
        it->current = ta_tag_prefix(TA_VOID);
        return ta_iterator_call_getter(state, it, getter);
    }
    if (intrinsic == TA_INTRINSIC_ITER_STEP) return ta_push_slot(state, (ta_binary64){.bits = it->done ? ta_tag_prefix(0) : it->current});
    return ta_iteration_record(state, it);
}

/* Species prototypes are shared across iterators. Only guest-visible iterator
 * objects need a property record. Internal traversal needs just the cursor. */
unsigned ta_iterator_family(const ta_iterator *it)
{
    if (it->source == TA_REGEXPSTRING) return 4;
    if (it->array_like || it->source == TA_ARRAY) return 0;
    if (it->source == TA_MAP) return 1;
    if (it->source == TA_SET) return 2;
    return 3;
}

/* %IteratorPrototype% and a family's prototype (ta_iterator_family) over it. */
bool ta_ensure_iterator_species(ta_tinyscript_executor *state, unsigned family)
{
    if (!ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)) {
        if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        ta_record *base = ta_new_record_at(state, ta_pop(state));
        if (!ta_hidden_field(state, base, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ITERATOR_ITERATOR)}) ||
            !ta_hidden_field(state, base, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_DISPOSE), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ITERATOR_DISPOSE)})) return false;
        /* The iterator helpers' methods (27.1.4), run in bytecode (iterator-guest.c, builtins/iterator.ts). */
        static const uint32_t helpers[] = {
            TA_NATIVE_PROTO_ITERATOR_MAP, TA_NATIVE_PROTO_ITERATOR_FILTER, TA_NATIVE_PROTO_ITERATOR_TAKE, TA_NATIVE_PROTO_ITERATOR_DROP,
            TA_NATIVE_PROTO_ITERATOR_FLATMAP, TA_NATIVE_PROTO_ITERATOR_REDUCE, TA_NATIVE_PROTO_ITERATOR_TOARRAY,
            TA_NATIVE_PROTO_ITERATOR_FOREACH, TA_NATIVE_PROTO_ITERATOR_SOME, TA_NATIVE_PROTO_ITERATOR_EVERY, TA_NATIVE_PROTO_ITERATOR_FIND,
            TA_NATIVE_PROTO_ITERATOR_JOIN, TA_NATIVE_PROTO_ITERATOR_INCLUDES, TA_NATIVE_PROTO_ITERATOR_CHUNKS, TA_NATIVE_PROTO_ITERATOR_WINDOWS,
        };
        for (size_t i = 0; i < sizeof helpers / sizeof helpers[0]; ++i)
            if (!ta_hidden_field(state, base, (ta_property_entry){.key = ta_native_key(helpers[i]), .value = ta_pack_value(TA_NATIVE, helpers[i])}))
                return false;
        /* get and set [Symbol.toStringTag] (27.1.4.14) and constructor (27.1.2.1): accessors, so a frozen
         * Iterator.prototype does not stop an iterator prototype over it from taking properties of its own. */
        uint32_t base_id = base->identity;
        ta_accessor_descriptor tag = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ITERATOR_TOSTRINGTAG), ta_pack_value(TA_NATIVE, TA_NATIVE_SET_ITERATOR_TOSTRINGTAG)};
        ta_accessor_descriptor ctor = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ITERATOR_CONSTRUCTOR), ta_pack_value(TA_NATIVE, TA_NATIVE_SET_ITERATOR_CONSTRUCTOR)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = tag}) ||
            !ta_hidden_field(state, ta_new_record_at(state, base_id), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG), .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}) ||
            !ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = ctor}) ||
            !ta_hidden_field(state, ta_new_record_at(state, base_id), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
            return false;
        ta_set_well_known(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE, base_id);
        ta_mark_prototype(state, ta_pack_value(TA_RECORD, base_id));
    }
    if (ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES + family)) return true;
    static const char *const labels[] = {"Array Iterator", "Map Iterator", "Set Iterator", "String Iterator", "RegExp String Iterator"};
    static const uint8_t sources[] = {TA_ARRAY, TA_MAP, TA_SET, TA_STRING, TA_REGEXPSTRING};
    if (!ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)), NULL)) return false;
    ta_record *species = ta_new_record_at(state, ta_pop(state));
    if (!ta_hidden_field(state, species, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_NEXT), .value = ta_pack_value(TA_NATIVE, ta_iterator_next_ids[sources[family]])}) ||
        !ta_ascii_value(state, ta_text(labels[family]))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, species, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    ta_set_well_known(state, TA_WELL_KNOWN_ITERATOR_SPECIES + family, species->identity);
    ta_mark_prototype(state, ta_pack_value(TA_RECORD, species->identity));
    return true;
}

bool ta_iterator_tag(ta_tinyscript_executor *state, const ta_method_call *call)
{
    if (call->id == TA_NATIVE_GET_ITERATOR_TOSTRINGTAG) return ta_ascii_value(state, ta_text("Iterator"));
    if (call->id == TA_NATIVE_GET_ITERATOR_CONSTRUCTOR) return ta_push_slot(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ITERATOR));
    ta_key key = call->id == TA_NATIVE_SET_ITERATOR_CONSTRUCTOR ? ta_fixed_key(TA_FIELD_CONSTRUCTOR) : ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    return ta_set_ignoring_prototype(state, &(ta_ignoring_set){call->receiver, call->argument,
        ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE), key});
}

/* Set(this, p, v, true) on an own accessor of p whose setter is a setter that ignores prototype
 * properties too: a realm's function object for one, or the shared native its realm's home object
 * holds. It runs in its realm: on that realm's home object it refuses with that realm's TypeError; on
 * any other it finds this same accessor again and calls itself without end, whose end is a RangeError.
 * A guest setter runs guest code, which a native does not. */
static bool ta_ignoring_accessor(ta_tinyscript_executor *state, const ta_ignoring_set *set, ta_binary64 setter)
{
    if (ta_tag_kind(setter.bits) == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot set a property that has only a getter");
    const ta_bound_function *bound = ta_bound_at(state, setter);
    uint32_t owner = bound ? ta_realm_native(bound) : 0;
    ta_binary64 native = owner ? bound->target : setter;
    uint32_t id = ta_tag_kind(native.bits) == TA_NATIVE ? (uint32_t)ta_unpack_scalar(native) : 0;
    if (id != TA_NATIVE_SET_ERROR_STACK && id != TA_NATIVE_SET_ITERATOR_TOSTRINGTAG && id != TA_NATIVE_SET_ITERATOR_CONSTRUCTOR)
        return ta_unsupported(state, "a prototype's setter on an object whose own property is an accessor (a native calls no guest code)");
    uint32_t home_id = id == TA_NATIVE_SET_ERROR_STACK ? TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR : TA_WELL_KNOWN_ITERATOR_PROTOTYPE;
    uint32_t object = ta_tag_kind(set->object.bits) == TA_RECORD ? (uint32_t)ta_unpack_scalar(set->object) : 0;
    uint32_t caller;
    if (!ta_enter_realm(state, owner ? owner : ta_well_known_realm(state, home_id, object), &caller)) return false;
    /* Made here, so its constructor is this realm's; a language error would be made after the return. */
    bool home = object && object == ta_well_known_id(state, home_id);
    bool made = ta_ascii_value(state, ta_text(home ? "Cannot assign to a read only property of a prototype" :
        "Maximum call stack size exceeded"));
    ta_binary64 message = made ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0);
    made = made && ta_push(state, home ? TA_ERROR_TYPEERROR : TA_ERROR_RANGEERROR) && ta_push_slot(state, message) &&
        ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && ta_error_operation(state, TA_INTRINSIC_ERROR_NEW);
    ta_binary64 error = made ? ta_pack_value(TA_RECORD, ta_pop(state)) : ta_pack_value(TA_VOID, 0);
    if (!ta_leave_function_realm(state, caller) || !made) return false;
    return ta_throw_pending(state, error);
}

/* SetterThatIgnoresPrototypeProperties (27.1.4.14.1): the receiver gets a property of its own, as a
 * data property of the home object would if writable; the home object itself refuses. */
bool ta_set_ignoring_prototype(ta_tinyscript_executor *state, const ta_ignoring_set *set)
{
    ta_binary64 object = set->object, holder = object;
    uint8_t kind = ta_tag_kind(object.bits);
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "A prototype's setter called on a non-object");
    if (kind == TA_RECORD && ta_unpack_scalar(object) == set->home)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a read only property of a prototype");
    if (ta_proxy_object(state, object)) return ta_unsupported(state, "a prototype's setter given a Proxy (a native calls no guest code)");
    ta_key key = set->key;
    if (!ta_function_properties(state, &holder)) return false;
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_own_attributes_of(state, (ta_key_query){holder, &key}, &flags);
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE, .values = {[TA_DESC_VALUE] = set->value}};
    if (attributes == TA_PROPERTY_ABSENT) { /* CreateDataPropertyOrThrow. */
        input.fields |= (1u << TA_DESC_WRITABLE) | (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE);
        input.values[TA_DESC_WRITABLE] = input.values[TA_DESC_ENUMERABLE] = input.values[TA_DESC_CONFIGURABLE] = yes;
    } else { /* Set(this, p, v, true) on an own property: OrdinarySet writes its value. */
        uint64_t raw = 0;
        const ta_record *record = ta_tag_kind(holder.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(holder)) : NULL;
        ta_accessor_descriptor pair;
        if (record && ta_record_own(record, &key, &raw) && ta_tag_kind(raw) == TA_ACCESSOR && ta_accessor_pair(state, raw, &pair))
            return ta_ignoring_accessor(state, set, pair.set);
        if (!record || !ta_record_own(record, &key, &raw) || ta_tag_kind(raw) == TA_ACCESSOR)
            return ta_unsupported(state, "a prototype's setter on an object whose own property is an accessor (a native calls no guest code)");
        if (flags.read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a read only property");
    }
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, object, key, input})) return false;
    ta_drop(state, 1);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* An iterator's properties record over its family's prototype of the running realm. */
static bool ta_iterator_record(ta_tinyscript_executor *state, double handle)
{
    const ta_object *object = ta_iterator_object(state, handle);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned family = ta_iterator_family(object->value.iterator);
    if (!ta_ensure_iterator_species(state, family) ||
        !ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES + family)), NULL)) return false;
    uint32_t record = (uint32_t)ta_pop(state);
    ta_iterator_object(state, handle)->value.iterator->properties = record;
    return true;
}

bool ta_iterator_properties(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    double handle = ta_unpack_scalar(*receiver);
    const ta_object *object = ta_iterator_object(state, handle);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!object->value.iterator->properties) {
        /* Without one, its prototype is the program realm's (ta_parent_ref): made there. */
        uint32_t caller = 0;
        bool guest = __builtin_expect(ta_running_realm(state) != 0, 0);
        if (guest && !ta_enter_realm(state, 0, &caller)) return false;
        bool made = ta_iterator_record(state, handle);
        if (guest && !ta_leave_function_realm(state, caller)) return false;
        if (!made) return false;
    }
    *receiver = ta_pack_value(TA_RECORD, ta_iterator_object(state, handle)->value.iterator->properties);
    return true;
}

bool ta_guest_iterator(ta_tinyscript_executor *state)
{
    return ta_iterator_record(state, ta_unpack_scalar(*ta_peek(state, 0)));
}

/* %IteratorHelperPrototype% (27.1.2.1), over %IteratorPrototype%: next, return and @@toStringTag;
 * made once. Its handle in *handle. */
static bool ta_iterator_helper_prototype(ta_tinyscript_executor *state, uint32_t *handle)
{
    *handle = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_HELPER_PROTOTYPE);
    if (*handle) return true;
    if (!ta_ensure_iterator_species(state, 0) ||
        !ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)), NULL)) return false;
    ta_record *prototype = ta_new_record_at(state, ta_pop(state));
    ta_key next = ta_fixed_key(TA_FIELD_NEXT), close;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), &close) ||
        !ta_hidden_field(state, prototype, (ta_property_entry){.key = next, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ITERATOR_HELPER_NEXT)}) ||
        !ta_hidden_field(state, ta_new_record_at(state, prototype->identity), (ta_property_entry){.key = close,
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ITERATOR_HELPER_RETURN)})) return false;
    if (!ta_ascii_value(state, ta_text("Iterator Helper"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    *handle = prototype->identity;
    ta_set_well_known(state, TA_WELL_KNOWN_ITERATOR_HELPER_PROTOTYPE, *handle);
    return true;
}

/* %WrapForValidIteratorPrototype% (27.1.3.2.1.1), over %IteratorPrototype%: next and return; made
 * once. Its handle in *handle. */
static bool ta_wrap_iterator_prototype(ta_tinyscript_executor *state, uint32_t *handle)
{
    *handle = ta_well_known_id(state, TA_WELL_KNOWN_WRAP_ITERATOR_PROTOTYPE);
    if (*handle) return true;
    if (!ta_ensure_iterator_species(state, 0) ||
        !ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)), NULL)) return false;
    ta_record *prototype = ta_new_record_at(state, ta_pop(state));
    ta_key next = ta_fixed_key(TA_FIELD_NEXT), close;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), &close) ||
        !ta_hidden_field(state, prototype, (ta_property_entry){.key = next, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ITERATOR_WRAP_NEXT)}) ||
        !ta_hidden_field(state, ta_new_record_at(state, prototype->identity), (ta_property_entry){.key = close,
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ITERATOR_WRAP_RETURN)})) return false;
    *handle = prototype->identity;
    ta_set_well_known(state, TA_WELL_KNOWN_WRAP_ITERATOR_PROTOTYPE, *handle);
    return true;
}

bool ta_iterator_helper_make(ta_tinyscript_executor *state, const ta_binary64 *slots)
{
    uint32_t prototype;
    bool wrap = (unsigned)slots[TA_HELPER_KIND].number == TA_HELPER_WRAP;
    if (!(wrap ? ta_wrap_iterator_prototype(state, &prototype) : ta_iterator_helper_prototype(state, &prototype)) ||
        !ta_array_from_arguments(state, (ta_native_arguments){slots, TA_HELPER_SLOTS}, false)) return false;
    ta_binary64 list = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, prototype), list)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_ITERATOR_HELPER;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

uint64_t *ta_iterator_helper_slots(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_ITERATOR_HELPER) return NULL;
    ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
    ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(list)), ta_unpack_scalar(list));
    if (!array || array->sparse || array->count != TA_HELPER_SLOTS) return NULL;
    return array->values;
}

/* The leaves of builtins/iterator.ts's zip helper: iter_helper_make(kind, record) makes a helper of
 * that kind whose callback slot holds record, suspended at its start; iter_helper_state(helper,
 * state) sets its generator state; iter_result(value, done) is CreateIterResultObject. */
bool ta_iterator_helper_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 second = ta_pop_slot(state), first = ta_pop_slot(state), undefined = ta_pack_value(TA_VOID, 0);
    switch (intrinsic) {
    case TA_INTRINSIC_ITER_HELPER_MAKE: {
        const ta_binary64 slots[TA_HELPER_SLOTS] = {
            [TA_HELPER_UNDERLYING] = undefined, [TA_HELPER_NEXT] = undefined, [TA_HELPER_CALLBACK] = second,
            [TA_HELPER_COUNTER] = {.number = 0}, [TA_HELPER_KIND] = first, [TA_HELPER_STATE] = {.number = TA_HELPER_SUSPENDED_START},
            [TA_HELPER_INNER] = undefined, [TA_HELPER_INNER_NEXT] = undefined,
        };
        return ta_iterator_helper_make(state, slots);
    }
    case TA_INTRINSIC_ITER_HELPER_STATE: {
        uint64_t *slots = ta_iterator_helper_slots(state, first);
        if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        slots[TA_HELPER_STATE] = second.bits;
        return ta_push_slot(state, undefined);
    }
    case TA_INTRINSIC_ITER_RESULT:
        if (!ta_iteration_result(state, first, second.bits == ta_pack_value(TA_BOOLEAN, 1).bits)) return false;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* The leaves of builtins/array.ts's arrIterStep, an array iterator's step over a Proxy or a length
 * getter: arr_iter_read(iterator, field) reads its source (0), its next index (1) or its kind (2:
 * TA_ITER_KEYS, VALUES or ENTRIES); arr_iter_write(iterator, field, value) sets its next index (1),
 * its current value (2) or marks it done (3); arr_iter_answer(iterator, answer) gives the step's
 * answer, the iteration result for next() (TA_ARRAY_STEP_RESULT) or the value or the done marker for
 * a for-of's step. */
bool ta_array_iterator_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (intrinsic == TA_INTRINSIC_ARR_ITER_WRITE) value = ta_pop_slot(state);
    unsigned field = (unsigned)ta_pop_slot(state).number;
    ta_binary64 iterator = ta_pop_slot(state);
    const ta_object *object = ta_tag_kind(iterator.bits) == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(iterator)) : NULL;
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    switch (intrinsic) {
    case TA_INTRINSIC_ARR_ITER_READ:
        if (field == 0) return ta_push_slot(state, ta_pack_value(it->source, it->receiver));
        return ta_push_slot(state, (ta_binary64){.number = field == 1 ? (double)it->index : (double)it->mode});
    case TA_INTRINSIC_ARR_ITER_WRITE:
        if (field == 1) it->index = (uint64_t)value.number;
        else if (field == 2) it->current = value.bits;
        else {
            it->done = true;
            it->current = ta_tag_prefix(TA_VOID);
        }
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    default: /* TA_INTRINSIC_ARR_ITER_ANSWER */
        if (field == TA_ARRAY_STEP_VALUE) return ta_push_slot(state, (ta_binary64){.bits = it->done ? ta_tag_prefix(0) : it->current});
        if (!ta_iteration_result(state, (ta_binary64){.bits = it->current}, it->done)) return false;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    }
}

bool ta_array_step_by_driver(const ta_tinyscript_executor *state, const ta_iterator *it)
{
    if (!it->array_like || it->done || it->source == TA_REGEXPSTRING) return false;
    ta_binary64 source = ta_pack_value(it->source, it->receiver);
    if (ta_proxy_object(state, source)) return true;
    /* A length getter is guest code; a typed array's length is TypedArrayLength, never a Get. */
    if (it->source != TA_RECORD || !ta_has_guest_accessors(state)) return false;
    const ta_record *record = ta_record_at(state, it->receiver);
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw;
    return record && !ta_typed_indices(record) && ta_chain_lookup(state, (ta_key_query){source, &key}, &raw) &&
        ta_tag_kind(raw) == TA_ACCESSOR;
}
