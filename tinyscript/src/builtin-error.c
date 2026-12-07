/* Built-in errors: error prototypes, construction, causes and error operations. */
#include "builtin.h"

bool ta_ensure_error_prototype(ta_tinyscript_executor *state, unsigned kind)
{
    if (!ta_ensure_root(state)) return false;
    for (unsigned index = TA_ERROR_ERROR;; index = kind) {
        if (!ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + index)) {
            const ta_record *base = index == TA_ERROR_ERROR ? ta_object_prototype(state) : ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR));
            if (!ta_new_record(state, base, NULL)) return false;
            ta_record *proto = ta_new_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_NAME), .value = ta_pack_value(TA_STRING, TA_ERROR_NAME_REFERENCE + (int32_t)index)}) ||
                !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_MESSAGE), .value = ta_pack_value(TA_STRING, INT32_MIN)})) return false;
            if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, ta_error_constructors[index])})) return false;
            if (index == TA_ERROR_ERROR && !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_native_key(TA_NATIVE_TOSTRING), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ERROR_TOSTRING)})) return false;
            if (index == TA_ERROR_ERROR) { /* get and set stack, an accessor (Error Stack Accessor). */
                ta_key stack;
                ta_accessor_descriptor pair = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ERROR_STACK), ta_pack_value(TA_NATIVE, TA_NATIVE_SET_ERROR_STACK)};
                if (!ta_ascii_value(state, ta_text("stack")) || !ta_property_key(state, ta_pop_slot(state), &stack) ||
                    !ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = pair})) return false;
                proto = ta_new_record_at(state, proto->identity);
                if (!ta_hidden_field(state, proto, (ta_property_entry){.key = stack, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
            }
            ta_set_well_known(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + index, proto->identity);
        }
        if (index == kind) return true;
    }
}

static bool ta_make_error(ta_tinyscript_executor *state, ta_binary64 prototype, ta_binary64 message)
{
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_object *object = ta_handle_slot(state, (uint32_t)ta_peek(state, 0)->number);
    object->value.ordinary.error = true;
    ta_record *error = object->value.ordinary.record;
    ta_error_site(state, ta_pack_value(TA_RECORD, (int32_t)ta_peek(state, 0)->number).bits);
    error->prototype = prototype;
    if (ta_tag_kind(message.bits) != TA_VOID) {
        if (ta_tag_kind(message.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, message)) return false;
        if (!ta_hidden_field(state, error, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_MESSAGE), .value = ta_pack_value(TA_STRING, ta_pop(state))})) return false;
    }
    return true;
}

bool ta_type_error_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 message = ta_pop_slot(state);
    if (!ta_ensure_error_prototype(state, TA_ERROR_TYPEERROR) ||
        !ta_make_error(state, ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_TYPEERROR)), message))
        return false;
    return ta_throw_pending(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* A native data field can be copied immediately. For an accessor, install
 * the ordinary hidden destination and let the WASM continuation call Get on
 * the original options object before it requests the first iterator value. */
bool ta_error_cause(ta_tinyscript_executor *state, ta_error_options given, ta_binary64 *deferred)
{
    ta_record *error = given.error;
    ta_binary64 options = given.options;
    if (!ta_object_type(ta_tag_kind(options.bits))) return true;
    ta_key key = ta_fixed_key(TA_FIELD_CAUSE);
    if (ta_proxy_object(state, options)) { /* Its has and get traps run in the continuation, which removes the destination if has answers false. */
        if (!deferred) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        *deferred = options;
        return ta_hidden_field(state, error, (ta_property_entry){.key = key, .value = ta_pack_value(TA_VOID, 0)});
    }
    ta_binary64 owner = options, cause;
    if (!ta_function_properties(state, &owner)) return false;
    if (!ta_chain_lookup(state, (ta_key_query){owner, &key}, &cause.bits)) return true;
    ta_accessor_descriptor descriptor;
    if (ta_accessor_pair(state, cause.bits, &descriptor)) {
        if (ta_tag_kind(descriptor.get.bits) != TA_VOID) {
            if (!deferred) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            *deferred = options;
        }
        cause = ta_pack_value(TA_VOID, 0);
    }
    return ta_hidden_field(state, error, (ta_property_entry){.key = key, .value = cause});
}

bool ta_invoke_error(ta_tinyscript_executor *state, const ta_error_construction *construction)
{
    unsigned kind = construction->kind;
    ta_native_arguments args = construction->args;
    ta_binary64 prototype = construction->prototype;
    if (!ta_object_type(ta_tag_kind(prototype.bits))) {
        if (!ta_ensure_error_prototype(state, kind)) return false;
        prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + kind));
    }
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = args.count ? args.values[0] : absent, second = args.count > 1 ? args.values[1] : absent;
    if (kind == TA_ERROR_AGGREGATEERROR) {
        if (!ta_make_error(state, prototype, second)) return false;
    } else if (kind == TA_ERROR_SUPPRESSEDERROR) {
        if (!ta_make_error(state, prototype, args.count > 2 ? args.values[2] : absent)) return false;
        ta_record *error = ta_new_record_at(state, ta_peek(state, 0)->number);
        if (!ta_hidden_field(state, error, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_ERROR), .value = first}) ||
            !ta_hidden_field(state, error, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_SUPPRESSED), .value = second})) return false;
    } else if (!ta_make_error(state, prototype, first)) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

bool ta_error_operation(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 options = {0}, message = {0};
    if (intrinsic == TA_INTRINSIC_ERROR_IS_ERROR) {
        ta_binary64 value = ta_pop_slot(state);
        const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ?
            ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
        return ta_push(state, object && object->value.ordinary.error);
    }
    if (intrinsic == TA_INTRINSIC_ERROR_NEW) {
        options = ta_pop_slot(state);
        message = ta_pop_slot(state);
    }
    uint32_t kind = ta_integer_bits(ta_pop(state));
    if (!kind || kind >= TA_ERROR_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_ensure_error_prototype(state, kind)) return false;
    uint32_t prototype = ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + kind);
    if (intrinsic == TA_INTRINSIC_ERROR_PROTOTYPE) return ta_push(state, prototype);
    if (!ta_make_error(state, ta_pack_value(TA_RECORD, prototype), message)) return false;
    return ta_error_cause(state, (ta_error_options){ta_new_record_at(state, ta_peek(state, 0)->number), options}, NULL);
}

/* get Error.prototype.stack: an error's text for an object with [[ErrorData]], else undefined.
 * set Error.prototype.stack: a string only, set as SetterThatIgnoresPrototypeProperties sets it. */
bool ta_error_stack(ta_tinyscript_executor *state, const ta_method_call *call)
{
    ta_binary64 receiver = call->receiver;
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Error.prototype.stack requires an object receiver");
    if (call->id == TA_NATIVE_GET_ERROR_STACK) {
        const ta_object *object = ta_tag_kind(receiver.bits) == TA_RECORD ?
            ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD) : NULL;
        if (!object || !object->value.ordinary.error) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        if (!ta_value_string(state, ta_pack_value(TA_ERROR_TEXT, object->value.ordinary.record->identity))) return false;
        return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
    }
    if (ta_tag_kind(call->argument.bits) != TA_STRING)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Error.prototype.stack can only be set to a string");
    ta_key stack;
    if (!ta_ensure_error_prototype(state, TA_ERROR_ERROR) || !ta_ascii_value(state, ta_text("stack")) ||
        !ta_property_key(state, ta_pop_slot(state), &stack)) return false;
    return ta_set_ignoring_prototype(state, &(ta_ignoring_set){receiver, call->argument,
        ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR), stack});
}

/* The error kind a name gives, or TA_ERROR_NONE when no built-in error class has it. */
static unsigned ta_error_kind_named(const ta_tinyscript_executor *state, ta_binary64 name)
{
    ta_string_view view;
    if (ta_tag_kind(name.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(name), &view))
        return TA_ERROR_NONE;
    for (unsigned kind = TA_ERROR_ERROR; kind < TA_ERROR_COUNT; ++kind)
        if (ta_equal(view.units, (ta_bytes){ta_error_names[kind].units, ta_error_names[kind].length})) return kind;
    return TA_ERROR_NONE;
}

/* A host's thrown reply (d-thrown-reply): the imported map is made the error itself, an instance of
 * the built-in error class its name names (that name then left to the prototype), else an Error
 * keeping its name; a string message becomes the error's own message, as the constructor makes
 * it, and its other fields stay its own. Anything but a map is thrown as it came. Pushes the value. */
bool ta_error_from_reply(ta_tinyscript_executor *state, ta_binary64 data)
{
    if (ta_tag_kind(data.bits) != TA_RECORD) return ta_push_slot(state, data);
    double handle = ta_unpack_scalar(data);
    ta_record *error = ta_new_record_at(state, handle);
    ta_key name = ta_fixed_key(TA_FIELD_NAME), message = ta_fixed_key(TA_FIELD_MESSAGE);
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    unsigned kind = ta_record_own(error, &name, &value.bits) ? ta_error_kind_named(state, value) : TA_ERROR_NONE;
    /* Host protocol version 2: a DOMException's name makes a branded DOMException. */
    if (kind == TA_ERROR_NONE && ta_host_protocol(state) == 2 && ta_exception_named(state, value))
        return ta_exception_from_reply(state, data, value);
    if (kind != TA_ERROR_NONE && !ta_remove_own_record(state, error, &name)) return false;
    if (!ta_ensure_error_prototype(state, kind != TA_ERROR_NONE ? kind : TA_ERROR_ERROR)) return false;
    error = ta_new_record_at(state, handle);
    error->prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE +
        (kind != TA_ERROR_NONE ? kind : TA_ERROR_ERROR)));
    if (ta_record_own(error, &message, &value.bits)) {
        if (!ta_remove_own_record(state, error, &message)) return false;
        if (ta_tag_kind(value.bits) == TA_STRING && !ta_hidden_field(state, error, (ta_property_entry){.key = message, .value = value})) return false;
    }
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.error = true;
    return ta_push_slot(state, data);
}
