/* %ArrayIteratorPrototype%.next (ECMA-262 23.1.5.1) over a Proxy or an array-like whose length is an
 * accessor, on the driver TA_DRIVER_ARRAY_STEP (docs/native-drivers.md): the iterator made by
 * Array.prototype's keys, values, entries or @@iterator of one reads its length and its element by
 * Get, each a request of Reflect.get (the proxy's traps, the getters), the length's ToLength of an
 * object a request of Number. The index is read before the length and set to the next before the
 * element is read, so a next() the getters call sees them as the spec orders them. A native next()
 * call answers the iteration result; a for-of's step answers the value, or the done marker. */
#include "runtime.h"

/* The operands: the iterator, what its answer is (TA_ARRAY_STEP_RESULT or TA_ARRAY_STEP_VALUE), and
 * the index the step read at its start (step 6). */
enum { TA_ARRAY_STEP_ITERATOR = 1, TA_ARRAY_STEP_ANSWER, TA_ARRAY_STEP_INDEX };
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
    double index = driver->locals[TA_ARRAY_STEP_INDEX].number;
    switch (input->step) {
        case TA_ARRAY_STEP_START:
            return ta_array_step_get(state, driver, &(ta_driver_read){source, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                TA_ARRAY_STEP_LENGTH, &value});
        case TA_ARRAY_STEP_LENGTH: {
            if (ta_tag_kind(value.bits) != TA_NUMBER)
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                    ta_pack_value(TA_VOID, 0), &value, 1, TA_ARRAY_STEP_LENGTH});
            double length = value.number > 0 ? value.number : 0; /* ToLength: NaN and negatives are 0. */
            if (index >= length) {
                it->done = true;
                it->current = ta_tag_prefix(TA_VOID);
                return ta_array_step_answer(state, driver, it);
            }
            it->index = (uint64_t)index + 1;
            if (it->mode == TA_ITER_KEYS) {
                it->current = (ta_binary64){.number = index}.bits;
                return ta_array_step_answer(state, driver, it);
            }
            ta_binary64 key = (ta_binary64){.number = index};
            if (!ta_value_string(state, key)) return false;
            key = ta_pack_value(TA_STRING, ta_pop(state));
            return ta_array_step_get(state, driver, &(ta_driver_read){source, key, TA_ARRAY_STEP_GOT, &value});
        }
        case TA_ARRAY_STEP_GOT: {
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
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(request->iterator));
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_binary64 operands[] = {request->iterator, {.number = request->answer}, {.number = (double)object->value.iterator->index}};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ARRAY_STEP, .operands = operands, .count = 3,
            .truth_result = request->truth_result, .return_mode = request->return_mode})) return false;
    ta_driver_continue(ta_frame_top(state), TA_ARRAY_STEP_START);
    return true;
}

bool ta_array_step_by_driver(const ta_tinyscript_executor *state, const ta_iterator *it)
{
    if (!it->array_like || it->done || it->source == TA_REGEXPSTRING) return false;
    ta_binary64 source = ta_pack_value(it->source, it->receiver);
    if (ta_proxy_object(state, source)) return true;
    /* A length getter is guest code; a typed array's length is TypedArrayLength, never a Get. */
    if (it->source != TA_RECORD || !ta_has_guest_accessors(state)) return false;
    const ta_record *record = ta_record_at(state, it->receiver);
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw;
    return record && !ta_typed_indices(record) && ta_chain_lookup(state, (ta_key_query){source, &key}, &raw) &&
        ta_tag_kind(raw) == TA_ACCESSOR;
}
