#ifndef TA_TINYSCRIPT_NUMBER_H
#define TA_TINYSCRIPT_NUMBER_H

#include "internal.h"

double ta_number_power(double base, double exponent);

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
size_t ta_format_number(double value, ta_number_format format, int precision, uint8_t out[TA_FORMAT_BYTES]);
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
