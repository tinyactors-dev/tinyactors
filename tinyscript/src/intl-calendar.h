/* The calendars Temporal and Intl.DateTimeFormat count dates in besides ISO 8601 (ECMA-402's
 * calendar types, intl-calendar.c): their months, month codes, eras and the day a date of theirs
 * is, by arithmetic for the rule-based ones; chinese, dangi and islamic-umalqura read a table of
 * years the host gives (intl.calendarData), or an arithmetic approximation without one. */
#ifndef TA_TINYSCRIPT_INTL_CALENDAR_H
#define TA_TINYSCRIPT_INTL_CALENDAR_H

#include "temporal.h"

/* The calendars, in the order of their identifiers (iso8601 first, as Temporal names it). */
typedef enum { TA_CALENDAR_ID_ISO8601, TA_CALENDAR_ID_BUDDHIST, TA_CALENDAR_ID_CHINESE, TA_CALENDAR_ID_COPTIC, TA_CALENDAR_ID_DANGI,
               TA_CALENDAR_ID_ETHIOAA, TA_CALENDAR_ID_ETHIOPIC, TA_CALENDAR_ID_GREGORY, TA_CALENDAR_ID_HEBREW, TA_CALENDAR_ID_INDIAN,
               TA_CALENDAR_ID_ISLAMIC_CIVIL, TA_CALENDAR_ID_ISLAMIC_TBLA, TA_CALENDAR_ID_ISLAMIC_UMALQURA, TA_CALENDAR_ID_JAPANESE,
               TA_CALENDAR_ID_PERSIAN, TA_CALENDAR_ID_ROC, TA_CALENDAR_ID_COUNT } ta_calendar_id;

/* A calendar and, for one whose years come from a table, the host's table (the intl.calendarData
 * reply): its first year, that year's first day (days from 1970-01-01), and a number a year (the
 * reply's array's elements, each a whole number below 2^17), each month's length (bit i set: month
 * i + 1 has 30 days) and the leap month's ordinal (bits 13 to 16; 0 for none); no years when there
 * is none. */
typedef struct { ta_calendar_id id; int64_t first_year, first_day; const uint64_t *years; uint32_t count; } ta_calendar;

/* A month code as a number: M01 to M13, and 100 more for a leap month (M05L is 105). */
enum { TA_CALENDAR_LEAP_CODE = 100 };

/* A date in a calendar: its year (the arithmetic year Temporal's year getter gives), its month's
 * ordinal in the year, its month code and its day. */
typedef struct { int64_t year; int32_t month, code, day; } ta_calendar_date;

/* A calendar identifier (ASCII, any case): its calendar, the aliases (islamicc,
 * ethiopic-amete-alem) included; false for one Temporal does not take. */
bool ta_calendar_named(ta_bytes name, ta_calendar_id *id);
const char *ta_calendar_name(ta_calendar_id id);
/* Whether the calendar's years come from a host table. */
bool ta_calendar_tabled(ta_calendar_id id);

/* The date of an ISO date, and the ISO date of a calendar date whose month and day are valid. */
ta_calendar_date ta_calendar_from_iso(const ta_calendar *calendar, ta_iso_date date);
ta_iso_date ta_calendar_to_iso(const ta_calendar *calendar, const ta_calendar_date *date);

int32_t ta_calendar_months_in_year(const ta_calendar *calendar, int64_t year);
/* The days of a month, by its ordinal (1 to the year's months). */
typedef struct { int64_t year; int32_t month; } ta_calendar_month;
int32_t ta_calendar_days_in_month(const ta_calendar *calendar, ta_calendar_month month);
int32_t ta_calendar_days_in_year(const ta_calendar *calendar, int64_t year);
bool ta_calendar_leap_year(const ta_calendar *calendar, int64_t year);
/* The code of a month of a year, by its ordinal. */
int32_t ta_calendar_code_of(const ta_calendar *calendar, ta_calendar_month month);
/* Whether the calendar has the month code in some year (ParseMonthCode's codes it can take). */
bool ta_calendar_code_valid(ta_calendar_id id, int32_t code);
/* The ordinal of a month code in a year: 0 when that year lacks it and constrain is false;
 * constrained, a leap month the year lacks is the month it follows (M05L is M06 in a Hebrew
 * common year, Adar), as CalendarResolveFields does. */
typedef struct { int64_t year; int32_t code; bool constrain; } ta_calendar_code_query;
int32_t ta_calendar_month_of_code(const ta_calendar *calendar, const ta_calendar_code_query *query);

/* A date's era and year of the era; false when the calendar has no eras (chinese, dangi). */
typedef struct { const char *era; int64_t year; } ta_calendar_era;
bool ta_calendar_era_of(const ta_calendar *calendar, const ta_calendar_date *date, ta_calendar_era *era);
bool ta_calendar_has_eras(ta_calendar_id id);
/* The year of an era code (an alias canonicalized: ad, bc) and a year of it; false for a code
 * the calendar does not have. */
typedef struct { ta_bytes era; int64_t year; } ta_calendar_era_input;
bool ta_calendar_year_of_era(ta_calendar_id id, const ta_calendar_era_input *input, int64_t *year);

/* CalendarDateAdd: ISO arithmetic in the calendars whose months are ISO's; in the others (the Intl
 * era and monthCode proposal's NonISODateAdd) the years added to the date's year, its month code
 * constrained in the year reached (or rejected: false), the months added to its ordinal, the day
 * regulated in that month and the weeks and days added. False out of Temporal's limits. */
typedef struct { const ta_date_duration *duration; ta_overflow overflow; } ta_calendar_addition;
bool ta_calendar_add(const ta_calendar *calendar, const ta_calendar_addition *addition, ta_iso_date *date);
/* CalendarDateUntil: the years and months (NonISODateUntil's) and days from one date to another,
 * or weeks and days, which are ISO's in every calendar. */
typedef struct { ta_iso_date one, two; ta_temporal_unit largest; } ta_calendar_span;
ta_date_duration ta_calendar_until(const ta_calendar *calendar, const ta_calendar_span *span);

#endif
