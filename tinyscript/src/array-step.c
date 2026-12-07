/* %ArrayIteratorPrototype%.next (ECMA-262 23.1.5.1) over a Proxy, on the driver TA_DRIVER_ARRAY_STEP
 * (docs/native-drivers.md): the iterator made by Array.prototype's keys, values, entries or
 * @@iterator of a proxy reads its length and its element by Get, each a request of Reflect.get (the
 * proxy's traps), the length's ToLength of an object a request of Number. A native next() call
 * answers the iteration result; a for-of's step answers the value, or the done marker. */
#include "runtime.h"

/* The operands: the iterator, and what its answer is (TA_ARRAY_STEP_RESULT or TA_ARRAY_STEP_VALUE). */
enum { TA_ARRAY_STEP_ITERATOR = 1, TA_ARRAY_STEP_ANSWER };
/* The phases: the start, the length read (then its ToLength), the element read. */
enum { TA_ARRAY_STEP_START = 1, TA_ARRAY_STEP_LENGTH, TA_ARRAY_STEP_GOT };

static ta_iterator *ta_array_step_iterator(ta_tinyscript_executor *state, const ta_frame *driver)
{
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(driver->locals[TA_ARRAY_STEP_ITERATOR]));
    return object ? object->value.iterator : NULL;
}

/* The step's answer: the iteration result for next(), the value or the done marker for a for-of. */
static bool ta_array_step_answer(ta_tinyscript_executor *state, ta_frame *driver, ta_iterator *it)
{
    if (driver->locals[TA_ARRAY_STEP_ANSWER].number == (double)TA_ARRAY_STEP_VALUE)
        return ta_driver_return(state, driver, (ta_binary64){.bits = it->done ? ta_tag_prefix(0) : it->current});
    if (!ta_iteration_result(state, (ta_binary64){.bits = it->current}, it->done)) return false;
    return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* A Get of the proxy's member as the step (the length, or the element at the iterator's index). */
static bool ta_array_step_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_read *read)
{
    ta_driver_got got = ta_driver_get(state, driver, read);
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_array_step_steps(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, read->step, *read->value});
}

bool ta_array_step_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_iterator *it = ta_array_step_iterator(state, driver);
    if (!it) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 source = ta_pack_value(it->source, it->receiver), value = input->value;
    switch (input->step) {
        case TA_ARRAY_STEP_START:
            return ta_array_step_get(state, driver, &(ta_driver_read){source, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                TA_ARRAY_STEP_LENGTH, &value});
        case TA_ARRAY_STEP_LENGTH: {
            if (ta_tag_kind(value.bits) != TA_NUMBER)
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                    ta_pack_value(TA_VOID, 0), &value, 1, TA_ARRAY_STEP_LENGTH});
            double length = value.number > 0 ? value.number : 0; /* ToLength: NaN and negatives are 0. */
            if ((double)it->index >= length) {
                it->done = true;
                it->current = ta_tag_prefix(TA_VOID);
                return ta_array_step_answer(state, driver, it);
            }
            if (it->mode == TA_ITER_KEYS) {
                it->current = (ta_binary64){.number = (double)it->index++}.bits;
                return ta_array_step_answer(state, driver, it);
            }
            ta_binary64 key = (ta_binary64){.number = (double)it->index};
            if (!ta_value_string(state, key)) return false;
            key = ta_pack_value(TA_STRING, ta_pop(state));
            return ta_array_step_get(state, driver, &(ta_driver_read){source, key, TA_ARRAY_STEP_GOT, &value});
        }
        case TA_ARRAY_STEP_GOT: {
            double index = (double)it->index++;
            if (it->mode == TA_ITER_ENTRIES) {
                if (!ta_iterator_pair(state, (ta_binary64){.number = index}.bits, value.bits)) return false;
                it->current = ta_pack_value(TA_ARRAY, ta_pop(state)).bits;
            } else it->current = value.bits;
            return ta_array_step_answer(state, driver, it);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_array_step_start(ta_tinyscript_executor *state, const ta_array_step *request)
{
    const ta_binary64 operands[] = {request->iterator, {.number = request->answer}};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ARRAY_STEP, .operands = operands, .count = 2,
            .truth_result = request->truth_result, .return_mode = request->return_mode})) return false;
    ta_driver_continue(ta_frame_top(state), TA_ARRAY_STEP_START);
    return true;
}

bool ta_array_step_over_proxy(const ta_tinyscript_executor *state, const ta_iterator *it)
{
    return it->array_like && !it->done && it->source != TA_REGEXPSTRING && ta_proxy_object(state, ta_pack_value(it->source, it->receiver));
}
