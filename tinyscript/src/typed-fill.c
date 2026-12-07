/* The rest of a typed array's fill from an array-like (InitializeTypedArrayFromArrayLike, ECMA-262
 * 23.2.5.1.5; SetTypedArrayFromArrayLike, 23.2.3.26.2) on the driver TA_DRIVER_TYPED_FILL
 * (docs/native-drivers.md), once the native fill meets an element whose Get or conversion can be
 * guest code. Each element is a Get (ta_driver_get: a getter or a proxy's trap is a request), then
 * TypedArraySetElement: a primitive's in C, an object's a request of the restartable native
 * TYPEDARRAY_SET_ELEMENT, whose ToNumber or ToBigInt replays its valueOf, toString or
 * @@toPrimitive. The answer is the new typed array for a constructor, undefined for set. */
#include "runtime.h"

/* The operands: the source, the target, k (the next index read), its length, the target's offset,
 * the answer, and the target's length before the source's length was read (set's targetLength). */
enum { TA_FILL_SOURCE = 1, TA_FILL_TARGET, TA_FILL_INDEX, TA_FILL_LENGTH, TA_FILL_OFFSET, TA_FILL_ANSWER, TA_FILL_LIMIT };
/* The phases: the next element's Get, its value, its store answered; the source's length read
 * (a length below 0 is not read yet: set from a Proxy), its ToLength answered. */
enum { TA_FILL_GET = 1, TA_FILL_GOT, TA_FILL_STORED, TA_FILL_LENGTH_READ, TA_FILL_LENGTH_GOT };
/* The elements a step answers in C before it lets the run loop go on (a bounded scan). */
enum { TA_FILL_BUDGET = 1024 };

bool ta_typed_fill_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 *locals = driver->locals, value = input->value;
    uint32_t step = input->step;
    for (unsigned budget = 0;; ++budget) {
        switch (step) {
            case TA_FILL_LENGTH_READ: {
                ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_FILL_SOURCE],
                    ta_pack_value(TA_STRING, TA_FIELD_LENGTH), TA_FILL_LENGTH_GOT, &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_FILL_LENGTH_GOT: { /* LengthOfArrayLike(src), then srcLength + targetOffset > targetLength. */
                if (ta_tag_kind(value.bits) != TA_NUMBER)
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                        ta_pack_value(TA_VOID, 0), &value, 1, TA_FILL_LENGTH_GOT});
                double n = value.number > 0 ? ta_round_integral(TA_OP_F64_TRUNC, value.number) : 0;
                if (n > 9007199254740991.0) n = 9007199254740991.0;
                if (n + locals[TA_FILL_OFFSET].number > locals[TA_FILL_LIMIT].number)
                    return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
                locals[TA_FILL_LENGTH] = (ta_binary64){.number = n};
                step = TA_FILL_GET;
                continue;
            }
            case TA_FILL_STORED: locals[TA_FILL_INDEX].number += 1;
            /* fall through */
            case TA_FILL_GET: {
                if (locals[TA_FILL_INDEX].number >= locals[TA_FILL_LENGTH].number)
                    return ta_driver_return(state, driver, locals[TA_FILL_ANSWER]);
                if (budget >= TA_FILL_BUDGET) {
                    ta_driver_continue(driver, TA_FILL_GET);
                    return true;
                }
                ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_FILL_SOURCE],
                    ta_pack_value(TA_NUMBER, locals[TA_FILL_INDEX].number), TA_FILL_GOT, &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            }
            /* fall through */
            case TA_FILL_GOT: {
                ta_binary64 index = ta_pack_value(TA_NUMBER, locals[TA_FILL_OFFSET].number + locals[TA_FILL_INDEX].number);
                if (ta_object_type(ta_tag_kind(value.bits))) {
                    const ta_binary64 arguments[3] = {locals[TA_FILL_TARGET], index, value};
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_TYPEDARRAY_SET_ELEMENT),
                        locals[TA_FILL_TARGET], arguments, 3, TA_FILL_STORED});
                }
                if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_FILL_TARGET], index.number, value})) return false;
                step = TA_FILL_STORED;
                continue;
            }
            default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
    }
}

bool ta_typed_fill_start(ta_tinyscript_executor *state, const ta_typed_fill_request *request)
{
    const ta_typed_fill *fill = request->fill;
    const ta_binary64 operands[] = {fill->source, fill->target, {.number = fill->index}, {.number = fill->length},
        {.number = fill->offset}, fill->answer, {.number = fill->limit}};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_TYPED_FILL, .operands = operands, .count = 7,
            .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), fill->length < 0 ? TA_FILL_LENGTH_READ : TA_FILL_GET);
    return true;
}
