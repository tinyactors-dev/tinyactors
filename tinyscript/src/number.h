#ifndef TA_TINYSCRIPT_NUMBER_H
#define TA_TINYSCRIPT_NUMBER_H

#include "internal.h"

typedef enum { TA_NUMBER_SOURCE, TA_NUMBER_STRING, TA_NUMBER_DECIMAL_PREFIX } ta_number_syntax;

/* Input is an unsigned ASCII source literal or a complete UTF-16LE string. */
bool ta_parse_number(ta_bytes text, ta_number_syntax syntax, double *out);
/* parseInt after ToString and ToInt32. Accepts UTF-16LE code units. */
double ta_parse_integer(ta_bytes text, uint32_t radix);
/* ECMAScript decimal Number::toString, at most 25 ASCII bytes. */
size_t ta_number_ascii(double value, uint8_t out[32]);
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
