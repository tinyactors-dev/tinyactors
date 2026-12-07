/* ECMA-402's number formatting apart from any executor: a decimal read from a numeral, rounded as
 * FormatNumericToString does (ECMA-402 15.5.3), and written through a CLDR number pattern (UTS 35,
 * part 3, 3.2) as spans of UTF-16 units: what Intl.NumberFormat's format and formatToParts give.
 * The executor's side, the options and the locale data, is builtin-intl-number.c. */
#include "intl.h"

void ta_intl_put_unit(ta_intl_text *text, uint32_t unit)
{
    uint8_t pair[2] = {(uint8_t)(unit & 0xff), (uint8_t)(unit >> 8)};
    ta_intl_append(text, (ta_bytes){pair, 2});
}

static uint32_t ta_intl_unit_at(ta_bytes units, size_t index)
{
    return (uint32_t)units.data[2 * index] | (uint32_t)units.data[2 * index + 1] << 8;
}

bool ta_intl_decimal_read(ta_arena *arena, ta_bytes numeral, ta_intl_decimal *out)
{
    *out = (ta_intl_decimal){0};
    size_t i = 0, n = numeral.length;
    if (i < n && (numeral.data[i] == '-' || numeral.data[i] == '+')) out->negative = numeral.data[i++] == '-';
    ta_bytes rest = {numeral.data + i, n - i};
    if (ta_equal(rest, ta_text("Infinity"))) { out->special = TA_INTL_INFINITE; return true; }
    if (ta_equal(rest, ta_text("NaN"))) { out->special = TA_INTL_NAN; out->negative = false; return true; }
    uint8_t *digits = ta_allocate(arena, n + 1, 1);
    if (!digits) return false;
    int32_t count = 0, exponent = 0;
    bool seen = false, point = false;
    for (; i < n; ++i) {
        uint8_t c = numeral.data[i];
        if (c == '.' && !point) { point = true; continue; }
        if (c < '0' || c > '9') break;
        seen = true;
        if (c == '0' && count == 0) {
            if (point) --exponent; /* A leading zero after the point moves the value down. */
            continue;
        }
        digits[count++] = c;
        if (!point) ++exponent;
    }
    if (!seen) return false;
    if (i < n) {
        if (numeral.data[i] != 'e' && numeral.data[i] != 'E') return false;
        bool negative = false;
        if (++i < n && (numeral.data[i] == '-' || numeral.data[i] == '+')) negative = numeral.data[i++] == '-';
        if (i == n) return false;
        int64_t value = 0;
        for (; i < n; ++i) {
            if (numeral.data[i] < '0' || numeral.data[i] > '9') return false;
            if (value < 100000000) value = value * 10 + (numeral.data[i] - '0');
        }
        exponent += (int32_t)(negative ? -value : value);
    }
    while (count && digits[count - 1] == '0') --count;
    out->digits = digits;
    out->count = count;
    out->exponent = count ? exponent : 0;
    return true;
}

/* ---- Rounding ---- */

/* The value × 10^fraction rounded to an integer that is a multiple of increment. */
typedef struct { const ta_intl_decimal *value; int32_t fraction; uint8_t mode; uint16_t increment; } ta_intl_round_step;
/* An integer's digits, 0 to 9, most significant first; leading zeros allowed, at least one digit. */
typedef struct { uint8_t *digits; int32_t length; } ta_intl_integer;

typedef enum { TA_INTL_REST_EXACT, TA_INTL_REST_BELOW, TA_INTL_REST_HALF, TA_INTL_REST_ABOVE } ta_intl_rest;

static bool ta_intl_round_up(const ta_intl_round_step *step, ta_intl_rest rest, const uint32_t remainder[2])
{
    bool negative = step->value->negative;
    uint32_t increment = step->increment, m = remainder[0];
    switch (step->mode) {
        case TA_INTL_ROUND_CEIL: return !negative;
        case TA_INTL_ROUND_FLOOR: return negative;
        case TA_INTL_ROUND_EXPAND: return true;
        case TA_INTL_ROUND_TRUNC: return false;
        default: break;
    }
    /* The half modes: (m + rest) against increment / 2, as 2m + 2·rest against increment. */
    int64_t room = (int64_t)increment - 2 * (int64_t)m;
    int compare = room >= 2 ? -1 : room == 1 ? (rest == TA_INTL_REST_HALF ? 0 : rest == TA_INTL_REST_ABOVE ? 1 : -1) :
        room == 0 ? (rest == TA_INTL_REST_EXACT ? 0 : 1) : 1;
    if (compare) return compare > 0;
    switch (step->mode) {
        case TA_INTL_ROUND_HALF_CEIL: return !negative;
        case TA_INTL_ROUND_HALF_FLOOR: return negative;
        case TA_INTL_ROUND_HALF_TRUNC: return false;
        case TA_INTL_ROUND_HALF_EVEN: return remainder[1] >= increment; /* The lower multiple is odd. */
        default: return true;
    }
}

static bool ta_intl_round_at(ta_arena *arena, const ta_intl_round_step *step, ta_intl_integer *out)
{
    const ta_intl_decimal *value = step->value;
    int32_t kept = value->count ? value->exponent + step->fraction : 0;
    int32_t length = kept > 0 ? kept : 0;
    uint8_t *digits = ta_allocate(arena, (size_t)length + 2, 1);
    if (!digits) return false;
    digits[0] = digits[1] = 0; /* A carry's place, and the zero of an empty integer. */
    for (int32_t i = 0; i < length; ++i) digits[1 + i] = i < value->count ? (uint8_t)(value->digits[i] - '0') : 0;
    ta_intl_rest rest = TA_INTL_REST_EXACT;
    if (kept < 0 && value->count) rest = TA_INTL_REST_BELOW;
    else if (kept < value->count) {
        uint8_t first = value->digits[kept];
        rest = first > '5' ? TA_INTL_REST_ABOVE : first < '5' ? TA_INTL_REST_BELOW :
            kept + 1 < value->count ? TA_INTL_REST_ABOVE : TA_INTL_REST_HALF;
    }
    uint32_t increment = step->increment ? step->increment : 1, remainder[2] = {0, 0};
    for (int32_t i = 1; i <= length; ++i) {
        remainder[0] = (remainder[0] * 10 + digits[i]) % increment;
        remainder[1] = (remainder[1] * 10 + digits[i]) % (2 * increment);
    }
    if (rest != TA_INTL_REST_EXACT || remainder[0]) {
        bool up = ta_intl_round_up(&(ta_intl_round_step){value, step->fraction, step->mode, (uint16_t)increment}, rest, remainder);
        uint32_t amount = up ? increment - remainder[0] : remainder[0];
        for (int32_t i = length; amount && i >= 0; --i) {
            int32_t digit = digits[i] + (up ? (int32_t)(amount % 10) : -(int32_t)(amount % 10));
            amount /= 10;
            if (digit >= 10) { digit -= 10; ++amount; }
            if (digit < 0) { digit += 10; ++amount; }
            digits[i] = (uint8_t)digit;
        }
    }
    bool carried = digits[0] != 0;
    out->digits = carried ? digits : digits + 1;
    out->length = length + (carried ? 1 : 0);
    if (!out->length) out->length = 1; /* digits[1], zero. */
    return true;
}

/* An integer's significant digits: its length without leading zeros. */
static int32_t ta_intl_significant(const ta_intl_integer *integer)
{
    int32_t i = 0;
    while (i < integer->length - 1 && integer->digits[i] == 0) ++i;
    return integer->length - i;
}

/* A rounding's result: the integer of value × 10^fraction, and how many fraction digits it must
 * keep. Its magnitude, the power of ten of its last place, is -fraction. */
typedef struct { ta_intl_integer integer; int32_t fraction, minimum_fraction; } ta_intl_round_result;

static bool ta_intl_round_fraction(ta_arena *arena, const ta_intl_round_input *input, ta_intl_round_result *out)
{
    const ta_intl_rounding *rounding = input->rounding;
    out->fraction = rounding->max_fraction;
    out->minimum_fraction = rounding->min_fraction;
    return ta_intl_round_at(arena, &(ta_intl_round_step){input->value, rounding->max_fraction, rounding->mode, rounding->increment}, &out->integer);
}

static bool ta_intl_round_significant(ta_arena *arena, const ta_intl_round_input *input, ta_intl_round_result *out)
{
    const ta_intl_rounding *rounding = input->rounding;
    const ta_intl_decimal *value = input->value;
    int32_t exponent = value->count ? value->exponent : 1;
    out->fraction = rounding->max_significant - exponent;
    if (!ta_intl_round_at(arena, &(ta_intl_round_step){value, out->fraction, rounding->mode, 1}, &out->integer)) return false;
    if (value->count && ta_intl_significant(&out->integer) > rounding->max_significant) {
        /* Rounded up to the next power of ten: one place fewer. */
        --out->integer.length;
        --out->fraction;
        ++exponent;
    }
    out->minimum_fraction = rounding->min_significant - exponent;
    return true;
}

bool ta_intl_round(ta_arena *arena, const ta_intl_round_input *input, ta_intl_rounded *out)
{
    const ta_intl_rounding *rounding = input->rounding;
    ta_intl_round_result result, other;
    switch (rounding->type) {
        case TA_INTL_ROUND_FRACTION:
            if (!ta_intl_round_fraction(arena, input, &result)) return false;
            break;
        case TA_INTL_ROUND_SIGNIFICANT:
            if (!ta_intl_round_significant(arena, input, &result)) return false;
            break;
        default: {
            if (!ta_intl_round_significant(arena, input, &result) || !ta_intl_round_fraction(arena, input, &other)) return false;
            /* morePrecision keeps the result whose last place is the smaller; lessPrecision the larger,
             * the fraction digits' on a tie (ECMA-402 15.5.3, step 5). */
            bool significant = rounding->type == TA_INTL_ROUND_MORE ? -result.fraction <= -other.fraction : -result.fraction > -other.fraction;
            if (!significant) result = other;
        }
    }
    /* The digits as integer and fraction parts, the fraction's trailing zeros dropped down to its
     * minimum, the integer padded to its own. */
    int32_t fraction = result.fraction, length = result.integer.length;
    const uint8_t *digits = result.integer.digits;
    int32_t zeros = fraction < 0 ? -fraction : 0;
    if (fraction < 0) fraction = 0;
    int32_t whole = length + zeros - fraction; /* Integer places; ≤ 0 when every digit is a fraction's. */
    int32_t integer_length = whole > 0 ? whole : 0;
    uint8_t *text = ta_allocate(arena, (size_t)(integer_length + rounding->min_integer + fraction + 2), 1);
    if (!text) return false;
    int32_t at = 0;
    bool leading = true;
    for (int32_t i = 0; i < integer_length; ++i) {
        uint8_t digit = i < length ? digits[i] : 0;
        if (leading && digit == 0 && integer_length - i > rounding->min_integer && i + 1 < integer_length) continue;
        leading = false;
        text[at++] = (uint8_t)('0' + digit);
    }
    int32_t pad = rounding->min_integer - at;
    if (at == 0 && pad < 1) pad = 1;
    if (pad > 0) {
        for (int32_t i = at - 1; i >= 0; --i) text[i + pad] = text[i];
        for (int32_t i = 0; i < pad; ++i) text[i] = '0';
        at += pad;
    }
    out->integer = (ta_bytes){text, (size_t)at};
    uint8_t *fraction_text = text + at;
    int32_t fraction_length = 0;
    for (int32_t place = 0; place < fraction; ++place) {
        int32_t index = whole + place; /* The digit's index in digits (negative: a leading zero). */
        fraction_text[fraction_length++] = (uint8_t)('0' + (index >= 0 && index < length ? digits[index] : 0));
    }
    int32_t minimum = result.minimum_fraction > 0 ? result.minimum_fraction : 0;
    while (fraction_length > minimum && fraction_text[fraction_length - 1] == '0') --fraction_length;
    if (rounding->strip_if_integer) {
        bool zero = true;
        for (int32_t i = 0; i < fraction_length; ++i) zero = zero && fraction_text[i] == '0';
        if (zero) fraction_length = 0;
    }
    out->fraction = (ta_bytes){fraction_text, (size_t)fraction_length};
    return true;
}

bool ta_intl_rounded_zero(const ta_intl_rounded *rounded)
{
    for (size_t i = 0; i < rounded->integer.length; ++i)
        if (rounded->integer.data[i] != '0') return false;
    for (size_t i = 0; i < rounded->fraction.length; ++i)
        if (rounded->fraction.data[i] != '0') return false;
    return true;
}

/* ---- Patterns ---- */

static bool ta_intl_number_unit(uint32_t unit)
{
    return unit == '#' || unit == '0' || unit == ',' || unit == '.' || unit == '@' || (unit >= '1' && unit <= '9');
}

/* The prefix, number and suffix of one subpattern: the number from its first number character to
 * its last, an exponent ("E0", "E+00") included; quotes keep a number character in an affix. */
typedef struct { ta_bytes prefix, number, suffix; } ta_intl_subpattern_parts;

static ta_intl_subpattern_parts ta_intl_subpattern(ta_bytes units)
{
    size_t count = units.length / 2, start = count, end = count;
    bool quoted = false;
    for (size_t i = 0; i < count; ++i) {
        uint32_t unit = ta_intl_unit_at(units, i);
        if (unit == '\'') quoted = !quoted;
        else if (!quoted && ta_intl_number_unit(unit)) { start = i; break; }
    }
    end = start;
    for (size_t i = start; i < count; ++i) {
        uint32_t unit = ta_intl_unit_at(units, i);
        if (ta_intl_number_unit(unit)) end = i + 1;
        else if (unit == 'E' && i + 1 < count) {
            size_t j = i + 1;
            if (ta_intl_unit_at(units, j) == '+') ++j;
            if (j < count && ta_intl_unit_at(units, j) == '0') {
                while (j < count && ta_intl_unit_at(units, j) == '0') ++j;
                end = i = j;
                --i;
            } else break;
        } else break;
    }
    return (ta_intl_subpattern_parts){{units.data, start * 2}, {units.data + start * 2, (end - start) * 2}, {units.data + end * 2, units.length - end * 2}};
}

void ta_intl_pattern_read(ta_bytes units, ta_intl_pattern *out)
{
    *out = (ta_intl_pattern){0};
    size_t count = units.length / 2, split = count;
    bool quoted = false;
    for (size_t i = 0; i < count; ++i) {
        uint32_t unit = ta_intl_unit_at(units, i);
        if (unit == '\'') quoted = !quoted;
        else if (unit == ';' && !quoted) { split = i; break; }
    }
    ta_intl_subpattern_parts positive = ta_intl_subpattern((ta_bytes){units.data, split * 2});
    ta_bytes number = positive.number;
    out->prefix = positive.prefix;
    out->suffix = positive.suffix;
    if (split < count) {
        ta_intl_subpattern_parts negative = ta_intl_subpattern((ta_bytes){units.data + (split + 1) * 2, units.length - (split + 1) * 2});
        out->negative = true;
        out->negative_prefix = negative.prefix;
        out->negative_suffix = negative.suffix;
    }
    /* Grouping: the digits after the last comma of the integer part, and between the last two. */
    size_t digits = number.length / 2, commas = 0;
    uint32_t since = 0, previous = 0;
    for (size_t i = 0; i < digits; ++i) {
        uint32_t unit = ta_intl_unit_at(number, i);
        if (unit == '.' || unit == 'E') break;
        if (unit == ',') {
            if (commas++) previous = since;
            since = 0;
        } else ++since;
    }
    if (commas) {
        out->primary = (uint8_t)since;
        out->secondary = (uint8_t)(commas > 1 && previous ? previous : since);
    }
    for (size_t i = 0; i < digits; ++i) {
        uint32_t unit = ta_intl_unit_at(number, i);
        if (unit == 'E') out->exponent = true;
        if (unit == '0' && !out->exponent) ++out->zeros;
    }
}

/* ---- Output ---- */

void ta_intl_emit(ta_intl_output *out, uint32_t type, ta_bytes units)
{
    if (!units.length) return;
    uint32_t start = out->units.length;
    ta_intl_append(&out->units, units);
    if (out->units.failed) return;
    if (out->count && out->spans[out->count - 1].type == type && (type == TA_INTL_SPAN_LITERAL || type == TA_INTL_SPAN_COMPACT) && out->spans[out->count - 1].source == out->source) {
        out->spans[out->count - 1].end = out->units.length;
        return;
    }
    if (out->count == out->capacity) {
        uint32_t capacity = out->capacity ? out->capacity * 2 : 16;
        ta_intl_span *spans = ta_allocate(out->units.arena, capacity * sizeof *spans, _Alignof(ta_intl_span));
        if (!spans) { out->units.failed = true; return; }
        if (out->count) ta_copy(spans, out->spans, out->count * sizeof *spans);
        out->spans = spans;
        out->capacity = capacity;
    }
    out->spans[out->count++] = (ta_intl_span){.type = (uint8_t)type, .source = out->source, .start = start, .end = out->units.length};
}

/* ASCII digits as UTF-16 units in a numbering system's digits (NULL for ASCII's), in the output's
 * arena. */
static ta_bytes ta_intl_ascii_units(ta_intl_output *out, ta_bytes ascii, const uint32_t *digits)
{
    ta_intl_text text = {.arena = out->units.arena};
    for (size_t i = 0; i < ascii.length; ++i) {
        uint32_t unit = digits && ascii.data[i] >= '0' && ascii.data[i] <= '9' ? digits[ascii.data[i] - '0'] : ascii.data[i];
        if (unit >= 0x10000) {
            ta_intl_put_unit(&text, 0xd800 + ((unit - 0x10000) >> 10));
            unit = 0xdc00 + ((unit - 0x10000) & 0x3ff);
        }
        ta_intl_put_unit(&text, unit);
    }
    if (text.failed) out->units.failed = true;
    return ta_intl_bytes(&text);
}

/* An affix: its special characters replaced by their symbols, quotes removed, the rest literal (or
 * compact, in a compact pattern, but for spaces). */
static void ta_intl_emit_affix(ta_intl_output *out, ta_bytes affix, const ta_intl_number_parts *parts)
{
    const ta_intl_symbols *symbols = parts->symbols;
    size_t count = affix.length / 2;
    bool quoted = false;
    for (size_t i = 0; i < count; ++i) {
        uint32_t unit = ta_intl_unit_at(affix, i);
        ta_bytes one = {affix.data + 2 * i, 2};
        if (unit == '\'') {
            if (i + 1 < count && ta_intl_unit_at(affix, i + 1) == '\'') ta_intl_emit(out, parts->affix_span, (ta_bytes){affix.data + 2 * ++i, 2});
            else quoted = !quoted;
            continue;
        }
        if (!quoted && unit == '%') ta_intl_emit(out, TA_INTL_SPAN_PERCENT, symbols->percent);
        else if (!quoted && unit == 0x2030) ta_intl_emit(out, TA_INTL_SPAN_PERCENT, symbols->permille);
        else if (!quoted && unit == '-') ta_intl_emit(out, TA_INTL_SPAN_MINUS, symbols->minus);
        else if (!quoted && unit == '+') ta_intl_emit(out, TA_INTL_SPAN_PLUS, symbols->plus);
        else if (!quoted && unit == 0xa4) {
            while (i + 1 < count && ta_intl_unit_at(affix, i + 1) == 0xa4) ++i;
            ta_intl_emit(out, TA_INTL_SPAN_CURRENCY, symbols->currency);
        } else {
            bool space = unit == ' ' || unit == 0xa0 || unit == 0x202f || unit == 0x200f || unit == 0x200e || unit == 0x61c;
            ta_intl_emit(out, space ? TA_INTL_SPAN_LITERAL : parts->affix_span, one);
        }
    }
}

static void ta_intl_emit_integer(ta_intl_output *out, const ta_intl_number_parts *parts)
{
    ta_bytes integer = parts->number->integer;
    size_t length = integer.length;
    uint32_t primary = parts->primary, secondary = parts->secondary ? parts->secondary : parts->primary;
    bool grouped = primary && parts->minimum_grouping && length >= primary + parts->minimum_grouping;
    if (!grouped) {
        ta_intl_emit(out, TA_INTL_SPAN_INTEGER, ta_intl_ascii_units(out, integer, parts->symbols->digits));
        return;
    }
    /* The groups from the left: the first takes what the others leave. */
    size_t first = length > primary ? (length - primary) % secondary : 0;
    if (length > primary && !first) first = secondary;
    if (length <= primary) first = length;
    size_t at = 0;
    while (at < length) {
        size_t size = at == 0 ? first : length - at == primary ? primary : secondary;
        ta_intl_emit(out, TA_INTL_SPAN_INTEGER, ta_intl_ascii_units(out, (ta_bytes){integer.data + at, size}, parts->symbols->digits));
        at += size;
        if (at < length) ta_intl_emit(out, TA_INTL_SPAN_GROUP, parts->symbols->group);
    }
}

/* Whether a pattern's affix (UTF-16 units) has the minus sign's placeholder. */
static bool ta_intl_has_minus(ta_bytes units)
{
    for (size_t i = 0; i + 1 < units.length; i += 2)
        if (units.data[i] == '-' && !units.data[i + 1]) return true;
    return false;
}

void ta_intl_format_number(ta_intl_output *out, const ta_intl_number_parts *parts)
{
    const ta_intl_pattern *affixes = parts->affixes;
    const ta_intl_symbols *symbols = parts->symbols;
    /* A plus sign takes the negative subpattern only when it has a minus to show it in place of:
     * accounting's "(¤#)" keeps the positive pattern with a plus before it. */
    bool explicit_negative = affixes->negative && (parts->sign == TA_INTL_SIGN_MINUS ||
        (parts->sign == TA_INTL_SIGN_PLUS && (ta_intl_has_minus(affixes->negative_prefix) || ta_intl_has_minus(affixes->negative_suffix))));
    ta_bytes prefix = explicit_negative ? affixes->negative_prefix : affixes->prefix;
    ta_bytes suffix = explicit_negative ? affixes->negative_suffix : affixes->suffix;
    ta_intl_symbols swapped;
    ta_intl_number_parts local = *parts;
    if (explicit_negative && parts->sign == TA_INTL_SIGN_PLUS) {
        swapped = *symbols;
        swapped.minus = symbols->plus; /* The negative subpattern's minus shows the plus sign. */
        local.symbols = &swapped;
    }
    if (!explicit_negative && parts->sign == TA_INTL_SIGN_MINUS) ta_intl_emit(out, TA_INTL_SPAN_MINUS, symbols->minus);
    if (!explicit_negative && parts->sign == TA_INTL_SIGN_PLUS) ta_intl_emit(out, TA_INTL_SPAN_PLUS, symbols->plus);
    if (parts->approximately) ta_intl_emit(out, TA_INTL_SPAN_APPROXIMATELY, symbols->approximately);
    ta_intl_emit_affix(out, prefix, &local);
    if (parts->special == TA_INTL_NAN) ta_intl_emit(out, TA_INTL_SPAN_NAN, symbols->nan);
    else if (parts->special == TA_INTL_INFINITE) ta_intl_emit(out, TA_INTL_SPAN_INFINITY, symbols->infinity);
    else {
        ta_intl_emit_integer(out, parts);
        if (parts->number->fraction.length) {
            ta_intl_emit(out, TA_INTL_SPAN_DECIMAL, symbols->decimal);
            ta_intl_emit(out, TA_INTL_SPAN_FRACTION, ta_intl_ascii_units(out, parts->number->fraction, parts->symbols->digits));
        }
        if (parts->scientific) {
            ta_intl_emit(out, TA_INTL_SPAN_EXPONENT_SEPARATOR, symbols->exponential);
            if (parts->exponent < 0) ta_intl_emit(out, TA_INTL_SPAN_EXPONENT_MINUS, symbols->minus);
            uint8_t digits[12];
            uint32_t magnitude = (uint32_t)(parts->exponent < 0 ? -(int64_t)parts->exponent : parts->exponent), at = sizeof digits;
            do digits[--at] = (uint8_t)('0' + magnitude % 10); while ((magnitude /= 10) != 0);
            ta_intl_emit(out, TA_INTL_SPAN_EXPONENT_INTEGER, ta_intl_ascii_units(out, (ta_bytes){digits + at, sizeof digits - at}, parts->symbols->digits));
        }
    }
    ta_intl_emit_affix(out, suffix, &local);
}

/* ---- Plural rules ---- */

/* A rule's reader: the text and the position of its next token. */
typedef struct { ta_bytes text; size_t at; } ta_intl_rule_reader;

static void ta_intl_rule_space(ta_intl_rule_reader *reader)
{
    while (reader->at < reader->text.length && reader->text.data[reader->at] == ' ') ++reader->at;
}

/* Takes the word or symbol if it comes next. */
static bool ta_intl_rule_take(ta_intl_rule_reader *reader, const char *word)
{
    ta_intl_rule_space(reader);
    ta_bytes expected = ta_text(word);
    if (reader->at + expected.length > reader->text.length) return false;
    for (size_t i = 0; i < expected.length; ++i)
        if (reader->text.data[reader->at + i] != expected.data[i]) return false;
    reader->at += expected.length;
    return true;
}

static uint64_t ta_intl_rule_number(ta_intl_rule_reader *reader)
{
    ta_intl_rule_space(reader);
    uint64_t value = 0;
    while (reader->at < reader->text.length && reader->text.data[reader->at] >= '0' && reader->text.data[reader->at] <= '9')
        value = value * 10 + (uint64_t)(reader->text.data[reader->at++] - '0');
    return value;
}

/* Digits as an integer modulo m (saturated, for m 0). */
static uint64_t ta_intl_digits_value(ta_bytes digits, uint64_t modulus)
{
    uint64_t value = 0;
    for (size_t i = 0; i < digits.length; ++i) {
        uint64_t digit = (uint64_t)(digits.data[i] - '0');
        if (modulus) value = (value * 10 + digit) % modulus;
        else value = value > (UINT64_MAX - 9) / 10 ? UINT64_MAX : value * 10 + digit;
    }
    return value;
}

/* relation = operand ('%' value)? ('=' | '!=') range_list. */
static bool ta_intl_rule_relation(ta_intl_rule_reader *reader, const ta_intl_plural_operands *operands)
{
    ta_intl_rule_space(reader);
    uint8_t operand = reader->at < reader->text.length ? reader->text.data[reader->at++] : 0;
    uint64_t modulus = ta_intl_rule_take(reader, "%") ? ta_intl_rule_number(reader) : 0;
    bool negated = ta_intl_rule_take(reader, "!=");
    if (!negated) ta_intl_rule_take(reader, "=");
    ta_bytes fraction = operands->fraction, trimmed = fraction;
    while (trimmed.length && trimmed.data[trimmed.length - 1] == '0') --trimmed.length;
    bool integral = true;
    uint64_t value = 0;
    switch (operand) {
        case 'n': integral = trimmed.length == 0; value = ta_intl_digits_value(operands->integer, modulus); break;
        case 'i': value = ta_intl_digits_value(operands->integer, modulus); break;
        case 'v': value = fraction.length; break;
        case 'w': value = trimmed.length; break;
        case 'f': value = ta_intl_digits_value(fraction, modulus); break;
        case 't': value = ta_intl_digits_value(trimmed, modulus); break;
        case 'c': case 'e': value = operands->exponent > 0 ? (uint64_t)operands->exponent : 0; break;
        default: integral = false;
    }
    if (modulus && (operand == 'v' || operand == 'w' || operand == 'c' || operand == 'e')) value %= modulus;
    bool found = false;
    do {
        uint64_t low = ta_intl_rule_number(reader), high = ta_intl_rule_take(reader, "..") ? ta_intl_rule_number(reader) : low;
        found = found || (integral && value >= low && value <= high);
    } while (ta_intl_rule_take(reader, ","));
    return negated ? !found : found;
}

bool ta_intl_plural_matches(ta_bytes rule, const ta_intl_plural_operands *operands)
{
    ta_intl_rule_reader reader = {rule, 0};
    ta_intl_rule_space(&reader);
    if (reader.at == rule.length) return false;
    bool any = false;
    do {
        bool all = true;
        do all = ta_intl_rule_relation(&reader, operands) && all;
        while (ta_intl_rule_take(&reader, "and"));
        any = any || all;
    } while (ta_intl_rule_take(&reader, "or"));
    return any;
}
