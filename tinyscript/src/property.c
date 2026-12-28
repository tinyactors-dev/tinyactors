/* Property access: keys from values, the prototype chain, accessors, the field caches and
 * primitive prototypes. */
#include "runtime.h"
#include "field-cache.h"
static unsigned ta_iterator_alias(uint8_t kind, const ta_key *key);

/* Index lanes already use Number keys. A string aliases that lane exactly
 * when spelling the Number again returns the original string. */
bool ta_compute_property_key(ta_tinyscript_executor *state, ta_binary64 value, ta_key *key)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_RECORD) {
        /* A refused guest conversion method or a thrown error stays as it is. */
        if (!ta_record_primitive(state, &value, TA_HINT_STRING))
            return state->hot.status == TA_TINYSCRIPT_UNSUPPORTED || state->hot.pending_error ? false :
                ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert object to a property key");
        kind = ta_tag_kind(value.bits);
    }
    if (kind == TA_NUMBER) { *key = ta_index_key(value.number); return true; }
    /* A built-in name, as a read or a write by "length" carries it (ta_tree_member_name). */
    int32_t fixed = (int32_t)(uint32_t)value.bits;
    if (kind == TA_STRING && fixed >= TA_FIELD_LENGTH && fixed < TA_ERROR_NAME_REFERENCE) { *key = ta_fixed_key(fixed); return true; }
    if (kind == TA_SYMBOL) {
        *key = (ta_key){.type = TA_SYMBOL, .value = ta_unpack_scalar(value)};
        return ta_make_key(state, key) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    double ref;
    if (kind == TA_STRING) ref = ta_unpack_scalar(value);
    else {
        if (!ta_value_string(state, value)) return false;
        ref = ta_pop(state);
    }
    ta_string_prefix *cached = NULL;
    ta_string_view text;
    if (ref < 0 && ref >= -(double)state->hot.object_count) {
        uint32_t id = (uint32_t)(-(int32_t)ref);
        ta_object *object = state->hot.objects - id;
        if (object->kind != TA_OBJECT_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        cached = &object->value.string;
        text.units = (ta_bytes){ta_string_bytes(object), cached->length};
    } else if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (text.units.length) {
        unsigned first = text.units.data[0];
        if (!text.units.data[1] && ((first >= '0' && first <= '9') || first == '-' || first == 'I' || first == 'N')) {
            double number;
            if (!ta_parse_number(text.units, TA_NUMBER_STRING, &number)) number = ta_binary64_nan();
            uint8_t spelling[32];
            size_t length = ta_number_ascii(number, spelling);
            if (ta_equals_ascii(text.units, (ta_bytes){spelling, length})) {
                *key = ta_index_key(number);
                return true;
            }
        }
    }
    *key = (ta_key){.type = TA_STRING, .value = ref};
    ta_string_key_units(key, text.units);
    if (cached) {
        if (!cached->hash) cached->hash = ta_key_hash_compute(key);
        key->hash = cached->hash;
    } else key->hash = ta_key_hash_compute(key);
    return true;
}

bool ta_ancestor(const ta_tinyscript_executor *state, ta_binary64 target, ta_binary64 current)
{
    while (ta_tag_kind(current.bits) != TA_NULL) {
        if (current.bits == target.bits) return true;
        if (ta_proxy_object(state, current)) return false; /* The walk ends at a proxy (10.1.2.1 step 8.c.i). */
        current = ta_parent_ref(state, current);
    }
    return false;
}

bool ta_prepare_parent_change(ta_tinyscript_executor *state, ta_binary64 object, ta_binary64 parent)
{
    /* A callable proxy parent has no record: lookups stop at it (ta_proxy_on_chain). A collection's
     * prototype is its properties record's, made here. */
    uint8_t kind = ta_tag_kind(object.bits);
    if (ta_side_properties_type(kind) && !ta_collection_properties(state, &object, true)) return false;
    return ta_function_properties(state, &object) && (ta_proxy_object(state, parent) || ta_function_properties(state, &parent));
}

bool ta_try_change_parent(ta_tinyscript_executor *state, ta_parent_change *change)
{
    ta_binary64 object = change->object, parent = change->parent;
    change->rejection = NULL;
    if (ta_parent_ref(state, object).bits == parent.bits) return true;
    uint8_t kind = ta_tag_kind(object.bits);
    if (ta_side_properties_type(kind)) { /* Its properties record (ta_prepare_parent_change). */
        const uint32_t *properties = ta_side_properties(state, object);
        if (!properties || !*properties) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        object = ta_pack_value(TA_RECORD, *properties);
    }
    const ta_record *record = ta_callable(object) ? ta_cached_function_record(state, object) :
        ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, (uint32_t)object.bits) : NULL;
    uint32_t id = record ? record->identity : (uint32_t)object.bits;
    if (record ? record->nonextensible : ta_array_at(state, id)->nonextensible)
        change->rejection = "Cannot change the prototype of a non-extensible object";
    else if (state->hot.root && object.bits == ta_record_ref(state->hot.root).bits)
        change->rejection = "Object.prototype has an immutable prototype";
    else if (ta_ancestor(state, object, parent)) change->rejection = "Cyclic prototype";
    if (change->rejection) return true;
    ta_mark_prototype(state, parent);
    if (record) {
        ta_record *writable = ta_writable_record(state, record);
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        writable->prototype = parent;
    } else {
        ta_array *writable = ta_writable_array(state, ta_array_at(state, id), id);
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        writable->prototype = parent;
    }
    ta_invalidate_fields(state);
    return true;
}

bool ta_change_parent(ta_tinyscript_executor *state, ta_binary64 object, ta_binary64 parent)
{
    ta_parent_change change = {.object = object, .parent = parent};
    if (!ta_prepare_parent_change(state, object, parent) || !ta_try_change_parent(state, &change)) return false;
    return !change.rejection || ta_language_error(state, TA_ERROR_TYPEERROR, change.rejection);
}

/* A source declaration predicts a slot. Only its present own data property
 * can satisfy the prediction; ordinary lookup handles accessor sentinels. */
/* A declaration's predicted slot and the name (a string id) it must hold. */
typedef struct { uint32_t slot; int32_t name; } ta_slot_guess;

static const uint64_t *ta_plain_own_slot(const ta_record *record, ta_slot_guess guess, bool write)
{
    uint32_t slot = guess.slot;
    int32_t name = guess.name;
    const ta_key *key;
    const uint64_t *value;
    if (record->field_count == TA_RECORD_SHAPED) {
        if (slot >= record->compact.shape->count) return NULL;
        key = &record->compact.shape->keys[slot];
        value = slot < TA_SHAPE_INLINE ? &record->compact.values[slot] : &record->compact.overflow[slot - TA_SHAPE_INLINE];
    } else if (record->field_count == TA_RECORD_TABLE) {
        const ta_ordered_table *table = record->table;
        if (table->dense || slot >= table->used) return NULL;
        key = &table->entries[slot].key;
        value = &table->values[slot];
    } else {
        if (slot >= record->field_count) return NULL;
        key = &ta_record_pairs(record)[slot].key;
        value = &ta_record_pairs(record)[slot].value;
    }
    if (key->type != TA_STRING || key->value != name || ta_tag_kind(*value) == 0 || ta_tag_kind(*value) == TA_ACCESSOR) return NULL;
    return write && (key->read_only || key->host_owned) ? NULL : value;
}

const uint64_t *ta_guarded_own_slot(const ta_record *record, uint32_t slot, int32_t name)
{
    return ta_plain_own_slot(record, (ta_slot_guess){slot, name}, false);
}

/* The slot lies in `record`, which the caller may change, so its pointer may be too. */
uint64_t *ta_guarded_writable_slot(ta_record *record, uint32_t slot, int32_t name)
{
    return (uint64_t *)(uintptr_t)ta_plain_own_slot(record, (ta_slot_guess){slot, name}, true);
}

bool ta_accessor_pair(const ta_tinyscript_executor *state, uint64_t raw, ta_accessor_descriptor *out)
{
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        const ta_object *entry = ta_object_at(state, (uint32_t)raw, TA_OBJECT_ACCESSOR);
        if (!entry) return false;
        *out = entry->value.accessor;
        return true;
    }
    if (ta_tag_kind(raw) != 0) return false;
    bool parent = raw == ta_tag_prefix(0);
    uint32_t getter = (uint32_t)raw;
    unsigned get = parent ? TA_NATIVE_GET_OBJECT_PROTO : getter == TA_REGEX_SOURCE_GETTER ? TA_NATIVE_GET_REGEXP_SOURCE :
        getter == TA_REGEX_FLAGS_GETTER ? TA_NATIVE_GET_REGEXP_FLAGS :
        getter == TA_REGEX_FLAG_GETTER ? TA_NATIVE_GET_REGEXP_HASINDICES : TA_NATIVE_GET_REGEXP_GLOBAL + getter - TA_REGEX_FLAG_GETTER - 1;
    *out = (ta_accessor_descriptor){ta_pack_value(TA_NATIVE, get),
        parent ? ta_pack_value(TA_NATIVE, TA_NATIVE_SET_OBJECT_PROTO) : ta_pack_value(TA_VOID, 0)};
    return true;
}

/* A built-in's accessor in a program without a dispatcher, which calls no function by value but can
 * still read a built-in's getter (Map[Symbol.species]) or assign through its setter: the native
 * answers in a call window, as one called through a value does. A setter's result is the value
 * assigned, saved below the window; a native that starts a frame returns it from there. */
static bool ta_native_accessor(ta_tinyscript_executor *state, const ta_accessor_call *call)
{
    uint32_t frames = state->session.frame_count;
    if (call->setter && !ta_push_slot(state, call->result)) return false;
    if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->target) ||
        !ta_push_slot(state, call->setter ? call->argument : ta_pack_value(TA_VOID, 0)) ||
        !ta_call_native(state, (ta_native_frame){1, false, false, false, false, false})) return false;
    if (!call->setter) return true;
    if (state->session.frame_count == frames) --state->hot.value_count;
    else ta_frame_top(state)->return_mode = TA_RETURN_SAVED;
    return true;
}

bool ta_enter_accessor(ta_tinyscript_executor *state, const ta_accessor_call *call)
{
    /* A linked image that calls nothing has no dispatch of its own (a Script of assignments): the
     * program's runs the accessor, under a bridge that gives the image back. */
    if (!state->session.module->dispatch && state->session.module->linked && state->session.program->dispatch) {
        if (!ta_linked_bridge(state, state->hot.value_count, false)) return false;
        state->session.module = state->session.program;
    } else if (!state->session.module->dispatch)
        return ta_tag_kind(call->target.bits) == TA_NATIVE ? ta_native_accessor(state, call) : ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    /* The program's dispatch runs a program accessor in the program's guest realm, under a bridge that
     * gives the caller's back (p4-realms); a linked image's dispatch keeps its own. */
    else if (__builtin_expect(state->session.guest_realm != 0, 0) && !state->session.module->linked &&
        (!ta_linked_bridge(state, state->hot.value_count, false) || !ta_guest_realm_switch(state, 0))) return false;
    const ta_prepared_function *fn = &state->session.module->functions[state->session.module->dispatch - 1];
    unsigned width = fn->type->count - 3u;
    if (call->setter && !width) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (call->setter && !ta_push_slot(state, call->result)) return false;
    if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->target)) return false;
    for (unsigned i = 0; i < width; ++i)
        if (!ta_push_slot(state, i == 0 && call->setter ? call->argument : ta_pack_value(TA_VOID, 0))) return false;
    if (!ta_push(state, call->setter) || !ta_start_frame(state, fn)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_frame_top(state)->return_mode = call->setter ? TA_RETURN_SAVED : TA_RETURN_PLAIN;
    return true;
}

/* A compiled call of a collection's method (m.get(k), s.add(v), ...) runs its intrinsic only while
 * the method it names is the built-in one (ta_collection_plain); otherwise it calls the method
 * Get(collection, name) finds, through the dispatch function, its result converted to the
 * intrinsic's: a truth for has and delete, nothing for clear, the table's handle for set and add. */
typedef struct { uint16_t intrinsic, native; uint8_t kind, arity, mode; } ta_collection_method;
static const ta_collection_method ta_collection_methods[] = {
    {TA_INTRINSIC_MAP_SET, TA_NATIVE_MAP_SET, TA_MAP, 2, TA_RETURN_TABLE},
    {TA_INTRINSIC_MAP_GET, TA_NATIVE_MAP_GET, TA_MAP, 1, TA_RETURN_PLAIN},
    {TA_INTRINSIC_MAP_HAS, TA_NATIVE_MAP_HAS, TA_MAP, 1, TA_TRAP_HAS},
    {TA_INTRINSIC_MAP_DELETE, TA_NATIVE_MAP_DELETE, TA_MAP, 1, TA_TRAP_HAS},
    {TA_INTRINSIC_MAP_CLEAR, TA_NATIVE_MAP_CLEAR, TA_MAP, 0, TA_RETURN_DISCARD},
    {TA_INTRINSIC_SET_ADD_VALUE, TA_NATIVE_SET_ADD, TA_SET, 1, TA_RETURN_TABLE},
    {TA_INTRINSIC_SET_HAS_VALUE, TA_NATIVE_SET_HAS, TA_SET, 1, TA_TRAP_HAS},
    {TA_INTRINSIC_SET_DELETE_VALUE, TA_NATIVE_SET_DELETE, TA_SET, 1, TA_TRAP_HAS},
    {TA_INTRINSIC_SET_CLEAR, TA_NATIVE_SET_CLEAR, TA_SET, 0, TA_RETURN_DISCARD},
};

/* Whether every method of the kind's prototype a compiled call names is the built-in one, which the
 * prototype of a collection without own properties holds; remembered until a prototype is written. */
static bool ta_collection_methods_builtin(ta_tinyscript_executor *state, ta_binary64 collection)
{
    uint8_t kind = ta_tag_kind(collection.bits);
    ta_binary64 prototype = ta_parent_ref(state, collection);
    for (size_t row = 0; row < sizeof ta_collection_methods / sizeof ta_collection_methods[0]; ++row) {
        if (ta_collection_methods[row].kind != kind) continue;
        ta_key key = ta_native_key(ta_collection_methods[row].native);
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (!ta_chain_lookup(state, (ta_key_query){prototype, &key}, &method) ||
            method != ta_pack_value(TA_NATIVE, ta_collection_methods[row].native).bits) return false;
    }
    ta_hot_state *hot = ta_hot(state);
    hot->collection_plain[kind == TA_SET] = hot->field_epoch;
    return true;
}

static bool ta_collection_live(ta_tinyscript_executor *state, const ta_collection_method *row)
{
    ta_binary64 arguments[2];
    for (unsigned i = row->arity; i > 0; --i) arguments[i - 1] = ta_pop_slot(state);
    ta_binary64 receiver = ta_pack_value(row->kind, ta_pop(state));
    ta_key key = ta_native_key(row->native);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){receiver, &key}, &method);
    if (ta_tag_kind(method) == TA_ACCESSOR || method == ta_proxy_on_chain())
        return ta_unsupported(state, "a collection method that a getter or a Proxy gives");
    if (!state->session.module->dispatch) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    const ta_prepared_function *fn = &state->session.module->functions[state->session.module->dispatch - 1];
    if (fn->type->count < 3u + row->arity) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    if (!ta_push_slot(state, receiver) || !ta_push_slot(state, (ta_binary64){.bits = method})) return false;
    for (unsigned i = 0; i < fn->type->count - 3u; ++i)
        if (!ta_push_slot(state, i < row->arity ? arguments[i] : ta_pack_value(TA_VOID, 0))) return false;
    if (!ta_push(state, row->arity) || !ta_start_frame(state, fn)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_frame_top(state)->return_mode = row->mode;
    return true;
}

bool ta_collection_call(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    bool map = intrinsic >= TA_INTRINSIC_MAP_NEW && intrinsic <= TA_INTRINSIC_MAP_CLEAR;
    /* The built-ins' own bodies use the collections' internal methods, never the live ones. */
    if (state->session.module != &ta_builtins_module)
        for (size_t row = 0; row < sizeof ta_collection_methods / sizeof ta_collection_methods[0]; ++row) {
            if (ta_collection_methods[row].intrinsic != intrinsic) continue;
            ta_binary64 handle = state->hot.values[state->hot.value_count - 1u - ta_collection_methods[row].arity];
            uint8_t kind = ta_collection_methods[row].kind;
            const ta_ordered_table *table = ta_table_at(state, handle.number, kind);
            if (table != NULL && !ta_collection_plain(state, table, kind) &&
                (table->properties || !ta_collection_methods_builtin(state, ta_pack_value(kind, handle.number))))
                return ta_collection_live(state, &ta_collection_methods[row]);
            break;
        }
    return map ? ta_map_instruction(state, intrinsic, false) : ta_set_instruction(state, intrinsic, false);
}

bool ta_call_unary(ta_tinyscript_executor *state)
{
    ta_binary64 arg = state->hot.values[--state->hot.value_count];
    ta_binary64 target = state->hot.values[--state->hot.value_count];
    if (ta_identity_conversion(target, arg)) return ta_push_slot(state, arg);
    if (ta_tag_kind(target.bits) == TA_NATIVE && (uint32_t)target.bits == TA_NATIVE_GLOBAL_NUMBER &&
        !ta_object_type(ta_tag_kind(arg.bits)))
        return ta_push_slot(state, arg) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER) &&
            ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_pop(state)));
    if (!state->session.module->dispatch) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    const ta_prepared_function *fn = &state->session.module->functions[state->session.module->dispatch - 1];
    if (fn->type->count < 4u) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    if (!ta_push_slot(state, undef) || !ta_push_slot(state, target) || !ta_push_slot(state, arg)) return false;
    for (unsigned i = 4; i < fn->type->count; ++i)
        if (!ta_push_slot(state, undef)) return false;
    return ta_push(state, 1) && (ta_start_frame(state, fn) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT));
}

/* A JSON.parse or JSON.stringify intrinsic whose member was replaced (d-patched-builtins): the live
 * property is called instead, with JSON as its receiver and the intrinsic's arguments, trailing
 * undefined ones left out, through the image's dispatch, as ta_call_unary calls; an accessor is read by Get first (builtins/json.ts). */
bool ta_call_live_static(ta_tinyscript_executor *state, ta_static_call call)
{
    if (ta_tag_kind(call.live[1]) == TA_ACCESSOR) { /* Get(JSON, key) runs the getter (builtins/json.ts). */
        ta_binary64 operands[6] = {{.bits = call.live[0]}, ta_pack_value(TA_STRING, (double)TA_NATIVE_NAME_REFERENCE + call.id),
            ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0), ta_pack_value(TA_NUMBER, call.written)};
        for (unsigned i = call.count; i > 0; --i) operands[1 + i] = state->hot.values[--state->hot.value_count];
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_JSON_CALL_LIVE, operands, 6, false, TA_RETURN_PLAIN});
    }
    if (!state->session.module->dispatch) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    const ta_prepared_function *fn = &state->session.module->functions[state->session.module->dispatch - 1];
    if (fn->type->count < 4u) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    ta_binary64 arguments[3];
    unsigned count = call.count < 3 ? call.count : 3, width = fn->type->count - 3;
    for (unsigned i = count; i > 0; --i) arguments[i - 1] = state->hot.values[--state->hot.value_count];
    if (call.written < count) count = call.written;
    if (count > width) return ta_unsupported(state, "a JSON call with more arguments than the image's frame");
    if (!ta_push_slot(state, (ta_binary64){.bits = call.live[0]}) || !ta_push_slot(state, (ta_binary64){.bits = call.live[1]})) return false;
    for (unsigned i = 0; i < width; ++i)
        if (!ta_push_slot(state, i < count ? arguments[i] : ta_pack_value(TA_VOID, 0))) return false;
    return ta_push(state, count) && (ta_start_frame(state, fn) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT));
}

bool ta_set_plan(ta_tinyscript_executor *state, ta_accessor_call *call, ta_accessor_call plan)
{
    if (!call) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *call = plan;
    call->setter = true;
    return ta_push_slot(state, plan.result);
}

bool ta_complete_access(ta_tinyscript_executor *state, const ta_accessor_call *call)
{
    if (!call->target.bits) return true;
    --state->hot.value_count;
    if (call->trap && call->argument.bits) { /* A Proxy's operation in builtins/proxy.ts (ta_proxy_access). */
        ta_binary64 arguments[4];
        uint32_t count = call->arity;
        state->hot.value_count -= count;
        for (uint32_t i = 0; i < count; ++i) arguments[i] = state->hot.values[state->hot.value_count + i];
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){(uint32_t)call->argument.bits, arguments, count, false,
            call->trap == TA_TRAP_HAS ? TA_TRAP_HAS : TA_RETURN_PLAIN});
    }
    return call->trap ? ta_enter_trap(state, call) : ta_enter_accessor(state, call);
}

bool ta_read_getter(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *bits)
{
    if (!ta_raw_getter(*bits)) return true;
    if (*bits == ta_tag_prefix(0)) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NULL || kind == TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid __proto__ receiver");
        if (kind == TA_SYMBOL || kind == TA_BOOLEAN || kind == TA_STRING || kind == TA_NUMBER || kind == TA_BIGINT) {
            if (!ta_get_primitive_prototype(state, kind)) return false;
            *bits = ta_pack_value(TA_RECORD, ta_pop(state)).bits;
            return true;
        }
        ta_binary64 parent;
        if (!ta_parent_of(state, receiver, &parent)) return false;
        *bits = parent.bits;
        return true;
    }
    uint32_t getter = (uint32_t)*bits;
    bool source = getter == TA_REGEX_SOURCE_GETTER, flag = getter >= TA_REGEX_FLAG_GETTER;
    if (ta_tag_kind(receiver.bits) != TA_RECORD)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
    if (receiver.bits == ta_pack_value(TA_RECORD, state->hot.well_known[TA_WELL_KNOWN_REGEXP_PROTOTYPE]).bits) {
        *bits = flag ? ta_pack_value(TA_VOID, 0).bits : ta_pack_value(TA_STRING, source ? TA_FIELD_EMPTY_REGEX : INT32_MIN).bits;
        return true;
    }
    const ta_object *entry = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (entry && getter == TA_REGEX_FLAGS_GETTER) {
        /* A RegExp with no own property but its lastIndex, on %RegExp.prototype%, has its own flags;
         * any other object's are read one property at a time. */
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(receiver));
        if (!entry->value.ordinary.regexp || !record || record->field_count != 1 ||
            record->prototype.bits != ta_pack_value(TA_RECORD, state->hot.well_known[TA_WELL_KNOWN_REGEXP_PROTOTYPE]).bits)
            return ta_regexp_object_flags(state, receiver, bits);
    }
    if (!entry || !entry->value.ordinary.regexp)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
    uint32_t regexp = entry->value.ordinary.regexp;
    if (flag) {
        uint32_t set = (uint32_t)ta_unpack_scalar((ta_binary64){.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_SET)});
        *bits = ta_pack_value(TA_BOOLEAN, (set >> (getter - TA_REGEX_FLAG_GETTER)) & 1u).bits;
        return true;
    }
    *bits = ta_regexp_fact(state, regexp, source ? TA_REGEXP_FACT_SOURCE : TA_REGEXP_FACT_FLAGS);
    return true;
}

bool ta_read_field_miss(ta_tinyscript_executor *state, ta_field_read *read, const ta_record *record)
{
    ta_key key;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, read->name), &key)) return false;
    /* A typed array answers a numeric name ("1", "-0") itself, and its elements change without a named write. */
    if (__builtin_expect(ta_typed_indices(record), 0) && ta_numeric_key(&key)) return ta_typed_get(state, (ta_typed_element){record, &key}, &read->value);
    /* What the record's own keys are known as once it lacks the name, as the register loop's inherited
     * reads key them: its layout, or 0 for a record of a few fields or a table; UINT32_MAX when its
     * chain's answer is not kept. */
    uint32_t layout = 0;
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        uint32_t slot = ta_shape_find(shape, &key);
        if (slot < shape->count) {
            uint32_t identity = shape->identity;
            uint32_t i = ta_layout_cache_index(identity, read->name);
            state->layout_fields[i].layout = identity;
            state->layout_fields[i].name = read->name;
            state->layout_fields[i].slot = slot;
            state->layout_fields[i].epoch = state->layout_epoch;
            read->value = ta_field_value(record, slot);
            return true;
        }
        layout = shape->identity;
    } else if (record->field_count < TA_RECORD_TABLE) {
        /* ta_read_field compared references: the same name spelled by another string is found here. */
        for (uint32_t i = 0; i < record->field_count && layout == 0; ++i)
            if (ta_same_property(&ta_record_pairs(record)[i].key, &key)) layout = UINT32_MAX;
    } else if (ta_map_get(record->table, &key, &read->value)) layout = UINT32_MAX;
    uint32_t parent = (uint32_t)record->prototype.bits;
    if (record->indices != TA_INDICES_NONE || key.type != TA_STRING || ta_tag_kind(record->prototype.bits) != TA_RECORD || parent == 0)
        layout = UINT32_MAX;
    ta_inherited_read query = {.layout = layout, .prototype = parent, .name = read->name};
    ta_inherited_read *inherited = layout == UINT32_MAX ? NULL : ta_inherited_set(state, &query);
    const ta_inherited_read *hit = inherited ? ta_inherited_find(&state->hot, inherited, &query) : NULL;
    if (hit) {
        /* Answered for the layout and the prototype: no entry per instance. */
        read->value = hit->value;
        return true;
    }
    read->value = ta_tag_prefix(TA_VOID);
    bool found = ta_record_lookup(state, (ta_record_key){record, &key}, &read->value);
    if (__builtin_expect(read->value == ta_proxy_on_chain(), 0)) return true; /* Never cached: the general path reads it. */
    /* A data value the chain holds, past no getter, every record of the layout and the prototype reads
     * alike while no prototype is written (field_epoch). */
    if (inherited && (found || !state->hot.has_proxies) && ta_tag_kind(read->value) != 0 && ta_tag_kind(read->value) != TA_ACCESSOR &&
        !ta_raw_getter(read->value) && !ta_live_name(key.tail)) {
        query.value = read->value;
        query.epoch = ta_inherited_epoch(&state->hot, &query);
        inherited[1] = inherited[0];
        inherited[0] = query;
        return true;
    }
    if (!ta_read_getter(state, ta_record_ref(record), &read->value)) return false;
    if (__builtin_expect(read->value == ta_proxy_on_chain(), 0)) return true; /* The flags getter's call: the general path plans it. */
    /* Named writes invalidate this cache regardless of which ancestor owns
     * the property. Typed Array writes can change indices and length without
     * a named write; always read those two forms from their backing store. */
    if (key.type == TA_STRING && !ta_live_name(key.tail)) {
        ta_note_cached_record(&state->hot, read->object);
        state->hot.fields[ta_field_cache_index(read->object, read->name)] = *read;
    }
    return true;
}

static unsigned ta_iterator_alias(uint8_t kind, const ta_key *key)
{
    if (key->type == TA_SYMBOL && (int32_t)key->bits == TA_WELL_KNOWN_ITERATOR) {
        switch (kind) {
            case TA_ARRAY: return TA_NATIVE_ARRAY_VALUES;
            case TA_SET: return TA_NATIVE_PROTO_SET_VALUES;
            case TA_MAP: return TA_NATIVE_PROTO_MAP_ENTRIES;
            case TA_STRING: return TA_NATIVE_PROTO_STRING_ITERATOR;
        }
    }
    if (kind == TA_SET && key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("keys")))
        return TA_NATIVE_PROTO_SET_VALUES;
    return 0;
}

unsigned ta_member_function(const ta_tinyscript_executor *state, uint8_t kind, const ta_key *key)
{
    unsigned alias = ta_iterator_alias(kind, key);
    if (alias) return alias;
    ta_string_view name;
    if (key->type != TA_STRING || !ta_string_view_at(state, key->value, &name)) return TA_NATIVE_INVALID;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    if (ta_same_property(key, &constructor))
        for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot)
            if (!ta_constructors[slot].error && ta_constructors[slot].kind == kind) return ta_constructors[slot].id;
    for (unsigned at = 0; at < sizeof ta_native_aliases / sizeof ta_native_aliases[0]; ++at)
        if (ta_native_aliases[at].owner == kind && ta_equals_ascii(name.units, ta_text(ta_native_aliases[at].name)))
            return ta_native_aliases[at].id;
    for (unsigned owner = 0; owner < sizeof ta_native_owners / sizeof ta_native_owners[0]; ++owner) {
        if (ta_native_owners[owner].owner != kind) continue;
        const uint16_t *ids = ta_native_by_owner + ta_native_owners[owner].first;
        for (unsigned at = 0; at < ta_native_owners[owner].count; ++at) {
            unsigned id = ids[at];
            if (id <= TA_NATIVE_ERROR_TOSTRING || id == TA_NATIVE_PROTO_STRING_ITERATOR) continue;
            const ta_native_method *method = ta_native_method_at(id);
            if (ta_equal(name.units, (ta_bytes){method->units, method->length})) return id;
        }
        break;
    }
    return TA_NATIVE_INVALID;
}

/* Skip Object.prototype names that an intermediate built-in prototype
 * overrides. Object methods stay virtual until code requests the prototype. */
bool ta_inherited_method(const ta_tinyscript_executor *state, ta_property_reference field, ta_binary64 *value)
{
    if (field.key->type != TA_STRING) return false;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    if (field.owner == TA_RECORD && ta_same_property(field.key, &constructor)) {
        if (state->hot.root) return ta_record_own(state->hot.root, field.key, &value->bits);
        *value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT);
        return true;
    }
    for (unsigned id = 1; id <= TA_NATIVE_PROPERTYISENUMERABLE; ++id) {
        ta_key name = ta_native_key(id);
        if (!ta_same_property(&name, field.key)) continue;
        if (id == TA_NATIVE_VALUEOF && !ta_object_type(field.owner)) return false;
        if (id == TA_NATIVE_TOSTRING && (!ta_object_type(field.owner) || field.owner == TA_ARRAY ||
            field.owner == TA_NATIVE || field.owner == TA_FUNCTION)) return false;
        if (state->hot.root) return ta_record_own(state->hot.root, field.key, &value->bits);
        *value = ta_pack_value(TA_NATIVE, id);
        return true;
    }
    return false;
}

bool ta_array_prototype(ta_tinyscript_executor *state)
{
    if (state->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE]) return ta_push(state, state->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE]);
    if (!ta_ensure_root(state) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    ta_array *array = ta_new_array_at(state, handle);
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (ta_native_method_at(id)->owner != TA_ARRAY) continue;
        ta_map_pair field = {.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id).bits};
        field.key.hidden = true;
        if (!ta_array_store(array, &field, (ta_store_mode){&state->hot.managed, false})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_map_pair iterator = {.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits};
    iterator.key.hidden = true;
    if (!ta_array_store(array, &iterator, (ta_store_mode){&state->hot.managed, false})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* Array.prototype[@@unscopables] (ECMA-262 23.1.3.41): a record with a null prototype naming,
     * each true, the methods a with statement does not bind; read-only, hidden, configurable. */
    static const uint8_t unscopable[] = {TA_NATIVE_ARRAY_AT, TA_NATIVE_PROTO_ARRAY_COPYWITHIN, TA_NATIVE_ARRAY_ENTRIES,
        TA_NATIVE_PROTO_ARRAY_FILL, TA_NATIVE_PROTO_ARRAY_FIND, TA_NATIVE_PROTO_ARRAY_FINDINDEX, TA_NATIVE_PROTO_ARRAY_FINDLAST,
        TA_NATIVE_PROTO_ARRAY_FINDLASTINDEX, TA_NATIVE_PROTO_ARRAY_FLAT, TA_NATIVE_PROTO_ARRAY_FLATMAP, TA_NATIVE_ARRAY_INCLUDES,
        TA_NATIVE_ARRAY_KEYS, TA_NATIVE_ARRAY_TO_REVERSED, TA_NATIVE_PROTO_ARRAY_TOSORTED, TA_NATIVE_PROTO_ARRAY_TOSPLICED,
        TA_NATIVE_ARRAY_VALUES};
    if (!ta_new_record(state, NULL, NULL)) return false;
    uint32_t names = (uint32_t)ta_pop(state);
    ta_record *list = ta_new_record_at(state, names);
    for (size_t i = 0; i < sizeof unscopable; ++i) {
        ta_map_pair name = {.key = ta_native_key(unscopable[i]), .value = ta_pack_value(TA_BOOLEAN, 1).bits};
        if (!ta_record_put(list, &name, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_map_pair unscopables = {.key = ta_protocol_key(TA_WELL_KNOWN_UNSCOPABLES), .value = ta_pack_value(TA_RECORD, names).bits};
    unscopables.key.hidden = unscopables.key.read_only = true;
    ta_note_read_only_key(state, &unscopables.key);
    if (!ta_array_store(array, &unscopables, (ta_store_mode){&state->hot.managed, false})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits};
    constructor.key.hidden = true;
    if (!ta_array_store(array, &constructor, (ta_store_mode){&state->hot.managed, false})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    array->prototype = ta_record_ref(state->hot.root);
    ta_mark_prototype(state, ta_pack_value(TA_ARRAY, handle));
    state->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE] = handle;
    return ta_push(state, handle);
}

bool ta_parent_of(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *parent)
{
    if (ta_tag_kind(receiver.bits) == TA_FUNCTION && !ta_cached_function_record(state, receiver)) {
        /* A generator function's parent is %GeneratorFunction.prototype%, an async function's
         * %AsyncFunction.prototype%, and another guest realm's function's that realm's
         * Function.prototype (p4-realms), each made with its properties. */
        ta_binary64 properties = receiver;
        uint8_t kind = ta_function_info(state, receiver).callable_kind;
        bool made = (unsigned)(kind - TA_JS_GENERATOR) <= TA_JS_ASYNC_GENERATOR - TA_JS_GENERATOR ||
            (state->linked && ta_function_realm(state, receiver) != 0);
        if (made && !ta_function_properties(state, &properties)) return false;
    }
    if (ta_tag_kind(receiver.bits) == TA_ITERATOR && !ta_iterator_properties(state, &receiver)) return false;
    *parent = ta_parent_ref(state, receiver);
    if ((uint32_t)parent->bits) return true;
    if (ta_tag_kind(parent->bits) == TA_ARRAY) {
        if (!ta_array_prototype(state)) return false;
        *parent = ta_pack_value(TA_ARRAY, ta_pop(state));
    } else if (ta_tag_kind(parent->bits) == TA_RECORD) {
        if (!ta_ensure_root(state)) return false;
        *parent = ta_record_ref(state->hot.root);
    }
    return true;
}

/* String exotic own indices name UTF-16 code units, even inside a
 * surrogate pair. Length and indices stay virtual and allocate no cells. */
static bool ta_string_property(ta_tinyscript_executor *state, ta_property_query query, bool write)
{
    ta_binary64 receiver = query.receiver, name = query.name;
    if (write) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to a string primitive");
    ta_key key;
    ta_string_view string;
    if (!ta_property_key(state, name, &key) || !ta_string_view_at(state, ta_unpack_scalar(receiver), &string)) return false;
    size_t length = string.units.length / 2;
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (ta_text_index(string.units, &key)) {
        value = ta_unit_value(string.units, (size_t)key.value);
    } else if (key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"))) {
        value = ta_pack_value(TA_NUMBER, (double)length);
    } else {
        bool found;
        if (state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE]) {
            found = ta_record_lookup(state, (ta_record_key){ta_record_at(state, state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE]), &key}, &value.bits);
        } else {
            unsigned id = ta_member_function(state, TA_STRING, &key);
            found = id != 0;
            if (found) value = ta_pack_value(TA_NATIVE, id);
            else found = ta_record_lookup(state, (ta_record_key){state->hot.root, &key}, &value.bits) ||
                ta_inherited_method(state, (ta_property_reference){TA_STRING, &key}, &value);
        }
        bool default_proto = !found && !state->hot.root && key.type == TA_STRING &&
            ta_equal(key.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name});
        if (default_proto || value.bits == ta_tag_prefix(0)) {
            if (!ta_get_primitive_prototype(state, TA_STRING)) return false;
            value = ta_pack_value(TA_RECORD, ta_pop(state));
        }
    }
    return ta_push_slot(state, value);
}

/* Original intrinsic IDs are stable in WASM images. Once a prototype is
 * materialized its current property is captured before argument evaluation. */
bool ta_builtin_override(ta_tinyscript_executor *state)
{
    uint32_t intrinsic = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 receiver = state->hot.values[--state->hot.value_count];
    unsigned id = intrinsic < TA_ALL_INTRINSICS ? ta_intrinsics[intrinsic].native : 0;
    if (!id || ta_tag_kind(receiver.bits) != TA_STRING || ta_native_method_at(id)->owner != TA_STRING)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 value = {.bits = ta_tag_prefix(0)};
    if (state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE]) {
        ta_key key = ta_native_key(id);
        value = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, (ta_record_key){ta_record_at(state, state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE]), &key}, &value.bits);
        if (value.bits == ta_pack_value(TA_NATIVE, id).bits) value.bits = ta_tag_prefix(0);
    }
    return ta_push_slot(state, value);
}

/* Error.prototype's stack is an accessor with a native setter: a write of that key alone looks for
 * it, once the prototype is made. */
static bool ta_error_stack_key(const ta_tinyscript_executor *state, const ta_key *key)
{
    static const uint8_t stack[] = {'s', 't', 'a', 'c', 'k'};
    /* Its UTF-16 length first: most keys differ there, before the call. */
    return key->type == TA_STRING && key->tail.length == 2 * sizeof stack &&
        ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR) &&
        ta_equals_ascii(key->tail, (ta_bytes){stack, sizeof stack});
}

/* Whether a read-only key of the name may be on some chain: false when no global is the host's and
 * neither the session's mask nor the image's filter holds the name. */
static bool ta_readonly_possible(const ta_tinyscript_executor *state, const ta_key *key)
{
    return state->session.host_globals || (state->hot.read_only_mask & (UINT32_C(1) << (ta_key_hash(key) & 31u))) ||
        ta_key_filter_may_hold(&state->session.program->image.read_only_keys, key);
}

bool ta_readonly_property(const ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key)
{
    if (!ta_readonly_possible(state, key)) return false;
    ta_binary64 holder;
    if (!ta_chain_holder(state, (ta_key_query){receiver, key}, &holder) || !(uint32_t)holder.bits) return false;
    if (ta_tag_kind(holder.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, (uint32_t)holder.bits);
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) return array->length_read_only;
        const ta_key *stored = ta_array_stored_key(array, key);
        return stored && stored->read_only;
    }
    const ta_key *stored;
    if (ta_callable(holder)) {
        const ta_record *storage = ta_cached_function_record(state, holder);
        if (!storage) return false; /* A callable proxy on the chain (ta_proxy_on_chain) holds no record. */
        stored = ta_own_key(storage, key);
    } else {
        if (ta_tag_kind(holder.bits) != TA_RECORD) return false; /* A proxy on the chain among them. */
        const ta_record *record = ta_record_at(state, (uint32_t)holder.bits);
        if (ta_numeric_key(key) && ta_immutable_view(record)) return true;
        stored = ta_own_key(record, key);
    }
    return stored && (stored->host_owned || stored->read_only);
}
/* Function identity and callability remain on the tagged function. Ordinary
 * descriptors live on a private record, shared by every alias in this realm. */

/* Private elements (ECMA-262 7.3.31-7.3.34). An object's private elements are own properties under
 * private keys (ta_private_key), which no reflection lists, no freeze changes and no prototype
 * walk reaches: each access below reads the receiver's own properties only. */
bool ta_private_key(ta_tinyscript_executor *state, ta_binary64 name, ta_key *key)
{
    if (!ta_property_key(state, name, key)) return false;
    key->hidden = key->private_name = true;
    return true;
}

/* A Proxy has [[PrivateElements]] as every object does (7.3.31), but no record to hold them: they live
 * in a weak table of the private name's (a field's name or a class's brand), keyed by the proxies
 * that hold it, which its symbol's otherwise unused brand names (0 until the first is added). No trap
 * runs for them. The table holds an element while both its proxy and its name live. */
static ta_ordered_table *ta_private_holders(const ta_tinyscript_executor *state, const ta_key *key)
{
    const ta_object *name = ta_object_at(state, key->value, TA_OBJECT_SYMBOL);
    if (!name || !name->value.symbol.brand ||
        (name->value.symbol.private_kind != TA_PRIVATE_FIELD && name->value.symbol.private_kind != TA_PRIVATE_BRAND)) return NULL;
    return ta_table_at(state, name->value.symbol.brand, TA_WEAK_MAP);
}

static bool ta_proxy_holder_key(ta_tinyscript_executor *state, ta_binary64 proxy, ta_key *key)
{
    *key = (ta_key){.type = ta_tag_kind(proxy.bits), .value = ta_unpack_scalar(proxy)};
    return ta_make_key(state, key) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

static bool ta_proxy_private_store(ta_tinyscript_executor *state, ta_binary64 proxy, const ta_map_pair *element)
{
    ta_map_pair entry = {.value = element->value};
    if (!ta_proxy_holder_key(state, proxy, &entry.key)) return false;
    ta_ordered_table *holders = ta_private_holders(state, &element->key);
    if (!holders) {
        holders = ta_allocate(ta_heap_arena(state), sizeof *holders, _Alignof(ta_ordered_table));
        if (!holders) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *holders = (ta_ordered_table){.mapped = true, .weak = true};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = holders})) return false;
        uint32_t handle = (uint32_t)ta_pop(state);
        ta_object *name = ta_object_at(state, element->key.value, TA_OBJECT_SYMBOL);
        if (!name) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        name->value.symbol.brand = handle;
    }
    return ta_map_put(holders, &entry, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* An object's own private element: its record (a function's, an iterator's or a collection's
 * properties) or its array, or a Proxy's (ta_private_holders). Other built-in objects hold none: a
 * module namespace is not extensible, so none is ever added to one. */
typedef struct { ta_binary64 holder; const ta_key *key; uint64_t value; bool present; } ta_private_lookup;

static bool ta_private_own(ta_tinyscript_executor *state, ta_private_lookup *lookup)
{
    if (__builtin_expect(ta_proxy_object(state, lookup->holder) != NULL, 0)) {
        const ta_ordered_table *holders = ta_private_holders(state, lookup->key);
        ta_key proxy;
        if (!ta_proxy_holder_key(state, lookup->holder, &proxy)) return false;
        lookup->present = holders && ta_map_get(holders, &proxy, &lookup->value);
        return true;
    }
    if (!ta_function_properties(state, &lookup->holder)) return false;
    uint8_t kind = ta_tag_kind(lookup->holder.bits);
    double ref = ta_unpack_scalar(lookup->holder);
    if (kind == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        lookup->present = ta_record_own(record, lookup->key, &lookup->value);
        return true;
    }
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ref);
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        lookup->present = ta_array_get(array, lookup->key, &lookup->value);
        return true;
    }
    lookup->present = false; /* No other built-in object holds private elements (ta_private_store). */
    return true;
}

/* Stores an element the holder has (define false) or adds one (define true). */
typedef struct { ta_binary64 holder; const ta_map_pair *element; bool define; } ta_private_write;

static bool ta_private_store(ta_tinyscript_executor *state, ta_private_write write)
{
    ta_binary64 holder = write.holder;
    const ta_map_pair *element = write.element;
    bool define = write.define;
    if (__builtin_expect(ta_proxy_object(state, holder) != NULL, 0)) return ta_proxy_private_store(state, holder, element);
    uint8_t kind = ta_tag_kind(holder.bits);
    if (define && kind == TA_NAMESPACE) /* Its [[IsExtensible]] is false (10.4.6.3). */
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a private element to a non-extensible object");
    if (define && ta_side_properties_type(kind) && !ta_collection_properties(state, &holder, true)) return false;
    if (!ta_function_properties(state, &holder)) return false;
    double ref = ta_unpack_scalar(holder);
    if (ta_tag_kind(holder.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ref);
        ta_array *writable = array ? ta_writable_array(state, array, ref) : NULL;
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (define && writable->nonextensible)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a private element to a non-extensible object");
        return ta_array_store(writable, element, (ta_store_mode){&state->hot.managed, false}) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    const ta_record *record = ta_tag_kind(holder.bits) == TA_RECORD ? ta_record_at(state, ref) : NULL;
    if (!record) return ta_unsupported(state, "a private element of a built-in object that is neither ordinary nor an array");
    if (define && record->nonextensible)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a private element to a non-extensible object");
    ta_record *writable = ta_writable_record(state, record);
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* A new field or brand extends the record's layout, as a data property does. */
    if (define && !element->key.read_only) {
        if (!ta_put_data_field(state, writable, element)) return false;
    } else if (!ta_record_store(writable, element, (ta_store_mode){&state->hot.managed, define})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_invalidate_record_fields(state, writable);
    return true;
}

bool ta_private_define(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_map_pair *element)
{
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a private element to a primitive");
    if (__builtin_expect(ta_proxy_object(state, receiver) != NULL, 0)) {
        ta_binary64 arguments[] = {receiver, ta_pack_value(TA_SYMBOL, element->key.value), {.bits = element->value}};
        return ta_call_builtin_bc(state, &(ta_builtin_bc_call){TA_BUILTIN_BC_OBJ_PRIVATE_ADD, arguments, 3, false, TA_RETURN_DISCARD});
    }
    return ta_private_add(state, receiver, element);
}

bool ta_private_add(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_map_pair *element)
{
    ta_private_lookup lookup = {.holder = receiver, .key = &element->key};
    if (!ta_private_own(state, &lookup)) return false;
    if (lookup.present) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot initialize a private element twice on one object");
    return ta_private_store(state, (ta_private_write){receiver, element, true});
}

bool ta_private_method(ta_tinyscript_executor *state, const ta_private_definition *definition)
{
    ta_symbol name;
    const ta_symbol *found = ta_private_symbol(state, definition->name);
    if (!found || (found->private_kind != TA_PRIVATE_METHOD && found->private_kind != TA_PRIVATE_ACCESSOR))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    name = *found;
    ta_object *brand = ta_object_at(state, name.brand, TA_OBJECT_SYMBOL);
    if (!brand) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    brand->value.symbol.description = definition->home.bits;
    ta_map_pair element = {.value = definition->method.bits};
    if (!ta_private_key(state, definition->name, &element.key)) return false;
    element.key.read_only = element.key.permanent = true;
    if (definition->accessor) {
        ta_private_lookup lookup = {.holder = definition->home, .key = &element.key};
        if (!ta_private_own(state, &lookup)) return false;
        ta_accessor_descriptor pair = {ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0)};
        if (lookup.present && !ta_accessor_pair(state, lookup.value, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (definition->accessor == TA_METHOD_GET) pair.get = definition->method;
        else pair.set = definition->method;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = pair})) return false;
        element.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        element.key.read_only = false;
    }
    return ta_private_store(state, (ta_private_write){definition->home, &element, true});
}

bool ta_private_access(ta_tinyscript_executor *state, const ta_private_request *request, ta_accessor_call *call)
{
    bool has = request->intrinsic == TA_INTRINSIC_PROPERTY_HAS, write = request->intrinsic == TA_INTRINSIC_PROPERTY_WRITE;
    const ta_symbol *found = ta_private_symbol(state, request->name);
    if (!found || found->private_kind == TA_PRIVATE_BRAND) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_symbol name = *found;
    if (!ta_object_type(ta_tag_kind(request->receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, has ? "Cannot look for a private name in a primitive" :
            "Cannot access a private element of a primitive");
    ta_key key, brand;
    if (!ta_private_key(state, request->name, &key)) return false;
    if (name.private_kind != TA_PRIVATE_FIELD && !ta_private_key(state, ta_pack_value(TA_SYMBOL, name.brand), &brand)) return false;
    ta_private_lookup lookup = {.holder = request->receiver, .key = name.private_kind == TA_PRIVATE_FIELD ? &key : &brand};
    if (!ta_private_own(state, &lookup)) return false;
    if (has) return ta_push(state, lookup.present);
    if (!lookup.present)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot access a private element of an object whose class did not add it");
    if (name.private_kind == TA_PRIVATE_FIELD) {
        if (!write) return ta_push_slot(state, (ta_binary64){.bits = lookup.value});
        ta_map_pair element = {.key = key, .value = request->value.bits};
        return ta_private_store(state, (ta_private_write){request->receiver, &element, false}) && ta_push_slot(state, request->value);
    }
    const ta_object *home = ta_object_at(state, name.brand, TA_OBJECT_SYMBOL);
    if (!home) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    lookup = (ta_private_lookup){.holder = {.bits = home->value.symbol.description}, .key = &key};
    if (!ta_private_own(state, &lookup)) return false;
    if (!lookup.present) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (name.private_kind == TA_PRIVATE_METHOD) {
        if (write) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a private method");
        return ta_push_slot(state, (ta_binary64){.bits = lookup.value});
    }
    ta_accessor_descriptor pair;
    if (!ta_accessor_pair(state, lookup.value, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (write) {
        if (!ta_callable(pair.set)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a private accessor without a setter");
        return ta_set_plan(state, call, (ta_accessor_call){.receiver = request->receiver, .target = pair.set, .argument = request->value, .result = request->value});
    }
    if (!ta_callable(pair.get)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot read a private accessor without a getter");
    return ta_push_slot(state, (ta_binary64){.bits = lookup.value});
}

/* A private name in a reference o.#x or #x in o. */
static inline bool ta_private_reference(const ta_tinyscript_executor *state, uint32_t intrinsic, ta_binary64 name)
{
    return ta_private_symbol(state, name) && (intrinsic == TA_INTRINSIC_PROPERTY_HAS ||
        intrinsic == TA_INTRINSIC_PROPERTY_WRITE || intrinsic == TA_INTRINSIC_PROPERTY_READ);
}

/* An access whose lookup met a Proxy or a typed array's numeric key on the chain of request's proxy
 * (ta_proxy_on_chain): that object's [[Get]], [[Set]] or [[HasProperty]], with the original receiver. */
static __attribute__((noinline, cold)) bool ta_proxy_chain_access(ta_tinyscript_executor *state, ta_proxy_request request, ta_accessor_call *call)
{
    ta_key key;
    if (!ta_property_key(state, request.name, &key)) return false;
    if (!ta_chain_holder(state, (ta_key_query){request.proxy, &key}, &request.proxy)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_byte_array_at(state, request.proxy))
        return ta_typedarray_access(state, &(ta_typed_access){request.intrinsic, request.proxy, request.receiver, request.value, &key, call});
    if (ta_tag_kind(request.proxy.bits) == TA_NAMESPACE) { /* Its [[Get]] and [[HasProperty]] ignore the receiver. */
        if (request.intrinsic == TA_INTRINSIC_PROPERTY_WRITE) /* Its [[Set]] answers false (10.4.6.9). */
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a property a module namespace object holds");
        return ta_module_namespace_access(state, request.intrinsic, (const ta_binary64[]){request.proxy, request.name});
    }
    if (!ta_proxy_object(state, request.proxy)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_proxy_access(state, &request, call);
}

/* Whether a write of a numeric key to receiver, whose parent is parent, meets a typed array on the
 * chain before an object holding the key: that typed array's [[Set]] answers (10.4.5.5), never
 * the receiver's own definition. A parent that is Object.prototype (0) or Array.prototype (0 in an
 * array) has none on its chain, so only another parent is looked through. */
static bool ta_typed_parent(const ta_tinyscript_executor *state, ta_key_query query, ta_binary64 parent)
{
    uint64_t met;
    return parent.bits && parent.bits != ta_pack_value(TA_RECORD, 0).bits && ta_numeric_key(query.key) &&
        ta_chain_lookup(state, query, &met) && met == ta_proxy_on_chain();
}

static bool ta_property_access_raw(ta_tinyscript_executor *state, ta_property_access_request request, ta_accessor_call *call)
{
    uint32_t intrinsic = request.intrinsic;
    const ta_binary64 *actual = request.actual;
    bool has = intrinsic == TA_INTRINSIC_PROPERTY_HAS;
    bool write = intrinsic == TA_INTRINSIC_PROPERTY_WRITE;
    ta_binary64 value = {.bits = ta_tag_prefix(TA_VOID)};
    if (write) value = state->hot.values[--state->hot.value_count];
    ta_binary64 right = state->hot.values[--state->hot.value_count], left = state->hot.values[--state->hot.value_count];
    ta_binary64 receiver = has ? right : left, name = has ? left : right;
    ta_binary64 original = receiver;
    /* A callable Proxy, before its function properties would be read (an object proxy is found below). */
    if (__builtin_expect(ta_tag_kind(receiver.bits) == TA_FUNCTION && (int32_t)receiver.bits < 0, 0) && ta_proxy_object(state, receiver)) {
        /* A private name is the proxy's own (it holds none), never forwarded to its target or handler. */
        if (ta_tag_kind(name.bits) == TA_SYMBOL && ta_private_reference(state, intrinsic, name))
            return ta_private_access(state, &(ta_private_request){intrinsic, original, name, value}, call);
        return ta_proxy_access(state, &(ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : receiver}, call);
    }
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t owner = ta_tag_kind(receiver.bits);
    if (owner == TA_NULL || owner == TA_VOID || (has && !ta_object_type(owner)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid property receiver");
    const ta_array *array = ta_tag_kind(receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    const ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    /* A private name is looked up last, on records and arrays, off the common paths; another
     * receiver holds no private element. */
    bool other = owner != TA_RECORD && owner != TA_ARRAY;
    if (__builtin_expect(other && owner == TA_PROXY, 0) && !(ta_tag_kind(name.bits) == TA_SYMBOL && ta_private_reference(state, intrinsic, name)))
        return ta_proxy_access(state, &(ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : receiver}, call);
    if (other && ta_tag_kind(name.bits) == TA_SYMBOL && ta_private_reference(state, intrinsic, name))
        return ta_private_access(state, &(ta_private_request){intrinsic, original, name, value}, call);
    if (!has && (owner == TA_STRING || owner == TA_SYMBOL || owner == TA_BOOLEAN || owner == TA_NUMBER || owner == TA_BIGINT)) {
        if (!write && owner == TA_STRING) {
            if (!ta_string_property(state, (ta_property_query){receiver, name}, false)) return false;
            if (__builtin_expect(ta_peek(state, 0)->bits != ta_proxy_on_chain(), 1)) return true;
            /* A Proxy on String.prototype's chain: its [[Get]], with the string as the receiver (10.1.8.1). */
            ta_drop(state, 1);
            if (!ta_get_primitive_prototype(state, owner)) return false;
            return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, ta_pack_value(TA_RECORD, ta_pop(state)),
                name, value, actual ? *actual : original}, call);
        }
        ta_key key;
        if (!ta_property_key(state, name, &key)) return false;
        if (write) {
            if (owner == TA_STRING) {
                ta_string_view str;
                if (!ta_string_view_at(state, ta_unpack_scalar(receiver), &str)) return false;
                if (ta_text_index(str.units, &key) || (key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"))))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to a string primitive");
            }
            if (__builtin_expect(state->hot.has_proxies || state->hot.has_guest_accessors, 0)) {
                if (!ta_get_primitive_prototype(state, owner)) return false;
                uint32_t prototype = (uint32_t)ta_pop(state);
                uint64_t raw = ta_tag_prefix(TA_VOID);
                bool found = ta_record_lookup(state, (ta_record_key){ta_record_at(state, prototype), &key}, &raw);
                if (__builtin_expect(raw == ta_proxy_on_chain(), 0))
                    return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, ta_pack_value(TA_RECORD, prototype),
                        name, value, actual ? *actual : original}, call);
                if (found && ta_tag_kind(raw) == TA_ACCESSOR) {
                    ta_accessor_descriptor accessor;
                    if (!ta_accessor_pair(state, raw, &accessor)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                    if (!ta_callable(accessor.set)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Property has no setter");
                    return ta_set_plan(state, call, (ta_accessor_call){.receiver = actual ? *actual : original,
                        .target = accessor.set, .argument = value, .result = value});
                }
            }
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to a primitive");
        }
        if (!ta_get_primitive_prototype(state, owner)) return false;
        uint32_t prototype = (uint32_t)ta_pop(state);
        ta_record_lookup(state, (ta_record_key){ta_record_at(state, prototype), &key}, &value.bits);
        if (__builtin_expect(value.bits == ta_proxy_on_chain(), 0)) /* A Proxy on the chain: its [[Get]] (10.1.8.1). */
            return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, ta_pack_value(TA_RECORD, prototype),
                name, ta_pack_value(TA_VOID, 0), actual ? *actual : original}, call);
        if (value.bits == ta_tag_prefix(0)) value = ta_pack_value(TA_RECORD, prototype);
        return ta_push_slot(state, value);
    }
    if (!write && (ta_collection_type(owner) || ta_weak_collection_type(owner) || owner == TA_WEAK_REF)) {
        ta_key key;
        if (!ta_property_key(state, name, &key)) return false;
        if (ta_collection_type(owner) && key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("size"))) {
            if (has) return ta_push(state, 1);
            if (actual && ta_tag_kind(actual->bits) != owner)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid collection size receiver");
            const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(actual ? *actual : receiver), owner);
            return table && ta_push_slot(state, ta_pack_value(TA_NUMBER, table->size));
        }
        /* Its own properties, then its prototype's (a method replaced there, Set.prototype.add = f,
         * or an accessor getter), then the intrinsic method of its kind when no prototype record
         * holds the name. */
        uint64_t chained = ta_tag_prefix(TA_VOID);
        bool found = ta_chain_lookup(state, (ta_key_query){receiver, &key}, &chained);
        if (found) {
            if (has) return ta_push(state, 1);
            if (!ta_read_getter(state, actual ? *actual : receiver, &chained)) return false;
            return ta_push_slot(state, (ta_binary64){.bits = chained});
        }
        /* A prototype record's chain that lacks the name answers undefined: a method deleted there
         * is gone (delete Map.prototype.get). */
        if (ta_tag_kind(ta_parent_ref(state, receiver).bits) != TA_RECORD) {
            unsigned id = ta_member_function(state, owner, &key);
            if (id) { value = ta_pack_value(TA_NATIVE, id); found = true; }
            else found = ta_inherited_method(state, (ta_property_reference){owner, &key}, &value);
        }
        return has ? ta_push(state, found) : ta_push_slot(state, value);
    }
    if (ta_tag_kind(receiver.bits) == TA_NATIVE && !write) {
        uint32_t id = (uint32_t)receiver.bits;
        ta_key key;
        if (!id || id >= TA_NATIVE_COUNT || !ta_property_key(state, name, &key)) return false;
        bool length = key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"));
        bool named = key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("name"));
        bool inherited = !length && !named && ta_inherited_method(state, (ta_property_reference){owner, &key}, &value);
        if (has) return ta_push(state, length || named || inherited);
        if (length) return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_native_method_at(id)->arity));
        return ta_push_slot(state, named ? ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)id) : value);
    }
    if (!array && !record && intrinsic == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_STRING || kind == TA_BIGINT || kind == TA_SYMBOL)
            return ta_push_slot(state, (ta_binary64){.bits = ta_tag_prefix(TA_VOID)});
    }
    if (!array && !record && write && ta_side_properties_type(owner)) {
        /* A collection's first own property makes the record that holds them. */
        if (!ta_collection_properties(state, &receiver, true)) return false;
        record = ta_record_at(state, ta_unpack_scalar(receiver));
        owner = TA_RECORD;
    }
    if (!array && !record) {
        if (owner == TA_NAMESPACE) return ta_module_namespace_access(state, intrinsic, (const ta_binary64[]){receiver, name});
        if (!write) {
            ta_key key;
            if (!ta_property_key(state, name, &key)) return false;
            if (ta_inherited_method(state, (ta_property_reference){owner, &key}, &value)) return has ? ta_push(state, 1) : ta_push_slot(state, value);
        }
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    ta_map_pair pair = {.value = value.bits};
    if (!ta_property_key(state, name, &pair.key)) return false;
    if (pair.key.type == TA_SYMBOL && ta_private_reference(state, intrinsic, name))
        return ta_private_access(state, &(ta_private_request){intrinsic, original, name, value}, call);
    /* A typed array answers a numeric key itself (10.4.5), never an accessor or a read-only property of
     * its chain: each is claimed once found, and a plain write reaches ta_put_data_field, which claims
     * it with the test it makes anyway. */
    if (write) {
        /* A key neither the receiver nor its chain holds before a Proxy: that proxy's [[Set]] (10.1.9.2 step 2.b). */
        uint64_t met;
        if (__builtin_expect(state->hot.has_proxies, 0) && !(record && ta_typed_indices(record) && ta_numeric_key(&pair.key)) &&
            ta_chain_lookup(state, (ta_key_query){receiver, &pair.key}, &met) && met == ta_proxy_on_chain())
            return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
        /* Iterator.prototype's @@toStringTag and constructor are accessors with native setters: a write
         * of either key looks for them, once the prototype is made. */
        bool iterator_tag = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE) &&
            ((pair.key.type == TA_SYMBOL && pair.key.value == (double)TA_WELL_KNOWN_TOSTRINGTAG) ||
             (pair.key.type == TA_STRING && pair.key.value == (double)TA_FIELD_CONSTRUCTOR));
        /* A guest setter is the receiver's own, or on its chain only with has_prototype_accessors. */
        bool own_accessors = record ? record->has_own_accessors : array ? array->has_own_accessors : ta_has_guest_accessors(state);
        if (ta_has_prototype_accessors(state) || own_accessors || ta_has_native_setters(state) || iterator_tag ||
            ta_error_stack_key(state, &pair.key)) {
            uint64_t raw;
            if (ta_chain_lookup(state, (ta_key_query){receiver, &pair.key}, &raw) && ta_tag_kind(raw) == TA_ACCESSOR) {
                if (record && ta_typed_indices(record) && ta_numeric_key(&pair.key)) return ta_typedarray_access(state, &(ta_typed_access){intrinsic, receiver, actual ? *actual : original, value, &pair.key, call});
                if (raw == ta_proxy_on_chain()) /* A typed array on the chain (no Proxy: it was looked for above). */
                    return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
                ta_accessor_descriptor accessor;
                if (!ta_accessor_pair(state, raw, &accessor)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (!ta_callable(accessor.set)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Property has no setter");
                return ta_set_plan(state, call, (ta_accessor_call){.receiver = actual ? *actual : original, .target = accessor.set, .argument = value, .result = value});
            }
        }
        if (ta_readonly_property(state, receiver, &pair.key)) {
            if (record && ta_typed_indices(record) && ta_numeric_key(&pair.key)) return ta_typedarray_access(state, &(ta_typed_access){intrinsic, receiver, actual ? *actual : original, value, &pair.key, call});
            /* A built-in accessor with a native setter marked read-only (RegExp.input) so that only a
             * write of its key leaves the fast arm: its setter runs. */
            uint64_t raw;
            ta_accessor_descriptor accessor;
            if (ta_chain_lookup(state, (ta_key_query){receiver, &pair.key}, &raw) && ta_tag_kind(raw) == TA_ACCESSOR &&
                ta_accessor_pair(state, raw, &accessor) && ta_tag_kind(accessor.set.bits) == TA_NATIVE)
                return ta_set_plan(state, call, (ta_accessor_call){.receiver = actual ? *actual : original, .target = accessor.set, .argument = value, .result = value});
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only property");
        }
        uint64_t inherited;
        if (pair.key.type == TA_STRING && ta_equal(pair.key.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name}) &&
            ta_chain_lookup(state, (ta_key_query){receiver, &pair.key}, &inherited) && inherited == ta_tag_prefix(0)) {
            uint8_t kind = ta_tag_kind(value.bits);
            if (ta_proxy_object(state, original)) /* Its setPrototypeOf trap would run. */
                return ta_unsupported(state, "a built-in given a Proxy (a native calls no guest code, so it cannot run the traps)");
            if ((kind == TA_NULL || ta_object_type(kind)) && !ta_change_parent(state, original, value)) return false;
            return ta_push_slot(state, value);
        }
    }
    if (record) {
        if (write) {
            if (__builtin_expect(ta_typed_indices(record), 0) && ta_numeric_key(&pair.key)) /* [[Set]] of a typed array's (10.4.5.5). */
                return ta_typedarray_access(state, &(ta_typed_access){intrinsic, receiver, actual ? *actual : original, value, &pair.key, call});
            if (__builtin_expect(ta_typed_parent(state, (ta_key_query){receiver, &pair.key}, record->prototype), 0))
                return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
            ta_record *writable = ta_writable_record_key(state, record, &pair.key);
            if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (!ta_put_data_field(state, writable, &pair)) return false;
            ta_invalidate_record_fields(state, writable);
        } else {
            if (__builtin_expect(ta_typed_indices(record), 0) && ta_numeric_key(&pair.key)) /* Its own answer, never its chain's. */
                return ta_typedarray_access(state, &(ta_typed_access){intrinsic, receiver, actual ? *actual : original, value, &pair.key, call});
            bool found = ta_record_lookup(state, (ta_record_key){record, &pair.key}, &value.bits);
            if (__builtin_expect(value.bits == ta_proxy_on_chain(), 0))
                return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
            if (has) return ta_push(state, found);
            if (!ta_read_getter(state, actual ? *actual : receiver, &value.bits)) return false;
            if (__builtin_expect(value.bits == ta_proxy_on_chain(), 0)) {
                /* The flags getter reads a flag through a getter or a trap: a call of the getter, which runs in bytecode. */
                if (!call) return ta_unsupported(state, "the flags getter over a getter or a Proxy, outside a call");
                *call = (ta_accessor_call){.receiver = actual ? *actual : receiver, .target = ta_pack_value(TA_NATIVE, TA_NATIVE_GET_REGEXP_FLAGS)};
                value = ta_pack_value(TA_VOID, 0);
            }
        }
        return ta_push_slot(state, value);
    }
    if (pair.key.type == TA_STRING && ta_equals_ascii(pair.key.tail, ta_text("length"))) {
        if (has) return ta_push(state, 1);
        if (!write) return ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length));
        /* An object's two conversions (ArraySetLength) can be guest code: the restartable native
         * ARRAY_SET_LENGTH runs them as the array's setter, which replays them. */
        if (call && ta_object_type(ta_tag_kind(value.bits)))
            return ta_set_plan(state, call, (ta_accessor_call){.receiver = receiver, .target = ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_SET_LENGTH),
                .argument = value, .result = value});
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        ta_array *writable = ta_writable_array(state, array, ta_unpack_scalar(receiver));
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_array_set_length(state, writable, ta_pop(state))) return false;
        --state->hot.value_count;
        return ta_push_slot(state, value);
    }
    if (write) {
        if (__builtin_expect(ta_typed_parent(state, (ta_key_query){receiver, &pair.key}, array->prototype), 0))
            return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
        ta_array *writable = ta_writable_array(state, array, ta_unpack_scalar(receiver));
        if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_array_put(state, writable, &pair)) return false;
        if (pair.key.type != TA_NUMBER) ta_invalidate_fields(state); /* A name or a symbol a cache keeps. */
        double n = pair.key.value;
        if (pair.key.type == TA_NUMBER && n >= writable->length && n < UINT32_MAX && (uint32_t)n == n)
            writable->length = (uint32_t)n + 1;
    } else {
        bool found = ta_array_lookup(state, (ta_array_key){array, &pair.key}, &value.bits);
        if (__builtin_expect(value.bits == ta_proxy_on_chain(), 0))
            return ta_proxy_chain_access(state, (ta_proxy_request){intrinsic, receiver, name, value, actual ? *actual : original}, call);
        if (has) return ta_push(state, found);
        if (found && !ta_read_getter(state, actual ? *actual : receiver, &value.bits)) return false;
        if (intrinsic == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) {
            uint32_t id = (uint32_t)value.bits;
            if (found && ta_tag_kind(value.bits) == TA_NATIVE && id < TA_NATIVE_COUNT &&
                (ta_visitor_modes[id] || id == TA_NATIVE_PROTO_ARRAY_CONCAT) && ta_is_native_name(&pair.key, id))
                value.bits = ta_tag_prefix(0);
        }
    }
    return ta_push_slot(state, value);
}

/* ta_property_access_raw's write to a record, past every test that cannot pass on this path. */
bool ta_record_write_plain(ta_tinyscript_executor *state, ta_record_write *write)
{
    write->done = false;
    if (ta_tag_kind(write->receiver.bits) != TA_RECORD || ta_tag_kind(write->name.bits) != TA_STRING) return true;
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(write->receiver));
    if (!record || ta_typed_indices(record)) return true;
    ta_map_pair pair = {.value = write->value.bits};
    if (!ta_property_key(state, write->name, &pair.key)) return false;
    if (pair.key.type != TA_STRING || ta_numeric_key(&pair.key) || ta_equal(pair.key.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name}) ||
        ta_error_stack_key(state, &pair.key)) return true;
    /* A read-only key or a setter on the chain stops the write. When either may be there, a name
     * the record lacks whose chain an earlier add found plain is added at once: only a prototype's
     * write (or a collection) changes the chain, and both move field_epoch. */
    bool readonly = ta_readonly_possible(state, &pair.key);
    bool setter = ta_has_prototype_accessors(state) || record->has_own_accessors || ta_has_native_setters(state);
    const ta_record_shape *next = NULL;
    if (readonly || setter) {
        uint64_t raw;
        uint32_t parent = ta_tag_kind(record->prototype.bits) == TA_RECORD ? (uint32_t)record->prototype.bits : 0;
        int32_t name = (int32_t)write->name.bits;
        /* A layout step remembered for the key says the record lacks it, without a search. */
        if (record->field_count == TA_RECORD_SHAPED) next = ta_shape_step_to(state, record->compact.shape, &pair.key);
        bool own = !next && ta_record_own(record, &pair.key, &raw);
        /* An own data property shadows the whole chain: only its own attributes can stop the write. */
        const ta_key *stored = own && ta_tag_kind(raw) != TA_ACCESSOR ? ta_own_key(record, &pair.key) : NULL;
        if (stored && (stored->read_only || stored->host_owned)) return true;
        /* Two ways a set, the newest first: two names of one prototype that hash alike both stay. */
        ta_plain_add *add = parent && !own ?
            &state->hot.plain_adds[ta_layout_cache_index(parent, name) & (TA_PLAIN_ADD_CACHE_SIZE - 2u)] : NULL;
        ta_plain_add wanted = {parent, state->hot.field_epoch, name};
        bool found = false;
        for (unsigned way = 0; add && way < 2 && !found; ++way)
            found = add[way].prototype == parent && add[way].name == name && add[way].epoch == wanted.epoch;
        if (!stored && !found) {
            if (readonly && ta_readonly_property(state, write->receiver, &pair.key)) return true;
            /* A setter on the chain runs instead (the general path's set plan). */
            if (setter && ta_chain_lookup(state, (ta_key_query){write->receiver, &pair.key}, &raw) && ta_tag_kind(raw) == TA_ACCESSOR)
                return true;
            if (add) { add[1] = add[0]; add[0] = wanted; }
        }
    }
    write->done = true;
    ta_record *writable = ta_writable_record_key(state, record, &pair.key);
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* The step found above, taken at once while the record's values have room for one more (as
     * ta_put_data_field takes it, without looking it up again). */
    if (__builtin_expect(next != NULL, 0) && writable == record && (writable->indices | writable->nonextensible) == 0 &&
        !state->hot.importing_data) {
        uint32_t count = writable->compact.shape->count;
        if (count < TA_SHAPE_INLINE || count < TA_SHAPE_INLINE + ta_overflow_capacity(count)) {
            *ta_field_address(writable, count) = pair.value;
            writable->compact.shape = next;
            ta_invalidate_record_fields(state, writable);
            return true;
        }
    }
    if (!ta_put_data_field(state, writable, &pair)) return false;
    ta_invalidate_record_fields(state, writable);
    return true;
}

bool ta_property_access_plan(ta_tinyscript_executor *state, ta_property_access_request request, ta_accessor_call *call)
{
    uint32_t intrinsic = request.intrinsic;
    ta_binary64 receiver = request.actual ? *request.actual : state->hot.values[state->hot.value_count - 2];
    if (!ta_property_access_raw(state, request, call)) return false;
    return intrinsic == TA_INTRINSIC_PROPERTY_HAS || intrinsic == TA_INTRINSIC_PROPERTY_WRITE ||
        ta_get_plan(state, receiver, call);
}

static bool ta_property_access_on(ta_tinyscript_executor *state, uint32_t intrinsic, const ta_binary64 *actual)
{
    return ta_property_access_plan(state, (ta_property_access_request){intrinsic, actual}, NULL);
}

bool ta_vm_property_on(ta_tinyscript_executor *state, uint32_t intrinsic, const ta_binary64 *actual)
{
    ta_accessor_call call = {0};
    return ta_property_access_plan(state, (ta_property_access_request){intrinsic, actual}, &call) && ta_complete_access(state, &call);
}

bool ta_property_access(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    return ta_property_access_on(state, intrinsic, NULL);
}

bool ta_get_primitive_prototype(ta_tinyscript_executor *state, uint8_t owner)
{
    uint32_t *handle = owner == TA_SYMBOL ? &state->hot.well_known[TA_WELL_KNOWN_SYMBOL_PROTOTYPE] : owner == TA_BOOLEAN ? &state->hot.well_known[TA_WELL_KNOWN_BOOLEAN_PROTOTYPE] : owner == TA_STRING ? &state->hot.well_known[TA_WELL_KNOWN_STRING_PROTOTYPE] :
        owner == TA_BIGINT ? &state->hot.well_known[TA_WELL_KNOWN_BIGINT_PROTOTYPE] : &state->hot.well_known[TA_WELL_KNOWN_NUMBER_PROTOTYPE];
    if (*handle) return ta_push(state, *handle);
    if (!ta_ensure_root(state)) return false;
    if (owner == TA_BOOLEAN || owner == TA_NUMBER || owner == TA_STRING) {
        if (!ta_new_boxed_record(state, state->hot.root, ta_pack_value(owner, owner == TA_STRING ? INT32_MIN : 0))) return false;
    } else if (!ta_new_record(state, state->hot.root, NULL)) return false;
    ta_record *proto = ta_new_record_at(state, ta_pop(state));
    for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot) {
        if (ta_constructors[slot].kind == owner &&
            !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, ta_constructors[slot].id)})) return false;
    }
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (id == TA_NATIVE_PROTO_STRING_ITERATOR && owner == TA_STRING) {
            if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, id)})) return false;
            continue;
        }
        if (id != TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE && ta_native_method_at(id)->owner == owner &&
            !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    }
    for (unsigned at = 0; at < sizeof ta_native_aliases / sizeof ta_native_aliases[0]; ++at) {
        if (ta_native_aliases[at].owner != owner) continue;
        ta_key key;
        if (!ta_ascii_value(state, ta_text(ta_native_aliases[at].name)) ||
            !ta_property_key(state, state->hot.values[--state->hot.value_count], &key) ||
            !ta_hidden_field(state, proto, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NATIVE, ta_native_aliases[at].id)})) return false;
    }
    if (owner == TA_SYMBOL) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text("description")) ||
            !ta_property_key(state, state->hot.values[--state->hot.value_count], &key)) return false;
        ta_accessor_descriptor getter = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_SYMBOL_DESCRIPTION), ta_pack_value(TA_VOID, 0)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = getter}) ||
            !ta_hidden_field(state, proto, (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
        key = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
        key.read_only = true;
        if (!ta_hidden_field(state, proto, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE)})) return false;
    }
    if (owner == TA_BIGINT || owner == TA_SYMBOL) {
        if (!ta_ascii_value(state, ta_text(owner == TA_SYMBOL ? "Symbol" : "BigInt"))) return false;
        ta_binary64 name = state->hot.values[--state->hot.value_count];
        ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
        tag.read_only = true;
        if (!ta_hidden_field(state, proto, (ta_property_entry){.key = tag, .value = name})) return false;
    }
    *handle = proto->identity;
    return ta_push(state, proto->identity);
}
