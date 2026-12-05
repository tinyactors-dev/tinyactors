#ifndef TA_TINYSCRIPT_NUMBER_H
#define TA_TINYSCRIPT_NUMBER_H

#include "internal.h"

double ta_number_power(double base, double exponent);
/* Math's functions of one or two Numbers, from fdlibm (math.c). */
double ta_math_acos(double x);
double ta_math_acosh(double x);
double ta_math_asin(double x);
double ta_math_asinh(double x);
double ta_math_atan(double x);
double ta_math_atan2(double y, double x);
double ta_math_atanh(double x);
double ta_math_cbrt(double x);
double ta_math_cos(double x);
double ta_math_cosh(double x);
double ta_math_exp(double x);
double ta_math_expm1(double x);
double ta_math_log(double x);
double ta_math_log10(double x);
double ta_math_log1p(double x);
double ta_math_log2(double x);
double ta_math_sin(double x);
double ta_math_sinh(double x);
double ta_math_tan(double x);
double ta_math_tanh(double x);
/* Math.hypot: from a zeroed ta_hypot, see every argument; if that settles
 * the result, it is that; otherwise add every argument, and end. */
typedef struct {
    double largest;
    double sum;
    double compensation;
    bool nan;
} ta_hypot;
void ta_hypot_see(ta_hypot *hypot, double x);
bool ta_hypot_settled(const ta_hypot *hypot, double *out);
void ta_hypot_add(ta_hypot *hypot, double x);
double ta_hypot_end(const ta_hypot *hypot);

typedef enum { TA_NUMBER_SOURCE, TA_NUMBER_STRING, TA_NUMBER_DECIMAL_PREFIX } ta_number_syntax;

/* Input is an unsigned ASCII source literal or a complete UTF-16LE string. */
bool ta_parse_number(ta_bytes text, ta_number_syntax syntax, double *out);
/* parseInt after ToString and ToInt32. Accepts UTF-16LE code units. */
double ta_parse_integer(ta_bytes text, uint32_t radix);
/* ECMAScript decimal Number::toString, at most 25 ASCII bytes. */
size_t ta_number_ascii(double value, uint8_t out[32]);
typedef enum { TA_NUMBER_FIXED, TA_NUMBER_PRECISION, TA_NUMBER_EXPONENTIAL } ta_number_format;
enum { TA_FORMAT_BYTES = 128, TA_RADIX_BYTES = 1077 }; /* sign + 0. + 1074 binary fraction places */
static inline uint8_t ta_radix_digit(unsigned digit)
{
    return (uint8_t)(digit < 10 ? '0' + digit : 'a' + digit - 10);
}
size_t ta_number_radix(double value, unsigned radix, uint8_t out[TA_RADIX_BYTES]);
/* precision is in the method's validated range. -1 selects the omitted
 * precision/exponential argument. Fixed always receives 0 through 100. */
typedef struct {
    ta_number_format format;
    int precision;
} ta_number_notation;
size_t ta_format_number(double value, ta_number_notation notation, uint8_t out[TA_FORMAT_BYTES]);
bool ta_js_space(uint32_t unit);

typedef struct {
    uint32_t width;
    uint64_t significand;
    bool guard;
    bool sticky;
    bool negative;
} ta_rounded_integer;

double ta_round_integer(ta_rounded_integer input);

double ta_number_remainder(double dividend, double divisor);

#endif
