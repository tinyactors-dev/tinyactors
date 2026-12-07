/* Module namespace objects (d-namespace-object): a handle naming a descriptor of the image's
 * tinyscript.namespace section. Its exports are the module's bindings themselves, read live
 * from their globals; the object holds nothing else, so it costs one handle slot. */
#include "runtime.h"

/* The object's descriptor, or NULL for a handle that names no namespace. */
static const ta_namespace_descriptor *ta_module_namespace_at(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_NAMESPACE);
    return object ? &state->program->namespaces[object->value.namespace_index] : NULL;
}

bool ta_module_namespace_new(ta_tinyscript_executor *state)
{
    double index = ta_pop(state);
    if (!(index >= 0 && index < state->program->namespace_count)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_NAMESPACE, .nonextensible = true,
                                            .value.namespace_index = (uint32_t)index})) return false;
    return ta_push_slot(state, ta_pack_value(TA_NAMESPACE, ta_pop(state)));
}

/* Is the key @@toStringTag, the namespace's one symbol? */
static bool ta_module_namespace_tag(const ta_key *key)
{
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    return key->type == TA_SYMBOL && ta_same_property(key, &tag);
}

/* The export a string key names: its UTF-16 units against the descriptor's, which prepare
 * checked are strictly ascending. A number key is its canonical spelling. */
const ta_namespace_entry *ta_module_namespace_find(const ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key)
{
    const ta_namespace_descriptor *descriptor = ta_module_namespace_at(state, receiver);
    if (!descriptor || (key->type != TA_STRING && key->type != TA_NUMBER)) return NULL;
    uint8_t spelled[64];
    ta_bytes units = key->tail;
    if (key->type == TA_NUMBER) {
        uint8_t ascii[32];
        size_t length = ta_number_ascii(key->value, ascii);
        for (size_t i = 0; i < length; ++i) {
            spelled[2 * i] = ascii[i];
            spelled[2 * i + 1] = 0;
        }
        units = (ta_bytes){spelled, 2 * length};
    } else if (!units.length) {
        size_t length = (size_t)(key->bits >> 32);
        for (size_t i = 0; i < length && i < 4; ++i) spelled[i] = (uint8_t)(key->bits >> (8 * i));
        units = (ta_bytes){spelled, length < 4 ? length : 4};
    }
    uint32_t low = 0, high = descriptor->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        ta_bytes other = descriptor->exports[middle].units;
        size_t shared = (units.length < other.length ? units.length : other.length) / 2;
        int order = 0;
        for (size_t i = 0; i < shared && !order; ++i) {
            unsigned a = units.data[2 * i] | (unsigned)units.data[2 * i + 1] << 8;
            unsigned b = other.data[2 * i] | (unsigned)other.data[2 * i + 1] << 8;
            order = a < b ? -1 : a > b ? 1 : 0;
        }
        if (!order) order = units.length < other.length ? -1 : units.length > other.length ? 1 : 0;
        if (!order) return &descriptor->exports[middle];
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

bool ta_module_namespace_converts(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    const ta_namespace_descriptor *descriptor = ta_module_namespace_at(state, receiver);
    static const char *const names[] = {"toString", "valueOf"};
    for (uint32_t i = 0; descriptor && i < descriptor->count; ++i) {
        ta_bytes units = descriptor->exports[i].units;
        for (size_t n = 0; n < sizeof names / sizeof names[0]; ++n) {
            ta_bytes name = ta_text(names[n]);
            bool same = units.length == 2 * name.length;
            for (size_t k = 0; same && k < name.length; ++k)
                same = units.data[2 * k] == name.data[k] && units.data[2 * k + 1] == 0;
            if (same) return true;
        }
    }
    return false;
}

/* An export's value: its function, or its binding's global boxed by its type; false for a binding
 * still uninitialized. */
bool ta_module_namespace_read(const ta_tinyscript_executor *state, const ta_namespace_entry *entry, ta_binary64 *value)
{
    if (!entry->binding) {
        *value = ta_pack_value(TA_FUNCTION, entry->slot);
        return true;
    }
    const ta_global *globals = state->program->globals;
    if (entry->flag) {
        const ta_global *flag = &globals[entry->flag - 1];
        if ((flag->slot ? state->globals[flag->slot - 1] : flag->initial).number == 0) return false;
    }
    const ta_global *global = &globals[entry->binding - 1];
    ta_binary64 raw = global->slot ? state->globals[global->slot - 1] : global->initial;
    if (entry->type == TA_DYNAMIC) *value = raw;
    else if (entry->type == TA_VOID) *value = ta_pack_value(TA_VOID, 0);
    else *value = ta_pack_value(entry->type, raw.number);
    return true;
}

/* An export's value; an uninitialized binding is a ReferenceError, as reading it in its module would be. */
static bool ta_module_namespace_value(ta_tinyscript_executor *state, const ta_namespace_entry *entry, ta_binary64 *value)
{
    return ta_module_namespace_read(state, entry, value) ||
        ta_language_error(state, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
}

bool ta_module_namespace_access(ta_tinyscript_executor *state, uint32_t intrinsic, const ta_binary64 *operands)
{
    if (intrinsic == TA_INTRINSIC_PROPERTY_WRITE)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a module namespace object's export");
    ta_key key;
    if (!ta_property_key(state, operands[1], &key)) return false;
    const ta_namespace_entry *entry = ta_module_namespace_find(state, operands[0], &key);
    if (!entry && !ta_module_namespace_at(state, operands[0])) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool tag = !entry && ta_module_namespace_tag(&key);
    if (intrinsic == TA_INTRINSIC_PROPERTY_HAS) return ta_push(state, entry || tag);
    ta_binary64 value = tag ? ta_pack_value(TA_STRING, TA_FIELD_MODULE) : ta_pack_value(TA_VOID, 0);
    if (entry && !ta_module_namespace_value(state, entry, &value)) return false;
    return ta_push_slot(state, value);
}

/* [[Get]] of a converted key: an export's value, read live (an uninitialized one throws), the
 * @@toStringTag's "Module", or undefined. */
bool ta_module_namespace_get(ta_tinyscript_executor *state, ta_key_query query)
{
    const ta_namespace_entry *entry = ta_module_namespace_find(state, query.receiver, query.key);
    ta_binary64 value = !entry && ta_module_namespace_tag(query.key) ? ta_pack_value(TA_STRING, TA_FIELD_MODULE) :
        ta_pack_value(TA_VOID, 0);
    if (entry && !ta_module_namespace_value(state, entry, &value)) return false;
    return ta_push_slot(state, value);
}

ta_own_attributes ta_module_namespace_attributes(const ta_tinyscript_executor *state, ta_key_query query,
                                                 ta_property_flags *flags)
{
    if (!ta_module_namespace_at(state, query.receiver)) return TA_PROPERTY_INVALID;
    flags->permanent = true;
    if (ta_module_namespace_find(state, query.receiver, query.key)) {
        flags->read_only = false;
        return TA_PROPERTY_ENUMERABLE;
    }
    if (!ta_module_namespace_tag(query.key)) return TA_PROPERTY_ABSENT;
    flags->read_only = true;
    return TA_PROPERTY_HIDDEN;
}

bool ta_module_namespace_initialized(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key)
{
    const ta_namespace_entry *entry = ta_module_namespace_find(state, receiver, key);
    ta_binary64 ignored;
    return !entry || ta_module_namespace_value(state, entry, &ignored);
}

/* Object.keys, values, entries, getOwnPropertyNames and getOwnPropertySymbols, and
 * Reflect.ownKeys: the exports in code-unit order, then @@toStringTag. The three that read an
 * export's [[GetOwnProperty]] meet an uninitialized binding as a ReferenceError. */
bool ta_module_namespace_keys(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t op)
{
    const ta_namespace_descriptor *descriptor = ta_module_namespace_at(state, receiver);
    if (!descriptor) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool strings = op != TA_INTRINSIC_OBJECT_SYMBOLS;
    bool symbols = op == TA_INTRINSIC_OBJECT_SYMBOLS || op == TA_INTRINSIC_REFLECT_KEYS;
    bool read = op == TA_INTRINSIC_OBJECT_KEYS || op == TA_INTRINSIC_OBJECT_VALUES || op == TA_INTRINSIC_OBJECT_ENTRIES;
    uint32_t count = (strings ? descriptor->count : 0) + (symbols ? 1 : 0);
    if (count > ta_arena_room(&state->hot.managed) / sizeof(uint64_t)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t *output = count ? ta_allocate(&state->hot.managed, (size_t)count * sizeof *output, _Alignof(uint64_t)) : NULL;
    ta_array *array = ta_allocate(&state->hot.managed, sizeof *array, _Alignof(ta_array));
    if (!array || (count && !output)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t used = 0;
    for (uint32_t i = 0; strings && i < descriptor->count; ++i) {
        const ta_namespace_entry *entry = &descriptor->exports[i];
        ta_binary64 key = ta_pack_value(TA_STRING, entry->key), value;
        if (read && !ta_module_namespace_value(state, entry, &value)) return false;
        if (op == TA_INTRINSIC_OBJECT_VALUES) key = value;
        else if (op == TA_INTRINSIC_OBJECT_ENTRIES) {
            if (!ta_iterator_pair(state, key.bits, value.bits)) return false;
            key = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
        output[used++] = key.bits;
    }
    if (symbols) output[used++] = ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_TOSTRINGTAG).bits;
    *array = (ta_array){.length = used, .elements = {.dense = true, .mapped = true,
        .used = used, .size = used, .capacity = used, .values = output}};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

/* Object.isSealed and isFrozen, seal and freeze: every export is writable and permanent, and
 * each is read through [[GetOwnProperty]], so an uninitialized one throws first. */
bool ta_module_namespace_integrity(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t method)
{
    const ta_namespace_descriptor *descriptor = ta_module_namespace_at(state, receiver);
    if (!descriptor) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool freeze = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_ISFROZEN;
    bool modify = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_SEAL;
    uint32_t checked = freeze && descriptor->count ? 1 : descriptor->count;
    ta_binary64 ignored;
    for (uint32_t i = 0; i < checked; ++i)
        if (!ta_module_namespace_value(state, &descriptor->exports[i], &ignored)) return false;
    if (freeze && descriptor->count) {
        if (modify) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot freeze a module namespace object's export");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    }
    return ta_push_slot(state, modify ? receiver : ta_pack_value(TA_BOOLEAN, 1));
}

/* A path that has no case for a namespace yet refuses it by name (d-namespace-object); any
 * other failure of ta_own_source_for is a broken handle. */
bool ta_own_source_refused(ta_tinyscript_executor *state, ta_binary64 receiver, const char *path)
{
    if (ta_tag_kind(receiver.bits) == TA_NAMESPACE) return ta_unsupported(state, path);
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}
