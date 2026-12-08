/* Native drivers (d-native-builtins, docs/native-drivers.md): a built-in that needs guest code runs
 * as a C state machine whose record is a frame's locals. A step returns to the interpreter with a
 * request (a call, the take of a promise job, a guest body's frame), and the interpreter resumes the
 * driver with the request's result or exception at a later step of its run loop, never from C
 * (d-native-reentry): a driver never resumes synchronously.
 *
 * The frame's function is ta_driver_function, the same for every executor and module, shaped like
 * the linked bridge (linked.c): instruction 0 opens a try block to 3 whose catch-all handler targets
 * 3, which takes the thrown value on the stack as a tagged catch does (ta_unwind), so a collection
 * while paused before the resume roots it; 2 resumes the driver with a returned value, 3 with a
 * thrown one, 4 with nothing. The position
 * is 2 exactly while a request is outstanding, so the catch-all catches only what a request throws;
 * otherwise it is 4. Local 0 holds the driver's kind and step, locals 1 to 7 its operands; the
 * collector roots them as any frame's locals, and parking copies them with the frame. */
#include "runtime.h"

enum { TA_DRIVER_RETURNED = 2, TA_DRIVER_THREW = 3, TA_DRIVER_CONTINUE = 4, TA_DRIVER_CODE = 5, TA_DRIVER_STEP = 256 };

static const ta_type ta_driver_type = {.count = 0, .result = TA_DYNAMIC};
static const ta_instruction ta_driver_code[TA_DRIVER_CODE] = {
    {.opcode = TA_OP_TRY_TABLE, .block_end = TA_DRIVER_THREW},
    {.opcode = TA_OP_UNREACHABLE}, {.opcode = TA_OP_UNREACHABLE}, {.opcode = TA_OP_UNREACHABLE}, {.opcode = TA_OP_UNREACHABLE},
};
/* The catch-all (its tag UINT32_MAX, TA_NO_TARGET) over the outstanding request. */
static const ta_handler ta_driver_handler = {.opening = 0, .tag = UINT32_MAX, .target = TA_DRIVER_THREW, .base = 0};
const ta_prepared_function ta_driver_function = {
    .type = &ta_driver_type,
    .handlers = (ta_handler *)(uintptr_t)&ta_driver_handler,
    .handler_count = 1,
    .instructions = (ta_instruction *)(uintptr_t)ta_driver_code,
    .count = TA_DRIVER_CODE,
    .local_count = TA_DRIVER_SLOTS,
    .root_count = TA_DRIVER_SLOTS,
    .frame_width = TA_DRIVER_SLOTS,
};

/* Each kind's steps, by kind. */
typedef bool (*ta_driver_steps)(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
static const ta_driver_steps ta_driver_kinds[TA_DRIVER_KINDS] = {
    [TA_DRIVER_JOBS] = ta_promise_jobs,
    [TA_DRIVER_RESOLVE] = ta_promise_resolve_steps,
    [TA_DRIVER_COPY] = NULL, /* Retired: builtins/object.ts. */
    [TA_DRIVER_ASSIGN] = NULL, /* Retired: builtins/object.ts. */
    [TA_DRIVER_VISIT] = NULL, /* Retired: src/visit.c's C loop, then builtins/ (arrVisit, taVisit, collForEach). */
    [TA_DRIVER_VISIT_ARRAYLIKE] = NULL, /* Retired: builtins/array.ts (arrVisit). */
    [TA_DRIVER_LISTING] = NULL, /* Retired: builtins/object.ts and proxy.ts. */
    [TA_DRIVER_SETLIKE] = NULL, /* Retired: builtins/collections.ts. */
    [TA_DRIVER_ARRAY_STEP] = NULL, /* Retired: builtins/array.ts. */
    [TA_DRIVER_TYPED_FILL] = NULL, /* Retired: builtins/typed-array.ts. */
    [TA_DRIVER_ELEMENTS] = NULL, /* Retired: builtins/array.ts. */
    [TA_DRIVER_ASYNC] = ta_promise_async_steps,
    [TA_DRIVER_AWAIT] = ta_promise_await_steps,
    [TA_DRIVER_ASYNC_GENERATOR] = ta_promise_async_generator_steps,
    [TA_DRIVER_PROMISE] = NULL, /* Retired: builtins/promise.ts. */
    [TA_DRIVER_PROMISE_COMBINE] = NULL, /* Retired: builtins/promise.ts. */
    [TA_DRIVER_ITERATE] = NULL, /* builtins/iterator.ts */
    [TA_DRIVER_SORT] = NULL, /* Retired: builtins/array.ts (arrSort). */
    [TA_DRIVER_JSON] = NULL, /* builtins/json.ts */
    [TA_DRIVER_REPLACE] = NULL, /* builtins/regexp-protocol.ts */
    [TA_DRIVER_REPLAY] = ta_replay_steps,
    [TA_DRIVER_DISPOSE] = NULL, /* Retired: builtins/disposable.ts. */
    [TA_DRIVER_EVENTS] = NULL, /* Retired: builtins/web.ts. */
    [TA_DRIVER_REGEXP] = NULL, /* builtins/regexp-protocol.ts */
    [TA_DRIVER_ZIP] = NULL, /* Retired: builtins/iterator.ts (iterZip). */
    [TA_DRIVER_FROM_ASYNC] = NULL, /* Retired: builtins/array.ts. */
    [TA_DRIVER_SHADOW_REALM] = NULL, /* Retired: builtins/shadow-realm.ts. */
    [TA_DRIVER_SPECIES] = NULL, /* Retired: builtins/array.ts, builtins/typed-array.ts. */
};

bool ta_driver_start(ta_tinyscript_executor *state, const ta_driver_start_spec *spec)
{
    if (spec->count > TA_DRIVER_SLOTS - 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t base = state->hot.value_count;
    ta_frame *frame = ta_push_frame(state, TA_DRIVER_SLOTS);
    if (frame == NULL) return false;
    frame->function = &ta_driver_function;
    frame->position = TA_DRIVER_CONTINUE;
    frame->generator = 0;
    frame->value_base = base;
    frame->truth_result = spec->truth_result;
    frame->return_mode = spec->return_mode;
    frame->locals[0] = (ta_binary64){.number = spec->kind};
    for (uint32_t i = 1; i < TA_DRIVER_SLOTS; ++i)
        frame->locals[i] = i - 1 < spec->count ? spec->operands[i - 1] : ta_pack_value(TA_VOID, 0);
    return true;
}

bool ta_driver_code_at(const ta_instruction *op)
{
    return op >= ta_driver_code && op < ta_driver_code + TA_DRIVER_CODE;
}

void ta_driver_await(ta_frame *driver, uint32_t step)
{
    unsigned kind = (unsigned)driver->locals[0].number % TA_DRIVER_STEP;
    driver->locals[0] = (ta_binary64){.number = kind + (double)step * (double)TA_DRIVER_STEP};
    driver->position = TA_DRIVER_RETURNED;
}

ta_driver_kind ta_driver_kind_of(const ta_frame *driver)
{
    return (ta_driver_kind)((unsigned)driver->locals[0].number % TA_DRIVER_STEP);
}

bool ta_driver_step_of(const ta_frame *frame, uint32_t *step)
{
    if (frame->function != &ta_driver_function) return false;
    *step = (uint32_t)(frame->locals[0].number / (double)TA_DRIVER_STEP);
    return true;
}

void ta_driver_continue(ta_frame *driver, uint32_t step)
{
    unsigned kind = (unsigned)driver->locals[0].number % TA_DRIVER_STEP;
    driver->locals[0] = (ta_binary64){.number = kind + (double)step * (double)TA_DRIVER_STEP};
    driver->position = TA_DRIVER_CONTINUE;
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

/* The driver at the top has reached one of its resume instructions: a request returned (2), threw (3),
 * or there was none (4). Its step runs with the value stack at its base and the position at 4 until
 * it makes a request. */
bool ta_driver_resume(ta_tinyscript_executor *state, const ta_instruction *op)
{
    ta_frame *driver = ta_frame_top(state);
    unsigned at = (unsigned)(op - ta_driver_code);
    /* No step holds a pointer into the heap yet, and a result is on the value stack: a step that
     * builds a large result collects as a guest loop's intrinsics do. A throw may be only in the
     * executor's thrown value, which is no root, so it does not. */
    if (__builtin_expect(at != TA_DRIVER_THREW && state->hot.managed.capacity - state->hot.managed.used < state->collect_below, 0))
        ta_collect_under_pressure(state);
    ta_driver_input input = {.how = at == TA_DRIVER_RETURNED ? TA_DRIVER_INPUT_RETURNED : at == TA_DRIVER_THREW ?
        TA_DRIVER_INPUT_THREW : TA_DRIVER_INPUT_STARTED, .value = ta_pack_value(TA_VOID, 0)};
    if (at != TA_DRIVER_CONTINUE && state->hot.value_count > driver->value_base)
        input.value = state->hot.values[state->hot.value_count - 1];
    else if (at == TA_DRIVER_THREW) input.value = (ta_binary64){.bits = state->thrown.bits};
    else if (at != TA_DRIVER_CONTINUE && at != TA_DRIVER_RETURNED) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    state->hot.value_count = driver->value_base;
    driver->position = TA_DRIVER_CONTINUE;
    double word = driver->locals[0].number;
    unsigned kind = (unsigned)word % TA_DRIVER_STEP;
    input.step = (uint32_t)(word / (double)TA_DRIVER_STEP);
    if (kind >= TA_DRIVER_KINDS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_driver_kinds[kind](state, driver, &input);
}
