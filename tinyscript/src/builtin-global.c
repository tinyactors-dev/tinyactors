/* The global object and bindings: globalThis, the script environment, intrinsic and original
 * bindings, URI escapes. */
#include "builtin.h"

/* Use the free end of the managed arena while transforming. A malformed
 * escape can throw without committing the partially produced output. */
bool ta_invoke_escape(ta_tinyscript_executor *state, ta_escape_operation operation, ta_binary64 argument)
{
    if (ta_tag_kind(argument.bits) == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, argument)) return false;
    double reference = ta_pop(state);
    ta_string_view source;
    if (!ta_string_view_at(state, reference, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_arena *arena = ta_heap_arena(state);
    ta_buffer result = {arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_tinyscript_status status;
    for (;;) {
        status = operation == TA_REGEXP_ESCAPE ? ta_string_regexp_escape(source.units, &result) :
            operation == TA_LEGACY_ESCAPE || operation == TA_LEGACY_UNESCAPE ?
            ta_string_legacy_escape(operation, source.units, &result) : ta_string_uri(operation, source.units, &result);
        if (status != TA_TINYSCRIPT_LIMIT || !ta_heap_room_grow(arena, &result)) break;
    }
    if (status == TA_TINYSCRIPT_INVALID) return ta_language_error(state, TA_ERROR_URIERROR, "Malformed URI");
    if (status != TA_TINYSCRIPT_OK || result.length / 2 > INT32_MAX)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (result.length == 2) reference = (double)INT32_MIN + 1 + result.data[0] + ((uint32_t)result.data[1] << 8);
    else if (result.length) {
        ta_heap_room_keep(arena, &result);
        ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
        if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *storage = (ta_buffer){result.data, result.length, result.length};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)result.length, 0}})) return false;
        reference = ta_pop(state);
    }
    return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
}

/* A namespace object's global name and its Symbol.toStringTag, which also names the owner of its
 * static functions: the same field for JSON, Reflect and console; performance's tag is
 * "Performance", its catalog owner. */
typedef struct { int32_t field, tag; } ta_namespace;

/* A namespace object (JSON, Reflect): an ordinary record whose members are the static functions
 * of its owner and whose Symbol.toStringTag is its tag, a property of the intrinsic global, as
 * Math is. No well-known slot: the global holds it (d-library-values). */
static bool ta_namespace_object(ta_tinyscript_executor *state, ta_record *global, ta_namespace names)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *space = ta_new_record_at(state, ta_pop(state));
    int32_t field = names.field;
    ta_key name = ta_fixed_key(field), owner = ta_fixed_key(names.tag);
    for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
        if (!ta_equals_ascii(owner.tail, ta_text(ta_static_functions[i].owner))) continue;
        uint32_t id = ta_static_functions[i].id;
        if (!ta_hidden_field(state, space, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    }
    /* console's members have no catalog entry, so no static function stands for them. */
    static const uint32_t console_members[] = {TA_NATIVE_CONSOLE_LOG, TA_NATIVE_CONSOLE_WARN, TA_NATIVE_CONSOLE_ERROR};
    for (size_t i = 0; field == TA_FIELD_CONSOLE && i < sizeof console_members / sizeof console_members[0]; ++i)
        if (!ta_hidden_field(state, space, (ta_property_entry){.key = ta_native_key(console_members[i]), .value = ta_pack_value(TA_NATIVE, console_members[i])}))
            return false;
    /* High Resolution Time's origin is the epoch, so it needs no session state: now() answers the
     * clock's reading and timeOrigin + now() is the wall clock. */
    if (field == TA_FIELD_PERFORMANCE &&
        !ta_hidden_field(state, space, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_TIME_ORIGIN), .value = ta_pack_value(TA_NUMBER, 0)}))
        return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, space, (ta_property_entry){.key = tag, .value = ta_pack_value(TA_STRING, names.tag)})) return false;
    space->builtin_namespace = true;
    return ta_hidden_field(state, global, (ta_property_entry){.key = name, .value = ta_pack_value(TA_RECORD, space->identity)});
}

/* The global object with the built-in bindings (undefined, NaN, Infinity, the constructors and
 * functions, Math, globalThis), built once in the image heap; a session that changes it changes
 * its own copy (d-global-copy). */
bool ta_intrinsic_global(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL));
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *global = ta_new_record_at(state, ta_pop(state));
    ta_key undef = {.permanent = true, .read_only = true, .type = TA_STRING, .value = TA_NAME_REFERENCE + TA_NAME_UNDEFINED,
        .tail = ta_type_name_units(TA_NAME_UNDEFINED)};
    ta_key nan = ta_index_key(ta_binary64_nan()), infinity = ta_index_key(ta_binary64_infinity());
    nan.permanent = nan.read_only = infinity.permanent = infinity.read_only = true;
    if (!ta_hidden_field(state, global, (ta_property_entry){.key = undef, .value = ta_pack_value(TA_VOID, 0)}) ||
        !ta_hidden_field(state, global, (ta_property_entry){.key = nan, .value = ta_pack_value(TA_NUMBER, ta_binary64_nan())}) ||
        !ta_hidden_field(state, global, (ta_property_entry){.key = infinity, .value = ta_pack_value(TA_NUMBER, ta_binary64_infinity())}))
        return false;
    for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i) {
        unsigned id = ta_initial_globals[i];
        if (!ta_hidden_field(state, global, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    }
    if (!ta_get_math_object(state) ||
        !ta_hidden_field(state, global, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_MATH), .value = ta_pack_value(TA_RECORD, ta_pop(state))}) ||
        !ta_namespace_object(state, global, (ta_namespace){TA_FIELD_JSON, TA_FIELD_JSON}) ||
        !ta_namespace_object(state, global, (ta_namespace){TA_FIELD_REFLECT, TA_FIELD_REFLECT}) ||
        !ta_namespace_object(state, global, (ta_namespace){TA_FIELD_CONSOLE, TA_FIELD_CONSOLE}) ||
        !ta_namespace_object(state, global, (ta_namespace){TA_FIELD_PERFORMANCE, TA_FIELD_PERFORMANCE_TAG}) ||
        (!(ta_unbuilt_families(state) & TA_FAMILY_INTL) && !ta_intl_namespace(state, global)) ||
        (!(ta_unbuilt_families(state) & TA_FAMILY_TYPED) && !ta_atomics_namespace(state, global)) ||
        !ta_hidden_field(state, global, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_GLOBAL_THIS), .value = ta_pack_value(TA_RECORD, global->identity)}))
        return false;
    global->builtin_namespace = true;
    ta_set_well_known(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL, global->identity);
    return ta_push(state, global->identity);
}

/* The session's global object: the intrinsic global, which the session reads in the image and
 * copies at its first change. Until a program names it, built-in bindings resolve by id. */
bool ta_global_object(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_GLOBAL_OBJECT)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_GLOBAL_OBJECT));
    if (!ta_intrinsic_global(state)) return false;
    ta_set_well_known(state, TA_WELL_KNOWN_GLOBAL_OBJECT, (uint32_t)ta_peek(state, 0)->number);
    return true;
}

/* A global binding's value: the global object's own property. */
bool ta_global_own(const ta_tinyscript_executor *state, const ta_key *key, uint64_t *value)
{
    const ta_record *global = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL));
    return global && ta_record_own(global, key, value);
}

/* Whether writing key to a built-in namespace record can change a built-in binding: any key of a
 * namespace other than the global object and the script environment, and on those two a key the
 * global object holds hidden, as it holds each built-in (a lexical declaration of it hides one). */
bool ta_binding_key(const ta_tinyscript_executor *state, const ta_record *record, const ta_key *key)
{
    uint32_t global = ta_well_known_id(state, TA_WELL_KNOWN_INTRINSIC_GLOBAL);
    if (!global || (record->identity != global && record->identity != ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT)))
        return true;
    const ta_key *own = ta_own_key(ta_record_at(state, global), key);
    return own && own->hidden;
}

/* ta_writable_record_key's built-in namespace record: patched unless the key is no binding. */
ta_record *ta_writable_namespace(ta_tinyscript_executor *state, const ta_record *record, const ta_key *key)
{
    bool kept = !ta_hot_view(state)->builtins_patched && !ta_binding_key(state, record, key);
    ta_record *writable = ta_writable_record(state, record);
    if (kept) ta_hot(state)->builtins_patched = false;
    return writable;
}

/* A private record holds lexical values and remembers names declared with
 * var or by a function declaration. Object properties with the same spelling
 * retain independent values. */

static bool ta_environment_request(ta_tinyscript_executor *state, uint32_t mode, ta_binary64 name)
{
    ta_map_pair entry = {0};
    if (!ta_property_key(state, name, &entry.key) || !ta_global_object(state)) return false;
    const ta_record *global = ta_record_at(state, ta_pop(state));
    const ta_record *env = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT));
    bool declared = env && ta_record_own(env, &entry.key, &entry.value);
    bool lexical = declared && ta_environment_lexical(entry.value);
    if (mode <= TA_ENV_PRESENT) {
        bool found = lexical || ta_record_lookup(state, (ta_record_key){global, &entry.key}, &entry.value);
        if (__builtin_expect(!lexical && found && entry.value == ta_proxy_on_chain(), 0))
            return ta_global_binding_start(state, &(ta_global_proxied){ta_record_ref(global), name, mode, ta_pack_value(TA_VOID, 0)});
        if (mode == TA_ENV_PRESENT) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, found));
        if (!found && mode == TA_ENV_READ) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Identifier is not defined");
        if (lexical && entry.value == ta_tag_prefix(0)) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Lexical binding is uninitialized");
        if (!lexical && entry.value == ta_tag_prefix(0)) entry.value = global->prototype.bits;
        if (!lexical && found && ta_tag_kind(entry.value) == TA_ACCESSOR) {
            ta_accessor_call call = {0};
            return ta_push_slot(state, (ta_binary64){.bits = entry.value}) &&
                ta_get_plan(state, ta_record_ref(global), &call) && ta_complete_access(state, &call);
        }
        return ta_push_slot(state, (ta_binary64){.bits = found ? entry.value : ta_tag_prefix(TA_VOID)});
    }
    if (mode > TA_ENV_CREATE_CONST) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode <= TA_ENV_CHECK_CONST) {
        bool new_lexical = mode >= TA_ENV_CHECK_LET;
        const ta_key *own = ta_own_key(global, &entry.key);
        if (lexical || (new_lexical && (declared || (own && own->permanent))))
            return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Conflicting global declaration");
        if (!new_lexical && global->nonextensible && !own)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot declare a property on a non-extensible global");
        /* CanDeclareGlobalFunction (9.1.1.4.16): a non-configurable own property takes a function only
         * when it is a writable, enumerable data property. */
        uint64_t existing;
        if (mode == TA_ENV_CHECK_FUNCTION && own && own->permanent && ta_record_own(global, &entry.key, &existing) &&
            (own->read_only || own->hidden || ta_tag_kind(existing) == TA_ACCESSOR))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot declare function on protected global");
    } else if (!declared || (mode == TA_ENV_CREATE_FUNCTION && entry.value == ta_var_marker())) {
        entry.value = mode >= TA_ENV_CREATE_LET ? ta_tag_prefix(0) :
            mode == TA_ENV_CREATE_FUNCTION ? ta_function_marker() : ta_var_marker();
        entry.key.immutable_binding = mode == TA_ENV_CREATE_CONST;
        if (!env) {
            if (!ta_new_record(state, NULL, &entry)) return false;
            ta_record *made = ta_new_record_at(state, ta_pop(state));
            made->builtin_namespace = true;
            ta_set_well_known(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT, made->identity);
            if (mode >= TA_ENV_CREATE_LET && ta_binding_key(state, made, &entry.key)) ta_hot(state)->builtins_patched = true;
        } else {
            ta_record *writable = ta_writable_record_key(state, env, &entry.key);
            if (!writable || !ta_record_put(writable, &entry, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    if (mode == TA_ENV_CREATE_FUNCTION) {
        const ta_key *own = ta_own_key(global, &entry.key);
        if (own && !own->permanent) {
            ta_map_pair redef = {.key = entry.key, .value = ta_tag_prefix(TA_VOID)};
            redef.key.hidden = false;
            redef.key.read_only = false;
            redef.key.permanent = true;
            ta_record *wg = ta_writable_record_key(state, global, &redef.key);
            if (!wg || !ta_record_define(wg, &redef, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_invalidate_fields(state);
        }
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }

bool ta_script_environment(ta_tinyscript_executor *state)
{
    uint32_t mode = (uint32_t)ta_pop(state);
    return ta_environment_request(state, mode, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* Bare builtin names are ordinary realm bindings. A pristine realm already
 * knows their values, so reading one need not allocate the global object. */
bool ta_read_intrinsic_binding(ta_tinyscript_executor *state)
{
    unsigned id = (uint32_t)(int32_t)ta_pop(state);
    if (id == 0 || id >= TA_NATIVE_COUNT || !ta_initial_binding[id])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_hot_view(state)->builtins_patched)
        return ta_push_slot(state, ta_pack_value(TA_NATIVE, id));
    return ta_environment_request(state, TA_ENV_READ, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)id));
}

/* The guard performs no user calls. A false result leaves all observable
 * property lookup and argument evaluation to the ordinary call arm. */
bool ta_constructor_original(ta_tinyscript_executor *state)
{
    unsigned id = (uint32_t)(int32_t)ta_pop(state);
    if (id == 0 || id >= TA_NATIVE_COUNT || !ta_initial_binding[id]) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* Even a read from a fresh array can invoke an inherited getter which
     * replaces a binding used later in this otherwise scalar kernel. */
    if (ta_has_guest_accessors(state)) return ta_push(state, 0);
    /* A realm whose global and namespace records were never written keeps every binding as it began. */
    if (!ta_hot_view(state)->builtins_patched) return ta_push(state, 1);
    if (!ta_well_known_id(state, TA_WELL_KNOWN_GLOBAL_OBJECT)) return ta_push(state, 1);
    ta_key key = ta_native_key(id);
    uint64_t value;
    const ta_record *env = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT));
    if (env && ta_record_own(env, &key, &value) && ta_environment_lexical(value)) return ta_push(state, 0);
    return ta_push(state, ta_global_own(state, &key, &value) && value == ta_pack_value(TA_NATIVE, id).bits);
}


/* Whether a static function of Date, JSON or Reflect (its owner's first letter and its native id) is
 * still its owner's live property, a data property holding the original native (d-patched-builtins).
 * When it is not, live gets the owner and the property's value (an accessor as its pair, TA_VOID when
 * the owner has no own property). No user call. A realm with no global object and no Date record
 * answers yes without a lookup. */
bool ta_static_live(const ta_tinyscript_executor *state, ta_static_member member, uint64_t live[2])
{
    if (!ta_hot_view(state)->builtins_patched) return true;
    bool date = member.owner == 'D';
    uint64_t native = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATE).bits, owner = native;
    if (ta_well_known_id(state, TA_WELL_KNOWN_GLOBAL_OBJECT)) {
        ta_key key = date ? ta_native_key(TA_NATIVE_GLOBAL_DATE) : ta_fixed_key(member.owner == 'J' ? TA_FIELD_JSON : TA_FIELD_REFLECT);
        const ta_record *env = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT));
        bool lexical = env && ta_record_own(env, &key, &owner) && ta_environment_lexical(owner);
        if (lexical || !ta_global_own(state, &key, &owner)) owner = ta_pack_value(TA_VOID, 0).bits;
    } else if (!date) return true;
    const ta_record *record = NULL;
    if (owner == native) {
        unsigned slot = 1;
        while (slot < TA_CTOR_COUNT && ta_constructors[slot].id != TA_NATIVE_GLOBAL_DATE) ++slot;
        if (slot == TA_CTOR_COUNT || !ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + slot)) return true;
        record = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_CONSTRUCTOR + slot));
    } else if (ta_tag_kind(owner) == TA_RECORD) record = ta_record_at(state, (int32_t)(uint32_t)owner);
    ta_key key = ta_native_key(member.id);
    uint64_t value = ta_pack_value(TA_VOID, 0).bits;
    if (record && ta_record_own(record, &key, &value) && value == ta_pack_value(TA_NATIVE, member.id).bits) return true;
    live[0] = owner;
    live[1] = value;
    return false;
}

/* The compiled guard of a lowered static call or value read (TA_INTRINSIC_STATIC_ORIGINAL): its
 * index in ta_static_functions in, whether it is still the original native out. */
bool ta_static_original(ta_tinyscript_executor *state)
{
    uint32_t index = (uint32_t)ta_pop(state);
    if (index == 0 || index >= sizeof ta_static_functions / sizeof ta_static_functions[0])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint64_t live[2];
    return ta_push(state, ta_static_live(state, (ta_static_member){ta_static_functions[index].owner[0], ta_static_functions[index].id}, live));
}

bool ta_global_binding(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 name = ta_pack_value(TA_STRING, ta_pop(state));
    if (!ta_global_object(state)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    if (intrinsic == TA_INTRINSIC_GLOBAL_DECLARE) {
        ta_map_pair field = {.value = ta_tag_prefix(TA_VOID)};
        if (!ta_property_key(state, name, &field.key)) return false;
        if (ta_global_own(state, &field.key, &(uint64_t){0})) return true;
        field.key.permanent = true;
        ta_record *global = ta_writable_record_key(state, ta_record_at(state, handle), &field.key);
        if (!global) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_put_data_field(state, global, &field)) return false;
        ta_invalidate_fields(state);
        return true;
    }
    ta_binary64 value = ta_pop_slot(state);
    if (ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT)) {
        const ta_record *env = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_SCRIPT_ENVIRONMENT));
        ta_map_pair field = {0};
        if (!ta_property_key(state, name, &field.key)) return false;
        if (ta_record_own(env, &field.key, &field.value) && ta_environment_lexical(field.value)) {
            if (intrinsic == TA_INTRINSIC_INITIALIZE_LEXICAL) {
                if (field.value != ta_tag_prefix(0)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            } else {
                if (field.value == ta_tag_prefix(0)) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Lexical binding is uninitialized");
                if (ta_own_key(env, &field.key)->immutable_binding)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to const");
            }
            field.value = value.bits;
            ta_record *writable = ta_writable_record_key(state, env, &field.key);
            return (writable && ta_record_put(writable, &field, ta_heap_arena(state))) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    if (intrinsic == TA_INTRINSIC_INITIALIZE_LEXICAL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (__builtin_expect(ta_hot_view(state)->has_prototype_proxies, 0)) {
        /* A Proxy on the global object's chain answers the write by its traps, with the global as receiver. */
        ta_key key;
        uint64_t found = 0;
        if (!ta_property_key(state, name, &key)) return false;
        if (ta_record_lookup(state, (ta_record_key){ta_record_at(state, handle), &key}, &found) && found == ta_proxy_on_chain())
            return ta_global_binding_start(state, &(ta_global_proxied){ta_pack_value(TA_RECORD, handle), name, TA_ENV_CREATE_CONST + 1, value});
    }
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, handle)) || !ta_push_slot(state, name) ||
        !ta_push_slot(state, value) || !ta_property_access(state, TA_INTRINSIC_PROPERTY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

/* The first format specifier of a console message (WHATWG Console, Formatter): its unit offset, and
 * its letter, or 0 when there is none. %% is not one; the standard lists only these seven. */
typedef struct { size_t at; uint8_t letter; } ta_format_specifier;

static ta_format_specifier ta_first_specifier(ta_bytes units)
{
    for (size_t at = 0; at + 3 < units.length; at += 2) {
        if (units.data[at] != '%' || units.data[at + 1] || units.data[at + 3]) continue;
        uint8_t letter = units.data[at + 2];
        if (letter == 's' || letter == 'd' || letter == 'i' || letter == 'f' || letter == 'o' || letter == 'O' || letter == 'c')
            return (ta_format_specifier){at, letter};
    }
    return (ta_format_specifier){0, 0};
}

/* A value in a console message: a string as it is, anything else as util.inspect formats it
 * (d-console-inspect). Pushes a string's reference. */
static bool ta_console_text(ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_tag_kind(value.bits) == TA_STRING ? ta_value_string(state, value) : ta_console_inspect(state, value);
}

/* One specifier's conversion of current, pushed as a string's reference: %s is String(current),
 * %d and %i parseInt(current, 10), %f parseFloat(current) (NaN for a Symbol), %o and %O the text
 * the rest of the message gives a value, and %c, whose CSS no console.write carries, nothing. */
static bool ta_format_conversion(ta_tinyscript_executor *state, uint8_t letter, ta_binary64 current)
{
    if (letter == 'c') return ta_push(state, (double)INT32_MIN);
    if (letter == 'o' || letter == 'O') return ta_console_inspect(state, current);
    if (letter != 'd' && letter != 'i' && letter != 'f') return ta_value_string(state, current);
    double number = ta_binary64_nan();
    if (ta_tag_kind(current.bits) != TA_SYMBOL) {
        uint32_t id = letter == 'f' ? TA_NATIVE_GLOBAL_PARSEFLOAT : TA_NATIVE_GLOBAL_PARSEINT;
        if (!ta_numeric_global(state, &(ta_method_call){.id = id, .argument = current, .second = ta_pack_value(TA_NUMBER, 10)})) return false;
        number = ta_unpack_scalar(ta_pop_slot(state));
    }
    return ta_value_string(state, ta_pack_value(TA_NUMBER, number));
}

/* The message of console.log, warn or error called with other than one argument (WHATWG Console,
 * Logger): a first string's specifiers replaced, from the left, each by the next argument's
 * conversion, the search starting again from the left after each; then the text of every value
 * left, joined by single spaces. Pushes the message as a string value. */
bool ta_console_message(ta_tinyscript_executor *state, ta_native_arguments args)
{
    uint32_t first = ta_stack_depth(state);
    uint32_t next = 1;
    if (args.count && ta_tag_kind(args.values[0].bits) == TA_STRING) {
        if (!ta_push(state, ta_unpack_scalar(args.values[0]))) return false;
        while (next < args.count) {
            ta_string_view target;
            if (!ta_string_view_at(state, ta_stack_at(state, first)->number, &target)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_format_specifier specifier = ta_first_specifier(target.units);
            if (!specifier.letter) break;
            if (!ta_format_conversion(state, specifier.letter, args.values[next++])) return false;
            ta_text_builder builder;
            if (!ta_begin_text(state, &builder)) return false;
            do {
                ta_string_view converted;
                if (!ta_string_view_at(state, ta_stack_at(state, first)->number, &target) ||
                    !ta_string_view_at(state, ta_stack_at(state, first + 1)->number, &converted))
                    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                ta_write(&builder.writer, (ta_bytes){target.units.data, specifier.at});
                ta_write(&builder.writer, converted.units);
                ta_write(&builder.writer, (ta_bytes){target.units.data + specifier.at + 4, target.units.length - specifier.at - 4});
            } while (ta_text_again(state, &builder));
            if (!ta_end_text(state, &builder)) return false;
            double formatted = ta_pop(state);
            ta_drop(state, 2);
            if (!ta_push(state, formatted)) return false;
        }
    } else if (args.count && !ta_console_text(state, args.values[0])) return false;
    for (; next < args.count; ++next)
        if (!ta_push(state, (double)INT32_MIN + 1 + ' ') || !ta_console_text(state, args.values[next])) return false;
    return ta_join_text_parts(state, first);
}
