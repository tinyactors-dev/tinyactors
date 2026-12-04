/* Built-in errors: error prototypes, construction, causes and error operations. */
#include "runtime.h"

bool ta_ensure_error_prototype(ta_tinyscript_invocation *state, unsigned kind)
{
    if (!ta_ensure_root(state)) return false;
    for (unsigned index = TA_ERROR_ERROR;; index = kind) {
        if (!state->hot.well_known[TA_WELL_KNOWN_ERROR_PROTOTYPE + index]) {
            ta_record *base = index == TA_ERROR_ERROR ? state->hot.root : ta_record_at(state, state->hot.well_known[TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR]);
            if (!ta_new_record(state, base, NULL)) return false;
            ta_record *proto = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_NAME), ta_pack_value(TA_STRING, TA_ERROR_NAME_REFERENCE + (int32_t)index)) ||
                !ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_MESSAGE), ta_pack_value(TA_STRING, INT32_MIN))) return false;
            if (!ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_CONSTRUCTOR), ta_pack_value(TA_NATIVE, ta_error_constructors[index]))) return false;
            if (index == TA_ERROR_ERROR && !ta_hidden_field(state, proto, ta_native_key(TA_NATIVE_TOSTRING),
                    ta_pack_value(TA_NATIVE, TA_NATIVE_ERROR_TOSTRING))) return false;
            state->hot.well_known[TA_WELL_KNOWN_ERROR_PROTOTYPE + index] = proto->identity;
        }
        if (index == kind) return true;
    }
}

static bool ta_make_error(ta_tinyscript_invocation *state, ta_binary64 prototype, ta_binary64 message)
{
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_object *object = state->hot.objects - (uint32_t)state->hot.values[state->hot.value_count - 1].number;
    object->value.ordinary.error = true;
    ta_record *error = object->value.ordinary.record;
    error->prototype = prototype;
    if (ta_tag_kind(message.bits) != TA_VOID) {
        if (ta_tag_kind(message.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, message)) return false;
        if (!ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_MESSAGE), ta_pack_value(TA_STRING, ta_pop(state)))) return false;
    }
    return true;
}

/* A native data field can be copied immediately. For an accessor, install
 * the ordinary hidden destination and let the WASM continuation call Get on
 * the original options object before it requests the first iterator value. */
bool ta_error_cause(ta_tinyscript_invocation *state, ta_record *error, ta_binary64 options, ta_binary64 *deferred)
{
    if (!ta_object_type(ta_tag_kind(options.bits))) return true;
    ta_binary64 owner = options, cause;
    if (!ta_function_properties(state, &owner)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_CAUSE);
    if (!ta_chain_lookup(state, owner, &key, &cause.bits, NULL)) return true;
    ta_accessor_descriptor descriptor;
    if (ta_accessor_pair(state, cause.bits, &descriptor)) {
        if (ta_tag_kind(descriptor.get.bits) != TA_VOID) {
            if (!deferred) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            *deferred = options;
        }
        cause = ta_pack_value(TA_VOID, 0);
    }
    return ta_hidden_field(state, error, key, cause);
}

bool ta_invoke_error(ta_tinyscript_invocation *state, unsigned kind, ta_native_arguments args, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits))) {
        if (!ta_ensure_error_prototype(state, kind)) return false;
        prototype = ta_pack_value(TA_RECORD, state->hot.well_known[TA_WELL_KNOWN_ERROR_PROTOTYPE + kind]);
    }
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = args.count ? args.values[0] : absent, second = args.count > 1 ? args.values[1] : absent;
    if (kind == TA_ERROR_AGGREGATEERROR) {
        if (!ta_make_error(state, prototype, second)) return false;
    } else if (kind == TA_ERROR_SUPPRESSEDERROR) {
        if (!ta_make_error(state, prototype, args.count > 2 ? args.values[2] : absent)) return false;
        ta_record *error = ta_record_at(state, state->hot.values[state->hot.value_count - 1].number);
        if (!ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_ERROR), first) ||
            !ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_SUPPRESSED), second)) return false;
    } else if (!ta_make_error(state, prototype, first)) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

bool ta_error_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 options = {0}, message = {0};
    if (intrinsic == TA_INTRINSIC_ERROR_IS_ERROR) {
        ta_binary64 value = state->hot.values[--state->hot.value_count];
        const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ?
            ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
        return ta_push(state, object && object->value.ordinary.error);
    }
    if (intrinsic == TA_INTRINSIC_ERROR_NEW) {
        options = state->hot.values[--state->hot.value_count];
        message = state->hot.values[--state->hot.value_count];
    }
    uint32_t kind = ta_integer_bits(ta_pop(state));
    if (!kind || kind >= TA_ERROR_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_ensure_error_prototype(state, kind)) return false;
    uint32_t prototype = state->hot.well_known[TA_WELL_KNOWN_ERROR_PROTOTYPE + kind];
    if (intrinsic == TA_INTRINSIC_ERROR_PROTOTYPE) return ta_push(state, prototype);
    if (!ta_make_error(state, ta_pack_value(TA_RECORD, prototype), message)) return false;
    return ta_error_cause(state, ta_record_at(state, state->hot.values[state->hot.value_count - 1].number), options, NULL);
}
