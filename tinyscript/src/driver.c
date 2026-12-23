/* The VM scheduler's drivers (docs/native-drivers.md): the promise job loop, promise resolution,
 * async functions, await, async generators and the replay of a restartable native run as C state
 * machines whose record is a frame's locals (every other built-in that runs guest code is bytecode,
 * under builtins/). A step returns to the interpreter with a
 * request (a call, the take of a promise job, a guest body's frame), and the interpreter resumes the
 * driver with the request's result or exception at a later step of its run loop, never from C
 * (d-native-reentry): a driver never resumes synchronously.
 *
 * The frame's function is ta_driver_function, the same for every executor and module. Its
 * continuation kind distinguishes it from guest code; position holds an explicit resume state:
 * returned while a request is outstanding, threw when unwinding catches its exception, continue
 * otherwise. ta_unwind roots a caught payload on the value stack until the next resume.
 * Local 0 holds the driver's kind and step, locals 1 to 7 its operands; the
 * collector roots them as any frame's locals, and parking copies them with the frame. */
#include "runtime.h"

enum { TA_DRIVER_STEP = 256 };

static const ta_type ta_driver_type = {.count = 0, .result = TA_DYNAMIC};
const ta_prepared_function ta_driver_function = {
    .type = &ta_driver_type,
    .continuation = TA_CONTINUATION_DRIVER,
    .local_count = TA_DRIVER_SLOTS,
    .root_count = TA_DRIVER_SLOTS,
    .frame_width = TA_DRIVER_SLOTS,
};

/* Each kind's steps, by kind. */
typedef bool (*ta_driver_steps)(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
static const ta_driver_steps ta_driver_kinds[TA_DRIVER_KINDS] = {
    [TA_DRIVER_JOBS] = ta_promise_jobs,
    [TA_DRIVER_RESOLVE] = ta_promise_resolve_steps,
    [TA_DRIVER_ASYNC] = ta_promise_async_steps,
    [TA_DRIVER_AWAIT] = ta_promise_await_steps,
    [TA_DRIVER_ASYNC_GENERATOR] = ta_promise_async_generator_steps,
    [TA_DRIVER_REPLAY] = ta_replay_steps,
};

bool ta_driver_start(ta_tinyscript_executor *state, const ta_driver_start_spec *spec)
{
    if (spec->count > TA_DRIVER_SLOTS - 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t base = state->hot.value_count;
    ta_frame *frame = ta_push_frame(state, TA_DRIVER_SLOTS);
    if (frame == NULL) return false;
    frame->function = &ta_driver_function;
    frame->position = TA_CONTINUATION_CONTINUE;
    frame->generator = 0;
    frame->value_base = base;
    frame->truth_result = spec->truth_result;
    frame->return_mode = spec->return_mode;
    frame->locals[0] = (ta_binary64){.number = spec->kind};
    for (uint32_t i = 1; i < TA_DRIVER_SLOTS; ++i)
        frame->locals[i] = i - 1 < spec->count ? spec->operands[i - 1] : ta_pack_value(TA_VOID, 0);
    return true;
}

void ta_driver_await(ta_frame *driver, uint32_t step)
{
    unsigned kind = (unsigned)driver->locals[0].number % TA_DRIVER_STEP;
    driver->locals[0] = (ta_binary64){.number = kind + (double)step * (double)TA_DRIVER_STEP};
    driver->position = TA_CONTINUATION_RETURNED;
}

void ta_driver_continue(ta_frame *driver, uint32_t step)
{
    unsigned kind = (unsigned)driver->locals[0].number % TA_DRIVER_STEP;
    driver->locals[0] = (ta_binary64){.number = kind + (double)step * (double)TA_DRIVER_STEP};
    driver->position = TA_CONTINUATION_CONTINUE;
}

bool ta_driver_call(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_call_spec *call)
{
    ta_driver_await(driver, call->step);
    if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->callee)) return false;
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_push_slot(state, call->arguments[i])) return false;
    return ta_push(state, call->count) && ta_call_native(state, (ta_native_frame){.width = call->count, .counted = true});
}

bool ta_driver_construct(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_call_spec *call)
{
    ta_driver_await(driver, call->step);
    if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->callee) || !ta_push_slot(state, call->callee)) return false;
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_push_slot(state, call->arguments[i])) return false;
    return ta_push(state, call->count) &&
        ta_call_native(state, (ta_native_frame){.width = call->count, .counted = true, .construct = true, .has_receiver = true});
}

bool ta_driver_return(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    state->hot.value_count = driver->value_base;
    return ta_push_slot(state, value) && ta_leave_frame(state);
}

bool ta_driver_throw(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    state->hot.value_count = driver->value_base;
    ta_pop_frame(state);
    return ta_throw_value(state, value);
}

/* The driver at the top has reached one of its resume states: a request returned (2), threw (3),
 * or there was none (4). Its step runs with the value stack at its base and the position at 4 until
 * it makes a request. */
bool ta_driver_resume(ta_tinyscript_executor *state)
{
    ta_frame *driver = ta_frame_top(state);
    uint32_t at = driver->position;
    driver->position = TA_CONTINUATION_CONTINUE; /* The resume itself is outside the request's catch. */
    if (at != TA_CONTINUATION_RETURNED && at != TA_CONTINUATION_THREW && at != TA_CONTINUATION_CONTINUE)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* No step holds a pointer into the heap yet, and a result is on the value stack: a step that
     * builds a large result collects as a guest loop's intrinsics do. A throw may be only in the
     * executor's thrown value, which is no root, so it does not. */
    if (__builtin_expect(at != TA_CONTINUATION_THREW && state->hot.managed.capacity - state->hot.managed.used < state->session.collect_below, 0))
        ta_collect_under_pressure(state);
    ta_driver_input input = {.how = at == TA_CONTINUATION_RETURNED ? TA_DRIVER_INPUT_RETURNED : at == TA_CONTINUATION_THREW ?
        TA_DRIVER_INPUT_THREW : TA_DRIVER_INPUT_STARTED, .value = ta_pack_value(TA_VOID, 0)};
    if (at != TA_CONTINUATION_CONTINUE && state->hot.value_count > driver->value_base)
        input.value = state->hot.values[state->hot.value_count - 1];
    else if (at == TA_CONTINUATION_THREW) input.value = (ta_binary64){.bits = state->thrown.bits};
    state->hot.value_count = driver->value_base;
    double word = driver->locals[0].number;
    unsigned kind = (unsigned)word % TA_DRIVER_STEP;
    input.step = (uint32_t)(word / (double)TA_DRIVER_STEP);
    if (kind >= TA_DRIVER_KINDS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_driver_kinds[kind](state, driver, &input);
}
