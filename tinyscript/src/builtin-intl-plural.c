/* Intl.PluralRules (ECMA-402 17): a number's plural category in a locale's CLDR rules, cardinal or
 * ordinal, after the digit options round it; and the category NumberFormat looks its compact
 * patterns and currency names up by. The rules come from the locale data's "plural" section
 * ("cardinal.one": "i = 1 and v = 0"), which a host gives whole; intl-number.c evaluates them. */
#include "intl-builtin.h"

/* A PluralRules' slots after the kind and the locale: its data, type, notation, then the digit
 * options (TA_INTL_DIGIT_*). */
enum { TA_PR_DATA = TA_INTL_SLOT_LOCALE + 1, TA_PR_TYPE, TA_PR_NOTATION, TA_PR_COMPACT_DISPLAY, TA_PR_DIGITS, TA_PR_SLOTS = TA_PR_DIGITS + TA_INTL_DIGIT_SLOTS };

static const char *const ta_pr_types[] = {"cardinal", "ordinal", NULL};
static const char *const ta_pr_notations[] = {"standard", "scientific", "engineering", "compact", NULL};
static const char *const ta_pr_compact_displays[] = {"short", "long", NULL};
static const char *const ta_pr_matchers[] = {"lookup", "best fit", NULL};
/* The categories in the order resolvedOptions lists them, "other" last (17.3.4). */
static const char *const ta_pr_categories[] = {"zero", "one", "two", "few", "many", "other"};
enum { TA_PR_CATEGORY_COUNT = sizeof ta_pr_categories / sizeof ta_pr_categories[0] };

/* A category's rule, ASCII, empty when the locale has none. */
typedef struct { ta_binary64 data; bool ordinal; const char *category; } ta_pr_rule;

static bool ta_pr_rule_text(ta_tinyscript_executor *state, const ta_pr_rule *rule, ta_bytes *ascii)
{
    ta_intl_text key = ta_intl_new_text(state);
    ta_intl_append(&key, ta_text(rule->ordinal ? "ordinal." : "cardinal."));
    ta_intl_append(&key, ta_text(rule->category));
    ta_bytes units;
    if (key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_intl_data_text(state, &(ta_intl_data_key){rule->data, ta_text("plural"), ta_intl_bytes(&key), true}, &units)) return false;
    uint8_t *text = ta_allocate(ta_heap_arena(state), units.length / 2 + 1, 1);
    if (!text) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < units.length / 2; ++i) text[i] = units.data[2 * i + 1] ? '?' : units.data[2 * i];
    *ascii = (ta_bytes){text, units.length / 2};
    return true;
}

bool ta_intl_plural_category(ta_tinyscript_executor *state, const ta_intl_plural_query *query, const char **category)
{
    ta_intl_plural_operands operands = {query->number->integer, query->number->fraction, query->exponent};
    *category = "other";
    for (unsigned i = 0; i + 1 < TA_PR_CATEGORY_COUNT; ++i) {
        ta_bytes rule;
        if (!ta_pr_rule_text(state, &(ta_pr_rule){query->data, query->ordinal, ta_pr_categories[i]}, &rule)) return false;
        if (ta_intl_plural_matches(rule, &operands)) {
            *category = ta_pr_categories[i];
            return true;
        }
    }
    return true;
}

/* new Intl.PluralRules(locales, options) (17.1.1, InitializePluralRules). */
bool ta_intl_plural_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher;
    unsigned type, notation, compact_display;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_pr_matchers}, &matcher) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "type", ta_pr_types}, 0}, &type) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "notation", ta_pr_notations}, 0}, &notation) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "compactDisplay", ta_pr_compact_displays}, 0}, &compact_display))
        return false;
    double digits[TA_INTL_DIGIT_SLOTS];
    if (!ta_intl_digit_options(state, &(ta_intl_digit_request){options, 0, 3, notation == 3}, digits)) return false;
    ta_intl_resolved resolved;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved)) return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_PLURALRULES)) || !ta_ascii_value(state, resolved.locale) ||
        !ta_push_slot(state, resolved.data) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, type)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, notation)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, compact_display))) return false;
    for (unsigned i = 0; i < TA_INTL_DIGIT_SLOTS; ++i)
        if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, digits[i]))) return false;
    return ta_intl_object(state, prototype, TA_PR_SLOTS);
}

/* A value rounded at an exponent as the digits of the whole value, which the rules' operands other
 * than e read (UTS 35: 1.5c6 has i = 1500000). */
static bool ta_pr_unscaled(ta_tinyscript_executor *state, const ta_intl_scaled *scaled, ta_intl_rounded *out)
{
    ta_bytes integer = scaled->rounded.integer, fraction = scaled->rounded.fraction;
    int64_t point = (int64_t)integer.length + scaled->exponent, total = (int64_t)(integer.length + fraction.length);
    int64_t integer_length = point > 0 ? point : 1, fraction_length = total - point > 0 ? total - point : 0;
    uint8_t *digits = ta_allocate(ta_heap_arena(state), (size_t)(integer_length + fraction_length), 1);
    if (!digits) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* Digit k of the whole value, counted from its point: past either end of the rounded digits, 0. */
    for (int64_t k = -integer_length; k < fraction_length; ++k) {
        int64_t at = point + k;
        uint8_t digit = at < 0 || at >= total ? '0' : at < (int64_t)integer.length ? integer.data[at] : fraction.data[at - (int64_t)integer.length];
        digits[k + integer_length] = digit;
    }
    *out = (ta_intl_rounded){{digits, (size_t)integer_length}, {digits + integer_length, (size_t)fraction_length}};
    return true;
}

/* ResolvePlural (17.5.3): the value rounded by the digit options, then its category. */
typedef struct { const uint64_t *slots; ta_binary64 value; } ta_pr_select;

static bool ta_pr_resolve(ta_tinyscript_executor *state, const ta_pr_select *select, const char **category)
{
    double number;
    if (!ta_require_number(state, select->value, &number)) return false;
    ta_intl_decimal decimal;
    if (!ta_intl_numeric_value(state, ta_pack_value(TA_NUMBER, number), &decimal)) return false;
    *category = "other";
    if (decimal.special != TA_INTL_FINITE) return true;
    /* Rounded at the notation's exponent, which the rules read as their operand e. */
    ta_binary64 data = {.bits = select->slots[TA_PR_DATA]};
    unsigned notation = (unsigned)ta_unpack_scalar((ta_binary64){.bits = select->slots[TA_PR_NOTATION]});
    bool long_display = ta_unpack_scalar((ta_binary64){.bits = select->slots[TA_PR_COMPACT_DISPLAY]}) == 1;
    ta_intl_scaled scaled;
    if (!ta_intl_scale(state, &(ta_intl_scale_query){data, &decimal, select->slots + TA_PR_DIGITS, (uint8_t)notation,
                                                     ta_text(long_display ? "long" : "short")}, &scaled)) return false;
    ta_intl_rounded whole;
    if (!ta_pr_unscaled(state, &scaled, &whole)) return false;
    bool ordinal = ta_unpack_scalar((ta_binary64){.bits = select->slots[TA_PR_TYPE]}) == 1;
    return ta_intl_plural_category(state, &(ta_intl_plural_query){data, &whole, scaled.exponent, ordinal}, category);
}

/* resolvedOptions (17.3.4). */
static bool ta_pr_resolved_options(ta_tinyscript_executor *state, const uint64_t *slots)
{
    ta_binary64 data = {.bits = slots[TA_PR_DATA]};
    bool ordinal = ta_unpack_scalar((ta_binary64){.bits = slots[TA_PR_TYPE]}) == 1;
    /* The categories the locale has, as an array. */
    uint32_t count = 0;
    for (unsigned i = 0; i < TA_PR_CATEGORY_COUNT; ++i) {
        ta_bytes rule = ta_text("");
        if (i + 1 < TA_PR_CATEGORY_COUNT && !ta_pr_rule_text(state, &(ta_pr_rule){data, ordinal, ta_pr_categories[i]}, &rule)) return false;
        if (i + 1 < TA_PR_CATEGORY_COUNT && !rule.length) continue;
        if (!ta_ascii_value(state, ta_text(ta_pr_categories[i]))) return false;
        ++count;
    }
    if (!ta_intl_array_of(state, count)) return false;
    ta_binary64 categories = ta_pop_slot(state);
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    double digit[TA_INTL_DIGIT_SLOTS];
    for (unsigned i = 0; i < TA_INTL_DIGIT_SLOTS; ++i) digit[i] = ta_unpack_scalar((ta_binary64){.bits = slots[TA_PR_DIGITS + i]});
    unsigned type = (unsigned)digit[TA_INTL_DIGIT_TYPE], notation = (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_PR_NOTATION]});
    bool fraction = type != TA_INTL_ROUND_SIGNIFICANT, significant = type != TA_INTL_ROUND_FRACTION;
    typedef struct { const char *name; ta_binary64 value; const char *text; bool shown; } ta_pr_field;
    const ta_pr_field fields[] = {
        {"locale", {.bits = slots[TA_INTL_SLOT_LOCALE]}, NULL, true}, {"type", {0}, ta_pr_types[ordinal], true},
        {"notation", {0}, ta_pr_notations[notation], true},
        {"compactDisplay", {0}, ta_pr_compact_displays[(unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_PR_COMPACT_DISPLAY]})], notation == 3},
        {"minimumIntegerDigits", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_MIN_INTEGER]), NULL, true},
        {"minimumFractionDigits", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_MIN_FRACTION]), NULL, fraction},
        {"maximumFractionDigits", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_MAX_FRACTION]), NULL, fraction},
        {"minimumSignificantDigits", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_MIN_SIGNIFICANT]), NULL, significant},
        {"maximumSignificantDigits", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_MAX_SIGNIFICANT]), NULL, significant},
        {"pluralCategories", categories, NULL, true},
        {"roundingIncrement", ta_pack_value(TA_NUMBER, digit[TA_INTL_DIGIT_INCREMENT]), NULL, true},
        {"roundingMode", {0}, ta_intl_rounding_modes[(unsigned)digit[TA_INTL_DIGIT_MODE]], true},
        {"roundingPriority", {0}, ta_intl_rounding_priorities[(unsigned)digit[TA_INTL_DIGIT_PRIORITY]], true},
        {"trailingZeroDisplay", {0}, ta_intl_trailing_zeros[(unsigned)digit[TA_INTL_DIGIT_TRAILING]], true},
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        const ta_pr_field *field = &fields[i];
        if (!field->shown) continue;
        ta_binary64 value = field->value;
        if (field->text) {
            if (!ta_ascii_value(state, ta_text(field->text))) return false;
            value = ta_pop_slot(state);
        }
        ta_key key;
        if (!ta_ascii_value(state, ta_text(field->name)) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits})) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_intl_plural_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_PLURALRULES);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.PluralRules");
    ta_native_arguments args = invocation->args;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), second = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    const char *category;
    switch (id) {
        case TA_NATIVE_INTL_PLURALRULES_SELECT:
            return ta_pr_resolve(state, &(ta_pr_select){slots, first}, &category) && ta_ascii_value(state, ta_text(category));
        case TA_NATIVE_INTL_PLURALRULES_SELECTRANGE: {
            /* ResolvePluralRange (17.5.5): both numbers checked, then CLDR's plural range of the
             * two categories ("range.one.other"), "other" for a pair it does not list. */
            if (ta_tag_kind(first.bits) == TA_VOID || ta_tag_kind(second.bits) == TA_VOID)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "start and end are required in selectRange");
            double start, end;
            if (!ta_require_number(state, first, &start) || !ta_require_number(state, second, &end)) return false;
            if (start != start || end != end) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid number in selectRange");
            const char *start_category;
            if (!ta_pr_resolve(state, &(ta_pr_select){slots, ta_pack_value(TA_NUMBER, start)}, &start_category) ||
                !ta_pr_resolve(state, &(ta_pr_select){slots, ta_pack_value(TA_NUMBER, end)}, &category)) return false;
            ta_intl_text key = ta_intl_new_text(state);
            ta_intl_append(&key, ta_text("range."));
            ta_intl_append(&key, ta_text(start_category));
            ta_intl_append(&key, ta_text("."));
            ta_intl_append(&key, ta_text(category));
            if (key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_bytes range;
            ta_binary64 data = {.bits = slots[TA_PR_DATA]};
            if (!ta_intl_data_text(state, &(ta_intl_data_key){data, ta_text("plural"), ta_intl_bytes(&key), true}, &range)) return false;
            return range.length ? ta_intl_units_value(state, range) : ta_ascii_value(state, ta_text("other"));
        }
        case TA_NATIVE_INTL_PLURALRULES_RESOLVEDOPTIONS: return ta_pr_resolved_options(state, slots);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
