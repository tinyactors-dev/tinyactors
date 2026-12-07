/* Invoke(V, P) with no arguments (ECMA-262 7.3.21) on the driver TA_DRIVER_INVOKE
 * (docs/native-drivers.md): GetV(V, P) by ta_driver_get (a getter or a proxy's trap a request), then
 * the method's call with V as this, a request. Object.prototype.toLocaleString is Invoke(this,
 * "toString"). %IteratorPrototype%[@@dispose] and %AsyncIteratorPrototype%[@@asyncDispose] run on
 * the same driver: GetMethod(this, "return"), then its call; the async one answers a promise that
 * the call's result, awaited, settles with undefined, and that any abrupt step rejects. */
#include "runtime.h"

/* The operands: V, then the method once read (the async dispose: its promise); the value an await
 * settled with is the last. The phases: Invoke's start, the method read, its call; dispose's; async
 * dispose's, the await's attachment, and the await fulfilled or rejected. */
enum { TA_INVOKE_VALUE = 1, TA_INVOKE_KEY, TA_INVOKE_SETTLED = TA_DRIVER_SLOTS - 1 };
enum { TA_INVOKE_PROMISE = TA_INVOKE_KEY };
enum {
    TA_INVOKE_START = 1, TA_INVOKE_GOT, TA_INVOKE_CALLED, TA_INVOKE_DISPOSE, TA_INVOKE_DISPOSE_GOT, TA_INVOKE_DISPOSE_CALLED,
    TA_INVOKE_ASYNC_DISPOSE, TA_INVOKE_ASYNC_GOT, TA_INVOKE_ASYNC_CALLED, TA_INVOKE_ASYNC_AWAITING, TA_INVOKE_ASYNC_FULFILLED,
    TA_INVOKE_ASYNC_REJECTED
};

/* The async dispose's promise settled (a rejection when rejected), and answered unless resumed. */
typedef struct { ta_binary64 value; bool rejected, resumed; } ta_invoke_settle;

static bool ta_invoke_settle_promise(ta_tinyscript_executor *state, ta_frame *driver, const ta_invoke_settle *settle)
{
    ta_binary64 promise = driver->locals[TA_INVOKE_PROMISE];
    if (!ta_promise_conclude(state, &(ta_promise_conclusion){promise, settle->value, settle->rejected})) return false;
    return ta_driver_return(state, driver, settle->resumed ? ta_pack_value(TA_VOID, 0) : promise);
}

/* An error of a kind made and settling the async dispose's promise as a rejection. */
static bool ta_invoke_reject(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    ta_binary64 error;
    if (!ta_iterate_error_value(state, &(ta_iterate_error){TA_ERROR_TYPEERROR, message}, &error)) return false;
    return ta_invoke_settle_promise(state, driver, &(ta_invoke_settle){error, true, false});
}

/* The return method GetMethod read, and whether the dispose is the async one. */
typedef struct { ta_binary64 method; bool async; } ta_invoke_return;

/* GetMethod(this, "return"): undefined answers at once (undefined, or the promise fulfilled). */
static bool ta_invoke_dispose_method(ta_tinyscript_executor *state, ta_frame *driver, ta_invoke_return read)
{
    ta_binary64 method = read.method;
    bool async = read.async;
    uint8_t kind = ta_tag_kind(method.bits);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (kind == TA_VOID || kind == TA_NULL)
        return async ? ta_invoke_settle_promise(state, driver, &(ta_invoke_settle){undefined, false, false}) : ta_driver_return(state, driver, undefined);
    if (!ta_callable(method)) {
        if (async) return ta_invoke_reject(state, driver, "The iterator's return is not a function");
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The iterator's return is not a function");
    }
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, driver->locals[TA_INVOKE_VALUE], NULL, 0,
        async ? TA_INVOKE_ASYNC_CALLED : TA_INVOKE_DISPOSE_CALLED});
}

static bool ta_invoke_dispose_read(ta_tinyscript_executor *state, ta_frame *driver, bool async)
{
    ta_binary64 self = driver->locals[TA_INVOKE_VALUE], method;
    uint8_t kind = ta_tag_kind(self.bits);
    if (kind == TA_VOID || kind == TA_NULL) { /* GetV's ToObject. */
        static const char message[] = "Cannot read the return method of null or undefined";
        return async ? ta_invoke_reject(state, driver, message) : ta_language_error(state, TA_ERROR_TYPEERROR, message);
    }
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){self, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN),
        async ? TA_INVOKE_ASYNC_GOT : TA_INVOKE_DISPOSE_GOT, &method});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_invoke_dispose_method(state, driver, (ta_invoke_return){method, async});
}

bool ta_invoke_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, method = input->value, undefined = ta_pack_value(TA_VOID, 0);
    if (input->how == TA_DRIVER_INPUT_THREW) {
        /* IfAbruptRejectPromise in the async dispose; elsewhere the throw is the driver's. */
        if (input->step >= TA_INVOKE_ASYNC_DISPOSE)
            return ta_invoke_settle_promise(state, driver, &(ta_invoke_settle){input->value, true, false});
        return ta_driver_throw(state, driver, input->value);
    }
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
        case TA_INVOKE_DISPOSE: return ta_invoke_dispose_read(state, driver, false);
        case TA_INVOKE_DISPOSE_GOT: return ta_invoke_dispose_method(state, driver, (ta_invoke_return){method, false});
        case TA_INVOKE_DISPOSE_CALLED: return ta_driver_return(state, driver, undefined);
        case TA_INVOKE_ASYNC_DISPOSE: return ta_invoke_dispose_read(state, driver, true);
        case TA_INVOKE_ASYNC_GOT: return ta_invoke_dispose_method(state, driver, (ta_invoke_return){method, true});
        case TA_INVOKE_ASYNC_CALLED: { /* PromiseResolve(%Promise%, result), then the promise settles with undefined. */
            const ta_binary64 saved[TA_DRIVER_SLOTS - 2] = {locals[TA_INVOKE_VALUE], locals[TA_INVOKE_PROMISE], undefined, undefined, undefined, undefined};
            bool waiting = false;
            if (!ta_promise_await_driver(state, driver, &(ta_driver_await_spec){input->value, saved, TA_DRIVER_INVOKE, TA_INVOKE_ASYNC_FULFILLED,
                    TA_INVOKE_ASYNC_REJECTED, TA_INVOKE_ASYNC_AWAITING, &waiting})) return false;
            return waiting || ta_driver_return(state, driver, locals[TA_INVOKE_PROMISE]);
        }
        case TA_INVOKE_ASYNC_AWAITING: return ta_driver_return(state, driver, locals[TA_INVOKE_PROMISE]); /* The reaction attached. */
        case TA_INVOKE_ASYNC_FULFILLED: return ta_invoke_settle_promise(state, driver, &(ta_invoke_settle){undefined, false, true});
        case TA_INVOKE_ASYNC_REJECTED: return ta_invoke_settle_promise(state, driver, &(ta_invoke_settle){locals[TA_INVOKE_SETTLED], true, true});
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

bool ta_invoke_dispose_start(ta_tinyscript_executor *state, const ta_dispose_request *request)
{
    bool async = request->async;
    ta_binary64 operands[] = {request->value, ta_pack_value(TA_VOID, 0)};
    if (async) {
        if (!ta_promise_make(state)) return false;
        operands[TA_INVOKE_PROMISE - 1] = ta_pop_slot(state);
    }
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_INVOKE, .operands = operands, .count = 2,
            .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), async ? TA_INVOKE_ASYNC_DISPOSE : TA_INVOKE_DISPOSE);
    return true;
}
