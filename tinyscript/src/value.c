/* Value semantics: type tests, string and numeric conversion, equality, relational, arithmetic and
 * bitwise operators on dynamic values. */
#include "runtime.h"

/* Resolve references in the invocation that owns the tagged word. Forged
 * words from independently produced WASM take the usual trap path. */
bool ta_value_test(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 right = state->hot.values[--state->hot.value_count];
    bool comparing = intrinsic == TA_INTRINSIC_VALUE_EQUAL;
    ta_binary64 left = comparing ? state->hot.values[--state->hot.value_count] : right;
    uint8_t type = ta_tag_kind(left.bits);
    if (comparing && type != ta_tag_kind(right.bits)) return ta_push(state, 0);
    double a = ta_unpack_scalar(left);
    double b = ta_unpack_scalar(right);
    bool result;
    switch (type) {
        case TA_VOID: case TA_NULL:
            if (a != 0 || b != 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing;
            break;
        case TA_BOOLEAN:
            if ((a != 0 && a != 1) || (b != 0 && b != 1)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? a == b : a != 0;
            break;
        case TA_NUMBER: result = comparing ? a == b : a != 0 && a == a; break;
        case TA_BIGINT: {
            const ta_bigint *x = ta_bigint_at(state, a);
            const ta_bigint *y = comparing ? ta_bigint_at(state, b) : x;
            if (x == NULL || y == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? ta_bigint_compare(x, y) == 0 : x->count != 0;
            break;
        }
        case TA_STRING: {
            ta_string_view x, y;
            if (!ta_string_view_at(state, a, &x) || (comparing && !ta_string_view_at(state, b, &y)))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? ta_equal(x.units, y.units) : x.units.length != 0;
            break;
        }
        default:
            if (!ta_identity_valid(state, type, a) || (comparing && !ta_identity_valid(state, type, b)))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = !comparing || a == b;
            break;
    }
    return ta_push(state, result);
}

bool ta_boolean_result(ta_tinyscript_executor *state)
{
    return ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH) &&
        ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
}

bool ta_tagged_yield(const ta_tinyscript_executor *state)
{
    return state->hot.status == TA_TINYSCRIPT_SUSPENDED &&
        (state->session.pending_intrinsic == TA_INTRINSIC_YIELD_VALUE || state->session.pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE);
}

ta_binary64 ta_terminal_value(const ta_tinyscript_executor *state)
{
    if (!state->session.effect.has_result) return (ta_binary64){.bits = ta_tag_prefix(TA_VOID)};
    if (state->session.result_type == TA_DYNAMIC || ta_tagged_yield(state)) return (ta_binary64){.bits = state->session.result_bits};
    return ta_pack_value(state->session.result_type == TA_F32 ? TA_NUMBER : state->session.result_type, state->session.effect.number);
}

typedef struct ta_join_frame {
    struct ta_join_frame *parent;
    const ta_array *array;
    const ta_record *error;
    uint32_t next;
    size_t start, after_name;
} ta_join_frame;

/* A field of an error and the string it reads as when the error has none. */
typedef struct {
    int32_t name;
    int32_t fallback;
} ta_error_part;

/* An error's name or message for Error.prototype.toString; a DOMException's come from its record. */
static ta_binary64 ta_error_field(const ta_tinyscript_executor *state, const ta_record *record, ta_error_part part)
{
    ta_key key = ta_fixed_key(part.name);
    ta_binary64 field;
    if (!ta_record_lookup(state, (ta_record_key){record, &key}, &field.bits) || ta_tag_kind(field.bits) == TA_VOID) return ta_pack_value(TA_STRING, part.fallback);
    if (__builtin_expect(ta_tag_kind(field.bits) == TA_ACCESSOR, 0)) ta_exception_field(state, ta_pack_value(TA_RECORD, record->identity), &field);
    return field;
}

/* Whether an error's name or message resolves to a guest accessor (not a DOMException native
 * accessor, which ta_error_field already answers in C). */
static bool ta_error_has_accessor(const ta_tinyscript_executor *state, const ta_record *record)
{
    if (!state->hot.has_guest_accessors) return false;
    return ta_tag_kind(ta_error_field(state, record, (ta_error_part){TA_FIELD_NAME, INT32_MIN}).bits) == TA_ACCESSOR ||
        ta_tag_kind(ta_error_field(state, record, (ta_error_part){TA_FIELD_MESSAGE, INT32_MIN}).bits) == TA_ACCESSOR;
}

const ta_binary64 *ta_boxed_primitive(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || !object->value.ordinary.boxed || object->value.ordinary.brand == TA_BRAND_DATE ||
        object->value.ordinary.brand == TA_BRAND_COLLECTION || object->value.ordinary.brand == TA_BRAND_FINALIZATION ||
        object->value.ordinary.brand == TA_BRAND_ITERATOR_HELPER || object->value.ordinary.brand == TA_BRAND_INTL ||
        object->value.ordinary.brand == TA_BRAND_DISPOSABLE || object->value.ordinary.brand == TA_BRAND_ASYNC_DISPOSABLE) return NULL;
    return &((const ta_boxed_record *)object->value.ordinary.record)->primitive;
}

/* Wrapper methods use the private primitive slot. Inheriting from a
 * wrapper prototype grants its methods without granting its brand. */
bool ta_primitive_receiver(ta_tinyscript_executor *state, ta_binary64 *value, uint8_t expected)
{
    const ta_binary64 *boxed = ta_boxed_primitive(state, *value);
    if (boxed) *value = *boxed;
    return ta_tag_kind(value->bits) == expected || ta_language_error(state, TA_ERROR_TYPEERROR,
        expected == TA_NUMBER ? "Number method requires a Number receiver" :
        expected == TA_STRING ? "String method requires a String receiver" :
        expected == TA_SYMBOL ? "Symbol method requires a Symbol receiver" :
        expected == TA_BOOLEAN ? "Boolean method requires a Boolean receiver" : "BigInt method requires a BigInt receiver");
}

/* RegExp.prototype.toString as ToPrimitive meets it: "/" + source + "/" + flags, each read through
 * the record's chain. A guest getter or an object in either is not run here: false. */
static bool ta_regexp_record_text(ta_tinyscript_executor *state, const ta_record *record, ta_binary64 *result)
{
    ta_binary64 receiver = ta_pack_value(TA_RECORD, record->identity);
    uint64_t parts[2];
    for (unsigned index = 0; index < 2; ++index) {
        ta_key key = ta_fixed_key(index ? TA_FIELD_REGEX_FLAGS : TA_FIELD_REGEX_SOURCE);
        parts[index] = ta_pack_value(TA_VOID, 0).bits;
        ta_record_lookup(state, (ta_record_key){record, &key}, &parts[index]);
        if (!ta_read_getter(state, receiver, &parts[index])) return false;
        uint8_t kind = ta_tag_kind(parts[index]);
        if (kind == 0 || kind == TA_ACCESSOR || kind == TA_SYMBOL || ta_object_type(kind)) return false;
    }
    uint32_t first = ta_stack_depth(state);
    double slash = (double)INT32_MIN + 1 + '/';
    if (!ta_push(state, slash) || !ta_value_string(state, (ta_binary64){.bits = parts[0]}) ||
        !ta_push(state, slash) || !ta_value_string(state, (ta_binary64){.bits = parts[1]}) ||
        !ta_join_text_parts(state, first)) return false;
    *result = ta_pop_slot(state);
    return true;
}

/* Whether the method of the key found on value's chain is the native id. */
static bool ta_chain_native(const ta_tinyscript_executor *state, ta_binary64 value, unsigned id)
{
    ta_key key = ta_native_key(id);
    ta_binary64 raw = {.bits = ta_tag_prefix(TA_VOID)};
    ta_chain_lookup(state, (ta_key_query){value, &key}, &raw.bits);
    /* A guest realm's toString, valueOf or join is the built-in: on a callable or an array it throws
     * nothing, so it answers the same in any realm. */
    return ta_realm_native_target(state, raw).bits == ta_pack_value(TA_NATIVE, id).bits;
}

/* Whether ToPrimitive of an array or a function runs only the built-in methods this file answers
 * for: no @@toPrimitive on its chain, the built-in valueOf unless the hint is string (OrdinaryToPrimitive
 * tries it first otherwise), the built-in toString, and for an array the built-in join that its toString
 * calls. The operators run a method of the program's on a guest frame (ta_guest_conversion); a native
 * that meets one refuses it (ta_builtin_conversion): a native calls no guest code. */
static bool ta_conversion_methods(const ta_tinyscript_executor *state, ta_binary64 value, ta_primitive_hint hint)
{
    bool array = ta_tag_kind(value.bits) == TA_ARRAY;
    if ((!array && !ta_callable(value)) || ta_proxy_object(state, value)) return true; /* A Proxy: ta_proxy_primitive. */
    const ta_array *elements = array ? ta_array_at(state, ta_unpack_scalar(value)) : NULL;
    const ta_hot_state *hot = ta_hot_view(state);
    /* An index getter of its own or of an array on its chain (Array.prototype) is guest code in join
     * (builtins/array.ts): an accessor under a name marks an array too. */
    for (ta_binary64 holder = value; elements && hot->has_guest_accessors && ta_tag_kind(holder.bits) == TA_ARRAY; holder = ta_parent_ref(state, holder)) {
        const ta_array *held = ta_array_at(state, ta_unpack_scalar(holder));
        if (!held || held->has_own_accessors) return false;
    }
    if (elements && !elements->sparse && ta_cache_epoch_valid(hot, hot->array_methods.epoch) &&
        hot->array_methods.parent == ta_array_parent(state, elements))
        return hint == TA_HINT_STRING ? hot->array_methods.string : hot->array_methods.other;
    ta_key special = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
    uint64_t exotic = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){value, &special}, &exotic);
    return (ta_tag_kind(exotic) == TA_VOID || ta_tag_kind(exotic) == TA_NULL) &&
        (hint == TA_HINT_STRING || ta_chain_native(state, value, TA_NATIVE_VALUEOF)) &&
        ta_chain_native(state, value, array ? TA_NATIVE_PROTO_ARRAY_TOSTRING : TA_NATIVE_PROTO_FUNCTION_TOSTRING) &&
        (!array || ta_chain_native(state, value, TA_NATIVE_PROTO_ARRAY_JOIN));
}

/* Whether the method of the key found on value's chain is guest code: a function or an accessor (a
 * Proxy met on the chain is one). */
static bool ta_chain_guest(const ta_tinyscript_executor *state, ta_binary64 value, ta_key key)
{
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){value, &key}, &raw);
    return ta_tag_kind(raw) == TA_FUNCTION || ta_tag_kind(raw) == TA_ACCESSOR;
}

bool ta_text_guest(const ta_tinyscript_executor *state, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (!ta_object_type(kind)) return false;
    if (ta_proxy_object(state, value)) return true;
    if (kind == TA_ARRAY || ta_callable(value)) {
        if (!ta_conversion_methods(state, value, TA_HINT_STRING)) return true;
        const ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(value)) : NULL;
        for (uint32_t i = 0; array && !array->sparse && i < array->count && i < array->length; ++i)
            if (ta_object_type(ta_tag_kind(array->values[i]))) return true;
        return false;
    }
    return ta_chain_guest(state, value, ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE)) ||
        ta_chain_guest(state, value, ta_native_key(TA_NATIVE_TOSTRING)) || ta_chain_guest(state, value, ta_native_key(TA_NATIVE_VALUEOF));
}

bool ta_elements_text_guest(const ta_tinyscript_executor *state, const ta_array *array)
{
    if (!array || array->sparse) return false;
    const uint64_t *values = array->values;
    uint32_t count = array->count < array->length ? array->count : array->length;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t kind = ta_tag_kind(values[i]);
        if (kind != TA_STRING && kind != TA_NUMBER && ta_text_guest(state, (ta_binary64){.bits = values[i]})) return true;
    }
    return false;
}

/* ta_conversion_methods, and for an array no element whose ToString in its join is guest code. */
static bool ta_conversion_builtin(const ta_tinyscript_executor *state, ta_binary64 value, ta_primitive_hint hint)
{
    if (!ta_conversion_methods(state, value, hint)) return false;
    if (ta_tag_kind(value.bits) != TA_ARRAY || ta_proxy_object(state, value)) return true;
    return !ta_elements_text_guest(state, ta_array_at(state, ta_unpack_scalar(value)));
}

bool ta_guest_conversion(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return !ta_conversion_builtin(state, value, TA_HINT_DEFAULT);
}

/* A failed ta_record_primitive traps, unless it refused a guest conversion method by name or a
 * native method threw (Date.prototype.valueOf on an object that is no Date). */
static bool ta_primitive_refused(ta_tinyscript_executor *state)
{
    return state->hot.status == TA_TINYSCRIPT_UNSUPPORTED || state->hot.pending_error ? false : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A conversion that needs guest code, met by a native: the primitive a restartable native's journal
 * logged for it at the cursor, or the request for it, which unwinds the native's C call to the replay
 * driver (d-native-coercion-replay); for any other native, refused. The journal's object must be
 * this one: a native whose replay meets other objects is not deterministic. Exotic: the conversion
 * is the object's @@toPrimitive, else its valueOf or toString. */
typedef struct { ta_binary64 object; ta_primitive_hint hint; bool exotic; } ta_replayed_conversion;

static bool ta_primitive_replayed(ta_tinyscript_executor *state, const ta_replayed_conversion *conversion, ta_binary64 *result)
{
    const char *reason = conversion->exotic ? "converting an object whose Symbol.toPrimitive is guest code, where no guest frame runs it" :
        "converting an object whose conversion method is guest code, where no guest frame runs it";
    ta_replay *replay = state->replay;
    if (replay == NULL) return ta_unsupported(state, reason);
    ta_binary64 object = conversion->object;
    if (replay->cursor < replay->logged) {
        const ta_array *journal = ta_array_at(state, replay->journal);
        uint32_t at = replay->first + 2u * replay->cursor++;
        if (journal == NULL || journal->values[at] != object.bits) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        result->bits = journal->values[at + 1];
        return true;
    }
    if (replay->closed) return ta_unsupported(state, reason);
    replay->requested = true;
    replay->object = object;
    replay->hint = (uint8_t)conversion->hint;
    replay->exotic = conversion->exotic;
    return ta_unsupported(state, reason);
}

/* ToPrimitive of an array or a function: its built-in conversion leaves *value as it is, for the
 * caller's text; one that runs guest code is replayed as a record's is, *value then its primitive. */
static bool ta_builtin_conversion(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint)
{
    const ta_array *array = ta_tag_kind(value->bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(*value)) : NULL;
    ta_hot_state *hot = ta_hot(state);
    if (array && !array->sparse && !ta_proxy_object(state, *value) &&
        (!ta_cache_epoch_valid(hot, hot->array_methods.epoch) || hot->array_methods.parent != ta_array_parent(state, array))) {
        /* Its prototype's conversion methods, remembered for the arrays that inherit from it. */
        hot->array_methods.epoch = 0;
        bool string = ta_conversion_methods(state, *value, TA_HINT_STRING), other = ta_conversion_methods(state, *value, TA_HINT_DEFAULT);
        hot->array_methods.string = string;
        hot->array_methods.other = other;
        hot->array_methods.parent = ta_array_parent(state, array);
        hot->array_methods.epoch = ta_chain_epoch(hot, (uint32_t)hot->array_methods.parent);
    }
    if (ta_conversion_builtin(state, *value, hint)) return true;
    ta_key special = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
    uint64_t exotic = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){*value, &special}, &exotic);
    bool exotic_method = ta_tag_kind(exotic) != TA_VOID && ta_tag_kind(exotic) != TA_NULL;
    return ta_primitive_replayed(state, &(ta_replayed_conversion){*value, hint, exotic_method}, value);
}

/* A guest realm's function object for a built-in conversion method, as the built-in where running it
 * here is not observable: in the running realm, or Object.prototype's toString and valueOf, which
 * throw nothing on an object. Any other method word as it is. */
static uint64_t ta_conversion_native(const ta_tinyscript_executor *state, uint64_t method)
{
    ta_binary64 found = {.bits = method}, target = ta_realm_native_target(state, found);
    if (target.bits == method) return method;
    bool generic = target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_TOSTRING).bits || target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_VALUEOF).bits;
    return generic || ta_running_native(state, found).bits == target.bits ? target.bits : method;
}

/* ToPrimitive by @@toPrimitive (exotic) or, else, OrdinaryToPrimitive, when the methods are natives. */
static bool ta_primitive_by_methods(ta_tinyscript_executor *state, ta_primitive_call call)
{
    const ta_record *record = call.record;
    ta_primitive_hint hint = call.hint;
    uint64_t method = ta_conversion_native(state, call.method);
    ta_binary64 *result = call.result;
    bool exotic = method != ta_tag_prefix(TA_VOID) && method != ta_tag_prefix(TA_NULL);
    if (exotic && method == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_DATE_TOPRIMITIVE).bits) {
        /* Date.prototype[@@toPrimitive] is OrdinaryToPrimitive with string first but for a number hint. */
        exotic = false;
        if (hint != TA_HINT_NUMBER) hint = TA_HINT_STRING;
    }
    for (unsigned attempt = 0; attempt < (exotic ? 1u : 2u); ++attempt) {
        if (!exotic) {
            unsigned id = ((hint == TA_HINT_STRING) != (attempt != 0)) ? TA_NATIVE_TOSTRING : TA_NATIVE_VALUEOF;
            ta_key name = ta_native_key(id);
            if (!ta_record_lookup(state, (ta_record_key){record, &name}, &method)) continue;
            method = ta_conversion_native(state, method);
            /* A guest method is called on a guest frame: a native conversion that skipped it would
             * answer without the object's own valueOf or toString, so it is refused instead. */
            if (ta_tag_kind(method) == TA_FUNCTION || ta_tag_kind(method) == TA_ACCESSOR)
                return ta_primitive_replayed(state, &(ta_replayed_conversion){ta_pack_value(TA_RECORD, record->identity), hint, false}, result);
            if (ta_tag_kind(method) != TA_NATIVE) continue;
        } else if (ta_tag_kind(method) == TA_FUNCTION || ta_tag_kind(method) == TA_ACCESSOR)
            /* @@toPrimitive is guest code, refused as a guest valueOf or toString is. */
            return ta_primitive_replayed(state, &(ta_replayed_conversion){ta_pack_value(TA_RECORD, record->identity), hint, true}, result);
        else if (ta_tag_kind(method) != TA_NATIVE) /* GetMethod (7.3.11): a value that is not callable. */
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.toPrimitive is not a function");
        switch ((uint32_t)method) {
            case TA_NATIVE_PROTO_SYMBOL_VALUEOF: case TA_NATIVE_PROTO_SYMBOL_TOSTRING: case TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE:
            case TA_NATIVE_PROTO_BOOLEAN_VALUEOF: case TA_NATIVE_PROTO_BOOLEAN_TOSTRING:
            case TA_NATIVE_PROTO_STRING_TOSTRING: case TA_NATIVE_PROTO_STRING_VALUEOF:
            case TA_NATIVE_PROTO_NUMBER_TOSTRING: case TA_NATIVE_PROTO_BIGINT_TOSTRING:
            case TA_NATIVE_PROTO_NUMBER_VALUEOF: case TA_NATIVE_PROTO_BIGINT_VALUEOF: {
                uint32_t id = (uint32_t)method;
                *result = ta_pack_value(TA_RECORD, record->identity);
                if (!ta_primitive_receiver(state, result, (uint8_t)ta_native_method_at(id)->owner)) return false; /* A primitive tag kind. */
                if (id == TA_NATIVE_PROTO_SYMBOL_TOSTRING || id == TA_NATIVE_PROTO_BOOLEAN_TOSTRING || id == TA_NATIVE_PROTO_NUMBER_TOSTRING || id == TA_NATIVE_PROTO_BIGINT_TOSTRING)
                    *result = ta_pack_value(TA_BOXED_PRIMITIVE_TEXT, record->identity);
                return true;
            }
            case TA_NATIVE_VALUEOF: break; /* The receiver is still an object. */
            case TA_NATIVE_ERROR_TOSTRING:
                if (__builtin_expect(ta_error_has_accessor(state, record), 0))
                    return ta_primitive_replayed(state, &(ta_replayed_conversion){ta_pack_value(TA_RECORD, record->identity), hint, false}, result);
                *result = ta_pack_value(TA_ERROR_TEXT, record->identity);
                return true;
            case TA_NATIVE_TOSTRING: *result = ta_pack_value(TA_OBJECT_TAG_TEXT, record->identity); return true;
            case TA_NATIVE_PROTO_REGEXP_TOSTRING: return ta_regexp_record_text(state, record, result);
            case TA_NATIVE_PROTO_DATE_TOSTRING: case TA_NATIVE_PROTO_DATE_VALUEOF:
                return ta_date_primitive(state, &(ta_primitive_call){record, hint, method, result});
            case TA_NATIVE_PROTO_ARRAY_TOSTRING: /* %TypedArray%.prototype.toString is Array.prototype.toString. */
                if (!ta_typed_indices(record) || !ta_typedarray_text(state, record)) return false;
                *result = ta_pop_slot(state);
                return true;
            case TA_NATIVE_ISPROTOTYPEOF: *result = ta_pack_value(TA_BOOLEAN, 0); return true;
            case TA_NATIVE_PROPERTYISENUMERABLE: case TA_NATIVE_HASOWNPROPERTY: {
                static const uint8_t def[] = "d\0e\0f\0a\0u\0l\0t";
                ta_bytes units = exotic && hint == TA_HINT_DEFAULT ? (ta_bytes){def, sizeof def} :
                    ta_type_name_units(!exotic ? TA_NAME_UNDEFINED : hint == TA_HINT_STRING ? TA_NAME_STRING : TA_NAME_NUMBER);
                ta_key key = {.type = TA_STRING, .tail = units};
                const ta_key *stored = ta_own_key(record, &key);
                *result = ta_pack_value(TA_BOOLEAN, stored && ((uint32_t)method != TA_NATIVE_PROPERTYISENUMERABLE || !stored->hidden));
                return true;
            }
            default:
                if (ta_temporal_native((uint32_t)method)) return ta_temporal_primitive(state, &(ta_primitive_call){record, hint, method, result});
                return false;
        }
    }
    return false;
}

/* ToPrimitive that ta_primitive_by_methods left with no value, status or error: neither method
 * callable is a TypeError (OrdinaryToPrimitive, 7.1.1.1 step 6); a method that converts nothing here
 * (a native such as URL.prototype.toString) is called on a restartable native's replay driver, as a
 * guest one is, *value then its primitive; any other native refuses it. */
static bool ta_primitive_unconverted(ta_tinyscript_executor *state, const ta_primitive_call *call)
{
    const ta_record *record = call->record;
    uint32_t status = state->hot.status;
    if (state->hot.pending_error || status == TA_TINYSCRIPT_UNSUPPORTED || status == TA_TINYSCRIPT_TRAP || status == TA_TINYSCRIPT_LIMIT)
        return false;
    for (unsigned id = TA_NATIVE_TOSTRING, attempt = 0; attempt < 2; ++attempt, id = TA_NATIVE_VALUEOF) {
        ta_key name = ta_native_key(id);
        uint64_t method = ta_tag_prefix(TA_VOID);
        /* Object.prototype.valueOf answers the object itself, which OrdinaryToPrimitive passes over. */
        if (ta_record_lookup(state, (ta_record_key){record, &name}, &method) && ta_callable((ta_binary64){.bits = method}) &&
            method != ta_pack_value(TA_NATIVE, TA_NATIVE_VALUEOF).bits)
            return ta_primitive_replayed(state, &(ta_replayed_conversion){ta_pack_value(TA_RECORD, record->identity),
                call->hint == TA_HINT_TEXT ? TA_HINT_STRING : call->hint, false}, call->result);
    }
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert object to primitive value");
}

bool ta_record_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint)
{
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(*value));
    if (!record) return false;
    ta_key special = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, (ta_record_key){record, &special}, &method);
    ta_primitive_call call = {record, hint, method, value};
    return ta_primitive_by_methods(state, call) || ta_primitive_unconverted(state, &call);
}

bool ta_ordinary_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint)
{
    if (ta_tag_kind(value->bits) != TA_RECORD) return ta_binary_primitive(state, value, hint);
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(*value));
    if (!record) return false;
    ta_primitive_call call = {record, hint, ta_tag_prefix(TA_VOID), value};
    if (!ta_primitive_by_methods(state, call)) return ta_primitive_unconverted(state, &call);
    uint8_t kind = ta_tag_kind(value->bits);
    if (kind != TA_OBJECT_TAG_TEXT && kind != TA_ERROR_TEXT && kind != TA_BOXED_PRIMITIVE_TEXT) return true;
    if (!ta_value_string(state, *value)) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* BuiltinBrand and @@toStringTag are distinct. Map, Symbol and iterator
 * prototypes supply their own tag before a change to Object.prototype can
 * be observed; ordinary objects and arrays consult their actual chain. */
/* An object's builtin tag (20.1.3.6 steps 4 to 14, the name before @@toStringTag), with *custom the
 * value of @@toStringTag its chain holds (undefined for none): NULL where the kind has no tag. */
static const char *ta_builtin_tag(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *found)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    uint64_t custom = ta_tag_prefix(TA_VOID);
    const char *name;
    switch (kind) {
        case TA_RECORD: {
            const ta_object *object = ta_object_at(state, ref, TA_OBJECT_RECORD);
            if (!object) return NULL;
            ta_record_lookup(state, (ta_record_key){object->value.ordinary.record, &key}, &custom);
            name = object->value.ordinary.error ? "Error" : object->value.ordinary.regexp ? "RegExp" :
                object->value.ordinary.brand == TA_BRAND_ARGUMENTS ? "Arguments" :
                object->value.ordinary.brand == TA_BRAND_DATE ? "Date" : "Object"; /* A typed array's name is its getter's. */
            if (object->value.ordinary.boxed && object->value.ordinary.brand == TA_BRAND_NONE) {
                uint8_t primitive = ta_tag_kind(((const ta_boxed_record *)object->value.ordinary.record)->primitive.bits);
                if (primitive == TA_BOOLEAN) name = "Boolean";
                if (primitive == TA_NUMBER) name = "Number";
                if (primitive == TA_STRING) name = "String";
            }
            break;
        }
        case TA_ARRAY: {
            const ta_array *array = ta_array_at(state, ref);
            if (!array) return NULL;
            ta_array_lookup(state, (ta_array_key){array, &key}, &custom);
            name = "Array";
            break;
        }
        case TA_ITERATOR: {
            const ta_object *object = ta_iterator_object(state, ref);
            if (!object) return NULL;
            const ta_iterator *it = object->value.iterator;
            uint32_t record = it->properties ? it->properties : state->hot.well_known[TA_WELL_KNOWN_ITERATOR_SPECIES + ta_iterator_family(it)];
            if (record) {
                ta_record_lookup(state, (ta_record_key){ta_record_at(state, record), &key}, &custom);
                name = "Object";
            } else {
                name = it->source == TA_REGEXPSTRING ? "RegExp String Iterator" :
                    it->array_like || it->source == TA_ARRAY ? "Array Iterator" : it->source == TA_SET ? "Set Iterator" :
                    it->source == TA_MAP ? "Map Iterator" : "String Iterator";
            }
            break;
        }
        case TA_VOID: name = "Undefined"; break;
        case TA_NULL: name = "Null"; break;
        case TA_BOOLEAN: case TA_NUMBER: case TA_STRING: case TA_BIGINT: case TA_SYMBOL: {
            uint32_t prototype = kind == TA_BOOLEAN ? state->hot.well_known[TA_WELL_KNOWN_BOOLEAN_PROTOTYPE] : kind == TA_NUMBER ? state->hot.well_known[TA_WELL_KNOWN_NUMBER_PROTOTYPE] :
                kind == TA_STRING ? state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE] : kind == TA_BIGINT ? state->hot.well_known[TA_WELL_KNOWN_BIGINT_PROTOTYPE] : state->hot.well_known[TA_WELL_KNOWN_SYMBOL_PROTOTYPE];
            bool named_by_tag = kind == TA_BIGINT || kind == TA_SYMBOL;
            if (prototype || !named_by_tag)
                ta_record_lookup(state, (ta_record_key){prototype ? ta_record_at(state, prototype) : state->hot.root, &key}, &custom);
            name = kind == TA_BOOLEAN ? "Boolean" : kind == TA_NUMBER ? "Number" : kind == TA_STRING ? "String" :
                prototype ? "Object" : kind == TA_SYMBOL ? "Symbol" : "BigInt";
            break;
        }
        /* No builtin tag of their own (20.1.3.6): the name is their prototype's @@toStringTag. */
        case TA_WEAK_REF: case TA_MAP: case TA_SET: case TA_WEAK_MAP: case TA_WEAK_SET:
            ta_chain_lookup(state, (ta_key_query){receiver, &key}, &custom);
            name = "Object";
            break;
        case TA_NAMESPACE: custom = ta_pack_value(TA_STRING, TA_FIELD_MODULE).bits; name = "Module"; break;
        case TA_FUNCTION: {
            /* A generator's or an async function's prototype carries its tag (GeneratorFunction,
             * AsyncFunction, AsyncGeneratorFunction): read through the function's own record, made
             * at its first use; a plain function's chain names none above Object.prototype. */
            uint8_t callable = ta_function_info(state, receiver).callable_kind;
            if (callable == TA_JS_GENERATOR || callable == TA_JS_ASYNC || callable == TA_JS_ASYNC_GENERATOR) {
                ta_binary64 properties = receiver;
                if (!ta_function_properties(state, &properties)) return NULL;
                const ta_object *object = ta_object_at(state, ta_unpack_scalar(properties), TA_OBJECT_RECORD);
                if (!object) return NULL;
                ta_record_lookup(state, (ta_record_key){object->value.ordinary.record, &key}, &custom);
            } else ta_chain_lookup(state, (ta_key_query){receiver, &key}, &custom); /* Its own, then its chain's. */
            name = "Function";
            break;
        }
        default:
            ta_record_lookup(state, (ta_record_key){state->hot.root, &key}, &custom);
            switch (kind) {
                case TA_NATIVE: name = "Function"; break;
                default: return NULL;
            }
    }
    *found = custom;
    return name;
}

bool ta_write_object_tag(ta_tinyscript_executor *state, ta_binary64 receiver, ta_writer *writer)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    uint64_t custom;
    const char *name = ta_builtin_tag(state, receiver, &custom);
    if (!name) return false;
    if (ta_tag_kind(custom) == TA_ACCESSOR) {
        /* %TypedArray%.prototype's getter answers a typed array's name, and undefined for any other
         * receiver, whose builtin tag name is.
         * Iterator.prototype's answers "Iterator" for every receiver. Any other accessor runs its
         * getter on ToObject(this) via replay (20.1.3.6). */
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, custom, &pair)) return false;
        if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ITERATOR_TOSTRINGTAG).bits) {
            name = "Iterator";
            custom = ta_tag_prefix(TA_VOID);
        } else if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG).bits) {
            custom = ta_tag_prefix(TA_VOID);
            const ta_object *object = kind == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD) : NULL;
            if (object && object->value.ordinary.brand == TA_BRAND_UINT8ARRAY) name = ta_typedarray_name(object->value.ordinary.record);
        } else {
            ta_binary64 target = receiver;
            if (!ta_object_type(kind)) {
                if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
                target = ta_pop_slot(state);
            }
            ta_binary64 got = ta_pack_value(TA_VOID, 0);
            if (!ta_replay_getter(state, &(ta_getter_read){custom, target, "an @@toStringTag accessor, whose getter is not run here"}, &got))
                return false;
            custom = got.bits;
        }
    }
    ta_write_ascii_units(writer, ta_text("[object "));
    if (ta_tag_kind(custom) == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = custom}), &text)) return false;
        ta_write(writer, text.units);
    } else ta_write_ascii_units(writer, ta_text(name));
    ta_write_ascii_units(writer, ta_text("]"));
    return true;
}

static bool ta_write_callable_text(ta_tinyscript_executor *state, ta_binary64 receiver, ta_writer *writer)
{
    ta_bytes name = {0};
    receiver = ta_realm_native_target(state, receiver); /* A guest realm's built-in reads as the built-in. */
    if (ta_tag_kind(receiver.bits) == TA_NATIVE) {
        uint32_t id = (uint32_t)receiver.bits;
        if (!id || id >= TA_NATIVE_COUNT) return false;
        name = ta_text(ta_native_method_at(id)->name);
    } else if (!ta_bound_at(state, receiver)) {
        ta_bytes source = ta_function_info(state, receiver).source;
        if (source.length) {
            ta_buffer *out = writer->output;
            ta_buffer tail = {out->data + out->length, out->capacity - out->length, 0};
            ta_tinyscript_status status = ta_tinyscript_decode_utf8(source, &tail);
            if (status == TA_TINYSCRIPT_LIMIT) writer->failed = true;
            out->length += tail.length;
            return status != TA_TINYSCRIPT_INVALID;
        }
    }
    ta_write_ascii_units(writer, ta_text("function "));
    ta_write_ascii_units(writer, name);
    ta_write_ascii_units(writer, ta_text("() { [native code] }"));
    return true;
}

static bool ta_write_value_text(ta_tinyscript_executor *state, ta_binary64 value, ta_writer *writer)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_RECORD) {
        if (!ta_record_primitive(state, &value, TA_HINT_STRING)) return false;
        kind = ta_tag_kind(value.bits);
    }
    if (kind == TA_BOXED_PRIMITIVE_TEXT) {
        const ta_binary64 *boxed = ta_boxed_primitive(state, ta_pack_value(TA_RECORD, ta_unpack_scalar(value)));
        if (!boxed) return false;
        value = *boxed;
        kind = ta_tag_kind(value.bits);
    }
    double scalar = ta_unpack_scalar(value);
    const char *text;
    switch (kind) {
        case TA_NUMBER: {
            uint8_t digits[32];
            size_t length = ta_number_ascii(scalar, digits);
            ta_write_ascii_units(writer, (ta_bytes){digits, length});
            return true;
        }
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(state, scalar, &view)) return false;
            ta_write(writer, view.units);
            return true;
        }
        case TA_SYMBOL: {
            ta_symbol symbol;
            if (!ta_read_symbol(state, scalar, &symbol)) return false;
            ta_write_ascii_units(writer, ta_text("Symbol("));
            if (ta_tag_kind(symbol.description) == TA_STRING) {
                ta_string_view description;
                if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = symbol.description}), &description)) return false;
                ta_write(writer, description.units);
            }
            ta_write_ascii_units(writer, ta_text(")"));
            return true;
        }
        case TA_OBJECT_TAG_TEXT: return ta_write_object_tag(state, ta_pack_value(TA_RECORD, scalar), writer);
        case TA_NATIVE: case TA_FUNCTION: return ta_write_callable_text(state, value, writer);
        case TA_BIGINT:
            if (!ta_bigint_format(ta_bigint_at(state, scalar), (ta_bigint_notation){.radix = 10, .utf16 = true}, writer->output)) writer->failed = true;
            return true;
        case TA_NULL: text = "null"; break;
        case TA_VOID: text = "undefined"; break;
        case TA_BOOLEAN: text = scalar != 0 ? "true" : "false"; break;
        case TA_WEAK_REF: case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP:
        case TA_ITERATOR:
            return ta_identity_valid(state, kind, scalar) && ta_write_object_tag(state, value, writer);
        default: return false;
    }
    ta_write_ascii_units(writer, ta_text(text));
    return true;
}

bool ta_finish_string(ta_tinyscript_executor *state, ta_buffer *storage, size_t before)
{
    if (storage->length <= 2) {
        double ref = INT32_MIN;
        if (storage->length) ref += 1u + storage->data[0] + ((uint32_t)storage->data[1] << 8);
        state->hot.managed.used = before;
        return ta_push(state, ref);
    }
    if (storage->length / 2 > INT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_heap_room_keep(&state->hot.managed, storage);
    return ta_store_object(state, ta_flat_string(storage->data, (uint32_t)storage->length));
}

/* A Number's text, at most 25 units, made at its size: written into the free arena's room for an
 * unknown length, it would take a block of the overflow path's opening size in a packed heap. */
static bool ta_number_string(ta_tinyscript_executor *state, double number)
{
    uint8_t digits[32];
    size_t length = ta_number_ascii(number, digits);
    if (length == 1) return ta_push(state, (double)INT32_MIN + 1 + digits[0]);
    uint8_t *units = ta_allocate(&state->hot.managed, 2 * length, 1);
    if (!units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < length; ++i) {
        units[2 * i] = digits[i];
        units[2 * i + 1] = 0;
    }
    return ta_store_object(state, ta_flat_string(units, (uint32_t)(2 * length)));
}

/* ToPrimitive of a proxy reads @@toPrimitive, toString and valueOf through its traps, which run as
 * guest code: a restartable native's replay converts it in bytecode (builtins/object.ts's
 * p6rToPrimitive) and *value becomes its primitive; any other native refuses it. A callable proxy
 * without a get trap reads its function target's methods, and Function.prototype.toString of a proxy
 * is NativeFunction text, which its tag answers: *value stays. */
static bool ta_proxy_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint)
{
    uint8_t kind = ta_tag_kind(value->bits);
    if ((kind != TA_PROXY && kind != TA_FUNCTION) || !ta_proxy_object(state, *value)) return true;
    bool untrapped = false;
    if (kind == TA_FUNCTION && !ta_proxy_untrapped_get(state, *value, &untrapped)) return false;
    if (untrapped) return true;
    return ta_primitive_replayed(state, &(ta_replayed_conversion){*value, hint == TA_HINT_TEXT ? TA_HINT_STRING : hint, false}, value);
}

/* Write UTF-16 once into the free arena. Array traversal frames grow
 * towards the output from the opposite end and disappear on return. */
static __attribute__((noinline)) bool ta_value_text(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_number_string(state, ta_unpack_scalar(value));
    ta_arena *arena = &state->hot.managed;
    size_t before = arena->used;
    size_t room = arena->capacity - arena->used;
    ta_buffer storage_value = {arena->data + arena->used, room, 0};
    ta_buffer *storage = &storage_value;
    ta_binary64 original = value;
    /* A restartable native's journal position: writing again converts the same objects again, so it
     * reads the primitives the first writing logged rather than ask for each a second time. */
    uint32_t cursor = state->replay ? state->replay->cursor : 0;
again:;
    if (state->replay) state->replay->cursor = cursor;
    ta_writer writer = {storage, false, false};
    ta_join_frame *frame = NULL;
    value = original;
    for (;;) {
        ta_binary64 unconverted = value;
        if (!ta_proxy_primitive(state, &value, TA_HINT_STRING)) {
            arena->used = before;
            return false;
        }
        if (value.bits != unconverted.bits && ta_tag_kind(value.bits) == TA_SYMBOL) {
            arena->used = before;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        }
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_RECORD) {
            if (!ta_record_primitive(state, &value, TA_HINT_STRING))
                return ta_primitive_refused(state);
            kind = ta_tag_kind(value.bits);
            if (kind == TA_SYMBOL) {
                arena->used = before;
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
            }
        } else if (kind == TA_ARRAY || ta_callable(value)) {
            if (!ta_builtin_conversion(state, &value, TA_HINT_STRING)) {
                arena->used = before;
                return false;
            }
            kind = ta_tag_kind(value.bits);
            if (kind == TA_SYMBOL) {
                arena->used = before;
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
            }
        }
        if (kind == TA_ARRAY || kind == TA_ERROR_TEXT) {
            const ta_array *array = NULL;
            const ta_record *error = NULL;
            if (kind == TA_ARRAY) array = ta_array_at(state, ta_unpack_scalar(value));
            else error = ta_record_at(state, ta_unpack_scalar(value));
            if (!array && !error) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            const ta_join_frame *ancestor = frame;
            while (ancestor && (array ? ancestor->array != array : ancestor->error != error)) ancestor = ancestor->parent;
            if (ancestor && error) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ancestor && (error || array->length)) {
                if ((array && array->length - 1 > (storage->capacity - storage->length) / 2) ||
                    storage->capacity - storage->length < sizeof *frame) goto grow;
                uintptr_t end = (uintptr_t)(storage->data + storage->capacity - sizeof *frame);
                end -= end % _Alignof(ta_join_frame);
                if (end < (uintptr_t)(storage->data + storage->length)) goto grow;
                ta_join_frame *child = (ta_join_frame *)end;
                *child = (ta_join_frame){.parent = frame, .array = array, .error = error, .start = storage->length};
                frame = child;
                storage->capacity = end - (uintptr_t)storage->data;
            }
        } else if (kind == TA_SYMBOL && frame) {
            arena->used = before;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        } else if (!frame || frame->error || (kind != TA_VOID && kind != TA_NULL)) {
            if (!ta_write_value_text(state, value, &writer)) {
                if (kind != TA_NAMESPACE) return ta_primitive_refused(state);
                if (ta_module_namespace_converts(state, value)) return ta_unsupported(state, "a module namespace's own toString or valueOf");
                arena->used = before; /* No @@toPrimitive, toString or valueOf: a namespace has no prototype. */
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a module namespace object to a primitive value");
            }
        }
        if (writer.failed) goto grow;
        while (frame && frame->next == (frame->error ? 2u : frame->array->length)) {
            /* The separator is provisional until the message produces at least one unit. */
            if (frame->error && frame->after_name > frame->start && storage->length == frame->after_name + 4)
                storage->length = frame->after_name;
            frame = frame->parent;
            storage->capacity = frame ? (uintptr_t)frame - (uintptr_t)storage->data : room;
        }
        if (!frame) break;
        if (frame->error) {
            if (frame->next++ == 0) value = ta_error_field(state, frame->error, (ta_error_part){TA_FIELD_NAME, TA_ERROR_NAME_REFERENCE + TA_ERROR_ERROR});
            else {
                frame->after_name = storage->length;
                if (storage->length > frame->start) ta_write_ascii_units(&writer, ta_text(": "));
                value = ta_error_field(state, frame->error, (ta_error_part){TA_FIELD_MESSAGE, INT32_MIN});
            }
            if (ta_tag_kind(value.bits) == TA_ACCESSOR) {
                arena->used = before;
                return ta_unsupported(state, "an error's name or message getter (a native calls no guest code)");
            }
        } else {
            if (frame->next) ta_write(&writer, (ta_bytes){(const uint8_t *)",\0", 2});
            value.bits = ta_array_element(state, frame->array, frame->next++);
        }
        if (writer.failed) goto grow;
    }
    return ta_finish_string(state, storage, before);
grow:
    /* The text outgrew its room: write it again in a larger one (d-heap-sizing). */
    *storage = (ta_buffer){storage->data, room, 0};
    if (!ta_heap_room_grow(arena, storage)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    room = storage->capacity;
    goto again;
}

bool ta_value_string(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) == TA_STRING) return ta_push(state, ta_unpack_scalar(value));
    return ta_value_text(state, value);
}

/* Invalid tagged handles are VM faults even when coercion would reject a
 * valid JavaScript value of the same kind. */
bool ta_numeric_type_error(ta_tinyscript_executor *state, ta_binary64 value, const char *reason)
{
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if ((kind == TA_SYMBOL && !ta_read_symbol(state, scalar, &(ta_symbol){0})) ||
        (kind == TA_BIGINT && !ta_bigint_at(state, scalar))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_language_error(state, TA_ERROR_TYPEERROR, reason);
}

bool ta_value_convert(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    if (!ta_proxy_primitive(state, &value, TA_HINT_NUMBER)) return false;
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if (kind == TA_RECORD) {
        if (!ta_record_primitive(state, &value, TA_HINT_NUMBER)) return ta_primitive_refused(state);
        kind = ta_tag_kind(value.bits);
        scalar = ta_unpack_scalar(value);
    }
    if (kind == TA_ARRAY || ta_callable(value)) {
        if (!ta_builtin_conversion(state, &value, TA_HINT_NUMBER)) return false;
        kind = ta_tag_kind(value.bits);
        scalar = ta_unpack_scalar(value);
    }
    if (kind == TA_ARRAY || kind == TA_ERROR_TEXT || kind == TA_BOXED_PRIMITIVE_TEXT) {
        if (!ta_value_string(state, value)) return false;
        scalar = ta_pop(state);
        kind = TA_STRING;
    }
    if (intrinsic == TA_INTRINSIC_VALUE_TO_BIGINT) {
        if (kind == TA_BIGINT) return ta_bigint_at(state, scalar) ? ta_push(state, scalar) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (kind == TA_VOID || kind == TA_NULL || kind == TA_SYMBOL)
            return ta_numeric_type_error(state, value, "Cannot convert value to BigInt");
        /* An object whose primitive is text ("[object Object]", a function's source, "[object Map]"):
         * ToBigInt reads that string, which StringToBigInt refuses with a SyntaxError. */
        if (kind == TA_OBJECT_TAG_TEXT || kind == TA_FUNCTION || kind == TA_NATIVE || kind == TA_SET || kind == TA_MAP ||
            kind == TA_WEAK_REF || kind == TA_WEAK_MAP || kind == TA_WEAK_SET || kind == TA_ITERATOR) {
            if (!ta_value_string(state, value)) return false;
            scalar = ta_pop(state);
            kind = TA_STRING;
        }
        if (kind != TA_NUMBER && kind != TA_BOOLEAN && kind != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_push(state, scalar)) return false;
        return ta_convert_bigint(state, kind == TA_STRING ? TA_INTRINSIC_BIGINT_FROM_STRING : TA_INTRINSIC_BIGINT_FROM_NUMBER);
    }
    switch (kind) {
        case TA_NULL: case TA_NUMBER: case TA_BOOLEAN: return ta_push(state, scalar);
        case TA_VOID: case TA_FUNCTION: case TA_NATIVE: case TA_OBJECT_TAG_TEXT: case TA_WEAK_REF: case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP: case TA_ITERATOR: return ta_push(state, ta_binary64_nan());
        case TA_BIGINT:
            if (intrinsic == TA_INTRINSIC_VALUE_NUMERIC_PLUS) return ta_numeric_type_error(state, value, "Cannot convert BigInt to Number");
            if (!ta_push(state, scalar)) return false;
            return ta_convert_bigint(state, TA_INTRINSIC_BIGINT_TO_NUMBER);
        case TA_SYMBOL: return ta_numeric_type_error(state, value, "Cannot convert Symbol to Number");
        case TA_NAMESPACE:
            if (ta_module_namespace_converts(state, value)) return ta_unsupported(state, "a module namespace's own toString or valueOf");
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a module namespace object to a primitive value");
        case TA_STRING: {
            ta_string_view text;
            if (!ta_string_view_at(state, scalar, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            /* One to fifteen decimal digits, a version's or an index's part: exact as an integer, the
             * value StringToNumber gives. Anything else (signs, spaces, points, exponents) is parsed. */
            size_t units = text.units.length / 2;
            if (units - 1u < 15u) {
                uint64_t digits = 0;
                size_t i = 0;
                for (; i < units; ++i) {
                    unsigned unit = text.units.data[2 * i] | (unsigned)text.units.data[2 * i + 1] << 8;
                    if (unit - '0' > 9u) break;
                    digits = digits * 10u + (unit - '0');
                }
                if (i == units) return ta_push(state, (double)digits);
            }
            double result;
            if (!ta_parse_number(text.units, TA_NUMBER_STRING, &result)) result = ta_binary64_nan();
            return ta_push(state, result);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* SameValue differs from strict equality only for numeric NaN and signed zero. */
bool ta_same_value(ta_tinyscript_executor *state, ta_binary64 left, ta_binary64 right)
{
    if (ta_tag_kind(left.bits) == TA_NUMBER && ta_tag_kind(right.bits) == TA_NUMBER) {
        bool same = left.bits == right.bits || (left.number != left.number && right.number != right.number);
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, same));
    }
    if (!ta_push_slot(state, left) || !ta_push_slot(state, right) || !ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
}

bool ta_binary_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint)
{
    if (!ta_object_type(ta_tag_kind(value->bits))) return true;
    if (!ta_proxy_primitive(state, value, hint)) return false;
    if (!ta_object_type(ta_tag_kind(value->bits))) return true;
    if (ta_tag_kind(value->bits) == TA_RECORD) {
        if (!ta_record_primitive(state, value, hint)) return ta_primitive_refused(state);
        if (ta_tag_kind(value->bits) != TA_OBJECT_TAG_TEXT && ta_tag_kind(value->bits) != TA_ERROR_TEXT &&
            ta_tag_kind(value->bits) != TA_BOXED_PRIMITIVE_TEXT) return true;
    } else {
        if (!ta_builtin_conversion(state, value, hint)) return false;
        if (!ta_object_type(ta_tag_kind(value->bits))) return true;
    }
    if (!ta_value_string(state, *value)) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* ToNumeric preserves a BigInt after ToPrimitive. Coerce in source order. */
bool ta_to_bigint(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) == TA_RECORD && !ta_record_primitive(state, &value, TA_HINT_NUMBER)) return ta_primitive_refused(state);
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_numeric_type_error(state, value, "Cannot convert a Number to a BigInt");
    return ta_push_slot(state, value) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_BIGINT);
}

bool ta_to_numeric(ta_tinyscript_executor *state, ta_binary64 *value)
{
    if (ta_tag_kind(value->bits) == TA_RECORD &&
        !ta_record_primitive(state, value, TA_HINT_NUMBER))
        return ta_primitive_refused(state);
    if (ta_tag_kind(value->bits) == TA_BIGINT || ta_tag_kind(value->bits) == TA_NUMBER) return true;
    if (!ta_push_slot(state, *value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *value = ta_pack_value(TA_NUMBER, ta_pop(state));
    return true;
}

bool ta_value_negate(ta_tinyscript_executor *state)
{
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    if (!ta_to_numeric(state, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_push_slot(state, ta_pack_value(TA_NUMBER, -value.number));
    if (!ta_push(state, ta_unpack_scalar(value)) || !ta_bigint_instruction(state, TA_INTRINSIC_BIGINT_NEGATE)) return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

bool ta_value_update(ta_tinyscript_executor *state)
{
    int32_t step = (int32_t)ta_pop(state);
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    if (step < -1 || step > 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_to_numeric(state, &value)) return false;
    if (!step) return ta_push_slot(state, value);
    if (ta_tag_kind(value.bits) == TA_NUMBER)
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, value.number + step));
    const ta_bigint *old = ta_bigint_at(state, ta_unpack_scalar(value));
    if (!old) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t bytes[64];
    ta_arena temporary = {.data = bytes, .capacity = sizeof bytes};
    ta_bigint *unit;
    if (ta_bigint_from_number(&temporary, step, &unit) != TA_TINYSCRIPT_OK ||
        !ta_managed_store(state, ta_bigint_calculate(&state->hot.managed, (ta_bigint_operation){old, unit, TA_BIGINT_ADD})))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

static int ta_compare_units(ta_bytes left, ta_bytes right)
{
    size_t common = left.length < right.length ? left.length : right.length;
    for (size_t i = 0; i < common; i += 2) {
        unsigned a = left.data[i] | ((unsigned)left.data[i + 1] << 8);
        unsigned b = right.data[i] | ((unsigned)right.data[i + 1] << 8);
        if (a != b) return a < b ? -1 : 1;
    }
    return (left.length > right.length) - (left.length < right.length);
}

enum { TA_UNORDERED = 2 };

/* A BigInt and the value it is compared with: a BigInt, a string or a number. */
typedef struct {
    const ta_bigint *left;
    ta_binary64 right;
} ta_integer_comparison;

/* Compare the exact integer to a string or binary64 without rounding the
 * BigInt to a double. Intermediate limbs never escape this comparison. */
static bool ta_compare_integer(ta_tinyscript_executor *state, ta_integer_comparison comparison, int *order)
{
    const ta_bigint *left = comparison.left;
    ta_binary64 right = comparison.right;
    *order = TA_UNORDERED;
    uint8_t kind = ta_tag_kind(right.bits);
    if (kind == TA_BIGINT) {
        const ta_bigint *b = ta_bigint_at(state, ta_unpack_scalar(right));
        if (!b) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *order = ta_bigint_compare(left, b);
        return true;
    }
    ta_bigint *b;
    ta_arena scratch = state->hot.managed;
    ta_tinyscript_status status;
    int fraction = 0;
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(right), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        status = ta_bigint_from_string(&scratch, text.units, &b);
        if (status == TA_TINYSCRIPT_TRAP) return true;
    } else {
        if (!ta_to_numeric(state, &right)) return false;
        double number = right.number;
        if (number != number) return true;
        if (((right.bits >> 52) & 2047u) == 2047u) {
            *order = number < 0 ? 1 : -1;
            return true;
        }
        double integral = number;
        if (number > -0x1p52 && number < 0x1p52) integral = (double)(int64_t)number;
        fraction = (integral > number) - (integral < number);
        status = ta_bigint_from_number(&scratch, integral, &b);
    }
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    *order = ta_bigint_compare(left, b);
    if (!*order) *order = fraction;
    return true;
}

bool ta_loose_equal(ta_tinyscript_executor *state)
{
    ta_binary64 b = state->hot.values[--state->hot.value_count], a = state->hot.values[--state->hot.value_count];
    for (;;) {
        uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits);
        if (left == right)
            return ta_push_slot(state, a) && ta_push_slot(state, b) && ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL);
        bool a_nullish = left == TA_NULL || left == TA_VOID;
        bool b_nullish = right == TA_NULL || right == TA_VOID;
        if (a_nullish || b_nullish) return ta_push(state, a_nullish && b_nullish);
        if (left == TA_BOOLEAN || right == TA_BOOLEAN) {
            ta_binary64 *boolean = left == TA_BOOLEAN ? &a : &b;
            *boolean = (ta_binary64){.number = ta_unpack_scalar(*boolean)};
            continue;
        }
        if (ta_object_type(left) || ta_object_type(right)) {
            if (ta_object_type(left) && ta_object_type(right)) return ta_push(state, 0);
            if (!ta_binary_primitive(state, ta_object_type(left) ? &a : &b, TA_HINT_DEFAULT)) return false;
            continue;
        }
        if (left == TA_SYMBOL || right == TA_SYMBOL) return ta_push(state, 0);
        if (left == TA_BIGINT || right == TA_BIGINT) {
            const ta_bigint *integer = ta_bigint_at(state, ta_unpack_scalar(left == TA_BIGINT ? a : b));
            if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            int order;
            return ta_compare_integer(state, (ta_integer_comparison){integer, left == TA_BIGINT ? b : a}, &order) && ta_push(state, order == 0);
        }
        if (!ta_to_numeric(state, &a) || !ta_to_numeric(state, &b)) return false;
        return ta_push(state, a.number == b.number);
    }
}

bool ta_value_relational(ta_tinyscript_executor *state)
{
    int32_t op = (int32_t)ta_pop(state);
    ta_binary64 b = state->hot.values[--state->hot.value_count], a = state->hot.values[--state->hot.value_count];
    if (!ta_binary_primitive(state, &a, TA_HINT_NUMBER) || !ta_binary_primitive(state, &b, TA_HINT_NUMBER)) return false;
    uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits);
    int order;
    if (left == TA_STRING && right == TA_STRING) {
        ta_string_view x, y;
        if (!ta_string_view_at(state, ta_unpack_scalar(a), &x) || !ta_string_view_at(state, ta_unpack_scalar(b), &y))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        order = ta_compare_units(x.units, y.units);
    } else if (left == TA_BIGINT || right == TA_BIGINT) {
        bool reverse = left != TA_BIGINT;
        const ta_bigint *integer = ta_bigint_at(state, ta_unpack_scalar(reverse ? b : a));
        if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_compare_integer(state, (ta_integer_comparison){integer, reverse ? a : b}, &order)) return false;
        if (reverse && order != TA_UNORDERED) order = -order;
    } else {
        if (!ta_to_numeric(state, &a) || !ta_to_numeric(state, &b)) return false;
        order = a.number != a.number || b.number != b.number ? TA_UNORDERED :
            (a.number > b.number) - (a.number < b.number);
    }
    if (order == TA_UNORDERED) return ta_push(state, 0);
    switch (op) {
        case TA_OP_F64_LT: return ta_push(state, order < 0);
        case TA_OP_F64_LE: return ta_push(state, order <= 0);
        case TA_OP_F64_GT: return ta_push(state, order > 0);
        case TA_OP_F64_GE: return ta_push(state, order >= 0);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_value_bits(ta_tinyscript_executor *state, ta_operands operands, uint8_t opcode)
{
    ta_binary64 left = operands.left, right = operands.right;
    bool complement = opcode == TA_BITWISE_NOT;
    if (ta_tag_kind(left.bits) == TA_BIGINT) {
        const ta_bigint *a = ta_bigint_at(state, ta_unpack_scalar(left));
        const ta_bigint *b = complement ? a : ta_bigint_at(state, ta_unpack_scalar(right));
        if (!a || !b) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (opcode == TA_OP_I32_SHR_U) return ta_language_error(state, TA_ERROR_TYPEERROR, "BigInt has no unsigned right shift");
        const ta_bigint *result = ta_bigint_bits(&state->hot.managed, (ta_bigint_bitwise){.left = a, .right = b, .opcode = opcode});
        if (result == a) return ta_push_slot(state, left);
        if (!ta_managed_store(state, result)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    }
    uint32_t a = ta_number_word(left.number);
    uint32_t bits = complement ? ~a : ta_integer_binary(opcode, a, ta_number_word(right.number));
    double result = bits;
    if (opcode != TA_OP_I32_SHR_U && bits > INT32_MAX) result -= 4294967296.0;
    return ta_push(state, result);
}

bool ta_value_arithmetic(ta_tinyscript_executor *state)
{
    int32_t opcode = (int32_t)ta_pop(state);
    ta_binary64 right = state->hot.values[--state->hot.value_count], left = state->hot.values[--state->hot.value_count];
    bool bitwise = opcode >= TA_OP_I32_AND && opcode <= TA_OP_I32_SHR_U;
    uint32_t operation = 0;
    switch (opcode) {
        case TA_OP_F64_SUB: operation = TA_INTRINSIC_BIGINT_SUBTRACT; break;
        case TA_OP_F64_MUL: operation = TA_INTRINSIC_BIGINT_MULTIPLY; break;
        case TA_OP_F64_DIV: operation = TA_INTRINSIC_BIGINT_DIVIDE; break;
        case TA_NUMERIC_REMAINDER: operation = TA_INTRINSIC_BIGINT_REMAINDER; break;
        case TA_NUMERIC_POWER: operation = TA_INTRINSIC_BIGINT_POWER; break;
        default: if (!bitwise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!ta_to_numeric(state, &left) || !ta_to_numeric(state, &right)) return false;
    if (ta_tag_kind(left.bits) != ta_tag_kind(right.bits))
        return ta_numeric_type_error(state, ta_tag_kind(left.bits) == TA_BIGINT ? left : right, "Cannot mix BigInt and Number");
    if (bitwise) return ta_value_bits(state, (ta_operands){left, right}, (uint8_t)opcode);
    if (ta_tag_kind(left.bits) == TA_BIGINT) {
        if (!ta_push(state, ta_unpack_scalar(left)) || !ta_push(state, ta_unpack_scalar(right)) ||
            !ta_bigint_instruction(state, operation)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    }
    double result;
    switch (opcode) {
        case TA_OP_F64_SUB: result = left.number - right.number; break;
        case TA_OP_F64_MUL: result = left.number * right.number; break;
        case TA_OP_F64_DIV: result = left.number / right.number; break;
        case TA_NUMERIC_POWER: result = ta_number_power(left.number, right.number); break;
        default: result = ta_number_remainder(left.number, right.number); break;
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
}

bool ta_value_add(ta_tinyscript_executor *state)
{
    ta_binary64 b = state->hot.values[--state->hot.value_count], a = state->hot.values[--state->hot.value_count];
    if (!ta_binary_primitive(state, &a, TA_HINT_DEFAULT) || !ta_binary_primitive(state, &b, TA_HINT_DEFAULT)) return false;
    uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits), kind;
    if (left == TA_SYMBOL || right == TA_SYMBOL)
        return ta_numeric_type_error(state, left == TA_SYMBOL ? a : b, "Cannot add a Symbol");
    if (left == TA_STRING || right == TA_STRING) {
        if (!ta_value_string(state, a) || !ta_value_string(state, b) ||
            !ta_string_operation(state, TA_INTRINSIC_STRING_CONCAT)) return false;
        kind = TA_STRING;
    } else if (left == TA_BIGINT || right == TA_BIGINT) {
        if (left != right) return ta_numeric_type_error(state, left == TA_BIGINT ? a : b, "Cannot mix BigInt and Number");
        if (!ta_push(state, ta_unpack_scalar(a)) || !ta_push(state, ta_unpack_scalar(b)) ||
            !ta_bigint_instruction(state, TA_INTRINSIC_BIGINT_ADD)) return false;
        kind = TA_BIGINT;
    } else {
        /* Only the Number, Boolean, null and undefined primitives reach here. */
        if ((left != TA_NUMBER && left != TA_BOOLEAN && left != TA_NULL && left != TA_VOID) ||
            (right != TA_NUMBER && right != TA_BOOLEAN && right != TA_NULL && right != TA_VOID))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double x = left == TA_VOID ? ta_binary64_nan() : ta_unpack_scalar(a);
        double y = right == TA_VOID ? ta_binary64_nan() : ta_unpack_scalar(b);
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, x + y));
    }
    ta_binary64 *top = &state->hot.values[state->hot.value_count - 1];
    *top = ta_pack_value(kind, top->number);
    return true;
}

bool ta_builtin_tag_value(ta_tinyscript_executor *state, ta_binary64 object)
{
    uint64_t custom;
    const char *name = ta_builtin_tag(state, object, &custom);
    return name ? ta_ascii_value(state, ta_text(name)) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A 32-bit integer operation of the instruction table: the interpreter and the bitwise operators above share it. */
uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right)
{
    uint32_t shift = right & 31u;
    switch (opcode) {
        case TA_OP_I32_ADD: return left + right;
        case TA_OP_I32_SUB: return left - right;
        case TA_OP_I32_MUL: return left * right;
        case TA_OP_I32_LT_U: return left < right;
        case TA_OP_I32_GT_U: return left > right;
        case TA_OP_I32_LE_U: return left <= right;
        case TA_OP_I32_GE_U: return left >= right;
        case TA_OP_I32_AND: return left & right;
        case TA_OP_I32_OR: return left | right;
        case TA_OP_I32_XOR: return left ^ right;
        case TA_OP_I32_SHL: return left << shift;
        case TA_OP_I32_SHR_U: return left >> shift;
        case TA_OP_I32_SHR_S: {
            uint32_t sign = left & UINT32_C(0x80000000);
            uint32_t mask = sign != 0 && shift != 0 ? UINT32_MAX << (32u - shift) : 0;
            return (left >> shift) | mask;
        }
        case TA_OP_I32_ROTL: return (left << shift) | (left >> ((32u - shift) & 31u));
        default: return (left >> shift) | (left << ((32u - shift) & 31u));
    }
}
