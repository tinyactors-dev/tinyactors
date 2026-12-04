#include "bigint.h"

static ta_bigint *ta_bigint_allocate(ta_arena *arena, uint32_t capacity)
{
    size_t bytes = sizeof(ta_bigint) + (size_t)capacity * sizeof(uint32_t);
    ta_bigint *value = ta_allocate(arena, bytes, _Alignof(ta_bigint));
    if (value != NULL) ta_zero(value, bytes);
    return value;
}

static void ta_bigint_trim(ta_bigint *value)
{
    while (value->count != 0 && value->limbs[value->count - 1] == 0) --value->count;
    if (value->count == 0) value->negative = false;
}

static uint32_t ta_digit(uint8_t letter)
{
    if (letter >= '0' && letter <= '9') return (uint32_t)(letter - '0');
    if (letter >= 'a' && letter <= 'f') return (uint32_t)(letter - 'a') + 10;
    if (letter >= 'A' && letter <= 'F') return (uint32_t)(letter - 'A') + 10;
    return UINT32_MAX;
}

static bool ta_bigint_append_digit(ta_bigint *value, uint32_t radix, uint32_t digit)
{
    uint64_t carry = digit;
    for (uint32_t index = 0; index < value->count; ++index) {
        uint64_t wide = (uint64_t)value->limbs[index] * radix + carry;
        value->limbs[index] = (uint32_t)wide;
        carry = wide >> 32;
    }
    if (carry != 0) {
        if (value->count == TA_BIGINT_LIMBS) return false;
        value->limbs[value->count++] = (uint32_t)carry;
    }
    return true;
}

ta_bigint *ta_bigint_literal(ta_arena *arena, ta_bytes literal)
{
    if (literal.length < 2 || literal.data[literal.length - 1] != 'n') return NULL;
    uint32_t radix = 10;
    size_t start = 0;
    size_t end = literal.length - 1;
    if (literal.data[0] == '0' && end > 1) {
        switch (literal.data[1]) {
            case 'x': case 'X': radix = 16; break;
            case 'o': case 'O': radix = 8; break;
            case 'b': case 'B': radix = 2; break;
            default: return NULL;
        }
        start = 2;
    }
    if (start == end) return NULL;
    ta_bigint *value = ta_bigint_allocate(arena, TA_BIGINT_LIMBS);
    if (value == NULL) return NULL;
    bool previous_digit = false;
    for (size_t index = start; index < end; ++index) {
        uint8_t letter = literal.data[index];
        if (letter == '_') {
            if (!previous_digit) return NULL;
            previous_digit = false;
            continue;
        }
        uint32_t digit = ta_digit(letter);
        if (digit >= radix || !ta_bigint_append_digit(value, radix, digit)) return NULL;
        previous_digit = true;
    }
    return previous_digit ? value : NULL;
}

ta_bigint *ta_bigint_decode(ta_arena *arena, ta_bytes bytes, ta_bigint_encoding encoding)
{
    if (bytes.length > TA_BIGINT_BYTES) return NULL;
    uint32_t count = (uint32_t)((bytes.length + 3) / 4);
    ta_bigint *value = ta_bigint_allocate(arena, count + (encoding == TA_BIGINT_CBOR_NEGATIVE ? 1u : 0u));
    if (value == NULL) return NULL;
    value->count = count;
    for (size_t index = 0; index < bytes.length; ++index) {
        value->limbs[index / 4] |= (uint32_t)bytes.data[bytes.length - 1 - index] << ((index % 4) * 8);
    }
    ta_bigint_trim(value);
    if (encoding == TA_BIGINT_CBOR_NEGATIVE) {
        if (!ta_bigint_append_digit(value, 1, 1)) return NULL;
        value->negative = true;
    }
    return value;
}

bool ta_bigint_encode(const ta_bigint *value, ta_buffer *output, ta_bigint_encoding encoding)
{
    output->length = 0;
    if (encoding == TA_BIGINT_CBOR_NEGATIVE && !value->negative) return false;
    uint32_t first_nonzero = 0;
    if (encoding == TA_BIGINT_CBOR_NEGATIVE) {
        while (value->limbs[first_nonzero] == 0) ++first_nonzero;
    }
    ta_writer writer = {output, false};
    for (uint32_t index = value->count; index != 0;) {
        --index;
        uint32_t limb = value->limbs[index];
        if (encoding == TA_BIGINT_CBOR_NEGATIVE) {
            if (index < first_nonzero) limb = UINT32_MAX;
            if (index == first_nonzero) --limb;
        }
        for (uint32_t shift = 32; shift != 0;) {
            shift -= 8;
            uint8_t byte = (uint8_t)(limb >> shift);
            if (byte != 0 || output->length != 0) ta_write_byte(&writer, byte);
        }
    }
    if (writer.failed) output->length = 0;
    return !writer.failed;
}

static int32_t ta_bigint_compare_magnitude(const ta_bigint *left, const ta_bigint *right)
{
    if (left->count != right->count) return left->count > right->count ? 1 : -1;
    for (uint32_t index = left->count; index != 0;) {
        --index;
        if (left->limbs[index] != right->limbs[index])
            return left->limbs[index] > right->limbs[index] ? 1 : -1;
    }
    return 0;
}

int32_t ta_bigint_compare(const ta_bigint *left, const ta_bigint *right)
{
    if (left->negative != right->negative) return left->negative ? -1 : 1;
    int32_t magnitude = ta_bigint_compare_magnitude(left, right);
    return left->negative ? -magnitude : magnitude;
}

static void ta_bigint_product(ta_bigint *result, const ta_bigint *left, const ta_bigint *right)
{
    for (uint32_t a = 0; a < left->count; ++a) {
        uint64_t carry = 0;
        for (uint32_t b = 0; b < right->count; ++b) {
            uint64_t wide = (uint64_t)left->limbs[a] * right->limbs[b] + result->limbs[a + b] + carry;
            result->limbs[a + b] = (uint32_t)wide;
            carry = wide >> 32;
        }
        result->limbs[a + right->count] = (uint32_t)carry;
    }
}

static void ta_bigint_combine(ta_bigint *result, ta_bigint_operation operation)
{
    const ta_bigint *left = operation.left;
    const ta_bigint *right = operation.right;
    bool right_negative = right->negative != (operation.operator == TA_BIGINT_SUBTRACT);
    bool subtract = left->negative != right_negative;
    result->negative = left->negative;
    if (subtract && ta_bigint_compare_magnitude(left, right) < 0) {
        left = operation.right;
        right = operation.left;
        result->negative = right_negative;
    }
    uint64_t carry = 0;
    for (uint32_t index = 0; index < result->count; ++index) {
        uint64_t a = index < left->count ? left->limbs[index] : 0;
        uint64_t b = index < right->count ? right->limbs[index] : 0;
        uint64_t wide = subtract ? a - b - carry : a + b + carry;
        result->limbs[index] = (uint32_t)wide;
        carry = subtract ? wide >> 63 : wide >> 32;
    }
}

ta_bigint *ta_bigint_calculate(ta_arena *arena, ta_bigint_operation operation)
{
    const ta_bigint *left = operation.left;
    const ta_bigint *right = operation.right;
    bool multiply = operation.operator == TA_BIGINT_MULTIPLY;
    if (multiply && (left->count == 0 || right->count == 0))
        return ta_bigint_allocate(arena, 0);
    uint32_t count = multiply ? left->count + right->count :
        (left->count > right->count ? left->count : right->count) + 1;
    if (count > TA_BIGINT_LIMBS + 1) return NULL;
    ta_bigint *result = ta_bigint_allocate(arena, count);
    if (result == NULL) return NULL;
    result->count = count;
    if (multiply) {
        result->negative = left->negative != right->negative;
        ta_bigint_product(result, left, right);
    } else {
        ta_bigint_combine(result, operation);
    }
    ta_bigint_trim(result);
    return result->count <= TA_BIGINT_LIMBS ? result : NULL;
}

ta_bigint *ta_bigint_negate(ta_arena *arena, const ta_bigint *value)
{
    ta_bigint *result = ta_bigint_allocate(arena, value->count);
    if (result == NULL) return NULL;
    result->count = value->count;
    result->negative = value->count != 0 && !value->negative;
    ta_copy(result->limbs, value->limbs, (size_t)value->count * sizeof(uint32_t));
    return result;
}

bool ta_bigint_decimal(ta_bigint *value, ta_buffer *output)
{
    output->length = 0;
    ta_writer writer = {output, false};
    bool negative = value->negative;
    do {
        uint64_t remainder = 0;
        for (uint32_t index = value->count; index != 0;) {
            --index;
            uint64_t wide = (remainder << 32) | value->limbs[index];
            value->limbs[index] = (uint32_t)(wide / 10);
            remainder = wide % 10;
        }
        ta_bigint_trim(value);
        ta_write_byte(&writer, (uint8_t)('0' + remainder));
    } while (value->count != 0 && !writer.failed);
    if (negative) ta_write_byte(&writer, '-');
    if (writer.failed) {
        output->length = 0;
        return false;
    }
    for (size_t left = 0, right = output->length - 1; left < right; ++left, --right) {
        uint8_t saved = output->data[left];
        output->data[left] = output->data[right];
        output->data[right] = saved;
    }
    return true;
}

ta_tinyscript_status ta_bigint_from_number(ta_arena *arena, double number, ta_bigint **out)
{
    uint64_t bits = (ta_binary64){.number = number}.bits;
    int32_t exponent = (int32_t)((bits >> 52) & 2047) - 1023;
    if (number == 0) {
        *out = ta_bigint_allocate(arena, 0);
        return *out == NULL ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
    }
    if (exponent < 0 || exponent == 1024) return TA_TINYSCRIPT_TRAP;
    uint64_t significand = (bits & UINT64_C(0xfffffffffffff)) | (UINT64_C(1) << 52);
    uint32_t shift = 0;
    if (exponent < 52) {
        uint32_t fraction = 52u - (uint32_t)exponent;
        if ((significand & ((UINT64_C(1) << fraction) - 1)) != 0) return TA_TINYSCRIPT_TRAP;
        significand >>= fraction;
    } else shift = (uint32_t)exponent - 52;
    uint32_t count = (uint32_t)exponent / 32 + 1;
    ta_bigint *value = ta_bigint_allocate(arena, count);
    if (value == NULL) return TA_TINYSCRIPT_LIMIT;
    value->negative = (bits >> 63) != 0;
    value->count = count;
    for (uint32_t word = shift / 32; significand != 0; ++word) {
        uint64_t shifted = (uint64_t)(uint32_t)significand << (shift % 32);
        value->limbs[word] |= (uint32_t)shifted;
        if ((shifted >> 32) != 0) value->limbs[word + 1] = (uint32_t)(shifted >> 32);
        significand >>= 32;
    }
    *out = value;
    return TA_TINYSCRIPT_OK;
}

static uint32_t ta_bigint_word_at_bit(const ta_bigint *value, uint32_t bit)
{
    uint32_t word = bit / 32;
    if (word >= value->count) return 0;
    uint64_t pair = value->limbs[word];
    if (word + 1 < value->count) pair |= (uint64_t)value->limbs[word + 1] << 32;
    return (uint32_t)(pair >> (bit % 32));
}

typedef struct {
    uint32_t width;
    uint64_t significand;
    bool guard;
    bool sticky;
    bool negative;
} ta_rounded_integer;

/* Keep the leading 53 bits, the first discarded bit, and whether any later
 * bit was set. This rounds once, even at the boundary with infinity. */
static double ta_round_integer(ta_rounded_integer input)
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

bool ta_radix_number(ta_bytes digits, uint32_t radix, double *out)
{
    uint32_t shift = radix == 16 ? 4u : radix == 8 ? 3u : 1u;
    uint64_t leading = 0;
    uint32_t width = 0;
    bool previous = false, guard = false, sticky = false;
    for (size_t i = 0; i < digits.length; ++i) {
        if (digits.data[i] == '_') {
            if (!previous) return false;
            previous = false;
            continue;
        }
        uint32_t digit = ta_digit(digits.data[i]);
        if (digit >= radix) return false;
        previous = true;
        if (width > 1024) continue;
        for (uint32_t j = shift; j != 0;) {
            uint32_t bit = (digit >> --j) & 1;
            if (width == 0 && bit == 0) continue;
            if (++width <= 53) leading = (leading << 1) | bit;
            else if (width == 54) guard = bit != 0;
            else sticky = sticky || bit != 0;
        }
    }
    *out = ta_round_integer((ta_rounded_integer){width, leading, guard, sticky, false});
    return previous;
}

double ta_bigint_to_number(const ta_bigint *value)
{
    if (value->count == 0) return 0;
    uint32_t width = (value->count - 1) * 32;
    for (uint32_t high = value->limbs[value->count - 1]; high != 0; high >>= 1) ++width;
    if (width <= 53) {
        uint64_t n = value->limbs[0];
        if (value->count > 1) n |= (uint64_t)value->limbs[1] << 32;
        return value->negative ? -(double)n : (double)n;
    }
    if (width > 1024) return value->negative ? -ta_binary64_infinity() : ta_binary64_infinity();
    uint32_t discard = width - 53;
    uint64_t significand = ta_bigint_word_at_bit(value, discard) |
        ((uint64_t)ta_bigint_word_at_bit(value, discard + 32) << 32);
    uint32_t guard = discard - 1;
    bool round = ((value->limbs[guard / 32] >> (guard % 32)) & 1u) != 0;
    uint32_t sticky = value->limbs[guard / 32] & ((UINT32_C(1) << (guard % 32)) - 1);
    for (uint32_t i = 0; round && i < guard / 32 && sticky == 0; ++i) sticky = value->limbs[i];
    return ta_round_integer((ta_rounded_integer){width, significand, round, sticky != 0, value->negative});
}

static uint32_t ta_utf16_unit(ta_bytes text, size_t index)
{
    return text.data[index * 2] | ((uint32_t)text.data[index * 2 + 1] << 8);
}

static bool ta_js_space(uint32_t unit)
{
    return (unit >= 9 && unit <= 13) || unit == 32 || unit == 0xa0 || unit == 0x1680 ||
        (unit >= 0x2000 && unit <= 0x200a) || unit == 0x2028 || unit == 0x2029 ||
        unit == 0x202f || unit == 0x205f || unit == 0x3000 || unit == 0xfeff;
}

ta_tinyscript_status ta_bigint_from_string(ta_arena *arena, ta_bytes utf16, ta_bigint **out)
{
    size_t start = 0, end = utf16.length / 2;
    while (start < end && ta_js_space(ta_utf16_unit(utf16, start))) ++start;
    while (end > start && ta_js_space(ta_utf16_unit(utf16, end - 1))) --end;
    uint32_t radix = 10;
    bool negative = false;
    if (start < end) {
        uint32_t first = ta_utf16_unit(utf16, start);
        if (first == '+' || first == '-') {
            negative = first == '-';
            ++start;
        } else if (first == '0' && end - start >= 2) {
            uint32_t prefix = ta_utf16_unit(utf16, start + 1);
            if (prefix == 'x' || prefix == 'X') radix = 16;
            else if (prefix == 'b' || prefix == 'B') radix = 2;
            else if (prefix == 'o' || prefix == 'O') radix = 8;
            if (radix != 10) start += 2;
        }
        if (start == end) return TA_TINYSCRIPT_TRAP;
    }
    while (start < end && ta_utf16_unit(utf16, start) == '0') ++start;
    size_t digits = end - start;
    uint32_t capacity = digits > TA_BIGINT_LIMBS * 8 ? TA_BIGINT_LIMBS : ((uint32_t)digits + 7) / 8;
    ta_bigint *value = ta_bigint_allocate(arena, capacity);
    if (value == NULL) return TA_TINYSCRIPT_LIMIT;
    for (size_t i = start; i < end; ++i) {
        uint32_t unit = ta_utf16_unit(utf16, i);
        uint32_t digit = unit < 128 ? ta_digit((uint8_t)unit) : UINT32_MAX;
        if (digit >= radix) return TA_TINYSCRIPT_TRAP;
        if (!ta_bigint_append_digit(value, radix, digit)) return TA_TINYSCRIPT_LIMIT;
    }
    value->negative = negative && value->count != 0;
    arena->used -= (capacity - value->count) * sizeof(uint32_t);
    *out = value;
    return TA_TINYSCRIPT_OK;
}
