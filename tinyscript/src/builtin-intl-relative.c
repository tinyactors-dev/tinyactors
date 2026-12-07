/* Intl.RelativeTimeFormat (ECMA-402 18): a number of time units before or after now in a locale's
 * words ("in 3 days", "2 hours ago"), or with numeric "auto" the word for a nearby value
 * ("yesterday"). The patterns come from the locale data's "relative" section
 * ("day.long.past.other": "{0} days ago"), which a host gives whole; the number is written by a
 * NumberFormat, and the pattern chosen by the PluralRules, the object holds for its locale. */
#include "intl-builtin.h"

/* A RelativeTimeFormat's slots after the kind and the locale: its data, style, numeric, and its
 * NumberFormat and PluralRules. */
enum { TA_RTF_DATA = TA_INTL_SLOT_LOCALE + 1, TA_RTF_STYLE, TA_RTF_NUMERIC, TA_RTF_NUMBERING, TA_RTF_NUMBER, TA_RTF_PLURAL, TA_RTF_SLOTS };

static const char *const ta_rtf_styles[] = {"long", "short", "narrow", NULL};
static const char *const ta_rtf_numerics[] = {"always", "auto", NULL};
static const char *const ta_rtf_matchers[] = {"lookup", "best fit", NULL};
static const char *const ta_rtf_units[] = {"second", "minute", "hour", "day", "week", "month", "quarter", "year", NULL};

/* new Intl.RelativeTimeFormat(locales, options) (18.1.1). */
bool ta_intl_relative_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher, numbering_option;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_rtf_matchers}, &matcher) ||
        !ta_intl_type_option(state, &(ta_intl_option){options, "numberingSystem", NULL}, &numbering_option)) return false;
    ta_intl_resolved resolved;
    unsigned style, numeric;
    ta_bytes numbering;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_numbering_locale(state, &(ta_intl_numbering_query){&resolved, numbering_option}, &numbering) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "style", ta_rtf_styles}, 0}, &style) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "numeric", ta_rtf_numerics}, 0}, &numeric)) return false;
    /* The NumberFormat (in the numbering system chosen) and PluralRules of the resolved locale,
     * whose data the session has cached. */
    ta_binary64 locale = ta_pop_slot(state), inner_options = ta_pack_value(TA_VOID, 0);
    if (numbering.length) {
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        if (!ta_ascii_value(state, numbering) || !ta_intl_put_top(state, handle, "numberingSystem")) return false;
        inner_options = ta_pack_value(TA_RECORD, handle);
    }
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_RELATIVETIMEFORMAT)) || !ta_push_slot(state, locale) ||
        !ta_push_slot(state, resolved.data) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, style)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, numeric)) || !ta_ascii_value(state, numbering.length ? numbering : ta_text("latn")))
        return false;
    ta_binary64 arguments[2] = {locale, inner_options};
    ta_intl_call inner = {call->invocation, call->construct, {arguments, 2}, TA_NATIVE_INTL_NUMBERFORMAT, TA_INTL_DATES_ANY, {0}, call->original};
    if (!ta_intl_number_construct(state, &inner)) return false;
    inner.args.count = 1;
    inner.constructor = TA_NATIVE_INTL_PLURALRULES;
    if (!ta_intl_plural_construct(state, &inner)) return false;
    return ta_intl_object(state, prototype, TA_RTF_SLOTS);
}

/* A relative time: its value and unit (an index of ta_rtf_units). */
typedef struct { const uint64_t *slots; double value; unsigned unit; } ta_rtf_time;

static unsigned ta_rtf_slot(const uint64_t *slots, unsigned slot) { return (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[slot]}); }

/* The locale's text for a relative time's key after "<unit>.<style>.". */
typedef struct { const ta_rtf_time *time; ta_bytes rest; } ta_rtf_key;

static bool ta_rtf_text(ta_tinyscript_executor *state, const ta_rtf_key *key, ta_bytes *units)
{
    const uint64_t *slots = key->time->slots;
    ta_intl_text name = ta_intl_new_text(state);
    ta_intl_append(&name, ta_text(ta_rtf_units[key->time->unit]));
    ta_intl_put(&name, '.');
    ta_intl_append(&name, ta_text(ta_rtf_styles[ta_rtf_slot(slots, TA_RTF_STYLE)]));
    ta_intl_put(&name, '.');
    ta_intl_append(&name, key->rest);
    if (name.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_intl_data_text(state, &(ta_intl_data_key){{.bits = slots[TA_RTF_DATA]}, ta_text("relative"), ta_intl_bytes(&name), true}, units);
}

/* SingularRelativeTimeUnit (18.5.1): the unit's index, its plural accepted. */
static bool ta_rtf_unit(ta_tinyscript_executor *state, ta_bytes name, unsigned *unit)
{
    if (name.length > 1 && name.data[name.length - 1] == 's') {
        ta_bytes singular = {name.data, name.length - 1};
        for (unsigned i = 0; ta_rtf_units[i]; ++i)
            if (ta_equal(singular, ta_text(ta_rtf_units[i]))) name = singular;
    }
    for (unsigned i = 0; ta_rtf_units[i]; ++i)
        if (ta_equal(name, ta_text(ta_rtf_units[i]))) { *unit = i; return true; }
    return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid unit argument");
}

/* PartitionRelativeTimePattern (18.5.2): the time's spans into out, each number span marked for
 * the unit (the spans after first). */
static bool ta_rtf_spans(ta_tinyscript_executor *state, const ta_rtf_time *time, ta_intl_output *out)
{
    const uint64_t *slots = time->slots;
    double value = time->value;
    if (ta_rtf_slot(slots, TA_RTF_NUMERIC) == 1 && value == (int32_t)value && value >= -2 && value <= 2) {
        /* ToString(value): -0 is "0". */
        uint8_t digits[2] = {'-', (uint8_t)('0' + (value < 0 ? -value : value))};
        ta_bytes near;
        if (!ta_rtf_text(state, &(ta_rtf_key){time, value < 0 ? (ta_bytes){digits, 2} : (ta_bytes){digits + 1, 1}}, &near)) return false;
        if (near.length) {
            ta_intl_emit(out, TA_INTL_SPAN_LITERAL, near);
            return true;
        }
    }
    bool past = value < 0 || (value == 0 && 1 / value < 0);
    if (past) value = -value;
    /* The plural category, from the PluralRules. */
    ta_binary64 number = ta_pack_value(TA_NUMBER, value);
    if (!ta_intl_plural_method(state, &(ta_native_invocation){{.bits = slots[TA_RTF_PLURAL]}, ta_pack_value(TA_NATIVE, TA_NATIVE_INTL_PLURALRULES_SELECT), {&number, 1}}))
        return false;
    ta_intl_text category = ta_intl_new_text(state), rest = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, ta_pop_slot(state), &category)) return false;
    ta_intl_append(&rest, ta_text(past ? "past." : "future."));
    ta_intl_append(&rest, ta_intl_bytes(&category));
    ta_bytes pattern;
    if (!ta_rtf_text(state, &(ta_rtf_key){time, ta_intl_bytes(&rest)}, &pattern)) return false;
    if (!pattern.length) {
        rest.length = past ? 5 : 7;
        ta_intl_append(&rest, ta_text("other"));
        if (!ta_rtf_text(state, &(ta_rtf_key){time, ta_intl_bytes(&rest)}, &pattern)) return false;
    }
    size_t at = 0;
    while (at + 6 <= pattern.length && !(pattern.data[at] == '{' && !pattern.data[at + 1] && pattern.data[at + 2] == '0' && pattern.data[at + 4] == '}'))
        at += 2;
    if (at + 6 > pattern.length) return ta_language_error(state, TA_ERROR_RANGEERROR, "The locale's relative time pattern has no {0}");
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){pattern.data, at});
    ta_intl_decimal decimal;
    if (!ta_intl_numeric_value(state, number, &decimal)) return false;
    out->source = 1;
    if (!ta_intl_number_spans(state, &(ta_intl_number_job){{.bits = slots[TA_RTF_NUMBER]}, decimal}, out)) return false;
    out->source = 0;
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){pattern.data + at + 6, pattern.length - at - 6});
    return true;
}

/* formatToParts' array: { type, value }, and unit for the number's parts (source 1). */
static bool ta_rtf_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out, unsigned unit)
{
    if (!ta_intl_push_parts(state, out)) return false;
    ta_binary64 array = *ta_stack_at(state, ta_stack_depth(state) - 1);
    for (uint32_t i = 0; i < out->count; ++i) {
        if (out->spans[i].source != 1) continue;
        ta_list_item item = {.receiver = array, .index = i};
        if (!ta_list_read(state, &item) || !ta_ascii_value(state, ta_text(ta_rtf_units[unit])) ||
            !ta_intl_put_top(state, ta_unpack_scalar(item.value), "unit")) return false;
    }
    return true;
}

bool ta_intl_relative_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_RELATIVETIMEFORMAT);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.RelativeTimeFormat");
    if (id == TA_NATIVE_INTL_RELATIVETIMEFORMAT_RESOLVEDOPTIONS) {
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        return ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}) && ta_intl_put_top(state, handle, "locale") &&
            ta_ascii_value(state, ta_text(ta_rtf_styles[ta_rtf_slot(slots, TA_RTF_STYLE)])) && ta_intl_put_top(state, handle, "style") &&
            ta_ascii_value(state, ta_text(ta_rtf_numerics[ta_rtf_slot(slots, TA_RTF_NUMERIC)])) && ta_intl_put_top(state, handle, "numeric") &&
            ta_push_slot(state, (ta_binary64){.bits = slots[TA_RTF_NUMBERING]}) && ta_intl_put_top(state, handle, "numberingSystem") &&
            ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
    }
    ta_native_arguments args = invocation->args;
    ta_rtf_time time = {slots, 0, 0};
    ta_binary64 unit;
    ta_intl_text unit_text = ta_intl_new_text(state);
    if (!ta_require_number(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &time.value) ||
        !ta_intl_to_string(state, args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), &unit) ||
        !ta_intl_ascii(state, unit, &unit_text)) return false;
    if (time.value != time.value || time.value - time.value != 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid value: it must be finite");
    if (!ta_rtf_unit(state, ta_intl_bytes(&unit_text), &time.unit)) return false;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    if (!ta_rtf_spans(state, &time, &out)) return false;
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (id == TA_NATIVE_INTL_RELATIVETIMEFORMAT_FORMATTOPARTS) return ta_rtf_push_parts(state, &out, time.unit);
    return ta_intl_units_value(state, ta_intl_bytes(&out.units));
}
