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
    /* 7 to 9 were the guest async generator driver's: its resumer, its requests, whether it yielded. */
    TA_PROMISE_SETTLED = 10,
    TA_PROMISE_FROM_SYNC, /* An async-from-sync iterator's step (27.1.6.4): the driver's from-sync mode. */
    TA_PROMISE_PERFORM, /* PerformPromiseThen's end (27.2.5.4.1): a reaction [capability, fulfilled, rejected]. */
    TA_PROMISE_SETTLE, /* FulfillPromise and RejectPromise (27.2.1.4, 27.2.1.7): [value, state]. */
    TA_PROMISE_RESOLVING, /* CreateResolvingFunctions (27.2.1.3): [resolve, reject], natives. */
    TA_PROMISE_DRIVER = 16 /* 16 + mode: the promise driver in that mode, as a call. */
};

enum ta_promise_mode {
    TA_PROMISE_JOB = 0, /* 16 + 0 starts the native job loop (ta_promise_jobs), as the end of a module's evaluation calls it. */
    TA_PROMISE_CONSTRUCT, TA_PROMISE_THEN_MODE, TA_PROMISE_CATCH_MODE, TA_PROMISE_FINALLY_MODE,
    TA_PROMISE_RESOLVE_MODE, TA_PROMISE_REJECT_MODE, TA_PROMISE_WITH_RESOLVERS_MODE, TA_PROMISE_TRY_MODE,
    TA_PROMISE_ALL_MODE, TA_PROMISE_ALL_SETTLED_MODE, TA_PROMISE_ANY_MODE, TA_PROMISE_RACE_MODE,
    TA_PROMISE_UNUSED_MODE, /* 13 was the async function's, now a native driver (ta_promise_async_steps). */
    TA_PROMISE_AWAIT_MODE, TA_PROMISE_SETTLE_MODE, /* The async-from-sync step's await, with closures, and its settle. */
    TA_PROMISE_CALLED_MODES, /* The modes an operation from TA_PROMISE_DRIVER names; those after only by name. */
    TA_PROMISE_FROM_SYNC_MODE = TA_PROMISE_CALLED_MODES
};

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
/* Starts the async kind over a body: the call's run (whose result is the promise), or a job's. */
typedef struct { ta_binary64 generator, promise, value; bool thrown, call, truth_result; } ta_async_start;
static bool ta_promise_async_start(ta_tinyscript_executor *state, const ta_async_start *start);
/* A reaction to an async generator's await, which resumes its driver. */
typedef struct { ta_binary64 generator, value; bool fulfilled; } ta_agen_reaction;
static bool ta_promise_async_generator_react(ta_tinyscript_executor *state, const ta_agen_reaction *reaction);
static bool ta_promise_async_request(ta_tinyscript_executor *state, const ta_promise_native_call *call);
static bool ta_promise_new(ta_tinyscript_executor *state, ta_binary64 new_target);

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

/* Starts the driver in mode over (list, callback); its result is the call's (d-native-reentry). */
typedef struct { ta_binary64 list, callback; unsigned mode; } ta_promise_call;

static bool ta_promise_start(ta_tinyscript_executor *state, const ta_promise_call *call)
{
    const ta_tinyscript_module *module = state->module;
    uint32_t index = module->promise_driver;
    if (!index && state->linked) {
        /* A module with no driver of its own: the program's, or else that of the session's code compiled
         * at run time that has one, behind a bridge that gives the running module back when the driver
         * returns. The drivers are the same code in every image. */
        const ta_tinyscript_module *program = ta_linked_program(module);
        const ta_tinyscript_module *other = program->promise_driver ? program : ta_linked_driver(state);
        if (!other) return ta_unsupported(state, "a promise where neither the program nor its code compiled at run time has async code");
        /* A drain runs with no frame below the driver: its end gives the program's module back
         * (ta_promise_drained), not a bridge. */
        if (state->frame_count && !ta_linked_bridge(state, false)) return false;
        state->module = module = other;
        index = other->promise_driver;
    }
    if (!index) return ta_unsupported(state, "Promise");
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
        if (call->id != TA_NATIVE_ASYNC_ITERATOR) return ta_promise_async_request(state, call);
        state->hot.value_count = call->base;
        return ta_push_slot(state, call->receiver) && (!call->truth_result || ta_boolean_result(state));
    }
    if (!ta_array_from_arguments(state, call->arguments, false)) return false;
    ta_binary64 arguments = ta_pop_slot(state);
    state->hot.value_count = call->base;
    unsigned mode = call->id == TA_NATIVE_GLOBAL_PROMISE ? TA_PROMISE_CONSTRUCT : ta_promise_modes[call->id - TA_NATIVE_PROMISE_THEN];
    if (!ta_promise_start(state, &(ta_promise_call){call->receiver, arguments, mode})) return false;
    ta_frame_top(state)->truth_result = call->truth_result;
    return true;
}

/* An async function's call (27.7.5.1): its body, now the generator's, runs in the driver's async
 * mode, whose result, the promise, is the call's. */
bool ta_promise_async(ta_tinyscript_executor *state, ta_binary64 generator, bool truth_result)
{
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    return ta_promise_async_start(state, &(ta_async_start){generator, promise, ta_pack_value(TA_VOID, 0), false, true, truth_result});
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
    if (job->length < 6) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool rejection = ta_array_element(state, job, 5) == ta_pack_value(TA_BOOLEAN, 1).bits;
    if (ta_promise_is(state, fulfilled)) {
        /* An async function's job (its handlers its promise): the body resumes with the argument. */
        ta_driver_await(driver, TA_JOBS_DONE);
        return ta_promise_async_start(state, &(ta_async_start){{.bits = ta_array_element(state, job, 1)}, fulfilled,
            {.bits = ta_array_element(state, job, 4)}, rejection, false, false});
    }
    if (ta_tag_kind(fulfilled.bits) == TA_RECORD && !ta_callable(fulfilled)) {
        /* An async generator's job (its handlers the generator): its driver reacts. */
        ta_driver_await(driver, TA_JOBS_DONE);
        return ta_promise_async_generator_react(state, &(ta_agen_reaction){fulfilled, {.bits = ta_array_element(state, job, 4)}, !rejection});
    }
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
 * settled one queues its job at once; the promise is handled either way. Leaves nothing. */
typedef struct { ta_binary64 promise, capability, fulfilled, rejected; } ta_promise_reaction;

static bool ta_promise_then(ta_tinyscript_executor *state, const ta_promise_reaction *reaction)
{
    ta_promise_record *promise = ta_promise_record_at(state, reaction->promise);
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    promise->handled = true;
    if (promise->state)
        return ta_promise_reaction_job(state, &(ta_reaction_job){reaction->capability, reaction->fulfilled, reaction->rejected,
            promise->result, promise->state == 2});
    if (!promise->reactions) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        ta_promise_record_at(state, reaction->promise)->reactions = (uint32_t)(int32_t)ta_pop(state);
    }
    uint32_t reactions = ta_promise_record_at(state, reaction->promise)->reactions;
    const ta_binary64 items[] = {reaction->capability, reaction->fulfilled, reaction->rejected};
    for (unsigned i = 0; i < 3; ++i) {
        if (!ta_push(state, (int32_t)reactions) || !ta_push_slot(state, items[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND))
            return false;
        ta_drop(state, 1);
    }
    return true;
}

/* The operation's form: reaction is [capability, fulfilled, rejected]. */
static bool ta_promise_perform(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 reaction)
{
    ta_binary64 items[3];
    if (!ta_promise_items(state, reaction, items)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_promise_then(state, &(ta_promise_reaction){value, items[0], items[1], items[2]}) &&
        ta_push_slot(state, ta_pack_value(TA_VOID, 0));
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

/* A property read that runs no code (Get over an ordinary chain): the data property found, or
 * undefined when no record on the chain has it. Another kind of object, an accessor or a proxy on
 * the way leaves it to Reflect.get. */
static bool ta_promise_plain_read(const ta_tinyscript_executor *state, ta_key_query query, ta_binary64 *value)
{
    for (ta_binary64 object = query.receiver; ta_tag_kind(object.bits) != TA_NULL; object = ta_parent_ref(state, object)) {
        if (ta_tag_kind(object.bits) != TA_RECORD || ta_proxy_object(state, object)) return false;
        uint32_t id = (uint32_t)object.bits;
        uint64_t bits = 0;
        bool found;
        if (id) {
            const ta_record *record = ta_record_at(state, id);
            if (!record) return false;
            found = ta_record_own(record, query.key, &bits);
        } else {
            /* The intrinsic Object.prototype while it is unchanged (ta_chain_find). */
            ta_binary64 word = ta_pack_value(TA_VOID, 0);
            found = ta_inherited_method(state, (ta_property_reference){TA_RECORD, query.key}, &word);
            bits = word.bits;
        }
        if (found) {
            if (ta_tag_kind(bits) == TA_ACCESSOR) return false;
            *value = (ta_binary64){.bits = bits};
            return true;
        }
    }
    *value = ta_pack_value(TA_VOID, 0);
    return true;
}

/* A new TypeError with the message, pushed. */
static bool ta_promise_type_error(ta_tinyscript_executor *state, const char *message)
{
    if (!ta_ascii_value(state, ta_text(message))) return false;
    ta_binary64 text = ta_pop_slot(state);
    return ta_push(state, TA_ERROR_TYPEERROR) && ta_push_slot(state, text) && ta_push_slot(state, ta_pack_value(TA_VOID, 0)) &&
        ta_error_operation(state, TA_INTRINSIC_ERROR_NEW) && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* Resolving with an object whose then was read (27.2.1.3.2, steps 9 to 16): a callable then queues
 * NewPromiseResolveThenableJob, [1, promise, thenable, then]; another value fulfills. */
typedef struct { ta_binary64 promise, thenable, then; } ta_thenable_job;

static bool ta_promise_adopt(ta_tinyscript_executor *state, const ta_thenable_job *job)
{
    if (!ta_callable(job->then)) return ta_promise_conclude(state, &(ta_promise_conclusion){job->promise, job->thenable, false});
    const ta_binary64 items[] = {ta_pack_value(TA_NUMBER, 1), job->promise, job->thenable, job->then};
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    for (unsigned i = 0; i < sizeof items / sizeof items[0]; ++i)
        if (!ta_push_slot(state, items[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    if (!ta_promise_queue(state, ta_pack_value(TA_ARRAY, ta_pop(state)))) return false;
    ta_drop(state, 1);
    return true;
}

/* The resolve kind (27.2.1.3.2): an object whose then a plain read cannot give (an accessor, a proxy)
 * has it read by Reflect.get, then is adopted; a throw rejects. Its operands: the promise and the
 * resolution. */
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
    bool ok = input->how == TA_DRIVER_INPUT_THREW ? ta_promise_conclude(state, &(ta_promise_conclusion){promise, input->value, true}) :
        ta_promise_adopt(state, &(ta_thenable_job){promise, value, input->value});
    return ok && ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
}

/* Resolves a promise with a value (27.2.1.3.2) at once, unless the value is an object whose then a
 * plain read cannot give: then *deferred is set and the caller starts the resolve kind. */
static bool ta_promise_resolve_now(ta_tinyscript_executor *state, const ta_promise_conclusion *resolution, bool *deferred)
{
    ta_binary64 value = resolution->value, then;
    *deferred = false;
    if (value.bits == resolution->promise.bits)
        return ta_promise_type_error(state, "A promise cannot be resolved with itself") &&
            ta_promise_conclude(state, &(ta_promise_conclusion){resolution->promise, ta_pop_slot(state), true});
    if (!ta_object_type(ta_tag_kind(value.bits))) return ta_promise_conclude(state, &(ta_promise_conclusion){resolution->promise, value, false});
    ta_key key = ta_native_key(TA_NATIVE_PROMISE_THEN);
    if (!ta_promise_plain_read(state, (ta_key_query){value, &key}, &then)) {
        *deferred = true;
        return true;
    }
    return ta_promise_adopt(state, &(ta_thenable_job){resolution->promise, value, then});
}

/* From a driver: resolves promise with value, then continues at step, through the resolve kind as a
 * request when it must read a then; settled says it is already done, and nothing was requested. */
typedef struct { ta_binary64 promise, value; uint32_t step; bool settled; } ta_promise_resolve_request;

static bool ta_promise_resolve_from(ta_tinyscript_executor *state, ta_frame *driver, ta_promise_resolve_request *request)
{
    bool deferred;
    if (!ta_promise_resolve_now(state, &(ta_promise_conclusion){request->promise, request->value, false}, &deferred)) return false;
    request->settled = !deferred;
    if (!deferred) return true;
    ta_driver_await(driver, request->step);
    const ta_binary64 operands[] = {request->promise, request->value};
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_RESOLVE, .operands = operands, .count = 2});
}

/* A call of a promise's resolve or reject function (27.2.1.3.1, 27.2.1.3.2), whose receiver is the
 * pair the two share. */
static bool ta_promise_resolution(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 value = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0), promise;
    state->hot.value_count = call->base;
    if (!ta_promise_claim(state, call->receiver, &promise)) return false;
    bool deferred = false;
    if (ta_tag_kind(promise.bits) != TA_VOID) {
        bool ok = call->id == TA_NATIVE_PROMISE_REJECT_FUNCTION ?
            ta_promise_conclude(state, &(ta_promise_conclusion){promise, value, true}) :
            ta_promise_resolve_now(state, &(ta_promise_conclusion){promise, value, false}, &deferred);
        if (!ok) return false;
    }
    if (deferred) {
        const ta_binary64 operands[] = {promise, value};
        return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_RESOLVE, .operands = operands, .count = 2,
            .truth_result = call->truth_result});
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && (!call->truth_result || ta_boolean_result(state));
}

/* Await (27.7.5.3, steps 2 and 5): PromiseResolve(%Promise%, value) (27.2.4.7.1), the value itself
 * when it is a promise whose constructor is Promise, else a new promise resolved with it, then
 * PerformPromiseThen with the awaiting body's reaction. ta_promise_await_now does it when no guest
 * code has to run; otherwise the driver kind TA_DRIVER_AWAIT does it as the awaiting driver's
 * request, which returns, or throws what reading the constructor threw. Its operands: the value, the
 * reaction's capability and handlers, and the new promise while it is resolved. */
typedef struct { ta_binary64 value, capability, fulfilled, rejected; uint32_t step; bool done; } ta_await_request;
enum { TA_AWAIT_START, TA_AWAIT_CONSTRUCTOR, TA_AWAIT_RESOLVED };
enum { TA_AWAIT_VALUE = 1, TA_AWAIT_CAPABILITY, TA_AWAIT_FULFILLED, TA_AWAIT_REJECTED, TA_AWAIT_TARGET, TA_AWAIT_OPERANDS = TA_AWAIT_REJECTED };

static bool ta_promise_await_now(ta_tinyscript_executor *state, ta_await_request *request)
{
    ta_promise_reaction reaction = {request->value, request->capability, request->fulfilled, request->rejected};
    request->done = false;
    if (ta_promise_is(state, request->value)) {
        ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
        ta_binary64 constructor;
        if (!ta_promise_plain_read(state, (ta_key_query){request->value, &key}, &constructor)) return true;
        if (constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits) {
            request->done = true;
            return ta_promise_then(state, &reaction);
        }
    }
    if (ta_object_type(ta_tag_kind(request->value.bits))) {
        ta_key key = ta_native_key(TA_NATIVE_PROMISE_THEN);
        ta_binary64 then;
        if (!ta_promise_plain_read(state, (ta_key_query){request->value, &key}, &then)) return true;
    }
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    reaction.promise = ta_pop_slot(state);
    bool deferred;
    if (!ta_promise_resolve_now(state, &(ta_promise_conclusion){reaction.promise, request->value, false}, &deferred)) return false;
    if (deferred) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP); /* Its then was read above. */
    request->done = true;
    return ta_promise_then(state, &reaction);
}

static bool ta_promise_await_from(ta_tinyscript_executor *state, ta_frame *driver, ta_await_request *request)
{
    if (!ta_promise_await_now(state, request)) return false;
    if (request->done) return true;
    ta_driver_await(driver, request->step);
    const ta_binary64 operands[TA_AWAIT_OPERANDS] = {request->value, request->capability, request->fulfilled, request->rejected};
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_AWAIT, .operands = operands, .count = TA_AWAIT_OPERANDS});
}

static bool ta_await_wait(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 awaited)
{
    return ta_promise_then(state, &(ta_promise_reaction){awaited, driver->locals[TA_AWAIT_CAPABILITY], driver->locals[TA_AWAIT_FULFILLED],
        driver->locals[TA_AWAIT_REJECTED]}) && ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
}

static bool ta_await_wrap(ta_tinyscript_executor *state, ta_frame *driver)
{
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 target = driver->locals[TA_AWAIT_TARGET] = ta_pop_slot(state);
    ta_promise_resolve_request request = {target, driver->locals[TA_AWAIT_VALUE], TA_AWAIT_RESOLVED, false};
    if (!ta_promise_resolve_from(state, driver, &request)) return false;
    return !request.settled || ta_await_wait(state, driver, target);
}

bool ta_promise_await_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 value = driver->locals[TA_AWAIT_VALUE];
    switch (input->step) {
        case TA_AWAIT_START: {
            if (!ta_promise_is(state, value)) return ta_await_wrap(state, driver);
            const ta_binary64 arguments[] = {value, ta_pack_value(TA_STRING, TA_FIELD_CONSTRUCTOR)};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
                ta_pack_value(TA_VOID, 0), arguments, 2, TA_AWAIT_CONSTRUCTOR});
        }
        case TA_AWAIT_CONSTRUCTOR:
            if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
            if (input->value.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits) return ta_await_wait(state, driver, value);
            return ta_await_wrap(state, driver);
        default: return ta_await_wait(state, driver, driver->locals[TA_AWAIT_TARGET]);
    }
}

/* The done and value of the result a body's resume gave: an iteration result the engine made, an
 * ordinary record whose own data properties they are. */
typedef struct { ta_binary64 value; bool done; } ta_body_result;

static bool ta_promise_body_result(const ta_tinyscript_executor *state, ta_binary64 result, ta_body_result *out)
{
    const ta_record *record = ta_tag_kind(result.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(result)) : NULL;
    if (!record) return false;
    ta_key done_key = ta_fixed_key(TA_FIELD_DONE), value_key = ta_fixed_key(TA_FIELD_VALUE);
    uint64_t done = ta_pack_value(TA_BOOLEAN, 0).bits, value = ta_pack_value(TA_VOID, 0).bits;
    ta_record_lookup(state, (ta_record_key){record, &done_key}, &done);
    ta_record_lookup(state, (ta_record_key){record, &value_key}, &value);
    *out = (ta_body_result){{.bits = value}, done == ta_pack_value(TA_BOOLEAN, 1).bits};
    return true;
}

/* An async function (27.7.5.1 to 27.7.5.3), the driver kind TA_DRIVER_ASYNC over its body, which is a
 * generator whose yield is an await. A run resumes the body with next or throw: its return resolves
 * the promise and its throw rejects it; an await gives the awaited promise the reaction [generator,
 * promise, promise], whose job the job loop runs as this kind again, and an await that throws before
 * it waits (a constructor's getter) resumes the body with throw. Its operands: the generator, its
 * promise, whether to resume with throw, the value to resume with, and whether this run is the call
 * itself, whose result is the promise. */
enum { TA_ASYNC_RESUME, TA_ASYNC_RESUMED, TA_ASYNC_AWAITED, TA_ASYNC_FINISHED };
enum { TA_ASYNC_GENERATOR = 1, TA_ASYNC_PROMISE, TA_ASYNC_THROW, TA_ASYNC_VALUE, TA_ASYNC_CALL, TA_ASYNC_OPERANDS = TA_ASYNC_CALL };

static bool ta_async_end(ta_tinyscript_executor *state, ta_frame *driver)
{
    return ta_driver_return(state, driver, driver->locals[TA_ASYNC_CALL].number != 0 ? driver->locals[TA_ASYNC_PROMISE] : ta_pack_value(TA_VOID, 0));
}

static bool ta_async_resume(ta_tinyscript_executor *state, ta_frame *driver)
{
    unsigned resumer = driver->locals[TA_ASYNC_THROW].number != 0 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_NEXT;
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, resumer), driver->locals[TA_ASYNC_GENERATOR],
        &driver->locals[TA_ASYNC_VALUE], 1, TA_ASYNC_RESUMED});
}

/* The body has given its result: a return, or an await of its value. */
static bool ta_async_resumed(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 result)
{
    ta_body_result body;
    if (!ta_promise_body_result(state, result, &body)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 promise = driver->locals[TA_ASYNC_PROMISE];
    if (body.done) {
        ta_promise_resolve_request request = {promise, body.value, TA_ASYNC_FINISHED, false};
        if (!ta_promise_resolve_from(state, driver, &request)) return false;
        return !request.settled || ta_async_end(state, driver);
    }
    ta_await_request request = {body.value, driver->locals[TA_ASYNC_GENERATOR], promise, promise, TA_ASYNC_AWAITED, false};
    if (!ta_promise_await_from(state, driver, &request)) return false;
    return !request.done || ta_async_end(state, driver);
}

bool ta_promise_async_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    switch (input->step) {
        case TA_ASYNC_RESUME: return ta_async_resume(state, driver);
        case TA_ASYNC_RESUMED:
            if (input->how == TA_DRIVER_INPUT_THREW)
                return ta_promise_conclude(state, &(ta_promise_conclusion){driver->locals[TA_ASYNC_PROMISE], input->value, true}) &&
                    ta_async_end(state, driver);
            return ta_async_resumed(state, driver, input->value);
        case TA_ASYNC_AWAITED:
            if (input->how != TA_DRIVER_INPUT_THREW) return ta_async_end(state, driver);
            /* The await threw before it waited: the body takes the exception at once. */
            driver->locals[TA_ASYNC_THROW] = (ta_binary64){.number = 1};
            driver->locals[TA_ASYNC_VALUE] = input->value;
            return ta_async_resume(state, driver);
        default: return ta_async_end(state, driver);
    }
}

static bool ta_promise_async_start(ta_tinyscript_executor *state, const ta_async_start *start)
{
    const ta_binary64 operands[TA_ASYNC_OPERANDS] = {start->generator, start->promise, {.number = start->thrown}, start->value,
        {.number = start->call}};
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ASYNC, .operands = operands, .count = TA_ASYNC_OPERANDS,
        .truth_result = start->truth_result});
}

/* An async generator (27.6.3), the driver kind TA_DRIVER_ASYNC_GENERATOR. Its state is the guest
 * array the generator record names (requests): whether a step runs, whether the body has completed,
 * the queue's head, whether the body has started, what the pending await is for, and the inner
 * iterator of a yield* (or a step put off until an await, [kind, value]), then the queue, three
 * slots a request: its kind (0 next, 1 throw, 2 return), its value and its promise. A run starts at
 * a request, or at the reaction to an await, whose capability and handlers are the generator itself,
 * and goes on until the body awaits or the queue is empty. Its operands: the generator, its state,
 * the run's result (a request's promise), and three for the step at hand. */
enum { TA_QUEUE_RUNNING, TA_QUEUE_COMPLETED, TA_QUEUE_HEAD, TA_QUEUE_STARTED, TA_QUEUE_PURPOSE, TA_QUEUE_INNER, TA_QUEUE_FIRST };
/* What an await is for: the body's await, a yield's operand, a return once completed, a return
 * request, an async inner iterator's result, a sync inner iterator's value, the close of an inner
 * iterator without throw, a step put off, and a return request forwarded to the inner iterator. */
enum { TA_FOR_BODY, TA_FOR_YIELD, TA_FOR_COMPLETED_RETURN, TA_FOR_RETURN, TA_FOR_INNER_RESULT, TA_FOR_SYNC_VALUE, TA_FOR_CLOSED,
    TA_FOR_LATER, TA_FOR_INNER_RETURN };
/* A yield*'s inner iterator: [iterator, next, whether it is sync, the kind forwarded, whether it is done]. */
enum { TA_INNER_ITERATOR, TA_INNER_NEXT, TA_INNER_SYNC, TA_INNER_KIND, TA_INNER_DONE, TA_INNER_SLOTS };
enum { TA_AGEN_RESUME, TA_AGEN_REACT, TA_AGEN_STEPPED, TA_AGEN_WAITED, TA_AGEN_BOXED, TA_AGEN_ASYNC_METHOD, TA_AGEN_SYNC_METHOD,
    TA_AGEN_ITERATOR, TA_AGEN_NEXT_METHOD, TA_AGEN_METHOD, TA_AGEN_CLOSE_METHOD, TA_AGEN_CLOSED_SYNC, TA_AGEN_CLOSED_ASYNC,
    TA_AGEN_FORWARDED, TA_AGEN_SYNC_DONE, TA_AGEN_SYNC_VALUE, TA_AGEN_RESULT_DONE, TA_AGEN_RESULT_VALUE, TA_AGEN_ABRUPT_CLOSE,
    TA_AGEN_ABRUPT_CLOSED };
enum { TA_AGEN_GENERATOR = 1, TA_AGEN_STATE, TA_AGEN_RESULT, TA_AGEN_A, TA_AGEN_B, TA_AGEN_C };

static const char ta_agen_no_throw[] = "The iterator yield* delegates to has no throw method";
static const char ta_agen_not_object[] = "The iterator yield* delegates to gave a result that is not an object";

/* A slot of a guest array, read, or written (as ARRAY_WRITE, which extends the array). */
typedef struct { uint32_t index; ta_binary64 value; } ta_list_entry;

static ta_binary64 ta_list_at(const ta_tinyscript_executor *state, ta_binary64 list, uint32_t index)
{
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    return array && index < array->length ? (ta_binary64){.bits = ta_array_element(state, array, index)} : ta_pack_value(TA_VOID, 0);
}

static bool ta_list_put(ta_tinyscript_executor *state, ta_binary64 list, const ta_list_entry *entry)
{
    if (!ta_push(state, ta_unpack_scalar(list)) || !ta_push(state, entry->index) || !ta_push_slot(state, entry->value) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

static ta_binary64 ta_agen_slot(const ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    return ta_list_at(state, driver->locals[TA_AGEN_STATE], index);
}

static bool ta_agen_flag(const ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    return ta_agen_slot(state, driver, index).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

static bool ta_agen_set(ta_tinyscript_executor *state, const ta_frame *driver, const ta_list_entry *entry)
{
    return ta_list_put(state, driver->locals[TA_AGEN_STATE], entry);
}

static bool ta_agen_end(ta_tinyscript_executor *state, ta_frame *driver)
{
    return ta_driver_return(state, driver, driver->locals[TA_AGEN_RESULT]);
}

/* A Get as the driver's request: Reflect.get(object, key), then step. */
typedef struct { ta_binary64 object, key; uint32_t step; } ta_agen_read;

static bool ta_agen_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_read *read)
{
    const ta_binary64 arguments[] = {read->object, read->key};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
        ta_pack_value(TA_VOID, 0), arguments, 2, read->step});
}

/* A call as the driver's request: callee on receiver, with at most one argument. */
typedef struct { ta_binary64 callee, receiver; const ta_binary64 *argument; uint32_t step; } ta_agen_call;

static bool ta_agen_invoke(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_call *call)
{
    return ta_driver_call(state, driver, &(ta_driver_call_spec){call->callee, call->receiver, call->argument, call->argument ? 1 : 0, call->step});
}

static bool ta_agen_nullish(ta_binary64 value)
{
    return ta_tag_kind(value.bits) == TA_VOID || ta_tag_kind(value.bits) == TA_NULL;
}

/* A step's outcome: the kind it resumes or settles with, and its value. */
typedef struct { unsigned kind; ta_binary64 value; } ta_agen_step;
/* A settlement of the head request: fulfilled with an iteration result, or rejected with value. */
typedef struct { ta_binary64 value; bool fulfilled, done; } ta_agen_completion;

static bool ta_agen_resume(ta_tinyscript_executor *state, ta_frame *driver);
static bool ta_agen_forward(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step);

/* AsyncGeneratorCompleteStep (27.6.3.4): the head request leaves the queue and its promise settles;
 * the next run resumes the queue. */
static bool ta_agen_settle(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_completion *completion)
{
    ta_binary64 list = driver->locals[TA_AGEN_STATE];
    uint32_t head = (uint32_t)ta_agen_slot(state, driver, TA_QUEUE_HEAD).number;
    ta_binary64 promise = ta_list_at(state, list, head + 2);
    ta_array *array = (ta_array *)(uintptr_t)ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (head + 3 >= array->length) {
        /* The queue is empty: it starts again after the state. */
        if (!ta_array_set_length(state, array, TA_QUEUE_FIRST)) return false;
        head = TA_QUEUE_FIRST;
    } else {
        for (uint32_t i = 0; i < 3; ++i)
            if (!ta_list_put(state, list, &(ta_list_entry){head + i, ta_pack_value(TA_VOID, 0)})) return false;
        head += 3;
    }
    if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_HEAD, {.number = head}}) ||
        !ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_RUNNING, ta_pack_value(TA_BOOLEAN, 0)})) return false;
    if (!completion->fulfilled) {
        if (!ta_promise_conclude(state, &(ta_promise_conclusion){promise, completion->value, true})) return false;
        ta_driver_continue(driver, TA_AGEN_RESUME);
        return true;
    }
    if (!ta_iteration_result(state, completion->value, completion->done)) return false;
    ta_promise_resolve_request request = {promise, ta_pack_value(TA_RECORD, ta_pop(state)), TA_AGEN_RESUME, false};
    if (!ta_promise_resolve_from(state, driver, &request)) return false;
    if (request.settled) ta_driver_continue(driver, TA_AGEN_RESUME);
    return true;
}

/* An await of value for purpose: the run ends while it waits; one that throws before it waits reacts
 * as a rejection. */
static bool ta_agen_wait(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *wait)
{
    if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_PURPOSE, {.number = wait->kind}})) return false;
    ta_binary64 generator = driver->locals[TA_AGEN_GENERATOR];
    ta_await_request request = {wait->value, generator, generator, generator, TA_AGEN_WAITED, false};
    if (!ta_promise_await_from(state, driver, &request)) return false;
    return !request.done || ta_agen_end(state, driver);
}

/* AsyncGeneratorResumeNext's body step: the body resumes with next, throw or return. */
static bool ta_agen_step_body(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_RUNNING, ta_pack_value(TA_BOOLEAN, 1)}) ||
        !ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_STARTED, ta_pack_value(TA_BOOLEAN, 1)})) return false;
    unsigned resumer = step->kind == 0 ? TA_NATIVE_GENERATOR_NEXT : step->kind == 1 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_RETURN;
    driver->locals[TA_AGEN_A] = step->value;
    return ta_agen_invoke(state, driver, &(ta_agen_call){ta_pack_value(TA_NATIVE, resumer), driver->locals[TA_AGEN_GENERATOR],
        &driver->locals[TA_AGEN_A], TA_AGEN_STEPPED});
}

static bool ta_agen_throw_new(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_agen_step_body(state, driver, &(ta_agen_step){1, ta_pop_slot(state)});
}

/* The inner iterator ends: the body resumes. */
static bool ta_agen_leave_inner(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)}) && ta_agen_step_body(state, driver, step);
}

/* A step put off until an await of undefined (a sync inner iterator's return or throw). */
static bool ta_agen_later(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push(state, step->kind) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND) ||
        !ta_push_slot(state, step->value) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    ta_binary64 later = ta_pack_value(TA_ARRAY, ta_pop(state));
    return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, later}) &&
        ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_LATER, ta_pack_value(TA_VOID, 0)});
}

/* What the forwarding of a request to the inner iterator threw: a sync one's puts the throw off, an
 * async one's ends the delegation. */
static bool ta_agen_forward_threw(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    ta_binary64 inner = ta_agen_slot(state, driver, TA_QUEUE_INNER);
    if (ta_list_at(state, inner, TA_INNER_SYNC).bits == ta_pack_value(TA_BOOLEAN, 1).bits)
        return ta_agen_later(state, driver, &(ta_agen_step){1, error});
    return ta_agen_leave_inner(state, driver, &(ta_agen_step){1, error});
}

static bool ta_agen_forward_threw_new(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_agen_forward_threw(state, driver, ta_pop_slot(state));
}

static bool ta_agen_inner_sync(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_list_at(state, ta_agen_slot(state, driver, TA_QUEUE_INNER), TA_INNER_SYNC).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* A yield* forwards a request to its inner iterator (27.6.3.8 by way of 14.4.14's yield*): next
 * calls the next method it read, throw and return the iterator's own. */
static bool ta_agen_forward(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    ta_binary64 inner = ta_agen_slot(state, driver, TA_QUEUE_INNER);
    if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_RUNNING, ta_pack_value(TA_BOOLEAN, 1)}) ||
        !ta_list_put(state, inner, &(ta_list_entry){TA_INNER_KIND, {.number = step->kind}})) return false;
    driver->locals[TA_AGEN_A] = (ta_binary64){.number = step->kind};
    driver->locals[TA_AGEN_B] = step->value;
    ta_binary64 iterator = ta_list_at(state, inner, TA_INNER_ITERATOR);
    if (step->kind == 0)
        return ta_agen_invoke(state, driver, &(ta_agen_call){ta_list_at(state, inner, TA_INNER_NEXT), iterator, &driver->locals[TA_AGEN_B],
            TA_AGEN_FORWARDED});
    unsigned name = step->kind == 1 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_RETURN;
    return ta_agen_get(state, driver, &(ta_agen_read){iterator, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)name), TA_AGEN_METHOD});
}

/* yield* (14.4.14, for an async generator): the iterable's @@asyncIterator, or its @@iterator for a
 * sync one, gives the inner iterator, whose next is read once. */
static bool ta_agen_delegate(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 iterable)
{
    driver->locals[TA_AGEN_B] = iterable;
    driver->locals[TA_AGEN_C] = iterable;
    if (ta_object_type(ta_tag_kind(iterable.bits)))
        return ta_agen_get(state, driver, &(ta_agen_read){iterable, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ASYNCITERATOR), TA_AGEN_ASYNC_METHOD});
    if (ta_agen_nullish(iterable)) return ta_agen_throw_new(state, driver, "yield* needs an iterable");
    /* A primitive: its methods are read from its wrapper, with the primitive as the receiver. */
    return ta_agen_invoke(state, driver, &(ta_agen_call){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT), ta_pack_value(TA_VOID, 0),
        &driver->locals[TA_AGEN_B], TA_AGEN_BOXED});
}

static bool ta_agen_get_method(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_read *read)
{
    /* Reflect.get(wrapper, key, receiver): the receiver is the iterable itself. */
    const ta_binary64 arguments[] = {driver->locals[TA_AGEN_C], read->key, driver->locals[TA_AGEN_B]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
        ta_pack_value(TA_VOID, 0), arguments, 3, read->step});
}

/* The head request runs (AsyncGeneratorResumeNext, 27.6.3.8 in ES2017's shape): a completed body
 * settles it at once, a return awaits its value first, and a body delegating with yield* forwards it. */
static bool ta_agen_resume(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 list = driver->locals[TA_AGEN_STATE];
    uint32_t head = (uint32_t)ta_agen_slot(state, driver, TA_QUEUE_HEAD).number;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_agen_flag(state, driver, TA_QUEUE_RUNNING) || head >= array->length) return ta_agen_end(state, driver);
    unsigned kind = (unsigned)ta_list_at(state, list, head).number;
    ta_binary64 value = ta_list_at(state, list, head + 1);
    if (!ta_agen_flag(state, driver, TA_QUEUE_STARTED) && kind != 0 &&
        !ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_COMPLETED, ta_pack_value(TA_BOOLEAN, 1)})) return false;
    bool delegating = ta_tag_kind(ta_agen_slot(state, driver, TA_QUEUE_INNER).bits) != TA_VOID;
    if (!ta_agen_flag(state, driver, TA_QUEUE_COMPLETED)) {
        if (delegating && kind != 2) return ta_agen_forward(state, driver, &(ta_agen_step){kind, value});
        if (kind != 2) return ta_agen_step_body(state, driver, &(ta_agen_step){kind, value});
        return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_RUNNING, ta_pack_value(TA_BOOLEAN, 1)}) &&
            ta_agen_wait(state, driver, &(ta_agen_step){delegating ? TA_FOR_INNER_RETURN : TA_FOR_RETURN, value});
    }
    if (kind == 0) return ta_agen_settle(state, driver, &(ta_agen_completion){ta_pack_value(TA_VOID, 0), true, true});
    if (kind == 1) return ta_agen_settle(state, driver, &(ta_agen_completion){value, false, true});
    return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_RUNNING, ta_pack_value(TA_BOOLEAN, 1)}) &&
        ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_COMPLETED_RETURN, value});
}

/* The body has given its result: a yield ([value]), a yield* ([iterable, 0]), an await, or its end. */
static bool ta_agen_stepped(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW)
        return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_COMPLETED, ta_pack_value(TA_BOOLEAN, 1)}) &&
            ta_agen_settle(state, driver, &(ta_agen_completion){input->value, false, true});
    if (ta_tag_kind(input->value.bits) == TA_ARRAY) {
        const ta_array *yielded = ta_array_at(state, ta_unpack_scalar(input->value));
        if (!yielded) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 operand = {.bits = ta_array_element(state, yielded, 0)};
        if (yielded->length == 2) return ta_agen_delegate(state, driver, operand);
        return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_YIELD, operand});
    }
    ta_body_result body;
    if (!ta_promise_body_result(state, input->value, &body)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (body.done)
        return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_COMPLETED, ta_pack_value(TA_BOOLEAN, 1)}) &&
            ta_agen_settle(state, driver, &(ta_agen_completion){body.value, true, true});
    return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_BODY, body.value});
}

/* An await has settled: what it was for goes on. */
static bool ta_agen_react(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_completion *outcome)
{
    unsigned purpose = (unsigned)ta_agen_slot(state, driver, TA_QUEUE_PURPOSE).number;
    bool fulfilled = outcome->fulfilled;
    ta_binary64 value = outcome->value, inner = ta_agen_slot(state, driver, TA_QUEUE_INNER);
    switch (purpose) {
        case TA_FOR_BODY: return ta_agen_step_body(state, driver, &(ta_agen_step){fulfilled ? 0 : 1, value});
        case TA_FOR_YIELD:
            if (fulfilled) return ta_agen_settle(state, driver, &(ta_agen_completion){value, true, false});
            return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
        case TA_FOR_COMPLETED_RETURN: return ta_agen_settle(state, driver, &(ta_agen_completion){value, fulfilled, true});
        case TA_FOR_RETURN: return ta_agen_step_body(state, driver, &(ta_agen_step){fulfilled ? 2 : 1, value});
        case TA_FOR_INNER_RETURN: return ta_agen_forward(state, driver, &(ta_agen_step){fulfilled ? 2 : 1, value});
        default: break;
    }
    if (!fulfilled) {
        if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)})) return false;
        if (purpose == TA_FOR_SYNC_VALUE && ta_list_at(state, inner, TA_INNER_DONE).bits != ta_pack_value(TA_BOOLEAN, 1).bits &&
            ta_list_at(state, inner, TA_INNER_KIND).number != 2) {
            /* A sync inner iterator's value rejected: the iterator is closed (its return, whatever it
             * gives or throws), then the body takes the rejection. */
            driver->locals[TA_AGEN_B] = ta_list_at(state, inner, TA_INNER_ITERATOR);
            driver->locals[TA_AGEN_C] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){driver->locals[TA_AGEN_B],
                ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_GENERATOR_RETURN), TA_AGEN_ABRUPT_CLOSE});
        }
        return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
    }
    switch (purpose) {
        case TA_FOR_INNER_RESULT:
            if (!ta_object_type(ta_tag_kind(value.bits))) {
                if (!ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)})) return false;
                return ta_agen_throw_new(state, driver, ta_agen_not_object);
            }
            driver->locals[TA_AGEN_C] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_DONE), TA_AGEN_RESULT_DONE});
        case TA_FOR_SYNC_VALUE:
            if (ta_list_at(state, inner, TA_INNER_DONE).bits == ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_agen_leave_inner(state, driver, &(ta_agen_step){ta_list_at(state, inner, TA_INNER_KIND).number == 2 ? 2 : 0, value});
            return ta_agen_settle(state, driver, &(ta_agen_completion){value, true, false});
        case TA_FOR_CLOSED:
            return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)}) &&
                ta_agen_throw_new(state, driver, ta_agen_no_throw);
        default: { /* TA_FOR_LATER: the step put off. */
            unsigned kind = (unsigned)ta_list_at(state, inner, 0).number;
            ta_binary64 later = ta_list_at(state, inner, 1);
            return ta_agen_leave_inner(state, driver, &(ta_agen_step){kind, later});
        }
    }
}

/* ToBoolean of a value a step read. */
static bool ta_agen_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* The steps of a yield*: the inner iterator's methods read and called, and their results read. */
static bool ta_agen_delegation(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    bool threw = input->how == TA_DRIVER_INPUT_THREW;
    ta_binary64 value = input->value;
    switch (input->step) {
        case TA_AGEN_BOXED:
            if (threw) return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
            driver->locals[TA_AGEN_C] = value;
            return ta_agen_get_method(state, driver, &(ta_agen_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ASYNCITERATOR),
                TA_AGEN_ASYNC_METHOD});
        case TA_AGEN_ASYNC_METHOD:
            if (threw) return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
            if (ta_agen_nullish(value))
                return ta_agen_get_method(state, driver, &(ta_agen_read){driver->locals[TA_AGEN_C], ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    TA_AGEN_SYNC_METHOD});
            driver->locals[TA_AGEN_A] = ta_pack_value(TA_BOOLEAN, 0);
            return ta_agen_invoke(state, driver, &(ta_agen_call){value, driver->locals[TA_AGEN_B], NULL, TA_AGEN_ITERATOR});
        case TA_AGEN_SYNC_METHOD:
            if (threw) return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
            if (ta_agen_nullish(value)) return ta_agen_throw_new(state, driver, "yield* needs an iterable");
            driver->locals[TA_AGEN_A] = ta_pack_value(TA_BOOLEAN, 1);
            return ta_agen_invoke(state, driver, &(ta_agen_call){value, driver->locals[TA_AGEN_B], NULL, TA_AGEN_ITERATOR});
        case TA_AGEN_ITERATOR:
            if (threw) return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_agen_throw_new(state, driver, "The iterator of yield* is not an object");
            driver->locals[TA_AGEN_B] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_NEXT), TA_AGEN_NEXT_METHOD});
        case TA_AGEN_NEXT_METHOD: {
            if (threw) return ta_agen_step_body(state, driver, &(ta_agen_step){1, value});
            const ta_binary64 slots[TA_INNER_SLOTS] = {driver->locals[TA_AGEN_B], value, driver->locals[TA_AGEN_A], {.number = 0},
                ta_pack_value(TA_BOOLEAN, 0)};
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            for (unsigned i = 0; i < TA_INNER_SLOTS; ++i)
                if (!ta_push_slot(state, slots[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
            ta_binary64 inner = ta_pack_value(TA_ARRAY, ta_pop(state));
            return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, inner}) &&
                ta_agen_forward(state, driver, &(ta_agen_step){0, ta_pack_value(TA_VOID, 0)});
        }
        case TA_AGEN_METHOD: {
            if (threw) return ta_agen_forward_threw(state, driver, value);
            ta_binary64 iterator = ta_list_at(state, ta_agen_slot(state, driver, TA_QUEUE_INNER), TA_INNER_ITERATOR);
            if (!ta_agen_nullish(value))
                return ta_agen_invoke(state, driver, &(ta_agen_call){value, iterator, &driver->locals[TA_AGEN_B], TA_AGEN_FORWARDED});
            if (driver->locals[TA_AGEN_A].number == 2) {
                if (ta_agen_inner_sync(state, driver)) return ta_agen_later(state, driver, &(ta_agen_step){2, driver->locals[TA_AGEN_B]});
                return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)}) &&
                    ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_RETURN, driver->locals[TA_AGEN_B]});
            }
            return ta_agen_get(state, driver, &(ta_agen_read){iterator, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE +
                (int32_t)TA_NATIVE_GENERATOR_RETURN), TA_AGEN_CLOSE_METHOD});
        }
        case TA_AGEN_CLOSE_METHOD: {
            if (threw) return ta_agen_forward_threw(state, driver, value);
            ta_binary64 iterator = ta_list_at(state, ta_agen_slot(state, driver, TA_QUEUE_INNER), TA_INNER_ITERATOR);
            if (ta_agen_inner_sync(state, driver)) {
                if (!ta_agen_nullish(value)) return ta_agen_invoke(state, driver, &(ta_agen_call){value, iterator, NULL, TA_AGEN_CLOSED_SYNC});
                return ta_promise_type_error(state, ta_agen_no_throw) && ta_agen_later(state, driver, &(ta_agen_step){1, ta_pop_slot(state)});
            }
            if (ta_agen_nullish(value))
                return ta_agen_set(state, driver, &(ta_list_entry){TA_QUEUE_INNER, ta_pack_value(TA_VOID, 0)}) &&
                    ta_agen_throw_new(state, driver, ta_agen_no_throw);
            return ta_agen_invoke(state, driver, &(ta_agen_call){value, iterator, NULL, TA_AGEN_CLOSED_ASYNC});
        }
        case TA_AGEN_CLOSED_SYNC:
            if (threw) return ta_agen_forward_threw(state, driver, value);
            if (!ta_object_type(ta_tag_kind(value.bits)))
                return ta_agen_forward_threw_new(state, driver, "The iterator's return gave a result that is not an object");
            return ta_promise_type_error(state, ta_agen_no_throw) && ta_agen_later(state, driver, &(ta_agen_step){1, ta_pop_slot(state)});
        case TA_AGEN_CLOSED_ASYNC:
            if (threw) return ta_agen_forward_threw(state, driver, value);
            return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_CLOSED, value});
        case TA_AGEN_FORWARDED:
            if (threw) return ta_agen_forward_threw(state, driver, value);
            if (!ta_agen_inner_sync(state, driver)) return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_INNER_RESULT, value});
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_agen_forward_threw_new(state, driver, ta_agen_not_object);
            driver->locals[TA_AGEN_C] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_DONE), TA_AGEN_SYNC_DONE});
        case TA_AGEN_SYNC_DONE: {
            if (threw) return ta_agen_forward_threw(state, driver, value);
            bool done;
            if (!ta_agen_truth(state, value, &done) ||
                !ta_list_put(state, ta_agen_slot(state, driver, TA_QUEUE_INNER), &(ta_list_entry){TA_INNER_DONE, ta_pack_value(TA_BOOLEAN, done)}))
                return false;
            return ta_agen_get(state, driver, &(ta_agen_read){driver->locals[TA_AGEN_C], ta_pack_value(TA_STRING, TA_FIELD_VALUE), TA_AGEN_SYNC_VALUE});
        }
        case TA_AGEN_SYNC_VALUE:
            if (threw) return ta_agen_forward_threw(state, driver, value);
            return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_SYNC_VALUE, value});
        case TA_AGEN_RESULT_DONE: {
            if (threw) return ta_agen_leave_inner(state, driver, &(ta_agen_step){1, value});
            bool done;
            if (!ta_agen_truth(state, value, &done)) return false;
            driver->locals[TA_AGEN_A] = ta_pack_value(TA_BOOLEAN, done);
            return ta_agen_get(state, driver, &(ta_agen_read){driver->locals[TA_AGEN_C], ta_pack_value(TA_STRING, TA_FIELD_VALUE), TA_AGEN_RESULT_VALUE});
        }
        case TA_AGEN_RESULT_VALUE: {
            if (threw) return ta_agen_leave_inner(state, driver, &(ta_agen_step){1, value});
            if (driver->locals[TA_AGEN_A].bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_agen_settle(state, driver, &(ta_agen_completion){value, true, false});
            unsigned kind = ta_list_at(state, ta_agen_slot(state, driver, TA_QUEUE_INNER), TA_INNER_KIND).number == 2 ? 2 : 0;
            return ta_agen_leave_inner(state, driver, &(ta_agen_step){kind, value});
        }
        case TA_AGEN_ABRUPT_CLOSE:
            if (!threw && !ta_agen_nullish(value))
                return ta_agen_invoke(state, driver, &(ta_agen_call){value, driver->locals[TA_AGEN_B], NULL, TA_AGEN_ABRUPT_CLOSED});
            return ta_agen_step_body(state, driver, &(ta_agen_step){1, driver->locals[TA_AGEN_C]});
        default: /* TA_AGEN_ABRUPT_CLOSED: what the return gave or threw is ignored. */
            return ta_agen_step_body(state, driver, &(ta_agen_step){1, driver->locals[TA_AGEN_C]});
    }
}

bool ta_promise_async_generator_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    switch (input->step) {
        case TA_AGEN_RESUME: return ta_agen_resume(state, driver);
        case TA_AGEN_REACT:
            return ta_agen_react(state, driver, &(ta_agen_completion){driver->locals[TA_AGEN_B],
                driver->locals[TA_AGEN_A].bits == ta_pack_value(TA_BOOLEAN, 1).bits, false});
        case TA_AGEN_STEPPED: return ta_agen_stepped(state, driver, input);
        case TA_AGEN_WAITED:
            if (input->how != TA_DRIVER_INPUT_THREW) return ta_agen_end(state, driver);
            return ta_agen_react(state, driver, &(ta_agen_completion){input->value, false, false});
        default: return ta_agen_delegation(state, driver, input);
    }
}

/* The async generator a reaction's handlers name (the await's), with its state, or false. */
static bool ta_promise_async_generator(const ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *list)
{
    const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    uint32_t requests = object && object->value.ordinary.brand == TA_BRAND_GENERATOR ?
        ((const ta_generator_record *)object->value.ordinary.record)->requests : 0;
    if (!requests) return false;
    *list = ta_pack_value(TA_ARRAY, (int32_t)requests);
    return true;
}

/* A reaction to an async generator's await: a run of its driver from the react step. */
static bool ta_promise_async_generator_react(ta_tinyscript_executor *state, const ta_agen_reaction *reaction)
{
    ta_binary64 list;
    if (!ta_promise_async_generator(state, reaction->generator, &list)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_binary64 operands[] = {reaction->generator, list, ta_pack_value(TA_VOID, 0), ta_pack_value(TA_BOOLEAN, reaction->fulfilled),
        reaction->value};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ASYNC_GENERATOR, .operands = operands, .count = 5})) return false;
    ta_driver_continue(ta_frame_top(state), TA_AGEN_REACT);
    return true;
}

/* AsyncGenerator.prototype.next, throw and return (27.6.1.2 to 27.6.1.4): the request is queued with
 * a new promise, the call's result, and a run starts unless one is running. */
static bool ta_promise_async_request(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 value = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0), list;
    state->hot.value_count = call->base;
    unsigned kind = call->id == TA_NATIVE_ASYNC_GENERATOR_NEXT ? 0 : call->id == TA_NATIVE_ASYNC_GENERATOR_THROW ? 1 : 2;
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    bool start = false;
    if (!ta_promise_async_generator(state, call->receiver, &list)) {
        if (!ta_promise_type_error(state, "AsyncGenerator method called on an incompatible receiver") ||
            !ta_promise_conclude(state, &(ta_promise_conclusion){promise, ta_pop_slot(state), true})) return false;
    } else {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        uint32_t length = array->length;
        if (!length) {
            const ta_binary64 header[TA_QUEUE_FIRST] = {ta_pack_value(TA_BOOLEAN, 0), ta_pack_value(TA_BOOLEAN, 0), {.number = TA_QUEUE_FIRST},
                ta_pack_value(TA_BOOLEAN, 0), {.number = 0}, ta_pack_value(TA_VOID, 0)};
            for (uint32_t i = 0; i < TA_QUEUE_FIRST; ++i)
                if (!ta_list_put(state, list, &(ta_list_entry){i, header[i]})) return false;
            length = TA_QUEUE_FIRST;
        }
        const ta_binary64 request[] = {{.number = kind}, value, promise};
        for (uint32_t i = 0; i < 3; ++i)
            if (!ta_list_put(state, list, &(ta_list_entry){length + i, request[i]})) return false;
        start = ta_list_at(state, list, TA_QUEUE_RUNNING).bits != ta_pack_value(TA_BOOLEAN, 1).bits;
    }
    if (!start) return ta_push_slot(state, promise) && (!call->truth_result || ta_boolean_result(state));
    const ta_binary64 operands[] = {call->receiver, list, promise};
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ASYNC_GENERATOR, .operands = operands, .count = 3,
        .truth_result = call->truth_result});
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
    if (mode < TA_PROMISE_CALLED_MODES) return ta_promise_start(state, &(ta_promise_call){first, second, mode});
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
        case TA_PROMISE_SETTLED: return ta_promise_settled(state, first);
        case TA_PROMISE_FROM_SYNC: return ta_promise_start(state, &(ta_promise_call){first, second, TA_PROMISE_FROM_SYNC_MODE});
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
