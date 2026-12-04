#ifndef TA_TINYSCRIPT_SCALAR_H
#define TA_TINYSCRIPT_SCALAR_H

#include "internal.h"

/* IEEE binary32 lanes retain their raw bits across stack and memory moves. */
double ta_round_f16(double value);
double ta_promote_f32(uint32_t bits);
uint32_t ta_demote_f64(double value);
uint32_t ta_integer_f32(uint64_t magnitude, bool negative);
uint32_t ta_f32_unary(uint8_t opcode, uint32_t bits);
uint32_t ta_f32_binary(uint8_t opcode, uint32_t left, uint32_t right);
double ta_round_integral(uint8_t opcode, double number);
double ta_square_root(double number);

#endif
