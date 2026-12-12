/* Proxy exotic objects (ECMA-262 10.5), the slice d-proxy-slice builds: a property read, write, `in`
 * and delete in guest code run the handler's get, set, has and deleteProperty traps, in a frame of
 * the image's dispatch function as an accessor runs, and forward to the target when the handler has
 * no such trap. A trap whose target property is not configurable, or whose target is not
 * extensible, is refused rather than run unchecked against the invariants; so is every other
 * internal method, and a built-in that meets a proxy (a native calls no guest code). */
#include "runtime.h"

/* A Proxy's object, or NULL. */
static const ta_object *ta_proxy_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_proxy_object(state, value);
}

/* new Proxy(target, handler) (28.2.1.1): both objects, of any kind. A proxy of a function is
 * callable: a TA_FUNCTION whose negative reference names the proxy, as a bound function's names its
 * record. */
bool ta_proxy_construct(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 target = args.count ? args.values[0] : undefined, handler = args.count > 1 ? args.values[1] : undefined;
    if (!ta_object_type(ta_tag_kind(target.bits)) || !ta_object_type(ta_tag_kind(handler.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot create proxy with a non-object as target or handler");
    uint8_t kind = ta_tag_kind(target.bits);
    bool callable = kind == TA_FUNCTION || kind == TA_NATIVE;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_PROXY, .value.proxy = {target, handler}})) return false;
    state->hot.has_proxies = true;
    double handle = ta_pop(state);
    return ta_push_slot(state, callable ? ta_pack_value(TA_FUNCTION, -handle) : ta_pack_value(TA_PROXY, handle));
}

/* The handler's trap of the name: undefined when it has none (undefined or null), a TypeError when
 * it is not callable, refused when it is an accessor (a native calls no guest code). Static UTF-16
 * keys avoid allocating a heap string on every proxy operation. */
typedef enum {
    TA_TRAP_KEY_GET = 0,
    TA_TRAP_KEY_SET,
    TA_TRAP_KEY_HAS,
    TA_TRAP_KEY_DELETE,
    TA_TRAP_KEY_GET_PROTOTYPE,
    TA_TRAP_KEY_GET_OWN_PROPERTY,
    TA_TRAP_KEY_DEFINE_PROPERTY,
    TA_TRAP_KEY_SET_PROTOTYPE,
    TA_TRAP_KEY_IS_EXTENSIBLE,
    TA_TRAP_KEY_PREVENT_EXTENSIONS
} ta_trap_name_id;

typedef struct { ta_binary64 handler; ta_trap_name_id name; } ta_trap_name;

static ta_key ta_static_trap_key(ta_trap_name_id id)
{
    static const struct { uint32_t length; const char *units; } names[] = {
        {6, "g\0e\0t"},
        {6, "s\0e\0t"},
        {6, "h\0a\0s"},
        {28, "d\0e\0l\0e\0t\0e\0P\0r\0o\0p\0e\0r\0t\0y"},
        {28, "g\0e\0t\0P\0r\0o\0t\0o\0t\0y\0p\0e\0O\0f"},
        {48, "g\0e\0t\0O\0w\0n\0P\0r\0o\0p\0e\0r\0t\0y\0D\0e\0s\0c\0r\0i\0p\0t\0o\0r"},
        {28, "d\0e\0f\0i\0n\0e\0P\0r\0o\0p\0e\0r\0t\0y"},
        {28, "s\0e\0t\0P\0r\0o\0t\0o\0t\0y\0p\0e\0O\0f"},
        {24, "i\0s\0E\0x\0t\0e\0n\0s\0i\0b\0l\0e"},
        {34, "p\0r\0e\0v\0e\0n\0t\0E\0x\0t\0e\0n\0s\0i\0o\0n\0s"}
    };
    return (ta_key){.type = TA_STRING, .tail = {(const uint8_t *)names[id].units, names[id].length}};
}

static bool ta_trap_of(ta_tinyscript_executor *state, ta_trap_name lookup, ta_binary64 *trap)
{
    if (ta_proxy_object(state, lookup.handler))
        return ta_unsupported(state, "a Proxy whose handler is a Proxy (not built yet)");
    ta_key key = ta_static_trap_key(lookup.name);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){lookup.handler, &key}, &raw);
    uint8_t kind = ta_tag_kind(raw);
    if (kind == TA_ACCESSOR) return ta_unsupported(state, "a Proxy handler whose trap is an accessor (a native calls no guest code)");
    trap->bits = kind == TA_NULL ? ta_tag_prefix(TA_VOID) : raw;
    if (kind == TA_VOID || kind == TA_NULL || ta_callable(*trap)) return true;
    return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy handler's trap is not a function");
}

/* The proxy's target and handler, or a TypeError once it is revoked. */
static bool ta_proxy_parts(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 parts[2])
{
    const ta_object *object = ta_proxy_at(state, proxy);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    parts[0] = object->value.proxy.target;
    parts[1] = object->value.proxy.handler;
    return ta_tag_kind(parts[1].bits) != TA_NULL ||
        ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform an operation on a proxy that has been revoked");
}

/* The object an invariant check reads in place of a proxy target: [[GetOwnProperty]],
 * [[IsExtensible]] and [[GetPrototypeOf]] of a proxy whose handler has none of those traps are its
 * target's, so the check reads down the chain to an object that is not a proxy. A handler with one
 * of them is refused: its call would be a guest call of the check, after the trap's. */
static bool ta_checked_target(ta_tinyscript_executor *state, ta_binary64 *target)
{
    static const ta_trap_name_id checks[] = {TA_TRAP_KEY_GET_OWN_PROPERTY, TA_TRAP_KEY_IS_EXTENSIBLE, TA_TRAP_KEY_GET_PROTOTYPE};
    ta_binary64 parts[2], trap;
    while (ta_proxy_at(state, *target)) {
        if (!ta_proxy_parts(state, *target, parts)) return false;
        for (unsigned i = 0; i < sizeof checks / sizeof checks[0]; ++i) {
            if (!ta_trap_of(state, (ta_trap_name){parts[1], checks[i]}, &trap)) return false;
            if (ta_tag_kind(trap.bits) != TA_VOID)
                return ta_unsupported(state, "a Proxy trap checked against a Proxy target whose handler has a getOwnPropertyDescriptor, isExtensible or getPrototypeOf trap (not built yet)");
        }
        *target = parts[0];
    }
    return true;
}

/* Whether a trap over this target and key needs its result checked (TA_TRAP_CHECKED): the target is
 * not extensible, or holds the key as a property that is not configurable. False with an error set
 * when the target cannot be read. */
static bool ta_trap_fixed(ta_tinyscript_executor *state, ta_key_query query, bool *fixed_out)
{
    ta_binary64 target = query.receiver;
    const ta_key *key = query.key;
    if (!ta_checked_target(state, &target)) return false;
    /* A function's properties are its property record's; its prototype is not configurable. */
    if (ta_callable(target)) {
        if (!ta_function_properties(state, &target)) return false;
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("prototype"))) { *fixed_out = true; return true; }
    }
    bool record = ta_tag_kind(target.bits) == TA_RECORD;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(target), record ? TA_OBJECT_RECORD : TA_OBJECT_ARRAY);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool fixed = object->nonextensible || (record ? object->value.ordinary.record->nonextensible : object->value.array->nonextensible);
    if (record) {
        const ta_key *own = ta_own_key(object->value.ordinary.record, key);
        fixed = fixed || (own && own->permanent);
    } else fixed = fixed || (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length")));
    *fixed_out = fixed;
    return true;
}

/* The property key a trap receives: a string or a symbol (ToPropertyKey of a primitive). */
static bool ta_trap_key(ta_tinyscript_executor *state, ta_binary64 name, ta_binary64 *key)
{
    uint8_t kind = ta_tag_kind(name.bits);
    if (kind == TA_STRING || kind == TA_SYMBOL) {
        *key = name;
        return true;
    }
    if (ta_object_type(kind)) return ta_unsupported(state, "a Proxy trap keyed by an object (its conversion is guest code)");
    if (!ta_value_string(state, name)) return false;
    *key = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

bool ta_proxy_get_trap(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 parts[3])
{
    return ta_proxy_parts(state, proxy, parts) && ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET}, &parts[2]);
}

bool ta_proxy_untrapped_get(ta_tinyscript_executor *state, ta_binary64 proxy, bool *untrapped)
{
    ta_binary64 parts[2], trap;
    *untrapped = false;
    if (!ta_proxy_parts(state, proxy, parts)) return false;
    if (ta_proxy_at(state, parts[1])) return true; /* A proxy handler's get is read through its own trap. */
    if (!ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET}, &trap)) return false;
    *untrapped = ta_tag_kind(trap.bits) == TA_VOID;
    return true;
}

/* Proxy.revocable(target, handler) (28.2.2.1): { proxy, revoke }. revoke is a bound function over the
 * hidden native PROXY_REVOKE with the proxy as its bound argument, which ta_make_bound names "" and
 * gives length 0 as CreateBuiltinFunction(..., 0, "") does: no guest code. The proxy and the revoker
 * stay on the stack while the result is made. */
bool ta_proxy_revocable(ta_tinyscript_executor *state, ta_native_arguments args)
{
    if (!ta_proxy_construct(state, args)) return false;
    ta_binary64 bound[2] = {ta_pack_value(TA_VOID, 0), *ta_peek(state, 0)};
    if (!ta_make_bound(state, ta_pack_value(TA_NATIVE, TA_NATIVE_PROXY_REVOKE), (ta_native_arguments){bound, 2})) return false;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    static const char *const names[] = {"proxy", "revoke"};
    for (unsigned i = 0; i < 2; ++i) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(names[i])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_peek(state, 1 - i)->bits};
        if (!ta_put_data_field(state, ta_new_record_at(state, handle), &pair)) return false;
    }
    ta_drop(state, 2);
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* A revoker's call: revokes its bound proxy. Revoking keeps the target, so a revoked callable proxy
 * stays a function and a constructor (10.5.12, 10.5.13 test the handler first); its null handler makes
 * every operation a TypeError. A second call finds it revoked and does nothing more. */
bool ta_proxy_revoke(ta_tinyscript_executor *state, ta_binary64 proxy)
{
    const ta_object *object = ta_proxy_object(state, proxy);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ((ta_object *)object)->value.proxy.handler = ta_pack_value(TA_NULL, 0);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

bool ta_proxy_part(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    const ta_object *object = ta_proxy_object(state, ta_pop_slot(state));
    if (!object) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    return ta_push_slot(state, intrinsic == TA_INTRINSIC_PROXY_TARGET ? object->value.proxy.target : object->value.proxy.handler);
}

bool ta_proxy_slots(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (!ta_proxy_object(state, value)) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_binary64 parts[2];
    return ta_proxy_parts(state, value, parts) && ta_iterator_pair(state, parts[0].bits, parts[1].bits) &&
        ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

bool ta_proxy_handled_by_proxy(const ta_tinyscript_executor *state, ta_binary64 proxy)
{
    const ta_object *object = ta_proxy_object(state, proxy);
    return object && ta_proxy_object(state, object->value.proxy.handler);
}

bool ta_proxy_define_target(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    ta_binary64 parts[2], own, define;
    while (ta_proxy_object(state, *receiver)) {
        if (ta_proxy_handled_by_proxy(state, *receiver)) return true; /* Its traps are read by a get trap. */
        if (!ta_proxy_parts(state, *receiver, parts) ||
            !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET_OWN_PROPERTY}, &own) ||
            !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_DEFINE_PROPERTY}, &define)) return false;
        if (ta_tag_kind(own.bits) != TA_VOID || ta_tag_kind(define.bits) != TA_VOID) return true;
        *receiver = parts[0];
    }
    return true;
}

bool ta_proxy_access(ta_tinyscript_executor *state, const ta_proxy_request *request, ta_accessor_call *call)
{
    if (call) {
        /* [[Get]], [[Set]] or [[HasProperty]] in builtins/proxy.ts, planned as a trap: its arguments, then
         * the placeholder ta_complete_access drops. */
        uint32_t intrinsic = request->intrinsic;
        bool has = intrinsic == TA_INTRINSIC_PROPERTY_HAS, write = intrinsic == TA_INTRINSIC_PROPERTY_WRITE;
        uint32_t id = has ? TA_BUILTIN_BC_PROXY_HAS_KEY : write ? TA_BUILTIN_BC_PROXY_ASSIGN : TA_BUILTIN_BC_PROXY_GET_VALUE;
        *call = (ta_accessor_call){.receiver = request->proxy, .target = request->proxy, .argument = ta_pack_value(TA_BOOLEAN, id),
            .trap = has ? TA_TRAP_HAS : write ? TA_TRAP_SET : TA_TRAP_GET, .arity = has ? 2 : write ? 4 : 3};
        return ta_push_slot(state, request->proxy) && ta_push_slot(state, request->name) &&
            (has || !write || ta_push_slot(state, request->value)) && (has || ta_push_slot(state, request->receiver)) &&
            ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    ta_binary64 parts[2];
    if (!ta_proxy_parts(state, request->proxy, parts)) return false;
    ta_binary64 target = parts[0], trap, key;
    uint32_t intrinsic = request->intrinsic;
    uint8_t mode = intrinsic == TA_INTRINSIC_PROPERTY_HAS ? TA_TRAP_HAS : intrinsic == TA_INTRINSIC_PROPERTY_WRITE ? TA_TRAP_SET : TA_TRAP_GET;
    ta_key property;
    ta_trap_name_id trap_name = mode == TA_TRAP_HAS ? TA_TRAP_KEY_HAS : mode == TA_TRAP_SET ? TA_TRAP_KEY_SET : TA_TRAP_KEY_GET;
    if (!ta_property_key(state, request->name, &property) ||
        !ta_trap_of(state, (ta_trap_name){parts[1], trap_name}, &trap)) return false;
    bool proto_name = property.type == TA_STRING && ta_equal(property.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name});
    /* A write with no set trap over a proxy target is that target's [[Set]] with the same receiver: down
     * the chain, a loop. (__proto__'s setter would reach each level's setPrototypeOf trap.) */
    while (mode == TA_TRAP_SET && ta_tag_kind(trap.bits) == TA_VOID && ta_proxy_at(state, target)) {
        if (proto_name) return ta_unsupported(state, "a write of __proto__ through a chain of proxies with no set trap");
        if (!ta_proxy_parts(state, target, parts) || !ta_trap_of(state, (ta_trap_name){parts[1], trap_name}, &trap)) return false;
        target = parts[0];
    }
    if (ta_tag_kind(trap.bits) == TA_VOID) {
        /* No trap: the target's own [[Get]](P, Receiver), [[Set]](P, V, Receiver) or [[HasProperty]](P). The
         * receiver goes along, so a getter or setter on the target's chain, or a proxy target's trap, has it. */
        if (mode == TA_TRAP_SET) {
            /* __proto__'s setter, with the proxy as this, reaches the handler's setPrototypeOf trap. */
            uint64_t found = ta_tag_prefix(TA_VOID);
            ta_chain_lookup(state, (ta_key_query){target, &property}, &found);
            bool proto = found == ta_tag_prefix(0) && proto_name;
            ta_binary64 reparent = ta_pack_value(TA_VOID, 0);
            if (proto && !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_SET_PROTOTYPE}, &reparent)) return false;
            if (ta_tag_kind(reparent.bits) != TA_VOID)
                return ta_set_plan(state, call, (ta_accessor_call){.receiver = request->receiver,
                    .target = ta_pack_value(TA_NATIVE, TA_NATIVE_SET_OBJECT_PROTO), .argument = request->value,
                    .result = request->value});
            if (!proto && ta_proxy_object(state, request->receiver)) {
                ta_binary64 definer = request->receiver;
                if (!ta_proxy_define_target(state, &definer)) return false;
                if (ta_proxy_object(state, definer)) /* Its getOwnPropertyDescriptor or defineProperty trap. */
                    return ta_unsupported(state, "a Proxy trap reached from a built-in (a native calls no guest code)");
            }
            /* A data property is written on the target, as defining it on the proxy (no defineProperty
             * trap) would; only a setter is given the receiver. */
            if (ta_tag_kind(found) != TA_ACCESSOR && request->receiver.bits != request->proxy.bits) {
                /* A proxy on another object's chain: the target's OrdinarySet defines the property on
                 * that receiver (10.1.9.2), or runs a setter found further down. */
                ta_map_pair pair = {.key = property, .value = request->value.bits};
                ta_binary64 result;
                if (!ta_set_property_on(state, (ta_set_request){target, request->receiver, &pair}, &result)) return false;
                if (ta_callable(result))
                    return ta_set_plan(state, call, (ta_accessor_call){.receiver = request->receiver, .target = result, .argument = request->value, .result = request->value});
                if (result.bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only property");
                return ta_push_slot(state, request->value);
            }
            if (ta_tag_kind(found) != TA_ACCESSOR)
                return ta_push_slot(state, target) && ta_push_slot(state, request->name) && ta_push_slot(state, request->value) &&
                    ta_property_access_plan(state, (ta_property_access_request){intrinsic, NULL}, call);
        }
        if (mode == TA_TRAP_GET && proto_name) {
            /* __proto__'s getter, with the proxy as this, would run its getPrototypeOf trap. */
            ta_binary64 prototype;
            if (!ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET_PROTOTYPE}, &prototype)) return false;
            if (ta_tag_kind(prototype.bits) != TA_VOID)
                return ta_unsupported(state, "a read of __proto__ through a Proxy with a getPrototypeOf trap");
        }
        bool pushed = mode == TA_TRAP_HAS ? ta_push_slot(state, request->name) && ta_push_slot(state, target) :
            ta_push_slot(state, target) && ta_push_slot(state, request->name) && (mode != TA_TRAP_SET || ta_push_slot(state, request->value));
        return pushed && ta_property_access_plan(state, (ta_property_access_request){intrinsic, mode == TA_TRAP_HAS ? NULL : &request->receiver}, call);
    }
    if (!call) return ta_unsupported(state, "a Proxy trap reached from a built-in (a native calls no guest code)");
    bool fixed;
    if (!ta_trap_fixed(state, (ta_key_query){target, &property}, &fixed) || !ta_trap_key(state, request->name, &key)) return false;
    *call = (ta_accessor_call){.receiver = parts[1], .target = trap, .trap = (uint8_t)(mode | (fixed ? TA_TRAP_CHECKED : 0))};
    /* The trap's arguments, then the placeholder ta_complete_access drops. */
    if (!ta_push_slot(state, target) || !ta_push_slot(state, key) ||
        (mode != TA_TRAP_HAS && !ta_push_slot(state, mode == TA_TRAP_SET ? request->value : request->receiver)) ||
        (mode == TA_TRAP_SET && !ta_push_slot(state, request->receiver))) return false;
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

bool ta_proxy_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name)
{
    /* The delete operator's raw truth, a false answer a TypeError (builtins/proxy.ts). */
    const ta_binary64 arguments[] = {proxy, name};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_DELETE_KEY, arguments, 2, false, TA_TRAP_HAS});
}

bool ta_enter_trap(ta_tinyscript_executor *state, const ta_accessor_call *call)
{
    if (!state->session.module->dispatch) return ta_unsupported(state, "a Proxy trap in an image without a dispatch function");
    const ta_tinyscript_module *module = state->session.module;
    const ta_prepared_function *fn = &module->functions[module->dispatch - 1];
    unsigned trap = call->trap & ~(unsigned)TA_TRAP_CHECKED;
    unsigned width = fn->type->count - 3u;
    unsigned count = call->arity ? call->arity : trap == TA_TRAP_SET ? 4 : trap == TA_TRAP_GET ? 3 : 2;
    ta_binary64 arguments[4];
    state->hot.value_count -= count;
    for (unsigned i = 0; i < count; ++i) arguments[i] = state->hot.values[state->hot.value_count + i];
    if (count > width) return ta_unsupported(state, "a Proxy trap with more arguments than the program's widest call");
    /* A checked trap's target and key, for ta_checked_trap_return. */
    if ((call->trap & TA_TRAP_CHECKED) && (!ta_push_slot(state, arguments[0]) || !ta_push_slot(state, arguments[1]))) return false;
    if (trap == TA_TRAP_SET && !ta_push_slot(state, arguments[2])) return false; /* The assignment's value, returned. */
    const ta_prepared_function *direct = NULL;
    if (module->plain_dispatch && ta_tag_kind(call->target.bits) == TA_FUNCTION) {
        uint32_t slot = ta_function_target(state, ta_unpack_scalar(call->target));
        const ta_funcref_table *table = &module->tables[module->plain_dispatch->table_index];
        if (slot >= TA_FIRST_GUEST_SLOT && slot < table->length && table->slots[slot]) {
            uint32_t target = table->slots[slot] - 1;
            if (target >= module->import_count && module->functions[target].dispatch_match)
                direct = &module->functions[target];
        }
    }
    if (direct) {
        if (!ta_push_slot(state, call->receiver)) return false;
        for (unsigned i = 0; i < width; ++i)
            if (!ta_push_slot(state, i < count ? arguments[i] : ta_pack_value(TA_VOID, 0))) return false;
        if (!ta_push_slot(state, call->target) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
            !ta_push(state, count) || !ta_start_frame(state, direct))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else {
        if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->target)) return false;
        for (unsigned i = 0; i < width; ++i)
            if (!ta_push_slot(state, i < count ? arguments[i] : ta_pack_value(TA_VOID, 0))) return false;
        if (!ta_push(state, count) || !ta_start_frame(state, fn)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_frame *frame = ta_frame_top(state);
    frame->return_mode = call->trap == TA_TRAP_GET ? TA_RETURN_PLAIN : call->trap; /* A set's mode returns the saved value. */
    return true;
}

/* Whether a target may gain properties. */
static bool ta_target_extensible(ta_tinyscript_executor *state, ta_binary64 object, bool *extensible)
{
    if (!ta_checked_target(state, &object)) return false;
    if (ta_callable(object) && !ta_function_properties(state, &object)) return false;
    bool array = ta_tag_kind(object.bits) == TA_ARRAY;
    const ta_object *held = ta_object_at(state, ta_unpack_scalar(object), array ? TA_OBJECT_ARRAY : TA_OBJECT_RECORD);
    *extensible = !held || !(held->nonextensible || (array ? held->value.array->nonextensible : held->value.ordinary.record->nonextensible));
    return true;
}

/* One field of a property descriptor object: its value, undefined when absent. */
static ta_binary64 ta_descriptor_field(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    ta_key key = ta_fixed_key(field);
    uint64_t value = ta_tag_prefix(TA_VOID);
    ta_record_own(ta_record_at(state, ta_unpack_scalar(descriptor)), &key, &value);
    return (ta_binary64){.bits = value};
}

/* Whether a descriptor object holds the field at all (an accessor descriptor holds get and set). */
static bool ta_descriptor_has(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    ta_key key = ta_fixed_key(field);
    uint64_t value;
    return ta_record_own(ta_record_at(state, ta_unpack_scalar(descriptor)), &key, &value);
}

static bool ta_field_true(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    return ta_descriptor_field(state, descriptor, field).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* A checked trap's result (TA_TRAP_CHECKED): the conversion ta_trap_return makes, then the invariant
 * of ECMA-262 10.5.8 (get), 10.5.7 (has), 10.5.9 (set) or 10.5.10 (deleteProperty) against the
 * target's own property, from the target and key saved below the frame. */
static bool ta_checked_trap_return(ta_tinyscript_executor *state, unsigned trap, ta_binary64 value)
{
    ta_binary64 saved = trap == TA_TRAP_SET ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0);
    ta_binary64 key = ta_pop_slot(state), target = ta_pop_slot(state);
    bool truth = true;
    if (!ta_checked_target(state, &target)) return false;
    if (trap != TA_TRAP_GET) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        truth = ta_pop(state) != 0;
        if (!truth && trap != TA_TRAP_HAS) return ta_language_error(state, TA_ERROR_TYPEERROR, trap == TA_TRAP_SET ?
            "'set' on proxy: trap returned falsish" : "'deleteProperty' on proxy: trap returned falsish");
    }
    if (!ta_push_slot(state, value) || !ta_push_slot(state, saved) || /* Kept while the descriptor is made. */
        !ta_descriptors(state, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, (ta_property_query){target, key})) return false;
    ta_binary64 descriptor = ta_pop_slot(state);
    saved = ta_pop_slot(state);
    value = ta_pop_slot(state);
    bool present = ta_tag_kind(descriptor.bits) == TA_RECORD;
    bool fixed = present && !ta_field_true(state, descriptor, TA_FIELD_CONFIGURABLE);
    bool accessor = present && (ta_descriptor_has(state, descriptor, TA_FIELD_GET) || ta_descriptor_has(state, descriptor, TA_FIELD_SET));
    bool read_only = present && !accessor && !ta_field_true(state, descriptor, TA_FIELD_WRITABLE);
    if (trap == TA_TRAP_GET || trap == TA_TRAP_SET) {
        ta_binary64 compared = trap == TA_TRAP_GET ? value : saved;
        if (fixed && read_only) {
            if (!ta_same_value(state, compared, ta_descriptor_field(state, descriptor, TA_FIELD_VALUE))) return false;
            if (ta_pop_slot(state).bits != ta_pack_value(TA_BOOLEAN, 1).bits) return ta_language_error(state, TA_ERROR_TYPEERROR, trap == TA_TRAP_GET ?
                "'get' on proxy: the trap's value differs from the target's non-writable, non-configurable property" :
                "'set' on proxy: the target's non-writable, non-configurable property cannot change");
        }
        int32_t function = trap == TA_TRAP_GET ? TA_FIELD_GET : TA_FIELD_SET;
        if (fixed && accessor && ta_tag_kind(ta_descriptor_field(state, descriptor, function).bits) == TA_VOID &&
            (trap == TA_TRAP_SET || ta_tag_kind(value.bits) != TA_VOID))
            return ta_language_error(state, TA_ERROR_TYPEERROR, trap == TA_TRAP_GET ?
                "'get' on proxy: the target's non-configurable accessor has no getter, so the trap must answer undefined" :
                "'set' on proxy: the target's non-configurable accessor has no setter");
        return trap == TA_TRAP_GET ? ta_push_slot(state, value) : ta_push_slot(state, saved);
    }
    /* has answering false, and deleteProperty answering true, may not hide a property the target keeps. */
    if ((trap == TA_TRAP_HAS && !truth) || trap == TA_TRAP_DELETE) {
        bool extensible = true;
        if (present && !ta_target_extensible(state, target, &extensible)) return false;
        if (fixed || (present && !extensible))
            return ta_language_error(state, TA_ERROR_TYPEERROR, trap == TA_TRAP_HAS ?
                "'has' on proxy: the trap hid a property of the target that is not configurable, or of a target that is not extensible" :
                "'deleteProperty' on proxy: the trap deleted a property of the target that is not configurable, or of a target that is not extensible");
    }
    return trap == TA_TRAP_HAS ? ta_push(state, truth) : ta_push(state, 1);
}

bool ta_proxy_get_checked(ta_tinyscript_executor *state, ta_property_query query, ta_binary64 *value)
{
    /* The target the trap was given (10.5.8 step 8): revoking keeps it, and the trap may have revoked the proxy. */
    const ta_object *proxy = ta_proxy_at(state, query.receiver);
    if (!proxy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, proxy->value.proxy.target) || !ta_push_slot(state, query.name) ||
        !ta_checked_trap_return(state, TA_TRAP_GET, *value)) return false;
    *value = ta_pop_slot(state);
    return true;
}

/* [[GetPrototypeOf]] of a Proxy, run by builtins/object.ts: the value it answers, pushed. */
bool ta_proxy_prototype(ta_tinyscript_executor *state, ta_binary64 proxy)
{
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_OBJ_OBJECT_GET_PROTOTYPE_OF, &proxy, 1, false, TA_RETURN_PLAIN});
}

/* A descriptor (or undefined) as the answer of an own test: present, or present and enumerable. */
static bool ta_own_answer(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 descriptor)
{
    bool present = ta_tag_kind(descriptor.bits) == TA_RECORD, answer = present;
    if (present && mode == TA_RETURN_ENUMERABLE)
        answer = ta_field_true(state, descriptor, TA_FIELD_ENUMERABLE);
    return ta_push(state, answer);
}

bool ta_proxy_own_test(ta_tinyscript_executor *state, const ta_own_route *route)
{
    uint32_t frames = state->session.frame_count;
    if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_push_slot(state, ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR)) ||
        !ta_push_slot(state, route->proxy) || !ta_push_slot(state, route->name) || !ta_push(state, 2) ||
        !ta_call_native(state, (ta_native_frame){.width = 2, .counted = true})) return false;
    if (state->session.frame_count > frames) { /* The trap's frame answers when it returns. */
        ta_frame_at(state, frames)->return_mode = route->mode;
        return true;
    }
    return ta_own_answer(state, route->mode, ta_pop_slot(state));
}

__attribute__((noinline, cold)) bool ta_trap_return(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 value)
{
    if (mode == TA_RETURN_OWNED || mode == TA_RETURN_ENUMERABLE) return ta_own_answer(state, mode, value);
    if (mode == TA_RETURN_DISCARD) return true;
    if (mode & TA_TRAP_CHECKED) return ta_checked_trap_return(state, mode & ~(unsigned)TA_TRAP_CHECKED, value);
    if (mode >= TA_RETURN_ITERATION && mode <= TA_RETURN_ENTRY_ITERATION) { /* An index getter an array iterator's step called. */
        if (mode != TA_RETURN_ITERATION) {
            ta_binary64 index = ta_pop_slot(state); /* Saved below the frame. */
            if (!ta_iterator_pair(state, index.bits, value.bits)) return false;
            value = ta_pack_value(TA_ARRAY, ta_pop(state));
            if (mode == TA_RETURN_ENTRY) return ta_push_slot(state, value);
        }
        return ta_iteration_result(state, value, false) && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    }
    if (mode == TA_RETURN_HANDLE) /* A guest body answering a listing intrinsic, whose result is the array's handle. */
        return ta_tag_kind(value.bits) == TA_ARRAY ? ta_push(state, ta_unpack_scalar(value)) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode == TA_RETURN_TABLE) { /* A live Map.prototype.set or Set.prototype.add a compiled call made (ta_collection_call). */
        uint8_t kind = ta_tag_kind(value.bits);
        return kind == TA_MAP || kind == TA_SET ? ta_push(state, ta_unpack_scalar(value)) :
            ta_unsupported(state, "a replaced Map.prototype.set or Set.prototype.add that returns no collection, where its call's result is typed");
    }
    if (mode == TA_RETURN_CONSTRUCTED) {
        ta_binary64 receiver = ta_pop_slot(state); /* Saved below the frame. */
        return ta_push_slot(state, ta_object_type(ta_tag_kind(value.bits)) ? value : receiver);
    }
    if (mode == TA_TRAP_CONSTRUCT)
        return ta_object_type(ta_tag_kind(value.bits)) ? ta_push_slot(state, value) :
            ta_language_error(state, TA_ERROR_TYPEERROR, "'construct' on proxy: trap returned a value that is not an object");
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    bool truth = ta_pop(state) != 0;
    if (mode == TA_TRAP_HAS) return ta_push(state, truth);
    if (!truth) return ta_language_error(state, TA_ERROR_TYPEERROR, mode == TA_TRAP_SET ?
        "'set' on proxy: trap returned falsish" : "'deleteProperty' on proxy: trap returned falsish");
    if (mode == TA_TRAP_SET) return true; /* The saved assignment value, below the frame, is the result. */
    return ta_push(state, 1); /* delete's raw true. */
}
