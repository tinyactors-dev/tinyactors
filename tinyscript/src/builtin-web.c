/* Web-platform built-ins over the ECMAScript ones: DOMException (WebIDL 3.14.1), atob and btoa
 * (HTML, "Base64 utility methods"; Infra's forgiving-base64). */
#include "builtin.h"

/* WebIDL's DOMException names table: the names that have a legacy code, with it. Any other name's
 * code is 0. */
static const struct { const char *name; uint8_t code; } ta_exception_codes[] = {
    {"IndexSizeError", 1}, {"HierarchyRequestError", 3}, {"WrongDocumentError", 4}, {"InvalidCharacterError", 5},
    {"NoModificationAllowedError", 7}, {"NotFoundError", 8}, {"NotSupportedError", 9}, {"InUseAttributeError", 10},
    {"InvalidStateError", 11}, {"SyntaxError", 12}, {"InvalidModificationError", 13}, {"NamespaceError", 14},
    {"InvalidAccessError", 15}, {"TypeMismatchError", 17}, {"SecurityError", 18}, {"NetworkError", 19},
    {"AbortError", 20}, {"URLMismatchError", 21}, {"QuotaExceededError", 22}, {"TimeoutError", 23},
    {"InvalidNodeTypeError", 24}, {"DataCloneError", 25},
};

/* The legacy code constants, on the interface object and its prototype; each one's value is its
 * index plus one. */
static const char *const ta_exception_constants[] = {
    "INDEX_SIZE_ERR", "DOMSTRING_SIZE_ERR", "HIERARCHY_REQUEST_ERR", "WRONG_DOCUMENT_ERR", "INVALID_CHARACTER_ERR",
    "NO_DATA_ALLOWED_ERR", "NO_MODIFICATION_ALLOWED_ERR", "NOT_FOUND_ERR", "NOT_SUPPORTED_ERR", "INUSE_ATTRIBUTE_ERR",
    "INVALID_STATE_ERR", "SYNTAX_ERR", "INVALID_MODIFICATION_ERR", "NAMESPACE_ERR", "INVALID_ACCESS_ERR",
    "VALIDATION_ERR", "TYPE_MISMATCH_ERR", "SECURITY_ERR", "NETWORK_ERR", "ABORT_ERR", "URL_MISMATCH_ERR",
    "QUOTA_EXCEEDED_ERR", "TIMEOUT_ERR", "INVALID_NODE_TYPE_ERR", "DATA_CLONE_ERR",
};

/* The legacy code constant of the index, read-only and permanent, on the record (WebIDL 3.14.1). */
static bool ta_put_exception_constant(ta_tinyscript_executor *state, ta_record *record, size_t index)
{
    ta_key key;
    if (!ta_ascii_value(state, ta_text(ta_exception_constants[index])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    key.read_only = key.permanent = true;
    ta_note_read_only_key(state, &key);
    ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NUMBER, (double)(index + 1)).bits};
    return ta_record_put(record, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

bool ta_exception_constants_on(ta_tinyscript_executor *state, ta_record *record)
{
    for (size_t index = 0; index < sizeof ta_exception_constants / sizeof ta_exception_constants[0]; ++index)
        if (!ta_put_exception_constant(state, record, index)) return false;
    return true;
}

/* DOMException.prototype: over Error.prototype, its constructor, the name, message and code getters
 * (enumerable and configurable, as WebIDL's attributes are), @@toStringTag and the constants. */
bool ta_exception_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_error_prototype(state, TA_ERROR_ERROR)) return false;
    const ta_record *error = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_ERROR));
    if (!ta_new_record(state, error, NULL)) return false;
    double handle = ta_pop(state);
    ta_record *prototype = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DOMEXCEPTION)}))
        return false;
    static const struct { const char *name; uint32_t getter; } getters[] = {
        {"name", TA_NATIVE_GET_DOMEXCEPTION_NAME}, {"message", TA_NATIVE_GET_DOMEXCEPTION_MESSAGE},
        {"code", TA_NATIVE_GET_DOMEXCEPTION_CODE},
    };
    for (size_t index = 0; index < sizeof getters / sizeof getters[0]; ++index) {
        ta_key key;
        ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, getters[index].getter), ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(getters[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits};
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("DOMException")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)}) ||
        !ta_exception_constants_on(state, ta_new_record_at(state, handle))) return false;
    return ta_push(state, handle);
}

static ta_exception_box *ta_exception_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_DOMEXCEPTION ?
        (ta_exception_box *)object->value.ordinary.record : NULL;
}

void ta_exception_field(const ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *field)
{
    const ta_object *accessor = ta_object_at(state, ta_unpack_scalar(*field), TA_OBJECT_ACCESSOR);
    const ta_exception_box *box = ta_exception_at(state, receiver);
    if (!accessor || !box) return;
    if (accessor->value.accessor.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_DOMEXCEPTION_NAME).bits) *field = box->name;
    if (accessor->value.accessor.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_DOMEXCEPTION_MESSAGE).bits) *field = box->message;
}

/* A DOMException's name and message, both strings. */
typedef struct { ta_binary64 name, message; } ta_exception_fields;

/* A new DOMException of the fields, with the prototype (its own when the prototype is not an object),
 * pushed. */
static bool ta_new_exception(ta_tinyscript_executor *state, ta_binary64 prototype, ta_exception_fields fields)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DOMEXCEPTION), &prototype)) return false;
    ta_exception_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_exception_box));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_exception_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_NONE}, .name = fields.name, .message = fields.message};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .error = true, .brand = TA_BRAND_DOMEXCEPTION}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* An argument converted to a string (DOMString), or the default when it is undefined. */
static bool ta_domstring_or(ta_tinyscript_executor *state, ta_binary64 *value, ta_binary64 otherwise)
{
    if (ta_tag_kind(value->bits) == TA_VOID) {
        *value = otherwise;
        return true;
    }
    if (ta_tag_kind(value->bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    if (!ta_value_string(state, *value)) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* new DOMException(message = "", name = "Error"). */
bool ta_exception_construct(ta_tinyscript_executor *state, ta_binary64 new_target, ta_native_arguments args)
{
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (new_target.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DOMEXCEPTION).bits &&
        !ta_constructor_prototype(state, new_target, &prototype)) return false;
    ta_binary64 message = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 name = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    if (!ta_domstring_or(state, &message, ta_pack_value(TA_STRING, INT32_MIN))) return false;
    if (!ta_domstring_or(state, &name, ta_pack_value(TA_STRING, TA_ERROR_NAME_REFERENCE + TA_ERROR_ERROR))) return false;
    return ta_new_exception(state, prototype, (ta_exception_fields){name, message});
}

/* The legacy code of a name, 0 for a name the table does not hold. */
static unsigned ta_exception_code(const ta_tinyscript_executor *state, ta_binary64 name)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(name), &view)) return 0;
    for (size_t index = 0; index < sizeof ta_exception_codes / sizeof ta_exception_codes[0]; ++index)
        if (ta_equals_ascii(view.units, ta_text(ta_exception_codes[index].name))) return ta_exception_codes[index].code;
    return 0;
}

bool ta_exception_named(const ta_tinyscript_executor *state, ta_binary64 name)
{
    ta_string_view view;
    if (ta_tag_kind(name.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(name), &view)) return false;
    return ta_equals_ascii(view.units, ta_text("DOMException")) || ta_exception_code(state, name) != 0;
}

bool ta_exception_from_reply(ta_tinyscript_executor *state, ta_binary64 data, ta_binary64 name)
{
    ta_key name_key = ta_fixed_key(TA_FIELD_NAME), message_key = ta_fixed_key(TA_FIELD_MESSAGE);
    ta_binary64 message = ta_pack_value(TA_STRING, INT32_MIN); /* The empty string. */
    double handle = ta_unpack_scalar(data);
    uint64_t own;
    if (ta_record_own(ta_record_at(state, handle), &message_key, &own) && ta_tag_kind(own) == TA_STRING)
        message.bits = own;
    /* The map is the reply's own, made by the import: its name and message go, its other fields move. */
    if (!ta_remove_own_record(state, ta_new_record_at(state, handle), &name_key) ||
        !ta_remove_own_record(state, ta_new_record_at(state, handle), &message_key) ||
        !ta_new_exception(state, ta_pack_value(TA_VOID, 0), (ta_exception_fields){name, message})) return false;
    ta_binary64 exception = ta_pop_slot(state);
    double made = ta_unpack_scalar(exception);
    ta_own_source fields = {0};
    if (!ta_own_source_for(state, data, &fields)) return false;
    for (uint32_t i = 0; i < fields.named + fields.slots; ++i) {
        ta_map_pair pair;
        if (!ta_own_slot_value(state, (ta_own_position){&fields, i}, &pair)) return false;
        if (!pair.key.type || pair.key.hidden) continue;
        if (!ta_record_put(ta_new_record_at(state, made), &pair, ta_heap_arena(state)))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, exception);
}

static bool ta_exception_getter(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver)
{
    const ta_exception_box *box = ta_exception_at(state, receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a DOMException");
    if (id == TA_NATIVE_GET_DOMEXCEPTION_NAME) return ta_push_slot(state, box->name);
    if (id == TA_NATIVE_GET_DOMEXCEPTION_MESSAGE) return ta_push_slot(state, box->message);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_exception_code(state, box->name)));
}

bool ta_exception_new(ta_tinyscript_executor *state, const char *name, const char *message)
{
    if (!ta_ascii_value(state, ta_text(message))) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_ascii_value(state, ta_text(name))) return false;
    ta_binary64 kind = ta_pop_slot(state);
    return ta_new_exception(state, ta_pack_value(TA_VOID, 0), (ta_exception_fields){kind, text});
}

/* Throws a new DOMException of the name, with the message (both ASCII). */
static bool ta_throw_exception(ta_tinyscript_executor *state, const char *name, const char *message)
{
    return ta_exception_new(state, name, message) && ta_throw_pending(state, ta_pop_slot(state));
}

static const char ta_base64_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* The storage of a string of length units, which the caller writes into its data, pushed as the
 * native's result once ta_finish_units has the units; NULL when it failed. Strings of one unit or
 * none are the canonical references. */
ta_buffer *ta_new_units(ta_tinyscript_executor *state, size_t length)
{
    ta_arena *arena = ta_heap_arena(state);
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = storage ? ta_allocate(arena, length * 2 ? length * 2 : 1, 1) : NULL;
    if (!units) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    *storage = (ta_buffer){units, length * 2, length * 2};
    return storage;
}

bool ta_finish_units(ta_tinyscript_executor *state, ta_buffer *storage)
{
    if (storage->length == 0) return ta_push_slot(state, ta_pack_value(TA_STRING, INT32_MIN));
    if (storage->length == 2)
        return ta_push_slot(state, ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + storage->data[0] + (uint32_t)storage->data[1] * 256));
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The argument's text as UTF-16 units (DOMString: ToString, a guest conversion refused). */
bool ta_argument_units(ta_tinyscript_executor *state, ta_binary64 argument, ta_bytes *units)
{
    if (ta_tag_kind(argument.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    return ta_value_string(state, argument) && ta_string_units(state, ta_pop(state), units);
}

static uint16_t ta_unit_at(ta_bytes units, size_t index)
{
    return (uint16_t)(units.data[2 * index] | units.data[2 * index + 1] << 8);
}

static int ta_base64_digit(uint16_t unit)
{
    if (unit >= 'A' && unit <= 'Z') return unit - 'A';
    if (unit >= 'a' && unit <= 'z') return unit - 'a' + 26;
    if (unit >= '0' && unit <= '9') return unit - '0' + 52;
    return unit == '+' ? 62 : unit == '/' ? 63 : -1;
}

static bool ta_ascii_whitespace(uint16_t unit)
{
    return unit == '\t' || unit == '\n' || unit == '\f' || unit == '\r' || unit == ' ';
}

static bool ta_invalid_character(ta_tinyscript_executor *state, const char *message)
{
    return ta_throw_exception(state, "InvalidCharacterError", message);
}

/* atob (forgiving-base64 decode): the bytes as a string of units 0 to 255. */
static bool ta_atob(ta_tinyscript_executor *state, ta_binary64 argument)
{
    ta_bytes units;
    if (!ta_argument_units(state, argument, &units)) return false;
    size_t count = units.length / 2, digits = 0, padding = 0;
    for (size_t index = 0; index < count; ++index) {
        uint16_t unit = ta_unit_at(units, index);
        if (ta_ascii_whitespace(unit)) continue;
        if (unit == '=') ++padding;
        else if (padding || ta_base64_digit(unit) < 0) return ta_invalid_character(state, "The string to be decoded is not correctly encoded.");
        else ++digits;
    }
    /* At most two '=' at the end, and only when they make the length a multiple of four. */
    if (padding > 2 || (padding && (digits + padding) % 4) || digits % 4 == 1)
        return ta_invalid_character(state, "The string to be decoded is not correctly encoded.");
    size_t length = digits / 4 * 3 + (digits % 4 ? digits % 4 - 1 : 0);
    ta_buffer *storage = ta_new_units(state, length);
    if (!storage) return false;
    uint8_t *out = storage->data;
    uint32_t buffer = 0, bits = 0;
    size_t written = 0;
    for (size_t index = 0; index < count && written < length; ++index) {
        int digit = ta_base64_digit(ta_unit_at(units, index));
        if (digit < 0) continue;
        buffer = buffer << 6 | (uint32_t)digit;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[2 * written] = (uint8_t)(buffer >> bits);
            out[2 * written + 1] = 0;
            ++written;
        }
    }
    return ta_finish_units(state, storage);
}

/* btoa: a string of units 0 to 255 encoded as base64 with padding. */
static bool ta_btoa(ta_tinyscript_executor *state, ta_binary64 argument)
{
    ta_bytes units;
    if (!ta_argument_units(state, argument, &units)) return false;
    size_t count = units.length / 2;
    for (size_t index = 0; index < count; ++index)
        if (ta_unit_at(units, index) > 255)
            return ta_invalid_character(state, "The string to be encoded contains characters outside of the Latin1 range.");
    size_t length = (count + 2) / 3 * 4;
    ta_buffer *storage = ta_new_units(state, length);
    if (!storage) return false;
    uint8_t *out = storage->data;
    for (size_t index = 0, at = 0; index < count; index += 3, at += 4) {
        uint32_t group = (uint32_t)ta_unit_at(units, index) << 16;
        if (index + 1 < count) group |= (uint32_t)ta_unit_at(units, index + 1) << 8;
        if (index + 2 < count) group |= ta_unit_at(units, index + 2);
        for (size_t digit = 0; digit < 4; ++digit) {
            bool pad = index + digit > count; /* Two digits for one byte, three for two. */
            out[2 * (at + digit)] = (uint8_t)(pad ? '=' : ta_base64_alphabet[(group >> (18 - 6 * digit)) & 63]);
            out[2 * (at + digit) + 1] = 0;
        }
    }
    return ta_finish_units(state, storage);
}

/* structuredClone (HTML 2.7.3 to 2.7.6): StructuredSerializeInternal and StructuredDeserialize in one
 * walk, which makes each copy as it meets its source. memory maps a source object's handle index to
 * its copy, made before the copy's members, so shared and cyclic references come out the same shape:
 * two views of one ArrayBuffer come out as two views of its one copy. A native calls no guest code,
 * so a getter is refused. */
enum { TA_CLONE_DEPTH = 2048 };
typedef struct { ta_ordered_table memory; uint32_t depth; } ta_clone;

static bool ta_clone_value(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 value);

static bool ta_clone_refused(ta_tinyscript_executor *state)
{
    return ta_throw_exception(state, "DataCloneError", "The value could not be cloned.");
}

/* The copy, already pushed, noted as source's: its members may refer back to it. */
static bool ta_clone_note(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    ta_map_pair pair = {ta_index_key(ta_handle_index(state, ta_unpack_scalar(source))), ta_peek(state, 0)->bits};
    return ta_map_put(&clone->memory, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Each own enumerable string-keyed data property of source, its value cloned, put on the copy on top
 * of the stack (a record or an array): indices ascending, then the other keys in creation order. */
static bool ta_clone_properties(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    ta_binary64 copy = *ta_peek(state, 0);
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, source, &own) ||
        !ta_order_properties(state, (ta_own_listing){&own, TA_INTRINSIC_OBJECT_KEYS}, &order)) return false;
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair pair;
        if (!ta_own_slot_value(state, (ta_own_position){&own, ta_ordered_slot(&own, &order, i)}, &pair)) return false;
        if (pair.key.hidden) continue;
        ta_accessor_descriptor accessor;
        if (ta_tag_kind(pair.value) == TA_ACCESSOR || ta_accessor_pair(state, pair.value, &accessor))
            return ta_unsupported(state, "structuredClone of an object with a getter (a native calls no guest code)");
        if (!ta_clone_value(state, clone, (ta_binary64){.bits = pair.value})) return false;
        pair.value = ta_pop_slot(state).bits;
        pair.key.read_only = pair.key.permanent = pair.key.host_owned = false;
        if (ta_tag_kind(copy.bits) == TA_ARRAY) {
            if (!ta_array_put(state, ta_new_array_at(state, ta_unpack_scalar(copy)), &pair)) return false;
        } else if (!ta_record_put(ta_new_record_at(state, ta_unpack_scalar(copy)), &pair, ta_heap_arena(state))) {
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    return true;
}

/* An Error: a new one of its name's class (Error for a name no class has), with its own message as a
 * string and its own cause cloned. */
static bool ta_clone_error(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    ta_key key = ta_fixed_key(TA_FIELD_NAME);
    uint64_t name = ta_tag_prefix(TA_VOID), message = ta_tag_prefix(TA_VOID), cause = 0;
    ta_chain_lookup(state, (ta_key_query){source, &key}, &name);
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(source));
    key = ta_fixed_key(TA_FIELD_MESSAGE);
    bool has_message = ta_record_own(record, &key, &message);
    key = ta_fixed_key(TA_FIELD_CAUSE);
    bool has_cause = ta_record_own(record, &key, &cause);
    ta_accessor_descriptor accessor;
    if (ta_accessor_pair(state, name, &accessor) || (has_message && ta_accessor_pair(state, message, &accessor)) ||
        (has_cause && ta_accessor_pair(state, cause, &accessor)))
        return ta_unsupported(state, "structuredClone of an error with a getter (a native calls no guest code)");
    unsigned kind = TA_ERROR_ERROR;
    ta_string_view view;
    if (ta_tag_kind(name) == TA_STRING && ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = name}), &view))
        for (unsigned k = TA_ERROR_ERROR; k <= TA_ERROR_URIERROR; ++k)
            if (ta_equal(view.units, (ta_bytes){ta_error_names[k].units, ta_error_names[k].length})) kind = k;
    ta_binary64 text = {.bits = message};
    if (has_message && !ta_object_type(ta_tag_kind(message)) && ta_tag_kind(message) != TA_SYMBOL) {
        if (!ta_value_string(state, text)) return false;
        text = ta_pack_value(TA_STRING, ta_pop(state));
    } else if (has_message) {
        return ta_unsupported(state, "structuredClone of an error whose message is not a primitive");
    }
    if (!ta_invoke_error(state, &(ta_error_construction){kind, {&text, has_message}, ta_pack_value(TA_VOID, 0)}) ||
        !ta_clone_note(state, clone, source)) return false;
    if (!has_cause) return true;
    if (!ta_clone_value(state, clone, (ta_binary64){.bits = cause})) return false;
    ta_binary64 copy = ta_pop_slot(state);
    return ta_hidden_field(state, ta_new_record_at(state, ta_unpack_scalar(*ta_peek(state, 0))),
                           (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CAUSE), .value = copy});
}

/* A Map or a Set: a new one, its entries' keys and values cloned, in insertion order. */
static bool ta_clone_table(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    uint8_t kind = ta_tag_kind(source.bits);
    ta_ordered_table *copy = ta_allocate(ta_heap_arena(state), sizeof *copy, _Alignof(ta_ordered_table));
    if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *copy = (ta_ordered_table){.mapped = kind == TA_MAP, .dense = true};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = copy}) || !ta_realm_collection(state, kind) ||
        !ta_push_slot(state, ta_pack_value(kind, ta_pop(state))) || !ta_clone_note(state, clone, source)) return false;
    for (uint32_t slot = 0;; ++slot) {
        const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(source), kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (slot >= (table->dense ? table->size : table->used)) return true;
        ta_binary64 key = ta_pack_value(TA_NUMBER, slot);
        if (!table->dense) {
            if (!table->entries[slot].key.type) continue;
            key = ta_pack_value(table->entries[slot].key.type, table->entries[slot].key.value);
        }
        ta_binary64 value = table->mapped ? (ta_binary64){.bits = table->values[slot]} : ta_pack_value(TA_VOID, 0);
        if (!ta_clone_value(state, clone, key)) return false;
        if (table->mapped && !ta_clone_value(state, clone, value)) return false;
        value = table->mapped ? ta_pop_slot(state) : value;
        key = ta_pop_slot(state);
        ta_key entry = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
        if (!ta_make_key(state, &entry)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_ordered_table *target = ta_table_at(state, ta_unpack_scalar(*ta_peek(state, 0)), kind);
        bool put = kind == TA_MAP ? ta_map_put(target, &(ta_map_pair){entry, value.bits}, ta_heap_arena(state)) :
            ta_set_add(target, &entry, ta_heap_arena(state));
        if (!put) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
}

static ta_buffer_box *ta_clone_buffer_box(const ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    return object && object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER ? (ta_buffer_box *)object->value.ordinary.record : NULL;
}

/* A new ArrayBuffer with a copy of source's bytes, resizable with its maximum when it is, pushed. */
static bool ta_buffer_copy(ta_tinyscript_executor *state, ta_binary64 source)
{
    const ta_buffer_box *from = ta_clone_buffer_box(state, source);
    ta_binary64 length = ta_pack_value(TA_NUMBER, from->length);
    if (!ta_arraybuffer_construct(state, &(ta_typedarray_call){TA_NATIVE_GLOBAL_ARRAYBUFFER, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAYBUFFER),
            {&length, 1}})) return false;
    from = ta_clone_buffer_box(state, source);
    ta_buffer_box *copy = ta_clone_buffer_box(state, *ta_peek(state, 0));
    if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (from->length)
        ta_copy(ta_store_data(state, copy->store),
            ta_store_data(state, from->store), from->length);
    copy->resizable = from->resizable;
    copy->max_length = from->resizable ? from->max_length : from->length;
    return true;
}

/* An ArrayBuffer: a DataCloneError once detached, else a copy (HTML 2.7.3, step 13). */
static bool ta_clone_buffer(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    /* A SharedArrayBuffer is shared, not copied: the clone holds the same block (HTML 2.7.3, step 13.2). */
    if (ta_clone_buffer_box(state, source)->shared) return ta_sharedarraybuffer_share(state, source) && ta_clone_note(state, clone, source);
    if (ta_clone_buffer_box(state, source)->detached) return ta_throw_exception(state, "DataCloneError", "An ArrayBuffer is detached and could not be cloned.");
    return ta_buffer_copy(state, source) && ta_clone_note(state, clone, source);
}

/* A typed array's or a DataView's buffer, constructor, offset and length (HTML 2.7.3, step 14); a
 * DataCloneError for a view out of its buffer's bounds or of a detached one. */
typedef struct { ta_binary64 arguments[3]; uint32_t constructor; bool typed, tracking; } ta_view_parts;

static bool ta_view_parts_of(ta_tinyscript_executor *state, ta_binary64 source, ta_view_parts *parts)
{
    ta_byte_box *typed = ta_byte_array_at(state, source);
    parts->typed = typed != NULL;
    parts->constructor = TA_NATIVE_GLOBAL_DATAVIEW;
    if (typed) {
        if (typed->detached || typed->out_of_bounds)
            return ta_throw_exception(state, "DataCloneError", "A typed array is out of its buffer's bounds and could not be cloned.");
        parts->tracking = typed->tracking;
        parts->constructor = ta_typedarray_constructor(typed->type);
        static const uint32_t getters[] = {TA_NATIVE_GET_TYPEDARRAY_BUFFER, TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET, TA_NATIVE_GET_TYPEDARRAY_LENGTH};
        for (unsigned i = 0; i < 3; ++i) {
            if (!ta_typedarray_method(state, &(ta_typedarray_call){getters[i], source, {NULL, 0}})) return false;
            parts->arguments[i] = ta_pop_slot(state);
        }
        return true;
    }
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(source), TA_OBJECT_RECORD);
    const ta_data_view_box *view = (const ta_data_view_box *)object->value.ordinary.record;
    parts->arguments[0] = ta_pack_value(TA_RECORD, view->buffer);
    const ta_buffer_box *bytes = ta_clone_buffer_box(state, parts->arguments[0]);
    parts->tracking = view->tracking;
    if (!bytes || bytes->detached || view->offset > bytes->length || (!parts->tracking && view->offset + view->length > bytes->length))
        return ta_throw_exception(state, "DataCloneError", "A DataView is out of its buffer's bounds and could not be cloned.");
    parts->arguments[1] = ta_pack_value(TA_NUMBER, view->offset);
    parts->arguments[2] = ta_pack_value(TA_NUMBER, view->length);
    return true;
}

/* A view of the parts' type, offset and length over buffer, length-tracking when it was; pushed. */
static bool ta_view_make(ta_tinyscript_executor *state, ta_view_parts *parts, ta_binary64 buffer)
{
    parts->arguments[0] = buffer;
    ta_typedarray_call make = {parts->constructor, ta_pack_value(TA_NATIVE, parts->constructor), {parts->arguments, parts->tracking ? 2u : 3u}};
    return parts->typed ? ta_typedarray_construct(state, &make) : ta_dataview_construct(state, &make);
}

/* A typed array or a DataView: its ArrayBuffer cloned (once, through memory), then a view over the
 * copy. */
static bool ta_clone_view(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    ta_view_parts parts;
    if (!ta_view_parts_of(state, source, &parts) || !ta_clone_value(state, clone, parts.arguments[0])) return false;
    ta_binary64 buffer = ta_pop_slot(state);
    return ta_view_make(state, &parts, buffer) && ta_clone_note(state, clone, source);
}

/* An object of a record kind: a wrapper, a Date, a RegExp, an error, or an ordinary object, which
 * comes out as an object of Object.prototype with its own data properties. */
static bool ta_clone_record(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 source)
{
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(source), TA_OBJECT_RECORD);
    if (!object) return ta_clone_refused(state);
    uint8_t brand = object->value.ordinary.brand;
    if (brand == TA_BRAND_COLLECTION) return ta_clone_value(state, clone, ta_collection_value(state, source));
    if (brand == TA_BRAND_ARRAYBUFFER) return ta_clone_buffer(state, clone, source);
    if (brand == TA_BRAND_UINT8ARRAY || brand == TA_BRAND_DATAVIEW) return ta_clone_view(state, clone, source);
    bool made;
    if (brand == TA_BRAND_DATE) {
        ta_binary64 time = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
        made = ta_date_construct(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATE), (ta_native_arguments){&time, 1});
    } else if (brand == TA_BRAND_DOMEXCEPTION) {
        const ta_exception_box *box = (const ta_exception_box *)object->value.ordinary.record;
        ta_binary64 fields[] = {box->message, box->name};
        made = ta_exception_construct(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DOMEXCEPTION), (ta_native_arguments){fields, 2});
    } else if (object->value.ordinary.regexp) {
        uint32_t regexp = object->value.ordinary.regexp;
        made = ta_regexp_create(state, (ta_binary64){.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_SOURCE)},
                                (ta_binary64){.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_FLAGS)});
    } else if (object->value.ordinary.error) {
        return ta_clone_error(state, clone, source);
    } else if (object->value.ordinary.boxed && brand == TA_BRAND_NONE) {
        ta_binary64 primitive = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
        if (ta_tag_kind(primitive.bits) == TA_SYMBOL) return ta_clone_refused(state);
        made = ta_box_object(state, primitive, TA_BOX_TO_OBJECT);
    } else if ((brand == TA_BRAND_NONE || brand == TA_BRAND_ARGUMENTS) && !object->value.ordinary.boxed) {
        if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL) ||
            !ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) || !ta_clone_note(state, clone, source)) return false;
        return ta_clone_properties(state, clone, source);
    } else {
        return ta_clone_refused(state);
    }
    return made && ta_clone_note(state, clone, source);
}

/* The value's clone, pushed. */
static bool ta_clone_value(ta_tinyscript_executor *state, ta_clone *clone, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_SYMBOL) return ta_clone_refused(state);
    if (!ta_object_type(kind)) return ta_push_slot(state, value);
    uint64_t made;
    ta_key source = ta_index_key(ta_handle_index(state, ta_unpack_scalar(value)));
    if (ta_map_get(&clone->memory, &source, &made)) return ta_push_slot(state, (ta_binary64){.bits = made});
    if (ta_proxy_object(state, value)) return ta_clone_refused(state);
    if (clone->depth == TA_CLONE_DEPTH) return ta_language_error(state, TA_ERROR_RANGEERROR, "Maximum structuredClone depth exceeded");
    ++clone->depth;
    bool ok;
    if (kind == TA_RECORD) {
        ok = ta_clone_record(state, clone, value);
    } else if (kind == TA_MAP || kind == TA_SET) {
        ok = ta_clone_table(state, clone, value);
    } else if (kind == TA_ARRAY) {
        const ta_array *source_array = ta_array_at(state, ta_unpack_scalar(value));
        ta_array *array = source_array ? ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array)) : NULL;
        if (!array) return source_array ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *array = (ta_array){.length = source_array->length, .elements = {.dense = true, .mapped = true}};
        ok = ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array}) &&
            ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state))) && ta_clone_note(state, clone, value) &&
            ta_clone_properties(state, clone, value);
    } else {
        ok = ta_clone_refused(state); /* Functions, weak collections, iterators, module namespaces. */
    }
    --clone->depth;
    return ok;
}

/* structuredClone(value, {transfer}) (HTML 2.7.10): the transfer list, an array read in C, holds
 * ArrayBuffers, each once and none detached, else a DataCloneError; each gets its copy in memory
 * before the walk, so the clone's references to it are to the copy, and is detached after it
 * (transferToFixedLength(0), which copies nothing). */
static bool ta_structured_clone(ta_tinyscript_executor *state, ta_native_arguments args)
{
    if (!args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "1 argument required, but only 0 present.");
    uint64_t transfer = ta_tag_prefix(TA_VOID);
    if (args.count > 1) {
        uint8_t kind = ta_tag_kind(args.values[1].bits);
        if (kind != TA_VOID && kind != TA_NULL && !ta_object_type(kind))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "The options are not an object");
        ta_key key;
        if (ta_object_type(kind)) {
            if (!ta_ascii_value(state, ta_text("transfer")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
            ta_chain_lookup(state, (ta_key_query){args.values[1], &key}, &transfer);
            ta_accessor_descriptor accessor;
            if (ta_tag_kind(transfer) == TA_ACCESSOR || ta_accessor_pair(state, transfer, &accessor))
                return ta_unsupported(state, "structuredClone's transfer option as a getter (a native calls no guest code)");
        }
    }
    ta_binary64 list = {.bits = transfer};
    uint8_t kind = ta_tag_kind(transfer);
    if (kind != TA_VOID && kind != TA_ARRAY) {
        if (ta_object_type(kind)) return ta_unsupported(state, "structuredClone's transfer option as an iterable other than an array");
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The transfer option is not iterable");
    }
    const ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    uint32_t count = array ? array->length : 0;
    ta_clone clone = {.memory = {.mapped = true}};
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 item = {.bits = ta_array_element(state, ta_array_at(state, ta_unpack_scalar(list)), i)};
        if (ta_tag_kind(item.bits) == TA_ACCESSOR) return ta_unsupported(state, "structuredClone's transfer list with an index getter");
        const ta_buffer_box *buffer = ta_clone_buffer_box(state, item);
        if (!buffer) return ta_throw_exception(state, "DataCloneError", "Only ArrayBuffers can be transferred.");
        uint64_t seen;
        ta_key source = ta_index_key(ta_handle_index(state, ta_unpack_scalar(item)));
        if (ta_map_get(&clone.memory, &source, &seen))
            return ta_throw_exception(state, "DataCloneError", "An ArrayBuffer is listed twice in the transfer list.");
        if (buffer->detached) return ta_throw_exception(state, "DataCloneError", "A detached ArrayBuffer cannot be transferred.");
        if (!ta_buffer_copy(state, item) || !ta_clone_note(state, &clone, item)) return false;
        ta_drop(state, 1);
    }
    if (!ta_clone_value(state, &clone, args.values[0])) return false;
    ta_binary64 zero = ta_pack_value(TA_NUMBER, 0);
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 item = {.bits = ta_array_element(state, ta_array_at(state, ta_unpack_scalar(list)), i)};
        if (!ta_arraybuffer_method(state, &(ta_typedarray_call){TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOFIXEDLENGTH, item, {&zero, 1}})) return false;
        ta_drop(state, 1);
    }
    return true;
}

bool ta_web_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    uint32_t id = call->id;
    ta_native_arguments args = call->args;
    if (id == TA_NATIVE_GLOBAL_DOMEXCEPTION) return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor DOMException requires 'new'");
    if (id == TA_NATIVE_GLOBAL_STRUCTUREDCLONE) return ta_structured_clone(state, args);
    if (id != TA_NATIVE_GLOBAL_ATOB && id != TA_NATIVE_GLOBAL_BTOA) return ta_exception_getter(state, id, call->receiver);
    if (!args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "1 argument required, but only 0 present.");
    return id == TA_NATIVE_GLOBAL_ATOB ? ta_atob(state, args.values[0]) : ta_btoa(state, args.values[0]);
}

/* The value's kind for builtins/web.ts's structuredClone walk (webClone): 0 a primitive; 2 an
 * ordinary object and 3 an array, whose members it reads; 4 an error; 5 a Map and 6 a Set; 8 an
 * ArrayBuffer; 9 a typed array or a DataView; 7 anything else, cloned by C alone or refused
 * (web_clone_single). */
enum { TA_WEB_CLONE_PRIMITIVE, TA_WEB_CLONE_OBJECT = 2, TA_WEB_CLONE_ARRAY, TA_WEB_CLONE_ERROR, TA_WEB_CLONE_MAP, TA_WEB_CLONE_SET,
       TA_WEB_CLONE_SINGLE, TA_WEB_CLONE_BUFFER, TA_WEB_CLONE_VIEW };

static unsigned ta_web_clone_kind(ta_tinyscript_executor *state, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_SYMBOL) return TA_WEB_CLONE_SINGLE;
    if (!ta_object_type(kind)) return TA_WEB_CLONE_PRIMITIVE;
    if (ta_proxy_object(state, value)) return TA_WEB_CLONE_SINGLE;
    if (kind == TA_ARRAY) return TA_WEB_CLONE_ARRAY;
    if (kind == TA_MAP) return TA_WEB_CLONE_MAP;
    if (kind == TA_SET) return TA_WEB_CLONE_SET;
    const ta_object *object = kind == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    if (!object) return TA_WEB_CLONE_SINGLE;
    uint8_t brand = object->value.ordinary.brand;
    if (brand == TA_BRAND_COLLECTION) {
        uint8_t inner = ta_tag_kind(ta_collection_value(state, value).bits);
        return inner == TA_MAP ? TA_WEB_CLONE_MAP : inner == TA_SET ? TA_WEB_CLONE_SET : TA_WEB_CLONE_SINGLE;
    }
    if (brand == TA_BRAND_ARRAYBUFFER) return ta_clone_buffer_box(state, value)->shared ? TA_WEB_CLONE_SINGLE : TA_WEB_CLONE_BUFFER;
    if (brand == TA_BRAND_UINT8ARRAY || brand == TA_BRAND_DATAVIEW) return TA_WEB_CLONE_VIEW;
    if (brand == TA_BRAND_DATE || brand == TA_BRAND_DOMEXCEPTION || object->value.ordinary.regexp) return TA_WEB_CLONE_SINGLE;
    if (object->value.ordinary.error) return TA_WEB_CLONE_ERROR;
    if ((brand == TA_BRAND_NONE || brand == TA_BRAND_ARGUMENTS) && !object->value.ordinary.boxed) return TA_WEB_CLONE_OBJECT;
    return TA_WEB_CLONE_SINGLE;
}

/* The Map or Set a value is or boxes, its kind into *kind. */
static const ta_ordered_table *ta_web_table(ta_tinyscript_executor *state, ta_binary64 value, uint8_t *kind)
{
    ta_binary64 table = ta_collection_value(state, value);
    *kind = ta_tag_kind(table.bits);
    return *kind == TA_MAP || *kind == TA_SET ? ta_table_at(state, ta_unpack_scalar(table), *kind) : NULL;
}

/* value appended to the internal array on top of the stack. */
static bool ta_web_append(ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(*ta_peek(state, 0)));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, *ta_peek(state, 0)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length)) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* A table's entries as a new array, pushed: its keys, each followed by its value for a Map. */
static bool ta_web_entries(ta_tinyscript_executor *state, ta_binary64 source)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)))) return false;
    for (uint32_t slot = 0;; ++slot) {
        uint8_t kind;
        const ta_ordered_table *table = ta_web_table(state, source, &kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (slot >= (table->dense ? table->size : table->used)) return true;
        ta_binary64 key = ta_pack_value(TA_NUMBER, slot);
        if (!table->dense) {
            if (!table->entries[slot].key.type) continue;
            key = ta_pack_value(table->entries[slot].key.type, table->entries[slot].key.value);
        }
        ta_binary64 value = table->mapped ? (ta_binary64){.bits = table->values[slot]} : ta_pack_value(TA_VOID, 0);
        if (!ta_web_append(state, key) || (table->mapped && !ta_web_append(state, value))) return false;
    }
}

/* web_clone_table(source, entries): with no entries, a new empty Map or Set of source's kind;
 * else the copy source filled with the entries, keys and values in turn for a Map. */
static bool ta_web_clone_table(ta_tinyscript_executor *state)
{
    ta_binary64 source = *ta_peek(state, 1), entries = *ta_peek(state, 0);
    uint8_t kind;
    if (!ta_web_table(state, source, &kind)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(entries.bits) == TA_VOID) {
        if (!ta_construct_table(state, kind == TA_MAP ? TA_INTRINSIC_MAP_NEW : TA_INTRINSIC_SET_NEW)) return false;
        ta_binary64 copy = ta_pack_value(kind, ta_pop(state));
        ta_drop(state, 2);
        return ta_push_slot(state, copy);
    }
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(entries));
    uint32_t length = list ? list->length : 0, step = kind == TA_MAP ? 2 : 1;
    for (uint32_t i = 0; i + step <= length; i += step) {
        list = ta_array_at(state, ta_unpack_scalar(entries));
        ta_binary64 key = {.bits = ta_array_element(state, list, i)};
        uint64_t value = kind == TA_MAP ? ta_array_element(state, list, i + 1) : ta_tag_prefix(TA_VOID);
        ta_key entry = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
        if (!ta_make_key(state, &entry)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_ordered_table *target = ta_table_at(state, ta_unpack_scalar(source), kind);
        bool put = kind == TA_MAP ? ta_map_put(target, &(ta_map_pair){entry, value}, ta_heap_arena(state)) :
            ta_set_add(target, &entry, ta_heap_arena(state));
        if (!put) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_drop(state, 2);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* The memory of a clone (web_memo, web_memo_put): a Map from a source object to its copy. */
typedef struct { ta_binary64 memory, source; ta_key *key; } ta_web_memo_entry;

static ta_ordered_table *ta_web_memory(ta_tinyscript_executor *state, const ta_web_memo_entry *entry)
{
    *entry->key = (ta_key){.type = ta_tag_kind(entry->source.bits), .value = ta_unpack_scalar(entry->source)};
    if (ta_tag_kind(entry->memory.bits) != TA_MAP || !ta_make_key(state, entry->key)) return NULL;
    return ta_table_at(state, ta_unpack_scalar(entry->memory), TA_MAP);
}

/* web_error(name, message): a new error of the class name names (Error for another), with message
 * when it is a string. */
static bool ta_web_error(ta_tinyscript_executor *state)
{
    ta_binary64 name = *ta_peek(state, 1), text = *ta_peek(state, 0);
    unsigned kind = TA_ERROR_ERROR;
    ta_string_view view;
    if (ta_tag_kind(name.bits) == TA_STRING && ta_string_view_at(state, ta_unpack_scalar(name), &view))
        for (unsigned k = TA_ERROR_ERROR; k <= TA_ERROR_URIERROR; ++k)
            if (ta_equal(view.units, (ta_bytes){ta_error_names[k].units, ta_error_names[k].length})) kind = k;
    bool has_message = ta_tag_kind(text.bits) == TA_STRING;
    if (!ta_invoke_error(state, &(ta_error_construction){kind, {&text, has_message}, ta_pack_value(TA_VOID, 0)})) return false;
    ta_binary64 error = ta_pop_slot(state);
    ta_drop(state, 2);
    return ta_push_slot(state, error);
}

/* web_call(native, receiver, arguments, newTarget): the native called over the converted arguments,
 * or constructed when newTarget is not undefined; C reads them without a call. */
static bool ta_web_call_native(ta_tinyscript_executor *state)
{
    ta_binary64 native = *ta_peek(state, 3), receiver = *ta_peek(state, 2), list = *ta_peek(state, 1), new_target = *ta_peek(state, 0);
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || ta_tag_kind(native.bits) != TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t first = ta_stack_depth(state), count = array->length, id = (uint32_t)native.bits;
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_array_element(state, ta_array_at(state, ta_unpack_scalar(list)), i)})) return false;
    ta_native_arguments args = {ta_stack_at(state, first), count};
    ta_web_call call = {id, receiver, args};
    bool ok;
    if (ta_tag_kind(new_target.bits) != TA_VOID)
        ok = ta_invoke_native_constructor(state, &(ta_native_invocation){new_target, native, args});
    else if (id == TA_NATIVE_PROTO_TEXTDECODER_DECODE)
        ok = ta_encoding_method(state, &call);
    else if (id == TA_NATIVE_STATIC_ABORTSIGNAL_ANY)
        ok = ta_abort_method(state, &call);
    else if (id == TA_NATIVE_PROTO_EVENTTARGET_ADDEVENTLISTENER || id == TA_NATIVE_PROTO_EVENTTARGET_REMOVEEVENTLISTENER)
        ok = ta_events_method(state, &call);
    else
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ok) return false;
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, ta_stack_depth(state) - first + 4);
    return ta_push_slot(state, result);
}

/* web_brand(value): 1 for a Headers, 2 for a URLSearchParams, else 0. */
static unsigned ta_web_brand(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    if (!object) return 0;
    return object->value.ordinary.brand == TA_BRAND_HEADERS ? 1 : object->value.ordinary.brand == TA_BRAND_URLSEARCHPARAMS ? 2 : 0;
}

/* The leaves of builtins/web.ts but its dispatch's (events.c): each keeps its operands on the stack
 * until it answers. */
bool ta_web_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    switch (intrinsic) {
    case TA_INTRINSIC_WEB_CALL: return ta_web_call_native(state);
    case TA_INTRINSIC_WEB_PAIR: { /* web_pair(list, index): [name, value] of the pair at index as the list is now, or undefined. */
        ta_params_pair pair = {.index = (uint32_t)ta_peek(state, 0)->number};
        if (ta_tag_kind(ta_peek(state, 0)->bits) != TA_NUMBER) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_params_entry(state, *ta_peek(state, 1), &pair)) return false;
        ta_binary64 result = undefined;
        if (pair.present) {
            const ta_binary64 fields[2] = {pair.name, pair.value};
            if (!ta_array_from_arguments(state, (ta_native_arguments){fields, 2}, false)) return false;
            result = ta_pop_slot(state);
        }
        ta_drop(state, 2);
        return ta_push_slot(state, result);
    }
    case TA_INTRINSIC_WEB_RESPONSE_JSON: { /* web_response_json(text, init). */
        if (!ta_response_json(state, *ta_peek(state, 1), *ta_peek(state, 0))) return false;
        ta_binary64 response = ta_pop_slot(state);
        ta_drop(state, 2);
        return ta_push_slot(state, response);
    }
    case TA_INTRINSIC_WEB_CLONE_KIND: {
        unsigned kind = ta_web_clone_kind(state, ta_pop_slot(state));
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, kind));
    }
    case TA_INTRINSIC_WEB_CLONE_ENTRIES: { /* web_clone_entries(table). */
        if (!ta_web_entries(state, *ta_peek(state, 0))) return false;
        ta_binary64 entries = ta_pop_slot(state);
        ta_drop(state, 1);
        return ta_push_slot(state, entries);
    }
    case TA_INTRINSIC_WEB_CLONE_TABLE: return ta_web_clone_table(state);
    case TA_INTRINSIC_WEB_ERROR: return ta_web_error(state);
    case TA_INTRINSIC_WEB_MEMO: { /* web_memo(memory, source): source's copy or undefined; a new memory for none. */
        ta_binary64 memory = *ta_peek(state, 1), source = *ta_peek(state, 0), result = undefined;
        if (ta_tag_kind(memory.bits) == TA_VOID) {
            if (!ta_construct_table(state, TA_INTRINSIC_MAP_NEW)) return false;
            result = ta_pack_value(TA_MAP, ta_pop(state));
        } else {
            ta_key key;
            uint64_t found;
            const ta_ordered_table *table = ta_web_memory(state, &(ta_web_memo_entry){memory, source, &key});
            if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_map_get(table, &key, &found)) result.bits = found;
        }
        ta_drop(state, 2);
        return ta_push_slot(state, result);
    }
    case TA_INTRINSIC_WEB_MEMO_PUT: { /* web_memo_put(memory, source, copy). */
        ta_key key;
        ta_ordered_table *table = ta_web_memory(state, &(ta_web_memo_entry){*ta_peek(state, 2), *ta_peek(state, 1), &key});
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_map_put(table, &(ta_map_pair){key, ta_peek(state, 0)->bits}, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_drop(state, 3);
        return ta_push_slot(state, undefined);
    }
    case TA_INTRINSIC_WEB_CLONE_SINGLE: { /* web_clone_single(value): C's clone of a value with no members to read, or its DataCloneError. */
        ta_clone clone = {.memory = {.mapped = true}};
        if (!ta_clone_value(state, &clone, *ta_peek(state, 0))) return false;
        ta_binary64 copy = ta_pop_slot(state);
        ta_drop(state, 1);
        return ta_push_slot(state, copy);
    }
    case TA_INTRINSIC_WEB_VIEW_BUFFER: { /* web_view_buffer(view): its ArrayBuffer, the view in bounds. */
        ta_view_parts parts;
        if (!ta_view_parts_of(state, *ta_peek(state, 0), &parts)) return false;
        ta_drop(state, 1);
        return ta_push_slot(state, parts.arguments[0]);
    }
    case TA_INTRINSIC_WEB_VIEW_MAKE: { /* web_view_make(view, buffer): a view like view over buffer. */
        ta_view_parts parts;
        if (!ta_view_parts_of(state, *ta_peek(state, 1), &parts) || !ta_view_make(state, &parts, *ta_peek(state, 0))) return false;
        ta_binary64 copy = ta_pop_slot(state);
        ta_drop(state, 2);
        return ta_push_slot(state, copy);
    }
    case TA_INTRINSIC_WEB_DETACH: { /* web_detach(buffer): transferToFixedLength(0), which copies nothing. */
        ta_binary64 zero = ta_pack_value(TA_NUMBER, 0);
        if (!ta_arraybuffer_method(state, &(ta_typedarray_call){TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOFIXEDLENGTH, *ta_peek(state, 0), {&zero, 1}}))
            return false;
        ta_drop(state, 2);
        return ta_push_slot(state, undefined);
    }
    case TA_INTRINSIC_WEB_EXCEPTION: { /* web_exception(name, message): a new DOMException. */
        const ta_binary64 fields[2] = {*ta_peek(state, 0), *ta_peek(state, 1)};
        if (!ta_exception_construct(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DOMEXCEPTION), (ta_native_arguments){fields, 2})) return false;
        ta_binary64 exception = ta_pop_slot(state);
        ta_drop(state, 2);
        return ta_push_slot(state, exception);
    }
    case TA_INTRINSIC_WEB_BRAND: {
        unsigned brand = ta_web_brand(state, ta_pop_slot(state));
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, brand));
    }
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
