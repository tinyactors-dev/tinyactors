/* Built-in BigInt: constants and limb instructions, conversions, methods and width operations. */
#include "builtin.h"

static bool ta_bigint_constant(ta_tinyscript_executor *invocation)
{
    double count = ta_pop(invocation);
    double offset = ta_pop(invocation);
    ta_bytes data = ta_module_data(invocation);
    /* Code compiled at run time names its own data above its literal base (ta_linked_data), and the
     * built-ins' bytecode its own above theirs (ta_builtins_data). */
    if (offset >= (double)TA_LINKED_BASE && offset <= (double)INT32_MAX) {
        if (offset < (double)TA_LINKED_RANGE_END ? !ta_linked_data(invocation, (uint32_t)offset, &data) :
            !ta_builtins_data((uint32_t)offset, &data)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        offset = 0;
    }
    if (offset < 0 || count < 0 || offset > (double)data.length || count > (double)data.length - offset)
        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    ta_bytes literal = {offset == 0 ? data.data : data.data + (size_t)offset, (size_t)count};
    return ta_managed_store(invocation, ta_bigint_decode(ta_heap_arena(invocation), literal, TA_BIGINT_MAGNITUDE));
}

bool ta_bigint_instruction(ta_tinyscript_executor *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_BIGINT_LITERAL) return ta_bigint_constant(invocation);
    const ta_bigint *right = ta_bigint_at(invocation, ta_pop(invocation));
    if (right == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_BIGINT_NONZERO) return ta_push(invocation, right->count != 0);
    if (intrinsic == TA_INTRINSIC_BIGINT_NEGATE)
        return ta_managed_store(invocation, ta_bigint_negate(ta_heap_arena(invocation), right));
    /* Resolve both handles before allocating. Values are immutable. */
    double left_handle = ta_pop(invocation);
    const ta_bigint *left = ta_bigint_at(invocation, left_handle);
    if (left == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_BIGINT_COMPARE) return ta_push(invocation, ta_bigint_compare(left, right));
    if (intrinsic == TA_INTRINSIC_BIGINT_POWER) {
        if (right->negative) return ta_language_error(invocation, TA_ERROR_RANGEERROR, "BigInt exponent must be nonnegative");
        const ta_bigint *result = ta_bigint_power(ta_heap_arena(invocation), left, right);
        return result == left ? ta_push(invocation, left_handle) : ta_managed_store(invocation, result);
    }
    ta_bigint_operator operator;
    switch (intrinsic) {
        case TA_INTRINSIC_BIGINT_ADD: operator = TA_BIGINT_ADD; break;
        case TA_INTRINSIC_BIGINT_SUBTRACT: operator = TA_BIGINT_SUBTRACT; break;
        case TA_INTRINSIC_BIGINT_MULTIPLY: operator = TA_BIGINT_MULTIPLY; break;
        default:
            if (right->count == 0) return ta_language_error(invocation, TA_ERROR_RANGEERROR, "BigInt division by zero");
            operator = intrinsic == TA_INTRINSIC_BIGINT_DIVIDE ? TA_BIGINT_DIVIDE : TA_BIGINT_REMAINDER;
            break;
    }
    return ta_managed_store(invocation, ta_bigint_calculate(ta_heap_arena(invocation),
        (ta_bigint_operation){left, right, operator}));
}

bool ta_convert_bigint(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    double input = ta_pop(state);
    if (intrinsic == TA_INTRINSIC_BIGINT_TO_NUMBER) {
        const ta_bigint *integer = ta_bigint_at(state, input);
        if (integer == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ta_bigint_to_number(integer));
    }
    ta_bigint *integer;
    ta_tinyscript_status status;
    if (intrinsic == TA_INTRINSIC_BIGINT_FROM_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, input, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        status = ta_bigint_from_string(ta_heap_arena(state), text.units, &integer);
    } else status = ta_bigint_from_number(ta_heap_arena(state), input, &integer);
    if (status == TA_TINYSCRIPT_TRAP)
        return intrinsic == TA_INTRINSIC_BIGINT_FROM_STRING ?
            ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid BigInt string") :
            ta_language_error(state, TA_ERROR_RANGEERROR, "BigInt requires an integral finite number");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    return ta_managed_store(state, integer);
}

bool ta_bigint_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver, arg = call->argument;
    if (!ta_primitive_receiver(state, &receiver, TA_BIGINT)) return false;
    if (id == TA_NATIVE_PROTO_BIGINT_VALUEOF) return ta_push_slot(state, receiver);
    if (id == TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING) arg = ta_pack_value(TA_VOID, 0); /* Without Intl: toString's digits. */
    unsigned radix;
    if (!ta_radix_argument(state, arg, &radix)) return false;
    size_t before = ta_heap_arena(state)->used;
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){ta_heap_arena(state)->data + ta_heap_arena(state)->used, ta_heap_arena(state)->capacity - ta_heap_arena(state)->used, 0};
    while (!ta_bigint_format(ta_bigint_at(state, ta_unpack_scalar(receiver)), (ta_bigint_notation){.radix = radix, .utf16 = true}, storage))
        if (!ta_heap_room_grow(ta_heap_arena(state), storage)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_finish_string(state, storage, before) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_bigint_width(ta_tinyscript_executor *state, bool signed_result)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_binary64 index = ta_pop_slot(state);
    if (!ta_to_numeric(state, &index)) return false;
    if (ta_tag_kind(index.bits) != TA_NUMBER)
        return ta_numeric_type_error(state, index, "BigInt width must convert to Number");
    if (index.number <= -1 || index.number > 9007199254740991.0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "BigInt width is outside the index range");
    uint64_t bits = index.number > 0 ? (uint64_t)index.number : 0;
    if (!ta_binary_primitive(state, &value, TA_HINT_NUMBER)) return false;
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert Number to BigInt");
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_BIGINT)) return false;
    double handle = ta_pop(state);
    const ta_bigint *integer = ta_bigint_at(state, handle);
    if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_bigint *result = ta_bigint_narrow(ta_heap_arena(state), integer, (ta_bigint_narrowing){.bits = bits, .signed_result = signed_result});
    return result == integer ? ta_push(state, handle) : ta_managed_store(state, result);
}
