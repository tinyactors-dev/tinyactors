#include "scalar.h"
#include "instructions.inc"

#include <float.h>

_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128,
               "WASM f32 requires IEEE binary32");

typedef union { float number; uint32_t bits; } ta_binary32;

double ta_promote_f32(uint32_t bits)
{
    return (double)(ta_binary32){.bits = bits}.number;
}

uint32_t ta_demote_f64(double value)
{
    /* Handle the binary32 overflow midpoint explicitly, before the C cast. */
    ta_binary64 input = {.number = value};
    uint32_t sign = (uint32_t)(input.bits >> 32) & UINT32_C(0x80000000);
    if (value != value) return sign | UINT32_C(0x7fc00000);
    double magnitude = value < 0 ? -value : value;
    if (magnitude >= 0x1.ffffffp127) return sign | UINT32_C(0x7f800000);
    if (magnitude > 0x1.fffffep127) return sign | UINT32_C(0x7f7fffff);
    return (ta_binary32){.number = (float)value}.bits;
}

/* Normal binary16 values retain ten fraction bits. In the subnormal range,
 * every representable value is a multiple of 2^-24. Round directly from
 * binary64 so values immediately beside a half-way point keep their side. */
double ta_round_f16(double value)
{
    ta_binary64 magnitude = {.number = value};
    uint64_t sign = magnitude.bits & (UINT64_C(1) << 63);
    magnitude.bits &= ~sign;
    if (magnitude.number != magnitude.number) return value;
    if (magnitude.number >= 65520) magnitude.bits = UINT64_C(0x7ff0000000000000);
    else if (magnitude.number < 0x1p-14)
        magnitude.number = ta_round_integral(TA_OP_F64_NEAREST, magnitude.number * 0x1p24) * 0x1p-24;
    else {
        const uint64_t halfway = UINT64_C(1) << 41;
        uint64_t fraction = magnitude.bits & (2 * halfway - 1);
        uint64_t retained = magnitude.bits >> 42;
        if (fraction > halfway || (fraction == halfway && (retained & 1))) ++retained;
        magnitude.bits = retained << 42;
    }
    magnitude.bits |= sign;
    return magnitude.number;
}

uint32_t ta_integer_f32(uint64_t magnitude, bool negative)
{
    /* Convert directly: an intermediate binary64 can double-round i64. */
    uint32_t rounded = (ta_binary32){.number = (float)magnitude}.bits;
    return negative ? rounded | UINT32_C(0x80000000) : rounded;
}

/* Binary64 has 52 stored fraction bits. Clear only the fractional part,
 * retaining the sign of zero and avoiding an out-of-range integer cast. */
double ta_round_integral(uint8_t opcode, double number)
{
    ta_binary64 value = {.number = number};
    uint32_t exponent = (uint32_t)((value.bits >> 52) & 2047);
    if (exponent >= 1023 + 52 || number == 0) return number;
    uint64_t mask = exponent < 1023 ? UINT64_MAX >> 1 :
        (UINT64_C(1) << (1023 + 52 - exponent)) - 1;
    if ((value.bits & mask) == 0) return number;
    value.bits &= ~mask;
    if (opcode == TA_OP_F64_NEAREST) {
        double fraction = number - value.number;
        double distance = fraction < 0 ? -fraction : fraction;
        if (distance > 0.5 || (distance == 0.5 && (int64_t)value.number % 2 != 0))
            return value.number + (fraction < 0 ? -1 : 1);
    }
    if (opcode == TA_OP_F64_FLOOR && number < 0) return value.number - 1;
    if (opcode == TA_OP_F64_CEIL && number > 0) return value.number + 1;
    return value.number;
}

/* Take the integer square root of the significand followed by 52 zero
 * bits. Bring down two bits at a time: the trial difference between
 * neighboring squares is 4 * root + 1. The final remainder determines the
 * one binary64 rounding decision, including for subnormal inputs. */
double ta_square_root(double number)
{
    ta_binary64 value = {.number = number};
    if (number == 0) return number;
    if (!(number > 0)) return ta_binary64_nan();
    int exponent = (int)(value.bits >> 52) - 1023;
    if (exponent == 1024) return number;
    const uint64_t hidden = UINT64_C(1) << 52;
    uint64_t significand = value.bits & (hidden - 1);
    if (exponent == -1023) {
        ++exponent;
        while (significand < hidden) { significand <<= 1; --exponent; }
    } else significand |= hidden;
    if (exponent % 2 != 0) { significand <<= 1; --exponent; }
    uint64_t root = 0, remainder = 0;
    for (int pair = 52; pair >= 0; --pair) {
        remainder <<= 2;
        if (pair >= 26) remainder |= (significand >> (2 * (pair - 26))) & 3u;
        uint64_t trial = (root << 2) | 1u;
        root <<= 1;
        if (remainder >= trial) { remainder -= trial; ++root; }
    }
    if (remainder > root) ++root;
    value.bits = ((uint64_t)(exponent / 2 + 1023) << 52) + (root - hidden);
    return value.number;
}

uint32_t ta_f32_unary(uint8_t opcode, uint32_t bits)
{
    if (opcode == TA_OP_F32_ABS) return bits & UINT32_C(0x7fffffff);
    if (opcode == TA_OP_F32_NEG) return bits ^ UINT32_C(0x80000000);
    double value = ta_promote_f32(bits);
    if (opcode == TA_OP_F32_SQRT) return ta_demote_f64(ta_square_root(value));
    uint8_t round = (uint8_t)(TA_OP_F64_CEIL + opcode - TA_OP_F32_CEIL);
    return ta_demote_f64(ta_round_integral(round, value));
}

uint32_t ta_f32_binary(uint8_t opcode, uint32_t left, uint32_t right)
{
    float a = (ta_binary32){.bits = left}.number, b = (ta_binary32){.bits = right}.number;
    switch (opcode) {
        case TA_OP_F32_ADD: return (ta_binary32){.number = a + b}.bits;
        case TA_OP_F32_SUB: return (ta_binary32){.number = a - b}.bits;
        case TA_OP_F32_MUL: return (ta_binary32){.number = a * b}.bits;
        case TA_OP_F32_DIV: return (ta_binary32){.number = a / b}.bits;
        case TA_OP_F32_COPYSIGN: return (left & UINT32_C(0x7fffffff)) | (right & UINT32_C(0x80000000));
        default:
            if (a != a || b != b) return UINT32_C(0x7fc00000);
            if (a == b) return opcode == TA_OP_F32_MIN ? left | right : left & right;
            return (opcode == TA_OP_F32_MIN ? a < b : a > b) ? left : right;
    }
}
