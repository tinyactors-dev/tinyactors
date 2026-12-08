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

/* A forwarded operation's target property must not be an accessor: its getter or setter would run
 * with the target as this, where the proxy is the receiver. */
static bool ta_forward_allowed(ta_tinyscript_executor *state, ta_binary64 target, const ta_key *key)
{
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){target, key}, &raw);
    return ta_tag_kind(raw) != TA_ACCESSOR ||
        ta_unsupported(state, "a Proxy with no trap over an accessor of its target (the receiver would be the target)");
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

bool ta_proxy_set_holder(ta_tinyscript_executor *state, const ta_key *key, ta_binary64 *holder)
{
    ta_property_flags flags;
    while (!ta_proxy_object(state, *holder)) {
        if (!ta_function_properties(state, holder)) return false;
        const ta_record *typed = ta_tag_kind(holder->bits) == TA_RECORD ? ta_record_at(state, (uint32_t)holder->bits) : NULL;
        /* A typed array's [[Set]] of a numeric key ends the walk (10.4.5.5). */
        if ((typed && ta_typed_indices(typed) && ta_numeric_key(key)) ||
            ta_own_attributes_of(state, (ta_key_query){*holder, key}, &flags) != TA_PROPERTY_ABSENT) {
            *holder = ta_pack_value(TA_VOID, 0);
            return true;
        }
        if (!ta_parent_of(state, *holder, holder)) return false;
        if (ta_tag_kind(holder->bits) == TA_NULL) return true;
    }
    return true;
}

bool ta_proxy_access(ta_tinyscript_executor *state, const ta_proxy_request *request, ta_accessor_call *call)
{
    if (call && !request->reflect) {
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
                    .result = request->reflect ? ta_pack_value(TA_BOOLEAN, 1) : request->value});
            if (!proto && ta_proxy_object(state, request->receiver)) {
                ta_binary64 definer = request->receiver;
                if (!ta_proxy_define_target(state, &definer)) return false;
                if (ta_proxy_object(state, definer)) {
                    /* The receiver's [[GetOwnProperty]] or [[DefineOwnProperty]] is a trap: Reflect.set(target,
                     * key, value, receiver) on a guest frame (the listing driver's RECEIVER_SET), planned as a
                     * set trap is, so that a false answer is a TypeError of the assignment. */
                    if (!call) return ta_unsupported(state, "a Proxy trap reached from a built-in (a native calls no guest code)");
                    *call = (ta_accessor_call){.receiver = ta_pack_value(TA_VOID, 0),
                        .target = ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET), .trap = TA_TRAP_SET, .arity = 4};
                    return ta_push_slot(state, target) && ta_push_slot(state, request->name) && ta_push_slot(state, request->value) &&
                        ta_push_slot(state, request->receiver) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
                }
            }
            /* A data property is written on the target, as defining it on the proxy (no defineProperty
             * trap) would; only a setter is given the receiver. */
            if (ta_tag_kind(found) != TA_ACCESSOR && request->receiver.bits != request->proxy.bits && !request->reflect) {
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
            if (ta_tag_kind(found) != TA_ACCESSOR) {
                if (request->reflect) /* Reflect.set(target, key, value, receiver): false where the write fails. */
                    return ta_reflect_property(state, (ta_reflect_call){TA_NATIVE_STATIC_REFLECT_SET,
                        {(const ta_binary64[]){target, request->name, request->value, request->receiver},
                         request->receiver.bits == request->proxy.bits ? 3u : 4u}}, call);
                return ta_push_slot(state, target) && ta_push_slot(state, request->name) && ta_push_slot(state, request->value) &&
                    ta_property_access_plan(state, (ta_property_access_request){intrinsic, NULL}, call);
            }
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
        if (!pushed || !ta_property_access_plan(state, (ta_property_access_request){intrinsic, mode == TA_TRAP_HAS ? NULL : &request->receiver}, call))
            return false;
        if (request->reflect && call && call->setter) call->result = ta_pack_value(TA_BOOLEAN, 1); /* A setter answers true. */
        return true;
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

/* Where a proxy's [[Delete]] runs: with no trap its target's does, so down a chain of proxies to the
 * first handler with a deleteProperty trap, or to the last target. level: the target, the handler
 * and the trap (undefined at the last target). */
static bool ta_delete_level(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 level[3])
{
    for (;;) {
        if (!ta_proxy_parts(state, proxy, level) || !ta_trap_of(state, (ta_trap_name){level[1], TA_TRAP_KEY_DELETE}, &level[2])) return false;
        if (ta_tag_kind(level[2].bits) != TA_VOID || !ta_proxy_at(state, level[0])) return true;
        proxy = level[0];
    }
}

bool ta_proxy_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name)
{
    /* The delete operator's raw truth, a false answer a TypeError (builtins/proxy.ts). */
    const ta_binary64 arguments[] = {proxy, name};
    return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_PROXY_DELETE_KEY, arguments, 2, false, TA_TRAP_HAS});
}

bool ta_enter_trap(ta_tinyscript_executor *state, const ta_accessor_call *call)
{
    if (!state->module->dispatch) return ta_unsupported(state, "a Proxy trap in an image without a dispatch function");
    const ta_tinyscript_module *module = state->module;
    const ta_prepared_function *fn = &module->functions[module->dispatch - 1];
    unsigned trap = call->trap & ~(unsigned)TA_TRAP_CHECKED;
    unsigned width = fn->type->count - 3u;
    unsigned count = call->arity ? call->arity : trap == TA_TRAP_SET ? 4 : trap == TA_TRAP_GET ? 3 : trap == TA_RETURN_PROTOTYPE ? 1 : 2;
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
    ta_binary64 parts[2];
    if (!ta_proxy_parts(state, query.receiver, parts) || !ta_push_slot(state, parts[0]) || !ta_push_slot(state, query.name) ||
        !ta_checked_trap_return(state, TA_TRAP_GET, *value)) return false;
    *value = ta_pop_slot(state);
    return true;
}

bool ta_proxy_prototype(ta_tinyscript_executor *state, ta_proxy_answer answer)
{
    ta_binary64 parts[2], trap;
    *answer.started = false;
    if (!ta_proxy_parts(state, *answer.object, parts) || !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET_PROTOTYPE}, &trap)) return false;
    *answer.object = parts[0];
    if (ta_tag_kind(trap.bits) == TA_VOID) return true;
    *answer.started = true;
    /* The target twice: saved below the frame for the check, and the trap's argument. */
    return ta_push_slot(state, parts[0]) && ta_push_slot(state, parts[0]) &&
        ta_enter_trap(state, &(ta_accessor_call){.receiver = parts[1], .target = trap, .trap = TA_RETURN_PROTOTYPE});
}

/* A getPrototypeOf trap's result: an object or null, and the target's own prototype when the target
 * is not extensible (10.5.1, steps 7 to 13). */
static bool ta_prototype_return(ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_binary64 target = ta_pop_slot(state), parent;
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind != TA_NULL && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "'getPrototypeOf' on proxy: trap returned neither object nor null");
    bool extensible;
    if (!ta_checked_target(state, &target) || !ta_target_extensible(state, target, &extensible)) return false;
    if (extensible) return ta_push_slot(state, value);
    if (!ta_parent_of(state, target, &parent)) return false;
    if (parent.bits != value.bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "'getPrototypeOf' on proxy: the trap's answer differs from the prototype of a target that is not extensible");
    return ta_push_slot(state, value);
}

/* The text "[object " + tag + "]": @@toStringTag's value when it is a string, else the builtin tag
 * saved below the frame. */
static bool ta_tag_return(ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_binary64 builtin = ta_pop_slot(state);
    uint32_t first = ta_stack_depth(state);
    if (!ta_ascii_value(state, ta_text("[object "))) return false;
    if (!ta_push(state, ta_unpack_scalar(ta_pop_slot(state))) ||
        !ta_push(state, ta_unpack_scalar(ta_tag_kind(value.bits) == TA_STRING ? value : builtin)) ||
        !ta_ascii_value(state, ta_text("]")) || !ta_push(state, ta_unpack_scalar(ta_pop_slot(state)))) return false;
    return ta_join_text_parts(state, first);
}

/* Object.prototype.toString with a proxy as this (20.1.3.6): Array when its target is an array,
 * Function when it is callable, else Object, unless @@toStringTag read through the proxy is a string.
 * Its get trap reads the tag on a guest frame that returns through TA_RETURN_TAG, with the builtin
 * tag saved below it; with no trap the target answers, as its own [[Get]] would. */
bool ta_proxy_tag(ta_tinyscript_executor *state, ta_proxy_answer answer)
{
    ta_binary64 parts[2], trap, proxy = *answer.object;
    *answer.started = false;
    if (!ta_proxy_parts(state, proxy, parts) || !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET}, &trap)) return false;
    ta_binary64 target = parts[0], key = ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_TOSTRINGTAG);
    ta_key property = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    /* The builtin tag never names the target's brand (a Date's, an Error's): a proxy has none. */
    ta_binary64 inner = target; /* IsArray asks each target down a chain of proxies. */
    for (const ta_object *nested; (nested = ta_proxy_at(state, inner)) != NULL; inner = nested->value.proxy.target)
        if (ta_tag_kind(nested->value.proxy.handler.bits) == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform 'IsArray' on a proxy that has been revoked");
    const char *name = ta_tag_kind(inner.bits) == TA_ARRAY ? "Array" : ta_callable(target) ? "Function" : "Object";
    *answer.started = true;
    if (!ta_ascii_value(state, ta_text(name))) return false;
    while (ta_tag_kind(trap.bits) == TA_VOID && ta_proxy_at(state, target)) { /* A proxy target's [[Get]], the receiver kept. */
        if (!ta_proxy_parts(state, target, parts) || !ta_trap_of(state, (ta_trap_name){parts[1], TA_TRAP_KEY_GET}, &trap)) return false;
        target = parts[0];
    }
    if (ta_tag_kind(trap.bits) == TA_VOID) { /* The target's [[Get]] with the proxy as receiver: the same value but for an accessor. */
        if (!ta_forward_allowed(state, target, &property)) return false;
        ta_binary64 lookup = target;
        if (ta_tag_kind(target.bits) == TA_FUNCTION) {
            uint8_t callable = ta_function_info(state, target).callable_kind;
            if ((callable == TA_JS_GENERATOR || callable == TA_JS_ASYNC || callable == TA_JS_ASYNC_GENERATOR) &&
                !ta_function_properties(state, &lookup)) return false;
        }
        uint64_t custom = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){lookup, &property}, &custom);
        return ta_tag_return(state, (ta_binary64){.bits = custom});
    }
    bool fixed;
    if (!ta_trap_fixed(state, (ta_key_query){target, &property}, &fixed)) return false;
    if (fixed) return ta_unsupported(state, "Object.prototype.toString over a Proxy whose target fixes @@toStringTag (its trap's answer is not checked)");
    if (!ta_push_slot(state, target) || !ta_push_slot(state, key) || !ta_push_slot(state, proxy) ||
        !ta_enter_trap(state, &(ta_accessor_call){.receiver = parts[1], .target = trap, .trap = TA_TRAP_GET})) return false;
    ta_frame_top(state)->return_mode = TA_RETURN_TAG;
    return true;
}

/* A descriptor (or undefined) as the answer of an own test: present, or present and enumerable. */
static bool ta_own_answer(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 descriptor)
{
    bool present = ta_tag_kind(descriptor.bits) == TA_RECORD, answer = present;
    if (present && (mode == TA_RETURN_ENUMERABLE || mode == TA_RETURN_ENUMERABLE_VALUE))
        answer = ta_field_true(state, descriptor, TA_FIELD_ENUMERABLE);
    return mode == TA_RETURN_OWNED || mode == TA_RETURN_ENUMERABLE ? ta_push(state, answer) : ta_push_slot(state, ta_pack_value(TA_BOOLEAN, answer));
}

bool ta_proxy_own_test(ta_tinyscript_executor *state, const ta_own_route *route)
{
    uint32_t frames = state->frame_count;
    if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_push_slot(state, ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR)) ||
        !ta_push_slot(state, route->proxy) || !ta_push_slot(state, route->name) || !ta_push(state, 2) ||
        !ta_call_native(state, (ta_native_frame){.width = 2, .counted = true})) return false;
    if (state->frame_count > frames) { /* The trap's frame answers when it returns. */
        ta_frame_at(state, frames)->return_mode = route->mode;
        return true;
    }
    return ta_own_answer(state, route->mode, ta_pop_slot(state));
}

/* Reflect.set's set trap or Reflect.deleteProperty's deleteProperty trap returned (the mode's trap,
 * whether it is checked): false where it answered falsish (no invariant applies), else true, a checked
 * trap's invariant holding first. */
static bool ta_reflect_trap_return(ta_tinyscript_executor *state, unsigned mode, ta_binary64 value)
{
    bool checked = (mode & TA_TRAP_CHECKED) != 0, set = (mode & ~(unsigned)TA_TRAP_CHECKED) == TA_RETURN_REFLECT_SET;
    if ((mode & ~(unsigned)TA_TRAP_CHECKED) == TA_RETURN_REFLECT_HAS) { /* A false answer is checked too. */
        bool tested = checked ? ta_checked_trap_return(state, TA_TRAP_HAS, value) :
            ta_push_slot(state, value) && ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH);
        return tested && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state) != 0));
    }
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    if (ta_pop(state) == 0) {
        ta_drop(state, (set ? 1u : 0u) + (checked ? 2u : 0u)); /* A set's value, and a checked trap's target and key. */
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    }
    if (checked && !ta_checked_trap_return(state, set ? TA_TRAP_SET : TA_TRAP_DELETE, value)) return false;
    if (set || checked) ta_drop(state, 1); /* The saved value, or the answer the check pushed. */
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
}

bool ta_proxy_reflect_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name)
{
    ta_binary64 level[3], key;
    ta_key property;
    if (!ta_property_key(state, name, &property) || !ta_delete_level(state, proxy, level)) return false;
    if (ta_tag_kind(level[2].bits) == TA_VOID)
        return ta_reflect_property(state, (ta_reflect_call){TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY, {(const ta_binary64[]){level[0], name}, 2}}, NULL);
    /* Always checked, as ta_proxy_delete's. */
    ta_binary64 target = level[0];
    if (!ta_checked_target(state, &target) || !ta_trap_key(state, name, &key)) return false;
    unsigned checked = TA_TRAP_CHECKED;
    if (!ta_push_slot(state, level[0]) || !ta_push_slot(state, key) ||
        !ta_enter_trap(state, &(ta_accessor_call){.receiver = level[1], .target = level[2], .trap = (uint8_t)(TA_TRAP_DELETE | checked)})) return false;
    ta_frame_top(state)->return_mode = (uint8_t)(TA_RETURN_REFLECT_DELETE | checked);
    return true;
}

/* An Object or Reflect method's answer once its trap's invariant holds: Reflect's boolean, or
 * Object's proxy, saved at the bottom, for which a false answer is a TypeError. */
static bool ta_method_answer(ta_tinyscript_executor *state, unsigned mode, bool answer)
{
    if (mode != TA_RETURN_PREVENT_OBJECT && mode != TA_RETURN_REPARENT_OBJECT && mode != TA_RETURN_DEFINE_OBJECT)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, answer));
    ta_binary64 proxy = ta_pop_slot(state);
    if (answer) return ta_push_slot(state, proxy);
    return ta_language_error(state, TA_ERROR_TYPEERROR, mode == TA_RETURN_PREVENT_OBJECT ? "'preventExtensions' on proxy: trap returned falsish" :
        mode == TA_RETURN_REPARENT_OBJECT ? "'setPrototypeOf' on proxy: trap returned falsish" : "'defineProperty' on proxy: trap returned falsish");
}

/* A descriptor object and the target's own property's, both made by FromPropertyDescriptor. */
typedef struct { ta_binary64 descriptor, current; } ta_descriptor_pair;

/* IsCompatiblePropertyDescriptor (10.1.6.2) against a present property: what
 * ValidateAndApplyPropertyDescriptor refuses for a property that is not configurable. */
static bool ta_compatible_descriptor(ta_tinyscript_executor *state, ta_descriptor_pair pair, bool *compatible)
{
    ta_binary64 asked = pair.descriptor, current = pair.current;
    *compatible = false;
    if (!ta_field_true(state, current, TA_FIELD_CONFIGURABLE)) {
        if (ta_field_true(state, asked, TA_FIELD_CONFIGURABLE)) return true;
        if (ta_descriptor_has(state, asked, TA_FIELD_ENUMERABLE) &&
            ta_field_true(state, asked, TA_FIELD_ENUMERABLE) != ta_field_true(state, current, TA_FIELD_ENUMERABLE)) return true;
        bool held = ta_descriptor_has(state, current, TA_FIELD_GET) || ta_descriptor_has(state, current, TA_FIELD_SET);
        bool accessor = ta_descriptor_has(state, asked, TA_FIELD_GET) || ta_descriptor_has(state, asked, TA_FIELD_SET);
        bool data = ta_descriptor_has(state, asked, TA_FIELD_VALUE) || ta_descriptor_has(state, asked, TA_FIELD_WRITABLE);
        if ((accessor && !held) || (data && held)) return true;
        if (!held && !ta_field_true(state, current, TA_FIELD_WRITABLE) && ta_field_true(state, asked, TA_FIELD_WRITABLE)) return true;
        /* What a fixed property keeps: an accessor's functions, or a read-only data property's value. */
        static const int32_t kept[] = {TA_FIELD_GET, TA_FIELD_SET, TA_FIELD_VALUE};
        unsigned first = held ? 0 : 2, last = held ? 2 : ta_field_true(state, current, TA_FIELD_WRITABLE) ? 2 : 3;
        for (unsigned i = first; i < last; ++i) {
            int32_t field = kept[i];
            if (!ta_descriptor_has(state, asked, field)) continue;
            if (!ta_same_value(state, ta_descriptor_field(state, asked, field), ta_descriptor_field(state, current, field))) return false;
            if (ta_pop_slot(state).bits != ta_pack_value(TA_BOOLEAN, 1).bits) return true;
        }
    }
    *compatible = true;
    return true;
}

/* defineProperty's invariant (10.5.6, steps 10 to 16) once its trap answered true: the target's own
 * property and extensibility must allow the definition the trap reports. */
static bool ta_define_return(ta_tinyscript_executor *state, ta_descriptor_pair saved, ta_binary64 key)
{
    ta_binary64 target = saved.current, asked = saved.descriptor;
    bool extensible;
    if (!ta_checked_target(state, &target) || !ta_target_extensible(state, target, &extensible)) return false;
    if (!ta_push_slot(state, asked) || /* Kept while the target's descriptor is made. */
        !ta_descriptors(state, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, (ta_property_query){target, key})) return false;
    ta_binary64 current = ta_pop_slot(state);
    asked = ta_pop_slot(state);
    bool fixing = ta_descriptor_has(state, asked, TA_FIELD_CONFIGURABLE) && !ta_field_true(state, asked, TA_FIELD_CONFIGURABLE);
    if (ta_tag_kind(current.bits) != TA_RECORD) {
        if (!extensible) return ta_language_error(state, TA_ERROR_TYPEERROR, "'defineProperty' on proxy: trap returned truish for adding a property to a target that is not extensible");
        if (fixing) return ta_language_error(state, TA_ERROR_TYPEERROR, "'defineProperty' on proxy: trap returned truish for a non-configurable property the target does not have");
        return true;
    }
    bool compatible;
    if (!ta_compatible_descriptor(state, (ta_descriptor_pair){asked, current}, &compatible)) return false;
    bool configurable = ta_field_true(state, current, TA_FIELD_CONFIGURABLE);
    bool data = !ta_descriptor_has(state, current, TA_FIELD_GET) && !ta_descriptor_has(state, current, TA_FIELD_SET);
    if (!compatible || (fixing && configurable) || (data && !configurable && ta_field_true(state, current, TA_FIELD_WRITABLE) &&
        ta_descriptor_has(state, asked, TA_FIELD_WRITABLE) && !ta_field_true(state, asked, TA_FIELD_WRITABLE)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "'defineProperty' on proxy: trap returned truish for a definition the target's property does not allow");
    return true;
}

/* The trap's result of an Object or Reflect method (TA_RETURN_EXTENSIBLE to TA_RETURN_DEFINE_OBJECT):
 * ToBoolean, then the invariant of 10.5.3 (isExtensible), 10.5.4 (preventExtensions), 10.5.2
 * (setPrototypeOf) or 10.5.6 (defineProperty) against the target saved below the frame. */
static bool ta_method_trap_return(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 value)
{
    bool define = mode == TA_RETURN_DEFINE || mode == TA_RETURN_DEFINE_OBJECT;
    bool reparent = mode == TA_RETURN_REPARENT || mode == TA_RETURN_REPARENT_OBJECT;
    ta_binary64 descriptor = define ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0);
    ta_binary64 extra = define || reparent ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0), target = ta_pop_slot(state);
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    bool answer = ta_pop(state) != 0, extensible;
    if (mode == TA_RETURN_EXTENSIBLE) {
        if (!ta_target_extensible(state, target, &extensible)) return false;
        if (answer != extensible) return ta_language_error(state, TA_ERROR_TYPEERROR, "'isExtensible' on proxy: trap result does not reflect extensibility of proxy target");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, answer));
    }
    if (!answer) return ta_method_answer(state, mode, false);
    if (define) return ta_define_return(state, (ta_descriptor_pair){descriptor, target}, extra) && ta_method_answer(state, mode, true);
    if (!ta_target_extensible(state, target, &extensible)) return false;
    if (!reparent) { /* preventExtensions answering true leaves the target not extensible. */
        if (extensible) return ta_language_error(state, TA_ERROR_TYPEERROR, "'preventExtensions' on proxy: trap returned truish but the proxy target is extensible");
        return ta_method_answer(state, mode, true);
    }
    if (extensible) return ta_method_answer(state, mode, true);
    ta_binary64 parent; /* A target that is not extensible keeps its prototype. */
    if (!ta_checked_target(state, &target) || !ta_parent_of(state, target, &parent)) return false;
    if (parent.bits != extra.bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "'setPrototypeOf' on proxy: trap returned truish for setting a new prototype on a target that is not extensible");
    return ta_method_answer(state, mode, true);
}

bool ta_proxy_object_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation, ta_proxy_answer answer)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_native_arguments args = invocation->args;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), proxy = args.count ? args.values[0] : undefined;
    ta_binary64 second = args.count > 1 ? args.values[1] : undefined, third = args.count > 2 ? args.values[2] : undefined;
    bool reflect = id == TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE || id == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS ||
        id == TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF || id == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY;
    bool extensible = id == TA_NATIVE_STATIC_OBJECT_ISEXTENSIBLE || id == TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE;
    bool prevent = id == TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS || id == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS;
    bool reparent = id == TA_NATIVE_STATIC_OBJECT_SETPROTOTYPEOF || id == TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF;
    bool define = !extensible && !prevent && !reparent;
    *answer.started = false;
    /* The arguments are converted before the trap is read: the prototype checked, the key and the
     * descriptor made. */
    uint8_t kind = ta_tag_kind(second.bits);
    if (reparent && kind != TA_NULL && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Object prototype may only be an Object or null");
    if (reparent) {
        /* A trap read through an accessor or a proxy handler, or a proxy target whose [[IsExtensible]] and
         * [[GetPrototypeOf]] the check calls: the whole [[SetPrototypeOf]] on the listing driver. */
        ta_binary64 parts[2];
        if (!ta_proxy_parts(state, proxy, parts)) return false;
        bool driven = ta_proxy_object(state, parts[0]) || ta_proxy_object(state, parts[1]);
        if (!driven) {
            ta_key name = ta_static_trap_key(TA_TRAP_KEY_SET_PROTOTYPE);
            uint64_t raw = ta_tag_prefix(TA_VOID);
            ta_chain_lookup(state, (ta_key_query){parts[1], &name}, &raw);
            driven = ta_tag_kind(raw) == TA_ACCESSOR;
        }
        if (driven)
            return ta_listing_start(state, &(ta_listing_request){.proxy = proxy, .key = second, .value = ta_pack_value(TA_BOOLEAN, !reflect),
                .kind = TA_LISTING_REPARENT, .base = state->hot.value_count}, answer.started);
    }
    ta_descriptor_input input = {0};
    ta_binary64 key = undefined;
    if (define && (!ta_trap_key(state, second, &key) || !ta_to_descriptor(state, third, &input))) return false;
    if (reflect && !reparent && ta_proxy_handled_by_proxy(state, proxy)) {
        /* Its trap read from a proxy handler is that handler's get trap: on the listing driver. */
        ta_binary64 descriptor = undefined; /* A copy of the descriptor read, as the trap would get. */
        if (define) {
            if (!ta_descriptor_object(state, &input)) return false;
            descriptor = ta_pop_slot(state);
        }
        return ta_listing_start(state, &(ta_listing_request){.proxy = proxy, .key = key, .value = descriptor,
            .target = {.number = id}, .kind = TA_LISTING_FORWARD, .base = state->hot.value_count}, answer.started);
    }
    ta_trap_name_id name = extensible ? TA_TRAP_KEY_IS_EXTENSIBLE : prevent ? TA_TRAP_KEY_PREVENT_EXTENSIONS :
        reparent ? TA_TRAP_KEY_SET_PROTOTYPE : TA_TRAP_KEY_DEFINE_PROPERTY;
    /* With no trap the target's method runs: down a chain of proxies to the first handler with one. */
    ta_binary64 level[3], current = proxy;
    for (;;) {
        if (!ta_proxy_parts(state, current, level) || !ta_trap_of(state, (ta_trap_name){level[1], name}, &level[2])) return false;
        if (ta_tag_kind(level[2].bits) != TA_VOID || !ta_proxy_at(state, level[0])) break;
        current = level[0];
    }
    if (ta_tag_kind(level[2].bits) == TA_VOID) { /* The last target's method runs: the caller's. */
        *answer.object = level[0];
        return true;
    }
    uint8_t mode = extensible ? TA_RETURN_EXTENSIBLE : prevent ? (reflect ? TA_RETURN_PREVENT : TA_RETURN_PREVENT_OBJECT) :
        reparent ? (reflect ? TA_RETURN_REPARENT : TA_RETURN_REPARENT_OBJECT) : reflect ? TA_RETURN_DEFINE : TA_RETURN_DEFINE_OBJECT;
    /* Saved for the check (a copy of the descriptor the trap may change), then the trap's arguments. */
    if ((!reflect && !extensible && !ta_push_slot(state, proxy)) || !ta_push_slot(state, level[0])) return false;
    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass == 1 && !ta_push_slot(state, level[0])) return false;
        if ((reparent && !ta_push_slot(state, second)) || (define && (!ta_push_slot(state, key) || !ta_descriptor_object(state, &input)))) return false;
    }
    uint8_t arity = define ? 3 : reparent ? 2 : 1;
    if (!ta_enter_trap(state, &(ta_accessor_call){.receiver = level[1], .target = level[2], .trap = mode, .arity = arity})) return false;
    *answer.started = true;
    return true;
}

__attribute__((noinline, cold)) bool ta_trap_return(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 value)
{
    if (mode >= TA_RETURN_OWNED && mode <= TA_RETURN_ENUMERABLE_VALUE) return ta_own_answer(state, mode, value);
    if (mode == TA_RETURN_PROTOTYPE) return ta_prototype_return(state, value);
    if (mode == TA_RETURN_TAG) return ta_tag_return(state, value);
    if (mode == TA_RETURN_SPREAD) return ta_tag_kind(value.bits) == TA_RECORD || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode >= TA_RETURN_EXTENSIBLE && mode <= TA_RETURN_DEFINE_OBJECT) return ta_method_trap_return(state, mode, value);
    unsigned unchecked = mode & ~(unsigned)TA_TRAP_CHECKED;
    if (unchecked == TA_RETURN_REFLECT_SET || unchecked == TA_RETURN_REFLECT_DELETE || unchecked == TA_RETURN_REFLECT_HAS)
        return ta_reflect_trap_return(state, mode, value);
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
