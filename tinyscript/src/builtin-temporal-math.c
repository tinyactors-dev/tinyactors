/* Temporal's arithmetic (p4-temporal): 128-bit integers for exact times, the proleptic Gregorian
 * calendar of ISO 8601, durations, rounding, and the differences and nudges of the Temporal
 * specification's abstract operations, whose names the comments give. Nothing here touches the
 * heap: a false result is the RangeError the caller throws. */
#include "intl-builtin.h"

/* --- 128-bit integers --------------------------------------------------------------------------- */

typedef struct { uint64_t high, low; } ta_unsigned_wide;

ta_wide ta_wide_of(int64_t value)
{
    return (ta_wide){(uint64_t)value, value < 0 ? -1 : 0};
}

ta_wide ta_wide_add(ta_wide left, ta_wide right)
{
    uint64_t low = left.low + right.low;
    uint64_t high = (uint64_t)left.high + (uint64_t)right.high + (low < left.low);
    return (ta_wide){low, (int64_t)high};
}

ta_wide ta_wide_negate(ta_wide value)
{
    uint64_t low = ~value.low + 1;
    uint64_t high = ~(uint64_t)value.high + (low == 0);
    return (ta_wide){low, (int64_t)high};
}

ta_wide ta_wide_subtract(ta_wide left, ta_wide right)
{
    return ta_wide_add(left, ta_wide_negate(right));
}

int ta_wide_compare(ta_wide left, ta_wide right)
{
    if (left.high != right.high) return left.high < right.high ? -1 : 1;
    if (left.low != right.low) return left.low < right.low ? -1 : 1;
    return 0;
}

int ta_wide_sign(ta_wide value)
{
    if (value.high < 0) return -1;
    return value.high || value.low ? 1 : 0;
}

bool ta_wide_zero(ta_wide value)
{
    return !value.high && !value.low;
}

static ta_unsigned_wide ta_magnitude(ta_wide value)
{
    if (value.high < 0) value = ta_wide_negate(value);
    return (ta_unsigned_wide){(uint64_t)value.high, value.low};
}

static ta_wide ta_signed(ta_unsigned_wide magnitude, bool negative)
{
    ta_wide value = {magnitude.low, (int64_t)magnitude.high};
    return negative ? ta_wide_negate(value) : value;
}

static ta_unsigned_wide ta_multiply_words(uint64_t left, uint64_t right)
{
    uint64_t left_low = left & 0xffffffffu, left_high = left >> 32, right_low = right & 0xffffffffu, right_high = right >> 32;
    uint64_t low_low = left_low * right_low, low_high = left_low * right_high, high_low = left_high * right_low;
    uint64_t middle = (low_low >> 32) + (low_high & 0xffffffffu) + (high_low & 0xffffffffu);
    return (ta_unsigned_wide){left_high * right_high + (low_high >> 32) + (high_low >> 32) + (middle >> 32),
                              (low_low & 0xffffffffu) | (middle << 32)};
}

ta_wide ta_wide_multiply(ta_wide value, int64_t factor)
{
    bool negative = (value.high < 0) != (factor < 0);
    ta_unsigned_wide magnitude = ta_magnitude(value);
    uint64_t times = factor < 0 ? 0 - (uint64_t)factor : (uint64_t)factor;
    ta_unsigned_wide product = ta_multiply_words(magnitude.low, times);
    product.high += magnitude.high * times;
    return ta_signed(product, negative);
}

static int ta_unsigned_compare(ta_unsigned_wide left, ta_unsigned_wide right)
{
    if (left.high != right.high) return left.high < right.high ? -1 : 1;
    if (left.low != right.low) return left.low < right.low ? -1 : 1;
    return 0;
}

ta_wide_division ta_wide_divide(ta_wide dividend, ta_wide divisor)
{
    bool negative = dividend.high < 0, flip = negative != (divisor.high < 0);
    ta_unsigned_wide numerator = ta_magnitude(dividend), denominator = ta_magnitude(divisor);
    ta_unsigned_wide quotient = {0, 0}, remainder = {0, 0};
    if (!numerator.high && !denominator.high) {
        quotient.low = numerator.low / denominator.low;
        remainder.low = numerator.low % denominator.low;
    } else {
        for (int bit = 127; bit >= 0; --bit) {
            remainder.high = remainder.high << 1 | remainder.low >> 63;
            remainder.low <<= 1;
            uint64_t word = bit >= 64 ? numerator.high : numerator.low;
            remainder.low |= word >> (bit & 63) & 1;
            if (ta_unsigned_compare(remainder, denominator) >= 0) {
                uint64_t low = remainder.low - denominator.low;
                remainder.high = remainder.high - denominator.high - (low > remainder.low);
                remainder.low = low;
                if (bit >= 64) quotient.high |= UINT64_C(1) << (bit - 64);
                else quotient.low |= UINT64_C(1) << bit;
            }
        }
    }
    return (ta_wide_division){ta_signed(quotient, flip), ta_signed(remainder, negative)};
}

double ta_wide_number(ta_wide value)
{
    return ta_wide_ratio(value, ta_wide_of(1));
}

static int ta_bit_length(ta_unsigned_wide value)
{
    int bits = 0;
    for (uint64_t word = value.high ? value.high : value.low; word; word >>= 1) ++bits;
    return value.high ? 64 + bits : bits;
}

static ta_unsigned_wide ta_shift_left(ta_unsigned_wide value, int count)
{
    if (count >= 64) return (ta_unsigned_wide){value.low << (count - 64), 0};
    if (count == 0) return value;
    return (ta_unsigned_wide){value.high << count | value.low >> (64 - count), value.low << count};
}

bool ta_wide_from_number(double value, ta_wide *out)
{
    if (value != value || value - value != 0) return false;
    ta_binary64 bits = {.number = value};
    int exponent = (int)((bits.bits >> 52) & 0x7ff);
    uint64_t mantissa = bits.bits & ((UINT64_C(1) << 52) - 1);
    if (!exponent) {
        if (mantissa) return false; /* a subnormal is no integer */
        *out = ta_wide_of(0);
        return true;
    }
    mantissa |= UINT64_C(1) << 52;
    int shift = exponent - 1075;
    if (shift > 73) return false;
    ta_unsigned_wide magnitude = {0, mantissa};
    if (shift < 0) {
        if (shift < -52 || mantissa & ((UINT64_C(1) << -shift) - 1)) return false;
        magnitude.low = mantissa >> -shift;
    } else if (shift >= 64) {
        magnitude.high = mantissa << (shift - 64);
        magnitude.low = 0;
    } else if (shift) {
        magnitude.high = mantissa >> (64 - shift);
        magnitude.low = mantissa << shift;
    }
    *out = ta_signed(magnitude, value < 0);
    return true;
}

/* The Number nearest value / divisor, ties to even: the quotient scaled to 55 or 56 bits, with a
 * sticky bit for a remainder, rounded to 53 bits and scaled back by a power of two (exact: the
 * magnitudes here are far from subnormals). A divisor of more than 72 bits is first shifted down,
 * with the dividend, which no exact time or duration reaches. */
double ta_wide_ratio(ta_wide value, ta_wide divisor)
{
    if (ta_wide_zero(value)) return 0;
    bool negative = (value.high < 0) != (divisor.high < 0);
    ta_unsigned_wide numerator = ta_magnitude(value), denominator = ta_magnitude(divisor);
    for (int excess = ta_bit_length(denominator) - 72; excess > 0; --excess) {
        numerator = (ta_unsigned_wide){numerator.high >> 1, numerator.low >> 1 | numerator.high << 63};
        denominator = (ta_unsigned_wide){denominator.high >> 1, denominator.low >> 1 | denominator.high << 63};
    }
    if (!numerator.high && !numerator.low) return 0;
    int shift = 55 - (ta_bit_length(numerator) - ta_bit_length(denominator));
    if (shift >= 0) numerator = ta_shift_left(numerator, shift);
    else denominator = ta_shift_left(denominator, -shift);
    ta_wide_division division = ta_wide_divide(ta_signed(numerator, false), ta_signed(denominator, false));
    uint64_t quotient = division.quotient.low;
    int extra = ta_bit_length((ta_unsigned_wide){0, quotient}) - 53;
    uint64_t mantissa = quotient >> extra, rest = quotient & ((UINT64_C(1) << extra) - 1), half = UINT64_C(1) << (extra - 1);
    bool sticky = !ta_wide_zero(division.remainder);
    if (rest > half || (rest == half && (sticky || (mantissa & 1)))) ++mantissa;
    double number = (double)mantissa;
    for (int exponent = extra - shift; exponent > 0; --exponent) number *= 2;
    for (int exponent = extra - shift; exponent < 0; ++exponent) number *= 0.5;
    return negative ? -number : number;
}

/* --- Units -------------------------------------------------------------------------------------- */

int64_t ta_unit_nanoseconds(ta_temporal_unit unit)
{
    static const int64_t nanoseconds[] = {
        [TA_UNIT_DAY] = INT64_C(86400000000000), [TA_UNIT_HOUR] = INT64_C(3600000000000), [TA_UNIT_MINUTE] = INT64_C(60000000000),
        [TA_UNIT_SECOND] = 1000000000, [TA_UNIT_MILLISECOND] = 1000000, [TA_UNIT_MICROSECOND] = 1000, [TA_UNIT_NANOSECOND] = 1};
    return unit >= TA_UNIT_DAY && unit <= TA_UNIT_NANOSECOND ? nanoseconds[unit] : 0;
}

bool ta_unit_date(ta_temporal_unit unit)
{
    return unit <= TA_UNIT_DAY;
}

bool ta_unit_calendar(ta_temporal_unit unit)
{
    return unit <= TA_UNIT_WEEK;
}

static ta_wide ta_day_nanoseconds(void)
{
    return ta_wide_of(ta_unit_nanoseconds(TA_UNIT_DAY));
}

/* --- ISO dates and times ------------------------------------------------------------------------ */

bool ta_iso_leap(int64_t year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

int32_t ta_iso_days_in_month(int64_t year, int32_t month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    return month == 2 && ta_iso_leap(year) ? 29 : days[month - 1];
}

/* Days from 1970-01-01, in the proleptic Gregorian calendar (the day may be past its month's end). */
int64_t ta_iso_epoch_days(ta_iso_date date)
{
    int64_t year = date.year - (date.month <= 2);
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t year_of_era = year - era * 400;
    int64_t day_of_year = (153 * (date.month > 2 ? date.month - 3 : date.month + 9) + 2) / 5;
    return era * 146097 + year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year - 719468 + date.day - 1;
}

ta_iso_date ta_iso_from_epoch_days(int64_t days)
{
    int64_t shifted = days + 719468;
    int64_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    int64_t day_of_era = shifted - era * 146097;
    int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    int64_t month_index = (5 * day_of_year + 2) / 153;
    int32_t month = (int32_t)(month_index < 10 ? month_index + 3 : month_index - 9);
    return (ta_iso_date){year_of_era + era * 400 + (month <= 2), month, (int32_t)(day_of_year - (153 * month_index + 2) / 5 + 1)};
}

int ta_iso_compare_date(ta_iso_date left, ta_iso_date right)
{
    if (left.year != right.year) return left.year < right.year ? -1 : 1;
    if (left.month != right.month) return left.month < right.month ? -1 : 1;
    if (left.day != right.day) return left.day < right.day ? -1 : 1;
    return 0;
}

int ta_iso_compare_time(ta_iso_time left, ta_iso_time right)
{
    int64_t difference = ta_iso_time_nanoseconds(left) - ta_iso_time_nanoseconds(right);
    return difference < 0 ? -1 : difference > 0;
}

int ta_iso_compare_date_time(const ta_iso_date_time *left, const ta_iso_date_time *right)
{
    int date = ta_iso_compare_date(left->date, right->date);
    return date ? date : ta_iso_compare_time(left->time, right->time);
}

bool ta_iso_valid_date(ta_iso_date date)
{
    return date.month >= 1 && date.month <= 12 && date.day >= 1 && date.day <= ta_iso_days_in_month(date.year, date.month);
}

bool ta_iso_valid_time(ta_iso_time time)
{
    return time.hour >= 0 && time.hour <= 23 && time.minute >= 0 && time.minute <= 59 && time.second >= 0 && time.second <= 59 &&
        time.millisecond >= 0 && time.millisecond <= 999 && time.microsecond >= 0 && time.microsecond <= 999 &&
        time.nanosecond >= 0 && time.nanosecond <= 999;
}

static int32_t ta_clamp(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : value > high ? high : value;
}

bool ta_iso_regulate_date(ta_iso_date *date, ta_overflow overflow)
{
    if (overflow == TA_OVERFLOW_REJECT) return ta_iso_valid_date(*date);
    date->month = ta_clamp(date->month, 1, 12);
    date->day = ta_clamp(date->day, 1, ta_iso_days_in_month(date->year, date->month));
    return true;
}

bool ta_iso_regulate_time(ta_iso_time *time, ta_overflow overflow)
{
    if (overflow == TA_OVERFLOW_REJECT) return ta_iso_valid_time(*time);
    *time = (ta_iso_time){ta_clamp(time->hour, 0, 23), ta_clamp(time->minute, 0, 59), ta_clamp(time->second, 0, 59),
                          ta_clamp(time->millisecond, 0, 999), ta_clamp(time->microsecond, 0, 999), ta_clamp(time->nanosecond, 0, 999)};
    return true;
}

ta_iso_date ta_iso_balance_year_month(int64_t year, int64_t month)
{
    int64_t index = month - 1, years = index >= 0 ? index / 12 : -((11 - index) / 12);
    return (ta_iso_date){year + years, (int32_t)(index - years * 12 + 1), 1};
}

ta_iso_date ta_iso_add_days(ta_iso_date date, int64_t days)
{
    return ta_iso_from_epoch_days(ta_iso_epoch_days(date) + days);
}

int32_t ta_iso_day_of_week(ta_iso_date date)
{
    int64_t days = ta_iso_epoch_days(date);
    return (int32_t)(((days + 3) % 7 + 7) % 7 + 1);
}

int32_t ta_iso_day_of_year(ta_iso_date date)
{
    return (int32_t)(ta_iso_epoch_days(date) - ta_iso_epoch_days((ta_iso_date){date.year, 1, 1}) + 1);
}

ta_iso_week ta_iso_week_of(ta_iso_date date)
{
    int32_t day_of_year = ta_iso_day_of_year(date), weekday = ta_iso_day_of_week(date);
    int32_t week = (day_of_year - weekday + 10) / 7;
    if (week < 1) {
        int64_t previous = date.year - 1;
        ta_iso_date last = {previous, 12, 31};
        return (ta_iso_week){(ta_iso_day_of_year(last) - ta_iso_day_of_week(last) + 10) / 7, previous};
    }
    if (week == 53) {
        int32_t days = ta_iso_leap(date.year) ? 366 : 365;
        if (days - day_of_year < 4 - weekday) return (ta_iso_week){1, date.year + 1};
    }
    return (ta_iso_week){week, date.year};
}

int64_t ta_iso_time_nanoseconds(ta_iso_time time)
{
    return ((((int64_t)time.hour * 60 + time.minute) * 60 + time.second) * 1000 + time.millisecond) * INT64_C(1000000) +
        (int64_t)time.microsecond * 1000 + time.nanosecond;
}

ta_iso_time ta_iso_time_from_nanoseconds(int64_t nanoseconds)
{
    return (ta_iso_time){(int32_t)(nanoseconds / INT64_C(3600000000000)), (int32_t)(nanoseconds / INT64_C(60000000000) % 60),
                         (int32_t)(nanoseconds / 1000000000 % 60), (int32_t)(nanoseconds / 1000000 % 1000),
                         (int32_t)(nanoseconds / 1000 % 1000), (int32_t)(nanoseconds % 1000)};
}

ta_time_sum ta_iso_add_time(ta_iso_time time, ta_wide duration)
{
    ta_wide total = ta_wide_add(ta_wide_of(ta_iso_time_nanoseconds(time)), duration);
    ta_wide_division division = ta_wide_divide(total, ta_day_nanoseconds());
    int64_t days = (int64_t)division.quotient.low, within = (int64_t)division.remainder.low;
    if (within < 0) {
        within += ta_unit_nanoseconds(TA_UNIT_DAY);
        --days;
    }
    return (ta_time_sum){ta_iso_time_from_nanoseconds(within), days};
}

ta_wide ta_iso_epoch_nanoseconds(const ta_iso_date_time *value)
{
    return ta_wide_add(ta_wide_multiply(ta_wide_of(ta_iso_epoch_days(value->date)), ta_unit_nanoseconds(TA_UNIT_DAY)),
                       ta_wide_of(ta_iso_time_nanoseconds(value->time)));
}

ta_iso_date_time ta_iso_from_epoch_nanoseconds(ta_wide nanoseconds)
{
    ta_time_sum sum = ta_iso_add_time((ta_iso_time){0, 0, 0, 0, 0, 0}, nanoseconds);
    return (ta_iso_date_time){ta_iso_from_epoch_days(sum.days), sum.time};
}

/* nsMaxInstant, 10^8 days of nanoseconds. */
static ta_wide ta_epoch_limit(void)
{
    return ta_wide_multiply(ta_wide_of(INT64_C(8640000000000)), 1000000000);
}

bool ta_epoch_valid(ta_wide nanoseconds)
{
    ta_wide limit = ta_epoch_limit();
    return ta_wide_compare(nanoseconds, limit) <= 0 && ta_wide_compare(nanoseconds, ta_wide_negate(limit)) >= 0;
}

bool ta_iso_date_time_within_limits(const ta_iso_date_time *value)
{
    if (value->date.year < -271822 || value->date.year > 275761) return false;
    ta_wide nanoseconds = ta_iso_epoch_nanoseconds(value), bound = ta_wide_add(ta_epoch_limit(), ta_day_nanoseconds());
    return ta_wide_compare(nanoseconds, bound) < 0 && ta_wide_compare(nanoseconds, ta_wide_negate(bound)) > 0;
}

bool ta_iso_date_within_limits(ta_iso_date date)
{
    ta_iso_date_time noon = {date, {12, 0, 0, 0, 0, 0}};
    return ta_iso_date_time_within_limits(&noon);
}

bool ta_iso_year_month_within_limits(int64_t year, int32_t month)
{
    if (year < -271821 || year > 275760) return false;
    return !(year == -271821 && month < 4) && !(year == 275760 && month > 9);
}

/* --- Calendar arithmetic (iso8601) -------------------------------------------------------------- */

bool ta_iso_date_add(ta_iso_date *date, const ta_date_duration *duration, ta_overflow overflow)
{
    double year = (double)date->year + duration->years, month = date->month + duration->months;
    double days = duration->days + 7 * duration->weeks;
    if (!(year > -3e6 && year < 3e6) || !(month > -1e11 && month < 1e11) || !(days > -1e9 && days < 1e9)) return false;
    ta_iso_date middle = ta_iso_balance_year_month((int64_t)year, (int64_t)month);
    if (middle.year < -3000000 || middle.year > 3000000) return false;
    middle.day = date->day;
    if (!ta_iso_regulate_date(&middle, overflow)) return false;
    *date = ta_iso_add_days(middle, (int64_t)days);
    return ta_iso_date_within_limits(*date);
}

/* ISODateSurpasses: whether year, month and day (the day unregulated) lie past two in sign's direction. */
static bool ta_iso_surpasses(int sign, ta_iso_date candidate, ta_iso_date two)
{
    return sign * ta_iso_compare_date(candidate, two) > 0;
}

ta_date_duration ta_iso_date_until(ta_iso_date one, ta_iso_date two, ta_temporal_unit largest)
{
    int sign = -ta_iso_compare_date(one, two);
    ta_date_duration result = {0, 0, 0, 0};
    if (!sign) return result;
    int64_t years = 0, months = 0;
    if (largest == TA_UNIT_YEAR) {
        years = two.year - one.year;
        if (ta_iso_surpasses(sign, (ta_iso_date){one.year + years, one.month, one.day}, two)) years -= sign;
    }
    if (largest == TA_UNIT_YEAR || largest == TA_UNIT_MONTH) {
        months = (two.year - one.year - years) * 12 + (two.month - one.month);
        ta_iso_date candidate = ta_iso_balance_year_month(one.year + years, one.month + months);
        candidate.day = one.day;
        if (ta_iso_surpasses(sign, candidate, two)) months -= sign;
    }
    ta_iso_date constrained = ta_iso_balance_year_month(one.year + years, one.month + months);
    constrained.day = one.day;
    ta_iso_regulate_date(&constrained, TA_OVERFLOW_CONSTRAIN);
    int64_t days = ta_iso_epoch_days(two) - ta_iso_epoch_days(constrained), weeks = 0;
    if (largest == TA_UNIT_WEEK) {
        weeks = days / 7;
        days -= weeks * 7;
    }
    return (ta_date_duration){(double)years, (double)months, (double)weeks, (double)days};
}

/* --- Rounding ------------------------------------------------------------------------------------- */

/* GetUnsignedRoundingMode's answers. */
typedef enum { TA_UNSIGNED_ZERO, TA_UNSIGNED_INFINITY, TA_UNSIGNED_HALF_ZERO, TA_UNSIGNED_HALF_INFINITY, TA_UNSIGNED_HALF_EVEN } ta_unsigned_mode;

static ta_unsigned_mode ta_unsigned_rounding(ta_rounding_mode mode, bool negative)
{
    switch (mode) {
        case TA_ROUND_CEIL: return negative ? TA_UNSIGNED_ZERO : TA_UNSIGNED_INFINITY;
        case TA_ROUND_FLOOR: return negative ? TA_UNSIGNED_INFINITY : TA_UNSIGNED_ZERO;
        case TA_ROUND_EXPAND: return TA_UNSIGNED_INFINITY;
        case TA_ROUND_TRUNC: return TA_UNSIGNED_ZERO;
        case TA_ROUND_HALF_CEIL: return negative ? TA_UNSIGNED_HALF_ZERO : TA_UNSIGNED_HALF_INFINITY;
        case TA_ROUND_HALF_FLOOR: return negative ? TA_UNSIGNED_HALF_INFINITY : TA_UNSIGNED_HALF_ZERO;
        case TA_ROUND_HALF_EXPAND: return TA_UNSIGNED_HALF_INFINITY;
        case TA_ROUND_HALF_TRUNC: return TA_UNSIGNED_HALF_ZERO;
        default: return TA_UNSIGNED_HALF_EVEN;
    }
}

/* ApplyUnsignedRoundingMode, between r1 and r2 = r1 + 1 (in increments): half compares twice the
 * distance from r1 with the increment (negative nearer r1); odd is whether r1 is odd. */
static bool ta_round_up(ta_unsigned_mode mode, int half, bool odd)
{
    switch (mode) {
        case TA_UNSIGNED_ZERO: return false;
        case TA_UNSIGNED_INFINITY: return true;
        case TA_UNSIGNED_HALF_ZERO: return half > 0;
        case TA_UNSIGNED_HALF_INFINITY: return half >= 0;
        default: return half > 0 || (half == 0 && odd);
    }
}

ta_wide ta_round_wide(ta_wide value, ta_wide increment, ta_rounding_mode mode)
{
    ta_wide_division division = ta_wide_divide(value, increment);
    if (ta_wide_zero(division.remainder)) return value;
    bool negative = ta_wide_sign(value) < 0;
    ta_wide count = negative ? ta_wide_negate(division.quotient) : division.quotient;
    ta_wide distance = negative ? ta_wide_negate(division.remainder) : division.remainder;
    int half = ta_wide_compare(ta_wide_add(distance, distance), increment);
    ta_wide truncated = ta_wide_subtract(value, division.remainder);
    if (!ta_round_up(ta_unsigned_rounding(mode, negative), half, count.low & 1)) return truncated;
    return negative ? ta_wide_subtract(truncated, increment) : ta_wide_add(truncated, increment);
}

double ta_round_number(double value, double increment, ta_rounding_mode mode)
{
    double quotient = value / increment;
    bool negative = quotient < 0;
    double magnitude = negative ? -quotient : quotient;
    double low = magnitude < 9007199254740992.0 ? (double)(int64_t)magnitude : magnitude;
    double distance = magnitude - low;
    int half = distance * 2 < 1 ? -1 : distance * 2 > 1;
    bool odd = low < 9007199254740992.0 && ((int64_t)low & 1);
    double rounded = distance != 0 && ta_round_up(ta_unsigned_rounding(mode, negative), half, odd) ? low + 1 : low;
    double result = (negative ? -rounded : rounded) * increment;
    return result == 0 ? 0 : result;
}

ta_rounding_mode ta_negate_rounding_mode(ta_rounding_mode mode)
{
    switch (mode) {
        case TA_ROUND_CEIL: return TA_ROUND_FLOOR;
        case TA_ROUND_FLOOR: return TA_ROUND_CEIL;
        case TA_ROUND_HALF_CEIL: return TA_ROUND_HALF_FLOOR;
        case TA_ROUND_HALF_FLOOR: return TA_ROUND_HALF_CEIL;
        default: return mode;
    }
}

/* --- Durations ------------------------------------------------------------------------------------ */

/* maxTimeDuration: 2^53 seconds less one nanosecond. */
static ta_wide ta_time_duration_limit(void)
{
    return ta_wide_subtract(ta_wide_multiply(ta_wide_of(INT64_C(9007199254740992)), 1000000000), ta_wide_of(1));
}

bool ta_time_duration_valid(ta_wide time)
{
    ta_wide limit = ta_time_duration_limit();
    return ta_wide_compare(time, limit) <= 0 && ta_wide_compare(time, ta_wide_negate(limit)) >= 0;
}

/* The time fields' nanoseconds, exactly; false when one is too large to matter (an invalid duration). */
static bool ta_duration_time(const ta_duration *duration, unsigned first, ta_wide *time)
{
    static const int64_t units[] = {INT64_C(86400000000000), INT64_C(3600000000000), INT64_C(60000000000), 1000000000, 1000000, 1000, 1};
    *time = ta_wide_of(0);
    for (unsigned index = first; index < TA_DURATION_FIELDS; ++index) {
        double value = duration->field[index], unit = (double)units[index - TA_DURATION_DAYS];
        if (!(value * unit < 1e25 && value * unit > -1e25)) return false;
        ta_wide part;
        if (!ta_wide_from_number(value, &part)) return false;
        *time = ta_wide_add(*time, ta_wide_multiply(part, units[index - TA_DURATION_DAYS]));
    }
    return true;
}

bool ta_duration_valid(const ta_duration *duration)
{
    int sign = 0;
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index) {
        double value = duration->field[index];
        if (value != value || value - value != 0) return false;
        int field = value < 0 ? -1 : value > 0;
        if (field && sign && field != sign) return false;
        if (field) sign = field;
    }
    for (unsigned index = TA_DURATION_YEARS; index <= TA_DURATION_WEEKS; ++index)
        if (!(duration->field[index] < 4294967296.0 && duration->field[index] > -4294967296.0)) return false;
    ta_wide time;
    return ta_duration_time(duration, TA_DURATION_DAYS, &time) && ta_time_duration_valid(time);
}

int ta_duration_sign(const ta_duration *duration)
{
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
        if (duration->field[index] != 0) return duration->field[index] < 0 ? -1 : 1;
    return 0;
}

ta_temporal_unit ta_duration_largest_unit(const ta_duration *duration)
{
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
        if (duration->field[index] != 0) return (ta_temporal_unit)index;
    return TA_UNIT_NANOSECOND;
}

ta_internal_duration ta_duration_internal(const ta_duration *duration)
{
    ta_internal_duration internal = {{duration->field[0], duration->field[1], duration->field[2], duration->field[3]}, ta_wide_of(0)};
    ta_duration_time(duration, TA_DURATION_HOURS, &internal.time);
    return internal;
}

ta_internal_duration ta_duration_internal_days(const ta_duration *duration)
{
    ta_internal_duration internal = {{duration->field[0], duration->field[1], duration->field[2], 0}, ta_wide_of(0)};
    ta_duration_time(duration, TA_DURATION_DAYS, &internal.time);
    return internal;
}

static int ta_date_duration_sign(const ta_date_duration *date)
{
    const double fields[] = {date->years, date->months, date->weeks, date->days};
    for (unsigned index = 0; index < 4; ++index)
        if (fields[index] != 0) return fields[index] < 0 ? -1 : 1;
    return 0;
}

int ta_internal_sign(const ta_internal_duration *internal)
{
    int sign = ta_date_duration_sign(&internal->date);
    return sign ? sign : ta_wide_sign(internal->time);
}

bool ta_duration_from_internal(const ta_internal_duration *internal, ta_temporal_unit largest, ta_duration *out)
{
    int sign = ta_wide_sign(internal->time);
    ta_wide rest = sign < 0 ? ta_wide_negate(internal->time) : internal->time;
    /* Each unit from nanoseconds up to the largest takes the remainder below its next. */
    static const int64_t ratios[] = {1000, 1000, 1000, 60, 60, 24}; /* ns, us, ms, s, min, h */
    double parts[7] = {0}; /* nanoseconds up to days */
    unsigned top = largest <= TA_UNIT_DAY ? 6 : (unsigned)(TA_UNIT_NANOSECOND - largest);
    for (unsigned index = 0; index < top; ++index) {
        ta_wide_division division = ta_wide_divide(rest, ta_wide_of(ratios[index]));
        parts[index] = ta_wide_number(division.remainder);
        rest = division.quotient;
    }
    parts[top] = ta_wide_number(rest);
    for (unsigned index = 0; index < 7; ++index) parts[index] = sign < 0 && parts[index] != 0 ? -parts[index] : parts[index];
    *out = (ta_duration){{internal->date.years, internal->date.months, internal->date.weeks, internal->date.days + parts[6], parts[5],
                          parts[4], parts[3], parts[2], parts[1], parts[0]}};
    if (out->field[TA_DURATION_DAYS] == 0) out->field[TA_DURATION_DAYS] = 0;
    return ta_duration_valid(out);
}

bool ta_round_time_duration(ta_wide *time, const ta_rounding *rounding)
{
    ta_wide increment = ta_wide_multiply(ta_wide_of(ta_unit_nanoseconds(rounding->unit)), (int64_t)rounding->increment);
    *time = ta_round_wide(*time, increment, rounding->mode);
    return ta_time_duration_valid(*time);
}

/* --- Relative rounding ----------------------------------------------------------------------------- */

ta_internal_duration ta_iso_date_time_difference(const ta_relative_rounding *settings, const ta_iso_date_time *two)
{
    const ta_iso_date_time *one = &settings->origin;
    ta_temporal_unit largest = settings->largest;
    ta_wide time = ta_wide_of(ta_iso_time_nanoseconds(two->time) - ta_iso_time_nanoseconds(one->time));
    int time_sign = ta_wide_sign(time), date_sign = ta_iso_compare_date(two->date, one->date);
    ta_iso_date adjusted = two->date;
    if (time_sign && time_sign == -date_sign) {
        adjusted = ta_iso_add_days(adjusted, time_sign);
        time = ta_wide_subtract(time, ta_wide_multiply(ta_day_nanoseconds(), time_sign));
    }
    ta_temporal_unit date_largest = largest < TA_UNIT_DAY ? largest : TA_UNIT_DAY;
    ta_calendar calendar = ta_calendar_rules(settings->state, settings->calendar);
    ta_date_duration date = ta_calendar_until(&calendar, &(ta_calendar_span){one->date, adjusted, date_largest});
    if (largest != date_largest) {
        time = ta_wide_add(time, ta_wide_multiply(ta_day_nanoseconds(), (int64_t)date.days));
        date.days = 0;
    }
    return (ta_internal_duration){date, time};
}

/* The result of a nudge (Nudge Result Record), and the sign of the duration nudged, set before. */
typedef struct { ta_internal_duration duration; ta_wide nudged; double total; bool expanded; int sign; } ta_nudge;

/* The epoch nanoseconds of the origin's date plus a date duration, at the origin's time. */
static bool ta_relative_end(const ta_relative_rounding *relative, const ta_date_duration *duration, ta_wide *out)
{
    ta_iso_date date = relative->origin.date;
    ta_calendar calendar = ta_calendar_rules(relative->state, relative->calendar);
    if (!ta_calendar_add(&calendar, &(ta_calendar_addition){duration, TA_OVERFLOW_CONSTRAIN}, &date)) return false;
    ta_iso_date_time end = {date, relative->origin.time};
    if (!relative->zoned) {
        *out = ta_iso_epoch_nanoseconds(&end);
        return true;
    }
    /* No offset from the origin is the origin itself, not the first instant of its wall-clock
     * time, which a fall-back overlap makes two (NudgeToCalendarUnit). */
    if (duration->years == 0 && duration->months == 0 && duration->weeks == 0 && duration->days == 0) {
        *out = relative->origin_epoch;
        return true;
    }
    if (!ta_iso_date_time_within_limits(&end)) return false;
    return ta_zone_epoch_for(relative->state, &(ta_zone_query){relative->zone, end, TA_DISAMBIGUATE_COMPATIBLE}, out) && ta_epoch_valid(*out);
}

/* A rounding window's bound: the date duration with the unit at r and the smaller units zero. */
static ta_date_duration ta_window_bound(const ta_date_duration *date, ta_temporal_unit unit, double r)
{
    switch (unit) {
        case TA_UNIT_YEAR: return (ta_date_duration){r, 0, 0, 0};
        case TA_UNIT_MONTH: return (ta_date_duration){date->years, r, 0, 0};
        case TA_UNIT_WEEK: return (ta_date_duration){date->years, date->months, r, 0};
        default: return (ta_date_duration){date->years, date->months, date->weeks, r};
    }
}

/* NudgeToCalendarUnit. */
static bool ta_nudge_calendar(const ta_internal_duration *duration, const ta_relative_rounding *relative, ta_nudge *nudge)
{
    int sign = nudge->sign;
    const ta_date_duration *date = &duration->date;
    ta_temporal_unit unit = relative->rounding.unit;
    double increment = relative->rounding.increment, r1;
    switch (unit) {
        case TA_UNIT_YEAR: r1 = ta_round_number(date->years, increment, TA_ROUND_TRUNC); break;
        case TA_UNIT_MONTH: r1 = ta_round_number(date->months, increment, TA_ROUND_TRUNC); break;
        case TA_UNIT_WEEK: {
            ta_iso_date weeks_start = relative->origin.date;
            ta_date_duration years_months = {date->years, date->months, 0, 0};
            ta_calendar calendar = ta_calendar_rules(relative->state, relative->calendar);
            if (!ta_calendar_add(&calendar, &(ta_calendar_addition){&years_months, TA_OVERFLOW_CONSTRAIN}, &weeks_start)) return false;
            ta_iso_date weeks_end = ta_iso_add_days(weeks_start, (int64_t)date->days);
            ta_date_duration until = ta_iso_date_until(weeks_start, weeks_end, TA_UNIT_WEEK);
            r1 = ta_round_number(date->weeks + until.weeks, increment, TA_ROUND_TRUNC);
            break;
        }
        default: r1 = ta_round_number(date->days, increment, TA_ROUND_TRUNC); break;
    }
    double r2 = r1 + increment * sign;
    ta_date_duration start = ta_window_bound(date, unit, r1), end = ta_window_bound(date, unit, r2);
    ta_wide start_ns, end_ns;
    if (!ta_relative_end(relative, &start, &start_ns) || !ta_relative_end(relative, &end, &end_ns)) return false;
    /* A destination past the window's end (a constrained month end, as from 31 January) moves
     * the window one increment on. */
    bool shifted = ta_wide_sign(ta_wide_subtract(relative->destination, end_ns)) * sign > 0;
    if (shifted) {
        r1 = r2;
        r2 = r1 + increment * sign;
        start = end;
        start_ns = end_ns;
        end = ta_window_bound(date, unit, r2);
        if (!ta_relative_end(relative, &end, &end_ns)) return false;
    }
    ta_wide numerator = ta_wide_subtract(relative->destination, start_ns), denominator = ta_wide_subtract(end_ns, start_ns);
    if (ta_wide_zero(denominator)) return false;
    /* The total as one exact quotient, (r1 × window + progress × increment × sign) / window, so
     * that it is rounded once. */
    if (r1 > -0x1p40 && r1 < 0x1p40 && increment < 0x1p33)
        nudge->total = ta_wide_ratio(ta_wide_add(ta_wide_multiply(denominator, (int64_t)r1), ta_wide_multiply(numerator, (int64_t)(increment * sign))),
                                     denominator);
    else nudge->total = r1 + ta_wide_ratio(numerator, denominator) * increment * sign;
    if (sign < 0) {
        numerator = ta_wide_negate(numerator);
        denominator = ta_wide_negate(denominator);
    }
    bool up;
    if (ta_wide_compare(numerator, denominator) == 0) up = true;
    else if (ta_wide_zero(numerator)) up = false;
    else {
        int half = ta_wide_compare(ta_wide_add(numerator, numerator), denominator);
        double count = (r1 < 0 ? -r1 : r1) / increment;
        bool odd = count < 9007199254740992.0 && ((int64_t)count & 1);
        up = ta_round_up(ta_unsigned_rounding(relative->rounding.mode, sign < 0), half, odd);
    }
    nudge->expanded = up || shifted; /* past the truncated value either way: bubble */
    nudge->duration = (ta_internal_duration){up ? end : start, ta_wide_of(0)};
    nudge->nudged = up ? end_ns : start_ns;
    return true;
}

/* NudgeToDayOrTime. */
static bool ta_nudge_time(const ta_internal_duration *duration, const ta_relative_rounding *relative, ta_nudge *nudge)
{
    ta_wide day = ta_day_nanoseconds();
    ta_wide time = ta_wide_add(duration->time, ta_wide_multiply(day, (int64_t)duration->date.days));
    ta_wide rounded = time;
    if (!ta_round_time_duration(&rounded, &relative->rounding)) return false;
    ta_wide difference = ta_wide_subtract(rounded, time);
    ta_wide whole = ta_wide_divide(time, day).quotient, rounded_whole = ta_wide_divide(rounded, day).quotient;
    int delta = ta_wide_sign(ta_wide_subtract(rounded_whole, whole));
    nudge->expanded = delta == ta_wide_sign(time);
    nudge->nudged = ta_wide_add(difference, relative->destination);
    nudge->total = ta_wide_ratio(time, ta_wide_of(ta_unit_nanoseconds(relative->rounding.unit)));
    double days = 0;
    ta_wide remainder = rounded;
    if (ta_unit_date(relative->largest)) {
        days = ta_wide_number(rounded_whole);
        remainder = ta_wide_subtract(rounded, ta_wide_multiply(rounded_whole, ta_unit_nanoseconds(TA_UNIT_DAY)));
    }
    nudge->duration = (ta_internal_duration){{duration->date.years, duration->date.months, duration->date.weeks, days}, remainder};
    return true;
}

/* NudgeToZonedTime: the time rounded within the day the date part ends on, which carries into the
 * next day when it reaches that day's length; both days' starts must be valid instants. */
static bool ta_nudge_zoned_time(const ta_internal_duration *duration, const ta_relative_rounding *relative, ta_nudge *nudge)
{
    int sign = nudge->sign;
    ta_date_duration date = duration->date, next = date;
    next.days += sign;
    ta_wide start, end;
    if (!ta_relative_end(relative, &date, &start) || !ta_relative_end(relative, &next, &end)) return false;
    ta_wide span = ta_wide_subtract(end, start), rounded = duration->time;
    if (!ta_round_time_duration(&rounded, &relative->rounding)) return false;
    ta_wide beyond = ta_wide_subtract(rounded, span);
    nudge->expanded = ta_wide_sign(beyond) != -sign;
    if (nudge->expanded) {
        date = next;
        rounded = beyond;
        if (!ta_round_time_duration(&rounded, &relative->rounding)) return false;
        nudge->nudged = ta_wide_add(end, rounded);
    } else nudge->nudged = ta_wide_add(start, rounded);
    nudge->total = ta_wide_ratio(duration->time, ta_wide_of(ta_unit_nanoseconds(relative->rounding.unit)));
    nudge->duration = (ta_internal_duration){date, rounded};
    return true;
}

/* BubbleRelativeDuration. */
static bool ta_bubble(ta_internal_duration *duration, const ta_nudge *nudge, const ta_relative_rounding *relative)
{
    int sign = nudge->sign;
    ta_wide nudged = nudge->nudged;
    ta_temporal_unit smallest = relative->rounding.unit < TA_UNIT_DAY ? relative->rounding.unit : TA_UNIT_DAY;
    if (smallest == relative->largest) return true;
    for (int unit = (int)smallest - 1; unit >= (int)relative->largest; --unit) {
        if (unit == TA_UNIT_WEEK && relative->largest != TA_UNIT_WEEK) continue;
        ta_date_duration end;
        if (unit == TA_UNIT_YEAR) end = (ta_date_duration){duration->date.years + sign, 0, 0, 0};
        else if (unit == TA_UNIT_MONTH) end = (ta_date_duration){duration->date.years, duration->date.months + sign, 0, 0};
        else end = (ta_date_duration){duration->date.years, duration->date.months, duration->date.weeks + sign, 0};
        ta_wide end_ns;
        if (!ta_relative_end(relative, &end, &end_ns)) return false;
        if (ta_wide_sign(ta_wide_subtract(nudged, end_ns)) == -sign) break;
        *duration = (ta_internal_duration){end, ta_wide_of(0)};
    }
    return true;
}

bool ta_round_relative(ta_internal_duration *duration, const ta_relative_rounding *relative, double *total)
{
    int sign = ta_internal_sign(duration) < 0 ? -1 : 1;
    ta_nudge nudge = {.sign = sign};
    ta_temporal_unit smallest = relative->rounding.unit;
    bool calendar = ta_unit_calendar(smallest) || (relative->zoned && smallest == TA_UNIT_DAY);
    bool zoned_time = !calendar && relative->zoned && ta_unit_date(relative->largest);
    if (calendar ? !ta_nudge_calendar(duration, relative, &nudge) :
        zoned_time ? !ta_nudge_zoned_time(duration, relative, &nudge) : !ta_nudge_time(duration, relative, &nudge)) return false;
    if (total) *total = nudge.total;
    *duration = nudge.duration;
    if (nudge.expanded && smallest != TA_UNIT_WEEK)
        return ta_bubble(duration, &nudge, relative);
    return true;
}

bool ta_date_time_difference_rounded(const ta_iso_date_time *two, const ta_relative_rounding *settings, ta_internal_duration *out)
{
    const ta_iso_date_time *one = &settings->origin;
    *out = (ta_internal_duration){{0, 0, 0, 0}, ta_wide_of(0)};
    if (!ta_iso_compare_date_time(one, two)) return true;
    if (!ta_iso_date_time_within_limits(one) || !ta_iso_date_time_within_limits(two)) return false;
    *out = ta_iso_date_time_difference(settings, two);
    if (settings->rounding.unit == TA_UNIT_NANOSECOND && settings->rounding.increment == 1) return true;
    ta_relative_rounding relative = *settings;
    relative.origin = *one;
    relative.destination = ta_iso_epoch_nanoseconds(two);
    return ta_round_relative(out, &relative, NULL);
}

bool ta_date_time_difference_total(const ta_iso_date_time *two, const ta_relative_rounding *settings, double *total)
{
    const ta_iso_date_time *one = &settings->origin;
    *total = 0;
    if (!ta_iso_compare_date_time(one, two)) return true;
    if (!ta_iso_date_time_within_limits(one) || !ta_iso_date_time_within_limits(two)) return false;
    ta_internal_duration difference = ta_iso_date_time_difference(settings, two);
    ta_relative_rounding relative = *settings;
    relative.destination = ta_iso_epoch_nanoseconds(two);
    return ta_total_relative(&difference, &relative, total);
}

bool ta_total_relative(const ta_internal_duration *difference, const ta_relative_rounding *relative, double *total)
{
    ta_temporal_unit unit = relative->largest;
    if (ta_unit_calendar(unit) || (relative->zoned && unit == TA_UNIT_DAY)) {
        ta_relative_rounding calendar = *relative;
        calendar.rounding = (ta_rounding){1, unit, TA_ROUND_TRUNC};
        ta_nudge nudge = {.sign = ta_internal_sign(difference) < 0 ? -1 : 1};
        if (!ta_nudge_calendar(difference, &calendar, &nudge)) return false;
        *total = nudge.total;
        return true;
    }
    ta_wide time = ta_wide_add(difference->time, ta_wide_multiply(ta_day_nanoseconds(), (int64_t)difference->date.days));
    *total = ta_wide_ratio(time, ta_wide_of(ta_unit_nanoseconds(unit)));
    return true;
}

/* RoundNumberToIncrementAsIfPositive: the mode chosen as for a positive value, between the
 * multiples below and above. */
ta_wide ta_round_wide_positive(ta_wide value, ta_wide increment, ta_rounding_mode mode)
{
    ta_wide_division division = ta_wide_divide(value, increment);
    if (ta_wide_zero(division.remainder)) return value;
    ta_wide floor = ta_wide_subtract(value, division.remainder), distance = division.remainder;
    ta_wide count = division.quotient;
    if (ta_wide_sign(distance) < 0) {
        floor = ta_wide_subtract(floor, increment);
        distance = ta_wide_add(distance, increment);
        count = ta_wide_subtract(count, ta_wide_of(1));
    }
    int half = ta_wide_compare(ta_wide_add(distance, distance), increment);
    return ta_round_up(ta_unsigned_rounding(mode, false), half, count.low & 1) ? ta_wide_add(floor, increment) : floor;
}

ta_time_sum ta_round_time(ta_iso_time time, const ta_rounding *rounding)
{
    ta_wide increment = ta_wide_multiply(ta_wide_of(ta_unit_nanoseconds(rounding->unit)), (int64_t)rounding->increment);
    ta_wide rounded = ta_round_wide(ta_wide_of(ta_iso_time_nanoseconds(time)), increment, rounding->mode);
    return ta_iso_add_time((ta_iso_time){0, 0, 0, 0, 0, 0}, rounded);
}

ta_iso_date_time ta_round_date_time(const ta_iso_date_time *value, const ta_rounding *rounding)
{
    ta_time_sum time = ta_round_time(value->time, rounding);
    return (ta_iso_date_time){ta_iso_add_days(value->date, time.days), time.time};
}
