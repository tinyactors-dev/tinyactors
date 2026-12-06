/* Built-in Number and Math: predicates, radix conversion, Number methods, numeric globals, the
 * Math object and its methods. */
#include "builtin.h"

bool ta_number_predicate(ta_binary64 value, uint32_t predicate)
{
    if (ta_tag_kind(value.bits) != TA_NUMBER) return false;
    uint64_t magnitude = value.bits & (UINT64_MAX >> 1);
    uint64_t infinity = UINT64_C(0x7ff0000000000000);
    if (predicate == TA_NUMBER_ISFINITE) return magnitude < infinity;
    if (predicate == TA_NUMBER_ISNAN) return magnitude > infinity;
    unsigned exponent = (unsigned)(magnitude >> 52);
    if (magnitude == 0) return true;
    if (exponent < 1023 || exponent == 2047 || (predicate == TA_NUMBER_ISSAFEINTEGER && exponent >= 1076))
        return false;
    return exponent >= 1075 || (magnitude & ((UINT64_C(1) << (1075 - exponent)) - 1)) == 0;
}

bool ta_ascii_value(ta_tinyscript_executor *state, ta_bytes ascii)
{
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(ta_heap_arena(state), ascii.length * 2, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){units, ascii.length * 2, 0};
    ta_writer writer = {storage, false};
    ta_write_ascii_units(&writer, ascii);
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_radix_argument(ta_tinyscript_executor *state, ta_binary64 arg, unsigned *out)
{
    if (ta_tag_kind(arg.bits) == TA_VOID) { *out = 10; return true; }
    double radix;
    if (!ta_require_number(state, arg, &radix)) return false;
    radix = ta_round_integral(TA_OP_F64_TRUNC, radix);
    if (!(radix >= 2 && radix <= 36))
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Radix must be between 2 and 36");
    *out = (unsigned)radix;
    return true;
}

bool ta_number_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver, arg = call->argument;
    if (!ta_primitive_receiver(state, &receiver, TA_NUMBER)) return false;
    double number = receiver.number;
    if (id == TA_NATIVE_PROTO_NUMBER_VALUEOF) return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
    if (id == TA_NATIVE_PROTO_NUMBER_TOSTRING || id == TA_NATIVE_PROTO_NUMBER_TOLOCALESTRING) {
        unsigned radix = 10; /* No locale data: toLocaleString reads as toString(). */
        if (id == TA_NATIVE_PROTO_NUMBER_TOSTRING && !ta_radix_argument(state, arg, &radix)) return false;
        uint8_t output[TA_RADIX_BYTES];
        size_t length = ta_number_radix(number, radix, output);
        return ta_ascii_value(state, (ta_bytes){output, length});
    }
    ta_number_format format = id == TA_NATIVE_PROTO_NUMBER_TOFIXED ? TA_NUMBER_FIXED :
                              id == TA_NATIVE_PROTO_NUMBER_TOPRECISION ? TA_NUMBER_PRECISION : TA_NUMBER_EXPONENTIAL;
    int precision = format == TA_NUMBER_FIXED ? 0 : -1;
    if (ta_tag_kind(arg.bits) != TA_VOID) {
        double digits;
        if (!ta_require_number(state, arg, &digits)) return false;
        digits = digits != digits ? 0 : ta_round_integral(TA_OP_F64_TRUNC, digits);
        bool finite = number < ta_binary64_infinity() && number > -ta_binary64_infinity();
        if (format == TA_NUMBER_FIXED || finite) {
            int minimum = format == TA_NUMBER_PRECISION ? 1 : 0;
            if (digits < minimum || digits > 100)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Number format precision out of range");
            precision = (int)digits;
        }
    }
    uint8_t output[TA_FORMAT_BYTES];
    size_t length = ta_format_number(number, (ta_number_notation){.format = format, .precision = precision}, output);
    return ta_ascii_value(state, (ta_bytes){output, length});
}

bool ta_numeric_global(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t id = call->id;
    ta_binary64 arg = call->argument, second = call->second;
    double number;
    if (id == TA_NATIVE_GLOBAL_ISNAN || id == TA_NATIVE_GLOBAL_ISFINITE) {
        if (!ta_require_number(state, arg, &number)) return false;
        bool result = id == TA_NATIVE_GLOBAL_ISNAN ? number != number :
            number > -ta_binary64_infinity() && number < ta_binary64_infinity();
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, result));
    }
    if (ta_tag_kind(arg.bits) == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, arg)) return false;
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (id == TA_NATIVE_GLOBAL_PARSEINT) {
        if (!ta_require_number(state, second, &number)) return false;
        number = ta_parse_integer(text.units, ta_number_word(number));
    } else if (!ta_parse_number(text.units, TA_NUMBER_DECIMAL_PREFIX, &number)) number = ta_binary64_nan();
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
}

/* These are ordinary hidden data properties. Their key spans and names are
 * shared by the runtime. Only the realm's property slots are mutable. */
bool ta_get_math_object(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_MATH)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_MATH));
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *math = ta_new_record_at(state, ta_pop(state));
    for (unsigned i = 0; i < sizeof ta_math_constants / sizeof ta_math_constants[0]; ++i) {
        ta_key key = {.type = TA_STRING, .value = TA_MATH_NAME_REFERENCE + (int32_t)i, .read_only = true, .permanent = true};
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_hidden_field(state, math, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NUMBER, ta_math_constants[i].value)})) return false;
    }
    for (unsigned i = 0; i < sizeof ta_math_functions / sizeof ta_math_functions[0]; ++i) {
        unsigned id = ta_math_functions[i];
        if (!ta_hidden_field(state, math, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, math, (ta_property_entry){.key = tag, .value = ta_pack_value(TA_STRING, TA_FIELD_MATH)})) return false;
    math->builtin_namespace = true;
    ta_set_well_known(state, TA_WELL_KNOWN_MATH, math->identity);
    return ta_push(state, math->identity);
}

bool ta_math_original(ta_tinyscript_executor *state)
{
    int32_t name = (int32_t)ta_pop(state);
    /* Even a read from a fresh array can invoke an inherited getter which
     * replaces a binding used later in this otherwise scalar kernel. */
    if (ta_has_guest_accessors(state)) return ta_push(state, 0);
    if (!ta_hot_view(state)->builtins_patched || !ta_well_known_id(state, TA_WELL_KNOWN_GLOBAL_OBJECT)) return ta_push(state, 1);
    ta_key math = ta_fixed_key(TA_FIELD_MATH);
    uint64_t value;
    const ta_record *env = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT));
    if ((env && ta_record_own(env, &math, &value) && ta_environment_lexical(value)) ||
        !ta_global_own(state, &math, &value) || value != ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_MATH)).bits)
        return ta_push(state, 0);
    ta_key member = {.type = TA_STRING, .value = name};
    if (!ta_make_key(state, &member)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_record_own(ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_MATH)), &member, &value) ||
        ta_tag_kind(value) != TA_NATIVE) return ta_push(state, 0);
    for (unsigned i = 0; i < sizeof ta_math_functions / sizeof ta_math_functions[0]; ++i) {
        unsigned id = ta_math_functions[i];
        if (value != ta_pack_value(TA_NATIVE, id).bits) continue;
        ta_key expected = ta_native_key(id);
        return ta_push(state, ta_same_property(&member, &expected));
    }
    return ta_push(state, 0);
}

bool ta_invoke_math_opcode(ta_tinyscript_executor *state, uint8_t opcode, ta_native_arguments args)
{
    double result;
    if (opcode == TA_OP_F64_MIN || opcode == TA_OP_F64_MAX) {
        result = opcode == TA_OP_F64_MIN ? ta_binary64_infinity() : -ta_binary64_infinity();
        for (uint32_t i = 0; i < args.count; ++i) {
            double next;
            if (!ta_require_number(state, args.values[i], &next)) return false;
            result = ta_extremum(opcode, result, next);
        }
    } else {
        ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
        if (!ta_require_number(state, first, &result)) return false;
        switch (opcode) {
            case TA_OP_F32_DEMOTE_F64: result = ta_promote_f32(ta_demote_f64(result)); break;
            case TA_OP_F64_SQRT: result = ta_square_root(result); break;
            case TA_OP_F64_ABS: {
                ta_binary64 value = {.number = result};
                value.bits &= UINT64_MAX >> 1;
                result = value.number;
                break;
            }
            default: result = ta_round_integral(opcode, result); break;
        }
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
}

/* Every argument is converted, in order, before any is used; the conversion
 * runs no guest code here, so the second pass converts each again. */
bool ta_invoke_math_hypot(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_hypot hypot = {0};
    double x;
    for (uint32_t i = 0; i < args.count; ++i) {
        if (!ta_require_number(state, args.values[i], &x)) return false;
        ta_hypot_see(&hypot, x);
    }
    if (!ta_hypot_settled(&hypot, &x)) {
        for (uint32_t i = 0; i < args.count; ++i) {
            if (!ta_require_number(state, args.values[i], &x)) return false;
            ta_hypot_add(&hypot, x);
        }
        x = ta_hypot_end(&hypot);
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, x));
}

bool ta_invoke_math_exact(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t method = call->id;
    ta_binary64 first = call->argument, second = call->second;
    double x;
    if (!ta_require_number(state, first, &x)) return false;
    switch (method) {
        case TA_NATIVE_STATIC_MATH_POW: case TA_NATIVE_STATIC_MATH_IMUL: case TA_NATIVE_STATIC_MATH_ATAN2: {
            double y;
            if (!ta_require_number(state, second, &y)) return false;
            x = method == TA_NATIVE_STATIC_MATH_POW ? ta_number_power(x, y) :
                method == TA_NATIVE_STATIC_MATH_ATAN2 ? ta_math_atan2(x, y) :
                ta_integer_value(ta_number_word(x) * ta_number_word(y));
            break;
        }
        case TA_NATIVE_STATIC_MATH_ACOS: x = ta_math_acos(x); break;
        case TA_NATIVE_STATIC_MATH_ACOSH: x = ta_math_acosh(x); break;
        case TA_NATIVE_STATIC_MATH_ASIN: x = ta_math_asin(x); break;
        case TA_NATIVE_STATIC_MATH_ASINH: x = ta_math_asinh(x); break;
        case TA_NATIVE_STATIC_MATH_ATAN: x = ta_math_atan(x); break;
        case TA_NATIVE_STATIC_MATH_ATANH: x = ta_math_atanh(x); break;
        case TA_NATIVE_STATIC_MATH_CBRT: x = ta_math_cbrt(x); break;
        case TA_NATIVE_STATIC_MATH_COS: x = ta_math_cos(x); break;
        case TA_NATIVE_STATIC_MATH_COSH: x = ta_math_cosh(x); break;
        case TA_NATIVE_STATIC_MATH_EXP: x = ta_math_exp(x); break;
        case TA_NATIVE_STATIC_MATH_EXPM1: x = ta_math_expm1(x); break;
        case TA_NATIVE_STATIC_MATH_LOG: x = ta_math_log(x); break;
        case TA_NATIVE_STATIC_MATH_LOG10: x = ta_math_log10(x); break;
        case TA_NATIVE_STATIC_MATH_LOG1P: x = ta_math_log1p(x); break;
        case TA_NATIVE_STATIC_MATH_LOG2: x = ta_math_log2(x); break;
        case TA_NATIVE_STATIC_MATH_SIN: x = ta_math_sin(x); break;
        case TA_NATIVE_STATIC_MATH_SINH: x = ta_math_sinh(x); break;
        case TA_NATIVE_STATIC_MATH_TAN: x = ta_math_tan(x); break;
        case TA_NATIVE_STATIC_MATH_TANH: x = ta_math_tanh(x); break;
        case TA_NATIVE_STATIC_MATH_CLZ32: x = ta_integer_count(TA_OP_I32_CLZ, ta_number_word(x)); break;
        case TA_NATIVE_STATIC_MATH_SIGN: x = x > 0 ? 1 : x < 0 ? -1 : x; break;
        case TA_NATIVE_STATIC_MATH_F16ROUND: x = ta_round_f16(x); break;
        case TA_NATIVE_STATIC_MATH_ROUND: {
            double integral = ta_round_integral(TA_OP_F64_TRUNC, x);
            double fraction = x - integral;
            x = fraction >= 0.5 ? integral + 1 : fraction < -0.5 ? integral - 1 : integral;
            break;
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, x));
}
