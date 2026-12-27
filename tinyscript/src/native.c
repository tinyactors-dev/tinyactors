/* Native calls: argument counts and the dispatch of built-in functions and methods. */
#include "runtime.h"

/* The table of natives is read here only: in any other file a read of it would make a copy of it,
 * 67 KB, in that file's object. */
const ta_native_method *ta_native_method_at(uint32_t id)
{
    return &ta_native_methods[id];
}

ta_key ta_native_key(unsigned id)
{
    ta_key key = {.type = TA_STRING, .value = TA_NATIVE_NAME_REFERENCE + (int32_t)id};
    ta_bytes units = {ta_native_methods[id].units, ta_native_methods[id].length};
    if (units.length > sizeof ((ta_string_view *)0)->single) key.tail = units;
    else {
        key.bits = (uint64_t)units.length << 32;
        for (size_t i = 0; i < units.length; ++i) key.bits |= (uint64_t)units.data[i] << (8 * i);
    }
    key.hash = ta_key_hash_compute(&key);
    return key;
}

/* A spread call's list wider than the frame (d-wide-spread). */
typedef struct {
    ta_binary64 list, callee;
    uint32_t width;
    double length;
} ta_wide_list;

/* A spread call's list wider than its frame, for a callee that observes every argument
 * (d-call-overflow): the values past the width in an array the dispatch, or a direct call's callee,
 * takes (call_overflow), and the whole count, which the call passes on. The call reads its lanes
 * from the list next, so the list must be one whose reads run no guest code, as the array a spread
 * builds is: then nothing can call between this and the taker. A longer list than the value stack
 * holds, or any other list, is refused. */
static bool ta_overflow_list(ta_tinyscript_executor *state, const ta_wide_list *wide)
{
    const ta_array *array = ta_tag_kind(wide->list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(wide->list)) : NULL;
    if (!array || array->sparse || array->count < array->length || array->has_own_accessors ||
        !(wide->length <= (double)TA_VALUE_DEPTH)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t count = (uint32_t)wide->length, extra = count - wide->width, base = state->hot.value_count;
    if (base + 1u + extra > TA_VALUE_DEPTH || !ta_push_slot(state, wide->list)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = wide->width; i < count; ++i) {
        uint64_t bits = 0;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = wide->list, .index = i}, &bits) ||
            !ta_push_slot(state, (ta_binary64){.bits = bits})) return false;
    }
    if (!ta_array_from_arguments(state, (ta_native_arguments){state->hot.values + base + 1, extra}, false)) return false;
    state->session.call_overflow = (uint32_t)ta_pop_slot(state).bits;
    state->hot.value_count = base;
    return ta_push(state, count);
}

/* The arguments a call passes when its list is wider than its frame: Function and its kin take the
 * list whole, rewritten to its parameters and its body (ta_function_parameter_list); a guest function
 * that reads only its formals takes as many as it reads, after a bound function's own (the rest are
 * evaluated and dropped, as they would be passed and never read). Every other callee refuses. */
static bool ta_wide_arguments(ta_tinyscript_executor *state, const ta_wide_list *wide)
{
    ta_binary64 callee = wide->callee;
    uint32_t bound = 0;
    for (const ta_bound_function *function; (function = ta_bound_at(state, callee)) != NULL; callee = function->target)
        bound += function->count;
    if (!bound && ta_tag_kind(callee.bits) == TA_NATIVE && ta_tag_kind(wide->list.bits) == TA_ARRAY &&
        ((uint32_t)callee.bits == TA_NATIVE_GLOBAL_FUNCTION || ta_source_constructor(callee)))
        return ta_function_parameter_list(state, wide->list);
    uint32_t reach = ta_function_info(state, callee).argument_reach;
    uint32_t read = reach > bound + 1 ? reach - 1 - bound : 0;
    if (reach && read <= wide->width) return ta_push(state, read);
    return ta_overflow_list(state, wide);
}

bool ta_take_overflow(ta_tinyscript_executor *state)
{
    uint32_t handle = state->session.call_overflow;
    state->session.call_overflow = 0;
    return handle ? ta_push(state, handle) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* New call frames report a limit for an oversized list, unless the callee takes it
 * (ta_wide_arguments). Older images used a truncating import and keep that behavior. */
bool ta_argument_length(ta_tinyscript_executor *state, bool checked)
{
    ta_binary64 callee = checked ? state->hot.values[--state->hot.value_count] : ta_pack_value(TA_VOID, 0);
    uint32_t width = checked ? (uint32_t)(int32_t)ta_pop(state) : TA_SOURCE_PARAMETERS;
    if (width > TA_SOURCE_PARAMETERS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 list = state->hot.values[--state->hot.value_count];
    if (!ta_function_properties(state, &list)) return false;
    uint8_t kind = ta_tag_kind(list.bits);
    double length = 0;
    if (kind == TA_NUMBER) { /* A length the caller read (Reflect.construct's): only bounded here. */
        length = list.number;
        if (checked && length >= (double)width + 1) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Argument list must be an object");
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        length = array->length;
    } else if (kind == TA_RECORD) {
        if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_LENGTH)) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ) ||
            !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        length = ta_pop(state);
    }
    /* Other supported built-ins have no indexed data properties. */
    if (checked && length >= (double)width + 1) return ta_wide_arguments(state, &(ta_wide_list){list, callee, width, length});
    uint32_t retained = !(length > 0) ? 0 : length >= width ? width : (uint32_t)length;
    return ta_push(state, retained);
}

static bool ta_invoke_native(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    ta_binary64 receiver = invocation->receiver, method = invocation->method;
    ta_native_arguments args = invocation->args;
    ta_binary64 arg = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 second = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    const ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    uint32_t id = (uint32_t)method.bits;
    if (ta_tag_kind(method.bits) != TA_NATIVE) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    if (!id || id >= TA_NATIVE_COUNT)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_intl_native(id) || (ta_intl_routed(id) && !(ta_unbuilt_families(state) & TA_FAMILY_INTL))) return ta_intl_method(state, invocation);
    if (ta_temporal_native(id)) return ta_temporal_method(state, &(ta_temporal_call){id, receiver, args});
    if (id >= TA_NATIVE_GLOBAL_REQUEST && id <= TA_NATIVE_PROTO_RESPONSE_TEXT) return ta_fetch_method(state, &(ta_web_call){id, receiver, args});
    if (id >= TA_NATIVE_GLOBAL_EVENTTARGET && id <= TA_NATIVE_GET_EVENT_TYPE) return ta_events_method(state, &(ta_web_call){id, receiver, args});
    if (id >= TA_NATIVE_GLOBAL_MESSAGECHANNEL && id <= TA_NATIVE_GET_MESSAGEEVENT_SOURCE)
        return ta_messaging_method(state, &(ta_web_call){id, receiver, args});
    if (id >= TA_NATIVE_STATIC_ATOMICS_ADD && id <= TA_NATIVE_STATIC_ATOMICS_PAUSE)
        return ta_atomics_method(state, &(ta_typedarray_call){id, receiver, args});
    if (id == TA_NATIVE_GLOBAL_SETTIMEOUT || id == TA_NATIVE_GLOBAL_CLEARTIMEOUT) return ta_timer_method(state, &(ta_web_call){id, receiver, args});
    unsigned error = ta_constructors[ta_constructor_slots[id]].error;
    if (error) return ta_invoke_error(state, &(ta_error_construction){error, args, ta_pack_value(TA_VOID, 0)});
    if (id == TA_NATIVE_STATIC_ERROR_ISERROR)
        return ta_push_slot(state, arg) && ta_error_operation(state, TA_INTRINSIC_ERROR_IS_ERROR) &&
            ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    if (ta_static_intrinsics[id]) return ta_static_operation(state, ta_static_intrinsics[id], args);
    if (id == TA_NATIVE_PROTO_FUNCTION_TOSTRING) {
        if (!ta_callable(receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Function.toString requires a callable");
        return ta_value_string(state, receiver) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
    }
    if (id == TA_NATIVE_PROTO_FUNCTION_BIND) return ta_make_bound(state, receiver, args);
    if (id == TA_NATIVE_GLOBAL_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (ta_source_constructor(ta_pack_value(TA_NATIVE, id))) return ta_refuse_source_constructor(state);
    if (id == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (id == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) {
        if (!ta_callable(receiver)) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        /* OrdinaryHasInstance's Get(C, "prototype") (7.3.22 step 4): a getter is guest code, which
         * this restartable native journals. */
        ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
        ta_binary64 prototype = {.bits = ta_tag_prefix(TA_VOID)};
        if (ta_object_type(ta_tag_kind(arg.bits)) && !ta_proxy_object(state, receiver)) {
            ta_chain_lookup(state, (ta_key_query){receiver, &key}, &prototype.bits);
            if (ta_tag_kind(prototype.bits) == TA_ACCESSOR) {
                if (!ta_replay_getter(state, &(ta_getter_read){prototype.bits, receiver, "a prototype getter of a Symbol.hasInstance receiver"}, &prototype))
                    return false;
                if (!ta_object_type(ta_tag_kind(prototype.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor prototype must be an object");
                if (!ta_prototype_test(state, prototype, arg)) return false;
                return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_unpack_scalar(ta_pop_slot(state))));
            }
        }
        if (!ta_push_slot(state, arg) || !ta_push_slot(state, receiver) || !ta_ordinary_instance(state)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (ta_math_function_opcodes[id]) return ta_invoke_math_opcode(state, ta_math_function_opcodes[id], args);
    switch (id) {
        case TA_NATIVE_STATIC_OBJECT_FREEZE: case TA_NATIVE_STATIC_OBJECT_ISFROZEN:
        case TA_NATIVE_STATIC_OBJECT_SEAL: case TA_NATIVE_STATIC_OBJECT_ISSEALED:
            return ta_integrity_level(state, arg, id);
        case TA_NATIVE_STATIC_OBJECT_ISEXTENSIBLE: case TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS:
        case TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE: case TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS:
            return ta_extensibility(state, arg, id);
        case TA_NATIVE_STATIC_MATH_RANDOM: return ta_effect(state, TA_INTRINSIC_RANDOM_NEXT);
        /* Effect natives (d-effect-natives): each ends its call as the intrinsic at a direct call site
         * ends its, so the call suspends with that site's effect and no native sits below it. */
        case TA_NATIVE_STATIC_DATE_NOW: return ta_effect(state, TA_INTRINSIC_CLOCK_NOW);
        case TA_NATIVE_STATIC_PERFORMANCE_NOW: {
            /* WebIDL's brand check: the receiver is the realm's performance object. */
            uint64_t original = 0;
            ta_key key = ta_fixed_key(TA_FIELD_PERFORMANCE);
            if (!ta_global_own(state, &key, &original) || receiver.bits != original)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "performance.now requires the performance object as its receiver");
            return ta_effect(state, TA_INTRINSIC_CLOCK_NOW);
        }
        case TA_NATIVE_CONSOLE_LOG: case TA_NATIVE_CONSOLE_WARN: case TA_NATIVE_CONSOLE_ERROR:
            /* One argument is written as it is, as a direct console.log's; no argument writes nothing;
             * several are formatted into one message. The reply leaves the call's undefined result. */
            if (!args.count) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            if (args.count == 1 ? !ta_push_slot(state, arg) : !ta_console_message(state, args)) return false;
            state->session.effect_result = ta_pack_value(TA_VOID, 0).bits;
            if (ta_effect(state, TA_INTRINSIC_LOG_VALUE)) return true;
            if (state->hot.status != TA_TINYSCRIPT_EFFECT && state->hot.status != TA_TINYSCRIPT_NOTIFY)
                state->session.effect_result = 0;
            return false;
        case TA_NATIVE_STATIC_REFLECT_SET: case TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY: case TA_NATIVE_STATIC_REFLECT_GET: case TA_NATIVE_STATIC_REFLECT_HAS: case TA_NATIVE_STATIC_REFLECT_OWNKEYS:
        case TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF: case TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF:
            return ta_reflect_property(state, (ta_reflect_call){id, args}, NULL);
        case TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY: case TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY:
            return ta_define_property(state, id, args);
        case TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR:
        case TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTORS:
        case TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR:
            return ta_descriptors(state, id, (ta_property_query){arg, second});
        case TA_NATIVE_GET_OBJECT_PROTO: case TA_NATIVE_GET_REGEXP_SOURCE: case TA_NATIVE_GET_REGEXP_FLAGS:
        case TA_NATIVE_GET_REGEXP_GLOBAL: case TA_NATIVE_GET_REGEXP_IGNORECASE: case TA_NATIVE_GET_REGEXP_MULTILINE:
        case TA_NATIVE_GET_REGEXP_DOTALL: case TA_NATIVE_GET_REGEXP_UNICODE: case TA_NATIVE_GET_REGEXP_UNICODESETS:
        case TA_NATIVE_GET_REGEXP_STICKY: case TA_NATIVE_GET_REGEXP_HASINDICES: {
            uint32_t getter = id == TA_NATIVE_GET_OBJECT_PROTO ? 0u :
                id == TA_NATIVE_GET_REGEXP_SOURCE ? TA_REGEX_SOURCE_GETTER : id == TA_NATIVE_GET_REGEXP_FLAGS ? TA_REGEX_FLAGS_GETTER :
                id == TA_NATIVE_GET_REGEXP_HASINDICES ? TA_REGEX_FLAG_GETTER : TA_REGEX_FLAG_GETTER + 1 + id - TA_NATIVE_GET_REGEXP_GLOBAL;
            uint64_t value = ta_tag_prefix(0) | getter;
            return ta_read_getter(state, receiver, &value) && ta_push_slot(state, (ta_binary64){.bits = value});
        }
        case TA_NATIVE_SET_OBJECT_PROTO:
            return ta_legacy_set_parent(state, receiver, arg) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_NATIVE_STATIC_STRING_FROMCHARCODE: return ta_string_codes(state, args, false);
        case TA_NATIVE_STATIC_STRING_FROMCODEPOINT: return ta_string_codes(state, args, true);
        case TA_NATIVE_STATIC_STRING_RAW: return ta_string_raw(state, args);
        case TA_NATIVE_PROTO_STRING_CONCAT: return ta_string_concat_arguments(state, receiver, args);
        case TA_NATIVE_GLOBAL_SYMBOL: case TA_NATIVE_STATIC_SYMBOL_FOR:
            return ta_push_slot(state, arg) &&
                   ta_symbol_operation(state, id == TA_NATIVE_GLOBAL_SYMBOL ? TA_INTRINSIC_SYMBOL_NEW : TA_INTRINSIC_SYMBOL_FOR) &&
                   ta_push_slot(state, ta_pack_value(TA_SYMBOL, ta_pop(state)));
        case TA_NATIVE_GET_REGEXP_INPUT: case TA_NATIVE_SET_REGEXP_INPUT: case TA_NATIVE_GET_REGEXP_LASTMATCH:
        case TA_NATIVE_GET_REGEXP_LASTPAREN: case TA_NATIVE_GET_REGEXP_LEFTCONTEXT: case TA_NATIVE_GET_REGEXP_RIGHTCONTEXT:
        case TA_NATIVE_REGEXP_LEGACY_1: case TA_NATIVE_REGEXP_LEGACY_2: case TA_NATIVE_REGEXP_LEGACY_3:
        case TA_NATIVE_REGEXP_LEGACY_4: case TA_NATIVE_REGEXP_LEGACY_5: case TA_NATIVE_REGEXP_LEGACY_6:
        case TA_NATIVE_REGEXP_LEGACY_7: case TA_NATIVE_REGEXP_LEGACY_8: case TA_NATIVE_REGEXP_LEGACY_9:
            return ta_regexp_legacy(state, &(ta_method_call){id, receiver, arg, {0}});
        case TA_NATIVE_GET_ARRAY_SPECIES: case TA_NATIVE_GET_REGEXP_SPECIES: case TA_NATIVE_GET_PROMISE_SPECIES:
        case TA_NATIVE_GET_MAP_SPECIES: case TA_NATIVE_GET_SET_SPECIES: case TA_NATIVE_GET_ARRAYBUFFER_SPECIES:
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_SPECIES:
        case TA_NATIVE_GET_TYPEDARRAY_SPECIES:
            return ta_push_slot(state, receiver);
        case TA_NATIVE_GLOBAL_PROMISE: return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise constructor requires new");
        case TA_NATIVE_GLOBAL_REGEXP:
            return ta_regexp_construct(state, &(ta_regexp_construction){ta_pack_value(TA_VOID, 0), arg, second});
        case TA_NATIVE_STATIC_SYMBOL_KEYFOR:
            return ta_push_slot(state, arg) && ta_symbol_operation(state, TA_INTRINSIC_SYMBOL_KEY_FOR);
        case TA_NATIVE_PROTO_SYMBOL_VALUEOF: case TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE:
        case TA_NATIVE_PROTO_SYMBOL_TOSTRING: case TA_NATIVE_GET_SYMBOL_DESCRIPTION: {
            ta_binary64 symbol = receiver;
            if (!ta_primitive_receiver(state, &symbol, TA_SYMBOL)) return false;
            if (id == TA_NATIVE_GET_SYMBOL_DESCRIPTION)
                return ta_push(state, ta_unpack_scalar(symbol)) && ta_symbol_operation(state, TA_INTRINSIC_SYMBOL_DESCRIPTION);
            if (id == TA_NATIVE_PROTO_SYMBOL_TOSTRING)
                return ta_value_string(state, symbol) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
            return ta_push_slot(state, symbol);
        }
        case TA_NATIVE_GLOBAL_BOOLEAN:
            return ta_push_slot(state, arg) && ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH) &&
                   ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
        case TA_NATIVE_PROTO_BOOLEAN_VALUEOF: case TA_NATIVE_PROTO_BOOLEAN_TOSTRING: {
            ta_binary64 value = receiver;
            if (!ta_primitive_receiver(state, &value, TA_BOOLEAN)) return false;
            if (id == TA_NATIVE_PROTO_BOOLEAN_VALUEOF) return ta_push_slot(state, value);
            return ta_value_string(state, value) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        }
        case TA_NATIVE_GLOBAL_NUMBER:
            if (!args.count) return ta_push_slot(state, ta_pack_value(TA_NUMBER, 0));
            return ta_push_slot(state, arg) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER) &&
                ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_pop(state)));
        case TA_NATIVE_GLOBAL_STRING:
            if (!args.count) return ta_push_slot(state, ta_pack_value(TA_STRING, INT32_MIN));
            return ta_value_string(state, arg) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        case TA_NATIVE_GLOBAL_BIGINT:
            return ta_push_slot(state, arg) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_BIGINT) &&
                ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
        case TA_NATIVE_GLOBAL_OBJECT: return ta_box_object(state, arg, TA_BOX_TO_OBJECT);
        case TA_NATIVE_GLOBAL_ARRAY: return ta_array_from_arguments(state, args, true);
        case TA_NATIVE_STATIC_ARRAY_OF: /* Another constructor as this is Construct(C, [len]): guest code. */
            if (!ta_from_makes_array(state, receiver)) return ta_unsupported(state, "Array.of with a constructor other than Array as this");
            return ta_array_from_arguments(state, args, false);
        case TA_NATIVE_STATIC_ARRAY_FROM: return ta_array_from(state, &(ta_array_call){id, receiver, args});
        case TA_NATIVE_STATIC_OBJECT_FROMENTRIES: return ta_object_from_entries(state, arg);
        case TA_NATIVE_STATIC_JSON_RAWJSON: case TA_NATIVE_STATIC_JSON_ISRAWJSON: return ta_json_raw(state, id, arg);
        case TA_NATIVE_STATIC_JSON_PARSE: /* A reviver is guest code: ta_call_native routes such a call where it can run. */
            if (ta_callable(second))
                return ta_language_error(state, TA_ERROR_TYPEERROR,
                    "JSON.parse: a reviver runs only in a program that names JSON.parse, or where code compiles at run time");
            return ta_push_slot(state, arg) && ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && ta_parse_json(state);
        case TA_NATIVE_STATIC_JSON_STRINGIFY: {
            ta_binary64 third = args.count > 2 ? args.values[2] : ta_pack_value(TA_VOID, 0);
            if (!ta_push_slot(state, arg) || !ta_push_slot(state, second) || !ta_push_slot(state, third) || !ta_stringify_json(state))
                return false;
            if (ta_tag_kind(state->hot.values[state->hot.value_count - 1].bits) != TA_NULL) return true;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "JSON.stringify: a replacer, a toJSON or an accessor runs only "
                "in a program that names JSON.stringify, or where code compiles at run time");
        }
        case TA_NATIVE_GLOBAL_MAP: case TA_NATIVE_GLOBAL_SET: case TA_NATIVE_GLOBAL_WEAKMAP:
        case TA_NATIVE_GLOBAL_WEAKSET: case TA_NATIVE_GLOBAL_WEAKREF: case TA_NATIVE_GLOBAL_ITERATOR:
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor requires 'new'");
        case TA_NATIVE_GLOBAL_DATE: return ta_clock_effect(state, TA_DATE_TEXT); /* Date(): now's string. */
        case TA_NATIVE_GLOBAL_UINT8ARRAY: case TA_NATIVE_GLOBAL_INT8ARRAY: case TA_NATIVE_GLOBAL_UINT8CLAMPEDARRAY:
        case TA_NATIVE_GLOBAL_INT16ARRAY: case TA_NATIVE_GLOBAL_UINT16ARRAY: case TA_NATIVE_GLOBAL_INT32ARRAY:
        case TA_NATIVE_GLOBAL_UINT32ARRAY: case TA_NATIVE_GLOBAL_FLOAT32ARRAY: case TA_NATIVE_GLOBAL_FLOAT64ARRAY:
        case TA_NATIVE_GLOBAL_FLOAT16ARRAY: case TA_NATIVE_GLOBAL_BIGINT64ARRAY: case TA_NATIVE_GLOBAL_BIGUINT64ARRAY:
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor of a typed array requires 'new'");
        case TA_NATIVE_GET_TYPEDARRAY_BUFFER: case TA_NATIVE_GET_TYPEDARRAY_BYTELENGTH: case TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET:
        case TA_NATIVE_GET_TYPEDARRAY_LENGTH: case TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG:
        case TA_NATIVE_STATIC_TYPEDARRAY_FROM: case TA_NATIVE_STATIC_TYPEDARRAY_OF:
            return ta_typedarray_method(state, &(ta_typedarray_call){id, receiver, args});
        case TA_NATIVE_GLOBAL_ARRAYBUFFER: case TA_NATIVE_STATIC_ARRAYBUFFER_ISVIEW: case TA_NATIVE_GET_ARRAYBUFFER_BYTELENGTH:
        case TA_NATIVE_GET_ARRAYBUFFER_MAXBYTELENGTH: case TA_NATIVE_GET_ARRAYBUFFER_RESIZABLE: case TA_NATIVE_GET_ARRAYBUFFER_DETACHED:
        case TA_NATIVE_GET_ARRAYBUFFER_IMMUTABLE:
            return ta_arraybuffer_method(state, &(ta_typedarray_call){id, receiver, args});
        case TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER: case TA_NATIVE_GET_SHAREDARRAYBUFFER_BYTELENGTH:
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_MAXBYTELENGTH: case TA_NATIVE_GET_SHAREDARRAYBUFFER_GROWABLE:
            return ta_sharedarraybuffer_method(state, &(ta_typedarray_call){id, receiver, args});
        case TA_NATIVE_GET_ITERATOR_TOSTRINGTAG: case TA_NATIVE_SET_ITERATOR_TOSTRINGTAG:
        case TA_NATIVE_GET_ITERATOR_CONSTRUCTOR: case TA_NATIVE_SET_ITERATOR_CONSTRUCTOR:
            return ta_iterator_tag(state, &(ta_method_call){id, receiver, arg, ta_pack_value(TA_VOID, 0)});
        case TA_NATIVE_GET_ERROR_STACK: case TA_NATIVE_SET_ERROR_STACK:
            return ta_error_stack(state, &(ta_method_call){id, receiver, arg, ta_pack_value(TA_VOID, 0)});
        case TA_NATIVE_GLOBAL_PROXY: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Proxy requires 'new'");
        case TA_NATIVE_PROXY_SLOTS: return ta_proxy_slots(state, arg);
        case TA_NATIVE_STATIC_PROXY_REVOCABLE: return ta_proxy_revocable(state, args);
        case TA_NATIVE_PROXY_REVOKE: return ta_proxy_revoke(state, arg);
        case TA_NATIVE_GLOBAL_FINALIZATIONREGISTRY: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor FinalizationRegistry requires 'new'");
        case TA_NATIVE_GLOBAL_DISPOSABLESTACK: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor DisposableStack requires 'new'");
        case TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor AsyncDisposableStack requires 'new'");
        case TA_NATIVE_GLOBAL_SHADOWREALM: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor ShadowRealm requires 'new'");
        case TA_NATIVE_GLOBAL_HEADERS: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Headers requires 'new'");
        case TA_NATIVE_GLOBAL_ABORTCONTROLLER: case TA_NATIVE_GLOBAL_ABORTSIGNAL: case TA_NATIVE_GET_ABORTCONTROLLER_SIGNAL:
        case TA_NATIVE_GET_ABORTSIGNAL_ABORTED: case TA_NATIVE_GET_ABORTSIGNAL_REASON: case TA_NATIVE_GET_ABORTSIGNAL_ABORT_EVENT:
        case TA_NATIVE_SET_ABORTSIGNAL_ABORT_EVENT: case TA_NATIVE_STATIC_ABORTSIGNAL_ABORT: case TA_NATIVE_STATIC_ABORTSIGNAL_TIMEOUT:
        case TA_NATIVE_STATIC_ABORTSIGNAL_ANY:
            return ta_abort_method(state, &(ta_web_call){id, receiver, args});
        case TA_NATIVE_HEADERS_ITERATOR_NEXT: case TA_NATIVE_URLSEARCHPARAMS_ITERATOR_NEXT:
            return ta_pairs_next(state, &(ta_web_call){id, receiver, args});
        case TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED: case TA_NATIVE_GET_ASYNCDISPOSABLESTACK_DISPOSED:
            return ta_disposable_method(state, &(ta_registry_call){id, receiver, args});
        case TA_NATIVE_TYPEDARRAY_SET_ELEMENT: return ta_typed_set_element(state, args);
        case TA_NATIVE_ARRAY_SET_LENGTH: return ta_array_set_length_native(state, receiver, arg);
        case TA_NATIVE_GLOBAL_TYPEDARRAY: return ta_language_error(state, TA_ERROR_TYPEERROR, "Abstract class TypedArray not directly constructable");
        case TA_NATIVE_GLOBAL_DATAVIEW: case TA_NATIVE_GET_DATAVIEW_BUFFER: case TA_NATIVE_GET_DATAVIEW_BYTELENGTH:
        case TA_NATIVE_GET_DATAVIEW_BYTEOFFSET:
            return ta_dataview_method(state, &(ta_typedarray_call){id, receiver, args});
                case TA_NATIVE_STATIC_DATE_UTC: case TA_NATIVE_STATIC_DATE_PARSE: return ta_date_method(state, &(ta_date_call){id, receiver, args});
        case TA_NATIVE_GLOBAL_ATOB: case TA_NATIVE_GLOBAL_BTOA: case TA_NATIVE_GLOBAL_DOMEXCEPTION: case TA_NATIVE_GLOBAL_STRUCTUREDCLONE:
        case TA_NATIVE_GET_DOMEXCEPTION_NAME: case TA_NATIVE_GET_DOMEXCEPTION_MESSAGE: case TA_NATIVE_GET_DOMEXCEPTION_CODE:
            return ta_web_method(state, &(ta_web_call){id, receiver, args});
        case TA_NATIVE_GLOBAL_TEXTENCODER: case TA_NATIVE_GLOBAL_TEXTDECODER: case TA_NATIVE_GET_TEXTENCODER_ENCODING:
        case TA_NATIVE_GET_TEXTDECODER_ENCODING: case TA_NATIVE_GET_TEXTDECODER_FATAL: case TA_NATIVE_GET_TEXTDECODER_IGNOREBOM:
            return ta_encoding_method(state, &(ta_web_call){id, receiver, args});
        case TA_NATIVE_GLOBAL_URL: case TA_NATIVE_GLOBAL_URLSEARCHPARAMS: case TA_NATIVE_STATIC_URL_PARSE: case TA_NATIVE_STATIC_URL_CANPARSE:
        case TA_NATIVE_GET_URL_HREF: case TA_NATIVE_SET_URL_HREF: case TA_NATIVE_GET_URL_ORIGIN: case TA_NATIVE_GET_URL_PROTOCOL:
        case TA_NATIVE_SET_URL_PROTOCOL: case TA_NATIVE_GET_URL_USERNAME: case TA_NATIVE_SET_URL_USERNAME: case TA_NATIVE_GET_URL_PASSWORD:
        case TA_NATIVE_SET_URL_PASSWORD: case TA_NATIVE_GET_URL_HOST: case TA_NATIVE_SET_URL_HOST: case TA_NATIVE_GET_URL_HOSTNAME:
        case TA_NATIVE_SET_URL_HOSTNAME: case TA_NATIVE_GET_URL_PORT: case TA_NATIVE_SET_URL_PORT: case TA_NATIVE_GET_URL_PATHNAME:
        case TA_NATIVE_SET_URL_PATHNAME: case TA_NATIVE_GET_URL_SEARCH: case TA_NATIVE_SET_URL_SEARCH: case TA_NATIVE_GET_URL_SEARCHPARAMS:
        case TA_NATIVE_GET_URL_HASH: case TA_NATIVE_SET_URL_HASH: case TA_NATIVE_GET_URLSEARCHPARAMS_SIZE:
            return ta_url_method(state, &(ta_web_call){id, receiver, args});
        case TA_NATIVE_THROW_TYPE_ERROR: /* %ThrowTypeError%: the callee of a strict function's arguments object. */
            return ta_language_error(state, TA_ERROR_TYPEERROR, "'callee' may not be accessed on the arguments object of a strict function");
        case TA_NATIVE_PROTO_OBJECT_TOLOCALESTRING:
        case TA_NATIVE_PROTO_MAP_GETORINSERTCOMPUTED: case TA_NATIVE_WEAK_MAP_GET_OR_INSERT_COMPUTED:
        case TA_NATIVE_PROTO_SET_UNION: case TA_NATIVE_PROTO_SET_INTERSECTION: case TA_NATIVE_PROTO_SET_DIFFERENCE:
        case TA_NATIVE_PROTO_SET_SYMMETRICDIFFERENCE: case TA_NATIVE_PROTO_SET_ISSUBSETOF: case TA_NATIVE_PROTO_SET_ISSUPERSETOF:
        case TA_NATIVE_PROTO_SET_ISDISJOINTFROM: case TA_NATIVE_STATIC_MATH_SUMPRECISE:
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED); /* Only the wider visitor runs these. */
        case TA_NATIVE_PROTO_MAP_GETORINSERT: case TA_NATIVE_WEAK_MAP_GET_OR_INSERT:
            return ta_map_get_or_insert(state, &(ta_method_call){id, receiver, arg, second});
        case TA_NATIVE_GET_MAP_SIZE: case TA_NATIVE_GET_SET_SIZE: return ta_collection_size(state, id, receiver);
        case TA_NATIVE_STATIC_ARRAY_ISARRAY: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(arg.bits) == TA_ARRAY));
        case TA_NATIVE_STATIC_MATH_POW: case TA_NATIVE_STATIC_MATH_IMUL: case TA_NATIVE_STATIC_MATH_CLZ32:
        case TA_NATIVE_STATIC_MATH_ROUND: case TA_NATIVE_STATIC_MATH_SIGN: case TA_NATIVE_STATIC_MATH_F16ROUND:
        case TA_NATIVE_STATIC_MATH_ACOS: case TA_NATIVE_STATIC_MATH_ACOSH: case TA_NATIVE_STATIC_MATH_ASIN:
        case TA_NATIVE_STATIC_MATH_ASINH: case TA_NATIVE_STATIC_MATH_ATAN: case TA_NATIVE_STATIC_MATH_ATAN2:
        case TA_NATIVE_STATIC_MATH_ATANH: case TA_NATIVE_STATIC_MATH_CBRT: case TA_NATIVE_STATIC_MATH_COS:
        case TA_NATIVE_STATIC_MATH_COSH: case TA_NATIVE_STATIC_MATH_EXP: case TA_NATIVE_STATIC_MATH_EXPM1:
        case TA_NATIVE_STATIC_MATH_LOG: case TA_NATIVE_STATIC_MATH_LOG10: case TA_NATIVE_STATIC_MATH_LOG1P:
        case TA_NATIVE_STATIC_MATH_LOG2: case TA_NATIVE_STATIC_MATH_SIN: case TA_NATIVE_STATIC_MATH_SINH:
        case TA_NATIVE_STATIC_MATH_TAN: case TA_NATIVE_STATIC_MATH_TANH:
            return ta_invoke_math_exact(state, &(ta_method_call){.id = id, .argument = arg, .second = second});
        case TA_NATIVE_STATIC_MATH_HYPOT: return ta_invoke_math_hypot(state, args);
        case TA_NATIVE_GLOBAL_ESCAPE: return ta_invoke_escape(state, TA_LEGACY_ESCAPE, arg);
        case TA_NATIVE_STATIC_REGEXP_ESCAPE: /* 22.2.5.1: a String, not converted. */
            if (ta_tag_kind(arg.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.escape requires a string");
            return ta_invoke_escape(state, TA_REGEXP_ESCAPE, arg);
        case TA_NATIVE_GLOBAL_UNESCAPE: return ta_invoke_escape(state, TA_LEGACY_UNESCAPE, arg);
        case TA_NATIVE_GLOBAL_ENCODEURI: return ta_invoke_escape(state, TA_URI_ENCODE, arg);
        case TA_NATIVE_GLOBAL_ENCODEURICOMPONENT: return ta_invoke_escape(state, TA_URI_ENCODE_COMPONENT, arg);
        case TA_NATIVE_GLOBAL_DECODEURI: return ta_invoke_escape(state, TA_URI_DECODE, arg);
        case TA_NATIVE_GLOBAL_DECODEURICOMPONENT: return ta_invoke_escape(state, TA_URI_DECODE_COMPONENT, arg);
    }
    if (id == TA_NATIVE_PROPERTYISENUMERABLE || id == TA_NATIVE_HASOWNPROPERTY || id == TA_NATIVE_STATIC_OBJECT_HASOWN) {
        ta_property_query query = id == TA_NATIVE_STATIC_OBJECT_HASOWN ? (ta_property_query){arg, second} : (ta_property_query){receiver, arg};
        return ta_own_test(state, id, query) && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (id == TA_NATIVE_STATIC_OBJECT_IS) return ta_same_value(state, arg, second);
    switch (id) {
        case TA_NATIVE_STATIC_NUMBER_ISFINITE:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISFINITE)));
        case TA_NATIVE_STATIC_NUMBER_ISNAN:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISNAN)));
        case TA_NATIVE_STATIC_NUMBER_ISINTEGER:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISINTEGER)));
        case TA_NATIVE_STATIC_NUMBER_ISSAFEINTEGER:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISSAFEINTEGER)));
    }
    if (id == TA_NATIVE_GLOBAL_ISFINITE || id == TA_NATIVE_GLOBAL_ISNAN ||
        id == TA_NATIVE_GLOBAL_PARSEFLOAT || id == TA_NATIVE_GLOBAL_PARSEINT)
        return ta_numeric_global(state, &(ta_method_call){.id = id, .argument = arg, .second = second});
    if (id == TA_NATIVE_PROTO_ITERATOR_ITERATOR) return ta_push_slot(state, receiver);
    if (id == TA_NATIVE_PROTO_STRING_ITERATOR || id == TA_NATIVE_PROTO_MAP_ENTRIES || id == TA_NATIVE_PROTO_SET_ENTRIES ||
        id == TA_NATIVE_PROTO_MAP_KEYS || id == TA_NATIVE_PROTO_MAP_VALUES || id == TA_NATIVE_PROTO_SET_VALUES) {
        if (ta_native_methods[id].owner != TA_STRING) receiver = ta_collection_value(state, receiver);
        uint16_t owner = ta_native_methods[id].owner;
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (owner == TA_STRING) {
            if (kind == TA_NULL || kind == TA_VOID)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "String iterator requires a receiver");
            if (!ta_value_string(state, receiver)) return false;
            receiver = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (owner != kind) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection iterator receiver");
        unsigned mode = owner == TA_STRING ? TA_ITER_DEFAULT : id == TA_NATIVE_PROTO_MAP_KEYS ? TA_ITER_KEYS :
            id == TA_NATIVE_PROTO_SET_ENTRIES || id == TA_NATIVE_PROTO_MAP_ENTRIES ? TA_ITER_ENTRIES : TA_ITER_VALUES;
        if (!ta_push_slot(state, receiver) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
        return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
    }
    if (ta_native_methods[id].owner == TA_ITERATOR) {
        const ta_object *object = ta_tag_kind(receiver.bits) == TA_ITERATOR ?
            ta_iterator_object(state, ta_unpack_scalar(receiver)) : NULL;
        if (!object || ta_iterator_next_id(object->value.iterator) != id)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator next called with incompatible receiver");
        /* A RegExp String Iterator's step may pause in its match: its replay repeats it. */
        bool pausable = id == TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT;
        if (pausable) ta_native_journal_begin(state);
        bool stepped = ta_push(state, ta_unpack_scalar(receiver)) && ta_iter_instruction(state, TA_INTRINSIC_ITER_NEXT);
        if (pausable) ta_native_journal_end(state);
        return stepped && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    }
    if (ta_native_methods[id].owner == TA_ARRAY) {
        if (id == TA_NATIVE_ARRAY_WITH || id == TA_NATIVE_ARRAY_AT || id == TA_NATIVE_ARRAY_TO_REVERSED)
            return ta_array_copy_or_at(state, &(ta_array_call){id, receiver, args});
        if (id == TA_NATIVE_ARRAY_KEYS) return ta_generic_array_iterator(state, receiver, TA_ITER_KEYS);
        if (id == TA_NATIVE_ARRAY_VALUES) return ta_generic_array_iterator(state, receiver, TA_ITER_VALUES);
        if (id == TA_NATIVE_ARRAY_ENTRIES) return ta_generic_array_iterator(state, receiver, TA_ITER_ENTRIES);
        if (id == TA_NATIVE_ARRAY_APPEND || id == TA_NATIVE_ARRAY_POP) return ta_array_mutate(state, &(ta_array_call){id, receiver, args});
        return ta_array_method(state, &(ta_array_call){id, receiver, args});
    }
    if (ta_native_methods[id].owner == TA_BIGINT) return ta_bigint_method(state, &(ta_method_call){id, receiver, arg, second});
    if (ta_native_methods[id].owner == TA_NUMBER) return ta_number_method(state, &(ta_method_call){id, receiver, arg, second});
    if (ta_native_methods[id].owner == TA_DATE) return ta_date_method(state, &(ta_date_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_TYPEDARRAY) return ta_typedarray_method(state, &(ta_typedarray_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_ARRAYBUFFER) return ta_arraybuffer_method(state, &(ta_typedarray_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_SHAREDARRAYBUFFER) return ta_sharedarraybuffer_method(state, &(ta_typedarray_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_FINALIZATIONREGISTRY) return ta_finalization_method(state, &(ta_registry_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_DISPOSABLESTACK || ta_native_methods[id].owner == TA_ASYNCDISPOSABLESTACK) return ta_disposable_method(state, &(ta_registry_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_SHADOWREALM) return ta_shadow_realm_method(state, &(ta_registry_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_DATAVIEW) return ta_dataview_method(state, &(ta_typedarray_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_URL || ta_native_methods[id].owner == TA_URLSEARCHPARAMS)
        return ta_url_method(state, &(ta_web_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_HEADERS) return ta_headers_method(state, &(ta_web_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_ABORTCONTROLLER || ta_native_methods[id].owner == TA_ABORTSIGNAL)
        return ta_abort_method(state, &(ta_web_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_TEXTENCODER || ta_native_methods[id].owner == TA_TEXTDECODER)
        return ta_encoding_method(state, &(ta_web_call){id, receiver, args});
    if (ta_native_methods[id].owner == TA_REGEXP || id == TA_NATIVE_PROTO_STRING_SEARCH) {
        ta_native_journal_begin(state);
        bool ok = ta_regexp_method(state, &(ta_method_call){id, receiver, arg, second});
        ta_native_journal_end(state);
        return ok;
    }
    if (ta_native_methods[id].owner == TA_STRING) return ta_invoke_text_method(state, &(ta_method_call){id, receiver, arg, second});
    if (ta_native_methods[id].intrinsic) return ta_invoke_collection_method(state, &(ta_method_call){id, receiver, arg, second});
    switch (id) {
        case TA_NATIVE_TOSTRING: return ta_borrowed_tag(state, receiver);
        case TA_NATIVE_ISPROTOTYPEOF: return ta_prototype_test(state, receiver, arg);
        case TA_NATIVE_VALUEOF: {
            uint8_t kind = ta_tag_kind(receiver.bits);
            if (ta_object_type(kind)) return ta_push_slot(state, receiver);
            if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid valueOf receiver");
            return ta_box_object(state, receiver, TA_BOX_TO_OBJECT);
        }
        case TA_NATIVE_OBJECT_DEFINEGETTER: case TA_NATIVE_OBJECT_DEFINESETTER:
        case TA_NATIVE_OBJECT_LOOKUPGETTER: case TA_NATIVE_OBJECT_LOOKUPSETTER:
            return ta_legacy_accessor_method(state, &(ta_method_call){id, receiver, arg, second});
        case TA_NATIVE_ERROR_TOSTRING:
            if (!ta_object_type(ta_tag_kind(receiver.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Error.prototype.toString requires an object receiver");
            if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_value_string(state, ta_pack_value(TA_ERROR_TEXT, record->identity))) return false;
            return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
bool ta_clock_effect(ta_tinyscript_executor *state, enum ta_date_form form)
{
    state->session.effect_date_result = (uint8_t)form;
    if (ta_effect(state, TA_INTRINSIC_CLOCK_NOW)) return true;
    if (state->hot.status != TA_TINYSCRIPT_EFFECT) state->session.effect_date_result = 0;
    return false;
}

/* Borrow the validated import operand window through the call. Helpers can
 * use the stack above it; every supplied value stays rooted. Legacy native
 * imports carry one or two arguments and have no explicit count lane. */

/* A callable Proxy's call or construction rewritten in its operand window (frame[0] the receiver
 * or the new target, frame[1] the proxy, then count arguments): to its apply trap, called with the
 * handler as this and the target, the receiver and an array of the arguments; or to its construct
 * trap, called likewise with the target, the array and the new target, whose result must be an
 * object (mode TA_TRAP_CONSTRUCT); or to its target when the handler has no such trap. */
typedef struct { ta_binary64 *frame; uint32_t *count; bool *construct; uint8_t *mode; ta_binary64 *receiver; uint32_t base; bool truth_result; bool *started; } ta_proxy_call_frame;

/* [[Call]] or [[Construct]] of a callable Proxy by builtins/proxy.ts, where reading or calling its
 * trap is guest code the window cannot hold: a handler that is a Proxy, a trap that is a getter, a
 * construct trap that is a built-in, or a target constructed with the proxy as its new target whose
 * prototype a get trap reads. Its answer replaces the window. */
static bool ta_proxy_call_generic(ta_tinyscript_executor *state, const ta_proxy_call_frame *call)
{
    ta_binary64 *frame = call->frame;
    if (!call->started) /* Reflect.construct called through a value keeps its receiver below the window. */
        return ta_unsupported(state, "Reflect.construct called through a value on a Proxy whose trap is guest code to read");
    if (!ta_array_from_arguments(state, (ta_native_arguments){frame + 2, *call->count}, false)) return false;
    ta_binary64 list = ta_pop_slot(state), proxy = frame[1], other = frame[0];
    bool construct = *call->construct;
    ta_binary64 arguments[] = {proxy, construct ? list : other, construct ? other : list};
    state->hot.value_count = call->base;
    *call->started = true;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){construct ? TA_BUILTIN_BC_PROXY_CONSTRUCT : TA_BUILTIN_BC_PROXY_CALL,
        arguments, 3, call->truth_result, TA_RETURN_PLAIN});
}

static bool ta_proxy_call(ta_tinyscript_executor *state, const ta_proxy_call_frame *call)
{
    ta_binary64 *frame = call->frame;
    const ta_object *proxy = ta_proxy_object(state, frame[1]);
    ta_binary64 target = proxy->value.proxy.target, handler = proxy->value.proxy.handler;
    if (ta_tag_kind(handler.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform 'apply' on a proxy that has been revoked");
    bool construct = *call->construct;
    ta_key key;
    if (!ta_ascii_value(state, ta_text(construct ? "construct" : "apply")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    /* A handler that is a Proxy, or one whose chain holds one, answers its trap by its get trap. */
    if (ta_chain_has_proxy(state, handler)) return ta_proxy_call_generic(state, call);
    ta_chain_lookup(state, (ta_key_query){handler, &key}, &raw);
    uint8_t kind = ta_tag_kind(raw);
    if (kind == TA_ACCESSOR) return ta_proxy_call_generic(state, call);
    if (kind == TA_VOID || kind == TA_NULL) {
        if (construct && frame[0].bits == frame[1].bits) {
            /* The target constructs with the proxy as its new target, whose prototype is read through
             * a get trap: the same as the target's own when there is none. */
            uint64_t get = ta_tag_prefix(TA_VOID);
            if (!ta_ascii_value(state, ta_text("get")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
            ta_chain_lookup(state, (ta_key_query){handler, &key}, &get);
            if (ta_tag_kind(get) != TA_VOID && ta_tag_kind(get) != TA_NULL) return ta_proxy_call_generic(state, call);
            frame[0] = target;
        }
        frame[1] = target;
        return true; /* A guest target's receiver was made from it already (ta_construct_receiver). */
    }
    ta_binary64 trap = {.bits = raw};
    if (!ta_callable(trap)) return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy handler's trap is not a function");
    if (construct && ta_tag_kind(trap.bits) != TA_FUNCTION) return ta_proxy_call_generic(state, call); /* Called, not constructed. */
    /* The trap takes three arguments: past a narrower window they follow it on the value stack, as
     * the arguments past a window's width do (ta_overflow_window). */
    if ((size_t)(frame - state->hot.values) + 5u > TA_VALUE_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_array_from_arguments(state, (ta_native_arguments){frame + 2, *call->count}, false)) return false;
    ta_binary64 list = ta_pop_slot(state), receiver = frame[0];
    frame[0] = handler;
    frame[1] = trap;
    frame[2] = target;
    frame[3] = construct ? list : receiver;
    frame[4] = construct ? receiver : list;
    *call->count = 3;
    if ((uint32_t)(frame + 5 - state->hot.values) > state->hot.value_count)
        state->hot.value_count = (uint32_t)(frame + 5 - state->hot.values);
    if (construct) { /* The trap is called, not constructed; its frame checks the result. */
        *call->construct = false;
        *call->mode = TA_TRAP_CONSTRUCT;
    }
    return true;
}

/* Whether value is a Proxy or has one on its prototype chain, where a native's lookups stop
 * without running its traps (ta_proxy_on_chain). */
static bool ta_proxy_reached(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (!state->hot.has_proxies || !ta_object_type(ta_tag_kind(value.bits))) return false;
    if (!state->hot.has_prototype_proxies) return ta_proxy_object(state, value) != NULL;
    for (ta_binary64 object = value; ta_tag_kind(object.bits) != TA_NULL; object = ta_parent_ref(state, object))
        if (ta_proxy_object(state, object)) return true;
    return false;
}

/* An error constructor whose only Proxy among its arguments is its options: InstallErrorCause reads
 * them in the continuation, whose has and get traps run on guest frames (ta_error_cause). */
static bool ta_error_options_proxy(const ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    if (ta_tag_kind(invocation->method.bits) != TA_NATIVE || id >= TA_NATIVE_COUNT || !ta_constructors[ta_constructor_slots[id]].error ||
        id == TA_NATIVE_GLOBAL_SUPPRESSEDERROR) return false;
    uint32_t options = id == TA_NATIVE_GLOBAL_AGGREGATEERROR ? 2 : 1;
    if (invocation->args.count <= options || !ta_proxy_object(state, invocation->args.values[options])) return false;
    for (uint32_t i = 0; i < invocation->args.count; ++i)
        if (i != options && ta_proxy_reached(state, invocation->args.values[i])) return false;
    return true;
}

/* The restartable natives that read their arguments only by converting them (ToPrimitive, then
 * ToNumber, ToString, ToBigInt, ToPropertyKey): a Proxy argument converts by its traps on the
 * native's replay (value.c, ta_proxy_primitive), so the call runs as for any object. A Proxy
 * receiver, or an argument that only inherits from one, still takes the Proxy gate. */
static bool ta_native_converts_proxy(const ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    if (ta_tag_kind(invocation->method.bits) != TA_NATIVE || id >= TA_NATIVE_COUNT || !ta_native_restartable[id]) return false;
    switch (id) {
        case TA_NATIVE_STATIC_MATH_ABS: case TA_NATIVE_STATIC_MATH_ACOS: case TA_NATIVE_STATIC_MATH_ACOSH: case TA_NATIVE_STATIC_MATH_ASIN:
        case TA_NATIVE_STATIC_MATH_ASINH: case TA_NATIVE_STATIC_MATH_ATAN: case TA_NATIVE_STATIC_MATH_ATAN2: case TA_NATIVE_STATIC_MATH_ATANH:
        case TA_NATIVE_STATIC_MATH_CBRT: case TA_NATIVE_STATIC_MATH_CEIL: case TA_NATIVE_STATIC_MATH_CLZ32: case TA_NATIVE_STATIC_MATH_COS:
        case TA_NATIVE_STATIC_MATH_COSH: case TA_NATIVE_STATIC_MATH_EXP: case TA_NATIVE_STATIC_MATH_EXPM1: case TA_NATIVE_STATIC_MATH_F16ROUND:
        case TA_NATIVE_STATIC_MATH_FLOOR: case TA_NATIVE_STATIC_MATH_FROUND: case TA_NATIVE_STATIC_MATH_HYPOT: case TA_NATIVE_STATIC_MATH_IMUL:
        case TA_NATIVE_STATIC_MATH_LOG: case TA_NATIVE_STATIC_MATH_LOG10: case TA_NATIVE_STATIC_MATH_LOG1P: case TA_NATIVE_STATIC_MATH_LOG2:
        case TA_NATIVE_STATIC_MATH_MAX: case TA_NATIVE_STATIC_MATH_MIN: case TA_NATIVE_STATIC_MATH_POW: case TA_NATIVE_STATIC_MATH_ROUND:
        case TA_NATIVE_STATIC_MATH_SIGN: case TA_NATIVE_STATIC_MATH_SIN: case TA_NATIVE_STATIC_MATH_SINH: case TA_NATIVE_STATIC_MATH_SQRT:
        case TA_NATIVE_STATIC_MATH_TAN: case TA_NATIVE_STATIC_MATH_TANH: case TA_NATIVE_STATIC_MATH_TRUNC:
        case TA_NATIVE_GLOBAL_PARSEINT: case TA_NATIVE_GLOBAL_PARSEFLOAT: case TA_NATIVE_GLOBAL_ISNAN: case TA_NATIVE_GLOBAL_ISFINITE:
        case TA_NATIVE_GLOBAL_ENCODEURI: case TA_NATIVE_GLOBAL_ENCODEURICOMPONENT: case TA_NATIVE_GLOBAL_DECODEURI:
        case TA_NATIVE_GLOBAL_DECODEURICOMPONENT: case TA_NATIVE_GLOBAL_ESCAPE: case TA_NATIVE_GLOBAL_UNESCAPE:
        case TA_NATIVE_GLOBAL_NUMBER: case TA_NATIVE_GLOBAL_STRING: case TA_NATIVE_GLOBAL_BIGINT: case TA_NATIVE_STATIC_BIGINT_ASINTN:
        case TA_NATIVE_STATIC_BIGINT_ASUINTN: case TA_NATIVE_GLOBAL_SYMBOL: case TA_NATIVE_STATIC_SYMBOL_FOR: case TA_NATIVE_GLOBAL_DATE:
        case TA_NATIVE_STATIC_DATE_UTC: case TA_NATIVE_GLOBAL_ATOB: case TA_NATIVE_GLOBAL_BTOA: case TA_NATIVE_ARRAY_AT:
        case TA_NATIVE_PROTO_TYPEDARRAY_AT: case TA_NATIVE_GLOBAL_ERROR: case TA_NATIVE_GLOBAL_EVALERROR: case TA_NATIVE_GLOBAL_RANGEERROR:
        case TA_NATIVE_GLOBAL_REFERENCEERROR: case TA_NATIVE_GLOBAL_SYNTAXERROR: case TA_NATIVE_GLOBAL_TYPEERROR: case TA_NATIVE_GLOBAL_URIERROR:
        /* A typed array's byteOffset and length (ToIndex); a Proxy source runs taConstruct instead. */
        case TA_NATIVE_GLOBAL_UINT8ARRAY: case TA_NATIVE_GLOBAL_INT8ARRAY: case TA_NATIVE_GLOBAL_UINT8CLAMPEDARRAY:
        case TA_NATIVE_GLOBAL_INT16ARRAY: case TA_NATIVE_GLOBAL_UINT16ARRAY: case TA_NATIVE_GLOBAL_INT32ARRAY:
        case TA_NATIVE_GLOBAL_UINT32ARRAY: case TA_NATIVE_GLOBAL_FLOAT16ARRAY: case TA_NATIVE_GLOBAL_FLOAT32ARRAY:
        case TA_NATIVE_GLOBAL_FLOAT64ARRAY: case TA_NATIVE_GLOBAL_BIGINT64ARRAY: case TA_NATIVE_GLOBAL_BIGUINT64ARRAY:
        /* new URL(url, base) converts both to strings; a NumberFormat's bound format, its value to a number. */
        case TA_NATIVE_GLOBAL_URL: case TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT:
            break;
        /* JSON.parse converts its text; a reviver it calls is another matter (builtins/json.ts). */
        case TA_NATIVE_STATIC_JSON_PARSE:
            if (invocation->args.count > 1 && ta_proxy_reached(state, invocation->args.values[1])) return false;
            break;
        default: return false;
    }
    if (ta_proxy_reached(state, invocation->receiver)) return false;
    for (uint32_t i = 0; i < invocation->args.count; ++i)
        if (ta_proxy_reached(state, invocation->args.values[i]) && !ta_proxy_object(state, invocation->args.values[i])) return false;
    return true;
}

/* Whether a native call's receiver or an argument is a Proxy or inherits from one (d-proxy-slice). */
static bool ta_native_meets_proxy(const ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    if (ta_proxy_reached(state, invocation->receiver)) return true;
    for (uint32_t i = 0; i < invocation->args.count; ++i)
        if (ta_proxy_reached(state, invocation->args.values[i])) return true;
    return false;
}

/* The natives that read only an object's own properties or its prototype slot, which a Proxy on its
 * chain leaves as they are: they run for an object that inherits from one. */
/* The natives whose first step checks an internal slot of their this value (thisNumberValue,
 * thisTimeValue, RequireInternalSlot, ValidateTypedArray, GeneratorValidate, ...) and throws a
 * TypeError without it. A Proxy has none of those slots, and the check runs no trap; an ordinary
 * object has none either, and the native reads nothing of its prototype chain. Not here: the async
 * generators' methods and AsyncDisposableStack's disposeAsync, which reject instead of throwing,
 * %TypedArray%.prototype[@@toStringTag], which answers undefined, and the generic methods. */
static bool ta_slot_native(uint32_t id)
{
    switch (id) {
        case TA_NATIVE_PROTO_NUMBER_TOFIXED: case TA_NATIVE_PROTO_NUMBER_TOPRECISION: case TA_NATIVE_PROTO_NUMBER_TOEXPONENTIAL:
        case TA_NATIVE_PROTO_NUMBER_VALUEOF: case TA_NATIVE_PROTO_NUMBER_TOSTRING: case TA_NATIVE_PROTO_NUMBER_TOLOCALESTRING:
        case TA_NATIVE_PROTO_BIGINT_TOSTRING: case TA_NATIVE_PROTO_BIGINT_VALUEOF: case TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING:
        case TA_NATIVE_PROTO_BOOLEAN_VALUEOF: case TA_NATIVE_PROTO_BOOLEAN_TOSTRING:
        case TA_NATIVE_PROTO_STRING_TOSTRING: case TA_NATIVE_PROTO_STRING_VALUEOF:
        case TA_NATIVE_PROTO_SYMBOL_TOSTRING: case TA_NATIVE_PROTO_SYMBOL_VALUEOF: case TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE:
        case TA_NATIVE_GET_SYMBOL_DESCRIPTION:
        case TA_NATIVE_SET_ADD: case TA_NATIVE_SET_HAS: case TA_NATIVE_SET_DELETE: case TA_NATIVE_SET_CLEAR:
        case TA_NATIVE_MAP_SET: case TA_NATIVE_MAP_GET: case TA_NATIVE_MAP_HAS: case TA_NATIVE_MAP_DELETE: case TA_NATIVE_MAP_CLEAR:
        case TA_NATIVE_WEAK_MAP_SET: case TA_NATIVE_WEAK_MAP_GET: case TA_NATIVE_WEAK_MAP_HAS: case TA_NATIVE_WEAK_MAP_DELETE:
        case TA_NATIVE_WEAK_MAP_GET_OR_INSERT: case TA_NATIVE_WEAK_MAP_GET_OR_INSERT_COMPUTED:
        case TA_NATIVE_WEAK_SET_ADD: case TA_NATIVE_WEAK_SET_HAS: case TA_NATIVE_WEAK_SET_DELETE: case TA_NATIVE_WEAK_REF_DEREF:
        case TA_NATIVE_PROTO_FINALIZATIONREGISTRY_REGISTER: case TA_NATIVE_PROTO_FINALIZATIONREGISTRY_UNREGISTER:
        case TA_NATIVE_PROTO_MAP_KEYS: case TA_NATIVE_PROTO_MAP_VALUES: case TA_NATIVE_PROTO_MAP_ENTRIES: case TA_NATIVE_PROTO_MAP_FOREACH:
        case TA_NATIVE_PROTO_MAP_GETORINSERT: case TA_NATIVE_PROTO_MAP_GETORINSERTCOMPUTED: case TA_NATIVE_GET_MAP_SIZE:
        case TA_NATIVE_PROTO_SET_VALUES: case TA_NATIVE_PROTO_SET_ENTRIES: case TA_NATIVE_PROTO_SET_FOREACH: case TA_NATIVE_GET_SET_SIZE:
        case TA_NATIVE_PROTO_SET_UNION: case TA_NATIVE_PROTO_SET_INTERSECTION: case TA_NATIVE_PROTO_SET_DIFFERENCE:
        case TA_NATIVE_PROTO_SET_SYMMETRICDIFFERENCE: case TA_NATIVE_PROTO_SET_ISSUBSETOF: case TA_NATIVE_PROTO_SET_ISSUPERSETOF:
        case TA_NATIVE_PROTO_SET_ISDISJOINTFROM:
        case TA_NATIVE_ARRAY_ITERATOR_NEXT: case TA_NATIVE_MAP_ITERATOR_NEXT: case TA_NATIVE_SET_ITERATOR_NEXT:
        case TA_NATIVE_STRING_ITERATOR_NEXT: case TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT: case TA_NATIVE_ITERATOR_HELPER_NEXT:
        case TA_NATIVE_ITERATOR_WRAP_NEXT: case TA_NATIVE_INTL_SEGMENT_ITERATOR_NEXT:
        case TA_NATIVE_GENERATOR_NEXT: case TA_NATIVE_GENERATOR_RETURN: case TA_NATIVE_GENERATOR_THROW:
        case TA_NATIVE_PROTO_REGEXP_EXEC: case TA_NATIVE_PROTO_REGEXP_COMPILE: case TA_NATIVE_GET_REGEXP_SOURCE:
        case TA_NATIVE_GET_REGEXP_GLOBAL: case TA_NATIVE_GET_REGEXP_IGNORECASE: case TA_NATIVE_GET_REGEXP_MULTILINE:
        case TA_NATIVE_GET_REGEXP_DOTALL: case TA_NATIVE_GET_REGEXP_UNICODE: case TA_NATIVE_GET_REGEXP_UNICODESETS:
        case TA_NATIVE_GET_REGEXP_STICKY: case TA_NATIVE_GET_REGEXP_HASINDICES:
        case TA_NATIVE_GET_REGEXP_INPUT: case TA_NATIVE_SET_REGEXP_INPUT: case TA_NATIVE_GET_REGEXP_LASTMATCH:
        case TA_NATIVE_GET_REGEXP_LASTPAREN: case TA_NATIVE_GET_REGEXP_LEFTCONTEXT: case TA_NATIVE_GET_REGEXP_RIGHTCONTEXT:
        case TA_NATIVE_REGEXP_LEGACY_1: case TA_NATIVE_REGEXP_LEGACY_2: case TA_NATIVE_REGEXP_LEGACY_3: case TA_NATIVE_REGEXP_LEGACY_4:
        case TA_NATIVE_REGEXP_LEGACY_5: case TA_NATIVE_REGEXP_LEGACY_6: case TA_NATIVE_REGEXP_LEGACY_7: case TA_NATIVE_REGEXP_LEGACY_8:
        case TA_NATIVE_REGEXP_LEGACY_9:
        case TA_NATIVE_PROTO_DATE_GETDATE: case TA_NATIVE_PROTO_DATE_GETDAY: case TA_NATIVE_PROTO_DATE_GETFULLYEAR:
        case TA_NATIVE_PROTO_DATE_GETHOURS: case TA_NATIVE_PROTO_DATE_GETMILLISECONDS: case TA_NATIVE_PROTO_DATE_GETMINUTES:
        case TA_NATIVE_PROTO_DATE_GETMONTH: case TA_NATIVE_PROTO_DATE_GETSECONDS: case TA_NATIVE_PROTO_DATE_GETTIME:
        case TA_NATIVE_PROTO_DATE_GETTIMEZONEOFFSET: case TA_NATIVE_PROTO_DATE_GETUTCDATE: case TA_NATIVE_PROTO_DATE_GETUTCDAY:
        case TA_NATIVE_PROTO_DATE_GETUTCFULLYEAR: case TA_NATIVE_PROTO_DATE_GETUTCHOURS: case TA_NATIVE_PROTO_DATE_GETUTCMILLISECONDS:
        case TA_NATIVE_PROTO_DATE_GETUTCMINUTES: case TA_NATIVE_PROTO_DATE_GETUTCMONTH: case TA_NATIVE_PROTO_DATE_GETUTCSECONDS:
        case TA_NATIVE_PROTO_DATE_GETYEAR: case TA_NATIVE_PROTO_DATE_SETDATE: case TA_NATIVE_PROTO_DATE_SETFULLYEAR:
        case TA_NATIVE_PROTO_DATE_SETHOURS: case TA_NATIVE_PROTO_DATE_SETMILLISECONDS: case TA_NATIVE_PROTO_DATE_SETMINUTES:
        case TA_NATIVE_PROTO_DATE_SETMONTH: case TA_NATIVE_PROTO_DATE_SETSECONDS: case TA_NATIVE_PROTO_DATE_SETTIME:
        case TA_NATIVE_PROTO_DATE_SETUTCDATE: case TA_NATIVE_PROTO_DATE_SETUTCFULLYEAR: case TA_NATIVE_PROTO_DATE_SETUTCHOURS:
        case TA_NATIVE_PROTO_DATE_SETUTCMILLISECONDS: case TA_NATIVE_PROTO_DATE_SETUTCMINUTES: case TA_NATIVE_PROTO_DATE_SETUTCMONTH:
        case TA_NATIVE_PROTO_DATE_SETUTCSECONDS: case TA_NATIVE_PROTO_DATE_SETYEAR: case TA_NATIVE_PROTO_DATE_TODATESTRING:
        case TA_NATIVE_PROTO_DATE_TOISOSTRING: case TA_NATIVE_PROTO_DATE_TOLOCALEDATESTRING: case TA_NATIVE_PROTO_DATE_TOLOCALESTRING:
        case TA_NATIVE_PROTO_DATE_TOLOCALETIMESTRING: case TA_NATIVE_PROTO_DATE_TOSTRING: case TA_NATIVE_PROTO_DATE_TOTIMESTRING:
        case TA_NATIVE_PROTO_DATE_TOUTCSTRING: case TA_NATIVE_PROTO_DATE_VALUEOF:
        case TA_NATIVE_PROTO_TYPEDARRAY_AT: case TA_NATIVE_PROTO_TYPEDARRAY_COPYWITHIN: case TA_NATIVE_PROTO_TYPEDARRAY_ENTRIES:
        case TA_NATIVE_PROTO_TYPEDARRAY_FILL: case TA_NATIVE_PROTO_TYPEDARRAY_INCLUDES: case TA_NATIVE_PROTO_TYPEDARRAY_INDEXOF:
        case TA_NATIVE_PROTO_TYPEDARRAY_JOIN: case TA_NATIVE_PROTO_TYPEDARRAY_KEYS: case TA_NATIVE_PROTO_TYPEDARRAY_LASTINDEXOF:
        case TA_NATIVE_PROTO_TYPEDARRAY_REVERSE: case TA_NATIVE_PROTO_TYPEDARRAY_SET: case TA_NATIVE_PROTO_TYPEDARRAY_SLICE:
        case TA_NATIVE_PROTO_TYPEDARRAY_SORT: case TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY: case TA_NATIVE_PROTO_TYPEDARRAY_TOREVERSED:
        case TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED: case TA_NATIVE_PROTO_TYPEDARRAY_VALUES: case TA_NATIVE_PROTO_TYPEDARRAY_WITH:
        case TA_NATIVE_PROTO_TYPEDARRAY_EVERY: case TA_NATIVE_PROTO_TYPEDARRAY_FILTER: case TA_NATIVE_PROTO_TYPEDARRAY_FIND:
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDINDEX: case TA_NATIVE_PROTO_TYPEDARRAY_FINDLAST: case TA_NATIVE_PROTO_TYPEDARRAY_FINDLASTINDEX:
        case TA_NATIVE_PROTO_TYPEDARRAY_FOREACH: case TA_NATIVE_PROTO_TYPEDARRAY_MAP: case TA_NATIVE_PROTO_TYPEDARRAY_REDUCE:
        case TA_NATIVE_PROTO_TYPEDARRAY_REDUCERIGHT: case TA_NATIVE_PROTO_TYPEDARRAY_SOME: case TA_NATIVE_PROTO_TYPEDARRAY_TOLOCALESTRING:
        case TA_NATIVE_GET_TYPEDARRAY_BUFFER: case TA_NATIVE_GET_TYPEDARRAY_BYTELENGTH: case TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET:
        case TA_NATIVE_GET_TYPEDARRAY_LENGTH:
        case TA_NATIVE_PROTO_ARRAYBUFFER_SLICE: case TA_NATIVE_PROTO_ARRAYBUFFER_RESIZE: case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFER:
        case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOFIXEDLENGTH: case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOIMMUTABLE:
        case TA_NATIVE_PROTO_ARRAYBUFFER_SLICETOIMMUTABLE: case TA_NATIVE_GET_ARRAYBUFFER_BYTELENGTH:
        case TA_NATIVE_GET_ARRAYBUFFER_MAXBYTELENGTH: case TA_NATIVE_GET_ARRAYBUFFER_RESIZABLE: case TA_NATIVE_GET_ARRAYBUFFER_DETACHED:
        case TA_NATIVE_GET_ARRAYBUFFER_IMMUTABLE:
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_BYTELENGTH: case TA_NATIVE_GET_SHAREDARRAYBUFFER_MAXBYTELENGTH:
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_GROWABLE: case TA_NATIVE_PROTO_SHAREDARRAYBUFFER_GROW: case TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE:
        case TA_NATIVE_GET_DATAVIEW_BUFFER: case TA_NATIVE_GET_DATAVIEW_BYTELENGTH: case TA_NATIVE_GET_DATAVIEW_BYTEOFFSET:
        case TA_NATIVE_PROTO_DATAVIEW_GETINT8: case TA_NATIVE_PROTO_DATAVIEW_GETUINT8: case TA_NATIVE_PROTO_DATAVIEW_GETINT16:
        case TA_NATIVE_PROTO_DATAVIEW_GETUINT16: case TA_NATIVE_PROTO_DATAVIEW_GETINT32: case TA_NATIVE_PROTO_DATAVIEW_GETUINT32:
        case TA_NATIVE_PROTO_DATAVIEW_GETFLOAT32: case TA_NATIVE_PROTO_DATAVIEW_GETFLOAT64: case TA_NATIVE_PROTO_DATAVIEW_GETBIGINT64:
        case TA_NATIVE_PROTO_DATAVIEW_GETBIGUINT64: case TA_NATIVE_PROTO_DATAVIEW_GETFLOAT16: case TA_NATIVE_PROTO_DATAVIEW_SETINT8:
        case TA_NATIVE_PROTO_DATAVIEW_SETUINT8: case TA_NATIVE_PROTO_DATAVIEW_SETINT16: case TA_NATIVE_PROTO_DATAVIEW_SETUINT16:
        case TA_NATIVE_PROTO_DATAVIEW_SETINT32: case TA_NATIVE_PROTO_DATAVIEW_SETUINT32: case TA_NATIVE_PROTO_DATAVIEW_SETFLOAT32:
        case TA_NATIVE_PROTO_DATAVIEW_SETFLOAT64: case TA_NATIVE_PROTO_DATAVIEW_SETBIGINT64: case TA_NATIVE_PROTO_DATAVIEW_SETBIGUINT64:
        case TA_NATIVE_PROTO_DATAVIEW_SETFLOAT16:
        case TA_NATIVE_PROTO_DISPOSABLESTACK_ADOPT: case TA_NATIVE_PROTO_DISPOSABLESTACK_DEFER: case TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE:
        case TA_NATIVE_PROTO_DISPOSABLESTACK_MOVE: case TA_NATIVE_PROTO_DISPOSABLESTACK_USE: case TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED:
        case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_ADOPT: case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DEFER:
        case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_MOVE: case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_USE:
        case TA_NATIVE_GET_ASYNCDISPOSABLESTACK_DISPOSED:
        case TA_NATIVE_PROTO_SHADOWREALM_EVALUATE: case TA_NATIVE_PROTO_SHADOWREALM_IMPORTVALUE:
            return true;
        default:
            return false;
    }
}

/* A native that meets a Proxy (d-proxy-slice): one that only keeps it or compares it by identity
 * runs as it does for any object, Array.isArray asks the target, new Proxy takes it as a target or
 * handler, and every other native is refused, since it would read the proxy without its traps. */
static bool ta_native_proxy(ta_tinyscript_executor *state, const ta_native_invocation *invocation, bool construct)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_native_arguments args = invocation->args;
    bool receiver = ta_proxy_object(state, invocation->receiver) && !construct;
    if (id == TA_NATIVE_STATIC_ARRAY_ISARRAY) {
        ta_binary64 value = args.values[0]; /* IsArray asks each target down a chain of proxies. */
        for (const ta_object *proxy; (proxy = ta_proxy_object(state, value)) != NULL; value = proxy->value.proxy.target)
            if (ta_tag_kind(proxy->value.proxy.handler.bits) == TA_NULL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform 'IsArray' on a proxy that has been revoked");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(value.bits) == TA_ARRAY));
    }
    /* %TypedArray%.prototype[@@toStringTag] reads only its this value's slot: a Proxy has none (undefined). */
    if (id == TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG && !construct)
        return receiver ? ta_push_slot(state, ta_pack_value(TA_VOID, 0)) : ta_invoke_native(state, invocation);
    /* Function.prototype.toString of a this value that is not callable throws before it reads anything (20.2.3.5 step 4). */
    if (id == TA_NATIVE_PROTO_FUNCTION_TOSTRING && !construct && !ta_callable(invocation->receiver))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Function.toString requires a callable");
    /* A function's text reads nothing of a Proxy on its chain. */
    if (id == TA_NATIVE_PROTO_FUNCTION_TOSTRING && !construct && !receiver) return ta_invoke_native(state, invocation);
    if (!construct && ta_slot_native(id)) { /* Its this value's slot is checked first, without a trap. */
        if (receiver) return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy has none of the built-in's internal slots");
        bool reached = false; /* A proxy only on the receiver's chain: the native reads its own slots. */
        for (uint32_t i = 0; i < args.count; ++i) reached = reached || ta_proxy_reached(state, args.values[i]);
        if (!reached) return ta_invoke_native(state, invocation);
    }
    uint8_t policy = id < TA_NATIVE_COUNT ? ta_native_proxy_policy[id] : TA_NATIVE_PROXY_REFUSE;
    bool keeper = policy == TA_NATIVE_PROXY_KEEP;
    /* An array iterator keeps its receiver; its steps read a proxy by its traps (array-step.c). */
    bool iterator = policy == TA_NATIVE_PROXY_ITERATOR;
    /* A proxy only on a chain leaves the natives that read own properties as they are; Object.create
     * and setPrototypeOf of an ordinary object keep a proxy as its prototype (10.1.2, 10.1.12). */
    bool direct = receiver;
    for (uint32_t i = 0; i < args.count; ++i) direct = direct || ta_proxy_object(state, args.values[i]);
    bool first = args.count && ta_proxy_object(state, args.values[0]), second = args.count > 1 && ta_proxy_object(state, args.values[1]);
    bool reparent = id == TA_NATIVE_STATIC_OBJECT_SETPROTOTYPEOF || id == TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF;
    keeper = keeper || (!construct && !receiver && ((id == TA_NATIVE_STATIC_OBJECT_CREATE && !second) || (reparent && !first)));
    /* Reflect.set(target, key, value, receiver) walks only the target's chain; the receiver's own properties change. */
    bool own = !direct && !construct && (policy == TA_NATIVE_PROXY_OWN ||
        (id == TA_NATIVE_STATIC_REFLECT_SET && args.count && !ta_proxy_reached(state, args.values[0])));
    /* Reflect.set(target, key, value, proxy), as a set trap forwards: the target's OrdinarySet, whose
     * define is the proxy's target's (ta_proxy_define_target). */
    own = own || (!construct && !receiver && id == TA_NATIVE_STATIC_REFLECT_SET && args.count > 3 &&
        !ta_proxy_reached(state, args.values[0]) && !ta_proxy_reached(state, args.values[1]) && !ta_proxy_reached(state, args.values[2]));
    keeper = own || (keeper && !ta_proxy_reached(state, invocation->receiver)); /* A keeper reads its receiver's chain. */
    /* An array iterator of an object that only inherits from a Proxy keeps it too: its steps read it by Get. */
    if (receiver ? !iterator : !(keeper || iterator)) return ta_unsupported(state, "a built-in given a Proxy (a native calls no guest code, so it cannot run the traps)");
    return construct ? ta_invoke_native_constructor(state, invocation) : ta_invoke_native(state, invocation);
}

/* The Object, Reflect and Error natives that run in bytecode (builtins/object.ts, and iterator.ts for
 * Object.fromEntries) when they meet a Proxy (on an
 * argument, the receiver or a prototype chain), and how their arguments become the built-in's: as
 * they are; after the receiver; with the count after them (an argument left out differs from
 * undefined); or the first and an array of the rest. */
typedef enum { TA_ROUTE_ARGUMENTS, TA_ROUTE_RECEIVER, TA_ROUTE_COUNTED, TA_ROUTE_REST } ta_route_shape;
static const struct { uint16_t native, builtin; uint8_t shape; } ta_builtin_routes[] = {
    {TA_NATIVE_STATIC_OBJECT_KEYS, TA_BUILTIN_BC_OBJ_KEYS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_VALUES, TA_BUILTIN_BC_OBJ_VALUES, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_ENTRIES, TA_BUILTIN_BC_OBJ_ENTRIES, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYNAMES, TA_BUILTIN_BC_OBJ_GET_OWN_PROPERTY_NAMES, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYSYMBOLS, TA_BUILTIN_BC_OBJ_GET_OWN_PROPERTY_SYMBOLS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, TA_BUILTIN_BC_OBJ_GET_OWN_PROPERTY_DESCRIPTOR, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTORS, TA_BUILTIN_BC_OBJ_GET_OWN_PROPERTY_DESCRIPTORS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, TA_BUILTIN_BC_OBJ_DEFINE_PROPERTY, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTIES, TA_BUILTIN_BC_OBJ_DEFINE_PROPERTIES, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_ASSIGN, TA_BUILTIN_BC_OBJ_ASSIGN, TA_ROUTE_REST},
    {TA_NATIVE_STATIC_OBJECT_CREATE, TA_BUILTIN_BC_OBJ_CREATE, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_FREEZE, TA_BUILTIN_BC_OBJ_FREEZE, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_SEAL, TA_BUILTIN_BC_OBJ_SEAL, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_ISFROZEN, TA_BUILTIN_BC_OBJ_IS_FROZEN, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_ISSEALED, TA_BUILTIN_BC_OBJ_IS_SEALED, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_ISEXTENSIBLE, TA_BUILTIN_BC_OBJ_OBJECT_IS_EXTENSIBLE, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS, TA_BUILTIN_BC_OBJ_OBJECT_PREVENT_EXTENSIONS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_GETPROTOTYPEOF, TA_BUILTIN_BC_OBJ_OBJECT_GET_PROTOTYPE_OF, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_SETPROTOTYPEOF, TA_BUILTIN_BC_OBJ_OBJECT_SET_PROTOTYPE_OF, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_OBJECT_HASOWN, TA_BUILTIN_BC_OBJ_HAS_OWN, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_HASOWNPROPERTY, TA_BUILTIN_BC_OBJ_HAS_OWN_PROPERTY, TA_ROUTE_RECEIVER},
    {TA_NATIVE_PROPERTYISENUMERABLE, TA_BUILTIN_BC_OBJ_PROPERTY_IS_ENUMERABLE, TA_ROUTE_RECEIVER},
    {TA_NATIVE_ISPROTOTYPEOF, TA_BUILTIN_BC_OBJ_IS_PROTOTYPE_OF, TA_ROUTE_RECEIVER},
    {TA_NATIVE_OBJECT_LOOKUPGETTER, TA_BUILTIN_BC_OBJ_LOOKUP_GETTER, TA_ROUTE_RECEIVER},
    {TA_NATIVE_OBJECT_LOOKUPSETTER, TA_BUILTIN_BC_OBJ_LOOKUP_SETTER, TA_ROUTE_RECEIVER},
    {TA_NATIVE_OBJECT_DEFINEGETTER, TA_BUILTIN_BC_OBJ_DEFINE_GETTER, TA_ROUTE_RECEIVER},
    {TA_NATIVE_OBJECT_DEFINESETTER, TA_BUILTIN_BC_OBJ_DEFINE_SETTER, TA_ROUTE_RECEIVER},
    {TA_NATIVE_GET_OBJECT_PROTO, TA_BUILTIN_BC_OBJ_PROTO_GET, TA_ROUTE_RECEIVER},
    {TA_NATIVE_SET_OBJECT_PROTO, TA_BUILTIN_BC_OBJ_PROTO_SET, TA_ROUTE_RECEIVER},
    {TA_NATIVE_PROTO_FUNCTION_HASINSTANCE, TA_BUILTIN_BC_OBJ_HAS_INSTANCE, TA_ROUTE_RECEIVER},
    {TA_NATIVE_ERROR_TOSTRING, TA_BUILTIN_BC_OBJ_ERROR_TO_STRING, TA_ROUTE_RECEIVER},
    {TA_NATIVE_PROTO_DATE_TOPRIMITIVE, TA_BUILTIN_BC_OBJ_DATE_TO_PRIMITIVE, TA_ROUTE_RECEIVER},
    {TA_NATIVE_PROTO_DATE_TOJSON, TA_BUILTIN_BC_OBJ_DATE_TO_JSON, TA_ROUTE_RECEIVER},
    {TA_NATIVE_STATIC_OBJECT_FROMENTRIES, TA_BUILTIN_BC_ITER_FROM_ENTRIES, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, TA_BUILTIN_BC_OBJ_REFLECT_DEFINE_PROPERTY, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY, TA_BUILTIN_BC_OBJ_REFLECT_DELETE_PROPERTY, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_GET, TA_BUILTIN_BC_OBJ_REFLECT_GET, TA_ROUTE_COUNTED},
    {TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR, TA_BUILTIN_BC_OBJ_REFLECT_GET_OWN_PROPERTY_DESCRIPTOR, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF, TA_BUILTIN_BC_OBJ_REFLECT_GET_PROTOTYPE_OF, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_HAS, TA_BUILTIN_BC_OBJ_REFLECT_HAS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE, TA_BUILTIN_BC_OBJ_REFLECT_IS_EXTENSIBLE, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_OWNKEYS, TA_BUILTIN_BC_OBJ_REFLECT_OWN_KEYS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS, TA_BUILTIN_BC_OBJ_REFLECT_PREVENT_EXTENSIONS, TA_ROUTE_ARGUMENTS},
    {TA_NATIVE_STATIC_REFLECT_SET, TA_BUILTIN_BC_OBJ_REFLECT_SET_VALUE, TA_ROUTE_COUNTED},
    {TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF, TA_BUILTIN_BC_OBJ_REFLECT_SET_PROTOTYPE_OF, TA_ROUTE_ARGUMENTS},
    /* Last, and taken only for this a Proxy or an object whose chain holds one (ta_proxy_reached). */
    {0, TA_BUILTIN_BC_OBJ_TO_STRING, TA_ROUTE_RECEIVER},
};

/* A routed native's call (ta_builtin_routes): its row, its call and the frame's base. */
typedef struct { uint32_t row; const ta_native_invocation *call; uint32_t base; bool truth_result; } ta_route_call;

static bool ta_route_builtin(ta_tinyscript_executor *state, const ta_route_call *route)
{
    uint32_t id = ta_builtin_routes[route->row].builtin, shape = ta_builtin_routes[route->row].shape;
    uint32_t width = ta_builtins_module.functions[ta_builtins_entries[id]].type->count, count = 0;
    ta_native_arguments args = route->call->args;
    ta_binary64 values[8], undefined = ta_pack_value(TA_VOID, 0);
    if (width > 8) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (shape == TA_ROUTE_REST) { /* Made while the window still roots the arguments. */
        values[count++] = args.count ? args.values[0] : undefined;
        if (!ta_array_from_arguments(state, (ta_native_arguments){args.values + 1, args.count ? args.count - 1 : 0}, false)) return false;
        values[count++] = ta_pop_slot(state);
    } else {
        if (shape == TA_ROUTE_RECEIVER) values[count++] = route->call->receiver;
        for (uint32_t i = 0; count < width - (shape == TA_ROUTE_COUNTED); ++i) values[count++] = i < args.count ? args.values[i] : undefined;
        if (shape == TA_ROUTE_COUNTED) values[count++] = (ta_binary64){.number = args.count};
    }
    state->hot.value_count = route->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){id, values, count, route->truth_result, TA_RETURN_PLAIN});
}

/* The row of ta_builtin_routes that runs a native, or -1. */
static int ta_builtin_route(uint32_t native)
{
    for (unsigned row = 0; row < sizeof ta_builtin_routes / sizeof ta_builtin_routes[0]; ++row)
        if (ta_builtin_routes[row].native == native) return (int)row;
    return -1;
}

bool ta_ordinary_operation_intrinsic(ta_tinyscript_executor *state)
{
    static const uint32_t natives[TA_ORDINARY_OPERATIONS] = {
        [TA_ORDINARY_GET_OWN_PROPERTY] = TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR,
        [TA_ORDINARY_DEFINE_OWN_PROPERTY] = TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY,
        [TA_ORDINARY_OWN_PROPERTY_KEYS] = TA_NATIVE_STATIC_REFLECT_OWNKEYS,
        [TA_ORDINARY_GET_PROTOTYPE_OF] = TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF,
        [TA_ORDINARY_SET_PROTOTYPE_OF] = TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF,
        [TA_ORDINARY_IS_EXTENSIBLE] = TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE,
        [TA_ORDINARY_PREVENT_EXTENSIONS] = TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS,
        [TA_ORDINARY_DELETE] = TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY,
        [TA_ORDINARY_SET] = TA_NATIVE_STATIC_REFLECT_SET,
    };
    ta_binary64 values[3];
    for (unsigned i = 3; i > 0; --i) values[i - 1] = ta_pop_slot(state);
    ta_binary64 operation = ta_pop_slot(state), object = values[0];
    /* builtins/object.ts asks only for an operation of the list, of an object that is not a Proxy
     * but for a private element's. */
    if (ta_tag_kind(operation.bits) != TA_NUMBER || !(operation.number >= 0 && operation.number < (double)(int)TA_ORDINARY_OPERATIONS) ||
        !ta_object_type(ta_tag_kind(object.bits)) || (ta_proxy_object(state, object) != NULL) != (operation.number == (double)TA_ORDINARY_PRIVATE_ADD))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t kind = (uint32_t)operation.number;
    if (kind == TA_ORDINARY_PRIVATE_ADD) {
        ta_map_pair element = {.value = values[2].bits};
        if (!ta_private_symbol(state, values[1])) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_private_key(state, values[1], &element.key) && ta_private_add(state, object, &element) &&
            ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    if (kind == TA_ORDINARY_GET || kind == TA_ORDINARY_HAS) {
        bool has = kind == TA_ORDINARY_HAS;
        uint32_t saved = state->hot.value_count;
        ta_accessor_call call = {0};
        if (!has && values[2].bits != object.bits) {
            /* A built-in getter read in place (__proto__, a RegExp flag) would read object, not the receiver. */
            ta_key key;
            uint64_t raw = ta_tag_prefix(TA_VOID);
            if (!ta_property_key(state, values[1], &key)) return false;
            if (ta_tag_kind(object.bits) == TA_RECORD && ta_chain_lookup(state, (ta_key_query){object, &key}, &raw) &&
                raw - ta_tag_prefix(0) < (uint64_t)TA_REGEX_FLAG_GETTER + TA_REGEX_FLAG_GETTERS)
                return ta_push_slot(state, object);
        }
        if (!ta_push_slot(state, has ? values[1] : object) || !ta_push_slot(state, has ? object : values[1]) ||
            !ta_property_access_plan(state, (ta_property_access_request){has ? TA_INTRINSIC_PROPERTY_HAS : TA_INTRINSIC_PROPERTY_READ, NULL}, &call))
            return false;
        if (call.target.bits) { /* A getter or a trap would run: the caller's internal methods do. */
            state->hot.value_count = saved;
            return ta_push_slot(state, object);
        }
        return !has || ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state) != 0));
    }
    if (kind == TA_ORDINARY_BUILTIN_TAG) return ta_builtin_tag_value(state, object);
    if (kind == TA_ORDINARY_TYPED_KEY) {
        const ta_record *record = ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(object)) : NULL;
        ta_key key;
        if (!record || !ta_typed_indices(record)) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        return ta_property_key(state, values[1], &key) && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_numeric_key(&key)));
    }
    if (kind == TA_ORDINARY_FIXED_OWN) {
        /* An ordinary record answers from its keys' flags; anything else makes its descriptor. */
        const ta_record *record = ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(object)) : NULL;
        ta_key key;
        ta_property_flags flags = {0};
        if (record && record->indices == TA_INDICES_NONE && ta_property_key(state, values[1], &key)) {
            ta_own_attributes found = ta_own_attributes_of(state, (ta_key_query){object, &key}, &flags);
            if (found == TA_PROPERTY_ABSENT || (found != TA_PROPERTY_INVALID && !flags.permanent))
                return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        } else if (record && state->hot.pending_error) return false;
        kind = TA_ORDINARY_GET_OWN_PROPERTY;
    }
    uint32_t native = natives[kind];
    if (!ta_invoke_native(state, &(ta_native_invocation){ta_pack_value(TA_VOID, 0), ta_pack_value(TA_NATIVE, native), {values, 3}}))
        return false;
    /* A descriptor has no prototype, so the built-in never reads a field another object holds. */
    ta_binary64 answer = state->hot.values[state->hot.value_count - 1];
    return native != TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR || ta_tag_kind(answer.bits) != TA_RECORD ||
        ta_change_parent(state, answer, ta_pack_value(TA_NULL, 0));
}

/* A call window of width values whose count is past it (d-call-overflow). */
typedef struct { ta_binary64 *frame; uint32_t width, count; } ta_overflow_frame;

/* The value stack covers the window up to end, so what is written there stays rooted. */
static void ta_cover_window(ta_tinyscript_executor *state, const ta_binary64 *end)
{
    uint32_t top = (uint32_t)(end - state->hot.values);
    if (top > state->hot.value_count) state->hot.value_count = top;
}

/* The arguments past a window's width, from the array its spread list left (ta_overflow_list) or a
 * dispatch handed its frame (a derived class's default constructor passes them on), written after
 * the window. */
static bool ta_overflow_window(ta_tinyscript_executor *state, const ta_overflow_frame *window)
{
    uint32_t extra = window->count - window->width, handle = state->session.call_overflow;
    const ta_array *array = handle ? ta_array_at(state, handle) : NULL;
    state->session.call_overflow = 0;
    if (!array || array->length != extra || array->count != extra || array->sparse)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if ((size_t)(window->frame - state->hot.values) + 2u + window->count > TA_VALUE_DEPTH)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < extra; ++i) window->frame[2 + window->width + i].bits = ta_array_slots(array)[i];
    ta_cover_window(state, window->frame + 2 + window->count);
    return true;
}

bool ta_iterator_call_getter(ta_tinyscript_executor *state, const ta_iterator *it, ta_index_getter getter)
{
    bool entry = it->mode == TA_ITER_ENTRIES;
    uint8_t mode = entry ? (getter.result ? TA_RETURN_ENTRY_ITERATION : TA_RETURN_ENTRY) :
        getter.result ? TA_RETURN_ITERATION : TA_RETURN_PLAIN;
    if (entry && !ta_push_slot(state, (ta_binary64){.number = getter.index})) return false;
    uint32_t frames = state->session.frame_count;
    ta_accessor_call call = {0};
    if (!ta_push_slot(state, (ta_binary64){.bits = getter.accessor}) ||
        !ta_get_plan(state, ta_pack_value(it->source, it->receiver), &call) || !ta_complete_access(state, &call)) return false;
    if (state->session.frame_count > frames) {
        ta_frame_top(state)->return_mode = mode;
        return true;
    }
    /* An accessor without a getter reads undefined, as its frame would have returned. */
    return mode == TA_RETURN_PLAIN || ta_trap_return(state, mode, ta_pop_slot(state));
}

/* An apply whose list is longer than the value stack can hold: the callee, its receiver, the list and
 * its length, and the frame's base. */
typedef struct { ta_binary64 receiver, callee, list; uint32_t length, base; bool truth_result; } ta_wide_apply;
enum { TA_WIDE_APPLY_RUN = 1024 }; /* Elements a native is given at a time. */

/* Whether a list too long for the value stack is still taken: an Array that holds an entry for each
 * index, so that its elements fit the heap already and a sparse { length: 1e9 } stays refused. */
static bool ta_apply_list_fits(const ta_tinyscript_executor *state, ta_binary64 list, uint64_t length)
{
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    return array && length <= UINT32_MAX && array->count >= length;
}

/* Whether apply gives a callee a long list in runs: a native whose arguments split into runs. */
static bool ta_applies_in_runs(ta_binary64 callee)
{
    uint32_t id = (uint32_t)callee.bits;
    return ta_tag_kind(callee.bits) == TA_NATIVE &&
        (id == TA_NATIVE_STATIC_STRING_FROMCHARCODE || id == TA_NATIVE_STATIC_STRING_FROMCODEPOINT ||
         id == TA_NATIVE_STATIC_MATH_MAX || id == TA_NATIVE_STATIC_MATH_MIN || id == TA_NATIVE_ARRAY_APPEND);
}

/* apply to a native that takes its arguments in runs (ta_applies_in_runs), read in order as
 * CreateListFromArrayLike reads them: fromCharCode and fromCodePoint join their runs' strings,
 * Math.max and Math.min fold each run's answer into the next run, and push answers its last run's
 * length. */
static bool ta_apply_wide_native(ta_tinyscript_executor *state, const ta_wide_apply *call)
{
    uint32_t id = (uint32_t)call->callee.bits;
    bool join = id == TA_NATIVE_STATIC_STRING_FROMCHARCODE || id == TA_NATIVE_STATIC_STRING_FROMCODEPOINT;
    bool fold = id == TA_NATIVE_STATIC_MATH_MAX || id == TA_NATIVE_STATIC_MATH_MIN;
    state->hot.value_count = call->base;
    uint32_t first = ta_stack_depth(state);
    ta_join_levels levels = {{0}};
    ta_binary64 answer = ta_pack_value(TA_VOID, 0);
    for (uint32_t start = 0; start < call->length; start += TA_WIDE_APPLY_RUN) {
        uint32_t run = call->length - start < TA_WIDE_APPLY_RUN ? call->length - start : TA_WIDE_APPLY_RUN, at = ta_stack_depth(state);
        if (fold && start && !ta_push_slot(state, answer)) return false;
        for (uint32_t i = 0; i < run; ++i) {
            uint64_t element;
            if (!ta_array_like_index(state, (ta_index_read){.receiver = call->list, .index = start + i}, &element) ||
                !ta_push_slot(state, (ta_binary64){.bits = element})) return false;
        }
        ta_native_arguments args = {state->hot.values + at, ta_stack_depth(state) - at};
        if (!ta_invoke_native(state, &(ta_native_invocation){call->receiver, call->callee, args})) return false;
        answer = ta_pop_slot(state);
        state->hot.value_count = at;
        if (join && (!ta_push(state, ta_unpack_scalar(answer)) || !ta_join_levels_settle(state, &levels, 1))) return false;
    }
    if (join && !ta_join_text_parts(state, first)) return false;
    if (!join && !ta_push_slot(state, answer)) return false;
    return !call->truth_result || ta_boolean_result(state);
}

/* The arguments past a guest callee's width, wanted onward, from a list too long for the value stack:
 * an array its prologue takes from call_overflow (d-call-overflow), every element read. */
static bool ta_wide_overflow(ta_tinyscript_executor *state, const ta_wide_apply *call, uint32_t wanted)
{
    if (!ta_array_from_arguments(state, (ta_native_arguments){NULL, 0}, false)) return false;
    ta_binary64 overflow = *ta_peek(state, 0);
    for (uint32_t index = wanted; index < call->length; ++index) {
        uint64_t element;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = call->list, .index = index}, &element) ||
            !ta_push_slot(state, overflow) || !ta_push(state, index - wanted) || !ta_push_slot(state, (ta_binary64){.bits = element}) ||
            !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    state->session.call_overflow = (uint32_t)ta_pop_slot(state).bits;
    return true;
}

/* The replay driver's operands (d-native-coercion-replay): the window array (the call's frame[0],
 * its callee and its arguments, then the journal's (object, primitive) pairs), the argument count,
 * whether the call constructs, the object to convert, how (its hint, plus TA_REPLAY_EXOTIC when its
 * @@toPrimitive is guest code), OrdinaryToPrimitive's attempt, and how many pairs the journal holds.
 * A getter's read (TA_REPLAY_GETTER) has the getter as its object and its receiver in the attempt's
 * slot, since it makes no attempts; a Proxy's get trap (TA_REPLAY_GETTER | TA_REPLAY_TRAP) has the
 * proxy as its object and the key there. */
enum { TA_REPLAY_WINDOW = 1, TA_REPLAY_COUNT, TA_REPLAY_CONSTRUCT, TA_REPLAY_OBJECT, TA_REPLAY_HOW, TA_REPLAY_ATTEMPT, TA_REPLAY_LOGGED };
enum { TA_REPLAY_EXOTIC = 4, TA_REPLAY_GETTER = 8, TA_REPLAY_TRAP = 16, TA_REPLAY_RECEIVER = TA_REPLAY_ATTEMPT };
typedef enum { TA_REPLAY_CONVERT, TA_REPLAY_EXOTIC_METHOD, TA_REPLAY_METHOD, TA_REPLAY_CONVERTED, TA_REPLAY_FINISHED, TA_REPLAY_GOT } ta_replay_step;

static uint32_t ta_replay_local(const ta_frame *driver, unsigned local)
{
    return (uint32_t)driver->locals[local].number;
}

static const ta_array *ta_replay_window(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_array_at(state, (uint32_t)driver->locals[TA_REPLAY_WINDOW].bits);
}

/* The window array: the call's frame (2 + count), the number of snapshots, the snapshots, then the
 * journal's pairs. A retry reads its snapshots and where the pairs start (ta_call_native). */
static bool ta_replay_resume(ta_tinyscript_executor *state, ta_replay *replay, uint32_t count)
{
    const ta_frame *driver = ta_frame_top(state);
    const ta_array *window = ta_replay_window(state, driver);
    if (window == NULL || window->count < 3u + count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t stored = (uint32_t)((ta_binary64){.bits = ta_array_slots(window)[2u + count]}).number;
    if (stored > TA_REPLAY_SNAPSHOTS || window->count < 3u + count + stored) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t i = 0; i < stored; ++i) replay->snapshots[i] = ((ta_binary64){.bits = ta_array_slots(window)[3u + count + i]}).number;
    replay->snapshot_count = replay->snapshot_stored = (uint8_t)stored;
    replay->journal = (uint32_t)driver->locals[TA_REPLAY_WINDOW].bits;
    replay->first = 3u + count + stored;
    replay->logged = ta_replay_local(driver, TA_REPLAY_LOGGED);
    return true;
}

bool ta_replay_invoke(ta_tinyscript_executor *state, const ta_replay_invocation *call, ta_binary64 *value)
{
    ta_replay *replay = state->replay;
    if (replay == NULL) return ta_unsupported(state, call->reason);
    if (replay->cursor < replay->logged) {
        const ta_array *journal = ta_array_at(state, replay->journal);
        uint32_t at = replay->first + 2u * replay->cursor++;
        if (journal == NULL || ta_array_slots(journal)[at] != call->callee.bits) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        value->bits = ta_array_slots(journal)[at + 1];
        return true;
    }
    if (replay->closed) return ta_unsupported(state, call->reason);
    replay->requested = replay->getter = true;
    replay->object = call->callee;
    replay->receiver = call->receiver;
    return ta_unsupported(state, call->reason);
}

bool ta_replay_journaling(const ta_tinyscript_executor *state)
{
    const ta_replay *replay = state->replay;
    return replay != NULL && (!replay->closed || replay->cursor < replay->logged);
}

bool ta_replay_logged(const ta_tinyscript_executor *state, ta_binary64 object)
{
    const ta_replay *replay = state->replay;
    if (replay == NULL || replay->cursor >= replay->logged) return false;
    const ta_array *journal = ta_array_at(state, replay->journal);
    return journal != NULL && ta_array_slots(journal)[replay->first + 2u * replay->cursor] == object.bits;
}

bool ta_replay_trap_get(ta_tinyscript_executor *state, const ta_trap_read *read, ta_binary64 *value)
{
    if (state->replay && state->replay->cursor >= state->replay->logged) state->replay->trap = true;
    return ta_replay_invoke(state, &(ta_replay_invocation){read->proxy, read->key, read->reason}, value) &&
        ta_proxy_get_checked(state, (ta_property_query){read->proxy, read->key}, value);
}

bool ta_replay_getter(ta_tinyscript_executor *state, const ta_getter_read *read, ta_binary64 *value)
{
    ta_accessor_descriptor pair;
    if (!ta_accessor_pair(state, read->raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *value = ta_pack_value(TA_VOID, 0);
    if (!ta_callable(pair.get)) return true;
    return ta_replay_invoke(state, &(ta_replay_invocation){pair.get, read->receiver, read->reason}, value);
}

/* Pushes the snapshot part of a window: their number, then each. */
static bool ta_replay_push_snapshots(ta_tinyscript_executor *state, const ta_replay *replay)
{
    if (!ta_push_slot(state, (ta_binary64){.number = replay->snapshot_count})) return false;
    for (uint32_t i = 0; i < replay->snapshot_count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.number = replay->snapshots[i]})) return false;
    return true;
}

bool ta_replay_slice(ta_tinyscript_executor *state, ta_typed_range range)
{
    if (state->replay == NULL) return false;
    state->replay->slice = range;
    state->replay->slice_requested = true;
    return true;
}

bool ta_replay_fill(ta_tinyscript_executor *state, const ta_typed_fill *fill)
{
    if (state->replay == NULL) return false;
    state->replay->fill = *fill;
    state->replay->fill.requested = true;
    return true;
}

void ta_replay_close(ta_tinyscript_executor *state)
{
    if (state->replay != NULL) state->replay->closed = true;
}

bool ta_replay_snapshot(ta_tinyscript_executor *state, double *value)
{
    ta_replay *replay = state->replay;
    if (replay == NULL) return true; /* Not restartable, or no conversion can unwind it. */
    if (replay->snapshot_cursor < replay->snapshot_count) {
        *value = replay->snapshots[replay->snapshot_cursor++];
        return true;
    }
    if (replay->snapshot_count == TA_REPLAY_SNAPSHOTS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    replay->snapshots[replay->snapshot_count++] = *value;
    replay->snapshot_cursor = replay->snapshot_count;
    return true;
}

/* A retry that read snapshots live: the window again with all of them, before the same pairs. */
static bool ta_replay_store_snapshots(ta_tinyscript_executor *state, ta_frame *driver, const ta_replay *replay)
{
    const ta_array *window = ta_replay_window(state, driver);
    uint32_t count = ta_replay_local(driver, TA_REPLAY_COUNT), base = state->hot.value_count;
    if (window == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t i = 0; i < 2u + count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_slots(window)[i]})) return false;
    if (!ta_replay_push_snapshots(state, replay)) return false;
    window = ta_replay_window(state, driver);
    for (uint32_t i = 3u + count + replay->snapshot_stored; i < window->count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_slots(window)[i]})) return false;
    if (!ta_array_from_arguments(state, (ta_native_arguments){state->hot.values + base, state->hot.value_count - base}, false)) return false;
    driver->locals[TA_REPLAY_WINDOW] = ta_pop_slot(state);
    state->hot.value_count = base;
    return true;
}

/* Calls the native again with its window and the journal, which grew by one pair. */
static bool ta_replay_call(ta_tinyscript_executor *state, ta_frame *driver)
{
    const ta_array *window = ta_replay_window(state, driver);
    uint32_t count = ta_replay_local(driver, TA_REPLAY_COUNT);
    bool construct = ta_replay_local(driver, TA_REPLAY_CONSTRUCT) != 0;
    if (window == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_driver_await(driver, TA_REPLAY_FINISHED);
    if (construct && !ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return false;
    for (uint32_t i = 0; i < 2u + count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_slots(window)[i]})) return false;
    return ta_push(state, count) && ta_call_native(state, (ta_native_frame){.width = count, .counted = true,
        .construct = construct, .has_receiver = construct, .replayed = true});
}

/* Logs the conversion's primitive as the journal's next pair, in a new window array, and calls again. */
static bool ta_replay_log(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 primitive)
{
    const ta_array *window = ta_replay_window(state, driver);
    if (window == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t used = window->count, base = state->hot.value_count;
    for (uint32_t i = 0; i < used; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_slots(window)[i]}))
            return false;
    if (!ta_push_slot(state, driver->locals[TA_REPLAY_OBJECT]) || !ta_push_slot(state, primitive) ||
        !ta_array_from_arguments(state, (ta_native_arguments){state->hot.values + base, used + 2u}, false)) return false;
    driver->locals[TA_REPLAY_WINDOW] = ta_pop_slot(state);
    driver->locals[TA_REPLAY_LOGGED] = (ta_binary64){.number = ta_replay_local(driver, TA_REPLAY_LOGGED) + 1.0};
    state->hot.value_count = base;
    return ta_replay_call(state, driver);
}

/* OrdinaryToPrimitive from the driver's attempt: each method in the hint's order, a getter's first. */
static bool ta_replay_ordinary(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 object = driver->locals[TA_REPLAY_OBJECT];
    unsigned hint = ta_replay_local(driver, TA_REPLAY_HOW) & ~(unsigned)TA_REPLAY_EXOTIC;
    bool text = hint == TA_HINT_STRING || hint == TA_HINT_TEXT;
    for (uint32_t attempt = ta_replay_local(driver, TA_REPLAY_ATTEMPT); attempt < 2; ++attempt) {
        driver->locals[TA_REPLAY_ATTEMPT] = (ta_binary64){.number = attempt};
        ta_key name = ta_native_key(text != (attempt != 0) ? TA_NATIVE_TOSTRING : TA_NATIVE_VALUEOF);
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (!ta_chain_lookup(state, (ta_key_query){object, &name}, &method)) continue;
        ta_binary64 callee = {.bits = method};
        uint32_t step = TA_REPLAY_CONVERTED;
        if (ta_tag_kind(method) == TA_ACCESSOR) {
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, method, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_callable(pair.get)) continue;
            callee = pair.get;
            step = TA_REPLAY_METHOD;
        } else if (!ta_callable(callee)) continue;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){callee, object, NULL, 0, step});
    }
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert object to primitive value");
}

/* Calls @@toPrimitive with the hint's name, or, when it is undefined or null, OrdinaryToPrimitive. */
static bool ta_replay_exotic(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 method)
{
    uint8_t kind = ta_tag_kind(method.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_replay_ordinary(state, driver);
    if (!ta_callable(method)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.toPrimitive is not a function");
    unsigned hint = ta_replay_local(driver, TA_REPLAY_HOW) & ~(unsigned)TA_REPLAY_EXOTIC;
    if (!ta_ascii_value(state, ta_text(hint == TA_HINT_DEFAULT ? "default" : hint == TA_HINT_NUMBER ? "number" : "string"))) return false;
    ta_binary64 name = ta_pop_slot(state);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, driver->locals[TA_REPLAY_OBJECT], &name, 1, TA_REPLAY_CONVERTED});
}

bool ta_replay_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 value = input->value;
    switch ((ta_replay_step)input->step) {
        case TA_REPLAY_CONVERT: {
            if (ta_replay_local(driver, TA_REPLAY_HOW) & TA_REPLAY_TRAP) {
                ta_binary64 proxy = driver->locals[TA_REPLAY_OBJECT], parts[3];
                /* A handler that is a Proxy reads its get trap by its own traps, and one without a get
                 * trap reads the target's property: either is proxyGetValue in bytecode. */
                bool handled = ta_proxy_handled_by_proxy(state, proxy);
                if (!handled && !ta_proxy_get_trap(state, proxy, parts)) return false;
                if (handled || !ta_callable(parts[2])) {
                    const ta_binary64 operands[] = {proxy, driver->locals[TA_REPLAY_RECEIVER], proxy};
                    ta_driver_await(driver, TA_REPLAY_GOT);
                    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_GET_VALUE, operands, 3, false, TA_RETURN_PLAIN});
                }
                ta_binary64 arguments[3] = {parts[0], driver->locals[TA_REPLAY_RECEIVER], driver->locals[TA_REPLAY_OBJECT]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){parts[2], parts[1], arguments, 3, TA_REPLAY_GOT});
            }
            if (ta_replay_local(driver, TA_REPLAY_HOW) & TA_REPLAY_GETTER)
                return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_REPLAY_OBJECT],
                    driver->locals[TA_REPLAY_RECEIVER], NULL, 0, TA_REPLAY_GOT});
            if (ta_proxy_object(state, driver->locals[TA_REPLAY_OBJECT])) {
                /* A Proxy's conversion reads its methods by its traps: all of it in bytecode
                 * (builtins/object.ts), whose primitive the journal logs. */
                unsigned hint = ta_replay_local(driver, TA_REPLAY_HOW) & ~(unsigned)TA_REPLAY_EXOTIC;
                if (!ta_ascii_value(state, ta_text(hint == TA_HINT_DEFAULT ? "default" : hint == TA_HINT_NUMBER ? "number" : "string")))
                    return false;
                const ta_binary64 operands[] = {driver->locals[TA_REPLAY_OBJECT], ta_pop_slot(state)};
                ta_driver_await(driver, TA_REPLAY_GOT);
                return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_P6R_TO_PRIMITIVE, operands, 2, false, TA_RETURN_PLAIN});
            }
            if (!(ta_replay_local(driver, TA_REPLAY_HOW) & TA_REPLAY_EXOTIC)) return ta_replay_ordinary(state, driver);
            ta_key special = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
            uint64_t method = ta_tag_prefix(TA_VOID);
            ta_chain_lookup(state, (ta_key_query){driver->locals[TA_REPLAY_OBJECT], &special}, &method);
            if (ta_tag_kind(method) != TA_ACCESSOR) return ta_replay_exotic(state, driver, (ta_binary64){.bits = method});
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, method, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_callable(pair.get)) return ta_replay_exotic(state, driver, ta_pack_value(TA_VOID, 0));
            return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, driver->locals[TA_REPLAY_OBJECT], NULL, 0, TA_REPLAY_EXOTIC_METHOD});
        }
        case TA_REPLAY_EXOTIC_METHOD: return ta_replay_exotic(state, driver, value);
        case TA_REPLAY_METHOD:
            if (ta_callable(value))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){value, driver->locals[TA_REPLAY_OBJECT], NULL, 0, TA_REPLAY_CONVERTED});
            driver->locals[TA_REPLAY_ATTEMPT] = (ta_binary64){.number = ta_replay_local(driver, TA_REPLAY_ATTEMPT) + 1.0};
            return ta_replay_ordinary(state, driver);
        case TA_REPLAY_CONVERTED:
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_replay_log(state, driver, value);
            if (ta_replay_local(driver, TA_REPLAY_HOW) & TA_REPLAY_EXOTIC)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.toPrimitive returned an object");
            driver->locals[TA_REPLAY_ATTEMPT] = (ta_binary64){.number = ta_replay_local(driver, TA_REPLAY_ATTEMPT) + 1.0};
            return ta_replay_ordinary(state, driver);
        case TA_REPLAY_FINISHED: return ta_driver_return(state, driver, value);
        case TA_REPLAY_GOT: return ta_replay_log(state, driver, value);
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A restartable native's call (window, its count, whether it constructs) that asked for a conversion
 * needing guest code: the replay driver converts it and calls again, a new driver for a first call,
 * the driver at the top for its own retry. */
typedef struct { const ta_replay *replay; const ta_binary64 *frame; uint32_t count, base; ta_native_frame shape; bool truth_result; } ta_replay_request;

static bool ta_replay_start(ta_tinyscript_executor *state, const ta_replay_request *request)
{
    const ta_replay *replay = request->replay;
    ta_binary64 how = {.number = replay->getter ? TA_REPLAY_GETTER | (replay->trap ? TA_REPLAY_TRAP : 0u) :
                                                  replay->hint | (replay->exotic ? TA_REPLAY_EXOTIC : 0u)};
    ta_binary64 attempt = replay->getter ? replay->receiver : (ta_binary64){.number = 0};
    if (request->shape.replayed) {
        ta_frame *driver = ta_frame_top(state);
        state->hot.value_count = driver->value_base;
        if (replay->snapshot_count != replay->snapshot_stored && !ta_replay_store_snapshots(state, driver, replay)) return false;
        driver->locals[TA_REPLAY_OBJECT] = replay->object;
        driver->locals[TA_REPLAY_HOW] = how;
        driver->locals[TA_REPLAY_ATTEMPT] = attempt;
        ta_driver_continue(driver, TA_REPLAY_CONVERT);
        return true;
    }
    /* The window stays on the stack, rooted, while its array is made above it. */
    state->hot.value_count = (uint32_t)(request->frame - state->hot.values) + 2u + request->count;
    if (!ta_replay_push_snapshots(state, replay) || !ta_push_slot(state, replay->object) || !ta_push_slot(state, attempt) ||
        !ta_array_from_arguments(state, (ta_native_arguments){request->frame, 3u + request->count + replay->snapshot_count}, false)) return false;
    ta_binary64 window = ta_pop_slot(state);
    attempt = ta_pop_slot(state);
    ta_binary64 object = ta_pop_slot(state);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_REPLAY_WINDOW - 1] = window, [TA_REPLAY_COUNT - 1] = {.number = request->count},
        [TA_REPLAY_CONSTRUCT - 1] = {.number = request->shape.construct}, [TA_REPLAY_OBJECT - 1] = object,
        [TA_REPLAY_HOW - 1] = how, [TA_REPLAY_ATTEMPT - 1] = attempt, [TA_REPLAY_LOGGED - 1] = {.number = 0},
    };
    state->hot.value_count = request->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_REPLAY, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_REPLAY_CONVERT);
    return true;
}

/* An array a collection is built from whose element, or a Map entry's 0 or 1, is a getter: guest
 * code, so the collection fills in bytecode (builtins/collections.ts). */
typedef struct { ta_binary64 source; bool map, guest; } ta_collection_source;

static bool ta_collection_getters(ta_tinyscript_executor *state, ta_collection_source *probe)
{
    probe->guest = false;
    if (!state->hot.has_guest_accessors || ta_tag_kind(probe->source.bits) != TA_ARRAY) return true;
    if (!ta_elements_getters(state, probe->source, &probe->guest)) return false;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(probe->source));
    for (uint32_t i = 0; probe->map && array && !probe->guest && i < array->length; ++i)
        if (!ta_elements_getters(state, (ta_binary64){.bits = ta_array_element(state, array, i)}, &probe->guest)) return false;
    return true;
}

static bool ta_call_window(ta_tinyscript_executor *state, ta_native_frame shape);
/* Whether reading a descriptor object's fields can meet an accessor: one on it or on its chain (a
 * Proxy, or another kind than a record, counts). The definition driver reads such a descriptor's
 * fields on a guest frame; the native reads any other and replays the conversions its definition
 * needs (an array's new length). */
static bool ta_descriptor_reads_accessors(ta_tinyscript_executor *state, ta_binary64 descriptor)
{
    for (ta_binary64 object = descriptor; ta_tag_kind(object.bits) != TA_NULL; object = ta_parent_ref(state, object)) {
        if (ta_tag_kind(object.bits) != TA_RECORD || ta_proxy_object(state, object)) return ta_object_type(ta_tag_kind(object.bits));
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(object));
        if (!record || record->has_own_accessors) return true;
    }
    return false;
}


/* The journal of Function.prototype.apply or Reflect.construct over an array-like list that is no
 * array, whose length and index getters are guest code (CreateListFromArrayLike,
 * d-native-coercion-replay): its window as the call laid it out (apply's: the function, apply,
 * thisArg, the list; Reflect.construct's: its receiver, the native, its arguments), which its reads
 * overwrite, and the window's argument count. */
typedef struct {
    ta_replay *journal;
    ta_binary64 *frame;
    ta_binary64 window[5];
    uint32_t count, base, running;
    bool again, truth_result;
} ta_apply_journal;

/* Closes the journal after apply's reads, which ok says succeeded. One that asked for a getter's
 * value restores the window, and the replay driver calls the getter and apply again. */
static bool ta_apply_close(ta_tinyscript_executor *state, ta_apply_journal *open, bool ok)
{
    ta_replay *journal = open->journal;
    if (journal == NULL) return ok;
    state->replay = open->journal = NULL;
    if (ok || !journal->requested || state->hot.status != TA_TINYSCRIPT_UNSUPPORTED || state->hot.pending_error) return ok;
    state->hot.status = open->running;
    for (uint32_t i = 0; i < 2 + open->count; ++i) open->frame[i] = open->window[i];
    return ta_replay_start(state, &(ta_replay_request){journal, open->frame, open->count, open->base,
        {.width = open->count, .counted = true, .replayed = open->again}, open->truth_result});
}

/* A built-in constructed with a new.target of another guest realm whose prototype property is no
 * object takes its default prototype from that realm (GetPrototypeFromConstructor, ECMA-262 10.1.14
 * step 4): it runs there, under a realm native's bridge (ta_call_native finishes it). A prototype
 * that is an accessor stays the native's to read. */
static bool ta_realm_prototype_bridge(ta_tinyscript_executor *state, ta_binary64 new_target, uint32_t base)
{
    uint32_t realm = ta_function_realm(state, new_target);
    if (realm == state->session.guest_realm) return true;
    ta_binary64 record = new_target;
    for (const ta_object *proxy; (proxy = ta_proxy_object(state, record)) != NULL; record = proxy->value.proxy.target) {
        bool untrapped; /* With no get trap, the target's property is read: a data property alike. */
        if (!ta_proxy_untrapped_get(state, record, &untrapped)) return false;
        if (!untrapped) return true; /* The native's read runs the trap (ta_constructor_prototype). */
    }
    if (!ta_function_properties(state, &record)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    uint64_t prototype = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, (ta_record_key){ta_record_at(state, ta_unpack_scalar(record)), &key}, &prototype);
    if (ta_object_type(ta_tag_kind(prototype)) || ta_tag_kind(prototype) == TA_ACCESSOR) return true;
    if (!ta_linked_bridge(state, base, false)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_frame_top(state)->locals[1] = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT); /* A realm native's bridge. */
    return ta_guest_realm_switch(state, realm);
}

/* Whether the top frame is a bridge a guest realm's built-in pushed (ta_call_window): its callee is
 * the native, where any other bridge's is a box or undefined. */
static bool ta_realm_native_bridge(ta_tinyscript_executor *state, uint32_t below)
{
    if (state->session.frame_count <= below) return false;
    const ta_frame *top = ta_frame_top(state);
    return top->function->continuation == TA_CONTINUATION_BRIDGE && ta_tag_kind(top->locals[1].bits) == TA_NATIVE;
}

typedef struct { ta_native_invocation call; uint32_t base; bool truth_result; } ta_proxy_proto_call;

bool ta_chain_has_proxy(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (!state->hot.has_proxies) return false;
    while (ta_object_type(ta_tag_kind(value.bits))) {
        if (ta_proxy_object(state, value)) return true;
        value = ta_parent_ref(state, value);
    }
    return false;
}

/* Error.prototype.stack's setter on a Proxy or an own accessor: SetterThatIgnoresPrototypeProperties
 * in builtins/object.ts. */
static bool ta_error_stack_set(ta_tinyscript_executor *state, const ta_proxy_proto_call *req, bool *handled)
{
    *handled = false;
    ta_native_invocation call = req->call;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), receiver = call.receiver;
    ta_binary64 a0 = call.args.count ? call.args.values[0] : undef;
    if (!ta_object_type(ta_tag_kind(receiver.bits)) || ta_tag_kind(a0.bits) != TA_STRING) return true;
    bool own_accessor = false;
    if (!ta_proxy_object(state, receiver) && ta_tag_kind(receiver.bits) == TA_RECORD) {
        ta_key stack;
        uint64_t raw;
        if (!ta_ascii_value(state, ta_text("stack")) || !ta_property_key(state, ta_pop_slot(state), &stack)) return false;
        const ta_record *rec = ta_record_at(state, ta_unpack_scalar(receiver));
        own_accessor = rec && ta_record_own(rec, &stack, &raw) && ta_tag_kind(raw) == TA_ACCESSOR;
    }
    if (!ta_proxy_object(state, receiver) && !own_accessor) return true;
    if (!ta_ensure_error_prototype(state, TA_ERROR_ERROR)) return false;
    if (ta_tag_kind(receiver.bits) == TA_RECORD &&
        ta_unpack_scalar(receiver) == (double)ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot set Error.prototype.stack on Error.prototype");
    if (!ta_ascii_value(state, ta_text("stack"))) return false;
    const ta_binary64 arguments[] = {receiver, ta_pop_slot(state), a0};
    *handled = true;
    state->hot.value_count = req->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_OBJ_SET_IGNORING_PROTOTYPE, arguments, 3, req->truth_result, TA_RETURN_PLAIN});
}

/* %IteratorPrototype%'s constructor and @@toStringTag setters given a Proxy: SetterThatIgnoresPrototypeProperties
 * in builtins/object.ts, its traps called from that frame (builtins/iterator.ts, iterSetIgnoring). */
static bool ta_iterator_ignoring_set(ta_tinyscript_executor *state, const ta_proxy_proto_call *req, bool *handled)
{
    ta_native_invocation call = req->call;
    *handled = ta_proxy_object(state, call.receiver) != NULL;
    if (!*handled) return true;
    const ta_binary64 arguments[] = {call.receiver,
        ta_pack_value(TA_BOOLEAN, (uint32_t)call.method.bits == TA_NATIVE_SET_ITERATOR_CONSTRUCTOR),
        call.args.count ? call.args.values[0] : ta_pack_value(TA_VOID, 0)};
    state->hot.value_count = req->base;
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ITER_SET_IGNORING, arguments, 3, req->truth_result, TA_RETURN_PLAIN});
}

bool ta_call_native(ta_tinyscript_executor *state, ta_native_frame shape)
{
    uint32_t frames = state->session.frame_count;
    if (!ta_call_window(state, shape)) return false;
    /* A realm's built-in that answered at once: its bridges come off, and the caller's realm is
     * current again. One that started a frame leaves them, for that frame's return or throw. */
    while (__builtin_expect(ta_realm_native_bridge(state, frames), 0)) {
        uint32_t realm = ta_frame_top(state)->guest_realm;
        ta_pop_frame(state);
        if (!ta_guest_realm_switch(state, realm)) return false;
    }
    return true;
}

/* Whether one of of's items is an object, whose ToNumber or ToBigInt can be guest code. */
static bool ta_typed_of_converts(const ta_binary64 *items, uint32_t count)
{
    for (uint32_t index = 0; index < count; ++index)
        if (ta_object_type(ta_tag_kind(items[index].bits))) return true;
    return false;
}

/* The natives ta_call_window routes before ta_invoke_native when called (not constructed): the ids
 * its tests name, by their order there. A route added there names its id here too, or the table it
 * reads in ta_load_native_routes. */
static const uint16_t ta_window_routes[] = {
    TA_NATIVE_STATIC_JSON_STRINGIFY,
    TA_NATIVE_PROTO_REGEXP_SEARCH, TA_NATIVE_PROTO_REGEXP_MATCH, TA_NATIVE_PROTO_REGEXP_SPLIT,
    TA_NATIVE_PROTO_REGEXP_MATCHALL, TA_NATIVE_PROTO_REGEXP_REPLACE, TA_NATIVE_GET_REGEXP_FLAGS,
    TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT, TA_NATIVE_PROTO_STRING_MATCH, TA_NATIVE_PROTO_STRING_MATCHALL,
    TA_NATIVE_PROTO_STRING_SEARCH, TA_NATIVE_PROTO_REGEXP_TOSTRING, TA_NATIVE_GLOBAL_REGEXP,
    TA_NATIVE_PROTO_STRING_REPLACE, TA_NATIVE_PROTO_STRING_REPLACEALL,
    TA_NATIVE_STATIC_JSON_PARSE, TA_NATIVE_STATIC_TYPEDARRAY_OF, TA_NATIVE_STATIC_TYPEDARRAY_FROM,
    TA_NATIVE_PROTO_TYPEDARRAY_SORT, TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED,
    TA_NATIVE_PROTO_ARRAY_SORT, TA_NATIVE_PROTO_ARRAY_TOSORTED, TA_NATIVE_PROTO_TYPEDARRAY_SLICE,
    TA_NATIVE_PROTO_ITERATOR_JOIN, TA_NATIVE_PROTO_ITERATOR_INCLUDES, TA_NATIVE_PROTO_ITERATOR_CHUNKS,
    TA_NATIVE_PROTO_ITERATOR_WINDOWS, TA_NATIVE_STATIC_ITERATOR_ZIP, TA_NATIVE_STATIC_ITERATOR_ZIPKEYED,
    TA_NATIVE_PROTO_ARRAY_SLICE, TA_NATIVE_PROTO_ARRAY_SPLICE, TA_NATIVE_PROTO_ARRAY_CONCAT, TA_NATIVE_PROTO_ARRAY_FLAT,
    TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY, TA_NATIVE_PROTO_ARRAYBUFFER_SLICE, TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE,
    TA_NATIVE_STATIC_ARRAY_FROMASYNC, TA_NATIVE_PROTO_ITERATOR_DISPOSE, TA_NATIVE_ASYNC_ITERATOR_ASYNC_DISPOSE,
    TA_NATIVE_STATIC_MATH_SUMPRECISE, TA_NATIVE_STATIC_ARRAY_FROM, TA_NATIVE_STATIC_ARRAY_OF,
    TA_NATIVE_STATIC_OBJECT_GROUPBY, TA_NATIVE_STATIC_MAP_GROUPBY,
    TA_NATIVE_PROTO_URLSEARCHPARAMS_FOREACH, TA_NATIVE_PROTO_HEADERS_FOREACH,
    TA_NATIVE_PROTO_DISPOSABLESTACK_USE, TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE,
    TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_USE, TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DISPOSEASYNC,
    TA_NATIVE_PROTO_SHADOWREALM_EVALUATE, TA_NATIVE_PROTO_SHADOWREALM_IMPORTVALUE, TA_NATIVE_WRAPPED_FUNCTION_CALL,
    TA_NATIVE_PROTO_EVENTTARGET_DISPATCHEVENT, TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT,
    TA_NATIVE_PROTO_MAP_GETORINSERTCOMPUTED, TA_NATIVE_WEAK_MAP_GET_OR_INSERT_COMPUTED,
    TA_NATIVE_PROTO_MAP_FOREACH, TA_NATIVE_PROTO_SET_FOREACH, TA_NATIVE_PROTO_ARRAY_FLATMAP,
    TA_NATIVE_STATIC_OBJECT_KEYS, TA_NATIVE_PROTO_OBJECT_TOLOCALESTRING, TA_NATIVE_ARRAY_ITERATOR_NEXT,
    TA_NATIVE_PROTO_ARRAY_REVERSE, TA_NATIVE_ARRAY_TO_REVERSED, TA_NATIVE_ARRAY_WITH, TA_NATIVE_PROTO_ARRAY_TOSPLICED,
    TA_NATIVE_PROTO_ARRAY_COPYWITHIN, TA_NATIVE_PROTO_ARRAY_FILL, TA_NATIVE_PROTO_ARRAY_UNSHIFT, TA_NATIVE_PROTO_ARRAY_SHIFT,
    TA_NATIVE_ARRAY_APPEND, TA_NATIVE_ARRAY_INCLUDES, TA_NATIVE_ARRAY_INDEX_OF, TA_NATIVE_ARRAY_LAST_INDEX_OF,
    TA_NATIVE_PROTO_ARRAY_JOIN, TA_NATIVE_PROTO_ARRAY_TOSTRING, TA_NATIVE_ARRAY_AT,
};

/* Where ta_call_window sends a called native (hot.native_entries): ta_invoke_native at once, its one
 * route's test, or every test in order (CHAIN). A native sent to one test goes to ta_invoke_native
 * after it, so no later test may name it. */
enum {
    TA_ENTRY_INVOKE = 0,
    TA_ENTRY_CHAIN,
    TA_ENTRY_VISITOR,
    TA_ENTRY_REGEXP,
    TA_ENTRY_REPLACE,
    TA_ENTRY_ELEMENTS,
    TA_ENTRY_ELEMENTS_VISITOR, /* The element driver's test, then the visitors' (indexOf, lastIndexOf). */
    TA_ENTRY_REGEXP_VISITOR, /* The RegExp protocol's test, the replace driver's, then the visitors'. */
    TA_ENTRY_REPLACE_VISITOR, /* The replace driver's test, then the visitors'. */
    /* Routed by its owner's table, not named by a test: a generator's, a promise's or an async
     * iterator's native goes to the last test, which resumes or starts its driver (no earlier test
     * routes one by its owner); any other walks every test. */
    TA_ENTRY_TABLED
};

/* The natives each one-test entry sends there: those its test names and no other test does
 * (RegExp.prototype[Symbol.replace] meets the replace test too, so it walks them all). */
static const uint16_t ta_regexp_entries[] = {
    TA_NATIVE_PROTO_REGEXP_SEARCH, TA_NATIVE_PROTO_REGEXP_MATCH, TA_NATIVE_PROTO_REGEXP_SPLIT,
    TA_NATIVE_PROTO_REGEXP_MATCHALL, TA_NATIVE_GET_REGEXP_FLAGS, TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT,
    TA_NATIVE_PROTO_STRING_MATCH, TA_NATIVE_PROTO_STRING_MATCHALL, TA_NATIVE_PROTO_STRING_SEARCH,
    TA_NATIVE_PROTO_REGEXP_TOSTRING, TA_NATIVE_PROTO_REGEXP_TEST,
};
static const uint16_t ta_replace_entries[] = {TA_NATIVE_PROTO_STRING_REPLACE, TA_NATIVE_PROTO_STRING_REPLACEALL};
static const uint16_t ta_elements_entries[] = {
    TA_NATIVE_PROTO_ARRAY_REVERSE, TA_NATIVE_ARRAY_TO_REVERSED, TA_NATIVE_ARRAY_WITH, TA_NATIVE_PROTO_ARRAY_TOSPLICED,
    TA_NATIVE_PROTO_ARRAY_COPYWITHIN, TA_NATIVE_PROTO_ARRAY_FILL, TA_NATIVE_PROTO_ARRAY_UNSHIFT, TA_NATIVE_PROTO_ARRAY_SHIFT,
    TA_NATIVE_ARRAY_APPEND, TA_NATIVE_ARRAY_INCLUDES, TA_NATIVE_ARRAY_INDEX_OF, TA_NATIVE_ARRAY_LAST_INDEX_OF,
    TA_NATIVE_PROTO_ARRAY_JOIN, TA_NATIVE_PROTO_ARRAY_TOSTRING, TA_NATIVE_ARRAY_POP,
};

/* A native the tests after the visitors' route by a table (the typed array callback modes, the
 * owners whose natives start on a driver) rather than by its id. */
static inline bool ta_tabled_route(unsigned id)
{
    int owner = ta_native_methods[id].owner;
    return (owner == ta_native_methods[TA_NATIVE_PROTO_TYPEDARRAY_FOREACH].owner && ta_visit_typed_mode(id)) || /* %TypedArray%.prototype's callback modes. */
        (owner >= TA_GENERATOR && owner <= TA_ASYNCITERATOR) || owner == TA_ITERATOR ||
        (id >= TA_NATIVE_PROTO_ITERATOR_MAP && id <= TA_NATIVE_ITERATOR_WRAP_RETURN) ||
        (id >= TA_NATIVE_PROTO_SET_UNION && id <= TA_NATIVE_PROTO_SET_ISDISJOINTFROM);
}

/* An id's entry before the named groups: its visitor's test, the tests for a tabled route, or none. */
static inline unsigned ta_base_entry(unsigned id)
{
    if (id >= TA_NATIVE_COUNT) return TA_ENTRY_INVOKE;
    return ta_visitor_modes[id] ? TA_ENTRY_VISITOR : ta_tabled_route(id) ? TA_ENTRY_TABLED : TA_ENTRY_INVOKE;
}

static void ta_set_entry(uint8_t *entries, unsigned id, unsigned entry)
{
    unsigned shift = (id & 1u) * 4u;
    entries[id >> 1] = (uint8_t)((entries[id >> 1] & ~(15u << shift)) | (entry << shift));
}

typedef struct { const uint16_t *ids; size_t count; unsigned entry; } ta_entry_group;

/* hot.native_entries, by the ids ta_call_window's tests name and the tables they read. */
void ta_load_native_routes(ta_tinyscript_executor *state)
{
    uint8_t *entries = state->hot.native_entries;
    for (unsigned id = 0; id < TA_NATIVE_COUNT; id += 2) /* Two ids a byte, written once. */
        entries[id >> 1] = (uint8_t)(ta_base_entry(id) | ta_base_entry(id + 1) << 4);
    /* A named id walks every test, a visitor's too (the visitors' test comes after its own). */
    for (size_t i = 0; i < sizeof ta_window_routes / sizeof ta_window_routes[0]; ++i)
        ta_set_entry(entries, ta_window_routes[i], TA_ENTRY_CHAIN);
    const ta_entry_group groups[] = {
        {ta_regexp_entries, sizeof ta_regexp_entries / sizeof ta_regexp_entries[0], TA_ENTRY_REGEXP},
        {ta_replace_entries, sizeof ta_replace_entries / sizeof ta_replace_entries[0], TA_ENTRY_REPLACE},
        {ta_elements_entries, sizeof ta_elements_entries / sizeof ta_elements_entries[0], TA_ENTRY_ELEMENTS},
    };
    for (size_t g = 0; g < sizeof groups / sizeof groups[0]; ++g)
        for (size_t i = 0; i < groups[g].count; ++i) { /* Only when no table routes it later. */
            unsigned id = groups[g].ids[i];
            if (ta_tabled_route(id)) continue;
            if (!ta_visitor_modes[id]) ta_set_entry(entries, id, groups[g].entry);
            /* No test between the element driver's and the visitors' names an id, and none between
             * the RegExp protocol's and the visitors' but the replace driver's. */
            else ta_set_entry(entries, id, groups[g].entry == TA_ENTRY_ELEMENTS ? TA_ENTRY_ELEMENTS_VISITOR :
                groups[g].entry == TA_ENTRY_REGEXP ? TA_ENTRY_REGEXP_VISITOR : TA_ENTRY_REPLACE_VISITOR);
        }
    /* RegExp.prototype[Symbol.replace], which both tests name. */
    if (ta_visitor_modes[TA_NATIVE_PROTO_REGEXP_REPLACE] && !ta_tabled_route(TA_NATIVE_PROTO_REGEXP_REPLACE))
        ta_set_entry(entries, TA_NATIVE_PROTO_REGEXP_REPLACE, TA_ENTRY_REGEXP_VISITOR);
    /* The answers natives and constructions remember start empty with the executor. */
    ta_zero(state->hot.function_prototypes, sizeof state->hot.function_prototypes);
    ta_zero(state->hot.site_reads, sizeof state->hot.site_reads);
    state->hot.descriptor_root.root = 0;
    state->hot.regexp_match_epoch = 0;
    state->hot.collection_plain[0] = state->hot.collection_plain[1] = 0;
}

/* push on an array that ta_call_window's routes would send to ta_array_mutate's plain arm: dense,
 * extensible, a writable length, no accessor of its own or on its chain, and no read-only index in
 * the session. Its new length in *out. */
static __attribute__((always_inline)) bool ta_quick_push(ta_tinyscript_executor *state, const ta_native_invocation *call, ta_binary64 *out)
{
    if (ta_tag_kind(call->receiver.bits) != TA_ARRAY || state->hot.has_read_only_index) return false;
    uint32_t ref = (uint32_t)call->receiver.bits;
    if (ref - 1u >= state->hot.object_count) return false; /* The image's arrays are copied first: the general call. */
    const ta_object *object = state->hot.objects - ref;
    if (object->kind != TA_OBJECT_ARRAY) return false;
    ta_array *array = object->value.array;
    if (array->sparse || array->nonextensible || array->length_read_only || array->has_own_accessors ||
        array->length != array->count || (uint64_t)array->length + call->args.count >= UINT32_MAX) return false;
    bool plain = !state->hot.has_guest_accessors;
    if (!plain && !ta_array_chain_plain(state, call->receiver, &plain)) return false;
    if (!plain) return false;
    uint32_t count = call->args.count;
    if ((uint64_t)array->length + count > array->capacity) {
        ta_arena *arena = &state->hot.managed;
        uint64_t capacity = array->capacity ? array->capacity : 4u;
        while (capacity < (uint64_t)array->length + count) capacity *= 2u;
        if (capacity > UINT32_MAX / 2 || capacity > ta_arena_room(arena) / sizeof *array->values) return false;
        uint64_t *values = ta_allocate(arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t));
        if (values == NULL) return false;
        if (array->count) ta_copy(values, array->values, (size_t)array->count * sizeof *values);
        array->values = values;
        array->capacity = (uint32_t)capacity;
    }
    for (uint32_t i = 0; i < count; ++i) array->values[array->length + i] = call->args.values[i].bits;
    array->count = array->length += count;
    *out = ta_pack_value(TA_NUMBER, (double)array->length);
    return true;
}

/* hasOwnProperty or Object.hasOwn of a record or an array that is no Proxy and a key whose
 * ToPropertyKey runs no guest code: the order of ToPropertyKey and ToObject cannot be seen. */
static bool ta_quick_own(ta_tinyscript_executor *state, ta_property_query query, ta_binary64 *out)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits), key = ta_tag_kind(query.name.bits);
    if ((kind != TA_RECORD && kind != TA_ARRAY) || (key != TA_STRING && key != TA_NUMBER && key != TA_SYMBOL) ||
        (state->hot.has_proxies && ta_proxy_object(state, query.receiver))) return false;
    if (!ta_own_test(state, TA_NATIVE_HASOWNPROPERTY, query)) return false;
    *out = ta_pack_value(TA_BOOLEAN, ta_pop(state) != 0);
    return true;
}

/* A called native whose answer runs no guest code and throws nothing, answered before the window's
 * routes and forwards (ta_call_window), with the callee already the original native: the call's
 * receiver, native and arguments in call, its result in *out. False, with nothing
 * observable changed, when the general call must answer; then an error pending (out of memory) is
 * the caller's to report. The WebAssembly runtime asks it too, before a native's window
 * (ta_host_native); ta_call_window keeps it in line. */
__attribute__((always_inline)) bool ta_native_quick(ta_tinyscript_executor *state, const ta_native_invocation *call, ta_binary64 *out)
{
    uint32_t id = (uint32_t)call->method.bits, count = call->args.count;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->receiver;
    ta_binary64 first = count ? call->args.values[0] : undefined, second = count > 1 ? call->args.values[1] : undefined;
    switch (id) {
        case TA_NATIVE_ARRAY_APPEND: return ta_quick_push(state, call, out);
        case TA_NATIVE_PROTO_FUNCTION_CALL: /* hasOwnProperty.call(o, k): o its receiver, k its argument. */
            return receiver.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_HASOWNPROPERTY).bits && ta_quick_own(state, (ta_property_query){first, second}, out);
        case TA_NATIVE_HASOWNPROPERTY: return ta_quick_own(state, (ta_property_query){receiver, first}, out);
        case TA_NATIVE_STATIC_OBJECT_HASOWN: return ta_quick_own(state, (ta_property_query){first, second}, out);
        case TA_NATIVE_MAP_CLEAR: case TA_NATIVE_SET_CLEAR: case TA_NATIVE_PROTO_MAP_FOREACH: case TA_NATIVE_PROTO_SET_FOREACH: {
            /* Of an empty collection: nothing to delete or visit, once forEach's callback is callable. */
            uint8_t owner = id == TA_NATIVE_MAP_CLEAR || id == TA_NATIVE_PROTO_MAP_FOREACH ? TA_MAP : TA_SET;
            bool visits = id == TA_NATIVE_PROTO_MAP_FOREACH || id == TA_NATIVE_PROTO_SET_FOREACH;
            if (ta_tag_kind(receiver.bits) != owner || (visits && !ta_callable(first))) return false;
            const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(receiver), owner);
            if (!table || table->size != 0) return false;
            *out = undefined;
            return true;
        }
        case TA_NATIVE_STATIC_MATH_CLZ32:
            if (ta_tag_kind(first.bits) != TA_NUMBER) return false;
            *out = ta_pack_value(TA_NUMBER, (double)ta_integer_count(TA_OP_I32_CLZ, ta_number_word(first.number)));
            return true;
        case TA_NATIVE_STATIC_ARRAY_ISARRAY: {
            uint8_t kind = ta_tag_kind(first.bits);
            if (kind == TA_ARRAY) { *out = ta_pack_value(TA_BOOLEAN, 1); return true; }
            /* A Proxy answers for its target (IsArray, 7.2.2): the general call. */
            if (ta_object_type(kind) && (kind != TA_RECORD || (state->hot.has_proxies && ta_proxy_object(state, first)))) return false;
            *out = ta_pack_value(TA_BOOLEAN, 0);
            return true;
        }
        case TA_NATIVE_PROTO_REGEXP_EXEC: {
            if (ta_tag_kind(receiver.bits) != TA_RECORD || ta_tag_kind(first.bits) != TA_STRING ||
                state->hot.managed.capacity - state->hot.managed.used < state->session.collect_below ||
                state->hot.value_count >= TA_VALUE_DEPTH) return false;
            ta_bc_binary_op op = {.left = receiver, .right = first};
            if (!ta_bc_regexp_exec(state, &op, TA_REGEXP_EXEC_ARRAY)) return false;
            *out = op.result;
            return true;
        }
        default:
            if (id >= TA_NATIVE_SET_ADD && id <= TA_NATIVE_WEAK_SET_DELETE)
                return ta_bc_collection_call(state, &(ta_method_call){id, receiver, first, second}, out);
            if (id >= TA_NATIVE_STRING_CHAR_CODE_AT && id <= TA_NATIVE_STRING_TO_WELL_FORMED && count <= 2 &&
                ta_tag_kind(receiver.bits) == TA_STRING)
                return ta_bc_text_method(state, &(ta_method_call){id, receiver, first, second}, out);
            return false;
    }
}

static bool ta_call_window(ta_tinyscript_executor *state, ta_native_frame shape)
{
    uint32_t width = shape.width;
    bool counted = shape.counted, construct = shape.construct, has_receiver = shape.has_receiver;
    uint32_t count = counted ? (uint32_t)(int32_t)ta_pop(state) : width;
    uint32_t base = state->hot.value_count - width - 2;
    ta_binary64 *frame = state->hot.values + base;
    /* The arguments past the width follow the window on the value stack, so every path below reads
     * them as one list (d-call-overflow); room is how many the window can grow to. */
    uint32_t room = TA_VALUE_DEPTH - base - 2;
    if (count > width && !ta_overflow_window(state, &(ta_overflow_frame){frame, width, count})) return false;
    if (!construct && !has_receiver && !shape.replayed && ta_tag_kind(frame[1].bits) == TA_NATIVE && state->session.guest_realm == 0) {
        uint32_t running = state->hot.status;
        ta_binary64 quick;
        if (ta_native_quick(state, &(ta_native_invocation){frame[0], frame[1], {frame + 2, count}}, &quick)) {
            state->hot.value_count = base;
            return ta_push_slot(state, quick);
        }
        if (state->hot.status != running || state->hot.pending_error) return false;
    }
    ta_binary64 receiver = has_receiver ? state->hot.values[--base] : ta_pack_value(TA_VOID, 0);
    /* Forward native call/apply in their operand window. Only the eventual
     * guest target gets a WASM frame, preserving ordinary effects and throws. */
    unsigned forwards = 0, journaled = 1; /* journaled: the forward whose apply list may replay its getters. */
    bool truth_result = false;
    uint8_t trap_mode = TA_TRAP_NONE; /* A Proxy's construct trap, called: its frame checks the result. */
    ta_wide_apply long_list = {0}; /* An apply's list too long for the value stack, to a guest function. */
    bool constructed = false; /* Reflect.construct called through a value: its receiver saved below the window. */
    if (__builtin_expect(shape.held && state->session.guest_realm != 0, 0) && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        /* A guest realm holds its own built-ins as function objects: a bare native it holds is the
         * program realm's, whose [[Call]] and [[Construct]] run in that realm (ECMA-262 10.3.1, 10.3.2),
         * under a bridge that gives the caller's back, as a realm native's does (ta_call_native). */
        if (!ta_linked_bridge(state, base, false)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_frame_top(state)->locals[1] = frame[1]; /* A realm native's bridge (ta_realm_native_bridge). */
        if (!ta_guest_realm_switch(state, 0)) return false;
    }
    for (;;) {
        const ta_bound_function *bound = ta_bound_at(state, frame[1]);
        if (bound && __builtin_expect(ta_realm_native(bound) != 0, 0)) {
            /* A guest realm's built-in keeps its receiver and new.target, and its native runs in that
             * realm under a bridge that gives the caller's back (ta_call_native finishes it). */
            uint32_t realm = ta_realm_native(bound);
            /* new.target the callee is the native there; a receiver stays the realm's function
             * object, so a getter that answers its this (Array[Symbol.species]) keeps the realm's. */
            if (construct && frame[0].bits == frame[1].bits) frame[0] = bound->target;
            frame[1] = bound->target;
            if (realm != state->session.guest_realm) {
                if (++forwards > TA_FRAME_INLINE || !ta_linked_bridge(state, base, false)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                ta_frame_top(state)->locals[1] = frame[1]; /* A realm native's bridge (ta_realm_native_bridge). */
                if (!ta_guest_realm_switch(state, realm)) return false;
            }
            continue;
        }
        if (bound) {
            if (bound->count > room - count) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            for (uint32_t i = count; i; --i) frame[1 + bound->count + i] = frame[1 + i];
            for (uint32_t i = 0; i < bound->count; ++i) frame[2 + i] = bound->arguments[i];
            count += bound->count;
            ta_cover_window(state, frame + 2 + count);
            if (!construct) frame[0] = bound->receiver;
            else if (frame[0].bits == frame[1].bits) frame[0] = bound->target;
            frame[1] = bound->target;
            continue;
        }
        const ta_object *proxy = ta_proxy_object(state, frame[1]);
        if (proxy) { /* A callable Proxy's [[Call]] and [[Construct]] (10.5.12, 10.5.13): a trap, or its target. */
            if (++forwards > TA_FRAME_INLINE) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            bool started = false;
            if (!ta_proxy_call(state, &(ta_proxy_call_frame){frame, &count, &construct, &trap_mode, &receiver, base, truth_result, constructed ? NULL : &started})) return false;
            if (started) return true;
            if (constructed && trap_mode != TA_TRAP_NONE)
                return ta_unsupported(state, "Reflect.construct called through a value on a Proxy with a construct trap");
            continue;
        }
        /* A dynamic function compiles in its constructor's realm and reads its prototype after (ta_dynamic_function). */
        if (construct && __builtin_expect(state->linked != NULL, 0) && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
            frame[0].bits != frame[1].bits && !ta_dynamic_kind((uint32_t)frame[1].bits) &&
            !ta_realm_prototype_bridge(state, frame[0], base)) return false;
        if (construct || ta_tag_kind(frame[1].bits) != TA_NATIVE) break;
        uint32_t method = (uint32_t)frame[1].bits;
        if (method == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE && (bound = ta_bound_at(state, frame[0])) != NULL && !ta_realm_native(bound)) {
            /* OrdinaryHasInstance on a bound function invokes its target's
             * full instanceof protocol, including an overridden guest hook. */
            if (++forwards > TA_FRAME_INLINE) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            frame[0] = bound->target;
            if (!ta_push_slot(state, frame[0]) || !ta_instance_method(state)) return false;
            ta_binary64 hook = state->hot.values[--state->hot.value_count];
            if (ta_tag_kind(hook.bits) == TA_VOID) break;
            if (!ta_callable(hook)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Instance hook must be callable");
            if (!room) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (!count) frame[2] = ta_pack_value(TA_VOID, 0);
            frame[1] = hook;
            count = 1;
            ta_cover_window(state, frame + 3);
            truth_result = true;
            continue;
        }
        if (method == TA_NATIVE_STATIC_REFLECT_CONSTRUCT) {
            /* Reflect.construct(target, argumentsList[, newTarget]) called as a value constructs in its
             * window as new does (ECMA-262 28.1.2): newTarget, target, the list's elements, and the
             * receiver made from newTarget as a guest constructor's is. */
            if (++forwards > TA_FRAME_INLINE) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = count ? frame[2] : undef;
            ta_binary64 list = count > 1 ? frame[3] : undef, new_target = count > 2 ? frame[4] : target;
            if (!ta_require_constructor(state, target) || !ta_require_constructor(state, new_target)) return false;
            if (!ta_object_type(ta_tag_kind(list.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect.construct argument list must be an object");
            uint64_t length = 0;
            /* The first forward's list that is no array: a retry of its window reads on from the journal. */
            ta_replay journal;
            ta_apply_journal open;
            open.journal = NULL; /* Only this: the rest is set when it opens. */
            /* A list that is a Proxy (or has one on its chain) runs in bytecode; a non-array list
             * or Proxy newTarget reached through a value also journals in bytecode. */
            bool list_proxy = state->hot.has_proxies && (ta_proxy_object(state, list) != NULL || ta_chain_has_proxy(state, list));
            bool journals = ta_tag_kind(list.bits) != TA_ARRAY || ta_proxy_object(state, new_target);
            if (__builtin_expect((list_proxy || (journals && (forwards != 1 || count > 3))) && state->replay == NULL && !constructed, 0)) {
                const ta_binary64 operands[] = {target, list, new_target};
                state->hot.value_count = base;
                return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_REFLECT_CONSTRUCT, operands, 3, truth_result, TA_RETURN_PLAIN});
            }
            if (__builtin_expect(journals && forwards == 1 && count <= 3 && state->replay == NULL, 0)) {
                journal = (ta_replay){0};
                if (shape.replayed && !ta_replay_resume(state, &journal, count)) return false;
                open = (ta_apply_journal){&journal, frame, {frame[0], frame[1], target, list, count > 2 ? frame[4] : undef},
                    count, base, state->hot.status, shape.replayed, truth_result};
                shape.replayed = false; /* The window's native is the target, not Reflect.construct. */
                state->replay = &journal;
            }
            if (!ta_array_like_length(state, list, &length)) return ta_apply_close(state, &open, false);
            if (length + 2 > room || truth_result) { /* And the receiver's slots. */
                if (!ta_apply_close(state, &open, true)) return false;
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            }
            frame[0] = new_target;
            frame[1] = target;
            frame[2] = list; /* Rooted in the window while its elements are read over it, last first. */
            count = (uint32_t)length;
            ta_cover_window(state, frame + 3 + count);
            for (uint32_t i = count; i-- > 0;) {
                uint64_t bits = 0;
                if (!ta_array_like_index(state, (ta_index_read){frame[2], i, true}, &bits))
                    return ta_apply_close(state, &open, false);
                if (__builtin_expect(ta_tag_kind(bits) == TA_ACCESSOR, 0)) {
                    const ta_binary64 operands[] = {frame[1], frame[2], frame[0], {.number = (double)count}};
                    if (!ta_apply_close(state, &open, true)) return false;
                    state->hot.value_count = base;
                    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_CONSTRUCT_ARRAY_LIKE, operands, 4, truth_result, TA_RETURN_PLAIN});
                }
                frame[2 + i].bits = bits;
            }
            if (!count) frame[2] = undef;
            /* The receiver's prototype is the last read the journal logs. */
            if (!ta_construct_receiver(state, frame[1], frame[0])) return ta_apply_close(state, &open, false);
            if (!ta_apply_close(state, &open, true)) return false;
            receiver = ta_pop_slot(state);
            /* The window moves up two slots: the receiver saved for the result (TA_RETURN_CONSTRUCTED),
             * then the receiver as a construct site lays it out below its window. */
            for (uint32_t i = 2 + count; i-- > 0;) frame[2 + i] = frame[i];
            frame[0] = frame[1] = receiver;
            frame += 2;
            room -= 2;
            ++base;
            ta_cover_window(state, frame + 2 + count);
            construct = has_receiver = constructed = true;
            shape.construct = shape.has_receiver = true; /* A replay retries the construction. */
            continue;
        }
        if (method != TA_NATIVE_PROTO_FUNCTION_CALL && method != TA_NATIVE_PROTO_FUNCTION_APPLY) {
            if (method != TA_NATIVE_STATIC_REFLECT_APPLY) break;
            /* Reflect.apply(target, thisArgument, argumentsList) forwards as target.apply does,
             * once its target is callable and its list an object (ECMA-262 28.1.1). */
            if (++forwards > TA_FRAME_INLINE) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_binary64 undef = ta_pack_value(TA_VOID, 0), list = count > 2 ? frame[4] : undef;
            if (!count || !ta_callable(frame[2])) return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect.apply target is not callable");
            if (forwards == 1) journaled = 2; /* apply's forward next is the call's first: its list's getters replay. */
            if (!ta_object_type(ta_tag_kind(list.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect.apply argument list must be an object");
            frame[0] = frame[2];
            frame[1] = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_APPLY);
            frame[2] = frame[3];
            frame[3] = list;
            count = 2;
            continue;
        }
        if (++forwards > TA_FRAME_INLINE) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_binary64 target = frame[0], undef = ta_pack_value(TA_VOID, 0);
        if (!ta_callable(target)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Function receiver is not callable");
        frame[0] = count ? frame[2] : undef;
        frame[1] = target;
        if (method == TA_NATIVE_PROTO_FUNCTION_CALL) {
            if (count) --count;
            for (uint32_t i = 0; i < count; ++i) frame[2 + i] = frame[3 + i];
        } else {
            ta_binary64 list = count > 1 ? frame[3] : undef;
            uint8_t kind = ta_tag_kind(list.bits);
            uint64_t length = 0;
            if (__builtin_expect(state->hot.has_proxies && ta_object_type(kind) &&
                    (ta_proxy_object(state, list) != NULL || ta_chain_has_proxy(state, list)) && state->replay == NULL, 0)) {
                const ta_binary64 operands[] = {target, frame[0], list};
                state->hot.value_count = base;
                return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_REFLECT_APPLY, operands, 3, truth_result, TA_RETURN_PLAIN});
            }
            /* The first forward's list: a retry of its window reads on from the journal. */
            ta_replay journal;
            ta_apply_journal open;
            open.journal = NULL; /* Only this: the rest is set when it opens. */
            if (__builtin_expect(kind != TA_ARRAY && ta_object_type(kind) && forwards == journaled && state->replay == NULL, 0)) {
                journal = (ta_replay){0};
                if (shape.replayed && !ta_replay_resume(state, &journal, 2)) return false;
                open = (ta_apply_journal){&journal, frame, {target, ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_APPLY), frame[0], list},
                    2, base, state->hot.status, shape.replayed, truth_result};
                shape.replayed = false; /* The window's native is apply's target, not apply. */
                state->replay = &journal;
            }
            if (kind != TA_NULL && kind != TA_VOID) {
                if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Argument list must be an object");
                if (!ta_array_like_length(state, list, &length)) return ta_apply_close(state, &open, false);
                bool fits = ta_apply_list_fits(state, list, length);
                bool runs = fits && length > TA_WIDE_APPLY_RUN && ta_applies_in_runs(target);
                if ((length > room || runs) && !ta_apply_close(state, &open, true)) return false;
                if (length > room || runs) {
                    /* Long: a native that takes its arguments in runs, or, past the value stack's room,
                     * a guest function, which takes those past its width in an overflow array. */
                    if (!fits || ta_bound_at(state, target) || ta_proxy_object(state, target) || (!runs && ta_tag_kind(target.bits) == TA_NATIVE))
                        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                    long_list = (ta_wide_apply){frame[0], target, list, (uint32_t)length, base, truth_result};
                    if (runs) return ta_apply_wide_native(state, &long_list);
                    length = room;
                }
            }
            count = (uint32_t)length;
            for (uint32_t i = width; i < count; ++i) frame[2 + i] = undef;
            ta_cover_window(state, frame + 2 + count);
            for (uint32_t i = 0; i < count; ++i) {
                uint64_t bits = 0;
                if (!ta_array_like_index(state, (ta_index_read){list, i, true}, &bits))
                    return ta_apply_close(state, &open, false);
                if (__builtin_expect(ta_tag_kind(bits) == TA_ACCESSOR, 0)) {
                    const ta_binary64 operands[] = {frame[1], frame[0], list, {.number = (double)count}};
                    if (!ta_apply_close(state, &open, true)) return false;
                    state->hot.value_count = base;
                    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_APPLY_ARRAY_LIKE, operands, 4, truth_result, TA_RETURN_PLAIN});
                }
                frame[2 + i].bits = bits;
            }
            if (!ta_apply_close(state, &open, true)) return false;
        }
    }
    if (ta_tag_kind(frame[1].bits) == TA_FUNCTION) {
        ta_binary64 target = frame[1];
        uint32_t slot = ta_function_target(state, ta_unpack_scalar(target));
        if (construct && !has_receiver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (constructed) trap_mode = TA_RETURN_CONSTRUCTED;
        if (!slot) {
            /* A function compiled at run time, or a built-in in bytecode: its frame checks a construct
             * trap's result, or Reflect.construct's, as a program function's does. */
            if (!ta_linked_call(state, &(ta_linked_site){base, (uint32_t)(frame - state->hot.values), count, construct, truth_result}))
                return false;
            if (trap_mode != TA_TRAP_NONE) ta_frame_top(state)->return_mode = trap_mode;
            return true;
        }
        const ta_prepared_function *fn = &state->session.program->functions[state->session.program->tables[0].slots[slot] - 1];
        /* The program's width, or a linked image's wider window: a program function takes no more
         * arguments than its width, as the program's own apply with more is refused. */
        uint32_t wanted = fn->type->count - 4u;
        if (long_list.length) {
            /* Every element is read; the ones past the width wait in the overflow array, which only a
             * function that observes them takes. */
            if (wanted > count) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            state->hot.value_count = (uint32_t)(frame - state->hot.values) + 2u + wanted;
            if (!ta_wide_overflow(state, &long_list, wanted)) return false;
            count = long_list.length;
            if (fn->argument_reach) {
                state->session.call_overflow = 0;
                if (fn->argument_reach - 1u > wanted) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                count = fn->argument_reach - 1u;
            }
        }
        /* More than it takes, from a wider image: a function that reads only its formals gets those. */
        if (count > wanted && fn->argument_reach && fn->argument_reach - 1u <= wanted) count = fn->argument_reach - 1u;
        /* More than its width, to a function that reads its arguments or a rest parameter: those past
         * the width in an array its prologue takes (d-call-overflow). */
        if (count > wanted && !fn->argument_reach && !long_list.length) {
            if (!ta_array_from_arguments(state, (ta_native_arguments){frame + 2 + wanted, count - wanted}, false)) return false;
            /* Rooted in the field from here; nothing runs before the new frame's prologue takes it. */
            state->session.call_overflow = (uint32_t)ta_pop_slot(state).bits;
        } else if (count > wanted && !long_list.length) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (base + wanted + 4u > TA_VALUE_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_binary64 new_target = construct ? frame[0] : ta_pack_value(TA_VOID, 0);
        state->hot.values[base] = construct ? receiver : frame[0];
        for (uint32_t i = 0; i < wanted; ++i) state->hot.values[base + 1 + i] = i < count ? frame[2 + i] : ta_pack_value(TA_VOID, 0);
        state->hot.value_count = base + wanted + 1;
        if (!ta_push_slot(state, target) || !ta_push_slot(state, new_target) || !ta_push(state, count))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        /* A program function called while another guest realm is current runs in the program's, under
         * a bridge that gives the caller's realm back (p4-realms); a host's call of it waits. */
        bool realm_bridged = __builtin_expect(state->session.guest_realm != 0, 0);
        if (realm_bridged && (!ta_linked_bridge(state, base, truth_result) || !ta_guest_realm_switch(state, 0))) return false;
        if (__builtin_expect(state->external_call != NULL, 0) && !realm_bridged && !construct && trap_mode == TA_TRAP_NONE &&
            state->external_call(state, (uint32_t)(fn - state->session.program->functions))) {
            if (state->hot.pending_error || state->hot.status != TA_TINYSCRIPT_YIELD) return false;
            if (state->hot.value_count <= base) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_binary64 result = state->hot.values[state->hot.value_count - 1];
            state->hot.value_count = base;
            return ta_push_slot(state, result) && (!truth_result || ta_boolean_result(state));
        }
        if (!ta_start_frame(state, fn)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_frame_top(state)->truth_result = truth_result && !realm_bridged; /* The bridge converts it then. */
        ta_frame_top(state)->return_mode = trap_mode;
        return true;
    }
    if (constructed) {
        /* A native constructs its own result: the saved receiver goes, and the window moves back down. */
        ta_binary64 *slots = frame - 2; /* The saved receiver's. */
        for (uint32_t i = 0; i < 3 + count; ++i) slots[i] = slots[i + 1];
        frame = slots + 1;
        --base;
        state->hot.value_count = (uint32_t)(frame - state->hot.values) + 2u + count;
    }
    unsigned id = (uint32_t)frame[1].bits;
    /* A called native goes straight to the one test that routes it, or to ta_invoke_native when none
     * does (ta_load_native_routes); a constructed one, or one several tests name, walks them all. */
    unsigned entry = TA_ENTRY_CHAIN;
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT)
        entry = (state->hot.native_entries[id >> 1] >> ((id & 1u) * 4u)) & 15u;
    switch (entry) {
        case TA_ENTRY_INVOKE: goto invoke;
        case TA_ENTRY_VISITOR: goto visitor;
        case TA_ENTRY_REGEXP: case TA_ENTRY_REGEXP_VISITOR: goto regexp_route;
        case TA_ENTRY_REPLACE: case TA_ENTRY_REPLACE_VISITOR: goto replace_route;
        case TA_ENTRY_ELEMENTS: case TA_ENTRY_ELEMENTS_VISITOR: goto elements_route;
        case TA_ENTRY_TABLED:
            if (ta_native_methods[id].owner >= TA_GENERATOR && ta_native_methods[id].owner <= TA_ASYNCITERATOR &&
                !(id >= TA_NATIVE_PROTO_ITERATOR_MAP && id <= TA_NATIVE_ITERATOR_WRAP_RETURN) &&
                !(id >= TA_NATIVE_PROTO_SET_UNION && id <= TA_NATIVE_PROTO_SET_ISDISJOINTFROM))
                goto resume_route;
            break;
        default: break;
    }
    if (!construct && id == TA_NATIVE_STATIC_JSON_STRINGIFY && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        /* The native serializer answers unless a replacer, a toJSON or an accessor needs guest code: it
         * answers null then, having run none, and the wider visitor's body serializes instead. */
        ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
        if (!ta_push_slot(state, count ? frame[2] : undefined) || !ta_push_slot(state, count > 1 ? frame[3] : undefined) ||
            !ta_push_slot(state, count > 2 ? frame[4] : undefined) || !ta_stringify_json(state)) return false;
        ta_binary64 text = ta_pop_slot(state);
        if (ta_tag_kind(text.bits) != TA_NULL) {
            state->hot.value_count = base;
            return ta_push_slot(state, text) && (!truth_result || ta_boolean_result(state));
        }
        /* JSON.stringify in bytecode serializes it, calling what it meets (builtins/json.ts). */
        const ta_binary64 operands[] = {count ? frame[2] : undefined, count > 1 ? frame[3] : undefined, count > 2 ? frame[4] : undefined};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_JSON_STRINGIFY, operands, 3, truth_result, TA_RETURN_PLAIN});
    }
regexp_route:
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        (id == TA_NATIVE_PROTO_REGEXP_SEARCH || id == TA_NATIVE_PROTO_REGEXP_MATCH || id == TA_NATIVE_PROTO_REGEXP_SPLIT ||
         id == TA_NATIVE_PROTO_REGEXP_MATCHALL || id == TA_NATIVE_PROTO_REGEXP_REPLACE || id == TA_NATIVE_GET_REGEXP_FLAGS ||
         id == TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT || id == TA_NATIVE_PROTO_STRING_MATCH || id == TA_NATIVE_PROTO_STRING_MATCHALL ||
         id == TA_NATIVE_PROTO_STRING_SEARCH || id == TA_NATIVE_PROTO_REGEXP_TOSTRING || id == TA_NATIVE_PROTO_REGEXP_TEST)) {
        bool plain; /* Steps that run guest code run in bytecode (builtins/regexp-protocol.ts). */
        ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
        if (!ta_regexp_protocol_plain(state, &(ta_method_call){id, frame[0], count ? frame[2] : undefined, count > 1 ? frame[3] : undefined}, &plain))
            return false;
        if (!plain) {
            bool on_text = id == TA_NATIVE_PROTO_STRING_MATCH || id == TA_NATIVE_PROTO_STRING_MATCHALL || id == TA_NATIVE_PROTO_STRING_SEARCH;
            ta_binary64 operands[3] = {frame[0], count ? frame[2] : undefined, count > 1 ? frame[3] : undefined};
            if (on_text) operands[2] = ta_pack_value(TA_NUMBER, id == TA_NATIVE_PROTO_STRING_MATCH ? 0 : id == TA_NATIVE_PROTO_STRING_MATCHALL ? 1 : 2);
            uint32_t entry_id = on_text ? TA_BUILTIN_BC_RX_STRING_PROTOCOL : id == TA_NATIVE_PROTO_REGEXP_SEARCH ? TA_BUILTIN_BC_RX_SEARCH :
                id == TA_NATIVE_PROTO_REGEXP_MATCH ? TA_BUILTIN_BC_RX_MATCH : id == TA_NATIVE_PROTO_REGEXP_SPLIT ? TA_BUILTIN_BC_RX_SPLIT :
                id == TA_NATIVE_PROTO_REGEXP_MATCHALL ? TA_BUILTIN_BC_RX_MATCH_ALL : id == TA_NATIVE_PROTO_REGEXP_REPLACE ? TA_BUILTIN_BC_RX_REPLACE :
                id == TA_NATIVE_GET_REGEXP_FLAGS ? TA_BUILTIN_BC_RX_FLAGS : id == TA_NATIVE_PROTO_REGEXP_TOSTRING ? TA_BUILTIN_BC_RX_TO_STRING :
                id == TA_NATIVE_PROTO_REGEXP_TEST ? TA_BUILTIN_BC_P6R_RX_TEST : TA_BUILTIN_BC_RX_ITERATOR_NEXT;
            uint32_t entry_width = on_text || id == TA_NATIVE_PROTO_REGEXP_SPLIT || id == TA_NATIVE_PROTO_REGEXP_REPLACE ? 3 :
                id == TA_NATIVE_GET_REGEXP_FLAGS || id == TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT || id == TA_NATIVE_PROTO_REGEXP_TOSTRING ? 1 : 2;
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){entry_id, operands, entry_width, truth_result, TA_RETURN_PLAIN});
        }
    }
    if (entry == TA_ENTRY_REGEXP) goto invoke;
    if (entry == TA_ENTRY_REGEXP_VISITOR) goto replace_route;
    if (id == TA_NATIVE_GLOBAL_REGEXP && ta_tag_kind(frame[1].bits) == TA_NATIVE && count && (!construct || frame[0].bits == frame[1].bits)) {
        bool plain; /* A pattern or flags read through guest code, called or constructed by RegExp itself (builtins/regexp-protocol.ts). */
        if (!ta_regexp_protocol_plain(state, &(ta_method_call){id, frame[2], count > 1 ? frame[3] : ta_pack_value(TA_VOID, 0), {0}}, &plain))
            return false;
        if (!plain) {
            const ta_binary64 operands[] = {frame[2], count > 1 ? frame[3] : ta_pack_value(TA_VOID, 0), ta_pack_value(TA_BOOLEAN, construct)};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_RX_CONSTRUCT, operands, 3, truth_result, TA_RETURN_PLAIN});
        }
    }
replace_route:
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && count > 1 && ta_callable(frame[3]) &&
        (id == TA_NATIVE_PROTO_STRING_REPLACE || id == TA_NATIVE_PROTO_STRING_REPLACEALL || id == TA_NATIVE_PROTO_REGEXP_REPLACE)) {
        /* The matches are found in C, as @@replace collects its results before it calls anything; the
         * replacement function's calls run in bytecode (builtins/regexp-protocol.ts). The call's frame
         * stays on the stack, rooted, while the matches are found above it. */
        ta_replace_matches matches = {.text = frame[2], .all = id == TA_NATIVE_PROTO_STRING_REPLACEALL};
        if (id == TA_NATIVE_PROTO_REGEXP_REPLACE ? !ta_regexp_replace_matches(state, frame[0], &matches) :
            !ta_string_replace_matches(state, &(ta_method_call){id, frame[0], frame[2], frame[3]}, &matches)) return false;
        if (matches.started) {
            const ta_binary64 operands[] = {frame[3], matches.text, matches.calls, ta_pack_value(TA_NUMBER, matches.position_at)};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_RX_REPLACE_FOUND, operands, 4, truth_result, TA_RETURN_PLAIN});
        }
    }
    if (entry == TA_ENTRY_REPLACE) goto invoke;
    if (entry == TA_ENTRY_REGEXP_VISITOR || entry == TA_ENTRY_REPLACE_VISITOR) goto visitor;
    if (!construct && id == TA_NATIVE_STATIC_JSON_PARSE && ta_tag_kind(frame[1].bits) == TA_NATIVE && count > 1 && ta_callable(frame[3])) {
        const ta_binary64 operands[] = {frame[2], frame[3]};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_JSON_PARSE, operands, 2, truth_result, TA_RETURN_PLAIN}); /* builtins/json.ts */
    }
    if (!construct && id == TA_NATIVE_STATIC_TYPEDARRAY_OF && ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_callable(frame[0]) &&
        frame[0].bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TYPEDARRAY).bits &&
        (!(ta_tag_kind(frame[0].bits) == TA_NATIVE && !state->session.guest_realm && ta_typedarray_type((uint32_t)ta_unpack_scalar(frame[0])) >= 0) ||
         ta_typed_of_converts(frame + 2, count)))
        return ta_visit_of_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* iterator-guest.c */
    if (!construct && id == TA_NATIVE_STATIC_TYPEDARRAY_FROM && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0);
        bool driven;
        if (!ta_visit_from_start(state, &(ta_typed_from){frame[0], count ? frame[2] : undef, count > 1 ? frame[3] : undef,
                count > 2 ? frame[4] : undef, base, truth_result}, &driven)) return false;
        if (driven) return true;
    }
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        (((count || ta_proxy_object(state, frame[0])) && (id == TA_NATIVE_PROTO_TYPEDARRAY_SORT || id == TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED)) ||
         id == TA_NATIVE_PROTO_ARRAY_SORT || id == TA_NATIVE_PROTO_ARRAY_TOSORTED)) {
        /* A comparator, a proxy's traps, or an array's getters and guest ToString run as arrSort in bytecode (visit-fast.c starts it). */
        unsigned mode = id == TA_NATIVE_PROTO_TYPEDARRAY_SORT ? TA_SORT_TYPED : id == TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED ?
            TA_SORT_TYPED_COPY : id == TA_NATIVE_PROTO_ARRAY_SORT ? TA_SORT_ARRAY : TA_SORT_ARRAY_COPY;
        const ta_byte_box *sorted = mode == TA_SORT_TYPED ? ta_byte_array_at(state, frame[0]) : NULL;
        if (sorted && sorted->immutable && (!count || ta_callable(frame[2]))) return ta_immutable_error(state);
        bool driven;
        if (!ta_sort_start(state, &(ta_sort_request){frame[0], count ? frame[2] : ta_pack_value(TA_VOID, 0), mode, base, truth_result}, &driven))
            return false;
        if (driven) return true;
    }
    /* A start or end that is an object converts in the native, where its guest valueOf or toString
     * is replayed (it is restartable); the species constructor is then the default's or refused. */
    if (!construct && id == TA_NATIVE_PROTO_TYPEDARRAY_SLICE && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        !(count && ta_object_type(ta_tag_kind(frame[2].bits))) && !(count > 1 && ta_object_type(ta_tag_kind(frame[3].bits)))) {
        bool driven;
        if (!ta_visit_slice_start(state, &(ta_typed_slice){frame[0], {frame + 2, count}, base, truth_result}, &driven)) return false;
        if (driven) return true;
    }
    if (!construct && ((id >= TA_NATIVE_PROTO_ITERATOR_MAP && id <= TA_NATIVE_ITERATOR_WRAP_RETURN) || id == TA_NATIVE_PROTO_ITERATOR_JOIN ||
        id == TA_NATIVE_PROTO_ITERATOR_INCLUDES || id == TA_NATIVE_PROTO_ITERATOR_CHUNKS || id == TA_NATIVE_PROTO_ITERATOR_WINDOWS) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE)
        return ta_iterator_method_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* builtin-iterator.c */
    if (!construct && (id == TA_NATIVE_STATIC_ITERATOR_ZIP || id == TA_NATIVE_STATIC_ITERATOR_ZIPKEYED) && ta_tag_kind(frame[1].bits) == TA_NATIVE)
    { /* builtins/iterator.ts, iterZip */
        const ta_binary64 operands[] = {ta_pack_value(TA_BOOLEAN, id == TA_NATIVE_STATIC_ITERATOR_ZIPKEYED), count ? frame[2] : ta_pack_value(TA_VOID, 0),
            count > 1 ? frame[3] : ta_pack_value(TA_VOID, 0)};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ITER_ZIP, operands, 3, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && (id == TA_NATIVE_PROTO_ARRAY_SLICE || id == TA_NATIVE_PROTO_ARRAY_SPLICE || id == TA_NATIVE_PROTO_ARRAY_CONCAT ||
                       id == TA_NATIVE_PROTO_ARRAY_FLAT ||
                       id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY || id == TA_NATIVE_PROTO_ARRAYBUFFER_SLICE ||
                       id == TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        bool driven; /* A species, a Proxy or a getter of the program's run as arrSpecies or taView in bytecode. */
        if (!ta_species_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}, &driven)) return false;
        if (driven) return true;
    }
elements_route:
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && (id == TA_NATIVE_PROTO_ARRAY_JOIN || id == TA_NATIVE_PROTO_ARRAY_TOSTRING ||
        (__builtin_expect(state->hot.has_proxies || state->hot.has_guest_accessors, 0) && !ta_elements_plain(state, frame[0])))) {
        /* A Proxy receiver, an index accessor or join's guest ToString runs on the element driver (elements.c). */
        bool driven;
        if (!ta_elements_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}, &driven)) return false;
        if (driven) return true;
    }
    if (entry == TA_ENTRY_ELEMENTS) goto invoke;
    if (entry == TA_ENTRY_ELEMENTS_VISITOR) goto visitor;
    if (!construct && id == TA_NATIVE_STATIC_ARRAY_FROMASYNC && ta_tag_kind(frame[1].bits) == TA_NATIVE)
    {
        /* An async built-in: every abrupt completion rejects its promise (builtins/array.ts). */
        ta_binary64 undef = ta_pack_value(TA_VOID, 0);
        const ta_binary64 operands[] = {frame[0], count ? frame[2] : undef, count > 1 ? frame[3] : undef, count > 2 ? frame[4] : undef};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_FROM_ASYNC, operands, 4, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && (id == TA_NATIVE_PROTO_ITERATOR_DISPOSE || id == TA_NATIVE_ASYNC_ITERATOR_ASYNC_DISPOSE) && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        ta_binary64 self = frame[0];
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){id == TA_NATIVE_ASYNC_ITERATOR_ASYNC_DISPOSE ? TA_BUILTIN_BC_ASYNC_DISPOSE :
            TA_BUILTIN_BC_DISPOSE, &self, 1, truth_result, TA_RETURN_PLAIN}); /* builtins/invoke.ts */
    }
    if (!construct && id == TA_NATIVE_STATIC_MATH_SUMPRECISE && ta_tag_kind(frame[1].bits) == TA_NATIVE)
        return ta_sum_precise_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* iterator-guest.c */
    if (!construct && id == TA_NATIVE_STATIC_ARRAY_FROM && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        /* arrFrom in bytecode (iterator-guest.c) unless C walks the items: a plain array's result, no
         * mapping function, and items whose iteration is built in, with no getter to meet. */
        uint8_t items = count ? ta_tag_kind(frame[2].bits) : TA_VOID;
        bool fast = items == TA_ARRAY || items == TA_STRING || items == TA_MAP || items == TA_SET || items == TA_ITERATOR;
        if (!ta_from_makes_array(state, frame[0]) || (count > 1 && ta_tag_kind(frame[3].bits) != TA_VOID) || !fast ||
            ta_has_guest_accessors(state) || (items != TA_ARRAY && ta_native_iterator_guest(state, frame[2])))
            return ta_array_from_start(state, &(ta_iterator_method){id, frame, count, base, truth_result});
    }
    if (!construct && id == TA_NATIVE_STATIC_ARRAY_OF && ta_tag_kind(frame[1].bits) == TA_NATIVE && !ta_from_makes_array(state, frame[0]))
        return ta_array_of_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* iterator-guest.c */
    if (!construct && (id == TA_NATIVE_STATIC_OBJECT_GROUPBY || id == TA_NATIVE_STATIC_MAP_GROUPBY) && ta_tag_kind(frame[1].bits) == TA_NATIVE)
        return ta_group_by_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* iterator-guest.c */
    if (!construct && (id == TA_NATIVE_PROTO_URLSEARCHPARAMS_FOREACH || id == TA_NATIVE_PROTO_HEADERS_FOREACH) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        return ta_web_start(state, &(ta_web_request){{id, frame, count, base, truth_result}, false}); /* builtins/web.ts */
    }
    if (!construct && (id == TA_NATIVE_PROTO_DISPOSABLESTACK_USE || id == TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE ||
                       id == TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_USE || id == TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DISPOSEASYNC) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        /* A dispose method's read and every call are guest code (builtins/disposable.ts). */
        const ta_binary64 operands[] = {frame[0], count ? frame[2] : ta_pack_value(TA_VOID, 0)};
        uint32_t entry_point = id == TA_NATIVE_PROTO_DISPOSABLESTACK_USE ? TA_BUILTIN_BC_DISP_USE :
            id == TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_USE ? TA_BUILTIN_BC_DISP_USE_ASYNC :
            id == TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE ? TA_BUILTIN_BC_DISP_DISPOSE : TA_BUILTIN_BC_DISP_DISPOSE_ASYNC;
        bool use = entry_point == TA_BUILTIN_BC_DISP_USE || entry_point == TA_BUILTIN_BC_DISP_USE_ASYNC;
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){entry_point, operands, use ? 2u : 1u, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && (id == TA_NATIVE_PROTO_SHADOWREALM_EVALUATE || id == TA_NATIVE_PROTO_SHADOWREALM_IMPORTVALUE ||
                       id == TA_NATIVE_WRAPPED_FUNCTION_CALL) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE)
        return ta_shadow_realm_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* shadow-realm.c */
    if (!construct && (id == TA_NATIVE_PROTO_EVENTTARGET_DISPATCHEVENT || id == TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE)
        return ta_events_start(state, &(ta_iterator_method){id, frame, count, base, truth_result}); /* events.c */
    if (!construct && (id == TA_NATIVE_PROTO_MAP_GETORINSERTCOMPUTED || id == TA_NATIVE_WEAK_MAP_GET_OR_INSERT_COMPUTED) &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0); /* A missing key's callback in C or collCompute (visit-fast.c). */
        return ta_visit_compute_start(state, &(ta_collection_visit){frame[0], count > 1 ? frame[3] : undef, count ? frame[2] : undef,
            id == TA_NATIVE_PROTO_MAP_GETORINSERTCOMPUTED ? TA_MAP : TA_WEAK_MAP, base, truth_result});
    }
    if (!construct && id >= TA_NATIVE_PROTO_SET_UNION && id <= TA_NATIVE_PROTO_SET_ISDISJOINTFROM && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        bool done; /* A Set as the set-like runs in C (builtin-collection.c); any other, in builtins/collections.ts. */
        if (!ta_set_operation(state, &(ta_method_call){id, frame[0], count ? frame[2] : ta_pack_value(TA_VOID, 0), {0}}, &done)) return false;
        if (done) {
            ta_binary64 result = ta_pop_slot(state);
            state->hot.value_count = base;
            return ta_push_slot(state, result) && (!truth_result || ta_boolean_result(state));
        }
        /* Any other set-like's size, has and keys are guest code (builtins/collections.ts). */
        const ta_binary64 operands[] = {frame[0], count ? frame[2] : ta_pack_value(TA_VOID, 0), {.number = id - TA_NATIVE_PROTO_SET_UNION}};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_COLL_SET_METHOD, operands, 3, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && (id == TA_NATIVE_PROTO_MAP_FOREACH || id == TA_NATIVE_PROTO_SET_FOREACH) && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0); /* Each entry's callback in C or collForEach (visit-fast.c). */
        return ta_visit_collection_start(state, &(ta_collection_visit){frame[0], count ? frame[2] : undef, count > 1 ? frame[3] : undef,
            id == TA_NATIVE_PROTO_MAP_FOREACH ? TA_MAP : TA_SET, base, truth_result});
    }
    if (!construct && id == TA_NATIVE_PROTO_ARRAY_FLATMAP && ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_object_type(ta_tag_kind(frame[0].bits))) {
        /* arrVisit in bytecode (visit-fast.c starts it). */
        ta_binary64 undef = ta_pack_value(TA_VOID, 0);
        bool driven;
        if (!ta_visit_flatmap_start(state, &(ta_visit_request){frame[0], count ? frame[2] : undef, count > 1 ? frame[3] : undef,
                0, base, count > 1, truth_result, false}, &driven)) return false;
        if (driven) return true;
    }
    unsigned typed_mode = !construct && ta_tag_kind(frame[1].bits) == TA_NATIVE ? ta_visit_typed_mode(id) : 0;
    if (typed_mode) {
        /* %TypedArray%.prototype's callback methods: a fast loop in C, the rest taVisit (visit-fast.c). */
        ta_binary64 undef = ta_pack_value(TA_VOID, 0);
        bool driven;
        if (!ta_visit_start(state, &(ta_visit_request){frame[0], count ? frame[2] : undef, count > 1 ? frame[3] : undef, typed_mode,
                base, count > 1, truth_result, true}, &driven)) return false;
        return driven || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    /* An Object or Reflect native that meets a Proxy runs in builtins/object.ts (below), before a
     * visitor would take it. */
    if (__builtin_expect(state->hot.has_proxies, 0) && !construct && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        ta_builtin_route(id) >= 0 && ta_native_meets_proxy(state, &(ta_native_invocation){frame[0], frame[1], {frame + 2, count}}))
        goto invoke;
visitor:;
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT && (ta_visitor_modes[id] & TA_WIDE_VISITOR)) {
        /* A member that needs guest code runs in builtins/array.ts (arrWide); when ta_visitor_route
         * declines, its native answers. */
        ta_visitor_call call = {.id = id, .frame = frame, .count = count};
        if (!ta_visitor_route(state, &call)) return false;
        if (call.route) {
            const ta_binary64 operands[] = {{.number = ta_visitor_modes[id] & ~TA_WIDE_VISITOR}, call.list, call.callback, call.option};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ARR_WIDE, operands, 4, truth_result, TA_RETURN_PLAIN});
        }
    } else if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT && ta_visitor_modes[id]) {
        ta_binary64 list = frame[0], undef = ta_pack_value(TA_VOID, 0);
        if (ta_tag_kind(list.bits) == TA_NULL || ta_tag_kind(list.bits) == TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
        if (!ta_object_type(ta_tag_kind(list.bits))) {
            if (!ta_box_object(state, list, TA_BOX_TO_OBJECT)) return false;
            list = state->hot.values[--state->hot.value_count];
        }
        ta_binary64 callback = count ? frame[2] : undef, option = count > 1 ? frame[3] : undef;
        /* An array's callback method: a fast loop in C, the rest arrVisit (visit-fast.c), every mode. */
        bool driven;
        if (!ta_visit_start(state, &(ta_visit_request){list, callback, option, ta_visitor_modes[id], base, count > 1, truth_result, false}, &driven))
            return false;
        return driven || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!construct && id == TA_NATIVE_PROTO_OBJECT_TOLOCALESTRING && ta_tag_kind(frame[1].bits) == TA_NATIVE) {
        /* Invoke(this, "toString") (builtins/invoke.ts). */
        const ta_binary64 operands[] = {frame[0], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_PROTO_FUNCTION_TOSTRING)};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_INVOKE, operands, 2, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && id == TA_NATIVE_ARRAY_ITERATOR_NEXT && ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_tag_kind(frame[0].bits) == TA_ITERATOR) {
        /* An array iterator over a Proxy or a length getter reads its length and element by Get, on a driver (array-step.c). */
        const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(frame[0]));
        if (object && ta_iterator_next_id(object->value.iterator) == id && ta_array_step_by_driver(state, object->value.iterator)) {
            state->hot.value_count = base;
            return ta_array_step_start(state, &(ta_array_step){frame[0], TA_ARRAY_STEP_RESULT, truth_result, TA_RETURN_PLAIN});
        }
    }
    if (!construct && __builtin_expect(ta_has_guest_accessors(state), 0) && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        id < TA_NATIVE_COUNT && ta_native_methods[id].owner == TA_ITERATOR) {
        /* An array iterator's next() meeting an index getter calls it on a guest frame, whose return
         * makes the iteration result (d-native-reentry). */
        ta_binary64 iterator = frame[0];
        ta_index_getter getter = {0};
        const ta_object *object = ta_tag_kind(iterator.bits) == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(iterator)) : NULL;
        bool own = object && ta_iterator_next_id(object->value.iterator) == id;
        if (own && !ta_iterator_next_getter(state, iterator, &getter)) return false;
        if (getter.accessor) {
            state->hot.value_count = base;
            return ta_iterator_call_getter(state, object->value.iterator, getter);
        }
    }
resume_route:
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT && ta_native_methods[id].owner >= TA_GENERATOR &&
        ta_native_methods[id].owner <= TA_ASYNCITERATOR) {
        /* A promise native starts the promise driver, and resuming a generator switches frames: the run
         * loop runs the guest code (d-native-reentry). */
        if (ta_native_methods[id].owner >= TA_PROMISE)
            return ta_promise_native(state, &(ta_promise_native_call){id, frame[0], {frame + 2, count}, base, truth_result});
        ta_generator_call call = {.receiver = frame[0], .value = count ? frame[2] : ta_pack_value(TA_VOID, 0), .method = id,
                                  .truth_result = truth_result};
        state->hot.value_count = base;
        return ta_generator_resume(state, &call);
    }
invoke:;
    ta_native_arguments args = {frame + 2, count};
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_SET_ERROR_STACK) {
        bool handled;
        if (!ta_error_stack_set(state, &(ta_proxy_proto_call){{frame[0], frame[1], args}, base, truth_result}, &handled)) return false;
        if (handled) return true;
    }
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && (id == TA_NATIVE_SET_ITERATOR_CONSTRUCTOR || id == TA_NATIVE_SET_ITERATOR_TOSTRINGTAG)) {
        bool handled;
        if (!ta_iterator_ignoring_set(state, &(ta_proxy_proto_call){{frame[0], frame[1], args}, base, truth_result}, &handled)) return false;
        if (handled) return true;
    }
    /* Error.prototype.toString of a non-record (a function, an array), or when guest accessors
     * exist (name/message getters), runs in builtins/object.ts; Error.prototype.stack on an Error
     * record with guest accessors does too. */
    if (!construct && id == TA_NATIVE_ERROR_TOSTRING && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        ta_object_type(ta_tag_kind(frame[0].bits)) &&
        (ta_tag_kind(frame[0].bits) != TA_RECORD || state->hot.has_guest_accessors)) {
        int row = ta_builtin_route(id);
        return ta_route_builtin(state, &(ta_route_call){(uint32_t)row, &(ta_native_invocation){frame[0], frame[1], args}, base, truth_result});
    }
    if (!construct && id == TA_NATIVE_GET_ERROR_STACK && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        state->hot.has_guest_accessors && ta_tag_kind(frame[0].bits) == TA_RECORD) {
        const ta_object *object = ta_object_at(state, ta_unpack_scalar(frame[0]), TA_OBJECT_RECORD);
        if (object && object->value.ordinary.error) {
            int row = ta_builtin_route(TA_NATIVE_ERROR_TOSTRING);
            return ta_route_builtin(state, &(ta_route_call){(uint32_t)row, &(ta_native_invocation){frame[0], frame[1], args}, base, truth_result});
        }
    }
    /* An Object or Reflect native that meets a Proxy runs in builtins/object.ts; OrdinaryHasInstance
     * of a bound function asks its target's instanceof, as the native does. */
    if (__builtin_expect(state->hot.has_proxies, 0) && !construct && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        ta_native_meets_proxy(state, &(ta_native_invocation){frame[0], frame[1], args})) {
        int row = ta_builtin_route(id);
        if (id == TA_NATIVE_TOSTRING && ta_proxy_reached(state, frame[0])) row = (int)(sizeof ta_builtin_routes / sizeof ta_builtin_routes[0]) - 1;
        if (row >= 0 && !(id == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE && ta_bound_at(state, frame[0])))
            return ta_route_builtin(state, &(ta_route_call){(uint32_t)row, &(ta_native_invocation){frame[0], frame[1], args}, base, truth_result});
    }
    /* Object.prototype.valueOf is ToObject(this), which reads nothing of a Proxy, on it or on its chain: it answers it. */
    if (__builtin_expect(state->hot.has_proxies, 0) && !construct && id == TA_NATIVE_VALUEOF && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        ta_object_type(ta_tag_kind(frame[0].bits))) {
        ta_binary64 object = frame[0];
        state->hot.value_count = base;
        return ta_push_slot(state, object) && (!truth_result || ta_boolean_result(state));
    }
    if (__builtin_expect(state->hot.has_proxies, 0) && !construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_proxy_object(state, frame[0])) {
        /* Function.prototype.bind of a callable Proxy reads its prototype, length and name by its traps (p6rBind). */
        if (id == TA_NATIVE_PROTO_FUNCTION_BIND && ta_callable(frame[0])) {
            return ta_bind_start(state, &(ta_bind_request){frame[0], args, base, truth_result});
        }
        /* Function.prototype.toString of a callable Proxy is NativeFunction text (20.2.3.5), with no trap. */
        if (id == TA_NATIVE_PROTO_FUNCTION_TOSTRING && ta_callable(frame[0])) {
            state->hot.value_count = base;
            return ta_ascii_value(state, ta_text("function () { [native code] }")) && (!truth_result || ta_boolean_result(state));
        }
    }
    /* Temporal's natives read a Proxy only through ta_temporal_get, which journals its get trap. */
    /* A constructor reads a new target that is a Proxy only through GetPrototypeFromConstructor
     * (ta_constructor_prototype), which runs its get trap as a restartable native's journaled read. */
    if (__builtin_expect(ta_native_meets_proxy(state, &(ta_native_invocation){frame[0], frame[1], args}), 0) &&
        !(id == TA_NATIVE_GET_ERROR_STACK && !construct) &&
        !(construct && !ta_native_meets_proxy(state, &(ta_native_invocation){ta_pack_value(TA_VOID, 0), frame[1], args})) &&
        !ta_error_options_proxy(state, &(ta_native_invocation){frame[0], frame[1], args}) &&
        /* %TypedArray%.prototype.set from a Proxy reads it by its traps in taFill (builtins/typed-array.ts). */
        !(id == TA_NATIVE_PROTO_TYPEDARRAY_SET && !construct && count && ta_proxy_object(state, args.values[0]) &&
          !ta_proxy_reached(state, frame[0]) && (count < 2 || !ta_proxy_reached(state, args.values[1]))) &&
        !(ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_temporal_native(id)) &&
        /* A collection made from a Proxy, or from an object that inherits from one, iterates it in collFill. */
        !(construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id >= TA_NATIVE_GLOBAL_MAP && id <= TA_NATIVE_GLOBAL_WEAKSET) &&
        !ta_native_converts_proxy(state, &(ta_native_invocation){construct ? ta_pack_value(TA_VOID, 0) : frame[0], frame[1], args}) &&
        !(ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_intl_native(id) && ta_intl_takes_proxy(state, &(ta_native_invocation){frame[0], frame[1], args}))) {
        /* A Web native given a Proxy: its arguments converted by their traps in bytecode, then the
         * native over them, or the whole of it there (builtins/web.ts). */
        if (ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_web_kind(id, construct) >= 0)
            return ta_web_start(state, &(ta_web_request){{id, frame, count, base, truth_result}, construct});
        if (ta_tag_kind(frame[1].bits) == TA_NATIVE && count >= 1 && ta_proxy_object(state, args.values[0]) &&
            !ta_proxy_object(state, frame[0]) && ta_intl_takes_locales(id))
            return ta_elements_locales_start(state, &(ta_locales_request){frame, count, base, construct, truth_result});
        if (!ta_native_proxy(state, &(ta_native_invocation){frame[0], frame[1], args}, construct)) return false;
        ta_binary64 result = state->hot.values[state->hot.value_count - 1];
        state->hot.value_count = base;
        return ta_push_slot(state, result) && (!truth_result || ta_boolean_result(state));
    }
    ta_accessor_call access = {0};
    if (!construct && id == TA_NATIVE_OBJECT_REST)
        return ta_object_rest(state, &(ta_rest_call){count ? args.values[0] : ta_pack_value(TA_VOID, 0), base, truth_result});
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_ASSIGN) {
        if (!count || ta_tag_kind(args.values[0].bits) == TA_VOID || ta_tag_kind(args.values[0].bits) == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign properties to null or undefined");
        if (!ta_box_object(state, args.values[0], TA_BOX_TO_OBJECT)) return false;
        ta_binary64 target = state->hot.values[--state->hot.value_count];
        ta_binary64 result = truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target;
        ta_assign_copy copy = {target, {args.values + 1, count - 1}, 0};
        if (!ta_assign_data_properties(state, &copy)) return false;
        if (copy.done == count - 1) { state->hot.value_count = base; return ta_push_slot(state, result); }
        /* The sources left, after the target's place, which the list's first element takes. */
        args = (ta_native_arguments){args.values + copy.done, count - copy.done};
        if (!ta_array_from_arguments(state, args, false)) return false;
        ta_binary64 list = state->hot.values[--state->hot.value_count];
        uint32_t handle = (uint32_t)list.bits;
        ta_array_slots(ta_array_at(state, handle))[0] = target.bits;
        state->hot.value_count = base;
        return ta_push_slot(state, result) && ta_start_own_driver(state, (ta_own_visit){list, TA_VISIT_ASSIGN_SOURCES, handle}, handle);
    }
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTIES) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = count ? args.values[0] : undef;
        ta_binary64 descriptors = count > 1 ? args.values[1] : undef;
        state->hot.value_count = base;
        return ta_begin_definitions(state, (ta_definitions){target, descriptors}, truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target);
    }
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_CREATE && count >= 2 && ta_tag_kind(args.values[1].bits) != TA_VOID) {
        ta_binary64 parent = args.values[0], descriptors = args.values[1];
        state->hot.value_count = base;
        if (!ta_push_slot(state, parent) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
            !ta_record_operation(state, TA_INTRINSIC_OBJECT_CREATE)) return false;
        ta_binary64 target = ta_pack_value(TA_RECORD, ta_pop(state));
        return ta_begin_definitions(state, (ta_definitions){target, descriptors}, truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target);
    }
    if (!construct && count && (id == TA_NATIVE_STATIC_OBJECT_VALUES || id == TA_NATIVE_STATIC_OBJECT_ENTRIES) &&
        ta_needs_own_visits(state, args.values[0])) {
        ta_binary64 source = args.values[0];
        state->hot.value_count = base;
        return ta_begin_values(state, source, (ta_values_request){ta_static_intrinsics[id], truth_result ? TA_VALUES_TRUE : TA_VALUES_ARRAY});
    }
    if (!construct && state->hot.has_guest_accessors && state->session.module->definition_driver &&
        (id == TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY || id == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY) &&
        ta_descriptor_reads_accessors(state, count > 2 ? args.values[2] : ta_pack_value(TA_VOID, 0))) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = count ? args.values[0] : undef;
        ta_binary64 desc = count > 2 ? args.values[2] : undef;
        if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
        ta_key key;
        if (!ta_property_key(state, count > 1 ? args.values[1] : undef, &key)) return false;
        if (!ta_object_type(ta_tag_kind(desc.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Property descriptor must be an object");
        state->hot.value_count = base;
        if (!ta_push_slot(state, target) || !ta_push_slot(state, ta_pack_value(key.type, key.value)) ||
            !ta_push_slot(state, desc) || !ta_push(state, id == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY) ||
            !ta_start_frame(state, &state->session.module->functions[state->session.module->definition_driver - 1]))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_frame_top(state)->truth_result = truth_result;
        return true;
    }
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_DIRECT_EVAL)
        return ta_direct_eval(state, &(ta_direct_call){args, frame[0], base, truth_result});
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_GLOBAL_EVAL)
        return ta_indirect_eval(state, &(ta_dynamic_call){args, base, 0, truth_result, {0}});
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_EVALUATE_SCRIPT)
        return ta_evaluate_script(state, &(ta_dynamic_call){args, base, 0, truth_result, {0}});
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_COMPILER_CREATE_REALM)
        return ta_create_realm(state, &(ta_dynamic_call){args, base, 0, truth_result, {0}});
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_REALM_EVAL_SCRIPT) {
        /* Its receiver, the built-in closure's bound state, is the realm's index. */
        if (ta_tag_kind(frame[0].bits) != TA_NUMBER) return ta_language_error(state, TA_ERROR_TYPEERROR, "evalScript of no realm");
        return ta_realm_eval_script(state, &(ta_dynamic_call){args, base, (uint32_t)frame[0].number, truth_result, {0}});
    }
    if (ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT && ta_dynamic_kind(id)) {
        /* A subclass's or Reflect.construct's new target gives the function its prototype. */
        ta_binary64 new_target = {.bits = construct && frame[0].bits != frame[1].bits ? frame[0].bits : 0};
        /* Restartable (CreateDynamicFunction converts every argument before it compiles): a toString
         * of the program's is replayed as the general path below replays one. */
        if (state->replay != NULL)
            return ta_dynamic_function(state, &(ta_dynamic_call){args, base, ta_dynamic_kind(id), truth_result, new_target});
        ta_replay replay = {0};
        uint32_t running = state->hot.status;
        if (shape.replayed && !ta_replay_resume(state, &replay, count)) return false;
        state->replay = &replay;
        bool made = ta_dynamic_function(state, &(ta_dynamic_call){args, base, ta_dynamic_kind(id), truth_result, new_target});
        state->replay = NULL;
        if (made || !replay.requested || state->hot.status != TA_TINYSCRIPT_UNSUPPORTED || state->hot.pending_error) return made;
        state->hot.status = running;
        return ta_replay_start(state, &(ta_replay_request){&replay, frame, count, base, shape, truth_result});
    }
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id == TA_NATIVE_STATIC_OBJECT_FROMENTRIES) {
        /* Object.fromEntries(iterable): each entry defined on a new object (builtins/iterator.ts). */
        ta_binary64 iterable = count ? args.values[0] : ta_pack_value(TA_VOID, 0);
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ITER_FROM_ENTRIES, &iterable, 1, truth_result, TA_RETURN_PLAIN});
    }
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        (id == TA_NATIVE_INTL_LISTFORMAT_FORMAT || id == TA_NATIVE_INTL_LISTFORMAT_FORMATTOPARTS)) {
        ta_binary64 iterable = count ? args.values[0] : ta_pack_value(TA_VOID, 0);
        if (ta_tag_kind(iterable.bits) != TA_VOID && ta_intl_list_iterates(state, frame[0], iterable)) {
            /* StringListFromIterable (builtins/iterator.ts, iterCollect), then the method over the list. */
            const ta_binary64 operands[] = {iterable, {.number = 0}, frame[0], frame[1]};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ITER_COLLECT, operands, 4, truth_result, TA_RETURN_PLAIN});
        }
    }
    if (construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && count) {
        /* A collection or a typed array made from an iterable runs in bytecode (collections.ts, typed-array.ts). */
        ta_native_invocation construction = {frame[0], frame[1], args};
        ta_binary64 undef = ta_pack_value(TA_VOID, 0), source = args.values[0];
        int type = ta_typedarray_type(id);
        if (type >= 0 && ta_typed_iterates(state, source)) { /* builtins/typed-array.ts, taConstruct */
            ta_binary64 prototype = undef;
            if (frame[0].bits != frame[1].bits && !ta_constructor_prototype(state, frame[0], &prototype)) return false;
            const ta_binary64 operands[] = {source, prototype, {.number = type}};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_CONSTRUCT, operands, 3, truth_result, TA_RETURN_PLAIN});
        }
        if (id == TA_NATIVE_GLOBAL_URLSEARCHPARAMS && ta_params_iterates(state, source)) {
            /* The init's values listed (builtins/iterator.ts, iterCollect), then constructed from the list. */
            const ta_binary64 operands[] = {source, {.number = 1}, frame[0], frame[1]};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_ITER_COLLECT, operands, 4, truth_result, TA_RETURN_PLAIN});
        }
        bool collects = id >= TA_NATIVE_GLOBAL_MAP && id <= TA_NATIVE_GLOBAL_WEAKSET;
        bool map = id == TA_NATIVE_GLOBAL_MAP || id == TA_NATIVE_GLOBAL_WEAKMAP;
        if (collects && __builtin_expect(state->hot.has_proxies, 0) && ta_tag_kind(source.bits) != TA_VOID &&
            ta_tag_kind(source.bits) != TA_NULL && ta_proxy_object(state, frame[0])) {
            /* A new target that is a Proxy: its prototype, and so the adder, may be its get trap's. */
            const ta_binary64 operands[] = {frame[1], frame[0], source, ta_pack_value(TA_BOOLEAN, map)};
            state->hot.value_count = base;
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_COLL_CONSTRUCT_FILL, operands, 4, truth_result,
                TA_RETURN_PLAIN});
        }
        ta_collection_source probe = {source, map, false};
        if (collects && !ta_collection_getters(state, &probe)) return false;
        if (collects && (probe.guest || ta_proxy_reached(state, source) || ta_collection_iterates(state, &construction))) {
            if (!ta_invoke_native_constructor(state, &(ta_native_invocation){frame[0], frame[1], {NULL, 0}})) return false;
            ta_binary64 collection = ta_pop_slot(state);
            state->hot.value_count = base;
            /* AddEntriesFromIterable over guest iteration or a guest adder (builtins/collections.ts). */
            const ta_binary64 operands[] = {collection, source, ta_pack_value(TA_BOOLEAN, map)};
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_COLL_FILL, operands, 3, truth_result, TA_RETURN_PLAIN});
        }
    }
    if (construct && id == TA_NATIVE_GLOBAL_PROMISE)
        return ta_promise_native(state, &(ta_promise_native_call){id, frame[0], args, base, truth_result});
    /* A restartable native's conversions that need guest code are replayed from its journal, or
     * asked for, which unwinds it to the replay driver (d-native-coercion-replay). */
    ta_replay replay; /* Set only for a restartable native: other calls pay nothing for it. */
    uint32_t running = state->hot.status;
    bool restartable = id < TA_NATIVE_COUNT && ta_native_restartable[id] && ta_tag_kind(frame[1].bits) == TA_NATIVE && state->replay == NULL;
    /* A constructor whose new target is a Proxy reads its prototype by the get trap, a journaled read
     * (ta_constructor_prototype): any constructor restarts for it. */
    restartable = restartable || (construct && __builtin_expect(state->hot.has_proxies, 0) && ta_tag_kind(frame[1].bits) == TA_NATIVE &&
        state->replay == NULL && ta_proxy_object(state, frame[0]));
    if (__builtin_expect(restartable, 0)) {
        replay = (ta_replay){0};
        if (shape.replayed && !ta_replay_resume(state, &replay, count)) return false;
        state->replay = &replay;
    }
    ta_binary64 date_invoke = ta_pack_value(TA_VOID, 0);
    bool ok = !construct && (id == TA_NATIVE_STATIC_REFLECT_GET || id == TA_NATIVE_STATIC_REFLECT_SET) ?
                  ta_reflect_property(state, (ta_reflect_call){id, args}, &access) :
              !construct && id == TA_NATIVE_PROTO_DATE_TOJSON && ta_tag_kind(frame[1].bits) == TA_NATIVE ?
                  ta_date_to_json_call(state, frame[0], &date_invoke) :
              construct ? ta_invoke_native_constructor(state, &(ta_native_invocation){frame[0], frame[1], args}) :
                          ta_invoke_native(state, &(ta_native_invocation){frame[0], frame[1], args});
    if (__builtin_expect(restartable, 0)) {
        state->replay = NULL;
        /* A typed array's fill that met guest code runs its rest in bytecode (builtins/typed-array.ts). */
        if (!ok && replay.fill.requested && state->hot.status == TA_TINYSCRIPT_UNSUPPORTED && !state->hot.pending_error) {
            state->hot.status = running;
            state->hot.value_count = base;
        {
            /* The rest of the fill, its Gets and conversions guest code (builtins/typed-array.ts). */
            const ta_typed_fill *fill = &replay.fill;
            const ta_binary64 operands[] = {fill->source, fill->target, {.number = fill->index}, {.number = fill->length},
                {.number = fill->offset}, fill->answer, {.number = fill->limit}};
            return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_TA_FILL, operands, 7, truth_result, TA_RETURN_PLAIN});
        }
        }
        /* A slice whose arguments converted here and whose species is not the default: the rest as
         * taSlice, which reads the species after the conversions (23.2.3.27 step 13). */
        if (!ok && replay.slice_requested && state->hot.status == TA_TINYSCRIPT_UNSUPPORTED && !state->hot.pending_error) {
            state->hot.status = running;
            return ta_visit_slice_run(state, &(ta_typed_slice){frame[0], args, base, truth_result}, replay.slice);
        }
        if (!ok && replay.requested && state->hot.status == TA_TINYSCRIPT_UNSUPPORTED && !state->hot.pending_error) {
            state->hot.status = running;
            return ta_replay_start(state, &(ta_replay_request){&replay, frame, count, base, shape, truth_result});
        }
        /* join or toString that met guest code ta_elements_start did not foresee (an element of a nested
         * array that is not dense, say) runs again on the element driver, but only when its replay ran
         * no guest code yet: the driver would run that again. fill too, whose typed array element set
         * to an object converts it at each Set. */
        if (!ok && (id == TA_NATIVE_PROTO_ARRAY_JOIN || id == TA_NATIVE_PROTO_ARRAY_TOSTRING || id == TA_NATIVE_PROTO_ARRAY_FILL) &&
            replay.logged == 0 &&
            state->hot.status == TA_TINYSCRIPT_UNSUPPORTED && !state->hot.pending_error) {
            state->hot.status = running;
            return ta_elements_restart(state, &(ta_iterator_method){id, frame, count, base, truth_result});
        }
    }
    /* A Web native that met guest code reading an argument: the argument converted in bytecode, then
     * the native over it (builtins/web.ts). */
    if (!ok && state->hot.status == TA_TINYSCRIPT_UNSUPPORTED && !state->hot.pending_error && !state->hot.pending &&
        ta_tag_kind(frame[1].bits) == TA_NATIVE && ta_web_kind(id, construct) >= 0) {
        state->hot.status = running;
        return ta_web_start(state, &(ta_web_request){{id, frame, count, base, truth_result}, construct});
    }
    if (ok && ta_tag_kind(date_invoke.bits) != TA_VOID) {
        const ta_binary64 operands[] = {date_invoke, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_PROTO_DATE_TOISOSTRING)};
        state->hot.value_count = base;
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_INVOKE, operands, 2, truth_result, TA_RETURN_PLAIN});
    }
    /* The result, the value a native throws (ta_throw_pending), or a subclass's Date prototype, on top of the stack. */
    ta_binary64 result = ok || state->hot.pending_error == TA_ERROR_THROW_VALUE || state->session.effect_date_result == TA_DATE_SUBCLASS ?
        state->hot.values[state->hot.value_count - 1] : ta_pack_value(TA_VOID, 0);
    bool aggregate = id == TA_NATIVE_GLOBAL_AGGREGATEERROR;
    ta_binary64 absent = ta_pack_value(TA_VOID, 0), deferred = absent;
    ta_binary64 iterable = aggregate && count ? frame[2] : absent;
    unsigned options_index = aggregate ? 2 : 1;
    ta_binary64 options = count > options_index ? args.values[options_index] : absent;
    state->hot.value_count = base;
    if (!ok) {
        if (state->hot.status == TA_TINYSCRIPT_EFFECT || state->hot.status == TA_TINYSCRIPT_NOTIFY) {
            state->session.effect_truth_result = truth_result;
            /* A subclass's new Date() keeps its prototype under the clock's time (ta_date_construct). */
            if (state->session.effect_date_result == TA_DATE_SUBCLASS) state->hot.values[state->hot.value_count++] = result;
        } else if (__builtin_expect(state->hot.pending_error == TA_ERROR_THROW_VALUE, 0))
            state->hot.values[state->hot.value_count++] = result; /* Kept above the call for the unwind. */
        else if (__builtin_expect(state->hot.pending != 0, 0))
            return ta_pending_record(state, &(ta_pending_call){{id, frame[0], count ? args.values[0] : absent,
                                                                count > 1 ? args.values[1] : absent}, truth_result});
        return false;
    }
    if (ta_constructors[ta_constructor_slots[id]].error && id != TA_NATIVE_GLOBAL_SUPPRESSEDERROR &&
        !ta_error_cause(state, (ta_error_options){ta_new_record_at(state, ta_unpack_scalar(result)), options}, &deferred)) return false;
    if (aggregate || deferred.bits != absent.bits) {
        if (!state->session.module->iterable_driver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        double list = 0;
        if (aggregate) {
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            list = ta_pop(state);
            if (!ta_hidden_field(state, ta_new_record_at(state, ta_unpack_scalar(result)), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_ERRORS), .value = ta_pack_value(TA_ARRAY, list)})) return false;
        }
        if (!ta_push_slot(state, iterable) || !ta_push_slot(state, result) || !ta_push_slot(state, deferred) || !ta_push(state, list) ||
            !ta_start_frame(state, &state->session.module->functions[state->session.module->iterable_driver - 1]))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_frame_top(state)->truth_result = truth_result;
        return true;
    }
    if (access.target.bits) {
        if (!ta_enter_accessor(state, &access)) return false;
        ta_frame_top(state)->truth_result = truth_result;
        return true;
    }
    if (!ta_push_slot(state, result)) return false;
    if (!truth_result) return true;
    return ta_boolean_result(state);
}

bool ta_proxy_listing(ta_tinyscript_executor *state, uint32_t op)
{
    ta_binary64 proxy = ta_pop_slot(state);
    uint32_t native = op == TA_INTRINSIC_OBJECT_KEYS ? TA_NATIVE_STATIC_OBJECT_KEYS : op == TA_INTRINSIC_OBJECT_VALUES ?
        TA_NATIVE_STATIC_OBJECT_VALUES : op == TA_INTRINSIC_OBJECT_ENTRIES ? TA_NATIVE_STATIC_OBJECT_ENTRIES : op == TA_INTRINSIC_OBJECT_NAMES ?
        TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYNAMES : op == TA_INTRINSIC_OBJECT_SYMBOLS ? TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYSYMBOLS :
        TA_NATIVE_STATIC_REFLECT_OWNKEYS;
    uint32_t frames = state->session.frame_count;
    if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_push_slot(state, ta_pack_value(TA_NATIVE, native)) ||
        !ta_push_slot(state, proxy) || !ta_push(state, 1) || !ta_call_native(state, (ta_native_frame){.width = 1, .counted = true}))
        return false;
    /* The intrinsic answers an array's handle, the guest body an array: the frame that returns here converts. */
    if (state->session.frame_count > frames) {
        ta_frame_at(state, frames)->return_mode = TA_RETURN_HANDLE;
        return true;
    }
    ta_binary64 answer = ta_pop_slot(state);
    return ta_tag_kind(answer.bits) == TA_ARRAY ? ta_push(state, ta_unpack_scalar(answer)) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A program's JSON.parse or JSON.stringify call: the live member once it is replaced
 * (d-patched-builtins), called with the arguments as written, else the native's work. The intrinsic
 * names how many were written (TA_INTRINSIC_JSON_PARSE and _STRINGIFY one, _PARSE_TWO and
 * _STRINGIFY_TWO two, _STRINGIFY_THREE three); the stack holds them padded to the native's count. The
 * library's bodies call TA_INTRINSIC_JSON_*_LIBRARY. When the work needs guest code (a callable
 * reviver; a replacer, a toJSON or an accessor, for which the serializer answers its null of payload 1
 * having run nothing), the call goes where a generic call of the native goes (ta_call_native):
 * builtins/json.ts (d-native-reentry). */
bool ta_json_call(ta_tinyscript_executor *state, uint16_t intrinsic)
{
    bool parse = intrinsic == TA_INTRINSIC_JSON_PARSE || intrinsic == TA_INTRINSIC_JSON_PARSE_TWO;
    ta_static_call call = {.id = parse ? TA_NATIVE_STATIC_JSON_PARSE : TA_NATIVE_STATIC_JSON_STRINGIFY, .count = parse ? 2u : 3u,
        .written = intrinsic == TA_INTRINSIC_JSON_STRINGIFY_THREE ? 3u :
            intrinsic == TA_INTRINSIC_JSON_PARSE_TWO || intrinsic == TA_INTRINSIC_JSON_STRINGIFY_TWO ? 2u : 1u};
    if (!ta_static_live(state, (ta_static_member){'J', parse ? TA_NATIVE_STATIC_JSON_PARSE : TA_NATIVE_STATIC_JSON_STRINGIFY}, call.live))
        return ta_call_live_static(state, call);
    ta_binary64 arguments[3];
    for (unsigned i = 0; i < call.count; ++i) arguments[i] = state->hot.values[state->hot.value_count - call.count + i];
    if (parse && !ta_callable(arguments[1]) && !ta_object_type(ta_tag_kind(arguments[0].bits))) return ta_parse_json(state);
    if (!parse) {
        if (!ta_stringify_json(state)) return false;
        if (state->hot.values[state->hot.value_count - 1].bits != ta_pack_value(TA_NULL, 1).bits) return true;
        --state->hot.value_count;
    } else state->hot.value_count -= call.count;
    /* The generic call's operands: a receiver, the native, the arguments and how many were written. */
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_push_slot(state, undefined) || !ta_push_slot(state, ta_pack_value(TA_NATIVE, parse ? TA_NATIVE_STATIC_JSON_PARSE :
        TA_NATIVE_STATIC_JSON_STRINGIFY))) return false;
    for (unsigned i = 0; i < call.count; ++i)
        if (!ta_push_slot(state, arguments[i])) return false;
    return ta_push(state, call.written) && ta_call_native(state, (ta_native_frame){.width = call.count, .counted = true});
}

/* The native that paused, run again over its recorded call: its finished engine runs come from the
 * log and the paused one goes on (ta_native_journal), so it takes up where it stopped. Its receiver
 * and arguments stay rooted on the stack while it runs; its result is pushed as ta_call_native's
 * would have been. */
bool ta_native_resume(ta_tinyscript_executor *state)
{
    if (!state->hot.pending) return ta_linked_resume(state); /* Only a compile pauses without one. */
    ta_pending_call pending;
    uint32_t paused = state->hot.pending, base = state->hot.value_count;
    if (!ta_pending_replay(state, &pending) || !ta_push_slot(state, pending.call.receiver) ||
        !ta_push_slot(state, pending.call.argument) || !ta_push_slot(state, pending.call.second)) {
        state->hot.pending = 0;
        return false;
    }
    ta_native_arguments args = {state->hot.values + base + 1, 2};
    bool ok = ta_invoke_native(state, &(ta_native_invocation){state->hot.values[base], ta_pack_value(TA_NATIVE, pending.call.id), args});
    ta_native_journal_end(state); /* Ends a replay the native did not take up. */
    /* The result, or the value a native throws (ta_throw_pending), on top of the stack. */
    ta_binary64 result = ok || state->hot.pending_error == TA_ERROR_THROW_VALUE ?
        state->hot.values[state->hot.value_count - 1] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = base;
    if (state->hot.pending == paused) state->hot.pending = 0; /* Not paused again: the object is done. */
    if (!ok) return state->hot.pending ? ta_pending_record(state, &pending) : false;
    if (!ta_push_slot(state, result)) return false;
    return !pending.truth_result || ta_boolean_result(state);
}

/* The privileged intrinsics of the block 576 to 607 (p6-strict-runtime). */
bool ta_strict_runtime_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    switch (intrinsic) {
    case TA_INTRINSIC_P6R_REALM_ARRAY: { /* p6r_realm_array(array): the array, of the running guest realm's Array.prototype. */
        ta_binary64 value = *ta_peek(state, 0);
        const ta_object *object = ta_tag_kind(value.bits) == TA_ARRAY ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_ARRAY) : NULL;
        if (object && !object->value.array->prototype.bits) ta_realm_array_prototype(state, object->value.array);
        return true;
    }
    case TA_INTRINSIC_P6R_FUNCTION_REALM: /* p6r_function_realm(f): f, or GetFunctionRealm's TypeError for a revoked Proxy. */
        return ta_function_realm_live(state, *ta_peek(state, 0));
    case TA_INTRINSIC_P6R_LINK_CLASS: { /* p6r_link_class(reference, parent, inherited): reference, the class linked. */
        ta_binary64 inherited = ta_pop_slot(state), parent = ta_pop_slot(state), reference = ta_pop_slot(state);
        if (ta_tag_kind(reference.bits) != TA_NUMBER) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_class_linked(state, &(ta_class_link){reference.number, parent, inherited});
    }
    case TA_INTRINSIC_P6R_BIND: { /* p6r_bind(target, prototype, list, [length, name]): the bound function, list its this and arguments. */
        ta_binary64 label = ta_pop_slot(state), list = ta_pop_slot(state), prototype = ta_pop_slot(state), target = ta_pop_slot(state);
        const ta_array *made = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
        const ta_array *pair = ta_tag_kind(label.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(label)) : NULL;
        if (!made || !pair || made->sparse || pair->sparse || pair->count != 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 length = {.bits = ta_array_slots(pair)[0]}, name = {.bits = ta_array_slots(pair)[1]};
        /* The list stays on the stack, rooted, while the bound function is made. */
        if (!ta_push_slot(state, list) || !ta_push_slot(state, label)) return false;
        bool bound = ta_bound_create(state, &(ta_bound_spec){target, prototype, length.number, name,
            {(const ta_binary64 *)made->values, made->count}});
        if (!bound) return false;
        ta_binary64 result = ta_pop_slot(state);
        ta_drop(state, 2);
        return ta_push_slot(state, result);
    }
    case TA_INTRINSIC_P6R_BUILTIN_FLAGS: { /* p6r_builtin_flags(rx): whether Get(rx, "flags") reaches the built-in flags getter. */
        ta_binary64 rx = ta_pop_slot(state);
        ta_key key = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
        uint64_t raw = ta_tag_prefix(TA_VOID);
        if (ta_tag_kind(rx.bits) == TA_RECORD) ta_chain_lookup(state, (ta_key_query){rx, &key}, &raw);
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, raw == ta_tag_prefix(0) + TA_REGEX_FLAGS_GETTER));
    }
    case TA_INTRINSIC_P6R_REFERENCE_ERROR: { /* p6r_reference_error(message): throws a ReferenceError of the running realm. */
        ta_binary64 message = ta_pop_slot(state);
        if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_REFERENCEERROR, {&message, 1}, ta_pack_value(TA_VOID, 0)})) return false;
        return ta_throw_pending(state, ta_pop_slot(state));
    }
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
