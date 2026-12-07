/* DisposableStack and AsyncDisposableStack (ES2026 27.3, 27.4). An instance is a boxed record of
 * brand TA_BRAND_DISPOSABLE or TA_BRAND_ASYNC_DISPOSABLE whose primitive is its [[DisposeCapability]]:
 * an internal array of its resources, three values each (the value, the method and how the method
 * is called: TA_DISPOSE_HOW_*), the last pushed disposed of first; once disposed the primitive is
 * undefined. adopt, defer, move and the disposed getter run in C. use reads its value's dispose
 * method, which a getter answers, and dispose and disposeAsync call each method, so they run on the
 * driver TA_DRIVER_DISPOSE (docs/native-drivers.md), each read and call a request. disposeAsync's
 * awaits end the driver's run: the awaited promise's reaction starts it again from its operands
 * (ta_promise_await_driver), and the promise it returned settles when the last resource is done. */
#include "runtime.h"

/* How a resource's method is called: on the value (use; an async stack's use whose method is a
 * @@dispose is not awaited on its result), with the value (adopt), with nothing (defer); an async
 * stack's use of null or undefined has no method, one await at the end. */
enum { TA_DISPOSE_HOW_USE, TA_DISPOSE_HOW_ADOPT, TA_DISPOSE_HOW_DEFER, TA_DISPOSE_HOW_USE_SYNC, TA_DISPOSE_HOW_NONE, TA_DISPOSE_WIDTH = 3 };
/* The driver's operands: the stack (disposeAsync: its promise), its resources taken by dispose, the
 * next resource to call (counting down), whether an error is pending and which, use's value
 * (disposeAsync: its flags), and the value a resumed run's await settled with. */
enum { TA_DISPOSE_STACK = 1, TA_DISPOSE_LIST, TA_DISPOSE_INDEX, TA_DISPOSE_THROWN, TA_DISPOSE_ERROR, TA_DISPOSE_VALUE, TA_DISPOSE_SETTLED };
enum { TA_DISPOSE_FLAGS = TA_DISPOSE_VALUE };
/* disposeAsync's flags: DisposeResources' needsAwait and hasAwaited, and whether this run is a
 * promise job's (it returns undefined) rather than the call's (it returns the promise). */
enum { TA_DISPOSE_NEEDS_AWAIT = 1, TA_DISPOSE_HAS_AWAITED = 2, TA_DISPOSE_RESUMED = 4 };
/* Its steps: use's read of the dispose method (an async stack's of @@asyncDispose, then @@dispose)
 * and its outcomes; dispose's next call and its outcome; disposeAsync's next call, its outcome, an
 * await's start, a settled await's continuations, and the end. */
enum {
    TA_DISPOSE_READ, TA_DISPOSE_READ_DONE, TA_DISPOSE_READ_SYNC_DONE, TA_DISPOSE_NEXT, TA_DISPOSE_CALLED,
    TA_DISPOSE_ASYNC_NEXT, TA_DISPOSE_ASYNC_CALLED, TA_DISPOSE_AWAITING, TA_DISPOSE_AWAITED_REJECTED, TA_DISPOSE_FINISH,
};

static bool ta_disposable_async(unsigned brand)
{
    return brand == TA_BRAND_ASYNC_DISPOSABLE;
}

/* The stack's boxed record, or NULL for a receiver that is no stack of that brand. */
static const ta_boxed_record *ta_disposable_box(ta_tinyscript_executor *state, ta_binary64 receiver, unsigned brand)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != brand) return NULL;
    return (const ta_boxed_record *)object->value.ordinary.record;
}

/* The brand of a native of either stack. */
static unsigned ta_disposable_brand(uint32_t id)
{
    return ta_native_method_at(id)->owner == TA_ASYNCDISPOSABLESTACK || id == TA_NATIVE_GET_ASYNCDISPOSABLESTACK_DISPOSED ||
        id == TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK ? TA_BRAND_ASYNC_DISPOSABLE : TA_BRAND_DISPOSABLE;
}

/* A receiver and the brand it must have. */
typedef struct { ta_binary64 receiver; unsigned brand; } ta_disposable_receiver;

/* The pending stack's resources into *list: a TypeError for another receiver, a ReferenceError once
 * disposed. */
static bool ta_disposable_pending(ta_tinyscript_executor *state, const ta_disposable_receiver *stack, ta_binary64 *list)
{
    const ta_boxed_record *box = ta_disposable_box(state, stack->receiver, stack->brand);
    bool async = ta_disposable_async(stack->brand);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, async ? "AsyncDisposableStack method called on an incompatible receiver" :
        "DisposableStack method called on an incompatible receiver");
    *list = box->primitive;
    if (ta_tag_kind(list->bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_REFERENCEERROR, async ? "AsyncDisposableStack already disposed" : "DisposableStack already disposed");
    return true;
}

/* Replaces the stack's primitive: its resources, or undefined once disposed. */
static bool ta_disposable_store(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 primitive)
{
    const ta_boxed_record *box = ta_disposable_box(state, receiver, TA_BRAND_DISPOSABLE);
    if (!box) box = ta_disposable_box(state, receiver, TA_BRAND_ASYNC_DISPOSABLE);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_boxed_record *writable = (ta_boxed_record *)ta_writable_record(state, &box->ordinary);
    if (!writable) return false;
    writable->primitive = primitive;
    return true;
}

/* A resource pushed onto the list: its value, its method and how it is called. */
typedef struct { ta_binary64 list, value, method; unsigned how; } ta_disposable_resource;

static bool ta_disposable_push(ta_tinyscript_executor *state, const ta_disposable_resource *resource)
{
    const ta_binary64 fields[TA_DISPOSE_WIDTH] = {resource->value, resource->method, ta_pack_value(TA_NUMBER, resource->how)};
    for (unsigned i = 0; i < TA_DISPOSE_WIDTH; ++i) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(resource->list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_push_slot(state, resource->list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length)) ||
            !ta_push_slot(state, fields[i]) || !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return true;
}

/* A new stack of the brand with no resources over prototype, pushed. */
typedef struct { ta_binary64 prototype; unsigned brand; } ta_disposable_creation;

static bool ta_disposable_new(ta_tinyscript_executor *state, const ta_disposable_creation *creation)
{
    ta_binary64 prototype = creation->prototype;
    if (!ta_object_type(ta_tag_kind(prototype.bits))) { /* move's: the running realm's (27.3.3.4). */
        uint32_t own = ta_disposable_async(creation->brand) ? TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK : TA_NATIVE_GLOBAL_DISPOSABLESTACK;
        if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, own), &prototype)) return false;
    }
    if (!ta_push_slot(state, prototype) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 list = ta_pack_value(TA_ARRAY, ta_pop(state));
    prototype = ta_pop_slot(state);
    /* Any object is a prototype (GetPrototypeFromConstructor), an array or a function too. */
    if (!ta_push_slot(state, prototype) || !ta_new_boxed_record(state, NULL, list)) return false;
    double handle = ta_pop(state);
    prototype = ta_pop_slot(state);
    ta_new_record_at(state, handle)->prototype = prototype;
    ta_mark_prototype(state, prototype);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = (uint8_t)creation->brand;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_disposable_construct(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_binary64 prototype;
    return ta_prototype_from_constructor(state, &(ta_prototype_source){call->receiver, call->id}, &prototype) &&
        ta_disposable_new(state, &(ta_disposable_creation){prototype, ta_disposable_brand(call->id)});
}

bool ta_disposable_method(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), list;
    ta_binary64 first = call->args.count ? call->args.values[0] : undefined;
    ta_binary64 second = call->args.count > 1 ? call->args.values[1] : undefined;
    unsigned brand = ta_disposable_brand(call->id);
    if (call->id == TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED || call->id == TA_NATIVE_GET_ASYNCDISPOSABLESTACK_DISPOSED) {
        const ta_boxed_record *box = ta_disposable_box(state, call->receiver, brand);
        if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "The disposed getter requires a stack of its own kind");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(box->primitive.bits) != TA_ARRAY));
    }
    if (!ta_disposable_pending(state, &(ta_disposable_receiver){call->receiver, brand}, &list)) return false;
    switch (call->id) {
        case TA_NATIVE_PROTO_DISPOSABLESTACK_ADOPT: case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_ADOPT:
            if (!ta_callable(second)) return ta_language_error(state, TA_ERROR_TYPEERROR, "adopt: onDispose is not a function");
            return ta_disposable_push(state, &(ta_disposable_resource){list, first, second, TA_DISPOSE_HOW_ADOPT}) && ta_push_slot(state, first);
        case TA_NATIVE_PROTO_DISPOSABLESTACK_DEFER: case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DEFER:
            if (!ta_callable(first)) return ta_language_error(state, TA_ERROR_TYPEERROR, "defer: onDispose is not a function");
            return ta_disposable_push(state, &(ta_disposable_resource){list, undefined, first, TA_DISPOSE_HOW_DEFER}) && ta_push_slot(state, undefined);
        case TA_NATIVE_PROTO_DISPOSABLESTACK_MOVE: case TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_MOVE: /* The new stack takes the list. */
            if (!ta_disposable_new(state, &(ta_disposable_creation){undefined, brand})) return false;
            return ta_disposable_store(state, *ta_peek(state, 0), list) && ta_disposable_store(state, call->receiver, undefined);
        default: /* use, dispose and disposeAsync start the driver in ta_call_native (ta_disposable_start). */
            return ta_unsupported(state, "a stack's use or dispose reached without its driver");
    }
}

bool ta_disposable_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool async = native == TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, native)})) return false;
    unsigned owner = async ? TA_ASYNCDISPOSABLESTACK : TA_DISPOSABLESTACK;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == owner &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    /* @@dispose is the same function object as dispose, @@asyncDispose as disposeAsync. */
    ta_binary64 dispose = ta_pack_value(TA_NATIVE, async ? TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DISPOSEASYNC : TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE);
    ta_key symbol = ta_protocol_key(async ? TA_WELL_KNOWN_ASYNCDISPOSE : TA_WELL_KNOWN_DISPOSE);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = symbol, .value = dispose})) return false;
    ta_key key;
    uint32_t getter = async ? TA_NATIVE_GET_ASYNCDISPOSABLESTACK_DISPOSED : TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED;
    ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, getter), ta_pack_value(TA_VOID, 0)};
    if (!ta_ascii_value(state, ta_text("disposed")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    key.read_only = true;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor}) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
        return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(async ? "AsyncDisposableStack" : "DisposableStack")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

static bool ta_disposable_answer(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_binary64 value)
{
    state->hot.value_count = call->base;
    return ta_push_slot(state, value) && (!call->truth_result || ta_boolean_result(state));
}

/* disposeAsync's start: a promise, rejected with a TypeError for another receiver and fulfilled at
 * once when the stack is disposed or holds nothing, answered with the list operand left undefined;
 * else the operands for the driver, which disposes. */
static bool ta_disposable_async_start(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_binary64 *operands)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0];
    if (!ta_promise_make(state)) return false;
    ta_binary64 promise = ta_pop_slot(state);
    const ta_boxed_record *box = ta_disposable_box(state, receiver, TA_BRAND_ASYNC_DISPOSABLE);
    if (!box) {
        if (!ta_ascii_value(state, ta_text("AsyncDisposableStack.prototype.disposeAsync requires an AsyncDisposableStack"))) return false;
        ta_binary64 text = ta_pop_slot(state);
        if (!ta_push(state, TA_ERROR_TYPEERROR) || !ta_push_slot(state, text) || !ta_push_slot(state, undefined) ||
            !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
        ta_binary64 error = ta_pack_value(TA_RECORD, ta_pop(state));
        return ta_promise_conclude(state, &(ta_promise_conclusion){promise, error, true}) && ta_disposable_answer(state, call, promise);
    }
    ta_binary64 list = box->primitive;
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (array && !ta_disposable_store(state, receiver, undefined)) return false;
    array = array ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || !array->length)
        return ta_promise_conclude(state, &(ta_promise_conclusion){promise, undefined, false}) && ta_disposable_answer(state, call, promise);
    operands[TA_DISPOSE_STACK - 1] = promise;
    operands[TA_DISPOSE_LIST - 1] = list;
    operands[TA_DISPOSE_INDEX - 1].number = (double)(array->length / TA_DISPOSE_WIDTH) - 1;
    operands[TA_DISPOSE_FLAGS - 1] = (ta_binary64){.number = 0};
    return true;
}

bool ta_disposable_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0], list;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_DISPOSE_STACK - 1] = receiver, [TA_DISPOSE_LIST - 1] = undefined, [TA_DISPOSE_INDEX - 1] = {.number = 0},
        [TA_DISPOSE_THROWN - 1] = ta_pack_value(TA_BOOLEAN, 0), [TA_DISPOSE_ERROR - 1] = undefined, [TA_DISPOSE_VALUE - 1] = undefined,
        [TA_DISPOSE_SETTLED - 1] = undefined,
    };
    unsigned brand = ta_disposable_brand(call->id), step;
    if (call->id == TA_NATIVE_PROTO_DISPOSABLESTACK_USE || call->id == TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_USE) {
        ta_binary64 value = call->count ? call->frame[2] : undefined;
        if (!ta_disposable_pending(state, &(ta_disposable_receiver){receiver, brand}, &list)) return false;
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_VOID || kind == TA_NULL) { /* An async stack awaits once for it at the end. */
            if (ta_disposable_async(brand) && !ta_disposable_push(state, &(ta_disposable_resource){list, undefined, undefined, TA_DISPOSE_HOW_NONE}))
                return false;
            return ta_disposable_answer(state, call, value);
        }
        if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "use: the value is not an object");
        operands[TA_DISPOSE_VALUE - 1] = value;
        step = TA_DISPOSE_READ;
    } else if (call->id == TA_NATIVE_PROTO_ASYNCDISPOSABLESTACK_DISPOSEASYNC) {
        if (!ta_disposable_async_start(state, call, operands)) return false;
        if (ta_tag_kind(operands[TA_DISPOSE_LIST - 1].bits) == TA_VOID) return true; /* Answered: the promise is the result. */
        step = TA_DISPOSE_ASYNC_NEXT;
    } else { /* dispose: nothing once disposed; else disposed now, its resources called the last first. */
        const ta_boxed_record *box = ta_disposable_box(state, receiver, TA_BRAND_DISPOSABLE);
        if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack method called on an incompatible receiver");
        list = box->primitive;
        if (ta_tag_kind(list.bits) != TA_ARRAY) return ta_disposable_answer(state, call, undefined);
        if (!ta_disposable_store(state, receiver, undefined)) return false;
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!array->length) return ta_disposable_answer(state, call, undefined);
        operands[TA_DISPOSE_LIST - 1] = list;
        operands[TA_DISPOSE_INDEX - 1].number = (double)(array->length / TA_DISPOSE_WIDTH) - 1;
        step = TA_DISPOSE_NEXT;
    }
    state->hot.value_count = call->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_DISPOSE, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), step);
    return true;
}

/* use's value's dispose method, read: it must be callable; the resource is pushed and the value
 * returned. An async stack's missing @@asyncDispose reads @@dispose next. */
static bool ta_disposable_used(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, method = input->value;
    uint8_t kind = ta_tag_kind(method.bits);
    const ta_boxed_record *box = ta_disposable_box(state, locals[TA_DISPOSE_STACK], TA_BRAND_ASYNC_DISPOSABLE);
    bool async = box != NULL;
    if ((kind == TA_VOID || kind == TA_NULL) && async && input->step == TA_DISPOSE_READ_DONE) {
        ta_binary64 sync;
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_DISPOSE_VALUE],
            ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_DISPOSE), TA_DISPOSE_READ_SYNC_DONE, &sync});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        return ta_disposable_used(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_DISPOSE_READ_SYNC_DONE, sync});
    }
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "use: the value has no dispose method");
    if (!ta_callable(method)) return ta_language_error(state, TA_ERROR_TYPEERROR, "use: the value's dispose method is not a function");
    if (!box) box = ta_disposable_box(state, locals[TA_DISPOSE_STACK], TA_BRAND_DISPOSABLE);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* A getter that disposed of the stack left no list to push onto, as the specification's emptied one. */
    unsigned how = async && input->step == TA_DISPOSE_READ_SYNC_DONE ? TA_DISPOSE_HOW_USE_SYNC : TA_DISPOSE_HOW_USE;
    if (ta_tag_kind(box->primitive.bits) == TA_ARRAY &&
        !ta_disposable_push(state, &(ta_disposable_resource){box->primitive, locals[TA_DISPOSE_VALUE], method, how})) return false;
    return ta_driver_return(state, driver, locals[TA_DISPOSE_VALUE]);
}

/* A method's error: the first is kept, each later one wraps the kept one as a SuppressedError. */
static bool ta_disposable_suppress(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 error)
{
    if (driver->locals[TA_DISPOSE_THROWN].bits == ta_pack_value(TA_BOOLEAN, 1).bits) {
        const ta_binary64 pair[2] = {error, driver->locals[TA_DISPOSE_ERROR]};
        if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_SUPPRESSEDERROR, {pair, 2}, ta_pack_value(TA_VOID, 0)})) return false;
        error = ta_pop_slot(state);
    }
    driver->locals[TA_DISPOSE_THROWN] = ta_pack_value(TA_BOOLEAN, 1);
    driver->locals[TA_DISPOSE_ERROR] = error;
    return true;
}

/* The next resource: its value, method and how, read from the list, the index moved past it; false
 * in *present past the last. */
typedef struct { ta_binary64 value, method; unsigned how; bool present; uint32_t step; } ta_disposable_next_resource;

static bool ta_disposable_take(ta_tinyscript_executor *state, ta_frame *driver, ta_disposable_next_resource *next)
{
    ta_binary64 *locals = driver->locals;
    double index = locals[TA_DISPOSE_INDEX].number;
    next->present = index >= 0;
    if (!next->present) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(locals[TA_DISPOSE_LIST]));
    uint32_t at = (uint32_t)index * TA_DISPOSE_WIDTH;
    if (!array || !array->elements.dense || at + TA_DISPOSE_WIDTH > array->elements.size) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    next->value.bits = array->elements.values[at];
    next->method.bits = array->elements.values[at + 1];
    next->how = (unsigned)(ta_binary64){.bits = array->elements.values[at + 2]}.number;
    locals[TA_DISPOSE_INDEX].number = index - 1;
    return true;
}

/* The resource's method called, its outcome taken at step. */
static bool ta_disposable_call(ta_tinyscript_executor *state, ta_frame *driver, ta_disposable_next_resource *next)
{
    uint32_t step = next->step;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    bool on_value = next->how == TA_DISPOSE_HOW_USE || next->how == TA_DISPOSE_HOW_USE_SYNC;
    return ta_driver_call(state, driver, &(ta_driver_call_spec){next->method, on_value ? next->value : undefined,
        &next->value, next->how == TA_DISPOSE_HOW_ADOPT ? 1 : 0, step});
}

/* dispose's next resource's method called, or past the last the pending error thrown. */
static bool ta_disposable_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_disposable_next_resource next;
    if (!ta_disposable_take(state, driver, &next)) return false;
    next.step = TA_DISPOSE_CALLED;
    if (next.present) return ta_disposable_call(state, driver, &next);
    if (driver->locals[TA_DISPOSE_THROWN].bits == ta_pack_value(TA_BOOLEAN, 1).bits)
        return ta_driver_throw(state, driver, driver->locals[TA_DISPOSE_ERROR]);
    return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
}

/* disposeAsync's run ends, waiting or done: the call's run answers the promise, a job's undefined. */
static bool ta_disposable_suspend(ta_tinyscript_executor *state, ta_frame *driver)
{
    bool resumed = (unsigned)driver->locals[TA_DISPOSE_FLAGS].number & TA_DISPOSE_RESUMED;
    return ta_driver_return(state, driver, resumed ? ta_pack_value(TA_VOID, 0) : driver->locals[TA_DISPOSE_STACK]);
}

/* Await(value) in disposeAsync: the reaction starts the driver again at fulfilled (or at
 * TA_DISPOSE_AWAITED_REJECTED); the run ends here, unless reading value's then is a request first. */
typedef struct { ta_binary64 value; uint32_t fulfilled; } ta_disposable_wait;

static bool ta_disposable_await(ta_tinyscript_executor *state, ta_frame *driver, const ta_disposable_wait *wait)
{
    ta_binary64 value = wait->value;
    uint32_t fulfilled = wait->fulfilled;
    ta_binary64 saved[TA_DRIVER_SLOTS - 2];
    for (unsigned i = 0; i < TA_DRIVER_SLOTS - 2; ++i) saved[i] = driver->locals[1 + i];
    saved[TA_DISPOSE_FLAGS - 1].number = (double)((unsigned)saved[TA_DISPOSE_FLAGS - 1].number | TA_DISPOSE_RESUMED);
    bool waiting = false;
    if (!ta_promise_await_driver(state, driver, &(ta_driver_await_spec){value, saved, TA_DRIVER_DISPOSE, fulfilled,
            fulfilled == TA_DISPOSE_FINISH ? TA_DISPOSE_FINISH : TA_DISPOSE_AWAITED_REJECTED, TA_DISPOSE_AWAITING, &waiting})) return false;
    return waiting || ta_disposable_suspend(state, driver);
}

static void ta_disposable_flag(ta_frame *driver, unsigned flag)
{
    driver->locals[TA_DISPOSE_FLAGS].number = (double)((unsigned)driver->locals[TA_DISPOSE_FLAGS].number | flag);
}

/* disposeAsync's next resource (DisposeResources, for async-dispose resources): a resource with no
 * method owes an await; past the last, an owed await that none paid, then the end. */
static bool ta_disposable_async_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_disposable_next_resource next;
    if (!ta_disposable_take(state, driver, &next)) return false;
    if (next.present && next.how == TA_DISPOSE_HOW_NONE) {
        ta_disposable_flag(driver, TA_DISPOSE_NEEDS_AWAIT);
        ta_driver_continue(driver, TA_DISPOSE_ASYNC_NEXT);
        return true;
    }
    if (next.present) {
        driver->locals[TA_DISPOSE_SETTLED].number = next.how; /* What the call's outcome does. */
        next.step = TA_DISPOSE_ASYNC_CALLED;
        return ta_disposable_call(state, driver, &next);
    }
    unsigned flags = (unsigned)driver->locals[TA_DISPOSE_FLAGS].number;
    if ((flags & TA_DISPOSE_NEEDS_AWAIT) && !(flags & TA_DISPOSE_HAS_AWAITED))
        return ta_disposable_await(state, driver, &(ta_disposable_wait){ta_pack_value(TA_VOID, 0), TA_DISPOSE_FINISH});
    ta_driver_continue(driver, TA_DISPOSE_FINISH);
    return true;
}

/* disposeAsync's call returned or threw. A @@dispose's result is not awaited, but its wrapper's
 * promise is, so it awaits undefined, after keeping what it threw; any other result is awaited, and
 * what any other call threw is kept with no await. */
static bool ta_disposable_async_called(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned how = (unsigned)driver->locals[TA_DISPOSE_SETTLED].number;
    bool threw = input->how == TA_DRIVER_INPUT_THREW;
    if (threw && !ta_disposable_suppress(state, driver, input->value)) return false;
    if (threw && how != TA_DISPOSE_HOW_USE_SYNC) return ta_disposable_async_next(state, driver);
    ta_disposable_flag(driver, TA_DISPOSE_HAS_AWAITED);
    return ta_disposable_await(state, driver, &(ta_disposable_wait){how == TA_DISPOSE_HOW_USE_SYNC ? ta_pack_value(TA_VOID, 0) : input->value,
        TA_DISPOSE_ASYNC_NEXT});
}

bool ta_disposable_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    switch (input->step) {
        case TA_DISPOSE_READ: {
            ta_binary64 method;
            bool async = ta_disposable_box(state, locals[TA_DISPOSE_STACK], TA_BRAND_ASYNC_DISPOSABLE) != NULL;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_DISPOSE_VALUE],
                ta_pack_value(TA_SYMBOL, async ? TA_WELL_KNOWN_ASYNCDISPOSE : TA_WELL_KNOWN_DISPOSE), TA_DISPOSE_READ_DONE, &method});
            if (got == TA_DRIVER_GET_VALUE) return ta_disposable_used(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_DISPOSE_READ_DONE, method});
            return got == TA_DRIVER_GET_REQUESTED;
        }
        case TA_DISPOSE_READ_DONE: case TA_DISPOSE_READ_SYNC_DONE:
            if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
            return ta_disposable_used(state, driver, input);
        case TA_DISPOSE_NEXT: return ta_disposable_next(state, driver);
        case TA_DISPOSE_CALLED:
            if (input->how == TA_DRIVER_INPUT_THREW && !ta_disposable_suppress(state, driver, input->value)) return false;
            return ta_disposable_next(state, driver);
        case TA_DISPOSE_ASYNC_NEXT: return ta_disposable_async_next(state, driver);
        case TA_DISPOSE_ASYNC_CALLED: return ta_disposable_async_called(state, driver, input);
        case TA_DISPOSE_AWAITING: /* Reading the awaited value's constructor or then: attached, or Await threw. */
            if (input->how != TA_DRIVER_INPUT_THREW) return ta_disposable_suspend(state, driver);
            if (!ta_disposable_suppress(state, driver, input->value)) return false;
            return ta_disposable_async_next(state, driver);
        case TA_DISPOSE_AWAITED_REJECTED:
            if (!ta_disposable_suppress(state, driver, locals[TA_DISPOSE_SETTLED])) return false;
            return ta_disposable_async_next(state, driver);
        case TA_DISPOSE_FINISH: {
            bool thrown = locals[TA_DISPOSE_THROWN].bits == ta_pack_value(TA_BOOLEAN, 1).bits;
            ta_binary64 outcome = thrown ? locals[TA_DISPOSE_ERROR] : ta_pack_value(TA_VOID, 0);
            return ta_promise_conclude(state, &(ta_promise_conclusion){locals[TA_DISPOSE_STACK], outcome, thrown}) &&
                ta_disposable_suspend(state, driver);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
