/* Promises (ECMA-262 27.2). A promise is an ordinary record of brand TA_BRAND_PROMISE whose
 * internal slots are native fields (ta_promise_record): its state, 0 pending, 1 fulfilled, 2 rejected,
 * its result, whether it was ever handled, and its pending reactions, a guest array. The constructor, the prototype methods, the statics and the jobs run as
 * one guest library body, the promise driver (the tinyscript.promise section names it), which a
 * native starts as a frame and returns to the run loop (d-native-reentry); the body reaches the
 * engine through promise_operation. The job queue is a guest array the executor holds while a job
 * is queued; when the export an invocation called ends with jobs queued, its outcome waits on the
 * value stack while the driver runs them (ta_promise_drain). */
#include "runtime.h"

enum ta_promise_operation {
    TA_PROMISE_QUEUE = 2, /* 1 was the guest job loop's take, now the native job loop's (ta_promise_jobs). */
     TA_PROMISE_STATE, TA_PROMISE_NEW, TA_PROMISE_INTRINSIC, TA_PROMISE_IS_CONSTRUCTOR,
    TA_PROMISE_RESUMER, TA_PROMISE_REQUESTS, TA_PROMISE_IS_YIELD, TA_PROMISE_SETTLED,
    TA_PROMISE_FROM_SYNC, /* An async-from-sync iterator's step (27.1.6.4): the driver's from-sync mode. */
    TA_PROMISE_PERFORM, /* PerformPromiseThen's end (27.2.5.4.1): a reaction [capability, fulfilled, rejected]. */
    TA_PROMISE_SETTLE, /* FulfillPromise and RejectPromise (27.2.1.4, 27.2.1.7): [value, state]. */
    TA_PROMISE_RESOLVING, /* CreateResolvingFunctions (27.2.1.3): [resolve, reject], natives. */
    TA_PROMISE_DRIVER = 16, /* 16 + mode: the promise driver in that mode, as a call. */
    TA_PROMISE_GENERATOR_DRIVER = 32 /* 32 + mode: the async generator driver in that mode, as a call. */
};

enum ta_promise_mode {
    TA_PROMISE_JOB = 0, /* One job of the native job loop: a thenable's, or an async function's. */
    TA_PROMISE_CONSTRUCT, TA_PROMISE_THEN_MODE, TA_PROMISE_CATCH_MODE, TA_PROMISE_FINALLY_MODE,
    TA_PROMISE_RESOLVE_MODE, TA_PROMISE_REJECT_MODE, TA_PROMISE_WITH_RESOLVERS_MODE, TA_PROMISE_TRY_MODE,
    TA_PROMISE_ALL_MODE, TA_PROMISE_ALL_SETTLED_MODE, TA_PROMISE_ANY_MODE, TA_PROMISE_RACE_MODE, TA_PROMISE_ASYNC_MODE,
    TA_PROMISE_AWAIT_MODE, TA_PROMISE_SETTLE_MODE,
    TA_PROMISE_CALLED_MODES, /* The modes an operation from TA_PROMISE_DRIVER names; those after only by name. */
    TA_PROMISE_FROM_SYNC_MODE = TA_PROMISE_CALLED_MODES
};
_Static_assert((int)TA_PROMISE_DRIVER + (int)TA_PROMISE_CALLED_MODES <= (int)TA_PROMISE_GENERATOR_DRIVER, "the driver's operations end where the async generator driver's begin");

/* The async generator driver's modes: a request (next, throw or return, as the resumer's kinds), and
 * the continuation of what it awaited. */
enum { TA_ASYNC_GENERATOR_CONTINUE = 3, TA_ASYNC_GENERATOR_MODES };

/* The driver's mode for each native from PROMISE_THEN on, in native-abi order. */
static const uint8_t ta_promise_modes[] = {
    TA_PROMISE_THEN_MODE, TA_PROMISE_CATCH_MODE, TA_PROMISE_FINALLY_MODE, TA_PROMISE_RESOLVE_MODE, TA_PROMISE_REJECT_MODE,
    TA_PROMISE_ALL_MODE, TA_PROMISE_ALL_SETTLED_MODE, TA_PROMISE_ANY_MODE, TA_PROMISE_RACE_MODE,
    TA_PROMISE_WITH_RESOLVERS_MODE, TA_PROMISE_TRY_MODE
};
_Static_assert(sizeof ta_promise_modes == TA_NATIVE_PROMISE_TRY - TA_NATIVE_PROMISE_THEN + 1, "a mode per promise native");

static bool ta_promise_resolution(ta_tinyscript_executor *state, const ta_promise_native_call *call);
static bool ta_promise_resolving(ta_tinyscript_executor *state, ta_binary64 promise);
static bool ta_promise_claim(ta_tinyscript_executor *state, ta_binary64 pair, ta_binary64 *promise);
typedef struct { ta_binary64 promise, value; bool rejected; } ta_promise_conclusion;
static bool ta_promise_conclude(ta_tinyscript_executor *state, const ta_promise_conclusion *conclusion);

/* What the export's frame left when the driver started below it: its value, and how it ended. */
enum { TA_PROMISE_KEPT_RESULT = 1, TA_PROMISE_KEPT_THROWN = 2, TA_PROMISE_KEPT_LANE = 8 };

static const ta_promise_record *ta_promise_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_PROMISE ?
        (const ta_promise_record *)object->value.ordinary.record : NULL;
}

bool ta_promise_is(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_promise_at(state, value) != NULL;
}

bool ta_promise_settled_state(const ta_tinyscript_executor *state, ta_binary64 value, ta_promise_settlement *settlement)
{
    const ta_promise_record *promise = ta_promise_at(state, value);
    if (!promise) return false;
    settlement->state = promise->state;
    settlement->result = promise->state ? promise->result : ta_pack_value(TA_VOID, 0);
    return true;
}

/* Starts the driver in mode over (list, callback); its result is the call's (d-native-reentry). The
 * async generator driver, the promise driver's sibling, takes the request's kind as its mode. */
typedef struct { ta_binary64 list, callback; unsigned mode; bool async_generator; } ta_promise_call;

static bool ta_promise_start(ta_tinyscript_executor *state, const ta_promise_call *call)
{
    const ta_tinyscript_module *module = state->module;
    uint32_t index = call->async_generator ? module->async_generator_driver : module->promise_driver;
    if (!index && state->linked) {
        /* A module with no driver of its own: the program's, or else that of the session's code compiled
         * at run time that has one, behind a bridge that gives the running module back when the driver
         * returns. The drivers are the same code in every image. */
        const ta_tinyscript_module *program = ta_linked_program(module);
        const ta_tinyscript_module *other = (call->async_generator ? program->async_generator_driver : program->promise_driver) ?
            program : ta_linked_driver(state, call->async_generator);
        if (!other) return ta_unsupported(state, "a promise where neither the program nor its code compiled at run time has async code");
        /* A drain runs with no frame below the driver: its end gives the program's module back
         * (ta_promise_drained), not a bridge. */
        if (state->frame_count && !ta_linked_bridge(state, false)) return false;
        state->module = module = other;
        index = call->async_generator ? other->async_generator_driver : other->promise_driver;
    }
    if (!index) return ta_unsupported(state, call->async_generator ? "AsyncGenerator" : "Promise");
    const ta_prepared_function *driver = &module->functions[index - 1];
    if (!ta_push_slot(state, call->list) || !ta_push_slot(state, call->callback) ||
        !ta_push_slot(state, (ta_binary64){.number = call->mode}) || !ta_start_frame(state, driver))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* new Promise(executor) and the promise natives: the call's arguments become one array, the
 * driver's callback. The operand window from base is the caller's and is given back here. */
bool ta_promise_native(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    if (call->id == TA_NATIVE_PROMISE_RESOLVE_FUNCTION || call->id == TA_NATIVE_PROMISE_REJECT_FUNCTION)
        return ta_promise_resolution(state, call);
    if (call->id >= TA_NATIVE_ASYNC_GENERATOR_NEXT && call->id <= TA_NATIVE_ASYNC_ITERATOR) {
        /* %AsyncIteratorPrototype%[@@asyncIterator] returns its receiver (27.1.3.1); next, return and
         * throw enqueue a request with the async generator driver (27.6.1.2-4), kind 0, 2 or 1. */
        ta_binary64 value = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0);
        state->hot.value_count = call->base;
        if (call->id == TA_NATIVE_ASYNC_ITERATOR)
            return ta_push_slot(state, call->receiver) && (!call->truth_result || ta_boolean_result(state));
        unsigned kind = call->id == TA_NATIVE_ASYNC_GENERATOR_NEXT ? 0 : call->id == TA_NATIVE_ASYNC_GENERATOR_THROW ? 1 : 2;
        if (!ta_promise_start(state, &(ta_promise_call){call->receiver, value, kind, true})) return false;
        ta_frame_top(state)->truth_result = call->truth_result;
        return true;
    }
    if (!ta_array_from_arguments(state, call->arguments, false)) return false;
    ta_binary64 arguments = ta_pop_slot(state);
    state->hot.value_count = call->base;
    unsigned mode = call->id == TA_NATIVE_GLOBAL_PROMISE ? TA_PROMISE_CONSTRUCT : ta_promise_modes[call->id - TA_NATIVE_PROMISE_THEN];
    if (!ta_promise_start(state, &(ta_promise_call){call->receiver, arguments, mode, false})) return false;
    ta_frame_top(state)->truth_result = call->truth_result;
    return true;
}

/* An async function's call (27.7.5.1): its body, now the generator's, runs in the driver's async
 * mode, whose result, the promise, is the call's. */
bool ta_promise_async(ta_tinyscript_executor *state, ta_binary64 generator, bool truth_result)
{
    if (!ta_promise_start(state, &(ta_promise_call){generator, ta_pack_value(TA_VOID, 0), TA_PROMISE_ASYNC_MODE, false})) return false;
    ta_frame_top(state)->truth_result = truth_result;
    return true;
}

static bool ta_promise_new(ta_tinyscript_executor *state, ta_binary64 new_target)
{
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, new_target, &prototype)) return false;
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE), &prototype)) return false;
    ta_promise_record *promise = ta_allocate(&state->hot.managed, sizeof *promise, _Alignof(ta_promise_record));
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *promise = (ta_promise_record){.ordinary.prototype = prototype, .result = ta_pack_value(TA_VOID, 0)};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &promise->ordinary, .brand = TA_BRAND_PROMISE}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

static bool ta_promise_constructor(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_bound_function *bound;
    while ((bound = ta_bound_at(state, value)) != NULL) value = bound->target;
    if (ta_tag_kind(value.bits) == TA_NATIVE)
        return ta_source_constructor(value) || ((uint32_t)value.bits < TA_NATIVE_COUNT && ta_constructors[ta_constructor_slots[(uint32_t)value.bits]].constructible);
    if (ta_tag_kind(value.bits) != TA_FUNCTION) return false;
    return ta_function_info(state, value).callable_kind >= TA_JS_CONSTRUCTOR;
}

/* The job loop (27.2.2.1, 27.2.2.2), a native driver of kind TA_DRIVER_JOBS: the drain at the end of an
 * export starts it with the export's outcome kept below it (ta_promise_drain). Each job is taken
 * through the run loop, which decides with its fuel whether it starts (TA_ERROR_JOB_TAKE,
 * ta_promise_next); a reaction job calls its handler, then its capability's resolve or reject with
 * the result; a thenable job calls then with the promise's resolving functions, and reject with what
 * it throws; an async function's job runs as the promise driver's mode for one job. Its operands: the
 * job, the handler's result (a thenable's resolve), whether that was a throw (its reject). */
enum { TA_JOBS_TAKE, TA_JOBS_TAKEN, TA_JOBS_HANDLED, TA_JOBS_THENABLE, TA_JOBS_DONE };
enum { TA_JOBS_JOB = 1, TA_JOBS_RESULT, TA_JOBS_FAILED };

/* The next job, or the drain's end once the queue is empty, which then lets the queue go. */
static bool ta_promise_take(ta_tinyscript_executor *state, ta_frame *driver)
{
    const ta_array *queue = state->promise_jobs ? ta_array_at(state, (int32_t)state->promise_jobs) : NULL;
    if (!queue || state->promise_head >= queue->length) {
        state->promise_jobs = state->promise_head = 0;
        return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    }
    ta_driver_await(driver, TA_JOBS_TAKEN);
    if (!state->promise_draining) return ta_promise_next(state, true); /* A module's end runs every job. */
    state->hot.pending_error = TA_ERROR_JOB_TAKE;
    return false;
}

/* A reaction job's handler has given its result: its capability's resolve or reject takes it. */
static bool ta_promise_capability(ta_tinyscript_executor *state, ta_frame *driver)
{
    const ta_array *job = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_JOBS_JOB]));
    ta_binary64 capability = {.bits = job ? ta_array_element(state, job, 1) : ta_pack_value(TA_VOID, 0).bits};
    if (ta_tag_kind(capability.bits) != TA_ARRAY) return ta_promise_take(state, driver);
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(capability));
    if (!record || record->length < 3) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool failed = driver->locals[TA_JOBS_FAILED].number != 0;
    ta_binary64 settle = {.bits = ta_array_element(state, record, failed ? 2 : 1)};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){settle, ta_pack_value(TA_VOID, 0), &driver->locals[TA_JOBS_RESULT], 1, TA_JOBS_DONE});
}

/* A job taken: [0, capability, on fulfilled, on rejected, argument, rejection] or a thenable's
 * [1, promise, thenable, then]. */
static bool ta_promise_job(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) == TA_VOID) return ta_driver_return(state, driver, value); /* No room left: the jobs wait. */
    const ta_array *job = ta_tag_kind(value.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(value)) : NULL;
    if (!job || job->length < 4) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    driver->locals[TA_JOBS_JOB] = value;
    ta_binary64 fulfilled = {.bits = ta_array_element(state, job, 2)};
    if (ta_array_element(state, job, 0) == ta_pack_value(TA_NUMBER, 1).bits) {
        /* NewPromiseResolveThenableJob (27.2.2.2): then is called on the thenable with the promise's
         * resolving functions, kept as the call's arguments; what it throws, reject takes. */
        ta_binary64 then = {.bits = ta_array_element(state, job, 3)};
        if (!ta_promise_resolving(state, (ta_binary64){.bits = ta_array_element(state, job, 1)})) return false;
        driver->locals[TA_JOBS_FAILED] = ta_pop_slot(state);
        driver->locals[TA_JOBS_RESULT] = ta_pop_slot(state);
        return ta_driver_call(state, driver, &(ta_driver_call_spec){then, fulfilled, &driver->locals[TA_JOBS_RESULT], 2, TA_JOBS_THENABLE});
    }
    if (ta_promise_is(state, fulfilled)) {
        /* An async function's job (its handlers its promise): the driver's mode for it. */
        ta_driver_await(driver, TA_JOBS_DONE);
        return ta_promise_start(state, &(ta_promise_call){value, ta_pack_value(TA_VOID, 0), TA_PROMISE_JOB, false});
    }
    if (job->length < 6) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool rejection = ta_array_element(state, job, 5) == ta_pack_value(TA_BOOLEAN, 1).bits;
    ta_binary64 handler = {.bits = ta_array_element(state, job, rejection ? 3 : 2)};
    driver->locals[TA_JOBS_RESULT] = (ta_binary64){.bits = ta_array_element(state, job, 4)};
    driver->locals[TA_JOBS_FAILED] = (ta_binary64){.number = rejection};
    if (ta_tag_kind(handler.bits) == TA_VOID) return ta_promise_capability(state, driver);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){handler, ta_pack_value(TA_VOID, 0), &driver->locals[TA_JOBS_RESULT], 1, TA_JOBS_HANDLED});
}

bool ta_promise_jobs(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    switch (input->step) {
        case TA_JOBS_TAKEN: return ta_promise_job(state, driver, input->value);
        case TA_JOBS_HANDLED:
            driver->locals[TA_JOBS_RESULT] = input->value;
            driver->locals[TA_JOBS_FAILED] = (ta_binary64){.number = input->how == TA_DRIVER_INPUT_THREW};
            return ta_promise_capability(state, driver);
        case TA_JOBS_THENABLE:
            if (input->how != TA_DRIVER_INPUT_THREW) return ta_promise_take(state, driver);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_JOBS_FAILED], ta_pack_value(TA_VOID, 0), &input->value, 1, TA_JOBS_DONE});
        default: return ta_promise_take(state, driver); /* Started, or a job done (what its capability threw is ignored). */
    }
}

bool ta_promise_next(ta_tinyscript_executor *state, bool room)
{
    if (!room) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    const ta_array *queue = ta_array_at(state, (int32_t)state->promise_jobs);
    ta_binary64 job = {.bits = ta_array_element(state, queue, state->promise_head)};
    double at = state->promise_head++;
    return ta_push(state, (int32_t)state->promise_jobs) && ta_push(state, at) && ta_push_slot(state, ta_pack_value(TA_VOID, 0)) &&
        ta_array_instruction(state, TA_INTRINSIC_ARRAY_WRITE) && (ta_drop(state, 1), ta_push_slot(state, job));
}

static bool ta_promise_queue(ta_tinyscript_executor *state, ta_binary64 job)
{
    if (!state->promise_jobs) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        state->promise_jobs = (uint32_t)(int32_t)ta_pop(state);
        state->promise_head = 0;
    }
    if (!ta_push(state, (int32_t)state->promise_jobs) || !ta_push_slot(state, job) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND))
        return false;
    ta_drop(state, 1);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* A reaction job (27.2.2.1), as the driver's job loop reads it: [0, capability, on fulfilled, on
 * rejected, the argument, whether it was a rejection]. Queues it; leaves nothing on the stack. */
typedef struct { ta_binary64 capability, fulfilled, rejected, argument; bool rejection; } ta_reaction_job;

static bool ta_promise_reaction_job(ta_tinyscript_executor *state, const ta_reaction_job *job)
{
    const ta_binary64 items[] = {
        ta_pack_value(TA_NUMBER, 0), job->capability, job->fulfilled, job->rejected, job->argument, ta_pack_value(TA_BOOLEAN, job->rejection),
    };
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    for (unsigned i = 0; i < sizeof items / sizeof items[0]; ++i)
        if (!ta_push_slot(state, items[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    if (!ta_promise_queue(state, ta_pack_value(TA_ARRAY, ta_pop(state)))) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_promise_queue_settle(ta_tinyscript_executor *state, const ta_settle_job *settle)
{
    const ta_array *functions = ta_tag_kind(settle->functions.bits) == TA_ARRAY ?
        ta_array_at(state, ta_unpack_scalar(settle->functions)) : NULL;
    if (!functions || functions->length < 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* A reaction job with no capability: its handler, resolve or reject, called with the value. */
    return ta_promise_reaction_job(state, &(ta_reaction_job){ta_pack_value(TA_VOID, 0), {.bits = ta_array_element(state, functions, 0)},
        {.bits = ta_array_element(state, functions, 1)}, settle->value, settle->thrown});
}

/* The promise at value, to change, or NULL. */
static ta_promise_record *ta_promise_record_at(ta_tinyscript_executor *state, ta_binary64 value)
{
    return (ta_promise_record *)(uintptr_t)ta_promise_at(state, value);
}

/* A guest array's three or two elements, the driver's arguments to an operation. */
static bool ta_promise_items(const ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 items[3])
{
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || array->length < 2 || array->length > 3) return false;
    for (uint32_t i = 0; i < array->length; ++i) items[i] = (ta_binary64){.bits = ta_array_element(state, array, i)};
    return true;
}

/* PerformPromiseThen's end (27.2.5.4.1, steps 9 to 13): a pending promise keeps the reaction, a
 * settled one queues its job at once; the promise is handled either way. */
static bool ta_promise_perform(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 reaction)
{
    ta_binary64 items[3];
    ta_promise_record *promise = ta_promise_record_at(state, value);
    if (!promise || !ta_promise_items(state, reaction, items)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    promise->handled = true;
    if (promise->state) {
        if (!ta_promise_reaction_job(state, &(ta_reaction_job){items[0], items[1], items[2], promise->result, promise->state == 2}))
            return false;
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    if (!promise->reactions) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        ta_promise_record_at(state, value)->reactions = (uint32_t)(int32_t)ta_pop(state);
    }
    uint32_t reactions = ta_promise_record_at(state, value)->reactions;
    for (unsigned i = 0; i < 3; ++i) {
        if (!ta_push(state, (int32_t)reactions) || !ta_push_slot(state, items[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND))
            return false;
        ta_drop(state, 1);
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* FulfillPromise and RejectPromise (27.2.1.4, 27.2.1.7): the state and result are set, and each
 * pending reaction's job is queued, in order. Leaves nothing on the stack. */

static bool ta_promise_conclude(ta_tinyscript_executor *state, const ta_promise_conclusion *conclusion)
{
    ta_promise_record *promise = ta_promise_record_at(state, conclusion->promise);
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    promise->state = conclusion->rejected ? 2 : 1;
    promise->result = conclusion->value;
    uint32_t reactions = promise->reactions;
    promise->reactions = 0;
    for (uint32_t k = 0; reactions; k += 3) {
        const ta_array *list = ta_array_at(state, (int32_t)reactions);
        if (!list || k + 2 >= list->length) break;
        const ta_reaction_job job = {{.bits = ta_array_element(state, list, k)}, {.bits = ta_array_element(state, list, k + 1)},
            {.bits = ta_array_element(state, list, k + 2)}, conclusion->value, conclusion->rejected};
        if (!ta_promise_reaction_job(state, &job)) return false;
    }
    return true;
}

/* The operation's form: outcome is [value, state]. */
static bool ta_promise_settle(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 outcome)
{
    ta_binary64 items[3];
    if (!ta_promise_items(state, outcome, items)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_promise_conclude(state, &(ta_promise_conclusion){value, items[0], items[1].number == 2}) &&
        ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* CreateResolvingFunctions (27.2.1.3): resolve and reject are bound to one array, [promise], which
 * the first call of either empties; an empty pair is alreadyResolved. Pushes resolve, then reject. */
static bool ta_promise_resolving(ta_tinyscript_executor *state, ta_binary64 promise)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, promise) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    return ta_make_resolving_functions(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* The resolving functions' promise, which the call takes from their pair, or undefined when one of
 * them was already called. */
static bool ta_promise_claim(ta_tinyscript_executor *state, ta_binary64 pair, ta_binary64 *promise)
{
    const ta_array *array = ta_tag_kind(pair.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(pair)) : NULL;
    if (!array || array->length != 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *promise = (ta_binary64){.bits = ta_array_element(state, array, 0)};
    if (ta_tag_kind(promise->bits) == TA_VOID) return true;
    if (!ta_push(state, ta_unpack_scalar(pair)) || !ta_push(state, 0) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

/* The resolve kind (27.2.1.3.2, steps 7 to 16): an object's then is read, which may run a getter or
 * a proxy's trap; a callable then queues a thenable job, another value fulfills, a throw rejects. Its
 * operands: the promise and the resolution. */
enum { TA_RESOLVE_READ, TA_RESOLVE_THEN };
enum { TA_RESOLVE_PROMISE = 1, TA_RESOLVE_VALUE };

bool ta_promise_resolve_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 promise = driver->locals[TA_RESOLVE_PROMISE], value = driver->locals[TA_RESOLVE_VALUE];
    if (input->step == TA_RESOLVE_READ) {
        const ta_binary64 arguments[] = {value, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN)};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 2, TA_RESOLVE_THEN});
    }
    bool ok;
    if (input->how == TA_DRIVER_INPUT_THREW)
        ok = ta_promise_conclude(state, &(ta_promise_conclusion){promise, input->value, true});
    else if (!ta_callable(input->value))
        ok = ta_promise_conclude(state, &(ta_promise_conclusion){promise, value, false});
    else {
        /* NewPromiseResolveThenableJob: [1, promise, thenable, then]. */
        const ta_binary64 items[] = {ta_pack_value(TA_NUMBER, 1), promise, value, input->value};
        ok = ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW);
        for (unsigned i = 0; ok && i < sizeof items / sizeof items[0]; ++i)
            ok = ta_push_slot(state, items[i]) && ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND);
        ok = ok && ta_promise_queue(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
        if (ok) ta_drop(state, 1);
    }
    return ok && ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
}

/* A call of a promise's resolve or reject function (27.2.1.3.1, 27.2.1.3.2), whose receiver is the
 * pair the two share. */
static bool ta_promise_resolution(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 value = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0), promise;
    state->hot.value_count = call->base;
    if (!ta_promise_claim(state, call->receiver, &promise)) return false;
    bool done = ta_tag_kind(promise.bits) == TA_VOID;
    if (!done && call->id == TA_NATIVE_PROMISE_RESOLVE_FUNCTION && value.bits == promise.bits) {
        if (!ta_ascii_value(state, ta_text("A promise cannot be resolved with itself"))) return false;
        ta_binary64 message = ta_pop_slot(state);
        if (!ta_push(state, TA_ERROR_TYPEERROR) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
            !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
        value = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_promise_conclude(state, &(ta_promise_conclusion){promise, value, true})) return false;
        done = true;
    } else if (!done && (call->id == TA_NATIVE_PROMISE_REJECT_FUNCTION || !ta_object_type(ta_tag_kind(value.bits)))) {
        if (!ta_promise_conclude(state, &(ta_promise_conclusion){promise, value, call->id == TA_NATIVE_PROMISE_REJECT_FUNCTION})) return false;
        done = true;
    }
    if (!done) {
        const ta_binary64 operands[] = {promise, value};
        return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_RESOLVE, .operands = operands, .count = 2,
            .truth_result = call->truth_result});
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && (!call->truth_result || ta_boolean_result(state));
}

/* The module body's promise once the start has run every job (d-tla-settle): fulfilled, the start
 * goes on; rejected, it throws the reason; still pending, nothing is left that could settle it. */
static bool ta_promise_settled(ta_tinyscript_executor *state, ta_binary64 body)
{
    const ta_promise_record *promise = ta_promise_at(state, body);
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (promise->state == 1) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (promise->state == 2) return ta_throw_value(state, promise->result);
    if (!ta_ascii_value(state, ta_text("top-level await did not settle"))) return false;
    ta_binary64 message = ta_pop_slot(state);
    if (!ta_push(state, TA_ERROR_ERROR) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    return ta_throw_value(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* promise_operation(operation, a, b): the driver's view of the engine. */
bool ta_promise_operation(ta_tinyscript_executor *state)
{
    ta_binary64 second = ta_pop_slot(state), first = ta_pop_slot(state), operation = ta_pop_slot(state);
    /* The jobs a module's evaluation queued, run at its end (compiler.c, TA_PROMISE_RUN_JOBS). */
    if (operation.number == (double)TA_PROMISE_DRIVER + (double)TA_PROMISE_JOB) return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JOBS});
    unsigned mode = (unsigned)operation.number - TA_PROMISE_DRIVER;
    if (mode < TA_PROMISE_CALLED_MODES) return ta_promise_start(state, &(ta_promise_call){first, second, mode, false});
    mode = (unsigned)operation.number - TA_PROMISE_GENERATOR_DRIVER;
    if (mode < TA_ASYNC_GENERATOR_MODES) return ta_promise_start(state, &(ta_promise_call){first, second, mode, true});
    switch ((unsigned)operation.number) {
        case TA_PROMISE_QUEUE: return ta_promise_queue(state, first);
        case TA_PROMISE_STATE: { /* A promise's state, or undefined for another value. */
            const ta_promise_record *promise = ta_promise_at(state, first);
            return ta_push_slot(state, promise ? (ta_binary64){.number = promise->state} : ta_pack_value(TA_VOID, 0));
        }
        case TA_PROMISE_PERFORM: return ta_promise_perform(state, first, second);
        case TA_PROMISE_SETTLE: return ta_promise_settle(state, first, second);
        case TA_PROMISE_RESOLVING: {
            if (!ta_promise_resolving(state, first)) return false;
            ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
            return ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) && ta_push_slot(state, resolve) &&
                ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND) && ta_push_slot(state, reject) &&
                ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND) && ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
        }
        case TA_PROMISE_NEW: return ta_promise_new(state, first);
        case TA_PROMISE_INTRINSIC: return ta_push_slot(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE));
        case TA_PROMISE_IS_CONSTRUCTOR: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_promise_constructor(state, first)));
        case TA_PROMISE_RESUMER: /* What resumes an async function's generator: next, throw for a rejection, or return. */
            return ta_push_slot(state, ta_pack_value(TA_NATIVE, first.number == 0 ? TA_NATIVE_GENERATOR_NEXT :
                first.number == 1 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_RETURN));
        case TA_PROMISE_REQUESTS: { /* An async generator's request queue, or undefined for another receiver. */
            const ta_object *object = ta_tag_kind(first.bits) == TA_RECORD ?
                ta_object_at(state, ta_unpack_scalar(first), TA_OBJECT_RECORD) : NULL;
            uint32_t requests = object && object->value.ordinary.brand == TA_BRAND_GENERATOR ?
                ((const ta_generator_record *)object->value.ordinary.record)->requests : 0;
            return ta_push_slot(state, requests ? ta_pack_value(TA_ARRAY, (int32_t)requests) : ta_pack_value(TA_VOID, 0));
        }
        case TA_PROMISE_SETTLED: return ta_promise_settled(state, first);
        case TA_PROMISE_FROM_SYNC: return ta_promise_start(state, &(ta_promise_call){first, second, TA_PROMISE_FROM_SYNC_MODE, false});
        case TA_PROMISE_IS_YIELD: /* An async generator's body gives its driver a yield as [value], an await as a result object. */
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(first.bits) == TA_ARRAY));
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* Promise.prototype: then, catch and finally, its constructor and its tag. */
bool ta_promise_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *record = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE)}))
        return false;
    for (unsigned id = TA_NATIVE_PROMISE_THEN; id <= TA_NATIVE_PROMISE_FINALLY; ++id)
        if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = tag, .value = ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_GLOBAL_PROMISE)}) &&
        ta_push(state, handle);
}

/* The Promise constructor's own methods and its @@species accessor. */
bool ta_promise_statics(ta_tinyscript_executor *state, ta_record *constructor)
{
    for (unsigned id = TA_NATIVE_PROMISE_RESOLVE; id <= TA_NATIVE_PROMISE_TRY; ++id)
        if (!ta_hidden_field(state, constructor, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    return true;
}

/* The export's frame has ended with jobs queued: keep its outcome below and run the driver. The
 * driver's own end restores the outcome (ta_promise_drained). */
bool ta_promise_drain(ta_tinyscript_executor *state, const ta_promise_outcome *outcome)
{
    unsigned kept = (outcome->has_result ? TA_PROMISE_KEPT_RESULT : 0) | (outcome->thrown ? TA_PROMISE_KEPT_THROWN : 0) |
        outcome->lane * TA_PROMISE_KEPT_LANE;
    ta_clear_frames(state);
    state->hot.value_count = 0;
    if (!ta_push_slot(state, outcome->value) || !ta_push(state, kept)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->promise_draining = true;
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JOBS});
}

/* The driver has run every job: the outcome it kept is the invocation's. */
void ta_promise_drained(ta_tinyscript_executor *state, ta_promise_outcome *outcome)
{
    unsigned kept = (unsigned)ta_pop(state);
    outcome->value = ta_pop_slot(state);
    outcome->has_result = kept & TA_PROMISE_KEPT_RESULT;
    outcome->thrown = (kept & TA_PROMISE_KEPT_THROWN) != 0;
    outcome->lane = (uint8_t)(kept / TA_PROMISE_KEPT_LANE);
    state->promise_draining = false;
    if (state->module->linked) state->module = ta_linked_program(state->module); /* A driver of code compiled at run time ran it. */
}
