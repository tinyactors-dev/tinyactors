/* The HTML standard's timers (8.6) over the host: setTimeout and clearTimeout, and the DOM
 * standard's AbortSignal.timeout, a timer whose handler aborts its signal.
 *
 * A timer is an async request of host protocol version 2, [1, id, "timer.set", [delay]], whose id
 * is the timer's handle; the host answers [2, id, undefined] once delay milliseconds have passed, on
 * its clock (the CLI's real one, a replay's transcript clock). The request's entry in the executor's
 * pending requests holds the timer's settle array: the callback (bound to the extra arguments when
 * there are some) as its fulfilment handler, which the reply's job calls with the reply's value,
 * no rejection handler, and a mark that tells a timer from another async request. clearTimeout
 * drops the entry and tells the host with the notification [4, "timer.cancel", [id]], so a reply
 * that comes after it is refused and runs nothing.
 *
 * A timer costs its entry while it is pending and nothing once it fired; a session with a pending
 * timer is not at rest, as one with any async request in flight is. */
#include "runtime.h"

enum { TA_TIMER_FULFILLED, TA_TIMER_REJECTED, TA_TIMER_MARK, TA_TIMER_WIDTH };

static ta_binary64 ta_timer_undefined(void)
{
    return ta_pack_value(TA_VOID, 0);
}

/* The host frame for method: its name, then its one argument in an array, pushed as tinyscript:host's
 * requestAsync and notify push theirs. */
static bool ta_timer_frame(ta_tinyscript_executor *state, const char *method, ta_binary64 argument)
{
    return ta_ascii_value(state, ta_text(method)) && ta_array_from_arguments(state, (ta_native_arguments){&argument, 1}, false);
}

/* The effect a timer native ends with, its call's result result once the run goes on. */
static bool ta_timer_effect(ta_tinyscript_executor *state, uint32_t intrinsic, ta_binary64 result)
{
    state->effect_result = result.bits;
    if (ta_effect(state, intrinsic)) return true;
    if (state->hot.status != TA_TINYSCRIPT_NOTIFY) state->effect_result = 0;
    return false;
}

/* A timer (the caller checks the protocol version): handler called once delay milliseconds passed,
 * and the native ends with the timer.set request, its call's result result. */
typedef struct { ta_binary64 handler; double delay; ta_binary64 result; } ta_timer_spec;

static bool ta_timer_start(ta_tinyscript_executor *state, const ta_timer_spec *timer)
{
    if (state->next_request > UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_push_slot(state, timer->handler)) return false; /* Held while the frame is made. */
    const ta_binary64 settle[TA_TIMER_WIDTH] = {timer->handler, ta_timer_undefined(), ta_pack_value(TA_BOOLEAN, 1)};
    if (!ta_timer_frame(state, "timer.set", ta_pack_value(TA_NUMBER, timer->delay)) ||
        !ta_array_from_arguments(state, (ta_native_arguments){settle, TA_TIMER_WIDTH}, false)) return false;
    return ta_timer_effect(state, TA_INTRINSIC_HOST_REQUEST_ASYNC, timer->result);
}

/* setTimeout(handler, timeout, ...arguments) (8.6, "timer initialization steps"): the timeout
 * converted to a number, 0 when it is not positive or NaN. */
static bool ta_timer_set(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_binary64 handler = args.count ? args.values[0] : ta_timer_undefined();
    if (!ta_callable(handler)) {
        if (ta_tag_kind(handler.bits) == TA_STRING)
            return ta_unsupported(state, "setTimeout with a string of code (a native compiles no code)");
        return ta_language_error(state, TA_ERROR_TYPEERROR, "setTimeout requires a function");
    }
    if (state->protocol != 2) return ta_unsupported(state, "setTimeout needs host protocol version 2");
    double delay = 0;
    if (args.count > 1 && ta_tag_kind(args.values[1].bits) != TA_VOID && !ta_require_number(state, args.values[1], &delay))
        return false;
    if (!(delay > 0)) delay = 0;
    uint32_t base = ta_stack_depth(state);
    if (args.count > 2) {
        /* The extra arguments bound after an undefined this, as the timer's task passes them. */
        if (!ta_push_slot(state, ta_timer_undefined())) return false;
        for (uint32_t i = 2; i < args.count; ++i)
            if (!ta_push_slot(state, args.values[i])) return false;
        if (!ta_make_bound(state, handler, (ta_native_arguments){&state->hot.values[base], args.count - 1})) return false;
        handler = ta_pop_slot(state);
        state->hot.value_count = base;
    }
    return ta_timer_start(state, &(ta_timer_spec){handler, delay, ta_pack_value(TA_NUMBER, (double)state->next_request)});
}

/* clearTimeout(id): a pending timer's entry dropped and the host told; anything else is ignored. */
static bool ta_timer_clear(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_binary64 handle = args.count ? args.values[0] : ta_timer_undefined();
    uint64_t settle = 0;
    ta_key key = ta_index_key(handle.number);
    ta_ordered_table *pending = state->pending_requests && ta_tag_kind(handle.bits) == TA_NUMBER ?
        ta_handle_slot(state, state->pending_requests)->value.table : NULL;
    const ta_array *entry = pending && ta_map_get(pending, &key, &settle) && ta_tag_kind(settle) == TA_ARRAY ?
        ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = settle})) : NULL;
    if (!entry || entry->length != TA_TIMER_WIDTH ||
        ta_array_element(state, entry, TA_TIMER_MARK) != ta_pack_value(TA_BOOLEAN, 1).bits)
        return ta_push_slot(state, ta_timer_undefined());
    if (ta_map_delete(pending, &key, &state->hot.managed) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (pending->size == 0) state->pending_requests = 0;
    return ta_timer_frame(state, "timer.cancel", handle) &&
        ta_timer_effect(state, TA_INTRINSIC_HOST_NOTIFY, ta_timer_undefined());
}

/* AbortSignal.timeout(milliseconds) (DOM 3.2): a new signal, and a timer whose handler is
 * AbortController.prototype.abort bound to a controller of the signal, which no program sees, and
 * a TimeoutError DOMException; it aborts the signal and dispatches the abort event as abort()
 * does. milliseconds is WebIDL's [EnforceRange] unsigned long long. */
bool ta_signal_timeout(ta_tinyscript_executor *state, ta_binary64 milliseconds)
{
    static const double largest = 9007199254740991.0; /* 2^53 - 1 */
    double delay;
    if (!ta_require_number(state, milliseconds, &delay)) return false;
    if (!(delay > -1 && delay < largest + 1))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "AbortSignal.timeout: milliseconds is outside the range of an unsigned long long");
    delay = delay < 1 ? 0 : (double)(uint64_t)delay;
    if (state->protocol != 2) return ta_unsupported(state, "AbortSignal.timeout needs host protocol version 2");
    uint32_t base = ta_stack_depth(state);
    ta_binary64 prototype;
    if (!ta_signal_new(state) ||
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ABORTCONTROLLER), &prototype) ||
        !ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), state->hot.values[base])) return false;
    double controller = ta_pop(state);
    ta_handle_slot(state, (uint32_t)controller)->value.ordinary.brand = TA_BRAND_ABORTCONTROLLER;
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, controller)) ||
        !ta_exception_new(state, "TimeoutError", "The operation was aborted due to timeout") ||
        !ta_make_bound(state, ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT),
            (ta_native_arguments){&state->hot.values[base + 1], 2})) return false;
    ta_binary64 handler = ta_pop_slot(state), signal = state->hot.values[base];
    state->hot.value_count = base;
    return ta_timer_start(state, &(ta_timer_spec){handler, delay, signal});
}

bool ta_timer_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    return call->id == TA_NATIVE_GLOBAL_SETTIMEOUT ? ta_timer_set(state, call->args) : ta_timer_clear(state, call->args);
}
