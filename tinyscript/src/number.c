#include "number.h"
#define TA_UNICODE_SPACES
#include "unicode.inc"

/* Keep the leading 53 bits, the first discarded bit, and whether any later
 * bit was set. This rounds once, even at the boundary with infinity. */
double ta_round_integer(ta_rounded_integer input)
{
    uint32_t width = input.width;
    uint64_t significand = input.significand;
    bool negative = input.negative;
    if (width <= 53) return negative ? -(double)significand : (double)significand;
    if (width > 1024) return negative ? -ta_binary64_infinity() : ta_binary64_infinity();
    if (input.guard && (input.sticky || (significand & 1) != 0)) ++significand;
    if (significand == (UINT64_C(1) << 53)) { significand >>= 1; ++width; }
    uint64_t bits = ((uint64_t)(width + 1022) << 52) | (significand & UINT64_C(0xfffffffffffff));
    return (ta_binary64){.bits = bits | ((uint64_t)negative << 63)}.number;
}

bool ta_js_space(uint32_t unit)
{
    return (unit >= 9 && unit <= 13) || unit == 0x2028 || unit == 0x2029 ||
        unit == 0xfeff || ta_space_separator(unit);
}

typedef struct {
    ta_bytes bytes;
    size_t cursor;
    size_t end;
    ta_number_syntax syntax;
} ta_number_reader;

static uint32_t ta_unit_at(const ta_number_reader *r, size_t index)
{
    if (r->syntax == TA_NUMBER_SOURCE) return r->bytes.data[index];
    return r->bytes.data[index * 2] | ((uint32_t)r->bytes.data[index * 2 + 1] << 8);
}

static uint32_t ta_next_unit(const ta_number_reader *r)
{
    return r->cursor == r->end ? UINT32_MAX : ta_unit_at(r, r->cursor);
}

static uint32_t ta_digit_value(uint32_t ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'Z') return ch - 'A' + 10;
    return UINT32_MAX;
}

static bool ta_radix_number(ta_number_reader r, uint32_t radix, double *out)
{
    uint32_t shift = radix == 16 ? 4u : radix == 8 ? 3u : 1u;
    ta_rounded_integer value = {0};
    bool digit_seen = false;
    while (r.cursor < r.end) {
        uint32_t ch = ta_unit_at(&r, r.cursor++);
        if (ch == '_' && r.syntax == TA_NUMBER_SOURCE && digit_seen) {
            digit_seen = false;
            continue;
        }
        uint32_t digit = ta_digit_value(ch);
        if (digit >= radix) return false;
        digit_seen = true;
        if (value.width > 1024) continue;
        for (uint32_t j = shift; j != 0;) {
            uint32_t bit = (digit >> --j) & 1;
            if (value.width == 0 && bit == 0) continue;
            if (++value.width <= 53) value.significand = (value.significand << 1) | bit;
            else if (value.width == 54) value.guard = bit != 0;
            else value.sticky = value.sticky || bit != 0;
        }
    }
    *out = ta_round_integer(value);
    return digit_seen;
}

/* Every binary64 rounding midpoint is an odd integer of at most 54 bits
 * times a power of two >= -1075. Its terminating decimal has fewer than
 * 800 significant digits. After retaining 800 digits, only an exact tie
 * can be affected by a nonzero omitted tail. */
enum { TA_DECIMAL_DIGITS = 800, TA_DECIMAL_WORDS = 96 };
typedef struct { uint32_t limb[TA_DECIMAL_WORDS]; uint32_t count; } ta_natural;
typedef struct {
    ta_natural coefficient;
    uint32_t digits;
    bool sticky;
    int64_t order;
} ta_decimal;

static void ta_natural_scale(ta_natural *n, uint32_t factor, uint32_t extra)
{
    uint64_t carry = extra;
    for (uint32_t i = 0; i < n->count; ++i) {
        carry += (uint64_t)n->limb[i] * factor;
        n->limb[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry != 0) n->limb[n->count++] = (uint32_t)carry;
}

static uint32_t ta_natural_width(const ta_natural *n)
{
    if (n->count == 0) return 0;
    uint32_t width = (n->count - 1) * 32;
    for (uint32_t last = n->limb[n->count - 1]; last != 0; last >>= 1) ++width;
    return width;
}

/* Accumulate the mathematical integer before rounding once. As soon as
 * its width exceeds 1024 bits, every remaining valid prefix overflows. */
double ta_parse_integer(ta_bytes text, uint32_t radix)
{
    ta_number_reader r = {.bytes = text, .end = text.length / 2, .syntax = TA_NUMBER_STRING};
    while (r.cursor < r.end && ta_js_space(ta_next_unit(&r))) ++r.cursor;
    bool negative = ta_next_unit(&r) == '-';
    if (negative || ta_next_unit(&r) == '+') ++r.cursor;
    if (radix != 0 && (radix < 2 || radix > 36)) return ta_binary64_nan();
    if ((!radix || radix == 16) && r.end - r.cursor >= 2 && ta_next_unit(&r) == '0') {
        uint32_t prefix = ta_unit_at(&r, r.cursor + 1);
        if (prefix == 'x' || prefix == 'X') { r.cursor += 2; radix = 16; }
    }
    if (!radix) radix = 10;
    size_t start = r.cursor;
    ta_natural integer = {0};
    for (; r.cursor < r.end; ++r.cursor) {
        uint32_t digit = ta_digit_value(ta_next_unit(&r));
        if (digit >= radix) break;
        ta_natural_scale(&integer, radix, digit);
        if (integer.count > 32) return negative ? -ta_binary64_infinity() : ta_binary64_infinity();
    }
    if (r.cursor == start) return ta_binary64_nan();
    uint32_t width = ta_natural_width(&integer);
    ta_rounded_integer value = {.width = width, .negative = negative};
    for (uint32_t i = width; i;) {
        --i;
        uint32_t bit = (integer.limb[i / 32] >> (i % 32)) & 1;
        if (width - i <= 53) value.significand = (value.significand << 1) | bit;
        else if (width - i == 54) value.guard = bit != 0;
        else if (bit) { value.sticky = true; break; }
    }
    return ta_round_integer(value);
}

static void ta_natural_shift(ta_natural *n, uint32_t bits)
{
    if (bits == 0 || n->count == 0) return;
    uint32_t words = bits / 32;
    for (uint32_t i = n->count; i != 0; --i) n->limb[i + words - 1] = n->limb[i - 1];
    for (uint32_t i = 0; i < words; ++i) n->limb[i] = 0;
    n->count += words;
    if (bits % 32 != 0) ta_natural_scale(n, UINT32_C(1) << (bits % 32), 0);
}

static int ta_natural_compare(const ta_natural *a, const ta_natural *b)
{
    if (a->count != b->count) return a->count < b->count ? -1 : 1;
    for (uint32_t i = a->count; i != 0; --i)
        if (a->limb[i - 1] != b->limb[i - 1]) return a->limb[i - 1] < b->limb[i - 1] ? -1 : 1;
    return 0;
}

static void ta_natural_subtract(ta_natural *a, const ta_natural *b)
{
    uint64_t borrow = 0;
    for (uint32_t i = 0; i < a->count; ++i) {
        uint64_t sub = borrow + (i < b->count ? (uint64_t)b->limb[i] : 0);
        uint32_t original = a->limb[i];
        a->limb[i] = (uint32_t)((uint64_t)original - sub);
        borrow = original < sub;
    }
    while (a->count != 0 && a->limb[a->count - 1] == 0) --a->count;
}

typedef struct {
    uint8_t digits[121]; /* 21 integral digits plus 100 fraction digits. */
    unsigned count;
    int order; /* The first digit multiplies radix^order. */
} ta_radix_digits;

static void ta_natural_pow(ta_natural *n, unsigned radix, unsigned power)
{
    if (!power) return;
    if ((radix & (radix - 1)) == 0) {
        unsigned shift = 0;
        for (unsigned r = radix; r > 1; r >>= 1) ++shift;
        ta_natural_shift(n, shift * power);
        return;
    }
    unsigned chunk = 1, count = 0;
    while (count < power && chunk <= UINT32_MAX / radix) { chunk *= radix; ++count; }
    while (power >= count) { ta_natural_scale(n, chunk, 0); power -= count; }
    unsigned tail = 1;
    while (power--) tail *= radix;
    if (tail > 1) ta_natural_scale(n, tail, 0);
}

/* A binary64 value as the ratio value / denominator and, when `boundaries` is set, the distances
 * low and high to its rounding boundaries, at the same scale. */
typedef struct {
    ta_natural value, denominator, low, high;
    bool boundaries;
} ta_digit_ratio;

/* Normalize the exact binary value to [1, radix). Shortest formatting
 * also needs the distances to the binary64 rounding boundaries. */
static int ta_normalize_digits(uint64_t magnitude, unsigned radix, ta_digit_ratio *ratio)
{
    ta_natural *value = &ratio->value, *denominator = &ratio->denominator;
    ta_natural *low = ratio->boundaries ? &ratio->low : NULL, *high = ratio->boundaries ? &ratio->high : NULL;
    unsigned biased = (unsigned)(magnitude >> 52);
    uint64_t mantissa = magnitude & UINT64_C(0xfffffffffffff);
    if (biased) mantissa |= UINT64_C(1) << 52;
    int exponent = biased ? (int)biased - 1075 : -1074;
    uint64_t scaled = mantissa << 2;
    *value = (ta_natural){.limb = {(uint32_t)scaled, (uint32_t)(scaled >> 32)}, .count = scaled >> 32 ? 2 : 1};
    *denominator = (ta_natural){.limb = {1}, .count = 1};
    if (low) *low = (ta_natural){.limb = {biased > 1 && mantissa == (UINT64_C(1) << 52) ? 1u : 2u}, .count = 1};
    if (high) *high = (ta_natural){.limb = {2}, .count = 1};
    int leading_bit = (int)ta_natural_width(value) - 1 + exponent - 2;
    /* round(4096 / log2(radix)). This estimate only selects the initial
     * exponent. All boundaries and their correction below are exact. */
    static const uint16_t radix_log[37] = {
        0, 0, 4096, 2584, 2048, 1764, 1585, 1459, 1365, 1292,
        1233, 1184, 1143, 1107, 1076, 1048, 1024, 1002, 982, 964,
        948, 933, 919, 905, 893, 882, 871, 861, 852, 843,
        835, 827, 819, 812, 805, 799, 792
    };
    int projected = leading_bit * radix_log[radix];
    int order = projected >= 0 ? projected / 4096 : -((-projected + 4095) / 4096);
    if (exponent >= 2) {
        ta_natural_shift(value, (unsigned)(exponent - 2));
        if (low) ta_natural_shift(low, (unsigned)(exponent - 2));
        if (high) ta_natural_shift(high, (unsigned)(exponent - 2));
    } else ta_natural_shift(denominator, (unsigned)(2 - exponent));
    if (order >= 0) ta_natural_pow(denominator, radix, (unsigned)order);
    else {
        ta_natural_pow(value, radix, (unsigned)-order);
        if (low) ta_natural_pow(low, radix, (unsigned)-order);
        if (high) ta_natural_pow(high, radix, (unsigned)-order);
    }
    while (ta_natural_compare(value, denominator) < 0) {
        ta_natural_scale(value, radix, 0);
        if (low) ta_natural_scale(low, radix, 0);
        if (high) ta_natural_scale(high, radix, 0);
        --order;
    }
    for (;;) {
        ta_natural next = *denominator;
        ta_natural_scale(&next, radix, 0);
        if (ta_natural_compare(value, &next) < 0) break;
        *denominator = next;
        ++order;
    }
    return order;
}

/* Generate digits until either adjacent decimal candidate first enters
 * the binary64 rounding interval. At powers of two the lower midpoint
 * is closer. An even significand includes both endpoints. */
static void ta_shortest_digits(uint64_t magnitude, unsigned radix, ta_radix_digits *result)
{
    ta_digit_ratio ratio;
    ratio.boundaries = true;
    int order = ta_normalize_digits(magnitude, radix, &ratio);
    ta_natural next;
    bool inclusive = (magnitude & 1) == 0;
    unsigned parity = 0;
    result->order = order;
    result->count = 0;
    for (;;) {
        uint8_t digit = 0;
        while (ta_natural_compare(&ratio.value, &ratio.denominator) >= 0) { ta_natural_subtract(&ratio.value, &ratio.denominator); ++digit; }
        next = ratio.denominator;
        ta_natural_subtract(&next, &ratio.value);
        int a = ta_natural_compare(&ratio.value, &ratio.low), b = ta_natural_compare(&next, &ratio.high);
        bool down = a < 0 || (a == 0 && inclusive), up = b < 0 || (b == 0 && inclusive);
        result->digits[result->count++] = digit;
        parity = (parity * radix + digit) & 1u;
        if (down || up) {
            int nearer = ta_natural_compare(&ratio.value, &next);
            if (up && (!down || nearer > 0 || (nearer == 0 && parity))) {
                while (result->count && result->digits[result->count - 1] == radix - 1) --result->count;
                if (result->count) ++result->digits[result->count - 1];
                else { result->digits[result->count++] = 1; ++result->order; }
            }
            return;
        }
        ta_natural_scale(&ratio.value, radix, 0);
        ta_natural_scale(&ratio.low, radix, 0);
        ta_natural_scale(&ratio.high, radix, 0);
    }
}

/* Produce exactly the requested precision and round a halfway case away
 * from zero. The caller adds the original sign after formatting. */
static void ta_requested_decimal(uint64_t magnitude, ta_number_notation notation, ta_radix_digits *result)
{
    ta_number_format format = notation.format;
    unsigned precision = (unsigned)notation.precision;
    ta_digit_ratio ratio;
    ratio.boundaries = false;
    result->order = ta_normalize_digits(magnitude, 10, &ratio);
    int wanted = (int)precision;
    if (format == TA_NUMBER_FIXED) wanted += result->order + 1;
    else if (format == TA_NUMBER_EXPONENTIAL) ++wanted;
    if (wanted <= 0) {
        ta_natural_scale(&ratio.denominator, 5, 0);
        result->digits[0] = wanted == 0 && ta_natural_compare(&ratio.value, &ratio.denominator) >= 0;
        result->count = 1;
        result->order = result->digits[0] ? -(int)precision : 0;
        return;
    }
    result->count = (unsigned)wanted;
    for (unsigned i = 0; i < result->count; ++i) {
        unsigned digit = 0;
        while (ta_natural_compare(&ratio.value, &ratio.denominator) >= 0) {
            ta_natural_subtract(&ratio.value, &ratio.denominator);
            ++digit;
        }
        result->digits[i] = (uint8_t)digit;
        if (!ratio.value.count) {
            ta_zero(result->digits + i + 1, result->count - i - 1);
            return;
        }
        ta_natural_scale(&ratio.value, i + 1 == result->count ? 2 : 10, 0);
    }
    if (ta_natural_compare(&ratio.value, &ratio.denominator) < 0) return;
    for (unsigned i = result->count; i;) {
        if (++result->digits[--i] != 10) return;
        result->digits[i] = 0;
    }
    result->digits[0] = 1;
    ++result->order;
}

static size_t ta_unsigned_ascii(uint64_t value, uint8_t *out)
{
    size_t count = 0;
    do { out[count++] = (uint8_t)('0' + value % 10); value /= 10; } while (value);
    for (size_t i = 0; i < count / 2; ++i) {
        uint8_t saved = out[i];
        out[i] = out[count - 1 - i];
        out[count - 1 - i] = saved;
    }
    return count;
}

/* How digits are written: in scientific notation or not, and how many. */
typedef struct {
    bool scientific;
    unsigned digits;
} ta_digit_layout;

static size_t ta_emit_digits(const ta_radix_digits *decimal, ta_digit_layout layout, uint8_t *out)
{
    bool scientific = layout.scientific;
    unsigned digits = layout.digits;
    size_t size = 0;
    int point = scientific ? 1 : decimal->order + 1;
    if (point <= 0) {
        out[size++] = '0';
        out[size++] = '.';
        for (int i = point; i < 0; ++i) out[size++] = '0';
    }
    for (unsigned i = 0; i < digits; ++i) {
        if (point > 0 && (int)i == point) out[size++] = '.';
        out[size++] = ta_radix_digit(i < decimal->count ? decimal->digits[i] : 0);
    }
    for (int i = (int)digits; i < point; ++i) out[size++] = '0';
    if (scientific) {
        out[size++] = 'e';
        out[size++] = decimal->order < 0 ? '-' : '+';
        size += ta_unsigned_ascii((unsigned)(decimal->order < 0 ? -decimal->order : decimal->order), out + size);
    }
    return size;
}

size_t ta_number_ascii(double value, uint8_t out[32])
{
    if (value != value) { ta_copy(out, "NaN", 3); return 3; }
    if (value == 0) { out[0] = '0'; return 1; }
    size_t size = 0;
    if (value < 0) { out[size++] = '-'; value = -value; }
    if (value == ta_binary64_infinity()) { ta_copy(out + size, "Infinity", 8); return size + 8; }
    if (value <= 0x1.fffffffffffffp+52 && (double)(uint64_t)value == value)
        return size + ta_unsigned_ascii((uint64_t)value, out + size);
    ta_radix_digits decimal;
    ta_shortest_digits((ta_binary64){.number = value}.bits, 10, &decimal);
    bool scientific = decimal.order < -6 || decimal.order >= 21;
    return size + ta_emit_digits(&decimal, (ta_digit_layout){.scientific = scientific, .digits = decimal.count}, out + size);
}

size_t ta_number_radix(double value, unsigned radix, uint8_t out[TA_RADIX_BYTES])
{
    if (radix == 10 || value == 0 || value != value || value == ta_binary64_infinity() || value == -ta_binary64_infinity())
        return ta_number_ascii(value, out);
    bool negative = value < 0;
    if (negative) { *out++ = '-'; value = -value; }
    ta_radix_digits digits;
    ta_shortest_digits((ta_binary64){.number = value}.bits, radix, &digits);
    return negative + ta_emit_digits(&digits, (ta_digit_layout){.scientific = false, .digits = digits.count}, out);
}

size_t ta_format_number(double number, ta_number_notation notation, uint8_t out[TA_FORMAT_BYTES])
{
    ta_number_format format = notation.format;
    int precision = notation.precision;
    if (number != number || number == ta_binary64_infinity() || number == -ta_binary64_infinity() ||
        (format == TA_NUMBER_PRECISION && precision < 0) ||
        (format == TA_NUMBER_FIXED && (number <= -1e21 || number >= 1e21))) return ta_number_ascii(number, out);
    bool negative = number < 0;
    if (negative) { *out++ = '-'; number = -number; }
    ta_radix_digits decimal = {.count = 1};
    if (number != 0) {
        uint64_t magnitude = (ta_binary64){.number = number}.bits;
        if (precision < 0) ta_shortest_digits(magnitude, 10, &decimal);
        else ta_requested_decimal(magnitude, notation, &decimal);
    }
    bool scientific = format == TA_NUMBER_EXPONENTIAL ||
        (format == TA_NUMBER_PRECISION && (decimal.order < -6 || decimal.order >= precision));
    unsigned digits = decimal.count;
    if (format == TA_NUMBER_FIXED) {
        int wanted = decimal.order + precision + 1;
        digits = wanted > 0 ? (unsigned)wanted : 1;
    } else if (precision >= 0) digits = (unsigned)precision + (format == TA_NUMBER_EXPONENTIAL);
    return negative + ta_emit_digits(&decimal, (ta_digit_layout){.scientific = scientific, .digits = digits}, out);
}

/* Normalize numerator/denominator to [1,2), then extract precisely the
 * significant bits needed at this exponent. Storage is bounded by the
 * 800-digit coefficient (<2660 bits), 5^1123 (<2610 bits), and two
 * extra normalization/remainder bits. */
static double ta_decimal_binary(ta_decimal *decimal)
{
    if (decimal->digits == 0 || decimal->order < -324) return 0;
    if (decimal->order > 308) return ta_binary64_infinity();
    int32_t power = (int32_t)decimal->order + 1 - (int32_t)decimal->digits;
    ta_natural *n = &decimal->coefficient;
    if (n->count <= 2 && power >= -22 && power <= 22) {
        uint64_t integer = n->limb[0];
        if (n->count == 2) integer |= (uint64_t)n->limb[1] << 32;
        if (integer <= (UINT64_C(1) << 53)) {
            double scale = 1;
            for (int32_t i = 0; i < (power < 0 ? -power : power); ++i) scale *= 10;
            return power < 0 ? (double)integer / scale : (double)integer * scale;
        }
    }
    ta_natural denominator = {.limb = {1}, .count = 1};
    ta_natural *scaled = power < 0 ? &denominator : n;
    uint32_t fives = (uint32_t)(power < 0 ? -power : power);
    while (fives >= 13) { ta_natural_scale(scaled, 1220703125, 0); fives -= 13; }
    while (fives-- != 0) ta_natural_scale(scaled, 5, 0);
    int32_t difference = (int32_t)ta_natural_width(n) - (int32_t)ta_natural_width(&denominator);
    if (difference < 0) ta_natural_shift(n, (uint32_t)-difference);
    else ta_natural_shift(&denominator, (uint32_t)difference);
    int32_t exponent = difference + power;
    if (ta_natural_compare(n, &denominator) < 0) { ta_natural_shift(n, 1); --exponent; }
    if (exponent > 1023) return ta_binary64_infinity();
    if (exponent < -1075) return 0;
    uint64_t mantissa = 0;
    int32_t bits = exponent < -1022 ? exponent + 1075 : 53;
    for (int32_t i = 0; i < bits; ++i) {
        mantissa <<= 1;
        if (ta_natural_compare(n, &denominator) >= 0) {
            ta_natural_subtract(n, &denominator);
            ++mantissa;
        }
        ta_natural_shift(n, 1);
    }
    int cmp = ta_natural_compare(n, &denominator);
    if (cmp > 0 || (cmp == 0 && (decimal->sticky || (mantissa & 1) != 0))) ++mantissa;
    uint64_t bias = exponent < -1022 ? 0 : (uint64_t)(exponent + 1022) << 52;
    return (ta_binary64){.bits = bias + mantissa}.number;
}

static bool ta_decimal_digits(ta_number_reader *r, ta_decimal *decimal, bool fraction)
{
    while (r->cursor < r->end) {
        uint32_t ch = ta_next_unit(r);
        if (ch < '0' || ch > '9') break;
        ++r->cursor;
        uint32_t digit = ch - '0';
        if (digit != 0 || decimal->digits != 0) {
            if (!fraction) ++decimal->order;
            if (decimal->digits < TA_DECIMAL_DIGITS) {
                ta_natural_scale(&decimal->coefficient, 10, digit);
                ++decimal->digits;
            } else if (digit != 0) decimal->sticky = true;
        } else if (fraction) --decimal->order;
        if (r->syntax == TA_NUMBER_SOURCE && ta_next_unit(r) == '_') {
            ++r->cursor;
            if (ta_digit_value(ta_next_unit(r)) >= 10) return false;
        }
    }
    return true;
}

static bool ta_decimal_exponent(ta_number_reader *r, ta_decimal *decimal)
{
    ++r->cursor;
    uint32_t ch = ta_next_unit(r);
    bool negative = ch == '-';
    if (negative || ch == '+') ++r->cursor;
    if (ta_digit_value(ta_next_unit(r)) >= 10) return false;
    int64_t exponent = 0;
    while (r->cursor < r->end) {
        uint32_t digit = ta_digit_value(ta_next_unit(r));
        if (digit >= 10) break;
        ++r->cursor;
        /* The exponent bound exceeds every possible source or image size. */
        if (exponent < INT64_C(1000000000000)) exponent = exponent * 10 + digit;
        if (r->syntax == TA_NUMBER_SOURCE && ta_next_unit(r) == '_') {
            ++r->cursor;
            if (ta_digit_value(ta_next_unit(r)) >= 10) return false;
        }
    }
    decimal->order += negative ? -exponent : exponent;
    return true;
}

bool ta_parse_number(ta_bytes text, ta_number_syntax syntax, double *out)
{
    ta_number_reader r = {.bytes = text, .end = syntax == TA_NUMBER_SOURCE ? text.length : text.length / 2,
                          .syntax = syntax};
    bool prefix = syntax == TA_NUMBER_DECIMAL_PREFIX;
    if (syntax != TA_NUMBER_SOURCE) {
        while (r.cursor < r.end && ta_js_space(ta_unit_at(&r, r.cursor))) ++r.cursor;
        while (r.end > r.cursor && ta_js_space(ta_unit_at(&r, r.end - 1))) --r.end;
        if (r.end == r.cursor) { *out = 0; return !prefix; }
    }
    uint32_t first = ta_next_unit(&r);
    if (!prefix && first == '0' && r.end - r.cursor > 1) {
        uint32_t marker = ta_unit_at(&r, r.cursor + 1);
        uint32_t radix = marker == 'x' || marker == 'X' ? 16u :
                         marker == 'b' || marker == 'B' ? 2u :
                         marker == 'o' || marker == 'O' ? 8u : 0u;
        if (radix != 0) {
            r.cursor += 2;
            return ta_radix_number(r, radix, out);
        }
        if (syntax == TA_NUMBER_SOURCE && (ta_digit_value(marker) < 10 || marker == '_')) return false;
    }
    bool negative = false;
    if (syntax != TA_NUMBER_SOURCE) {
        negative = first == '-';
        if (negative || first == '+') ++r.cursor;
        if (r.end - r.cursor >= 8 && (prefix || r.end - r.cursor == 8) && ta_next_unit(&r) == 'I') {
            const char infinity[] = "Infinity";
            for (size_t i = 0; i < 8; ++i)
                if (ta_unit_at(&r, r.cursor + i) != (uint32_t)infinity[i]) return false;
            *out = negative ? -ta_binary64_infinity() : ta_binary64_infinity();
            return true;
        }
    }
    ta_decimal decimal = {.order = -1};
    size_t start = r.cursor;
    if (!ta_decimal_digits(&r, &decimal, false)) return false;
    bool integer = r.cursor > start;
    if (ta_next_unit(&r) == '.') {
        start = ++r.cursor;
        if (!ta_decimal_digits(&r, &decimal, true)) return false;
        if (!integer && r.cursor == start) return false;
    } else if (!integer) return false;
    if (ta_next_unit(&r) == 'e' || ta_next_unit(&r) == 'E')
        if (!ta_decimal_exponent(&r, &decimal) && !prefix) return false;
    if (!prefix && r.cursor != r.end) return false;
    double result = ta_decimal_binary(&decimal);
    *out = negative ? -result : result;
    return true;
}

/* Reduce significands directly. Computing x - trunc(x/y)*y would lose
 * low bits and can overflow even when the answer is a tiny subnormal. */
double ta_number_remainder(double dividend, double divisor)
{
    const uint64_t sign = UINT64_C(1) << 63;
    const uint64_t implicit = UINT64_C(1) << 52;
    const uint64_t infinity = UINT64_C(0x7ff0000000000000);
    uint64_t raw = (ta_binary64){.number = dividend}.bits;
    uint64_t a = raw & ~sign;
    uint64_t b = (ta_binary64){.number = divisor}.bits & ~sign;
    if (a >= infinity || b > infinity || b == 0) return ta_binary64_nan();
    if (a < b) return dividend;
    if ((raw & sign) == 0 && divisor > 0.0 && dividend < 4503599627370496.0 && divisor < 4503599627370496.0) {
        uint64_t ia = (uint64_t)dividend, ib = (uint64_t)divisor;
        if ((double)ia == dividend && (double)ib == divisor) return (double)(ia % ib);
    }
    int ea = (int)(a >> 52);
    int eb = (int)(b >> 52);
    a = ea ? (a & (implicit - 1)) | implicit : a;
    b = eb ? (b & (implicit - 1)) | implicit : b;
    if (ea == 0) ea = 1;
    if (eb == 0) eb = 1;
    a %= b;
    while (a && ea > eb) {
        unsigned shift = ea - eb < 11 ? (unsigned)(ea - eb) : 11;
        a = (a << shift) % b;
        ea -= (int)shift;
    }
    if (a) {
        while (a < implicit && eb > 1) { a <<= 1; --eb; }
        if (a >= implicit) a = ((uint64_t)eb << 52) | (a - implicit);
    }
    return (ta_binary64){.bits = (raw & sign) | a}.number;
}
