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
 * shift, push, includes, indexOf, lastIndexOf, join and toString) run in the array native unless the
 * receiver can run guest code in one of their steps: a Proxy, an accessor among its elements or on
 * its chain, a length that is a getter, join's element whose ToString is the program's. Then they are
 * arrElements in builtins/array.ts, whose mode is the method's here. */
enum {
    TA_ELEMENTS_REVERSE, TA_ELEMENTS_TO_REVERSED, TA_ELEMENTS_WITH, TA_ELEMENTS_TO_SPLICED, TA_ELEMENTS_COPY_WITHIN,
    TA_ELEMENTS_FILL, TA_ELEMENTS_UNSHIFT, TA_ELEMENTS_SHIFT, TA_ELEMENTS_PUSH, TA_ELEMENTS_INCLUDES, TA_ELEMENTS_INDEX_OF,
    TA_ELEMENTS_LAST_INDEX_OF, TA_ELEMENTS_JOIN, TA_ELEMENTS_LOCALES, TA_ELEMENTS_TO_STRING, TA_ELEMENTS_MODES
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
    if (hot->plain_chain.parent == parent.bits && hot->plain_chain.epoch == hot->field_epoch) return true;
    for (ta_binary64 object = parent; ta_tag_kind(object.bits) != TA_NULL && !chain->proxy; object = ta_parent_ref(state, object)) {
        uint8_t holder = ta_tag_kind(object.bits);
        chain->proxy = ta_proxy_object(state, object) != NULL;
        if (chain->proxy || chain->accessor || (holder != TA_RECORD && holder != TA_ARRAY) || !(uint32_t)object.bits) continue;
        if (!ta_elements_index_accessor(state, object, &chain->accessor)) return false;
    }
    if (!chain->accessor && !chain->proxy) {
        hot->plain_chain.parent = parent.bits;
        hot->plain_chain.epoch = hot->field_epoch;
    }
    return true;
}

/* A method's mode and the record or array it runs on. */
typedef struct { unsigned mode; ta_binary64 receiver; } ta_elements_on;

/* Whether a step of the method can meet a getter: a length getter, or an index accessor on the
 * receiver or its chain (push reads only its chain's: the indices it writes are past the
 * receiver's). Looked for only once the program has defined an accessor. An object that inherits
 * from a Proxy stays the native's, which refuses it. */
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
    if (chain.proxy) return true;
    *guest = own || chain.accessor;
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
    if (array && array->elements.dense) {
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
    for (uint32_t i = 0; i < state->frame_count; ++i) {
        const ta_frame *frame = ta_frame_at(state, i);
        if (frame->function == elements && frame->locals[0].number == 12 && frame->locals[1].bits == list.bits) return true;
    }
    return false;
}
