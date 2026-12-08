/* Built-in Object and Reflect: instanceof, extensibility and integrity levels, property
 * descriptors, prototype changes, record operations. */
#include "builtin.h"

/* Whether ta_change_parent can set an object's prototype: an ordinary object, an array, a function
 * or a collection (whose properties record holds it). */
static bool ta_reparentable(ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    return kind == TA_RECORD || kind == TA_ARRAY || ta_callable(object) || ta_side_properties_type(kind);
}

bool ta_borrowed_tag(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) == TA_FUNCTION) {
        uint8_t callable = ta_function_info(state, receiver).callable_kind;
        if (callable == TA_JS_GENERATOR || callable == TA_JS_ASYNC || callable == TA_JS_ASYNC_GENERATOR) {
            ta_binary64 properties = receiver;
            if (!ta_function_properties(state, &properties)) return false;
        }
    }
    ta_arena *arena = ta_heap_arena(state);
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_writer writer = {storage, false};
    for (;;) {
        if (!ta_write_object_tag(state, receiver, &writer)) /* A refusal or a thrown error stays as it is. */
            return ta_hot(state)->status == TA_TINYSCRIPT_UNSUPPORTED || ta_hot(state)->pending_error ? false :
                ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!writer.failed || !ta_heap_room_grow(arena, storage)) break;
        writer.failed = false;
    }
    if (writer.failed || storage->length / 2 > INT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_heap_room_keep(arena, storage);
    storage->capacity = storage->length;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_prototype_test(ta_tinyscript_executor *state, ta_binary64 parent, ta_binary64 candidate)
{
    uint8_t child_kind = ta_tag_kind(candidate.bits), parent_kind = ta_tag_kind(parent.bits);
    if (!ta_object_type(child_kind)) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    const ta_object *proxy = ta_proxy_object(state, candidate);
    if (proxy) { /* A Proxy's [[GetPrototypeOf]]: its target's, unless a trap would run (d-proxy-slice). */
        ta_binary64 handler = proxy->value.proxy.handler;
        if (ta_tag_kind(handler.bits) == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform 'getPrototypeOf' on a proxy that has been revoked");
        ta_key key;
        if (!ta_ascii_value(state, ta_text("getPrototypeOf")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        uint64_t trap = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){handler, &key}, &trap);
        if (ta_tag_kind(trap) != TA_VOID && ta_tag_kind(trap) != TA_NULL)
            return ta_unsupported(state, "a Proxy's getPrototypeOf trap (not built yet)");
        candidate = proxy->value.proxy.target;
    }
    if (parent_kind == TA_NULL || parent_kind == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid prototype receiver");
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_ancestor(state, parent, ta_parent_ref(state, candidate))));
}

bool ta_instance_method(ta_tinyscript_executor *state)
{
    ta_binary64 constructor = (*ta_peek(state, 0));
    if (!ta_object_type(ta_tag_kind(constructor.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Right operand of instanceof must be an object");
    if (!ta_push_slot(state, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_HASINSTANCE)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    ta_binary64 *method = &(*ta_peek(state, 0));
    ta_binary64 ordinary = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE);
    if (method->bits == ordinary.bits || ta_tag_kind(method->bits) == TA_NULL || ta_tag_kind(method->bits) == TA_VOID)
        *method = ta_bound_at(state, constructor) ? ordinary : ta_pack_value(TA_VOID, 0);
    return true;
}

bool ta_ordinary_instance(ta_tinyscript_executor *state)
{
    ta_binary64 constructor = ta_pop_slot(state);
    ta_binary64 candidate = ta_pop_slot(state);
    uint8_t kind = ta_tag_kind(constructor.bits);
    if (kind != TA_NATIVE && kind != TA_FUNCTION)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Right operand of instanceof is not callable");
    if (!ta_object_type(ta_tag_kind(candidate.bits))) return ta_push(state, 0);
    if (!ta_push_slot(state, constructor) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_PROTOTYPE)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    ta_binary64 prototype = ta_pop_slot(state);
    if (!ta_object_type(ta_tag_kind(prototype.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor prototype must be an object");
    if (!ta_prototype_test(state, prototype, candidate)) return false;
    return ta_push(state, ta_unpack_scalar(ta_pop_slot(state)));
}

/* Only JavaScript own properties are closed. Collection entries, iterator
 * cursors and other internal slots retain their normal mutation semantics. */
bool ta_extensibility(ta_tinyscript_executor *state, ta_binary64 argument, uint32_t method)
{
    bool prevent = method == TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS || method == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS;
    bool reflect = method == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS || method == TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE;
    ta_binary64 target = argument;
    if (!ta_object_type(ta_tag_kind(target.bits))) {
        if (reflect) return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect requires an object");
        return ta_push_slot(state, prevent ? argument : ta_pack_value(TA_BOOLEAN, 0));
    }
    if (!ta_function_properties(state, &target)) return false;
    uint32_t id = (uint32_t)target.bits;
    bool closed;
    switch (ta_tag_kind(target.bits)) {
        case TA_ARRAY:
            if (prevent) {
                ta_array *array = ta_writable_array(state, ta_array_at(state, id), id);
                if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                array->nonextensible = true;
            }
            closed = ta_array_at(state, id)->nonextensible;
            break;
        case TA_RECORD:
            /* A typed array whose length can change refuses (TypedArray [[PreventExtensions]],
             * IsTypedArrayFixedLength). */
            if (prevent && ta_typed_indices(ta_record_at(state, id)) && !ta_typed_fixed_length(state, target)) {
                if (reflect) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot prevent extensions of a typed array whose length can change");
            }
            if (prevent) {
                ta_record *record = ta_writable_record(state, ta_record_at(state, id));
                if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                record->nonextensible = true;
            }
            closed = ta_record_at(state, id)->nonextensible;
            break;
        case TA_NATIVE: {
            if (!id || id >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (prevent && !ta_close_native(state, id)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            closed = !ta_native_extensible(state, id);
            break;
        }
        default: {
            /* Records and arrays are the image's only objects, and they have a case of their own. */
            if (!id || id > ta_hot_view(state)->object_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            bool *flag = &ta_handle_slot(state, id)->nonextensible;
            if (prevent) *flag = true;
            closed = *flag;
            break;
        }
    }
    return ta_push_slot(state, prevent && !reflect ? argument : ta_pack_value(TA_BOOLEAN, prevent || !closed));
}

/* SetIntegrityLevel never calls a getter. Walk the stored descriptors once.
 * When promotion replaces a shared shape, keep its original view until the
 * walk finishes. No guest code or collection runs inside these operations. */
bool ta_integrity_level(ta_tinyscript_executor *state, ta_binary64 argument, uint32_t method)
{
    bool modify = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_SEAL;
    bool freeze = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_ISFROZEN;
    if (!ta_object_type(ta_tag_kind(argument.bits)))
        return ta_push_slot(state, modify ? argument : ta_pack_value(TA_BOOLEAN, 1));
    if (!ta_extensibility(state, argument, modify ? TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS :
        TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE)) return false;
    /* For freeze and seal, whether [[PreventExtensions]] succeeded: a TypeError when it did not
     * (SetIntegrityLevel, 7.3.15 step 3, through Object.freeze and seal). */
    bool extensible = (uint32_t)ta_pop_slot(state).bits != 0;
    if (modify && !extensible) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot freeze or seal a typed array whose length can change");
    if (!modify && extensible) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    ta_binary64 target = argument;
    if (!ta_function_properties(state, &target)) return false;
    uint8_t kind = ta_tag_kind(target.bits);
    ta_own_source source = {0};
    if (!ta_own_source_for(state, target, &source)) {
        if (kind == TA_NAMESPACE) return ta_module_namespace_integrity(state, target, method);
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    /* A typed array's elements are configurable and writable, and a definition that changes either
     * fails (10.4.5.3): sealing or freezing one with elements throws, and it is neither sealed nor frozen.
     * An immutable one's elements are already read-only and permanent. */
    if (source.byte_indices && source.indices &&
        !(kind == TA_RECORD && ta_immutable_view(ta_record_at(state, (uint32_t)target.bits)))) {
        if (!modify) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot freeze or seal a typed array with elements");
    }
    ta_record *record = NULL;
    ta_array *array = NULL;
    const ta_record *source_record = modify && kind == TA_RECORD ? ta_record_at(state, (uint32_t)target.bits) : NULL;
    const ta_array *source_array = modify && kind == TA_ARRAY ? ta_array_at(state, (uint32_t)target.bits) : NULL;
    if ((source_record && !(record = ta_writable_record(state, source_record))) ||
        (source_array && !(array = ta_writable_array(state, source_array, (uint32_t)target.bits))))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_record previous;
    if (source.compact && modify) {
        previous = *source.compact;
        source.compact = &previous;
    }
    for (uint32_t i = 0; i < source.slots + source.named; ++i) {
        ta_map_pair pair = ta_own_slot(&source, i);
        if (!pair.key.type || pair.key.private_name) continue; /* A private element stays writable. */
        if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_property_flags flags = {0};
        ta_own_attributes own = ta_own_attributes_of(state, (ta_key_query){target, &pair.key}, &flags);
        if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        bool read_only = freeze && !ta_accessor_pair(state, pair.value, &(ta_accessor_descriptor){0});
        if (flags.permanent && (!read_only || flags.read_only)) continue;
        if (!modify) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        pair.key.permanent = true;
        pair.key.hidden = own == TA_PROPERTY_HIDDEN;
        pair.key.read_only = flags.read_only || read_only;
        if (record) {
            if (!ta_record_define(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (array) {
            if (i < source.named) array->length_read_only = true;
            else if (!ta_map_define(&array->elements, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (pair.key.read_only) ta_note_read_only_key(state, &pair.key);
        if (record) ta_invalidate_record_fields(state, record);
        else ta_invalidate_fields(state);
    }
    return ta_push_slot(state, modify ? argument : ta_pack_value(TA_BOOLEAN, 1));
}

bool ta_static_operation(ta_tinyscript_executor *state, unsigned intrinsic, ta_native_arguments args)
{
    unsigned width = ta_signatures[ta_intrinsics[intrinsic].type].count;
    for (unsigned i = 0; i < width; ++i)
        if (!ta_push_slot(state, i < args.count ? args.values[i] : ta_pack_value(TA_VOID, 0))) return false;
    if (intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N || intrinsic == TA_INTRINSIC_BIGINT_AS_UINT_N)
        return ta_bigint_width(state, intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N) &&
            ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    if (intrinsic >= TA_INTRINSIC_OBJECT_KEYS && intrinsic <= TA_INTRINSIC_OBJECT_SYMBOLS)
        return ta_enumerate(state, intrinsic) && ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
    if (!ta_record_operation(state, intrinsic)) return false;
    return intrinsic != TA_INTRINSIC_OBJECT_CREATE || ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

bool ta_legacy_set_parent(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 parent)
{
    uint8_t kind = ta_tag_kind(receiver.bits), parent_kind = ta_tag_kind(parent.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a receiver");
    if (!ta_object_type(kind) || (!ta_object_type(parent_kind) && parent_kind != TA_NULL)) return true;
    if (ta_proxy_object(state, receiver))
        return ta_unsupported(state, "a built-in given a Proxy (a native calls no guest code, so it cannot run the traps)");
    if (!ta_function_properties(state, &receiver)) return false;
    kind = ta_tag_kind(receiver.bits);
    if (!ta_reparentable(receiver)) {
        if (kind != TA_NAMESPACE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        return parent_kind == TA_NULL || ta_language_error(state, TA_ERROR_TYPEERROR, "A module namespace object's prototype is immutable");
    }
    return ta_change_parent(state, receiver, parent);
}

/* ArraySetLength's new length (10.4.2.4 steps 3 to 5): ToUint32 of the value, then its ToNumber,
 * a second conversion an object runs again (its valueOf may change the array), equal or a
 * RangeError. A primitive converts once: the second would give the same number. */
static bool ta_array_new_length(ta_tinyscript_executor *state, ta_binary64 value, double *length)
{
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    double first = ta_pop(state), number = first;
    if (ta_object_type(ta_tag_kind(value.bits))) {
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        number = ta_pop(state);
    }
    *length = ta_number_word(first);
    if (*length != number || !ta_array_length_number(number)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    return true;
}

/* Find flags and any setter without reading the property through [[Get]].
 * For data properties the receiver can differ from the descriptor holder. */
/* What a [[Set]] finds on one object: setter is kept unless a callable setter is found. */
typedef struct { ta_property_flags flags; bool found; ta_binary64 setter; } ta_set_lookup;

static bool ta_set_descriptor(ta_tinyscript_executor *state, ta_key_query site, ta_set_lookup *lookup)
{
    ta_binary64 owner = site.receiver;
    const ta_key *key = site.key;
    uint8_t kind = ta_tag_kind(owner.bits);
    if (ta_collection_type(kind) && key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("size"))) {
        lookup->found = lookup->flags.read_only = true;
        return true;
    }
    ta_own_attributes own = ta_own_attributes_of(state, (ta_key_query){owner, key}, &lookup->flags);
    if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    lookup->found = own != TA_PROPERTY_ABSENT;
    if (lookup->found && (kind == TA_RECORD || kind == TA_ARRAY)) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)owner.bits) : NULL;
        bool element = record && ta_typed_indices(record) && ta_numeric_key(key); /* A typed array's element is data. */
        bool read = element || (record ? ta_record_own(record, key, &value) : ta_array_own(ta_array_at(state, (uint32_t)owner.bits), key, &value));
        if (!read) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_accessor_descriptor accessor;
        if (ta_accessor_pair(state, value, &accessor)) {
            lookup->flags.read_only = true;
            if (ta_callable(accessor.set)) lookup->setter = accessor.set;
        }
    }
    return true;
}

/* Return a tagged Boolean for a data-property write or a callable to invoke
 * with the original receiver and value when an inherited setter is found. */
bool ta_set_property_on(ta_tinyscript_executor *state, ta_set_request request, ta_binary64 *result)
{
    const ta_map_pair *property = request.property;
    *result = ta_pack_value(TA_BOOLEAN, 0);
    ta_binary64 holder = request.target, owner = request.receiver;
    bool same = holder.bits == owner.bits, found = false;
    for (;;) {
        if (!ta_function_properties(state, &holder)) return false;
        if (ta_tag_kind(holder.bits) == TA_NAMESPACE) return true; /* A namespace's [[Set]] is false. */
        const ta_record *typed = ta_tag_kind(holder.bits) == TA_RECORD ? ta_record_at(state, (uint32_t)holder.bits) : NULL;
        if (typed && ta_typed_indices(typed) && ta_numeric_key(&property->key)) {
            /* A typed array's [[Set]] of a numeric key (10.4.5.5): its element when it is the receiver;
             * else nothing for an index that is not valid, and an ordinary set on the receiver for one that is. */
            /* An immutable one's [[Set]] is false for every numeric key, whatever the receiver. */
            if (ta_immutable_view(typed)) return true;
            if (holder.bits == owner.bits) {
                ta_record *element = ta_writable_record(state, typed);
                if (!element) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (!ta_typedarray_store(state, element, property)) return false;
                *result = ta_pack_value(TA_BOOLEAN, 1);
                return true;
            }
            if (!ta_typed_valid_index(typed, &property->key)) {
                *result = ta_pack_value(TA_BOOLEAN, 1);
                return true;
            }
            *result = ta_pack_value(TA_BOOLEAN, 0); /* A writable data property: set on the receiver below. */
            found = true;
            break;
        }
        ta_set_lookup lookup = {.setter = *result};
        if (!ta_set_descriptor(state, (ta_key_query){holder, &property->key}, &lookup)) return false;
        found = lookup.found;
        /* An array's length set to an object: a restartable native's rerun keeps whether the length
         * was writable before the conversions, which may have locked it (ArraySetLength step 12). */
        if (same && found && ta_tag_kind(holder.bits) == TA_ARRAY &&
            ta_object_type(ta_tag_kind(property->value)) && property->key.type == TA_STRING &&
            ta_equals_ascii(property->key.tail, ta_text("length"))) {
            double read_only = lookup.flags.read_only;
            if (!ta_replay_snapshot(state, &read_only)) return false;
            lookup.flags.read_only = read_only != 0;
        }
        *result = lookup.setter;
        if (found) {
            if (lookup.flags.read_only || ta_callable(*result)) return true;
            break;
        }
        if (!ta_parent_of(state, holder, &holder)) return false;
        if (ta_tag_kind(holder.bits) == TA_NULL) break;
        same = false;
    }
    if (!ta_object_type(ta_tag_kind(owner.bits))) return true;
    if (__builtin_expect(ta_proxy_object(state, owner) != NULL, 0)) { /* A proxy receiver's define is its target's. */
        if (!ta_proxy_define_target(state, &owner)) return false;
        if (ta_proxy_object(state, owner)) { /* Unless a trap reads or defines it: guest code. */
            *result = ta_receiver_traps();
            return true;
        }
        same = false;
    }
    if (!ta_function_properties(state, &owner)) return false;
    if (!same) {
        ta_set_lookup lookup = {.setter = ta_pack_value(TA_VOID, 0)};
        if (!ta_set_descriptor(state, (ta_key_query){owner, &property->key}, &lookup)) return false;
        found = lookup.found;
        if (lookup.flags.read_only || ta_callable(lookup.setter)) return true;
    }
    uint8_t kind = ta_tag_kind(owner.bits);
    if (kind == TA_RECORD) {
        const ta_record *existing = ta_record_at(state, (uint32_t)owner.bits);
        /* A typed array receiver's [[DefineOwnProperty]] of a numeric key (10.4.5.3), which
         * CreateDataProperty and an existing element's redefinition both reach: false for an index
         * that is not valid, else the element stored. */
        if (ta_typed_indices(existing) && ta_numeric_key(&property->key) && !ta_typed_valid_index(existing, &property->key)) return true;
        if (!found && existing->nonextensible) return true;
        ta_record *record = ta_writable_record(state, existing);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_put_data_field(state, record, property)) return false;
        ta_invalidate_record_fields(state, record);
    } else if (kind == TA_ARRAY) {
        const ta_array *existing = ta_array_at(state, (uint32_t)owner.bits);
        if (!found && existing->nonextensible) return true;
        if (property->key.type == TA_STRING && ta_equals_ascii(property->key.tail, ta_text("length"))) {
            double n;
            if (!ta_array_new_length(state, (ta_binary64){.bits = property->value}, &n)) return false;
            /* The conversions may have made the length read-only (10.4.2.4 step 12): the set fails. */
            if (ta_array_at(state, (uint32_t)owner.bits)->length_read_only) return true;
            ta_array *array = ta_writable_array(state, ta_array_at(state, (uint32_t)owner.bits), (uint32_t)owner.bits);
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            /* A new length removes or adds indices only, which no cache of names holds; a record
             * whose chain reaches the array may have had `i in r` answered (has_fields). */
            bool shrunk = ta_array_resize(array, (uint32_t)n);
            ta_zero(ta_hot(state)->has_fields, sizeof ta_hot(state)->has_fields);
            if (!shrunk) return true; /* Higher indices were removed before the first permanent one. */
        } else {
            ta_array *array = ta_writable_array(state, existing, (uint32_t)owner.bits);
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            bool extend = ta_array_index(&property->key) && property->key.value >= array->length;
            if (extend && array->length_read_only) return true;
            if (!ta_array_put(state, array, property)) return false;
            if (extend) array->length = (uint32_t)property->key.value + 1;
            if (property->key.type != TA_NUMBER) ta_invalidate_fields(state); /* A name or a symbol a cache keeps. */
        }
    } else if (kind == TA_NAMESPACE) {
        /* The receiver's [[DefineOwnProperty]](P, {[[Value]]: V}) (ECMA-262 10.4.6.6): it holds only
         * when V is the export's value, read live; a key it lacks it does not define. */
        if (!found) return true;
        if (!ta_module_namespace_get(state, (ta_key_query){owner, &property->key})) return false;
        ta_binary64 current = ta_pop_slot(state);
        if (!ta_same_value(state, current, (ta_binary64){.bits = property->value})) return false;
        *result = ta_pack_value(TA_BOOLEAN, (uint32_t)ta_pop_slot(state).bits);
        return true;
    }
    else return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *result = ta_pack_value(TA_BOOLEAN, 1);
    return true;
}

bool ta_array_set_length_native(ta_tinyscript_executor *state, ta_binary64 array, ta_binary64 value)
{
    ta_map_pair property = {.value = value.bits};
    ta_binary64 result;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, TA_FIELD_LENGTH), &property.key) ||
        !ta_set_property_on(state, (ta_set_request){array, array, &property}, &result)) return false;
    if (result.bits != ta_pack_value(TA_BOOLEAN, 1).bits) return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only property");
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

bool ta_reflect_property(ta_tinyscript_executor *state, ta_reflect_call reflect, ta_accessor_call *call)
{
    uint32_t method = reflect.method;
    ta_native_arguments args = reflect.args;
    ta_binary64 target = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 key = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    if (!ta_object_type(ta_tag_kind(target.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect target must be an object");
    if (method == TA_NATIVE_STATIC_REFLECT_SET) {
        ta_binary64 value = args.count > 2 ? args.values[2] : ta_pack_value(TA_VOID, 0);
        ta_binary64 receiver = args.count > 3 ? args.values[3] : target;
        ta_map_pair property = {.value = value.bits};
        ta_binary64 result;
        if (!ta_property_key(state, key, &property.key) || !ta_set_property_on(state, (ta_set_request){target, receiver, &property}, &result)) return false;
        if (result.bits == ta_receiver_traps().bits) /* A guest Reflect.set runs this one in builtins/object.ts. */
            return ta_unsupported(state, "Reflect.set onto a Proxy receiver whose traps define the property, from a built-in");
        if (result.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_SET_OBJECT_PROTO).bits) {
            if (!ta_legacy_set_parent(state, receiver, value)) return false;
            result = ta_pack_value(TA_BOOLEAN, 1);
        } else if (ta_callable(result)) return ta_set_plan(state, call, (ta_accessor_call){.receiver = receiver, .target = result, .argument = value, .result = ta_pack_value(TA_BOOLEAN, 1)});
        return ta_push_slot(state, result);
    }
    if (method == TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY) {
        if (!ta_delete_property(state, (ta_property_query){target, key}, false)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_GET) {
        const ta_binary64 *receiver = args.count >= 3 ? &args.values[2] : NULL;
        return ta_push_slot(state, target) && ta_push_slot(state, key) &&
               ta_property_access_plan(state, (ta_property_access_request){TA_INTRINSIC_PROPERTY_READ, receiver}, call);
    }
    if (method == TA_NATIVE_STATIC_REFLECT_HAS) {
        if (!ta_push_slot(state, key) || !ta_push_slot(state, target) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_HAS)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_OWNKEYS) {
        if (!ta_push_slot(state, target) || !ta_enumerate(state, TA_INTRINSIC_REFLECT_KEYS)) return false;
        return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF) {
        ta_binary64 parent;
        return ta_parent_of(state, target, &parent) && ta_push_slot(state, parent);
    }
    uint8_t kind = ta_tag_kind(key.bits);
    if (kind != TA_NULL && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Prototype must be an object or null");
    /* A namespace's [[SetPrototypeOf]] keeps its null prototype: true only for null. */
    if (ta_tag_kind(target.bits) == TA_NAMESPACE) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, kind == TA_NULL));
    if (!ta_reparentable(target)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_parent_change change = {.object = target, .parent = key};
    return ta_prepare_parent_change(state, target, key) && ta_try_change_parent(state, &change) &&
        ta_push_slot(state, ta_pack_value(TA_BOOLEAN, change.rejection == NULL));
}

/* Identifiers and globalThis properties share the realm's ordinary object.
 * Only materialize it when a program performs a global lookup. The private
 * realm handle remains stable even if guest code replaces globalThis. */
typedef struct { int32_t name; ta_binary64 value; } ta_descriptor_entry;

static bool ta_descriptor_field(ta_tinyscript_executor *state, ta_record *record, ta_descriptor_entry entry)
{
    ta_map_pair field = {.key = ta_fixed_key(entry.name), .value = entry.value.bits};
    return ta_record_put(record, &field, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Read raw own storage. Inspecting an accessor returns its function identity
 * without calling it. Numeric and symbol keys have already been canonicalized. */
static bool ta_descriptor_for(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key)
{
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_own_attributes_of(state, (ta_key_query){receiver, key}, &flags);
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (attributes == TA_PROPERTY_ABSENT) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_binary64 value;
    const ta_record *owner = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, (uint32_t)receiver.bits) : NULL;
    bool element = owner && ta_typed_indices(owner) && ta_numeric_key(key);
    if (element) { /* A typed array's element (10.4.5.1): writable, enumerable and configurable, unless immutable. */
        if (!ta_typed_get(state, (ta_typed_element){owner, key}, &value.bits)) return false;
        flags.permanent = flags.read_only = ta_immutable_view(owner);
    } else if (owner) {
        if (!ta_record_own(owner, key, &value.bits))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        if (!ta_array_own(ta_array_at(state, (uint32_t)receiver.bits), key, &value.bits))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else {
        if (!ta_push_slot(state, receiver) || !ta_push_slot(state, ta_pack_value(key->type, key->value)) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
        value = ta_pop_slot(state);
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    ta_accessor_descriptor accessor;
    if (ta_accessor_pair(state, value.bits, &accessor)) {
        if (!ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_GET, accessor.get}) ||
            !ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_SET, accessor.set})) return false;
    } else if (!ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_VALUE, value}) ||
               !ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_WRITABLE, ta_pack_value(TA_BOOLEAN, !flags.read_only)})) return false;
    return ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_ENUMERABLE, ta_pack_value(TA_BOOLEAN, attributes == TA_PROPERTY_ENUMERABLE)}) &&
        ta_descriptor_field(state, record, (ta_descriptor_entry){TA_FIELD_CONFIGURABLE, ta_pack_value(TA_BOOLEAN, !flags.permanent)}) &&
        ta_push_slot(state, ta_record_ref(record));
}

/* Object.getOwnPropertyDescriptors of a module namespace: its [[OwnPropertyKeys]] (the exports in
 * code-unit order, then @@toStringTag), each export read live. */
static bool ta_namespace_descriptors(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (!ta_module_namespace_keys(state, receiver, TA_INTRINSIC_REFLECT_KEYS)) return false;
    double names = ta_pop(state);
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    for (uint32_t i = 0;; ++i) {
        const ta_array *list = ta_array_at(state, names);
        if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= list->length) break;
        ta_key key;
        if (!ta_property_key(state, (ta_binary64){.bits = list->elements.values[i]}, &key) ||
            !ta_descriptor_for(state, receiver, &key)) return false;
        ta_map_pair field = {.key = key, .value = ta_pop_slot(state).bits};
        field.key.hidden = field.key.read_only = field.key.permanent = field.key.host_owned = false;
        if (!ta_record_put(record, &field, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, ta_record_ref(record));
}

bool ta_descriptors(ta_tinyscript_executor *state, unsigned method, ta_property_query query)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID ||
        (method == TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR && !ta_object_type(kind)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a property receiver");
    if (!ta_function_properties(state, &query.receiver)) return false;
    if (method != TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTORS) {
        ta_key key;
        return ta_property_key(state, query.name, &key) && ta_descriptor_for(state, query.receiver, &key);
    }
    if (kind == TA_NAMESPACE) return ta_namespace_descriptors(state, query.receiver);
    ta_own_source source = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, query.receiver, &source)) return false;
    if (!ta_order_properties(state, (ta_own_listing){&source, TA_INTRINSIC_REFLECT_KEYS}, &order) ||
        !ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_key key = ta_ordered_own_slot(&source, &order, i).key;
        if (!ta_make_key(state, &key) || !ta_descriptor_for(state, query.receiver, &key)) return false;
        ta_map_pair field = {.key = key, .value = ta_pop_slot(state).bits};
        field.key.hidden = field.key.read_only = field.key.permanent = field.key.host_owned = false;
        if (!ta_record_put(record, &field, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, ta_record_ref(record));
}

static bool ta_desc_has(const ta_descriptor_input *d, unsigned field)
{
    return (d->fields & (1u << field)) != 0;
}

static bool ta_desc_bool(const ta_descriptor_input *d, unsigned field, bool fallback)
{
    return ta_desc_has(d, field) ? ta_unpack_scalar(d->values[field]) != 0 : fallback;
}

bool ta_descriptor_object(ta_tinyscript_executor *state, const ta_descriptor_input *input)
{
    /* FromPropertyDescriptor's order: value, writable, get, set, enumerable, configurable. */
    static const struct { unsigned field; int32_t name; } order[] = {
        {TA_DESC_VALUE, TA_FIELD_VALUE}, {TA_DESC_WRITABLE, TA_FIELD_WRITABLE}, {TA_DESC_GET, TA_FIELD_GET},
        {TA_DESC_SET, TA_FIELD_SET}, {TA_DESC_ENUMERABLE, TA_FIELD_ENUMERABLE}, {TA_DESC_CONFIGURABLE, TA_FIELD_CONFIGURABLE},
    };
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    for (size_t i = 0; i < sizeof order / sizeof order[0]; ++i)
        if (ta_desc_has(input, order[i].field) &&
            !ta_descriptor_field(state, record, (ta_descriptor_entry){order[i].name, input->values[order[i].field]})) return false;
    return ta_push_slot(state, ta_record_ref(record));
}

bool ta_to_descriptor(ta_tinyscript_executor *state, ta_binary64 input, ta_descriptor_input *out)
{
    static const int32_t names[] = {TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE, TA_FIELD_VALUE,
        TA_FIELD_WRITABLE, TA_FIELD_GET, TA_FIELD_SET};
    if (!ta_object_type(ta_tag_kind(input.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Property descriptor must be an object");
    /* An ordinary record whose six names are data properties, its own or on its chain, or absent:
     * HasProperty and Get run no guest code then, so they are answered by lookups. An accessor, or a
     * Proxy on the chain (ta_proxy_on_chain), leaves it to the steps below, which read nothing yet. */
    const ta_record *record = ta_tag_kind(input.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(input)) : NULL;
    if (record) {
        uint64_t found[TA_DESC_COUNT];
        unsigned present = 0;
        /* A descriptor that inherits from Object.prototype, as a literal does, reads its own fields
         * only, while Object.prototype is known to hold none of the six names. */
        ta_hot_state *hot = ta_hot(state);
        bool own_only = false;
        if (hot->root != NULL && record->prototype.bits == ta_record_ref(hot->root).bits) {
            if (hot->descriptor_root.root != hot->root->identity || hot->descriptor_root.epoch != hot->field_epoch) {
                bool clean = true;
                for (unsigned field = 0; field < TA_DESC_COUNT && clean; ++field) {
                    ta_key key = ta_fixed_key(names[field]);
                    uint64_t unused;
                    clean = !ta_record_lookup(state, (ta_record_key){hot->root, &key}, &unused);
                }
                ta_mark_prototype(state, ta_record_ref(hot->root)); /* So a write there moves field_epoch. */
                hot->descriptor_root.root = clean ? hot->root->identity : 0;
                hot->descriptor_root.epoch = hot->field_epoch;
            }
            own_only = hot->descriptor_root.root == hot->root->identity;
        }
        for (unsigned field = 0; field < TA_DESC_COUNT; ++field) {
            ta_key key = ta_fixed_key(names[field]);
            if (own_only ? !ta_record_own(record, &key, &found[field]) :
                !ta_record_lookup(state, (ta_record_key){record, &key}, &found[field])) continue;
            if (ta_tag_kind(found[field]) == TA_ACCESSOR) { present = UINT32_MAX; break; }
            present |= 1u << field;
        }
        if (present != UINT32_MAX) {
            for (unsigned field = 0; field < TA_DESC_COUNT; ++field) {
                if (!(present & 1u << field)) continue;
                ta_binary64 value = {.bits = found[field]};
                uint8_t kind = ta_tag_kind(value.bits);
                if (field == TA_DESC_ENUMERABLE || field == TA_DESC_CONFIGURABLE || field == TA_DESC_WRITABLE) {
                    if (kind != TA_BOOLEAN) {
                        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
                        value = ta_pack_value(TA_BOOLEAN, ta_pop(state));
                    }
                } else if ((field == TA_DESC_GET || field == TA_DESC_SET) && kind != TA_VOID && kind != TA_NATIVE && kind != TA_FUNCTION)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Accessor must be callable or undefined");
                out->values[field] = value;
                out->fields |= 1u << field;
            }
            if ((ta_desc_has(out, TA_DESC_GET) || ta_desc_has(out, TA_DESC_SET)) &&
                (ta_desc_has(out, TA_DESC_VALUE) || ta_desc_has(out, TA_DESC_WRITABLE)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Descriptor mixes data and accessor properties");
            return true;
        }
    }
    for (unsigned field = 0; field < TA_DESC_COUNT; ++field) {
        ta_binary64 name = ta_pack_value(TA_STRING, names[field]);
        if (!ta_push_slot(state, name) || !ta_push_slot(state, input) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_HAS)) return false;
        if (ta_pop(state) == 0) continue;
        if (!ta_push_slot(state, input) || !ta_push_slot(state, name) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
        if (field == TA_DESC_ENUMERABLE || field == TA_DESC_CONFIGURABLE || field == TA_DESC_WRITABLE) {
            if (!ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            out->values[field] = ta_pack_value(TA_BOOLEAN, ta_pop(state));
        } else {
            ta_binary64 value = ta_pop_slot(state);
            uint8_t kind = ta_tag_kind(value.bits);
            if ((field == TA_DESC_GET || field == TA_DESC_SET) && kind != TA_VOID && kind != TA_NATIVE && kind != TA_FUNCTION)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Accessor must be callable or undefined");
            out->values[field] = value;
        }
        out->fields |= 1u << field;
    }
    if ((ta_desc_has(out, TA_DESC_GET) || ta_desc_has(out, TA_DESC_SET)) &&
        (ta_desc_has(out, TA_DESC_VALUE) || ta_desc_has(out, TA_DESC_WRITABLE)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Descriptor mixes data and accessor properties");
    return true;
}

typedef struct { unsigned method; ta_binary64 target; bool accepted; } ta_definition_answer;

static bool ta_definition_result(ta_tinyscript_executor *state, ta_definition_answer answer)
{
    unsigned method = answer.method;
    ta_binary64 target = answer.target;
    bool accepted = answer.accepted;
    if (method == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, accepted));
    return accepted ? ta_push_slot(state, target) : ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot redefine property");
}

/* [[DefineOwnProperty]] of a module namespace (ECMA-262 10.4.6.6): an export (read first, so an
 * uninitialized one throws) is writable, enumerable and permanent, @@toStringTag is "Module",
 * read-only, hidden and permanent; a definition holds when it changes neither. Nothing else is
 * defined: the object is not extensible. */
typedef struct { ta_binary64 object; const ta_key *key; const ta_descriptor_input *input; } ta_own_definition;

static bool ta_define_namespace_property(ta_tinyscript_executor *state, unsigned method, ta_own_definition definition)
{
    const ta_descriptor_input *input = definition.input;
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_module_namespace_attributes(state, (ta_key_query){definition.object, definition.key}, &flags);
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (attributes == TA_PROPERTY_ABSENT) return ta_definition_result(state, (ta_definition_answer){method, definition.object, false});
    if (!ta_module_namespace_get(state, (ta_key_query){definition.object, definition.key})) return false;
    ta_binary64 current = ta_pop_slot(state);
    bool open = attributes == TA_PROPERTY_ENUMERABLE; /* An export: writable and enumerable. */
    bool accepted = !ta_desc_bool(input, TA_DESC_CONFIGURABLE, false) &&
        ta_desc_bool(input, TA_DESC_ENUMERABLE, open) == open && ta_desc_bool(input, TA_DESC_WRITABLE, open) == open &&
        !ta_desc_has(input, TA_DESC_GET) && !ta_desc_has(input, TA_DESC_SET);
    if (accepted && ta_desc_has(input, TA_DESC_VALUE)) {
        if (!ta_same_value(state, current, input->values[TA_DESC_VALUE])) return false;
        accepted = (uint32_t)ta_pop_slot(state).bits;
    }
    return ta_definition_result(state, (ta_definition_answer){method, definition.object, accepted});
}

bool ta_apply_descriptor(ta_tinyscript_executor *state, ta_descriptor_definition definition)
{
    unsigned method = definition.method;
    ta_binary64 target = definition.target;
    ta_key key = definition.key;
    ta_descriptor_input input = definition.input;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), object = target;
    if (!ta_function_properties(state, &object)) return false;
    uint8_t kind = ta_tag_kind(object.bits);
    if (kind == TA_NAMESPACE) return ta_define_namespace_property(state, method, (ta_own_definition){object, &key, &input});
    if (ta_side_properties_type(kind)) { /* Its first own property makes its properties record. */
        if (!ta_collection_properties(state, &object, true)) return false;
        kind = ta_tag_kind(object.bits);
    }
    if (kind != TA_RECORD && kind != TA_ARRAY) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    bool length = kind == TA_ARRAY && key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"));
    if (length && ta_desc_has(&input, TA_DESC_VALUE)) {
        double n;
        if (!ta_array_new_length(state, input.values[TA_DESC_VALUE], &n)) return false;
        input.values[TA_DESC_VALUE] = ta_pack_value(TA_NUMBER, (uint32_t)n);
    }
    /* Taken after the conversion: its valueOf may call an import, whose
     * boundary is a safe point where the heap moves. */
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)object.bits) : NULL;
    const ta_array *array = kind == TA_ARRAY ? ta_array_at(state, (uint32_t)object.bits) : NULL;
    if (!record && !array) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_own_attributes_of(state, (ta_key_query){object, &key}, &flags);
    bool present = attributes != TA_PROPERTY_ABSENT;
    bool enumerable = attributes == TA_PROPERTY_ENUMERABLE;
    bool data = ta_desc_has(&input, TA_DESC_VALUE) || ta_desc_has(&input, TA_DESC_WRITABLE);
    bool accessor = ta_desc_has(&input, TA_DESC_GET) || ta_desc_has(&input, TA_DESC_SET);
    if (record && __builtin_expect(ta_typed_indices(record), 0) && ta_numeric_key(&key)) {
        /* A typed array's numeric key (10.4.5.3): only a valid index, kept configurable, enumerable,
         * writable and data; a value is stored as [[Set]] stores it. An immutable one's elements are
         * read-only and permanent: only a descriptor that changes nothing is accepted. */
        if (ta_immutable_view(record)) {
            bool same = ta_typed_valid_index(record, &key) && !ta_desc_bool(&input, TA_DESC_CONFIGURABLE, false) &&
                ta_desc_bool(&input, TA_DESC_ENUMERABLE, true) && !accessor && !ta_desc_bool(&input, TA_DESC_WRITABLE, false);
            if (same && ta_desc_has(&input, TA_DESC_VALUE)) {
                ta_binary64 current;
                if (!ta_typed_get(state, (ta_typed_element){record, &key}, &current.bits) ||
                    !ta_same_value(state, current, input.values[TA_DESC_VALUE])) return false;
                same = ta_unpack_scalar(ta_pop_slot(state)) != 0;
            }
            return ta_definition_result(state, (ta_definition_answer){method, target, same});
        }
        bool accepted = ta_typed_valid_index(record, &key) && ta_desc_bool(&input, TA_DESC_CONFIGURABLE, true) &&
            ta_desc_bool(&input, TA_DESC_ENUMERABLE, true) && !accessor && ta_desc_bool(&input, TA_DESC_WRITABLE, true);
        if (ta_desc_has(&input, TA_DESC_VALUE)) {
            /* The index is checked before the value converts: a retry after a guest conversion
             * that detached the buffer keeps the answer of the first check. */
            double kept = accepted;
            if (!ta_replay_snapshot(state, &kept)) return false;
            accepted = kept != 0;
        }
        if (accepted && ta_desc_has(&input, TA_DESC_VALUE)) {
            ta_record *element = ta_writable_record(state, record);
            if (!element) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (!ta_typedarray_store(state, element, &(ta_map_pair){.key = key, .value = input.values[TA_DESC_VALUE].bits})) return false;
        }
        return ta_definition_result(state, (ta_definition_answer){method, target, accepted});
    }
    ta_binary64 prior = undef;
    ta_accessor_descriptor methods = {undef, undef};
    bool was_accessor = false;
    if (present) {
        bool found = record ? ta_record_own(record, &key, &prior.bits) : ta_array_own(array, &key, &prior.bits);
        if (!found) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        was_accessor = ta_accessor_pair(state, prior.bits, &methods);
        if (flags.permanent) {
            if (ta_desc_bool(&input, TA_DESC_CONFIGURABLE, false) ||
                ta_desc_bool(&input, TA_DESC_ENUMERABLE, enumerable) != enumerable ||
                (accessor && !was_accessor) || (data && was_accessor))
                return ta_definition_result(state, (ta_definition_answer){method, target, false});
            if (was_accessor) {
                bool same = (!ta_desc_has(&input, TA_DESC_GET) || input.values[TA_DESC_GET].bits == methods.get.bits) &&
                    (!ta_desc_has(&input, TA_DESC_SET) || input.values[TA_DESC_SET].bits == methods.set.bits);
                return ta_definition_result(state, (ta_definition_answer){method, target, same});
            }
            if (flags.read_only) {
                if (ta_desc_bool(&input, TA_DESC_WRITABLE, false)) return ta_definition_result(state, (ta_definition_answer){method, target, false});
                if (ta_desc_has(&input, TA_DESC_VALUE)) {
                    if (!ta_same_value(state, prior, input.values[TA_DESC_VALUE])) return false;
                    if (!(uint32_t)ta_pop_slot(state).bits)
                        return ta_definition_result(state, (ta_definition_answer){method, target, false});
                }
                return ta_definition_result(state, (ta_definition_answer){method, target, true});
            }
        }
    } else if (record ? record->nonextensible : array->nonextensible)
        return ta_definition_result(state, (ta_definition_answer){method, target, false});
    ta_record *writable_record = record ? ta_writable_record(state, record) : NULL;
    ta_array *writable_array = array ? ta_writable_array(state, array, (uint32_t)object.bits) : NULL;
    if (!writable_record && !writable_array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    key.hidden = !ta_desc_bool(&input, TA_DESC_ENUMERABLE, enumerable);
    key.permanent = !ta_desc_bool(&input, TA_DESC_CONFIGURABLE, present && !flags.permanent);
    ta_map_pair pair = {.key = key};
    if (accessor || (was_accessor && !data)) {
        if (ta_desc_has(&input, TA_DESC_GET)) methods.get = input.values[TA_DESC_GET];
        if (ta_desc_has(&input, TA_DESC_SET)) methods.set = input.values[TA_DESC_SET];
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = methods})) return false;
        pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        pair.key.read_only = methods.set.bits == undef.bits;
        ta_note_guest_accessor(state);
        if (record) writable_record->has_own_accessors = true;
        else writable_array->has_own_accessors = true;
    } else {
        pair.value = ta_desc_has(&input, TA_DESC_VALUE) ? input.values[TA_DESC_VALUE].bits : was_accessor ? undef.bits : prior.bits;
        pair.key.read_only = !ta_desc_bool(&input, TA_DESC_WRITABLE, present && !was_accessor && !flags.read_only);
    }
    if (length) {
        bool success = ta_array_resize(writable_array, (uint32_t)(ta_binary64){.bits = pair.value}.number);
        if (pair.key.read_only) {
            writable_array->length_read_only = true;
            ta_note_read_only_key(state, &pair.key);
        }
        return ta_definition_result(state, (ta_definition_answer){method, target, success});
    }
    if (writable_array) {
        bool extend = ta_array_index(&key) && key.value >= writable_array->length;
        if (extend && writable_array->length_read_only) return ta_definition_result(state, (ta_definition_answer){method, target, false});
        if (!ta_map_define(&writable_array->elements, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (extend) writable_array->length = (uint32_t)key.value + 1;
    } else if (!ta_record_define(writable_record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (pair.key.read_only) ta_note_read_only_key(state, &pair.key);
    if (writable_record) ta_invalidate_record_fields(state, writable_record);
    else ta_invalidate_fields(state);
    return ta_definition_result(state, (ta_definition_answer){method, target, true});
}

/* The default fast case never runs a getter. Any observable lookup resumes in
 * the guest implementation, in constructor-then-species order. */
bool ta_default_array_species(const ta_tinyscript_executor *state, ta_binary64 list)
{
    if (ta_tag_kind(list.bits) != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return false;
    if (array->elements.dense && !array->prototype.bits && !ta_well_known_id(state, TA_WELL_KNOWN_ARRAY_PROTOTYPE)) return true;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    uint64_t value;
    if (!ta_array_lookup(state, (ta_array_key){array, &constructor}, &value) || value == ta_pack_value(TA_VOID, 0).bits) return true;
    if (__builtin_expect(ta_other_realm_array(state, (ta_binary64){.bits = value}), 0)) return true;
    if (ta_running_native(state, (ta_binary64){.bits = value}).bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) return false;
    uint32_t id = ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + TA_CTOR_ARRAY);
    if (!id) return true;
    ta_key species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    ta_accessor_descriptor getter;
    return ta_record_own(ta_record_at(state, id), &species, &value) && ta_accessor_pair(state, value, &getter) &&
           ta_running_native(state, getter.get).bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits;
}

bool ta_define_array_result(ta_tinyscript_executor *state)
{
    ta_binary64 v = ta_pop_slot(state), k = ta_pop_slot(state);
    ta_binary64 target = ta_pop_slot(state);
    if (ta_tag_kind(k.bits) != TA_NUMBER || k.number < 0 || !ta_object_type(ta_tag_kind(target.bits)))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key key = ta_index_key(k.number);
    const ta_array *a = ta_tag_kind(target.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(target)) : NULL;
    if (a && ta_array_index(&key) && (a->elements.dense || !ta_set_has(&a->elements, &key))) {
        ta_array *writable = ta_writable_array(state, a, ta_unpack_scalar(target));
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_array_put(state, writable, &(ta_map_pair){.key = key, .value = v.bits})) return false;
        if (k.number >= writable->length) writable->length = (uint32_t)k.number + 1;
    } else {
        const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
        ta_descriptor_input d = {.fields = (1u << TA_DESC_VALUE) | (1u << TA_DESC_WRITABLE) |
                (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE),
            .values = {[TA_DESC_VALUE] = v, [TA_DESC_WRITABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_ENUMERABLE] = yes}};
        if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, key, d})) return false;
        ta_drop(state, 1);
    }
    return ta_push_slot(state, v);
}

bool ta_define_property(ta_tinyscript_executor *state, unsigned method, ta_native_arguments args)
{
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = args.count ? args.values[0] : undef;
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    ta_key key;
    ta_descriptor_input input = {0};
    if (!ta_property_key(state, args.count > 1 ? args.values[1] : undef, &key) ||
        !ta_to_descriptor(state, args.count > 2 ? args.values[2] : undef, &input)) return false;
    return ta_apply_descriptor(state, (ta_descriptor_definition){method, target, key, input});
}

/* __lookupGetter__ and __lookupSetter__ (B.2.2.4, B.2.2.5): the first own property of the key along
 * the chain; its getter or setter when it is an accessor, else undefined. */
static bool ta_lookup_accessor(ta_tinyscript_executor *state, ta_key_query lookup, bool getter)
{
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), object = lookup.receiver;
    const ta_key *key = lookup.key;
    for (;;) {
        if (ta_proxy_object(state, object))
            return ta_unsupported(state, "a built-in given a Proxy (a native calls no guest code, so it cannot run the traps)");
        ta_binary64 own = object;
        if (!ta_function_properties(state, &own)) return false;
        ta_property_flags flags = {0};
        ta_own_attributes attributes = ta_own_attributes_of(state, (ta_key_query){own, key}, &flags);
        if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (attributes != TA_PROPERTY_ABSENT) {
            const ta_record *record = ta_tag_kind(own.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(own)) : NULL;
            uint64_t raw = undef.bits;
            ta_accessor_descriptor pair;
            if (record && !(ta_typed_indices(record) && ta_numeric_key(key)) && ta_record_own(record, key, &raw) &&
                ta_accessor_pair(state, raw, &pair)) return ta_push_slot(state, getter ? pair.get : pair.set);
            return ta_push_slot(state, undef);
        }
        ta_binary64 parent;
        if (!ta_parent_of(state, object, &parent)) return false;
        if (!ta_object_type(ta_tag_kind(parent.bits))) return ta_push_slot(state, undef);
        object = parent;
    }
}

bool ta_legacy_accessor_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t id = call->id;
    bool define = id == TA_NATIVE_OBJECT_DEFINEGETTER || id == TA_NATIVE_OBJECT_DEFINESETTER;
    bool getter = id == TA_NATIVE_OBJECT_DEFINEGETTER || id == TA_NATIVE_OBJECT_LOOKUPGETTER;
    ta_binary64 object = call->receiver;
    uint8_t kind = ta_tag_kind(object.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert undefined or null to object");
    if (!ta_object_type(kind)) {
        if (!ta_box_object(state, object, TA_BOX_TO_OBJECT)) return false;
        object = ta_pop_slot(state);
    }
    if (define && !ta_callable(call->second))
        return ta_language_error(state, TA_ERROR_TYPEERROR, getter ? "The getter must be a function" : "The setter must be a function");
    ta_key key;
    if (!ta_property_key(state, call->argument, &key)) return false;
    if (!define) return ta_lookup_accessor(state, (ta_key_query){object, &key}, getter);
    /* B.2.2.2, B.2.2.3: DefinePropertyOrThrow with an enumerable, configurable accessor. */
    unsigned field = getter ? TA_DESC_GET : TA_DESC_SET;
    const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = (1u << field) | (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE),
        .values = {[TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    input.values[field] = call->second;
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, object, key, input})) return false;
    ta_drop(state, 1);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_valid_descriptor(ta_tinyscript_executor *state, const ta_descriptor_input *input)
{
    for (unsigned i = 0; i < TA_DESC_COUNT; ++i) {
        if (!ta_desc_has(input, i) || i == TA_DESC_VALUE) continue;
        ta_binary64 v = input->values[i];
        if (i == TA_DESC_GET || i == TA_DESC_SET) {
            if (ta_tag_kind(v.bits) != TA_VOID && !ta_callable(v))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Accessor must be callable or undefined");
            if (ta_desc_has(input, TA_DESC_VALUE) || ta_desc_has(input, TA_DESC_WRITABLE))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Descriptor mixes data and accessor properties");
        } else if (ta_tag_kind(v.bits) != TA_BOOLEAN || (uint32_t)v.bits > 1)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return true;
}

enum { TA_DESCRIPTOR_ROW = TA_DESC_COUNT + 2 };
static bool ta_stage_descriptor(ta_tinyscript_executor *state, ta_own_definition definition)
{
    ta_binary64 target = definition.object;
    const ta_key *key = definition.key;
    const ta_descriptor_input *input = definition.input;
    const ta_array *staged = ta_tag_kind(target.bits) == TA_ARRAY ? ta_array_at(state, (uint32_t)target.bits) : NULL;
    if (!staged || !staged->descriptor_log || !staged->elements.dense || staged->length != staged->elements.size)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_array *log = ta_writable_array(state, staged, (uint32_t)target.bits);
    if (!log || log->length > UINT32_MAX - TA_DESCRIPTOR_ROW) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned i = 0; i < TA_DESCRIPTOR_ROW; ++i) {
        ta_binary64 value;
        if (i == 0) value = ta_pack_value(key->type, key->value);
        else if (i == 1) value = ta_pack_value(TA_NUMBER, input->fields);
        else value = ta_desc_has(input, i - 2) ? input->values[i - 2] : ta_pack_value(TA_VOID, 0);
        ta_map_pair item = {.key = ta_index_key(log->length), .value = value.bits};
        if (!ta_map_put(&log->elements, &item, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ++log->length;
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

bool ta_apply_staged_properties(ta_tinyscript_executor *state)
{
    double log_ref = ta_pop(state);
    const ta_array *log = ta_array_at(state, log_ref);
    if (!log || !log->descriptor_log || !log->elements.dense || !log->length || log->length != log->elements.size ||
        (log->length - 1) % TA_DESCRIPTOR_ROW) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 target = {.bits = log->elements.values[0]};
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    uint32_t length = log->length;
    for (uint32_t row = 1; row < length; row += TA_DESCRIPTOR_ROW) {
        const uint64_t *cells = log->elements.values + row;
        ta_binary64 mask = {.bits = cells[1]};
        if (!(mask.number >= 0 && mask.number < (1u << TA_DESC_COUNT)) || (unsigned)mask.number != mask.number)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_descriptor_input input = {.fields = (unsigned)mask.number};
        ta_copy(input.values, cells + 2, TA_DESC_COUNT * sizeof *cells);
        ta_key key;
        if (!ta_valid_descriptor(state, &input) || !ta_property_key(state, (ta_binary64){.bits = cells[0]}, &key)) return false;
        bool array_obj_length = ta_tag_kind(target.bits) == TA_ARRAY && key.type == TA_STRING &&
            ta_equals_ascii(key.tail, ta_text("length")) && ta_desc_has(&input, TA_DESC_VALUE) &&
            ta_object_type(ta_tag_kind(input.values[TA_DESC_VALUE].bits));
        if (array_obj_length || ta_proxy_object(state, target))
            return ta_commit_descriptors(state, ta_pack_value(TA_ARRAY, log_ref), row);
        if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, key, input})) return false;
        ta_drop(state, 1);
    }
    return true;
}

bool ta_finish_descriptor(ta_tinyscript_executor *state)
{
    uint32_t mode = (uint32_t)(int32_t)ta_pop(state);
    if (mode > TA_DEFINE_STAGE) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_descriptor_input input = {.fields = (uint32_t)ta_pop(state)};
    if (input.fields >= (1u << TA_DESC_COUNT)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (unsigned i = TA_DESC_COUNT; i > 0; --i) input.values[i - 1] = ta_pop_slot(state);
    ta_binary64 name = ta_pop_slot(state), target = ta_pop_slot(state);
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    if (!ta_valid_descriptor(state, &input)) return false;
    if (mode == TA_DEFINE_STAGE) return ta_stage_descriptor(state, (ta_own_definition){target, &key, &input});
    return ta_apply_descriptor(state, (ta_descriptor_definition){
        mode == TA_DEFINE_REFLECT ? TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY : TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY,
        target, key, input});
}

bool ta_record_operation(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 arg = ta_pop_slot(state);
    if (intrinsic == TA_INTRINSIC_OBJECT_PROTOTYPE) {
        if (ta_tag_kind(arg.bits) == TA_SYMBOL || ta_tag_kind(arg.bits) == TA_BOOLEAN || ta_tag_kind(arg.bits) == TA_NUMBER || ta_tag_kind(arg.bits) == TA_BIGINT || ta_tag_kind(arg.bits) == TA_STRING)
            return ta_get_primitive_prototype(state, ta_tag_kind(arg.bits)) && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
        ta_binary64 parent;
        if (!ta_object_type(ta_tag_kind(arg.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
        if (ta_proxy_object(state, arg)) return ta_proxy_prototype(state, arg);
        return ta_parent_of(state, arg, &parent) && ta_push_slot(state, parent);
    }
    ta_binary64 first = ta_pop_slot(state);
    bool create = intrinsic == TA_INTRINSIC_OBJECT_CREATE;
    ta_binary64 parent = create ? first : arg;
    uint8_t kind = ta_tag_kind(parent.bits);
    if (kind != TA_NULL && !ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Prototype must be an object or null");
    if (create) {
        ta_binary64 canonical = parent; /* A callable proxy has no record: lookups stop at it. */
        if ((!ta_proxy_object(state, parent) && !ta_function_properties(state, &canonical)) || !ta_new_record(state, NULL, NULL)) return false;
        ta_new_record_at(state, ta_peek(state, 0)->number)->prototype = parent;
        ta_mark_prototype(state, parent);
        if (arg.bits == ta_tag_prefix(TA_VOID)) return true;
        double id = ta_pop(state);
        return ta_begin_definitions(state, (ta_definitions){ta_pack_value(TA_RECORD, id), arg}, (ta_binary64){.number = id});
    }
    uint8_t receiver = ta_tag_kind(first.bits);
    if (receiver == TA_NULL || receiver == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    if (!ta_object_type(receiver)) return ta_push_slot(state, first);
    if (!ta_reparentable(first)) {
        if (receiver != TA_NAMESPACE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (kind != TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "A module namespace object's prototype is immutable");
        return ta_push_slot(state, first);
    }
    return ta_change_parent(state, first, parent) && ta_push_slot(state, first);
}

bool ta_value_predicate(ta_tinyscript_executor *state)
{
    uint32_t predicate = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 value = ta_pop_slot(state);
    if (predicate >= sizeof ta_number_predicates / sizeof ta_number_predicates[0])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_push(state, ta_number_predicate(value, predicate));
}

/* Object.fromEntries (20.1.2.7) over an iterable a native iterator walks: each entry's 0 and 1
 * become a data property of a new ordinary object. A guest iterator, an accessor element and a
 * key that needs ToPrimitive are unsupported (d-native-reentry). */
bool ta_define_entry(ta_tinyscript_executor *state, const ta_data_entry *entry)
{
    const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_key key;
    if (!ta_property_key(state, entry->key, &key)) return false;
    ta_descriptor_input d = {.fields = (1u << TA_DESC_VALUE) | (1u << TA_DESC_WRITABLE) | (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE),
        .values = {[TA_DESC_VALUE] = entry->value, [TA_DESC_WRITABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_ENUMERABLE] = yes}};
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, entry->target, key, d})) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_object_from_entries(ta_tinyscript_executor *state, ta_binary64 iterable)
{
    ta_binary64 iterator;
    if (!ta_native_iterator(state, iterable, &iterator)) return false;
    if (ta_tag_kind(iterator.bits) == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Object.fromEntries: the value is not iterable");
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 target = ta_pack_value(TA_RECORD, ta_pop(state));
    if (!ta_push_slot(state, target)) return false; /* The result, left on the stack. */
    for (;;) {
        ta_list_step step;
        if (!ta_native_iterator_step(state, iterator, &step)) return false;
        if (!step.more) break;
        if (!ta_object_type(ta_tag_kind(step.value.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Object.fromEntries: an entry is not an object");
        ta_list_item name = {.receiver = step.value, .index = 0}, value = {.receiver = step.value, .index = 1};
        if (!ta_list_read(state, &name) || !ta_list_read(state, &value) ||
            !ta_define_entry(state, &(ta_data_entry){target, name.value, value.value})) return false;
    }
    return true;
}
