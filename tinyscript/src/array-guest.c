/* Array.prototype's element methods and Intl's locale lists when a step runs guest code: the checks
 * that keep every other call in the array native (builtin-array.c), and the entries into
 * builtins/array.ts (arrElements, arrLocales) that run the rest as built-ins in bytecode. */
#include "runtime.h"

static bool ta_elements_bc(ta_tinyscript_executor *state, const ta_iterator_method *call, unsigned mode);

static bool ta_elements_typed(const ta_tinyscript_executor *state, ta_binary64 object)
{
    const ta_record *record = ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(object)) : NULL;
    return record && ta_typed_indices(record);
}

/* Array.prototype's element methods (reverse, toReversed, with, toSpliced, copyWithin, fill, unshift,
 * shift, push, includes, indexOf, lastIndexOf, join, toString, at and pop) run in the array native unless the
 * receiver can run guest code in one of their steps: a Proxy, an accessor among its elements or on
 * its chain, a length that is a getter, join's element whose ToString is the program's. Then they are
 * arrElements in builtins/array.ts, whose mode is the method's here. */
enum {
    TA_ELEMENTS_REVERSE, TA_ELEMENTS_TO_REVERSED, TA_ELEMENTS_WITH, TA_ELEMENTS_TO_SPLICED, TA_ELEMENTS_COPY_WITHIN,
    TA_ELEMENTS_FILL, TA_ELEMENTS_UNSHIFT, TA_ELEMENTS_SHIFT, TA_ELEMENTS_PUSH, TA_ELEMENTS_INCLUDES, TA_ELEMENTS_INDEX_OF,
    TA_ELEMENTS_LAST_INDEX_OF, TA_ELEMENTS_JOIN, TA_ELEMENTS_LOCALES, TA_ELEMENTS_TO_STRING, TA_ELEMENTS_AT, TA_ELEMENTS_POP, TA_ELEMENTS_MODES
};

static unsigned ta_elements_mode(uint32_t id)
{
    static const uint16_t natives[TA_ELEMENTS_MODES] = {
        [TA_ELEMENTS_REVERSE] = TA_NATIVE_PROTO_ARRAY_REVERSE, [TA_ELEMENTS_TO_REVERSED] = TA_NATIVE_ARRAY_TO_REVERSED,
        [TA_ELEMENTS_WITH] = TA_NATIVE_ARRAY_WITH, [TA_ELEMENTS_TO_SPLICED] = TA_NATIVE_PROTO_ARRAY_TOSPLICED,
        [TA_ELEMENTS_COPY_WITHIN] = TA_NATIVE_PROTO_ARRAY_COPYWITHIN, [TA_ELEMENTS_FILL] = TA_NATIVE_PROTO_ARRAY_FILL,
        [TA_ELEMENTS_UNSHIFT] = TA_NATIVE_PROTO_ARRAY_UNSHIFT, [TA_ELEMENTS_SHIFT] = TA_NATIVE_PROTO_ARRAY_SHIFT,
        [TA_ELEMENTS_PUSH] = TA_NATIVE_ARRAY_APPEND, [TA_ELEMENTS_INCLUDES] = TA_NATIVE_ARRAY_INCLUDES,
        [TA_ELEMENTS_INDEX_OF] = TA_NATIVE_ARRAY_INDEX_OF, [TA_ELEMENTS_LAST_INDEX_OF] = TA_NATIVE_ARRAY_LAST_INDEX_OF,
        [TA_ELEMENTS_JOIN] = TA_NATIVE_PROTO_ARRAY_JOIN, [TA_ELEMENTS_TO_STRING] = TA_NATIVE_PROTO_ARRAY_TOSTRING,
        [TA_ELEMENTS_AT] = TA_NATIVE_ARRAY_AT, [TA_ELEMENTS_POP] = TA_NATIVE_ARRAY_POP,
    };
    unsigned mode = 0;
    while (mode < TA_ELEMENTS_MODES && natives[mode] != id) ++mode;
    return mode;
}

/* Whether object holds an accessor under an index key: found; false with an error pending. An
 * array's accessors are marked on it (one under a name counts too). */
static bool ta_elements_index_accessor(ta_tinyscript_executor *state, ta_binary64 object, bool *found)
{
    *found = false;
    if (ta_tag_kind(object.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(object));
        *found = !array || array->has_own_accessors;
        return true;
    }
    ta_own_source data = {0};
    if (!ta_own_source_for(state, object, &data)) return false;
    if (data.byte_indices || data.string.units.length) return true; /* A typed array's or a String's indices are data. */
    for (uint32_t slot = 0; slot < data.named + data.slots && !*found; ++slot) {
        ta_map_pair item;
        if (!ta_own_slot_value(state, (ta_own_position){&data, slot}, &item)) return false;
        *found = item.key.type == TA_NUMBER && ta_tag_kind(item.value) == TA_ACCESSOR;
    }
    return true;
}

/* What a receiver's chain, from its prototype, holds: an index accessor, a Proxy. */
typedef struct { bool accessor, proxy; } ta_elements_chain;

/* The chain from parent, remembered as plain_chain when it holds neither (ta_elements_plain). */
static bool ta_elements_chain_of(ta_tinyscript_executor *state, ta_binary64 parent, ta_elements_chain *chain)
{
    *chain = (ta_elements_chain){false, false};
    ta_hot_state *hot = ta_hot(state);
    if (hot->plain_chain.parent == parent.bits && ta_cache_epoch_valid(hot, hot->plain_chain.epoch)) return true;
    for (ta_binary64 object = parent; ta_tag_kind(object.bits) != TA_NULL && !chain->proxy; object = ta_parent_ref(state, object)) {
        uint8_t holder = ta_tag_kind(object.bits);
        chain->proxy = ta_proxy_object(state, object) != NULL;
        if (chain->proxy || chain->accessor || (holder != TA_RECORD && holder != TA_ARRAY) || !(uint32_t)object.bits) continue;
        if (!ta_elements_index_accessor(state, object, &chain->accessor)) return false;
    }
    if (!chain->accessor && !chain->proxy) {
        hot->plain_chain.parent = parent.bits;
        hot->plain_chain.epoch = ta_chain_epoch(hot, (uint32_t)parent.bits);
    }
    return true;
}

/* Whether receiver is an array whose element writes past its end meet no accessor and no Proxy: no
 * accessor of its own and a chain that holds neither (ta_elements_plain), walked and remembered as
 * plain_chain when the cache does not answer. False with an error pending only when the walk failed. */
bool ta_array_chain_plain(ta_tinyscript_executor *state, ta_binary64 receiver, bool *plain)
{
    *plain = ta_elements_plain(state, receiver);
    if (*plain || ta_tag_kind(receiver.bits) != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
    if (!array || array->has_own_accessors) return true;
    ta_elements_chain chain;
    if (!ta_elements_chain_of(state, ta_parent_ref(state, receiver), &chain)) return false;
    *plain = !chain.accessor && !chain.proxy;
    return true;
}

/* A method's mode and the record or array it runs on. */
typedef struct { unsigned mode; ta_binary64 receiver; } ta_elements_on;

/* Whether a step of the method can meet a getter: a length getter, or an index accessor on the
 * receiver or its chain (push reads only its chain's: the indices it writes are past the
 * receiver's). Looked for only once the program has defined an accessor, as a Proxy made a
 * prototype marks one: an object that inherits from a Proxy reads it by its traps, here too. */
static bool ta_elements_accessors(ta_tinyscript_executor *state, ta_elements_on on, bool *guest)
{
    ta_binary64 receiver = on.receiver;
    uint8_t kind = ta_tag_kind(receiver.bits);
    *guest = false;
    if (!state->hot.has_guest_accessors) return true;
    bool own = false;
    if (!(on.mode == TA_ELEMENTS_PUSH && kind == TA_ARRAY) && (uint32_t)receiver.bits && !ta_elements_index_accessor(state, receiver, &own))
        return false;
    ta_elements_chain chain;
    if (!ta_elements_chain_of(state, ta_parent_ref(state, receiver), &chain)) return false;
    *guest = own || chain.accessor || chain.proxy;
    if (*guest || kind == TA_ARRAY) return true;
    ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &length}, &raw);
    *guest = ta_tag_kind(raw) == TA_ACCESSOR;
    return true;
}

bool ta_elements_getters(ta_tinyscript_executor *state, ta_binary64 object, bool *guest)
{
    uint8_t kind = ta_tag_kind(object.bits);
    *guest = false;
    if (kind != TA_RECORD && kind != TA_ARRAY) return true;
    return ta_elements_accessors(state, (ta_elements_on){TA_ELEMENTS_JOIN, object}, guest);
}

/* Whether join meets an element whose ToString can run guest code, or a getter. */
static bool ta_elements_join_guest(ta_tinyscript_executor *state, ta_binary64 receiver, bool *guest)
{
    if (!ta_elements_accessors(state, (ta_elements_on){TA_ELEMENTS_JOIN, receiver}, guest)) return false;
    if (*guest) return true;
    const ta_array *array = ta_tag_kind(receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (array && !array->sparse) {
        *guest = ta_elements_text_guest(state, array);
        return true;
    }
    ta_own_source data = {0};
    if (!ta_own_source_for(state, receiver, &data)) return false;
    for (uint32_t slot = 0; slot < data.named + data.slots && !*guest; ++slot) {
        ta_map_pair item;
        if (!ta_own_slot_value(state, (ta_own_position){&data, slot}, &item)) return false;
        *guest = item.key.type == TA_NUMBER && ta_text_guest(state, (ta_binary64){.bits = item.value});
    }
    return true;
}

/* Whether a call of the method on receiver runs guest code the array native refuses, so that it runs
 * here from its start, before the native could run any (its replay would, and running it again
 * here would repeat it): a Proxy receiver, a getter it meets, join's element whose ToString is
 * guest code, or toString's join that is a getter, a function of the program's, or the built-in
 * join that would run here. */
static bool ta_elements_guest(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *guest)
{
    unsigned mode = ta_elements_mode(call->id);
    ta_binary64 receiver = call->frame[0];
    uint8_t kind = ta_tag_kind(receiver.bits);
    *guest = ta_proxy_object(state, receiver) != NULL;
    if (*guest || (kind != TA_RECORD && kind != TA_ARRAY)) return true;
    if (mode == TA_ELEMENTS_POP) { /* pop replays a getter it meets in its native (ta_list_read): a Proxy runs here. */
        ta_elements_chain chain;
        if (!ta_elements_chain_of(state, ta_parent_ref(state, receiver), &chain)) return false;
        *guest = chain.proxy;
        return true;
    }
    /* fill of a typed array with an object: each Set converts it, which may be guest code. */
    *guest = mode == TA_ELEMENTS_FILL && call->count && ta_object_type(ta_tag_kind(call->frame[2].bits)) && ta_elements_typed(state, receiver);
    if (*guest) return true;
    if (mode == TA_ELEMENTS_JOIN) return ta_elements_join_guest(state, receiver, guest);
    if (mode != TA_ELEMENTS_TO_STRING) return ta_elements_accessors(state, (ta_elements_on){mode, receiver}, guest);
    ta_key key = ta_native_key(TA_NATIVE_PROTO_ARRAY_JOIN);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw);
    if (raw == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ARRAY_JOIN).bits) return ta_elements_join_guest(state, receiver, guest);
    *guest = ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == TA_FUNCTION;
    return true;
}

bool ta_elements_restart(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    return ta_elements_bc(state, call, ta_elements_mode(call->id));
}

bool ta_elements_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven)
{
    unsigned mode = ta_elements_mode(call->id);
    *driven = false;
    if (mode == TA_ELEMENTS_MODES) return true;
    if (!ta_elements_guest(state, call, driven)) return false;
    return !*driven || ta_elements_bc(state, call, mode);
}

/* arrElements(mode, O, args): the call's arguments in an array, the frame its own. */
static bool ta_elements_bc(ta_tinyscript_executor *state, const ta_iterator_method *call, unsigned mode)
{
    if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    const ta_binary64 operands[] = {{.number = mode}, call->frame[0], ta_pop_slot(state)};
    state->hot.value_count = call->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_ELEMENTS, operands, 3, call->truth_result, TA_RETURN_PLAIN});
}

bool ta_elements_locales_start(ta_tinyscript_executor *state, const ta_locales_request *request)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    const ta_binary64 operands[] = {request->frame[1], request->frame[0], ta_pack_value(TA_BOOLEAN, request->construct),
        request->frame[2], request->count > 1 ? request->frame[3] : undefined};
    state->hot.value_count = request->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_LOCALES, operands, 5, request->truth_result, TA_RETURN_PLAIN});
}

bool ta_array_joining(ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_prepared_function *elements = &ta_builtins_module.functions[ta_builtins_entries[TA_BUILTIN_BC_ARR_ELEMENTS]];
    for (uint32_t i = 0; i < state->session.frame_count; ++i) {
        const ta_frame *frame = ta_frame_at(state, i);
        const ta_binary64 *parameters = frame->locals + frame->function->parameter_base;
        if (frame->function == elements && parameters[0].number == 12 && parameters[1].bits == list.bits) return true;
    }
    return false;
}

/* ---- slice, splice, concat and flat; subarray and the buffers' slice ----
 *
 * They run in their natives unless a step can meet guest code: a receiver that is a Proxy, an
 * array whose species is not plainly %Array% (ArraySpeciesCreate), a length or
 * Symbol.isConcatSpreadable that is a getter, an index getter; for the views, a start or end that is
 * an object or a species that is not plainly the receiver's kind's. Then they are arrSpecies in
 * builtins/array.ts and taView in builtins/typed-array.ts, whose modes are these. */
enum { TA_SPECIES_SLICE, TA_SPECIES_SPLICE, TA_SPECIES_CONCAT, TA_SPECIES_FLAT, TA_SPECIES_SUBARRAY, TA_SPECIES_BUFFER, TA_SPECIES_SHARED };

static bool ta_species_guest_value(ta_tinyscript_executor *state, uint64_t raw)
{
    uint8_t kind = ta_tag_kind(raw);
    if (kind == 0) return true;
    if (kind != TA_ACCESSOR) return ta_object_type(kind);
    ta_accessor_descriptor pair;
    return !ta_accessor_pair(state, raw, &pair) || (ta_callable(pair.get) && ta_tag_kind(pair.get.bits) != TA_NATIVE);
}

/* Whether reading an object can run guest code the array native refuses: a Proxy, a length that
 * is a getter or an object (an array's is its own number), concat's Symbol.isConcatSpreadable that
 * is a getter. */
static bool ta_species_guest_read(ta_tinyscript_executor *state, ta_binary64 item, bool concat)
{
    uint8_t kind = ta_tag_kind(item.bits);
    if (!ta_object_type(kind)) return false;
    if (ta_proxy_object(state, item)) return true; /* A callable one too: its length is read by its traps. */
    if (ta_callable(item)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (kind != TA_ARRAY) {
        ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
        ta_chain_lookup(state, (ta_key_query){item, &length}, &raw);
        if (ta_species_guest_value(state, raw)) return true;
    }
    if (!concat) return false;
    ta_key spreadable = ta_protocol_key(TA_WELL_KNOWN_ISCONCATSPREADABLE);
    raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){item, &spreadable}, &raw);
    return ta_tag_kind(raw) != TA_ACCESSOR ? ta_tag_kind(raw) == 0 : ta_species_guest_value(state, raw);
}

/* A subarray's or an ArrayBuffer slice's start: whether it meets guest code (a start or end that is
 * an object, or a species that is not plainly the receiver's kind's), the receiver's length before
 * the conversions, and a subarray's length-tracking flag, byte offset and ArrayBuffer. A receiver
 * the native refuses (no typed array; a shared or detached ArrayBuffer) stays the native's. */
typedef struct { bool guest; double length, tracking, offset; ta_binary64 buffer; } ta_species_shape;

/* Whether an ArrayBuffer or SharedArrayBuffer slice's SpeciesConstructor is plainly the receiver's
 * kind's intrinsic: the receiver's constructor is it, and its @@species the intrinsic getter. */
static bool ta_species_buffer_plain(ta_tinyscript_executor *state, ta_binary64 receiver, bool shared)
{
    ta_binary64 standard = ta_pack_value(TA_NATIVE, shared ? TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER : TA_NATIVE_GLOBAL_ARRAYBUFFER);
    ta_binary64 holder = standard;
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw);
    if (raw != standard.bits || !ta_function_properties(state, &holder)) return false;
    raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, &species}, &raw);
    ta_accessor_descriptor pair;
    return ta_tag_kind(raw) == TA_ACCESSOR && ta_accessor_pair(state, raw, &pair) &&
        pair.get.bits == ta_pack_value(TA_NATIVE, shared ? TA_NATIVE_GET_SHAREDARRAYBUFFER_SPECIES : TA_NATIVE_GET_ARRAYBUFFER_SPECIES).bits;
}

static bool ta_species_view_shape(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_species_shape *shape)
{
    ta_binary64 receiver = call->frame[0];
    bool converts = false;
    for (uint32_t i = 0; i < call->count && i < 2; ++i) converts = converts || ta_object_type(ta_tag_kind(call->frame[2 + i].bits));
    if (call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY) {
        if (!ta_byte_array_at(state, receiver)) return true;
        shape->guest = converts || !ta_typed_default_species(state, receiver);
        if (!shape->guest) return true;
        if (!ta_view_buffer(state, receiver)) return false;
        const ta_byte_box *box = ta_byte_array_at(state, receiver);
        shape->length = ta_typed_length(state, receiver);
        shape->tracking = box->tracking;
        shape->offset = box->offset;
        shape->buffer = ta_pack_value(TA_RECORD, box->buffer);
        return true;
    }
    bool shared = call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE;
    const ta_buffer_box *buffer = ta_buffer_at(state, receiver);
    if (!buffer || buffer->shared != shared || buffer->detached) return true;
    shape->guest = converts || !ta_species_buffer_plain(state, receiver, shared);
    shape->length = buffer->length;
    return true;
}

bool ta_species_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven)
{
    ta_binary64 receiver = call->frame[0], undefined = ta_pack_value(TA_VOID, 0);
    bool concat = call->id == TA_NATIVE_PROTO_ARRAY_CONCAT;
    bool view = call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY || call->id == TA_NATIVE_PROTO_ARRAYBUFFER_SLICE ||
        call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE;
    ta_species_shape shape = {.buffer = undefined};
    if (view && !ta_species_view_shape(state, call, &shape)) return false;
    bool guest = shape.guest;
    if (!view) {
        guest = ta_species_guest_read(state, receiver, concat) ||
            (ta_tag_kind(receiver.bits) == TA_ARRAY && !ta_default_array_species(state, receiver));
        for (uint32_t i = 0; concat && !guest && i < call->count; ++i) guest = ta_species_guest_read(state, call->frame[2 + i], true);
        /* An index getter on the receiver, an item or their chains: a Get in bytecode runs it. */
        if (!guest && !ta_elements_getters(state, receiver, &guest)) return false;
        for (uint32_t i = 0; concat && !guest && i < call->count; ++i)
            if (!ta_elements_getters(state, call->frame[2 + i], &guest)) return false;
    }
    /* flat reads nested arrays the receiver's scan does not reach: once the program has made a Proxy
     * or a getter, one of them may be either. */
    if (call->id == TA_NATIVE_PROTO_ARRAY_FLAT && ta_object_type(ta_tag_kind(receiver.bits)))
        guest = guest || state->hot.has_proxies || state->hot.has_guest_accessors;
    *driven = guest;
    if (!guest) return true;
    unsigned mode = concat ? TA_SPECIES_CONCAT : call->id == TA_NATIVE_PROTO_ARRAY_SPLICE ? TA_SPECIES_SPLICE :
        call->id == TA_NATIVE_PROTO_ARRAY_FLAT ? TA_SPECIES_FLAT :
        call->id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY ? TA_SPECIES_SUBARRAY :
        call->id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE ? TA_SPECIES_SHARED : view ? TA_SPECIES_BUFFER : TA_SPECIES_SLICE;
    if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    ta_binary64 arguments = ta_pop_slot(state);
    state->hot.value_count = call->base;
    if (!view) {
        const ta_binary64 operands[] = {{.number = mode}, receiver, arguments};
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_SPECIES, operands, 3, call->truth_result, TA_RETURN_PLAIN});
    }
    /* A subarray's byte offset and element size; its receiver's length before the conversions. */
    const ta_byte_box *box = mode == TA_SPECIES_SUBARRAY ? ta_byte_array_at(state, receiver) : NULL;
    const ta_binary64 operands[] = {{.number = mode}, receiver, arguments, {.number = shape.length}, ta_pack_value(TA_BOOLEAN, shape.tracking != 0),
        {.number = shape.offset}, {.number = box ? (double)ta_element_size(box->type) : 1}, shape.buffer};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_VIEW, operands, 8, call->truth_result, TA_RETURN_PLAIN});
}

/* ta_view_default(receiver, mode): the constructor SpeciesConstructor answers when it finds none,
 * the receiver's own kind's. */
bool ta_view_default_intrinsic(ta_tinyscript_executor *state)
{
    unsigned mode = (unsigned)ta_pop_slot(state).number;
    ta_binary64 receiver = ta_pop_slot(state);
    if (mode == TA_SPECIES_BUFFER) return ta_push_realm_native(state, TA_NATIVE_GLOBAL_ARRAYBUFFER);
    if (mode == TA_SPECIES_SHARED) return ta_push_realm_native(state, TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER);
    const ta_byte_box *box = ta_byte_array_at(state, receiver);
    return ta_push_slot(state, ta_pack_value(TA_NATIVE, box ? ta_typedarray_constructor(box->type) : 0));
}

/* ta_view_check(receiver, made, mode): a subarray's result is a typed array in bounds of the
 * receiver's content type (ValidateTypedArray); an ArrayBuffer slice's another ArrayBuffer, neither
 * shared, immutable nor detached (25.1.6.7 steps 16 to 20, 25.2.5.6 steps 15 to 17), whose sameness
 * is of the data blocks, so a second object over the receiver's block fails. made pushed. */
bool ta_view_check_intrinsic(ta_tinyscript_executor *state)
{
    unsigned mode = (unsigned)ta_pop_slot(state).number;
    ta_binary64 value = ta_pop_slot(state), receiver = ta_pop_slot(state);
    if (mode == TA_SPECIES_SUBARRAY) {
        const ta_byte_box *made = ta_byte_array_at(state, value), *exemplar = ta_byte_array_at(state, receiver);
        if (!made) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor did not make a typed array");
        if (ta_detached_view(state, value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a typed array out of bounds");
        if (exemplar && (made->type >= TA_ELEMENT_BIGINT64) != (exemplar->type >= TA_ELEMENT_BIGINT64))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot mix BigInt and other types, use explicit conversions");
        return ta_push_slot(state, value);
    }
    bool shared = mode == TA_SPECIES_SHARED;
    const ta_buffer_box *made = ta_buffer_at(state, value), *source = ta_buffer_at(state, receiver);
    if (!made || made->shared != shared)
        return ta_language_error(state, TA_ERROR_TYPEERROR, shared ? "The species constructor did not make a SharedArrayBuffer" :
            "The species constructor did not make an ArrayBuffer");
    if (made->immutable) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made an immutable ArrayBuffer");
    if (made->detached) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a detached ArrayBuffer");
    if (value.bits == receiver.bits || (shared && source && made->store == source->store))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor answered the buffer being sliced");
    return ta_push_slot(state, value);
}

/* ta_view_copy(receiver, made, first, count): a buffer slice's result of at least count bytes, into
 * which the receiver's bytes from first still in it are copied. made pushed. */
bool ta_view_copy_intrinsic(ta_tinyscript_executor *state)
{
    double count = ta_pop_slot(state).number, first = ta_pop_slot(state).number;
    ta_binary64 value = ta_pop_slot(state), receiver = ta_pop_slot(state);
    const ta_buffer_box *made = ta_buffer_at(state, value), *source = ta_buffer_at(state, receiver);
    if (!made) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if ((double)made->length < count) return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a buffer that is too short");
    if (!source || source->detached) return ta_detached_error(state);
    double copied = first < (double)source->length ? (double)source->length - first : 0;
    if (copied > count) copied = count;
    if (copied > 0) ta_copy(ta_store_data(state, made->store), ta_store_data(state, source->store) + (size_t)first, (size_t)copied);
    return ta_push_slot(state, value);
}
