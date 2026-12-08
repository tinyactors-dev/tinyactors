/* Promises (ECMA-262 27.2). A promise is an ordinary record of brand TA_BRAND_PROMISE whose
 * internal slots are native fields (ta_promise_record): its state, 0 pending, 1 fulfilled, 2 rejected,
 * its result, whether it was ever handled, and its pending reactions, a guest array. The constructor,
 * prototype methods, statics, async functions, async generators and job loop all run natively in C
 * (fast paths inline, guest callbacks through native drivers per d-native-reentry). The job queue is
 * a guest array the executor holds while a job is queued; when the export an invocation called ends
 * with jobs queued, its outcome waits on the value stack while TA_DRIVER_JOBS runs them
 * (ta_promise_drain). */
#include "runtime.h"

enum ta_promise_operation {
    TA_PROMISE_SETTLED = 10,
    TA_PROMISE_FROM_SYNC = 11, /* An async-from-sync iterator's step (27.1.6.4). */
    TA_PROMISE_WITH_RESOLVERS_OP = 12, /* Intrinsic %Promise% {promise, resolve, reject} for requestAsync. */
    TA_PROMISE_RUN_JOBS_OP = 16 /* End of a module's evaluation: starts TA_DRIVER_JOBS. */
};

enum ta_promise_combine_mode {
    TA_PROMISE_ALL_MODE = 9, TA_PROMISE_ALL_SETTLED_MODE = 10, TA_PROMISE_ANY_MODE = 11, TA_PROMISE_RACE_MODE = 12,
    TA_PROMISE_ALL_KEYED_MODE = 13, TA_PROMISE_ALL_SETTLED_KEYED_MODE = 14 /* Await Dictionary's allKeyed and allSettledKeyed. */
};

static bool ta_promise_keyed_mode(unsigned mode)
{
    return mode == TA_PROMISE_ALL_KEYED_MODE || mode == TA_PROMISE_ALL_SETTLED_KEYED_MODE;
}

static bool ta_promise_settled_mode(unsigned mode)
{
    return mode == TA_PROMISE_ALL_SETTLED_MODE || mode == TA_PROMISE_ALL_SETTLED_KEYED_MODE;
}

enum ta_promise_closure_kind {
    TA_PROMISE_CLOSURE_CAP_EXEC = 1,
    TA_PROMISE_CLOSURE_ALL_ELEM = 2,
    TA_PROMISE_CLOSURE_FINALLY = 3,
    TA_PROMISE_CLOSURE_THUNK = 4,
    TA_PROMISE_CLOSURE_FROM_SYNC = 5,
    TA_PROMISE_CLOSURE_RESUME = 6 /* A native driver's await settled (ta_promise_await_driver). */
};

static bool ta_promise_resolution(ta_tinyscript_executor *state, const ta_promise_native_call *call);
static bool ta_promise_resolving(ta_tinyscript_executor *state, ta_binary64 promise);
static bool ta_promise_claim(ta_tinyscript_executor *state, ta_binary64 pair, ta_binary64 *promise);
typedef struct { ta_binary64 promise, value; uint32_t step; bool settled; } ta_promise_resolve_request;
static bool ta_promise_resolve_from(ta_tinyscript_executor *state, ta_frame *driver, ta_promise_resolve_request *request);
/* Starts the async kind over a body: the call's run (whose result is the promise), or a job's. */
typedef struct { ta_binary64 generator, promise, value; bool thrown, call, truth_result; } ta_async_start;
static bool ta_promise_async_start(ta_tinyscript_executor *state, const ta_async_start *start);
/* A reaction to an async generator's await, which resumes its driver. */
typedef struct { ta_binary64 generator, value; bool fulfilled; } ta_agen_reaction;
static bool ta_promise_async_generator_react(ta_tinyscript_executor *state, const ta_agen_reaction *reaction);
static bool ta_promise_async_request(ta_tinyscript_executor *state, const ta_promise_native_call *call);
static bool ta_promise_new(ta_tinyscript_executor *state, ta_binary64 new_target);
static bool ta_promise_from_sync(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 carried);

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

static bool ta_promise_dispatch(ta_tinyscript_executor *state, const ta_promise_native_call *call);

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
    return ta_promise_dispatch(state, call);
}

/* An async function's call (27.7.5.1): its body, now the generator's, runs in the driver's async
 * mode, whose result, the promise, is the call's. */
bool ta_promise_async(ta_tinyscript_executor *state, ta_binary64 generator, bool truth_result)
{
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    return ta_promise_async_start(state, &(ta_async_start){generator, promise, ta_pack_value(TA_VOID, 0), false, true, truth_result});
}

/* A new pending promise over prototype, %Promise.prototype% when it is not an object, pushed. */
static bool ta_promise_over(ta_tinyscript_executor *state, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE), &prototype)) return false;
    ta_promise_record *promise = ta_allocate(&state->hot.managed, sizeof *promise, _Alignof(ta_promise_record));
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *promise = (ta_promise_record){.ordinary.prototype = prototype, .result = ta_pack_value(TA_VOID, 0)};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &promise->ordinary, .brand = TA_BRAND_PROMISE}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

static bool ta_promise_new(ta_tinyscript_executor *state, ta_binary64 new_target)
{
    ta_binary64 prototype;
    return ta_prototype_from_constructor(state, &(ta_prototype_source){new_target, TA_NATIVE_GLOBAL_PROMISE}, &prototype) &&
        ta_promise_over(state, prototype);
}

/* Whether Get(newTarget, "prototype") can run guest code (a Proxy, or a getter), so the constructor
 * reads it on the driver (TA_PM_CONSTRUCT_PROTOTYPE) instead of in C. */
static bool ta_promise_guest_prototype(ta_tinyscript_executor *state, ta_binary64 new_target, bool *guest)
{
    *guest = ta_proxy_object(state, new_target) != NULL;
    if (*guest) return true;
    if (!ta_function_properties(state, &new_target)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, (ta_record_key){ta_record_at(state, ta_unpack_scalar(new_target)), &key}, &raw);
    *guest = ta_tag_kind(raw) == TA_ACCESSOR;
    return true;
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
/* A module start's wait (ta_promise_settled) has its body's promise as TA_JOBS_BODY; any other job
 * loop has undefined there. */
enum { TA_JOBS_JOB = 1, TA_JOBS_RESULT, TA_JOBS_FAILED, TA_JOBS_BODY };

static bool ta_promise_settled(ta_tinyscript_executor *state, ta_binary64 body, ta_frame *driver);

/* The next job, or the drain's end once the queue is empty, which then lets the queue go. */
static bool ta_promise_take(ta_tinyscript_executor *state, ta_frame *driver)
{
    const ta_array *queue = state->promise_jobs ? ta_array_at(state, (int32_t)state->promise_jobs) : NULL;
    if (!queue || state->promise_head >= queue->length) {
        state->promise_jobs = state->promise_head = 0;
        ta_binary64 body = driver->locals[TA_JOBS_BODY];
        if (ta_tag_kind(body.bits) != TA_VOID) return ta_promise_settled(state, body, driver);
        return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    }
    ta_driver_await(driver, TA_JOBS_TAKEN);
    if (!state->promise_draining) return ta_promise_next(state, true); /* A module's end runs every job. */
    state->hot.pending_error = TA_ERROR_JOB_TAKE;
    return false;
}

/* A reaction job's handler has given its result: its capability's resolve or reject takes it. A
 * native %Promise% capability is stored directly as the promise record (skipping resolving closures). */
static bool ta_promise_capability(ta_tinyscript_executor *state, ta_frame *driver)
{
    const ta_array *job = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_JOBS_JOB]));
    ta_binary64 capability = {.bits = job ? ta_array_element(state, job, 1) : ta_pack_value(TA_VOID, 0).bits};
    bool failed = driver->locals[TA_JOBS_FAILED].number != 0;
    if (ta_promise_is(state, capability)) {
        if (failed)
            return ta_promise_conclude(state, &(ta_promise_conclusion){capability, driver->locals[TA_JOBS_RESULT], true}) &&
                ta_promise_take(state, driver);
        ta_promise_resolve_request request = {capability, driver->locals[TA_JOBS_RESULT], TA_JOBS_DONE, false};
        if (!ta_promise_resolve_from(state, driver, &request)) return false;
        return !request.settled || ta_promise_take(state, driver);
    }
    if (ta_tag_kind(capability.bits) != TA_ARRAY) return ta_promise_take(state, driver);
    const ta_array *record = ta_array_at(state, ta_unpack_scalar(capability));
    if (!record || record->length < 3) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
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

static bool ta_promise_make_array(ta_tinyscript_executor *state, const ta_binary64 *items, uint32_t count)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    uint64_t *values = count ? ta_allocate(ta_heap_arena(state), count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (!array || (count && !values)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (items) {
        for (uint32_t i = 0; i < count; ++i) values[i] = items[i].bits;
    } else {
        uint64_t absent = ta_tag_prefix(TA_VOID);
        for (uint32_t i = 0; i < count; ++i) values[i] = absent;
    }
    *array = (ta_array){.length = count,
        .elements = {.mapped = true, .dense = true, .size = count, .used = count, .capacity = count, .values = values}};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

static bool ta_promise_dense_push(ta_tinyscript_executor *state, uint32_t array_id, ta_binary64 value)
{
    const ta_array *existing = ta_array_at(state, (int32_t)array_id);
    ta_array *array = existing ? ta_writable_array(state, existing, (int32_t)array_id) : NULL;
    if (!array || !array->elements.dense || array->length != array->elements.size) {
        if (!ta_push(state, (int32_t)array_id) || !ta_push_slot(state, value) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND))
            return false;
        ta_drop(state, 1);
        return true;
    }
    uint32_t size = array->elements.size;
    if (size == array->elements.capacity) {
        uint32_t capacity = array->elements.capacity ? array->elements.capacity * 2 : 8;
        uint64_t *values = ta_allocate(ta_heap_arena(state), (size_t)capacity * sizeof *values, _Alignof(uint64_t));
        if (!values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (size) ta_copy(values, array->elements.values, (size_t)size * sizeof *values);
        array->elements.values = values;
        array->elements.capacity = capacity;
    }
    array->elements.values[size] = value.bits;
    array->elements.size = size + 1;
    array->elements.used = size + 1;
    array->length = size + 1;
    return true;
}

bool ta_promise_next(ta_tinyscript_executor *state, bool room)
{
    if (!room || (state->promise_draining && state->drain_heap_limit && state->hot.managed.used >= state->drain_heap_limit))
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_array *queue = (ta_array *)(uintptr_t)ta_array_at(state, (int32_t)state->promise_jobs);
    uint32_t at = state->promise_head++;
    if (queue && queue->elements.dense && at < queue->elements.size) {
        ta_binary64 job = {.bits = queue->elements.values[at]};
        queue->elements.values[at] = ta_tag_prefix(TA_VOID);
        return ta_push_slot(state, job);
    }
    ta_binary64 job = {.bits = ta_array_element(state, queue, at)};
    return ta_push(state, (int32_t)state->promise_jobs) && ta_push(state, at) && ta_push_slot(state, ta_pack_value(TA_VOID, 0)) &&
        ta_array_instruction(state, TA_INTRINSIC_ARRAY_WRITE) && (ta_drop(state, 1), ta_push_slot(state, job));
}

static bool ta_promise_queue(ta_tinyscript_executor *state, ta_binary64 job)
{
    if (!state->promise_jobs) {
        ta_array *queue = ta_allocate(ta_heap_arena(state), sizeof *queue, _Alignof(ta_array));
        uint64_t *values = ta_allocate(ta_heap_arena(state), 8 * sizeof *values, _Alignof(uint64_t));
        if (!queue || !values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        values[0] = job.bits;
        *queue = (ta_array){.length = 1,
            .elements = {.mapped = true, .dense = true, .size = 1, .used = 1, .capacity = 8, .values = values}};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = queue})) return false;
        state->promise_jobs = (uint32_t)(int32_t)ta_pop(state);
        state->promise_head = 0;
        return true;
    }
    return ta_promise_dense_push(state, state->promise_jobs, job);
}

/* A reaction job (27.2.2.1), as the driver's job loop reads it: [0, capability, on fulfilled, on
 * rejected, the argument, whether it was a rejection]. Queues it; leaves nothing on the stack. */
typedef struct { ta_binary64 capability, fulfilled, rejected, argument; bool rejection; } ta_reaction_job;

static bool ta_promise_reaction_job(ta_tinyscript_executor *state, const ta_reaction_job *job)
{
    const ta_binary64 items[6] = {
        ta_pack_value(TA_NUMBER, 0), job->capability, job->fulfilled, job->rejected, job->argument, ta_pack_value(TA_BOOLEAN, job->rejection),
    };
    return ta_promise_make_array(state, items, 6) && ta_promise_queue(state, ta_pop_slot(state));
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
    const ta_binary64 items[3] = {reaction->capability, reaction->fulfilled, reaction->rejected};
    if (!promise->reactions) {
        if (!ta_promise_make_array(state, items, 3)) return false;
        ta_promise_record_at(state, reaction->promise)->reactions = (uint32_t)(int32_t)ta_unpack_scalar(ta_pop_slot(state));
        return true;
    }
    uint32_t reactions = promise->reactions;
    for (unsigned i = 0; i < 3; ++i)
        if (!ta_promise_dense_push(state, reactions, items[i])) return false;
    return true;
}

/* FulfillPromise and RejectPromise (27.2.1.4, 27.2.1.7): the state and result are set, and each
 * pending reaction's job is queued, in order. Leaves nothing on the stack. */

bool ta_promise_conclude(ta_tinyscript_executor *state, const ta_promise_conclusion *conclusion)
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

/* CreateResolvingFunctions (27.2.1.3): resolve and reject are bound to one array, [promise], which
 * the first call of either empties; an empty pair is alreadyResolved. Pushes resolve, then reject. */
static bool ta_promise_resolving(ta_tinyscript_executor *state, ta_binary64 promise)
{
    if (!ta_promise_make_array(state, &promise, 1)) return false;
    return ta_make_resolving_functions(state, ta_pop_slot(state));
}

bool ta_promise_with_settle(ta_tinyscript_executor *state)
{
    if (!ta_promise_make(state) || !ta_promise_resolving(state, *ta_peek(state, 0))) return false;
    const ta_binary64 functions[3] = {*ta_peek(state, 1), *ta_peek(state, 0), *ta_peek(state, 2)};
    if (!ta_promise_make_array(state, functions, 3)) return false;
    ta_binary64 settle = ta_pop_slot(state);
    state->hot.value_count -= 3;
    return ta_push_slot(state, settle);
}

/* The resolving functions' promise, which the call takes from their pair, or undefined when one of
 * them was already called. */
static bool ta_promise_claim(ta_tinyscript_executor *state, ta_binary64 pair, ta_binary64 *promise)
{
    double ref = ta_unpack_scalar(pair);
    const ta_array *array = ta_tag_kind(pair.bits) == TA_ARRAY ? ta_array_at(state, ref) : NULL;
    if (!array || array->length != 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (array->elements.dense && array->elements.size > 0) {
        *promise = (ta_binary64){.bits = array->elements.values[0]};
        if (ta_tag_kind(promise->bits) == TA_VOID) return true;
        ta_array *writable = ta_writable_array(state, array, ref);
        if (writable && writable->elements.dense) {
            writable->elements.values[0] = ta_tag_prefix(TA_VOID);
            return true;
        }
    } else {
        *promise = (ta_binary64){.bits = ta_array_element(state, array, 0)};
        if (ta_tag_kind(promise->bits) == TA_VOID) return true;
    }
    if (!ta_push(state, ref) || !ta_push(state, 0) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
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
    const ta_binary64 items[4] = {ta_pack_value(TA_NUMBER, 1), job->promise, job->thenable, job->then};
    return ta_promise_make_array(state, items, 4) && ta_promise_queue(state, ta_pop_slot(state));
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

static bool ta_promise_closure_call(ta_tinyscript_executor *state, const ta_promise_native_call *call);

/* A call of a promise's resolve or reject function (27.2.1.3.1, 27.2.1.3.2), whose receiver is the
 * pair the two share, or an internal promise helper closure (length > 1). */
static bool ta_promise_resolution(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    const ta_array *pair = ta_tag_kind(call->receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(call->receiver)) : NULL;
    if (pair && pair->length > 1) return ta_promise_closure_call(state, call);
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
    ta_binary64 then = ta_pack_value(TA_VOID, 0);
    if (ta_object_type(ta_tag_kind(request->value.bits))) {
        ta_key key = ta_native_key(TA_NATIVE_PROMISE_THEN);
        if (!ta_promise_plain_read(state, (ta_key_query){request->value, &key}, &then)) return true;
    }
    /* A primitive or non-thenable plain object resolves synchronously; enqueue the reaction directly
     * without allocating an unobserved wrapper %Promise%. */
    if (!ta_callable(then)) {
        request->done = true;
        return ta_promise_reaction_job(state, &(ta_reaction_job){request->capability, request->fulfilled, request->rejected,
            request->value, false});
    }
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    reaction.promise = ta_pop_slot(state);
    if (!ta_promise_adopt(state, &(ta_thenable_job){reaction.promise, request->value, then})) return false;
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

/* An async function (27.7.5.1 to 27.7.5.3), the driver kind TA_DRIVER_ASYNC over its body, which is a
 * generator whose yield is an await. A run resumes the body directly with TA_RETURN_GENERATOR_STEP
 * (no {value, done} record allocated): its return resolves the promise and its throw rejects it; an
 * await gives the awaited promise the reaction [generator, promise, promise], whose job the job loop
 * runs as this kind again, and an await that throws before it waits (a constructor's getter) resumes
 * the body with throw. Its operands: the generator, its promise, whether to resume with throw, the
 * value to resume with, and whether this run is the call itself, whose result is the promise. */
enum { TA_ASYNC_RESUME, TA_ASYNC_RESUMED, TA_ASYNC_AWAITED, TA_ASYNC_FINISHED };
enum { TA_ASYNC_GENERATOR = 1, TA_ASYNC_PROMISE, TA_ASYNC_THROW, TA_ASYNC_VALUE, TA_ASYNC_CALL, TA_ASYNC_OPERANDS = TA_ASYNC_CALL };

static bool ta_async_end(ta_tinyscript_executor *state, ta_frame *driver)
{
    return ta_driver_return(state, driver, driver->locals[TA_ASYNC_CALL].number != 0 ? driver->locals[TA_ASYNC_PROMISE] : ta_pack_value(TA_VOID, 0));
}

static bool ta_async_resume(ta_tinyscript_executor *state, ta_frame *driver)
{
    unsigned resumer = driver->locals[TA_ASYNC_THROW].number != 0 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_NEXT;
    ta_driver_await(driver, TA_ASYNC_RESUMED);
    return ta_generator_resume(state, &(ta_generator_call){driver->locals[TA_ASYNC_GENERATOR], driver->locals[TA_ASYNC_VALUE],
        resumer, false, TA_RETURN_GENERATOR_STEP});
}

/* The body has given its result directly: a return (generator completed), or an await of its value. */
static bool ta_async_resumed(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 result)
{
    const ta_generator_record *generator = ta_generator_at(state, ta_unpack_scalar(driver->locals[TA_ASYNC_GENERATOR]));
    if (!generator) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 promise = driver->locals[TA_ASYNC_PROMISE];
    if (generator->state == TA_GENERATOR_COMPLETED) {
        ta_promise_resolve_request request = {promise, result, TA_ASYNC_FINISHED, false};
        if (!ta_promise_resolve_from(state, driver, &request)) return false;
        return !request.settled || ta_async_end(state, driver);
    }
    ta_await_request request = {result, driver->locals[TA_ASYNC_GENERATOR], promise, promise, TA_ASYNC_AWAITED, false};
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

/* An async generator (27.6.3), the driver kind TA_DRIVER_ASYNC_GENERATOR. Its state and fast 1-slot
 * request queue live in generator->async_state (ta_async_generator_state); extra concurrent requests
 * overflow into async_state->queue (3 slots per request: kind, value, promise). A run starts at a
 * request, or at the reaction to an await, whose capability and handlers are the generator itself,
 * and goes on until the body awaits or the queue is empty. Its operands: the generator, the run's
 * result (a request's promise), and three for the step at hand. */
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
enum { TA_AGEN_GENERATOR = 1, TA_AGEN_RESULT, TA_AGEN_A, TA_AGEN_B, TA_AGEN_C };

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
    double ref = ta_unpack_scalar(list);
    const ta_array *existing = ta_array_at(state, ref);
    ta_array *array = existing ? ta_writable_array(state, existing, ref) : NULL;
    if (array && array->elements.dense) {
        if (entry->index < array->elements.size) {
            array->elements.values[entry->index] = entry->value.bits;
            return true;
        }
        if (entry->index == array->elements.size && array->length == array->elements.size)
            return ta_promise_dense_push(state, (uint32_t)ref, entry->value);
    }
    if (!ta_push(state, ref) || !ta_push(state, entry->index) || !ta_push_slot(state, entry->value) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

static ta_async_generator_state *ta_agen_state(ta_tinyscript_executor *state, const ta_frame *driver)
{
    ta_generator_record *generator = ta_generator_at(state, ta_unpack_scalar(driver->locals[TA_AGEN_GENERATOR]));
    return generator ? generator->async_state : NULL;
}

static bool ta_agen_end(ta_tinyscript_executor *state, ta_frame *driver)
{
    return ta_driver_return(state, driver, driver->locals[TA_AGEN_RESULT]);
}

static bool ta_agen_nullish(ta_binary64 value)
{
    return ta_tag_kind(value.bits) == TA_VOID || ta_tag_kind(value.bits) == TA_NULL;
}

/* A GetV as the driver's request: Reflect.get(ToObject(object), key, object), then step. */
typedef struct { ta_binary64 object, key; uint32_t step; } ta_agen_read;

static bool ta_agen_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_read *read)
{
    ta_binary64 target = read->object;
    if (!ta_object_type(ta_tag_kind(target.bits)) && !ta_agen_nullish(target)) {
        if (!ta_box_object(state, target, TA_BOX_TO_OBJECT)) return false;
        target = ta_pop_slot(state);
    }
    const ta_binary64 arguments[] = {target, read->key, read->object};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
        ta_pack_value(TA_VOID, 0), arguments, 3, read->step});
}

/* A call as the driver's request: callee on receiver, with at most one argument. */
typedef struct { ta_binary64 callee, receiver; const ta_binary64 *argument; uint32_t step; } ta_agen_call;

static bool ta_agen_invoke(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_call *call)
{
    return ta_driver_call(state, driver, &(ta_driver_call_spec){call->callee, call->receiver, call->argument, call->argument ? 1 : 0, call->step});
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
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 promise = ag->head_promise;
    if (ag->queue) {
        ta_binary64 list = ta_pack_value(TA_ARRAY, (int32_t)ag->queue);
        const ta_array *array = ta_array_at(state, (int32_t)ag->queue);
        if (array && ag->queue_head + 2 < array->length) {
            uint32_t head = ag->queue_head;
            ag->head_kind = (uint8_t)ta_list_at(state, list, head).number;
            ag->head_value = ta_list_at(state, list, head + 1);
            ag->head_promise = ta_list_at(state, list, head + 2);
            ag->queue_head = head + 3;
            if (ag->queue_head >= array->length) {
                ag->queue = ag->queue_head = 0;
            } else {
                for (uint32_t i = 0; i < 3; ++i)
                    if (!ta_list_put(state, list, &(ta_list_entry){head + i, ta_pack_value(TA_VOID, 0)})) return false;
            }
        } else {
            ag->queue = ag->queue_head = 0;
            ag->flags &= (uint8_t)~TA_AGEN_HAS_HEAD;
            ag->head_value = ag->head_promise = ta_pack_value(TA_VOID, 0);
        }
    } else {
        ag->flags &= (uint8_t)~TA_AGEN_HAS_HEAD;
        ag->head_value = ag->head_promise = ta_pack_value(TA_VOID, 0);
    }
    ag->flags &= (uint8_t)~TA_AGEN_RUNNING;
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
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ag->purpose = (uint8_t)wait->kind;
    ta_binary64 generator = driver->locals[TA_AGEN_GENERATOR];
    ta_await_request request = {wait->value, generator, generator, generator, TA_AGEN_WAITED, false};
    if (!ta_promise_await_from(state, driver, &request)) return false;
    return !request.done || ta_agen_end(state, driver);
}

/* AsyncGeneratorResumeNext's body step: the body resumes directly with TA_RETURN_GENERATOR_STEP. */
static bool ta_agen_step_body(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ag->flags |= TA_AGEN_RUNNING | TA_AGEN_STARTED;
    unsigned resumer = step->kind == 0 ? TA_NATIVE_GENERATOR_NEXT : step->kind == 1 ? TA_NATIVE_GENERATOR_THROW : TA_NATIVE_GENERATOR_RETURN;
    ta_driver_await(driver, TA_AGEN_STEPPED);
    return ta_generator_resume(state, &(ta_generator_call){driver->locals[TA_AGEN_GENERATOR], step->value, resumer, false, TA_RETURN_GENERATOR_STEP});
}

static bool ta_agen_throw_new(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_agen_step_body(state, driver, &(ta_agen_step){1, ta_pop_slot(state)});
}

/* The inner iterator ends: the body resumes. */
static bool ta_agen_leave_inner(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ag->inner = ta_pack_value(TA_VOID, 0);
    return ta_agen_step_body(state, driver, step);
}

/* A step put off until an await of undefined (a sync inner iterator's return or throw). */
static bool ta_agen_later(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    const ta_binary64 pair[2] = {{.number = step->kind}, step->value};
    if (!ta_promise_make_array(state, pair, 2)) return false;
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ag->inner = ta_pop_slot(state);
    return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_LATER, ta_pack_value(TA_VOID, 0)});
}

/* What the forwarding of a request to the inner iterator threw: a sync one's puts the throw off, an
 * async one's ends the delegation. */
static bool ta_agen_forward_threw(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_list_at(state, ag->inner, TA_INNER_SYNC).bits == ta_pack_value(TA_BOOLEAN, 1).bits)
        return ta_agen_later(state, driver, &(ta_agen_step){1, error});
    return ta_agen_leave_inner(state, driver, &(ta_agen_step){1, error});
}

static bool ta_agen_forward_threw_new(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_agen_forward_threw(state, driver, ta_pop_slot(state));
}

static bool ta_agen_inner_sync(ta_tinyscript_executor *state, const ta_frame *driver)
{
    const ta_async_generator_state *ag = ta_agen_state(state, driver);
    return ag && ta_list_at(state, ag->inner, TA_INNER_SYNC).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* A yield* forwards a request to its inner iterator (27.6.3.8 by way of 14.4.14's yield*): next
 * calls the next method it read, throw and return the iterator's own. */
static bool ta_agen_forward(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_step *step)
{
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 inner = ag->inner;
    ag->flags |= TA_AGEN_RUNNING;
    if (!ta_list_put(state, inner, &(ta_list_entry){TA_INNER_KIND, {.number = step->kind}})) return false;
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
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if ((ag->flags & TA_AGEN_RUNNING) || !(ag->flags & TA_AGEN_HAS_HEAD)) return ta_agen_end(state, driver);
    unsigned kind = ag->head_kind;
    ta_binary64 value = ag->head_value;
    if (!(ag->flags & TA_AGEN_STARTED) && kind != 0) ag->flags |= TA_AGEN_COMPLETED;
    bool delegating = ta_tag_kind(ag->inner.bits) != TA_VOID;
    if (!(ag->flags & TA_AGEN_COMPLETED)) {
        if (delegating && kind != 2) return ta_agen_forward(state, driver, &(ta_agen_step){kind, value});
        if (kind != 2) return ta_agen_step_body(state, driver, &(ta_agen_step){kind, value});
        ag->flags |= TA_AGEN_RUNNING;
        return ta_agen_wait(state, driver, &(ta_agen_step){delegating ? TA_FOR_INNER_RETURN : TA_FOR_RETURN, value});
    }
    if (kind == 0) return ta_agen_settle(state, driver, &(ta_agen_completion){ta_pack_value(TA_VOID, 0), true, true});
    if (kind == 1) return ta_agen_settle(state, driver, &(ta_agen_completion){value, false, true});
    ag->flags |= TA_AGEN_RUNNING;
    return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_COMPLETED_RETURN, value});
}

/* The body has given its result directly: a yield ([value]), a yield* ([iterable, 0]), an await, or its end. */
static bool ta_agen_stepped(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_generator_record *generator = ta_generator_at(state, ta_unpack_scalar(driver->locals[TA_AGEN_GENERATOR]));
    ta_async_generator_state *ag = generator ? generator->async_state : NULL;
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) {
        ag->flags |= TA_AGEN_COMPLETED;
        return ta_agen_settle(state, driver, &(ta_agen_completion){input->value, false, true});
    }
    if (generator->flags & TA_GEN_DELEGATED) {
        const ta_array *yielded = ta_tag_kind(input->value.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(input->value)) : NULL;
        if (!yielded) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 operand = {.bits = ta_array_element(state, yielded, 0)};
        if (yielded->length == 2) return ta_agen_delegate(state, driver, operand);
        return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_YIELD, operand});
    }
    if (generator->state == TA_GENERATOR_COMPLETED) {
        ag->flags |= TA_AGEN_COMPLETED;
        return ta_agen_settle(state, driver, &(ta_agen_completion){input->value, true, true});
    }
    return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_BODY, input->value});
}

/* An await has settled: what it was for goes on. */
static bool ta_agen_react(ta_tinyscript_executor *state, ta_frame *driver, const ta_agen_completion *outcome)
{
    ta_async_generator_state *ag = ta_agen_state(state, driver);
    if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned purpose = ag->purpose;
    bool fulfilled = outcome->fulfilled;
    ta_binary64 value = outcome->value, inner = ag->inner;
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
        ag->inner = ta_pack_value(TA_VOID, 0);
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
                ag->inner = ta_pack_value(TA_VOID, 0);
                return ta_agen_throw_new(state, driver, ta_agen_not_object);
            }
            driver->locals[TA_AGEN_C] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_DONE), TA_AGEN_RESULT_DONE});
        case TA_FOR_SYNC_VALUE:
            if (ta_list_at(state, inner, TA_INNER_DONE).bits == ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_agen_leave_inner(state, driver, &(ta_agen_step){ta_list_at(state, inner, TA_INNER_KIND).number == 2 ? 2 : 0, value});
            return ta_agen_settle(state, driver, &(ta_agen_completion){value, true, false});
        case TA_FOR_CLOSED:
            ag->inner = ta_pack_value(TA_VOID, 0);
            return ta_agen_throw_new(state, driver, ta_agen_no_throw);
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
            if (!ta_promise_make_array(state, slots, TA_INNER_SLOTS)) return false;
            ta_async_generator_state *ag = ta_agen_state(state, driver);
            if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ag->inner = ta_pop_slot(state);
            return ta_agen_forward(state, driver, &(ta_agen_step){0, ta_pack_value(TA_VOID, 0)});
        }
        case TA_AGEN_METHOD: {
            if (threw) return ta_agen_forward_threw(state, driver, value);
            ta_async_generator_state *ag = ta_agen_state(state, driver);
            if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_binary64 iterator = ta_list_at(state, ag->inner, TA_INNER_ITERATOR);
            if (!ta_agen_nullish(value))
                return ta_agen_invoke(state, driver, &(ta_agen_call){value, iterator, &driver->locals[TA_AGEN_B], TA_AGEN_FORWARDED});
            if (driver->locals[TA_AGEN_A].number == 2) {
                if (ta_agen_inner_sync(state, driver)) return ta_agen_later(state, driver, &(ta_agen_step){2, driver->locals[TA_AGEN_B]});
                ag->inner = ta_pack_value(TA_VOID, 0);
                return ta_agen_wait(state, driver, &(ta_agen_step){TA_FOR_RETURN, driver->locals[TA_AGEN_B]});
            }
            return ta_agen_get(state, driver, &(ta_agen_read){iterator, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE +
                (int32_t)TA_NATIVE_GENERATOR_RETURN), TA_AGEN_CLOSE_METHOD});
        }
        case TA_AGEN_CLOSE_METHOD: {
            if (threw) return ta_agen_forward_threw(state, driver, value);
            ta_async_generator_state *ag = ta_agen_state(state, driver);
            if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_binary64 iterator = ta_list_at(state, ag->inner, TA_INNER_ITERATOR);
            if (ta_agen_inner_sync(state, driver)) {
                if (!ta_agen_nullish(value)) return ta_agen_invoke(state, driver, &(ta_agen_call){value, iterator, NULL, TA_AGEN_CLOSED_SYNC});
                return ta_promise_type_error(state, ta_agen_no_throw) && ta_agen_later(state, driver, &(ta_agen_step){1, ta_pop_slot(state)});
            }
            if (ta_agen_nullish(value)) {
                ag->inner = ta_pack_value(TA_VOID, 0);
                return ta_agen_throw_new(state, driver, ta_agen_no_throw);
            }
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
            ta_async_generator_state *ag = ta_agen_state(state, driver);
            if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            bool done;
            if (!ta_agen_truth(state, value, &done) ||
                !ta_list_put(state, ag->inner, &(ta_list_entry){TA_INNER_DONE, ta_pack_value(TA_BOOLEAN, done)}))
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
            ta_async_generator_state *ag = ta_agen_state(state, driver);
            if (!ag) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            unsigned kind = ta_list_at(state, ag->inner, TA_INNER_KIND).number == 2 ? 2 : 0;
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

/* The async generator's state, or NULL when value is not an async generator. */
static ta_async_generator_state *ta_promise_async_generator(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_generator_record *generator = ta_generator_at(state, ta_unpack_scalar(value));
    return generator ? generator->async_state : NULL;
}

/* A reaction to an async generator's await: a run of its driver from the react step. */
static bool ta_promise_async_generator_react(ta_tinyscript_executor *state, const ta_agen_reaction *reaction)
{
    if (!ta_promise_async_generator(state, reaction->generator)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_binary64 operands[] = {reaction->generator, ta_pack_value(TA_VOID, 0), ta_pack_value(TA_BOOLEAN, reaction->fulfilled),
        reaction->value};
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ASYNC_GENERATOR, .operands = operands, .count = 4})) return false;
    ta_driver_continue(ta_frame_top(state), TA_AGEN_REACT);
    return true;
}

/* AsyncGenerator.prototype.next, throw and return (27.6.1.2 to 27.6.1.4): the request is queued with
 * a new promise, the call's result, and a run starts unless one is running. */
static bool ta_promise_async_request(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 value = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = call->base;
    unsigned kind = call->id == TA_NATIVE_ASYNC_GENERATOR_NEXT ? 0 : call->id == TA_NATIVE_ASYNC_GENERATOR_THROW ? 1 : 2;
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    ta_async_generator_state *ag = ta_promise_async_generator(state, call->receiver);
    bool start = false;
    if (!ag) {
        if (!ta_promise_type_error(state, "AsyncGenerator method called on an incompatible receiver") ||
            !ta_promise_conclude(state, &(ta_promise_conclusion){promise, ta_pop_slot(state), true})) return false;
    } else {
        if (!(ag->flags & TA_AGEN_HAS_HEAD)) {
            ag->head_kind = (uint8_t)kind;
            ag->head_value = value;
            ag->head_promise = promise;
            ag->flags |= TA_AGEN_HAS_HEAD;
        } else {
            if (!ag->queue) {
                const ta_binary64 request[3] = {{.number = kind}, value, promise};
                if (!ta_promise_make_array(state, request, 3)) return false;
                ag = ta_promise_async_generator(state, call->receiver);
                ag->queue = (uint32_t)(int32_t)ta_unpack_scalar(ta_pop_slot(state));
                ag->queue_head = 0;
            } else {
                const ta_binary64 request[3] = {{.number = kind}, value, promise};
                for (uint32_t i = 0; i < 3; ++i)
                    if (!ta_promise_dense_push(state, ag->queue, request[i])) return false;
            }
        }
        start = !(ag->flags & TA_AGEN_RUNNING);
    }
    if (!start) return ta_push_slot(state, promise) && (!call->truth_result || ta_boolean_result(state));
    const ta_binary64 operands[] = {call->receiver, promise};
    return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ASYNC_GENERATOR, .operands = operands, .count = 2,
        .truth_result = call->truth_result});
}

/* ---- Native Promise constructor, prototype methods and statics (27.2.3 to 27.2.5) ---- */

static bool ta_promise_make_aggregate_error(ta_tinyscript_executor *state, ta_binary64 values)
{
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    if (!ta_push(state, TA_ERROR_AGGREGATEERROR) || !ta_push_slot(state, absent) || !ta_push_slot(state, absent) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = ta_fixed_key(TA_FIELD_ERRORS), .value = values})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

static bool ta_promise_put_text_field(ta_tinyscript_executor *state, ta_record *record, const char *name)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_key key;
    if (!ta_ascii_value(state, ta_text(name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    return ta_record_put(record, &(ta_map_pair){.key = key, .value = value.bits}, ta_heap_arena(state)) ||
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_promise_make_with_resolvers(ta_tinyscript_executor *state, const ta_binary64 items[3])
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *record = ta_new_record_at(state, handle);
    if (!ta_push_slot(state, items[0]) || !ta_promise_put_text_field(state, record, "promise") ||
        !ta_record_put(record, &(ta_map_pair){.key = ta_native_key(TA_NATIVE_PROMISE_RESOLVE), .value = items[1].bits}, ta_heap_arena(state)) ||
        !ta_record_put(record, &(ta_map_pair){.key = ta_native_key(TA_NATIVE_PROMISE_REJECT), .value = items[2].bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

static bool ta_promise_make_settled_entry(ta_tinyscript_executor *state, ta_binary64 value, bool rejected)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *record = ta_new_record_at(state, handle);
    if (!ta_ascii_value(state, ta_text(rejected ? "rejected" : "fulfilled")) ||
        !ta_promise_put_text_field(state, record, "status")) return false;
    if (rejected) {
        if (!ta_push_slot(state, value) || !ta_promise_put_text_field(state, record, "reason")) return false;
    } else if (!ta_record_put(record, &(ta_map_pair){.key = ta_fixed_key(TA_FIELD_VALUE), .value = value.bits}, ta_heap_arena(state))) {
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* Whether Promise[Symbol.species] is still the built-in getter returning %Promise%. */
static bool ta_promise_intrinsic_species(const ta_tinyscript_executor *state)
{
    const ta_record *constructor = ta_cached_function_record(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE));
    if (!constructor) return true;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (!ta_record_own(constructor, &key, &raw)) return false;
    if (ta_tag_kind(raw) != TA_ACCESSOR) return raw == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits;
    ta_accessor_descriptor accessor;
    return ta_accessor_pair(state, raw, &accessor) &&
        accessor.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_PROMISE_SPECIES).bits;
}

static bool ta_promise_default_species(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    ta_binary64 constructor;
    if (!ta_promise_plain_read(state, (ta_key_query){receiver, &key}, &constructor)) return false;
    if (ta_tag_kind(constructor.bits) == TA_VOID) return true;
    return constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits && ta_promise_intrinsic_species(state);
}

static bool ta_promise_default_resolve(const ta_tinyscript_executor *state)
{
    const ta_record *constructor = ta_cached_function_record(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE));
    if (!constructor) return true;
    ta_key key = ta_native_key(TA_NATIVE_PROMISE_RESOLVE);
    uint64_t raw = 0;
    return ta_record_own(constructor, &key, &raw) && raw == ta_pack_value(TA_NATIVE, TA_NATIVE_PROMISE_RESOLVE).bits;
}

static bool ta_promise_default_then(const ta_tinyscript_executor *state, ta_binary64 promise)
{
    ta_key key = ta_native_key(TA_NATIVE_PROMISE_THEN);
    ta_binary64 method;
    return ta_promise_plain_read(state, (ta_key_query){promise, &key}, &method) &&
        method.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_PROMISE_THEN).bits;
}

static bool ta_promise_default_array_iter(const ta_tinyscript_executor *state, ta_binary64 iterable)
{
    if (ta_tag_kind(iterable.bits) != TA_ARRAY) return false;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(iterable));
    if (!array || !array->elements.dense || array->length != array->elements.size) return false;
    ta_key sym = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_array_lookup(state, (ta_array_key){array, &sym}, &method);
    if (method != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits) return false;
    uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!species) return true;
    const ta_record *proto = ta_record_at(state, species);
    ta_key next = ta_fixed_key(TA_FIELD_NEXT);
    uint64_t next_value = 0;
    return proto && ta_record_own(proto, &next, &next_value) &&
        next_value == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_ITERATOR_NEXT).bits;
}

/* Native Promise capability [p, resolve, reject] for %Promise%. */
static bool ta_promise_default_capability(ta_tinyscript_executor *state)
{
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    if (!ta_promise_resolving(state, promise)) return false;
    ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
    const ta_binary64 items[3] = {promise, resolve, reject};
    return ta_promise_make_array(state, items, 3);
}

/* ---- TA_DRIVER_PROMISE: Promise constructor, then/catch/finally, resolve/reject/withResolvers/try ---- */

enum {
    TA_PM_A = 1, TA_PM_B, TA_PM_C, TA_PM_D, TA_PM_E, TA_PM_F, TA_PM_G
};

enum {
    TA_PM_CONSTRUCT_START, TA_PM_CONSTRUCT_DONE, TA_PM_RESOLVE_RETURN_START,
    TA_PM_RETURN_A, TA_PM_RETURN_VAL, TA_PM_CALL_VOID_START, TA_PM_RETURN_VOID,
    TA_PM_CAPABILITY_DONE, TA_PM_SPECIES_CTOR, TA_PM_SPECIES_SYM,
    TA_PM_THEN_START, TA_PM_THEN_SPECIES, TA_PM_THEN_CAP,
    TA_PM_CATCH_START, TA_PM_CATCH_GOT,
    TA_PM_FINALLY_START, TA_PM_FINALLY_SPECIES, TA_PM_FINALLY_GOT_THEN,
    TA_PM_FINALLY_CALL_START, TA_PM_FINALLY_CALL_RAN, TA_PM_FINALLY_COERCE_CTOR,
    TA_PM_FINALLY_COERCE_CAP, TA_PM_FINALLY_COERCE_RESOLVED, TA_PM_FINALLY_THUNK_THEN,
    TA_PM_COERCE_START, TA_PM_COERCE_CTOR, TA_PM_COERCE_CAP,
    TA_PM_REJECT_START, TA_PM_REJECT_CAP,
    TA_PM_WITH_RESOLVERS_START, TA_PM_WITH_RESOLVERS_CAP,
    TA_PM_TRY_START, TA_PM_TRY_CALLED,
    TA_PM_FROM_SYNC_START, TA_PM_FROM_SYNC_DONE,
    TA_PM_CONSTRUCT_PROTOTYPE, TA_PM_CONSTRUCT_MADE,
    TA_PM_FROM_SYNC_CLOSE_START, TA_PM_FROM_SYNC_CLOSE_GOT, TA_PM_FROM_SYNC_CLOSED
};

static bool ta_pm_start(ta_tinyscript_executor *state, const ta_driver_start_spec *spec, uint32_t step)
{
    if (!ta_driver_start(state, spec)) return false;
    ta_driver_continue(ta_frame_top(state), step);
    return true;
}

static bool ta_pm_throw_type(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_driver_throw(state, driver, ta_pop_slot(state));
}

static bool ta_pm_species_start(ta_tinyscript_executor *state, ta_frame *driver, uint32_t next_step)
{
    driver->locals[TA_PM_F] = (ta_binary64){.number = next_step};
    return ta_agen_get(state, driver, &(ta_agen_read){driver->locals[TA_PM_A], ta_pack_value(TA_STRING, TA_FIELD_CONSTRUCTOR), TA_PM_SPECIES_CTOR});
}

typedef struct { ta_binary64 constructor; uint32_t next_step; } ta_pm_cap_request;

static bool ta_pm_capability_start(ta_tinyscript_executor *state, ta_frame *driver, const ta_pm_cap_request *request)
{
    ta_binary64 constructor = request->constructor;
    if (constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits) {
        if (!ta_promise_default_capability(state)) return false;
        driver->locals[TA_PM_G] = ta_pop_slot(state);
        ta_driver_continue(driver, request->next_step);
        return true;
    }
    if (!ta_promise_constructor(state, constructor))
        return ta_pm_throw_type(state, driver, "Promise capability requires a constructor");
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    const ta_binary64 empty[3] = {absent, absent, absent};
    if (!ta_promise_make_array(state, empty, 3)) return false;
    ta_binary64 record = driver->locals[TA_PM_G] = ta_pop_slot(state);
    const ta_binary64 pair[2] = {{.number = TA_PROMISE_CLOSURE_CAP_EXEC}, record};
    if (!ta_promise_make_array(state, pair, 2) ||
        !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 2})) return false;
    ta_binary64 executor = ta_pop_slot(state);
    if (!ta_construct_receiver(state, constructor, constructor)) return false;
    ta_binary64 receiver = driver->locals[TA_PM_E] = ta_pop_slot(state);
    driver->locals[TA_PM_F] = (ta_binary64){.number = request->next_step};
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, receiver, &executor, 1, TA_PM_CAPABILITY_DONE});
}

static bool ta_pm_dispatch_step(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    bool threw = input->how == TA_DRIVER_INPUT_THREW;
    ta_binary64 value = input->value;
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    switch (input->step) {
        case TA_PM_CONSTRUCT_PROTOTYPE: { /* new Promise(executor) with A the new target, B the executor. */
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_PM_A], ta_pack_value(TA_STRING, TA_FIELD_PROTOTYPE),
                TA_PM_CONSTRUCT_MADE, &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        }
        /* fall through */
        case TA_PM_CONSTRUCT_MADE:
            if (threw) return ta_driver_throw(state, driver, value);
            locals[TA_PM_C] = value; /* Rooted while the promise is made. */
            if (ta_object_type(ta_tag_kind(value.bits))) {
                if (!ta_promise_over(state, locals[TA_PM_C])) return false;
            } else { /* %Promise.prototype% of the new target's realm (GetPrototypeFromConstructor step 4). */
                uint32_t caller;
                if (!ta_enter_function_realm(state, locals[TA_PM_A], &caller)) return false;
                bool made = ta_promise_over(state, locals[TA_PM_C]);
                if (!ta_leave_function_realm(state, caller) || !made) return false;
            }
            locals[TA_PM_A] = ta_pop_slot(state);
            if (!ta_promise_resolving(state, locals[TA_PM_A])) return false;
            locals[TA_PM_D] = ta_pop_slot(state);
            locals[TA_PM_C] = ta_pop_slot(state);
        /* fall through */
        case TA_PM_CONSTRUCT_START:
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_PM_B], absent, &locals[TA_PM_C], 2, TA_PM_CONSTRUCT_DONE});
        case TA_PM_CONSTRUCT_DONE:
            if (!threw) return ta_driver_return(state, driver, locals[TA_PM_A]);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_PM_D], absent, &value, 1, TA_PM_RETURN_A});
        case TA_PM_RESOLVE_RETURN_START: {
            ta_driver_await(driver, TA_PM_RETURN_A);
            const ta_binary64 operands[2] = {locals[TA_PM_A], locals[TA_PM_B]};
            return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_RESOLVE, .operands = operands, .count = 2});
        }
        case TA_PM_RETURN_A:
            return threw ? ta_driver_throw(state, driver, value) : ta_driver_return(state, driver, locals[TA_PM_A]);
        case TA_PM_RETURN_VAL:
            return threw ? ta_driver_throw(state, driver, value) : ta_driver_return(state, driver, value);
        case TA_PM_CALL_VOID_START:
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_PM_A], absent, &locals[TA_PM_B], 1, TA_PM_RETURN_VOID});
        case TA_PM_RETURN_VOID:
            return threw ? ta_driver_throw(state, driver, value) : ta_driver_return(state, driver, absent);
        case TA_PM_SPECIES_CTOR:
            if (threw) return ta_driver_throw(state, driver, value);
            if (ta_tag_kind(value.bits) == TA_VOID) {
                locals[TA_PM_E] = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE);
                ta_driver_continue(driver, (uint32_t)locals[TA_PM_F].number);
                return true;
            }
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_pm_throw_type(state, driver, "object.constructor is not an object");
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_SPECIES), TA_PM_SPECIES_SYM});
        case TA_PM_SPECIES_SYM:
            if (threw) return ta_driver_throw(state, driver, value);
            if (ta_tag_kind(value.bits) == TA_VOID || ta_tag_kind(value.bits) == TA_NULL) {
                locals[TA_PM_E] = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE);
                ta_driver_continue(driver, (uint32_t)locals[TA_PM_F].number);
                return true;
            }
            if (!ta_promise_constructor(state, value))
                return ta_pm_throw_type(state, driver, "object.constructor[Symbol.species] is not a constructor");
            locals[TA_PM_E] = value;
            ta_driver_continue(driver, (uint32_t)locals[TA_PM_F].number);
            return true;
        case TA_PM_CAPABILITY_DONE: {
            if (threw) return ta_driver_throw(state, driver, value);
            ta_binary64 promise = ta_object_type(ta_tag_kind(value.bits)) ? value : locals[TA_PM_E];
            ta_binary64 record = locals[TA_PM_G];
            if (!ta_list_put(state, record, &(ta_list_entry){0, promise})) return false;
            if (!ta_callable(ta_list_at(state, record, 1)) || !ta_callable(ta_list_at(state, record, 2)))
                return ta_pm_throw_type(state, driver, "Promise resolve or reject function is not callable");
            ta_driver_continue(driver, (uint32_t)locals[TA_PM_F].number);
            return true;
        }
        case TA_PM_THEN_START:
            return ta_pm_species_start(state, driver, TA_PM_THEN_SPECIES);
        case TA_PM_THEN_SPECIES:
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_E], TA_PM_THEN_CAP});
        case TA_PM_THEN_CAP: {
            ta_binary64 record = locals[TA_PM_G];
            ta_binary64 fulfilled = ta_callable(locals[TA_PM_B]) ? locals[TA_PM_B] : absent;
            ta_binary64 rejected = ta_callable(locals[TA_PM_C]) ? locals[TA_PM_C] : absent;
            return ta_promise_then(state, &(ta_promise_reaction){locals[TA_PM_A], record, fulfilled, rejected}) &&
                ta_driver_return(state, driver, ta_list_at(state, record, 0));
        }
        case TA_PM_CATCH_START:
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_A], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN), TA_PM_CATCH_GOT});
        case TA_PM_CATCH_GOT: {
            if (threw) return ta_driver_throw(state, driver, value);
            const ta_binary64 arguments[2] = {absent, locals[TA_PM_B]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PM_A], arguments, 2, TA_PM_RETURN_VAL});
        }
        case TA_PM_FINALLY_START:
            return ta_pm_species_start(state, driver, TA_PM_FINALLY_SPECIES);
        case TA_PM_FINALLY_SPECIES: {
            ta_binary64 constructor = locals[TA_PM_E], on_finally = locals[TA_PM_B];
            if (!ta_callable(on_finally)) {
                locals[TA_PM_D] = locals[TA_PM_E] = on_finally;
            } else {
                const ta_binary64 f0[4] = {{.number = TA_PROMISE_CLOSURE_FINALLY}, constructor, on_finally, ta_pack_value(TA_BOOLEAN, 0)};
                const ta_binary64 f1[4] = {{.number = TA_PROMISE_CLOSURE_FINALLY}, constructor, on_finally, ta_pack_value(TA_BOOLEAN, 1)};
                if (!ta_promise_make_array(state, f0, 4) ||
                    !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 1})) return false;
                locals[TA_PM_D] = ta_pop_slot(state);
                if (!ta_promise_make_array(state, f1, 4) ||
                    !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 1})) return false;
                locals[TA_PM_E] = ta_pop_slot(state);
            }
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_A], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN), TA_PM_FINALLY_GOT_THEN});
        }
        case TA_PM_FINALLY_GOT_THEN:
            if (threw) return ta_driver_throw(state, driver, value);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PM_A], &locals[TA_PM_D], 2, TA_PM_RETURN_VAL});
        case TA_PM_FINALLY_CALL_START:
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_PM_B], absent, NULL, 0, TA_PM_FINALLY_CALL_RAN});
        case TA_PM_FINALLY_CALL_RAN:
            if (threw) return ta_driver_throw(state, driver, value);
            locals[TA_PM_B] = value;
            if (ta_promise_is(state, value))
                return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_CONSTRUCTOR), TA_PM_FINALLY_COERCE_CTOR});
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_FINALLY_COERCE_CAP});
        case TA_PM_FINALLY_COERCE_CTOR:
            if (threw) return ta_driver_throw(state, driver, value);
            if (value.bits == locals[TA_PM_A].bits) {
                locals[TA_PM_A] = locals[TA_PM_B];
                return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_A], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN), TA_PM_FINALLY_THUNK_THEN});
            }
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_FINALLY_COERCE_CAP});
        case TA_PM_FINALLY_COERCE_CAP:
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, locals[TA_PM_G], 1), absent, &locals[TA_PM_B], 1, TA_PM_FINALLY_COERCE_RESOLVED});
        case TA_PM_FINALLY_COERCE_RESOLVED:
            if (threw) return ta_driver_throw(state, driver, value);
            locals[TA_PM_A] = ta_list_at(state, locals[TA_PM_G], 0);
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_A], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN), TA_PM_FINALLY_THUNK_THEN});
        case TA_PM_FINALLY_THUNK_THEN: {
            if (threw) return ta_driver_throw(state, driver, value);
            const ta_binary64 thunk_data[3] = {{.number = TA_PROMISE_CLOSURE_THUNK}, locals[TA_PM_C], locals[TA_PM_D]};
            if (!ta_promise_make_array(state, thunk_data, 3) ||
                !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 0})) return false;
            ta_binary64 thunk = ta_pop_slot(state);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PM_A], &thunk, 1, TA_PM_RETURN_VAL});
        }
        case TA_PM_COERCE_START:
            if (ta_promise_is(state, locals[TA_PM_B]))
                return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_B], ta_pack_value(TA_STRING, TA_FIELD_CONSTRUCTOR), TA_PM_COERCE_CTOR});
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_COERCE_CAP});
        case TA_PM_COERCE_CTOR:
            if (threw) return ta_driver_throw(state, driver, value);
            if (value.bits == locals[TA_PM_A].bits) return ta_driver_return(state, driver, locals[TA_PM_B]);
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_COERCE_CAP});
        case TA_PM_COERCE_CAP:
            locals[TA_PM_A] = ta_list_at(state, locals[TA_PM_G], 0);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, locals[TA_PM_G], 1), absent, &locals[TA_PM_B], 1, TA_PM_RETURN_A});
        case TA_PM_REJECT_START:
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_REJECT_CAP});
        case TA_PM_REJECT_CAP:
            locals[TA_PM_A] = ta_list_at(state, locals[TA_PM_G], 0);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, locals[TA_PM_G], 2), absent, &locals[TA_PM_B], 1, TA_PM_RETURN_A});
        case TA_PM_WITH_RESOLVERS_START:
            return ta_pm_capability_start(state, driver, &(ta_pm_cap_request){locals[TA_PM_A], TA_PM_WITH_RESOLVERS_CAP});
        case TA_PM_WITH_RESOLVERS_CAP: {
            ta_binary64 record = locals[TA_PM_G];
            const ta_binary64 items[3] = {ta_list_at(state, record, 0), ta_list_at(state, record, 1), ta_list_at(state, record, 2)};
            return ta_promise_make_with_resolvers(state, items) && ta_driver_return(state, driver, ta_pop_slot(state));
        }
        case TA_PM_TRY_START: {
            const ta_binary64 arguments[3] = {locals[TA_PM_B], absent, locals[TA_PM_C]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_APPLY),
                absent, arguments, 3, TA_PM_TRY_CALLED});
        }
        case TA_PM_TRY_CALLED:
            locals[TA_PM_B] = value;
            ta_driver_continue(driver, threw ? TA_PM_REJECT_START : TA_PM_COERCE_START);
            return true;
        case TA_PM_FROM_SYNC_START: {
            ta_driver_await(driver, TA_PM_FROM_SYNC_DONE);
            const ta_binary64 operands[TA_AWAIT_OPERANDS] = {locals[TA_PM_B], absent, locals[TA_PM_C], locals[TA_PM_D]};
            return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_AWAIT, .operands = operands, .count = TA_AWAIT_OPERANDS});
        }
        case TA_PM_FROM_SYNC_DONE: /* An abrupt PromiseResolve of the value closes the iterator first (27.1.6.4 step 9). */
            if (threw && ta_object_type(ta_tag_kind(locals[TA_PM_E].bits))) {
                locals[TA_PM_B] = value;
                ta_driver_continue(driver, TA_PM_FROM_SYNC_CLOSE_START);
                return true;
            }
            if (threw && !ta_promise_conclude(state, &(ta_promise_conclusion){locals[TA_PM_A], value, true})) return false;
            return ta_driver_return(state, driver, locals[TA_PM_A]);
        /* IteratorClose(syncIteratorRecord, a throw completion) of an async-from-sync step that was not
         * done (27.1.6.4, closeOnRejection): the iterator's (local E) return, if any, is called, what it
         * gives or throws is ignored, and the promise (local A) is rejected with the error (local B). */
        case TA_PM_FROM_SYNC_CLOSE_START:
            if (!ta_ascii_value(state, ta_text("return"))) return false;
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PM_E], ta_pop_slot(state), TA_PM_FROM_SYNC_CLOSE_GOT});
        case TA_PM_FROM_SYNC_CLOSE_GOT:
            if (!threw && !ta_agen_nullish(value))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PM_E], NULL, 0, TA_PM_FROM_SYNC_CLOSED});
            return ta_promise_conclude(state, &(ta_promise_conclusion){locals[TA_PM_A], locals[TA_PM_B], true}) &&
                ta_driver_return(state, driver, locals[TA_PM_A]);
        default: /* TA_PM_FROM_SYNC_CLOSED */
            return ta_promise_conclude(state, &(ta_promise_conclusion){locals[TA_PM_A], locals[TA_PM_B], true}) &&
                ta_driver_return(state, driver, locals[TA_PM_A]);
    }
}

bool ta_promise_method_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    return ta_pm_dispatch_step(state, driver, input);
}

/* ---- TA_DRIVER_PROMISE_COMBINE: Promise.all, allSettled, any, race (27.2.4.1 to 27.2.4.5) ---- */

enum { TA_PC_C = 1, TA_PC_ITER, TA_PC_STATE, TA_PC_A, TA_PC_B, TA_PC_CAP_RECV };
/* The keyed modes keep the object in TA_PC_ITER and its own keys in TA_PCS_NEXT (they step no
 * iterator), their position in TA_PCS_CURSOR, the key being read in TA_PC_B, and the keys of the
 * entries made, in order, as the remaining count's second slot, which the element closures share. */
enum { TA_PCS_MODE, TA_PCS_RECORD, TA_PCS_RESOLVE, TA_PCS_NEXT, TA_PCS_VALUES, TA_PCS_REMAINING, TA_PCS_INDEX, TA_PCS_ERROR,
       TA_PCS_CURSOR, TA_PCS_SLOTS };
enum {
    TA_PC_START, TA_PC_CAP_DONE, TA_PC_GOT_CAP, TA_PC_GOT_RESOLVE, TA_PC_GOT_SYM_ITER,
    TA_PC_GOT_ITER, TA_PC_GOT_NEXT_METHOD, TA_PC_STEP, TA_PC_STEPPED, TA_PC_GOT_DONE,
    TA_PC_GOT_VALUE, TA_PC_RESOLVED_ITEM, TA_PC_GOT_ITEM_THEN, TA_PC_THEN_CALLED,
    TA_PC_CLOSE_GOT_RETURN, TA_PC_CLOSE_DONE, TA_PC_RESOLVED_ALL, TA_PC_GOT_KEYS, TA_PC_KEY_ENUMERABLE, TA_PC_RETURN_P
};

/* CreateKeyedPromiseCombinatorResultObject: a null-prototype object of the entries' keys and values. */
static bool ta_promise_keyed_result(ta_tinyscript_executor *state, ta_binary64 keys, ta_binary64 values)
{
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_binary64 result = ta_pack_value(TA_RECORD, ta_pop(state)), yes = ta_pack_value(TA_BOOLEAN, 1);
    if (!ta_push_slot(state, result)) return false;
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(keys));
    uint32_t count = list ? list->length : 0;
    for (uint32_t i = 0; i < count; ++i) {
        ta_key property;
        if (!ta_property_key(state, ta_list_at(state, keys, i), &property)) return false;
        ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
            .values = {[TA_DESC_VALUE] = ta_list_at(state, values, i), [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
        if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, result, property, input})) return false;
        ta_drop(state, 1);
    }
    return true;
}

/* What all, allSettled and the keyed modes settle with once every element has: the values, or
 * the keyed object. */
static bool ta_promise_combined(ta_tinyscript_executor *state, ta_binary64 keys, ta_binary64 values)
{
    if (ta_tag_kind(keys.bits) != TA_ARRAY) return ta_push_slot(state, values);
    return ta_promise_keyed_result(state, keys, values);
}

static bool ta_pc_reject_cap(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    ta_binary64 record = ta_list_at(state, driver->locals[TA_PC_STATE], TA_PCS_RECORD);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, record, 2),
        ta_pack_value(TA_VOID, 0), &error, 1, TA_PC_RETURN_P});
}

static bool ta_pc_reject_type(ta_tinyscript_executor *state, ta_frame *driver, const char *message)
{
    return ta_promise_type_error(state, message) && ta_pc_reject_cap(state, driver, ta_pop_slot(state));
}

static bool ta_pc_abrupt_close(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    if (ta_promise_keyed_mode((unsigned)ta_list_at(state, driver->locals[TA_PC_STATE], TA_PCS_MODE).number))
        return ta_pc_reject_cap(state, driver, error); /* No iterator to close. */
    if (!ta_list_put(state, driver->locals[TA_PC_STATE], &(ta_list_entry){TA_PCS_ERROR, error}) ||
        !ta_ascii_value(state, ta_text("return"))) return false;
    return ta_agen_get(state, driver, &(ta_agen_read){driver->locals[TA_PC_ITER], ta_pop_slot(state), TA_PC_CLOSE_GOT_RETURN});
}

static bool ta_pc_make_elem(ta_tinyscript_executor *state, const ta_binary64 items[7], bool rejected)
{
    if (!ta_promise_make_array(state, items, 7)) return false;
    uint32_t native = rejected ? TA_NATIVE_PROMISE_REJECT_FUNCTION : TA_NATIVE_PROMISE_RESOLVE_FUNCTION;
    return ta_make_promise_closure(state, &(ta_promise_closure){native, ta_pop_slot(state), 1});
}

static bool ta_pc_call_item_then(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 then_fn)
{
    ta_binary64 state_list = driver->locals[TA_PC_STATE];
    unsigned mode = (unsigned)ta_list_at(state, state_list, TA_PCS_MODE).number;
    ta_binary64 record = ta_list_at(state, state_list, TA_PCS_RECORD);
    ta_binary64 next_promise = driver->locals[TA_PC_A];
    if (mode == TA_PROMISE_RACE_MODE) {
        const ta_binary64 arguments[2] = {ta_list_at(state, record, 1), ta_list_at(state, record, 2)};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){then_fn, next_promise, arguments, 2, TA_PC_THEN_CALLED});
    }
    ta_binary64 values = ta_list_at(state, state_list, TA_PCS_VALUES);
    ta_binary64 remaining = ta_list_at(state, state_list, TA_PCS_REMAINING);
    double index = ta_list_at(state, state_list, TA_PCS_INDEX).number;
    double left = ta_list_at(state, remaining, 0).number + 1;
    if (!ta_list_put(state, remaining, &(ta_list_entry){0, {.number = left}}) ||
        !ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_INDEX, {.number = index + 1}})) return false;
    const ta_binary64 false_flag[1] = {ta_pack_value(TA_BOOLEAN, 0)};
    if (!ta_promise_make_array(state, false_flag, 1)) return false;
    ta_binary64 called = ta_pop_slot(state);
    const ta_binary64 elem[7] = {{.number = TA_PROMISE_CLOSURE_ALL_ELEM}, {.number = mode}, record, values, remaining, {.number = index}, called};
    ta_binary64 on_fulfilled = ta_list_at(state, record, 1), on_rejected = ta_list_at(state, record, 2);
    if (mode != TA_PROMISE_ANY_MODE) {
        if (!ta_pc_make_elem(state, elem, false)) return false;
        on_fulfilled = ta_pop_slot(state);
    }
    if (mode == TA_PROMISE_ANY_MODE || ta_promise_settled_mode(mode)) {
        if (!ta_pc_make_elem(state, elem, true)) return false;
        on_rejected = ta_pop_slot(state);
    }
    const ta_binary64 arguments[2] = {on_fulfilled, on_rejected};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){then_fn, next_promise, arguments, 2, TA_PC_THEN_CALLED});
}

/* The elements are all taken: race's promise returns; the others drop the initial count and,
 * when every element has already settled, settle with what they combine. */
static bool ta_pc_finish(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 state_list = driver->locals[TA_PC_STATE], absent = ta_pack_value(TA_VOID, 0);
    unsigned mode = (unsigned)ta_list_at(state, state_list, TA_PCS_MODE).number;
    ta_binary64 record = ta_list_at(state, state_list, TA_PCS_RECORD);
    if (mode == TA_PROMISE_RACE_MODE) return ta_driver_return(state, driver, ta_list_at(state, record, 0));
    ta_binary64 remaining = ta_list_at(state, state_list, TA_PCS_REMAINING);
    double left = ta_list_at(state, remaining, 0).number - 1;
    if (!ta_list_put(state, remaining, &(ta_list_entry){0, {.number = left}})) return false;
    if (left != 0) return ta_driver_return(state, driver, ta_list_at(state, record, 0));
    ta_binary64 values = ta_list_at(state, state_list, TA_PCS_VALUES);
    if (mode == TA_PROMISE_ANY_MODE) {
        if (!ta_promise_make_aggregate_error(state, values)) return false;
        ta_binary64 error = ta_pop_slot(state);
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, record, 2), absent, &error, 1, TA_PC_RETURN_P});
    }
    if (!ta_promise_combined(state, ta_list_at(state, remaining, 1), values)) return false;
    ta_binary64 result = ta_pop_slot(state);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, record, 1), absent, &result, 1, TA_PC_RESOLVED_ALL});
}

bool ta_promise_combine_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    ta_binary64 state_list = locals[TA_PC_STATE], absent = ta_pack_value(TA_VOID, 0);
    bool threw = input->how == TA_DRIVER_INPUT_THREW;
    ta_binary64 value = input->value;
    switch (input->step) {
        case TA_PC_START: {
            ta_binary64 constructor = locals[TA_PC_C];
            if (constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits) {
                if (!ta_promise_default_capability(state) ||
                    !ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_RECORD, ta_pop_slot(state)})) return false;
                ta_driver_continue(driver, TA_PC_GOT_CAP);
                return true;
            }
            if (!ta_promise_constructor(state, constructor))
                return ta_pm_throw_type(state, driver, "Promise capability requires a constructor");
            const ta_binary64 empty[3] = {absent, absent, absent};
            if (!ta_promise_make_array(state, empty, 3)) return false;
            ta_binary64 record = ta_pop_slot(state);
            if (!ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_RECORD, record})) return false;
            const ta_binary64 pair[2] = {{.number = TA_PROMISE_CLOSURE_CAP_EXEC}, record};
            if (!ta_promise_make_array(state, pair, 2) ||
                !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 2})) return false;
            ta_binary64 executor = ta_pop_slot(state);
            if (!ta_construct_receiver(state, constructor, constructor)) return false;
            ta_binary64 receiver = locals[TA_PC_CAP_RECV] = ta_pop_slot(state);
            return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, receiver, &executor, 1, TA_PC_CAP_DONE});
        }
        case TA_PC_CAP_DONE: {
            if (threw) return ta_driver_throw(state, driver, value);
            ta_binary64 record = ta_list_at(state, state_list, TA_PCS_RECORD);
            ta_binary64 promise = ta_object_type(ta_tag_kind(value.bits)) ? value : locals[TA_PC_CAP_RECV];
            if (!ta_list_put(state, record, &(ta_list_entry){0, promise})) return false;
            if (!ta_callable(ta_list_at(state, record, 1)) || !ta_callable(ta_list_at(state, record, 2)))
                return ta_pm_throw_type(state, driver, "Promise resolve or reject function is not callable");
            ta_driver_continue(driver, TA_PC_GOT_CAP);
            return true;
        }
        case TA_PC_GOT_CAP:
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PC_C], ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_RESOLVE), TA_PC_GOT_RESOLVE});
        case TA_PC_GOT_RESOLVE:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_callable(value)) return ta_pc_reject_type(state, driver, "Promise resolve is not a function");
            if (!ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_RESOLVE, value})) return false;
            if (ta_promise_keyed_mode((unsigned)ta_list_at(state, state_list, TA_PCS_MODE).number)) {
                /* PerformPromiseAllKeyed: the object's [[OwnPropertyKeys]], as Reflect.ownKeys. */
                ta_binary64 object = locals[TA_PC_ITER];
                if (!ta_object_type(ta_tag_kind(object.bits))) return ta_pc_reject_type(state, driver, "The argument is not an object");
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS), absent,
                    &object, 1, TA_PC_GOT_KEYS});
            }
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PC_ITER], ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR), TA_PC_GOT_SYM_ITER});
        case TA_PC_GOT_KEYS:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_NEXT, value}) ||
                !ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_CURSOR, {.number = 0}})) return false;
            ta_driver_continue(driver, TA_PC_STEP);
            return true;
        case TA_PC_KEY_ENUMERABLE:
            /* [[GetOwnProperty]] as propertyIsEnumerable: an absent or non-enumerable key is passed over. */
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (value.bits != ta_pack_value(TA_BOOLEAN, 1).bits) {
                ta_driver_continue(driver, TA_PC_STEP);
                return true;
            }
            return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PC_ITER], locals[TA_PC_B], TA_PC_GOT_VALUE});
        case TA_PC_GOT_SYM_ITER:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_callable(value)) return ta_pc_reject_type(state, driver, "Value is not iterable");
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PC_ITER], NULL, 0, TA_PC_GOT_ITER});
        case TA_PC_GOT_ITER:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_pc_reject_type(state, driver, "Iterator must be an object");
            locals[TA_PC_ITER] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_NEXT), TA_PC_GOT_NEXT_METHOD});
        case TA_PC_GOT_NEXT_METHOD:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_NEXT, value})) return false;
            ta_driver_continue(driver, TA_PC_STEP);
            return true;
        case TA_PC_STEP:
            if (ta_promise_keyed_mode((unsigned)ta_list_at(state, state_list, TA_PCS_MODE).number)) {
                ta_binary64 keys = ta_list_at(state, state_list, TA_PCS_NEXT);
                const ta_array *list = ta_tag_kind(keys.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(keys)) : NULL;
                double cursor = ta_list_at(state, state_list, TA_PCS_CURSOR).number;
                if (!list || cursor >= list->length) return ta_pc_finish(state, driver);
                ta_binary64 key = locals[TA_PC_B] = ta_list_at(state, keys, (uint32_t)cursor);
                if (!ta_list_put(state, state_list, &(ta_list_entry){TA_PCS_CURSOR, {.number = cursor + 1}})) return false;
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_PROPERTYISENUMERABLE),
                    locals[TA_PC_ITER], &key, 1, TA_PC_KEY_ENUMERABLE});
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, state_list, TA_PCS_NEXT), locals[TA_PC_ITER], NULL, 0, TA_PC_STEPPED});
        case TA_PC_STEPPED:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            if (!ta_object_type(ta_tag_kind(value.bits))) return ta_pc_reject_type(state, driver, "Iterator result must be an object");
            locals[TA_PC_A] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_FIELD_DONE), TA_PC_GOT_DONE});
        case TA_PC_GOT_DONE: {
            if (threw) return ta_pc_reject_cap(state, driver, value);
            bool done;
            if (!ta_agen_truth(state, value, &done)) return false;
            if (!done) return ta_agen_get(state, driver, &(ta_agen_read){locals[TA_PC_A], ta_pack_value(TA_STRING, TA_FIELD_VALUE), TA_PC_GOT_VALUE});
            return ta_pc_finish(state, driver);
        }
        case TA_PC_GOT_VALUE: {
            if (threw) return ta_pc_reject_cap(state, driver, value);
            unsigned mode = (unsigned)ta_list_at(state, state_list, TA_PCS_MODE).number;
            if (mode != TA_PROMISE_RACE_MODE) {
                ta_binary64 values = ta_list_at(state, state_list, TA_PCS_VALUES);
                if (!ta_promise_dense_push(state, (uint32_t)ta_unpack_scalar(values), absent)) return false;
            }
            if (ta_promise_keyed_mode(mode)) {
                ta_binary64 keys = ta_list_at(state, ta_list_at(state, state_list, TA_PCS_REMAINING), 1);
                if (!ta_promise_dense_push(state, (uint32_t)ta_unpack_scalar(keys), locals[TA_PC_B])) return false;
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_list_at(state, state_list, TA_PCS_RESOLVE), locals[TA_PC_C], &value, 1, TA_PC_RESOLVED_ITEM});
        }
        case TA_PC_RESOLVED_ITEM:
            if (threw) return ta_pc_abrupt_close(state, driver, value);
            locals[TA_PC_A] = value;
            return ta_agen_get(state, driver, &(ta_agen_read){value, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROMISE_THEN), TA_PC_GOT_ITEM_THEN});
        case TA_PC_GOT_ITEM_THEN:
            if (threw) return ta_pc_abrupt_close(state, driver, value);
            return ta_pc_call_item_then(state, driver, value);
        case TA_PC_THEN_CALLED:
            if (threw) return ta_pc_abrupt_close(state, driver, value);
            ta_driver_continue(driver, TA_PC_STEP);
            return true;
        case TA_PC_CLOSE_GOT_RETURN:
            if (!threw && !ta_agen_nullish(value))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_PC_ITER], NULL, 0, TA_PC_CLOSE_DONE});
            return ta_pc_reject_cap(state, driver, ta_list_at(state, state_list, TA_PCS_ERROR));
        case TA_PC_CLOSE_DONE:
            return ta_pc_reject_cap(state, driver, ta_list_at(state, state_list, TA_PCS_ERROR));
        case TA_PC_RESOLVED_ALL:
            if (threw) return ta_pc_reject_cap(state, driver, value);
            return ta_driver_return(state, driver, ta_list_at(state, ta_list_at(state, state_list, TA_PCS_RECORD), 0));
        default: /* TA_PC_RETURN_P */
            if (threw) return ta_driver_throw(state, driver, value);
            return ta_driver_return(state, driver, ta_list_at(state, ta_list_at(state, state_list, TA_PCS_RECORD), 0));
    }
}

/* Internal promise helper closures (GetCapabilitiesExecutor, all/allSettled/any elements, finally
 * wrappers, value/throw thunks, and async-from-sync handlers). */
static bool ta_promise_closure_call(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 data = call->receiver, absent = ta_pack_value(TA_VOID, 0);
    ta_binary64 arg0 = call->arguments.count ? call->arguments.values[0] : absent;
    ta_binary64 arg1 = call->arguments.count > 1 ? call->arguments.values[1] : absent;
    state->hot.value_count = call->base;
    unsigned kind = (unsigned)ta_list_at(state, data, 0).number;
    switch (kind) {
        case TA_PROMISE_CLOSURE_CAP_EXEC: {
            ta_binary64 record = ta_list_at(state, data, 1);
            if (ta_tag_kind(ta_list_at(state, record, 1).bits) != TA_VOID || ta_tag_kind(ta_list_at(state, record, 2).bits) != TA_VOID)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise executor already called");
            if (!ta_list_put(state, record, &(ta_list_entry){1, arg0}) ||
                !ta_list_put(state, record, &(ta_list_entry){2, arg1})) return false;
            return ta_push_slot(state, absent) && (!call->truth_result || ta_boolean_result(state));
        }
        case TA_PROMISE_CLOSURE_ALL_ELEM: {
            ta_binary64 called = ta_list_at(state, data, 6);
            if (ta_list_at(state, called, 0).bits == ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_push_slot(state, absent) && (!call->truth_result || ta_boolean_result(state));
            if (!ta_list_put(state, called, &(ta_list_entry){0, ta_pack_value(TA_BOOLEAN, 1)})) return false;
            unsigned mode = (unsigned)ta_list_at(state, data, 1).number;
            ta_binary64 record = ta_list_at(state, data, 2), values = ta_list_at(state, data, 3);
            ta_binary64 remaining = ta_list_at(state, data, 4);
            uint32_t index = (uint32_t)ta_list_at(state, data, 5).number;
            bool rejected = call->id == TA_NATIVE_PROMISE_REJECT_FUNCTION;
            ta_binary64 entry = arg0;
            if (ta_promise_settled_mode(mode)) {
                if (!ta_promise_make_settled_entry(state, arg0, rejected)) return false;
                entry = ta_pop_slot(state);
            }
            if (!ta_list_put(state, values, &(ta_list_entry){index, entry})) return false;
            double left = ta_list_at(state, remaining, 0).number - 1;
            if (!ta_list_put(state, remaining, &(ta_list_entry){0, {.number = left}})) return false;
            if (left != 0) return ta_push_slot(state, absent) && (!call->truth_result || ta_boolean_result(state));
            ta_binary64 settle = ta_list_at(state, record, mode == TA_PROMISE_ANY_MODE ? 2 : 1);
            ta_binary64 payload;
            if (mode == TA_PROMISE_ANY_MODE ? !ta_promise_make_aggregate_error(state, values) :
                    !ta_promise_combined(state, ta_list_at(state, remaining, 1), values)) return false;
            payload = ta_pop_slot(state);
            const ta_binary64 operands[2] = {settle, payload};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_CALL_VOID_START);
        }
        case TA_PROMISE_CLOSURE_FINALLY: {
            const ta_binary64 operands[4] = {ta_list_at(state, data, 1), ta_list_at(state, data, 2), arg0, ta_list_at(state, data, 3)};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 4,
                .truth_result = call->truth_result}, TA_PM_FINALLY_CALL_START);
        }
        case TA_PROMISE_CLOSURE_THUNK: {
            ta_binary64 value = ta_list_at(state, data, 1);
            if (ta_list_at(state, data, 2).bits == ta_pack_value(TA_BOOLEAN, 1).bits) return ta_throw_value(state, value);
            return ta_push_slot(state, value) && (!call->truth_result || ta_boolean_result(state));
        }
        case TA_PROMISE_CLOSURE_FROM_SYNC: {
            /* [kind, promise, true when done or else the sync iterator, whether it rejects] */
            ta_binary64 promise = ta_list_at(state, data, 1), carried = ta_list_at(state, data, 2);
            if (ta_list_at(state, data, 3).bits == ta_pack_value(TA_BOOLEAN, 1).bits) {
                if (ta_object_type(ta_tag_kind(carried.bits))) { /* Not done: the iterator is closed first (closeOnRejection). */
                    const ta_binary64 operands[5] = {promise, arg0, absent, absent, carried};
                    return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 5,
                        .truth_result = call->truth_result}, TA_PM_FROM_SYNC_CLOSE_START);
                }
                return ta_promise_conclude(state, &(ta_promise_conclusion){promise, arg0, true}) &&
                    ta_push_slot(state, absent) && (!call->truth_result || ta_boolean_result(state));
            }
            bool done = carried.bits == ta_pack_value(TA_BOOLEAN, 1).bits;
            if (!ta_iteration_result(state, arg0, done)) return false;
            ta_binary64 item = ta_pack_value(TA_RECORD, ta_pop(state));
            bool deferred = false;
            if (!ta_promise_resolve_now(state, &(ta_promise_conclusion){promise, item, false}, &deferred)) return false;
            if (deferred) {
                const ta_binary64 operands[2] = {promise, item};
                return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_RESOLVE, .operands = operands, .count = 2,
                    .truth_result = call->truth_result});
            }
            return ta_push_slot(state, absent) && (!call->truth_result || ta_boolean_result(state));
        }
        case TA_PROMISE_CLOSURE_RESUME: { /* [kind, driver kind, step, operands...]: the driver again, the settled value last. */
            ta_binary64 operands[TA_DRIVER_SLOTS - 1];
            for (unsigned i = 0; i < TA_DRIVER_SLOTS - 2; ++i) operands[i] = ta_list_at(state, data, 3 + i);
            operands[TA_DRIVER_SLOTS - 2] = arg0;
            uint32_t step = (uint32_t)ta_list_at(state, data, 2).number;
            if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = (uint8_t)ta_list_at(state, data, 1).number, .operands = operands,
                    .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
            ta_driver_continue(ta_frame_top(state), step);
            return true;
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_promise_make(ta_tinyscript_executor *state)
{
    return ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE));
}

bool ta_promise_await_driver(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_await_spec *spec)
{
    ta_binary64 handlers[2];
    const uint32_t steps[2] = {spec->fulfilled, spec->rejected};
    enum { TA_RESUME_FIELDS = 3 + TA_DRIVER_SLOTS - 2 };
    for (unsigned i = 0; i < 2; ++i) {
        ta_binary64 items[TA_RESUME_FIELDS] = {{.number = TA_PROMISE_CLOSURE_RESUME}, {.number = spec->kind}, {.number = steps[i]}};
        for (unsigned k = 0; k < TA_DRIVER_SLOTS - 2; ++k) items[3 + k] = spec->operands[k];
        if (!ta_promise_make_array(state, items, TA_RESUME_FIELDS) ||
            !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 1})) return false;
        handlers[i] = ta_pop_slot(state);
    }
    ta_await_request request = {spec->value, ta_pack_value(TA_VOID, 0), handlers[0], handlers[1], spec->step, false};
    if (!ta_promise_await_from(state, driver, &request)) return false;
    *spec->waiting = !request.done;
    return true;
}

/* Fast path for Promise.race([p1, p2, ...]) and Promise.all([p1, p2, ...]) on dense arrays of
 * default %Promise% instances with untouched Promise.resolve, Array[@@iterator] and Promise.prototype.then. */
static bool ta_promise_combine_fast(ta_tinyscript_executor *state, const ta_promise_native_call *call, bool *handled)
{
    *handled = false;
    if (call->id != TA_NATIVE_PROMISE_RACE && call->id != TA_NATIVE_PROMISE_ALL) return true;
    if (call->receiver.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits || !ta_promise_default_resolve(state)) return true;
    ta_binary64 iterable = call->arguments.count ? call->arguments.values[0] : ta_pack_value(TA_VOID, 0);
    if (!ta_promise_default_array_iter(state, iterable)) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(iterable));
    uint32_t length = array->length;
    ta_key ctor_key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    for (uint32_t i = 0; i < length; ++i) {
        ta_binary64 element = {.bits = array->elements.values[i]};
        ta_binary64 constructor;
        if (!ta_promise_is(state, element) || !ta_promise_plain_read(state, (ta_key_query){element, &ctor_key}, &constructor) ||
            constructor.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE).bits || !ta_promise_default_then(state, element) ||
            !ta_promise_default_species(state, element)) return true;
    }
    state->hot.value_count = call->base;
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    if (call->id == TA_NATIVE_PROMISE_RACE) {
        if (!ta_promise_resolving(state, promise)) return false;
        ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
        for (uint32_t i = 0; i < length; ++i) {
            ta_binary64 element = {.bits = ta_array_at(state, ta_unpack_scalar(iterable))->elements.values[i]};
            if (!ta_promise_then(state, &(ta_promise_reaction){element, ta_pack_value(TA_VOID, 0), resolve, reject})) return false;
        }
    } else if (length == 0) {
        if (!ta_promise_make_array(state, NULL, 0)) return false;
        ta_binary64 empty_array = ta_pop_slot(state);
        bool deferred = false;
        if (!ta_promise_resolve_now(state, &(ta_promise_conclusion){promise, empty_array, false}, &deferred)) return false;
        if (deferred) {
            *handled = true;
            const ta_binary64 operands[2] = {promise, empty_array};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_RESOLVE_RETURN_START);
        }
    } else {
        if (!ta_promise_resolving(state, promise)) return false;
        ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
        const ta_binary64 cap[3] = {promise, resolve, reject};
        if (!ta_promise_make_array(state, cap, 3)) return false;
        ta_binary64 record = ta_pop_slot(state);
        if (!ta_promise_make_array(state, NULL, length)) return false;
        ta_binary64 values = ta_pop_slot(state);
        const ta_binary64 rem_init[1] = {{.number = (double)length}};
        if (!ta_promise_make_array(state, rem_init, 1)) return false;
        ta_binary64 remaining = ta_pop_slot(state);
        for (uint32_t i = 0; i < length; ++i) {
            const ta_binary64 false_flag[1] = {ta_pack_value(TA_BOOLEAN, 0)};
            if (!ta_promise_make_array(state, false_flag, 1)) return false;
            const ta_binary64 elem[7] = {{.number = TA_PROMISE_CLOSURE_ALL_ELEM}, {.number = TA_PROMISE_ALL_MODE},
                record, values, remaining, {.number = i}, ta_pop_slot(state)};
            if (!ta_pc_make_elem(state, elem, false)) return false;
            ta_binary64 on_fulfilled = ta_pop_slot(state);
            ta_binary64 element = {.bits = ta_array_at(state, ta_unpack_scalar(iterable))->elements.values[i]};
            if (!ta_promise_then(state, &(ta_promise_reaction){element, ta_pack_value(TA_VOID, 0), on_fulfilled, reject})) return false;
        }
    }
    *handled = true;
    return ta_push_slot(state, promise) && (!call->truth_result || ta_boolean_result(state));
}

static bool ta_promise_return_fast(ta_tinyscript_executor *state, const ta_promise_native_call *call, ta_binary64 value)
{
    return ta_push_slot(state, value) && (!call->truth_result || ta_boolean_result(state));
}

static bool ta_promise_dispatch(ta_tinyscript_executor *state, const ta_promise_native_call *call)
{
    ta_binary64 receiver = call->receiver, absent = ta_pack_value(TA_VOID, 0);
    ta_binary64 arg0 = call->arguments.count ? call->arguments.values[0] : absent;
    ta_binary64 arg1 = call->arguments.count > 1 ? call->arguments.values[1] : absent;
    ta_binary64 intrinsic = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE);
    switch (call->id) {
        case TA_NATIVE_GLOBAL_PROMISE: {
            state->hot.value_count = call->base;
            if (!ta_callable(arg0)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise resolver is not a function");
            bool guest;
            if (!ta_promise_guest_prototype(state, receiver, &guest)) return false;
            if (guest) { /* OrdinaryCreateFromConstructor's Get on the driver, then the rest (27.2.3.1). */
                const ta_binary64 operands[4] = {receiver, arg0, absent, absent};
                return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 4,
                    .truth_result = call->truth_result}, TA_PM_CONSTRUCT_PROTOTYPE);
            }
            if (!ta_promise_new(state, receiver)) return false;
            ta_binary64 promise = ta_pop_slot(state);
            if (!ta_promise_resolving(state, promise)) return false;
            ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
            const ta_binary64 operands[4] = {promise, arg0, resolve, reject};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 4,
                .truth_result = call->truth_result}, TA_PM_CONSTRUCT_START);
        }
        case TA_NATIVE_PROMISE_THEN: {
            state->hot.value_count = call->base;
            if (!ta_promise_is(state, receiver))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise.prototype.then called on an incompatible receiver");
            if (ta_promise_default_species(state, receiver)) {
                if (!ta_promise_new(state, intrinsic)) return false;
                ta_binary64 promise = ta_pop_slot(state);
                ta_binary64 fulfilled = ta_callable(arg0) ? arg0 : absent;
                ta_binary64 rejected = ta_callable(arg1) ? arg1 : absent;
                return ta_promise_then(state, &(ta_promise_reaction){receiver, promise, fulfilled, rejected}) &&
                    ta_promise_return_fast(state, call, promise);
            }
            const ta_binary64 operands[3] = {receiver, arg0, arg1};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 3,
                .truth_result = call->truth_result}, TA_PM_THEN_START);
        }
        case TA_NATIVE_PROMISE_CATCH: {
            state->hot.value_count = call->base;
            if (ta_promise_is(state, receiver) && ta_promise_default_then(state, receiver) && ta_promise_default_species(state, receiver)) {
                if (!ta_promise_new(state, intrinsic)) return false;
                ta_binary64 promise = ta_pop_slot(state);
                ta_binary64 rejected = ta_callable(arg0) ? arg0 : absent;
                return ta_promise_then(state, &(ta_promise_reaction){receiver, promise, absent, rejected}) &&
                    ta_promise_return_fast(state, call, promise);
            }
            const ta_binary64 operands[2] = {receiver, arg0};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_CATCH_START);
        }
        case TA_NATIVE_PROMISE_FINALLY: {
            state->hot.value_count = call->base;
            if (!ta_object_type(ta_tag_kind(receiver.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise method called on a non-object");
            const ta_binary64 operands[2] = {receiver, arg0};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_FINALLY_START);
        }
        case TA_NATIVE_PROMISE_RESOLVE: {
            state->hot.value_count = call->base;
            if (!ta_object_type(ta_tag_kind(receiver.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise method called on a non-object");
            if (receiver.bits == intrinsic.bits) {
                if (ta_promise_is(state, arg0)) {
                    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
                    ta_binary64 constructor;
                    if (!ta_promise_plain_read(state, (ta_key_query){arg0, &key}, &constructor)) {
                        const ta_binary64 operands[2] = {receiver, arg0};
                        return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                            .truth_result = call->truth_result}, TA_PM_COERCE_START);
                    }
                    if (constructor.bits == intrinsic.bits) return ta_promise_return_fast(state, call, arg0);
                }
                if (!ta_promise_new(state, intrinsic)) return false;
                ta_binary64 promise = ta_pop_slot(state);
                bool deferred = false;
                if (!ta_promise_resolve_now(state, &(ta_promise_conclusion){promise, arg0, false}, &deferred)) return false;
                if (!deferred) return ta_promise_return_fast(state, call, promise);
                const ta_binary64 operands[2] = {promise, arg0};
                return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                    .truth_result = call->truth_result}, TA_PM_RESOLVE_RETURN_START);
            }
            const ta_binary64 operands[2] = {receiver, arg0};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_COERCE_START);
        }
        case TA_NATIVE_PROMISE_REJECT: {
            state->hot.value_count = call->base;
            if (receiver.bits == intrinsic.bits) {
                if (!ta_promise_new(state, intrinsic)) return false;
                ta_binary64 promise = ta_pop_slot(state);
                return ta_promise_conclude(state, &(ta_promise_conclusion){promise, arg0, true}) &&
                    ta_promise_return_fast(state, call, promise);
            }
            const ta_binary64 operands[2] = {receiver, arg0};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 2,
                .truth_result = call->truth_result}, TA_PM_REJECT_START);
        }
        case TA_NATIVE_PROMISE_WITH_RESOLVERS: {
            state->hot.value_count = call->base;
            if (receiver.bits == intrinsic.bits) {
                if (!ta_promise_new(state, intrinsic)) return false;
                ta_binary64 promise = ta_pop_slot(state);
                if (!ta_promise_resolving(state, promise)) return false;
                ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
                const ta_binary64 items[3] = {promise, resolve, reject};
                return ta_promise_make_with_resolvers(state, items) && ta_promise_return_fast(state, call, ta_pop_slot(state));
            }
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = &receiver, .count = 1,
                .truth_result = call->truth_result}, TA_PM_WITH_RESOLVERS_START);
        }
        case TA_NATIVE_PROMISE_TRY: {
            ta_native_arguments rest = {call->arguments.count > 1 ? call->arguments.values + 1 : NULL,
                call->arguments.count > 1 ? call->arguments.count - 1 : 0};
            if (!ta_array_from_arguments(state, rest, false)) return false;
            ta_binary64 rest_array = ta_pop_slot(state);
            state->hot.value_count = call->base;
            if (!ta_object_type(ta_tag_kind(receiver.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Promise method called on a non-object");
            const ta_binary64 operands[3] = {receiver, arg0, rest_array};
            return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 3,
                .truth_result = call->truth_result}, TA_PM_TRY_START);
        }
        default: { /* ALL, ALL_SETTLED, ANY, RACE */
            bool handled = false;
            if (!ta_promise_combine_fast(state, call, &handled)) return false;
            if (handled) return true;
            state->hot.value_count = call->base;
            unsigned mode = call->id == TA_NATIVE_PROMISE_ALL ? TA_PROMISE_ALL_MODE :
                call->id == TA_NATIVE_PROMISE_ALL_SETTLED ? TA_PROMISE_ALL_SETTLED_MODE :
                call->id == TA_NATIVE_PROMISE_ALL_KEYED ? TA_PROMISE_ALL_KEYED_MODE :
                call->id == TA_NATIVE_PROMISE_ALL_SETTLED_KEYED ? TA_PROMISE_ALL_SETTLED_KEYED_MODE :
                call->id == TA_NATIVE_PROMISE_ANY ? TA_PROMISE_ANY_MODE : TA_PROMISE_RACE_MODE;
            ta_binary64 values = absent, remaining = absent;
            if (mode != TA_PROMISE_RACE_MODE) {
                if (!ta_promise_make_array(state, NULL, 0)) return false;
                values = ta_pop_slot(state);
                ta_binary64 keys = absent;
                if (ta_promise_keyed_mode(mode)) {
                    if (!ta_promise_make_array(state, NULL, 0)) return false;
                    keys = ta_pop_slot(state);
                }
                const ta_binary64 count[2] = {{.number = 1}, keys};
                if (!ta_promise_make_array(state, count, 2)) return false;
                remaining = ta_pop_slot(state);
            }
            const ta_binary64 fields[TA_PCS_SLOTS] = {{.number = mode}, absent, absent, absent, values, remaining, {.number = 0}, absent, {.number = 0}};
            if (!ta_promise_make_array(state, fields, TA_PCS_SLOTS)) return false;
            const ta_binary64 operands[3] = {receiver, arg0, ta_pop_slot(state)};
            return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE_COMBINE, .operands = operands, .count = 3,
                .truth_result = call->truth_result});
        }
    }
}

/* AsyncFromSyncIteratorContinuation (27.1.6.4): awaits value, wraps into {value, done} and resolves p.
 * carried is true when the result was done, else the sync iterator, which a rejection of the value or
 * an abrupt PromiseResolve of it closes first (closeOnRejection, for next and throw). */
static bool ta_promise_from_sync(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 carried)
{
    if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
    ta_binary64 promise = ta_pop_slot(state);
    const ta_binary64 f0[4] = {{.number = TA_PROMISE_CLOSURE_FROM_SYNC}, promise, carried, ta_pack_value(TA_BOOLEAN, 0)};
    const ta_binary64 f1[4] = {{.number = TA_PROMISE_CLOSURE_FROM_SYNC}, promise, carried, ta_pack_value(TA_BOOLEAN, 1)};
    if (!ta_promise_make_array(state, f0, 4) ||
        !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 1})) return false;
    ta_binary64 on_fulfilled = ta_pop_slot(state);
    if (!ta_promise_make_array(state, f1, 4) ||
        !ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, ta_pop_slot(state), 1})) return false;
    ta_binary64 on_rejected = ta_pop_slot(state);
    ta_await_request request = {value, ta_pack_value(TA_VOID, 0), on_fulfilled, on_rejected, 0, false};
    if (!ta_promise_await_now(state, &request)) return false;
    if (request.done) return ta_push_slot(state, promise);
    const ta_binary64 operands[5] = {promise, value, on_fulfilled, on_rejected, carried};
    return ta_pm_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_PROMISE, .operands = operands, .count = 5}, TA_PM_FROM_SYNC_START);
}

/* The module body's promise once the start has run every job (d-tla-settle): fulfilled, the start
 * goes on; rejected, it throws the reason. Still pending with async requests in flight (a timer), a
 * job loop waits for their replies: each time it has run every job, the run stops with WAITING, and
 * the next run, after the host's replies, takes the jobs they queued. Still pending with none in
 * flight, nothing is left that could settle it. driver is that job loop, or NULL before it starts. */
static bool ta_promise_settled(ta_tinyscript_executor *state, ta_binary64 body, ta_frame *driver)
{
    const ta_promise_record *promise = ta_promise_at(state, body);
    if (!promise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (promise->state == 0 && state->pending_requests) {
        if (driver) {
            ta_driver_continue(driver, TA_JOBS_TAKE);
            return ta_runtime_error(state, TA_TINYSCRIPT_WAITING);
        }
        const ta_binary64 absent = ta_pack_value(TA_VOID, 0), operands[TA_JOBS_BODY] = {absent, absent, absent, body};
        return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JOBS, .operands = operands, .count = TA_JOBS_BODY});
    }
    if (promise->state == 1)
        return driver ? ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0)) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_binary64 thrown = promise->result;
    if (promise->state != 2) {
        if (!ta_ascii_value(state, ta_text("top-level await did not settle"))) return false;
        ta_binary64 message = ta_pop_slot(state);
        if (!ta_push(state, TA_ERROR_ERROR) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
            !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
        thrown = ta_pack_value(TA_RECORD, ta_pop(state));
    }
    return driver ? ta_driver_throw(state, driver, thrown) : ta_throw_value(state, thrown);
}

/* promise_operation(operation, a, b): module-end job drain, top-level await settle, and for-await sync step. */
bool ta_promise_operation(ta_tinyscript_executor *state)
{
    ta_binary64 second = ta_pop_slot(state), first = ta_pop_slot(state), operation = ta_pop_slot(state);
    switch ((unsigned)operation.number) {
        case TA_PROMISE_RUN_JOBS_OP: return ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JOBS});
        case TA_PROMISE_SETTLED: return ta_promise_settled(state, first, NULL);
        case TA_PROMISE_FROM_SYNC: return ta_promise_from_sync(state, first, second);
        case TA_PROMISE_WITH_RESOLVERS_OP: {
            if (!ta_promise_new(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_PROMISE))) return false;
            ta_binary64 promise = ta_pop_slot(state);
            if (!ta_promise_resolving(state, promise)) return false;
            ta_binary64 reject = ta_pop_slot(state), resolve = ta_pop_slot(state);
            const ta_binary64 items[3] = {promise, resolve, reject};
            return ta_promise_make_with_resolvers(state, items);
        }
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
    static const unsigned keyed[] = {TA_NATIVE_PROMISE_ALL_KEYED, TA_NATIVE_PROMISE_ALL_SETTLED_KEYED};
    for (unsigned id = TA_NATIVE_PROMISE_RESOLVE; id <= TA_NATIVE_PROMISE_TRY; ++id)
        if (!ta_hidden_field(state, constructor, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    for (unsigned i = 0; i < sizeof keyed / sizeof keyed[0]; ++i)
        if (!ta_hidden_field(state, constructor, (ta_property_entry){.key = ta_native_key(keyed[i]), .value = ta_pack_value(TA_NATIVE, keyed[i])})) return false;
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
    state->module = state->program; /* A driver of code compiled at run time ran it. */
    ta_guest_realm_home(state); /* And maybe in another guest realm (p4-realms). */
}

/* The privileged intrinsics of the block 512 to 575, the leaves of the Promise, ShadowRealm and Web
 * platform built-ins in bytecode (builtins/promise.ts, shadow-realm.ts and web.ts), each named in the
 * specification's wasm-intrinsics. */
bool ta_promises_web_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic >= TA_INTRINSIC_SR_EVAL && intrinsic <= TA_INTRINSIC_SR_HAS_EXPORT) return ta_shadow_realm_intrinsic(state, intrinsic);
    switch (intrinsic) {
    case TA_INTRINSIC_PROM_STATIC: { /* prom_static(path): the static built-in function at path, as "Reflect.apply". */
        ta_string_view path;
        ta_binary64 name = ta_pop_slot(state);
        if (ta_tag_kind(name.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(name), &path)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i)
            if (ta_equals_ascii(path.units, ta_text(ta_static_functions[i].path)))
                return ta_push_slot(state, ta_pack_value(TA_NATIVE, ta_static_functions[i].id));
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
