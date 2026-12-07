/* DisposableStack (ES2026 27.3). An instance is a boxed record of brand TA_BRAND_DISPOSABLE whose
 * primitive is its [[DisposeCapability]]: an internal array of its resources, three values each (the
 * value, the method and how the method is called: TA_DISPOSE_HOW_*), the last pushed disposed of
 * first; once disposed the primitive is undefined. adopt, defer, move and the disposed getter run in
 * C. use reads its value's @@dispose, which a getter answers, and dispose calls each method, so both
 * run on the driver TA_DRIVER_DISPOSE (docs/native-drivers.md), each read and call a request. */
#include "runtime.h"

/* How a resource's method is called: on the value (use), with the value (adopt), with nothing (defer). */
enum { TA_DISPOSE_HOW_USE, TA_DISPOSE_HOW_ADOPT, TA_DISPOSE_HOW_DEFER, TA_DISPOSE_WIDTH = 3 };
/* The driver's operands: the stack, its resources taken by dispose, the next resource to call
 * (counting down), whether an error is pending and which, and use's value. */
enum { TA_DISPOSE_STACK = 1, TA_DISPOSE_LIST, TA_DISPOSE_INDEX, TA_DISPOSE_THROWN, TA_DISPOSE_ERROR, TA_DISPOSE_VALUE };
/* Its steps: use's read of @@dispose and its outcome; dispose's next call and its outcome. */
enum { TA_DISPOSE_READ, TA_DISPOSE_READ_DONE, TA_DISPOSE_NEXT, TA_DISPOSE_CALLED };

/* The stack's boxed record, or NULL for a receiver that is no DisposableStack. */
static const ta_boxed_record *ta_disposable_box(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_DISPOSABLE) return NULL;
    return (const ta_boxed_record *)object->value.ordinary.record;
}

/* The pending stack's resources into *list: a TypeError for another receiver, a ReferenceError once
 * disposed. */
static bool ta_disposable_pending(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *list)
{
    const ta_boxed_record *box = ta_disposable_box(state, receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack method called on an incompatible receiver");
    *list = box->primitive;
    if (ta_tag_kind(list->bits) != TA_ARRAY) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "DisposableStack already disposed");
    return true;
}

/* Replaces the stack's primitive: its resources, or undefined once disposed. */
static bool ta_disposable_store(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 primitive)
{
    const ta_boxed_record *box = ta_disposable_box(state, receiver);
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

/* A new stack with no resources over prototype, pushed. */
static bool ta_disposable_new(ta_tinyscript_executor *state, ta_binary64 prototype)
{
    if (ta_tag_kind(prototype.bits) != TA_RECORD) { /* Another realm's prototype is never asked for here. */
        if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DISPOSABLESTACK), &prototype)) return false;
    }
    if (!ta_push_slot(state, prototype) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 list = ta_pack_value(TA_ARRAY, ta_pop(state));
    prototype = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), list)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_DISPOSABLE;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_disposable_construct(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_binary64 prototype;
    return ta_constructor_prototype(state, call->receiver, &prototype) && ta_disposable_new(state, prototype);
}

bool ta_disposable_method(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), list;
    ta_binary64 first = call->args.count ? call->args.values[0] : undefined;
    ta_binary64 second = call->args.count > 1 ? call->args.values[1] : undefined;
    if (call->id == TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED) {
        const ta_boxed_record *box = ta_disposable_box(state, call->receiver);
        if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.prototype.disposed requires a DisposableStack");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(box->primitive.bits) != TA_ARRAY));
    }
    if (!ta_disposable_pending(state, call->receiver, &list)) return false;
    switch (call->id) {
        case TA_NATIVE_PROTO_DISPOSABLESTACK_ADOPT:
            if (!ta_callable(second)) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.adopt: onDispose is not a function");
            return ta_disposable_push(state, &(ta_disposable_resource){list, first, second, TA_DISPOSE_HOW_ADOPT}) && ta_push_slot(state, first);
        case TA_NATIVE_PROTO_DISPOSABLESTACK_DEFER:
            if (!ta_callable(first)) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.defer: onDispose is not a function");
            return ta_disposable_push(state, &(ta_disposable_resource){list, undefined, first, TA_DISPOSE_HOW_DEFER}) && ta_push_slot(state, undefined);
        case TA_NATIVE_PROTO_DISPOSABLESTACK_MOVE: /* The new stack takes the list; this one is disposed. */
            if (!ta_disposable_new(state, undefined)) return false;
            return ta_disposable_store(state, *ta_peek(state, 0), list) && ta_disposable_store(state, call->receiver, undefined);
        default: /* use and dispose start the driver in ta_call_native (ta_disposable_start). */
            return ta_unsupported(state, "DisposableStack's use or dispose reached without its driver");
    }
}

bool ta_disposable_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DISPOSABLESTACK)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_DISPOSABLESTACK &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    /* @@dispose is the same function object as dispose. */
    ta_binary64 dispose = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_DISPOSABLESTACK_DISPOSE);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_DISPOSE), .value = dispose}))
        return false;
    ta_key key;
    ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_DISPOSABLESTACK_DISPOSED), ta_pack_value(TA_VOID, 0)};
    if (!ta_ascii_value(state, ta_text("disposed")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    key.read_only = true;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor}) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
        return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("DisposableStack")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

static bool ta_disposable_answer(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_binary64 value)
{
    state->hot.value_count = call->base;
    return ta_push_slot(state, value) && (!call->truth_result || ta_boolean_result(state));
}

bool ta_disposable_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0], list;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_DISPOSE_STACK - 1] = receiver, [TA_DISPOSE_LIST - 1] = undefined, [TA_DISPOSE_INDEX - 1] = {.number = 0},
        [TA_DISPOSE_THROWN - 1] = ta_pack_value(TA_BOOLEAN, 0), [TA_DISPOSE_ERROR - 1] = undefined, [TA_DISPOSE_VALUE - 1] = undefined,
    };
    unsigned step;
    if (call->id == TA_NATIVE_PROTO_DISPOSABLESTACK_USE) {
        ta_binary64 value = call->count ? call->frame[2] : undefined;
        if (!ta_disposable_pending(state, receiver, &list)) return false;
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_VOID || kind == TA_NULL) return ta_disposable_answer(state, call, value);
        if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.use: the value is not an object");
        operands[TA_DISPOSE_VALUE - 1] = value;
        step = TA_DISPOSE_READ;
    } else { /* dispose: nothing once disposed; else disposed now, its resources called the last first. */
        const ta_boxed_record *box = ta_disposable_box(state, receiver);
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

/* use's value's @@dispose, read: it must be callable; the resource is pushed and the value returned. */
static bool ta_disposable_used(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 method)
{
    ta_binary64 *locals = driver->locals;
    uint8_t kind = ta_tag_kind(method.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.use: the value has no Symbol.dispose method");
    if (!ta_callable(method)) return ta_language_error(state, TA_ERROR_TYPEERROR, "DisposableStack.use: Symbol.dispose is not a function");
    /* A getter that disposed of the stack left no list to push onto, as the specification's emptied one. */
    const ta_boxed_record *box = ta_disposable_box(state, locals[TA_DISPOSE_STACK]);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(box->primitive.bits) == TA_ARRAY &&
        !ta_disposable_push(state, &(ta_disposable_resource){box->primitive, locals[TA_DISPOSE_VALUE], method, TA_DISPOSE_HOW_USE})) return false;
    return ta_driver_return(state, driver, locals[TA_DISPOSE_VALUE]);
}

/* The next resource's method called, or past the last the pending error thrown. */
static bool ta_disposable_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    double index = locals[TA_DISPOSE_INDEX].number;
    if (index < 0) {
        if (locals[TA_DISPOSE_THROWN].bits == ta_pack_value(TA_BOOLEAN, 1).bits) return ta_driver_throw(state, driver, locals[TA_DISPOSE_ERROR]);
        return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    }
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(locals[TA_DISPOSE_LIST]));
    uint32_t at = (uint32_t)index * TA_DISPOSE_WIDTH;
    if (!array || !array->elements.dense || at + TA_DISPOSE_WIDTH > array->elements.size) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 value = {.bits = array->elements.values[at]}, method = {.bits = array->elements.values[at + 1]};
    unsigned how = (unsigned)(ta_binary64){.bits = array->elements.values[at + 2]}.number;
    locals[TA_DISPOSE_INDEX].number = index - 1;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, how == TA_DISPOSE_HOW_USE ? value : undefined,
        &value, how == TA_DISPOSE_HOW_ADOPT ? 1 : 0, TA_DISPOSE_CALLED});
}

bool ta_disposable_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals;
    switch (input->step) {
        case TA_DISPOSE_READ: {
            ta_binary64 method;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_DISPOSE_VALUE],
                ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_DISPOSE), TA_DISPOSE_READ_DONE, &method});
            if (got == TA_DRIVER_GET_VALUE) return ta_disposable_used(state, driver, method);
            return got == TA_DRIVER_GET_REQUESTED;
        }
        case TA_DISPOSE_READ_DONE:
            if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
            return ta_disposable_used(state, driver, input->value);
        case TA_DISPOSE_NEXT: return ta_disposable_next(state, driver);
        case TA_DISPOSE_CALLED:
            if (input->how == TA_DRIVER_INPUT_THREW) { /* A later error suppresses the pending one. */
                ta_binary64 error = input->value;
                if (locals[TA_DISPOSE_THROWN].bits == ta_pack_value(TA_BOOLEAN, 1).bits) {
                    const ta_binary64 pair[2] = {error, locals[TA_DISPOSE_ERROR]};
                    if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_SUPPRESSEDERROR, {pair, 2}, ta_pack_value(TA_VOID, 0)}))
                        return false;
                    error = ta_pop_slot(state);
                }
                locals = driver->locals;
                locals[TA_DISPOSE_THROWN] = ta_pack_value(TA_BOOLEAN, 1);
                locals[TA_DISPOSE_ERROR] = error;
            }
            return ta_disposable_next(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
