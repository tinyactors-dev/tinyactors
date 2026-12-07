/* Invoke(V, P) with no arguments (ECMA-262 7.3.21) on the driver TA_DRIVER_INVOKE
 * (docs/native-drivers.md): GetV(V, P) by ta_driver_get (a getter or a proxy's trap a request), then
 * the method's call with V as this, a request. Object.prototype.toLocaleString is Invoke(this,
 * "toString"). */
#include "runtime.h"

/* The operands: V, then the method once read. The phases: the start, the method read, its call. */
enum { TA_INVOKE_VALUE = 1, TA_INVOKE_KEY };
enum { TA_INVOKE_START = 1, TA_INVOKE_GOT, TA_INVOKE_CALLED };

bool ta_invoke_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 *locals = driver->locals, method = input->value;
    switch (input->step) {
        case TA_INVOKE_START: {
            uint8_t kind = ta_tag_kind(locals[TA_INVOKE_VALUE].bits);
            if (kind == TA_VOID || kind == TA_NULL) /* GetV's ToObject. */
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot read a method of null or undefined");
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_INVOKE_VALUE], locals[TA_INVOKE_KEY], TA_INVOKE_GOT, &method});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        } /* fallthrough: the method, read in C */
        case TA_INVOKE_GOT:
            if (!ta_callable(method)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The method Invoke reads is not a function");
            return ta_driver_call(state, driver, &(ta_driver_call_spec){method, locals[TA_INVOKE_VALUE], NULL, 0, TA_INVOKE_CALLED});
        case TA_INVOKE_CALLED: return ta_driver_return(state, driver, input->value);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_invoke_start(ta_tinyscript_executor *state, const ta_invoke_request *request)
{
    const ta_binary64 operands[] = {request->value, request->key};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_INVOKE, .operands = operands, .count = 2,
            .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_INVOKE_START);
    return true;
}
