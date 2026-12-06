/* ECMA-402's Intl (d-intrinsic-families): the Intl namespace, which the intrinsic global holds only
 * when the program can reach it (TA_FAMILY_INTL), its constructors and their prototypes, made at
 * their first use in the session, and the operations they share: CanonicalizeLocaleList, options,
 * and the locale negotiation. Locale identifiers themselves are intl-locale.c's.
 *
 * An Intl object is a boxed record of brand TA_BRAND_INTL whose primitive is the array of its
 * internal slots, the first its kind (ta_intl_kind). Natives call no guest code: an option read
 * through a getter, and a locale whose ToString would run guest code, are refused. */
#include "builtin.h"
#include "intl.h"

typedef enum { TA_INTL_KIND_LOCALE = 1 } ta_intl_kind;
/* An Intl.Locale's slots: its kind, then its identifier, canonical, as a String. */
enum { TA_INTL_SLOT_KIND, TA_INTL_SLOT_LOCALE, TA_INTL_LOCALE_SLOTS };

/* A list of canonical tags in the heap arena (CanonicalizeLocaleList's result). */
typedef struct { ta_bytes *tags; uint32_t count; } ta_intl_list;

static ta_intl_text ta_intl_new_text(ta_tinyscript_executor *state)
{
    return (ta_intl_text){.arena = ta_heap_arena(state)};
}

/* A String's text as ASCII into out: a unit past ASCII becomes 0x80, which no subtag grammar takes. */
static bool ta_intl_ascii(ta_tinyscript_executor *state, ta_binary64 string, ta_intl_text *out)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (size_t i = 0; i + 1 < view.units.length; i += 2)
        ta_intl_put(out, view.units.data[i + 1] || view.units.data[i] >= 0x80 ? 0x80 : view.units.data[i]);
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The slots of an Intl object of the kind, or NULL. */
static uint64_t *ta_intl_slots(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_kind kind)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_INTL) return NULL;
    ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array || !array->elements.dense || !array->elements.size) return NULL;
    uint64_t *slots = array->elements.values;
    return ta_unpack_scalar((ta_binary64){.bits = slots[TA_INTL_SLOT_KIND]}) == (double)kind ? slots : NULL;
}

/* Replaces the top count values with an array of them. */
static bool ta_intl_array_of(ta_tinyscript_executor *state, uint32_t count)
{
    uint32_t base = ta_stack_depth(state) - count;
    if (!ta_array_from_arguments(state, (ta_native_arguments){ta_stack_at(state, base), count}, false)) return false;
    ta_binary64 array = ta_pop_slot(state);
    ta_drop(state, count);
    return ta_push_slot(state, array);
}

/* A new Intl object over prototype, its slots the top count values, which it replaces. */
static bool ta_intl_object(ta_tinyscript_executor *state, ta_binary64 prototype, uint32_t count)
{
    if (!ta_intl_array_of(state, count)) return false;
    ta_binary64 slots = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), slots)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_INTL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* An option of an options bag: its name, and its allowed values (a NULL-terminated list; NULL for
 * any). */
typedef struct { ta_binary64 options; const char *name; const char *const *values; } ta_intl_option;

/* Get(options, name) for an options bag: a data property's value, or undefined. */
static bool ta_intl_get(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
{
    ta_binary64 object = option->options;
    const char *name = option->name;
    *value = ta_pack_value(TA_VOID, 0);
    if (!ta_object_type(ta_tag_kind(object.bits))) return true;
    ta_key key;
    if (!ta_ascii_value(state, ta_text(name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_binary64 holder = object;
    if (!ta_function_properties(state, &holder)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (ta_tag_kind(holder.bits) == TA_RECORD || ta_tag_kind(holder.bits) == TA_ARRAY) ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) return ta_unsupported(state, "an Intl option read through a getter (a native calls no guest code)");
    value->bits = raw;
    return true;
}

/* ToString of a value an option or a locale holds, as a String value. */
static bool ta_intl_to_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string)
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
static bool ta_intl_locale_list(ta_tinyscript_executor *state, ta_binary64 locales, ta_intl_list *list)
{
    *list = (ta_intl_list){0};
    uint8_t kind = ta_tag_kind(locales.bits);
    if (kind == TA_VOID) return true;
    if (kind == TA_STRING || ta_intl_slots(state, locales, TA_INTL_KIND_LOCALE)) return ta_intl_list_element(state, locales, list);
    if (kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert null to an object");
    if (!ta_object_type(kind)) return true; /* ToObject of a Number, Boolean, Symbol or BigInt: no length. */
    uint64_t length;
    if (!ta_array_like_length(state, locales, &length)) return false;
    for (uint64_t k = 0; k < length; ++k) {
        ta_list_item item = {.receiver = locales, .index = (double)k};
        if (!ta_list_read(state, &item)) return false;
        if (item.present && !ta_intl_list_element(state, item.value, list)) return false;
    }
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
static bool ta_intl_string_option(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value)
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
static bool ta_intl_option_text(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_text *out)
{
    if (!ta_intl_ascii(state, value, out)) return false;
    for (uint32_t i = 0; i < out->length; ++i) out->data[i] = ta_intl_lower(out->data[i]);
    return true;
}

/* ---- Intl.Locale (ECMA-402 14) ---- */

/* type = alphanum{3,8} (sep alphanum{3,8})* (UTS 35's unicode_locale_extensions type). */
static bool ta_intl_type_sequence(ta_bytes text)
{
    size_t start = 0;
    for (size_t i = 0; i <= text.length; ++i) {
        if (i < text.length && text.data[i] != '-') continue;
        if (!ta_intl_subtag((ta_bytes){text.data + start, i - start}, 3, 8)) return false;
        start = i + 1;
    }
    return text.length > 0;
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
};

/* An Intl constructor's description: its prototype's members and its @@toStringTag. */
typedef struct { uint32_t native; const ta_intl_member *members; uint32_t member_count; const char *tag; } ta_intl_constructor_entry;

static const ta_intl_constructor_entry ta_intl_constructors[] = {
    {TA_NATIVE_INTL_LOCALE, ta_intl_locale_members, sizeof ta_intl_locale_members / sizeof ta_intl_locale_members[0], "Intl.Locale"},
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
    static const uint32_t members[] = {TA_NATIVE_INTL_GETCANONICALLOCALES, TA_NATIVE_INTL_SUPPORTEDVALUESOF, TA_NATIVE_INTL_LOCALE};
    for (size_t i = 0; i < sizeof members / sizeof members[0]; ++i)
        if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(members[i]), .value = ta_pack_value(TA_NATIVE, members[i])}))
            return false;
    if (!ta_intl_tag(state, ta_new_record_at(state, handle), "Intl")) return false;
    ta_key name;
    if (!ta_ascii_value(state, ta_text("Intl")) || !ta_property_key(state, ta_pop_slot(state), &name)) return false;
    return ta_hidden_field(state, global, (ta_property_entry){.key = name, .value = ta_pack_value(TA_RECORD, handle)});
}

bool ta_intl_construct(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    if ((uint32_t)invocation->method.bits == TA_NATIVE_INTL_LOCALE) return ta_intl_locale_construct(state, invocation);
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* Intl.supportedValuesOf (ECMA-402 8.3.2): the values this implementation supports for a key. */
static bool ta_intl_supported_values(ta_tinyscript_executor *state, ta_binary64 key)
{
    static const char *const calendars[] = {"gregory", "iso8601", NULL};
    static const char *const collations[] = {NULL};
    static const char *const numbering[] = {"latn", NULL};
    static const char *const zones[] = {"UTC", NULL};
    static const struct { const char *key; const char *const *values; } keys[] = {
        {"calendar", calendars}, {"collation", collations}, {"currency", collations}, {"numberingSystem", numbering},
        {"timeZone", zones}, {"unit", collations},
    };
    ta_binary64 string;
    if (!ta_intl_to_string(state, key, &string)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; ++i) {
        if (!ta_equals_ascii(view.units, ta_text(keys[i].key))) continue;
        uint32_t count = 0;
        for (; keys[i].values[count]; ++count)
            if (!ta_ascii_value(state, ta_text(keys[i].values[count]))) return false;
        return ta_intl_array_of(state, count);
    }
    return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid key for Intl.supportedValuesOf");
}

bool ta_intl_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_native_arguments args = invocation->args;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    if (ta_intl_constructor(id)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Intl.Locale requires 'new'");
    switch (id) {
        case TA_NATIVE_INTL_GETCANONICALLOCALES: {
            ta_intl_list list;
            return ta_intl_locale_list(state, first, &list) && ta_intl_push_list(state, &list);
        }
        case TA_NATIVE_INTL_SUPPORTEDVALUESOF: return ta_intl_supported_values(state, first);
        default: break;
    }
    if (id >= TA_NATIVE_INTL_LOCALE_TOSTRING && id <= TA_NATIVE_INTL_LOCALE_VARIANTS) return ta_intl_locale_method(state, id, invocation->receiver);
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}
