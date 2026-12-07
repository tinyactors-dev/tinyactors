/* Temporal's text (p4-temporal): the ISO 8601 and RFC 9557 strings the Temporal grammar accepts,
 * read from a string's UTF-16 units, and the strings the toString methods write. */
#include "intl-calendar.h"

/* --- Reading ------------------------------------------------------------------------------------ */

/* A cursor over UTF-16LE units; a unit past ASCII reads as 0xffff, past the end as 0. */
typedef struct { ta_bytes units; uint32_t at, length; } ta_iso_scan;

static unsigned ta_scan_char(const ta_iso_scan *scan, uint32_t index)
{
    if (index >= scan->length) return 0;
    unsigned unit = scan->units.data[2 * index] | (unsigned)scan->units.data[2 * index + 1] << 8;
    return unit < 128 ? unit : 0xffff;
}

static unsigned ta_peek_char(const ta_iso_scan *scan)
{
    return ta_scan_char(scan, scan->at);
}

static bool ta_take(ta_iso_scan *scan, unsigned expected)
{
    if (ta_peek_char(scan) != expected) return false;
    ++scan->at;
    return true;
}

static bool ta_take_either(ta_iso_scan *scan, unsigned first, unsigned second)
{
    return ta_take(scan, first) || ta_take(scan, second);
}

static bool ta_digit(unsigned character)
{
    return character >= '0' && character <= '9';
}

static bool ta_alpha(unsigned character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
}

static unsigned ta_lower(unsigned character)
{
    return character >= 'A' && character <= 'Z' ? character + 32 : character;
}

/* Exactly count digits. */
static bool ta_scan_digits(ta_iso_scan *scan, unsigned count, int64_t *value)
{
    *value = 0;
    for (unsigned index = 0; index < count; ++index) {
        unsigned character = ta_scan_char(scan, scan->at + index);
        if (!ta_digit(character)) return false;
        *value = *value * 10 + (character - '0');
    }
    scan->at += count;
    return true;
}

static bool ta_at_end(const ta_iso_scan *scan)
{
    return scan->at == scan->length;
}

/* DateYear: four digits, or a sign and six (not -000000). */
static bool ta_scan_year(ta_iso_scan *scan, int64_t *year)
{
    unsigned sign = ta_peek_char(scan);
    if (sign == '+' || sign == '-') {
        ++scan->at;
        if (!ta_scan_digits(scan, 6, year) || (sign == '-' && !*year)) return false;
        if (sign == '-') *year = -*year;
        return true;
    }
    return ta_scan_digits(scan, 4, year);
}

static bool ta_scan_month(ta_iso_scan *scan, int32_t *month)
{
    int64_t value;
    if (!ta_scan_digits(scan, 2, &value) || value < 1 || value > 12) return false;
    *month = (int32_t)value;
    return true;
}

static bool ta_scan_day(ta_iso_scan *scan, int32_t *day)
{
    int64_t value;
    if (!ta_scan_digits(scan, 2, &value) || value < 1 || value > 31) return false;
    *day = (int32_t)value;
    return true;
}

/* Date: YYYY-MM-DD or YYYYMMDD. */
static bool ta_scan_date(ta_iso_scan *scan, ta_iso_date *date)
{
    if (!ta_scan_year(scan, &date->year)) return false;
    if (ta_take(scan, '-')) return ta_scan_month(scan, &date->month) && ta_take(scan, '-') && ta_scan_day(scan, &date->day);
    return ta_scan_month(scan, &date->month) && ta_scan_day(scan, &date->day);
}

/* A fraction's digits as nanoseconds: a separator and one to nine digits. */
static bool ta_scan_fraction(ta_iso_scan *scan, int64_t *nanoseconds, bool *present)
{
    *nanoseconds = 0;
    *present = false;
    unsigned separator = ta_peek_char(scan);
    if (separator != '.' && separator != ',') return true;
    ++scan->at;
    unsigned count = 0;
    while (ta_digit(ta_peek_char(scan))) {
        if (++count > 9) return false;
        *nanoseconds = *nanoseconds * 10 + (ta_peek_char(scan) - '0');
        ++scan->at;
    }
    if (!count) return false;
    for (; count < 9; ++count) *nanoseconds *= 10;
    *present = true;
    return true;
}

/* Time: HH[:MM[:SS[.fff]]] or HH[MM[SS[.fff]]]; a leap second reads as 59. */
static bool ta_scan_time(ta_iso_scan *scan, ta_iso_time *time)
{
    int64_t hour, minute = 0, second = 0, fraction = 0;
    bool present = false;
    if (!ta_scan_digits(scan, 2, &hour) || hour > 23) return false;
    if (ta_take(scan, ':')) {
        if (!ta_scan_digits(scan, 2, &minute) || minute > 59) return false;
        if (ta_take(scan, ':')) {
            if (!ta_scan_digits(scan, 2, &second) || second > 60 || !ta_scan_fraction(scan, &fraction, &present)) return false;
        }
    } else if (ta_digit(ta_peek_char(scan))) {
        if (!ta_scan_digits(scan, 2, &minute) || minute > 59) return false;
        if (ta_digit(ta_peek_char(scan)) &&
            (!ta_scan_digits(scan, 2, &second) || second > 60 || !ta_scan_fraction(scan, &fraction, &present))) return false;
    }
    if (second == 60) second = 59;
    *time = (ta_iso_time){(int32_t)hour, (int32_t)minute, (int32_t)second, (int32_t)(fraction / 1000000),
                          (int32_t)(fraction / 1000 % 1000), (int32_t)(fraction % 1000)};
    return true;
}

/* UTCOffset: ±HH[:MM[:SS[.fff]]] or ±HH[MM[SS[.fff]]], seconds only when sub_minute allows them. */
typedef struct { int64_t nanoseconds; bool sub_minute; } ta_scanned_offset;
static bool ta_scan_offset(ta_iso_scan *scan, bool sub_minute, ta_scanned_offset *offset)
{
    unsigned sign = ta_peek_char(scan);
    if (sign != '+' && sign != '-') return false;
    ++scan->at;
    int64_t hour, minute = 0, second = 0, fraction = 0;
    bool present = false, extended, seconds = false;
    if (!ta_scan_digits(scan, 2, &hour) || hour > 23) return false;
    extended = ta_take(scan, ':');
    if (extended || ta_digit(ta_peek_char(scan))) {
        if (!ta_scan_digits(scan, 2, &minute) || minute > 59) return false;
        bool more = extended ? ta_peek_char(scan) == ':' : ta_digit(ta_peek_char(scan));
        if (more) {
            if (!sub_minute) return false;
            seconds = true;
            if (extended) ++scan->at;
            if (!ta_scan_digits(scan, 2, &second) || second > 59 || !ta_scan_fraction(scan, &fraction, &present)) return false;
        }
    } else if (extended) return false;
    int64_t total = ((hour * 60 + minute) * 60 + second) * 1000000000 + fraction;
    /* A seconds part, even :00, is sub-minute precision: such an offset names no time zone and
     * must match exactly. */
    (void)present;
    *offset = (ta_scanned_offset){sign == '-' ? -total : total, seconds};
    return true;
}

/* A time zone identifier's text in an annotation: an offset of minutes, or an IANA name's syntax. */
static bool ta_scan_zone(ta_iso_scan *scan, ta_iso_parse *out)
{
    unsigned first = ta_peek_char(scan);
    if (first == '+' || first == '-') {
        ta_scanned_offset offset;
        if (!ta_scan_offset(scan, false, &offset)) return false;
        out->zone = TA_PARSED_ZONE_OFFSET;
        out->zone_minutes = (int32_t)(offset.nanoseconds / 60000000000);
        return true;
    }
    uint32_t start = scan->at;
    for (;;) {
        uint32_t component = scan->at;
        unsigned character = ta_peek_char(scan);
        if (!ta_alpha(character) && character != '.' && character != '_') return false;
        while (ta_alpha(character) || ta_digit(character) || character == '.' || character == '_' || character == '-' || character == '+') {
            ++scan->at;
            character = ta_peek_char(scan);
        }
        uint32_t size = scan->at - component;
        if ((size == 1 && ta_scan_char(scan, component) == '.') ||
            (size == 2 && ta_scan_char(scan, component) == '.' && ta_scan_char(scan, component + 1) == '.')) return false;
        if (!ta_take(scan, '/')) break;
    }
    bool utc = scan->at - start == 3 && ta_lower(ta_scan_char(scan, start)) == 'u' && ta_lower(ta_scan_char(scan, start + 1)) == 't' &&
        ta_lower(ta_scan_char(scan, start + 2)) == 'c';
    out->zone = utc ? TA_PARSED_ZONE_UTC : TA_PARSED_ZONE_NAMED;
    out->zone_start = start;
    out->zone_length = scan->at - start;
    /* Etc/GMT-14 to Etc/GMT+12, in any case: a fixed offset of whole hours. */
    static const char etc[] = "etc/gmt";
    uint32_t size = scan->at - start, at = 0;
    while (at < sizeof etc - 1 && at < size && ta_lower(ta_scan_char(scan, start + at)) == (unsigned)etc[at]) ++at;
    unsigned sign = at == sizeof etc - 1 && size > at ? ta_scan_char(scan, start + at) : 0;
    if ((sign == '+' || sign == '-') && size >= at + 2 && size <= at + 3 && ta_scan_char(scan, start + at + 1) != '0') {
        int32_t hours = 0;
        bool digits = true;
        for (uint32_t index = at + 1; index < size; ++index) {
            unsigned character = ta_scan_char(scan, start + index);
            digits = digits && ta_digit(character);
            hours = hours * 10 + (int32_t)(character - '0');
        }
        if (digits && hours <= (sign == '+' ? 12 : 14)) {
            out->zone = TA_PARSED_ZONE_ETC;
            out->zone_minutes = (sign == '+' ? -hours : hours) * 60;
        }
    }
    return true;
}

ta_time_zone ta_iso_zone_of(const ta_iso_parse *parsed)
{
    if (parsed->zone == TA_PARSED_ZONE_OFFSET) return (ta_time_zone){TA_ZONE_OFFSET, parsed->zone_minutes};
    if (parsed->zone == TA_PARSED_ZONE_ETC) return (ta_time_zone){TA_ZONE_ETC, parsed->zone_minutes};
    return (ta_time_zone){TA_ZONE_UTC, 0};
}

bool ta_iso_calendar_of(ta_bytes units, uint8_t *calendar)
{
    /* The longest identifier is ethiopic-amete-alem; a longer one names no calendar. */
    uint8_t ascii[24];
    ta_iso_scan scan = {units, 0, (uint32_t)(units.length / 2)};
    if (scan.length > sizeof ascii) return false;
    for (uint32_t index = 0; index < scan.length; ++index) {
        unsigned character = ta_scan_char(&scan, index);
        if (character >= 0x80) return false;
        ascii[index] = (uint8_t)character;
    }
    ta_calendar_id id;
    if (!ta_calendar_named((ta_bytes){ascii, scan.length}, &id)) return false;
    *calendar = (uint8_t)id;
    return true;
}

/* The time zone annotation, then the other annotations: a key and a value; only the first u-ca
 * counts, two of them with a critical flag are an error, as is any other critical key. */
static bool ta_scan_annotations(ta_iso_scan *scan, ta_iso_parse *out)
{
    if (ta_peek_char(scan) == '[') {
        uint32_t saved = scan->at, index = scan->at + 1;
        if (ta_scan_char(scan, index) == '!') ++index;
        bool keyed = false;
        for (; ta_scan_char(scan, index) && ta_scan_char(scan, index) != ']'; ++index)
            if (ta_scan_char(scan, index) == '=') keyed = true;
        if (!keyed) {
            scan->at = saved + 1;
            ta_take(scan, '!');
            if (!ta_scan_zone(scan, out) || !ta_take(scan, ']')) return false;
        }
    }
    unsigned calendars = 0;
    bool critical_calendar = false;
    while (ta_take(scan, '[')) {
        bool critical = ta_take(scan, '!');
        uint32_t key = scan->at;
        unsigned character = ta_peek_char(scan);
        if (!((character >= 'a' && character <= 'z') || character == '_')) return false;
        while ((character >= 'a' && character <= 'z') || ta_digit(character) || character == '_' || character == '-') {
            ++scan->at;
            character = ta_peek_char(scan);
        }
        uint32_t key_length = scan->at - key;
        if (!ta_take(scan, '=')) return false;
        uint32_t value = scan->at;
        for (;;) {
            unsigned count = 0;
            while (ta_alpha(ta_peek_char(scan)) || ta_digit(ta_peek_char(scan))) {
                ++scan->at;
                ++count;
            }
            if (count < 1) return false;
            if (!ta_take(scan, '-')) break;
        }
        uint32_t value_length = scan->at - value;
        if (!ta_take(scan, ']')) return false;
        bool calendar = key_length == 4 && ta_scan_char(scan, key) == 'u' && ta_scan_char(scan, key + 1) == '-' &&
            ta_scan_char(scan, key + 2) == 'c' && ta_scan_char(scan, key + 3) == 'a';
        if (!calendar) {
            if (critical) return false;
            continue;
        }
        if (critical) critical_calendar = true;
        if (!calendars++) {
            ta_bytes text = {scan->units.data + 2 * value, 2 * value_length};
            out->calendar_unknown = !ta_iso_calendar_of(text, &out->calendar);
        }
    }
    return !(calendars > 1 && critical_calendar);
}

/* After a time: Z or an offset. */
static bool ta_scan_utc_offset(ta_iso_scan *scan, ta_iso_parse *out)
{
    if (ta_take_either(scan, 'Z', 'z')) {
        out->utc = true;
        return true;
    }
    unsigned sign = ta_peek_char(scan);
    if (sign != '+' && sign != '-') return true;
    ta_scanned_offset offset;
    if (!ta_scan_offset(scan, true, &offset)) return false;
    out->has_offset = true;
    out->offset = offset.nanoseconds;
    out->offset_sub_minute = offset.sub_minute;
    return true;
}

/* AnnotatedDateTime: Date [separator Time [Z or offset]] annotations; time required as asked. */
static bool ta_scan_date_time(ta_iso_scan *scan, ta_iso_parse *out, bool time_required)
{
    if (!ta_scan_date(scan, &out->date)) return false;
    unsigned separator = ta_peek_char(scan);
    if (separator == 'T' || separator == 't' || separator == ' ') {
        ++scan->at;
        if (!ta_scan_time(scan, &out->time)) return false;
        out->has_time = true;
        if (!ta_scan_utc_offset(scan, out)) return false;
    } else if (time_required) return false;
    return ta_scan_annotations(scan, out) && ta_at_end(scan) && ta_iso_valid_date(out->date);
}

/* Whether a time's text (and its offset) reads as DateSpecMonthDay or DateSpecYearMonth. */
static bool ta_time_ambiguous(ta_bytes units, uint32_t start, uint32_t end)
{
    ta_bytes part = {units.data + 2 * start, 2 * (end - start)};
    ta_iso_scan scan = {part, 0, end - start};
    ta_iso_date date;
    ta_take(&scan, '-') && ta_take(&scan, '-');
    if (scan.at == 1) return false;
    if (ta_scan_month(&scan, &date.month)) {
        ta_take(&scan, '-');
        /* A month-day must exist in some year: 1972 is a leap year. */
        if (ta_scan_day(&scan, &date.day) && ta_at_end(&scan) && date.day <= ta_iso_days_in_month(1972, date.month)) return true;
    }
    scan.at = 0;
    if (!ta_scan_year(&scan, &date.year)) return false;
    ta_take(&scan, '-');
    return ta_scan_month(&scan, &date.month) && ta_at_end(&scan);
}

bool ta_iso_parse_text(ta_bytes units, ta_parse_goal goal, ta_iso_parse *out)
{
    ta_iso_scan scan = {units, 0, (uint32_t)(units.length / 2)};
    *out = (ta_iso_parse){.date = {1972, 1, 1}};
    switch (goal) {
        case TA_PARSE_DATE_TIME: return ta_scan_date_time(&scan, out, false);
        case TA_PARSE_ZONED: return ta_scan_date_time(&scan, out, false) && out->zone != TA_PARSED_ZONE_NONE;
        case TA_PARSE_INSTANT: return ta_scan_date_time(&scan, out, true) && (out->utc || out->has_offset);
        case TA_PARSE_TIME: {
            bool designator = ta_take_either(&scan, 'T', 't');
            uint32_t start = scan.at;
            if (ta_scan_time(&scan, &out->time) && ta_scan_utc_offset(&scan, out) && !out->utc) {
                uint32_t end = scan.at;
                if (ta_scan_annotations(&scan, out) && ta_at_end(&scan) && (designator || !ta_time_ambiguous(units, start, end))) {
                    out->has_time = true;
                    return true;
                }
            }
            if (designator) return false;
            scan.at = 0;
            *out = (ta_iso_parse){.date = {1972, 1, 1}};
            return ta_scan_date_time(&scan, out, true) && !out->utc;
        }
        case TA_PARSE_YEAR_MONTH:
            if (ta_scan_year(&scan, &out->date.year)) {
                ta_take(&scan, '-');
                /* The short form names the ISO calendar only: another calendar's year-month needs its day. */
                if (ta_scan_month(&scan, &out->date.month) && ta_scan_annotations(&scan, out) && ta_at_end(&scan))
                    return out->calendar == TA_CALENDAR_ID_ISO8601 && !out->calendar_unknown;
            }
            scan.at = 0;
            *out = (ta_iso_parse){.date = {1972, 1, 1}};
            return ta_scan_date_time(&scan, out, false);
        default:
            ta_take(&scan, '-') && ta_take(&scan, '-');
            if (scan.at != 1 && ta_scan_month(&scan, &out->date.month)) {
                ta_take(&scan, '-');
                if (ta_scan_day(&scan, &out->date.day) && ta_scan_annotations(&scan, out) && ta_at_end(&scan))
                    return out->date.day <= ta_iso_days_in_month(1972, out->date.month) && out->calendar == TA_CALENDAR_ID_ISO8601 &&
                        !out->calendar_unknown;
            }
            scan.at = 0;
            *out = (ta_iso_parse){.date = {1972, 1, 1}};
            return ta_scan_date_time(&scan, out, false);
    }
}

bool ta_iso_parse_offset(ta_bytes units, int64_t *nanoseconds)
{
    ta_iso_scan scan = {units, 0, (uint32_t)(units.length / 2)};
    ta_scanned_offset offset;
    if (!ta_scan_offset(&scan, true, &offset) || !ta_at_end(&scan)) return false;
    *nanoseconds = offset.nanoseconds;
    return true;
}

ta_parsed_zone ta_iso_parse_zone_name(ta_bytes units, ta_time_zone *zone, ta_iso_parse *parsed)
{
    ta_iso_scan scan = {units, 0, (uint32_t)(units.length / 2)};
    *parsed = (ta_iso_parse){.zone = TA_PARSED_ZONE_NONE};
    if (!ta_scan_zone(&scan, parsed) || !ta_at_end(&scan)) return TA_PARSED_ZONE_NONE;
    *zone = ta_iso_zone_of(parsed);
    return (ta_parsed_zone)parsed->zone;
}

/* A duration component's digits as a Number. */
static bool ta_scan_number(ta_iso_scan *scan, double *value)
{
    *value = 0;
    uint32_t start = scan->at;
    while (ta_digit(ta_peek_char(scan))) {
        *value = *value * 10 + (ta_peek_char(scan) - '0');
        ++scan->at;
    }
    return scan->at > start;
}

bool ta_iso_parse_duration(ta_bytes units, ta_duration *out)
{
    ta_iso_scan scan = {units, 0, (uint32_t)(units.length / 2)};
    *out = (ta_duration){{0}};
    double sign = 1;
    if (ta_take(&scan, '-')) sign = -1;
    else ta_take(&scan, '+');
    if (!ta_take_either(&scan, 'P', 'p')) return false;
    static const char date_designators[] = "YMWD", time_designators[] = "HMS";
    unsigned next = 0, found = 0;
    while (next < 4 && ta_digit(ta_peek_char(&scan))) {
        double value;
        ta_scan_number(&scan, &value);
        unsigned designator = ta_lower(ta_peek_char(&scan)), index = next;
        while (index < 4 && (unsigned)ta_lower((unsigned)date_designators[index]) != designator) ++index;
        if (index == 4) return false;
        ++scan.at;
        out->field[index] = value;
        next = index + 1;
        ++found;
    }
    if (ta_take_either(&scan, 'T', 't')) {
        unsigned time_found = 0;
        next = 0;
        while (next < 3 && ta_digit(ta_peek_char(&scan))) {
            double value;
            int64_t fraction;
            bool present;
            ta_scan_number(&scan, &value);
            if (!ta_scan_fraction(&scan, &fraction, &present)) return false;
            unsigned designator = ta_lower(ta_peek_char(&scan)), index = next;
            while (index < 3 && (unsigned)ta_lower((unsigned)time_designators[index]) != designator) ++index;
            if (index == 3) return false;
            ++scan.at;
            out->field[TA_DURATION_HOURS + index] = value;
            next = index + 1;
            ++time_found;
            if (present) {
                /* The fraction spreads into the smaller units; nothing may follow it. */
                static const int64_t scale[] = {3600, 60, 1};
                int64_t extra = fraction * scale[index]; /* nanoseconds */
                if (index == 0) out->field[TA_DURATION_MINUTES] = (double)(extra / INT64_C(60000000000));
                if (index <= 1) out->field[TA_DURATION_SECONDS] += (double)(extra / 1000000000 % 60);
                out->field[TA_DURATION_MILLISECONDS] = (double)(extra / 1000000 % 1000);
                out->field[TA_DURATION_MICROSECONDS] = (double)(extra / 1000 % 1000);
                out->field[TA_DURATION_NANOSECONDS] = (double)(extra % 1000);
                if (index == 2) out->field[TA_DURATION_SECONDS] = value;
                break;
            }
        }
        if (!time_found) return false;
        found += time_found;
    }
    if (!found || !ta_at_end(&scan)) return false;
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index)
        out->field[index] = out->field[index] == 0 ? 0 : out->field[index] * sign;
    return true;
}

/* --- Writing ------------------------------------------------------------------------------------ */

void ta_text_put(ta_temporal_text *text, const char *ascii)
{
    for (; *ascii && text->length < sizeof text->characters; ++ascii) text->characters[text->length++] = *ascii;
}

void ta_text_digits(ta_temporal_text *text, int64_t value, unsigned width)
{
    char digits[24];
    unsigned count = 0;
    uint64_t magnitude = value < 0 ? 0 - (uint64_t)value : (uint64_t)value;
    do {
        digits[sizeof digits - 1 - count++] = (char)('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude && count < sizeof digits - 1);
    while (count < width && count < sizeof digits - 1) digits[sizeof digits - 1 - count++] = '0';
    if (value < 0) ta_text_put(text, "-");
    for (unsigned index = sizeof digits - count; index < sizeof digits && text->length < sizeof text->characters; ++index)
        text->characters[text->length++] = digits[index];
}

void ta_format_year(ta_temporal_text *text, int64_t year)
{
    if (year >= 0 && year <= 9999) {
        ta_text_digits(text, year, 4);
        return;
    }
    ta_text_put(text, year < 0 ? "-" : "+");
    ta_text_digits(text, year < 0 ? -year : year, 6);
}

void ta_format_date(ta_temporal_text *text, ta_iso_date date)
{
    ta_format_year(text, date.year);
    ta_text_put(text, "-");
    ta_text_digits(text, date.month, 2);
    ta_text_put(text, "-");
    ta_text_digits(text, date.day, 2);
}

/* FormatFractionalSeconds: a point and the digits, auto (-1) without trailing zeros. */
static void ta_format_fraction(ta_temporal_text *text, int64_t nanoseconds, int precision)
{
    if (precision == 0 || (precision < 0 && !nanoseconds)) return;
    char digits[9];
    for (int index = 8; index >= 0; --index) {
        digits[index] = (char)('0' + nanoseconds % 10);
        nanoseconds /= 10;
    }
    int count = precision;
    if (precision < 0)
        for (count = 9; count > 0 && digits[count - 1] == '0'; --count) {}
    ta_text_put(text, ".");
    for (int index = 0; index < count && text->length < sizeof text->characters; ++index) text->characters[text->length++] = digits[index];
}

void ta_format_time(ta_temporal_text *text, ta_iso_time time, int precision)
{
    ta_text_digits(text, time.hour, 2);
    ta_text_put(text, ":");
    ta_text_digits(text, time.minute, 2);
    if (precision == -2) return;
    ta_text_put(text, ":");
    ta_text_digits(text, time.second, 2);
    ta_format_fraction(text, (int64_t)time.millisecond * 1000000 + time.microsecond * 1000 + time.nanosecond, precision);
}

void ta_format_offset(ta_temporal_text *text, int64_t nanoseconds, bool exact)
{
    ta_text_put(text, nanoseconds < 0 ? "-" : "+");
    int64_t magnitude = nanoseconds < 0 ? -nanoseconds : nanoseconds;
    if (!exact) magnitude = (magnitude + 30000000000) / 60000000000 * 60000000000;
    int64_t seconds = magnitude / 1000000000, fraction = magnitude % 1000000000;
    ta_text_digits(text, seconds / 3600, 2);
    ta_text_put(text, ":");
    ta_text_digits(text, seconds / 60 % 60, 2);
    if (seconds % 60 || fraction) {
        ta_text_put(text, ":");
        ta_text_digits(text, seconds % 60, 2);
        ta_format_fraction(text, fraction, -1);
    }
}

/* A duration field's magnitude, an integer below 2^53 or near it, in decimal. */
static void ta_format_magnitude(ta_temporal_text *text, double value)
{
    double magnitude = value < 0 ? -value : value;
    if (magnitude < 9.2e18) {
        ta_text_digits(text, (int64_t)magnitude, 1);
        return;
    }
    ta_wide wide;
    if (!ta_wide_from_number(magnitude, &wide)) return;
    char digits[48];
    unsigned count = 0;
    while (!ta_wide_zero(wide) && count < sizeof digits) {
        ta_wide_division division = ta_wide_divide(wide, ta_wide_of(10));
        digits[sizeof digits - 1 - count++] = (char)('0' + division.remainder.low);
        wide = division.quotient;
    }
    for (unsigned index = sizeof digits - count; index < sizeof digits && text->length < sizeof text->characters; ++index)
        text->characters[text->length++] = digits[index];
}

void ta_format_duration(ta_temporal_text *text, const ta_duration *duration, int precision)
{
    static const char designators[] = "YMWDHM";
    if (ta_duration_sign(duration) < 0) ta_text_put(text, "-");
    ta_text_put(text, "P");
    for (unsigned index = 0; index < 4; ++index) {
        if (duration->field[index] == 0) continue;
        ta_format_magnitude(text, duration->field[index]);
        char designator[2] = {designators[index], 0};
        ta_text_put(text, designator);
    }
    bool zero_minutes_and_higher = true;
    for (unsigned index = 0; index <= TA_DURATION_MINUTES; ++index)
        if (duration->field[index] != 0) zero_minutes_and_higher = false;
    ta_duration seconds_only = {{0}};
    for (unsigned index = TA_DURATION_SECONDS; index < TA_DURATION_FIELDS; ++index) seconds_only.field[index] = duration->field[index];
    ta_wide seconds = ta_duration_internal(&seconds_only).time;
    bool time = duration->field[TA_DURATION_HOURS] != 0 || duration->field[TA_DURATION_MINUTES] != 0 || !ta_wide_zero(seconds) ||
        zero_minutes_and_higher || precision != -1;
    if (!time) return;
    ta_text_put(text, "T");
    for (unsigned index = TA_DURATION_HOURS; index <= TA_DURATION_MINUTES; ++index) {
        if (duration->field[index] == 0) continue;
        ta_format_magnitude(text, duration->field[index]);
        char designator[2] = {designators[index], 0};
        ta_text_put(text, designator);
    }
    if (ta_wide_zero(seconds) && !zero_minutes_and_higher && precision == -1) return;
    if (ta_wide_sign(seconds) < 0) seconds = ta_wide_negate(seconds);
    ta_wide_division division = ta_wide_divide(seconds, ta_wide_of(1000000000));
    ta_format_magnitude(text, ta_wide_number(division.quotient));
    ta_format_fraction(text, (int64_t)division.remainder.low, precision);
    ta_text_put(text, "S");
}
