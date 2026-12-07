/* Temporal's dates, times, instants and zoned date-times (p4-temporal): Instant, PlainDate,
 * PlainTime, PlainDateTime, PlainYearMonth, PlainMonthDay and ZonedDateTime, their conversions
 * from property bags and strings, and the time zones and calendar a Temporal object names. A
 * member is found by its native's name, so one table serves every type that shares it. */
#include "intl-builtin.h"
#include "bigint.h"

/* --- Names ---------------------------------------------------------------------------------------- */

static bool ta_same_text(const char *left, const char *right)
{
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

static int ta_name_index(const char *name, const char *const *names)
{
    for (int index = 0; names[index]; ++index)
        if (ta_same_text(name, names[index])) return index;
    return -1;
}

typedef enum { TA_GET_CALENDARID, TA_GET_TIMEZONEID, TA_GET_ERA, TA_GET_ERAYEAR, TA_GET_YEAR, TA_GET_MONTH, TA_GET_MONTHCODE, TA_GET_DAY,
               TA_GET_HOUR, TA_GET_MINUTE, TA_GET_SECOND, TA_GET_MILLISECOND, TA_GET_MICROSECOND, TA_GET_NANOSECOND,
               TA_GET_EPOCHMILLISECONDS, TA_GET_EPOCHNANOSECONDS, TA_GET_DAYOFWEEK, TA_GET_DAYOFYEAR, TA_GET_WEEKOFYEAR,
               TA_GET_YEAROFWEEK, TA_GET_HOURSINDAY, TA_GET_DAYSINWEEK, TA_GET_DAYSINMONTH, TA_GET_DAYSINYEAR,
               TA_GET_MONTHSINYEAR, TA_GET_INLEAPYEAR, TA_GET_OFFSETNANOSECONDS, TA_GET_OFFSET } ta_getter;
static const char *const ta_getter_names[] = {"get calendarId", "get timeZoneId", "get era", "get eraYear", "get year", "get month",
    "get monthCode", "get day", "get hour", "get minute", "get second", "get millisecond", "get microsecond", "get nanosecond",
    "get epochMilliseconds", "get epochNanoseconds", "get dayOfWeek", "get dayOfYear", "get weekOfYear", "get yearOfWeek",
    "get hoursInDay", "get daysInWeek", "get daysInMonth", "get daysInYear", "get monthsInYear", "get inLeapYear",
    "get offsetNanoseconds", "get offset", NULL};

typedef enum { TA_DO_FROM, TA_DO_COMPARE, TA_DO_FROMEPOCHMILLISECONDS, TA_DO_FROMEPOCHNANOSECONDS, TA_DO_WITH, TA_DO_WITHPLAINTIME,
               TA_DO_WITHTIMEZONE, TA_DO_WITHCALENDAR, TA_DO_ADD, TA_DO_SUBTRACT, TA_DO_UNTIL, TA_DO_SINCE, TA_DO_ROUND, TA_DO_EQUALS,
               TA_DO_TOSTRING, TA_DO_TOJSON, TA_DO_TOLOCALESTRING, TA_DO_VALUEOF, TA_DO_TOPLAINDATE, TA_DO_TOPLAINTIME,
               TA_DO_TOPLAINDATETIME, TA_DO_TOPLAINYEARMONTH, TA_DO_TOPLAINMONTHDAY, TA_DO_TOZONEDDATETIME, TA_DO_TOZONEDDATETIMEISO,
               TA_DO_TOINSTANT, TA_DO_STARTOFDAY, TA_DO_GETTIMEZONETRANSITION } ta_operation;
static const char *const ta_operation_names[] = {"from", "compare", "fromEpochMilliseconds", "fromEpochNanoseconds", "with", "withPlainTime",
    "withTimeZone", "withCalendar", "add", "subtract", "until", "since", "round", "equals", "toString", "toJSON", "toLocaleString",
    "valueOf", "toPlainDate", "toPlainTime", "toPlainDateTime", "toPlainYearMonth", "toPlainMonthDay", "toZonedDateTime",
    "toZonedDateTimeISO", "toInstant", "startOfDay", "getTimeZoneTransition", NULL};

static const ta_iso_time ta_midnight = {0, 0, 0, 0, 0, 0};

/* --- Exact times and time zones ------------------------------------------------------------------- */

/* GetEpochNanosecondsFor: a RangeError when the time is rejected or no valid instant. */
static bool ta_epoch_for(ta_tinyscript_executor *state, const ta_zone_query *query, ta_wide *epoch)
{
    if (!ta_iso_date_time_within_limits(&query->local) || !ta_zone_epoch_for(state, query, epoch) || !ta_epoch_valid(*epoch))
        return ta_temporal_range_error(state, "Date-time out of range, or skipped or repeated in the time zone");
    return true;
}

/* A zoned date-time's offset now. */
static int64_t ta_zoned_offset(const ta_tinyscript_executor *state, const ta_temporal_slots *zoned)
{
    return ta_zone_offset_at(state, zoned->zone, zoned->value.epoch);
}

static bool ta_push_bigint_wide(ta_tinyscript_executor *state, ta_wide value)
{
    bool negative = ta_wide_sign(value) < 0;
    if (negative) value = ta_wide_negate(value);
    uint8_t bytes[16];
    for (unsigned index = 0; index < 8; ++index) {
        bytes[15 - index] = (uint8_t)(value.low >> (8 * index));
        bytes[7 - index] = (uint8_t)((uint64_t)value.high >> (8 * index));
    }
    ta_bigint *integer = ta_bigint_decode(ta_heap_arena(state), (ta_bytes){bytes, 16}, TA_BIGINT_MAGNITUDE);
    if (integer && integer->count) integer->negative = negative;
    if (!ta_managed_store(state, integer)) return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

/* ToBigInt, then the value as epoch nanoseconds; a RangeError when it is no valid instant. */
static bool ta_epoch_argument(ta_tinyscript_executor *state, ta_binary64 value, ta_wide *epoch)
{
    if (!ta_to_bigint(state, value)) return false;
    const ta_bigint *integer = ta_bigint_at(state, ta_pop(state));
    if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (integer->count > 3) return ta_temporal_range_error(state, "Epoch nanoseconds out of range");
    uint64_t low = 0, high = 0;
    for (uint32_t index = 0; index < integer->count; ++index) {
        if (index < 2) low |= (uint64_t)integer->limbs[index] << (32 * index);
        else high |= (uint64_t)integer->limbs[index] << (32 * (index - 2));
    }
    *epoch = (ta_wide){low, (int64_t)high};
    if (integer->negative) *epoch = ta_wide_negate(*epoch);
    if (!ta_epoch_valid(*epoch)) return ta_temporal_range_error(state, "Epoch nanoseconds out of range");
    return true;
}

static bool ta_valid_epoch(ta_tinyscript_executor *state, ta_wide epoch)
{
    return ta_epoch_valid(epoch) || ta_temporal_range_error(state, "Instant out of range");
}

/* GetStartOfDay: the exact time of the date's midnight in the zone, a RangeError when it is no
 * valid instant. The zone is the one an exact time's local date was taken in. */
typedef struct { ta_iso_date date; ta_time_zone zone; } ta_zoned_date;
static bool ta_start_of_day(ta_tinyscript_executor *state, ta_zoned_date day, ta_wide *epoch)
{
    ta_zone_query midnight = {day.zone, {day.date, {0, 0, 0, 0, 0, 0}}, TA_DISAMBIGUATE_COMPATIBLE};
    if (!ta_iso_date_time_within_limits(&midnight.local) || !ta_zone_start_of_day(state, &midnight, epoch))
        return ta_temporal_range_error(state, "Instant out of range");
    return true;
}

/* The start of a zoned date-time's day and of the next: both must be valid instants. */
typedef struct { ta_wide start, end; } ta_day_bounds;
static bool ta_day_bounds_of(ta_tinyscript_executor *state, const ta_temporal_slots *zoned, ta_day_bounds *bounds)
{
    ta_iso_date today = ta_temporal_local(state, zoned->zone, zoned->value.epoch).date;
    return ta_start_of_day(state, (ta_zoned_date){today, zoned->zone}, &bounds->start) &&
        ta_start_of_day(state, (ta_zoned_date){ta_iso_add_days(today, 1), zoned->zone}, &bounds->end);
}

/* A parse's named zone annotation, resolved (ASCII: the grammar takes only ASCII names). */
typedef struct { ta_bytes units; const ta_iso_parse *parsed; } ta_zone_text;
static bool ta_parsed_named_zone(ta_tinyscript_executor *state, const ta_zone_text *text, ta_time_zone *zone)
{
    const ta_iso_parse *parsed = text->parsed;
    char name[256];
    if (parsed->zone_length >= sizeof name) return ta_temporal_range_error(state, "Unknown time zone");
    for (uint32_t i = 0; i < parsed->zone_length; ++i) name[i] = (char)text->units.data[2 * (parsed->zone_start + i)];
    return ta_temporal_named_zone(state, (ta_bytes){(const uint8_t *)name, parsed->zone_length}, zone);
}

/* A time zone from a string that is no identifier: an ISO string's annotation, Z or offset; a
 * RangeError when it has none. */
static bool ta_zone_from_iso(ta_tinyscript_executor *state, ta_bytes units, ta_time_zone *zone)
{
    static const ta_parse_goal goals[] = {TA_PARSE_DATE_TIME, TA_PARSE_TIME, TA_PARSE_MONTH_DAY, TA_PARSE_YEAR_MONTH};
    ta_iso_parse parsed;
    for (unsigned index = 0; index < sizeof goals / sizeof goals[0]; ++index) {
        if (!ta_iso_parse_text(units, goals[index], &parsed)) continue;
        if (parsed.zone == TA_PARSED_ZONE_NAMED) return ta_parsed_named_zone(state, &(ta_zone_text){units, &parsed}, zone);
        if (parsed.zone != TA_PARSED_ZONE_NONE) *zone = ta_iso_zone_of(&parsed);
        else if (parsed.utc) *zone = (ta_time_zone){TA_ZONE_UTC, 0};
        else if (parsed.has_offset && !parsed.offset_sub_minute && parsed.offset % 60000000000 == 0)
            *zone = (ta_time_zone){TA_ZONE_OFFSET, (int32_t)(parsed.offset / 60000000000)};
        else break;
        return true;
    }
    return ta_temporal_range_error(state, "Unknown or invalid time zone");
}

bool ta_temporal_zone(ta_tinyscript_executor *state, ta_binary64 value, ta_time_zone *zone)
{
    const ta_temporal_slots *zoned = ta_temporal_at(state, value, TA_TEMPORAL_ZONED_DATE_TIME);
    if (zoned) {
        *zone = zoned->zone;
        return true;
    }
    if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "A time zone must be a string");
    ta_bytes units;
    ta_iso_parse parsed;
    if (!ta_temporal_units(state, value, &units)) return false;
    ta_parsed_zone kind = ta_iso_parse_zone_name(units, zone, &parsed);
    if (kind == TA_PARSED_ZONE_NAMED) return ta_parsed_named_zone(state, &(ta_zone_text){units, &parsed}, zone);
    return kind != TA_PARSED_ZONE_NONE || ta_zone_from_iso(state, units, zone);
}

/* --- Calendars -------------------------------------------------------------------------------------- */

/* Whether a kind has a calendar. */
static bool ta_kind_has_calendar(uint8_t kind)
{
    return kind != TA_TEMPORAL_DURATION && kind != TA_TEMPORAL_INSTANT && kind != TA_TEMPORAL_PLAIN_TIME;
}

/* ToTemporalCalendarIdentifier: a Temporal object's calendar, a calendar identifier's, or an ISO
 * string's. */
static bool ta_calendar_argument(ta_tinyscript_executor *state, ta_binary64 value, uint8_t *calendar)
{
    const ta_temporal_slots *slots = ta_temporal_at(state, value, 0);
    if (slots && ta_kind_has_calendar(slots->kind)) {
        *calendar = slots->calendar;
        return true;
    }
    if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "A calendar must be a string");
    ta_bytes units;
    if (!ta_temporal_units(state, value, &units)) return false;
    if (ta_iso_calendar_of(units, calendar)) return ta_intl_calendar_load(state, *calendar);
    static const ta_parse_goal goals[] = {TA_PARSE_DATE_TIME, TA_PARSE_TIME, TA_PARSE_YEAR_MONTH, TA_PARSE_MONTH_DAY};
    for (unsigned index = 0; index < sizeof goals / sizeof goals[0]; ++index) {
        ta_iso_parse parsed;
        if (ta_iso_parse_text(units, goals[index], &parsed)) {
            *calendar = parsed.calendar;
            if (parsed.calendar_unknown) return ta_temporal_range_error(state, "Unknown calendar");
            return ta_intl_calendar_load(state, *calendar);
        }
    }
    return ta_temporal_range_error(state, "Unknown calendar");
}

/* A constructor's calendar argument: undefined (iso8601), or a calendar identifier. */
static bool ta_calendar_identifier(ta_tinyscript_executor *state, ta_binary64 value, uint8_t *calendar)
{
    *calendar = TA_CALENDAR_ID_ISO8601;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "A calendar must be a string");
    ta_bytes units;
    if (!ta_temporal_units(state, value, &units)) return false;
    if (!ta_iso_calendar_of(units, calendar)) return ta_temporal_range_error(state, "Unknown calendar");
    return ta_intl_calendar_load(state, *calendar);
}

/* GetTemporalCalendarIdentifierWithISODefault. */
static bool ta_calendar_property(ta_tinyscript_executor *state, ta_binary64 item, uint8_t *calendar)
{
    ta_binary64 value;
    *calendar = TA_CALENDAR_ID_ISO8601;
    if (!ta_temporal_get(state, (ta_temporal_property){item, "calendar"}, &value)) return false;
    return ta_tag_kind(value.bits) == TA_VOID || ta_calendar_argument(state, value, calendar);
}

/* calendarName: auto, always, never or critical. */
typedef enum { TA_SHOW_AUTO, TA_SHOW_ALWAYS, TA_SHOW_NEVER, TA_SHOW_CRITICAL } ta_show;
static bool ta_show_calendar(ta_tinyscript_executor *state, ta_binary64 options, ta_show *show)
{
    static const char *const choices[] = {"auto", "always", "never", "critical", NULL};
    int choice;
    if (!ta_temporal_option(state, &(ta_option_request){options, "calendarName", choices, 0}, &choice)) return false;
    *show = (ta_show)choice;
    return true;
}

/* The calendar annotation: auto shows a calendar other than iso8601. */
static void ta_format_calendar(ta_temporal_text *text, ta_show show, uint8_t calendar)
{
    if (show == TA_SHOW_NEVER || (show == TA_SHOW_AUTO && calendar == TA_CALENDAR_ID_ISO8601)) return;
    ta_text_put(text, show == TA_SHOW_CRITICAL ? "[!u-ca=" : "[u-ca=");
    ta_text_put(text, ta_calendar_name((ta_calendar_id)calendar));
    ta_text_put(text, "]");
}

/* --- Property bags ---------------------------------------------------------------------------------- */

/* The fields a property bag may name, in alphabetical order. */
enum { TA_BAG_DAY, TA_BAG_ERA, TA_BAG_ERA_YEAR, TA_BAG_HOUR, TA_BAG_MICROSECOND, TA_BAG_MILLISECOND, TA_BAG_MINUTE, TA_BAG_MONTH,
       TA_BAG_MONTH_CODE, TA_BAG_NANOSECOND, TA_BAG_OFFSET, TA_BAG_SECOND, TA_BAG_TIME_ZONE, TA_BAG_YEAR, TA_BAG_COUNT };
static const char *const ta_bag_names[] = {"day", "era", "eraYear", "hour", "microsecond", "millisecond", "minute", "month", "monthCode",
    "nanosecond", "offset", "second", "timeZone", "year"};
/* The era fields are read only in a calendar that has eras. */
enum { TA_BAGS_ERA = 1u << TA_BAG_ERA | 1u << TA_BAG_ERA_YEAR,
       TA_BAGS_DATE = 1u << TA_BAG_DAY | 1u << TA_BAG_MONTH | 1u << TA_BAG_MONTH_CODE | 1u << TA_BAG_YEAR | TA_BAGS_ERA,
       TA_BAGS_TIME = 1u << TA_BAG_HOUR | 1u << TA_BAG_MICROSECOND | 1u << TA_BAG_MILLISECOND | 1u << TA_BAG_MINUTE |
                      1u << TA_BAG_NANOSECOND | 1u << TA_BAG_SECOND,
       TA_BAGS_YEAR_MONTH = 1u << TA_BAG_MONTH | 1u << TA_BAG_MONTH_CODE | 1u << TA_BAG_YEAR | TA_BAGS_ERA };

/* A bag's fields: numbers, a month code as ta_calendar_date's code, the era's code as ASCII
 * (longer than any era's, era_length is past the array: no era), and the calendar they are in. */
enum { TA_BAG_ERA_CAPACITY = 16 };
typedef struct {
    unsigned present;
    double value[TA_BAG_COUNT];
    ta_time_zone zone;
    int64_t offset;
    uint8_t calendar, era_length, era[TA_BAG_ERA_CAPACITY];
} ta_bag;

/* A month code's month: M01 to M12. */
static bool ta_month_code(ta_tinyscript_executor *state, ta_binary64 value, double *month)
{
    if (ta_object_type(ta_tag_kind(value.bits)) && !ta_binary_primitive(state, &value, TA_HINT_STRING)) return false;
    if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "monthCode must be a string");
    ta_bytes units;
    if (!ta_temporal_units(state, value, &units)) return false;
    /* ParseMonthCode: M01 to M99, a leap month with L; whether the calendar has it is checked
     * when the fields resolve, after the TypeErrors of missing fields. A leap month is 100 more. */
    bool leap = units.length == 8 && units.data[6] == 'L' && !units.data[7];
    if ((units.length != 6 && !leap) || units.data[0] != 'M' || units.data[1] || units.data[3] || units.data[5] || units.data[2] < '0' ||
        units.data[2] > '9' || units.data[4] < '0' || units.data[4] > '9') return ta_temporal_range_error(state, "Invalid monthCode");
    *month = (units.data[2] - '0') * 10 + (units.data[4] - '0');
    if (*month == 0 && !leap) return ta_temporal_range_error(state, "Invalid monthCode");
    if (leap) *month += 100;
    return true;
}

/* The fields a Temporal object's getters would answer, read from its slots. */
typedef struct { const ta_temporal_slots *slots; unsigned wanted; } ta_bag_source;
static void ta_bag_of_object(const ta_tinyscript_executor *state, const ta_bag_source *source, ta_bag *bag)
{
    const ta_temporal_slots *slots = source->slots;
    unsigned wanted = source->wanted;
    ta_iso_date_time local = {slots->value.plain.date, slots->value.plain.time};
    if (slots->kind == TA_TEMPORAL_ZONED_DATE_TIME) local = ta_temporal_local(state, slots->zone, slots->value.epoch);
    unsigned available = 0;
    switch (slots->kind) {
        case TA_TEMPORAL_PLAIN_DATE: available = TA_BAGS_DATE; break;
        case TA_TEMPORAL_PLAIN_DATE_TIME: available = TA_BAGS_DATE | TA_BAGS_TIME; break;
        case TA_TEMPORAL_ZONED_DATE_TIME: available = TA_BAGS_DATE | TA_BAGS_TIME | 1u << TA_BAG_OFFSET; break;
        case TA_TEMPORAL_PLAIN_TIME: available = TA_BAGS_TIME; break;
        case TA_TEMPORAL_PLAIN_YEAR_MONTH: available = TA_BAGS_YEAR_MONTH; break;
        case TA_TEMPORAL_PLAIN_MONTH_DAY: available = 1u << TA_BAG_MONTH_CODE | 1u << TA_BAG_DAY; break;
        default: break;
    }
    ta_calendar calendar = ta_calendar_rules(state, slots->calendar);
    ta_calendar_date date = ta_calendar_from_iso(&calendar, local.date);
    *bag = (ta_bag){.calendar = slots->calendar};
    const double values[TA_BAG_COUNT] = {[TA_BAG_DAY] = date.day, [TA_BAG_HOUR] = local.time.hour, [TA_BAG_MICROSECOND] = local.time.microsecond,
        [TA_BAG_MILLISECOND] = local.time.millisecond, [TA_BAG_MINUTE] = local.time.minute, [TA_BAG_MONTH] = date.month,
        [TA_BAG_MONTH_CODE] = date.code, [TA_BAG_NANOSECOND] = local.time.nanosecond, [TA_BAG_SECOND] = local.time.second,
        [TA_BAG_YEAR] = (double)date.year};
    bag->present = available & wanted & ~(unsigned)TA_BAGS_ERA;
    for (unsigned index = 0; index < TA_BAG_COUNT; ++index) bag->value[index] = values[index];
    bag->offset = slots->kind == TA_TEMPORAL_ZONED_DATE_TIME ? ta_zoned_offset(state, slots) : 0;
}

/* PrepareCalendarFields: each wanted field the bag names, in alphabetical order, converted. */
typedef struct { ta_binary64 item; unsigned wanted; uint8_t calendar; } ta_bag_request;
static bool ta_read_bag(ta_tinyscript_executor *state, ta_bag_request request, ta_bag *bag)
{
    ta_binary64 item = request.item;
    unsigned wanted = request.wanted;
    if (!ta_calendar_has_eras((ta_calendar_id)request.calendar)) wanted &= ~(unsigned)TA_BAGS_ERA;
    *bag = (ta_bag){.calendar = request.calendar};
    const ta_temporal_slots *slots = ta_temporal_at(state, item, 0);
    if (slots) {
        ta_bag_of_object(state, &(ta_bag_source){slots, wanted}, bag);
        return true;
    }
    for (unsigned field = 0; field < TA_BAG_COUNT; ++field) {
        if (!(wanted & 1u << field)) continue;
        ta_binary64 value;
        if (!ta_temporal_get(state, (ta_temporal_property){item, ta_bag_names[field]}, &value)) return false;
        if (ta_tag_kind(value.bits) == TA_VOID) continue;
        bag->present |= 1u << field;
        switch (field) {
            case TA_BAG_MONTH_CODE:
                if (!ta_month_code(state, value, &bag->value[field])) return false;
                break;
            case TA_BAG_ERA: {
                ta_bytes units;
                if (ta_object_type(ta_tag_kind(value.bits)) && !ta_binary_primitive(state, &value, TA_HINT_STRING)) return false;
                if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "era must be a string");
                if (!ta_temporal_units(state, value, &units)) return false;
                bag->era_length = units.length / 2 <= TA_BAG_ERA_CAPACITY ? (uint8_t)(units.length / 2) : TA_BAG_ERA_CAPACITY + 1;
                for (size_t i = 0; i < bag->era_length && i < TA_BAG_ERA_CAPACITY; ++i)
                    bag->era[i] = units.data[2 * i + 1] ? 0xff : units.data[2 * i];
                break;
            }
            case TA_BAG_OFFSET: {
                ta_bytes units;
                if (ta_object_type(ta_tag_kind(value.bits)) && !ta_binary_primitive(state, &value, TA_HINT_STRING)) return false;
                if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "offset must be a string");
                if (!ta_temporal_units(state, value, &units)) return false;
                if (!ta_iso_parse_offset(units, &bag->offset)) return ta_temporal_range_error(state, "Invalid offset");
                break;
            }
            case TA_BAG_TIME_ZONE:
                if (!ta_temporal_zone(state, value, &bag->zone)) return false;
                break;
            default:
                if (!ta_temporal_integer(state, value, &bag->value[field])) return false;
                if ((field == TA_BAG_MONTH || field == TA_BAG_DAY) && bag->value[field] < 1)
                    return ta_temporal_range_error(state, "month and day must be positive");
                break;
        }
    }
    return true;
}

/* CalendarMergeFields: the additional fields over the original; a month or a month code drops
 * the other. */
static void ta_merge_bag(ta_bag *fields, const ta_bag *additional)
{
    unsigned months = 1u << TA_BAG_MONTH | 1u << TA_BAG_MONTH_CODE, years = 1u << TA_BAG_YEAR | TA_BAGS_ERA;
    if (additional->present & months) fields->present &= ~months;
    /* CalendarFieldKeysToIgnore: a year or an era names the year, and drops the others; in the
     * Japanese calendar, whose eras begin within a year, a month or a day drops the era too. */
    if (additional->present & years) fields->present &= ~years;
    /* In a calendar with leap months a month's ordinal depends on the year: a new year keeps the
     * month code and drops the ordinal. */
    bool leap_months = fields->calendar == TA_CALENDAR_ID_HEBREW || fields->calendar == TA_CALENDAR_ID_CHINESE ||
        fields->calendar == TA_CALENDAR_ID_DANGI;
    if (leap_months && additional->present & years) fields->present &= ~(1u << TA_BAG_MONTH);
    if (fields->calendar == TA_CALENDAR_ID_JAPANESE && additional->present & (months | 1u << TA_BAG_DAY)) fields->present &= ~(unsigned)TA_BAGS_ERA;
    if (additional->present & 1u << TA_BAG_ERA) {
        fields->era_length = additional->era_length;
        for (unsigned i = 0; i < TA_BAG_ERA_CAPACITY; ++i) fields->era[i] = additional->era[i];
    }
    for (unsigned field = 0; field < TA_BAG_COUNT; ++field)
        if (additional->present & 1u << field) {
            fields->present |= 1u << field;
            fields->value[field] = additional->value[field];
        }
    if (additional->present & 1u << TA_BAG_OFFSET) fields->offset = additional->offset;
    if (additional->present & 1u << TA_BAG_TIME_ZONE) fields->zone = additional->zone;
}

static bool ta_bag_has(const ta_bag *bag, unsigned field)
{
    return bag->present & 1u << field;
}

/* RegulateISODate on fields that may be far out of range. */
typedef struct { double year, month, day; } ta_fields;
static bool ta_regulate_fields(ta_fields fields, ta_overflow overflow, ta_iso_date *date)
{
    double year = fields.year, month = fields.month, day = fields.day;
    if (overflow == TA_OVERFLOW_REJECT && (month < 1 || month > 12)) return false;
    if (month > 12) month = 12;
    if (!(year > -1e7 && year < 1e7)) {
        /* Far out of range: a year as far out with the same leap rule (the same residue mod 400),
         * so a month-day's overflow is right and a date is still out of range. */
        double residue = year > -3e21 && year < 3e21 ? year - 400 * (double)(int64_t)(year / 400) : 0;
        if (residue < 0) residue += 400;
        year = year < 0 ? -1e7 - 400 + residue : 1e7 + residue;
    }
    int32_t days = ta_iso_days_in_month((int64_t)year, (int32_t)month);
    if (overflow == TA_OVERFLOW_REJECT && (day < 1 || day > days)) return false;
    *date = (ta_iso_date){(int64_t)year, (int32_t)month, day > days ? days : (int32_t)day};
    return true;
}

typedef enum { TA_RESOLVE_DATE, TA_RESOLVE_YEAR_MONTH, TA_RESOLVE_MONTH_DAY } ta_resolve;

/* CalendarResolveFields and CalendarDateFromFields (and the year-month and month-day forms). */
/* A bag to resolve, as what, with which overflow. */
typedef struct { const ta_bag *bag; ta_resolve resolve; ta_overflow overflow; } ta_resolution;

/* The years a month-day's reference date is looked for in, back from the one 1972 ends in: a
 * leap month of the Chinese calendar recurs within them. */
enum { TA_REFERENCE_YEARS = 250 };

/* A calendar's month-day as its reference ISO date: the latest on or before 1972-12-31 that has
 * the month code and day, the day first constrained to the most that month code ever has. */
typedef struct { const ta_calendar *calendar; int32_t code; double day; ta_overflow overflow; } ta_month_day_query;
static bool ta_calendar_month_day(ta_tinyscript_executor *state, const ta_month_day_query *query, ta_iso_date *date)
{
    const ta_calendar *calendar = query->calendar;
    ta_month_day_query constrained = *query;
    if (calendar->id == TA_CALENDAR_ID_CHINESE || calendar->id == TA_CALENDAR_ID_DANGI) {
        /* NonISOMonthDayToISOReferenceDate's Table 6: a leap month's reference year for days 1 to
         * 29 and for day 30 (0: none since 1900, so the leap month is the month it follows). */
        static const int16_t years[12][2] = {{0, 0}, {1947, 0}, {1966, 1955}, {1963, 1944}, {1971, 1952}, {1960, 1941},
                                             {1968, 1938}, {1957, 0}, {2014, 0}, {1984, 0}, {2033, 0}, {0, 0}};
        double day = query->day;
        if (day > 30) {
            if (query->overflow == TA_OVERFLOW_REJECT) return ta_temporal_range_error(state, "Invalid month and day");
            day = 30;
        }
        if (query->code > TA_CALENDAR_LEAP_CODE) {
            int64_t year = years[query->code - TA_CALENDAR_LEAP_CODE - 1][day == 30];
            int32_t month = year ? ta_calendar_month_of_code(calendar, &(ta_calendar_code_query){year, query->code, false}) : 0;
            if (month && day <= ta_calendar_days_in_month(calendar, (ta_calendar_month){year, month})) {
                *date = ta_calendar_to_iso(calendar, &(ta_calendar_date){year, month, query->code, (int32_t)day});
                return true;
            }
            /* Without the host's table the approximation can lack the year's leap month: the
             * search below then finds one. */
            if (!years[query->code - TA_CALENDAR_LEAP_CODE - 1][day == 30]) {
                if (query->overflow == TA_OVERFLOW_REJECT) return ta_temporal_range_error(state, "Invalid month and day");
                constrained.code = query->code - TA_CALENDAR_LEAP_CODE;
            }
        }
        constrained.day = day;
    }
    query = &constrained;
    int64_t last = ta_calendar_from_iso(calendar, (ta_iso_date){1972, 12, 31}).year;
    int32_t most = 0;
    for (int64_t year = last; year > last - TA_REFERENCE_YEARS; --year) {
        int32_t month = ta_calendar_month_of_code(calendar, &(ta_calendar_code_query){year, query->code, false});
        int32_t days = month ? ta_calendar_days_in_month(calendar, (ta_calendar_month){year, month}) : 0;
        if (days > most) most = days;
    }
    double day = query->day;
    if (day > most) {
        if (query->overflow == TA_OVERFLOW_REJECT || !most) return ta_temporal_range_error(state, "Invalid month and day");
        day = most;
    }
    for (int64_t year = last; year > last - TA_REFERENCE_YEARS; --year) {
        int32_t month = ta_calendar_month_of_code(calendar, &(ta_calendar_code_query){year, query->code, false});
        if (!month || day > ta_calendar_days_in_month(calendar, (ta_calendar_month){year, month})) continue;
        *date = ta_calendar_to_iso(calendar, &(ta_calendar_date){year, month, query->code, (int32_t)day});
        if (ta_iso_compare_date(*date, (ta_iso_date){1972, 12, 31}) <= 0) return true;
    }
    return ta_temporal_range_error(state, "Invalid month and day");
}

/* CalendarResolveFields and CalendarDateToISO in a calendar other than iso8601. */
static bool ta_resolve_calendar_bag(ta_tinyscript_executor *state, const ta_resolution *resolution, ta_iso_date *date)
{
    const ta_bag *bag = resolution->bag;
    ta_resolve resolve = resolution->resolve;
    bool reject = resolution->overflow == TA_OVERFLOW_REJECT;
    ta_calendar calendar = ta_calendar_rules(state, bag->calendar);
    bool year = ta_bag_has(bag, TA_BAG_YEAR), era = ta_bag_has(bag, TA_BAG_ERA), month = ta_bag_has(bag, TA_BAG_MONTH),
         code = ta_bag_has(bag, TA_BAG_MONTH_CODE);
    if (era != ta_bag_has(bag, TA_BAG_ERA_YEAR)) return ta_temporal_type_error(state, "era and eraYear go together");
    if (resolve != TA_RESOLVE_MONTH_DAY && !year && !era) return ta_temporal_type_error(state, "year is required");
    if (!month && !code) return ta_temporal_type_error(state, "month or monthCode is required");
    if (resolve != TA_RESOLVE_YEAR_MONTH && !ta_bag_has(bag, TA_BAG_DAY)) return ta_temporal_type_error(state, "day is required");
    if (resolve == TA_RESOLVE_MONTH_DAY && !code && !year && !era) return ta_temporal_type_error(state, "monthCode or a year is required");
    /* A month's ordinal names a month only in a year. */
    if (resolve == TA_RESOLVE_MONTH_DAY && month && !year && !era) return ta_temporal_type_error(state, "month needs a year");
    int32_t code_value = code ? (int32_t)bag->value[TA_BAG_MONTH_CODE] : 0;
    if (code && !ta_calendar_code_valid(calendar.id, code_value)) return ta_temporal_range_error(state, "Invalid monthCode for the calendar");
    double year_value = bag->value[TA_BAG_YEAR];
    if (era) {
        double era_year = bag->value[TA_BAG_ERA_YEAR];
        int64_t from_era;
        if (!(era_year > -1e9 && era_year < 1e9)) return ta_temporal_range_error(state, "Date out of range");
        if (bag->era_length > TA_BAG_ERA_CAPACITY ||
            !ta_calendar_year_of_era(calendar.id, &(ta_calendar_era_input){{bag->era, bag->era_length}, (int64_t)era_year}, &from_era))
            return ta_temporal_range_error(state, "Invalid era for the calendar");
        if (year && year_value != (double)from_era) return ta_temporal_range_error(state, "year and era disagree");
        year_value = (double)from_era;
        year = true;
    }
    double day = resolve == TA_RESOLVE_YEAR_MONTH ? 1 : bag->value[TA_BAG_DAY];
    if (resolve == TA_RESOLVE_MONTH_DAY && !year)
        return ta_calendar_month_day(state, &(ta_month_day_query){&calendar, code_value, day, resolution->overflow}, date);
    /* A year no date within Temporal's limits has is refused before its months are counted. */
    int64_t first = ta_calendar_from_iso(&calendar, (ta_iso_date){-271821, 4, 19}).year,
            final = ta_calendar_from_iso(&calendar, (ta_iso_date){275760, 9, 13}).year;
    if (!(year_value >= (double)first && year_value <= (double)final)) return ta_temporal_range_error(state, "Date out of range");
    int64_t year_number = (int64_t)year_value;
    int32_t ordinal, count = ta_calendar_months_in_year(&calendar, year_number);
    if (code) {
        ordinal = ta_calendar_month_of_code(&calendar, &(ta_calendar_code_query){year_number, code_value, !reject});
        if (!ordinal) return ta_temporal_range_error(state, "The year has no such month");
        if (month && bag->value[TA_BAG_MONTH] != ordinal) return ta_temporal_range_error(state, "month and monthCode disagree");
    } else {
        double month_value = bag->value[TA_BAG_MONTH];
        if (month_value > count) {
            if (reject) return ta_temporal_range_error(state, "Invalid month");
            month_value = count;
        }
        ordinal = (int32_t)month_value;
    }
    int32_t days = ta_calendar_days_in_month(&calendar, (ta_calendar_month){year_number, ordinal});
    if (day > days) {
        if (reject) return ta_temporal_range_error(state, "Invalid day");
        day = days;
    }
    ta_calendar_date found = {year_number, ordinal, ta_calendar_code_of(&calendar, (ta_calendar_month){year_number, ordinal}), (int32_t)day};
    if (resolve == TA_RESOLVE_MONTH_DAY)
        return ta_calendar_month_day(state, &(ta_month_day_query){&calendar, found.code, found.day, resolution->overflow}, date);
    *date = ta_calendar_to_iso(&calendar, &found);
    if (resolve == TA_RESOLVE_YEAR_MONTH)
        return ta_iso_year_month_within_limits(date->year, date->month) || ta_temporal_range_error(state, "Year and month out of range");
    return ta_iso_date_within_limits(*date) || ta_temporal_range_error(state, "Date out of range");
}

static bool ta_resolve_bag(ta_tinyscript_executor *state, ta_resolution resolution, ta_iso_date *date)
{
    const ta_bag *bag = resolution.bag;
    if (bag->calendar != TA_CALENDAR_ID_ISO8601) return ta_resolve_calendar_bag(state, &resolution, date);
    ta_resolve resolve = resolution.resolve;
    ta_overflow overflow = resolution.overflow;
    bool year = ta_bag_has(bag, TA_BAG_YEAR), month = ta_bag_has(bag, TA_BAG_MONTH), code = ta_bag_has(bag, TA_BAG_MONTH_CODE);
    if (resolve != TA_RESOLVE_MONTH_DAY && !year) return ta_temporal_type_error(state, "year is required");
    if (!month && !code) return ta_temporal_type_error(state, "month or monthCode is required");
    if (resolve != TA_RESOLVE_YEAR_MONTH && !ta_bag_has(bag, TA_BAG_DAY)) return ta_temporal_type_error(state, "day is required");
    double month_value = code ? bag->value[TA_BAG_MONTH_CODE] : bag->value[TA_BAG_MONTH];
    if (code && month_value > 12) return ta_temporal_range_error(state, "Invalid monthCode for the iso8601 calendar");
    if (code && month && bag->value[TA_BAG_MONTH] != month_value) return ta_temporal_range_error(state, "month and monthCode disagree");
    double day = resolve == TA_RESOLVE_YEAR_MONTH ? 1 : bag->value[TA_BAG_DAY];
    if (resolve == TA_RESOLVE_MONTH_DAY) {
        /* The year, when given, applies the overflow (a 29 February in a common year). */
        if (year) {
            ta_iso_date checked;
            if (!ta_regulate_fields((ta_fields){bag->value[TA_BAG_YEAR], month_value, day}, overflow, &checked))
                return ta_temporal_range_error(state, "Invalid date");
            month_value = checked.month;
            day = checked.day;
        }
        if (!ta_regulate_fields((ta_fields){1972, month_value, day}, overflow, date)) return ta_temporal_range_error(state, "Invalid month and day");
        return true;
    }
    if (!ta_regulate_fields((ta_fields){bag->value[TA_BAG_YEAR], month_value, day}, overflow, date)) return ta_temporal_range_error(state, "Invalid date");
    if (resolve == TA_RESOLVE_YEAR_MONTH)
        return ta_iso_year_month_within_limits(date->year, date->month) || ta_temporal_range_error(state, "Year and month out of range");
    return ta_iso_date_within_limits(*date) || ta_temporal_range_error(state, "Date out of range");
}

/* A bag's time fields, regulated (ToTemporalTimeRecord's defaults and RegulateTime). */
static bool ta_resolve_time(ta_tinyscript_executor *state, ta_resolution resolution, ta_iso_time *time)
{
    const ta_bag *bag = resolution.bag;
    ta_overflow overflow = resolution.overflow;
    static const uint8_t fields[] = {TA_BAG_HOUR, TA_BAG_MINUTE, TA_BAG_SECOND, TA_BAG_MILLISECOND, TA_BAG_MICROSECOND, TA_BAG_NANOSECOND};
    static const double limits[] = {23, 59, 59, 999, 999, 999};
    int32_t parts[6];
    for (unsigned index = 0; index < 6; ++index) {
        double value = ta_bag_has(bag, fields[index]) ? bag->value[fields[index]] : 0;
        if (value < 0 || value > limits[index]) {
            if (overflow == TA_OVERFLOW_REJECT) return ta_temporal_range_error(state, "Time field out of range");
            value = value < 0 ? 0 : limits[index];
        }
        parts[index] = (int32_t)value;
    }
    *time = (ta_iso_time){parts[0], parts[1], parts[2], parts[3], parts[4], parts[5]};
    return true;
}

/* RejectTemporalLikeObject. */
static bool ta_reject_temporal_like(ta_tinyscript_executor *state, ta_binary64 item)
{
    if (!ta_object_type(ta_tag_kind(item.bits))) return ta_temporal_type_error(state, "with requires an object");
    if (ta_temporal_at(state, item, 0)) return ta_temporal_type_error(state, "with takes a property bag, not a Temporal object");
    ta_binary64 value;
    if (!ta_temporal_get(state, (ta_temporal_property){item, "calendar"}, &value)) return false;
    if (ta_tag_kind(value.bits) != TA_VOID) return ta_temporal_type_error(state, "with does not take a calendar");
    if (!ta_temporal_get(state, (ta_temporal_property){item, "timeZone"}, &value)) return false;
    if (ta_tag_kind(value.bits) != TA_VOID) return ta_temporal_type_error(state, "with does not take a timeZone");
    return true;
}

/* --- Conversions to Temporal objects --------------------------------------------------------------- */

/* A conversion's argument, its options, and where its calendar goes (NULL: nowhere). */
typedef struct { ta_binary64 item, options; uint8_t *calendar; } ta_temporal_input;

static uint8_t *ta_calendar_out(const ta_temporal_input *input, uint8_t *scratch)
{
    return input->calendar ? input->calendar : scratch;
}

/* An ISO string's parse for a goal, refusing Z where it is no plain time, and unknown calendars. */
typedef struct { ta_binary64 item; ta_parse_goal goal; } ta_parse_request;
static bool ta_parse_argument(ta_tinyscript_executor *state, ta_parse_request request, ta_iso_parse *parsed)
{
    ta_binary64 item = request.item;
    ta_parse_goal goal = request.goal;
    ta_bytes units;
    if (!ta_temporal_units(state, item, &units)) return false;
    if (!ta_iso_parse_text(units, goal, parsed)) return ta_temporal_range_error(state, "Invalid ISO 8601 string");
    if (parsed->utc && goal != TA_PARSE_INSTANT && goal != TA_PARSE_ZONED)
        return ta_temporal_range_error(state, "A UTC designator is not allowed for a plain date or time");
    if (parsed->calendar_unknown && goal != TA_PARSE_TIME && goal != TA_PARSE_INSTANT) return ta_temporal_range_error(state, "Unknown calendar");
    return goal == TA_PARSE_TIME || goal == TA_PARSE_INSTANT || ta_intl_calendar_load(state, parsed->calendar);
}

static bool ta_read_overflow(ta_tinyscript_executor *state, ta_binary64 options_value, ta_overflow *overflow)
{
    ta_binary64 options;
    return ta_temporal_options(state, options_value, &options) && ta_temporal_overflow(state, options, overflow);
}

/* A date's year-month or month-day in a calendar as its reference ISO date: the first day of
 * its month, or the latest date on or before 1972-12-31 with its month code and day (in
 * iso8601, the first of the month and 1972). */
typedef struct { uint8_t calendar; ta_temporal_kind kind; ta_iso_date date; } ta_reference_request;
static bool ta_calendar_reference(ta_tinyscript_executor *state, const ta_reference_request *request, ta_iso_date *out)
{
    ta_iso_date date = request->date;
    if (request->calendar == TA_CALENDAR_ID_ISO8601) {
        *out = request->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH ? (ta_iso_date){date.year, date.month, 1} : (ta_iso_date){1972, date.month, date.day};
        return true;
    }
    ta_calendar calendar = ta_calendar_rules(state, request->calendar);
    ta_calendar_date found = ta_calendar_from_iso(&calendar, date);
    if (request->kind == TA_TEMPORAL_PLAIN_MONTH_DAY)
        return ta_calendar_month_day(state, &(ta_month_day_query){&calendar, found.code, found.day, TA_OVERFLOW_CONSTRAIN}, out);
    found.day = 1;
    *out = ta_calendar_to_iso(&calendar, &found);
    return true;
}

/* ToTemporalDate. */
static bool ta_to_date(ta_tinyscript_executor *state, ta_temporal_input input, ta_iso_date *date)
{
    ta_binary64 item = input.item, options = input.options;
    uint8_t scratch, *calendar = ta_calendar_out(&input, &scratch);
    ta_overflow overflow;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, 0);
        if (slots && (slots->kind == TA_TEMPORAL_PLAIN_DATE || slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME || slots->kind == TA_TEMPORAL_ZONED_DATE_TIME)) {
            *date = slots->kind == TA_TEMPORAL_ZONED_DATE_TIME ? ta_temporal_local(state, slots->zone, slots->value.epoch).date : slots->value.plain.date;
            *calendar = slots->calendar;
            return ta_read_overflow(state, options, &overflow);
        }
        ta_bag bag;
        return ta_calendar_property(state, item, calendar) && ta_read_bag(state, (ta_bag_request){item, TA_BAGS_DATE, *calendar}, &bag) &&
            ta_read_overflow(state, options, &overflow) && ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_DATE, overflow}, date);
    }
    if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a date, an object or a string");
    ta_iso_parse parsed;
    if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_DATE_TIME}, &parsed)) return false;
    if (!ta_iso_date_within_limits(parsed.date)) return ta_temporal_range_error(state, "Date out of range");
    *date = parsed.date;
    *calendar = parsed.calendar;
    return ta_read_overflow(state, options, &overflow);
}

/* ToTemporalDateTime. */
static bool ta_to_date_time(ta_tinyscript_executor *state, ta_temporal_input input, ta_iso_date_time *value)
{
    ta_binary64 item = input.item, options = input.options;
    uint8_t scratch, *calendar = ta_calendar_out(&input, &scratch);
    ta_overflow overflow;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, 0);
        if (slots && (slots->kind == TA_TEMPORAL_PLAIN_DATE || slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME || slots->kind == TA_TEMPORAL_ZONED_DATE_TIME)) {
            if (slots->kind == TA_TEMPORAL_ZONED_DATE_TIME) *value = ta_temporal_local(state, slots->zone, slots->value.epoch);
            else *value = (ta_iso_date_time){slots->value.plain.date, slots->kind == TA_TEMPORAL_PLAIN_DATE ? ta_midnight : slots->value.plain.time};
            *calendar = slots->calendar;
            return ta_read_overflow(state, options, &overflow);
        }
        ta_bag bag;
        if (!ta_calendar_property(state, item, calendar) || !ta_read_bag(state, (ta_bag_request){item, TA_BAGS_DATE | TA_BAGS_TIME, *calendar}, &bag) ||
            !ta_read_overflow(state, options, &overflow) || !ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_DATE, overflow}, &value->date) ||
            !ta_resolve_time(state, (ta_resolution){&bag, TA_RESOLVE_DATE, overflow}, &value->time)) return false;
    } else {
        if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a date-time, an object or a string");
        ta_iso_parse parsed;
        if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_DATE_TIME}, &parsed) || !ta_read_overflow(state, options, &overflow)) return false;
        *value = (ta_iso_date_time){parsed.date, parsed.time};
        *calendar = parsed.calendar;
    }
    return ta_iso_date_time_within_limits(value) || ta_temporal_range_error(state, "Date-time out of range");
}

/* ToTemporalTime. */
static bool ta_to_time(ta_tinyscript_executor *state, ta_temporal_input input, ta_iso_time *time)
{
    ta_binary64 item = input.item, options = input.options;
    ta_overflow overflow;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, 0);
        if (slots && (slots->kind == TA_TEMPORAL_PLAIN_TIME || slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME || slots->kind == TA_TEMPORAL_ZONED_DATE_TIME)) {
            *time = slots->kind == TA_TEMPORAL_ZONED_DATE_TIME ? ta_temporal_local(state, slots->zone, slots->value.epoch).time : slots->value.plain.time;
            return ta_read_overflow(state, options, &overflow);
        }
        ta_bag bag;
        if (!ta_read_bag(state, (ta_bag_request){item, TA_BAGS_TIME, TA_CALENDAR_ID_ISO8601}, &bag)) return false;
        if (!(bag.present & TA_BAGS_TIME)) return ta_temporal_type_error(state, "A time-like object names no time field");
        return ta_read_overflow(state, options, &overflow) && ta_resolve_time(state, (ta_resolution){&bag, TA_RESOLVE_DATE, overflow}, time);
    }
    if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a time, an object or a string");
    ta_iso_parse parsed;
    if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_TIME}, &parsed)) return false;
    *time = parsed.time;
    return ta_read_overflow(state, options, &overflow);
}

/* ToTemporalYearMonth: the reference day is the first of the month. */
static bool ta_to_year_month(ta_tinyscript_executor *state, ta_temporal_input input, ta_iso_date *date)
{
    ta_binary64 item = input.item, options = input.options;
    uint8_t scratch, *calendar = ta_calendar_out(&input, &scratch);
    ta_overflow overflow;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, TA_TEMPORAL_PLAIN_YEAR_MONTH);
        if (slots) {
            *date = slots->value.plain.date;
            *calendar = slots->calendar;
            return ta_read_overflow(state, options, &overflow);
        }
        ta_bag bag;
        return ta_calendar_property(state, item, calendar) && ta_read_bag(state, (ta_bag_request){item, TA_BAGS_YEAR_MONTH, *calendar}, &bag) &&
            ta_read_overflow(state, options, &overflow) && ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_YEAR_MONTH, overflow}, date);
    }
    if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a year-month, an object or a string");
    ta_iso_parse parsed;
    if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_YEAR_MONTH}, &parsed) || !ta_read_overflow(state, options, &overflow)) return false;
    *calendar = parsed.calendar;
    if (!ta_calendar_reference(state, &(ta_reference_request){parsed.calendar, TA_TEMPORAL_PLAIN_YEAR_MONTH, parsed.date}, date)) return false;
    return ta_iso_year_month_within_limits(date->year, date->month) || ta_temporal_range_error(state, "Year and month out of range");
}

/* ToTemporalMonthDay: the reference year is 1972, or the latest before in another calendar. */
static bool ta_to_month_day(ta_tinyscript_executor *state, ta_temporal_input input, ta_iso_date *date)
{
    ta_binary64 item = input.item, options = input.options;
    uint8_t scratch, *calendar = ta_calendar_out(&input, &scratch);
    ta_overflow overflow;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, TA_TEMPORAL_PLAIN_MONTH_DAY);
        if (slots) {
            *date = slots->value.plain.date;
            *calendar = slots->calendar;
            return ta_read_overflow(state, options, &overflow);
        }
        ta_bag bag;
        return ta_calendar_property(state, item, calendar) && ta_read_bag(state, (ta_bag_request){item, TA_BAGS_DATE, *calendar}, &bag) &&
            ta_read_overflow(state, options, &overflow) && ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_MONTH_DAY, overflow}, date);
    }
    if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a month-day, an object or a string");
    ta_iso_parse parsed;
    if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_MONTH_DAY}, &parsed) || !ta_read_overflow(state, options, &overflow)) return false;
    *calendar = parsed.calendar;
    if (parsed.calendar != TA_CALENDAR_ID_ISO8601 && !ta_iso_date_within_limits(parsed.date)) return ta_temporal_range_error(state, "Date out of range");
    return ta_calendar_reference(state, &(ta_reference_request){parsed.calendar, TA_TEMPORAL_PLAIN_MONTH_DAY, parsed.date}, date);
}

/* The disambiguation and offset options. */
typedef enum { TA_OFFSET_PREFER, TA_OFFSET_USE, TA_OFFSET_IGNORE, TA_OFFSET_REJECT } ta_offset_option;
/* The disambiguation option (ta_disambiguation). */
static bool ta_disambiguation_option(ta_tinyscript_executor *state, ta_binary64 options, uint8_t *disambiguation)
{
    static const char *const disambiguations[] = {"compatible", "earlier", "later", "reject", NULL};
    int choice;
    if (!ta_temporal_option(state, &(ta_option_request){options, "disambiguation", disambiguations, 0}, &choice)) return false;
    *disambiguation = (uint8_t)choice;
    return true;
}

/* The disambiguation option, the offset option (its fallback set in choice before) and the overflow option. */
typedef struct { ta_offset_option offset; ta_overflow overflow; uint8_t disambiguation; } ta_zoned_choice;
static bool ta_zoned_options(ta_tinyscript_executor *state, ta_binary64 options, ta_zoned_choice *choice)
{
    ta_offset_option fallback = choice->offset;
    ta_offset_option *offset = &choice->offset;
    ta_overflow *overflow = &choice->overflow;
    static const char *const offsets[] = {"prefer", "use", "ignore", "reject", NULL};
    int option;
    if (!ta_disambiguation_option(state, options, &choice->disambiguation) ||
        !ta_temporal_option(state, &(ta_option_request){options, "offset", offsets, (int)fallback}, &option) ||
        !ta_temporal_overflow(state, options, overflow)) return false;
    *offset = (ta_offset_option)option;
    return true;
}

/* How an offset is taken (InterpretISODateTimeOffset's offsetBehaviour). */
typedef enum { TA_BEHAVIOUR_OPTION, TA_BEHAVIOUR_EXACT, TA_BEHAVIOUR_WALL } ta_offset_behaviour;
typedef struct {
    ta_iso_date_time local;
    ta_offset_behaviour behaviour;
    int64_t offset;
    ta_time_zone zone;
    ta_offset_option option;
    bool match_minutes, start_of_day;
    uint8_t disambiguation;
} ta_offset_request;

/* InterpretISODateTimeOffset. */
static bool ta_interpret_offset(ta_tinyscript_executor *state, const ta_offset_request *request, ta_wide *epoch)
{
    if (!ta_iso_date_time_within_limits(&request->local)) return ta_temporal_range_error(state, "Date-time out of range");
    if (request->start_of_day) return ta_start_of_day(state, (ta_zoned_date){request->local.date, request->zone}, epoch);
    ta_zone_query query = {request->zone, request->local, request->disambiguation};
    if (request->behaviour == TA_BEHAVIOUR_EXACT || (request->behaviour == TA_BEHAVIOUR_OPTION && request->option == TA_OFFSET_USE)) {
        *epoch = ta_wide_subtract(ta_iso_epoch_nanoseconds(&request->local), ta_wide_of(request->offset));
        return ta_valid_epoch(state, *epoch);
    }
    if (request->behaviour == TA_BEHAVIOUR_OPTION && request->option != TA_OFFSET_IGNORE) {
        /* CheckISODaysRange on the wall-clock date, before the offset is matched. */
        int64_t days = ta_iso_epoch_days(request->local.date);
        if (days < -100000000 || days > 100000000) return ta_temporal_range_error(state, "Date-time out of range");
        /* The instant with that wall-clock time whose offset is the one given (to the minute, when
         * that is how it was written). */
        ta_wide utc = ta_iso_epoch_nanoseconds(&request->local);
        ta_zone_candidates possible;
        ta_zone_possible(state, &query, &possible);
        for (unsigned i = 0; i < possible.count; ++i) {
            ta_wide difference = ta_wide_subtract(utc, possible.epochs[i]);
            int64_t offset = (int64_t)difference.low;
            int64_t rounded = (offset >= 0 ? offset + 30000000000 : offset - 30000000000) / 60000000000 * 60000000000;
            if (offset == request->offset || (request->match_minutes && rounded == request->offset)) {
                *epoch = possible.epochs[i];
                return ta_valid_epoch(state, *epoch);
            }
        }
        if (request->option == TA_OFFSET_REJECT) return ta_temporal_range_error(state, "Offset does not match the time zone");
    }
    return ta_epoch_for(state, &query, epoch);
}

/* ToTemporalZonedDateTime. */
static bool ta_to_zoned(ta_tinyscript_executor *state, ta_temporal_input input, ta_temporal_slots *zoned)
{
    ta_binary64 item = input.item, options_value = input.options;
    ta_binary64 options;
    ta_zoned_choice choice = {TA_OFFSET_REJECT, TA_OVERFLOW_CONSTRAIN, TA_DISAMBIGUATE_COMPATIBLE};
    ta_offset_request request = {.behaviour = TA_BEHAVIOUR_OPTION};
    uint8_t calendar = TA_CALENDAR_ID_ISO8601;
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, TA_TEMPORAL_ZONED_DATE_TIME);
        if (slots) {
            *zoned = *slots;
            return ta_temporal_options(state, options_value, &options) && ta_zoned_options(state, options, &choice);
        }
        ta_bag bag;
        if (!ta_calendar_property(state, item, &calendar) ||
            !ta_read_bag(state, (ta_bag_request){item, TA_BAGS_DATE | TA_BAGS_TIME | 1u << TA_BAG_OFFSET | 1u << TA_BAG_TIME_ZONE, calendar}, &bag))
            return false;
        if (!ta_bag_has(&bag, TA_BAG_TIME_ZONE)) return ta_temporal_type_error(state, "timeZone is required");
        if (!ta_bag_has(&bag, TA_BAG_OFFSET)) request.behaviour = TA_BEHAVIOUR_WALL;
        if (!ta_temporal_options(state, options_value, &options) || !ta_zoned_options(state, options, &choice) ||
            !ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_DATE, choice.overflow}, &request.local.date) ||
            !ta_resolve_time(state, (ta_resolution){&bag, TA_RESOLVE_DATE, choice.overflow}, &request.local.time)) return false;
        request.zone = bag.zone;
        request.offset = bag.offset;
    } else {
        if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected a zoned date-time, an object or a string");
        ta_iso_parse parsed;
        ta_bytes units;
        if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_ZONED}, &parsed)) return false;
        request.zone = ta_iso_zone_of(&parsed);
        if (parsed.zone == TA_PARSED_ZONE_NAMED &&
            (!ta_temporal_units(state, item, &units) || !ta_parsed_named_zone(state, &(ta_zone_text){units, &parsed}, &request.zone))) return false;
        request.behaviour = parsed.utc ? TA_BEHAVIOUR_EXACT : parsed.has_offset ? TA_BEHAVIOUR_OPTION : TA_BEHAVIOUR_WALL;
        request.offset = parsed.offset;
        request.match_minutes = !parsed.offset_sub_minute;
        request.start_of_day = !parsed.has_time;
        request.local = (ta_iso_date_time){parsed.date, parsed.time};
        calendar = parsed.calendar;
        if (!ta_temporal_options(state, options_value, &options) || !ta_zoned_options(state, options, &choice)) return false;
    }
    request.option = choice.offset;
    request.disambiguation = choice.disambiguation;
    *zoned = (ta_temporal_slots){.kind = TA_TEMPORAL_ZONED_DATE_TIME, .calendar = calendar, .zone = request.zone};
    return ta_interpret_offset(state, &request, &zoned->value.epoch);
}

/* ToTemporalInstant. */
static bool ta_to_instant(ta_tinyscript_executor *state, ta_binary64 item, ta_wide *epoch)
{
    if (ta_object_type(ta_tag_kind(item.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, item, 0);
        if (slots && (slots->kind == TA_TEMPORAL_INSTANT || slots->kind == TA_TEMPORAL_ZONED_DATE_TIME)) {
            *epoch = slots->value.epoch;
            return true;
        }
        if (!ta_binary_primitive(state, &item, TA_HINT_STRING)) return false;
    }
    if (ta_tag_kind(item.bits) != TA_STRING) return ta_temporal_type_error(state, "Expected an instant or a string");
    ta_iso_parse parsed;
    if (!ta_parse_argument(state, (ta_parse_request){item, TA_PARSE_INSTANT}, &parsed)) return false;
    ta_iso_date_time local = {parsed.date, parsed.time};
    if (!ta_iso_date_time_within_limits(&local)) return ta_temporal_range_error(state, "Date-time out of range");
    *epoch = ta_wide_subtract(ta_iso_epoch_nanoseconds(&local), ta_wide_of(parsed.utc ? 0 : parsed.offset));
    return ta_valid_epoch(state, *epoch);
}

bool ta_temporal_relative_to(ta_tinyscript_executor *state, ta_binary64 options, ta_relative_to *relative)
{
    *relative = (ta_relative_to){.kind = TA_RELATIVE_NONE};
    if (ta_tag_kind(options.bits) == TA_VOID) return true;
    ta_binary64 value;
    if (!ta_temporal_get(state, (ta_temporal_property){options, "relativeTo"}, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    ta_offset_request request = {.behaviour = TA_BEHAVIOUR_OPTION, .option = TA_OFFSET_REJECT};
    bool zoned;
    uint8_t calendar = TA_CALENDAR_ID_ISO8601;
    if (ta_object_type(ta_tag_kind(value.bits))) {
        const ta_temporal_slots *slots = ta_temporal_at(state, value, 0);
        if (slots && slots->kind == TA_TEMPORAL_ZONED_DATE_TIME) {
            *relative = (ta_relative_to){TA_RELATIVE_ZONED, {0, 1, 1}, slots->value.epoch, slots->zone, slots->calendar};
            return true;
        }
        if (slots && (slots->kind == TA_TEMPORAL_PLAIN_DATE || slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME)) {
            *relative = (ta_relative_to){TA_RELATIVE_PLAIN, slots->value.plain.date, ta_wide_of(0), {TA_ZONE_UTC, 0}, slots->calendar};
            return true;
        }
        ta_bag bag;
        if (!ta_calendar_property(state, value, &calendar) ||
            !ta_read_bag(state, (ta_bag_request){value, TA_BAGS_DATE | TA_BAGS_TIME | 1u << TA_BAG_OFFSET | 1u << TA_BAG_TIME_ZONE, calendar}, &bag) ||
            !ta_resolve_bag(state, (ta_resolution){&bag, TA_RESOLVE_DATE, TA_OVERFLOW_CONSTRAIN}, &request.local.date) ||
            !ta_resolve_time(state, (ta_resolution){&bag, TA_RESOLVE_DATE, TA_OVERFLOW_CONSTRAIN}, &request.local.time)) return false;
        zoned = ta_bag_has(&bag, TA_BAG_TIME_ZONE);
        request.zone = bag.zone;
        request.offset = bag.offset;
        if (!ta_bag_has(&bag, TA_BAG_OFFSET)) request.behaviour = TA_BEHAVIOUR_WALL;
    } else {
        if (ta_tag_kind(value.bits) != TA_STRING) return ta_temporal_type_error(state, "relativeTo must be a Temporal object, an object or a string");
        ta_iso_parse parsed;
        ta_bytes units;
        if (!ta_temporal_units(state, value, &units)) return false;
        if (!ta_iso_parse_text(units, TA_PARSE_ZONED, &parsed) && !ta_iso_parse_text(units, TA_PARSE_DATE_TIME, &parsed))
            return ta_temporal_range_error(state, "Invalid ISO 8601 string");
        if (parsed.calendar_unknown) return ta_temporal_range_error(state, "Unknown calendar");
        if (!ta_intl_calendar_load(state, parsed.calendar)) return false;
        calendar = parsed.calendar;
        zoned = parsed.zone != TA_PARSED_ZONE_NONE;
        if (!zoned && parsed.utc) return ta_temporal_range_error(state, "A UTC designator needs a time zone annotation");
        request.zone = ta_iso_zone_of(&parsed);
        if (parsed.zone == TA_PARSED_ZONE_NAMED && !ta_parsed_named_zone(state, &(ta_zone_text){units, &parsed}, &request.zone)) return false;
        request.start_of_day = !parsed.has_time;
        request.behaviour = parsed.utc ? TA_BEHAVIOUR_EXACT : parsed.has_offset ? TA_BEHAVIOUR_OPTION : TA_BEHAVIOUR_WALL;
        request.offset = parsed.offset;
        request.match_minutes = !parsed.offset_sub_minute;
        request.local = (ta_iso_date_time){parsed.date, parsed.time};
    }
    if (!zoned) {
        if (!ta_iso_date_within_limits(request.local.date)) return ta_temporal_range_error(state, "Date out of range");
        *relative = (ta_relative_to){TA_RELATIVE_PLAIN, request.local.date, ta_wide_of(0), {TA_ZONE_UTC, 0}, calendar};
        return true;
    }
    *relative = (ta_relative_to){TA_RELATIVE_ZONED, {0, 1, 1}, ta_wide_of(0), request.zone, calendar};
    return ta_interpret_offset(state, &request, &relative->epoch);
}

/* --- Making objects ---------------------------------------------------------------------------------- */

/* A plain object's kind, calendar and date and time. */
typedef struct { ta_temporal_kind kind; uint8_t calendar; ta_iso_date_time value; } ta_plain_make;
static bool ta_make_plain(ta_tinyscript_executor *state, const ta_plain_make *make)
{
    ta_temporal_slots slots = {.kind = (uint8_t)make->kind, .calendar = make->calendar};
    slots.value.plain.date = make->value.date;
    slots.value.plain.time = make->value.time;
    return ta_temporal_object(state, &slots, ta_pack_value(TA_VOID, 0));
}

static bool ta_make_date(ta_tinyscript_executor *state, ta_iso_date date, uint8_t calendar)
{
    if (!ta_iso_date_within_limits(date)) return ta_temporal_range_error(state, "Date out of range");
    return ta_make_plain(state, &(ta_plain_make){TA_TEMPORAL_PLAIN_DATE, calendar, {date, ta_midnight}});
}

static bool ta_make_date_time(ta_tinyscript_executor *state, const ta_iso_date_time *value, uint8_t calendar)
{
    if (!ta_iso_date_time_within_limits(value)) return ta_temporal_range_error(state, "Date-time out of range");
    return ta_make_plain(state, &(ta_plain_make){TA_TEMPORAL_PLAIN_DATE_TIME, calendar, *value});
}

static bool ta_make_time(ta_tinyscript_executor *state, ta_iso_time time)
{
    return ta_make_plain(state, &(ta_plain_make){TA_TEMPORAL_PLAIN_TIME, TA_CALENDAR_ID_ISO8601, {{1972, 1, 1}, time}});
}

/* A year-month or a month-day from its reference ISO date. */
static bool ta_make_year_month(ta_tinyscript_executor *state, ta_iso_date date, uint8_t calendar)
{
    if (!ta_iso_year_month_within_limits(date.year, date.month)) return ta_temporal_range_error(state, "Year and month out of range");
    return ta_make_plain(state, &(ta_plain_make){TA_TEMPORAL_PLAIN_YEAR_MONTH, calendar, {date, ta_midnight}});
}

static bool ta_make_month_day(ta_tinyscript_executor *state, ta_iso_date date, uint8_t calendar)
{
    return ta_make_plain(state, &(ta_plain_make){TA_TEMPORAL_PLAIN_MONTH_DAY, calendar, {date, ta_midnight}});
}

static bool ta_make_instant(ta_tinyscript_executor *state, ta_wide epoch)
{
    if (!ta_valid_epoch(state, epoch)) return false;
    ta_temporal_slots slots = {.kind = TA_TEMPORAL_INSTANT};
    slots.value.epoch = epoch;
    return ta_temporal_object(state, &slots, ta_pack_value(TA_VOID, 0));
}

/* A zoned date-time's exact time, time zone and calendar. */
typedef struct { ta_wide epoch; ta_time_zone zone; uint8_t calendar; } ta_zoned_make;
static bool ta_make_zoned(ta_tinyscript_executor *state, const ta_zoned_make *make)
{
    if (!ta_valid_epoch(state, make->epoch)) return false;
    ta_temporal_slots slots = {.kind = TA_TEMPORAL_ZONED_DATE_TIME, .calendar = make->calendar, .zone = make->zone};
    slots.value.epoch = make->epoch;
    return ta_temporal_object(state, &slots, ta_pack_value(TA_VOID, 0));
}

static void ta_negate_duration(ta_duration *duration)
{
    for (unsigned index = 0; index < TA_DURATION_FIELDS; ++index) duration->field[index] = -duration->field[index];
}

static void ta_negate_internal(ta_internal_duration *internal)
{
    internal->date = (ta_date_duration){-internal->date.years, -internal->date.months, -internal->date.weeks, -internal->date.days};
    internal->time = ta_wide_negate(internal->time);
}

/* A new duration from an internal one, negated for since (TemporalDurationFromInternal is odd). */
static bool ta_make_duration(ta_tinyscript_executor *state, const ta_internal_duration *internal, ta_temporal_unit largest)
{
    ta_duration duration;
    if (!ta_duration_from_internal(internal, largest, &duration)) return ta_temporal_range_error(state, "Duration out of range");
    return ta_temporal_duration_object(state, &duration, ta_pack_value(TA_VOID, 0));
}

/* --- Getters ---------------------------------------------------------------------------------------- */

/* The date getters in a calendar other than iso8601; handled is false for the others, which do not
 * depend on the calendar. weekOfYear and yearOfWeek are undefined: a calendar's weeks are not
 * ISO weeks. */
typedef struct { const ta_temporal_slots *slots; ta_iso_date date; ta_getter getter; } ta_calendar_getter_request;
static bool ta_calendar_getter(ta_tinyscript_executor *state, const ta_calendar_getter_request *request, bool *handled)
{
    ta_calendar calendar = ta_calendar_rules(state, request->slots->calendar);
    ta_calendar_date date = ta_calendar_from_iso(&calendar, request->date);
    ta_calendar_month month = {date.year, date.month};
    double number;
    *handled = true;
    switch (request->getter) {
        case TA_GET_ERA: case TA_GET_ERAYEAR: {
            ta_calendar_era era;
            if (!ta_calendar_era_of(&calendar, &date, &era)) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            if (request->getter == TA_GET_ERA) return ta_ascii_value(state, ta_text(era.era));
            number = (double)era.year;
            break;
        }
        case TA_GET_MONTHCODE: {
            ta_temporal_text text = {.length = 0};
            ta_text_put(&text, "M");
            ta_text_digits(&text, date.code % TA_CALENDAR_LEAP_CODE, 2);
            if (date.code > TA_CALENDAR_LEAP_CODE) ta_text_put(&text, "L");
            return ta_temporal_push_text(state, &text);
        }
        case TA_GET_YEAR: number = (double)date.year; break;
        case TA_GET_MONTH: number = date.month; break;
        case TA_GET_DAY: number = date.day; break;
        case TA_GET_DAYOFYEAR: {
            number = date.day;
            for (int32_t at = 1; at < date.month; ++at) number += ta_calendar_days_in_month(&calendar, (ta_calendar_month){date.year, at});
            break;
        }
        case TA_GET_WEEKOFYEAR: case TA_GET_YEAROFWEEK: return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_GET_DAYSINMONTH: number = ta_calendar_days_in_month(&calendar, month); break;
        case TA_GET_DAYSINYEAR: number = ta_calendar_days_in_year(&calendar, date.year); break;
        case TA_GET_MONTHSINYEAR: number = ta_calendar_months_in_year(&calendar, date.year); break;
        case TA_GET_INLEAPYEAR: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_calendar_leap_year(&calendar, date.year)));
        default: *handled = false; return true;
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
}

static bool ta_getter_value(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_getter getter)
{
    ta_iso_date_time local = {slots->value.plain.date, slots->value.plain.time};
    bool zoned = slots->kind == TA_TEMPORAL_ZONED_DATE_TIME;
    if (zoned || slots->kind == TA_TEMPORAL_INSTANT) local = ta_temporal_local(state, slots->zone, slots->value.epoch);
    ta_iso_date date = local.date;
    ta_temporal_text text = {.length = 0};
    double number;
    if (slots->calendar != TA_CALENDAR_ID_ISO8601 && getter != TA_GET_CALENDARID) {
        bool handled = false, done = ta_calendar_getter(state, &(ta_calendar_getter_request){slots, date, getter}, &handled);
        if (handled) return done;
    }
    switch (getter) {
        case TA_GET_CALENDARID: return ta_ascii_value(state, ta_text(ta_calendar_name((ta_calendar_id)slots->calendar)));
        case TA_GET_TIMEZONEID:
            ta_format_zone(state, &text, slots->zone);
            return ta_temporal_push_text(state, &text);
        case TA_GET_ERA: case TA_GET_ERAYEAR: return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_GET_MONTHCODE:
            ta_text_put(&text, "M");
            ta_text_digits(&text, date.month, 2);
            return ta_temporal_push_text(state, &text);
        case TA_GET_OFFSET:
            ta_format_offset(&text, ta_zoned_offset(state, slots), true);
            return ta_temporal_push_text(state, &text);
        case TA_GET_EPOCHNANOSECONDS: return ta_push_bigint_wide(state, slots->value.epoch);
        case TA_GET_EPOCHMILLISECONDS: {
            ta_wide_division division = ta_wide_divide(slots->value.epoch, ta_wide_of(1000000));
            if (ta_wide_sign(division.remainder) < 0) division.quotient = ta_wide_subtract(division.quotient, ta_wide_of(1));
            number = ta_wide_number(division.quotient);
            break;
        }
        case TA_GET_INLEAPYEAR: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_iso_leap(date.year)));
        case TA_GET_YEAR: number = (double)date.year; break;
        case TA_GET_MONTH: number = date.month; break;
        case TA_GET_DAY: number = date.day; break;
        case TA_GET_HOUR: number = local.time.hour; break;
        case TA_GET_MINUTE: number = local.time.minute; break;
        case TA_GET_SECOND: number = local.time.second; break;
        case TA_GET_MILLISECOND: number = local.time.millisecond; break;
        case TA_GET_MICROSECOND: number = local.time.microsecond; break;
        case TA_GET_NANOSECOND: number = local.time.nanosecond; break;
        case TA_GET_DAYOFWEEK: number = ta_iso_day_of_week(date); break;
        case TA_GET_DAYOFYEAR: number = ta_iso_day_of_year(date); break;
        case TA_GET_WEEKOFYEAR: number = ta_iso_week_of(date).week; break;
        case TA_GET_YEAROFWEEK: number = (double)ta_iso_week_of(date).year; break;
        case TA_GET_HOURSINDAY: {
            ta_day_bounds bounds;
            if (!ta_day_bounds_of(state, slots, &bounds)) return false;
            number = ta_wide_ratio(ta_wide_subtract(bounds.end, bounds.start), ta_wide_of(ta_unit_nanoseconds(TA_UNIT_HOUR)));
            break;
        }
        case TA_GET_DAYSINWEEK: number = 7; break;
        case TA_GET_DAYSINMONTH: number = ta_iso_days_in_month(date.year, date.month); break;
        case TA_GET_DAYSINYEAR: number = ta_iso_leap(date.year) ? 366 : 365; break;
        case TA_GET_MONTHSINYEAR: number = 12; break;
        case TA_GET_OFFSETNANOSECONDS: number = (double)ta_zoned_offset(state, slots); break;
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
}

/* --- Strings ------------------------------------------------------------------------------------------ */

/* A toString's smallestUnit, read as any unit and checked once every option is read: a time unit
 * of minutes or smaller. */
static bool ta_string_smallest(ta_tinyscript_executor *state, ta_binary64 options, ta_temporal_unit *smallest)
{
    return ta_temporal_unit_option(state, &(ta_unit_request){options, "smallestUnit", TA_UNITS_DATE_TIME, TA_UNIT_UNSET, true, false}, smallest);
}

static bool ta_string_smallest_valid(ta_tinyscript_executor *state, ta_temporal_unit smallest)
{
    if (smallest == TA_UNIT_AUTO || (smallest != TA_UNIT_UNSET && ta_unit_date(smallest)))
        return ta_temporal_range_error(state, "Unit not allowed here");
    return smallest != TA_UNIT_HOUR || ta_temporal_range_error(state, "smallestUnit must be minutes or smaller");
}

/* The options of a date-time's toString: digits, rounding mode and smallest unit; an Instant's also
 * reads its timeZone option into zone (when not NULL) before the unit is checked. */
typedef struct { ta_precision precision; ta_rounding_mode mode; ta_binary64 *zone; } ta_string_rounding;
static bool ta_string_precision(ta_tinyscript_executor *state, ta_binary64 options, ta_string_rounding *rounding)
{
    int digits;
    ta_temporal_unit smallest;
    if (!ta_temporal_digits(state, options, &digits) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_TRUNC}, &rounding->mode) ||
        !ta_string_smallest(state, options, &smallest))
        return false;
    if (rounding->zone && ta_tag_kind(options.bits) != TA_VOID &&
        !ta_temporal_get(state, (ta_temporal_property){options, "timeZone"}, rounding->zone)) return false;
    if (!ta_string_smallest_valid(state, smallest)) return false;
    rounding->precision = ta_temporal_precision(smallest, digits);
    return true;
}

static bool ta_calendar_date_string(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 options_value)
{
    ta_binary64 options;
    ta_show show = TA_SHOW_AUTO;
    if (!ta_temporal_options(state, options_value, &options) || !ta_show_calendar(state, options, &show)) return false;
    ta_temporal_text text = {.length = 0};
    ta_iso_date date = slots->value.plain.date;
    if (slots->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH) {
        ta_format_year(&text, date.year);
        ta_text_put(&text, "-");
        ta_text_digits(&text, date.month, 2);
        if (show == TA_SHOW_ALWAYS || show == TA_SHOW_CRITICAL || slots->calendar != TA_CALENDAR_ID_ISO8601) {
            ta_text_put(&text, "-");
            ta_text_digits(&text, date.day, 2);
        }
    } else if (slots->kind == TA_TEMPORAL_PLAIN_MONTH_DAY) {
        if (show == TA_SHOW_ALWAYS || show == TA_SHOW_CRITICAL || slots->calendar != TA_CALENDAR_ID_ISO8601) {
            ta_format_year(&text, date.year);
            ta_text_put(&text, "-");
        }
        ta_text_digits(&text, date.month, 2);
        ta_text_put(&text, "-");
        ta_text_digits(&text, date.day, 2);
    } else ta_format_date(&text, date);
    ta_format_calendar(&text, show, slots->calendar);
    return ta_temporal_push_text(state, &text);
}

static bool ta_date_time_string(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 options_value)
{
    ta_binary64 options;
    ta_show show = TA_SHOW_AUTO;
    ta_string_rounding rounding = {.zone = NULL};
    if (!ta_temporal_options(state, options_value, &options) || !ta_show_calendar(state, options, &show) ||
        !ta_string_precision(state, options, &rounding)) return false;
    ta_precision precision = rounding.precision;
    ta_iso_date_time value = {slots->value.plain.date, slots->value.plain.time};
    value = ta_round_date_time(&value, &(ta_rounding){precision.increment, precision.unit, rounding.mode});
    if (!ta_iso_date_time_within_limits(&value)) return ta_temporal_range_error(state, "Date-time out of range");
    ta_temporal_text text = {.length = 0};
    ta_format_date(&text, value.date);
    ta_text_put(&text, "T");
    ta_format_time(&text, value.time, precision.digits);
    ta_format_calendar(&text, show, slots->calendar);
    return ta_temporal_push_text(state, &text);
}

static bool ta_time_string(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 options_value)
{
    ta_binary64 options;
    ta_string_rounding rounding = {.zone = NULL};
    if (!ta_temporal_options(state, options_value, &options) || !ta_string_precision(state, options, &rounding)) return false;
    ta_precision precision = rounding.precision;
    ta_time_sum time = ta_round_time(slots->value.plain.time, &(ta_rounding){precision.increment, precision.unit, rounding.mode});
    ta_temporal_text text = {.length = 0};
    ta_format_time(&text, time.time, precision.digits);
    return ta_temporal_push_text(state, &text);
}

/* An exact time's string: rounded, in a zone (UTC and Z when none is given). */
typedef struct { ta_wide epoch; ta_time_zone zone; bool zoned, show_offset; ta_show zone_name, calendar; ta_string_rounding rounding; uint8_t calendar_id; } ta_exact_format;
static bool ta_exact_string(ta_tinyscript_executor *state, const ta_exact_format *format)
{
    const ta_precision *precision = &format->rounding.precision;
    ta_wide increment = ta_wide_multiply(ta_wide_of(ta_unit_nanoseconds(precision->unit)), (int64_t)precision->increment);
    ta_wide epoch = ta_round_wide_positive(format->epoch, increment, format->rounding.mode);
    if (!ta_valid_epoch(state, epoch)) return false;
    ta_iso_date_time local = ta_temporal_local(state, format->zone, epoch);
    ta_temporal_text text = {.length = 0};
    ta_format_date(&text, local.date);
    ta_text_put(&text, "T");
    ta_format_time(&text, local.time, precision->digits);
    if (!format->zoned && format->zone.kind == TA_ZONE_UTC && !format->show_offset) ta_text_put(&text, "Z");
    else if (format->show_offset) ta_format_offset(&text, ta_zone_offset_at(state, format->zone, epoch), false);
    if (format->zoned && format->zone_name != TA_SHOW_NEVER) {
        ta_text_put(&text, format->zone_name == TA_SHOW_CRITICAL ? "[!" : "[");
        ta_format_zone(state, &text, format->zone);
        ta_text_put(&text, "]");
    }
    if (format->zoned) ta_format_calendar(&text, format->calendar, format->calendar_id);
    return ta_temporal_push_text(state, &text);
}

static bool ta_instant_string(ta_tinyscript_executor *state, ta_wide epoch, ta_binary64 options_value)
{
    ta_binary64 options, zone_value = ta_pack_value(TA_VOID, 0);
    ta_string_rounding rounding = {.zone = &zone_value};
    if (!ta_temporal_options(state, options_value, &options) || !ta_string_precision(state, options, &rounding)) return false;
    ta_exact_format format = {epoch, {TA_ZONE_UTC, 0}, false, false, TA_SHOW_NEVER, TA_SHOW_NEVER, rounding, TA_CALENDAR_ID_ISO8601};
    if (ta_tag_kind(zone_value.bits) != TA_VOID) {
        if (!ta_temporal_zone(state, zone_value, &format.zone)) return false;
        format.show_offset = true;
    }
    return ta_exact_string(state, &format);
}

static bool ta_zoned_string(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 options_value)
{
    static const char *const offsets[] = {"auto", "never", NULL}, *const names[] = {"auto", "never", "critical", NULL};
    ta_binary64 options;
    ta_show show = TA_SHOW_AUTO;
    ta_precision precision;
    ta_rounding_mode mode;
    int digits, offset, name;
    ta_temporal_unit smallest;
    if (!ta_temporal_options(state, options_value, &options) || !ta_show_calendar(state, options, &show) ||
        !ta_temporal_digits(state, options, &digits) ||
        !ta_temporal_option(state, &(ta_option_request){options, "offset", offsets, 0}, &offset) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_TRUNC}, &mode) ||
        !ta_string_smallest(state, options, &smallest) ||
        !ta_temporal_option(state, &(ta_option_request){options, "timeZoneName", names, 0}, &name) ||
        !ta_string_smallest_valid(state, smallest)) return false;
    precision = ta_temporal_precision(smallest, digits);
    ta_exact_format format = {slots->value.epoch, slots->zone, true, offset == 0, name == 0 ? TA_SHOW_AUTO : name == 1 ? TA_SHOW_NEVER : TA_SHOW_CRITICAL, show,
                              {precision, mode, NULL}, slots->calendar};
    return ta_exact_string(state, &format);
}

/* --- Arithmetic ----------------------------------------------------------------------------------------- */

/* An operation on a Temporal object with its arguments: add or subtract (negative), until or since
 * (negative). */
typedef struct { const ta_temporal_slots *slots; const ta_native_arguments *args; bool negative; } ta_temporal_operation;

static ta_binary64 ta_argument_at(const ta_native_arguments *args, uint32_t index)
{
    return index < args->count ? args->values[index] : ta_pack_value(TA_VOID, 0);
}

/* ToDateDurationRecordWithoutTime. */
static ta_date_duration ta_date_part(const ta_duration *duration)
{
    ta_internal_duration internal = ta_duration_internal_days(duration);
    internal.date.days = ta_wide_number(ta_wide_divide(internal.time, ta_wide_of(ta_unit_nanoseconds(TA_UNIT_DAY))).quotient);
    return internal.date;
}

/* AddDurationToDateTime in a calendar; false when the result is out of range. */
typedef struct { const ta_calendar *calendar; const ta_duration *duration; ta_overflow overflow; } ta_date_time_addition;
static bool ta_add_date_time(const ta_date_time_addition *addition, ta_iso_date_time *value)
{
    ta_internal_duration internal = ta_duration_internal_days(addition->duration);
    ta_time_sum time = ta_iso_add_time(value->time, internal.time);
    ta_date_duration date = internal.date;
    date.days = (double)time.days;
    if (!ta_calendar_add(addition->calendar, &(ta_calendar_addition){&date, addition->overflow}, &value->date)) return false;
    value->time = time.time;
    return true;
}


/* add and subtract. */
static bool ta_add(ta_tinyscript_executor *state, const ta_temporal_operation *operation)
{
    const ta_temporal_slots *slots = operation->slots;
    ta_duration duration;
    ta_overflow overflow = TA_OVERFLOW_CONSTRAIN;
    if (!ta_temporal_to_duration(state, ta_argument_at(operation->args, 0), &duration)) return false;
    if (operation->negative) ta_negate_duration(&duration);
    if (slots->kind == TA_TEMPORAL_INSTANT) {
        if (ta_unit_date(ta_duration_largest_unit(&duration)))
            return ta_temporal_range_error(state, "An instant adds no years, months, weeks or days");
        return ta_make_instant(state, ta_wide_add(slots->value.epoch, ta_duration_internal_days(&duration).time));
    }
    if (slots->kind == TA_TEMPORAL_PLAIN_TIME) {
        ta_time_sum time = ta_iso_add_time(slots->value.plain.time, ta_duration_internal_days(&duration).time);
        return ta_make_time(state, time.time);
    }
    if (!ta_read_overflow(state, ta_argument_at(operation->args, 1), &overflow)) return false;
    if (slots->kind == TA_TEMPORAL_ZONED_DATE_TIME) {
        ta_internal_duration internal = ta_duration_internal(&duration);
        ta_wide epoch = slots->value.epoch;
        if (!ta_zoned_add(state, &(ta_zoned_addition){slots->zone, &internal, overflow, slots->calendar}, &epoch))
            return ta_temporal_range_error(state, "Date out of range");
        return ta_make_zoned(state, &(ta_zoned_make){epoch, slots->zone, slots->calendar});
    }
    ta_calendar calendar = ta_calendar_rules(state, slots->calendar);
    if (slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME) {
        ta_iso_date_time value = {slots->value.plain.date, slots->value.plain.time};
        if (!ta_add_date_time(&(ta_date_time_addition){&calendar, &duration, overflow}, &value)) return ta_temporal_range_error(state, "Date out of range");
        return ta_make_date_time(state, &value, slots->calendar);
    }
    ta_iso_date result = slots->value.plain.date;
    if (slots->kind == TA_TEMPORAL_PLAIN_DATE) {
        ta_date_duration date = ta_date_part(&duration);
        return ta_calendar_add(&calendar, &(ta_calendar_addition){&date, overflow}, &result) ? ta_make_date(state, result, slots->calendar) :
            ta_temporal_range_error(state, "Date out of range");
    }
    /* AddDurationToYearMonth: years and months only. */
    for (unsigned field = TA_DURATION_WEEKS; field < TA_DURATION_FIELDS; ++field)
        if (duration.field[field] != 0) return ta_temporal_range_error(state, "A year-month adds only years and months");
    if (slots->calendar != TA_CALENDAR_ID_ISO8601) {
        /* From the month's first day (the reference date), in the calendar, to the reference
         * day of the month reached. */
        ta_date_duration years_months = {duration.field[TA_DURATION_YEARS], duration.field[TA_DURATION_MONTHS], 0, 0};
        ta_iso_date reference;
        if (!ta_iso_date_within_limits(result) || !ta_calendar_add(&calendar, &(ta_calendar_addition){&years_months, overflow}, &result))
            return ta_temporal_range_error(state, "Date out of range");
        return ta_calendar_reference(state, &(ta_reference_request){slots->calendar, TA_TEMPORAL_PLAIN_YEAR_MONTH, result}, &reference) &&
            ta_make_year_month(state, reference, slots->calendar);
    }
    /* It adds from the month's first day, which must be in range (not April -271821's). */
    if (!ta_iso_date_within_limits((ta_iso_date){result.year, result.month, 1})) return ta_temporal_range_error(state, "Date out of range");
    double year = (double)result.year + duration.field[TA_DURATION_YEARS], month = result.month + duration.field[TA_DURATION_MONTHS];
    if (!(year > -3e6 && year < 3e6) || !(month > -1e11 && month < 1e11)) return ta_temporal_range_error(state, "Year and month out of range");
    return ta_make_year_month(state, ta_iso_balance_year_month((int64_t)year, (int64_t)month), slots->calendar);
}

/* until and since. */
static bool ta_difference(ta_tinyscript_executor *state, const ta_temporal_operation *operation)
{
    const ta_temporal_slots *slots = operation->slots;
    bool since = operation->negative;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), options;
    ta_binary64 first = ta_argument_at(operation->args, 0), options_value = ta_argument_at(operation->args, 1);
    ta_difference_request request = {undefined, TA_UNITS_DATE_TIME, TA_UNIT_NANOSECOND, TA_UNIT_NANOSECOND, TA_UNIT_DAY, since};
    ta_difference_settings settings;
    ta_internal_duration result = {{0, 0, 0, 0}, ta_wide_of(0)};
    switch (slots->kind) {
        case TA_TEMPORAL_INSTANT: case TA_TEMPORAL_ZONED_DATE_TIME: {
            ta_temporal_slots other = {.kind = slots->kind};
            if (slots->kind == TA_TEMPORAL_INSTANT ? !ta_to_instant(state, first, &other.value.epoch) : !ta_to_zoned(state, (ta_temporal_input){first, undefined, NULL}, &other))
                return false;
            if (other.calendar != slots->calendar) return ta_temporal_range_error(state, "until and since need the same calendar");
            if (!ta_temporal_options(state, options_value, &options)) return false;
            request.options = options;
            request.group = slots->kind == TA_TEMPORAL_INSTANT ? TA_UNITS_TIME : TA_UNITS_DATE_TIME;
            request.default_largest = slots->kind == TA_TEMPORAL_INSTANT ? TA_UNIT_SECOND : TA_UNIT_HOUR;
            if (!ta_temporal_difference_settings(state, &request, &settings)) return false;
            if (slots->kind == TA_TEMPORAL_ZONED_DATE_TIME && ta_unit_date(settings.largest)) {
                if (!ta_zone_equal(state, slots->zone, other.zone))
                    return ta_temporal_range_error(state, "until and since in days or larger need the same time zone");
                ta_zoned_difference difference = {slots->value.epoch, other.value.epoch, slots->zone, settings.largest, settings.rounding, NULL, slots->calendar};
                if (!ta_zoned_difference_rounded(state, &difference, &result)) return ta_temporal_range_error(state, "Date out of range");
                settings.largest = TA_UNIT_HOUR; /* a day is not 24 hours here: the time part stays in hours */
                break;
            }
            result.time = ta_wide_subtract(other.value.epoch, slots->value.epoch);
            if (!ta_round_time_duration(&result.time, &settings.rounding)) return ta_temporal_range_error(state, "Duration out of range");
            break;
        }
        case TA_TEMPORAL_PLAIN_TIME: {
            ta_iso_time other;
            if (!ta_to_time(state, (ta_temporal_input){first, undefined, NULL}, &other) || !ta_temporal_options(state, options_value, &options)) return false;
            request.options = options;
            request.group = TA_UNITS_TIME;
            request.default_largest = TA_UNIT_HOUR;
            if (!ta_temporal_difference_settings(state, &request, &settings)) return false;
            result.time = ta_wide_of(ta_iso_time_nanoseconds(other) - ta_iso_time_nanoseconds(slots->value.plain.time));
            if (!ta_round_time_duration(&result.time, &settings.rounding)) return ta_temporal_range_error(state, "Duration out of range");
            break;
        }
        case TA_TEMPORAL_PLAIN_DATE_TIME: {
            ta_iso_date_time one = {slots->value.plain.date, slots->value.plain.time}, two;
            uint8_t calendar;
            if (!ta_to_date_time(state, (ta_temporal_input){first, undefined, &calendar}, &two)) return false;
            if (calendar != slots->calendar) return ta_temporal_range_error(state, "until and since need the same calendar");
            if (!ta_temporal_options(state, options_value, &options)) return false;
            request.options = options;
            if (!ta_temporal_difference_settings(state, &request, &settings)) return false;
            ta_relative_rounding relative = {one, ta_wide_of(0), settings.largest, settings.rounding, false, state, {TA_ZONE_UTC, 0}, {0}, slots->calendar};
            if (!ta_date_time_difference_rounded(&two, &relative, &result)) return ta_temporal_range_error(state, "Date out of range");
            break;
        }
        default: {
            bool year_month = slots->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH;
            ta_iso_date one = slots->value.plain.date, two;
            uint8_t calendar;
            if (year_month ? !ta_to_year_month(state, (ta_temporal_input){first, undefined, &calendar}, &two) :
                             !ta_to_date(state, (ta_temporal_input){first, undefined, &calendar}, &two)) return false;
            if (calendar != slots->calendar) return ta_temporal_range_error(state, "until and since need the same calendar");
            if (!ta_temporal_options(state, options_value, &options)) return false;
            request.options = options;
            request.group = TA_UNITS_DATE;
            request.smallest_allowed = year_month ? TA_UNIT_MONTH : TA_UNIT_DAY;
            request.fallback_smallest = year_month ? TA_UNIT_MONTH : TA_UNIT_DAY;
            request.default_largest = year_month ? TA_UNIT_YEAR : TA_UNIT_DAY;
            if (!ta_temporal_difference_settings(state, &request, &settings)) return false;
            if (!ta_iso_compare_date(one, two)) break;
            if (year_month && (!ta_iso_date_within_limits(one) || !ta_iso_date_within_limits(two)))
                return ta_temporal_range_error(state, "Date out of range");
            ta_calendar rules = ta_calendar_rules(state, slots->calendar);
            result.date = ta_calendar_until(&rules, &(ta_calendar_span){one, two, settings.largest});
            if (year_month) result.date.weeks = result.date.days = 0;
            if (settings.rounding.unit != (year_month ? TA_UNIT_MONTH : TA_UNIT_DAY) || settings.rounding.increment != 1) {
                ta_iso_date_time origin = {one, ta_midnight}, destination = {two, ta_midnight};
                ta_relative_rounding relative = {origin, ta_iso_epoch_nanoseconds(&destination), settings.largest, settings.rounding, false, state,
                                                 {TA_ZONE_UTC, 0}, {0}, slots->calendar};
                if (!ta_round_relative(&result, &relative, NULL)) return ta_temporal_range_error(state, "Date out of range");
            }
            if (since) ta_negate_internal(&result);
            return ta_make_duration(state, &result, TA_UNIT_DAY);
        }
    }
    if (since) ta_negate_internal(&result);
    return ta_make_duration(state, &result, settings.largest);
}

/* round, for an instant, a time, a date-time or a zoned date-time. */
static bool ta_round(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 round_to)
{
    ta_binary64 options = round_to;
    if (ta_tag_kind(round_to.bits) == TA_VOID) return ta_temporal_type_error(state, "round requires options");
    if (ta_tag_kind(round_to.bits) == TA_STRING) {
        if (!ta_new_record(state, NULL, NULL)) return false;
        options = ta_pack_value(TA_RECORD, ta_pop(state));
        if (!ta_temporal_named_field(state, (ta_temporal_field){ta_unpack_scalar(options), "smallestUnit"}, round_to)) return false;
    } else if (!ta_temporal_options(state, round_to, &options)) return false;
    ta_rounding rounding;
    bool days = slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME || slots->kind == TA_TEMPORAL_ZONED_DATE_TIME;
    uint8_t group = days ? TA_UNITS_TIME_DAY : TA_UNITS_TIME;
    if (!ta_temporal_increment(state, options, &rounding.increment) ||
        !ta_temporal_rounding_mode(state, (ta_rounding_request){options, TA_ROUND_HALF_EXPAND}, &rounding.mode) ||
        !ta_temporal_unit_option(state, &(ta_unit_request){options, "smallestUnit", group, TA_UNIT_UNSET, false, true}, &rounding.unit))
        return false;
    if (slots->kind == TA_TEMPORAL_INSTANT) {
        static const double maximums[] = {[TA_UNIT_HOUR] = 24, [TA_UNIT_MINUTE] = 1440, [TA_UNIT_SECOND] = 86400, [TA_UNIT_MILLISECOND] = 86400e3,
                                          [TA_UNIT_MICROSECOND] = 86400e6, [TA_UNIT_NANOSECOND] = 86400e9};
        if (!ta_temporal_validate_increment(state, (ta_increment_check){rounding.increment, maximums[rounding.unit], true})) return false;
        ta_wide increment = ta_wide_multiply(ta_wide_of(ta_unit_nanoseconds(rounding.unit)), (int64_t)rounding.increment);
        return ta_make_instant(state, ta_round_wide_positive(slots->value.epoch, increment, rounding.mode));
    }
    static const double maximums[] = {[TA_UNIT_DAY] = 1, [TA_UNIT_HOUR] = 24, [TA_UNIT_MINUTE] = 60, [TA_UNIT_SECOND] = 60, [TA_UNIT_MILLISECOND] = 1000,
                                      [TA_UNIT_MICROSECOND] = 1000, [TA_UNIT_NANOSECOND] = 1000};
    if (!ta_temporal_validate_increment(state, (ta_increment_check){rounding.increment, maximums[rounding.unit], rounding.unit == TA_UNIT_DAY})) return false;
    if (slots->kind == TA_TEMPORAL_PLAIN_TIME) return ta_make_time(state, ta_round_time(slots->value.plain.time, &rounding).time);
    ta_iso_date_time local = slots->kind == TA_TEMPORAL_ZONED_DATE_TIME ? ta_temporal_local(state, slots->zone, slots->value.epoch) :
        (ta_iso_date_time){slots->value.plain.date, slots->value.plain.time};
    if (slots->kind == TA_TEMPORAL_ZONED_DATE_TIME && rounding.unit == TA_UNIT_DAY) {
        /* Rounded within the day, between its start and the next day's, both valid instants. */
        ta_day_bounds bounds;
        if (!ta_day_bounds_of(state, slots, &bounds)) return false;
        ta_wide progress = ta_wide_subtract(slots->value.epoch, bounds.start), length = ta_wide_subtract(bounds.end, bounds.start);
        /* A wall-clock time repeated after the next day has started (its midnight occurs twice)
         * still rounds within its own day, to its start or its end. */
        if (ta_wide_compare(progress, length) >= 0) progress = ta_wide_subtract(length, ta_wide_of(1));
        ta_wide rounded = ta_round_wide_positive(progress, length, rounding.mode);
        return ta_make_zoned(state, &(ta_zoned_make){ta_wide_add(bounds.start, rounded), slots->zone, slots->calendar});
    }
    ta_iso_date_time rounded = ta_round_date_time(&local, &rounding);
    if (slots->kind == TA_TEMPORAL_PLAIN_DATE_TIME) return ta_make_date_time(state, &rounded, slots->calendar);
    /* The rounded wall-clock time, at the offset the date-time had when it can. */
    ta_offset_request request = {rounded, TA_BEHAVIOUR_OPTION, ta_zoned_offset(state, slots), slots->zone, TA_OFFSET_PREFER, false, false,
                                 TA_DISAMBIGUATE_COMPATIBLE};
    ta_wide epoch;
    return ta_interpret_offset(state, &request, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, slots->zone, slots->calendar});
}

/* --- with, conversions and comparisons ------------------------------------------------------------- */

/* with on a date, a date-time, a time, a year-month or a month-day. */
static bool ta_plain_with(ta_tinyscript_executor *state, const ta_temporal_slots *slots, const ta_native_arguments *args)
{
    ta_binary64 item = ta_argument_at(args, 0), options = ta_argument_at(args, 1);
    static const unsigned fields_of[] = {[TA_TEMPORAL_PLAIN_DATE] = TA_BAGS_DATE, [TA_TEMPORAL_PLAIN_DATE_TIME] = TA_BAGS_DATE | TA_BAGS_TIME,
        [TA_TEMPORAL_PLAIN_TIME] = TA_BAGS_TIME, [TA_TEMPORAL_PLAIN_YEAR_MONTH] = TA_BAGS_YEAR_MONTH, [TA_TEMPORAL_PLAIN_MONTH_DAY] = TA_BAGS_DATE};
    static const unsigned existing_of[] = {[TA_TEMPORAL_PLAIN_DATE] = TA_BAGS_DATE, [TA_TEMPORAL_PLAIN_DATE_TIME] = TA_BAGS_DATE | TA_BAGS_TIME,
        [TA_TEMPORAL_PLAIN_TIME] = TA_BAGS_TIME, [TA_TEMPORAL_PLAIN_YEAR_MONTH] = TA_BAGS_YEAR_MONTH,
        [TA_TEMPORAL_PLAIN_MONTH_DAY] = 1u << TA_BAG_MONTH_CODE | 1u << TA_BAG_DAY};
    if (!ta_reject_temporal_like(state, item)) return false;
    ta_bag fields, partial;
    ta_bag_of_object(state, &(ta_bag_source){slots, existing_of[slots->kind]}, &fields);
    if (!ta_read_bag(state, (ta_bag_request){item, fields_of[slots->kind], slots->calendar}, &partial)) return false;
    if (!partial.present) return ta_temporal_type_error(state, "A property bag names no field");
    ta_merge_bag(&fields, &partial);
    ta_overflow overflow;
    if (!ta_read_overflow(state, options, &overflow)) return false;
    ta_iso_date_time value = {slots->value.plain.date, slots->value.plain.time};
    switch (slots->kind) {
        case TA_TEMPORAL_PLAIN_TIME:
            return ta_resolve_time(state, (ta_resolution){&fields, TA_RESOLVE_DATE, overflow}, &value.time) && ta_make_time(state, value.time);
        case TA_TEMPORAL_PLAIN_YEAR_MONTH:
            return ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_YEAR_MONTH, overflow}, &value.date) && ta_make_year_month(state, value.date, slots->calendar);
        case TA_TEMPORAL_PLAIN_MONTH_DAY:
            return ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_MONTH_DAY, overflow}, &value.date) && ta_make_month_day(state, value.date, slots->calendar);
        case TA_TEMPORAL_PLAIN_DATE:
            return ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_DATE, overflow}, &value.date) && ta_make_date(state, value.date, slots->calendar);
        default:
            return ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_DATE, overflow}, &value.date) &&
                ta_resolve_time(state, (ta_resolution){&fields, TA_RESOLVE_DATE, overflow}, &value.time) && ta_make_date_time(state, &value, slots->calendar);
    }
}

static bool ta_zoned_with(ta_tinyscript_executor *state, const ta_temporal_slots *slots, const ta_native_arguments *args)
{
    ta_binary64 item = ta_argument_at(args, 0), options_value = ta_argument_at(args, 1);
    unsigned wanted = TA_BAGS_DATE | TA_BAGS_TIME | 1u << TA_BAG_OFFSET;
    if (!ta_reject_temporal_like(state, item)) return false;
    ta_bag fields, partial;
    ta_bag_of_object(state, &(ta_bag_source){slots, wanted}, &fields);
    if (!ta_read_bag(state, (ta_bag_request){item, wanted, slots->calendar}, &partial)) return false;
    if (!partial.present) return ta_temporal_type_error(state, "A property bag names no field");
    ta_merge_bag(&fields, &partial);
    ta_binary64 options;
    ta_zoned_choice choice = {TA_OFFSET_PREFER, TA_OVERFLOW_CONSTRAIN, TA_DISAMBIGUATE_COMPATIBLE};
    ta_offset_request request = {.behaviour = TA_BEHAVIOUR_OPTION, .offset = fields.offset, .zone = slots->zone};
    if (!ta_temporal_options(state, options_value, &options) || !ta_zoned_options(state, options, &choice) ||
        !ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_DATE, choice.overflow}, &request.local.date) ||
        !ta_resolve_time(state, (ta_resolution){&fields, TA_RESOLVE_DATE, choice.overflow}, &request.local.time)) return false;
    request.option = choice.offset;
    request.disambiguation = choice.disambiguation;
    ta_wide epoch;
    return ta_interpret_offset(state, &request, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, slots->zone, slots->calendar});
}

/* toZonedDateTime on a plain date: a time zone, or a bag of timeZone and plainTime. */
static bool ta_date_to_zoned(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 item)
{
    ta_iso_date date = slots->value.plain.date;
    uint8_t calendar = slots->calendar;
    ta_time_zone zone;
    ta_iso_date_time local = {date, ta_midnight};
    bool timed = false; /* A plainTime given: else the zone's start of the day. */
    if (ta_object_type(ta_tag_kind(item.bits)) && !ta_temporal_at(state, item, 0)) {
        ta_binary64 zone_value, time_value;
        if (!ta_temporal_get(state, (ta_temporal_property){item, "timeZone"}, &zone_value)) return false;
        if (ta_tag_kind(zone_value.bits) == TA_VOID) {
            if (!ta_temporal_zone(state, item, &zone)) return false;
        } else {
            if (!ta_temporal_zone(state, zone_value, &zone) || !ta_temporal_get(state, (ta_temporal_property){item, "plainTime"}, &time_value)) return false;
            timed = ta_tag_kind(time_value.bits) != TA_VOID;
            if (timed && !ta_to_time(state, (ta_temporal_input){time_value, ta_pack_value(TA_VOID, 0), NULL}, &local.time)) return false;
        }
    } else if (!ta_temporal_zone(state, item, &zone)) return false;
    ta_wide epoch;
    if (!timed) return ta_start_of_day(state, (ta_zoned_date){date, zone}, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, zone, calendar});
    return ta_epoch_for(state, &(ta_zone_query){zone, local, TA_DISAMBIGUATE_COMPATIBLE}, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, zone, calendar});
}

/* toPlainDate on a year-month or a month-day: the fields it lacks from a bag. */
static bool ta_partial_to_date(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 item)
{
    if (!ta_object_type(ta_tag_kind(item.bits))) return ta_temporal_type_error(state, "toPlainDate requires an object");
    bool year_month = slots->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH;
    ta_bag fields, partial;
    ta_bag_of_object(state, &(ta_bag_source){slots, TA_BAGS_DATE}, &fields);
    if (!ta_read_bag(state, (ta_bag_request){item, year_month ? 1u << TA_BAG_DAY : 1u << TA_BAG_YEAR | TA_BAGS_ERA, slots->calendar}, &partial))
        return false;
    ta_merge_bag(&fields, &partial);
    ta_iso_date date;
    return ta_resolve_bag(state, (ta_resolution){&fields, TA_RESOLVE_DATE, TA_OVERFLOW_CONSTRAIN}, &date) && ta_make_date(state, date, slots->calendar);
}

/* compare and equals: the order of two values of a kind. */
static int ta_slots_compare(const ta_temporal_slots *one, const ta_temporal_slots *two)
{
    if (one->kind == TA_TEMPORAL_INSTANT || one->kind == TA_TEMPORAL_ZONED_DATE_TIME) return ta_wide_compare(one->value.epoch, two->value.epoch);
    int order = ta_iso_compare_date(one->value.plain.date, two->value.plain.date);
    return order ? order : ta_iso_compare_time(one->value.plain.time, two->value.plain.time);
}

/* ToTemporal<kind> into slots, whose kind is set before. */
static bool ta_to_kind(ta_tinyscript_executor *state, ta_binary64 item, ta_temporal_slots *slots)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_temporal_kind kind = (ta_temporal_kind)slots->kind;
    *slots = (ta_temporal_slots){.kind = (uint8_t)kind};
    slots->value.plain.date = (ta_iso_date){1972, 1, 1};
    slots->value.plain.time = ta_midnight;
    switch (kind) {
        case TA_TEMPORAL_INSTANT: return ta_to_instant(state, item, &slots->value.epoch);
        case TA_TEMPORAL_ZONED_DATE_TIME: return ta_to_zoned(state, (ta_temporal_input){item, undefined, NULL}, slots);
        case TA_TEMPORAL_PLAIN_DATE: return ta_to_date(state, (ta_temporal_input){item, undefined, &slots->calendar}, &slots->value.plain.date);
        case TA_TEMPORAL_PLAIN_TIME: return ta_to_time(state, (ta_temporal_input){item, undefined, &slots->calendar}, &slots->value.plain.time);
        case TA_TEMPORAL_PLAIN_YEAR_MONTH: return ta_to_year_month(state, (ta_temporal_input){item, undefined, &slots->calendar}, &slots->value.plain.date);
        case TA_TEMPORAL_PLAIN_MONTH_DAY: return ta_to_month_day(state, (ta_temporal_input){item, undefined, &slots->calendar}, &slots->value.plain.date);
        default: {
            ta_iso_date_time value;
            if (!ta_to_date_time(state, (ta_temporal_input){item, undefined, &slots->calendar}, &value)) return false;
            slots->value.plain.date = value.date;
            slots->value.plain.time = value.time;
            return true;
        }
    }
}

/* from: ToTemporal<kind> with the options, then a new object. */
static bool ta_from(ta_tinyscript_executor *state, ta_temporal_kind kind, const ta_native_arguments *args)
{
    ta_binary64 item = ta_argument_at(args, 0), options = ta_argument_at(args, 1);
    ta_temporal_slots slots = {.kind = (uint8_t)kind};
    slots.value.plain.date = (ta_iso_date){1972, 1, 1};
    slots.value.plain.time = ta_midnight;
    bool done;
    switch (kind) {
        case TA_TEMPORAL_INSTANT: done = ta_to_instant(state, item, &slots.value.epoch); break;
        case TA_TEMPORAL_ZONED_DATE_TIME: done = ta_to_zoned(state, (ta_temporal_input){item, options, NULL}, &slots); break;
        case TA_TEMPORAL_PLAIN_DATE: done = ta_to_date(state, (ta_temporal_input){item, options, &slots.calendar}, &slots.value.plain.date); break;
        case TA_TEMPORAL_PLAIN_TIME: done = ta_to_time(state, (ta_temporal_input){item, options, &slots.calendar}, &slots.value.plain.time); break;
        case TA_TEMPORAL_PLAIN_YEAR_MONTH: done = ta_to_year_month(state, (ta_temporal_input){item, options, &slots.calendar}, &slots.value.plain.date); break;
        case TA_TEMPORAL_PLAIN_MONTH_DAY: done = ta_to_month_day(state, (ta_temporal_input){item, options, &slots.calendar}, &slots.value.plain.date); break;
        default: {
            ta_iso_date_time value;
            done = ta_to_date_time(state, (ta_temporal_input){item, options, &slots.calendar}, &value);
            slots.value.plain.date = value.date;
            slots.value.plain.time = value.time;
            break;
        }
    }
    return done && ta_temporal_object(state, &slots, ta_pack_value(TA_VOID, 0));
}

/* --- Dispatch ---------------------------------------------------------------------------------------- */

static const char *const ta_kind_names[] = {[TA_TEMPORAL_INSTANT] = "this is not a Temporal.Instant",
    [TA_TEMPORAL_PLAIN_DATE] = "this is not a Temporal.PlainDate", [TA_TEMPORAL_PLAIN_TIME] = "this is not a Temporal.PlainTime",
    [TA_TEMPORAL_PLAIN_DATE_TIME] = "this is not a Temporal.PlainDateTime", [TA_TEMPORAL_PLAIN_YEAR_MONTH] = "this is not a Temporal.PlainYearMonth",
    [TA_TEMPORAL_PLAIN_MONTH_DAY] = "this is not a Temporal.PlainMonthDay", [TA_TEMPORAL_ZONED_DATE_TIME] = "this is not a Temporal.ZonedDateTime"};

static bool ta_string_of(ta_tinyscript_executor *state, const ta_temporal_slots *slots, ta_binary64 options)
{
    switch (slots->kind) {
        case TA_TEMPORAL_INSTANT: return ta_instant_string(state, slots->value.epoch, options);
        case TA_TEMPORAL_ZONED_DATE_TIME: return ta_zoned_string(state, slots, options);
        case TA_TEMPORAL_PLAIN_TIME: return ta_time_string(state, slots, options);
        case TA_TEMPORAL_PLAIN_DATE_TIME: return ta_date_time_string(state, slots, options);
        default: return ta_calendar_date_string(state, slots, options);
    }
}

static bool ta_static_method(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_temporal_kind kind)
{
    const ta_native_arguments *args = &call->args;
    ta_binary64 first = ta_argument_at(args, 0), second = ta_argument_at(args, 1);
    switch (ta_name_index(ta_native_method_at(call->id)->name, ta_operation_names)) {
        case TA_DO_FROM: return ta_from(state, kind, args);
        case TA_DO_COMPARE: {
            ta_temporal_slots one = {.kind = (uint8_t)kind}, two = {.kind = (uint8_t)kind};
            if (!ta_to_kind(state, first, &one) || !ta_to_kind(state, second, &two)) return false;
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_slots_compare(&one, &two)));
        }
        case TA_DO_FROMEPOCHMILLISECONDS: {
            double milliseconds;
            ta_wide epoch;
            if (!ta_temporal_number(state, first, &milliseconds)) return false;
            if (milliseconds != milliseconds || milliseconds - milliseconds != 0 || milliseconds != (double)(int64_t)milliseconds)
                return ta_temporal_range_error(state, "Epoch milliseconds must be an integer");
            if (!ta_wide_from_number(milliseconds, &epoch)) return ta_temporal_range_error(state, "Epoch milliseconds out of range");
            return ta_make_instant(state, ta_wide_multiply(epoch, 1000000));
        }
        default: {
            ta_wide epoch;
            return ta_epoch_argument(state, first, &epoch) && ta_make_instant(state, epoch);
        }
    }
}

bool ta_temporal_type_method(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_temporal_kind kind)
{
    const char *name = ta_native_method_at(call->id)->name;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = call->args.count ? call->args.values[0] : undefined, second = call->args.count > 1 ? call->args.values[1] : undefined;
    int operation = ta_name_index(name, ta_operation_names);
    if (operation == TA_DO_FROM || operation == TA_DO_COMPARE || operation == TA_DO_FROMEPOCHMILLISECONDS || operation == TA_DO_FROMEPOCHNANOSECONDS)
        return ta_static_method(state, call, kind);
    const ta_temporal_slots *found = ta_temporal_at(state, call->receiver, kind);
    if (!found) return ta_temporal_type_error(state, ta_kind_names[kind]);
    ta_temporal_slots slots = *found;
    if (operation < 0) {
        int getter = ta_name_index(name, ta_getter_names);
        if (getter < 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_getter_value(state, &slots, (ta_getter)getter);
    }
    ta_iso_date_time local = {slots.value.plain.date, slots.value.plain.time};
    if (kind == TA_TEMPORAL_ZONED_DATE_TIME) local = ta_temporal_local(state, slots.zone, slots.value.epoch);
    ta_wide epoch;
    switch ((ta_operation)operation) {
        case TA_DO_WITH:
            return kind == TA_TEMPORAL_ZONED_DATE_TIME ? ta_zoned_with(state, &slots, &call->args) : ta_plain_with(state, &slots, &call->args);
        case TA_DO_WITHPLAINTIME:
            local.time = ta_midnight;
            if (ta_tag_kind(first.bits) != TA_VOID && !ta_to_time(state, (ta_temporal_input){first, undefined, NULL}, &local.time)) return false;
            if (kind == TA_TEMPORAL_PLAIN_DATE_TIME) return ta_make_date_time(state, &local, slots.calendar);
            if (ta_tag_kind(first.bits) == TA_VOID) return ta_start_of_day(state, (ta_zoned_date){local.date, slots.zone}, &epoch) &&
                ta_make_zoned(state, &(ta_zoned_make){epoch, slots.zone, slots.calendar});
            return ta_epoch_for(state, &(ta_zone_query){slots.zone, local, TA_DISAMBIGUATE_COMPATIBLE}, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, slots.zone, slots.calendar});
        case TA_DO_WITHTIMEZONE: {
            ta_time_zone zone;
            return ta_temporal_zone(state, first, &zone) && ta_make_zoned(state, &(ta_zoned_make){slots.value.epoch, zone, slots.calendar});
        }
        case TA_DO_WITHCALENDAR:
            if (ta_tag_kind(first.bits) == TA_VOID) return ta_temporal_type_error(state, "withCalendar requires a calendar");
            return ta_calendar_argument(state, first, &slots.calendar) && ta_temporal_object(state, &slots, undefined);
        case TA_DO_ADD: return ta_add(state, &(ta_temporal_operation){&slots, &call->args, false});
        case TA_DO_SUBTRACT: return ta_add(state, &(ta_temporal_operation){&slots, &call->args, true});
        case TA_DO_UNTIL: return ta_difference(state, &(ta_temporal_operation){&slots, &call->args, false});
        case TA_DO_SINCE: return ta_difference(state, &(ta_temporal_operation){&slots, &call->args, true});
        case TA_DO_ROUND: return ta_round(state, &slots, first);
        case TA_DO_EQUALS: {
            ta_temporal_slots other = {.kind = (uint8_t)kind};
            if (!ta_to_kind(state, first, &other)) return false;
            bool equal = !ta_slots_compare(&slots, &other) && slots.calendar == other.calendar && (kind != TA_TEMPORAL_ZONED_DATE_TIME || ta_zone_equal(state, slots.zone, other.zone));
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, equal));
        }
        case TA_DO_TOSTRING: return ta_string_of(state, &slots, first);
        case TA_DO_TOJSON: case TA_DO_TOLOCALESTRING: return ta_string_of(state, &slots, undefined);
        case TA_DO_TOPLAINDATE:
            if (kind == TA_TEMPORAL_PLAIN_YEAR_MONTH || kind == TA_TEMPORAL_PLAIN_MONTH_DAY) return ta_partial_to_date(state, &slots, first);
            return ta_make_date(state, local.date, slots.calendar);
        case TA_DO_TOPLAINTIME: return ta_make_time(state, local.time);
        case TA_DO_TOPLAINDATETIME:
            if (kind == TA_TEMPORAL_PLAIN_DATE) {
                local.time = ta_midnight;
                if (ta_tag_kind(first.bits) != TA_VOID && !ta_to_time(state, (ta_temporal_input){first, undefined, NULL}, &local.time)) return false;
            }
            return ta_make_date_time(state, &local, slots.calendar);
        case TA_DO_TOPLAINYEARMONTH: case TA_DO_TOPLAINMONTHDAY: {
            ta_temporal_kind made = operation == TA_DO_TOPLAINYEARMONTH ? TA_TEMPORAL_PLAIN_YEAR_MONTH : TA_TEMPORAL_PLAIN_MONTH_DAY;
            ta_iso_date reference;
            if (!ta_calendar_reference(state, &(ta_reference_request){slots.calendar, made, local.date}, &reference)) return false;
            return made == TA_TEMPORAL_PLAIN_YEAR_MONTH ? ta_make_year_month(state, reference, slots.calendar) :
                                                          ta_make_month_day(state, reference, slots.calendar);
        }
        case TA_DO_TOZONEDDATETIME: {
            if (kind == TA_TEMPORAL_PLAIN_DATE) return ta_date_to_zoned(state, &slots, first);
            ta_zone_query query = {.local = local};
            ta_binary64 options;
            if (!ta_temporal_zone(state, first, &query.zone) || !ta_temporal_options(state, second, &options) ||
                !ta_disambiguation_option(state, options, &query.disambiguation)) return false;
            return ta_epoch_for(state, &query, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, query.zone, slots.calendar});
        }
        case TA_DO_TOZONEDDATETIMEISO: {
            ta_time_zone zone;
            return ta_temporal_zone(state, first, &zone) && ta_make_zoned(state, &(ta_zoned_make){slots.value.epoch, zone, TA_CALENDAR_ID_ISO8601});
        }
        case TA_DO_TOINSTANT: return ta_make_instant(state, slots.value.epoch);
        case TA_DO_STARTOFDAY:
            return ta_start_of_day(state, (ta_zoned_date){local.date, slots.zone}, &epoch) && ta_make_zoned(state, &(ta_zoned_make){epoch, slots.zone, slots.calendar});
        case TA_DO_GETTIMEZONETRANSITION: {
            static const char *const directions[] = {"next", "previous", NULL};
            int direction;
            if (ta_tag_kind(first.bits) == TA_VOID) return ta_temporal_type_error(state, "getTimeZoneTransition requires a direction");
            ta_binary64 options = first;
            if (ta_tag_kind(first.bits) == TA_STRING) {
                if (!ta_new_record(state, NULL, NULL)) return false;
                options = ta_pack_value(TA_RECORD, ta_pop(state));
                if (!ta_temporal_named_field(state, (ta_temporal_field){ta_unpack_scalar(options), "direction"}, first)) return false;
            } else if (!ta_temporal_options(state, first, &options)) return false;
            if (!ta_temporal_option(state, &(ta_option_request){options, "direction", directions, -1}, &direction)) return false;
            if (direction < 0) return ta_temporal_range_error(state, "direction is required");
            if (!ta_zone_transition(state, &(ta_zone_transition_query){slots.zone, slots.value.epoch, direction == 0}, &epoch))
                return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
            return ta_make_zoned(state, &(ta_zoned_make){epoch, slots.zone, slots.calendar});
        }
        default: return ta_temporal_type_error(state, "Temporal objects have no valueOf: use compare or toString");
    }
}

/* --- Constructors --------------------------------------------------------------------------------------- */

/* The constructor's integer arguments from start, count of them, each ToIntegerWithTruncation;
 * undefined is fallback (NaN: required, which ToIntegerWithTruncation refuses). */
typedef struct { uint32_t start, count; double fallback; double *out; } ta_integer_arguments;
static bool ta_integer_arguments_of(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_integer_arguments wanted)
{
    double *out = wanted.out;
    for (uint32_t index = 0; index < wanted.count; ++index) {
        uint32_t at = wanted.start + index;
        ta_binary64 value = at < call->args.count ? call->args.values[at] : ta_pack_value(TA_VOID, 0);
        out[index] = wanted.fallback;
        if ((ta_tag_kind(value.bits) != TA_VOID || wanted.fallback != wanted.fallback) && !ta_temporal_integer(state, value, &out[index])) return false;
    }
    return true;
}

static bool ta_valid_time_parts(const double *parts)
{
    static const double limits[] = {23, 59, 59, 999, 999, 999};
    for (unsigned index = 0; index < 6; ++index)
        if (parts[index] < 0 || parts[index] > limits[index]) return false;
    return true;
}

static ta_iso_time ta_time_of_parts(const double *parts)
{
    return (ta_iso_time){(int32_t)parts[0], (int32_t)parts[1], (int32_t)parts[2], (int32_t)parts[3], (int32_t)parts[4], (int32_t)parts[5]};
}

/* IsValidISODate on Numbers that may be far out of range, then the date. */
static bool ta_date_of_parts(ta_tinyscript_executor *state, const double *parts, ta_iso_date *date)
{
    if (parts[1] < 1 || parts[1] > 12 || !(parts[0] > -1e9 && parts[0] < 1e9)) return ta_temporal_range_error(state, "Invalid date");
    *date = (ta_iso_date){(int64_t)parts[0], (int32_t)parts[1], 1};
    if (parts[2] < 1 || parts[2] > ta_iso_days_in_month(date->year, date->month)) return ta_temporal_range_error(state, "Invalid date");
    date->day = (int32_t)parts[2];
    return true;
}

bool ta_temporal_type_construct(ta_tinyscript_executor *state, const ta_temporal_call *call, ta_temporal_kind kind)
{
    static const double required = __builtin_nan("");
    ta_temporal_slots slots = {.kind = (uint8_t)kind};
    slots.value.plain.date = (ta_iso_date){1972, 1, 1};
    double parts[9];
    switch (kind) {
        case TA_TEMPORAL_INSTANT:
            if (!ta_epoch_argument(state, ta_argument_at(&call->args, 0), &slots.value.epoch)) return false;
            break;
        case TA_TEMPORAL_ZONED_DATE_TIME: {
            ta_binary64 zone = ta_argument_at(&call->args, 1);
            ta_bytes units;
            if (!ta_epoch_argument(state, ta_argument_at(&call->args, 0), &slots.value.epoch)) return false;
            if (ta_tag_kind(zone.bits) != TA_STRING) return ta_temporal_type_error(state, "A time zone must be a string");
            ta_iso_parse parsed;
            if (!ta_temporal_units(state, zone, &units)) return false;
            ta_parsed_zone parsed_kind = ta_iso_parse_zone_name(units, &slots.zone, &parsed);
            if (parsed_kind == TA_PARSED_ZONE_NONE) return ta_temporal_range_error(state, "Unknown or invalid time zone");
            if (parsed_kind == TA_PARSED_ZONE_NAMED && !ta_parsed_named_zone(state, &(ta_zone_text){units, &parsed}, &slots.zone)) return false;
            if (!ta_calendar_identifier(state, ta_argument_at(&call->args, 2), &slots.calendar)) return false;
            break;
        }
        case TA_TEMPORAL_PLAIN_TIME:
            if (!ta_integer_arguments_of(state, call, (ta_integer_arguments){0, 6, 0, parts})) return false;
            if (!ta_valid_time_parts(parts)) return ta_temporal_range_error(state, "Invalid time");
            slots.value.plain.time = ta_time_of_parts(parts);
            break;
        case TA_TEMPORAL_PLAIN_DATE:
            if (!ta_integer_arguments_of(state, call, (ta_integer_arguments){0, 3, required, parts}) ||
                !ta_calendar_identifier(state, ta_argument_at(&call->args, 3), &slots.calendar) || !ta_date_of_parts(state, parts, &slots.value.plain.date)) return false;
            if (!ta_iso_date_within_limits(slots.value.plain.date)) return ta_temporal_range_error(state, "Date out of range");
            break;
        case TA_TEMPORAL_PLAIN_DATE_TIME: {
            if (!ta_integer_arguments_of(state, call, (ta_integer_arguments){0, 3, required, parts}) ||
                !ta_integer_arguments_of(state, call, (ta_integer_arguments){3, 6, 0, parts + 3}) ||
                !ta_calendar_identifier(state, ta_argument_at(&call->args, 9), &slots.calendar) || !ta_date_of_parts(state, parts, &slots.value.plain.date)) return false;
            if (!ta_valid_time_parts(parts + 3)) return ta_temporal_range_error(state, "Invalid time");
            slots.value.plain.time = ta_time_of_parts(parts + 3);
            ta_iso_date_time value = {slots.value.plain.date, slots.value.plain.time};
            if (!ta_iso_date_time_within_limits(&value)) return ta_temporal_range_error(state, "Date-time out of range");
            break;
        }
        case TA_TEMPORAL_PLAIN_YEAR_MONTH:
            if (!ta_integer_arguments_of(state, call, (ta_integer_arguments){0, 2, required, parts}) ||
                !ta_calendar_identifier(state, ta_argument_at(&call->args, 2), &slots.calendar) ||
                !ta_integer_arguments_of(state, call, (ta_integer_arguments){3, 1, 1, parts + 2}) ||
                !ta_date_of_parts(state, parts, &slots.value.plain.date)) return false;
            if (!ta_iso_year_month_within_limits(slots.value.plain.date.year, slots.value.plain.date.month))
                return ta_temporal_range_error(state, "Year and month out of range");
            break;
        default: /* PlainMonthDay(month, day, calendar, referenceISOYear) */
            if (!ta_integer_arguments_of(state, call, (ta_integer_arguments){0, 2, required, parts + 1}) ||
                !ta_calendar_identifier(state, ta_argument_at(&call->args, 2), &slots.calendar) ||
                !ta_integer_arguments_of(state, call, (ta_integer_arguments){3, 1, 1972, parts})) return false;
            {
                double ordered[3] = {parts[0], parts[1], parts[2]};
                if (!ta_date_of_parts(state, ordered, &slots.value.plain.date)) return false;
                if (!ta_iso_date_within_limits(slots.value.plain.date)) return ta_temporal_range_error(state, "Date out of range");
            }
            break;
    }
    if ((kind == TA_TEMPORAL_INSTANT || kind == TA_TEMPORAL_ZONED_DATE_TIME) && !ta_valid_epoch(state, slots.value.epoch)) return false;
    return ta_temporal_object(state, &slots, call->receiver);
}

/* Date.prototype.toTemporalInstant. */
bool ta_temporal_date_instant(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    ta_object *object = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD) : NULL;
    if (!object || object->value.ordinary.brand != TA_BRAND_DATE) return ta_temporal_type_error(state, "this is not a Date");
    double time = ((const ta_boxed_record *)object->value.ordinary.record)->primitive.number;
    ta_wide epoch;
    if (time != time || !ta_wide_from_number(time, &epoch)) return ta_temporal_range_error(state, "Invalid Date");
    return ta_make_instant(state, ta_wide_multiply(epoch, 1000000));
}
