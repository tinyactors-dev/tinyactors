/* ECMA-402's Intl (d-intrinsic-families): the Intl namespace, which the intrinsic global holds only
 * when the program can reach it (TA_FAMILY_INTL), its constructors and their prototypes, made at
 * their first use in the session, and the operations they share: CanonicalizeLocaleList, options,
 * and the locale negotiation. Locale identifiers themselves are intl-locale.c's.
 *
 * An Intl object is a boxed record of brand TA_BRAND_INTL whose primitive is the array of its
 * internal slots, the first its kind (ta_intl_kind). Natives call no guest code: an option read
 * through a getter, and a locale whose ToString would run guest code, are refused. */
#include "intl-builtin.h"
#include "temporal.h"

/* An Intl.Locale's slots: its kind, then its identifier, canonical, as a String. */
enum { TA_INTL_LOCALE_SLOTS = TA_INTL_SLOT_LOCALE + 1 };

ta_intl_text ta_intl_new_text(ta_tinyscript_executor *state)
{
    return (ta_intl_text){.arena = ta_heap_arena(state)};
}

/* A String's text as ASCII into out: a unit past ASCII becomes 0x80, which no subtag grammar takes. */
bool ta_intl_ascii(ta_tinyscript_executor *state, ta_binary64 string, ta_intl_text *out)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (size_t i = 0; i + 1 < view.units.length; i += 2)
        ta_intl_put(out, view.units.data[i + 1] || view.units.data[i] >= 0x80 ? 0x80 : view.units.data[i]);
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The slots of an Intl object of the kind, or NULL. */
uint64_t *ta_intl_slots(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_kind kind)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_INTL) return NULL;
    ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array || array->sparse || !array->count) return NULL;
    uint64_t *slots = ta_array_slots(array);
    return ta_unpack_scalar((ta_binary64){.bits = slots[TA_INTL_SLOT_KIND]}) == (double)kind ? slots : NULL;
}

/* Replaces the top count values with an array of them. */
bool ta_intl_array_of(ta_tinyscript_executor *state, uint32_t count)
{
    uint32_t base = ta_stack_depth(state) - count;
    if (!ta_array_from_arguments(state, (ta_native_arguments){ta_stack_at(state, base), count}, false)) return false;
    ta_binary64 array = ta_pop_slot(state);
    ta_drop(state, count);
    return ta_push_slot(state, array);
}

/* A new Intl object over prototype, its slots the top count values, which it replaces. */
bool ta_intl_object(ta_tinyscript_executor *state, ta_binary64 prototype, uint32_t count)
{
    if (!ta_intl_array_of(state, count)) return false;
    ta_binary64 slots = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), slots)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_INTL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_intl_takes_locales(uint32_t id)
{
    static const uint32_t takers[] = {
        TA_NATIVE_INTL_NUMBERFORMAT, TA_NATIVE_INTL_PLURALRULES, TA_NATIVE_INTL_DATETIMEFORMAT, TA_NATIVE_INTL_COLLATOR,
        TA_NATIVE_INTL_LISTFORMAT, TA_NATIVE_INTL_RELATIVETIMEFORMAT, TA_NATIVE_INTL_DISPLAYNAMES, TA_NATIVE_INTL_DURATIONFORMAT,
        TA_NATIVE_INTL_SEGMENTER, TA_NATIVE_INTL_COLLATOR_SUPPORTEDLOCALESOF, TA_NATIVE_INTL_DATETIMEFORMAT_SUPPORTEDLOCALESOF,
        TA_NATIVE_INTL_DISPLAYNAMES_SUPPORTEDLOCALESOF, TA_NATIVE_INTL_DURATIONFORMAT_SUPPORTEDLOCALESOF,
        TA_NATIVE_INTL_LISTFORMAT_SUPPORTEDLOCALESOF, TA_NATIVE_INTL_NUMBERFORMAT_SUPPORTEDLOCALESOF,
        TA_NATIVE_INTL_PLURALRULES_SUPPORTEDLOCALESOF, TA_NATIVE_INTL_RELATIVETIMEFORMAT_SUPPORTEDLOCALESOF,
        TA_NATIVE_INTL_SEGMENTER_SUPPORTEDLOCALESOF, TA_NATIVE_INTL_GETCANONICALLOCALES,
    };
    for (size_t i = 0; i < sizeof takers / sizeof takers[0]; ++i)
        if (takers[i] == id) return true;
    return false;
}

bool ta_intl_takes_proxy(const ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    /* The methods that unwrap a format read a Proxy receiver's [[FallbackSymbol]] through its get trap. */
    static const uint32_t unwrappers[] = {
        TA_NATIVE_INTL_NUMBERFORMAT_FORMAT, TA_NATIVE_INTL_NUMBERFORMAT_RESOLVEDOPTIONS, TA_NATIVE_INTL_DATETIMEFORMAT_FORMAT,
        TA_NATIVE_INTL_DATETIMEFORMAT_RESOLVEDOPTIONS,
    };
    uint32_t id = (uint32_t)invocation->method.bits;
    bool taker = ta_intl_takes_locales(id), unwrapper = false;
    for (size_t i = 0; i < sizeof unwrappers / sizeof unwrappers[0]; ++i) unwrapper = unwrapper || unwrappers[i] == id;
    if (unwrapper) {
        for (uint32_t i = 0; i < invocation->args.count; ++i)
            if (ta_proxy_object(state, invocation->args.values[i])) return false;
        return true;
    }
    if (!taker || ta_proxy_object(state, invocation->receiver)) return false;
    for (uint32_t i = 0; i < invocation->args.count; ++i)
        if (i != 1 && ta_proxy_object(state, invocation->args.values[i])) return false;
    return true;
}

/* An option of a Proxy: its get trap's answer, which the replay journal keeps. */
static bool ta_intl_proxy_get(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
{
    static const char reason[] = "an Intl option read through a Proxy trap or a getter (a native calls no guest code)";
    ta_accessor_call call = {0};
    if (!ta_push_slot(state, option->options) || !ta_ascii_value(state, ta_text(option->name)) ||
        !ta_property_access_plan(state, (ta_property_access_request){TA_INTRINSIC_PROPERTY_READ, NULL}, &call)) return false;
    if (call.target.bits) {
        (void)ta_pop_slot(state); /* the plan's placeholder */
        if (call.trap) {
            /* The trap's arguments: the target, the key and the proxy whose handler has the trap. */
            ta_binary64 proxy = ta_pop_slot(state), key = ta_pop_slot(state);
            (void)ta_pop_slot(state);
            if ((call.trap & ~(unsigned)TA_TRAP_CHECKED) != TA_TRAP_GET || !ta_proxy_object(state, proxy)) return ta_unsupported(state, reason);
            return ta_replay_trap_get(state, &(ta_trap_read){proxy, key, reason}, value);
        }
        if (ta_tag_kind(call.target.bits) == TA_NATIVE || !ta_callable(call.target)) return ta_unsupported(state, reason);
        return ta_replay_invoke(state, &(ta_replay_invocation){call.target, call.receiver, reason}, value);
    }
    *value = ta_pop_slot(state);
    return true;
}

bool ta_intl_get(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
{
    ta_binary64 object = option->options;
    const char *name = option->name;
    *value = ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(object.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (ta_proxy_object(state, object)) return ta_intl_proxy_get(state, option, value);
    ta_key key;
    if (!ta_ascii_value(state, ta_text(name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_binary64 holder = object;
    /* A primitive made an object (CoerceOptionsToObject): its wrapper holds no option, its prototype may. */
    if (!ta_object_type(kind)) {
        if (!ta_get_primitive_prototype(state, kind)) return false;
        holder = ta_pack_value(TA_RECORD, ta_pop(state));
    } else if (!ta_function_properties(state, &holder)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (ta_tag_kind(holder.bits) == TA_RECORD || ta_tag_kind(holder.bits) == TA_ARRAY) ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR)
        return ta_replay_getter(state, &(ta_getter_read){raw, object, "an Intl option read through a getter (a native calls no guest code)"}, value);
    value->bits = raw;
    return true;
}

/* ToString of a value an option or a locale holds, as a String value. */
bool ta_intl_to_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string)
{
    if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    if (!ta_value_string(state, value)) return false;
    *string = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* A tag's canonical form into out: false with a RangeError when it is not a valid tag. */
static bool ta_intl_canonical_string(ta_tinyscript_executor *state, ta_binary64 string, ta_intl_text *out)
{
    ta_intl_text raw = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, string, &raw)) return false;
    ta_intl_tag_status status = ta_intl_canonical_tag(out, ta_intl_bytes(&raw));
    if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return status == TA_INTL_TAG_OK || ta_language_error(state, TA_ERROR_RANGEERROR, "Incorrect locale information provided");
}

static bool ta_intl_list_add(ta_tinyscript_executor *state, ta_intl_list *list, ta_bytes tag)
{
    for (uint32_t i = 0; i < list->count; ++i)
        if (ta_equal(list->tags[i], tag)) return true;
    ta_bytes *tags = ta_allocate(ta_heap_arena(state), (list->count + 1) * sizeof *tags, _Alignof(ta_bytes));
    if (!tags) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (list->count) ta_copy(tags, list->tags, list->count * sizeof *tags);
    tags[list->count++] = tag;
    list->tags = tags;
    return true;
}

/* An element of the list: an Intl.Locale's identifier, or a String's canonical form. */
static bool ta_intl_list_element(ta_tinyscript_executor *state, ta_binary64 element, ta_intl_list *list)
{
    uint8_t kind = ta_tag_kind(element.bits);
    if (kind != TA_STRING && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Locale list elements must be strings or objects");
    ta_intl_text tag = ta_intl_new_text(state);
    const uint64_t *slots = ta_intl_slots(state, element, TA_INTL_KIND_LOCALE);
    if (slots) {
        if (!ta_intl_ascii(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}, &tag)) return false;
    } else {
        ta_binary64 string;
        if (!ta_intl_to_string(state, element, &string) || !ta_intl_canonical_string(state, string, &tag)) return false;
    }
    return ta_intl_list_add(state, list, ta_intl_bytes(&tag));
}

/* CanonicalizeLocaleList (ECMA-402 9.2.1). */
bool ta_intl_locale_list(ta_tinyscript_executor *state, ta_binary64 locales, ta_intl_list *list)
{
    *list = (ta_intl_list){0};
    uint8_t kind = ta_tag_kind(locales.bits);
    if (kind == TA_VOID) return true;
    if (kind == TA_STRING || ta_intl_slots(state, locales, TA_INTL_KIND_LOCALE)) return ta_intl_list_element(state, locales, list);
    if (kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert null to an object");
    /* ToObject of a Number, Boolean, Symbol or BigInt: its wrapper, whose prototype's getters see it.
     * It stays on the value stack while they run. */
    bool wrapped = !ta_object_type(kind);
    if (wrapped) {
        if (!ta_get_primitive_prototype(state, kind) || !ta_new_boxed_record(state, ta_record_at(state, ta_pop(state)), locales)) return false;
        locales = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_push_slot(state, locales)) return false;
    }
    uint64_t length;
    if (!ta_array_like_length(state, locales, &length)) return false;
    for (uint64_t k = 0; k < length; ++k) {
        ta_list_item item = {.receiver = locales, .index = (double)k};
        if (!ta_list_read(state, &item)) return false;
        if (item.present && !ta_intl_list_element(state, item.value, list)) return false;
    }
    if (wrapped) ta_pop_slot(state);
    return true;
}

/* Pushes an array of a list's tags. */
static bool ta_intl_push_list(ta_tinyscript_executor *state, const ta_intl_list *list)
{
    for (uint32_t i = 0; i < list->count; ++i)
        if (!ta_ascii_value(state, list->tags[i])) return false;
    return ta_intl_array_of(state, list->count);
}

/* GetOption (ECMA-402 9.2.13) for a string option: undefined, or a String of one of its values. */
bool ta_intl_string_option(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
{
    if (!ta_intl_get(state, option, value)) return false;
    if (ta_tag_kind(value->bits) == TA_VOID) return true;
    if (!ta_intl_to_string(state, *value, value)) return false;
    if (!option->values) return true;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(*value), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (size_t i = 0; option->values[i]; ++i)
        if (ta_equals_ascii(view.units, ta_text(option->values[i]))) return true;
    return ta_language_error(state, TA_ERROR_RANGEERROR, "Value out of range for an Intl option");
}

/* The text of an option's String value, ASCII (a non-ASCII value fails every grammar here). */
bool ta_intl_option_text(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_text *out)
{
    if (!ta_intl_ascii(state, value, out)) return false;
    for (uint32_t i = 0; i < out->length; ++i) out->data[i] = ta_intl_lower(out->data[i]);
    return true;
}

bool ta_intl_choice_option(ta_tinyscript_executor *state, const ta_intl_choice *choice, unsigned *index)
{
    ta_binary64 value;
    *index = choice->fallback;
    if (!ta_intl_string_option(state, choice->option, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(value), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (unsigned i = 0; choice->option->values[i]; ++i)
        if (ta_equals_ascii(view.units, ta_text(choice->option->values[i]))) *index = i;
    return true;
}

bool ta_intl_integer_option(ta_tinyscript_executor *state, const ta_intl_number_option *option, int32_t *value)
{
    ta_binary64 raw;
    *value = option->fallback;
    if (!ta_intl_get(state, &(ta_intl_option){option->options, option->name, NULL}, &raw)) return false;
    if (ta_tag_kind(raw.bits) == TA_VOID) return true;
    double number;
    if (!ta_require_number(state, raw, &number)) return false;
    if (number != number || number < option->minimum || number > option->maximum)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Number option out of range for an Intl option");
    *value = (int32_t)number;
    if (*value > number) --*value; /* floor */
    return true;
}

bool ta_intl_options_object(ta_tinyscript_executor *state, ta_binary64 *options, bool coerce)
{
    uint8_t kind = ta_tag_kind(options->bits);
    if (kind == TA_VOID || ta_object_type(kind)) return true;
    if (coerce && kind != TA_NULL) return true; /* ToObject of a primitive: a wrapper, which holds no options. */
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Options must be an object");
}

bool ta_intl_prototype(ta_tinyscript_executor *state, const ta_intl_call *call, ta_binary64 *prototype)
{
    if (call->constructor) return ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, call->constructor), prototype);
    const ta_native_invocation *invocation = call->invocation;
    if (!ta_constructor_prototype(state, invocation->receiver, prototype)) return false;
    return ta_object_type(ta_tag_kind(prototype->bits)) || ta_constructor_prototype(state, invocation->method, prototype);
}

bool ta_intl_units_value(ta_tinyscript_executor *state, ta_bytes units)
{
    ta_buffer *storage = ta_new_units(state, units.length / 2);
    if (!storage) return false;
    if (units.length) ta_copy(storage->data, units.data, units.length);
    return ta_finish_units(state, storage);
}

bool ta_intl_put_top(ta_tinyscript_executor *state, double handle, const char *name)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_key key;
    return ta_ascii_value(state, ta_text(name)) && ta_property_key(state, ta_pop_slot(state), &key) &&
        ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits});
}

static const char *const ta_intl_span_names[TA_INTL_SPAN_TYPE_COUNT] = {
    "literal", "integer", "group", "decimal", "fraction", "minusSign", "plusSign", "percentSign", "currency", "nan", "infinity",
    "compact", "exponentSeparator", "exponentMinusSign", "exponentInteger", "unit", "approximatelySign", "era", "year", "month",
    "day", "weekday", "dayPeriod", "hour", "minute", "second", "fractionalSecond", "timeZoneName", "relatedYear", "yearName", "element",
};

bool ta_intl_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out)
{
    for (uint32_t i = 0; i < out->count; ++i) {
        const ta_intl_span *span = &out->spans[i];
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        if (!ta_ascii_value(state, ta_text(ta_intl_span_names[span->type])) || !ta_intl_put_top(state, handle, "type") ||
            !ta_intl_units_value(state, (ta_bytes){out->units.data + span->start, span->end - span->start}) ||
            !ta_intl_put_top(state, handle, "value") || !ta_push_slot(state, ta_pack_value(TA_RECORD, handle))) return false;
    }
    return ta_intl_array_of(state, out->count);
}

/* ---- Locale data: the built-in "en", and what the host gives for other locales ---- */

#include "intl-en.inc"

bool ta_intl_field_get(ta_tinyscript_executor *state, const ta_intl_field *field, uint64_t *value)
{
    *value = ta_tag_prefix(TA_VOID);
    ta_key key;
    if (!ta_ascii_value(state, field->name) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_record_lookup(state, (ta_record_key){ta_record_at(state, field->record), &key}, value);
    return true;
}

static bool ta_intl_field_set(ta_tinyscript_executor *state, const ta_intl_field *field, ta_binary64 value)
{
    ta_key key;
    if (!ta_ascii_value(state, field->name) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_record *record = ta_writable_record(state, ta_record_at(state, field->record));
    if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = value});
}

/* The session's locale data cache, made at its first use: each locale asked for, by its tag, and
 * the host's answer, a map or null; and under "" the call parked for the host's answer. */
static bool ta_intl_cache(ta_tinyscript_executor *state, double *cache)
{
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    ta_key slot = ta_index_key(-(double)TA_NATIVE_INTL_LOCALE_DATA);
    uint64_t bits;
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &bits)) {
        *cache = ta_unpack_scalar((ta_binary64){.bits = bits});
        return true;
    }
    if (!ta_new_record(state, NULL, NULL)) return false;
    *cache = ta_pop(state);
    if (!(registry = ta_get_function_registry(state))) return false;
    return ta_record_put(registry, &(ta_map_pair){.key = slot, .value = ta_pack_value(TA_RECORD, *cache).bits}, ta_heap_arena(state)) ||
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static void ta_intl_utf8_units(ta_intl_text *out, ta_bytes text)
{
    for (size_t i = 0; i < text.length;) {
        uint32_t c = text.data[i++];
        unsigned more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3fu >> more;
        for (; more && i < text.length; --more) c = c << 6 | (text.data[i++] & 0x3fu);
        if (c >= 0x10000) {
            ta_intl_put_unit(out, 0xd800 + ((c - 0x10000) >> 10));
            c = 0xdc00 + ((c - 0x10000) & 0x3ff);
        }
        ta_intl_put_unit(out, c);
    }
}

static int ta_intl_dotted_compare(const char *entry, const ta_intl_data_key *key)
{
    ta_bytes left = ta_text(entry);
    size_t section = key->section.length, total = section + 1 + key->key.length;
    for (size_t i = 0; i < total; ++i) {
        uint8_t right = i < section ? key->section.data[i] : i == section ? '.' : key->key.data[i - section - 1];
        if (i == left.length) return -1;
        if (left.data[i] != right) return left.data[i] < right ? -1 : 1;
    }
    return left.length > total ? 1 : 0;
}

bool ta_intl_data_text(ta_tinyscript_executor *state, const ta_intl_data_key *key, ta_bytes *units)
{
    *units = (ta_bytes){0};
    if (ta_tag_kind(key->data.bits) == TA_RECORD) {
        uint64_t section, value;
        if (!ta_intl_field_get(state, &(ta_intl_field){ta_unpack_scalar(key->data), key->section}, &section)) return false;
        if (ta_tag_kind(section) == TA_RECORD) {
            if (!ta_intl_field_get(state, &(ta_intl_field){ta_unpack_scalar((ta_binary64){.bits = section}), key->key}, &value)) return false;
            if (ta_tag_kind(value) == TA_STRING) {
                ta_string_view view;
                if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = value}), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                uint8_t *copy = ta_allocate(ta_heap_arena(state), view.units.length + 1, 1);
                if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (view.units.length) ta_copy(copy, view.units.data, view.units.length);
                *units = (ta_bytes){copy, view.units.length};
                return true;
            }
            if (key->whole) return true;
        }
    }
    size_t low = 0, high = sizeof ta_intl_en_data / sizeof ta_intl_en_data[0];
    while (low < high) {
        size_t middle = (low + high) / 2;
        int order = ta_intl_dotted_compare(ta_intl_en_data[middle].from, key);
        if (order == 0) {
            ta_intl_text text = ta_intl_new_text(state);
            ta_intl_utf8_units(&text, ta_text(ta_intl_en_data[middle].to));
            if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *units = ta_intl_bytes(&text);
            return true;
        }
        if (order < 0) low = middle + 1;
        else high = middle;
    }
    return true;
}

uint32_t ta_intl_currency_digits(ta_bytes code)
{
    for (size_t i = 0; i < sizeof ta_intl_currency_digits_table / sizeof ta_intl_currency_digits_table[0]; ++i)
        if (ta_equal(ta_text(ta_intl_currency_digits_table[i].from), code)) return (uint32_t)(ta_intl_currency_digits_table[i].to[0] - '0');
    return 2;
}

/* A tag without its extensions and private use: the part LookupMatcher looks up. */
static ta_bytes ta_intl_base_tag(ta_bytes tag)
{
    for (size_t i = 0; i + 2 < tag.length; ++i)
        if (tag.data[i] == '-' && tag.data[i + 2] == '-') return (ta_bytes){tag.data, i};
    if (tag.length >= 2 && tag.data[tag.length - 2] == '-') return (ta_bytes){tag.data, tag.length - 2};
    return tag;
}

/* Whether the built-in data covers a base tag: "en" and its sublocales. */
/* Whether a base tag is in the "en" family, which the built-in data covers by truncation; and
 * whether it is the built-in data's own (CLDR's en-US is en). */
static bool ta_intl_english(ta_bytes base)
{
    return base.length >= 2 && base.data[0] == 'e' && base.data[1] == 'n' && (base.length == 2 || base.data[2] == '-');
}

static bool ta_intl_builtin_locale(ta_bytes base) { return ta_equal(base, ta_text("en")) || ta_equal(base, ta_text("en-US")); }

/* Parks a call until the host answers for a tag: its method, receiver, whether it constructs, the
 * tag, whether it is a replay driver's retry, and its arguments, in an array under the cache's "". */
static bool ta_intl_park(ta_tinyscript_executor *state, const ta_intl_call *call, ta_bytes tag)
{
    double cache;
    const ta_native_invocation *invocation = call->original ? call->original : call->invocation;
    uint32_t count = invocation->args.count;
    if (!ta_intl_cache(state, &cache) || !ta_push_slot(state, invocation->method) || !ta_push_slot(state, invocation->receiver) ||
        !ta_push_slot(state, ta_pack_value(TA_BOOLEAN, call->construct && !call->original)) || !ta_ascii_value(state, tag) ||
        !ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_intl_replaying(state)))) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_push_slot(state, invocation->args.values[i])) return false;
    if (!ta_intl_array_of(state, 5 + count)) return false;
    return ta_intl_field_set(state, &(ta_intl_field){cache, ta_text("")}, ta_pop_slot(state));
}

bool ta_intl_host_data(ta_tinyscript_executor *state, const ta_intl_ask *ask, ta_binary64 *data)
{
    const ta_intl_call *call = ask->call;
    ta_bytes tag = ask->tag;
    double cache;
    if (!ta_intl_cache(state, &cache) || !ta_intl_field_get(state, &(ta_intl_field){cache, tag}, &data->bits)) return false;
    if (ta_tag_kind(data->bits) != TA_VOID) return true;
    if (!ta_intl_park(state, call, tag)) return false;
    if (!ta_intl_ask_host(state, tag)) return false;
    /* No host to ask: the locale has no data, for the rest of the session. */
    *data = ta_pack_value(TA_NULL, 0);
    return ta_intl_field_set(state, &(ta_intl_field){cache, ta_text("")}, ta_pack_value(TA_VOID, 0)) &&
        ta_intl_field_set(state, &(ta_intl_field){cache, tag}, *data);
}

/* What Temporal asks the host for: the tag's prefix ("tz:" a zone, "ca:" a calendar) and the name. */
typedef struct { const char *prefix; ta_bytes name; } ta_intl_lookup;
static bool ta_intl_lookup_rules(ta_tinyscript_executor *state, const ta_intl_lookup *lookup, ta_binary64 *rules)
{
    ta_intl_text tag = ta_intl_new_text(state);
    ta_intl_append(&tag, ta_text(lookup->prefix));
    ta_intl_append(&tag, lookup->name);
    if (tag.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    double cache;
    if (!ta_intl_cache(state, &cache) || !ta_intl_field_get(state, &(ta_intl_field){cache, ta_intl_bytes(&tag)}, &rules->bits)) return false;
    /* Under the replay driver a lookup is journaled even when the rules are cached, as they are once
     * the call is made again: it then reads its lookups, and what it journaled after them (Now's
     * clock), in the order it first made them. */
    if (ta_tag_kind(rules->bits) != TA_VOID && !ta_replay_journaling(state)) return true;
    /* Asked by calling the loader on the replay driver's frame, which parks for the host's answer. */
    if (!ta_ascii_value(state, ta_intl_bytes(&tag))) return false;
    ta_binary64 receiver = ta_pop_slot(state);
    return ta_replay_invoke(state, &(ta_replay_invocation){ta_pack_value(TA_NATIVE, TA_NATIVE_INTL_LOCALE_DATA), receiver,
        "a time zone's or calendar's rules asked for outside a call that can be made again"}, rules);
}

bool ta_intl_zone_rules(ta_tinyscript_executor *state, ta_bytes name, ta_binary64 *rules)
{
    return ta_intl_lookup_rules(state, &(ta_intl_lookup){"tz:", name}, rules);
}

/* The cache keeps a tabled calendar's table under the index 1 + its identifier (the zones' table
 * is under 0): the array [firstYear, firstDay, years], years the reply's array of numbers, or null
 * when the host gave none that reads. */
static ta_key ta_intl_calendar_key(uint8_t calendar) { return ta_index_key(1 + (double)calendar); }

/* A whole number from low to high (the table's years, days and words). */
typedef struct { double low, high; } ta_intl_bounds;
static bool ta_intl_whole(uint64_t bits, ta_intl_bounds bounds)
{
    if (ta_tag_kind(bits) != TA_NUMBER) return false;
    double number = ta_unpack_scalar((ta_binary64){.bits = bits});
    return number >= bounds.low && number <= bounds.high && number == (double)(int64_t)number;
}

/* An intl.calendarData reply's years: an array of whole numbers below 2^17. */
static bool ta_intl_calendar_years(const ta_tinyscript_executor *state, uint64_t years)
{
    const ta_array *list = ta_tag_kind(years) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = years})) : NULL;
    if (!list || list->sparse) return false;
    for (uint32_t i = 0; i < list->count; ++i)
        if (!ta_intl_whole(ta_array_slots(list)[i], (ta_intl_bounds){0, 0x1p17 - 1})) return false;
    return true;
}

bool ta_intl_calendar_load(ta_tinyscript_executor *state, uint8_t calendar)
{
    if (!ta_calendar_tabled((ta_calendar_id)calendar)) return true;
    ta_binary64 rules;
    if (!ta_intl_lookup_rules(state, &(ta_intl_lookup){"ca:", ta_text(ta_calendar_name((ta_calendar_id)calendar))}, &rules)) return false;
    double cache;
    uint64_t bits;
    ta_key key = ta_intl_calendar_key(calendar);
    if (!ta_intl_cache(state, &cache)) return false;
    if (ta_record_lookup(state, (ta_record_key){ta_record_at(state, cache), &key}, &bits)) return true;
    ta_binary64 table = ta_pack_value(TA_NULL, 0);
    if (ta_tag_kind(rules.bits) == TA_RECORD) {
        double record = ta_unpack_scalar(rules);
        uint64_t first_year, first_day, years;
        if (!ta_intl_field_get(state, &(ta_intl_field){record, ta_text("firstYear")}, &first_year) ||
            !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("firstDay")}, &first_day) ||
            !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("years")}, &years)) return false;
        if (ta_intl_whole(first_year, (ta_intl_bounds){-0x1p30, 0x1p30}) && ta_intl_whole(first_day, (ta_intl_bounds){-0x1p40, 0x1p40}) &&
            ta_intl_calendar_years(state, years)) {
            if (!ta_push_slot(state, (ta_binary64){.bits = first_year}) || !ta_push_slot(state, (ta_binary64){.bits = first_day}) ||
                !ta_push_slot(state, (ta_binary64){.bits = years}) || !ta_intl_array_of(state, 3)) return false;
            table = ta_pop_slot(state);
        }
    }
    ta_record *writable = ta_writable_record(state, ta_record_at(state, cache));
    if (!writable || !ta_record_put(writable, &(ta_map_pair){.key = key, .value = table.bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

ta_calendar ta_calendar_rules(const ta_tinyscript_executor *state, uint8_t calendar)
{
    ta_calendar rules = {.id = (ta_calendar_id)calendar};
    uint32_t registry = ta_calendar_tabled(rules.id) ? ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY) : 0;
    ta_key slot = ta_index_key(-(double)TA_NATIVE_INTL_LOCALE_DATA), key = ta_intl_calendar_key(calendar);
    uint64_t bits;
    if (!registry || !ta_record_lookup(state, (ta_record_key){ta_record_at(state, registry), &slot}, &bits) || ta_tag_kind(bits) != TA_RECORD) return rules;
    const ta_record *cache = ta_record_at(state, (uint32_t)ta_unpack_scalar((ta_binary64){.bits = bits}));
    if (!ta_record_lookup(state, (ta_record_key){cache, &key}, &bits) || ta_tag_kind(bits) != TA_ARRAY) return rules;
    const ta_array *table = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = bits}));
    /* The program never sees the cache, so its arrays keep what the load checked. */
    const ta_array *years = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = ta_array_slots(table)[2]}));
    rules.first_year = (int64_t)ta_unpack_scalar((ta_binary64){.bits = ta_array_slots(table)[0]});
    rules.first_day = (int64_t)ta_unpack_scalar((ta_binary64){.bits = ta_array_slots(table)[1]});
    rules.years = years->values;
    rules.count = years->count;
    return rules;
}

bool ta_intl_symbol(ta_tinyscript_executor *state, const ta_intl_symbol_key *key, ta_bytes *units)
{
    /* The arab and arabext systems' own symbols, ICU's root ones, which any locale writes them with;
     * the other systems write the locale's. */
    static const struct { const char *system, *key, *text; } own[] = {
        {"arab", "decimal", "\xd9\xab"}, {"arab", "group", "\xd9\xac"}, {"arab", "percentSign", "\xd9\xaa\xd8\x9c"},
        {"arab", "plusSign", "\xd8\x9c+"}, {"arab", "minusSign", "\xd8\x9c-"}, {"arab", "exponential", "\xd8\xa7\xd8\xb3"},
        {"arab", "perMille", "\xd8\x89"},
        {"arabext", "decimal", "\xd9\xab"}, {"arabext", "group", "\xd9\xac"}, {"arabext", "percentSign", "\xd9\xaa"},
        {"arabext", "plusSign", "\xe2\x80\x8e+\xe2\x80\x8e"}, {"arabext", "minusSign", "\xe2\x80\x8e-\xe2\x80\x8e"},
        {"arabext", "exponential", "\xc3\x97\xdb\xb1\xdb\xb0^"}, {"arabext", "perMille", "\xd8\x89"},
    };
    for (size_t i = 0; i < sizeof own / sizeof own[0]; ++i) {
        if (!ta_equal(key->numbering, ta_text(own[i].system)) || !ta_equal(ta_text(key->key), ta_text(own[i].key))) continue;
        ta_intl_text text = ta_intl_new_text(state);
        ta_intl_utf8_units(&text, ta_text(own[i].text));
        if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *units = ta_intl_bytes(&text);
        return true;
    }
    return ta_intl_data_text(state, &(ta_intl_data_key){key->data, ta_text("number"), ta_text(key->key), false}, units);
}

bool ta_intl_resume(ta_tinyscript_executor *state, ta_binary64 data)
{
    double cache;
    ta_binary64 parked;
    if (!ta_intl_cache(state, &cache) || !ta_intl_field_get(state, &(ta_intl_field){cache, ta_text("")}, &parked.bits)) return false;
    const ta_array *call = ta_tag_kind(parked.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(parked)) : NULL;
    if (!call || call->sparse || call->count < 5) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    /* On the stack, it stays rooted once the cache lets it go. */
    if (!ta_push_slot(state, parked)) return false;
    ta_intl_text tag = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = ta_array_slots(call)[3]}, &tag)) return false;
    if (ta_tag_kind(data.bits) != TA_RECORD) data = ta_pack_value(TA_NULL, 0);
    return ta_intl_field_set(state, &(ta_intl_field){cache, ta_text("")}, ta_pack_value(TA_VOID, 0)) &&
        ta_intl_field_set(state, &(ta_intl_field){cache, ta_intl_bytes(&tag)}, data);
}

bool ta_intl_resolve(ta_tinyscript_executor *state, const ta_intl_negotiation *negotiation, ta_intl_resolved *out)
{
    *out = (ta_intl_resolved){ta_pack_value(TA_NULL, 0), ta_text("en"), {0}};
    for (uint32_t i = 0; i < negotiation->requested->count; ++i) {
        ta_bytes base = ta_intl_base_tag(negotiation->requested->tags[i]);
        out->tag = negotiation->requested->tags[i];
        if (ta_intl_builtin_locale(base)) {
            out->locale = base;
            return true;
        }
        ta_binary64 data;
        if (!ta_intl_host_data(state, &(ta_intl_ask){negotiation->call, base}, &data)) return false;
        /* An English the host has no data for is "en", as LookupMatcher's truncation finds it. */
        if (ta_tag_kind(data.bits) != TA_RECORD && ta_intl_english(base)) return true;
        if (ta_tag_kind(data.bits) != TA_RECORD) continue;
        out->data = data;
        out->locale = base;
        uint64_t locale;
        if (!ta_intl_field_get(state, &(ta_intl_field){ta_unpack_scalar(data), ta_text("locale")}, &locale)) return false;
        if (ta_tag_kind(locale) == TA_STRING) {
            ta_intl_text text = ta_intl_new_text(state);
            if (!ta_intl_ascii(state, (ta_binary64){.bits = locale}, &text)) return false;
            ta_intl_text canonical = ta_intl_new_text(state);
            if (ta_intl_canonical_tag(&canonical, ta_intl_bytes(&text)) == TA_INTL_TAG_OK) out->locale = ta_intl_base_tag(ta_intl_bytes(&canonical));
        }
        return true;
    }
    out->tag = (ta_bytes){0};
    return true;
}

bool ta_intl_resolve_keyword(ta_tinyscript_executor *state, const ta_intl_keyword_query *query, ta_intl_keyword_choice *out)
{
    *out = (ta_intl_keyword_choice){{0}, false};
    if (query->tag.length) {
        ta_intl_locale locale = {0};
        ta_intl_tag_status status = ta_intl_parse(ta_heap_arena(state), query->tag, &locale);
        if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_bytes value;
        if (status == TA_INTL_TAG_OK && ta_intl_keyword_value(&locale, query->key, &value)) {
            if (!value.length) value = ta_text("true");
            if (query->supported(value)) *out = (ta_intl_keyword_choice){value, true};
        }
    }
    if (ta_tag_kind(query->option.bits) == TA_VOID) return true;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, query->option, &text)) return false;
    ta_bytes option = ta_intl_bytes(&text);
    if (query->supported(option) && !ta_equal(option, out->value)) *out = (ta_intl_keyword_choice){option, false};
    return true;
}

void ta_intl_put_keyword(ta_intl_text *locale, ta_intl_keyword keyword)
{
    bool extension = false;
    for (uint32_t i = 0; i + 2 < locale->length && !extension; ++i)
        extension = locale->data[i] == '-' && locale->data[i + 1] == 'u' && locale->data[i + 2] == '-';
    ta_intl_append(locale, extension ? ta_text("-") : ta_text("-u-"));
    ta_intl_append(locale, keyword.key);
    if (ta_equal(keyword.value, ta_text("true"))) return;
    ta_intl_put(locale, '-');
    ta_intl_append(locale, keyword.value);
}

bool ta_intl_numbering_supported(ta_bytes name) { return ta_intl_numbering_of(name) != NULL; }

bool ta_intl_numbering_default(ta_tinyscript_executor *state, ta_binary64 data, ta_intl_keyword_choice *numbering)
{
    if (numbering->value.length) return true;
    ta_bytes units;
    if (!ta_intl_data_text(state, &(ta_intl_data_key){data, ta_text("number"), ta_text("defaultNumberingSystem"), false}, &units)) return false;
    uint8_t *name = units.length ? ta_allocate(ta_heap_arena(state), units.length / 2, 1) : NULL;
    if (units.length && !name) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < units.length / 2; ++i) name[i] = units.data[2 * i + 1] ? '?' : units.data[2 * i];
    ta_bytes value = {name, units.length / 2};
    if (value.length && ta_intl_numbering_supported(value) && !ta_equal(value, ta_text("latn"))) *numbering = (ta_intl_keyword_choice){value, false};
    return true;
}

bool ta_intl_numbering_locale(ta_tinyscript_executor *state, const ta_intl_numbering_query *query, ta_bytes *system)
{
    ta_intl_keyword_choice numbering;
    if (!ta_intl_resolve_keyword(state, &(ta_intl_keyword_query){query->resolved->tag, "nu", query->option, ta_intl_numbering_supported}, &numbering) ||
        !ta_intl_numbering_default(state, query->resolved->data, &numbering))
        return false;
    ta_intl_text locale = ta_intl_new_text(state);
    ta_intl_append(&locale, query->resolved->locale);
    if (numbering.keep) ta_intl_put_keyword(&locale, (ta_intl_keyword){ta_text("nu"), numbering.value});
    if (locale.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *system = numbering.value;
    return ta_ascii_value(state, ta_intl_bytes(&locale));
}

static const char *const ta_intl_matchers[] = {"lookup", "best fit", NULL};

/* SupportedLocales (ECMA-402 9.2.10): the requested locales the data covers, pushed as an array;
 * parks the call as ta_intl_resolve does. */
static bool ta_intl_supported_locales(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->invocation->args;
    ta_intl_list requested, supported = {0};
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_intl_matchers}, &matcher)) return false;
    ta_bytes *tags = ta_allocate(ta_heap_arena(state), (requested.count + 1) * sizeof *tags, _Alignof(ta_bytes));
    if (!tags) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    supported = (ta_intl_list){tags, 0};
    for (uint32_t i = 0; i < requested.count; ++i) {
        ta_bytes base = ta_intl_base_tag(requested.tags[i]);
        ta_binary64 data = ta_pack_value(TA_NULL, 0);
        if (!ta_intl_english(base) && !ta_intl_host_data(state, &(ta_intl_ask){call, base}, &data)) return false;
        if (ta_intl_english(base) || ta_tag_kind(data.bits) == TA_RECORD) tags[supported.count++] = requested.tags[i];
    }
    return ta_intl_push_list(state, &supported);
}

/* ---- Intl.Locale (ECMA-402 14) ---- */

bool ta_intl_type_sequence(ta_bytes text)
{
    size_t start = 0;
    for (size_t i = 0; i <= text.length; ++i) {
        if (i < text.length && text.data[i] != '-') continue;
        if (!ta_intl_subtag((ta_bytes){text.data + start, i - start}, 3, 8)) return false;
        start = i + 1;
    }
    return text.length > 0;
}

bool ta_intl_type_option(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
{
    if (!ta_intl_string_option(state, option, value)) return false;
    if (ta_tag_kind(value->bits) == TA_VOID) return true;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_option_text(state, *value, &text)) return false;
    return ta_intl_type_sequence(ta_intl_bytes(&text)) || ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid calendar or numberingSystem");
}

/* The keywords Intl.Locale's options set, in the u extension (ECMA-402 14.1.2, MakeLocaleRecord). */
typedef struct { const char *option, *key; const char *const *values; bool type; } ta_intl_locale_option;

static const char *const ta_intl_hour_cycles[] = {"h11", "h12", "h23", "h24", NULL};
static const char *const ta_intl_case_firsts[] = {"upper", "lower", "false", NULL};

static const ta_intl_locale_option ta_intl_locale_options[] = {
    {"calendar", "ca", NULL, true}, {"collation", "co", NULL, true}, {"firstDayOfWeek", "fw", NULL, true},
    {"hourCycle", "hc", ta_intl_hour_cycles, false}, {"caseFirst", "kf", ta_intl_case_firsts, false},
    {"numeric", "kn", NULL, false}, {"numberingSystem", "nu", NULL, true},
};
enum { TA_INTL_LOCALE_OPTION_COUNT = sizeof ta_intl_locale_options / sizeof ta_intl_locale_options[0] };

/* firstDayOfWeek's WeekdayToString: "0" and "7" are "sun", "1" to "6" the days from Monday. */
static ta_bytes ta_intl_weekday(ta_bytes text)
{
    static const char *const days[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    if (text.length == 1 && text.data[0] >= '0' && text.data[0] <= '7') return ta_text(days[text.data[0] - '0']);
    return text;
}

/* Sets or adds a u keyword on a parsed locale. */
static bool ta_intl_set_keyword(ta_tinyscript_executor *state, ta_intl_locale *locale, ta_intl_keyword keyword)
{
    for (uint32_t i = 0; i < locale->keyword_count; ++i)
        if (ta_equal(locale->keywords[i].key, keyword.key)) {
            locale->keywords[i].value = keyword.value;
            return true;
        }
    ta_intl_keyword *keywords = ta_allocate(ta_heap_arena(state), (locale->keyword_count + 1) * sizeof *keywords, _Alignof(ta_intl_keyword));
    if (!keywords) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (locale->keyword_count) ta_copy(keywords, locale->keywords, locale->keyword_count * sizeof *keywords);
    keywords[locale->keyword_count++] = keyword;
    locale->keywords = keywords;
    locale->has_unicode = true;
    return true;
}

/* An option of Intl.Locale's constructor read as a subtag and checked by its grammar. */
typedef struct { const char *name; bool (*valid)(ta_bytes); ta_bytes *subtag; } ta_intl_subtag_option;

static bool ta_intl_language_option(ta_bytes s) { return ta_intl_alpha(s) && (s.length == 2 || s.length == 3 || (s.length >= 5 && s.length <= 8)); }
static bool ta_intl_script_option(ta_bytes s) { return s.length == 4 && ta_intl_alpha(s); }
static bool ta_intl_region_option(ta_bytes s) { return (s.length == 2 && ta_intl_alpha(s)) || (s.length == 3 && ta_intl_digits(s)); }

static bool ta_intl_read_subtag(ta_tinyscript_executor *state, ta_binary64 options, const ta_intl_subtag_option *option)
{
    ta_binary64 value;
    if (!ta_intl_string_option(state, &(ta_intl_option){options, option->name, NULL}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_option_text(state, value, &text)) return false;
    if (!option->valid(ta_intl_bytes(&text))) return ta_language_error(state, TA_ERROR_RANGEERROR, "Incorrect locale information provided");
    *option->subtag = ta_intl_bytes(&text);
    if (!option->subtag->data) *option->subtag = ta_text("");
    return true;
}

/* The variants option: variants joined by hyphens, each a unicode_variant_subtag, none twice; none
 * read leaves replacement's count 0. */
static bool ta_intl_read_variants(ta_tinyscript_executor *state, ta_binary64 options, ta_intl_locale *replacement)
{
    ta_binary64 value;
    if (!ta_intl_string_option(state, &(ta_intl_option){options, "variants", NULL}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_option_text(state, value, &text)) return false;
    ta_intl_text probe = ta_intl_new_text(state);
    ta_intl_append(&probe, ta_text("und-"));
    ta_intl_append(&probe, ta_intl_bytes(&text));
    ta_intl_locale parsed;
    if (probe.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_intl_tag_status status = text.length ? ta_intl_parse(ta_heap_arena(state), ta_intl_bytes(&probe), &parsed) : TA_INTL_TAG_INVALID;
    if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (status != TA_INTL_TAG_OK || parsed.script.length || parsed.region.length || parsed.has_unicode || parsed.has_transform ||
        parsed.extension_count || parsed.private_use.length || !parsed.variant_count)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Incorrect locale information provided");
    replacement->variants = parsed.variants;
    replacement->variant_count = parsed.variant_count;
    return true;
}

/* new Intl.Locale(tag, options) (ECMA-402 14.1.1). */
static bool ta_intl_locale_construct(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    ta_native_arguments args = invocation->args;
    ta_binary64 tag = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(tag.bits);
    if (kind != TA_STRING && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "First argument to Intl.Locale constructor can't be empty or missing");
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, invocation->receiver, &prototype)) return false;
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_INTL_LOCALE), &prototype)) return false;
    ta_binary64 string;
    const uint64_t *slots = ta_intl_slots(state, tag, TA_INTL_KIND_LOCALE);
    if (slots) string.bits = slots[TA_INTL_SLOT_LOCALE];
    else if (!ta_intl_to_string(state, tag, &string)) return false;
    if (ta_tag_kind(options.bits) == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert null to an object");
    /* ApplyOptionsToTag (14.1.2): the tag, checked; language, script, region and variants. */
    ta_intl_text raw = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, string, &raw)) return false;
    ta_arena *arena = ta_heap_arena(state);
    ta_intl_locale locale;
    ta_intl_tag_status status = ta_intl_parse(arena, ta_intl_bytes(&raw), &locale);
    if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (status != TA_INTL_TAG_OK) return ta_language_error(state, TA_ERROR_RANGEERROR, "Incorrect locale information provided");
    ta_bytes language = {0}, script = {0}, region = {0};
    ta_intl_locale variants = {0};
    if (!ta_intl_read_subtag(state, options, &(ta_intl_subtag_option){"language", ta_intl_language_option, &language}) ||
        !ta_intl_read_subtag(state, options, &(ta_intl_subtag_option){"script", ta_intl_script_option, &script}) ||
        !ta_intl_read_subtag(state, options, &(ta_intl_subtag_option){"region", ta_intl_region_option, &region}) ||
        !ta_intl_read_variants(state, options, &variants)) return false;
    if ((status = ta_intl_canonicalize(arena, &locale)) != TA_INTL_TAG_OK) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (language.data) locale.language = language;
    if (script.data) locale.script = script;
    if (region.data) locale.region = region;
    if (variants.variant_count) {
        locale.variants = variants.variants;
        locale.variant_count = variants.variant_count;
    }
    /* The keywords from the options, in the order the specification reads them. */
    for (unsigned i = 0; i < TA_INTL_LOCALE_OPTION_COUNT; ++i) {
        const ta_intl_locale_option *option = &ta_intl_locale_options[i];
        ta_binary64 value;
        bool numeric = ta_equal(ta_text(option->key), ta_text("kn"));
        if (numeric) {
            if (!ta_intl_get(state, &(ta_intl_option){options, option->option, NULL}, &value)) return false;
            if (ta_tag_kind(value.bits) == TA_VOID) continue;
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            if (!ta_intl_set_keyword(state, &locale, (ta_intl_keyword){ta_text("kn"), ta_pop(state) != 0 ? ta_text("true") : ta_text("false")}))
                return false;
            continue;
        }
        if (!ta_intl_string_option(state, &(ta_intl_option){options, option->option, option->values}, &value)) return false;
        if (ta_tag_kind(value.bits) == TA_VOID) continue;
        ta_intl_text text = ta_intl_new_text(state);
        if (!ta_intl_option_text(state, value, &text)) return false;
        ta_bytes type = ta_intl_bytes(&text);
        if (ta_equal(ta_text(option->key), ta_text("fw"))) type = ta_intl_weekday(type);
        if (option->type && !ta_intl_type_sequence(type))
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Incorrect locale information provided");
        if (!ta_intl_set_keyword(state, &locale, (ta_intl_keyword){ta_text(option->key), type})) return false;
    }
    if ((status = ta_intl_canonicalize(arena, &locale)) != TA_INTL_TAG_OK) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_intl_text canonical = ta_intl_new_text(state);
    ta_intl_write_locale(&canonical, &(ta_intl_write){&locale, false});
    if (canonical.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_LOCALE)) && ta_ascii_value(state, ta_intl_bytes(&canonical)) &&
        ta_intl_object(state, prototype, TA_INTL_LOCALE_SLOTS);
}

/* The receiver's identifier, parsed, for Intl.Locale.prototype's methods and getters. */
static bool ta_intl_this_locale(ta_tinyscript_executor *state, ta_binary64 receiver, ta_intl_locale *locale)
{
    const uint64_t *slots = ta_intl_slots(state, receiver, TA_INTL_KIND_LOCALE);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.Locale");
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}, &text)) return false;
    ta_intl_tag_status status = ta_intl_parse(ta_heap_arena(state), ta_intl_bytes(&text), locale);
    return status == TA_INTL_TAG_OK || ta_runtime_error(state, status == TA_INTL_TAG_NO_MEMORY ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_TRAP);
}

static bool ta_intl_push_locale_text(ta_tinyscript_executor *state, const ta_intl_write *write)
{
    ta_intl_text text = ta_intl_new_text(state);
    ta_intl_write_locale(&text, write);
    if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_ascii_value(state, ta_intl_bytes(&text));
}

/* A subtag of the identifier, in its canonical case, or undefined. */
typedef enum { TA_INTL_PART_LANGUAGE, TA_INTL_PART_SCRIPT, TA_INTL_PART_REGION } ta_intl_part;

static bool ta_intl_push_part(ta_tinyscript_executor *state, const ta_intl_locale *locale, ta_intl_part part)
{
    ta_bytes subtag = part == TA_INTL_PART_LANGUAGE ? locale->language : part == TA_INTL_PART_SCRIPT ? locale->script : locale->region;
    if (!subtag.length) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    uint8_t cased[8];
    for (size_t i = 0; i < subtag.length; ++i)
        cased[i] = part == TA_INTL_PART_REGION || (part == TA_INTL_PART_SCRIPT && i == 0) ? ta_intl_upper(subtag.data[i]) : subtag.data[i];
    return ta_ascii_value(state, (ta_bytes){cased, subtag.length});
}

static bool ta_intl_locale_method(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver)
{
    ta_intl_locale locale;
    if (!ta_intl_this_locale(state, receiver, &locale)) return false;
    switch (id) {
        case TA_NATIVE_INTL_LOCALE_TOSTRING: return ta_intl_push_locale_text(state, &(ta_intl_write){&locale, false});
        case TA_NATIVE_INTL_LOCALE_BASENAME: return ta_intl_push_locale_text(state, &(ta_intl_write){&locale, true});
        case TA_NATIVE_INTL_LOCALE_LANGUAGE: return ta_intl_push_part(state, &locale, TA_INTL_PART_LANGUAGE);
        case TA_NATIVE_INTL_LOCALE_SCRIPT: return ta_intl_push_part(state, &locale, TA_INTL_PART_SCRIPT);
        case TA_NATIVE_INTL_LOCALE_REGION: return ta_intl_push_part(state, &locale, TA_INTL_PART_REGION);
        case TA_NATIVE_INTL_LOCALE_VARIANTS: {
            if (!locale.variant_count) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            ta_intl_text text = ta_intl_new_text(state);
            for (uint32_t i = 0; i < locale.variant_count; ++i) {
                if (i) ta_intl_put(&text, '-');
                ta_intl_append(&text, locale.variants[i]);
            }
            return text.failed ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_ascii_value(state, ta_intl_bytes(&text));
        }
        case TA_NATIVE_INTL_LOCALE_NUMERIC: {
            ta_bytes value;
            bool numeric = ta_intl_keyword_value(&locale, "kn", &value) && (!value.length || ta_equal(value, ta_text("true")));
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, numeric));
        }
        case TA_NATIVE_INTL_LOCALE_MAXIMIZE: case TA_NATIVE_INTL_LOCALE_MINIMIZE: {
            ta_intl_tag_status status = ta_intl_likely_subtags(ta_heap_arena(state), &locale,
                id == TA_NATIVE_INTL_LOCALE_MAXIMIZE ? TA_INTL_MAXIMIZE : TA_INTL_MINIMIZE);
            if (status != TA_INTL_TAG_OK) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_binary64 prototype;
            if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_INTL_LOCALE), &prototype)) return false;
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_LOCALE)) &&
                ta_intl_push_locale_text(state, &(ta_intl_write){&locale, false}) && ta_intl_object(state, prototype, TA_INTL_LOCALE_SLOTS);
        }
        default: break;
    }
    /* A keyword's getter: its value, or undefined. */
    static const struct { uint32_t id; const char *key; } keywords[] = {
        {TA_NATIVE_INTL_LOCALE_CALENDAR, "ca"}, {TA_NATIVE_INTL_LOCALE_CASEFIRST, "kf"}, {TA_NATIVE_INTL_LOCALE_COLLATION, "co"},
        {TA_NATIVE_INTL_LOCALE_HOURCYCLE, "hc"}, {TA_NATIVE_INTL_LOCALE_NUMBERINGSYSTEM, "nu"}, {TA_NATIVE_INTL_LOCALE_FIRSTDAYOFWEEK, "fw"},
    };
    for (size_t i = 0; i < sizeof keywords / sizeof keywords[0]; ++i) {
        if (keywords[i].id != id) continue;
        ta_bytes value;
        if (!ta_intl_keyword_value(&locale, keywords[i].key, &value)) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        return ta_ascii_value(state, value);
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* ---- The namespace, the constructors' prototypes, and dispatch ---- */

/* A member of a prototype: a method, keyed by its name, or a getter, keyed by name ("get x" is its
 * function's name). */
typedef struct { uint16_t method, getter; const char *name; } ta_intl_member;

static const ta_intl_member ta_intl_locale_members[] = {
    {TA_NATIVE_INTL_LOCALE_MAXIMIZE, 0, NULL}, {TA_NATIVE_INTL_LOCALE_MINIMIZE, 0, NULL}, {TA_NATIVE_INTL_LOCALE_TOSTRING, 0, NULL},
    {0, TA_NATIVE_INTL_LOCALE_BASENAME, "baseName"}, {0, TA_NATIVE_INTL_LOCALE_CALENDAR, "calendar"},
    {0, TA_NATIVE_INTL_LOCALE_CASEFIRST, "caseFirst"}, {0, TA_NATIVE_INTL_LOCALE_COLLATION, "collation"},
    {0, TA_NATIVE_INTL_LOCALE_FIRSTDAYOFWEEK, "firstDayOfWeek"}, {0, TA_NATIVE_INTL_LOCALE_HOURCYCLE, "hourCycle"},
    {0, TA_NATIVE_INTL_LOCALE_NUMERIC, "numeric"}, {0, TA_NATIVE_INTL_LOCALE_NUMBERINGSYSTEM, "numberingSystem"},
    {0, TA_NATIVE_INTL_LOCALE_LANGUAGE, "language"}, {0, TA_NATIVE_INTL_LOCALE_SCRIPT, "script"},
    {0, TA_NATIVE_INTL_LOCALE_REGION, "region"}, {0, TA_NATIVE_INTL_LOCALE_VARIANTS, "variants"},
    {TA_NATIVE_INTL_LOCALE_GETCALENDARS, 0, NULL}, {TA_NATIVE_INTL_LOCALE_GETCOLLATIONS, 0, NULL},
    {TA_NATIVE_INTL_LOCALE_GETHOURCYCLES, 0, NULL}, {TA_NATIVE_INTL_LOCALE_GETNUMBERINGSYSTEMS, 0, NULL},
    {TA_NATIVE_INTL_LOCALE_GETTEXTINFO, 0, NULL}, {TA_NATIVE_INTL_LOCALE_GETTIMEZONES, 0, NULL},
    {TA_NATIVE_INTL_LOCALE_GETWEEKINFO, 0, NULL},
};

static const ta_intl_member ta_intl_number_members[] = {
    {0, TA_NATIVE_INTL_NUMBERFORMAT_FORMAT, "format"}, {TA_NATIVE_INTL_NUMBERFORMAT_FORMATTOPARTS, 0, NULL},
    {TA_NATIVE_INTL_NUMBERFORMAT_FORMATRANGE, 0, NULL}, {TA_NATIVE_INTL_NUMBERFORMAT_FORMATRANGETOPARTS, 0, NULL},
    {TA_NATIVE_INTL_NUMBERFORMAT_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_plural_members[] = {
    {TA_NATIVE_INTL_PLURALRULES_RESOLVEDOPTIONS, 0, NULL}, {TA_NATIVE_INTL_PLURALRULES_SELECT, 0, NULL},
    {TA_NATIVE_INTL_PLURALRULES_SELECTRANGE, 0, NULL},
};

static const ta_intl_member ta_intl_date_members[] = {
    {0, TA_NATIVE_INTL_DATETIMEFORMAT_FORMAT, "format"}, {TA_NATIVE_INTL_DATETIMEFORMAT_FORMATTOPARTS, 0, NULL},
    {TA_NATIVE_INTL_DATETIMEFORMAT_FORMATRANGE, 0, NULL}, {TA_NATIVE_INTL_DATETIMEFORMAT_FORMATRANGETOPARTS, 0, NULL},
    {TA_NATIVE_INTL_DATETIMEFORMAT_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_collator_members[] = {
    {0, TA_NATIVE_INTL_COLLATOR_COMPARE, "compare"}, {TA_NATIVE_INTL_COLLATOR_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_list_members[] = {
    {TA_NATIVE_INTL_LISTFORMAT_FORMAT, 0, NULL}, {TA_NATIVE_INTL_LISTFORMAT_FORMATTOPARTS, 0, NULL},
    {TA_NATIVE_INTL_LISTFORMAT_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_relative_members[] = {
    {TA_NATIVE_INTL_RELATIVETIMEFORMAT_FORMAT, 0, NULL}, {TA_NATIVE_INTL_RELATIVETIMEFORMAT_FORMATTOPARTS, 0, NULL},
    {TA_NATIVE_INTL_RELATIVETIMEFORMAT_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_display_members[] = {
    {TA_NATIVE_INTL_DISPLAYNAMES_OF, 0, NULL}, {TA_NATIVE_INTL_DISPLAYNAMES_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_duration_members[] = {
    {TA_NATIVE_INTL_DURATIONFORMAT_FORMAT, 0, NULL}, {TA_NATIVE_INTL_DURATIONFORMAT_FORMATTOPARTS, 0, NULL},
    {TA_NATIVE_INTL_DURATIONFORMAT_RESOLVEDOPTIONS, 0, NULL},
};

static const ta_intl_member ta_intl_segmenter_members[] = {
    {TA_NATIVE_INTL_SEGMENTER_SEGMENT, 0, NULL}, {TA_NATIVE_INTL_SEGMENTER_RESOLVEDOPTIONS, 0, NULL},
};

/* An Intl constructor's description: its prototype's members, its @@toStringTag, its static
 * supportedLocalesOf (0 for none), and whether a call without new constructs. */
typedef struct {
    uint32_t native;
    const ta_intl_member *members;
    uint32_t member_count;
    const char *tag;
    uint32_t supported_locales;
    bool callable;
} ta_intl_constructor_entry;

static const ta_intl_constructor_entry ta_intl_constructors[] = {
    {TA_NATIVE_INTL_LOCALE, ta_intl_locale_members, sizeof ta_intl_locale_members / sizeof ta_intl_locale_members[0], "Intl.Locale", 0, false},
    {TA_NATIVE_INTL_NUMBERFORMAT, ta_intl_number_members, sizeof ta_intl_number_members / sizeof ta_intl_number_members[0],
     "Intl.NumberFormat", TA_NATIVE_INTL_NUMBERFORMAT_SUPPORTEDLOCALESOF, true},
    {TA_NATIVE_INTL_PLURALRULES, ta_intl_plural_members, sizeof ta_intl_plural_members / sizeof ta_intl_plural_members[0],
     "Intl.PluralRules", TA_NATIVE_INTL_PLURALRULES_SUPPORTEDLOCALESOF, false},
    {TA_NATIVE_INTL_DATETIMEFORMAT, ta_intl_date_members, sizeof ta_intl_date_members / sizeof ta_intl_date_members[0],
     "Intl.DateTimeFormat", TA_NATIVE_INTL_DATETIMEFORMAT_SUPPORTEDLOCALESOF, true},
    {TA_NATIVE_INTL_COLLATOR, ta_intl_collator_members, sizeof ta_intl_collator_members / sizeof ta_intl_collator_members[0],
     "Intl.Collator", TA_NATIVE_INTL_COLLATOR_SUPPORTEDLOCALESOF, true},
    {TA_NATIVE_INTL_LISTFORMAT, ta_intl_list_members, sizeof ta_intl_list_members / sizeof ta_intl_list_members[0],
     "Intl.ListFormat", TA_NATIVE_INTL_LISTFORMAT_SUPPORTEDLOCALESOF, false},
    {TA_NATIVE_INTL_RELATIVETIMEFORMAT, ta_intl_relative_members, sizeof ta_intl_relative_members / sizeof ta_intl_relative_members[0],
     "Intl.RelativeTimeFormat", TA_NATIVE_INTL_RELATIVETIMEFORMAT_SUPPORTEDLOCALESOF, false},
    {TA_NATIVE_INTL_DISPLAYNAMES, ta_intl_display_members, sizeof ta_intl_display_members / sizeof ta_intl_display_members[0],
     "Intl.DisplayNames", TA_NATIVE_INTL_DISPLAYNAMES_SUPPORTEDLOCALESOF, false},
    {TA_NATIVE_INTL_DURATIONFORMAT, ta_intl_duration_members, sizeof ta_intl_duration_members / sizeof ta_intl_duration_members[0],
     "Intl.DurationFormat", TA_NATIVE_INTL_DURATIONFORMAT_SUPPORTEDLOCALESOF, false},
    {TA_NATIVE_INTL_SEGMENTER, ta_intl_segmenter_members, sizeof ta_intl_segmenter_members / sizeof ta_intl_segmenter_members[0],
     "Intl.Segmenter", TA_NATIVE_INTL_SEGMENTER_SUPPORTEDLOCALESOF, false},
};

static const ta_intl_constructor_entry *ta_intl_constructor_at(uint32_t native)
{
    for (size_t i = 0; i < sizeof ta_intl_constructors / sizeof ta_intl_constructors[0]; ++i)
        if (ta_intl_constructors[i].native == native) return &ta_intl_constructors[i];
    return NULL;
}

bool ta_intl_constructor(uint32_t native)
{
    return ta_intl_constructor_at(native) != NULL;
}

static bool ta_intl_tag(ta_tinyscript_executor *state, ta_record *record, const char *name)
{
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    return ta_ascii_value(state, ta_text(name)) && ta_hidden_field(state, record, (ta_property_entry){.key = tag, .value = ta_pop_slot(state)});
}

bool ta_intl_function_record(ta_tinyscript_executor *state, uint32_t native, ta_binary64 *prototype)
{
    *prototype = ta_pack_value(TA_VOID, 0);
    const ta_intl_constructor_entry *entry = ta_intl_constructor_at(native);
    if (!entry) return true;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    for (uint32_t i = 0; i < entry->member_count; ++i) {
        const ta_intl_member *member = &entry->members[i];
        ta_property_entry field = {.key = ta_native_key(member->method), .value = ta_pack_value(TA_NATIVE, member->method)};
        if (!member->method) {
            if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &field.key)) return false;
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, member->getter), ta_pack_value(TA_VOID, 0)};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            field.value = ta_pack_value(TA_ACCESSOR, ta_pop(state));
        }
        if (!ta_hidden_field(state, ta_new_record_at(state, handle), field)) return false;
    }
    if (!ta_intl_tag(state, ta_new_record_at(state, handle), entry->tag)) return false;
    *prototype = ta_pack_value(TA_RECORD, handle);
    return true;
}

bool ta_intl_namespace(ta_tinyscript_executor *state, ta_record *global)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    static const uint32_t members[] = {TA_NATIVE_INTL_GETCANONICALLOCALES, TA_NATIVE_INTL_SUPPORTEDVALUESOF, TA_NATIVE_INTL_LOCALE,
                                       TA_NATIVE_INTL_NUMBERFORMAT, TA_NATIVE_INTL_PLURALRULES, TA_NATIVE_INTL_DATETIMEFORMAT,
                                       TA_NATIVE_INTL_COLLATOR, TA_NATIVE_INTL_LISTFORMAT, TA_NATIVE_INTL_RELATIVETIMEFORMAT,
                                       TA_NATIVE_INTL_DISPLAYNAMES, TA_NATIVE_INTL_DURATIONFORMAT, TA_NATIVE_INTL_SEGMENTER};
    for (size_t i = 0; i < sizeof members / sizeof members[0]; ++i)
        if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(members[i]), .value = ta_pack_value(TA_NATIVE, members[i])}))
            return false;
    if (!ta_intl_tag(state, ta_new_record_at(state, handle), "Intl")) return false;
    ta_key name;
    if (!ta_ascii_value(state, ta_text("Intl")) || !ta_property_key(state, ta_pop_slot(state), &name)) return false;
    return ta_hidden_field(state, global, (ta_property_entry){.key = name, .value = ta_pack_value(TA_RECORD, handle)});
}

bool ta_intl_function_statics(ta_tinyscript_executor *state, uint32_t native, ta_record *function)
{
    const ta_intl_constructor_entry *entry = ta_intl_constructor_at(native);
    if (!entry || !entry->supported_locales) return true;
    return ta_hidden_field(state, function, (ta_property_entry){.key = ta_native_key(entry->supported_locales),
                                                                 .value = ta_pack_value(TA_NATIVE, entry->supported_locales)});
}

static bool ta_intl_construct_call(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    const ta_native_invocation *invocation = call->invocation;
    switch ((uint32_t)invocation->method.bits) {
        case TA_NATIVE_INTL_LOCALE: return ta_intl_locale_construct(state, invocation);
        case TA_NATIVE_INTL_NUMBERFORMAT: return ta_intl_number_construct(state, call);
        case TA_NATIVE_INTL_PLURALRULES: return ta_intl_plural_construct(state, call);
        case TA_NATIVE_INTL_DATETIMEFORMAT: return ta_intl_date_construct(state, call);
        case TA_NATIVE_INTL_COLLATOR: return ta_intl_collator_construct(state, call);
        case TA_NATIVE_INTL_LISTFORMAT: return ta_intl_list_construct(state, call);
        case TA_NATIVE_INTL_RELATIVETIMEFORMAT: return ta_intl_relative_construct(state, call);
        case TA_NATIVE_INTL_DISPLAYNAMES: return ta_intl_display_construct(state, call);
        case TA_NATIVE_INTL_DURATIONFORMAT: return ta_intl_duration_construct(state, call);
        case TA_NATIVE_INTL_SEGMENTER: return ta_intl_segmenter_construct(state, call);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_intl_construct(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    return ta_intl_construct_call(state, &(ta_intl_call){invocation, true, invocation->args, 0, TA_INTL_DATES_ANY, {0}, NULL});
}

/* Intl.supportedValuesOf (ECMA-402 8.3.2): the values this implementation supports for a key. */
static bool ta_intl_supported_values(ta_tinyscript_executor *state, ta_binary64 key)
{
    /* Sorted, as the identifiers are compared. */
    static const char *const calendars[] = {"buddhist", "chinese", "coptic", "dangi", "ethioaa", "ethiopic", "gregory", "hebrew", "indian",
                                            "islamic-civil", "islamic-tbla", "islamic-umalqura", "iso8601", "japanese", "persian", "roc", NULL};
    /* The collations Intl.Collator takes for some locale in CLDR (getCollations' table). */
    static const char *const collations[] = {"compat", "dict", "emoji", "eor", "phonebk", "phonetic", "pinyin", "searchjl", "stroke", "trad", "unihan", "zhuyin", NULL};
    /* The zones the engine knows without the host: UTC and the fixed-offset Etc/GMT zones. */
    static const char *const zones[] = {
        "Etc/GMT+1",  "Etc/GMT+10", "Etc/GMT+11", "Etc/GMT+12", "Etc/GMT+2",  "Etc/GMT+3",  "Etc/GMT+4",  "Etc/GMT+5",  "Etc/GMT+6",
        "Etc/GMT+7",  "Etc/GMT+8",  "Etc/GMT+9",  "Etc/GMT-1",  "Etc/GMT-10", "Etc/GMT-11", "Etc/GMT-12", "Etc/GMT-13", "Etc/GMT-14",
        "Etc/GMT-2",  "Etc/GMT-3",  "Etc/GMT-4",  "Etc/GMT-5",  "Etc/GMT-6",  "Etc/GMT-7",  "Etc/GMT-8",  "Etc/GMT-9",  "UTC",
        NULL};
    static const struct { const char *key; const char *const *values; } keys[] = {
        {"calendar", calendars}, {"collation", collations}, {"timeZone", zones}, {"unit", ta_intl_units},
    };
    ta_binary64 string;
    if (!ta_intl_to_string(state, key, &string)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_equals_ascii(view.units, ta_text("numberingSystem"))) {
        uint32_t count = 0;
        for (const ta_intl_numbering *system; (system = ta_intl_numbering_at(count)); ++count)
            if (!ta_ascii_value(state, ta_text(system->name))) return false;
        return ta_intl_array_of(state, count);
    }
    if (ta_equals_ascii(view.units, ta_text("currency"))) {
        /* The currencies DisplayNames names: those the built-in data has a name for, sorted as it is. */
        static const char prefix[] = "number.currency.", suffix[] = ".name";
        uint32_t count = 0;
        for (size_t i = 0; i < sizeof ta_intl_en_data / sizeof ta_intl_en_data[0]; ++i) {
            ta_bytes from = ta_text(ta_intl_en_data[i].from);
            if (from.length != sizeof prefix - 1 + 3 + sizeof suffix - 1 || !ta_equal((ta_bytes){from.data, sizeof prefix - 1}, ta_text(prefix)) ||
                !ta_equal((ta_bytes){from.data + sizeof prefix - 1 + 3, sizeof suffix - 1}, ta_text(suffix))) continue;
            if (!ta_ascii_value(state, (ta_bytes){from.data + sizeof prefix - 1, 3})) return false;
            ++count;
        }
        return ta_intl_array_of(state, count);
    }
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i) {
        if (!ta_equals_ascii(view.units, ta_text(keys[i].key))) continue;
        uint32_t count = 0;
        for (; keys[i].values[count]; ++count)
            if (!ta_ascii_value(state, ta_text(keys[i].values[count]))) return false;
        return ta_intl_array_of(state, count);
    }
    return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid key for Intl.supportedValuesOf");
}

/* SpecialCasing.txt's conditions over a text's code points, at index at: whether a code point
 * before it (After_I: an I; After_Soft_Dotted: a soft-dotted letter) or after it (Before_Dot: a
 * combining dot above; More_Above: any mark above) is reached past marks of other classes. */
typedef struct { const uint32_t *points; size_t count, at; } ta_intl_casing;

/* Soft_Dotted (PropList.txt, Unicode 17), as ranges. */
static bool ta_intl_soft_dotted(uint32_t point)
{
    static const uint32_t dotted[][2] = {
        {0x69, 0x6a}, {0x12f, 0x12f}, {0x249, 0x249}, {0x268, 0x268}, {0x29d, 0x29d}, {0x2b2, 0x2b2}, {0x3f3, 0x3f3},
        {0x456, 0x456}, {0x458, 0x458}, {0x1d62, 0x1d62}, {0x1d96, 0x1d96}, {0x1da4, 0x1da4}, {0x1da8, 0x1da8},
        {0x1e2d, 0x1e2d}, {0x1ecb, 0x1ecb}, {0x2071, 0x2071}, {0x2148, 0x2149}, {0x2c7c, 0x2c7c}, {0x1d422, 0x1d423},
        {0x1d456, 0x1d457}, {0x1d48a, 0x1d48b}, {0x1d4be, 0x1d4bf}, {0x1d4f2, 0x1d4f3}, {0x1d526, 0x1d527},
        {0x1d55a, 0x1d55b}, {0x1d58e, 0x1d58f}, {0x1d5c2, 0x1d5c3}, {0x1d5f6, 0x1d5f7}, {0x1d62a, 0x1d62b},
        {0x1d65e, 0x1d65f}, {0x1d692, 0x1d693}, {0x1df1a, 0x1df1a}, {0x1e04c, 0x1e04d}, {0x1e068, 0x1e068},
    };
    for (size_t i = 0; i < sizeof dotted / sizeof dotted[0]; ++i)
        if (point >= dotted[i][0] && point <= dotted[i][1]) return true;
    return false;
}

static bool ta_intl_after(const ta_intl_casing *casing, bool soft_dotted)
{
    for (size_t i = casing->at; i-- > 0;) {
        uint32_t point = casing->points[i];
        if (soft_dotted ? ta_intl_soft_dotted(point) : point == 'I') return true;
        uint32_t class = ta_unicode_combining_class(point);
        if (class == 0 || class == 230) return false;
    }
    return false;
}

static bool ta_intl_before(const ta_intl_casing *casing, bool dot)
{
    for (size_t i = casing->at + 1; i < casing->count; ++i) {
        uint32_t point = casing->points[i], class = ta_unicode_combining_class(point);
        if (dot ? point == 0x307 : class == 230) return true;
        if (class == 0 || (dot && class == 230)) return false;
    }
    return false;
}

static void ta_intl_put_point(ta_intl_text *units, uint32_t point)
{
    if (point >= 0x10000) {
        ta_intl_put_unit(units, 0xd800 + ((point - 0x10000) >> 10));
        point = 0xdc00 + ((point - 0x10000) & 0x3ff);
    }
    ta_intl_put_unit(units, point);
}

bool ta_intl_case_text(ta_tinyscript_executor *state, const ta_intl_case *request, ta_binary64 *text)
{
    ta_intl_list list;
    if (!ta_intl_to_string(state, request->text, text) || !ta_intl_locale_list(state, request->locales, &list)) return false;
    ta_bytes tag = list.count ? list.tags[0] : ta_text("en");
    size_t language = 0;
    while (language < tag.length && tag.data[language] != '-') ++language;
    tag.length = language;
    bool turkic = ta_equal(tag, ta_text("tr")) || ta_equal(tag, ta_text("az")), lithuanian = ta_equal(tag, ta_text("lt"));
    if (!turkic && !lithuanian) return true;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(*text), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t length = view.units.length / 2, count = 0;
    uint32_t *points = ta_allocate(ta_heap_arena(state), (length + 1) * sizeof *points, _Alignof(uint32_t));
    if (!points) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < length; ++i) {
        uint32_t unit = view.units.data[2 * i] | (uint32_t)view.units.data[2 * i + 1] << 8;
        uint32_t next = i + 1 < length ? (view.units.data[2 * i + 2] | (uint32_t)view.units.data[2 * i + 3] << 8) : 0;
        if (unit >= 0xd800 && unit < 0xdc00 && next >= 0xdc00 && next < 0xe000) unit = 0x10000 + ((unit - 0xd800) << 10) + (next - 0xdc00), ++i;
        points[count++] = unit;
    }
    ta_intl_text units = ta_intl_new_text(state);
    for (size_t i = 0; i < count; ++i) {
        ta_intl_casing casing = {points, count, i};
        uint32_t point = points[i];
        if (turkic && request->upper && point == 'i') point = 0x130;
        else if (turkic && !request->upper && point == 0x130) point = 'i';
        else if (turkic && !request->upper && point == 0x307 && ta_intl_after(&casing, false)) continue;
        else if (turkic && !request->upper && point == 'I') point = ta_intl_before(&casing, true) ? 'i' : 0x131;
        else if (lithuanian && request->upper && point == 0x307 && ta_intl_after(&casing, true)) continue;
        else if (lithuanian && !request->upper) {
            /* An i that keeps its dot under an accent: I, J and Į before a mark above, Ì, Í and Ĩ. */
            static const uint32_t accented[][2] = {{0xcc, 0x300}, {0xcd, 0x301}, {0x128, 0x303}};
            bool written = false;
            for (size_t k = 0; k < 3 && !written; ++k)
                if (point == accented[k][0]) {
                    ta_intl_put_point(&units, 'i');
                    ta_intl_put_point(&units, 0x307);
                    ta_intl_put_point(&units, accented[k][1]);
                    written = true;
                }
            if (written) continue;
            if ((point == 'I' || point == 'J' || point == 0x12e) && ta_intl_before(&casing, false)) {
                ta_intl_put_point(&units, point == 'I' ? 'i' : point == 'J' ? 'j' : 0x12f);
                point = 0x307;
            }
        }
        ta_intl_put_point(&units, point);
    }
    if (units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_intl_units_value(state, ta_intl_bytes(&units))) return false;
    *text = ta_pop_slot(state);
    return true;
}

/* String.prototype.localeCompare (ECMA-402 19.1.1), Number.prototype.toLocaleString (20.2.1) and
 * Date.prototype.toLocaleString, toLocaleDateString and toLocaleTimeString (21.4.1 to 21.4.3): an
 * Intl object made for the call from its locales and options, then used once. */
static bool ta_intl_locale_sensitive(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_native_arguments args = invocation->args;
    ta_binary64 subject[2];
    uint32_t count = 1, constructor = TA_NATIVE_INTL_DATETIMEFORMAT, method = TA_NATIVE_INTL_DATETIMEFORMAT_BOUNDFORMAT;
    ta_intl_dates dates = id == TA_NATIVE_PROTO_DATE_TOLOCALEDATESTRING ? TA_INTL_DATES_DATE :
                          id == TA_NATIVE_PROTO_DATE_TOLOCALETIMESTRING ? TA_INTL_DATES_TIME : TA_INTL_DATES_ALL;
    if (id == TA_NATIVE_TEMPORAL_DURATION_TOLOCALESTRING) {
        /* Temporal.Duration.prototype.toLocaleString: an Intl.DurationFormat's format. */
        if (!ta_temporal_at(state, invocation->receiver, TA_TEMPORAL_DURATION))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Temporal.Duration.prototype.toLocaleString called on an object that is no Temporal.Duration");
        subject[0] = invocation->receiver;
        constructor = TA_NATIVE_INTL_DURATIONFORMAT, method = TA_NATIVE_INTL_DURATIONFORMAT_FORMAT;
    } else if (ta_intl_temporal_routed(id)) return ta_intl_date_temporal_string(state, invocation);
    else if (id == TA_NATIVE_PROTO_STRING_LOCALECOMPARE) {
        uint8_t kind = ta_tag_kind(invocation->receiver.bits);
        if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.localeCompare called on null or undefined");
        if (!ta_intl_to_string(state, invocation->receiver, &subject[0]) ||
            !ta_intl_to_string(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &subject[1])) return false;
        count = 2, constructor = TA_NATIVE_INTL_COLLATOR, method = TA_NATIVE_INTL_COLLATOR_BOUNDCOMPARE;
        args = args.count > 1 ? (ta_native_arguments){args.values + 1, args.count - 1} : (ta_native_arguments){0};
    } else if (id == TA_NATIVE_PROTO_NUMBER_TOLOCALESTRING || id == TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING) {
        subject[0] = invocation->receiver;
        if (!ta_primitive_receiver(state, &subject[0], id == TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING ? TA_BIGINT : TA_NUMBER)) return false;
        constructor = TA_NATIVE_INTL_NUMBERFORMAT, method = TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT;
    } else {
        /* thisTimeValue; NaN is "Invalid Date" before the locales are read. */
        ta_binary64 receiver = invocation->receiver;
        const ta_object *object = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD) : NULL;
        if (!object || object->value.ordinary.brand != TA_BRAND_DATE) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a Date object.");
        subject[0] = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
        if (subject[0].number != subject[0].number) return ta_ascii_value(state, ta_text("Invalid Date"));
    }
    ta_intl_call call = {invocation, false, args, constructor, dates, {0}, NULL};
    bool made = constructor == TA_NATIVE_INTL_COLLATOR ? ta_intl_collator_construct(state, &call) :
                constructor == TA_NATIVE_INTL_NUMBERFORMAT ? ta_intl_number_construct(state, &call) :
                constructor == TA_NATIVE_INTL_DURATIONFORMAT ? ta_intl_duration_construct(state, &call) : ta_intl_date_construct(state, &call);
    if (!made) return false;
    /* The object stays on the stack while it is used. */
    ta_binary64 object = *ta_stack_at(state, ta_stack_depth(state) - 1);
    if (!ta_intl_method(state, &(ta_native_invocation){object, ta_pack_value(TA_NATIVE, method), {subject, count}})) return false;
    ta_binary64 result = ta_pop_slot(state);
    ta_pop_slot(state);
    return ta_push_slot(state, result);
}

/* %Intl%.[[FallbackSymbol]] (ECMA-402 9.1), a Symbol described "IntlLegacyConstructedSymbol": the
 * session's, made at its first use and kept in the cache under "#fallback", which no tag spells. */
static bool ta_intl_fallback_symbol(ta_tinyscript_executor *state, ta_binary64 *symbol)
{
    double cache;
    if (!ta_intl_cache(state, &cache) || !ta_intl_field_get(state, &(ta_intl_field){cache, ta_text("#fallback")}, &symbol->bits)) return false;
    if (ta_tag_kind(symbol->bits) == TA_SYMBOL) return true;
    if (!ta_ascii_value(state, ta_text("IntlLegacyConstructedSymbol")) || !ta_symbol_operation(state, TA_INTRINSIC_SYMBOL_NEW)) return false;
    *symbol = ta_pack_value(TA_SYMBOL, ta_pop(state));
    if (!ta_push_slot(state, *symbol) || !ta_intl_field_set(state, &(ta_intl_field){cache, ta_text("#fallback")}, *symbol)) return false;
    ta_drop(state, 1);
    return true;
}

/* Whether a receiver is an object with constructor's prototype in its chain (OrdinaryHasInstance). */
static bool ta_intl_instance(ta_tinyscript_executor *state, const ta_intl_call *call, bool *instance)
{
    ta_binary64 prototype;
    *instance = false;
    if (!ta_object_type(ta_tag_kind(call->invocation->receiver.bits))) return true;
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, call->constructor), &prototype) ||
        !ta_prototype_test(state, prototype, call->invocation->receiver)) return false;
    *instance = ta_unpack_scalar(ta_pop_slot(state)) != 0;
    return true;
}

/* ChainNumberFormat and ChainDateTimeFormat (16.1.1, 11.1.1): the format a call without new made,
 * on the stack, becomes the [[FallbackSymbol]] property of a receiver that is an instance, and
 * the receiver the result. */
static bool ta_intl_chain(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    bool instance;
    ta_binary64 symbol, receiver = call->invocation->receiver;
    if (!ta_intl_instance(state, call, &instance)) return false;
    if (!instance) return true;
    if (!ta_intl_fallback_symbol(state, &symbol) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double descriptor = ta_pop(state);
    ta_binary64 format = ta_pop_slot(state);
    if (!ta_push_slot(state, format) || !ta_push_slot(state, ta_pack_value(TA_RECORD, descriptor)) || !ta_push_slot(state, format) ||
        !ta_intl_put_top(state, descriptor, "value")) return false;
    ta_binary64 values[3] = {receiver, symbol, ta_pack_value(TA_RECORD, descriptor)};
    if (!ta_define_property(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, (ta_native_arguments){values, 3})) return false;
    ta_drop(state, 3);
    return ta_push_slot(state, receiver);
}

/* UnwrapNumberFormat and UnwrapDateTimeFormat (16.5.2, 11.5.6): a receiver without the format's
 * slots that is an instance gives its [[FallbackSymbol]] property instead. */
static bool ta_intl_unwrap(ta_tinyscript_executor *state, const ta_intl_call *call, ta_binary64 *receiver)
{
    bool number = call->constructor == TA_NATIVE_INTL_NUMBERFORMAT, instance;
    *receiver = call->invocation->receiver;
    if (ta_intl_slots(state, *receiver, number ? TA_INTL_KIND_NUMBERFORMAT : TA_INTL_KIND_DATETIMEFORMAT)) return true;
    if (!ta_intl_instance(state, call, &instance)) return false;
    if (!instance) return true;
    ta_binary64 symbol;
    if (!ta_intl_fallback_symbol(state, &symbol)) return false;
    static const char reason[] = "an Intl format unwrapped through a Proxy trap or a getter";
    ta_key key;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    const ta_object *proxy = ta_proxy_object(state, *receiver);
    if (proxy) {
        bool untrapped;
        if (!ta_proxy_untrapped_get(state, *receiver, &untrapped)) return false;
        if (!untrapped) return ta_replay_trap_get(state, &(ta_trap_read){*receiver, symbol, reason}, receiver);
        *receiver = proxy->value.proxy.target; /* its getter still sees the proxy */
    }
    if (!ta_property_key(state, symbol, &key)) return false;
    ta_chain_lookup(state, (ta_key_query){*receiver, &key}, &raw);
    receiver->bits = raw;
    return ta_tag_kind(raw) != TA_ACCESSOR ||
        ta_replay_getter(state, &(ta_getter_read){raw, call->invocation->receiver, reason}, receiver);
}

bool ta_intl_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_native_arguments args = invocation->args;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    const ta_intl_constructor_entry *entry = ta_intl_constructor_at(id);
    if (entry) {
        /* A call without new: NumberFormat, DateTimeFormat and Collator construct, new.target the
         * constructor itself; the others refuse. */
        if (!entry->callable) return ta_language_error(state, TA_ERROR_TYPEERROR, "Intl constructor requires 'new'");
        /* Its new target the constructor itself; a park for the host's data makes the call itself again. */
        ta_native_invocation construction = {invocation->method, invocation->method, args};
        if (!ta_intl_construct_call(state, &(ta_intl_call){&construction, true, args, 0, TA_INTL_DATES_ANY, {0}, invocation})) return false;
        return id == TA_NATIVE_INTL_COLLATOR || ta_intl_chain(state, &(ta_intl_call){invocation, false, args, id, TA_INTL_DATES_ANY, {0}, NULL});
    }
    if (id == TA_NATIVE_INTL_NUMBERFORMAT_FORMAT || id == TA_NATIVE_INTL_NUMBERFORMAT_RESOLVEDOPTIONS ||
        id == TA_NATIVE_INTL_DATETIMEFORMAT_FORMAT || id == TA_NATIVE_INTL_DATETIMEFORMAT_RESOLVEDOPTIONS) {
        uint32_t constructor = id <= TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT ? TA_NATIVE_INTL_NUMBERFORMAT : TA_NATIVE_INTL_DATETIMEFORMAT;
        ta_binary64 receiver;
        if (!ta_intl_unwrap(state, &(ta_intl_call){invocation, false, args, constructor, TA_INTL_DATES_ANY, {0}, NULL}, &receiver)) return false;
        ta_native_invocation unwrapped = {receiver, invocation->method, args};
        return constructor == TA_NATIVE_INTL_NUMBERFORMAT ? ta_intl_number_method(state, &unwrapped) : ta_intl_date_method(state, &unwrapped);
    }
    switch (id) {
        case TA_NATIVE_INTL_NUMBERFORMAT_SUPPORTEDLOCALESOF: case TA_NATIVE_INTL_PLURALRULES_SUPPORTEDLOCALESOF:
        case TA_NATIVE_INTL_DATETIMEFORMAT_SUPPORTEDLOCALESOF: case TA_NATIVE_INTL_COLLATOR_SUPPORTEDLOCALESOF:
        case TA_NATIVE_INTL_LISTFORMAT_SUPPORTEDLOCALESOF: case TA_NATIVE_INTL_RELATIVETIMEFORMAT_SUPPORTEDLOCALESOF:
        case TA_NATIVE_INTL_DISPLAYNAMES_SUPPORTEDLOCALESOF: case TA_NATIVE_INTL_DURATIONFORMAT_SUPPORTEDLOCALESOF:
        case TA_NATIVE_INTL_SEGMENTER_SUPPORTEDLOCALESOF:
            return ta_intl_supported_locales(state, &(ta_intl_call){invocation, false, invocation->args, 0, TA_INTL_DATES_ANY, {0}, NULL});
        case TA_NATIVE_INTL_GETCANONICALLOCALES: {
            ta_intl_list list;
            return ta_intl_locale_list(state, first, &list) && ta_intl_push_list(state, &list);
        }
        case TA_NATIVE_INTL_SUPPORTEDVALUESOF: return ta_intl_supported_values(state, first);
        case TA_NATIVE_INTL_LOCALE_DATA: { /* The loader ta_intl_zone_rules calls: the host's answer for the tag it is called on. */
            ta_intl_text tag = ta_intl_new_text(state);
            ta_binary64 data;
            if (ta_tag_kind(invocation->receiver.bits) != TA_STRING || !ta_intl_ascii(state, invocation->receiver, &tag))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_intl_call call = {invocation, false, args, 0, TA_INTL_DATES_ANY, {0}, NULL};
            return ta_intl_host_data(state, &(ta_intl_ask){&call, ta_intl_bytes(&tag)}, &data) && ta_push_slot(state, data);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_TOLOCALESTRING: /* Only Array's visitor runs it (native.c), linked by its name. */
            return ta_unsupported(state, "a typed array's toLocaleString in a program that does not name it");
        default: break;
    }
    if (id >= TA_NATIVE_INTL_LOCALE_TOSTRING && id <= TA_NATIVE_INTL_LOCALE_VARIANTS) return ta_intl_locale_method(state, id, invocation->receiver);
    if (id >= TA_NATIVE_INTL_LOCALE_GETCALENDARS && id <= TA_NATIVE_INTL_LOCALE_GETWEEKINFO) {
        ta_intl_locale locale;
        return ta_intl_this_locale(state, invocation->receiver, &locale) &&
            ta_intl_locale_info(state, &(ta_intl_info_request){invocation, &locale});
    }
    if (id >= TA_NATIVE_INTL_NUMBERFORMAT_FORMAT && id <= TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT) return ta_intl_number_method(state, invocation);
    if (id >= TA_NATIVE_INTL_PLURALRULES_SELECT && id <= TA_NATIVE_INTL_PLURALRULES_RESOLVEDOPTIONS) return ta_intl_plural_method(state, invocation);
    if (id >= TA_NATIVE_INTL_DATETIMEFORMAT_FORMAT && id <= TA_NATIVE_INTL_DATETIMEFORMAT_BOUNDFORMAT) return ta_intl_date_method(state, invocation);
    if (id >= TA_NATIVE_INTL_COLLATOR_COMPARE && id <= TA_NATIVE_INTL_COLLATOR_BOUNDCOMPARE) return ta_intl_collator_method(state, invocation);
    if (id >= TA_NATIVE_INTL_LISTFORMAT_FORMAT && id <= TA_NATIVE_INTL_LISTFORMAT_RESOLVEDOPTIONS) return ta_intl_list_method(state, invocation);
    if (id >= TA_NATIVE_INTL_RELATIVETIMEFORMAT_FORMAT && id <= TA_NATIVE_INTL_RELATIVETIMEFORMAT_RESOLVEDOPTIONS) return ta_intl_relative_method(state, invocation);
    if (id >= TA_NATIVE_INTL_DISPLAYNAMES_OF && id <= TA_NATIVE_INTL_DISPLAYNAMES_RESOLVEDOPTIONS) return ta_intl_display_method(state, invocation);
    if (id >= TA_NATIVE_INTL_DURATIONFORMAT_FORMAT && id <= TA_NATIVE_INTL_DURATIONFORMAT_RESOLVEDOPTIONS) return ta_intl_duration_method(state, invocation);
    if (id >= TA_NATIVE_INTL_SEGMENTER_SEGMENT && id <= TA_NATIVE_INTL_SEGMENT_ITERATOR_NEXT) return ta_intl_segmenter_method(state, invocation);
    if (ta_intl_routed(id)) return ta_intl_locale_sensitive(state, invocation);
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}
