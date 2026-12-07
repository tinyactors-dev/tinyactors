/* A proxy's own-property listings on the driver TA_DRIVER_LISTING (docs/native-drivers.md):
 * Reflect.ownKeys ([[OwnPropertyKeys]], ECMA-262 10.5.11), Object.getOwnPropertyDescriptor and its
 * Reflect form ([[GetOwnProperty]], 10.5.5), and Object.keys, values, entries, getOwnPropertyNames,
 * getOwnPropertySymbols and getOwnPropertyDescriptors, which list through those two. A trap's read
 * (ta_driver_get on the handler) and call, CreateListFromArrayLike's reads of an ownKeys answer and
 * ToPropertyDescriptor's of a getOwnPropertyDescriptor answer are requests where guest code can run;
 * the invariants against the target are checked in C. The composed listings request Reflect.ownKeys
 * and Reflect.getOwnPropertyDescriptor of the proxy, each a listing driver of its own, then
 * Reflect.get for values. A descriptor's key that is an object is converted first, as String(key),
 * a request. A proxy target with no trap between lists by its own traps, a request of the same listing. */
#include "runtime.h"

/* The operands: the proxy; the key (one descriptor's, or the composed listing's current key); the
 * kind (ta_listing_mode); the trap's answer (the composed listings: every key); the next index;
 * the result being made (one descriptor: its fields, ta_listing_field); the answer's length. */
enum { TA_LISTING_PROXY = 1, TA_LISTING_KEY, TA_LISTING_KIND, TA_LISTING_ANSWER, TA_LISTING_INDEX, TA_LISTING_RESULT, TA_LISTING_LENGTH };
/* A step: ownKeys' trap read, its answer, the answer's length and its ToNumber, an element read;
 * getOwnPropertyDescriptor's trap read, its answer, a field's HasProperty and its Get; the composed
 * listings' keys, a key's descriptor, its value. */
enum {
    TA_LISTING_START, TA_LISTING_KEYS_TRAP, TA_LISTING_KEYS_ANSWER, TA_LISTING_KEYS_LENGTH, TA_LISTING_KEYS_NUMBER, TA_LISTING_KEYS_ELEMENT,
    TA_LISTING_FIELDS_TRAP, TA_LISTING_FIELDS_ANSWER, TA_LISTING_FIELDS_HAS, TA_LISTING_FIELDS_GOT,
    TA_LISTING_ALL_KEYS, TA_LISTING_ALL_DESCRIPTOR, TA_LISTING_ALL_VALUE, TA_LISTING_KEY_CONVERT, TA_LISTING_KEY_CONVERTED,
    TA_LISTING_FORWARDED, TA_LISTING_INTEGRITY_EXT, TA_LISTING_INTEGRITY_DEFINED, TA_LISTING_DEFINE_APPLY, TA_LISTING_COMMIT_NEXT,
    TA_LISTING_PROTO_BOOL, TA_LISTING_LOOKUP_DESC, TA_LISTING_LOOKUP_PROTO, TA_LISTING_ISPROTO_GOT, TA_LISTING_SET_IGNORE_DESC,
    TA_LISTING_INSTANCEOF_PROTO, TA_LISTING_ALL_GET_TRAP, TA_LISTING_RECEIVER_DESC, TA_LISTING_RECEIVER_ANSWER, TA_LISTING_RECEIVER_SETTER,
    TA_LISTING_REPARENT_TRAP, TA_LISTING_REPARENT_ANSWERED, TA_LISTING_REPARENT_EXTENSIBLE, TA_LISTING_REPARENT_KEPT, TA_LISTING_REPARENT_DONE,
    TA_LISTING_INSTANCEOF_GOT, TA_LISTING_FORWARD_TRAP, TA_LISTING_FORWARD_DONE,
};
/* ToPropertyDescriptor's fields in the order it reads them; the fields array holds, per field,
 * whether it is present and its value. */
static const int32_t ta_listing_fields[] = {TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE, TA_FIELD_VALUE, TA_FIELD_WRITABLE, TA_FIELD_GET, TA_FIELD_SET};
enum { TA_LISTING_ENUMERABLE, TA_LISTING_CONFIGURABLE, TA_LISTING_VALUE, TA_LISTING_WRITABLE, TA_LISTING_GET, TA_LISTING_SET, TA_LISTING_FIELDS };

static ta_binary64 ta_listing_at(const ta_tinyscript_executor *state, ta_binary64 list, uint32_t index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return (ta_binary64){.bits = array && array->elements.dense && index < array->elements.size ?
        array->elements.values[index] : ta_pack_value(TA_VOID, 0).bits};
}

static uint32_t ta_listing_count(const ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return array ? array->elements.size : 0;
}

static bool ta_listing_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_listing_count(state, list))) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

static bool ta_listing_new_array(ta_tinyscript_executor *state, ta_binary64 *array)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *array = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

static bool ta_listing_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

static const ta_object *ta_listing_proxy(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_proxy_object(state, driver->locals[TA_LISTING_PROXY]);
}

static unsigned ta_listing_mode_of(const ta_frame *driver)
{
    return (unsigned)driver->locals[TA_LISTING_KIND].number;
}

/* A field of a descriptor record (ta_descriptors' or one this driver made): undefined when absent. */
static bool ta_listing_has_field(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    ta_key key = ta_fixed_key(field);
    uint64_t value;
    const ta_record *record = ta_tag_kind(descriptor.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(descriptor)) : NULL;
    return record && ta_record_own(record, &key, &value);
}

static ta_binary64 ta_listing_field_of(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    ta_key key = ta_fixed_key(field);
    uint64_t value = ta_pack_value(TA_VOID, 0).bits;
    const ta_record *record = ta_tag_kind(descriptor.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(descriptor)) : NULL;
    bool found = record && ta_record_own(record, &key, &value);
    return (ta_binary64){.bits = found ? value : ta_pack_value(TA_VOID, 0).bits};
}

static bool ta_listing_flag(const ta_tinyscript_executor *state, ta_binary64 descriptor, int32_t field)
{
    return ta_listing_field_of(state, descriptor, field).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* The target's own descriptor (ta_descriptors), and whether it is extensible. */
typedef struct { ta_binary64 descriptor; bool extensible; } ta_listing_target;

static bool ta_listing_target_of(ta_tinyscript_executor *state, ta_property_query query, ta_listing_target *out)
{
    if (!ta_extensibility(state, query.receiver, TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE)) return false;
    out->extensible = ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
    if (ta_tag_kind(query.name.bits) == TA_VOID) return true;
    if (!ta_descriptors(state, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, query)) return false;
    out->descriptor = ta_pop_slot(state);
    return true;
}

/* SameValue of two values; false when it could not be answered (the error is pending). */
static bool ta_listing_same(ta_tinyscript_executor *state, ta_binary64 left, ta_binary64 right)
{
    return ta_same_value(state, left, right) && ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
}

/* ---- [[OwnPropertyKeys]] ---- */

/* The index of key in list, or -1. */
static int64_t ta_listing_find(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 key)
{
    uint32_t count = ta_listing_count(state, list);
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 entry = ta_listing_at(state, list, i);
        if (ta_tag_kind(entry.bits) != TA_VOID && ta_listing_same(state, entry, key)) return i;
    }
    return -1;
}

/* Takes the key at an index out of the unchecked list (a copy of the answer). */
static bool ta_listing_check_off(ta_tinyscript_executor *state, ta_binary64 unchecked, uint32_t at)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(unchecked));
    ta_array *writable = array ? ta_writable_array(state, array, ta_unpack_scalar(unchecked)) : NULL;
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    writable->elements.values[at] = ta_pack_value(TA_VOID, 0).bits;
    return true;
}

/* The answer's keys listed (the result operand): 10.5.11's steps 11 to 23 against the target. */
static bool ta_listing_keys_done(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, keys = locals[TA_LISTING_RESULT];
    ta_binary64 target = ta_listing_proxy(state, driver)->value.proxy.target;
    ta_listing_target about = {0};
    if (!ta_listing_target_of(state, (ta_property_query){target, ta_pack_value(TA_VOID, 0)}, &about)) return false;
    if (!ta_push_slot(state, target) || !ta_enumerate(state, TA_INTRINSIC_REFLECT_KEYS)) return false;
    ta_binary64 own = ta_pack_value(TA_ARRAY, ta_pop(state)), unchecked;
    locals[TA_LISTING_ANSWER] = own; /* Rooted while the copy is made. */
    if (!ta_listing_new_array(state, &unchecked)) return false;
    locals[TA_LISTING_KEY] = unchecked;
    uint32_t count = ta_listing_count(state, keys), owned = ta_listing_count(state, own);
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_listing_append(state, unchecked, ta_listing_at(state, keys, i))) return false;
    /* The target's non-configurable keys first, then, for a non-extensible target, the rest. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass == 1 && about.extensible) break;
        for (uint32_t i = 0; i < owned; ++i) {
            ta_binary64 key = ta_listing_at(state, locals[TA_LISTING_ANSWER], i);
            if (!ta_descriptors(state, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, (ta_property_query){target, key})) return false;
            ta_binary64 descriptor = ta_pop_slot(state);
            bool fixed = ta_tag_kind(descriptor.bits) != TA_VOID && !ta_listing_flag(state, descriptor, TA_FIELD_CONFIGURABLE);
            if (fixed != (pass == 0)) continue;
            int64_t at = ta_listing_find(state, locals[TA_LISTING_KEY], key);
            if (at < 0)
                return ta_language_error(state, TA_ERROR_TYPEERROR, pass == 0 ?
                    "A Proxy's ownKeys trap must report its target's non-configurable keys" :
                    "A Proxy's ownKeys trap must report every key of a non-extensible target");
            if (!ta_listing_check_off(state, locals[TA_LISTING_KEY], (uint32_t)at)) return false;
        }
    }
    if (!about.extensible) {
        ta_binary64 left = locals[TA_LISTING_KEY];
        for (uint32_t i = 0; i < count; ++i)
            if (ta_tag_kind(ta_listing_at(state, left, i).bits) != TA_VOID)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap must not add keys to a non-extensible target");
    }
    return ta_driver_return(state, driver, keys);
}

/* CreateListFromArrayLike(answer, «String, Symbol») from the next index: each element's Get, a
 * request where it can run guest code; a duplicate is a TypeError (10.5.11 step 9). */
static bool ta_listing_keys_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    for (;;) {
        double index = locals[TA_LISTING_INDEX].number;
        if (index >= locals[TA_LISTING_LENGTH].number) return ta_listing_keys_done(state, driver);
        ta_binary64 value;
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_LISTING_ANSWER], ta_pack_value(TA_NUMBER, index),
            TA_LISTING_KEYS_ELEMENT, &value});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind != TA_STRING && kind != TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap must return only strings and symbols");
        if (ta_listing_find(state, locals[TA_LISTING_RESULT], value) >= 0)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap returned a key twice");
        if (!ta_listing_append(state, locals[TA_LISTING_RESULT], value)) return false;
        locals[TA_LISTING_INDEX].number = index + 1;
    }
}

/* The answer's length, a primitive here: ToLength, then its elements. */
static bool ta_listing_keys_length(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 length)
{
    if (ta_object_type(ta_tag_kind(length.bits)))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
            ta_pack_value(TA_VOID, 0), &length, 1, TA_LISTING_KEYS_NUMBER});
    if (!ta_push_slot(state, length) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    double n = ta_pop(state);
    driver->locals[TA_LISTING_LENGTH].number = !(n >= 1) ? 0 : n >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)n;
    driver->locals[TA_LISTING_INDEX].number = 0;
    return ta_listing_keys_next(state, driver);
}

/* ---- [[GetOwnProperty]] ---- */

/* The answer's descriptor completed and checked against the target's (10.5.5 steps 9 to 17). */
static bool ta_listing_fields_done(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, fields = locals[TA_LISTING_RESULT];
    bool has[TA_LISTING_FIELDS];
    ta_binary64 value[TA_LISTING_FIELDS];
    for (unsigned i = 0; i < TA_LISTING_FIELDS; ++i) {
        has[i] = ta_listing_at(state, fields, 2 * i).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
        value[i] = ta_listing_at(state, fields, 2 * i + 1);
    }
    bool accessor = has[TA_LISTING_GET] || has[TA_LISTING_SET];
    if (accessor && (has[TA_LISTING_VALUE] || has[TA_LISTING_WRITABLE]))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid property descriptor: both accessors and a value or writable");
    ta_binary64 falsy = ta_pack_value(TA_BOOLEAN, 0);
    for (unsigned i = 0; i < TA_LISTING_FIELDS; ++i) /* CompletePropertyDescriptor. */
        if (!has[i] && (i == TA_LISTING_ENUMERABLE || i == TA_LISTING_CONFIGURABLE || (!accessor && i == TA_LISTING_WRITABLE))) value[i] = falsy;
    bool enumerable = value[TA_LISTING_ENUMERABLE].bits != falsy.bits, configurable = value[TA_LISTING_CONFIGURABLE].bits != falsy.bits;
    bool writable = value[TA_LISTING_WRITABLE].bits != falsy.bits;
    const ta_object *proxy = ta_listing_proxy(state, driver);
    ta_listing_target about = {0};
    if (!ta_listing_target_of(state, (ta_property_query){proxy->value.proxy.target, locals[TA_LISTING_KEY]}, &about)) return false;
    ta_binary64 current = about.descriptor;
    bool compatible = about.extensible, absent = ta_tag_kind(current.bits) == TA_VOID;
    if (!absent) { /* IsCompatiblePropertyDescriptor. */
        compatible = true;
        if (!ta_listing_flag(state, current, TA_FIELD_CONFIGURABLE)) {
            bool held = ta_listing_has_field(state, current, TA_FIELD_GET);
            if (configurable || enumerable != ta_listing_flag(state, current, TA_FIELD_ENUMERABLE) || accessor != held) compatible = false;
            else if (held)
                compatible = ta_listing_same(state, value[TA_LISTING_GET], ta_listing_field_of(state, current, TA_FIELD_GET)) &&
                    ta_listing_same(state, value[TA_LISTING_SET], ta_listing_field_of(state, current, TA_FIELD_SET));
            else if (!ta_listing_flag(state, current, TA_FIELD_WRITABLE))
                compatible = !writable && ta_listing_same(state, value[TA_LISTING_VALUE], ta_listing_field_of(state, current, TA_FIELD_VALUE));
        }
    }
    if (!compatible)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's getOwnPropertyDescriptor trap reported a property incompatible with its target's");
    if (!configurable) {
        if (absent || ta_listing_flag(state, current, TA_FIELD_CONFIGURABLE))
            return ta_language_error(state, TA_ERROR_TYPEERROR,
                "A Proxy's getOwnPropertyDescriptor trap reported a non-configurable property its target does not hold as one");
        if (!accessor && !writable && ta_listing_flag(state, current, TA_FIELD_WRITABLE))
            return ta_language_error(state, TA_ERROR_TYPEERROR,
                "A Proxy's getOwnPropertyDescriptor trap reported a read-only property its target can write");
    }
    /* FromPropertyDescriptor. */
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *record = ta_new_record_at(state, ta_pop(state));
    static const unsigned data[] = {TA_LISTING_VALUE, TA_LISTING_WRITABLE, TA_LISTING_ENUMERABLE, TA_LISTING_CONFIGURABLE};
    static const unsigned access[] = {TA_LISTING_GET, TA_LISTING_SET, TA_LISTING_ENUMERABLE, TA_LISTING_CONFIGURABLE};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned field = accessor ? access[i] : data[i];
        ta_map_pair pair = {.key = ta_fixed_key(ta_listing_fields[field]), .value = value[field].bits};
        if (!ta_record_put(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_driver_return(state, driver, ta_record_ref(record));
}

/* A field's value read: kept (a Boolean field by ToBoolean; get and set callable or undefined). */
static bool ta_listing_field_keep(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_binary64 *locals = driver->locals;
    unsigned field = (unsigned)locals[TA_LISTING_INDEX].number;
    if (field == TA_LISTING_ENUMERABLE || field == TA_LISTING_CONFIGURABLE || field == TA_LISTING_WRITABLE) {
        bool truth;
        if (!ta_listing_truth(state, value, &truth)) return false;
        value = ta_pack_value(TA_BOOLEAN, truth);
    } else if ((field == TA_LISTING_GET || field == TA_LISTING_SET) && ta_tag_kind(value.bits) != TA_VOID && !ta_callable(value))
        return ta_language_error(state, TA_ERROR_TYPEERROR, field == TA_LISTING_GET ? "Getter must be a function" : "Setter must be a function");
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(locals[TA_LISTING_RESULT]));
    ta_array *fields = array ? ta_writable_array(state, array, ta_unpack_scalar(locals[TA_LISTING_RESULT])) : NULL;
    if (!fields || !fields->elements.dense || fields->elements.size < 2 * TA_LISTING_FIELDS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    fields->elements.values[2 * field] = ta_pack_value(TA_BOOLEAN, 1).bits;
    fields->elements.values[2 * field + 1] = value.bits;
    locals[TA_LISTING_INDEX].number = field + 1;
    return true;
}

/* ToPropertyDescriptor(answer) from the next field: HasProperty, then Get; a plain object's in C,
 * a getter's call a request, any other object's Reflect.has and Reflect.get requests. */
static bool ta_listing_fields_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, answer = locals[TA_LISTING_ANSWER];
    uint8_t kind = ta_tag_kind(answer.bits);
    bool plain = (kind == TA_RECORD || kind == TA_ARRAY) && !ta_proxy_object(state, answer);
    for (;;) {
        unsigned field = (unsigned)locals[TA_LISTING_INDEX].number;
        if (field >= TA_LISTING_FIELDS) return ta_listing_fields_done(state, driver);
        ta_binary64 name = ta_pack_value(TA_STRING, ta_listing_fields[field]);
        if (!plain) {
            const ta_binary64 arguments[2] = {answer, name};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_HAS),
                ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_FIELDS_HAS});
        }
        ta_key key = ta_fixed_key(ta_listing_fields[field]);
        uint64_t raw = ta_pack_value(TA_VOID, 0).bits;
        if (!ta_chain_lookup(state, (ta_key_query){answer, &key}, &raw)) {
            locals[TA_LISTING_INDEX].number = field + 1;
            continue;
        }
        ta_binary64 value = {.bits = raw};
        if (ta_tag_kind(raw) == TA_ACCESSOR) {
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_callable(pair.get))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, answer, NULL, 0, TA_LISTING_FIELDS_GOT});
            value = ta_pack_value(TA_VOID, 0);
        }
        if (!ta_listing_field_keep(state, driver, value)) return false;
    }
}

/* The trap's answer: undefined (checked against the target's property), or an object read as a
 * descriptor; anything else a TypeError. */
static bool ta_listing_fields_answer(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 answer)
{
    ta_binary64 *locals = driver->locals;
    uint8_t kind = ta_tag_kind(answer.bits);
    if (kind == TA_VOID) {
        ta_listing_target about = {0};
        if (!ta_listing_target_of(state, (ta_property_query){ta_listing_proxy(state, driver)->value.proxy.target, locals[TA_LISTING_KEY]}, &about))
            return false;
        if (ta_tag_kind(about.descriptor.bits) == TA_VOID) return ta_driver_return(state, driver, answer);
        if (!ta_listing_flag(state, about.descriptor, TA_FIELD_CONFIGURABLE))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's getOwnPropertyDescriptor trap must report a non-configurable property");
        if (!about.extensible)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's getOwnPropertyDescriptor trap must report a property of a non-extensible target");
        return ta_driver_return(state, driver, answer);
    }
    if (!ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's getOwnPropertyDescriptor trap must return an object or undefined");
    ta_binary64 empty[2 * TA_LISTING_FIELDS];
    for (unsigned i = 0; i < 2 * TA_LISTING_FIELDS; ++i) empty[i] = ta_pack_value(TA_VOID, 0);
    locals[TA_LISTING_ANSWER] = answer;
    if (!ta_array_from_arguments(state, (ta_native_arguments){empty, 2 * TA_LISTING_FIELDS}, false)) return false;
    locals[TA_LISTING_RESULT] = ta_pop_slot(state);
    locals[TA_LISTING_INDEX].number = 0;
    return ta_listing_fields_next(state, driver);
}

/* ---- The composed listings ---- */

/* DefinePropertyOrThrow(proxy, key, { configurable: false[, writable: false] }) for SetIntegrityLevel (7.3.15). */
static bool ta_listing_lock_property(ta_tinyscript_executor *state, ta_frame *driver, bool freeze_data)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 desc = ta_pack_value(TA_RECORD, ta_pop(state)), no = ta_pack_value(TA_BOOLEAN, 0);
    ta_record *record = ta_new_record_at(state, ta_unpack_scalar(desc));
    ta_map_pair conf = {.key = ta_fixed_key(TA_FIELD_CONFIGURABLE), .value = no.bits};
    if (!ta_record_put(record, &conf, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (freeze_data) {
        ta_map_pair writ = {.key = ta_fixed_key(TA_FIELD_WRITABLE), .value = no.bits};
        if (!ta_record_put(record, &writ, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    const ta_binary64 arguments[3] = {driver->locals[TA_LISTING_PROXY], driver->locals[TA_LISTING_KEY], desc};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_INTEGRITY_DEFINED});
}

static bool ta_listing_define_apply(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    uint32_t index = (uint32_t)locals[TA_LISTING_INDEX].number;
    uint32_t total = ta_listing_count(state, locals[TA_LISTING_RESULT]);
    if (index >= total) return ta_driver_return(state, driver, locals[TA_LISTING_LENGTH]);
    ta_binary64 key = ta_listing_at(state, locals[TA_LISTING_RESULT], index);
    ta_binary64 desc = ta_listing_at(state, locals[TA_LISTING_RESULT], index + 1);
    locals[TA_LISTING_INDEX].number = index + 2;
    const ta_binary64 arguments[3] = {locals[TA_LISTING_LENGTH], key, desc};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_DEFINE_APPLY});
}

static bool ta_listing_commit_step(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    const ta_array *log = ta_array_at(state, ta_unpack_scalar(locals[TA_LISTING_ANSWER]));
    if (!log || !log->descriptor_log || !log->elements.dense) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t row = (uint32_t)locals[TA_LISTING_INDEX].number;
    if (row >= log->length) {
        state->hot.value_count = driver->value_base;
        ta_pop_frame(state);
        return true;
    }
    enum { ROW_WIDTH = TA_DESC_COUNT + 2 };
    ta_binary64 target = {.bits = log->elements.values[0]};
    ta_binary64 key = {.bits = log->elements.values[row]};
    unsigned mask = (unsigned)((ta_binary64){.bits = log->elements.values[row + 1]}).number;
    ta_binary64 vals[TA_DESC_COUNT];
    for (unsigned i = 0; i < TA_DESC_COUNT; ++i) vals[i].bits = log->elements.values[row + 2 + i];
    locals[TA_LISTING_INDEX].number = row + ROW_WIDTH;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 desc = ta_pack_value(TA_RECORD, ta_pop(state));
    ta_record *record = ta_new_record_at(state, ta_unpack_scalar(desc));
    for (unsigned i = 0; i < TA_DESC_COUNT; ++i) {
        if (!(mask & (1u << i))) continue;
        ta_map_pair pair = {.key = ta_fixed_key(ta_listing_fields[i]), .value = vals[i].bits};
        if (!ta_record_put(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    const ta_binary64 arguments[3] = {target, key, desc};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_COMMIT_NEXT});
}

/* From the next key of every key: names and symbols filter them; keys, values, entries and
 * descriptors request each key's descriptor (string keys only, but for descriptors), and values and
 * entries an enumerable key's value; seal, freeze, isSealed, isFrozen and defineProperties process every key. */
static bool ta_listing_all_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    unsigned kind = ta_listing_mode_of(driver);
    for (;;) {
        uint32_t index = (uint32_t)locals[TA_LISTING_INDEX].number;
        if (index >= ta_listing_count(state, locals[TA_LISTING_ANSWER])) {
            if (kind == TA_LISTING_DEFINE_PROPS) {
                locals[TA_LISTING_INDEX].number = 0;
                return ta_listing_define_apply(state, driver);
            }
            return ta_driver_return(state, driver, locals[TA_LISTING_RESULT]);
        }
        ta_binary64 key = ta_listing_at(state, locals[TA_LISTING_ANSWER], index);
        bool string = ta_tag_kind(key.bits) == TA_STRING;
        locals[TA_LISTING_INDEX].number = index + 1;
        if (kind == TA_LISTING_NAMES || kind == TA_LISTING_SYMBOLS) {
            if (string == (kind == TA_LISTING_NAMES) && !ta_listing_append(state, locals[TA_LISTING_RESULT], key)) return false;
            continue;
        }
        if (!string && kind != TA_LISTING_DESCRIPTORS && kind < TA_LISTING_SEAL) continue;
        locals[TA_LISTING_KEY] = key;
        if (kind == TA_LISTING_SEAL) return ta_listing_lock_property(state, driver, false);
        const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], key};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
            ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_ALL_DESCRIPTOR});
    }
}

static bool ta_listing_all_get_trap(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 trap)
{
    const ta_object *proxy = ta_listing_proxy(state, driver);
    if (!proxy) return false;
    ta_binary64 target = proxy->value.proxy.target, handler = proxy->value.proxy.handler;
    uint8_t tk = ta_tag_kind(trap.bits);
    if (tk == TA_VOID || tk == TA_NULL) {
        const ta_binary64 arguments[3] = {target, driver->locals[TA_LISTING_KEY], driver->locals[TA_LISTING_PROXY]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_ALL_VALUE});
    }
    if (!ta_callable(trap)) return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's get trap must be a function");
    const ta_binary64 arguments[3] = {target, driver->locals[TA_LISTING_KEY], driver->locals[TA_LISTING_PROXY]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){trap, handler, arguments, 3, TA_LISTING_ALL_VALUE});
}

static bool ta_listing_all_descriptor(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 descriptor)
{
    ta_binary64 *locals = driver->locals, key = locals[TA_LISTING_KEY];
    unsigned kind = ta_listing_mode_of(driver);
    bool absent = ta_tag_kind(descriptor.bits) == TA_VOID;
    if (kind == TA_LISTING_FREEZE) {
        if (absent) return ta_listing_all_next(state, driver);
        bool accessor = ta_listing_has_field(state, descriptor, TA_FIELD_GET) || ta_listing_has_field(state, descriptor, TA_FIELD_SET);
        return ta_listing_lock_property(state, driver, !accessor);
    }
    if (kind == TA_LISTING_ISSEALED || kind == TA_LISTING_ISFROZEN) {
        if (absent) return ta_listing_all_next(state, driver);
        if (ta_listing_flag(state, descriptor, TA_FIELD_CONFIGURABLE))
            return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
        if (kind == TA_LISTING_ISFROZEN &&
            (ta_listing_has_field(state, descriptor, TA_FIELD_VALUE) || ta_listing_has_field(state, descriptor, TA_FIELD_WRITABLE)) &&
            ta_listing_flag(state, descriptor, TA_FIELD_WRITABLE))
            return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
        return ta_listing_all_next(state, driver);
    }
    if (kind == TA_LISTING_DESCRIPTORS) { /* CreateDataPropertyOrThrow(descriptors, key, descriptor). */
        if (!absent) {
            ta_key property;
            if (!ta_property_key(state, key, &property)) return false;
            const ta_record *record = ta_record_at(state, ta_unpack_scalar(locals[TA_LISTING_RESULT]));
            ta_record *writable = record ? ta_writable_record(state, record) : NULL;
            ta_map_pair pair = {.key = property, .value = descriptor.bits};
            pair.key.hidden = pair.key.read_only = pair.key.permanent = pair.key.host_owned = false;
            if (!writable || !ta_record_put(writable, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        return ta_listing_all_next(state, driver);
    }
    bool enumerable;
    if (absent) enumerable = false;
    else {
        ta_binary64 flag;
        if (ta_tag_kind(descriptor.bits) == TA_RECORD && !ta_proxy_object(state, descriptor)) flag = ta_listing_field_of(state, descriptor, TA_FIELD_ENUMERABLE);
        else return ta_runtime_error(state, TA_TINYSCRIPT_TRAP); /* Reflect.getOwnPropertyDescriptor makes a plain record. */
        if (!ta_listing_truth(state, flag, &enumerable)) return false;
    }
    if (!enumerable) return ta_listing_all_next(state, driver);
    if (kind == TA_LISTING_KEYS) return ta_listing_append(state, locals[TA_LISTING_RESULT], key) && ta_listing_all_next(state, driver);
    const ta_object *proxy = ta_proxy_object(state, locals[TA_LISTING_PROXY]);
    if (proxy && ta_proxy_object(state, proxy->value.proxy.handler)) {
        ta_binary64 trap;
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){proxy->value.proxy.handler,
            ta_pack_value(TA_STRING, TA_FIELD_GET), TA_LISTING_ALL_GET_TRAP, &trap});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        return ta_listing_all_get_trap(state, driver, trap);
    }
    const ta_binary64 arguments[3] = {locals[TA_LISTING_PROXY], key, locals[TA_LISTING_PROXY]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_ALL_VALUE});
}

static bool ta_listing_all_value(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_binary64 *locals = driver->locals;
    unsigned kind = ta_listing_mode_of(driver);
    if (kind == TA_LISTING_DEFINE_PROPS) {
        return ta_listing_append(state, locals[TA_LISTING_RESULT], locals[TA_LISTING_KEY]) &&
            ta_listing_append(state, locals[TA_LISTING_RESULT], value) && ta_listing_all_next(state, driver);
    }
    if (kind == TA_LISTING_ENTRIES) {
        if (!ta_iterator_pair(state, locals[TA_LISTING_KEY].bits, value.bits)) return false;
        value = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    return ta_listing_append(state, locals[TA_LISTING_RESULT], value) && ta_listing_all_next(state, driver);
}

/* A data descriptor record of value: {value} alone, or CreateDataProperty's, also writable, enumerable
 * and configurable. */
typedef struct { ta_binary64 value; bool full; } ta_listing_data;

static bool ta_listing_data_descriptor(ta_tinyscript_executor *state, ta_listing_data data, ta_binary64 *descriptor)
{
    static const int32_t flags[] = {TA_FIELD_WRITABLE, TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE};
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    *descriptor = ta_pack_value(TA_RECORD, ta_pop(state));
    ta_record *record = ta_new_record_at(state, ta_unpack_scalar(*descriptor));
    ta_map_pair pair = {.key = ta_fixed_key(TA_FIELD_VALUE), .value = data.value.bits};
    if (!ta_record_put(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned i = 0; data.full && i < sizeof flags / sizeof *flags; ++i) {
        pair = (ta_map_pair){.key = ta_fixed_key(flags[i]), .value = ta_pack_value(TA_BOOLEAN, 1).bits};
        if (!ta_record_put(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return true;
}

/* OrdinarySet's steps on the proxy receiver (10.1.9.2): the target's chain in C, which answers, or
 * meets a setter called with the proxy as this, or reaches the receiver, whose descriptor is a request. */
static bool ta_listing_receiver_set(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, result;
    ta_map_pair pair = {.value = locals[TA_LISTING_ANSWER].bits};
    if (!ta_property_key(state, locals[TA_LISTING_KEY], &pair.key) ||
        !ta_set_property_on(state, (ta_set_request){locals[TA_LISTING_RESULT], locals[TA_LISTING_PROXY], &pair}, &result)) return false;
    if (result.bits == ta_receiver_traps().bits) {
        const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
            ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_RECEIVER_DESC});
    }
    if (ta_callable(result))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){result, locals[TA_LISTING_PROXY], &locals[TA_LISTING_ANSWER], 1,
            TA_LISTING_RECEIVER_SETTER});
    return ta_driver_return(state, driver, result);
}

/* The receiver's own descriptor (steps 2.c to 2.e): an accessor or a read-only property is false; an
 * existing property is redefined with {value}, an absent one created; [[DefineOwnProperty]] answers. */
static bool ta_listing_receiver_define(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 existing)
{
    ta_binary64 *locals = driver->locals, descriptor;
    bool absent = ta_tag_kind(existing.bits) == TA_VOID;
    if (!absent && (ta_listing_has_field(state, existing, TA_FIELD_GET) || ta_listing_has_field(state, existing, TA_FIELD_SET) ||
            !ta_listing_flag(state, existing, TA_FIELD_WRITABLE)))
        return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
    if (!ta_listing_data_descriptor(state, (ta_listing_data){locals[TA_LISTING_ANSWER], absent}, &descriptor)) return false;
    const ta_binary64 arguments[3] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY], descriptor};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_RECEIVER_ANSWER});
}

/* A Reflect method (RESULT: its native) of a proxy whose handler is a proxy: the trap read from the
 * handler is a request, its get trap's; a missing trap forwards to the target, with the proxy as
 * Reflect.set's receiver. */
static bool ta_listing_forward(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0);
    const ta_object *proxy = ta_listing_proxy(state, driver);
    if (!proxy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 handler = proxy->value.proxy.handler;
    uint32_t method = (uint32_t)locals[TA_LISTING_RESULT].number;
    switch (input->step) {
        case TA_LISTING_START: {
            if (ta_tag_kind(handler.bits) == TA_NULL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform an operation on a proxy that has been revoked");
            ta_binary64 trap;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){handler,
                ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)method), TA_LISTING_FORWARD_TRAP, &trap});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_listing_forward(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_LISTING_FORWARD_TRAP, trap});
        }
        case TA_LISTING_FORWARD_TRAP: {
            uint8_t type = ta_tag_kind(input->value.bits);
            if (type != TA_VOID && type != TA_NULL)
                return ta_unsupported(state, "a trap of a Proxy whose handler is a Proxy (only a missing trap is built)");
            const ta_binary64 arguments[4] = {proxy->value.proxy.target, locals[TA_LISTING_KEY], locals[TA_LISTING_ANSWER], locals[TA_LISTING_PROXY]};
            uint32_t count = method == TA_NATIVE_STATIC_REFLECT_SET ? 4 : method == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY ? 3 : 1;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, method), undefined, arguments, count,
                TA_LISTING_FORWARD_DONE});
        }
        case TA_LISTING_FORWARD_DONE: return ta_driver_return(state, driver, input->value);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* OrdinaryHasInstance's answer: Function.prototype[@@hasInstance]'s boolean, or instanceof's raw truth. */
static bool ta_listing_instance_answer(ta_tinyscript_executor *state, ta_frame *driver, bool answer)
{
    bool boolean = driver->locals[TA_LISTING_INDEX].bits == ta_pack_value(TA_BOOLEAN, 1).bits;
    return ta_driver_return(state, driver, boolean ? ta_pack_value(TA_BOOLEAN, answer) : (ta_binary64){.number = answer});
}

/* OrdinaryHasInstance's walk (7.3.22 step 6) from object, the prototype in ANSWER: up the chain in C,
 * a proxy's [[GetPrototypeOf]] a request (its trap runs). */
static bool ta_listing_instance_walk(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 object)
{
    ta_binary64 prototype = driver->locals[TA_LISTING_ANSWER];
    if (!ta_object_type(ta_tag_kind(object.bits))) return ta_listing_instance_answer(state, driver, false);
    for (;;) {
        if (ta_proxy_object(state, object))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF),
                ta_pack_value(TA_VOID, 0), &object, 1, TA_LISTING_INSTANCEOF_GOT});
        object = ta_parent_ref(state, object);
        if (ta_tag_kind(object.bits) == TA_NULL || object.bits == prototype.bits)
            return ta_listing_instance_answer(state, driver, ta_tag_kind(object.bits) != TA_NULL);
    }
}

/* The end of [[SetPrototypeOf]]: Reflect's boolean, or Object's proxy, for which false is a TypeError. */
static bool ta_listing_reparent_answer(ta_tinyscript_executor *state, ta_frame *driver, bool answer)
{
    if (driver->locals[TA_LISTING_ANSWER].bits != ta_pack_value(TA_BOOLEAN, 1).bits)
        return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, answer));
    if (!answer) return ta_language_error(state, TA_ERROR_TYPEERROR, "'setPrototypeOf' on proxy: trap returned falsish");
    return ta_driver_return(state, driver, driver->locals[TA_LISTING_PROXY]);
}

/* A proxy's [[SetPrototypeOf]](V) (10.5.2), the prototype V in KEY: the trap read from the handler
 * and called, then the target's [[IsExtensible]] and [[GetPrototypeOf]], each a request, so an
 * accessor trap, a proxy handler or a proxy target runs its guest code in order. */
static bool ta_listing_reparent(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, value = input->value, prototype = locals[TA_LISTING_KEY];
    const ta_object *proxy = ta_listing_proxy(state, driver);
    if (!proxy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 target = proxy->value.proxy.target, handler = proxy->value.proxy.handler, undefined = ta_pack_value(TA_VOID, 0);
    const ta_binary64 arguments[2] = {target, prototype};
    switch (input->step) {
        case TA_LISTING_START: {
            if (ta_tag_kind(handler.bits) == TA_NULL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform an operation on a proxy that has been revoked");
            ta_binary64 trap;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){handler,
                ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF), TA_LISTING_REPARENT_TRAP, &trap});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_listing_reparent(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_LISTING_REPARENT_TRAP, trap});
        }
        case TA_LISTING_REPARENT_TRAP: {
            uint8_t type = ta_tag_kind(value.bits);
            if (type == TA_VOID || type == TA_NULL) /* No trap: the target's [[SetPrototypeOf]]. */
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF),
                    undefined, arguments, 2, TA_LISTING_REPARENT_DONE});
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's setPrototypeOf trap must be a function");
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, handler, arguments, 2, TA_LISTING_REPARENT_ANSWERED});
        }
        case TA_LISTING_REPARENT_ANSWERED: {
            bool answer;
            if (!ta_listing_truth(state, value, &answer)) return false;
            if (!answer) return ta_listing_reparent_answer(state, driver, false);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE),
                undefined, arguments, 1, TA_LISTING_REPARENT_EXTENSIBLE});
        }
        case TA_LISTING_REPARENT_EXTENSIBLE:
            if (value.bits == ta_pack_value(TA_BOOLEAN, 1).bits) return ta_listing_reparent_answer(state, driver, true);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF),
                undefined, arguments, 1, TA_LISTING_REPARENT_KEPT});
        case TA_LISTING_REPARENT_KEPT: /* A target that is not extensible keeps its prototype. */
            if (value.bits != prototype.bits)
                return ta_language_error(state, TA_ERROR_TYPEERROR,
                    "'setPrototypeOf' on proxy: trap returned truish for setting a new prototype on a target that is not extensible");
            return ta_listing_reparent_answer(state, driver, true);
        case TA_LISTING_REPARENT_DONE: return ta_listing_reparent_answer(state, driver, value.bits == ta_pack_value(TA_BOOLEAN, 1).bits);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static bool ta_listing_proto_step(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, value = input->value;
    unsigned kind = ta_listing_mode_of(driver);
    if (kind == TA_LISTING_REPARENT) return ta_listing_reparent(state, driver, input);
    if (kind == TA_LISTING_FORWARD) return ta_listing_forward(state, driver, input);
    switch (input->step) {
        case TA_LISTING_KEY_CONVERT:
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
                ta_pack_value(TA_VOID, 0), &locals[TA_LISTING_KEY], 1, TA_LISTING_KEY_CONVERTED});
        case TA_LISTING_KEY_CONVERTED:
            locals[TA_LISTING_KEY] = value;
            return ta_listing_proto_step(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_LISTING_START, value});
        case TA_LISTING_START:
            if (kind == TA_LISTING_SET_PROTO) {
                uint8_t pk = ta_tag_kind(locals[TA_LISTING_KEY].bits);
                if (!ta_object_type(pk) && pk != TA_NULL) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
                const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF),
                    ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_PROTO_BOOL});
            }
            if (kind == TA_LISTING_DEFINE_GETTER || kind == TA_LISTING_DEFINE_SETTER) {
                if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
                ta_binary64 desc = ta_pack_value(TA_RECORD, ta_pop(state)), yes = ta_pack_value(TA_BOOLEAN, 1);
                ta_record *record = ta_new_record_at(state, ta_unpack_scalar(desc));
                ta_map_pair fn = {.key = ta_fixed_key(kind == TA_LISTING_DEFINE_GETTER ? TA_FIELD_GET : TA_FIELD_SET), .value = locals[TA_LISTING_ANSWER].bits};
                ta_map_pair en = {.key = ta_fixed_key(TA_FIELD_ENUMERABLE), .value = yes.bits};
                ta_map_pair cf = {.key = ta_fixed_key(TA_FIELD_CONFIGURABLE), .value = yes.bits};
                if (!ta_record_put(record, &fn, ta_heap_arena(state)) || !ta_record_put(record, &en, ta_heap_arena(state)) ||
                    !ta_record_put(record, &cf, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                const ta_binary64 arguments[3] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY], desc};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY),
                    ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_PROTO_BOOL});
            }
            if (kind == TA_LISTING_RECEIVER_SET) return ta_listing_receiver_set(state, driver);
            if (kind == TA_LISTING_SET_IGNORING_PROTO) {
                const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
                    ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_SET_IGNORE_DESC});
            }
            if (kind == TA_LISTING_INSTANCEOF) {
                const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], ta_pack_value(TA_STRING, TA_FIELD_PROTOTYPE)};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
                    ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_INSTANCEOF_PROTO});
            }
            if (kind == TA_LISTING_ISPROTOTYPEOF) {
                const ta_binary64 arguments[1] = {locals[TA_LISTING_PROXY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF),
                    ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_ISPROTO_GOT});
            }
            {
                const ta_binary64 arguments[2] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
                    ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_LOOKUP_DESC});
            }
        case TA_LISTING_SET_IGNORE_DESC:
            if (ta_tag_kind(value.bits) == TA_VOID) {
                ta_binary64 desc;
                if (!ta_listing_data_descriptor(state, (ta_listing_data){locals[TA_LISTING_ANSWER], true}, &desc)) return false;
                const ta_binary64 arguments[3] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY], desc};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY),
                    ta_pack_value(TA_VOID, 0), arguments, 3, TA_LISTING_PROTO_BOOL});
            }
            {
                const ta_binary64 arguments[4] = {locals[TA_LISTING_PROXY], locals[TA_LISTING_KEY], locals[TA_LISTING_ANSWER], locals[TA_LISTING_PROXY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
                    ta_pack_value(TA_VOID, 0), arguments, 4, TA_LISTING_PROTO_BOOL});
            }
        case TA_LISTING_RECEIVER_DESC: return ta_listing_receiver_define(state, driver, value);
        case TA_LISTING_RECEIVER_ANSWER: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, value.bits == ta_pack_value(TA_BOOLEAN, 1).bits));
        case TA_LISTING_RECEIVER_SETTER: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
        case TA_LISTING_PROTO_BOOL:
            if (value.bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_language_error(state, TA_ERROR_TYPEERROR, kind == TA_LISTING_SET_PROTO ?
                    "Cannot set prototype of a Proxy" : "Cannot define accessor on a Proxy");
            return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
        case TA_LISTING_LOOKUP_DESC:
            if (ta_tag_kind(value.bits) != TA_VOID) {
                bool acc = ta_listing_has_field(state, value, TA_FIELD_GET) || ta_listing_has_field(state, value, TA_FIELD_SET);
                ta_binary64 found = acc ? ta_listing_field_of(state, value, kind == TA_LISTING_LOOKUP_GET ? TA_FIELD_GET : TA_FIELD_SET) : ta_pack_value(TA_VOID, 0);
                return ta_driver_return(state, driver, found);
            }
            {
                const ta_binary64 arguments[1] = {locals[TA_LISTING_PROXY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF),
                    ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_LOOKUP_PROTO});
            }
        case TA_LISTING_LOOKUP_PROTO:
            if (ta_tag_kind(value.bits) == TA_NULL) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
            locals[TA_LISTING_PROXY] = value;
            {
                const ta_binary64 arguments[2] = {value, locals[TA_LISTING_KEY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
                    ta_pack_value(TA_VOID, 0), arguments, 2, TA_LISTING_LOOKUP_DESC});
            }
        case TA_LISTING_INSTANCEOF_PROTO:
            if (!ta_object_type(ta_tag_kind(value.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor prototype must be an object");
            locals[TA_LISTING_INDEX] = locals[TA_LISTING_ANSWER]; /* Whether the answer is a boolean. */
            locals[TA_LISTING_ANSWER] = value;
            return ta_listing_instance_walk(state, driver, locals[TA_LISTING_KEY]);
        case TA_LISTING_INSTANCEOF_GOT:
            if (ta_tag_kind(value.bits) == TA_NULL || value.bits == locals[TA_LISTING_ANSWER].bits)
                return ta_listing_instance_answer(state, driver, ta_tag_kind(value.bits) != TA_NULL);
            return ta_listing_instance_walk(state, driver, value);
        case TA_LISTING_ISPROTO_GOT:
            if (ta_tag_kind(value.bits) == TA_NULL) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
            if (value.bits == locals[TA_LISTING_KEY].bits) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
            locals[TA_LISTING_PROXY] = value;
            {
                const ta_binary64 arguments[1] = {value};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF),
                    ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_ISPROTO_GOT});
            }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_listing_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 *locals = driver->locals, value = input->value;
    unsigned kind = ta_listing_mode_of(driver);
    if (kind == TA_LISTING_COMMIT) return ta_listing_commit_step(state, driver);
    if (kind >= TA_LISTING_SET_PROTO) return ta_listing_proto_step(state, driver, input);
    const ta_object *proxy = ta_listing_proxy(state, driver);
    if (!proxy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 target = proxy->value.proxy.target, handler = proxy->value.proxy.handler;
    switch (input->step) {
        case TA_LISTING_KEY_CONVERT: /* ToPropertyKey of an object key, as String(key) (a request), before [[GetOwnProperty]]. */
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
                ta_pack_value(TA_VOID, 0), &locals[TA_LISTING_KEY], 1, TA_LISTING_KEY_CONVERTED});
        case TA_LISTING_KEY_CONVERTED:
            locals[TA_LISTING_KEY] = value;
            return ta_listing_steps(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, TA_LISTING_START, value});
        case TA_LISTING_START: { /* The trap's read, or the composed listing's keys. */
            if (ta_tag_kind(handler.bits) == TA_NULL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform an operation on a proxy that has been revoked");
            if (kind >= TA_LISTING_SEAL && kind <= TA_LISTING_ISFROZEN) {
                uint32_t op = kind <= TA_LISTING_FREEZE ? TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS : TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE;
                const ta_binary64 arguments[1] = {locals[TA_LISTING_PROXY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, op),
                    ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_INTEGRITY_EXT});
            }
            if (kind != TA_LISTING_OWNKEYS && kind != TA_LISTING_DESCRIPTOR) {
                const ta_binary64 arguments[1] = {locals[TA_LISTING_PROXY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS),
                    ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_ALL_KEYS});
            }
            bool keys = kind == TA_LISTING_OWNKEYS;
            uint32_t name = keys ? TA_NATIVE_STATIC_REFLECT_OWNKEYS : TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR;
            uint32_t step = keys ? TA_LISTING_KEYS_TRAP : TA_LISTING_FIELDS_TRAP;
            ta_binary64 trap;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){handler, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)name),
                step, &trap});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_listing_steps(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, step, trap});
        }
        case TA_LISTING_KEYS_TRAP: case TA_LISTING_FIELDS_TRAP: {
            bool keys = input->step == TA_LISTING_KEYS_TRAP;
            uint8_t type = ta_tag_kind(value.bits);
            if (type == TA_VOID || type == TA_NULL) {
                if (ta_proxy_object(state, target)) { /* A proxy target lists by its own traps: a request of the same listing. */
                    const ta_binary64 arguments[2] = {target, locals[TA_LISTING_KEY]};
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, keys ?
                        TA_NATIVE_STATIC_REFLECT_OWNKEYS : TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR),
                        ta_pack_value(TA_VOID, 0), arguments, keys ? 1 : 2, TA_LISTING_FORWARDED});
                }
                if (keys) {
                    if (!ta_push_slot(state, target) || !ta_enumerate(state, TA_INTRINSIC_REFLECT_KEYS)) return false;
                    return ta_driver_return(state, driver, ta_pack_value(TA_ARRAY, ta_pop(state)));
                }
                if (!ta_descriptors(state, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR, (ta_property_query){target, locals[TA_LISTING_KEY]}))
                    return false;
                return ta_driver_return(state, driver, ta_pop_slot(state));
            }
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, keys ?
                "A Proxy's ownKeys trap must be a function" : "A Proxy's getOwnPropertyDescriptor trap must be a function");
            const ta_binary64 arguments[2] = {target, locals[TA_LISTING_KEY]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, handler, arguments, keys ? 1 : 2,
                keys ? TA_LISTING_KEYS_ANSWER : TA_LISTING_FIELDS_ANSWER});
        }
        case TA_LISTING_KEYS_ANSWER: {
            if (!ta_object_type(ta_tag_kind(value.bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap must return an object");
            locals[TA_LISTING_ANSWER] = value;
            ta_binary64 keys;
            if (!ta_listing_new_array(state, &keys)) return false;
            locals[TA_LISTING_RESULT] = keys;
            ta_binary64 length;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){value, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                TA_LISTING_KEYS_LENGTH, &length});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_listing_keys_length(state, driver, length);
        }
        case TA_LISTING_KEYS_LENGTH: case TA_LISTING_KEYS_NUMBER: return ta_listing_keys_length(state, driver, value);
        case TA_LISTING_KEYS_ELEMENT: { /* The element read as a request: checked, kept, then the next. */
            uint8_t type = ta_tag_kind(value.bits);
            if (type != TA_STRING && type != TA_SYMBOL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap must return only strings and symbols");
            if (ta_listing_find(state, locals[TA_LISTING_RESULT], value) >= 0)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "A Proxy's ownKeys trap returned a key twice");
            if (!ta_listing_append(state, locals[TA_LISTING_RESULT], value)) return false;
            locals[TA_LISTING_INDEX].number += 1;
            return ta_listing_keys_next(state, driver);
        }
        case TA_LISTING_FIELDS_ANSWER: return ta_listing_fields_answer(state, driver, value);
        case TA_LISTING_FORWARDED: return ta_driver_return(state, driver, value);
        case TA_LISTING_FIELDS_HAS: {
            bool present;
            if (!ta_listing_truth(state, value, &present)) return false;
            if (!present) {
                locals[TA_LISTING_INDEX].number += 1;
                return ta_listing_fields_next(state, driver);
            }
            ta_binary64 field;
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_LISTING_ANSWER],
                ta_pack_value(TA_STRING, ta_listing_fields[(unsigned)locals[TA_LISTING_INDEX].number]), TA_LISTING_FIELDS_GOT, &field});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_listing_field_keep(state, driver, field) && ta_listing_fields_next(state, driver);
        }
        case TA_LISTING_FIELDS_GOT: return ta_listing_field_keep(state, driver, value) && ta_listing_fields_next(state, driver);
        case TA_LISTING_INTEGRITY_EXT: {
            bool flag = value.bits == ta_pack_value(TA_BOOLEAN, 1).bits;
            if (kind <= TA_LISTING_FREEZE) {
                if (!flag) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot prevent extensions on a Proxy");
            } else if (flag) {
                return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
            }
            const ta_binary64 arguments[1] = {locals[TA_LISTING_PROXY]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS),
                ta_pack_value(TA_VOID, 0), arguments, 1, TA_LISTING_ALL_KEYS});
        }
        case TA_LISTING_INTEGRITY_DEFINED:
            if (value.bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot define property on a Proxy");
            return ta_listing_all_next(state, driver);
        case TA_LISTING_ALL_KEYS: {
            locals[TA_LISTING_ANSWER] = value;
            ta_binary64 result;
            if (kind == TA_LISTING_SEAL || kind == TA_LISTING_FREEZE) {
                result = locals[TA_LISTING_PROXY];
            } else if (kind == TA_LISTING_ISSEALED || kind == TA_LISTING_ISFROZEN) {
                result = ta_pack_value(TA_BOOLEAN, 1);
            } else if (kind == TA_LISTING_DESCRIPTORS) {
                if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
                result = ta_pack_value(TA_RECORD, ta_pop(state));
            } else if (!ta_listing_new_array(state, &result)) return false;
            locals[TA_LISTING_RESULT] = result;
            locals[TA_LISTING_INDEX].number = 0;
            return ta_listing_all_next(state, driver);
        }
        case TA_LISTING_ALL_DESCRIPTOR: return ta_listing_all_descriptor(state, driver, value);
        case TA_LISTING_ALL_GET_TRAP: return ta_listing_all_get_trap(state, driver, value);
        case TA_LISTING_ALL_VALUE: return ta_listing_all_value(state, driver, value);
        case TA_LISTING_DEFINE_APPLY: return ta_listing_define_apply(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_listing_commit_start(ta_tinyscript_executor *state, ta_binary64 log, uint32_t row)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_LISTING_PROXY - 1] = undefined, [TA_LISTING_KEY - 1] = undefined, [TA_LISTING_KIND - 1] = {.number = TA_LISTING_COMMIT},
        [TA_LISTING_ANSWER - 1] = log, [TA_LISTING_INDEX - 1] = {.number = row}, [TA_LISTING_RESULT - 1] = undefined,
        [TA_LISTING_LENGTH - 1] = {.number = 0},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_LISTING, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = false})) return false;
    ta_driver_continue(ta_frame_top(state), TA_LISTING_COMMIT_NEXT);
    return true;
}

bool ta_listing_start(ta_tinyscript_executor *state, const ta_listing_request *request, bool *started)
{
    *started = false;
    bool any_object = request->kind >= TA_LISTING_LOOKUP_GET;
    if (!any_object && !ta_proxy_object(state, request->proxy)) return true;
    ta_binary64 key = request->key;
    uint8_t kind = ta_tag_kind(key.bits);
    bool key_mode = request->kind == TA_LISTING_DESCRIPTOR || request->kind == TA_LISTING_RECEIVER_SET ||
        (request->kind >= TA_LISTING_DEFINE_GETTER && request->kind <= TA_LISTING_LOOKUP_SET);
    bool convert = key_mode && ta_object_type(kind); /* ToPropertyKey of an object: a step. */
    if (key_mode && !convert && kind != TA_STRING && kind != TA_SYMBOL) { /* ToPropertyKey of a primitive. */
        if (!ta_value_string(state, key)) return false;
        key = ta_pack_value(TA_STRING, ta_pop(state));
    }
    state->hot.value_count = request->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_LISTING_PROXY - 1] = request->proxy, [TA_LISTING_KEY - 1] = key, [TA_LISTING_KIND - 1] = {.number = request->kind},
        [TA_LISTING_ANSWER - 1] = request->kind == TA_LISTING_DEFINE_GETTER || request->kind == TA_LISTING_DEFINE_SETTER ||
            request->kind == TA_LISTING_SET_IGNORING_PROTO || request->kind == TA_LISTING_RECEIVER_SET ||
            request->kind == TA_LISTING_REPARENT || request->kind == TA_LISTING_INSTANCEOF || request->kind == TA_LISTING_FORWARD ?
            request->value : undefined,
        [TA_LISTING_INDEX - 1] = {.number = 0},
        [TA_LISTING_RESULT - 1] = request->kind == TA_LISTING_RECEIVER_SET || request->kind == TA_LISTING_FORWARD ? request->target : undefined,
        [TA_LISTING_LENGTH - 1] = request->kind == TA_LISTING_DEFINE_PROPS ? request->key : (ta_binary64){.number = 0},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_LISTING, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), convert ? TA_LISTING_KEY_CONVERT : TA_LISTING_START);
    *started = true;
    return true;
}
