/* Intl.DisplayNames (ECMA-402 12): the name of a language, region, script, currency, calendar or
 * date field in a locale's words. Names come from the locale data's "names" section
 * ("language.en-GB": "British English", "region.US.short": "US"), and a currency's from
 * "number" ("currency.EUR.name"), which a host gives whole. A language is named as ICU names it:
 * in the dialect display, the name of the language with its script or region when the locale
 * has one ("British English"), then the names of the subtags left, in the locale's pattern
 * ("English (Latin, United States)"). */
#include "intl-builtin.h"

/* A DisplayNames' slots after the kind and the locale: its data, style, type, fallback and
 * languageDisplay. */
enum { TA_DN_DATA = TA_INTL_SLOT_LOCALE + 1, TA_DN_STYLE, TA_DN_TYPE, TA_DN_FALLBACK, TA_DN_LANGUAGE_DISPLAY, TA_DN_SLOTS };

static const char *const ta_dn_styles[] = {"long", "short", "narrow", NULL};
static const char *const ta_dn_types[] = {"language", "region", "script", "currency", "calendar", "dateTimeField", NULL};
enum { TA_DN_LANGUAGE, TA_DN_REGION, TA_DN_SCRIPT, TA_DN_CURRENCY, TA_DN_CALENDAR, TA_DN_FIELD, TA_DN_UNSET };
static const char *const ta_dn_fallbacks[] = {"code", "none", NULL};
static const char *const ta_dn_language_displays[] = {"dialect", "standard", NULL};
static const char *const ta_dn_matchers[] = {"lookup", "best fit", NULL};
static const char *const ta_dn_fields[] = {"era", "year", "quarter", "month", "weekOfYear", "weekday", "day", "dayPeriod",
                                           "hour", "minute", "second", "timeZoneName", NULL};

/* new Intl.DisplayNames(locales, options) (12.1.1). */
bool ta_intl_display_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher;
    if (!ta_intl_options_object(state, &options, false) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_dn_matchers}, &matcher)) return false;
    ta_intl_resolved resolved;
    unsigned style, type, fallback, language_display;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "style", ta_dn_styles}, 0}, &style) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "type", ta_dn_types}, TA_DN_UNSET}, &type)) return false;
    if (type == TA_DN_UNSET) return ta_language_error(state, TA_ERROR_TYPEERROR, "Intl.DisplayNames needs a type");
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "fallback", ta_dn_fallbacks}, 0}, &fallback) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "languageDisplay", ta_dn_language_displays}, 0}, &language_display))
        return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_DISPLAYNAMES)) || !ta_ascii_value(state, resolved.locale) ||
        !ta_push_slot(state, resolved.data) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, style)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, type)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, fallback)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, language_display))) return false;
    return ta_intl_object(state, prototype, TA_DN_SLOTS);
}

static unsigned ta_dn_slot(const uint64_t *slots, unsigned slot) { return (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[slot]}); }

/* A name in the data: section "names" (or "number" for a currency), its key the parts joined by
 * dots; with short, the key's .short alternative first. Empty units when the data has neither. */
typedef struct { const uint64_t *slots; const char *section; ta_bytes kind, code; const char *last; } ta_dn_key;

static bool ta_dn_find(ta_tinyscript_executor *state, const ta_dn_key *key, ta_bytes *units)
{
    ta_intl_text name = ta_intl_new_text(state);
    ta_intl_append(&name, key->kind);
    if (key->code.length) {
        ta_intl_put(&name, '.');
        ta_intl_append(&name, key->code);
    }
    if (key->last) {
        ta_intl_put(&name, '.');
        ta_intl_append(&name, ta_text(key->last));
    }
    if (name.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_intl_data_text(state, &(ta_intl_data_key){{.bits = key->slots[TA_DN_DATA]}, ta_text(key->section), ta_intl_bytes(&name), true}, units);
}

/* A name of a language, region or script, its short alternative first for the short and narrow
 * styles. */
static bool ta_dn_name(ta_tinyscript_executor *state, const ta_dn_key *key, ta_bytes *units)
{
    *units = (ta_bytes){0};
    if (ta_dn_slot(key->slots, TA_DN_STYLE) != 0) {
        ta_dn_key shorter = *key;
        shorter.last = "short";
        if (!ta_dn_find(state, &shorter, units)) return false;
    }
    return units->length || ta_dn_find(state, key, units);
}

/* Appends ASCII as UTF-16 units. */
static void ta_dn_put_ascii(ta_intl_text *out, ta_bytes ascii)
{
    for (size_t i = 0; i < ascii.length; ++i) ta_intl_put_unit(out, ascii.data[i]);
}

/* A pattern with {0} and {1} filled. */
typedef struct { ta_bytes pattern, first, second; } ta_dn_fill;

static void ta_dn_fill_pattern(ta_intl_text *out, const ta_dn_fill *fill)
{
    ta_bytes pattern = fill->pattern;
    for (size_t i = 0; i < pattern.length; i += 2) {
        if (i + 6 <= pattern.length && pattern.data[i] == '{' && !pattern.data[i + 1] && pattern.data[i + 4] == '}' && !pattern.data[i + 5] &&
            (pattern.data[i + 2] == '0' || pattern.data[i + 2] == '1')) {
            ta_intl_append(out, pattern.data[i + 2] == '0' ? fill->first : fill->second);
            i += 4;
            continue;
        }
        ta_intl_append(out, (ta_bytes){pattern.data + i, 2});
    }
}

/* Writes a subtag in a case: 0 lower, 1 title, 2 upper. */
static void ta_dn_cased(ta_intl_text *out, ta_bytes subtag, unsigned casing)
{
    for (size_t i = 0; i < subtag.length; ++i)
        ta_intl_put(out, casing == 2 || (casing == 1 && i == 0) ? ta_intl_upper(subtag.data[i]) : ta_intl_lower(subtag.data[i]));
}

/* A language's name (12.5.1's language, with ICU's composition), into out; false in *found
 * when the language subtag has no name and the fallback is "none". */
typedef struct { const uint64_t *slots; const ta_intl_locale *locale; bool *found; } ta_dn_language;

static bool ta_dn_language_name(ta_tinyscript_executor *state, const ta_dn_language *request, ta_intl_text *out)
{
    const uint64_t *slots = request->slots;
    const ta_intl_locale *locale = request->locale;
    ta_bytes kind = ta_text("language");
    bool script = locale->script.length != 0, region = locale->region.length != 0;
    ta_bytes name = {0};
    if (ta_dn_slot(slots, TA_DN_LANGUAGE_DISPLAY) == 0 && (script || region)) {
        /* The dialect's own name: language-Script-REGION when both, else the one it has. */
        ta_intl_text code = ta_intl_new_text(state);
        ta_dn_cased(&code, locale->language, 0);
        if (script) ta_intl_put(&code, '-'), ta_dn_cased(&code, locale->script, 1);
        if (region) ta_intl_put(&code, '-'), ta_dn_cased(&code, locale->region, 2);
        if (code.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_dn_name(state, &(ta_dn_key){slots, "names", kind, ta_intl_bytes(&code), NULL}, &name)) return false;
        if (name.length) script = region = false;
    }
    ta_intl_text language = ta_intl_new_text(state);
    if (!name.length) {
        if (!ta_dn_name(state, &(ta_dn_key){slots, "names", kind, locale->language, NULL}, &name)) return false;
        if (!name.length && ta_dn_slot(slots, TA_DN_FALLBACK) == 1) {
            *request->found = false;
            return true;
        }
    }
    if (name.length) ta_intl_append(&language, name);
    else ta_dn_put_ascii(&language, locale->language);
    /* The qualifiers: the script, the region and the variants left, joined by the separator. */
    ta_bytes separator, pattern;
    if (!ta_dn_find(state, &(ta_dn_key){slots, "names", ta_text("separator"), {0}, NULL}, &separator) ||
        !ta_dn_find(state, &(ta_dn_key){slots, "names", ta_text("pattern"), {0}, NULL}, &pattern)) return false;
    ta_intl_text qualifiers = ta_intl_new_text(state);
    for (uint32_t i = 0; i < 2 + locale->variant_count; ++i) {
        ta_bytes subtag = i == 0 ? (script ? locale->script : (ta_bytes){0}) : i == 1 ? (region ? locale->region : (ta_bytes){0}) : locale->variants[i - 2];
        if (!subtag.length) continue;
        ta_intl_text code = ta_intl_new_text(state);
        ta_dn_cased(&code, subtag, i == 0 ? 1 : 2);
        ta_bytes qualifier;
        if (code.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_dn_name(state, &(ta_dn_key){slots, "names", ta_text(i == 0 ? "script" : i == 1 ? "region" : "variant"), ta_intl_bytes(&code), NULL}, &qualifier))
            return false;
        ta_intl_text text = ta_intl_new_text(state);
        if (qualifier.length) ta_intl_append(&text, qualifier);
        else ta_dn_put_ascii(&text, ta_intl_bytes(&code));
        if (!qualifiers.length) qualifiers = text;
        else {
            ta_intl_text joined = ta_intl_new_text(state);
            ta_dn_fill_pattern(&joined, &(ta_dn_fill){separator, ta_intl_bytes(&qualifiers), ta_intl_bytes(&text)});
            qualifiers = joined;
        }
    }
    if (!qualifiers.length) ta_intl_append(out, ta_intl_bytes(&language));
    else ta_dn_fill_pattern(out, &(ta_dn_fill){pattern, ta_intl_bytes(&language), ta_intl_bytes(&qualifiers)});
    *request->found = true;
    return !out->failed && !qualifiers.failed && !language.failed ? true : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Whether text is alphanum{3,8} ("-" alphanum{3,8})*, the type production. */
static bool ta_dn_type_sequence(ta_bytes text)
{
    size_t run = 0;
    for (size_t i = 0; i <= text.length; ++i) {
        if (i == text.length || text.data[i] == '-') {
            if (run < 3 || run > 8) return false;
            run = 0;
            continue;
        }
        uint8_t c = ta_intl_lower(text.data[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
        ++run;
    }
    return true;
}

/* of(code) (12.3.3): CanonicalCodeForDisplayNames, then the name, or the code (fallback "code"),
 * or undefined. */
static bool ta_dn_of(ta_tinyscript_executor *state, const uint64_t *slots, ta_binary64 value)
{
    ta_binary64 string;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_to_string(state, value, &string) || !ta_intl_ascii(state, string, &text)) return false;
    ta_bytes code = ta_intl_bytes(&text);
    unsigned type = ta_dn_slot(slots, TA_DN_TYPE), style = ta_dn_slot(slots, TA_DN_STYLE);
    ta_intl_text canonical = ta_intl_new_text(state), name = ta_intl_new_text(state);
    ta_bytes found = {0};
    switch (type) {
        case TA_DN_LANGUAGE: {
            ta_intl_locale locale;
            ta_intl_tag_status status = ta_intl_parse(ta_heap_arena(state), code, &locale);
            if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (status != TA_INTL_TAG_OK || locale.has_unicode || locale.has_transform || locale.extension_count || locale.private_use.length)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid language code");
            if (ta_intl_canonicalize(ta_heap_arena(state), &locale) != TA_INTL_TAG_OK) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_intl_write_locale(&canonical, &(ta_intl_write){&locale, true});
            bool named;
            if (!ta_dn_language_name(state, &(ta_dn_language){slots, &locale, &named}, &name)) return false;
            if (named) return ta_intl_units_value(state, ta_intl_bytes(&name));
            break;
        }
        case TA_DN_REGION: case TA_DN_SCRIPT: case TA_DN_CURRENCY: {
            for (size_t i = 0; i < code.length; ++i) text.data[i] = ta_intl_lower(text.data[i]);
            bool valid = type == TA_DN_REGION ? (code.length == 2 && ta_intl_alpha(code)) || (code.length == 3 && ta_intl_digits(code)) :
                         type == TA_DN_SCRIPT ? code.length == 4 && ta_intl_alpha(code) : code.length == 3 && ta_intl_alpha(code);
            if (!valid) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid code");
            ta_dn_cased(&canonical, code, type == TA_DN_SCRIPT ? 1 : 2);
            if (canonical.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (type == TA_DN_CURRENCY) {
                if (!ta_dn_find(state, &(ta_dn_key){slots, "number", ta_text("currency"), ta_intl_bytes(&canonical), "name"}, &found)) return false;
            } else if (!ta_dn_name(state, &(ta_dn_key){slots, "names", ta_text(ta_dn_types[type]), ta_intl_bytes(&canonical), NULL}, &found))
                return false;
            break;
        }
        case TA_DN_CALENDAR:
            if (!ta_dn_type_sequence(code)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid calendar code");
            ta_dn_cased(&canonical, code, 0);
            if (canonical.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (!ta_dn_find(state, &(ta_dn_key){slots, "names", ta_text("calendar"), ta_intl_bytes(&canonical), NULL}, &found)) return false;
            break;
        default: {
            bool valid = false;
            for (unsigned i = 0; ta_dn_fields[i]; ++i) valid = valid || ta_equal(code, ta_text(ta_dn_fields[i]));
            if (!valid) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid dateTimeField code");
            ta_intl_append(&canonical, code);
            if (!ta_dn_find(state, &(ta_dn_key){slots, "names", ta_text("field"), code, ta_dn_styles[style]}, &found)) return false;
            break;
        }
    }
    if (found.length) return ta_intl_units_value(state, found);
    if (ta_dn_slot(slots, TA_DN_FALLBACK) == 1) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    return ta_ascii_value(state, ta_intl_bytes(&canonical));
}

bool ta_intl_display_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_DISPLAYNAMES);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.DisplayNames");
    if (id == TA_NATIVE_INTL_DISPLAYNAMES_OF) return ta_dn_of(state, slots, invocation->args.count ? invocation->args.values[0] : ta_pack_value(TA_VOID, 0));
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    unsigned type = ta_dn_slot(slots, TA_DN_TYPE);
    if (!ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}) || !ta_intl_put_top(state, handle, "locale") ||
        !ta_ascii_value(state, ta_text(ta_dn_styles[ta_dn_slot(slots, TA_DN_STYLE)])) || !ta_intl_put_top(state, handle, "style") ||
        !ta_ascii_value(state, ta_text(ta_dn_types[type])) || !ta_intl_put_top(state, handle, "type") ||
        !ta_ascii_value(state, ta_text(ta_dn_fallbacks[ta_dn_slot(slots, TA_DN_FALLBACK)])) || !ta_intl_put_top(state, handle, "fallback"))
        return false;
    if (type == TA_DN_LANGUAGE &&
        (!ta_ascii_value(state, ta_text(ta_dn_language_displays[ta_dn_slot(slots, TA_DN_LANGUAGE_DISPLAY)])) ||
         !ta_intl_put_top(state, handle, "languageDisplay"))) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}
