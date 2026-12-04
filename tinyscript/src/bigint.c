#include "bigint.h"
#include "number.h"
#include "instructions.inc"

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

/* Reduce modulo 2^bits; a set sign bit selects the negative representative
 * for asIntN. Compute only the requested low words, with no power-of-two
 * temporary. A very wide index usually returns the immutable input. */
const ta_bigint *ta_bigint_narrow(ta_arena *arena, const ta_bigint *value, uint64_t bits, bool signed_result)
{
    if (!value->count || (bits > (uint64_t)value->count * 32 && (signed_result || !value->negative)))
        return value;
    if (bits > TA_BIGINT_LIMBS * 32) return NULL;
    uint32_t count = ((uint32_t)bits + 31) / 32;
    ta_bigint *result = ta_bigint_allocate(arena, count);
    if (!result || !count) return result;
    result->count = count;
    unsigned high = (unsigned)((bits - 1) % 32);
    uint32_t mask = UINT32_MAX >> (31 - high);
    uint64_t carry = value->negative ? 1u : 0u;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t word = i < value->count ? value->limbs[i] : 0;
        uint64_t transformed = value->negative ? (uint64_t)~word + carry : word;
        result->limbs[i] = (uint32_t)transformed;
        carry = transformed >> 32;
    }
    result->limbs[count - 1] &= mask;
    if (signed_result && ((result->limbs[count - 1] >> high) & 1u)) {
        result->negative = true;
        carry = 1;
        for (uint32_t i = 0; i < count; ++i) {
            uint64_t magnitude = (uint64_t)~result->limbs[i] + carry;
            result->limbs[i] = (uint32_t)magnitude;
            carry = magnitude >> 32;
        }
        result->limbs[count - 1] &= mask;
    }
    ta_bigint_trim(result);
    return result;
}

/* The heap stores sign and magnitude. Bitwise operations consume and produce
 * infinite two's-complement words, converting at the boundary as they go. */
static uint32_t ta_complement_word(uint32_t word, bool negative, uint32_t *carry)
{
    if (!negative) return word;
    uint64_t converted = (uint64_t)~word + *carry;
    *carry = (uint32_t)(converted >> 32);
    return (uint32_t)converted;
}

static const ta_bigint *ta_bigint_shift(ta_arena *arena, const ta_bigint *value, const ta_bigint *amount, bool left)
{
    if (!value->count || !amount->count) return value;
    if (amount->negative) left = !left;
    uint32_t bits = amount->count == 1 ? amount->limbs[0] : UINT32_MAX;
    uint32_t words = bits / 32, part = bits % 32;
    if (left && words > TA_BIGINT_LIMBS - value->count) return NULL;
    if (!left && words >= value->count) {
        ta_bigint *end = ta_bigint_allocate(arena, value->negative ? 1 : 0);
        if (end && value->negative) { end->negative = true; end->count = 1; end->limbs[0] = 1; }
        return end;
    }
    uint32_t count = left ? value->count + words : value->count - words;
    bool high = left && part && (value->limbs[value->count - 1] >> (32 - part));
    if (high && count == TA_BIGINT_LIMBS) return NULL;
    bool can_round_up = !left && !part && value->negative;
    ta_bigint *result = ta_bigint_allocate(arena, count + (high || can_round_up ? 1 : 0));
    if (!result) return NULL;
    result->negative = value->negative;
    result->count = count;
    if (left) {
        uint32_t carry = 0;
        for (uint32_t i = 0; i < value->count; ++i) {
            uint64_t next = ((uint64_t)value->limbs[i] << part) | carry;
            result->limbs[words + i] = (uint32_t)next;
            carry = (uint32_t)(next >> 32);
        }
        if (carry) result->limbs[result->count++] = carry;
    } else {
        /* Negative right shift rounds toward minus infinity. Account for
         * every discarded bit before forming the magnitude of the result. */
        bool lost = part && (value->limbs[words] << (32 - part)) != 0;
        for (uint32_t i = 0; value->negative && !lost && i < words; ++i) lost = value->limbs[i] != 0;
        uint64_t carry = value->negative && lost;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t word = value->limbs[words + i] >> part;
            if (part && i + 1 < count) word |= value->limbs[words + i + 1] << (32 - part);
            uint64_t rounded = word + carry;
            result->limbs[i] = (uint32_t)rounded;
            carry = rounded >> 32;
        }
        if (carry) result->limbs[result->count++] = 1;
    }
    ta_bigint_trim(result);
    return result;
}

const ta_bigint *ta_bigint_bits(ta_arena *arena, const ta_bigint *left, const ta_bigint *right, uint8_t opcode)
{
    if (opcode == TA_OP_I32_SHL || opcode == TA_OP_I32_SHR_S)
        return ta_bigint_shift(arena, left, right, opcode == TA_OP_I32_SHL);
    uint32_t count = left->count > right->count ? left->count : right->count;
    bool sign = opcode == TA_BITWISE_NOT ? !left->negative : opcode == TA_OP_I32_AND ? left->negative && right->negative :
                opcode == TA_OP_I32_OR ? left->negative || right->negative : left->negative != right->negative;
    ta_bigint *result = ta_bigint_allocate(arena, count + (sign ? 1 : 0));
    if (!result) return NULL;
    uint32_t ca = 1, cb = 1, cr = 1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t a = ta_complement_word(i < left->count ? left->limbs[i] : 0, left->negative, &ca);
        uint32_t b = ta_complement_word(i < right->count ? right->limbs[i] : 0, right->negative, &cb);
        uint32_t out = opcode == TA_BITWISE_NOT ? ~a : opcode == TA_OP_I32_AND ? a & b : opcode == TA_OP_I32_OR ? a | b : a ^ b;
        result->limbs[i] = ta_complement_word(out, sign, &cr);
    }
    result->negative = sign;
    result->count = count;
    if (sign && cr) {
        if (count == TA_BIGINT_LIMBS) return NULL;
        result->limbs[result->count++] = 1;
    }
    ta_bigint_trim(result);
    return result;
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

/* Normalize both magnitudes so the leading divisor word is at least 2^31.
 * The quotient estimate then needs at most two corrections (Knuth D). */
static uint32_t ta_shift_words(uint32_t *out, const ta_bigint *value, unsigned shift)
{
    uint64_t carry = 0;
    for (uint32_t i = 0; i < value->count; ++i) {
        uint64_t word = ((uint64_t)value->limbs[i] << shift) | carry;
        out[i] = (uint32_t)word;
        carry = word >> 32;
    }
    return (uint32_t)carry;
}

static uint32_t ta_quotient_digit(uint32_t *window, const uint32_t *divisor, uint32_t n)
{
    uint64_t pair = ((uint64_t)window[n] << 32) | window[n - 1];
    uint32_t leading = divisor[n - 1];
    uint64_t digit = window[n] == leading ? UINT32_MAX : pair / leading;
    uint64_t remaining = pair - digit * leading;
    while (remaining <= UINT32_MAX && digit * divisor[n - 2] > ((remaining << 32) | window[n - 2])) {
        --digit;
        remaining += leading;
    }
    uint64_t carry = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t product = digit * divisor[i] + carry;
        uint32_t low = (uint32_t)product;
        carry = (product >> 32) + (window[i] < low);
        window[i] -= low;
    }
    bool borrowed = window[n] < carry;
    window[n] -= (uint32_t)carry;
    if (borrowed) {
        --digit;
        carry = 0;
        for (uint32_t i = 0; i < n; ++i) {
            uint64_t sum = (uint64_t)window[i] + divisor[i] + carry;
            window[i] = (uint32_t)sum;
            carry = sum >> 32;
        }
        window[n] += (uint32_t)carry;
    }
    return (uint32_t)digit;
}

static ta_bigint *ta_bigint_division(ta_arena *arena, ta_bigint_operation operation)
{
    const ta_bigint *left = operation.left;
    const ta_bigint *right = operation.right;
    bool remainder = operation.operator == TA_BIGINT_REMAINDER;
    uint32_t n = right->count;
    if (n == 0) return NULL;
    bool smaller = ta_bigint_compare_magnitude(left, right) < 0;
    uint32_t digits = smaller ? 0 : left->count - n + 1;
    uint32_t count = remainder ? (smaller ? left->count : n) : digits;
    ta_bigint *result = ta_bigint_allocate(arena, count);
    if (result == NULL) return NULL;
    result->count = count;
    result->negative = remainder ? left->negative : left->negative != right->negative;
    if (smaller) {
        if (remainder) ta_copy(result->limbs, left->limbs, (size_t)count * sizeof(uint32_t));
    } else if (n == 1) {
        uint64_t carry = 0;
        for (uint32_t j = digits; j != 0; --j) {
            uint64_t pair = (carry << 32) | left->limbs[j - 1];
            if (!remainder) result->limbs[j - 1] = (uint32_t)(pair / right->limbs[0]);
            carry = pair % right->limbs[0];
        }
        if (remainder) result->limbs[0] = (uint32_t)carry;
    } else {
        /* Temporary normalized words share an arena cursor. Only the result
         * survives the operation, including when thousands of divisions run. */
        ta_arena scratch = *arena;
        uint32_t *u = ta_allocate(&scratch, (size_t)(left->count + 1) * sizeof *u, _Alignof(uint32_t));
        uint32_t *v = ta_allocate(&scratch, (size_t)n * sizeof *v, _Alignof(uint32_t));
        if (u == NULL || v == NULL) return NULL;
        unsigned shift = 0;
        for (uint32_t head = right->limbs[n - 1]; !(head >> 31); head <<= 1) ++shift;
        u[left->count] = ta_shift_words(u, left, shift);
        ta_shift_words(v, right, shift);
        for (uint32_t j = digits; j != 0; --j) {
            uint32_t digit = ta_quotient_digit(u + j - 1, v, n);
            if (!remainder) result->limbs[j - 1] = digit;
        }
        if (remainder) {
            for (uint32_t i = 0; i < n; ++i) {
                uint64_t pair = ((uint64_t)u[i + 1] << 32) | u[i];
                result->limbs[i] = (uint32_t)(pair >> shift);
            }
        }
    }
    ta_bigint_trim(result);
    return result;
}

ta_bigint *ta_bigint_calculate(ta_arena *arena, ta_bigint_operation operation)
{
    const ta_bigint *left = operation.left;
    const ta_bigint *right = operation.right;
    if (operation.operator == TA_BIGINT_DIVIDE || operation.operator == TA_BIGINT_REMAINDER)
        return ta_bigint_division(arena, operation);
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

/* Exponentiation by squaring. Bound work before multiplying: a magnitude
 * of at least two needs at least exponent + 1 result bits. Keep only the
 * final product in the managed arena. */
const ta_bigint *ta_bigint_power(ta_arena *arena, const ta_bigint *base, const ta_bigint *exponent)
{
    if (!exponent->count || (base->count == 1 && base->limbs[0] == 1)) {
        if (exponent->count && (!base->negative || (exponent->limbs[0] & 1u))) return base;
        ta_bigint *one = ta_bigint_allocate(arena, 1);
        if (one) { one->count = 1; one->limbs[0] = 1; }
        return one;
    }
    if (!base->count) return base;
    if (exponent->count != 1 || exponent->limbs[0] >= TA_BIGINT_LIMBS * 32) return NULL;
    uint32_t power = exponent->limbs[0];
    if (power == 1) return base;
    uint32_t leading = 1;
    while ((leading << 1) <= power) leading <<= 1;
    ta_arena temporary = *arena;
    const ta_bigint *result = base;
    for (uint32_t bit = leading >> 1; bit; bit >>= 1) {
        result = ta_bigint_calculate(&temporary, (ta_bigint_operation){result, result, TA_BIGINT_MULTIPLY});
        if (!result) return NULL;
        if (power & bit) {
            result = ta_bigint_calculate(&temporary, (ta_bigint_operation){result, base, TA_BIGINT_MULTIPLY});
            if (!result) return NULL;
        }
    }
    size_t size = sizeof *result + result->count * sizeof *result->limbs;
    ta_bigint *out = ta_allocate(arena, size, _Alignof(ta_bigint));
    if (out) ta_copy(out, result, size);
    return out;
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

/* Divide by as many radix digits as fit a machine word. Only the local
 * quotient changes; write the immutable value directly to the target
 * ASCII or UTF-16LE buffer, including when appending to a string join. */
bool ta_bigint_format(const ta_bigint *value, unsigned radix, ta_buffer *output, bool utf16)
{
    uint32_t words[TA_BIGINT_LIMBS];
    if (!value || value->count > TA_BIGINT_LIMBS || radix < 2 || radix > 36) return false;
    unsigned count = value->count, width = 1;
    uint32_t divisor = radix;
    while (divisor <= UINT32_MAX / radix) { divisor *= radix; ++width; }
    ta_copy(words, value->limbs, (size_t)count * sizeof *words);
    ta_writer writer = {output, false};
    size_t start = output->length, stride = utf16 ? 2 : 1;
    do {
        uint64_t remainder = 0;
        for (unsigned i = count; i; ) {
            --i;
            uint64_t wide = (remainder << 32) | words[i];
            words[i] = (uint32_t)(wide / divisor);
            remainder = wide % divisor;
        }
        while (count && !words[count - 1]) --count;
        for (unsigned i = 0; i < width; ++i) {
            ta_write_byte(&writer, ta_radix_digit((unsigned)(remainder % radix)));
            if (utf16) ta_write_byte(&writer, 0);
            remainder /= radix;
            if (!count && !remainder) break;
        }
    } while (count && !writer.failed);
    if (value->negative) {
        ta_write_byte(&writer, '-');
        if (utf16) ta_write_byte(&writer, 0);
    }
    if (writer.failed) { output->length = start; return false; }
    for (size_t i = start, j = output->length - stride; i < j; i += stride, j -= stride) {
        uint8_t swap = output->data[i];
        output->data[i] = output->data[j];
        output->data[j] = swap;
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
    ta_arena_trim(arena, &value->limbs[capacity], (capacity - value->count) * sizeof(uint32_t));
    *out = value;
    return TA_TINYSCRIPT_OK;
}
