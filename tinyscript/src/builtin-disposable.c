/* DisposableStack and AsyncDisposableStack (ES2026 27.3, 27.4): the parts that run no guest code.
 * An instance is a boxed record of brand TA_BRAND_DISPOSABLE or TA_BRAND_ASYNC_DISPOSABLE whose
 * primitive is its [[DisposeCapability]]: an internal array of its resources, three values each (the
 * value, the method and how the method is called: TA_DISPOSE_HOW_*), the last pushed disposed of
 * first; once disposed the primitive is undefined. The constructors, adopt, defer, move and the
 * disposed getter run here; use, dispose and disposeAsync read a dispose method or call one, so they
 * are built-ins in bytecode (builtins/disposable.ts) over the leaves disp_list and disp_suppressed. */
#include "builtin.h"

/* How a resource's method is called: on the value (use; an async stack's use whose method is a
 * @@dispose is not awaited on its result), with the value (adopt), with nothing (defer); an async
 * stack's use of null or undefined has no method, one await at the end. builtins/disposable.ts
 * reads the same numbers. */
enum { TA_DISPOSE_HOW_USE, TA_DISPOSE_HOW_ADOPT, TA_DISPOSE_HOW_DEFER, TA_DISPOSE_HOW_USE_SYNC, TA_DISPOSE_HOW_NONE, TA_DISPOSE_WIDTH = 3 };
/* disp_list's mode: the async brand, take the list (the stack is disposed), and undefined for a
 * disposed stack in place of the ReferenceError. */
enum { TA_DISPOSE_LIST_ASYNC = 1, TA_DISPOSE_LIST_TAKE = 2, TA_DISPOSE_LIST_QUIET = 4 };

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
        default: /* use, dispose and disposeAsync: ta_call_native enters builtins/disposable.ts first. */
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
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

/* disp_list(stack, mode): the stack's resources, a TypeError for a receiver that is no stack of the
 * mode's brand, and once disposed a ReferenceError, or undefined when quiet; take disposes it. */
bool ta_disposable_list_intrinsic(ta_tinyscript_executor *state)
{
    unsigned mode = (unsigned)ta_pop_slot(state).number;
    ta_binary64 receiver = ta_pop_slot(state), undefined = ta_pack_value(TA_VOID, 0);
    unsigned brand = mode & TA_DISPOSE_LIST_ASYNC ? TA_BRAND_ASYNC_DISPOSABLE : TA_BRAND_DISPOSABLE;
    const ta_boxed_record *box = ta_disposable_box(state, receiver, brand);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, ta_disposable_async(brand) ?
        "AsyncDisposableStack method called on an incompatible receiver" : "DisposableStack method called on an incompatible receiver");
    ta_binary64 list = box->primitive;
    if (ta_tag_kind(list.bits) != TA_ARRAY) {
        if (mode & TA_DISPOSE_LIST_QUIET) return ta_push_slot(state, undefined);
        return ta_language_error(state, TA_ERROR_REFERENCEERROR, ta_disposable_async(brand) ?
            "AsyncDisposableStack already disposed" : "DisposableStack already disposed");
    }
    if ((mode & TA_DISPOSE_LIST_TAKE) && !ta_disposable_store(state, receiver, undefined)) return false;
    return ta_push_slot(state, list);
}

/* disp_suppressed(error, suppressed): a new SuppressedError of the running realm. */
bool ta_disposable_suppressed_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 pair[2];
    pair[1] = ta_pop_slot(state);
    pair[0] = ta_pop_slot(state);
    return ta_invoke_error(state, &(ta_error_construction){TA_ERROR_SUPPRESSEDERROR, {pair, 2}, ta_pack_value(TA_VOID, 0)});
}
