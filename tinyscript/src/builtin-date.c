/* Built-in Date: time values and their fields, local time through the realm's time-zone table, the
 * constructor, the prototype's methods, parsing and the string forms (ECMA-262 21.4, d-date-policy). */
#include "builtin.h"

enum { TA_MS_PER_SECOND = 1000, TA_MS_PER_MINUTE = 60000, TA_MS_PER_HOUR = 3600000, TA_MS_PER_DAY = 86400000 };
static const double ta_max_time_value = 8.64e15; /* 21.4.1.1: 100,000,000 days either side of the epoch. */
static const char ta_weekday_names[] = "SunMonTueWedThuFriSat";
static const char ta_month_names[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

/* A time value's fields (21.4.1.3 to 21.4.1.14). */
typedef struct { int64_t year; int month, date, weekday, hour, minute, second, millisecond; } ta_date_fields;
/* The arguments of MakeDay and MakeTime, in Date.UTC's order: year, month, date, hours, minutes,
 * seconds, milliseconds. */
typedef struct { double field[7]; } ta_date_parts;

static bool ta_finite(double value) { return value == value && value - value == 0; }
static double ta_truncate(double value) { double integer = ta_round_integral(TA_OP_F64_TRUNC, value); return integer == 0 ? 0 : integer; }
static double ta_floor(double value) { return ta_round_integral(TA_OP_F64_FLOOR, value); }

/* Days from 1970-01-01 to the first of month (1 to 12) of year, in the proleptic Gregorian calendar. */
static int64_t ta_days_from_civil(int64_t year, int month)
{
    year -= month <= 2;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t year_of_era = year - era * 400;
    int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5;
    return era * 146097 + year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year - 719468;
}

/* The fields of a finite, integral time value. */
static ta_date_fields ta_date_split(double time)
{
    int64_t value = (int64_t)time, day = value / TA_MS_PER_DAY, within = value % TA_MS_PER_DAY;
    if (within < 0) {
        within += TA_MS_PER_DAY;
        --day;
    }
    ta_date_fields fields = {.weekday = (int)(((day + 4) % 7 + 7) % 7)};
    int64_t shifted = day + 719468;
    int64_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    int64_t day_of_era = shifted - era * 146097;
    int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    int64_t month_index = (5 * day_of_year + 2) / 153;
    fields.date = (int)(day_of_year - (153 * month_index + 2) / 5 + 1);
    fields.month = (int)(month_index < 10 ? month_index + 2 : month_index - 10); /* 0 is January. */
    fields.year = year_of_era + era * 400 + (fields.month <= 1);
    fields.hour = (int)(within / TA_MS_PER_HOUR);
    fields.minute = (int)(within / TA_MS_PER_MINUTE % 60);
    fields.second = (int)(within / TA_MS_PER_SECOND % 60);
    fields.millisecond = (int)(within % TA_MS_PER_SECOND);
    return fields;
}

/* MakeDay, MakeTime and MakeDate (21.4.1.28 to 21.4.1.30) of the parts. */
static double ta_make_date(const ta_date_parts *parts)
{
    for (unsigned index = 0; index < 7; ++index)
        if (!ta_finite(parts->field[index])) return ta_binary64_nan();
    double year = ta_truncate(parts->field[0]), month = ta_truncate(parts->field[1]);
    double whole_year = year + ta_floor(month / 12);
    /* Past a billion years the day count leaves int64's exact range; the time value is far out of range. */
    if (!(whole_year >= -1e9 && whole_year <= 1e9)) return ta_binary64_nan();
    double month_in_year = month - ta_floor(month / 12) * 12;
    double day = (double)ta_days_from_civil((int64_t)whole_year, (int)month_in_year + 1) + ta_truncate(parts->field[2]) - 1;
    double time = ((ta_truncate(parts->field[3]) * (double)TA_MS_PER_HOUR + ta_truncate(parts->field[4]) * (double)TA_MS_PER_MINUTE) +
                   ta_truncate(parts->field[5]) * (double)TA_MS_PER_SECOND) + ta_truncate(parts->field[6]);
    double value = day * (double)TA_MS_PER_DAY + time;
    return ta_finite(value) ? value : ta_binary64_nan();
}

/* TimeClip (21.4.1.31). */
static double ta_time_clip(double time)
{
    if (!ta_finite(time) || time > ta_max_time_value || time < -ta_max_time_value) return ta_binary64_nan();
    return ta_truncate(time);
}

/* The offset in milliseconds local time is ahead of UTC at a UTC time value. */
static double ta_offset_at(const ta_tinyscript_time_zone *zone, double time)
{
    uint32_t low = 0, high = zone->count;
    while (low < high) { /* The first transition after time. */
        uint32_t middle = low + (high - low) / 2;
        if ((double)zone->transitions[middle].instant <= time) low = middle + 1;
        else high = middle;
    }
    return low ? zone->transitions[low - 1].offset : zone->initial_offset;
}

/* LocalTime (21.4.1.25). */
static double ta_local_time(const ta_tinyscript_time_zone *zone, double time)
{
    return time + ta_offset_at(zone, time);
}

/* UTC (21.4.1.26): a local time in a gap or an overlap takes the offset before the transition. */
static double ta_utc_time(const ta_tinyscript_time_zone *zone, double local)
{
    if (!ta_finite(local)) return ta_binary64_nan();
    double offset = zone->initial_offset;
    for (uint32_t index = 0; index < zone->count; ++index) {
        double after = zone->transitions[index].offset;
        if (local < (double)zone->transitions[index].instant + (offset > after ? offset : after)) break;
        offset = after;
    }
    return local - offset;
}

/* The parts of a time value's fields, to replace some of them (the setters). */
static ta_date_parts ta_date_parts_of(double time)
{
    ta_date_fields fields = ta_date_split(time);
    return (ta_date_parts){{(double)fields.year, fields.month, fields.date, fields.hour, fields.minute, fields.second,
                            fields.millisecond}};
}

/* Text of the string forms, at most a few dozen characters. */
typedef struct { char characters[64]; uint32_t length; } ta_date_text;

static void ta_date_put(ta_date_text *text, ta_bytes part)
{
    for (size_t index = 0; index < part.length && text->length < sizeof text->characters; ++index)
        text->characters[text->length++] = (char)part.data[index];
}

static void ta_date_put_name(ta_date_text *text, const char *names, int index)
{
    ta_date_put(text, (ta_bytes){(const uint8_t *)names + 3 * index, 3});
}

/* A non-negative number in decimal, zero-padded to width digits. */
static void ta_date_put_digits(ta_date_text *text, int64_t value, unsigned width)
{
    uint8_t digits[20];
    unsigned count = 0;
    do {
        digits[sizeof digits - 1 - count++] = (uint8_t)('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof digits);
    while (count < width && count < sizeof digits) digits[sizeof digits - 1 - count++] = '0';
    ta_date_put(text, (ta_bytes){digits + sizeof digits - count, count});
}

/* A year as the string forms write it: a minus sign below zero, at least four digits. */
static void ta_date_put_year(ta_date_text *text, int64_t year)
{
    if (year < 0) ta_date_put(text, ta_text("-"));
    ta_date_put_digits(text, year < 0 ? -year : year, 4);
}

static void ta_date_put_clock(ta_date_text *text, const ta_date_fields *fields)
{
    ta_date_put_digits(text, fields->hour, 2);
    ta_date_put(text, ta_text(":"));
    ta_date_put_digits(text, fields->minute, 2);
    ta_date_put(text, ta_text(":"));
    ta_date_put_digits(text, fields->second, 2);
}

/* What a string form writes: which parts (TA_DATE_PART_*), of which time value. */
typedef struct { double time; unsigned parts; ta_tinyscript_time_zone zone; } ta_date_format;

/* toString, toDateString, toTimeString, toUTCString and toISOString (21.4.4.41 and its helpers) of a
 * valid time value. */
static ta_date_text ta_date_format_text(const ta_date_format *format)
{
    ta_date_text text = {.length = 0};
    if (format->parts & (TA_DATE_PART_UTC | TA_DATE_PART_ISO)) {
        ta_date_fields fields = ta_date_split(format->time);
        if (format->parts & TA_DATE_PART_ISO) {
            if (fields.year < 0 || fields.year > 9999) ta_date_put(&text, ta_text(fields.year < 0 ? "-" : "+"));
            ta_date_put_digits(&text, fields.year < 0 ? -fields.year : fields.year,
                               fields.year < 0 || fields.year > 9999 ? 6 : 4);
            ta_date_put(&text, ta_text("-"));
            ta_date_put_digits(&text, fields.month + 1, 2);
            ta_date_put(&text, ta_text("-"));
            ta_date_put_digits(&text, fields.date, 2);
            ta_date_put(&text, ta_text("T"));
            ta_date_put_clock(&text, &fields);
            ta_date_put(&text, ta_text("."));
            ta_date_put_digits(&text, fields.millisecond, 3);
            ta_date_put(&text, ta_text("Z"));
            return text;
        }
        ta_date_put_name(&text, ta_weekday_names, fields.weekday);
        ta_date_put(&text, ta_text(", "));
        ta_date_put_digits(&text, fields.date, 2);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_name(&text, ta_month_names, fields.month);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_year(&text, fields.year);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_clock(&text, &fields);
        ta_date_put(&text, ta_text(" GMT"));
        return text;
    }
    double offset = ta_offset_at(&format->zone, format->time);
    ta_date_fields fields = ta_date_split(format->time + offset);
    if (format->parts & TA_DATE_PART_DATE) {
        ta_date_put_name(&text, ta_weekday_names, fields.weekday);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_name(&text, ta_month_names, fields.month);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_digits(&text, fields.date, 2);
        ta_date_put(&text, ta_text(" "));
        ta_date_put_year(&text, fields.year);
        if (format->parts & TA_DATE_PART_TIME) ta_date_put(&text, ta_text(" "));
    }
    if (format->parts & TA_DATE_PART_TIME) {
        ta_date_put_clock(&text, &fields);
        /* TimeZoneString (21.4.4.41.3): no parenthesised name, since Tinyscript keeps none. */
        ta_date_put(&text, ta_text(offset < 0 ? " GMT-" : " GMT+"));
        int64_t minutes = (int64_t)(offset < 0 ? -offset : offset) / TA_MS_PER_MINUTE;
        ta_date_put_digits(&text, minutes / 60, 2);
        ta_date_put_digits(&text, minutes % 60, 2);
    }
    return text;
}

bool ta_date_string(ta_tinyscript_executor *state, double time, unsigned parts)
{
    if (time != time) return ta_ascii_value(state, ta_text("Invalid Date"));
    ta_date_format format = {time, parts, ta_realm_time_zone(state)};
    ta_date_text text = ta_date_format_text(&format);
    return ta_ascii_value(state, (ta_bytes){(const uint8_t *)text.characters, text.length});
}

/* Parsing (21.4.3.2, d-date-policy): the date time string format (21.4.1.32), which toISOString
 * writes, and the forms toString and toUTCString write; any other string is NaN. A cursor over the
 * string's ASCII characters. */
typedef struct { const char *characters; uint32_t length, at; } ta_date_cursor;

static bool ta_date_take(ta_date_cursor *cursor, char expected)
{
    if (cursor->at >= cursor->length || cursor->characters[cursor->at] != expected) return false;
    ++cursor->at;
    return true;
}

/* At least `least` and at most `most` decimal digits. */
typedef struct { unsigned least, most; } ta_digit_count;
static bool ta_date_digits(ta_date_cursor *cursor, ta_digit_count count, int64_t *value)
{
    unsigned taken = 0;
    *value = 0;
    while (taken < count.most && cursor->at < cursor->length && cursor->characters[cursor->at] >= '0' &&
           cursor->characters[cursor->at] <= '9') {
        *value = *value * 10 + (cursor->characters[cursor->at++] - '0');
        ++taken;
    }
    return taken >= count.least;
}

static int ta_date_name(ta_date_cursor *cursor, const char *names, int count)
{
    if (cursor->at > cursor->length || cursor->length - cursor->at < 3) return -1;
    for (int index = 0; index < count; ++index) {
        const char *name = names + 3 * index;
        if (cursor->characters[cursor->at] == name[0] && cursor->characters[cursor->at + 1] == name[1] &&
            cursor->characters[cursor->at + 2] == name[2]) {
            cursor->at += 3;
            return index;
        }
    }
    return -1;
}

static int ta_days_in_month(int64_t year, int month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return month == 1 && leap ? 29 : days[month];
}

/* Whether a parsed time is local, UTC, or carries its offset in minutes. */
typedef struct { ta_date_parts parts; bool local; double offset; } ta_date_reading;

/* The times the parser reads: 21.4.1.32's (HH:mm, HH:mm:ss or HH:mm:ss.sss) or the one toString and
 * toUTCString write (HH:mm:ss). */
typedef enum { TA_DATE_CLOCK_ISO, TA_DATE_CLOCK_TEXT } ta_date_clock_form;

/* A time of the form; the parts' hour to millisecond. */
static bool ta_date_clock(ta_date_cursor *cursor, ta_date_reading *reading, ta_date_clock_form form)
{
    int64_t hour, minute, second = 0, fraction = 0;
    if (!ta_date_digits(cursor, (ta_digit_count){2, 2}, &hour) || !ta_date_take(cursor, ':') ||
        !ta_date_digits(cursor, (ta_digit_count){2, 2}, &minute)) return false;
    if (ta_date_take(cursor, ':')) {
        if (!ta_date_digits(cursor, (ta_digit_count){2, 2}, &second)) return false;
        if (form == TA_DATE_CLOCK_ISO && ta_date_take(cursor, '.') &&
            !ta_date_digits(cursor, (ta_digit_count){3, 3}, &fraction)) return false;
    } else if (form == TA_DATE_CLOCK_TEXT) return false;
    if (minute > 59 || second > 59 || hour > 24 || (hour == 24 && (minute || second || fraction))) return false;
    reading->parts.field[3] = (double)hour;
    reading->parts.field[4] = (double)minute;
    reading->parts.field[5] = (double)second;
    reading->parts.field[6] = (double)fraction;
    return true;
}

static bool ta_date_valid_day(const ta_date_reading *reading)
{
    int64_t year = (int64_t)reading->parts.field[0];
    int month = (int)reading->parts.field[1];
    return month >= 0 && month < 12 && reading->parts.field[2] >= 1 && reading->parts.field[2] <= ta_days_in_month(year, month);
}

/* The date time string format (21.4.1.32): a date-only form is UTC, a date-time form without an
 * offset local time. */
static bool ta_date_read_iso(ta_date_cursor *cursor, ta_date_reading *reading)
{
    int64_t year, month = 1, day = 1;
    if (cursor->at < cursor->length && (cursor->characters[cursor->at] == '+' || cursor->characters[cursor->at] == '-')) {
        bool negative = cursor->characters[cursor->at++] == '-';
        if (!ta_date_digits(cursor, (ta_digit_count){6, 6}, &year) || (negative && !year)) return false;
        if (negative) year = -year;
    } else if (!ta_date_digits(cursor, (ta_digit_count){4, 4}, &year)) return false;
    if (ta_date_take(cursor, '-')) {
        if (!ta_date_digits(cursor, (ta_digit_count){2, 2}, &month)) return false;
        if (ta_date_take(cursor, '-') && !ta_date_digits(cursor, (ta_digit_count){2, 2}, &day)) return false;
    }
    reading->parts = (ta_date_parts){{(double)year, (double)(month - 1), (double)day, 0, 0, 0, 0}};
    reading->local = false;
    if (ta_date_take(cursor, 'T')) {
        if (!ta_date_clock(cursor, reading, TA_DATE_CLOCK_ISO)) return false;
        reading->local = true;
        if (ta_date_take(cursor, 'Z')) reading->local = false;
        else if (cursor->at < cursor->length && (cursor->characters[cursor->at] == '+' || cursor->characters[cursor->at] == '-')) {
            bool negative = cursor->characters[cursor->at++] == '-';
            int64_t hours, minutes;
            if (!ta_date_digits(cursor, (ta_digit_count){2, 2}, &hours) || !ta_date_take(cursor, ':') ||
                !ta_date_digits(cursor, (ta_digit_count){2, 2}, &minutes) || hours > 23 || minutes > 59) return false;
            reading->local = false;
            reading->offset = (double)((negative ? -1 : 1) * (hours * 60 + minutes));
        }
    }
    return cursor->at == cursor->length && ta_date_valid_day(reading);
}

/* A date and a local time joined by a space, YYYY-M-D H:m[:s[.sss]], whose month, day, hour, minute
 * and second have one or two digits, as V8 and SpiderMonkey read it: local time. The year is the
 * ISO form's; there is no offset, and the fraction has three digits, as in the ISO form. */
static bool ta_date_read_spaced(ta_date_cursor *cursor, ta_date_reading *reading)
{
    int64_t year, month, day, hour, minute, second = 0, fraction = 0;
    static const ta_digit_count part = {1, 2};
    if (cursor->at < cursor->length && (cursor->characters[cursor->at] == '+' || cursor->characters[cursor->at] == '-')) {
        bool negative = cursor->characters[cursor->at++] == '-';
        if (!ta_date_digits(cursor, (ta_digit_count){6, 6}, &year) || (negative && !year)) return false;
        if (negative) year = -year;
    } else if (!ta_date_digits(cursor, (ta_digit_count){4, 4}, &year)) return false;
    if (!ta_date_take(cursor, '-') || !ta_date_digits(cursor, part, &month) || !ta_date_take(cursor, '-') ||
        !ta_date_digits(cursor, part, &day) || !ta_date_take(cursor, ' ') || !ta_date_digits(cursor, part, &hour) ||
        !ta_date_take(cursor, ':') || !ta_date_digits(cursor, part, &minute)) return false;
    if (ta_date_take(cursor, ':')) {
        if (!ta_date_digits(cursor, part, &second)) return false;
        if (ta_date_take(cursor, '.') && !ta_date_digits(cursor, (ta_digit_count){3, 3}, &fraction)) return false;
    }
    if (cursor->at != cursor->length || minute > 59 || second > 59 || hour > 24 || (hour == 24 && (minute || second || fraction)))
        return false;
    reading->parts = (ta_date_parts){{(double)year, (double)(month - 1), (double)day, (double)hour, (double)minute, (double)second,
        (double)fraction}};
    reading->local = true;
    return ta_date_valid_day(reading);
}

/* A year as toString and toUTCString write it: an optional minus sign and at least four digits. */
static bool ta_date_read_year(ta_date_cursor *cursor, double *year)
{
    bool negative = ta_date_take(cursor, '-');
    int64_t value;
    if (!ta_date_digits(cursor, (ta_digit_count){4, 9}, &value)) return false;
    *year = negative ? -(double)value : (double)value;
    return true;
}

/* Www Mmm DD YYYY HH:mm:ss GMT+hhmm, which toString writes, or Www, DD Mmm YYYY HH:mm:ss GMT, which
 * toUTCString writes: every part present, no zone name (d-date-policy). */
static bool ta_date_read_text(ta_date_cursor *cursor, ta_date_reading *reading)
{
    if (ta_date_name(cursor, ta_weekday_names, 7) < 0) return false;
    int64_t day;
    int month;
    bool utc = ta_date_take(cursor, ',');
    if (!ta_date_take(cursor, ' ')) return false;
    if (utc) {
        if (!ta_date_digits(cursor, (ta_digit_count){2, 2}, &day) || !ta_date_take(cursor, ' ') ||
            (month = ta_date_name(cursor, ta_month_names, 12)) < 0) return false;
    } else if ((month = ta_date_name(cursor, ta_month_names, 12)) < 0 || !ta_date_take(cursor, ' ') ||
               !ta_date_digits(cursor, (ta_digit_count){2, 2}, &day)) return false;
    reading->parts = (ta_date_parts){{0, (double)month, (double)day, 0, 0, 0, 0}};
    reading->local = false;
    if (!ta_date_take(cursor, ' ') || !ta_date_read_year(cursor, &reading->parts.field[0]) || !ta_date_take(cursor, ' ') ||
        !ta_date_clock(cursor, reading, TA_DATE_CLOCK_TEXT) || !ta_date_take(cursor, ' ') ||
        !ta_date_take(cursor, 'G') || !ta_date_take(cursor, 'M') || !ta_date_take(cursor, 'T')) return false;
    if (!utc) {
        bool negative = cursor->at < cursor->length && cursor->characters[cursor->at] == '-';
        int64_t hours, minutes;
        if ((!ta_date_take(cursor, '+') && !ta_date_take(cursor, '-')) ||
            !ta_date_digits(cursor, (ta_digit_count){2, 2}, &hours) ||
            !ta_date_digits(cursor, (ta_digit_count){2, 2}, &minutes) || minutes > 59) return false;
        reading->offset = (double)((negative ? -1 : 1) * (hours * 60 + minutes));
    }
    return cursor->at == cursor->length && ta_date_valid_day(reading);
}

/* Www Mmm DD YYYY, which toDateString writes: local midnight of that day (d-date-parse-own). */
static bool ta_date_read_day(ta_date_cursor *cursor, ta_date_reading *reading)
{
    int64_t day;
    int month;
    if (ta_date_name(cursor, ta_weekday_names, 7) < 0 || !ta_date_take(cursor, ' ') ||
        (month = ta_date_name(cursor, ta_month_names, 12)) < 0 || !ta_date_take(cursor, ' ') ||
        !ta_date_digits(cursor, (ta_digit_count){2, 2}, &day) || !ta_date_take(cursor, ' ')) return false;
    reading->parts = (ta_date_parts){{0, (double)month, (double)day, 0, 0, 0, 0}};
    reading->local = true;
    return ta_date_read_year(cursor, &reading->parts.field[0]) && cursor->at == cursor->length && ta_date_valid_day(reading);
}

/* A bare number between spaces, read as QuickJS-ng and V8 both read it (d-date-parse-own): one or
 * two digits are a month of 2001 (1 to 12), 2000 (0), nothing (13 to 31), or a year of the 2000s
 * (32 to 49) or the 1900s (50 to 99); three digits without a leading zero, or four or more, are a
 * year. Local midnight of the first day. A sign, or three digits with a leading zero, which the two
 * read differently, is no date. */
static bool ta_date_read_number(ta_date_cursor *cursor, ta_date_reading *reading)
{
    while (ta_date_take(cursor, ' ')) {}
    uint32_t first = cursor->at;
    int64_t value;
    if (!ta_date_digits(cursor, (ta_digit_count){1, 9}, &value)) return false;
    uint32_t digits = cursor->at - first;
    while (ta_date_take(cursor, ' ')) {}
    if (cursor->at != cursor->length || (digits == 3 && cursor->characters[first] == '0')) return false;
    int64_t year = value, month = 0;
    if (digits <= 2) {
        if (value >= 13 && value <= 31) return false;
        if (value == 0) year = 2000;
        else if (value <= 12) {
            year = 2001;
            month = value - 1;
        } else year = value < 50 ? 2000 + value : 1900 + value;
    }
    reading->parts = (ta_date_parts){{(double)year, (double)month, 1, 0, 0, 0, 0}};
    reading->local = true;
    return true;
}

/* Date.parse's time value of the string on top of the stack, which it pops. */
static bool ta_date_parse(ta_tinyscript_executor *state, double *time)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_pop(state), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *time = ta_binary64_nan();
    char characters[96];
    uint32_t length = (uint32_t)(view.units.length / 2);
    if (length > sizeof characters) return true;
    for (uint32_t index = 0; index < length; ++index) {
        unsigned unit = view.units.data[2 * index] | (unsigned)view.units.data[2 * index + 1] << 8;
        if (unit > 0x7e) return true;
        characters[index] = (char)unit;
    }
    /* Each form in turn, from the string's start: the ISO form first. */
    static bool (*const readers[])(ta_date_cursor *, ta_date_reading *) = {
        ta_date_read_iso, ta_date_read_spaced, ta_date_read_text, ta_date_read_day, ta_date_read_number};
    ta_date_cursor cursor;
    ta_date_reading reading;
    bool read = false;
    for (size_t index = 0; !read && index < sizeof readers / sizeof readers[0]; ++index) {
        cursor = (ta_date_cursor){characters, length, 0};
        reading = (ta_date_reading){.offset = 0};
        read = readers[index](&cursor, &reading);
    }
    if (!read) return true;
    double local = ta_make_date(&reading.parts);
    ta_tinyscript_time_zone zone = ta_realm_time_zone(state);
    *time = ta_time_clip(reading.local ? ta_utc_time(&zone, local) : local - reading.offset * (double)TA_MS_PER_MINUTE);
    return true;
}

/* A Date's record, or NULL when the value is not a Date (thisTimeValue's test, 21.4.4). */
static ta_boxed_record *ta_date_record(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_DATE) return NULL;
    return (ta_boxed_record *)object->value.ordinary.record;
}

/* ToNumber (7.1.4) of a Date argument: a BigInt is a TypeError, as for unary plus, not Number()'s conversion. */
static bool ta_date_number(ta_tinyscript_executor *state, ta_binary64 value, double *number)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER) {
        *number = value.number;
        return true;
    }
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *number = ta_pop(state);
    return true;
}

/* A new Date with the time value and prototype, pushed. */
static bool ta_new_date(ta_tinyscript_executor *state, double time, ta_binary64 prototype)
{
    ta_binary64 base;
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATE), &base)) return false;
    if (!ta_object_type(ta_tag_kind(prototype.bits))) prototype = base;
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(base)), ta_pack_value(TA_NUMBER, time))) return false;
    double handle = ta_pop(state);
    ta_object *object = ta_handle_slot(state, (uint32_t)handle);
    object->value.ordinary.brand = TA_BRAND_DATE;
    object->value.ordinary.record->prototype = prototype;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_date_from_clock(ta_tinyscript_executor *state, enum ta_date_form form)
{
    if (form == TA_DATE_TEMPORAL) return ta_temporal_from_clock(state);
    double now = ta_pop(state);
    if (form == TA_DATE_TEXT) {
        if (!ta_date_string(state, now, TA_DATE_PART_DATE | TA_DATE_PART_TIME)) return false;
        return true;
    }
    ta_binary64 prototype = form == TA_DATE_SUBCLASS ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0);
    return ta_new_date(state, now, prototype);
}

/* The parts of Date.UTC's and the constructor's arguments, a two-digit year made 1900 plus it. */
static bool ta_date_arguments(ta_tinyscript_executor *state, ta_native_arguments args, double *time)
{
    ta_date_parts parts = {{ta_binary64_nan(), 0, 1, 0, 0, 0, 0}};
    for (uint32_t index = 0; index < args.count && index < 7; ++index)
        if (!ta_date_number(state, args.values[index], &parts.field[index])) return false;
    if (!args.count) parts.field[0] = ta_binary64_nan();
    double year = parts.field[0];
    if (year == year) {
        double integer = ta_truncate(year);
        if (integer >= 0 && integer <= 99) parts.field[0] = 1900 + integer;
    }
    *time = ta_make_date(&parts);
    return true;
}

bool ta_date_construct(ta_tinyscript_executor *state, ta_binary64 new_target, ta_native_arguments args)
{
    bool own = new_target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATE).bits;
    if (!args.count) {
        if (own) return ta_clock_effect(state, TA_DATE_OBJECT);
        /* The new target's prototype, read before the clock (no guest code can see the order: an
         * accessor or a trap is refused), waits on the stack, where the collector sees it. */
        ta_binary64 prototype;
        if (!ta_constructor_prototype(state, new_target, &prototype) || !ta_push_slot(state, prototype)) return false;
        return ta_clock_effect(state, TA_DATE_SUBCLASS);
    }
    double time;
    if (args.count == 1) {
        ta_binary64 value = args.values[0];
        const ta_boxed_record *date = ta_date_record(state, value);
        if (date) time = date->primitive.number;
        else {
            if (!ta_binary_primitive(state, &value, TA_HINT_DEFAULT)) return false;
            if (ta_tag_kind(value.bits) == TA_STRING) {
                if (!ta_push(state, ta_unpack_scalar(value)) || !ta_date_parse(state, &time)) return false;
            } else if (!ta_date_number(state, value, &time)) return false;
        }
    } else {
        if (!ta_date_arguments(state, args, &time)) return false;
        ta_tinyscript_time_zone zone = ta_realm_time_zone(state);
        time = ta_utc_time(&zone, time);
    }
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (!own && !ta_constructor_prototype(state, new_target, &prototype)) return false;
    return ta_new_date(state, ta_time_clip(time), prototype);
}

bool ta_date_primitive(ta_tinyscript_executor *state, const ta_primitive_call *call)
{
    const ta_boxed_record *date = ta_date_record(state, ta_pack_value(TA_RECORD, call->record->identity));
    /* thisTimeValue (21.4.4.41, 21.4.4.44): an object that only inherits Date.prototype is no Date. */
    if (!date) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a Date object.");
    double time = date->primitive.number;
    if ((uint32_t)call->method == TA_NATIVE_PROTO_DATE_VALUEOF) {
        *call->result = ta_pack_value(TA_NUMBER, time);
        return true;
    }
    if (!ta_date_string(state, time, TA_DATE_PART_DATE | TA_DATE_PART_TIME)) return false;
    *call->result = ta_pop_slot(state);
    return true;
}

bool ta_date_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *prototype = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATE)}))
        return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_DATE && id != TA_NATIVE_PROTO_DATE_TOPRIMITIVE &&
            !ta_hidden_field(state, prototype, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
    key.read_only = true;
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_DATE_TOPRIMITIVE)})) return false;
    /* Annex B.2.3.1: toGMTString is the same function object as toUTCString. */
    if (!ta_ascii_value(state, ta_text("toGMTString")) || !ta_property_key(state, ta_pop_slot(state), &key) ||
        !ta_hidden_field(state, prototype, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_DATE_TOUTCSTRING)})) return false;
    return ta_push(state, handle);
}

/* A setter's fields: the first part it sets and how many it may take (21.4.4.20 to 21.4.4.28). */
static const struct { uint8_t first, most; bool utc; } ta_date_setters[] = {
    [TA_NATIVE_PROTO_DATE_SETMILLISECONDS - TA_NATIVE_PROTO_DATE_SETDATE] = {6, 1, false},
    [TA_NATIVE_PROTO_DATE_SETSECONDS - TA_NATIVE_PROTO_DATE_SETDATE] = {5, 2, false},
    [TA_NATIVE_PROTO_DATE_SETMINUTES - TA_NATIVE_PROTO_DATE_SETDATE] = {4, 3, false},
    [TA_NATIVE_PROTO_DATE_SETHOURS - TA_NATIVE_PROTO_DATE_SETDATE] = {3, 4, false},
    [TA_NATIVE_PROTO_DATE_SETDATE - TA_NATIVE_PROTO_DATE_SETDATE] = {2, 1, false},
    [TA_NATIVE_PROTO_DATE_SETMONTH - TA_NATIVE_PROTO_DATE_SETDATE] = {1, 2, false},
    [TA_NATIVE_PROTO_DATE_SETFULLYEAR - TA_NATIVE_PROTO_DATE_SETDATE] = {0, 3, false},
    [TA_NATIVE_PROTO_DATE_SETUTCMILLISECONDS - TA_NATIVE_PROTO_DATE_SETDATE] = {6, 1, true},
    [TA_NATIVE_PROTO_DATE_SETUTCSECONDS - TA_NATIVE_PROTO_DATE_SETDATE] = {5, 2, true},
    [TA_NATIVE_PROTO_DATE_SETUTCMINUTES - TA_NATIVE_PROTO_DATE_SETDATE] = {4, 3, true},
    [TA_NATIVE_PROTO_DATE_SETUTCHOURS - TA_NATIVE_PROTO_DATE_SETDATE] = {3, 4, true},
    [TA_NATIVE_PROTO_DATE_SETUTCDATE - TA_NATIVE_PROTO_DATE_SETDATE] = {2, 1, true},
    [TA_NATIVE_PROTO_DATE_SETUTCMONTH - TA_NATIVE_PROTO_DATE_SETDATE] = {1, 2, true},
    [TA_NATIVE_PROTO_DATE_SETUTCFULLYEAR - TA_NATIVE_PROTO_DATE_SETDATE] = {0, 3, true},
};

/* Replaces the Date's time value and pushes it. */
static bool ta_date_store(ta_tinyscript_executor *state, ta_binary64 receiver, double time)
{
    ta_boxed_record *date = ta_date_record(state, receiver);
    if (!date) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    date = (ta_boxed_record *)ta_writable_record(state, &date->ordinary);
    if (!date) return false;
    date->primitive = ta_pack_value(TA_NUMBER, time);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, time));
}

/* The setters of fields (21.4.4.20 to 21.4.4.28), setTime and Annex B's setYear. */
static bool ta_date_set(ta_tinyscript_executor *state, const ta_native_call *call, double time)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_tinyscript_time_zone zone = ta_realm_time_zone(state);
    double first;
    /* The time value is read before the arguments are converted (21.4.4.20 step 3): a retry after
     * a conversion that set it uses the one read first. */
    if (!ta_replay_snapshot(state, &time)) return false;
    if (!ta_date_number(state, call->args.count ? call->args.values[0] : undefined, &first)) return false;
    if (call->id == TA_NATIVE_PROTO_DATE_SETTIME) return ta_date_store(state, call->receiver, ta_time_clip(first));
    if (call->id == TA_NATIVE_PROTO_DATE_SETYEAR) {
        if (first != first) return ta_date_store(state, call->receiver, first);
        double year = ta_truncate(first);
        ta_date_parts parts = ta_date_parts_of(time != time ? 0 : ta_local_time(&zone, time));
        parts.field[0] = year >= 0 && year <= 99 ? 1900 + year : first;
        return ta_date_store(state, call->receiver, ta_time_clip(ta_utc_time(&zone, ta_make_date(&parts))));
    }
    unsigned setter = call->id - TA_NATIVE_PROTO_DATE_SETDATE;
    unsigned at = ta_date_setters[setter].first, most = ta_date_setters[setter].most;
    bool utc = ta_date_setters[setter].utc;
    double values[4] = {first};
    for (uint32_t index = 1; index < call->args.count && index < most; ++index)
        if (!ta_date_number(state, call->args.values[index], &values[index])) return false;
    if (time != time) {
        if (at) return ta_push_slot(state, ta_pack_value(TA_NUMBER, time));
        time = 0; /* setFullYear and setUTCFullYear start from +0 (21.4.4.21). */
    } else if (!utc) time = ta_local_time(&zone, time);
    ta_date_parts parts = ta_date_parts_of(time);
    for (uint32_t index = 0; index < most && index < (call->args.count ? call->args.count : 1); ++index)
        parts.field[at + index] = values[index];
    double made = ta_make_date(&parts);
    return ta_date_store(state, call->receiver, ta_time_clip(utc ? made : ta_utc_time(&zone, made)));
}

/* Date.prototype.toJSON (21.4.4.37): toISOString unless the number conversion is not finite. */
bool ta_date_to_json_call(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *invoke_target)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Date.prototype.toJSON requires an object");
    if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
    ta_binary64 object = ta_pop_slot(state), primitive = object;
    if (!ta_binary_primitive(state, &primitive, TA_HINT_NUMBER)) return false;
    if (ta_tag_kind(primitive.bits) == TA_NUMBER && !ta_finite(primitive.number))
        return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    /* Fast path for an unmodified Date whose toISOString is the intrinsic; anything else (guest
     * method, getter, Proxy, non-Date) delegates to Invoke(O, "toISOString") in builtins/invoke.ts. */
    const ta_boxed_record *date = ta_date_record(state, object);
    if (date != NULL) {
        ta_key key = ta_native_key(TA_NATIVE_PROTO_DATE_TOISOSTRING);
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (ta_chain_lookup(state, (ta_key_query){object, &key}, &method) &&
            method == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_DATE_TOISOSTRING).bits) {
            double time = date->primitive.number;
            if (time != time) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid time value");
            return ta_date_string(state, time, TA_DATE_PART_ISO);
        }
    }
    if (invoke_target == NULL) return ta_unsupported(state, "Date.prototype.toJSON calling a toISOString of the program's");
    *invoke_target = object;
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_date_to_json(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    return ta_date_to_json_call(state, receiver, NULL);
}

/* Date.prototype[@@toPrimitive] (21.4.4.45). */
static bool ta_date_to_primitive(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 hint)
{
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Date.prototype[Symbol.toPrimitive] requires an object");
    ta_string_view view;
    if (ta_tag_kind(hint.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(hint), &view))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid hint");
    ta_primitive_hint first;
    if (ta_equals_ascii(view.units, ta_text("string")) || ta_equals_ascii(view.units, ta_text("default"))) first = TA_HINT_STRING;
    else if (ta_equals_ascii(view.units, ta_text("number"))) first = TA_HINT_NUMBER;
    else return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid hint");
    ta_binary64 value = receiver;
    return ta_ordinary_primitive(state, &value, first) && ta_push_slot(state, value);
}

bool ta_date_method(ta_tinyscript_executor *state, const ta_native_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), first = args.count ? args.values[0] : undefined;
    if (id == TA_NATIVE_STATIC_DATE_UTC) {
        double time;
        return ta_date_arguments(state, args, &time) && ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_time_clip(time)));
    }
    if (id == TA_NATIVE_STATIC_DATE_PARSE) {
        double time;
        return ta_value_string(state, first) && ta_date_parse(state, &time) && ta_push_slot(state, ta_pack_value(TA_NUMBER, time));
    }
    if (id == TA_NATIVE_PROTO_DATE_TOJSON) return ta_date_to_json(state, receiver);
    if (id == TA_NATIVE_PROTO_DATE_TOPRIMITIVE) return ta_date_to_primitive(state, receiver, first);
    const ta_boxed_record *date = ta_date_record(state, receiver);
    if (!date) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a Date object.");
    double time = date->primitive.number;
    if (id >= TA_NATIVE_PROTO_DATE_SETDATE && id <= TA_NATIVE_PROTO_DATE_SETYEAR)
        return ta_date_set(state, call, time);
    switch (id) {
        case TA_NATIVE_PROTO_DATE_GETTIME: case TA_NATIVE_PROTO_DATE_VALUEOF:
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, time));
        case TA_NATIVE_PROTO_DATE_TOSTRING: case TA_NATIVE_PROTO_DATE_TOLOCALESTRING:
            return ta_date_string(state, time, TA_DATE_PART_DATE | TA_DATE_PART_TIME);
        case TA_NATIVE_PROTO_DATE_TODATESTRING: case TA_NATIVE_PROTO_DATE_TOLOCALEDATESTRING:
            return ta_date_string(state, time, TA_DATE_PART_DATE);
        case TA_NATIVE_PROTO_DATE_TOTIMESTRING: case TA_NATIVE_PROTO_DATE_TOLOCALETIMESTRING:
            return ta_date_string(state, time, TA_DATE_PART_TIME);
        case TA_NATIVE_PROTO_DATE_TOUTCSTRING: return ta_date_string(state, time, TA_DATE_PART_UTC);
        case TA_NATIVE_PROTO_DATE_TOISOSTRING:
            if (time != time) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid time value");
            return ta_date_string(state, time, TA_DATE_PART_ISO);
        default: break;
    }
    if (time != time) return ta_push_slot(state, ta_pack_value(TA_NUMBER, time));
    ta_tinyscript_time_zone zone = ta_realm_time_zone(state);
    if (id == TA_NATIVE_PROTO_DATE_GETTIMEZONEOFFSET)
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, (time - ta_local_time(&zone, time)) / (double)TA_MS_PER_MINUTE));
    bool utc = id >= TA_NATIVE_PROTO_DATE_GETUTCDATE && id <= TA_NATIVE_PROTO_DATE_GETUTCSECONDS;
    ta_date_fields fields = ta_date_split(utc ? time : ta_local_time(&zone, time));
    double field;
    switch (id) {
        case TA_NATIVE_PROTO_DATE_GETDATE: case TA_NATIVE_PROTO_DATE_GETUTCDATE: field = fields.date; break;
        case TA_NATIVE_PROTO_DATE_GETDAY: case TA_NATIVE_PROTO_DATE_GETUTCDAY: field = fields.weekday; break;
        case TA_NATIVE_PROTO_DATE_GETFULLYEAR: case TA_NATIVE_PROTO_DATE_GETUTCFULLYEAR: field = (double)fields.year; break;
        case TA_NATIVE_PROTO_DATE_GETHOURS: case TA_NATIVE_PROTO_DATE_GETUTCHOURS: field = fields.hour; break;
        case TA_NATIVE_PROTO_DATE_GETMILLISECONDS: case TA_NATIVE_PROTO_DATE_GETUTCMILLISECONDS: field = fields.millisecond; break;
        case TA_NATIVE_PROTO_DATE_GETMINUTES: case TA_NATIVE_PROTO_DATE_GETUTCMINUTES: field = fields.minute; break;
        case TA_NATIVE_PROTO_DATE_GETMONTH: case TA_NATIVE_PROTO_DATE_GETUTCMONTH: field = fields.month; break;
        case TA_NATIVE_PROTO_DATE_GETSECONDS: case TA_NATIVE_PROTO_DATE_GETUTCSECONDS: field = fields.second; break;
        case TA_NATIVE_PROTO_DATE_GETYEAR: field = (double)fields.year - 1900; break;
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, field));
}
