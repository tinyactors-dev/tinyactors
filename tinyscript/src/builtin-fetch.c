/* Web-platform built-ins of the Fetch standard: Headers (5.2), as values. A Headers is a boxed record
 * of brand TA_BRAND_HEADERS whose primitive is its header list, a guest array of strings: each name in
 * lower case followed by its value. Names compare in lower case and iteration lowercases them, so the
 * original case is never observable. */
#include "builtin.h"

/* A header name's characters: a token (RFC 9110 5.6.2). */
static bool ta_token_unit(uint16_t unit)
{
    if ((unit >= '0' && unit <= '9') || (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z')) return true;
    static const char others[] = "!#$%&'*+-.^_`|~";
    for (size_t i = 0; i < sizeof others - 1; ++i)
        if (unit == (uint8_t)others[i]) return true;
    return false;
}

/* HTTP whitespace (Fetch 2.2): tab, line feed, carriage return and space. */
static bool ta_http_whitespace(uint16_t unit)
{
    return unit == '\t' || unit == '\n' || unit == '\r' || unit == ' ';
}

static uint16_t ta_fetch_unit(ta_bytes units, size_t index)
{
    return (uint16_t)(units.data[2 * index] | units.data[2 * index + 1] << 8);
}

/* A string of units count units of from at start, lowercased when lower, pushed. */
typedef struct { ta_bytes from; size_t start, count; bool lower; } ta_unit_slice;

static bool ta_push_slice(ta_tinyscript_executor *state, ta_unit_slice slice)
{
    ta_buffer *storage = ta_new_units(state, slice.count);
    if (!storage) return false;
    for (size_t i = 0; i < slice.count; ++i) {
        uint16_t unit = ta_fetch_unit(slice.from, slice.start + i);
        if (slice.lower && unit >= 'A' && unit <= 'Z') unit = (uint16_t)(unit + 32);
        storage->data[2 * i] = (uint8_t)unit;
        storage->data[2 * i + 1] = (uint8_t)(unit >> 8);
    }
    return ta_finish_units(state, storage);
}

/* A header name (ByteString), validated and lowercased, pushed. */
static bool ta_header_name(ta_tinyscript_executor *state, ta_binary64 argument)
{
    ta_bytes units;
    if (!ta_argument_units(state, argument, &units)) return false;
    size_t count = units.length / 2;
    bool valid = count != 0;
    for (size_t i = 0; valid && i < count; ++i) valid = ta_token_unit(ta_fetch_unit(units, i));
    if (!valid) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid header name");
    return ta_push_slice(state, (ta_unit_slice){units, 0, count, true});
}

/* A header value (ByteString), normalized (leading and trailing HTTP whitespace removed) and
 * validated (no NUL, CR or LF), pushed. */
static bool ta_header_value(ta_tinyscript_executor *state, ta_binary64 argument)
{
    ta_bytes units;
    if (!ta_argument_units(state, argument, &units)) return false;
    size_t start = 0, end = units.length / 2;
    for (size_t i = 0; i < end; ++i)
        if (ta_fetch_unit(units, i) > 0xFF) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert argument to a ByteString");
    while (start < end && ta_http_whitespace(ta_fetch_unit(units, start))) ++start;
    while (end > start && ta_http_whitespace(ta_fetch_unit(units, end - 1))) --end;
    for (size_t i = start; i < end; ++i) {
        uint16_t unit = ta_fetch_unit(units, i);
        if (unit == 0 || unit == '\n' || unit == '\r') return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid header value");
    }
    return ta_push_slice(state, (ta_unit_slice){units, start, end - start, false});
}

/* The record of a Headers, or NULL. */
static const ta_boxed_record *ta_headers_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_HEADERS ? (const ta_boxed_record *)object->value.ordinary.record : NULL;
}

/* A header list read into C: its strings, two per header, in arena memory. */
typedef struct { ta_binary64 *strings; uint32_t count, capacity; } ta_header_list;

static bool ta_header_list_of(ta_tinyscript_executor *state, ta_binary64 headers, ta_header_list *list)
{
    const ta_boxed_record *box = ta_headers_at(state, headers);
    const ta_array *array = box ? ta_array_at(state, ta_unpack_scalar(box->primitive)) : NULL;
    if (!array || (uint32_t)array->length % 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t count = (uint32_t)array->length;
    *list = (ta_header_list){ta_allocate(ta_heap_arena(state), (size_t)(count + 2) * sizeof(ta_binary64), _Alignof(ta_binary64)), count, count + 2};
    if (!list->strings) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < count; ++i) list->strings[i].bits = ta_array_element(state, array, i);
    return true;
}

/* The list made the Headers' list again. */
static bool ta_header_list_store(ta_tinyscript_executor *state, ta_binary64 headers, const ta_header_list *list)
{
    if (!ta_array_from_arguments(state, (ta_native_arguments){list->strings, list->count}, false)) return false;
    ta_binary64 array = ta_pop_slot(state);
    const ta_boxed_record *box = ta_headers_at(state, headers);
    ta_boxed_record *writable = box ? (ta_boxed_record *)ta_writable_record(state, &box->ordinary) : NULL;
    if (!writable) return box ? false : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    writable->primitive = array;
    return true;
}

/* A header, its name and its value, appended to the list. */
static bool ta_header_list_add(ta_tinyscript_executor *state, ta_header_list *list, const ta_binary64 *header)
{
    if (list->count + 2 > list->capacity) {
        uint32_t capacity = list->capacity * 2 + 4;
        ta_binary64 *strings = ta_allocate(ta_heap_arena(state), (size_t)capacity * sizeof(ta_binary64), _Alignof(ta_binary64));
        if (!strings) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        for (uint32_t i = 0; i < list->count; ++i) strings[i] = list->strings[i];
        *list = (ta_header_list){strings, list->count, capacity};
    }
    list->strings[list->count++] = header[0];
    list->strings[list->count++] = header[1];
    return true;
}

/* Whether two strings have the same units. */
static bool ta_same_text(const ta_tinyscript_executor *state, ta_binary64 a, ta_binary64 b)
{
    if (a.bits == b.bits) return true;
    ta_string_view left, right;
    return ta_string_view_at(state, ta_unpack_scalar(a), &left) && ta_string_view_at(state, ta_unpack_scalar(b), &right) &&
        ta_equal(left.units, right.units);
}

/* A name and a value appended to the list, both validated first. */
static bool ta_header_append(ta_tinyscript_executor *state, ta_header_list *list, const ta_binary64 *pair)
{
    ta_binary64 header[2];
    if (!ta_header_name(state, pair[0])) return false;
    header[0] = ta_pop_slot(state);
    if (!ta_header_value(state, pair[1])) return false;
    header[1] = ta_pop_slot(state);
    return ta_header_list_add(state, list, header);
}

/* The pairs of an array of [name, value] arrays (sequence<sequence<ByteString>>). */
static bool ta_headers_from_array(ta_tinyscript_executor *state, ta_binary64 init, ta_header_list *list)
{
    for (uint32_t i = 0;; ++i) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(init));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= array->length) return true;
        ta_binary64 item = {.bits = ta_array_element(state, array, i)};
        if (ta_tag_kind(item.bits) != TA_ARRAY) {
            if (ta_object_type(ta_tag_kind(item.bits))) return ta_unsupported(state, "a Headers pair that is an iterable other than an array");
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Each header pair must be an iterable [name, value] tuple");
        }
        const ta_array *pair_array = ta_array_at(state, ta_unpack_scalar(item));
        if (!pair_array || pair_array->length != 2)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Each header pair must be an iterable [name, value] tuple");
        ta_binary64 pair[] = {{.bits = ta_array_element(state, pair_array, 0)}, {.bits = ta_array_element(state, pair_array, 1)}};
        if (!ta_header_append(state, list, pair)) return false;
    }
}

/* The pairs of a record<ByteString, ByteString>: its own enumerable string keys, in order; an
 * accessor is refused, since a native calls no guest code. */
static bool ta_headers_from_record(ta_tinyscript_executor *state, ta_binary64 init, ta_header_list *list)
{
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, init, &own) || !ta_order_properties(state, (ta_own_listing){&own, TA_INTRINSIC_REFLECT_KEYS}, &order))
        return ta_unsupported(state, "a Headers made from this kind of object");
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair slot;
        if (!ta_own_slot_value(state, (ta_own_position){&own, ta_ordered_slot(&own, &order, i)}, &slot)) return false;
        unsigned group = ta_own_group(&slot.key, TA_INTRINSIC_REFLECT_KEYS);
        if (slot.key.hidden || (group != TA_INDEX_KEY && group != TA_TEXT_KEY)) continue;
        ta_accessor_descriptor accessor;
        if (ta_accessor_pair(state, slot.value, &accessor))
            return ta_unsupported(state, "a Headers made from a record with an accessor");
        ta_binary64 pair[] = {ta_pack_value(slot.key.type, slot.key.value), {.bits = slot.value}};
        if (!ta_header_append(state, list, pair)) return false;
    }
    return true;
}

/* new Headers(init) (Fetch 5.2): from another Headers, an array of [name, value] arrays, or a
 * record; an init that is another iterable is refused by name. */
bool ta_headers_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 init = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_header_list list = {0};
    uint8_t kind = ta_tag_kind(init.bits);
    ta_key iterator = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    uint64_t method = ta_tag_prefix(TA_VOID);
    if (kind == TA_RECORD) ta_chain_lookup(state, (ta_key_query){init, &iterator}, &method);
    if (kind == TA_VOID) {
    } else if (ta_headers_at(state, init)) {
        if (!ta_header_list_of(state, init, &list)) return false;
    } else if (kind == TA_ARRAY) {
        if (!ta_headers_from_array(state, init, &list)) return false;
    } else if (kind == TA_RECORD && ta_tag_kind(method) == TA_VOID) {
        if (!ta_headers_from_record(state, init, &list)) return false;
    } else if (ta_object_type(kind)) {
        return ta_unsupported(state, "a Headers made from an iterable other than an array or a Headers");
    } else {
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The Headers init is neither a sequence nor a record");
    }
    /* The prototype is read after init, as WebIDL does: a getter on new.target's prototype runs no
     * guest code here, so the order is not observable. */
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    if (ta_tag_kind(prototype.bits) != TA_RECORD &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_HEADERS), &prototype)) return false;
    if (!ta_push_slot(state, prototype) || !ta_array_from_arguments(state, (ta_native_arguments){list.strings, list.count}, false)) return false;
    ta_binary64 strings = ta_pop_slot(state);
    prototype = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), strings)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_HEADERS;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* get(name): the values of the name joined by ", ", or null. */
static bool ta_headers_get(ta_tinyscript_executor *state, const ta_header_list *list, ta_binary64 name)
{
    size_t units = 0;
    uint32_t found = 0;
    for (uint32_t i = 0; i < list->count; i += 2) {
        ta_string_view view;
        if (!ta_same_text(state, list->strings[i], name)) continue;
        if (!ta_string_view_at(state, ta_unpack_scalar(list->strings[i + 1]), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        units += (found++ ? 2 : 0) + view.units.length / 2;
    }
    if (!found) return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    ta_buffer *storage = ta_new_units(state, units);
    if (!storage) return false;
    size_t at = 0;
    found = 0;
    for (uint32_t i = 0; i < list->count; i += 2) {
        ta_string_view view;
        if (!ta_same_text(state, list->strings[i], name) || !ta_string_view_at(state, ta_unpack_scalar(list->strings[i + 1]), &view)) continue;
        if (found++) {
            static const uint8_t separator[] = {',', 0, ' ', 0};
            ta_copy(storage->data + at, separator, sizeof separator);
            at += sizeof separator;
        }
        ta_copy(storage->data + at, view.units.data, view.units.length);
        at += view.units.length;
    }
    return ta_finish_units(state, storage);
}

/* Whether a's units sort before b's (code-unit order; header names are lower-case ASCII). */
static bool ta_text_before(const ta_tinyscript_executor *state, ta_binary64 a, ta_binary64 b)
{
    ta_string_view left, right;
    if (!ta_string_view_at(state, ta_unpack_scalar(a), &left) || !ta_string_view_at(state, ta_unpack_scalar(b), &right)) return false;
    size_t length = left.units.length < right.units.length ? left.units.length : right.units.length;
    for (size_t i = 0; i < length / 2; ++i) {
        uint16_t x = ta_fetch_unit(left.units, i), y = ta_fetch_unit(right.units, i);
        if (x != y) return x < y;
    }
    return left.units.length < right.units.length;
}

/* The pair at entry->index of the Headers' "sort and combine" (Fetch 5.2): the names in order, each
 * once with its values joined by ", ", but for set-cookie, whose values are a pair each. Read from
 * the list as it is now, as WebIDL's pair iterator does at each step. */
static bool ta_headers_pair(ta_tinyscript_executor *state, ta_binary64 headers, ta_params_pair *entry)
{
    ta_header_list list;
    if (!ta_header_list_of(state, headers, &list)) return false;
    uint32_t count = list.count / 2, *order = ta_allocate(ta_heap_arena(state), (size_t)(count + 1) * sizeof *order, _Alignof(uint32_t));
    if (!order) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < count; ++i) { /* Stable insertion sort by name. */
        uint32_t j = i;
        for (; j > 0 && ta_text_before(state, list.strings[2 * i], list.strings[2 * order[j - 1]]); --j) order[j] = order[j - 1];
        order[j] = i;
    }
    if (!ta_ascii_value(state, ta_text("set-cookie"))) return false;
    ta_binary64 cookie = ta_pop_slot(state);
    entry->present = false;
    for (uint32_t i = 0, pair = 0; i < count; ++pair) {
        ta_binary64 name = list.strings[2 * order[i]];
        bool each = ta_same_text(state, name, cookie);
        if (pair == entry->index) {
            entry->present = true;
            entry->name = name;
            if (each) {
                entry->value = list.strings[2 * order[i] + 1];
                return true;
            }
            if (!ta_headers_get(state, &list, name)) return false;
            entry->value = ta_pop_slot(state);
            return true;
        }
        if (each) ++i;
        else
            while (i < count && ta_same_text(state, list.strings[2 * order[i]], name)) ++i;
    }
    return true;
}

/* A pair iterator (WebIDL 3.7.10.1) is a boxed record of brand TA_BRAND_PAIRS_ITERATOR whose
 * primitive is an array of its target (a Headers or a URLSearchParams), its kind (TA_ITER_KEYS,
 * VALUES or ENTRIES) and its index; its prototype is the target's iterator prototype, made once. */
enum { TA_PAIRS_TARGET, TA_PAIRS_KIND, TA_PAIRS_INDEX, TA_PAIRS_WIDTH };

/* %HeadersIteratorPrototype% or %URLSearchParamsIteratorPrototype%, over %IteratorPrototype%. */
static bool ta_pairs_prototype(ta_tinyscript_executor *state, bool headers, ta_binary64 *prototype)
{
    ta_key slot = ta_index_key(-(double)(headers ? TA_NATIVE_HEADERS_ITERATOR_PROTOTYPE : TA_NATIVE_URLSEARCHPARAMS_ITERATOR_PROTOTYPE));
    uint32_t next = headers ? TA_NATIVE_HEADERS_ITERATOR_NEXT : TA_NATIVE_URLSEARCHPARAMS_ITERATOR_NEXT;
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    if (!ta_ensure_iterator_species(state, 0) ||
        !ta_new_record(state, ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE)), NULL)) return false;
    double handle = ta_pop(state);
    ta_key name;
    if (!ta_ascii_value(state, ta_text("next")) || !ta_property_key(state, ta_pop_slot(state), &name)) return false;
    ta_map_pair method = {.key = name, .value = ta_pack_value(TA_NATIVE, next).bits};
    if (!ta_record_put(ta_new_record_at(state, handle), &method, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(headers ? "Headers Iterator" : "URLSearchParams Iterator")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    *prototype = ta_pack_value(TA_RECORD, handle);
    if (!(registry = ta_get_function_registry(state))) return false;
    return ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)) ||
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

bool ta_pairs_iterator(ta_tinyscript_executor *state, const ta_pairs_iteration *iteration)
{
    ta_binary64 prototype;
    if (!ta_pairs_prototype(state, ta_headers_at(state, iteration->target) != NULL, &prototype)) return false;
    ta_binary64 fields[TA_PAIRS_WIDTH] = {iteration->target, ta_pack_value(TA_NUMBER, iteration->kind), ta_pack_value(TA_NUMBER, 0)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_PAIRS_WIDTH}, false)) return false;
    ta_binary64 slots = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), slots)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_PAIRS_ITERATOR;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* %HeadersIteratorPrototype%.next and %URLSearchParamsIteratorPrototype%.next: the pair at the
 * index of the target's pairs as they are now, or done past their end. */
bool ta_pairs_next(ta_tinyscript_executor *state, const ta_web_call *call)
{
    bool headers = call->id == TA_NATIVE_HEADERS_ITERATOR_NEXT;
    const ta_object *object = ta_tag_kind(call->receiver.bits) == TA_RECORD ?
        ta_object_at(state, ta_unpack_scalar(call->receiver), TA_OBJECT_RECORD) : NULL;
    const ta_boxed_record *box = object && object->value.ordinary.brand == TA_BRAND_PAIRS_ITERATOR ?
        (const ta_boxed_record *)object->value.ordinary.record : NULL;
    double ref = box ? ta_unpack_scalar(box->primitive) : 0;
    const ta_array *slots = box ? ta_array_at(state, ref) : NULL;
    ta_binary64 target = {.bits = slots ? slots->elements.values[TA_PAIRS_TARGET] : 0};
    if (!slots || (ta_headers_at(state, target) != NULL) != headers)
        return ta_language_error(state, TA_ERROR_TYPEERROR, headers ? "Illegal invocation: not a Headers Iterator" :
            "Illegal invocation: not a URLSearchParams Iterator");
    unsigned kind = (unsigned)(ta_binary64){.bits = slots->elements.values[TA_PAIRS_KIND]}.number;
    ta_params_pair entry = {.index = (uint32_t)(ta_binary64){.bits = slots->elements.values[TA_PAIRS_INDEX]}.number};
    if (!(headers ? ta_headers_pair(state, target, &entry) : ta_params_entry(state, target, &entry))) return false;
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (entry.present) {
        ta_array *writable = ta_writable_array(state, ta_array_at(state, ref), ref);
        if (!writable) return false;
        writable->elements.values[TA_PAIRS_INDEX] = ta_pack_value(TA_NUMBER, entry.index + 1).bits;
        value = kind == TA_ITER_KEYS ? entry.name : entry.value;
        if (kind == TA_ITER_ENTRIES) {
            if (!ta_iterator_pair(state, entry.name.bits, entry.value.bits)) return false;
            value = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
    }
    return ta_iteration_result(state, value, !entry.present) && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* Headers.prototype's methods, and a call of Headers without new. */
bool ta_headers_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    uint32_t id = call->id;
    if (id == TA_NATIVE_GLOBAL_HEADERS) return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Headers requires 'new'");
    if (!ta_headers_at(state, call->receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a Headers");
    if (id == TA_NATIVE_PROTO_HEADERS_FOREACH) return ta_unsupported(state, "Headers.prototype.forEach");
    if (id == TA_NATIVE_PROTO_HEADERS_ENTRIES || id == TA_NATIVE_PROTO_HEADERS_KEYS || id == TA_NATIVE_PROTO_HEADERS_VALUES)
        return ta_pairs_iterator(state, &(ta_pairs_iteration){call->receiver, id == TA_NATIVE_PROTO_HEADERS_KEYS ? TA_ITER_KEYS :
            id == TA_NATIVE_PROTO_HEADERS_VALUES ? TA_ITER_VALUES : TA_ITER_ENTRIES});
    ta_header_list list;
    if (!ta_header_list_of(state, call->receiver, &list)) return false;
    if (id == TA_NATIVE_PROTO_HEADERS_GETSETCOOKIE) {
        if (!ta_ascii_value(state, ta_text("set-cookie"))) return false;
        ta_binary64 name = ta_pop_slot(state);
        uint32_t values = 0; /* The list is this call's copy: its values are gathered at its start. */
        for (uint32_t i = 0; i < list.count; i += 2)
            if (ta_same_text(state, list.strings[i], name)) list.strings[values++] = list.strings[i + 1];
        return ta_array_from_arguments(state, (ta_native_arguments){list.strings, values}, false);
    }
    bool pair = id == TA_NATIVE_PROTO_HEADERS_APPEND || id == TA_NATIVE_PROTO_HEADERS_SET;
    if (call->args.count < (pair ? 2u : 1u))
        return ta_language_error(state, TA_ERROR_TYPEERROR, pair ? "2 arguments required" : "1 argument required, but only 0 present.");
    if (id == TA_NATIVE_PROTO_HEADERS_APPEND)
        return ta_header_append(state, &list, call->args.values) && ta_header_list_store(state, call->receiver, &list) &&
            ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (!ta_header_name(state, call->args.values[0])) return false;
    ta_binary64 name = ta_pop_slot(state);
    if (id == TA_NATIVE_PROTO_HEADERS_GET) return ta_headers_get(state, &list, name);
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_PROTO_HEADERS_SET) {
        if (!ta_header_value(state, call->args.values[1])) return false;
        value = ta_pop_slot(state);
    }
    uint32_t kept = 0;
    bool found = false;
    for (uint32_t i = 0; i < list.count; i += 2) {
        if (!ta_same_text(state, list.strings[i], name)) {
            list.strings[kept++] = list.strings[i];
            list.strings[kept++] = list.strings[i + 1];
        } else if (id == TA_NATIVE_PROTO_HEADERS_SET && !found) {
            list.strings[kept++] = name;
            list.strings[kept++] = value;
            found = true;
        } else {
            found = true;
        }
    }
    if (id == TA_NATIVE_PROTO_HEADERS_HAS) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, found));
    list.count = kept;
    if (id == TA_NATIVE_PROTO_HEADERS_SET && !found && !ta_header_list_add(state, &list, (const ta_binary64[]){name, value})) return false;
    return ta_header_list_store(state, call->receiver, &list) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* Headers.prototype, over Object.prototype: the constructor, the methods in WebIDL's order
 * (enumerable and configurable), @@iterator as entries, and @@toStringTag; its handle pushed. */
bool ta_headers_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_HEADERS)}))
        return false;
    static const struct { const char *name; uint16_t method; } members[] = {
        {"append", TA_NATIVE_PROTO_HEADERS_APPEND}, {"delete", TA_NATIVE_PROTO_HEADERS_DELETE}, {"get", TA_NATIVE_PROTO_HEADERS_GET},
        {"getSetCookie", TA_NATIVE_PROTO_HEADERS_GETSETCOOKIE}, {"has", TA_NATIVE_PROTO_HEADERS_HAS}, {"set", TA_NATIVE_PROTO_HEADERS_SET},
        {"entries", TA_NATIVE_PROTO_HEADERS_ENTRIES}, {"forEach", TA_NATIVE_PROTO_HEADERS_FOREACH}, {"keys", TA_NATIVE_PROTO_HEADERS_KEYS},
        {"values", TA_NATIVE_PROTO_HEADERS_VALUES},
    };
    for (size_t index = 0; index < sizeof members / sizeof members[0]; ++index) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(members[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NATIVE, members[index].method).bits};
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key iterator = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = iterator, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_HEADERS_ENTRIES)})) return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("Headers")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}
