/* Intl.DurationFormat (ECMA-402 13, DurationFormat): a duration's units in a locale's words
 * ("1 hr, 30 min") or digits ("1:30:05"), each unit in its own style, joined by the locale's list
 * of units. A unit is written by a NumberFormat of the unit style the format makes for it; the
 * digital units (hours, minutes and seconds in numeric or 2-digit) are joined by the separators of
 * the locale's "unit.duration.hms" pattern ("h:mm:ss"), which also says whether hours take two
 * digits; and the subsecond units in the fractional style are the fraction of the unit before
 * them. */
#include "intl-builtin.h"
#include "temporal.h"

enum { TA_DF_UNIT_COUNT = 10 };
enum {
    TA_DF_YEARS, TA_DF_MONTHS, TA_DF_WEEKS, TA_DF_DAYS, TA_DF_HOURS, TA_DF_MINUTES, TA_DF_SECONDS, TA_DF_MILLISECONDS,
    TA_DF_MICROSECONDS, TA_DF_NANOSECONDS
};
/* A DurationFormat's slots after the kind and the locale: its data, style, fractionalDigits (-1
 * for none), each unit's style, then each unit's display. */
enum {
    TA_DF_DATA = TA_INTL_SLOT_LOCALE + 1, TA_DF_STYLE, TA_DF_FRACTION, TA_DF_NUMBERING, TA_DF_STYLES, TA_DF_DISPLAYS = TA_DF_STYLES + TA_DF_UNIT_COUNT,
    TA_DF_SLOTS = TA_DF_DISPLAYS + TA_DF_UNIT_COUNT
};

static const char *const ta_df_units[] = {"years", "months", "weeks", "days", "hours", "minutes", "seconds", "milliseconds",
                                          "microseconds", "nanoseconds"};
static const char *const ta_df_singular[] = {"year", "month", "week", "day", "hour", "minute", "second", "millisecond",
                                             "microsecond", "nanosecond"};
static const char *const ta_df_display_options[] = {"yearsDisplay", "monthsDisplay", "weeksDisplay", "daysDisplay", "hoursDisplay",
                                                    "minutesDisplay", "secondsDisplay", "millisecondsDisplay", "microsecondsDisplay",
                                                    "nanosecondsDisplay"};
/* A unit's style; the format's own style is one of the first three or digital (3). */
static const char *const ta_df_styles[] = {"long", "short", "narrow", "numeric", "2-digit", "fractional", NULL};
enum { TA_DF_LONG, TA_DF_SHORT, TA_DF_NARROW, TA_DF_NUMERIC, TA_DF_TWO_DIGIT, TA_DF_FRACTIONAL, TA_DF_UNSET = 15 };
static const char *const ta_df_base_styles[] = {"long", "short", "narrow", "digital", NULL};
enum { TA_DF_DIGITAL = 3 };
static const char *const ta_df_date_styles[] = {"long", "short", "narrow", NULL};
static const char *const ta_df_time_styles[] = {"long", "short", "narrow", "numeric", "2-digit", NULL};
static const char *const ta_df_subsecond_styles[] = {"long", "short", "narrow", "numeric", NULL};
static const char *const ta_df_displays[] = {"auto", "always", NULL};
enum { TA_DF_AUTO, TA_DF_ALWAYS };
static const char *const ta_df_matchers[] = {"lookup", "best fit", NULL};

/* GetDurationUnitOptions (13.5.6): a unit's style and display from the options, the format's
 * style, the style of the unit before and whether the locale's hours take two digits. */
typedef struct { ta_binary64 options; unsigned unit, base, previous; bool two_digit_hours; } ta_df_unit_request;

static bool ta_df_unit_options(ta_tinyscript_executor *state, const ta_df_unit_request *request, unsigned result[2])
{
    unsigned unit = request->unit, previous = request->previous, style, display;
    const char *const *list = unit <= TA_DF_DAYS ? ta_df_date_styles : unit <= TA_DF_SECONDS ? ta_df_time_styles : ta_df_subsecond_styles;
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){request->options, ta_df_units[unit], list}, TA_DF_UNSET}, &style))
        return false;
    bool clock = unit == TA_DF_HOURS || unit == TA_DF_MINUTES || unit == TA_DF_SECONDS;
    bool after_digits = previous == TA_DF_FRACTIONAL || previous == TA_DF_NUMERIC || previous == TA_DF_TWO_DIGIT;
    unsigned display_default = TA_DF_ALWAYS;
    if (style == TA_DF_UNSET) {
        if (request->base == TA_DF_DIGITAL) {
            if (!clock) display_default = TA_DF_AUTO;
            style = unit <= TA_DF_DAYS ? TA_DF_SHORT : TA_DF_NUMERIC;
        } else if (after_digits) {
            if (unit != TA_DF_MINUTES && unit != TA_DF_SECONDS) display_default = TA_DF_AUTO;
            style = TA_DF_NUMERIC;
        } else {
            display_default = TA_DF_AUTO;
            style = request->base;
        }
    }
    if (style == TA_DF_NUMERIC && unit >= TA_DF_MILLISECONDS) {
        style = TA_DF_FRACTIONAL;
        display_default = TA_DF_AUTO;
    }
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){request->options, ta_df_display_options[unit], ta_df_displays}, display_default}, &display))
        return false;
    bool digits = style == TA_DF_FRACTIONAL || style == TA_DF_NUMERIC || style == TA_DF_TWO_DIGIT;
    if ((display == TA_DF_ALWAYS && style == TA_DF_FRACTIONAL) || (previous == TA_DF_FRACTIONAL && style != TA_DF_FRACTIONAL) ||
        ((previous == TA_DF_NUMERIC || previous == TA_DF_TWO_DIGIT) && !digits))
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid combination of duration unit styles");
    if ((previous == TA_DF_NUMERIC || previous == TA_DF_TWO_DIGIT) && (unit == TA_DF_MINUTES || unit == TA_DF_SECONDS)) style = TA_DF_TWO_DIGIT;
    if (unit == TA_DF_HOURS && style == TA_DF_NUMERIC && request->two_digit_hours) style = TA_DF_TWO_DIGIT;
    result[0] = style;
    result[1] = display;
    return true;
}

/* The locale's digital pattern ("h:mm:ss"), UTF-16 units. */
static bool ta_df_clock_pattern(ta_tinyscript_executor *state, ta_binary64 data, ta_bytes *units)
{
    if (!ta_intl_data_text(state, &(ta_intl_data_key){data, ta_text("unit"), ta_text("duration.hms"), false}, units)) return false;
    if (!units->length) *units = (ta_bytes){(const uint8_t *)"h\0:\0m\0m\0:\0s\0s\0", 14};
    return true;
}

/* new Intl.DurationFormat(locales, options) (13.1.1). */
bool ta_intl_duration_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher, numbering_option;
    if (!ta_intl_options_object(state, &options, false) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_df_matchers}, &matcher) ||
        !ta_intl_type_option(state, &(ta_intl_option){options, "numberingSystem", NULL}, &numbering_option)) return false;
    ta_intl_resolved resolved;
    ta_bytes numbering;
    unsigned style;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "style", ta_df_base_styles}, TA_DF_SHORT}, &style)) return false;
    ta_bytes clock;
    if (!ta_df_clock_pattern(state, resolved.data, &clock)) return false;
    bool two_digit_hours = clock.length >= 4 && clock.data[0] == 'h' && clock.data[2] == 'h';
    unsigned chosen[TA_DF_UNIT_COUNT][2], previous = TA_DF_UNSET;
    for (unsigned unit = 0; unit < TA_DF_UNIT_COUNT; ++unit) {
        if (!ta_df_unit_options(state, &(ta_df_unit_request){options, unit, style, previous, two_digit_hours}, chosen[unit])) return false;
        if (unit >= TA_DF_HOURS && unit <= TA_DF_MICROSECONDS) previous = chosen[unit][0];
    }
    int32_t fraction;
    if (!ta_intl_integer_option(state, &(ta_intl_number_option){options, "fractionalDigits", 0, 9, -1}, &fraction)) return false;
    if (!ta_intl_numbering_locale(state, &(ta_intl_numbering_query){&resolved, numbering_option}, &numbering)) return false;
    ta_binary64 locale = ta_pop_slot(state);
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_DURATIONFORMAT)) || !ta_push_slot(state, locale) ||
        !ta_push_slot(state, resolved.data) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, style)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, fraction)) || !ta_ascii_value(state, numbering.length ? numbering : ta_text("latn")))
        return false;
    for (unsigned field = 0; field < 2; ++field)
        for (unsigned unit = 0; unit < TA_DF_UNIT_COUNT; ++unit)
            if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, chosen[unit][field]))) return false;
    return ta_intl_object(state, prototype, TA_DF_SLOTS);
}

static unsigned ta_df_slot(const uint64_t *slots, unsigned slot) { return (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[slot]}); }

/* ---- Formatting ---- */

/* An integral double under 10^25's exact digits, digits[i] the one at place value 10^i: from its
 * two halves (high * 2^32 + low) in base 10^9 limbs. A Number's shortest numeral would not do:
 * 4503599627370495e6 is 4503599627370494951424. */
enum { TA_DF_EXACT_DIGITS = 36 };
static void ta_df_exact_digits(double magnitude, uint8_t digits[TA_DF_EXACT_DIGITS])
{
    uint64_t high = (uint64_t)(magnitude / 4294967296.0), limbs[4] = {(uint64_t)(magnitude - (double)high * 4294967296.0), 0, 0, 0};
    for (unsigned i = 0; high; ++i, high /= 1000000000u) {
        uint64_t carry = (high % 1000000000u) * 4294967296u;
        for (unsigned j = i; carry; ++j) {
            limbs[j] += carry;
            carry = limbs[j] / 1000000000u;
            limbs[j] %= 1000000000u;
        }
    }
    for (unsigned j = 0; j + 1 < 4; ++j) limbs[j + 1] += limbs[j] / 1000000000u, limbs[j] %= 1000000000u;
    for (unsigned place = 0; place < TA_DF_EXACT_DIGITS; ++place) {
        uint64_t limb = limbs[place / 9];
        for (unsigned k = 0; k < place % 9; ++k) limb /= 10;
        digits[place] = (uint8_t)(limb % 10);
    }
}

/* ToDurationRecord (13.5.3) and IsValidDuration: the units' values, read in alphabetical order. */
typedef struct { double values[TA_DF_UNIT_COUNT]; int sign; } ta_df_duration;

static bool ta_df_duration_of(ta_tinyscript_executor *state, ta_binary64 input, ta_df_duration *out)
{
    static const uint8_t alphabetical[] = {TA_DF_DAYS, TA_DF_HOURS, TA_DF_MICROSECONDS, TA_DF_MILLISECONDS, TA_DF_MINUTES,
                                           TA_DF_MONTHS, TA_DF_NANOSECONDS, TA_DF_SECONDS, TA_DF_WEEKS, TA_DF_YEARS};
    uint8_t kind = ta_tag_kind(input.bits);
    *out = (ta_df_duration){{0}, 0};
    /* ToTemporalDuration: a Temporal.Duration's fields, or an ISO 8601 duration string's. */
    const ta_temporal_slots *temporal = ta_temporal_at(state, input, TA_TEMPORAL_DURATION);
    ta_temporal_slots parsed = {0};
    ta_bytes units;
    bool any = false;
    if (kind == TA_STRING) {
        if (!ta_temporal_units(state, input, &units)) return false;
        if (!ta_iso_parse_duration(units, &parsed.value.duration))
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: not an ISO 8601 duration string");
        temporal = &parsed;
    } else if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid duration: it must be an object");
    for (unsigned unit = 0; temporal && unit < TA_DF_UNIT_COUNT; ++unit) {
        double value = temporal->value.duration.field[unit];
        out->values[unit] = value == 0 ? 0 : value;
        any = true;
    }
    for (size_t i = 0; !temporal && i < sizeof alphabetical; ++i) {
        unsigned unit = alphabetical[i];
        ta_binary64 value;
        if (!ta_intl_get(state, &(ta_intl_option){input, ta_df_units[unit], NULL}, &value)) return false;
        if (ta_tag_kind(value.bits) == TA_VOID) continue;
        double number;
        if (!ta_require_number(state, value, &number)) return false;
        /* ToIntegerIfIntegral: a double of 2^53 or more is integral. */
        bool integral = number - number == 0 && (number >= 9007199254740992.0 || number <= -9007199254740992.0 || number == (double)(int64_t)number);
        if (!integral) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: a unit is not an integer");
        out->values[unit] = number == 0 ? 0 : number; /* -0 is 0. */
        any = true;
    }
    if (!any) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid duration: it has no unit");
    for (unsigned unit = 0; unit < TA_DF_UNIT_COUNT; ++unit) {
        double value = out->values[unit];
        int sign = value > 0 ? 1 : value < 0 ? -1 : 0;
        if (sign && out->sign && sign != out->sign) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: its units have mixed signs");
        if (sign) out->sign = sign;
        if (unit <= TA_DF_WEEKS && (value >= 4294967296.0 || value <= -4294967296.0))
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: out of range");
    }
    /* IsValidDuration: the days to nanoseconds as seconds, summed exactly in decimal columns (place
     * values 10^30 down to 10^-9), under 2^53 in magnitude. Units share a sign, so magnitudes add. */
    enum { TA_DF_INTEGER_PLACES = 31, TA_DF_PLACES = TA_DF_INTEGER_PLACES + 9 };
    static const uint32_t factor[] = {0, 0, 0, 86400, 3600, 60, 1, 1, 1, 1};
    static const int32_t shift[] = {0, 0, 0, 0, 0, 0, 0, 3, 6, 9};
    uint64_t columns[TA_DF_PLACES] = {0};
    for (unsigned unit = TA_DF_DAYS; unit < TA_DF_UNIT_COUNT; ++unit) {
        double magnitude = out->values[unit] < 0 ? -out->values[unit] : out->values[unit];
        if (magnitude >= 1e25) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: out of range");
        uint8_t digits[TA_DF_EXACT_DIGITS];
        ta_df_exact_digits(magnitude, digits);
        for (int32_t place = 0; place < TA_DF_EXACT_DIGITS; ++place) {
            int32_t column = TA_DF_INTEGER_PLACES - 1 - (place - shift[unit]);
            if (digits[place] && column >= 0) columns[column] += (uint64_t)digits[place] * factor[unit];
        }
    }
    for (int i = TA_DF_PLACES - 1; i > 0; --i) columns[i - 1] += columns[i] / 10, columns[i] %= 10;
    static const char limit[] = "9007199254740992"; /* 2^53 */
    int first = 0;
    while (first < TA_DF_INTEGER_PLACES && !columns[first]) ++first;
    int length = TA_DF_INTEGER_PLACES - first, compare = length - (int)(sizeof limit - 1);
    for (int i = 0; !compare && i < length; ++i) compare = (int)columns[first + i] - (limit[i] - '0');
    if (compare >= 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid duration: out of range");
    return true;
}

/* A format call: the DurationFormat, its call (whose invocation a NumberFormat would park), the
 * duration. */
typedef struct { const uint64_t *slots; const ta_native_invocation *invocation; const ta_df_duration *duration; } ta_df_job;

/* A unit's value as a decimal; with fraction, plus the fractional units after it (ComputeFractionalDigits),
 * added exactly as decimals. */
typedef struct { const ta_df_job *job; unsigned unit; bool fraction; } ta_df_value;

static bool ta_df_decimal(ta_tinyscript_executor *state, const ta_df_value *request, ta_intl_decimal *out)
{
    const ta_df_job *job = request->job;
    double value = job->duration->values[request->unit];
    if (!request->fraction) return ta_intl_numeric_value(state, ta_pack_value(TA_NUMBER, value), out);
    /* Columns of place values 10^30 down to 10^-9. */
    enum { TA_DF_INTEGER_COLUMNS = 31, TA_DF_COLUMNS = TA_DF_INTEGER_COLUMNS + 9 };
    uint32_t columns[TA_DF_COLUMNS] = {0};
    for (unsigned unit = request->unit, shift = 0; unit < TA_DF_UNIT_COUNT; ++unit, shift += 3) {
        if (unit != request->unit && ta_df_slot(job->slots, TA_DF_STYLES + unit) != TA_DF_FRACTIONAL) break;
        double part = job->duration->values[unit];
        uint8_t digits[TA_DF_EXACT_DIGITS];
        ta_df_exact_digits(part < 0 ? -part : part, digits);
        for (int32_t at = 0; at < TA_DF_EXACT_DIGITS; ++at) {
            int32_t place = at - (int32_t)shift, column = TA_DF_INTEGER_COLUMNS - 1 - place;
            if (column >= 0 && column < TA_DF_COLUMNS) columns[column] += digits[at];
        }
    }
    for (int i = TA_DF_COLUMNS - 1; i > 0; --i) columns[i - 1] += columns[i] / 10, columns[i] %= 10;
    uint8_t numeral[TA_DF_COLUMNS + 2];
    size_t length = 0;
    int first = 0;
    while (first < TA_DF_INTEGER_COLUMNS - 1 && !columns[first]) ++first;
    for (int i = first; i < TA_DF_COLUMNS; ++i) {
        if (i == TA_DF_INTEGER_COLUMNS) numeral[length++] = '.';
        numeral[length++] = (uint8_t)('0' + columns[i]);
    }
    uint8_t *copy = ta_allocate(ta_heap_arena(state), length, 1);
    if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_copy(copy, numeral, length);
    if (!ta_intl_decimal_read(ta_heap_arena(state), (ta_bytes){copy, length}, out)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->negative = value < 0 || (value == 0 && job->duration->sign < 0);
    return true;
}

/* One unit's number into out, its spans marked with the unit (source unit + 1): through a
 * NumberFormat of the unit style in the unit's style, or of digits (two for 2-digit), without a
 * sign once one has shown, with the fractional digits when it carries a fraction. */
typedef struct { const ta_df_job *job; unsigned unit; const ta_intl_decimal *value; bool sign_never, fraction; } ta_df_number;

static bool ta_df_format_number(ta_tinyscript_executor *state, const ta_df_number *number, ta_intl_output *out)
{
    const uint64_t *slots = number->job->slots;
    unsigned unit = number->unit, style = ta_df_slot(slots, TA_DF_STYLES + unit);
    int32_t fraction = (int32_t)ta_unpack_scalar((ta_binary64){.bits = slots[TA_DF_FRACTION]});
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    bool ok = true;
    if (style <= TA_DF_NARROW) {
        ok = ta_ascii_value(state, ta_text("unit")) && ta_intl_put_top(state, handle, "style") &&
             ta_ascii_value(state, ta_text(ta_df_singular[unit])) && ta_intl_put_top(state, handle, "unit") &&
             ta_ascii_value(state, ta_text(ta_df_styles[style])) && ta_intl_put_top(state, handle, "unitDisplay");
    } else {
        ok = ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0)) && ta_intl_put_top(state, handle, "useGrouping") &&
             (style != TA_DF_TWO_DIGIT || (ta_push_slot(state, ta_pack_value(TA_NUMBER, 2)) && ta_intl_put_top(state, handle, "minimumIntegerDigits")));
    }
    if (ok) ok = ta_push_slot(state, (ta_binary64){.bits = slots[TA_DF_NUMBERING]}) && ta_intl_put_top(state, handle, "numberingSystem");
    if (ok && number->sign_never) ok = ta_ascii_value(state, ta_text("never")) && ta_intl_put_top(state, handle, "signDisplay");
    if (ok && number->fraction)
        ok = ta_push_slot(state, ta_pack_value(TA_NUMBER, fraction < 0 ? 9 : fraction)) && ta_intl_put_top(state, handle, "maximumFractionDigits") &&
             ta_push_slot(state, ta_pack_value(TA_NUMBER, fraction < 0 ? 0 : fraction)) && ta_intl_put_top(state, handle, "minimumFractionDigits") &&
             ta_ascii_value(state, ta_text("trunc")) && ta_intl_put_top(state, handle, "roundingMode");
    if (!ok) return false;
    ta_binary64 arguments[2] = {{.bits = slots[TA_INTL_SLOT_LOCALE]}, ta_pack_value(TA_RECORD, handle)};
    ta_intl_call call = {number->job->invocation, false, {arguments, 2}, TA_NATIVE_INTL_NUMBERFORMAT, TA_INTL_DATES_ANY, {0}, NULL};
    if (!ta_intl_number_construct(state, &call)) return false;
    ta_binary64 format = *ta_stack_at(state, ta_stack_depth(state) - 1);
    out->source = (uint8_t)(unit + 1);
    ok = ta_intl_number_spans(state, &(ta_intl_number_job){format, *number->value}, out);
    out->source = 0;
    ta_pop_slot(state);
    return ok;
}

/* The digits between two letters of the clock pattern: its separator after a unit. */
static ta_bytes ta_df_separator(ta_bytes clock, uint8_t before, uint8_t after)
{
    size_t start = clock.length, end = clock.length;
    for (size_t i = 0; i + 1 < clock.length; i += 2) {
        if (!clock.data[i + 1] && clock.data[i] == before) start = i + 2;
        if (!clock.data[i + 1] && clock.data[i] == after && i >= start) { end = i; break; }
    }
    return start < end ? (ta_bytes){clock.data + start, end - start} : (ta_bytes){(const uint8_t *)":\0", 2};
}

static bool ta_df_zero(const ta_intl_decimal *value) { return value->special == TA_INTL_FINITE && value->count == 0; }

/* FormatNumericUnits (13.5.8): the digital units from the first numeric one, into out. */
typedef struct { const ta_df_job *job; unsigned first; bool *sign_displayed; } ta_df_numeric;

static bool ta_df_numeric_units(ta_tinyscript_executor *state, const ta_df_numeric *numeric, ta_intl_output *out)
{
    const ta_df_job *job = numeric->job;
    const uint64_t *slots = job->slots;
    const double *values = job->duration->values;
    ta_intl_decimal hours, minutes, seconds;
    bool fraction = ta_df_slot(slots, TA_DF_STYLES + TA_DF_MILLISECONDS) == TA_DF_FRACTIONAL;
    if (!ta_df_decimal(state, &(ta_df_value){job, TA_DF_HOURS, false}, &hours) ||
        !ta_df_decimal(state, &(ta_df_value){job, TA_DF_MINUTES, false}, &minutes) ||
        !ta_df_decimal(state, &(ta_df_value){job, TA_DF_SECONDS, fraction}, &seconds)) return false;
    bool hours_shown = numeric->first == TA_DF_HOURS && (values[TA_DF_HOURS] != 0 || ta_df_slot(slots, TA_DF_DISPLAYS + TA_DF_HOURS) == TA_DF_ALWAYS);
    bool seconds_shown = !ta_df_zero(&seconds) || ta_df_slot(slots, TA_DF_DISPLAYS + TA_DF_SECONDS) == TA_DF_ALWAYS;
    bool minutes_shown = numeric->first <= TA_DF_MINUTES &&
        ((hours_shown && seconds_shown) || values[TA_DF_MINUTES] != 0 || ta_df_slot(slots, TA_DF_DISPLAYS + TA_DF_MINUTES) == TA_DF_ALWAYS);
    ta_bytes clock;
    if (!ta_df_clock_pattern(state, (ta_binary64){.bits = slots[TA_DF_DATA]}, &clock)) return false;
    const struct { bool shown; unsigned unit; ta_intl_decimal *value; bool separated; uint8_t before, after; } units[] = {
        {hours_shown, TA_DF_HOURS, &hours, false, 0, 0},
        {minutes_shown, TA_DF_MINUTES, &minutes, hours_shown, 'h', 'm'},
        {seconds_shown, TA_DF_SECONDS, &seconds, minutes_shown, 'm', 's'},
    };
    for (size_t i = 0; i < sizeof units / sizeof units[0]; ++i) {
        if (!units[i].shown) continue;
        if (units[i].separated) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, ta_df_separator(clock, units[i].before, units[i].after));
        if (*numeric->sign_displayed && ta_df_zero(units[i].value) && job->duration->sign < 0) units[i].value->negative = true;
        ta_df_number number = {job, units[i].unit, units[i].value, !*numeric->sign_displayed, units[i].unit == TA_DF_SECONDS};
        if (!ta_df_format_number(state, &number, out)) return false;
        *numeric->sign_displayed = false;
    }
    return true;
}

/* PartitionDurationFormatPattern (13.5.9): the units' groups, then the list of them, into out. */
static bool ta_df_format(ta_tinyscript_executor *state, const ta_df_job *job, ta_intl_output *out)
{
    const uint64_t *slots = job->slots;
    ta_intl_output groups[TA_DF_UNIT_COUNT];
    uint32_t count = 0;
    bool sign_displayed = true, numeric_found = false;
    for (unsigned unit = 0; unit < TA_DF_UNIT_COUNT && !numeric_found; ++unit) {
        unsigned style = ta_df_slot(slots, TA_DF_STYLES + unit), display = ta_df_slot(slots, TA_DF_DISPLAYS + unit);
        ta_intl_output group = {.units = ta_intl_new_text(state)};
        if (style == TA_DF_NUMERIC || style == TA_DF_TWO_DIGIT) {
            if (!ta_df_numeric_units(state, &(ta_df_numeric){job, unit, &sign_displayed}, &group)) return false;
            numeric_found = true;
        } else {
            bool fraction = (unit == TA_DF_SECONDS || unit == TA_DF_MILLISECONDS || unit == TA_DF_MICROSECONDS) &&
                            ta_df_slot(slots, TA_DF_STYLES + unit + 1) == TA_DF_FRACTIONAL;
            numeric_found = fraction;
            ta_intl_decimal value;
            if (!ta_df_decimal(state, &(ta_df_value){job, unit, fraction}, &value)) return false;
            if (ta_df_zero(&value) && display != TA_DF_ALWAYS) continue;
            if (sign_displayed && ta_df_zero(&value) && job->duration->sign < 0) value.negative = true;
            if (!ta_df_format_number(state, &(ta_df_number){job, unit, &value, !sign_displayed, fraction}, &group)) return false;
            sign_displayed = false;
        }
        if (group.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (group.count) groups[count++] = group;
    }
    /* ListFormatParts (13.5.10): a list of units, short for the digital style. */
    unsigned style = ta_df_slot(slots, TA_DF_STYLE);
    return ta_intl_list_spans(state, &(ta_intl_list_job){{.bits = slots[TA_DF_DATA]}, 2, style == TA_DF_DIGITAL ? TA_DF_SHORT : style, groups, count}, out);
}

/* formatToParts' array: { type, value }, and unit for a unit's parts. */
static bool ta_df_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out)
{
    if (!ta_intl_push_parts(state, out)) return false;
    ta_binary64 array = *ta_stack_at(state, ta_stack_depth(state) - 1);
    for (uint32_t i = 0; i < out->count; ++i) {
        if (!out->spans[i].source) continue;
        ta_list_item item = {.receiver = array, .index = i};
        if (!ta_list_read(state, &item) || !ta_ascii_value(state, ta_text(ta_df_singular[out->spans[i].source - 1])) ||
            !ta_intl_put_top(state, ta_unpack_scalar(item.value), "unit")) return false;
    }
    return true;
}

/* resolvedOptions (13.3.5): a fractional unit reads as numeric. */
static bool ta_df_resolved_options(ta_tinyscript_executor *state, const uint64_t *slots)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    bool ok = ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}) && ta_intl_put_top(state, handle, "locale") &&
              ta_push_slot(state, (ta_binary64){.bits = slots[TA_DF_NUMBERING]}) && ta_intl_put_top(state, handle, "numberingSystem") &&
              ta_ascii_value(state, ta_text(ta_df_base_styles[ta_df_slot(slots, TA_DF_STYLE)])) && ta_intl_put_top(state, handle, "style");
    for (unsigned unit = 0; ok && unit < TA_DF_UNIT_COUNT; ++unit) {
        unsigned style = ta_df_slot(slots, TA_DF_STYLES + unit);
        ok = ta_ascii_value(state, ta_text(ta_df_styles[style == TA_DF_FRACTIONAL ? TA_DF_NUMERIC : style])) &&
             ta_intl_put_top(state, handle, ta_df_units[unit]) &&
             ta_ascii_value(state, ta_text(ta_df_displays[ta_df_slot(slots, TA_DF_DISPLAYS + unit)])) &&
             ta_intl_put_top(state, handle, ta_df_display_options[unit]);
    }
    int32_t fraction = (int32_t)ta_unpack_scalar((ta_binary64){.bits = slots[TA_DF_FRACTION]});
    if (ok && fraction >= 0) ok = ta_push_slot(state, ta_pack_value(TA_NUMBER, fraction)) && ta_intl_put_top(state, handle, "fractionalDigits");
    return ok && ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_intl_duration_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_DURATIONFORMAT);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.DurationFormat");
    if (id == TA_NATIVE_INTL_DURATIONFORMAT_RESOLVEDOPTIONS) return ta_df_resolved_options(state, slots);
    ta_df_duration duration;
    if (!ta_df_duration_of(state, invocation->args.count ? invocation->args.values[0] : ta_pack_value(TA_VOID, 0), &duration)) return false;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    if (!ta_df_format(state, &(ta_df_job){slots, invocation, &duration}, &out)) return false;
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (id == TA_NATIVE_INTL_DURATIONFORMAT_FORMATTOPARTS) return ta_df_push_parts(state, &out);
    return ta_intl_units_value(state, ta_intl_bytes(&out.units));
}
