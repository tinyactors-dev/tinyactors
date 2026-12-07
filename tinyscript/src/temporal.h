/* Temporal (p4-temporal): the types its files share. builtin-temporal-math.c holds the arithmetic of
 * exact times, ISO dates and durations, builtin-temporal-text.c the ISO 8601 grammar, and
 * builtin-temporal.c the objects, their prototypes and the conversions of arguments, and
 * builtin-temporal-zone.c the time zones. Calendars other than iso8601 are intl-calendar.c's; time zones are UTC,
 * fixed offsets and the named zones whose rules the host gives (intl.timeZone). */
#ifndef TA_TINYSCRIPT_TEMPORAL_H
#define TA_TINYSCRIPT_TEMPORAL_H

#include "builtin.h"

/* A 128-bit two's complement integer: nanoseconds since the epoch reach 8.64e21, a duration's time
 * part 2^53 seconds. */
typedef struct { uint64_t low; int64_t high; } ta_wide;

typedef struct { int64_t year; int32_t month, day; } ta_iso_date;
typedef struct { int32_t hour, minute, second, millisecond, microsecond, nanosecond; } ta_iso_time;
typedef struct { ta_iso_date date; ta_iso_time time; } ta_iso_date_time;

/* A duration's ten fields, as Numbers, in the order of its getters. */
enum { TA_DURATION_YEARS, TA_DURATION_MONTHS, TA_DURATION_WEEKS, TA_DURATION_DAYS, TA_DURATION_HOURS,
       TA_DURATION_MINUTES, TA_DURATION_SECONDS, TA_DURATION_MILLISECONDS, TA_DURATION_MICROSECONDS,
       TA_DURATION_NANOSECONDS, TA_DURATION_FIELDS };
typedef struct { double field[TA_DURATION_FIELDS]; } ta_duration;

/* An internal duration record: the date part and the time part in nanoseconds. */
typedef struct { double years, months, weeks, days; } ta_date_duration;
typedef struct { ta_date_duration date; ta_wide time; } ta_internal_duration;

/* Units, largest first, as the specification's table orders them. */
typedef enum { TA_UNIT_YEAR, TA_UNIT_MONTH, TA_UNIT_WEEK, TA_UNIT_DAY, TA_UNIT_HOUR, TA_UNIT_MINUTE, TA_UNIT_SECOND,
               TA_UNIT_MILLISECOND, TA_UNIT_MICROSECOND, TA_UNIT_NANOSECOND, TA_UNIT_AUTO, TA_UNIT_UNSET } ta_temporal_unit;

typedef enum { TA_ROUND_CEIL, TA_ROUND_FLOOR, TA_ROUND_EXPAND, TA_ROUND_TRUNC, TA_ROUND_HALF_CEIL, TA_ROUND_HALF_FLOOR,
               TA_ROUND_HALF_EXPAND, TA_ROUND_HALF_TRUNC, TA_ROUND_HALF_EVEN } ta_rounding_mode;

typedef enum { TA_OVERFLOW_CONSTRAIN, TA_OVERFLOW_REJECT } ta_overflow;

/* A time zone: UTC (minutes: which of its identifiers named it, ta_utc_names), an offset in whole
 * minutes (an offset time zone identifier), an Etc/GMT zone, or a named zone (minutes: its index in
 * the session's table of zones, builtin-temporal-zone.c). An Etc/GMT zone ("Etc/GMT+5") is a fixed
 * offset with that name; its minutes are the offset's (-300), the opposite of the name's sign. */
typedef enum { TA_ZONE_UTC, TA_ZONE_OFFSET, TA_ZONE_ETC, TA_ZONE_NAMED } ta_zone_kind;
typedef struct { uint8_t kind; int32_t minutes; } ta_time_zone;

/* The kinds of Temporal objects, their brand's payload (ta_temporal_box). */
typedef enum { TA_TEMPORAL_DURATION = 1, TA_TEMPORAL_INSTANT, TA_TEMPORAL_PLAIN_DATE, TA_TEMPORAL_PLAIN_TIME,
               TA_TEMPORAL_PLAIN_DATE_TIME, TA_TEMPORAL_PLAIN_YEAR_MONTH, TA_TEMPORAL_PLAIN_MONTH_DAY,
               TA_TEMPORAL_ZONED_DATE_TIME } ta_temporal_kind;

/* A rounding: the increment in units, the unit, the mode. */
typedef struct { double increment; ta_temporal_unit unit; ta_rounding_mode mode; } ta_rounding;

/* --- builtin-temporal-math.c ----------------------------------------------------------------- */

ta_wide ta_wide_of(int64_t value);
ta_wide ta_wide_add(ta_wide left, ta_wide right);
ta_wide ta_wide_subtract(ta_wide left, ta_wide right);
ta_wide ta_wide_negate(ta_wide value);
ta_wide ta_wide_multiply(ta_wide value, int64_t factor);
int ta_wide_compare(ta_wide left, ta_wide right);
int ta_wide_sign(ta_wide value);
bool ta_wide_zero(ta_wide value);
/* The quotient toward zero; the remainder takes the dividend's sign. The divisor is not zero. */
typedef struct { ta_wide quotient, remainder; } ta_wide_division;
ta_wide_division ta_wide_divide(ta_wide dividend, ta_wide divisor);
double ta_wide_number(ta_wide value);
/* An integral Number below 2^126 in magnitude, exactly. */
bool ta_wide_from_number(double value, ta_wide *out);
/* The nearest Number of value divided by divisor (a positive divisor). */
double ta_wide_ratio(ta_wide value, ta_wide divisor);

/* Nanoseconds in a unit from day down (a day is 24 hours). */
int64_t ta_unit_nanoseconds(ta_temporal_unit unit);
bool ta_unit_date(ta_temporal_unit unit); /* year, month, week or day */
bool ta_unit_calendar(ta_temporal_unit unit); /* year, month or week */

bool ta_iso_leap(int64_t year);
int32_t ta_iso_days_in_month(int64_t year, int32_t month);
int64_t ta_iso_epoch_days(ta_iso_date date);
ta_iso_date ta_iso_from_epoch_days(int64_t days);
int ta_iso_compare_date(ta_iso_date left, ta_iso_date right);
int ta_iso_compare_time(ta_iso_time left, ta_iso_time right);
int ta_iso_compare_date_time(const ta_iso_date_time *left, const ta_iso_date_time *right);
bool ta_iso_valid_date(ta_iso_date date);
bool ta_iso_valid_time(ta_iso_time time);
/* RegulateISODate and RegulateTime: false when overflow is reject and the value is out of range. */
bool ta_iso_regulate_date(ta_iso_date *date, ta_overflow overflow);
bool ta_iso_regulate_time(ta_iso_time *time, ta_overflow overflow);
/* BalanceISOYearMonth: a month of any size folded into the year. */
ta_iso_date ta_iso_balance_year_month(int64_t year, int64_t month);
ta_iso_date ta_iso_add_days(ta_iso_date date, int64_t days);
int32_t ta_iso_day_of_week(ta_iso_date date); /* Monday 1 to Sunday 7 */
int32_t ta_iso_day_of_year(ta_iso_date date);
/* The ISO week and its year. */
typedef struct { int32_t week; int64_t year; } ta_iso_week;
ta_iso_week ta_iso_week_of(ta_iso_date date);
bool ta_iso_date_within_limits(ta_iso_date date);
bool ta_iso_date_time_within_limits(const ta_iso_date_time *value);
bool ta_iso_year_month_within_limits(int64_t year, int32_t month);

int64_t ta_iso_time_nanoseconds(ta_iso_time time);
ta_iso_time ta_iso_time_from_nanoseconds(int64_t nanoseconds);
/* AddTime: the time plus a time duration, and the days it carried. */
typedef struct { ta_iso_time time; int64_t days; } ta_time_sum;
ta_time_sum ta_iso_add_time(ta_iso_time time, ta_wide duration);
ta_wide ta_iso_epoch_nanoseconds(const ta_iso_date_time *value); /* GetUTCEpochNanoseconds */
ta_iso_date_time ta_iso_from_epoch_nanoseconds(ta_wide nanoseconds);
bool ta_epoch_valid(ta_wide nanoseconds); /* IsValidEpochNanoseconds */

/* CalendarDateAdd for iso8601; false (a RangeError) when out of range or rejected. */
bool ta_iso_date_add(ta_iso_date *date, const ta_date_duration *duration, ta_overflow overflow);
/* CalendarDateUntil for iso8601. */
ta_date_duration ta_iso_date_until(ta_iso_date one, ta_iso_date two, ta_temporal_unit largest);

/* RoundNumberToIncrement on nanoseconds; the increment is positive. */
ta_wide ta_round_wide(ta_wide value, ta_wide increment, ta_rounding_mode mode);
double ta_round_number(double value, double increment, ta_rounding_mode mode);
ta_rounding_mode ta_negate_rounding_mode(ta_rounding_mode mode);
ta_wide ta_round_wide_positive(ta_wide value, ta_wide increment, ta_rounding_mode mode);
/* RoundTime, with the day it carries, and RoundISODateTime. */
ta_time_sum ta_round_time(ta_iso_time time, const ta_rounding *rounding);
ta_iso_date_time ta_round_date_time(const ta_iso_date_time *value, const ta_rounding *rounding);

/* Durations. */
bool ta_duration_valid(const ta_duration *duration);
int ta_duration_sign(const ta_duration *duration);
ta_temporal_unit ta_duration_largest_unit(const ta_duration *duration); /* DefaultTemporalLargestUnit */
bool ta_time_duration_valid(ta_wide time);
ta_internal_duration ta_duration_internal(const ta_duration *duration); /* ToInternalDurationRecord */
ta_internal_duration ta_duration_internal_days(const ta_duration *duration); /* ...With24HourDays */
/* TemporalDurationFromInternal; false when the result is no valid duration. */
bool ta_duration_from_internal(const ta_internal_duration *internal, ta_temporal_unit largest, ta_duration *out);
int ta_internal_sign(const ta_internal_duration *internal);
/* RoundTimeDuration: false when the result exceeds the maximum time duration. */
bool ta_round_time_duration(ta_wide *time, const ta_rounding *rounding);

/* What a difference or a round needs beyond the durations: the start date-time, the destination,
 * the largest unit and the rounding. Without a zone the destination is a local date-time's
 * nanoseconds; zoned, it is an exact time, the origin is local time in the zone (a named one in the
 * state's table), days round as a calendar unit and a time unit within its day, and each bound is
 * the exact time of a wall-clock time in the zone, which must be a valid instant. */
typedef struct {
    ta_iso_date_time origin;
    ta_wide destination;
    ta_temporal_unit largest;
    ta_rounding rounding;
    bool zoned;
    const ta_tinyscript_executor *state;
    ta_time_zone zone;
    ta_wide origin_epoch; /* zoned: the origin's instant, which a zero offset from it keeps */
    uint8_t calendar; /* the calendar whose years and months the date units count (TA_CALENDAR_ID_*) */
} ta_relative_rounding;
/* DifferenceISODateTime from the settings' origin to two, in their calendar and up to their largest unit. */
ta_internal_duration ta_iso_date_time_difference(const ta_relative_rounding *settings, const ta_iso_date_time *two);
/* RoundRelativeDuration, without a time zone; total receives the unrounded value in the smallest
 * unit when not NULL. False: a RangeError. */
bool ta_round_relative(ta_internal_duration *duration, const ta_relative_rounding *relative, double *total);
/* TotalRelativeDuration of a difference in the relative's largest unit. False: a RangeError. */
bool ta_total_relative(const ta_internal_duration *difference, const ta_relative_rounding *relative, double *total);
/* DifferencePlainDateTimeWithRounding, from the settings' origin to two (no zone). */
bool ta_date_time_difference_rounded(const ta_iso_date_time *two, const ta_relative_rounding *settings, ta_internal_duration *out);
/* DifferencePlainDateTimeWithTotal, from the settings' origin to two, in the settings' largest unit (no zone). */
bool ta_date_time_difference_total(const ta_iso_date_time *two, const ta_relative_rounding *settings, double *total);

/* --- builtin-temporal-text.c ----------------------------------------------------------------- */

/* What an ISO 8601 string held (RFC 9557's annotations included). */
typedef enum { TA_PARSED_ZONE_NONE, TA_PARSED_ZONE_UTC, TA_PARSED_ZONE_OFFSET, TA_PARSED_ZONE_ETC, TA_PARSED_ZONE_NAMED } ta_parsed_zone;
typedef struct {
    ta_iso_date date;
    ta_iso_time time;
    bool has_time, utc, has_offset, offset_sub_minute;
    int64_t offset; /* the offset's nanoseconds */
    uint8_t zone; /* ta_parsed_zone: the time zone annotation */
    int32_t zone_minutes; /* an offset or Etc/GMT annotation's minutes */
    uint32_t zone_start, zone_length; /* a named annotation's units */
    uint8_t calendar; /* the first u-ca annotation's calendar (ta_calendar_id), iso8601 without one */
    bool calendar_unknown; /* a u-ca annotation naming no calendar */
} ta_iso_parse;

typedef enum { TA_PARSE_DATE_TIME, TA_PARSE_TIME, TA_PARSE_YEAR_MONTH, TA_PARSE_MONTH_DAY, TA_PARSE_INSTANT,
               TA_PARSE_ZONED } ta_parse_goal;
/* The string's units (UTF-16LE) read as the goal's production; false: no such string. */
bool ta_iso_parse_text(ta_bytes units, ta_parse_goal goal, ta_iso_parse *out);
/* An ISO 8601 duration string; false: none. */
bool ta_iso_parse_duration(ta_bytes units, ta_duration *out);
/* An offset string (±HH:MM[:SS[.fff]] and the basic forms), in nanoseconds. */
bool ta_iso_parse_offset(ta_bytes units, int64_t *nanoseconds);
/* A time zone identifier: UTC, an offset of whole minutes or an Etc/GMT zone; NAMED with the name's
 * units in the parse for any other name the grammar takes, NONE for text it does not. */
ta_parsed_zone ta_iso_parse_zone_name(ta_bytes units, ta_time_zone *zone, ta_iso_parse *parsed);
/* The time zone of a parse whose annotation is not a named zone (UTC when it has none). */
ta_time_zone ta_iso_zone_of(const ta_iso_parse *parsed);
/* The calendar (ta_calendar_id, intl-calendar.h) a calendar identifier's units name, in any case;
 * false for none. */
bool ta_iso_calendar_of(ta_bytes units, uint8_t *calendar);

/* Text the formatters write: at most a few dozen characters. */
typedef struct { char characters[160]; uint32_t length; } ta_temporal_text;
void ta_text_put(ta_temporal_text *text, const char *ascii);
void ta_text_digits(ta_temporal_text *text, int64_t value, unsigned width);
void ta_format_date(ta_temporal_text *text, ta_iso_date date);
void ta_format_year(ta_temporal_text *text, int64_t year);
/* A time; precision is the fractional digits (0 to 9), -1 for auto, -2 to stop at minutes. */
void ta_format_time(ta_temporal_text *text, ta_iso_time time, int precision);
void ta_format_offset(ta_temporal_text *text, int64_t nanoseconds, bool exact);
/* TemporalDurationToString; precision as ta_format_time. */
void ta_format_duration(ta_temporal_text *text, const ta_duration *duration, int precision);

/* --- builtin-temporal.c and builtin-temporal-types.c: objects and arguments ---------------------- */

/* A Temporal object's internal slots, in its box (ta_temporal_box): the kind, the calendar
 * (ta_calendar_id: 0, iso8601, for a kind without one), a zoned date-time's zone, and a
 * duration's fields, an exact time, or a plain date and time (a year-month's reference day, a
 * month-day's reference year, a time's date unused). */
typedef struct {
    uint8_t kind, calendar;
    ta_time_zone zone;
    union {
        ta_duration duration;
        ta_wide epoch;
        struct { ta_iso_date date; ta_iso_time time; } plain;
    } value;
} ta_temporal_slots;

/* The slots of a value that is a Temporal object of the kind (0: any kind), else NULL. */
ta_temporal_slots *ta_temporal_at(const ta_tinyscript_executor *state, ta_binary64 value, ta_temporal_kind kind);
/* A new object with the slots, its prototype from new_target (undefined: the kind's constructor), pushed. */
bool ta_temporal_object(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 new_target);
bool ta_temporal_duration_object(ta_tinyscript_executor *state, const ta_duration *duration, ta_binary64 new_target);
bool ta_temporal_to_duration(ta_tinyscript_executor *state, ta_binary64 item, ta_duration *duration);

/* A property read by its ASCII name; a getter is refused, as a native calls no guest code. */
typedef struct { ta_binary64 object; const char *name; } ta_temporal_property;
bool ta_temporal_get(ta_tinyscript_executor *state, ta_temporal_property property, ta_binary64 *value);
bool ta_temporal_range_error(ta_tinyscript_executor *state, const char *message);
bool ta_temporal_type_error(ta_tinyscript_executor *state, const char *message);
bool ta_temporal_number(ta_tinyscript_executor *state, ta_binary64 value, double *number);
bool ta_temporal_integer(ta_tinyscript_executor *state, ta_binary64 value, double *integer); /* ToIntegerWithTruncation */
bool ta_temporal_integral(ta_tinyscript_executor *state, ta_binary64 value, double *integer); /* ToIntegerIfIntegral */
bool ta_temporal_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string);
bool ta_temporal_units(ta_tinyscript_executor *state, ta_binary64 string, ta_bytes *units);
/* A data property on a new record (an options bag made from a string, the Temporal namespace). */
typedef struct { double handle; const char *name; } ta_temporal_field;
bool ta_temporal_named_field(ta_tinyscript_executor *state, ta_temporal_field field, ta_binary64 value);
bool ta_temporal_push_text(ta_tinyscript_executor *state, const ta_temporal_text *text);

/* Options: GetOptionsObject, then GetOption for a string among choices (NULL-terminated). */
bool ta_temporal_options(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *options);
typedef struct { ta_binary64 options; const char *name; const char *const *choices; int fallback; } ta_option_request;
bool ta_temporal_option(ta_tinyscript_executor *state, const ta_option_request *request, int *choice);
typedef struct { ta_binary64 options; ta_rounding_mode fallback; } ta_rounding_request;
bool ta_temporal_rounding_mode(ta_tinyscript_executor *state, ta_rounding_request request, ta_rounding_mode *mode);
bool ta_temporal_overflow(ta_tinyscript_executor *state, ta_binary64 options, ta_overflow *overflow);
bool ta_temporal_increment(ta_tinyscript_executor *state, ta_binary64 options, double *increment);
bool ta_temporal_digits(ta_tinyscript_executor *state, ta_binary64 options, int *digits); /* -1: auto */
typedef enum { TA_UNITS_DATE, TA_UNITS_TIME, TA_UNITS_DATE_TIME, TA_UNITS_TIME_DAY } ta_unit_group;
typedef struct { ta_binary64 options; const char *name; uint8_t group; ta_temporal_unit fallback; bool allow_auto, required; } ta_unit_request;
bool ta_temporal_unit_option(ta_tinyscript_executor *state, const ta_unit_request *request, ta_temporal_unit *unit);
/* ToSecondsStringPrecisionRecord: the digits (as ta_format_time takes them), unit and increment. */
typedef struct { int digits; ta_temporal_unit unit; double increment; } ta_precision;
ta_precision ta_temporal_precision(ta_temporal_unit smallest, int digits);
/* ValidateTemporalRoundingIncrement: the increment divides the dividend, below it or up to it (inclusive). */
typedef struct { double increment, dividend; bool inclusive; } ta_increment_check;
bool ta_temporal_validate_increment(ta_tinyscript_executor *state, ta_increment_check check);
/* GetDifferenceSettings. */
typedef struct {
    ta_binary64 options;
    uint8_t group;
    ta_temporal_unit smallest_allowed, fallback_smallest, default_largest;
    bool since;
} ta_difference_request;
typedef struct { ta_temporal_unit largest; ta_rounding rounding; } ta_difference_settings;
bool ta_temporal_difference_settings(ta_tinyscript_executor *state, const ta_difference_request *request, ta_difference_settings *settings);

/* A relativeTo option: none, a plain date, or a zoned date-time, and its calendar. */
typedef enum { TA_RELATIVE_NONE, TA_RELATIVE_PLAIN, TA_RELATIVE_ZONED } ta_relative_kind;
typedef struct { uint8_t kind; ta_iso_date date; ta_wide epoch; ta_time_zone zone; uint8_t calendar; } ta_relative_to;
bool ta_temporal_relative_to(ta_tinyscript_executor *state, ta_binary64 options, ta_relative_to *relative);

/* ToTemporalTimeZoneIdentifier. */
bool ta_temporal_zone(ta_tinyscript_executor *state, ta_binary64 value, ta_time_zone *zone);

/* --- builtin-temporal-zone.c ------------------------------------------------------------------ */

extern const char *const ta_utc_names[]; /* NULL-terminated */
/* GetOffsetNanosecondsFor, and GetISODateTimeFor: the local date-time of an exact time. */
int64_t ta_zone_offset_at(const ta_tinyscript_executor *state, ta_time_zone zone, ta_wide epoch);
ta_iso_date_time ta_temporal_local(const ta_tinyscript_executor *state, ta_time_zone zone, ta_wide epoch);
typedef enum { TA_DISAMBIGUATE_COMPATIBLE, TA_DISAMBIGUATE_EARLIER, TA_DISAMBIGUATE_LATER, TA_DISAMBIGUATE_REJECT } ta_disambiguation;
/* A wall-clock time in a zone, and how an ambiguous or skipped one is resolved. */
typedef struct { ta_time_zone zone; ta_iso_date_time local; uint8_t disambiguation; } ta_zone_query;
/* GetPossibleEpochNanoseconds: the instants with that wall-clock time, ascending (none when it is
 * skipped, two when it repeats). */
typedef struct { ta_wide epochs[4]; unsigned count; } ta_zone_candidates;
void ta_zone_possible(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_zone_candidates *out);
/* GetEpochNanosecondsFor; false (a RangeError for the caller) when rejected or out of range. */
bool ta_zone_epoch_for(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_wide *epoch);
/* GetStartOfDay of the query's date; false when it is no valid instant. */
bool ta_zone_start_of_day(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_wide *epoch);
/* GetNamedTimeZoneNextTransition or ...PreviousTransition: false when there is none. */
typedef struct { ta_time_zone zone; ta_wide epoch; bool next; } ta_zone_transition_query;
bool ta_zone_transition(const ta_tinyscript_executor *state, const ta_zone_transition_query *query, ta_wide *found);
/* TimeZoneEquals. */
bool ta_zone_equal(const ta_tinyscript_executor *state, ta_time_zone one, ta_time_zone two);
/* The zone's identifier as timeZoneId gives it. */
void ta_format_zone(const ta_tinyscript_executor *state, ta_temporal_text *text, ta_time_zone zone);
/* A named zone (ASCII), or a UTC alias: asks the host for its rules when the session has not, the
 * request journaled (d-native-coercion-replay); a RangeError when the host does not know it. */
bool ta_temporal_named_zone(ta_tinyscript_executor *state, ta_bytes name, ta_time_zone *zone);
/* DifferenceZonedDateTimeWithRounding from one to two in the zone, or with total set
 * DifferenceZonedDateTimeWithTotal in the rounding's unit; false: a RangeError. */
typedef struct { ta_wide one, two; ta_time_zone zone; ta_temporal_unit largest; ta_rounding rounding; double *total; uint8_t calendar; } ta_zoned_difference;
bool ta_zoned_difference_rounded(const ta_tinyscript_executor *state, const ta_zoned_difference *request, ta_internal_duration *out);
/* AddZonedDateTime; false when out of range or rejected (a RangeError). */
typedef struct { ta_time_zone zone; const ta_internal_duration *duration; ta_overflow overflow; uint8_t calendar; } ta_zoned_addition;
bool ta_zoned_add(const ta_tinyscript_executor *state, const ta_zoned_addition *addition, ta_wide *epoch);

/* builtin-temporal-types.c: the methods and constructors of every type but Duration. */
bool ta_temporal_type_method(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_temporal_kind kind);
bool ta_temporal_type_construct(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_temporal_kind kind);
bool ta_temporal_date_instant(ta_tinyscript_executor *state, ta_binary64 receiver); /* Date.prototype.toTemporalInstant */

#endif
