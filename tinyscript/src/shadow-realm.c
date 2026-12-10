/* ShadowRealm (the ShadowRealm proposal) and its WrappedFunctions. A ShadowRealm is a boxed record of
 * brand TA_BRAND_SHADOW_REALM whose primitive is the index of a guest realm of its own (realm.c).
 * evaluate, importValue and a WrappedFunction's call are builtins/shadow-realm.ts (d-bc-builtins),
 * entered from here once the receiver is checked; this file keeps their leaf operations
 * (ta_shadow_realm_operation): evaluate compiles its source as eval code in that realm
 * (ta_guest_realm_eval), and importValue compiles a module text the image keeps as an instance of
 * the realm's own. A WrappedFunction is a built-in closure over WRAPPED_FUNCTION_CALL whose state is
 * the array [target, realm]; its [[Realm]] is the realm the array names (ta_wrapped_function_realm). */
#include "runtime.h"

/* A WrappedFunction's state: its target and its realm. */
enum { TA_WRAPPED_TARGET, TA_WRAPPED_REALM, TA_WRAPPED_WIDTH };

/* The realm index of a ShadowRealm, or false for a receiver that is none. */
static bool ta_shadow_realm_of(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t *realm)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return false;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_SHADOW_REALM) return false;
    *realm = (uint32_t)((const ta_boxed_record *)object->value.ordinary.record)->primitive.number;
    return true;
}

uint32_t ta_wrapped_function_realm(const ta_tinyscript_executor *state, ta_binary64 slots)
{
    const ta_array *array = ta_tag_kind(slots.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(slots)) : NULL;
    if (!array || !array->elements.dense || array->elements.size != TA_WRAPPED_WIDTH) return 0;
    return (uint32_t)((ta_binary64){.bits = array->elements.values[TA_WRAPPED_REALM]}).number;
}

bool ta_shadow_realm_construct(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    if (ta_tag_kind(prototype.bits) != TA_RECORD &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_SHADOWREALM), &prototype)) return false;
    uint32_t realm;
    if (!ta_guest_realm_open(state, &realm)) return false;
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), ta_pack_value(TA_NUMBER, realm))) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = (uint8_t)TA_BRAND_SHADOW_REALM;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* evaluate and importValue run on the driver (ta_shadow_realm_start); a call reaches here only
 * without it. */
bool ta_shadow_realm_method(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    uint32_t realm;
    if (!ta_shadow_realm_of(state, call->receiver, &realm))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "ShadowRealm method called on an incompatible receiver");
    return ta_unsupported(state, "a ShadowRealm method reached without its driver");
}

bool ta_shadow_realm_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_SHADOWREALM)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_SHADOWREALM &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("ShadowRealm")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

/* Whether the specifier's units name the module: a leading "./" ignored, then the same ASCII text
 * as the name a module text of the image is kept under (tinyscript.modules). */
static bool ta_shadow_names(ta_bytes units, ta_bytes name)
{
    size_t at = 0;
    if (units.length >= 4 && units.data[0] == '.' && units.data[1] == 0 && units.data[2] == '/' && units.data[3] == 0) at = 4;
    if (units.length - at != name.length * 2) return false;
    for (size_t i = 0; i < name.length; ++i)
        if (units.data[at + 2 * i] != name.data[i] || units.data[at + 2 * i + 1] != 0 || name.data[i] >= 128) return false;
    return true;
}

/* The text of the module the specifier names, a string pushed; false with nothing pushed for none.
 * The image keeps the text of each module it was given and did not read (--import-candidates). */
static bool ta_shadow_module_text(ta_tinyscript_executor *state, ta_binary64 specifier, bool *found)
{
    *found = false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(specifier), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_input input = {state->program->module_texts, 0, false};
    uint32_t count = input.bytes.data ? ta_unsigned(&input) : 0;
    ta_bytes text = {0};
    for (uint32_t i = 0; i < count && !input.failed && !*found; ++i) {
        ta_bytes name = ta_read_name(&input);
        text = ta_read_name(&input);
        *found = !input.failed && ta_shadow_names(view.units, name);
    }
    if (!*found) return true;
    /* UTF-8 to UTF-16 units: the text was checked as UTF-8 when the image was read. */
    size_t units = 0;
    for (size_t i = 0; i < text.length; ++i)
        units += (text.data[i] & 0xc0) != 0x80 ? (text.data[i] >= 0xf0 ? 2 : 1) : 0;
    ta_buffer *storage = ta_new_units(state, units);
    if (!storage) return false;
    size_t out = 0;
    for (size_t i = 0; i < text.length;) {
        uint8_t lead = text.data[i];
        unsigned width = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        uint32_t point = width == 1 ? lead : lead & (0x7fu >> width);
        for (unsigned k = 1; k < width; ++k) point = point << 6 | (text.data[i + k] & 0x3fu);
        i += width;
        uint16_t pair[2] = {(uint16_t)point, 0};
        unsigned written = 1;
        if (point >= 0x10000) {
            pair[0] = (uint16_t)(0xd800 + ((point - 0x10000) >> 10));
            pair[1] = (uint16_t)(0xdc00 + ((point - 0x10000) & 1023));
            written = 2;
        }
        for (unsigned k = 0; k < written; ++k, out += 2) {
            storage->data[out] = (uint8_t)pair[k];
            storage->data[out + 1] = (uint8_t)(pair[k] >> 8);
        }
    }
    return ta_finish_units(state, storage);
}

/* evaluate, importValue and a WrappedFunction's call (builtins/shadow-realm.ts), the frame and count as
 * ta_iterator_method's: the receiver checked here, the rest in bytecode. evaluate takes the source, the
 * ShadowRealm's realm and the caller's; importValue the specifier, the export name and the same two;
 * a WrappedFunction's call its state and its arguments as a new array. */
bool ta_shadow_realm_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = call->count ? call->frame[2] : undefined, second = call->count > 1 ? call->frame[3] : undefined;
    ta_binary64 caller = ta_pack_value(TA_NUMBER, ta_running_realm(state));
    ta_binary64 operands[4];
    uint32_t id, count;
    if (call->id == TA_NATIVE_WRAPPED_FUNCTION_CALL) { /* Its receiver is its state, [target, realm]. */
        const ta_array *slots = ta_tag_kind(call->frame[0].bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(call->frame[0])) : NULL;
        if (!slots || !slots->elements.dense || slots->elements.size != TA_WRAPPED_WIDTH) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
        operands[1] = ta_pop_slot(state);
        operands[0] = call->frame[0];
        id = TA_BUILTIN_BC_SR_CALL, count = 2;
    } else {
        uint32_t realm;
        bool evaluate = call->id == TA_NATIVE_PROTO_SHADOWREALM_EVALUATE;
        if (!ta_shadow_realm_of(state, call->frame[0], &realm))
            return ta_language_error(state, TA_ERROR_TYPEERROR, evaluate ? "ShadowRealm.prototype.evaluate called on an incompatible receiver" :
                "ShadowRealm.prototype.importValue called on an incompatible receiver");
        if (evaluate && ta_tag_kind(first.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "evaluate takes a string");
        if (!evaluate && ta_tag_kind(first.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
        ta_binary64 inner = ta_pack_value(TA_NUMBER, realm);
        if (evaluate) {
            operands[0] = first, operands[1] = inner, operands[2] = caller;
            id = TA_BUILTIN_BC_SR_EVALUATE, count = 3;
        } else {
            operands[0] = first, operands[1] = second, operands[2] = inner, operands[3] = caller;
            id = TA_BUILTIN_BC_SR_IMPORT_VALUE, count = 4;
        }
    }
    state->hot.value_count = call->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){id, operands, count, call->truth_result, TA_RETURN_PLAIN});
}

/* A realm's index, a number the bytecode carries. */
static uint32_t ta_shadow_realm_index(ta_binary64 value)
{
    return ta_tag_kind(value.bits) == TA_NUMBER ? (uint32_t)value.number : 0;
}

/* sr_eval(source, realm, module, failed): source compiled in the realm as eval code (or, with module
 * true, as a module whose result is its exports record) and its run started, its result the call's.
 * A source that does not compile marks failed, an array [false], before its error is thrown. */
static bool ta_shadow_eval_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 failed = ta_pop_slot(state), module = ta_pop_slot(state), realm = ta_pop_slot(state), source = ta_pop_slot(state);
    uint32_t frames = state->frame_count;
    if (ta_tag_kind(source.bits) != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* A compiler.allow denial is the caller's error as it is, not a TypeError: failed is marked then. */
    if (__builtin_expect(state->vet_compile, 0) && ta_tag_kind(failed.bits) == TA_ARRAY)
        state->compile_vet_failed = (uint32_t)(int32_t)ta_unpack_scalar(failed);
    bool evaluated = ta_guest_realm_eval(state, &(ta_guest_eval){source, ta_shadow_realm_index(realm), module.bits == ta_pack_value(TA_BOOLEAN, 1).bits});
    if (state->compile_vet != TA_VET_ASKED) state->compile_vet_failed = 0;
    if (evaluated) return true;
    if (state->hot.pending_error == TA_ERROR_PAUSED || state->frame_count != frames) return false;
    const ta_array *list = ta_tag_kind(failed.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(failed)) : NULL;
    ta_array *marked = list ? ta_writable_array(state, list, ta_unpack_scalar(failed)) : NULL;
    if (marked && marked->elements.dense && marked->elements.size) marked->elements.values[0] = ta_pack_value(TA_BOOLEAN, 1).bits;
    return false;
}

/* sr_error(realm, message): a TypeError of the realm, made there. */
static bool ta_shadow_error_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 message = ta_pop_slot(state), realm = ta_pop_slot(state);
    uint32_t previous = ta_running_realm(state);
    if (!ta_guest_realm_switch(state, ta_shadow_realm_index(realm))) return false;
    bool made = ta_push(state, TA_ERROR_TYPEERROR) && ta_push_slot(state, message) && ta_push_slot(state, ta_pack_value(TA_VOID, 0)) &&
        ta_error_operation(state, TA_INTRINSIC_ERROR_NEW);
    if (!ta_guest_realm_switch(state, previous) || !made) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* sr_wrap(target, realm, length, name): WrappedFunctionCreate's object in the realm, its length and
 * name as CopyNameAndLength read them. */
static bool ta_shadow_wrap_intrinsic(ta_tinyscript_executor *state)
{
    /* Its operands stay on the stack, rooted, while the state and the function are made. */
    uint32_t index = ta_shadow_realm_index(*ta_peek(state, 2));
    const ta_binary64 slots[TA_WRAPPED_WIDTH] = {*ta_peek(state, 3), ta_pack_value(TA_NUMBER, index)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){slots, TA_WRAPPED_WIDTH}, false)) return false;
    ta_binary64 name = *ta_peek(state, 1), length = *ta_peek(state, 2);
    if (ta_tag_kind(name.bits) != TA_STRING) name = ta_pack_value(TA_STRING, INT32_MIN);
    if (!ta_make_wrapped_function(state, &(ta_wrapped_creation){*ta_peek(state, 0),
            ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, index), length, name})) return false;
    ta_binary64 wrapped = ta_pop_slot(state);
    ta_drop(state, 5);
    return ta_push_slot(state, wrapped);
}

/* sr_settle(realm, value, rejected): a new %Promise% of the realm, fulfilled or rejected with value. */
static bool ta_shadow_settle_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 rejected = ta_pop_slot(state), value = ta_pop_slot(state), realm = ta_pop_slot(state);
    uint32_t previous = ta_running_realm(state);
    if (!ta_push_slot(state, value) || !ta_guest_realm_switch(state, ta_shadow_realm_index(realm))) return false;
    bool made = ta_promise_make(state);
    ta_binary64 promise = made ? *ta_peek(state, 0) : ta_pack_value(TA_VOID, 0);
    made = made && ta_promise_conclude(state, &(ta_promise_conclusion){promise, value,
        rejected.bits == ta_pack_value(TA_BOOLEAN, 1).bits});
    if (!ta_guest_realm_switch(state, previous) || !made) return false;
    ta_drop(state, 2);
    return ta_push_slot(state, promise);
}

/* sr_has_export(record, name): whether a module instance's exports record has the export. */
static bool ta_shadow_has_export_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 name = ta_pop_slot(state), exports = ta_pop_slot(state);
    const ta_record *record = ta_tag_kind(exports.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(exports)) : NULL;
    ta_key key;
    uint64_t word;
    if (!record || !ta_property_key(state, name, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_record_own(record, &key, &word)));
}

bool ta_shadow_realm_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    switch (intrinsic) {
    case TA_INTRINSIC_SR_EVAL: return ta_shadow_eval_intrinsic(state);
    case TA_INTRINSIC_SR_ERROR: return ta_shadow_error_intrinsic(state);
    case TA_INTRINSIC_SR_WRAP: return ta_shadow_wrap_intrinsic(state);
    case TA_INTRINSIC_SR_REALM: /* sr_realm(function): GetFunctionRealm's index. */
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_function_realm(state, ta_pop_slot(state))));
    case TA_INTRINSIC_SR_MODULE: { /* sr_module(specifier): the text of the image's module it names, or undefined. */
        ta_binary64 specifier = ta_pop_slot(state);
        bool found;
        if (ta_tag_kind(specifier.bits) != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_shadow_module_text(state, specifier, &found)) return false;
        return found || ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    case TA_INTRINSIC_SR_SETTLE: return ta_shadow_settle_intrinsic(state);
    case TA_INTRINSIC_SR_HAS_EXPORT: return ta_shadow_has_export_intrinsic(state);
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
