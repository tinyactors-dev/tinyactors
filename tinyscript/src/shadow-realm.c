/* ShadowRealm (the ShadowRealm proposal) and its WrappedFunctions. A ShadowRealm is a boxed record of
 * brand TA_BRAND_SHADOW_REALM whose primitive is the index of a guest realm of its own (realm.c).
 * evaluate compiles its source as eval code in that realm (ta_guest_realm_eval) and runs it on the
 * driver TA_DRIVER_SHADOW_REALM (docs/native-drivers.md); a WrappedFunction's call runs there too.
 * Whatever crosses the boundary is wrapped by GetWrappedValue: a primitive as it is, a callable as a
 * new WrappedFunction of the receiving realm (WrappedFunctionCreate, whose reads of its target's
 * length and name are requests), any other object a TypeError. A WrappedFunction is a built-in
 * closure over WRAPPED_FUNCTION_CALL whose state is the array [target, realm]; its [[Realm]] is the
 * realm the array names (ta_wrapped_function_realm). Every abrupt completion that crosses becomes a
 * TypeError of the realm that receives it. */
#include "runtime.h"

/* The driver's operands: the WrappedFunction's target (evaluate: undefined), the realm a result is
 * wrapped into (the caller's) and the realm arguments are wrapped into (the target's; evaluate: the
 * ShadowRealm's), the call's arguments, wrapped in place, the next one to wrap, the callable being
 * wrapped and its length once read. */
enum { TA_SHADOW_TARGET = 1, TA_SHADOW_CALLER, TA_SHADOW_INNER, TA_SHADOW_ARGUMENTS, TA_SHADOW_INDEX, TA_SHADOW_VALUE, TA_SHADOW_LENGTH };
/* Its steps: the arguments' wrapping, the target's call, the evaluation, and a callable's length and
 * name read. */
enum {
    TA_SHADOW_WRAP_ARGUMENTS = 1, TA_SHADOW_CALLED, TA_SHADOW_EVALUATED, TA_SHADOW_HAS_LENGTH, TA_SHADOW_GOT_LENGTH, TA_SHADOW_GOT_NAME,
    TA_SHADOW_IMPORT_SPECIFIER, /* importValue's ToString(specifier), a call of String; the export name in TA_SHADOW_TARGET. */
};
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

/* importValue after ToString(specifier): a TypeError for an export name that is no string, then the
 * import refused (a module instance of the realm's own is not built). */
static bool ta_shadow_import_named(ta_tinyscript_executor *state, ta_binary64 export_name)
{
    if (ta_tag_kind(export_name.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "importValue: the export name is not a string");
    return ta_unsupported(state, "ShadowRealm.prototype.importValue: importing a module into a realm");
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

/* A TypeError of the realm, made there, and thrown from the driver. */
typedef struct { uint32_t realm; const char *message; } ta_shadow_error;

static bool ta_shadow_throw(ta_tinyscript_executor *state, ta_frame *driver, ta_shadow_error error)
{
    uint32_t previous = ta_running_realm(state);
    ta_binary64 value;
    if (!ta_guest_realm_switch(state, error.realm)) return false;
    bool made = ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, error.message}, &value);
    if (!ta_guest_realm_switch(state, previous) || !made) return false;
    return ta_driver_throw(state, driver, value);
}

static uint32_t ta_shadow_realm_operand(const ta_frame *driver, unsigned operand)
{
    return (uint32_t)driver->locals[operand].number;
}

/* Whether the arguments are still being wrapped (into the inner realm), or the result (into the
 * caller's). */
static bool ta_shadow_wrapping_arguments(ta_tinyscript_executor *state, const ta_frame *driver)
{
    ta_binary64 list = driver->locals[TA_SHADOW_ARGUMENTS];
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    return array && ta_shadow_realm_operand(driver, TA_SHADOW_INDEX) < array->elements.size;
}

static bool ta_shadow_arguments(ta_tinyscript_executor *state, ta_frame *driver);
static bool ta_shadow_length_owned(ta_tinyscript_executor *state, ta_frame *driver, bool owned);

/* A read of the callable's length or name (Get), its value answered in C or requested. */
typedef struct { const char *key; uint32_t step; ta_binary64 *value; } ta_shadow_read;

static ta_driver_got ta_shadow_get(ta_tinyscript_executor *state, ta_frame *driver, ta_shadow_read read)
{
    /* A function's length and name are made at their first read: made now, so the lookup sees them. */
    ta_binary64 function = driver->locals[TA_SHADOW_VALUE], backing = function;
    if (!ta_proxy_object(state, function) && !ta_function_properties(state, &backing)) return TA_DRIVER_GET_FAILED;
    if (!ta_ascii_value(state, ta_text(read.key))) return TA_DRIVER_GET_FAILED;
    ta_binary64 key = ta_pop_slot(state);
    return ta_driver_get(state, driver, &(ta_driver_read){function, key, read.step, read.value});
}

/* CopyNameAndLength's name, then WrappedFunctionCreate's object in the receiving realm; the
 * argument stored and the next one wrapped, or the result returned. */
static bool ta_shadow_named(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 name)
{
    bool argument = ta_shadow_wrapping_arguments(state, driver);
    uint32_t realm = ta_shadow_realm_operand(driver, argument ? TA_SHADOW_INNER : TA_SHADOW_CALLER);
    const ta_binary64 slots[TA_WRAPPED_WIDTH] = {driver->locals[TA_SHADOW_VALUE], ta_pack_value(TA_NUMBER, realm)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){slots, TA_WRAPPED_WIDTH}, false)) return false;
    ta_binary64 state_array = ta_pop_slot(state);
    if (ta_tag_kind(name.bits) != TA_STRING) name = ta_pack_value(TA_STRING, INT32_MIN);
    if (!ta_make_wrapped_function(state, &(ta_wrapped_creation){state_array,
            ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, realm), driver->locals[TA_SHADOW_LENGTH], name})) return false;
    ta_binary64 wrapped = ta_pop_slot(state);
    if (!argument) return ta_driver_return(state, driver, wrapped);
    uint32_t index = ta_shadow_realm_operand(driver, TA_SHADOW_INDEX);
    double list = ta_unpack_scalar(driver->locals[TA_SHADOW_ARGUMENTS]);
    ta_array *array = ta_writable_array(state, ta_array_at(state, list), list);
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    array->elements.values[index] = wrapped.bits;
    driver->locals[TA_SHADOW_INDEX] = ta_pack_value(TA_NUMBER, index + 1);
    return ta_shadow_arguments(state, driver);
}

/* CopyNameAndLength's length: +Infinity stays, any other number its integer part, at least 0;
 * anything else 0. Then the name is read. */
static bool ta_shadow_measured(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 length)
{
    double n = ta_tag_kind(length.bits) == TA_NUMBER ? length.number : 0;
    if (!(n > 0)) n = 0; /* NaN, -Infinity, negatives and -0. */
    else if (n < 9007199254740992.0) n = (double)(uint64_t)n;
    driver->locals[TA_SHADOW_LENGTH] = ta_pack_value(TA_NUMBER, n);
    ta_binary64 name;
    ta_driver_got got = ta_shadow_get(state, driver, (ta_shadow_read){"name", TA_SHADOW_GOT_NAME, &name});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_shadow_named(state, driver, name);
}

/* GetWrappedValue's first test: false for a primitive, which crosses as it is; an object is kept as
 * the value to wrap (ta_shadow_wrap_callable: a callable wrapped, anything else a TypeError). */
static bool ta_shadow_wrap(ta_frame *driver, ta_binary64 value)
{
    if (!ta_object_type(ta_tag_kind(value.bits))) return false;
    driver->locals[TA_SHADOW_VALUE] = value;
    return true;
}

static bool ta_shadow_wrap_callable(ta_tinyscript_executor *state, ta_frame *driver)
{
    if (!ta_callable(driver->locals[TA_SHADOW_VALUE]))
        return ta_shadow_throw(state, driver, (ta_shadow_error){ta_shadow_realm_operand(driver, TA_SHADOW_CALLER),
            "A value that crosses a ShadowRealm's boundary must be a primitive or a function"});
    /* HasOwnProperty(Target, "length"): a proxy's getOwnPropertyDescriptor trap is a request. */
    ta_binary64 function = driver->locals[TA_SHADOW_VALUE];
    if (ta_proxy_object(state, function)) {
        if (!ta_ascii_value(state, ta_text("length"))) return false;
        const ta_binary64 arguments[2] = {function, ta_pop_slot(state)};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
            ta_pack_value(TA_VOID, 0), arguments, 2, TA_SHADOW_HAS_LENGTH});
    }
    ta_binary64 backing = function;
    if (!ta_function_properties(state, &backing)) return false;
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(backing));
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t word;
    return ta_shadow_length_owned(state, driver, record && ta_record_own(record, &key, &word));
}

/* The length read when the target has it as its own property, else 0. */
static bool ta_shadow_length_owned(ta_tinyscript_executor *state, ta_frame *driver, bool owned)
{
    if (!owned) return ta_shadow_measured(state, driver, ta_pack_value(TA_NUMBER, 0));
    ta_binary64 length;
    ta_driver_got got = ta_shadow_get(state, driver, (ta_shadow_read){"length", TA_SHADOW_GOT_LENGTH, &length});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_shadow_measured(state, driver, length);
}

/* The result wrapped into the caller's realm, and returned. */
static bool ta_shadow_result(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    driver->locals[TA_SHADOW_INDEX] = ta_pack_value(TA_NUMBER, UINT32_MAX); /* Past the arguments. */
    if (!ta_shadow_wrap(driver, value)) return ta_driver_return(state, driver, value);
    return ta_shadow_wrap_callable(state, driver);
}

/* The arguments from the next one wrapped into the target's realm, then the target called with
 * undefined as this. */
static bool ta_shadow_arguments(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 list = driver->locals[TA_SHADOW_ARGUMENTS];
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t index = ta_shadow_realm_operand(driver, TA_SHADOW_INDEX); index < array->elements.size; ++index) {
        driver->locals[TA_SHADOW_INDEX] = ta_pack_value(TA_NUMBER, index);
        if (ta_shadow_wrap(driver, (ta_binary64){.bits = array->elements.values[index]})) return ta_shadow_wrap_callable(state, driver);
    }
    return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_SHADOW_TARGET], ta_pack_value(TA_VOID, 0),
        (const ta_binary64 *)(const void *)array->elements.values, array->elements.size, TA_SHADOW_CALLED});
}

bool ta_shadow_realm_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    uint32_t caller = ta_shadow_realm_operand(driver, TA_SHADOW_CALLER);
    if (input->step == TA_SHADOW_IMPORT_SPECIFIER) { /* ToString's abrupt completion is the caller's own. */
        if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
        return ta_shadow_import_named(state, driver->locals[TA_SHADOW_TARGET]);
    }
    if (input->how == TA_DRIVER_INPUT_THREW) {
        if (input->step == TA_SHADOW_HAS_LENGTH || input->step == TA_SHADOW_GOT_LENGTH || input->step == TA_SHADOW_GOT_NAME)
            return ta_shadow_throw(state, driver, (ta_shadow_error){caller, "Wrapping a function across a ShadowRealm's boundary threw"});
        return ta_shadow_throw(state, driver, (ta_shadow_error){caller, "An error crossed a ShadowRealm's boundary"});
    }
    switch (input->step) {
        case TA_SHADOW_WRAP_ARGUMENTS: return ta_shadow_arguments(state, driver);
        case TA_SHADOW_CALLED: case TA_SHADOW_EVALUATED: return ta_shadow_result(state, driver, input->value);
        case TA_SHADOW_HAS_LENGTH: return ta_shadow_length_owned(state, driver, ta_tag_kind(input->value.bits) != TA_VOID);
        case TA_SHADOW_GOT_LENGTH: return ta_shadow_measured(state, driver, input->value);
        case TA_SHADOW_GOT_NAME: return ta_shadow_named(state, driver, input->value);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* evaluate: the receiver and source checked, then the source compiled in the realm and run as the
 * driver's request. A source that does not compile is the caller's SyntaxError: the request is
 * withdrawn (the position back at 4), so the driver's handler lets it pass. */
static bool ta_shadow_evaluate(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_binary64 *operands)
{
    ta_binary64 source = call->count ? call->frame[2] : ta_pack_value(TA_VOID, 0);
    uint32_t realm;
    if (!ta_shadow_realm_of(state, call->frame[0], &realm))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "ShadowRealm.prototype.evaluate called on an incompatible receiver");
    if (ta_tag_kind(source.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "evaluate takes a string");
    operands[TA_SHADOW_INNER - 1] = ta_pack_value(TA_NUMBER, realm);
    operands[TA_SHADOW_TARGET - 1] = source;
    return true;
}

bool ta_shadow_realm_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_SHADOW_TARGET - 1] = undefined, [TA_SHADOW_CALLER - 1] = ta_pack_value(TA_NUMBER, ta_running_realm(state)),
        [TA_SHADOW_INNER - 1] = ta_pack_value(TA_NUMBER, 0), [TA_SHADOW_ARGUMENTS - 1] = undefined,
        [TA_SHADOW_INDEX - 1] = ta_pack_value(TA_NUMBER, 0), [TA_SHADOW_VALUE - 1] = undefined, [TA_SHADOW_LENGTH - 1] = undefined,
    };
    bool evaluate = call->id == TA_NATIVE_PROTO_SHADOWREALM_EVALUATE;
    if (call->id == TA_NATIVE_PROTO_SHADOWREALM_IMPORTVALUE) {
        /* ValidateShadowRealmObject, then ToString(specifier): a guest call unless it is a string or a symbol. */
        uint32_t realm;
        ta_binary64 specifier = call->count ? call->frame[2] : undefined, export_name = call->count > 1 ? call->frame[3] : undefined;
        if (!ta_shadow_realm_of(state, call->frame[0], &realm))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "ShadowRealm.prototype.importValue called on an incompatible receiver");
        if (ta_tag_kind(specifier.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
        if (ta_tag_kind(specifier.bits) == TA_STRING) return ta_shadow_import_named(state, export_name);
        operands[TA_SHADOW_TARGET - 1] = export_name;
        state->hot.value_count = call->base;
        if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SHADOW_REALM, .operands = operands,
                .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
        return ta_driver_call(state, ta_frame_top(state), &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
            undefined, &specifier, 1, TA_SHADOW_IMPORT_SPECIFIER});
    }
    if (evaluate) {
        if (!ta_shadow_evaluate(state, call, operands)) return false;
    } else { /* A WrappedFunction's call: its receiver is its state, [target, realm]. */
        const ta_array *slots = ta_tag_kind(call->frame[0].bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(call->frame[0])) : NULL;
        if (!slots || !slots->elements.dense || slots->elements.size != TA_WRAPPED_WIDTH) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 target = {.bits = slots->elements.values[TA_WRAPPED_TARGET]};
        operands[TA_SHADOW_TARGET - 1] = target;
        operands[TA_SHADOW_CALLER - 1] = (ta_binary64){.bits = slots->elements.values[TA_WRAPPED_REALM]};
        operands[TA_SHADOW_INNER - 1] = ta_pack_value(TA_NUMBER, ta_function_realm(state, target));
        if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
        operands[TA_SHADOW_ARGUMENTS - 1] = ta_pop_slot(state);
    }
    state->hot.value_count = call->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SHADOW_REALM, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_frame *driver = ta_frame_top(state);
    if (!evaluate) {
        ta_driver_continue(driver, TA_SHADOW_WRAP_ARGUMENTS);
        return true;
    }
    ta_binary64 source = driver->locals[TA_SHADOW_TARGET];
    driver->locals[TA_SHADOW_TARGET] = undefined;
    ta_driver_await(driver, TA_SHADOW_EVALUATED);
    if (ta_guest_realm_eval(state, source, ta_shadow_realm_operand(driver, TA_SHADOW_INNER))) return true;
    if (state->hot.pending_error != TA_ERROR_PAUSED) ta_driver_continue(driver, TA_SHADOW_EVALUATED);
    return false;
}
