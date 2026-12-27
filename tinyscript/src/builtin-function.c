/* Built-in functions and classes: closures and cells, bound functions, function objects'
 * properties, constructors and receivers, class linking, fields and methods. */
#include "builtin.h"

uint32_t ta_function_target(const ta_tinyscript_executor *state, double ref)
{
    if (ref >= 0) return ta_guest_function_reference(state, ref) ? (uint32_t)ref : 0;
    const ta_closure *closure = ta_closure_at(state, ref); /* The common negative reference first. */
    if (closure) return closure->count == closure->capacity ? closure->function : 0;
    if (ta_bound_at(state, ta_pack_value(TA_FUNCTION, ref))) return 1; /* Native forwarding table slot. */
    return ta_proxy_object(state, ta_pack_value(TA_FUNCTION, ref)) ? 1 : 0; /* A callable Proxy forwards there too. */
}

bool ta_guest_function_value(const ta_tinyscript_executor *state, double ref)
{
    return ta_function_target(state, ref) != 0 || ta_linked_function(state, ta_pack_value(TA_FUNCTION, ref), NULL);
}

bool ta_closure_operation(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_CELL_NEW)
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CELL,
            .value.cell = ta_pop_slot(state).bits});
    if (intrinsic == TA_INTRINSIC_CELL_READ || intrinsic == TA_INTRINSIC_CELL_WRITE || intrinsic == TA_INTRINSIC_CELL_INIT) {
        uint64_t value = intrinsic != TA_INTRINSIC_CELL_READ ? ta_pop_slot(state).bits : 0;
        ta_object *obj = ta_cell_at(state, ta_pop(state));
        if (!obj) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (obj->value.cell == ta_tag_prefix(0) && intrinsic != TA_INTRINSIC_CELL_INIT)
            return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Binding is uninitialized");
        if (obj->value.cell != ta_tag_prefix(0) && intrinsic == TA_INTRINSIC_CELL_INIT)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (intrinsic == TA_INTRINSIC_CELL_READ) return ta_push_slot(state, (ta_binary64){.bits = obj->value.cell});
        obj->value.cell = value;
        return true;
    }
    uint32_t index = (uint32_t)(int32_t)ta_pop(state);
    if (intrinsic == TA_INTRINSIC_CLOSURE_VALUE) {
        /* cell_read(closure_cell(function, index)): the same traps, and the same ReferenceError for
         * an uninitialized binding. */
        ta_binary64 function = ta_pop_slot(state);
        const ta_closure *closure = ta_tag_kind(function.bits) == TA_FUNCTION ? ta_closure_at(state, ta_unpack_scalar(function)) : NULL;
        const ta_object *obj = closure && index < closure->count ? ta_cell_at(state, closure->cells[index]) : NULL;
        if (!obj) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (obj->value.cell == ta_tag_prefix(0)) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Binding is uninitialized");
        return ta_push_slot(state, (ta_binary64){.bits = obj->value.cell});
    }
    if (intrinsic == TA_INTRINSIC_CLOSURE_NEW) {
        double function = ta_pop(state);
        if (!ta_guest_function_reference(state, function) || index > TA_MAX_LOCALS)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_closure *closure = ta_allocate(ta_heap_arena(state), sizeof *closure + index * sizeof(uint32_t), _Alignof(ta_closure));
        if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *closure = (ta_closure){.function = (uint32_t)function, .capacity = index};
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CLOSURE, .value.closure = closure});
    }
    ta_binary64 value = ta_pop_slot(state);
    bool append = intrinsic == TA_INTRINSIC_CLOSURE_CAPTURE;
    if (!append && ta_tag_kind(value.bits) != TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double ref = append ? value.number : ta_unpack_scalar(value);
    ta_closure *closure = ta_closure_at(state, ref);
    if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (append) {
        if (closure->count >= closure->capacity || !ta_cell_at(state, index)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        closure->cells[closure->count++] = index;
        return ta_push(state, ref);
    }
    return index < closure->count ? ta_push(state, closure->cells[index]) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* A function's length and name properties. */
typedef struct { ta_binary64 length, name; } ta_function_label;

static bool ta_function_header(ta_tinyscript_executor *state, ta_record *record, ta_function_label header)
{
    ta_binary64 length = header.length, name = header.name;
    ta_key size = ta_fixed_key(TA_FIELD_LENGTH), label = ta_fixed_key(TA_FIELD_NAME);
    size.read_only = label.read_only = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = size, .value = length}) && ta_hidden_field(state, record, (ta_property_entry){.key = label, .value = name});
}

/* A built-in function with state, as CreateBuiltinFunction(closure, length, name, prototype) makes
 * one: a bound function over a native, its state the bound receiver and arguments, its own length
 * and name as given (never "bound "), over prototype. */
typedef struct { uint32_t native; ta_native_arguments bound; ta_function_label label; ta_binary64 prototype; } ta_builtin_closure;

/* A closure's length as given, and its name "". */
static ta_function_label ta_unnamed(double length)
{
    return (ta_function_label){.length = ta_pack_value(TA_NUMBER, length), .name = ta_pack_value(TA_STRING, INT32_MIN)};
}

static bool ta_make_builtin_closure(ta_tinyscript_executor *state, const ta_builtin_closure *closure)
{
    ta_binary64 target = ta_pack_value(TA_NATIVE, closure->native);
    ta_native_arguments args = closure->bound;
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    record->prototype = closure->prototype;
    if (!ta_function_header(state, record, closure->label)) return false;
    uint32_t count = args.count ? args.count - 1 : 0;
    ta_bound_function *f = ta_allocate(ta_heap_arena(state), sizeof *f + count * sizeof *f->arguments, _Alignof(ta_bound_function));
    if (!f) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *f = (ta_bound_function){target, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), record->identity, count};
    for (uint32_t i = 0; i < count; ++i) f->arguments[i] = args.values[i + 1];
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_BOUND_FUNCTION, .value.bound = f})) return false;
    return ta_push_slot(state, ta_pack_value(TA_FUNCTION, ta_pop(state)));
}

/* A Proxy revocation function (28.2.2.1.1): length 0, over PROXY_REVOKE. */
static bool ta_make_revoker(ta_tinyscript_executor *state, ta_native_arguments args)
{
    return ta_make_builtin_closure(state, &(ta_builtin_closure){TA_NATIVE_PROXY_REVOKE, args, ta_unnamed(0), ta_function_proto_ref()});
}

/* A promise's resolving functions (27.2.1.3): resolve and reject, length 1, each bound to the pair's
 * record [promise, alreadyResolved], which they share. Pushes [resolve, reject]'s two values. */
bool ta_make_resolving_functions(ta_tinyscript_executor *state, ta_binary64 pair)
{
    ta_binary64 prototype = ta_function_proto_ref();
    return ta_make_builtin_closure(state, &(ta_builtin_closure){TA_NATIVE_PROMISE_RESOLVE_FUNCTION, {&pair, 1}, ta_unnamed(1), prototype}) &&
        ta_make_builtin_closure(state, &(ta_builtin_closure){TA_NATIVE_PROMISE_REJECT_FUNCTION, {&pair, 1}, ta_unnamed(1), prototype});
}

bool ta_make_promise_closure(ta_tinyscript_executor *state, const ta_promise_closure *closure)
{
    return ta_make_builtin_closure(state, &(ta_builtin_closure){closure->native, {&closure->receiver, 1}, ta_unnamed(closure->length),
        ta_function_proto_ref()});
}

/* Its length and name as SetFunctionLength and SetFunctionName define them: read-only, not
 * enumerable, configurable. */
bool ta_make_wrapped_function(ta_tinyscript_executor *state, const ta_wrapped_creation *wrapped)
{
    return ta_make_builtin_closure(state, &(ta_builtin_closure){TA_NATIVE_WRAPPED_FUNCTION_CALL, {&wrapped->slots, 1},
        {.length = wrapped->length, .name = wrapped->name}, wrapped->prototype});
}

/* A guest realm's function object for a native (ta_realm_native), made while that realm is current,
 * so its record is the realm's. Pushes it. */
bool ta_make_realm_native(ta_tinyscript_executor *state, uint32_t native, uint32_t realm)
{
    ta_binary64 target = ta_pack_value(TA_NATIVE, native), backing = target;
    if (!ta_function_properties(state, &backing)) return false;
    ta_bound_function *f = ta_allocate(ta_heap_arena(state), sizeof *f, _Alignof(ta_bound_function));
    if (!f) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *f = (ta_bound_function){target, ta_pack_value(TA_NATIVE, TA_REALM_NATIVE_MARK + realm), (uint32_t)ta_unpack_scalar(backing), 0};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_BOUND_FUNCTION, .value.bound = f})) return false;
    return ta_push_slot(state, ta_pack_value(TA_FUNCTION, ta_pop(state)));
}

bool ta_make_bound(ta_tinyscript_executor *state, ta_binary64 target, ta_native_arguments args)
{
    if (!ta_callable(target)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Bind requires a callable");
    if (target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_PROXY_REVOKE).bits) /* Proxy.revocable's revoker: length 0, name "". */
        return ta_make_revoker(state, args);
    /* A guest realm's built-in reaches bind as its native (the realm's call unwraps a receiver of its
     * own realm): the bound function keeps the realm's function object, so a call runs it there. */
    if (ta_tag_kind(target.bits) == TA_NATIVE && ta_running_realm(state)) {
        if (!ta_push_realm_native(state, (uint32_t)target.bits)) return false;
        target = ta_pop_slot(state);
    }
    ta_binary64 backing = target;
    if (!ta_function_properties(state, &backing)) return false;
    const ta_record *source = ta_record_at(state, ta_unpack_scalar(backing));
    ta_binary64 value;
    uint32_t count = args.count ? args.count - 1 : 0;
    ta_key size = ta_fixed_key(TA_FIELD_LENGTH), name = ta_fixed_key(TA_FIELD_NAME);
    double length = 0;
    /* Get(Target, "length") and Get(Target, "name") (20.2.3.2 steps 4, 6): a getter is guest code,
     * which bind, a restartable native, journals; elsewhere it is refused. Nothing is made before. */
    static const char accessor[] = "Function.prototype.bind of a function whose length or name is an accessor (a native calls no guest code)";
    ta_binary64 named = {.bits = ta_tag_prefix(TA_VOID)};
    bool sized = ta_record_own(source, &size, &value.bits);
    if (sized && ta_tag_kind(value.bits) == TA_ACCESSOR &&
        !ta_replay_getter(state, &(ta_getter_read){value.bits, target, accessor}, &value)) return false;
    ta_chain_lookup(state, (ta_key_query){target, &name}, &named.bits);
    if (ta_tag_kind(named.bits) == TA_ACCESSOR && !ta_replay_getter(state, &(ta_getter_read){named.bits, target, accessor}, &named)) return false;
    if (sized && ta_tag_kind(value.bits) == TA_NUMBER && value.number > count)
        length = ta_round_integral(TA_OP_F64_TRUNC, value.number) - count;
    return ta_bound_create(state, &(ta_bound_spec){target, ta_parent_ref(state, target), length, named, args});
}

bool ta_bound_create(ta_tinyscript_executor *state, const ta_bound_spec *spec)
{
    ta_binary64 target = spec->target, value = spec->name;
    ta_native_arguments args = spec->args;
    uint32_t count = args.count ? args.count - 1 : 0;
    double length = spec->length;
    uint32_t first = ta_stack_depth(state);
    if (!ta_ascii_value(state, ta_text("bound "))) return false;
    ta_stack_at(state, first)->number = ta_unpack_scalar(*ta_stack_at(state, first));
    if (ta_tag_kind(value.bits) == TA_STRING &&
        !ta_push(state, ta_unpack_scalar(value))) return false;
    if (!ta_join_text_parts(state, first)) return false;
    ta_binary64 label = ta_pop_slot(state);
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    record->prototype = spec->prototype;
    if (!ta_function_header(state, record, (ta_function_label){.length = ta_pack_value(TA_NUMBER, length), .name = label})) return false;
    ta_bound_function *f = ta_allocate(ta_heap_arena(state), sizeof *f + count * sizeof *f->arguments, _Alignof(ta_bound_function));
    if (!f) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *f = (ta_bound_function){target, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), record->identity, count};
    for (uint32_t i = 0; i < count; ++i) f->arguments[i] = args.values[i + 1];
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_BOUND_FUNCTION, .value.bound = f})) return false;
    return ta_push_slot(state, ta_pack_value(TA_FUNCTION, ta_pop(state)));
}

static bool ta_ensure_function_prototype(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_PROTOTYPE)) return true;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *r = ta_new_record_at(state, ta_pop(state));
    ta_key fixed = ta_protocol_key(TA_WELL_KNOWN_HASINSTANCE);
    fixed.read_only = fixed.permanent = true;
    if (!ta_function_header(state, r, (ta_function_label){.length = ta_pack_value(TA_NUMBER, 0), .name = ta_pack_value(TA_STRING, (double)INT32_MIN)}) ||
        !ta_hidden_field(state, r, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_FUNCTION)}) ||
        !ta_hidden_field(state, r, (ta_property_entry){.key = fixed, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (ta_native_method_at(id)->owner != TA_FUNCTION || id == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE ||
            id == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) continue;
        if (!ta_hidden_field(state, r, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    }
    /* caller and arguments (AddRestrictedFunctionProperties, 10.2.4): one accessor whose get and set
     * are %ThrowTypeError%, configurable and not enumerable. */
    ta_binary64 thrower = ta_pack_value(TA_NATIVE, TA_NATIVE_THROW_TYPE_ERROR);
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = {thrower, thrower}})) return false;
    ta_binary64 restricted = ta_pack_value(TA_ACCESSOR, ta_pop(state));
    static const char *const names[] = {"caller", "arguments"};
    for (unsigned at = 0; at < sizeof names / sizeof names[0]; ++at) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(names[at])) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_hidden_field(state, r, (ta_property_entry){.key = key, .value = restricted})) return false;
    }
    ta_set_well_known(state, TA_WELL_KNOWN_FUNCTION_PROTOTYPE, r->identity);
    return true;
}

const ta_record *ta_cached_function_record(const ta_tinyscript_executor *state, ta_binary64 function)
{
    double ref = ta_unpack_scalar(function);
    if (ta_tag_kind(function.bits) == TA_NATIVE) {
        uint32_t native = (uint32_t)function.bits;
        if (native == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE) return ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_PROTOTYPE));
        if (native >= TA_NATIVE_COUNT) return NULL;
        unsigned slot = ta_constructor_slots[native];
        if (slot) return ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + slot));
        ref = -ref; /* Native IDs and positive guest slots share a registry. */
    } else if (ref < 0) {
        const ta_bound_function *bound = ta_bound_at(state, function);
        if (bound) return ta_record_at(state, bound->properties);
        const ta_closure *closure = ta_closure_at(state, ref);
        return closure ? ta_record_at(state, closure->properties) : NULL;
    }
    if (!ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY)) return NULL;
    ta_key key = ta_index_key(ref);
    uint64_t word;
    if (!ta_record_own(ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY)), &key, &word)) return NULL;
    return ta_record_at(state, (uint32_t)word);
}

ta_binary64 ta_function_kind_parent(const ta_tinyscript_executor *state, ta_binary64 function)
{
    uint8_t kind = ta_function_info(state, function).callable_kind;
    /* The registry's index of %GeneratorFunction.prototype%, %AsyncFunction.prototype% and
     * %AsyncGeneratorFunction.prototype% (ta_generator_function_prototype and its kin). */
    double index = kind == TA_JS_GENERATOR ? 1 : kind == TA_JS_ASYNC ? 2 : kind == TA_JS_ASYNC_GENERATOR ? 4 : 0;
    uint64_t word = 0;
    ta_key key = ta_index_key(index);
    if (index != 0 && ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY))
        (void)ta_record_own(ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY)), &key, &word);
    return (ta_binary64){.bits = word};
}

ta_record *ta_get_function_registry(ta_tinyscript_executor *state)
{
    if (!ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY)) {
        if (!ta_new_record(state, NULL, NULL)) return NULL;
        ta_set_well_known(state, TA_WELL_KNOWN_FUNCTION_REGISTRY, (uint32_t)ta_pop(state));
    }
    ta_record *registry = ta_writable_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY)));
    if (!registry) ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return registry;
}

/* %GeneratorPrototype% (ECMA-262 27.5.1), made at its first use over %IteratorPrototype%. The
 * function registry keeps it under index 0, which names no function: a session pays for it only
 * once it has a generator. */
static bool ta_generator_prototype_base(ta_tinyscript_executor *state, ta_binary64 *prototype)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(0);
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    if (!ta_ensure_iterator_species(state, 0) ||
        !ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)), NULL)) return false;
    ta_record *base = ta_new_record_at(state, ta_pop(state));
    static const unsigned methods[] = {TA_NATIVE_GENERATOR_NEXT, TA_NATIVE_GENERATOR_RETURN, TA_NATIVE_GENERATOR_THROW};
    for (size_t i = 0; i < sizeof methods / sizeof methods[0]; ++i)
        if (!ta_hidden_field(state, base, (ta_property_entry){.key = ta_native_key(methods[i]), .value = ta_pack_value(TA_NATIVE, methods[i])})) return false;
    if (!ta_ascii_value(state, ta_text("Generator"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    *prototype = ta_pack_value(TA_RECORD, base->identity);
    registry = ta_get_function_registry(state);
    if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* A guest realm's prototype of a function kind, once registered (making the function object reads
 * it), takes as its constructor the realm's own function object for the kind's constructor, so
 * other.GeneratorFunction !== GeneratorFunction, as other realms' built-ins are (p4-realms). */
static bool ta_realm_kind_constructor(ta_tinyscript_executor *state, ta_binary64 prototype, uint32_t native)
{
    if (!ta_running_realm(state)) return true;
    if (!ta_push_realm_native(state, native)) return false;
    ta_record *record = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(prototype)));
    if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_key back = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    back.read_only = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = back, .value = ta_pop_slot(state)});
}

/* %GeneratorFunction.prototype% (27.3.3), the [[Prototype]] of every generator function: over
 * Function.prototype, its prototype %GeneratorPrototype% (whose constructor it is) and its
 * @@toStringTag "GeneratorFunction". The function registry keeps it under index 1, which names
 * no function either. */
static bool ta_generator_function_prototype(ta_tinyscript_executor *state, ta_binary64 *prototype)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(1);
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    ta_binary64 generator;
    if (!ta_ensure_function_prototype(state) || !ta_generator_prototype_base(state, &generator) ||
        !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *base = ta_new_record_at(state, ta_pop(state));
    base->prototype = ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, ta_running_realm(state));
    ta_key field = ta_fixed_key(TA_FIELD_PROTOTYPE);
    field.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = field, .value = generator}) || !ta_ascii_value(state, ta_text("GeneratorFunction"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    ta_key back = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    back.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = back, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GENERATOR_FUNCTION)})) return false;
    *prototype = ta_pack_value(TA_RECORD, base->identity);
    ta_record *generator_record = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(generator)));
    field = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    field.read_only = true;
    if (!generator_record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_hidden_field(state, generator_record, (ta_property_entry){.key = field, .value = *prototype})) return false;
    registry = ta_get_function_registry(state);
    if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_realm_kind_constructor(state, *prototype, TA_NATIVE_GENERATOR_FUNCTION);
}

/* %AsyncFunction.prototype% (27.7.3), the [[Prototype]] of every async function: over
 * Function.prototype, with its constructor %AsyncFunction% and its @@toStringTag "AsyncFunction". The function registry keeps it
 * under index 2, which names no function. */
static bool ta_async_function_prototype(ta_tinyscript_executor *state, ta_binary64 *prototype)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(2);
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    if (!ta_ensure_function_prototype(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *base = ta_new_record_at(state, ta_pop(state));
    base->prototype = ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, ta_running_realm(state));
    if (!ta_ascii_value(state, ta_text("AsyncFunction"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    ta_key back = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    back.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = back, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ASYNC_FUNCTION)})) return false;
    *prototype = ta_pack_value(TA_RECORD, base->identity);
    registry = ta_get_function_registry(state);
    if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_realm_kind_constructor(state, *prototype, TA_NATIVE_ASYNC_FUNCTION);
}

/* %AsyncGeneratorPrototype% (27.6.1), over %AsyncIteratorPrototype% (27.1.3), whose @@asyncIterator
 * returns its receiver: next, return and throw and the tag "AsyncGenerator". The function registry
 * keeps it under index 3, which names no function. */
static bool ta_async_generator_prototype_base(ta_tinyscript_executor *state, ta_binary64 *prototype)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(3);
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double iterator = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, iterator), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ASYNCITERATOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ASYNC_ITERATOR)}) ||
        !ta_hidden_field(state, ta_new_record_at(state, iterator), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ASYNCDISPOSE),
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ASYNC_ITERATOR_ASYNC_DISPOSE)}) ||
        !ta_new_record(state, ta_record_at(state, iterator), NULL)) return false;
    ta_record *base = ta_new_record_at(state, ta_pop(state));
    for (unsigned id = TA_NATIVE_ASYNC_GENERATOR_NEXT; id <= TA_NATIVE_ASYNC_GENERATOR_THROW; ++id)
        if (!ta_hidden_field(state, base, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    if (!ta_ascii_value(state, ta_text("AsyncGenerator"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    *prototype = ta_pack_value(TA_RECORD, base->identity);
    registry = ta_get_function_registry(state);
    if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* %AsyncGeneratorFunction.prototype% (27.4.3): over Function.prototype, its prototype
 * %AsyncGeneratorPrototype% (whose constructor it is) and its tag. Registry index 4. */
static bool ta_async_generator_function_prototype(ta_tinyscript_executor *state, ta_binary64 *prototype)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(4);
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    ta_binary64 generator;
    if (!ta_ensure_function_prototype(state) || !ta_async_generator_prototype_base(state, &generator) ||
        !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *base = ta_new_record_at(state, ta_pop(state));
    base->prototype = ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, ta_running_realm(state));
    ta_key field = ta_fixed_key(TA_FIELD_PROTOTYPE);
    field.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = field, .value = generator}) || !ta_ascii_value(state, ta_text("AsyncGeneratorFunction"))) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    ta_key back = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    back.read_only = true;
    if (!ta_hidden_field(state, base, (ta_property_entry){.key = back, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ASYNC_GENERATOR_FUNCTION)})) return false;
    *prototype = ta_pack_value(TA_RECORD, base->identity);
    ta_record *generator_record = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(generator)));
    field = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    field.read_only = true;
    if (!generator_record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_hidden_field(state, generator_record, (ta_property_entry){.key = field, .value = *prototype})) return false;
    registry = ta_get_function_registry(state);
    if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_realm_kind_constructor(state, *prototype, TA_NATIVE_ASYNC_GENERATOR_FUNCTION);
}

/* Whether a value is %AsyncFunction%, %GeneratorFunction% or %AsyncGeneratorFunction%: constructors
 * that compile source text: a call or construct reaches ta_dynamic_function (native.c); any other way
 * to run one refuses (ta_refuse_source_constructor). */
bool ta_source_constructor(ta_binary64 value)
{
    uint32_t id = (uint32_t)value.bits;
    return ta_tag_kind(value.bits) == TA_NATIVE && id >= TA_NATIVE_ASYNC_FUNCTION && id <= TA_NATIVE_ASYNC_GENERATOR_FUNCTION;
}

bool ta_refuse_source_constructor(ta_tinyscript_executor *state)
{
    return ta_unsupported(state, "compiling source text through AsyncFunction, GeneratorFunction or AsyncGeneratorFunction "
                                 "other than by a call");
}

/* The prototype one of those three constructors holds. */
static bool ta_function_kind_prototype(ta_tinyscript_executor *state, unsigned native, ta_binary64 *prototype)
{
    if (native == TA_NATIVE_ASYNC_FUNCTION) return ta_async_function_prototype(state, prototype);
    if (native == TA_NATIVE_GENERATOR_FUNCTION) return ta_generator_function_prototype(state, prototype);
    return ta_async_generator_function_prototype(state, prototype);
}

/* Ordinary closures have no spare cell. Only a source method containing a
 * lexical super property reserves one, filled once at its definition site. */
bool ta_install_home(ta_tinyscript_executor *state, ta_binary64 method, ta_binary64 home)
{
    if (ta_tag_kind(method.bits) != TA_FUNCTION || ta_unpack_scalar(method) >= 0) return true;
    ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(method));
    if (!closure || !closure->count) return true;
    ta_object *last = ta_cell_at(state, closure->cells[closure->count - 1]);
    if (!last) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (last->value.cell == ta_unbound_home()) last->value.cell = home.bits;
    return true;
}

/* Positive references are stable image table slots shared across calls in a
 * realm. A closure holds its own property record, so two evaluations of the
 * same source function never share writes or constructor prototypes. */
static bool ta_guest_function_record(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    double ref = ta_unpack_scalar(*receiver);
    if (!ta_guest_function_value(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_guest_function function = ta_function_info(state, *receiver);
    if (!function.callable_kind) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_closure *closure = ref < 0 ? ta_closure_at(state, ref) : NULL;
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    record->prototype = ta_realm_intrinsic(state, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE, ta_running_realm(state));
    if (!ta_function_header(state, record, (ta_function_label){.length = ta_pack_value(TA_NUMBER, function.source_arity), .name = ta_pack_value(TA_STRING, function.name)}))
        return false;
    if (function.callable_kind >= TA_JS_CONSTRUCTOR) {
        ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = receiver->bits};
        constructor.key.hidden = true;
        if (!ta_new_record(state, ta_object_prototype(state), &constructor)) return false;
        ta_binary64 prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        if (function.callable_kind >= TA_JS_CLASS && !ta_install_home(state, *receiver, prototype)) return false;
        if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_fixed_attributes(TA_FIELD_PROTOTYPE, function.callable_kind < TA_JS_CLASS, false), .value = prototype})) return false;
    } else if (function.callable_kind == TA_JS_GENERATOR || function.callable_kind == TA_JS_ASYNC_GENERATOR) {
        /* A generator function's prototype: writable, neither enumerable nor configurable, over
         * %GeneratorPrototype% (an async one's over %AsyncGeneratorPrototype%) and with no
         * constructor (27.3.4.3, 27.4.4.3). */
        bool async = function.callable_kind == TA_JS_ASYNC_GENERATOR;
        ta_binary64 base;
        if (!(async ? ta_async_generator_prototype_base(state, &base) : ta_generator_prototype_base(state, &base)) ||
            !ta_new_record(state, ta_record_at(state, ta_unpack_scalar(base)), NULL))
            return false;
        ta_binary64 prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_fixed_attributes(TA_FIELD_PROTOTYPE, true, false), .value = prototype})) return false;
        if (!(async ? ta_async_generator_function_prototype(state, &prototype) : ta_generator_function_prototype(state, &prototype)))
            return false;
        record->prototype = prototype;
    } else if (function.callable_kind == TA_JS_ASYNC) {
        ta_binary64 prototype; /* An async function has no prototype property (27.7.4). */
        if (!ta_async_function_prototype(state, &prototype)) return false;
        record->prototype = prototype;
    }
    ta_binary64 backing = ta_pack_value(TA_RECORD, record->identity);
    if (closure) closure->properties = record->identity;
    else {
        ta_record *registry = ta_get_function_registry(state);
        if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = ta_index_key(ref), .value = backing.bits}, ta_heap_arena(state)))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    *receiver = backing;
    return true;
}

/* A guest function's record is made in its realm (p4-realms): its prototypes are that realm's. */
static bool ta_guest_function_properties(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    uint32_t caller;
    if (!ta_enter_function_realm(state, *receiver, &caller)) return false;
    bool made = ta_guest_function_record(state, receiver);
    return ta_leave_function_realm(state, caller) && made;
}

/* A collection constructor's prototype (d-image-heap): an ordinary record over
 * Object.prototype holding the brand's methods, its iterator and its tag. Instances
 * still find their methods through the brand table; the record is what code that
 * names the prototype sees, and the parent Object.getPrototypeOf reports. */
static bool ta_collection_prototype(ta_tinyscript_executor *state, unsigned kind, unsigned native)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *record = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == kind && !ta_hidden_field(state, record, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    unsigned iterator = kind == TA_MAP ? TA_NATIVE_PROTO_MAP_ENTRIES : kind == TA_SET ? TA_NATIVE_PROTO_SET_VALUES : 0;
    if (iterator && !ta_hidden_field(state, record, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, iterator)}))
        return false;
    if (iterator) {
        /* Set.prototype.keys is Set.prototype.values; size is an accessor whose getter checks the brand. */
        ta_key key;
        if (kind == TA_SET && (!ta_ascii_value(state, ta_text("keys")) || !ta_property_key(state, ta_pop_slot(state), &key) ||
                               !ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_SET_VALUES)})))
            return false;
        ta_accessor_descriptor size = {ta_pack_value(TA_NATIVE, kind == TA_MAP ? TA_NATIVE_GET_MAP_SIZE : TA_NATIVE_GET_SET_SIZE),
                                       ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text("size")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = size}) ||
            !ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
            return false;
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = tag, .value = ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native)}) &&
        ta_push(state, handle);
}

unsigned ta_well_known_family(unsigned id)
{
    if (id <= TA_WELL_KNOWN_CONSTRUCTOR || id - TA_WELL_KNOWN_CONSTRUCTOR >= TA_CTOR_COUNT) return 0;
    unsigned native = ta_constructors[id - TA_WELL_KNOWN_CONSTRUCTOR].id, kind = ta_constructors[id - TA_WELL_KNOWN_CONSTRUCTOR].kind;
    if (native == TA_NATIVE_GLOBAL_PROXY) return TA_FAMILY_PROXY;
    if (native == TA_NATIVE_GLOBAL_DATE) return TA_FAMILY_DATE;
    if (native == TA_NATIVE_GLOBAL_DOMEXCEPTION || native == TA_NATIVE_GLOBAL_HEADERS || native == TA_NATIVE_GLOBAL_ABORTCONTROLLER ||
        native == TA_NATIVE_GLOBAL_ABORTSIGNAL || native == TA_NATIVE_GLOBAL_REQUEST || native == TA_NATIVE_GLOBAL_RESPONSE ||
        ta_events_interface(native)) return TA_FAMILY_WEB;
    if (native == TA_NATIVE_GLOBAL_URL || native == TA_NATIVE_GLOBAL_URLSEARCHPARAMS) return TA_FAMILY_URL;
    if (kind == TA_MAP || kind == TA_SET || kind == TA_WEAK_MAP || kind == TA_WEAK_SET || kind == TA_WEAK_REF ||
        native == TA_NATIVE_GLOBAL_DISPOSABLESTACK || native == TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK) return TA_FAMILY_COLLECTIONS;
    return ta_typedarray_type(native) >= 0 || native == TA_NATIVE_GLOBAL_TYPEDARRAY || native == TA_NATIVE_GLOBAL_ARRAYBUFFER ||
        native == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER || native == TA_NATIVE_GLOBAL_DATAVIEW || native == TA_NATIVE_GLOBAL_TEXTENCODER || native == TA_NATIVE_GLOBAL_TEXTDECODER ?
        TA_FAMILY_TYPED : 0;
}

static bool ta_init_constructor(ta_tinyscript_executor *state, unsigned slot)
{
    if (!ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + slot)) {
        /* A family its image left unbuilt is unreachable by the prescan's rules; a reach past them (a
         * name built at run time) refuses rather than build a second constructor in the session. */
        unsigned family = ta_well_known_family(TA_WELL_KNOWN_CONSTRUCTOR + slot);
        if (family && family & ta_unbuilt_families(state))
            return ta_unsupported(state, "a built-in the program does not name, reached by a name made at run time (d-intrinsic-families)");
        unsigned native = ta_constructors[slot].id;
        unsigned error = ta_constructors[slot].error;
        unsigned kind = ta_constructors[slot].kind;
        ta_binary64 prototype;
        if (error) {
            if (!ta_ensure_error_prototype(state, error)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + error));
        } else if (kind == TA_FUNCTION) prototype = ta_function_proto_ref();
        else if (kind == TA_ARRAY) {
            if (!ta_array_prototype(state)) return false;
            prototype = ta_pack_value(TA_ARRAY, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_PROMISE) { /* An ordinary prototype of its own (ta_promise_prototype). */
            if (!ta_promise_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (ta_typedarray_type(native) >= 0 || native == TA_NATIVE_GLOBAL_TYPEDARRAY) { /* %TypedArray%.prototype, or one over it. */
            if (!ta_typedarray_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_DOMEXCEPTION) { /* Over Error.prototype (ta_exception_prototype). */
            if (!ta_exception_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_URL || native == TA_NATIVE_GLOBAL_URLSEARCHPARAMS) {
            if (!ta_url_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_HEADERS) {
            if (!ta_headers_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_ABORTCONTROLLER || native == TA_NATIVE_GLOBAL_ABORTSIGNAL) {
            if (!ta_abort_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_REQUEST || native == TA_NATIVE_GLOBAL_RESPONSE) {
            if (!ta_fetch_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (ta_events_interface(native)) {
            if (!ta_events_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_TEXTENCODER || native == TA_NATIVE_GLOBAL_TEXTDECODER) {
            if (!ta_encoding_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_FINALIZATIONREGISTRY) {
            if (!ta_finalization_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_DISPOSABLESTACK || native == TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK) {
            if (!ta_disposable_prototype(state, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_SHADOWREALM) {
            if (!ta_shadow_realm_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_DATAVIEW) {
            if (!ta_dataview_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (native == TA_NATIVE_GLOBAL_ARRAYBUFFER || native == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER) {
            if (!(native == TA_NATIVE_GLOBAL_ARRAYBUFFER ? ta_arraybuffer_prototype(state) : ta_sharedarraybuffer_prototype(state))) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (kind == TA_RECORD) {
            if (!ta_ensure_root(state)) return false;
            prototype = ta_record_ref(ta_object_prototype(state));
        } else if (kind == TA_REGEXP) {
            if (!ta_regexp_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (kind == TA_ITERATOR) { /* Iterator.prototype is %IteratorPrototype%. */
            if (!ta_ensure_iterator_species(state, 0)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE));
        } else if (kind == TA_VOID) { /* Date: an ordinary prototype; its instances are branded boxed records. */
            if (!ta_date_prototype(state)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else if (ta_collection_type((uint8_t)kind) || ta_weak_collection_type((uint8_t)kind) || kind == TA_WEAK_REF) {
            if (!ta_collection_prototype(state, kind, native)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        } else {
            if (!ta_get_primitive_prototype(state, (uint8_t)kind)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        }
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        ta_record *record = ta_new_record_at(state, ta_pop(state));
        record->prototype = error > TA_ERROR_ERROR ? ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ERROR) :
            ta_typedarray_type(native) >= 0 ? ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TYPEDARRAY) : ta_function_proto_ref();
        ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
        key.read_only = true;
        key.permanent = true;
        if (!ta_function_header(state, record, (ta_function_label){.length = ta_pack_value(TA_NUMBER, ta_native_method_at(native)->arity), .name = ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native)}) ||
            (native != TA_NATIVE_GLOBAL_PROXY && /* Proxy has no prototype property (28.2.2). */
             !ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = prototype}))) return false;
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
            if (!ta_equal(ta_text(ta_static_functions[i].owner), ta_text(ta_native_method_at(native)->name))) continue;
            uint32_t id = ta_static_functions[i].id;
            if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
        }
        if (ta_typedarray_type(native) >= 0 && !ta_bytes_per_element(state, record, native)) return false;
        if (native == TA_NATIVE_GLOBAL_UINT8ARRAY && !ta_base64_install(state, record, true)) return false;
        if (native == TA_NATIVE_GLOBAL_DOMEXCEPTION && !ta_exception_constants_on(state, record)) return false;
        if (native == TA_NATIVE_GLOBAL_EVENT && !ta_event_constants_on(state, record)) return false;
        bool promise = native == TA_NATIVE_GLOBAL_PROMISE, buffer = native == TA_NATIVE_GLOBAL_ARRAYBUFFER || native == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER, typed = native == TA_NATIVE_GLOBAL_TYPEDARRAY;
        if (promise && !ta_promise_statics(state, record)) return false;
        if (kind == TA_REGEXP && !ta_regexp_legacy_install(state, record)) return false;
        if (kind == TA_ARRAY || kind == TA_REGEXP || kind == TA_MAP || kind == TA_SET || promise || buffer || typed) {
            ta_accessor_descriptor getter = {ta_pack_value(TA_NATIVE, typed ? TA_NATIVE_GET_TYPEDARRAY_SPECIES : buffer ? (native == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER ? TA_NATIVE_GET_SHAREDARRAYBUFFER_SPECIES : TA_NATIVE_GET_ARRAYBUFFER_SPECIES) : kind == TA_ARRAY ? TA_NATIVE_GET_ARRAY_SPECIES :
                                             kind == TA_REGEXP ? TA_NATIVE_GET_REGEXP_SPECIES : kind == TA_MAP ? TA_NATIVE_GET_MAP_SPECIES :
                                             kind == TA_SET ? TA_NATIVE_GET_SET_SPECIES : TA_NATIVE_GET_PROMISE_SPECIES),
                                             ta_pack_value(TA_VOID, 0)};
            key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            key.read_only = true;
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = getter}) ||
                !ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
        }
        if (kind == TA_SYMBOL) {
            for (int id = 1; id < TA_SYMBOL_COUNT; ++id) {
                ta_binary64 member = ta_pack_value(TA_STRING, TA_SYMBOL_MEMBER_REFERENCE + id);
                if (!ta_property_key(state, member, &key)) return false;
                key.read_only = key.permanent = true;
                if (!ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pack_value(TA_SYMBOL, -id)})) return false;
            }
        }
        if (kind == TA_NUMBER) {
            for (size_t i = 0; i < sizeof ta_number_constants / sizeof ta_number_constants[0]; ++i) {
                if (!ta_ascii_value(state, ta_text(ta_number_constants[i].name))) return false;
                ta_binary64 name = ta_pop_slot(state);
                if (!ta_property_key(state, name, &key)) return false;
                key.read_only = true;
                key.permanent = true;
                if (!ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = (ta_binary64){.bits = ta_number_constants[i].bits}})) return false;
            }
        }
        record->builtin_namespace = true;
        ta_set_well_known(state, TA_WELL_KNOWN_CONSTRUCTOR + slot, record->identity);
    }
    return true;
}

bool ta_build_intrinsics(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_ensure_function_prototype(state)) return false;
    for (unsigned kind = TA_ERROR_ERROR; kind < TA_ERROR_COUNT; ++kind)
        if (!ta_ensure_error_prototype(state, kind)) return false;
    unsigned unbuilt = ta_unbuilt_families(state);
    for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot)
        if (!(unbuilt && ta_well_known_family(TA_WELL_KNOWN_CONSTRUCTOR + slot) & unbuilt) && !ta_init_constructor(state, slot)) return false;
    static const uint8_t primitives[] = {TA_NUMBER, TA_BIGINT, TA_STRING, TA_BOOLEAN, TA_SYMBOL};
    for (unsigned i = 0; i < sizeof primitives; ++i)
        if (!ta_get_primitive_prototype(state, primitives[i])) return false;
    for (unsigned family = 0; family < 4; ++family)
        if (!ta_ensure_iterator_species(state, family)) return false;
    if (!ta_array_prototype(state) || !ta_regexp_prototype(state) || !ta_intrinsic_global(state)) return false;
    if (!(unbuilt & TA_FAMILY_TEMPORAL) && !ta_temporal_build(state)) return false;
    ta_drop(state, 3 + sizeof primitives);
    return true;
}

bool ta_function_properties(ta_tinyscript_executor *state, ta_binary64 *receiver)
{
    if (ta_tag_kind(receiver->bits) == TA_ITERATOR) return ta_iterator_properties(state, receiver);
    if (!ta_callable(*receiver)) {
        uint8_t kind = ta_tag_kind(receiver->bits);
        return !ta_side_properties_type(kind) || ta_collection_properties(state, receiver, false);
    }
    if (!ta_ensure_function_prototype(state)) return false;
    const ta_record *cached = ta_cached_function_record(state, *receiver);
    if (cached) { *receiver = ta_record_ref(cached); return true; }
    if (ta_proxy_object(state, *receiver)) /* Its properties are its traps' (d-proxy-slice); it has no record. */
        return ta_unsupported(state, "a callable Proxy's properties read where its traps cannot run");
    if (ta_tag_kind(receiver->bits) == TA_FUNCTION) return ta_guest_function_properties(state, receiver);
    if (ta_tag_kind(receiver->bits) != TA_NATIVE) return true;
    unsigned native = (unsigned)(uint32_t)receiver->bits;
    if (native >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned slot = ta_constructor_slots[native];
    if (!slot) {
        ta_binary64 made = ta_pack_value(TA_VOID, 0);
        if (ta_source_constructor(*receiver) && !ta_function_kind_prototype(state, native, &made)) return false;
        if (ta_intl_native(native) && !ta_intl_function_record(state, native, &made)) return false;
        ta_record *registry = ta_get_function_registry(state);
        if (!registry || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        ta_record *r = ta_new_record_at(state, ta_pop(state));
        /* A native's inherited fields are cached per native until field_epoch moves (ta_native_fill):
         * an own property defined here later shadows one, so a write here moves it as a
         * prototype's does (ta_invalidate_record_fields). */
        r->is_prototype = true;
        /* %AsyncFunction%, %GeneratorFunction% and %AsyncGeneratorFunction% inherit from Function
         * itself and hold their prototype, fixed (27.7.2, 27.3.2, 27.4.2). */
        r->prototype = ta_source_constructor(*receiver) && ta_tag_kind(made.bits) == TA_RECORD ? ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_FUNCTION) : ta_function_proto_ref();
        ta_binary64 name = ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native);
        if (!ta_function_header(state, r, (ta_function_label){.length = ta_pack_value(TA_NUMBER, ta_native_method_at(native)->arity), .name = name})) return false;
        ta_key fixed = ta_fixed_key(TA_FIELD_PROTOTYPE);
        fixed.read_only = fixed.permanent = true;
        if (ta_tag_kind(made.bits) == TA_RECORD && !ta_hidden_field(state, r, (ta_property_entry){.key = fixed, .value = made})) return false;
        if (ta_intl_native(native) && !ta_intl_function_statics(state, native, r)) return false;
        if (ta_temporal_constructor(native) && !ta_temporal_constructor_properties(state, r, native)) return false;
        registry = ta_get_function_registry(state);
        if (!registry) return false;
        *receiver = ta_record_ref(r);
        if (!ta_record_put(registry, &(ta_map_pair){.key = ta_index_key(-(double)native), .value = receiver->bits}, ta_heap_arena(state)))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        /* %ThrowTypeError% is frozen, its length and name too (10.2.4.1). */
        if (native != TA_NATIVE_THROW_TYPE_ERROR) return true;
        ta_binary64 record = *receiver;
        if (!ta_integrity_level(state, ta_pack_value(TA_NATIVE, native), TA_NATIVE_STATIC_OBJECT_FREEZE)) return false;
        ta_drop(state, 1);
        *receiver = record;
        return true;
    }
    if (ta_constructors[slot].error > TA_ERROR_ERROR && !ta_init_constructor(state, TA_CTOR_ERROR)) return false;
    if (!ta_init_constructor(state, slot)) return false;
    *receiver = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + slot));
    return true;
}

/* OrdinaryCreateFromConstructor's object: of prototype, read from new_target, or, when that is no
 * object, of %Object.prototype% of new_target's realm (GetPrototypeFromConstructor step 4). */
static bool ta_new_with_prototype(ta_tinyscript_executor *state, ta_binary64 new_target, ta_binary64 prototype)
{
    if (!ta_ensure_root(state)) return false;
    uint8_t kind = ta_tag_kind(prototype.bits);
    if (kind == TA_NAMESPACE) return ta_unsupported(state, "a module namespace object as a prototype");
    if (!ta_object_type(kind) && !ta_function_realm_live(state, new_target)) return false;
    uint32_t root = ta_object_type(kind) ? 0 : ta_constructor_realm_root(state, new_target);
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *instance = ta_new_record_at(state, ta_pop(state));
    instance->prototype = ta_object_type(kind) ? prototype : root ? ta_pack_value(TA_RECORD, root) : ta_record_ref(ta_object_prototype(state));
    ta_mark_prototype(state, instance->prototype);
    return ta_push_slot(state, ta_record_ref(instance));
}

/* The function a bound function or a Proxy stands for, as IsConstructor reads it (10.5.15). */
static ta_binary64 ta_constructor_target(ta_tinyscript_executor *state, ta_binary64 callee)
{
    const ta_bound_function *bound;
    while ((bound = ta_bound_at(state, callee)) != NULL) callee = bound->target;
    const ta_object *proxy;
    while ((proxy = ta_proxy_object(state, callee)) != NULL) callee = proxy->value.proxy.target;
    while ((bound = ta_bound_at(state, callee)) != NULL) callee = bound->target;
    return callee;
}

bool ta_constructs(ta_tinyscript_executor *state, ta_binary64 callee)
{
    callee = ta_constructor_target(state, callee);
    if (ta_source_constructor(callee)) return true;
    if (ta_tag_kind(callee.bits) == TA_NATIVE && (uint32_t)callee.bits < TA_NATIVE_COUNT &&
        (ta_constructors[ta_constructor_slots[(uint32_t)callee.bits]].constructible || ta_temporal_constructor((uint32_t)callee.bits))) return true;
    if (ta_tag_kind(callee.bits) == TA_NATIVE && ta_intl_constructor((uint32_t)callee.bits)) return true;
    return ta_tag_kind(callee.bits) == TA_FUNCTION && ta_guest_function_value(state, ta_unpack_scalar(callee)) &&
        ta_function_info(state, callee).callable_kind >= TA_JS_CONSTRUCTOR;
}

bool ta_require_constructor(ta_tinyscript_executor *state, ta_binary64 callee)
{
    if (ta_constructs(state, callee)) return true;
    ta_binary64 target = ta_constructor_target(state, callee);
    bool function = ta_tag_kind(target.bits) == TA_FUNCTION;
    if (function && !ta_guest_function_value(state, ta_unpack_scalar(target))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_language_error(state, TA_ERROR_TYPEERROR, function ? "Function is not a constructor" : "Value is not a constructor");
}

bool ta_constructor_prototype(ta_tinyscript_executor *state, ta_binary64 new_target, ta_binary64 *prototype)
{
    /* Get(newTarget, "prototype"): a Proxy's get trap, or with none its target's property read with
     * the proxy as the receiver; a getter or a trap runs guest code, which a restartable native
     * journals (d-native-coercion-replay) and any other native refuses rather than read it as no
     * prototype. */
    static const char reason[] = "a new target whose prototype is an accessor or a Proxy trap (a native calls no guest code)";
    ta_binary64 receiver = new_target;
    const ta_object *proxy;
    *prototype = ta_pack_value(TA_VOID, 0);
    while ((proxy = ta_proxy_object(state, new_target)) != NULL) {
        bool untrapped = false;
        /* A replay reads the trap's answer from the journal: the trap may have revoked the proxy. */
        if (!ta_replay_logged(state, new_target) && !ta_proxy_untrapped_get(state, new_target, &untrapped)) return false;
        if (!untrapped) break;
        new_target = ta_proxy_object(state, new_target)->value.proxy.target;
    }
    if (proxy != NULL) {
        if (!ta_ascii_value(state, ta_text("prototype")) ||
            !ta_replay_trap_get(state, &(ta_trap_read){new_target, ta_pop_slot(state), reason}, prototype)) return false;
    } else {
        if (!ta_function_properties(state, &new_target)) return false;
        ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
        ta_record_lookup(state, (ta_record_key){ta_record_at(state, ta_unpack_scalar(new_target)), &key}, &prototype->bits);
        if (ta_tag_kind(prototype->bits) == TA_ACCESSOR &&
            !ta_replay_getter(state, &(ta_getter_read){prototype->bits, receiver, reason}, prototype))
            return false;
    }
    ta_binary64 backing = *prototype;
    if (!ta_function_properties(state, &backing)) return false;
    ta_mark_prototype(state, *prototype);
    /* No object: the default comes from GetFunctionRealm(newTarget), a TypeError once the
     * trap has revoked a Proxy on the way (GetPrototypeFromConstructor step 4.a). */
    return ta_object_type(ta_tag_kind(prototype->bits)) || ta_function_realm_live(state, receiver);
}

/* GetFunctionRealm's TypeError (ECMA-262 7.3.24 step 4.a): a Proxy on the way to the function, bound
 * targets followed, that is revoked, as the get trap that read its prototype may have left it. */
bool ta_function_realm_live(ta_tinyscript_executor *state, ta_binary64 function)
{
    for (;;) { /* Bound targets and Proxy targets are fixed when made, so the chain ends. */
        const ta_bound_function *bound = ta_bound_at(state, function);
        const ta_object *proxy = bound ? NULL : ta_proxy_object(state, function);
        if (bound && !ta_realm_native(bound)) function = bound->target;
        else if (proxy && ta_tag_kind(proxy->value.proxy.handler.bits) == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform GetFunctionRealm on a revoked Proxy");
        else if (proxy) function = proxy->value.proxy.target;
        else return true;
    }
}

bool ta_prototype_from_constructor(ta_tinyscript_executor *state, const ta_prototype_source *source, ta_binary64 *prototype)
{
    if (!ta_constructor_prototype(state, source->new_target, prototype)) return false;
    if (ta_object_type(ta_tag_kind(prototype->bits))) return true;
    uint32_t caller;
    if (!ta_enter_function_realm(state, source->new_target, &caller)) return false;
    bool read = ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, source->intrinsic), prototype);
    return ta_leave_function_realm(state, caller) && read;
}

/* The prototype of a generator object a call of callee makes: callee.prototype when it is an
 * object, else %GeneratorPrototype% (27.5.3.1, OrdinaryCreateFromConstructor). A guest function's
 * prototype is a data property, so reading it runs no guest code. */
bool ta_generator_prototype(ta_tinyscript_executor *state, ta_binary64 callee, ta_binary64 *prototype)
{
    /* A guest generator's prototype is its record's own data property, non-configurable (27.3.4.3),
     * so never an accessor: once its record is made, an object there is the answer, without Get's
     * proxy and accessor steps. */
    ta_hot_state *hot = ta_hot(state);
    ta_function_prototype_read *read = ta_function_prototype_entry(hot, callee.bits);
    if (read->callee == callee.bits && read->epoch == hot->field_epoch) {
        prototype->bits = read->prototype;
        return true;
    }
    const ta_record *own = ta_tag_kind(callee.bits) == TA_FUNCTION ? ta_cached_function_record(state, callee) : NULL;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    if (own && ta_record_lookup(state, (ta_record_key){own, &key}, &prototype->bits) && ta_tag_kind(prototype->bits) == TA_RECORD) {
        ta_mark_prototype(state, *prototype);
        ta_mark_prototype(state, ta_pack_value(TA_RECORD, own->identity));
        *read = (ta_function_prototype_read){callee.bits, prototype->bits, hot->field_epoch};
        return true;
    }
    if (!ta_constructor_prototype(state, callee, prototype)) return false;
    if (ta_object_type(ta_tag_kind(prototype->bits))) return true;
    /* The default is the callee's realm's (GetPrototypeFromConstructor step 4): made there. */
    uint32_t caller;
    if (!ta_enter_function_realm(state, callee, &caller)) return false;
    bool made = ta_function_info(state, callee).callable_kind == TA_JS_ASYNC_GENERATOR ?
        ta_async_generator_prototype_base(state, prototype) : ta_generator_prototype_base(state, prototype);
    return ta_leave_function_realm(state, caller) && made;
}

/* Whether a Proxy's handler has the trap of the name (raw: a getter on the handler counts as one). */
static bool ta_proxy_has_trap(ta_tinyscript_executor *state, const ta_object *proxy, const char *name)
{
    ta_key key;
    if (!ta_ascii_value(state, ta_text(name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return true;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){proxy->value.proxy.handler, &key}, &raw);
    return ta_tag_kind(raw) != TA_VOID && ta_tag_kind(raw) != TA_NULL;
}

bool ta_construct_receiver(ta_tinyscript_executor *state, ta_binary64 callee, ta_binary64 new_target)
{
    const ta_bound_function *bound;
    while ((bound = ta_bound_at(state, callee)) != NULL) {
        if (callee.bits == new_target.bits) new_target = bound->target;
        callee = bound->target;
    }
    /* A Proxy without a construct trap constructs its target, as native.c's forwarding does; with
     * one, the trap makes the object. With a get trap and itself as the new target, the target reads
     * its prototype through the trap: the call constructs it in bytecode (ta_proxy_call_generic). */
    const ta_object *proxy = ta_proxy_object(state, callee);
    if (proxy && !ta_require_constructor(state, callee)) return false;
    while (proxy && ta_tag_kind(proxy->value.proxy.handler.bits) != TA_NULL && !ta_proxy_has_trap(state, proxy, "construct")) {
        if (callee.bits == new_target.bits) {
            if (ta_proxy_has_trap(state, proxy, "get")) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            new_target = proxy->value.proxy.target;
        }
        callee = proxy->value.proxy.target;
        proxy = ta_proxy_object(state, callee);
    }
    if (proxy) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (!ta_require_constructor(state, callee) ||
        (callee.bits != new_target.bits && !ta_require_constructor(state, new_target))) return false;
    if (ta_tag_kind(callee.bits) == TA_NATIVE) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (ta_function_info(state, callee).callable_kind == TA_JS_DERIVED)
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    bool untrapped = true;
    /* A construct site takes this from a bytecode frame that runs the get trap; Reflect.construct's
     * forwarding journals the trap instead, since it takes this at once. */
    if (ta_proxy_object(state, new_target) && !ta_replay_journaling(state) &&
        !ta_proxy_untrapped_get(state, new_target, &untrapped)) return false;
    if (!untrapped) return ta_proxy_receiver_start(state, new_target);
    ta_binary64 prototype;
    return ta_constructor_prototype(state, new_target, &prototype) && ta_new_with_prototype(state, new_target, prototype);
}

/* A subclass's collection (OrdinaryCreateFromConstructor): the collection on the stack, boxed in a
 * record of prototype, or of the constructor's own prototype when prototype is no object. */
static bool ta_box_collection(ta_tinyscript_executor *state, ta_binary64 constructor, ta_binary64 prototype)
{
    ta_binary64 collection = ta_pop_slot(state), base;
    if (!ta_constructor_prototype(state, constructor, &base)) return false;
    if (ta_tag_kind(base.bits) != TA_RECORD) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_object_type(ta_tag_kind(prototype.bits))) prototype = base;
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(base)), collection)) return false;
    double handle = ta_pop(state);
    ta_object *object = ta_handle_slot(state, (uint32_t)handle);
    object->value.ordinary.brand = TA_BRAND_COLLECTION;
    object->value.ordinary.record->prototype = prototype;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* new Map(), new Set(), new WeakMap(), new WeakSet() and new WeakRef(target) through the
 * generic construct path, for a constructor read as a value: the sources the compiler's
 * direct lowering takes (absent, an array, a collection of the same kind, a string for a
 * Set). A guest iterable is unsupported here; a subclass's new.target boxes the result. */
static bool ta_construct_collection(ta_tinyscript_executor *state, uint32_t id, ta_binary64 first)
{
    if (id == TA_NATIVE_GLOBAL_WEAKREF)
        return ta_push_slot(state, first) && ta_weak_ref_instruction(state, TA_INTRINSIC_WEAK_REF_NEW) &&
            ta_push_slot(state, ta_pack_value(TA_WEAK_REF, ta_pop(state)));
    uint8_t kind = id == TA_NATIVE_GLOBAL_MAP ? TA_MAP : id == TA_NATIVE_GLOBAL_SET ? TA_SET :
        id == TA_NATIVE_GLOBAL_WEAKMAP ? TA_WEAK_MAP : TA_WEAK_SET;
    uint8_t source = ta_tag_kind(first.bits);
    uint32_t make;
    if (source == TA_VOID || source == TA_NULL)
        make = kind == TA_MAP ? TA_INTRINSIC_MAP_NEW : kind == TA_SET ? TA_INTRINSIC_SET_NEW :
            kind == TA_WEAK_MAP ? TA_INTRINSIC_WEAK_MAP_NEW : TA_INTRINSIC_WEAK_SET_NEW;
    else if (kind == TA_MAP && source == TA_MAP) make = TA_INTRINSIC_MAP_FROM_MAP;
    else if (kind == TA_SET && source == TA_SET) make = TA_INTRINSIC_SET_FROM_SET;
    else if (kind == TA_MAP && source == TA_ARRAY) make = TA_INTRINSIC_MAP_FROM_ARRAY;
    else if (kind == TA_SET && source == TA_ARRAY) make = TA_INTRINSIC_SET_FROM_ARRAY;
    else if (kind == TA_SET && source == TA_STRING) make = TA_INTRINSIC_SET_FROM_STRING;
    else return ta_unsupported(state, "a collection built from an iterable other than an array, a collection of its kind or a string");
    if (source != TA_VOID && source != TA_NULL && !ta_push(state, ta_unpack_scalar(first))) return false;
    return ta_construct_table(state, make) && ta_push_slot(state, ta_pack_value(kind, ta_pop(state)));
}

bool ta_invoke_native_constructor(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    ta_binary64 new_target = invocation->receiver, method = invocation->method;
    ta_native_arguments args = invocation->args;
    if (!ta_require_constructor(state, method)) return false;
    bool alternate = method.bits != new_target.bits;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint32_t id = (uint32_t)method.bits;
    /* Symbol and BigInt are constructors (a class may extend them) that throw when constructed:
     * new Symbol(), new BigInt(), and a subclass's super(). */
    if (id == TA_NATIVE_GLOBAL_SYMBOL || id == TA_NATIVE_GLOBAL_BIGINT)
        return ta_language_error(state, TA_ERROR_TYPEERROR, id == TA_NATIVE_GLOBAL_SYMBOL ?
            "Symbol is not a constructor" : "BigInt is not a constructor");
    if (ta_intl_native(id)) return ta_intl_construct(state, invocation);
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_GLOBAL_ARRAY) {
        if (alternate && !ta_constructor_prototype(state, new_target, &prototype)) return false;
        if (!ta_array_from_arguments(state, args, true)) return false;
        if (ta_object_type(ta_tag_kind(prototype.bits))) {
            ta_new_array_at(state, ta_unpack_scalar(*ta_peek(state, 0)))->prototype = prototype;
        }
        return true;
    }
    if (id == TA_NATIVE_GLOBAL_OBJECT) {
        if (!alternate) return ta_box_object(state, first, TA_BOX_TO_OBJECT);
        return ta_constructor_prototype(state, new_target, &prototype) && ta_new_with_prototype(state, new_target, prototype);
    }
    if (id == TA_NATIVE_GLOBAL_DATE) return ta_date_construct(state, new_target, args);
    if (ta_temporal_constructor(id)) return ta_temporal_construct(state, &(ta_temporal_call){id, new_target, args});
    if (ta_typedarray_type(id) >= 0) return ta_typedarray_construct(state, &(ta_typedarray_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_TYPEDARRAY) return ta_language_error(state, TA_ERROR_TYPEERROR, "Abstract class TypedArray not directly constructable");
    if (id == TA_NATIVE_GLOBAL_ARRAYBUFFER) return ta_arraybuffer_construct(state, &(ta_typedarray_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER) return ta_sharedarraybuffer_construct(state, &(ta_typedarray_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_DATAVIEW) return ta_dataview_construct(state, &(ta_typedarray_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_PROXY) return ta_proxy_construct(state, args);
    if (id == TA_NATIVE_GLOBAL_FINALIZATIONREGISTRY) return ta_finalization_construct(state, &(ta_registry_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_DISPOSABLESTACK || id == TA_NATIVE_GLOBAL_ASYNCDISPOSABLESTACK) return ta_disposable_construct(state, &(ta_registry_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_SHADOWREALM) return ta_shadow_realm_construct(state, &(ta_registry_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_DOMEXCEPTION) return ta_exception_construct(state, new_target, args);
    if (id == TA_NATIVE_GLOBAL_URL || id == TA_NATIVE_GLOBAL_URLSEARCHPARAMS) return ta_url_construct(state, &(ta_web_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_HEADERS) return ta_headers_construct(state, &(ta_web_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_ABORTCONTROLLER || id == TA_NATIVE_GLOBAL_ABORTSIGNAL)
        return ta_abort_construct(state, &(ta_web_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_REQUEST || id == TA_NATIVE_GLOBAL_RESPONSE) return ta_fetch_construct(state, &(ta_web_call){id, new_target, args});
    if (ta_events_interface(id)) return ta_events_construct(state, &(ta_web_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_TEXTENCODER || id == TA_NATIVE_GLOBAL_TEXTDECODER)
        return ta_encoding_construct(state, &(ta_web_call){id, new_target, args});
    if (id == TA_NATIVE_GLOBAL_REGEXP)
        return ta_regexp_construct(state, &(ta_regexp_construction){new_target, first,
            args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0)});
    if (id == TA_NATIVE_GLOBAL_ITERATOR) { /* Abstract: only a subclass constructs, an ordinary object. */
        if (!alternate) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator cannot be constructed directly");
        return ta_prototype_from_constructor(state, &(ta_prototype_source){new_target, TA_NATIVE_GLOBAL_ITERATOR}, &prototype) &&
            ta_new_with_prototype(state, new_target, prototype);
    }
    if (id >= TA_NATIVE_GLOBAL_MAP && id <= TA_NATIVE_GLOBAL_WEAKREF) {
        if (alternate && !ta_constructor_prototype(state, new_target, &prototype)) return false;
        return ta_construct_collection(state, id, first) && (!alternate || ta_box_collection(state, method, prototype));
    }
    if (ta_source_constructor(method)) return ta_refuse_source_constructor(state);
    unsigned error = ta_constructors[ta_constructor_slots[id]].error;
    if (error) {
        if (alternate && !ta_constructor_prototype(state, new_target, &prototype)) return false;
        return ta_invoke_error(state, &(ta_error_construction){error, args, prototype});
    }
    uint32_t mode;
    switch (id) {
        case TA_NATIVE_GLOBAL_NUMBER:
            if (!args.count) first = ta_pack_value(TA_NUMBER, 0);
            mode = TA_BOX_NEW_NUMBER;
            break;
        case TA_NATIVE_GLOBAL_STRING:
            if (!args.count) first = ta_pack_value(TA_STRING, INT32_MIN);
            mode = TA_BOX_NEW_STRING;
            break;
        case TA_NATIVE_GLOBAL_BOOLEAN:
            mode = TA_BOX_NEW_BOOLEAN;
            break;
        default: return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    }
    if (!ta_box_object(state, first, mode)) return false;
    if (alternate) {
        if (!ta_constructor_prototype(state, new_target, &prototype)) return false;
        if (ta_object_type(ta_tag_kind(prototype.bits))) {
            ta_new_record_at(state, ta_unpack_scalar(*ta_peek(state, 0)))->prototype = prototype;
        }
    }
    return true;
}

bool ta_box_object(ta_tinyscript_executor *state, ta_binary64 value, uint32_t mode)
{
    if (mode == TA_BOX_NEW_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "BigInt is not a constructor");
    if (mode == TA_BOX_NEW_BOOLEAN) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        value = ta_pack_value(TA_BOOLEAN, ta_pop(state));
    } else if (mode == TA_BOX_NEW_NUMBER) {
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        value = ta_pack_value(TA_NUMBER, ta_pop(state));
    } else if (mode == TA_BOX_NEW_STRING) {
        if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot box a Symbol as a String");
        if (!ta_value_string(state, value)) return false;
        value = ta_pack_value(TA_STRING, ta_pop(state));
    } else if (mode != TA_BOX_TO_OBJECT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t kind = ta_tag_kind(value.bits);
    if (ta_object_type(kind)) return ta_push_slot(state, value);
    if (kind == TA_VOID || kind == TA_NULL) {
        if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    } else {
        if (kind != TA_SYMBOL && kind != TA_BOOLEAN && kind != TA_NUMBER && kind != TA_BIGINT && kind != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (!ta_get_primitive_prototype(state, kind)) return false;
        const ta_record *proto = ta_record_at(state, ta_pop(state));
        if (!ta_new_boxed_record(state, proto, value)) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* SetFunctionName consumes the evaluated property key once. In particular
 * a computed Symbol with no description yields an empty function name. */
bool ta_name_new_function(ta_tinyscript_executor *state, ta_binary64 function, ta_function_naming naming)
{
    ta_binary64 key = naming.key;
    uint32_t accessor = naming.accessor;
    if (!ta_function_properties(state, &function)) return false;
    ta_binary64 name = key;
    if (ta_tag_kind(key.bits) == TA_SYMBOL) {
        ta_symbol symbol;
        if (!ta_read_symbol(state, ta_unpack_scalar(key), &symbol)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        name = ta_pack_value(TA_STRING, (double)INT32_MIN);
        if (symbol.private_kind) name.bits = symbol.description; /* A private name's function is named by its spelling. */
        else if (ta_tag_kind(symbol.description) != TA_VOID) {
            uint32_t first = ta_stack_depth(state);
            if (!ta_push(state, (double)INT32_MIN + 1 + '[') ||
                !ta_push(state, ta_unpack_scalar((ta_binary64){.bits = symbol.description})) ||
                !ta_push(state, (double)INT32_MIN + 1 + ']') || !ta_join_text_parts(state, first)) return false;
            name = ta_pop_slot(state);
        }
    } else if (ta_tag_kind(key.bits) != TA_STRING) {
        if (!ta_value_string(state, key)) return false;
        name = ta_pack_value(TA_STRING, ta_pop(state));
    }
    if (accessor) {
        uint32_t first = ta_stack_depth(state);
        if (!ta_push(state, accessor == TA_METHOD_GET ? TA_FIELD_GET : TA_FIELD_SET) ||
            !ta_push(state, (double)INT32_MIN + 1 + ' ') || !ta_push(state, ta_unpack_scalar(name)) ||
            !ta_join_text_parts(state, first)) return false;
        name = ta_pop_slot(state);
    }
    ta_record *properties = ta_writable_record(state, ta_record_at(state, (uint32_t)function.bits));
    if (!properties) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_hidden_field(state, properties, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_NAME), .value = name});
}

/* Whether Get(constructor, "prototype") runs guest code: a Proxy's get trap, or a getter. */
static bool ta_prototype_read_guest(ta_tinyscript_executor *state, ta_binary64 constructor, bool *guest)
{
    const ta_object *proxy;
    *guest = false;
    while ((proxy = ta_proxy_object(state, constructor)) != NULL) {
        bool untrapped;
        if (!ta_proxy_untrapped_get(state, constructor, &untrapped)) return false;
        if (!untrapped) return *guest = true;
        constructor = proxy->value.proxy.target;
    }
    if (!ta_function_properties(state, &constructor)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    uint64_t value = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, (ta_record_key){ta_record_at(state, ta_unpack_scalar(constructor)), &key}, &value);
    *guest = ta_tag_kind(value) == TA_ACCESSOR;
    return true;
}

/* Class heritage is evaluated once per class definition. Constructor and
 * instance prototype chains have distinct roots for `extends null`. */
bool ta_link_class(ta_tinyscript_executor *state)
{
    double ref = ta_pop(state);
    ta_binary64 parent = ta_pop_slot(state), inherited = ta_pack_value(TA_NULL, 0);
    if (ta_tag_kind(parent.bits) != TA_NULL) {
        bool guest;
        if (!ta_require_constructor(state, parent) || !ta_prototype_read_guest(state, parent, &guest)) return false;
        /* Its getter or get trap runs in bytecode, which links the class after (builtins/object.ts). */
        if (guest) return ta_link_class_start(state, &(ta_class_link){ref, parent, inherited});
        if (!ta_constructor_prototype(state, parent, &inherited)) return false;
        if (ta_tag_kind(inherited.bits) != TA_NULL && !ta_object_type(ta_tag_kind(inherited.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Superclass prototype must be an object or null");
    }
    return ta_class_linked(state, &(ta_class_link){ref, parent, inherited});
}

bool ta_class_linked(ta_tinyscript_executor *state, const ta_class_link *link)
{
    double ref = link->reference;
    ta_binary64 parent = link->parent, inherited = link->inherited;
    ta_binary64 ctor = ta_pack_value(TA_FUNCTION, ref), proto;
    if (!ta_constructor_prototype(state, ctor, &proto) || !ta_function_properties(state, &ctor)) return false;
    ta_record *prototype = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(proto)));
    ta_record *constructor = ta_tag_kind(parent.bits) != TA_NULL ? ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(ctor))) : NULL;
    if (!prototype || (ta_tag_kind(parent.bits) != TA_NULL && !constructor)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    prototype->prototype = inherited;
    ta_mark_prototype(state, inherited);
    if (constructor) {
        constructor->prototype = parent;
        ta_mark_prototype(state, parent);
    }
    ta_invalidate_fields(state);
    return ta_push(state, ref);
}

bool ta_super_constructor(ta_tinyscript_executor *state)
{
    ta_binary64 callee = ta_pop_slot(state);
    if (!ta_function_properties(state, &callee)) return false;
    return ta_push_slot(state, ta_record_at(state, ta_unpack_scalar(callee))->prototype);
}

bool ta_derived_receiver(ta_tinyscript_executor *state, bool bind)
{
    ta_binary64 result;
    ta_object *cell;
    if (bind) {
        result = ta_pop_slot(state);
        cell = ta_cell_at(state, ta_pop(state));
    } else {
        cell = ta_cell_at(state, ta_pop(state));
        result = ta_pop_slot(state);
    }
    if (!cell) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (bind) {
        if (cell->value.cell != ta_tag_prefix(0))
            return ta_language_error(state, TA_ERROR_REFERENCEERROR, "super() already initialized this");
        cell->value.cell = result.bits;
    } else if (!ta_object_type(ta_tag_kind(result.bits))) {
        if (ta_tag_kind(result.bits) != TA_VOID)
            return ta_construct_error(state, TA_ERROR_TYPEERROR, "Derived constructor returned a primitive");
        if (cell->value.cell == ta_tag_prefix(0))
            return ta_construct_error(state, TA_ERROR_REFERENCEERROR, "super() has not initialized this");
        result.bits = cell->value.cell;
    }
    return ta_push_slot(state, result);
}

bool ta_register_class_field(ta_tinyscript_executor *state)
{
    bool is_static = ta_pop(state) != 0;
    double list = ta_pop(state);
    const ta_array *registered = ta_array_at(state, list);
    double initializer = ta_pop(state);
    ta_binary64 name = ta_pop_slot(state);
    double ctor = ta_pop(state);
    if (!registered || registered->length > UINT32_MAX - 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 method = ta_pack_value(initializer != 0 ? TA_FUNCTION : TA_VOID, initializer);
    if (initializer != 0) {
        ta_binary64 home = ta_pack_value(TA_FUNCTION, ctor);
        if (!is_static && !ta_constructor_prototype(state, home, &home)) return false;
        if (!ta_install_home(state, method, home)) return false;
    }
    ta_array *fields = ta_writable_array(state, registered, list);
    if (!fields) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_map_pair key = {.key = ta_index_key(fields->length), .value = name.bits};
    ta_map_pair value = {.key = ta_index_key(fields->length + 1), .value = method.bits};
    if (!ta_array_put(state, fields, &key) || !ta_array_put(state, fields, &value)) return false;
    fields->length += 2;
    return ta_push(state, ctor);
}

/* DefineField always creates an own data property, including when a
 * superclass has a setter or a constructor returned a foreign object. */
bool ta_define_public_field(ta_tinyscript_executor *state)
{
    bool assign_name = ta_pop(state) != 0;
    ta_binary64 value = ta_pop_slot(state), name = ta_pop_slot(state);
    ta_binary64 receiver = ta_pop_slot(state);
    ta_key key;
    if (ta_private_symbol(state, name)) { /* A private field, or the class's brand. */
        if (assign_name && !ta_name_new_function(state, value, (ta_function_naming){.key = name})) return false;
        ta_map_pair element = {.value = value.bits};
        return ta_private_key(state, name, &element.key) && ta_private_define(state, receiver, &element);
    }
    if (!ta_property_key(state, name, &key)) return false;
    if (assign_name && !ta_name_new_function(state, value, (ta_function_naming){.key = name})) return false;
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, true);
    ta_descriptor_input descriptor = {.fields = (1u << TA_DESC_GET) - 1u,
        .values = {[TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_VALUE] = value}};
    if (__builtin_expect(ta_proxy_object(state, receiver) != NULL, 0)) {
        /* CreateDataPropertyOrThrow on a Proxy (a base constructor returned one) runs its
         * defineProperty trap: the field is a one-row descriptor log (the target, then the key, the
         * mask and the fields), which builtins/object.ts commits as Object.defineProperties does. */
        ta_binary64 cells[TA_DESC_COUNT + 3] = {receiver, name, {.number = descriptor.fields}};
        ta_copy(cells + 3, descriptor.values, sizeof descriptor.values);
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        for (unsigned i = 0; i < TA_DESC_COUNT + 3; ++i)
            if (!ta_push_slot(state, cells[i]) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
        uint32_t log = (uint32_t)ta_pop(state);
        ta_new_array_at(state, log)->descriptor_log = true;
        return ta_commit_descriptors(state, ta_pack_value(TA_ARRAY, log), 1);
    }
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, receiver, key, descriptor})) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_define_class_method(ta_tinyscript_executor *state)
{
    uint32_t flags = (uint32_t)ta_pop(state);
    bool is_static = (flags & TA_METHOD_STATIC) != 0, literal = (flags & TA_METHOD_LITERAL) != 0;
    uint32_t accessor = flags & (TA_METHOD_GET | TA_METHOD_SET);
    ta_binary64 method = ta_pack_value(TA_FUNCTION, ta_pop(state));
    ta_binary64 name = ta_pop_slot(state);
    double ref = ta_pop(state);
    ta_binary64 target = ta_pack_value(literal ? TA_RECORD : TA_FUNCTION, ref);
    ta_key key;
    if (!literal && ta_private_symbol(state, name)) {
        if (!is_static && !ta_constructor_prototype(state, target, &target)) return false;
        if (!ta_install_home(state, method, target) || !ta_name_new_function(state, method, (ta_function_naming){name, accessor}) ||
            !ta_private_method(state, &(ta_private_definition){target, name, method, accessor})) return false;
        return ta_push(state, ref);
    }
    if (!ta_property_key(state, name, &key)) return false;
    if (is_static) {
        if (key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("prototype")))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot redefine class prototype");
        if (!ta_function_properties(state, &target)) return false;
    } else if (!literal && !ta_constructor_prototype(state, target, &target)) return false;
    ta_binary64 home = is_static ? ta_pack_value(TA_FUNCTION, ref) : target;
    if (!ta_install_home(state, method, home) || !ta_name_new_function(state, method, (ta_function_naming){name, accessor})) return false;
    unsigned field = accessor == TA_METHOD_GET ? TA_DESC_GET : accessor == TA_METHOD_SET ? TA_DESC_SET : TA_DESC_VALUE;
    ta_descriptor_input descriptor = {.fields = (1u << field) | (1u << TA_DESC_CONFIGURABLE) | (1u << TA_DESC_ENUMERABLE)};
    descriptor.values[field] = method;
    descriptor.values[TA_DESC_CONFIGURABLE] = ta_pack_value(TA_BOOLEAN, true);
    descriptor.values[TA_DESC_ENUMERABLE] = ta_pack_value(TA_BOOLEAN, literal);
    if (!accessor) {
        descriptor.fields |= 1u << TA_DESC_WRITABLE;
        descriptor.values[TA_DESC_WRITABLE] = ta_pack_value(TA_BOOLEAN, true);
    }
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, home, key, descriptor})) return false;
    ta_drop(state, 1); /* DefineProperty returns the home. The enclosing literal retains its constructor or record. */
    return ta_push(state, ref);
}
