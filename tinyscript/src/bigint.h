#ifndef TA_TINYSCRIPT_BIGINT_H
#define TA_TINYSCRIPT_BIGINT_H

#include "internal.h"

enum { TA_BIGINT_LIMBS = 256, TA_BIGINT_BYTES = TA_BIGINT_LIMBS * 4 };

typedef struct {
    uint32_t count;
    bool negative;
    uint32_t limbs[];
} ta_bigint;

typedef enum { TA_BIGINT_ADD, TA_BIGINT_SUBTRACT, TA_BIGINT_MULTIPLY, TA_BIGINT_DIVIDE, TA_BIGINT_REMAINDER } ta_bigint_operator;

typedef struct {
    const ta_bigint *left;
    const ta_bigint *right;
    ta_bigint_operator operator;
} ta_bigint_operation;

typedef enum { TA_BIGINT_MAGNITUDE, TA_BIGINT_CBOR_NEGATIVE } ta_bigint_encoding;

ta_tinyscript_status ta_bigint_from_number(ta_arena *arena, double number, ta_bigint **out);
ta_tinyscript_status ta_bigint_from_string(ta_arena *arena, ta_bytes utf16, ta_bigint **out);
double ta_bigint_to_number(const ta_bigint *value);
ta_bigint *ta_bigint_literal(ta_arena *arena, ta_bytes literal);
ta_bigint *ta_bigint_decode(ta_arena *arena, ta_bytes bytes, ta_bigint_encoding encoding);
bool ta_bigint_encode(const ta_bigint *value, ta_buffer *output, ta_bigint_encoding encoding);
ta_bigint *ta_bigint_calculate(ta_arena *arena, ta_bigint_operation operation);
const ta_bigint *ta_bigint_power(ta_arena *arena, const ta_bigint *base, const ta_bigint *exponent);
const ta_bigint *ta_bigint_narrow(ta_arena *arena, const ta_bigint *value, uint64_t bits, bool signed_result);
const ta_bigint *ta_bigint_bits(ta_arena *arena, const ta_bigint *left, const ta_bigint *right, uint8_t opcode);
ta_bigint *ta_bigint_negate(ta_arena *arena, const ta_bigint *value);
int32_t ta_bigint_compare(const ta_bigint *left, const ta_bigint *right);
bool ta_bigint_format(const ta_bigint *value, unsigned radix, ta_buffer *output, bool utf16);

#endif
