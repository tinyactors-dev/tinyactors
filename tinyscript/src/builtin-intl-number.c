/* Intl.NumberFormat (ECMA-402 15): its options, resolved into the object's slots at construction,
 * and format, formatToParts, formatRange, formatRangeToParts and resolvedOptions over them. The
 * locale's symbols and patterns come from its data (ta_intl_data_text); the digits and the pattern
 * are intl-number.c's. */
#include "intl-builtin.h"
#include "number.h"

/* A NumberFormat's slots after the kind and the locale: choices are the indexes of their values in
 * the option tables below, the numbering system's index (ta_intl_numbering_at); then the digit
 * options (TA_INTL_DIGIT_*) and the bound format. */
enum {
    TA_NF_DATA = TA_INTL_SLOT_LOCALE + 1, TA_NF_STYLE, TA_NF_CURRENCY, TA_NF_CURRENCY_DISPLAY, TA_NF_CURRENCY_SIGN, TA_NF_UNIT,
    TA_NF_UNIT_DISPLAY, TA_NF_NOTATION, TA_NF_COMPACT_DISPLAY, TA_NF_SIGN_DISPLAY, TA_NF_GROUPING, TA_NF_NUMBERING, TA_NF_DIGITS,
    TA_NF_BOUND_FORMAT = TA_NF_DIGITS + TA_INTL_DIGIT_SLOTS, TA_NF_SLOTS
};

static const char *const ta_nf_styles[] = {"decimal", "percent", "currency", "unit", NULL};
enum { TA_NF_DECIMAL, TA_NF_PERCENT, TA_NF_CURRENCY_STYLE, TA_NF_UNIT_STYLE };
static const char *const ta_nf_currency_displays[] = {"code", "symbol", "narrowSymbol", "name", NULL};
enum { TA_NF_CODE, TA_NF_SYMBOL, TA_NF_NARROW, TA_NF_NAME };
static const char *const ta_nf_currency_signs[] = {"standard", "accounting", NULL};
static const char *const ta_nf_unit_displays[] = {"short", "narrow", "long", NULL};
static const char *const ta_nf_notations[] = {"standard", "scientific", "engineering", "compact", NULL};
enum { TA_NF_STANDARD, TA_NF_SCIENTIFIC, TA_NF_ENGINEERING, TA_NF_COMPACT };
static const char *const ta_nf_compact_displays[] = {"short", "long", NULL};
static const char *const ta_nf_sign_displays[] = {"auto", "never", "always", "exceptZero", "negative", NULL};
enum { TA_NF_SIGN_AUTO, TA_NF_SIGN_NEVER, TA_NF_SIGN_ALWAYS, TA_NF_SIGN_EXCEPT_ZERO, TA_NF_SIGN_NEGATIVE };
/* useGrouping: false, then the strings. */
static const char *const ta_nf_groupings[] = {"false", "min2", "auto", "always", NULL};
enum { TA_NF_GROUP_NONE, TA_NF_GROUP_MIN2, TA_NF_GROUP_AUTO, TA_NF_GROUP_ALWAYS };
/* In ta_intl_rounding_mode's order. */
const char *const ta_intl_rounding_modes[] = {"ceil", "floor", "expand", "trunc", "halfCeil", "halfFloor", "halfExpand", "halfTrunc", "halfEven", NULL};
const char *const ta_intl_rounding_priorities[] = {"auto", "morePrecision", "lessPrecision", NULL};
const char *const ta_intl_trailing_zeros[] = {"auto", "stripIfInteger", NULL};
static const char *const ta_nf_matchers[] = {"lookup", "best fit", NULL};
static const uint16_t ta_nf_increments[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};

/* IsSanctionedSingleUnitIdentifier (ECMA-402 6.6.2). */
const char *const ta_intl_units[] = {
    "acre", "bit", "byte", "celsius", "centimeter", "day", "degree", "fahrenheit", "fluid-ounce", "foot", "gallon", "gigabit",
    "gigabyte", "gram", "hectare", "hour", "inch", "kilobit", "kilobyte", "kilogram", "kilometer", "liter", "megabit", "megabyte",
    "meter", "microsecond", "mile", "mile-scandinavian", "milliliter", "millimeter", "millisecond", "minute", "month", "nanosecond",
    "ounce", "percent", "petabyte", "pound", "second", "stone", "terabit", "terabyte", "week", "yard", "year", NULL,
};

static bool ta_nf_single_unit(ta_bytes unit)
{
    for (size_t i = 0; ta_intl_units[i]; ++i)
        if (ta_equal(unit, ta_text(ta_intl_units[i]))) return true;
    return false;
}

/* IsWellFormedUnitIdentifier (6.6.3): a sanctioned unit, or two joined by "-per-". */
static bool ta_nf_unit_identifier(ta_bytes unit)
{
    if (ta_nf_single_unit(unit)) return true;
    for (size_t i = 0; i + 5 <= unit.length; ++i)
        if (ta_equal((ta_bytes){unit.data + i, 5}, ta_text("-per-")))
            return ta_nf_single_unit((ta_bytes){unit.data, i}) && ta_nf_single_unit((ta_bytes){unit.data + i + 5, unit.length - i - 5});
    return false;
}

static ta_binary64 ta_nf_number(double value) { return ta_pack_value(TA_NUMBER, value); }

/* DefaultNumberOption (9.2.14): undefined is fallback (-1 for none); else ToNumber in range, floored. */
typedef struct { ta_binary64 value; int32_t minimum, maximum, fallback; } ta_nf_default;

static bool ta_nf_default_number(ta_tinyscript_executor *state, const ta_nf_default *option, int32_t *out)
{
    *out = option->fallback;
    if (ta_tag_kind(option->value.bits) == TA_VOID) return true;
    double number;
    if (!ta_require_number(state, option->value, &number)) return false;
    if (number != number || number < option->minimum || number > option->maximum)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Digit option out of range");
    *out = (int32_t)number;
    if (*out > number) --*out;
    return true;
}

/* SetNumberFormatDigitOptions (15.1.3). */
bool ta_intl_digit_options(ta_tinyscript_executor *state, const ta_intl_digit_request *request, double *digits)
{
    ta_binary64 options = request->options;
    int32_t min_integer;
    if (!ta_intl_integer_option(state, &(ta_intl_number_option){options, "minimumIntegerDigits", 1, 21, 1}, &min_integer)) return false;
    ta_binary64 mnfd, mxfd, mnsd, mxsd;
    if (!ta_intl_get(state, &(ta_intl_option){options, "minimumFractionDigits", NULL}, &mnfd) ||
        !ta_intl_get(state, &(ta_intl_option){options, "maximumFractionDigits", NULL}, &mxfd) ||
        !ta_intl_get(state, &(ta_intl_option){options, "minimumSignificantDigits", NULL}, &mnsd) ||
        !ta_intl_get(state, &(ta_intl_option){options, "maximumSignificantDigits", NULL}, &mxsd)) return false;
    int32_t increment;
    if (!ta_intl_integer_option(state, &(ta_intl_number_option){options, "roundingIncrement", 1, 5000, 1}, &increment)) return false;
    bool allowed = false;
    for (size_t i = 0; i < sizeof ta_nf_increments / sizeof ta_nf_increments[0]; ++i) allowed = allowed || ta_nf_increments[i] == increment;
    if (!allowed) return ta_language_error(state, TA_ERROR_RANGEERROR, "roundingIncrement value is out of range");
    unsigned mode, priority, trailing;
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "roundingMode", ta_intl_rounding_modes}, TA_INTL_ROUND_HALF_EXPAND}, &mode) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "roundingPriority", ta_intl_rounding_priorities}, 0}, &priority) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "trailingZeroDisplay", ta_intl_trailing_zeros}, 0}, &trailing))
        return false;
    int32_t min_fraction_default = request->min_fraction_default, max_fraction_default = request->max_fraction_default;
    if (increment != 1) max_fraction_default = min_fraction_default;
    bool has_significant = ta_tag_kind(mnsd.bits) != TA_VOID || ta_tag_kind(mxsd.bits) != TA_VOID;
    bool has_fraction = ta_tag_kind(mnfd.bits) != TA_VOID || ta_tag_kind(mxfd.bits) != TA_VOID;
    bool need_significant = true, need_fraction = true;
    if (priority == 0) {
        need_significant = has_significant;
        if (need_significant || (!has_fraction && request->compact)) need_fraction = false;
    }
    int32_t min_significant = 1, max_significant = 21, min_fraction = min_fraction_default, max_fraction = max_fraction_default;
    if (need_significant && has_significant) {
        if (!ta_nf_default_number(state, &(ta_nf_default){mnsd, 1, 21, 1}, &min_significant) ||
            !ta_nf_default_number(state, &(ta_nf_default){mxsd, min_significant, 21, 21}, &max_significant)) return false;
    }
    if (need_fraction && has_fraction) {
        if (!ta_nf_default_number(state, &(ta_nf_default){mnfd, 0, 100, -1}, &min_fraction) ||
            !ta_nf_default_number(state, &(ta_nf_default){mxfd, 0, 100, -1}, &max_fraction)) return false;
        if (min_fraction < 0) min_fraction = min_fraction_default < max_fraction ? min_fraction_default : max_fraction;
        else if (max_fraction < 0) max_fraction = max_fraction_default > min_fraction ? max_fraction_default : min_fraction;
        else if (min_fraction > max_fraction) return ta_language_error(state, TA_ERROR_RANGEERROR, "maximumFractionDigits is out of range");
    }
    unsigned type;
    if (!need_significant && !need_fraction) {
        min_fraction = max_fraction = 0;
        min_significant = 1;
        max_significant = 2;
        type = TA_INTL_ROUND_MORE;
        priority = 1;
    } else if (priority == 0) type = need_significant ? TA_INTL_ROUND_SIGNIFICANT : TA_INTL_ROUND_FRACTION;
    else type = priority == 1 ? TA_INTL_ROUND_MORE : TA_INTL_ROUND_LESS;
    if (increment != 1) {
        if (type != TA_INTL_ROUND_FRACTION) return ta_language_error(state, TA_ERROR_TYPEERROR, "roundingIncrement requires fraction digit rounding");
        if (max_fraction != min_fraction) return ta_language_error(state, TA_ERROR_RANGEERROR, "roundingIncrement requires equal fraction digits");
    }
    digits[TA_INTL_DIGIT_MODE] = mode;
    digits[TA_INTL_DIGIT_TYPE] = type;
    digits[TA_INTL_DIGIT_PRIORITY] = priority;
    digits[TA_INTL_DIGIT_INCREMENT] = increment;
    digits[TA_INTL_DIGIT_TRAILING] = trailing;
    digits[TA_INTL_DIGIT_MIN_INTEGER] = min_integer;
    digits[TA_INTL_DIGIT_MIN_FRACTION] = min_fraction;
    digits[TA_INTL_DIGIT_MAX_FRACTION] = max_fraction;
    digits[TA_INTL_DIGIT_MIN_SIGNIFICANT] = min_significant;
    digits[TA_INTL_DIGIT_MAX_SIGNIFICANT] = max_significant;
    return true;
}

/* useGrouping's GetBooleanOrStringNumberFormatOption (15.1.15); *grouping holds the fallback on
 * entry. */
static bool ta_nf_grouping(ta_tinyscript_executor *state, ta_binary64 options, unsigned *grouping)
{
    ta_binary64 value;
    if (!ta_intl_get(state, &(ta_intl_option){options, "useGrouping", NULL}, &value)) return false;
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_VOID) return true;
    if (kind == TA_BOOLEAN && (uint32_t)value.bits) { *grouping = TA_NF_GROUP_ALWAYS; return true; }
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    if (ta_pop(state) == 0) { *grouping = TA_NF_GROUP_NONE; return true; }
    ta_binary64 string;
    if (!ta_intl_to_string(state, value, &string)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_equals_ascii(view.units, ta_text("true")) || ta_equals_ascii(view.units, ta_text("false"))) return true;
    for (unsigned i = 1; ta_nf_groupings[i]; ++i)
        if (ta_equals_ascii(view.units, ta_text(ta_nf_groupings[i]))) { *grouping = i; return true; }
    return ta_language_error(state, TA_ERROR_RANGEERROR, "Value out of range for useGrouping");
}

/* An option of a closed set read into a slot. */
typedef struct { ta_binary64 options; const char *name; const char *const *values; unsigned fallback; } ta_nf_choice;

static bool ta_nf_choose(ta_tinyscript_executor *state, const ta_nf_choice *choice, double *slot)
{
    unsigned index;
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){choice->options, choice->name, choice->values}, choice->fallback}, &index))
        return false;
    *slot = index;
    return true;
}

/* An option's String, ASCII, checked by a grammar; undefined stays VOID. */
typedef struct { ta_binary64 options; const char *name; bool (*valid)(ta_bytes); bool upper; } ta_nf_code_option;

static bool ta_nf_currency_code(ta_bytes code)
{
    if (code.length != 3) return false;
    for (size_t i = 0; i < 3; ++i)
        if (!((code.data[i] >= 'a' && code.data[i] <= 'z') || (code.data[i] >= 'A' && code.data[i] <= 'Z'))) return false;
    return true;
}

static bool ta_nf_code(ta_tinyscript_executor *state, const ta_nf_code_option *option, ta_binary64 *value)
{
    if (!ta_intl_string_option(state, &(ta_intl_option){option->options, option->name, NULL}, value)) return false;
    if (ta_tag_kind(value->bits) == TA_VOID) return true;
    ta_intl_text text = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, *value, &text)) return false;
    if (!option->valid(ta_intl_bytes(&text))) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid currency or unit code");
    for (uint32_t i = 0; i < text.length; ++i) text.data[i] = option->upper ? ta_intl_upper(text.data[i]) : ta_intl_lower(text.data[i]);
    if (!ta_ascii_value(state, ta_intl_bytes(&text))) return false;
    *value = ta_pop_slot(state);
    return true;
}

/* new Intl.NumberFormat(locales, options) (15.1.1, InitializeNumberFormat). */
bool ta_intl_number_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), value;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_nf_matchers}, &value) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "numberingSystem", NULL}, &value)) return false;
    if (ta_tag_kind(value.bits) != TA_VOID) {
        ta_intl_text text = ta_intl_new_text(state);
        if (!ta_intl_ascii(state, value, &text)) return false;
        ta_bytes system = ta_intl_bytes(&text);
        bool valid = system.length > 0;
        for (size_t start = 0, i = 0; valid && i <= system.length; ++i)
            if (i == system.length || system.data[i] == '-') {
                valid = ta_intl_subtag((ta_bytes){system.data + start, i - start}, 3, 8);
                start = i + 1;
            }
        if (!valid) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid numberingSystem");
    }
    ta_intl_resolved resolved;
    ta_bytes numbering;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_numbering_locale(state, &(ta_intl_numbering_query){&resolved, value}, &numbering)) return false;
    ta_binary64 locale = ta_pop_slot(state);
    double slots[TA_NF_SLOTS] = {0};
    const ta_intl_numbering *system = ta_intl_numbering_of(numbering.length ? numbering : ta_text("latn"));
    for (size_t i = 0; ta_intl_numbering_at(i); ++i)
        if (ta_intl_numbering_at(i) == system) slots[TA_NF_NUMBERING] = (double)i;
    ta_binary64 currency, unit;
    if (!ta_nf_choose(state, &(ta_nf_choice){options, "style", ta_nf_styles, TA_NF_DECIMAL}, &slots[TA_NF_STYLE]) ||
        !ta_nf_code(state, &(ta_nf_code_option){options, "currency", ta_nf_currency_code, true}, &currency)) return false;
    unsigned style = (unsigned)slots[TA_NF_STYLE];
    /* SetNumberFormatUnitOptions refuses a missing currency before it reads the unit. */
    if (style == TA_NF_CURRENCY_STYLE && ta_tag_kind(currency.bits) == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Currency code is required with currency style");
    if (!ta_nf_choose(state, &(ta_nf_choice){options, "currencyDisplay", ta_nf_currency_displays, TA_NF_SYMBOL}, &slots[TA_NF_CURRENCY_DISPLAY]) ||
        !ta_nf_choose(state, &(ta_nf_choice){options, "currencySign", ta_nf_currency_signs, 0}, &slots[TA_NF_CURRENCY_SIGN]) ||
        !ta_nf_code(state, &(ta_nf_code_option){options, "unit", ta_nf_unit_identifier, false}, &unit)) return false;
    if (style == TA_NF_UNIT_STYLE && ta_tag_kind(unit.bits) == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Unit is required with unit style");
    if (!ta_nf_choose(state, &(ta_nf_choice){options, "unitDisplay", ta_nf_unit_displays, 0}, &slots[TA_NF_UNIT_DISPLAY]) ||
        !ta_nf_choose(state, &(ta_nf_choice){options, "notation", ta_nf_notations, TA_NF_STANDARD}, &slots[TA_NF_NOTATION])) return false;
    int32_t min_fraction_default = 0, max_fraction_default = style == TA_NF_PERCENT ? 0 : 3;
    /* A currency's digits are the defaults in standard notation only. */
    if (style == TA_NF_CURRENCY_STYLE && (unsigned)slots[TA_NF_NOTATION] == TA_NF_STANDARD) {
        ta_intl_text code = ta_intl_new_text(state);
        if (!ta_intl_ascii(state, currency, &code)) return false;
        min_fraction_default = max_fraction_default = (int32_t)ta_intl_currency_digits(ta_intl_bytes(&code));
    }
    bool compact = (unsigned)slots[TA_NF_NOTATION] == TA_NF_COMPACT;
    if (!ta_intl_digit_options(state, &(ta_intl_digit_request){options, min_fraction_default, max_fraction_default, compact}, slots + TA_NF_DIGITS) ||
        !ta_nf_choose(state, &(ta_nf_choice){options, "compactDisplay", ta_nf_compact_displays, 0}, &slots[TA_NF_COMPACT_DISPLAY])) return false;
    unsigned grouping = compact ? TA_NF_GROUP_MIN2 : TA_NF_GROUP_AUTO;
    if (!ta_nf_grouping(state, options, &grouping) ||
        !ta_nf_choose(state, &(ta_nf_choice){options, "signDisplay", ta_nf_sign_displays, TA_NF_SIGN_AUTO}, &slots[TA_NF_SIGN_DISPLAY])) return false;
    slots[TA_NF_GROUPING] = grouping;
    if (!ta_push_slot(state, ta_nf_number(TA_INTL_KIND_NUMBERFORMAT)) || !ta_push_slot(state, locale) || !ta_push_slot(state, resolved.data))
        return false;
    for (unsigned i = TA_NF_STYLE; i < TA_NF_SLOTS; ++i) {
        ta_binary64 slot = i == TA_NF_CURRENCY ? currency : i == TA_NF_UNIT ? unit : i == TA_NF_BOUND_FORMAT ? ta_pack_value(TA_VOID, 0) : ta_nf_number(slots[i]);
        if (!ta_push_slot(state, slot)) return false;
    }
    return ta_intl_object(state, prototype, TA_NF_SLOTS);
}

/* ---- Formatting ---- */

/* A NumberFormat's slots, read. */
typedef struct {
    const uint64_t *slots;
    ta_binary64 data;
} ta_nf;

static double ta_nf_slot(const ta_nf *format, unsigned slot)
{
    return ta_unpack_scalar((ta_binary64){.bits = format->slots[slot]});
}

/* ToIntlMathematicalValue (15.5.16): a Number, a BigInt or a decimal String, as a decimal. */
bool ta_intl_numeric_value(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_decimal *out)
{
    ta_arena *arena = ta_heap_arena(state);
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_BIGINT || kind == TA_STRING) {
        ta_binary64 string = value;
        if (kind == TA_BIGINT && !ta_intl_to_string(state, value, &string)) return false;
        ta_intl_text text = ta_intl_new_text(state);
        if (!ta_intl_ascii(state, string, &text)) return false;
        ta_bytes numeral = ta_intl_bytes(&text);
        while (numeral.length && (numeral.data[0] == ' ' || (numeral.data[0] >= 9 && numeral.data[0] <= 13))) ++numeral.data, --numeral.length;
        while (numeral.length && (numeral.data[numeral.length - 1] == ' ' || (numeral.data[numeral.length - 1] >= 9 && numeral.data[numeral.length - 1] <= 13)))
            --numeral.length;
        if (!numeral.length) numeral = ta_text("0");
        if (ta_intl_decimal_read(arena, numeral, out)) return true;
        /* Not a decimal numeral: ToNumber's reading (hex, octal, binary; else NaN). */
    }
    double number;
    if (!ta_require_number(state, value, &number)) return false;
    if (number != number) { *out = (ta_intl_decimal){.special = TA_INTL_NAN}; return true; }
    bool negative = number < 0 || (number == 0 && 1 / number < 0);
    uint8_t ascii[32];
    size_t length = ta_number_ascii(negative ? -number : number, ascii);
    if (!ta_intl_decimal_read(arena, (ta_bytes){ascii, length}, out)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->negative = negative;
    return true;
}

/* A value of the locale's number data, by key. */
typedef struct { const ta_nf *format; ta_bytes key; } ta_nf_lookup;

static bool ta_nf_text(ta_tinyscript_executor *state, const ta_nf_lookup *lookup, ta_bytes *units)
{
    return ta_intl_data_text(state, &(ta_intl_data_key){lookup->format->data, ta_text("number"), lookup->key, false}, units);
}

static ta_bytes ta_nf_ascii_units(ta_tinyscript_executor *state, ta_bytes ascii)
{
    ta_intl_text text = ta_intl_new_text(state);
    for (size_t i = 0; i < ascii.length; ++i) ta_intl_put_unit(&text, ascii.data[i]);
    return ta_intl_bytes(&text);
}

/* A dotted key from parts, in the heap arena. */
static ta_bytes ta_nf_key(ta_tinyscript_executor *state, const ta_bytes *parts, uint32_t count)
{
    ta_intl_text text = ta_intl_new_text(state);
    for (uint32_t i = 0; i < count; ++i) {
        if (i) ta_intl_put(&text, '.');
        ta_intl_append(&text, parts[i]);
    }
    return ta_intl_bytes(&text);
}

/* The plural category of a formatted number in the locale's cardinal rules. */
static bool ta_nf_plural(ta_tinyscript_executor *state, const ta_intl_plural_query *query, ta_bytes *category)
{
    const char *name;
    if (!ta_intl_plural_category(state, query, &name)) return false;
    *category = ta_text(name);
    return true;
}

typedef struct { const ta_nf *format; ta_intl_decimal value; } ta_nf_job;

/* The currency's text for its display, and the pattern it formats through. */
typedef struct { ta_intl_symbols *symbols; ta_bytes pattern; } ta_nf_currency_out;

static bool ta_nf_currency(ta_tinyscript_executor *state, const ta_nf *format, ta_nf_currency_out *out)
{
    ta_intl_text code = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = format->slots[TA_NF_CURRENCY]}, &code)) return false;
    unsigned display = (unsigned)ta_nf_slot(format, TA_NF_CURRENCY_DISPLAY);
    ta_bytes text = {0};
    if (display == TA_NF_NARROW) {
        ta_bytes parts[] = {ta_text("currency"), ta_intl_bytes(&code), ta_text("narrow")};
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_nf_key(state, parts, 3)}, &text)) return false;
    }
    if (!text.length && (display == TA_NF_NARROW || display == TA_NF_SYMBOL)) {
        ta_bytes parts[] = {ta_text("currency"), ta_intl_bytes(&code), ta_text("symbol")};
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_nf_key(state, parts, 3)}, &text)) return false;
    }
    if (!text.length) text = ta_nf_ascii_units(state, ta_intl_bytes(&code));
    out->symbols->currency = text;
    /* When the symbol's end next to the digits is a letter, the pattern that keeps a space between
     * them: its last unit when the plain pattern puts it before the digits, else its first. */
    bool accounting = ta_nf_slot(format, TA_NF_CURRENCY_SIGN) == 1;
    ta_bytes plain;
    if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_text(accounting ? "pattern.accounting" : "pattern.currency")}, &plain)) return false;
    bool before = false;
    for (size_t i = 0; i + 1 < plain.length; i += 2) {
        uint32_t unit = plain.data[i] | (uint32_t)plain.data[i + 1] << 8;
        if (unit == 0xa4) before = true;
        if (unit == '#' || unit == '0') break;
    }
    size_t at = before ? text.length - 2 : 0;
    uint32_t edge = text.data[at] | (uint32_t)text.data[at + 1] << 8;
    bool letter = edge < 0x80 && (edge | 32) >= 'a' && (edge | 32) <= 'z';
    if (!letter) {
        out->pattern = plain;
        return true;
    }
    const char *key = accounting ? "pattern.accountingAlpha" : "pattern.currencyAlpha";
    return ta_nf_text(state, &(ta_nf_lookup){format, ta_text(key)}, &out->pattern);
}

static ta_intl_rounding ta_intl_rounding_of(const uint64_t *digits)
{
    double values[TA_INTL_DIGIT_SLOTS];
    for (unsigned i = 0; i < TA_INTL_DIGIT_SLOTS; ++i) values[i] = ta_unpack_scalar((ta_binary64){.bits = digits[i]});
    return (ta_intl_rounding){
        .type = (uint8_t)values[TA_INTL_DIGIT_TYPE], .mode = (uint8_t)values[TA_INTL_DIGIT_MODE], .min_integer = (uint8_t)values[TA_INTL_DIGIT_MIN_INTEGER],
        .min_fraction = (uint8_t)values[TA_INTL_DIGIT_MIN_FRACTION], .max_fraction = (uint8_t)values[TA_INTL_DIGIT_MAX_FRACTION],
        .min_significant = (uint8_t)values[TA_INTL_DIGIT_MIN_SIGNIFICANT], .max_significant = (uint8_t)values[TA_INTL_DIGIT_MAX_SIGNIFICANT],
        .strip_if_integer = values[TA_INTL_DIGIT_TRAILING] == 1, .increment = (uint16_t)values[TA_INTL_DIGIT_INCREMENT],
    };
}

/* The number of integer digits of a rounded value (its magnitude + 1), 0 for zero. */
static int32_t ta_nf_integer_digits(const ta_intl_rounded *rounded)
{
    if (ta_equal(rounded->integer, ta_text("0"))) return 0;
    size_t i = 0;
    while (i + 1 < rounded->integer.length && rounded->integer.data[i] == '0') ++i;
    return (int32_t)(rounded->integer.length - i);
}

/* The byte offset of "{0}" in a pattern's units, or its length when it has none. */
static size_t ta_nf_placeholder(ta_bytes units)
{
    static const uint8_t placeholder[] = {'{', 0, '0', 0, '}', 0};
    for (size_t i = 0; i + sizeof placeholder <= units.length; i += 2)
        if (ta_equal((ta_bytes){units.data + i, sizeof placeholder}, (ta_bytes){placeholder, sizeof placeholder})) return i;
    return units.length;
}

static bool ta_nf_space(uint32_t unit) { return unit == ' ' || unit == 0xa0 || unit == 0x202f; }

/* A pattern's text beside the number: the spaces at its ends literal, the rest one span of the type ("liters per kilometer"). */
static void ta_nf_emit_pattern(ta_intl_output *out, ta_bytes units, uint32_t type)
{
    size_t start = 0, end = units.length;
    while (start < end && ta_nf_space(units.data[start] | (uint32_t)units.data[start + 1] << 8)) start += 2;
    while (end > start && ta_nf_space(units.data[end - 2] | (uint32_t)units.data[end - 1] << 8)) end -= 2;
    if (start) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){units.data, start});
    if (end > start) ta_intl_emit(out, type, (ta_bytes){units.data + start, end - start});
    if (units.length > end) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){units.data + end, units.length - end});
}

/* A pattern with its "{0}" replaced by text, in the heap arena. */
typedef struct { ta_bytes pattern, text; } ta_nf_substitution;

static ta_bytes ta_nf_substitute(ta_tinyscript_executor *state, const ta_nf_substitution *substitution)
{
    ta_bytes pattern = substitution->pattern;
    size_t at = ta_nf_placeholder(pattern);
    ta_intl_text text = ta_intl_new_text(state);
    ta_intl_append(&text, (ta_bytes){pattern.data, at});
    ta_intl_append(&text, substitution->text);
    if (at + 6 <= pattern.length) ta_intl_append(&text, (ta_bytes){pattern.data + at + 6, pattern.length - at - 6});
    return ta_intl_bytes(&text);
}

/* A unit's or a currency name's pattern: its width (unit display), name or unit, and category. */
typedef struct { const ta_nf *format; bool name; ta_bytes category; } ta_nf_unit_request;

/* A simple unit's pattern for a category ("other" when it has none of its own), empty for none. */
typedef struct { const ta_nf *format; ta_bytes width, unit, category; } ta_nf_unit_key;

static bool ta_nf_unit_text(ta_tinyscript_executor *state, const ta_nf_unit_key *key, ta_bytes *units)
{
    ta_bytes parts[] = {key->width, key->unit, key->category};
    ta_binary64 data = key->format->data;
    if (!ta_intl_data_text(state, &(ta_intl_data_key){data, ta_text("unit"), ta_nf_key(state, parts, 3), false}, units)) return false;
    if (units->length || ta_equal(key->category, ta_text("other"))) return true;
    parts[2] = ta_text("other");
    return ta_intl_data_text(state, &(ta_intl_data_key){data, ta_text("unit"), ta_nf_key(state, parts, 3), false}, units);
}

static bool ta_nf_around(ta_tinyscript_executor *state, const ta_nf_unit_request *request, ta_bytes *pattern)
{
    const ta_nf *format = request->format;
    ta_intl_text code = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = format->slots[request->name ? TA_NF_CURRENCY : TA_NF_UNIT]}, &code)) return false;
    ta_bytes id = ta_intl_bytes(&code), text = {0};
    if (request->name) {
        /* "{0} " and the currency's plural name: "1.00 US dollars". */
        ta_bytes parts[] = {ta_text("currency"), id, ta_text("name"), request->category};
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_nf_key(state, parts, 4)}, &text)) return false;
        parts[3] = ta_text("other");
        if (!text.length && !ta_nf_text(state, &(ta_nf_lookup){format, ta_nf_key(state, parts, 4)}, &text)) return false;
        if (!text.length) text = ta_nf_ascii_units(state, id);
        ta_intl_text whole = ta_intl_new_text(state);
        ta_intl_append(&whole, ta_nf_ascii_units(state, ta_text("{0} ")));
        ta_intl_append(&whole, text);
        *pattern = ta_intl_bytes(&whole);
        return true;
    }
    static const char *const widths[] = {"short", "narrow", "long"};
    ta_bytes width = ta_text(widths[(unsigned)ta_nf_slot(format, TA_NF_UNIT_DISPLAY)]);
    if (!ta_nf_unit_text(state, &(ta_nf_unit_key){format, width, id, request->category}, pattern)) return false;
    if (pattern->length) return true;
    /* X-per-Y without a pattern of its own: Y's per-unit pattern around X's, or the compound
     * pattern "{0}/{1}" with Y's name (its singular pattern without the number). */
    size_t per = 0;
    while (per + 5 <= id.length && !ta_equal((ta_bytes){id.data + per, 5}, ta_text("-per-"))) ++per;
    if (per + 5 <= id.length) {
        ta_bytes numerator, denominator = {id.data + per + 5, id.length - per - 5}, per_pattern, compound;
        if (!ta_nf_unit_text(state, &(ta_nf_unit_key){format, width, {id.data, per}, request->category}, &numerator)) return false;
        ta_bytes parts[] = {width, denominator, ta_text("per")};
        if (!ta_intl_data_text(state, &(ta_intl_data_key){format->data, ta_text("unit"), ta_nf_key(state, parts, 3), false}, &per_pattern)) return false;
        if (numerator.length && per_pattern.length) {
            *pattern = ta_nf_substitute(state, &(ta_nf_substitution){per_pattern, numerator});
            return true;
        }
        ta_bytes compound_key[] = {width, ta_text("per")}, single;
        if (!ta_intl_data_text(state, &(ta_intl_data_key){format->data, ta_text("unit"), ta_nf_key(state, compound_key, 2), false}, &compound) ||
            !ta_nf_unit_text(state, &(ta_nf_unit_key){format, width, denominator, ta_text("one")}, &single)) return false;
        if (numerator.length && compound.length && single.length) {
            /* Y's name: its singular pattern without "{0}" and the spaces beside it. */
            size_t at = ta_nf_placeholder(single);
            ta_intl_text name_text = ta_intl_new_text(state);
            ta_intl_append(&name_text, (ta_bytes){single.data, at});
            if (at + 6 <= single.length) ta_intl_append(&name_text, (ta_bytes){single.data + at + 6, single.length - at - 6});
            ta_bytes name_units = ta_intl_bytes(&name_text);
            while (name_units.length >= 2 && ta_nf_space(name_units.data[0] | (uint32_t)name_units.data[1] << 8)) name_units.data += 2, name_units.length -= 2;
            while (name_units.length >= 2 && ta_nf_space(name_units.data[name_units.length - 2] | (uint32_t)name_units.data[name_units.length - 1] << 8))
                name_units.length -= 2;
            /* "{0}/{1}": {1} first, as the numerator brings its own "{0}". */
            static const uint8_t second[] = {'{', 0, '1', 0, '}', 0};
            size_t at_second = 0;
            while (at_second + 6 <= compound.length && !ta_equal((ta_bytes){compound.data + at_second, 6}, (ta_bytes){second, 6})) at_second += 2;
            ta_intl_text joined = ta_intl_new_text(state);
            ta_intl_append(&joined, (ta_bytes){compound.data, at_second});
            ta_intl_append(&joined, name_units);
            if (at_second + 6 <= compound.length) ta_intl_append(&joined, (ta_bytes){compound.data + at_second + 6, compound.length - at_second - 6});
            *pattern = ta_nf_substitute(state, &(ta_nf_substitution){ta_intl_bytes(&joined), numerator});
            return true;
        }
    }
    ta_intl_text fallback = ta_intl_new_text(state);
    ta_intl_append(&fallback, ta_nf_ascii_units(state, ta_text("{0} ")));
    ta_intl_append(&fallback, ta_nf_ascii_units(state, id));
    *pattern = ta_intl_bytes(&fallback);
    return true;
}

/* ComputeExponent (15.5.6) and the value rounded at the exponent: scientific and engineering
 * notation's, or the magnitude of the compact pattern of kind ("short", "long", "currency") for the
 * value's magnitude, once more when rounding reaches the next power of ten. A compact pattern of a
 * single "0" is CLDR's mark of a magnitude with no compact form: the number as it is. */
bool ta_intl_scale(ta_tinyscript_executor *state, const ta_intl_scale_query *query, ta_intl_scaled *out)
{
    const ta_intl_decimal *value = query->value;
    ta_intl_rounding rounding = ta_intl_rounding_of(query->digits);
    out->exponent = 0;
    for (int pass = 0; pass < 2; ++pass) {
        int32_t magnitude = value->count ? value->exponent - 1 : 0;
        /* Rounding reached the next power of ten: the exponent of that. */
        if (pass) magnitude = out->exponent + ta_nf_integer_digits(&out->rounded) - 1;
        if (query->notation == TA_NF_SCIENTIFIC) out->exponent = magnitude;
        else if (query->notation == TA_NF_ENGINEERING) out->exponent = magnitude >= 0 ? magnitude / 3 * 3 : -((2 - magnitude) / 3 * 3);
        else if (query->notation == TA_NF_COMPACT) {
            out->exponent = 0;
            if (magnitude >= 3) {
                int32_t capped = magnitude > 14 ? 14 : magnitude;
                uint8_t power[24];
                power[0] = '1';
                for (int32_t i = 1; i <= capped; ++i) power[i] = '0';
                ta_bytes parts[] = {ta_text("compact"), query->kind, {power, (size_t)capped + 1}, ta_text("other")};
                ta_bytes units;
                if (!ta_intl_data_text(state, &(ta_intl_data_key){query->data, ta_text("number"), ta_nf_key(state, parts, 4), false}, &units)) return false;
                ta_intl_pattern read;
                ta_intl_pattern_read(units, &read);
                if (units.length && read.zeros && (read.zeros > 1 || read.prefix.length || read.suffix.length))
                    out->exponent = capped - (read.zeros - 1);
            }
        }
        ta_intl_decimal scaled = *value;
        if (scaled.count) scaled.exponent -= out->exponent;
        if (!ta_intl_round(ta_heap_arena(state), &(ta_intl_round_input){&scaled, &rounding}, &out->rounded))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (query->notation == TA_NF_STANDARD || !value->count) break;
        int32_t digits = ta_nf_integer_digits(&out->rounded);
        bool overflow = query->notation == TA_NF_SCIENTIFIC ? digits > 1 : query->notation == TA_NF_ENGINEERING ? digits > 3 : false;
        if (query->notation == TA_NF_COMPACT && digits > 0 && out->exponent + digits - 1 > magnitude) overflow = true;
        if (!overflow || pass) break;
    }
    return true;
}

/* PartitionNumberPattern (15.5.4): the value's spans into out. */
static bool ta_nf_spans(ta_tinyscript_executor *state, const ta_nf_job *job, ta_intl_output *out)
{
    const ta_nf *format = job->format;
    ta_intl_decimal value = job->value;
    unsigned style = (unsigned)ta_nf_slot(format, TA_NF_STYLE), notation = (unsigned)ta_nf_slot(format, TA_NF_NOTATION);
    ta_intl_symbols symbols = {0};
    static const char *const symbol_keys[] = {"decimal", "group", "minusSign", "plusSign", "percentSign", "perMille", "exponential", "infinity", "nan", "approximatelySign"};
    ta_bytes *symbol_slots[] = {&symbols.decimal, &symbols.group, &symbols.minus, &symbols.plus, &symbols.percent, &symbols.permille,
                                &symbols.exponential, &symbols.infinity, &symbols.nan, &symbols.approximately};
    const ta_intl_numbering *system = ta_intl_numbering_at((size_t)ta_nf_slot(format, TA_NF_NUMBERING));
    ta_bytes numbering = system ? ta_text(system->name) : ta_text("latn");
    for (size_t i = 0; i < sizeof symbol_keys / sizeof symbol_keys[0]; ++i)
        if (!ta_intl_symbol(state, &(ta_intl_symbol_key){format->data, numbering, symbol_keys[i]}, symbol_slots[i])) return false;
    if (system && !ta_equal(ta_text(system->name), ta_text("latn"))) symbols.digits = system->digits;
    ta_bytes pattern_units;
    if (style == TA_NF_CURRENCY_STYLE && (unsigned)ta_nf_slot(format, TA_NF_CURRENCY_DISPLAY) != TA_NF_NAME) {
        ta_nf_currency_out currency = {&symbols, {0}};
        if (!ta_nf_currency(state, format, &currency)) return false;
        pattern_units = currency.pattern;
    } else if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_text(style == TA_NF_PERCENT ? "pattern.percent" : notation == TA_NF_SCIENTIFIC || notation == TA_NF_ENGINEERING ? "pattern.scientific" : "pattern.decimal")}, &pattern_units))
        return false;
    ta_intl_pattern pattern, affixes;
    ta_intl_pattern_read(pattern_units, &pattern);
    affixes = pattern;
    if (style == TA_NF_PERCENT && value.count) value.exponent += 2;
    /* The exponent: scientific and engineering notation's, or the compact pattern's magnitude. */
    int32_t exponent = 0;
    ta_intl_rounded rounded = {0};
    bool compact = notation == TA_NF_COMPACT;
    bool long_display = ta_nf_slot(format, TA_NF_COMPACT_DISPLAY) == 1;
    ta_bytes kind = style == TA_NF_CURRENCY_STYLE ? ta_text("currency") : long_display ? ta_text("long") : ta_text("short");
    if (value.special == TA_INTL_FINITE) {
        ta_intl_scaled scaled;
        if (!ta_intl_scale(state, &(ta_intl_scale_query){format->data, &value, format->slots + TA_NF_DIGITS, (uint8_t)notation, kind}, &scaled))
            return false;
        exponent = scaled.exponent;
        rounded = scaled.rounded;
        if (compact && exponent != 0) {
            /* The compact pattern of the rounded value's plural category. */
            int32_t magnitude = exponent + ta_nf_integer_digits(&rounded) - 1, capped = magnitude > 14 ? 14 : magnitude;
            uint8_t power[24];
            power[0] = '1';
            for (int32_t i = 1; i <= capped; ++i) power[i] = '0';
            ta_bytes parts[] = {ta_text("compact"), kind, {power, (size_t)capped + 1}, {0}};
            if (!ta_nf_plural(state, &(ta_intl_plural_query){format->data, &rounded, exponent, false}, &parts[3])) return false;
            ta_bytes compact_units;
            if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_nf_key(state, parts, 4)}, &compact_units)) return false;
            if (compact_units.length) ta_intl_pattern_read(compact_units, &affixes);
        }
    }
    /* The sign (15.5.4's table over signDisplay). */
    unsigned sign_display = (unsigned)ta_nf_slot(format, TA_NF_SIGN_DISPLAY);
    bool zero = value.special == TA_INTL_FINITE && ta_intl_rounded_zero(&rounded), negative = value.negative && value.special != TA_INTL_NAN;
    uint8_t sign = TA_INTL_SIGN_NONE;
    switch (sign_display) {
        case TA_NF_SIGN_AUTO: sign = negative ? TA_INTL_SIGN_MINUS : TA_INTL_SIGN_NONE; break;
        case TA_NF_SIGN_ALWAYS: sign = negative ? TA_INTL_SIGN_MINUS : TA_INTL_SIGN_PLUS; break;
        case TA_NF_SIGN_EXCEPT_ZERO:
            sign = zero || value.special == TA_INTL_NAN ? TA_INTL_SIGN_NONE : negative ? TA_INTL_SIGN_MINUS : TA_INTL_SIGN_PLUS;
            break;
        case TA_NF_SIGN_NEGATIVE: sign = negative && !zero ? TA_INTL_SIGN_MINUS : TA_INTL_SIGN_NONE; break;
        default: break;
    }
    unsigned grouping = (unsigned)ta_nf_slot(format, TA_NF_GROUPING);
    uint8_t minimum_grouping = grouping == TA_NF_GROUP_NONE ? 0 : grouping == TA_NF_GROUP_MIN2 ? 2 : grouping == TA_NF_GROUP_ALWAYS ? 1 : 1;
    if (grouping == TA_NF_GROUP_AUTO) {
        ta_bytes minimum;
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_text("minimumGroupingDigits")}, &minimum)) return false;
        if (minimum.length == 2 && minimum.data[0] >= '1' && minimum.data[0] <= '4') minimum_grouping = (uint8_t)(minimum.data[0] - '0');
    }
    /* A unit's or a currency name's pattern around the number ("{0} km", "{0} US dollars"). */
    ta_bytes around = {0};
    bool name = style == TA_NF_CURRENCY_STYLE && (unsigned)ta_nf_slot(format, TA_NF_CURRENCY_DISPLAY) == TA_NF_NAME;
    if (name || style == TA_NF_UNIT_STYLE) {
        ta_bytes category = ta_text("other");
        if (value.special == TA_INTL_FINITE && !ta_nf_plural(state, &(ta_intl_plural_query){format->data, &rounded, 0, false}, &category)) return false;
        if (!ta_nf_around(state, &(ta_nf_unit_request){format, name, category}, &around)) return false;
    }
    size_t split = ta_nf_placeholder(around);
    uint32_t around_type = name ? TA_INTL_SPAN_CURRENCY : TA_INTL_SPAN_UNIT;
    /* A pattern without "{0}" stands for the number too, as ICU writes it (Arabic's dual "ساعتان"). */
    if (around.length && split == around.length) {
        ta_nf_emit_pattern(out, around, around_type);
        return !out->units.failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_nf_emit_pattern(out, (ta_bytes){around.data, split}, around_type);
    ta_intl_format_number(out, &(ta_intl_number_parts){
        .symbols = &symbols, .affixes = &affixes, .number = &rounded, .primary = pattern.primary, .secondary = pattern.secondary,
        .minimum_grouping = minimum_grouping, .sign = sign, .affix_span = compact && exponent ? TA_INTL_SPAN_COMPACT : TA_INTL_SPAN_LITERAL,
        .special = value.special, .scientific = notation == TA_NF_SCIENTIFIC || notation == TA_NF_ENGINEERING, .exponent = exponent});
    if (around.length) ta_nf_emit_pattern(out, (ta_bytes){around.data + split + 6, around.length - split - 6}, around_type);
    return !out->units.failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static const char *const ta_nf_span_names[] = {
    "literal", "integer", "group", "decimal", "fraction", "minusSign", "plusSign", "percentSign", "currency", "nan", "infinity",
    "compact", "exponentSeparator", "exponentMinusSign", "exponentInteger", "unit", "approximatelySign",
};

/* Pushes formatToParts' array: { type, value } for each span, and source in a range. */
static bool ta_nf_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out, bool range)
{
    static const char *const sources[] = {"shared", "startRange", "endRange"};
    for (uint32_t i = 0; i < out->count; ++i) {
        const ta_intl_span *span = &out->spans[i];
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        const char *names[] = {"type", "value", "source"};
        for (unsigned field = 0; field < (range ? 3u : 2u); ++field) {
            bool ok = field == 0 ? ta_ascii_value(state, ta_text(ta_nf_span_names[span->type])) :
                field == 1 ? ta_intl_units_value(state, (ta_bytes){out->units.data + span->start, span->end - span->start}) :
                ta_ascii_value(state, ta_text(sources[span->source]));
            ta_key key;
            if (!ok) return false;
            ta_binary64 value = ta_pop_slot(state);
            if (!ta_ascii_value(state, ta_text(names[field])) || !ta_property_key(state, ta_pop_slot(state), &key) ||
                !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits})) return false;
        }
        if (!ta_push_slot(state, ta_pack_value(TA_RECORD, handle))) return false;
    }
    return ta_intl_array_of(state, out->count);
}

static bool ta_nf_this(ta_tinyscript_executor *state, ta_binary64 receiver, ta_nf *format)
{
    const uint64_t *slots = ta_intl_slots(state, receiver, TA_INTL_KIND_NUMBERFORMAT);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.NumberFormat");
    *format = (ta_nf){slots, (ta_binary64){.bits = slots[TA_NF_DATA]}};
    return true;
}

bool ta_intl_number_spans(ta_tinyscript_executor *state, const ta_intl_number_job *job, ta_intl_output *out)
{
    ta_nf format;
    return ta_nf_this(state, job->format, &format) && ta_nf_spans(state, &(ta_nf_job){&format, job->value}, out);
}

/* format and formatToParts of one value. */
/* A format call: the NumberFormat, the arguments, and whether it gives parts. */
typedef struct { const ta_nf *format; ta_native_arguments args; bool parts; } ta_nf_request;

static bool ta_nf_format(ta_tinyscript_executor *state, const ta_nf_request *request)
{
    ta_nf_job job = {request->format, {0}};
    if (!ta_intl_numeric_value(state, request->args.count ? request->args.values[0] : ta_pack_value(TA_VOID, 0), &job.value)) return false;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    if (!ta_nf_spans(state, &job, &out)) return false;
    return request->parts ? ta_nf_push_parts(state, &out, false) : ta_intl_units_value(state, ta_intl_bytes(&out.units));
}

/* One side of a range, as ICU's number range formatter splits it: the outer modifier (a unit, or a
 * currency or compact notation spelled as a word) and the literals that join it, the middle one (the
 * sign, a currency symbol or code, a percent sign, short compact notation and their literals) and
 * the number between them, with its exponent (the inner one). Each part is a range of spans:
 * [0, outer_prefix), [outer_prefix, first), [first, last), [last, outer_suffix), [outer_suffix, count). */
typedef struct { const ta_intl_output *out; uint32_t outer_prefix, first, last, outer_suffix; bool inner; } ta_nf_side;
typedef struct { const ta_nf_side *side; uint32_t from, to; } ta_nf_part;

static bool ta_nf_body(uint32_t type)
{
    return type == TA_INTL_SPAN_INTEGER || type == TA_INTL_SPAN_GROUP || type == TA_INTL_SPAN_DECIMAL || type == TA_INTL_SPAN_FRACTION ||
        type == TA_INTL_SPAN_NAN || type == TA_INTL_SPAN_INFINITY || type == TA_INTL_SPAN_EXPONENT_SEPARATOR ||
        type == TA_INTL_SPAN_EXPONENT_MINUS || type == TA_INTL_SPAN_EXPONENT_INTEGER;
}

static ta_bytes ta_nf_span_text(const ta_intl_output *out, uint32_t index)
{
    const ta_intl_span *span = &out->spans[index];
    return (ta_bytes){out->units.data + span->start, span->end - span->start};
}

/* Whether a span is outer: a unit other than a percent sign, a currency's name, a long compact word. */
static bool ta_nf_outer(const ta_nf *format, const ta_intl_output *out, uint32_t index)
{
    uint32_t type = out->spans[index].type;
    if (type == TA_INTL_SPAN_UNIT) return !ta_equal(ta_nf_span_text(out, index), (ta_bytes){(const uint8_t *)"%\0", 2});
    if (type == TA_INTL_SPAN_CURRENCY) return (unsigned)ta_nf_slot(format, TA_NF_CURRENCY_DISPLAY) == TA_NF_NAME;
    return type == TA_INTL_SPAN_COMPACT && ta_nf_slot(format, TA_NF_COMPACT_DISPLAY) == 1;
}

static void ta_nf_split(const ta_nf *format, ta_nf_side *side)
{
    const ta_intl_output *out = side->out;
    uint32_t count = out->count;
    side->first = count;
    side->last = 0;
    side->inner = false;
    for (uint32_t i = 0; i < count; ++i)
        if (ta_nf_body(out->spans[i].type)) {
            if (side->first == count) side->first = i;
            side->last = i + 1;
            side->inner |= out->spans[i].type >= TA_INTL_SPAN_EXPONENT_SEPARATOR && out->spans[i].type <= TA_INTL_SPAN_EXPONENT_INTEGER;
        }
    if (side->first == count) side->first = side->last = 0;
    side->outer_prefix = 0;
    for (uint32_t i = 0; i < side->first; ++i)
        if (ta_nf_outer(format, out, i)) side->outer_prefix = i + 1;
    while (side->outer_prefix && side->outer_prefix < side->first && out->spans[side->outer_prefix].type == TA_INTL_SPAN_LITERAL) ++side->outer_prefix;
    side->outer_suffix = count;
    for (uint32_t i = count; i > side->last; --i)
        if (ta_nf_outer(format, out, i - 1)) side->outer_suffix = i - 1;
    while (side->outer_suffix < count && side->outer_suffix > side->last && out->spans[side->outer_suffix - 1].type == TA_INTL_SPAN_LITERAL)
        --side->outer_suffix;
}

/* Whether two parts hold the same spans: their types and texts. */
static bool ta_nf_same_part(const ta_nf_part *a, const ta_nf_part *b)
{
    if (a->to - a->from != b->to - b->from) return false;
    for (uint32_t i = 0; i < a->to - a->from; ++i)
        if (a->side->out->spans[a->from + i].type != b->side->out->spans[b->from + i].type ||
            !ta_equal(ta_nf_span_text(a->side->out, a->from + i), ta_nf_span_text(b->side->out, b->from + i))) return false;
    return true;
}

static uint32_t ta_nf_code_points(const ta_nf_part *part)
{
    uint32_t points = 0;
    for (uint32_t i = part->from; i < part->to; ++i) {
        ta_bytes text = ta_nf_span_text(part->side->out, i);
        for (size_t at = 0; at + 1 < text.length; at += 2) {
            uint32_t unit = text.data[at] | (uint32_t)text.data[at + 1] << 8;
            points += unit < 0xDC00 || unit > 0xDFFF;
        }
    }
    return points;
}

static void ta_nf_emit_part(ta_intl_output *out, const ta_nf_part *part)
{
    for (uint32_t i = part->from; i < part->to; ++i)
        ta_intl_emit(out, part->side->out->spans[i].type, ta_nf_span_text(part->side->out, i));
}

/* PatternProps white space, which ICU's range spacing does not add beside. */
static bool ta_nf_pattern_space(uint32_t unit)
{
    return (unit >= 0x9 && unit <= 0xD) || unit == 0x20 || unit == 0x85 || unit == 0x200E || unit == 0x200F || unit == 0x2028 || unit == 0x2029;
}

/* The range of two sides that format apart (FormatNumericRangeToParts), collapsed and spaced as
 * ICU's auto collapse does: equal outer modifiers are written once, then equal middle ones when they
 * are more than one code point, each with the source shared; a modifier written twice puts spaces
 * around the range separator. */
static void ta_nf_range_pair(const ta_nf_side sides[2], ta_bytes pattern, ta_intl_output *out)
{
    const ta_nf_side *a = &sides[0], *b = &sides[1];
    ta_nf_part outer[2][2] = {{{a, 0, a->outer_prefix}, {a, a->outer_suffix, a->out->count}},
                              {{b, 0, b->outer_prefix}, {b, b->outer_suffix, b->out->count}}};
    ta_nf_part middle[2][2] = {{{a, a->outer_prefix, a->first}, {a, a->last, a->outer_suffix}},
                               {{b, b->outer_prefix, b->first}, {b, b->last, b->outer_suffix}}};
    bool collapse_outer = ta_nf_same_part(&outer[0][0], &outer[1][0]) && ta_nf_same_part(&outer[0][1], &outer[1][1]);
    uint32_t middle_points = ta_nf_code_points(&middle[0][0]) + ta_nf_code_points(&middle[0][1]);
    bool collapse_middle = collapse_outer && ta_nf_same_part(&middle[0][0], &middle[1][0]) &&
        ta_nf_same_part(&middle[0][1], &middle[1][1]) && middle_points > 1;
    bool spaced = a->inner || (!collapse_middle && middle_points) ||
        (!collapse_outer && ta_nf_code_points(&outer[0][0]) + ta_nf_code_points(&outer[0][1]));
    /* The range pattern's text before {0}, between {0} and {1}, and after {1}. */
    size_t count = pattern.length / 2, marks[2] = {count, count};
    for (size_t i = 0; i + 2 < count; ++i) {
        uint32_t unit = pattern.data[2 * i] | (uint32_t)pattern.data[2 * i + 1] << 8, digit = pattern.data[2 * i + 2];
        if (unit == '{' && (digit == '0' || digit == '1') && pattern.data[2 * i + 3] == 0) marks[digit - '0'] = i;
    }
    if (marks[0] == count || marks[1] == count || marks[1] < marks[0] + 3) marks[0] = 0, marks[1] = 3; /* No such pattern: "{0}{1}". */
    ta_bytes separator = {pattern.data + 2 * (marks[0] + 3), 2 * (marks[1] - marks[0] - 3)};
    out->source = 0;
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){pattern.data, 2 * marks[0]});
    if (collapse_outer) ta_nf_emit_part(out, &outer[0][0]);
    if (collapse_middle) ta_nf_emit_part(out, &middle[0][0]);
    for (unsigned side = 0; side < 2; ++side) {
        const ta_nf_side *one = &sides[side];
        if (side) {
            size_t units = separator.length / 2;
            bool before = spaced && (!units || !ta_nf_pattern_space(separator.data[0] | (uint32_t)separator.data[1] << 8));
            bool after = spaced && (!units || !ta_nf_pattern_space(separator.data[separator.length - 2] | (uint32_t)separator.data[separator.length - 1] << 8));
            out->source = 0;
            if (before) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){(const uint8_t *)" \0", 2});
            ta_intl_emit(out, TA_INTL_SPAN_LITERAL, separator);
            if (after) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){(const uint8_t *)" \0", 2});
        }
        out->source = one->out->source;
        if (!collapse_outer) ta_nf_emit_part(out, &outer[side][0]);
        if (!collapse_middle) ta_nf_emit_part(out, &middle[side][0]);
        ta_nf_emit_part(out, &(ta_nf_part){one, one->first, one->last});
        if (!collapse_middle) ta_nf_emit_part(out, &middle[side][1]);
        if (!collapse_outer) ta_nf_emit_part(out, &outer[side][1]);
    }
    out->source = 0;
    if (collapse_middle) ta_nf_emit_part(out, &middle[1][1]);
    if (collapse_outer) ta_nf_emit_part(out, &outer[1][1]);
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, (ta_bytes){pattern.data + 2 * (marks[1] + 3), pattern.length - 2 * (marks[1] + 3)});
}

/* formatRange and formatRangeToParts (15.5.21, 15.5.22): the two values through pattern.range, or
 * one with the approximately sign when they format alike. */
static bool ta_nf_format_range(ta_tinyscript_executor *state, const ta_nf_request *request)
{
    const ta_nf *format = request->format;
    ta_native_arguments args = request->args;
    bool parts = request->parts;
    ta_binary64 start = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), end = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    if (ta_tag_kind(start.bits) == TA_VOID || ta_tag_kind(end.bits) == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "start and end are required in formatRange");
    ta_nf_job first = {format, {0}}, second = {format, {0}};
    if (!ta_intl_numeric_value(state, start, &first.value) || !ta_intl_numeric_value(state, end, &second.value)) return false;
    if (first.value.special == TA_INTL_NAN || second.value.special == TA_INTL_NAN)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid number in formatRange");
    ta_intl_output left = {.units = ta_intl_new_text(state), .source = 1}, right = {.units = ta_intl_new_text(state), .source = 2};
    if (!ta_nf_spans(state, &first, &left) || !ta_nf_spans(state, &second, &right)) return false;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    if (ta_equal(ta_intl_bytes(&left.units), ta_intl_bytes(&right.units))) {
        /* FormatApproximately: the approximately sign where ICU writes it, before the sign, or before
         * all when there is none; an accounting negative, whose parentheses stand for its sign, has none. */
        ta_bytes sign;
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_text("approximatelySign")}, &sign)) return false;
        uint32_t at = 0;
        for (uint32_t i = 0; i < left.count; ++i)
            if (left.spans[i].type == TA_INTL_SPAN_MINUS || left.spans[i].type == TA_INTL_SPAN_PLUS) {
                at = i;
                break;
            }
        bool shown = at || !left.count || left.spans[0].type != TA_INTL_SPAN_LITERAL;
        for (uint32_t i = 0; i < left.count; ++i) {
            if (i == at && shown) ta_intl_emit(&out, TA_INTL_SPAN_APPROXIMATELY, sign);
            ta_intl_emit(&out, left.spans[i].type, ta_nf_span_text(&left, i));
        }
    } else {
        ta_bytes pattern;
        if (!ta_nf_text(state, &(ta_nf_lookup){format, ta_text("pattern.range")}, &pattern)) return false;
        ta_nf_side sides[2] = {{.out = &left}, {.out = &right}};
        ta_nf_split(format, &sides[0]);
        ta_nf_split(format, &sides[1]);
        ta_nf_range_pair(sides, pattern, &out);
    }
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return parts ? ta_nf_push_parts(state, &out, true) : ta_intl_units_value(state, ta_intl_bytes(&out.units));
}

/* resolvedOptions (15.3.5): the options in the specification's order. */
static bool ta_nf_resolved_options(ta_tinyscript_executor *state, const ta_nf *format)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    unsigned style = (unsigned)ta_nf_slot(format, TA_NF_STYLE), type = (unsigned)ta_nf_slot(format, TA_NF_DIGITS + TA_INTL_DIGIT_TYPE);
    bool fraction = type != TA_INTL_ROUND_SIGNIFICANT, significant = type != TA_INTL_ROUND_FRACTION;
    unsigned grouping = (unsigned)ta_nf_slot(format, TA_NF_GROUPING);
    typedef struct { const char *name; unsigned slot; const char *const *values; bool shown; } ta_nf_field;
    const ta_nf_field fields[] = {
        {"locale", TA_INTL_SLOT_LOCALE, NULL, true}, {"numberingSystem", 0, NULL, true},
        {"style", TA_NF_STYLE, ta_nf_styles, true}, {"currency", TA_NF_CURRENCY, NULL, style == TA_NF_CURRENCY_STYLE},
        {"currencyDisplay", TA_NF_CURRENCY_DISPLAY, ta_nf_currency_displays, style == TA_NF_CURRENCY_STYLE},
        {"currencySign", TA_NF_CURRENCY_SIGN, ta_nf_currency_signs, style == TA_NF_CURRENCY_STYLE},
        {"unit", TA_NF_UNIT, NULL, style == TA_NF_UNIT_STYLE}, {"unitDisplay", TA_NF_UNIT_DISPLAY, ta_nf_unit_displays, style == TA_NF_UNIT_STYLE},
        {"minimumIntegerDigits", TA_NF_DIGITS + TA_INTL_DIGIT_MIN_INTEGER, NULL, true}, {"minimumFractionDigits", TA_NF_DIGITS + TA_INTL_DIGIT_MIN_FRACTION, NULL, fraction},
        {"maximumFractionDigits", TA_NF_DIGITS + TA_INTL_DIGIT_MAX_FRACTION, NULL, fraction}, {"minimumSignificantDigits", TA_NF_DIGITS + TA_INTL_DIGIT_MIN_SIGNIFICANT, NULL, significant},
        {"maximumSignificantDigits", TA_NF_DIGITS + TA_INTL_DIGIT_MAX_SIGNIFICANT, NULL, significant}, {"useGrouping", TA_NF_GROUPING, ta_nf_groupings, true},
        {"notation", TA_NF_NOTATION, ta_nf_notations, true},
        {"compactDisplay", TA_NF_COMPACT_DISPLAY, ta_nf_compact_displays, (unsigned)ta_nf_slot(format, TA_NF_NOTATION) == TA_NF_COMPACT},
        {"signDisplay", TA_NF_SIGN_DISPLAY, ta_nf_sign_displays, true}, {"roundingIncrement", TA_NF_DIGITS + TA_INTL_DIGIT_INCREMENT, NULL, true},
        {"roundingMode", TA_NF_DIGITS + TA_INTL_DIGIT_MODE, ta_intl_rounding_modes, true}, {"roundingPriority", TA_NF_DIGITS + TA_INTL_DIGIT_PRIORITY, ta_intl_rounding_priorities, true},
        {"trailingZeroDisplay", TA_NF_DIGITS + TA_INTL_DIGIT_TRAILING, ta_intl_trailing_zeros, true},
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        const ta_nf_field *field = &fields[i];
        if (!field->shown) continue;
        bool ok;
        if (!field->slot) ok = ta_ascii_value(state, ta_text(ta_intl_numbering_at((size_t)ta_nf_slot(format, TA_NF_NUMBERING))->name));
        else if (field->slot == TA_NF_GROUPING && grouping == TA_NF_GROUP_NONE) ok = ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        else if (field->values) ok = ta_ascii_value(state, ta_text(field->values[(unsigned)ta_nf_slot(format, field->slot)]));
        else ok = ta_push_slot(state, (ta_binary64){.bits = format->slots[field->slot]});
        ta_key key;
        if (!ok) return false;
        ta_binary64 value = ta_pop_slot(state);
        if (!ta_ascii_value(state, ta_text(field->name)) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits})) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_intl_number_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_nf format;
    if (!ta_nf_this(state, invocation->receiver, &format)) return false;
    ta_native_arguments args = invocation->args;
    switch (id) {
        case TA_NATIVE_INTL_NUMBERFORMAT_FORMAT: {
            /* The bound format function, made once per NumberFormat. */
            ta_binary64 bound = {.bits = format.slots[TA_NF_BOUND_FORMAT]};
            if (ta_tag_kind(bound.bits) != TA_VOID) return ta_push_slot(state, bound);
            if (!ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT, invocation->receiver, 1})) return false;
            const ta_object *object = ta_object_at(state, ta_unpack_scalar(invocation->receiver), TA_OBJECT_RECORD);
            ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
            ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(list)), ta_unpack_scalar(list));
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_array_slots(array)[TA_NF_BOUND_FORMAT] = ta_stack_at(state, ta_stack_depth(state) - 1)->bits;
            return true;
        }
        case TA_NATIVE_INTL_NUMBERFORMAT_BOUNDFORMAT: return ta_nf_format(state, &(ta_nf_request){&format, args, false});
        case TA_NATIVE_INTL_NUMBERFORMAT_FORMATTOPARTS: return ta_nf_format(state, &(ta_nf_request){&format, args, true});
        case TA_NATIVE_INTL_NUMBERFORMAT_FORMATRANGE: return ta_nf_format_range(state, &(ta_nf_request){&format, args, false});
        case TA_NATIVE_INTL_NUMBERFORMAT_FORMATRANGETOPARTS: return ta_nf_format_range(state, &(ta_nf_request){&format, args, true});
        case TA_NATIVE_INTL_NUMBERFORMAT_RESOLVEDOPTIONS: return ta_nf_resolved_options(state, &format);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
