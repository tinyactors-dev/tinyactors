/* The calendars besides ISO 8601 (intl-calendar.h). Days are counted as Dershowitz and Reingold's
 * Calendrical Calculations counts them, from R.D. 1 (0001-01-01 in the proleptic Gregorian
 * calendar), and each rule-based calendar is their arithmetic, its month codes and eras those
 * of the Intl era and monthCode proposal (CLDR's era codes). */
#include "intl-calendar.h"

/* Days from R.D. 0 to 1970-01-01. */
static const int64_t ta_cal_unix_rd = 719163;

static int64_t ta_cal_floor_div(int64_t dividend, int64_t divisor)
{
    int64_t quotient = dividend / divisor;
    return quotient - (dividend % divisor != 0 && (dividend < 0) != (divisor < 0));
}

static int64_t ta_cal_mod(int64_t dividend, int64_t divisor)
{
    return dividend - divisor * ta_cal_floor_div(dividend, divisor);
}

static int64_t ta_cal_rd_of_iso(ta_iso_date date)
{
    return ta_iso_epoch_days(date) + ta_cal_unix_rd;
}

static ta_iso_date ta_cal_iso_of_rd(int64_t rd)
{
    return ta_iso_from_epoch_days(rd - ta_cal_unix_rd);
}

/* ---- Names ---- */

static const char *const ta_cal_names[TA_CALENDAR_ID_COUNT] = {
    "iso8601", "buddhist", "chinese", "coptic", "dangi", "ethioaa", "ethiopic", "gregory", "hebrew", "indian",
    "islamic-civil", "islamic-tbla", "islamic-umalqura", "japanese", "persian", "roc",
};

static bool ta_cal_same(ta_bytes name, const char *text)
{
    size_t i = 0;
    for (; i < name.length && text[i]; ++i) {
        uint8_t c = name.data[i];
        if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + 32);
        if (c != (uint8_t)text[i]) return false;
    }
    return i == name.length && !text[i];
}

bool ta_calendar_named(ta_bytes name, ta_calendar_id *id)
{
    static const struct { const char *alias; ta_calendar_id id; } aliases[] = {
        {"islamicc", TA_CALENDAR_ID_ISLAMIC_CIVIL}, {"ethiopic-amete-alem", TA_CALENDAR_ID_ETHIOAA},
    };
    for (unsigned i = 0; i < TA_CALENDAR_ID_COUNT; ++i)
        if (ta_cal_same(name, ta_cal_names[i])) {
            *id = (ta_calendar_id)i;
            return true;
        }
    for (unsigned i = 0; i < sizeof aliases / sizeof aliases[0]; ++i)
        if (ta_cal_same(name, aliases[i].alias)) {
            *id = aliases[i].id;
            return true;
        }
    return false;
}

const char *ta_calendar_name(ta_calendar_id id)
{
    return ta_cal_names[id];
}

bool ta_calendar_tabled(ta_calendar_id id)
{
    return id == TA_CALENDAR_ID_CHINESE || id == TA_CALENDAR_ID_DANGI || id == TA_CALENDAR_ID_ISLAMIC_UMALQURA;
}

/* ---- The rule-based calendars ---- */

/* Coptic and Ethiopic: twelve months of 30 days and a thirteenth of 5, 6 in a year before a
 * Julian leap year. */
static const int64_t ta_cal_coptic_epoch = 103605, ta_cal_ethiopic_epoch = 2796;
/* The Ethiopic amete alem year of amete mihret 1. */
enum { TA_CAL_AMETE_ALEM = 5500 };

static int64_t ta_cal_coptic_epoch_of(ta_calendar_id id)
{
    return id == TA_CALENDAR_ID_COPTIC ? ta_cal_coptic_epoch : ta_cal_ethiopic_epoch;
}

/* Islamic arithmetic: the civil calendar's epoch is Friday 16 July 622 (Julian), the
 * astronomical's (tbla) the Thursday before. */
static const int64_t ta_cal_islamic_epoch = 227015;

static int64_t ta_cal_islamic_epoch_of(ta_calendar_id id)
{
    return id == TA_CALENDAR_ID_ISLAMIC_TBLA ? ta_cal_islamic_epoch - 1 : ta_cal_islamic_epoch;
}

static bool ta_cal_islamic_leap(int64_t year)
{
    return ta_cal_mod(14 + 11 * year, 30) < 11;
}

static int64_t ta_cal_islamic_rd(ta_calendar_id id, const ta_calendar_date *date)
{
    int64_t year = date->year, month = date->month;
    return date->day + 29 * (month - 1) + ta_cal_floor_div(6 * month - 1, 11) + (year - 1) * 354 + ta_cal_floor_div(3 + 11 * year, 30) +
        ta_cal_islamic_epoch_of(id) - 1;
}

static ta_calendar_date ta_cal_islamic_of_rd(ta_calendar_id id, int64_t rd)
{
    int64_t epoch = ta_cal_islamic_epoch_of(id);
    ta_calendar_date date = {ta_cal_floor_div(30 * (rd - epoch) + 10646, 10631), 1, 1, 1};
    int64_t prior = rd - ta_cal_islamic_rd(id, &date);
    date.month = (int32_t)ta_cal_floor_div(11 * prior + 330, 325);
    date.code = date.month;
    date.day = 1;
    date.day = (int32_t)(rd - ta_cal_islamic_rd(id, &date) + 1);
    return date;
}

/* Persian: the 33-year arithmetic rule, years from Nowruz 622 (21 March, Gregorian), with the
 * years whose Nowruz falls a day earlier than the rule says, by the astronomical vernal equinox
 * at Tehran (ICU's corrections, the same as ICU4X's, read from ICU 78). */
static const int64_t ta_cal_persian_epoch = 226895;
static const int16_t ta_cal_persian_earlier[] = {
    1503, 1602, 1635, 1668, 1701, 1734, 1767, 1800, 1833, 1866, 1899, 1932, 1965, 1998, 2031, 2060, 2064, 2097, 2130, 2159,
    2163, 2192, 2196, 2225, 2229, 2258, 2262, 2291, 2295, 2324, 2328, 2357, 2361, 2390, 2394, 2423, 2427, 2456, 2460, 2489,
    2493, 2522, 2526, 2555, 2559, 2588, 2592, 2621, 2625, 2654, 2658, 2687, 2691, 2720, 2724, 2749, 2753, 2757, 2782, 2786,
    2790, 2819, 2823, 2848, 2852, 2856, 2881, 2885, 2889, 2914, 2918, 2922, 2947, 2951, 2955, 2980, 2984, 2988,
};

static int64_t ta_cal_persian_new_year(int64_t year)
{
    int64_t day = ta_cal_persian_epoch + 365 * (year - 1) + ta_cal_floor_div(8 * year + 21, 33);
    size_t low = 0, high = sizeof ta_cal_persian_earlier / sizeof ta_cal_persian_earlier[0];
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_cal_persian_earlier[middle] < year) low = middle + 1;
        else high = middle;
    }
    return low < sizeof ta_cal_persian_earlier / sizeof ta_cal_persian_earlier[0] && ta_cal_persian_earlier[low] == year ? day - 1 : day;
}

static bool ta_cal_persian_leap(int64_t year)
{
    return ta_cal_persian_new_year(year + 1) - ta_cal_persian_new_year(year) == 366;
}

/* Hebrew: years from the creation, months counted from Tishri; the year's length follows the
 * molad of Tishri and its postponements. */
static const int64_t ta_cal_hebrew_epoch = -1373427;

static bool ta_cal_hebrew_leap(int64_t year)
{
    return ta_cal_mod(7 * year + 1, 19) < 7;
}

static int64_t ta_cal_hebrew_elapsed(int64_t year)
{
    int64_t months = ta_cal_floor_div(235 * year - 234, 19), parts = 12084 + 13753 * months;
    int64_t days = 29 * months + ta_cal_floor_div(parts, 25920);
    return ta_cal_mod(3 * (days + 1), 7) < 3 ? days + 1 : days;
}

static int64_t ta_cal_hebrew_new_year(int64_t year)
{
    int64_t before = ta_cal_hebrew_elapsed(year - 1), now = ta_cal_hebrew_elapsed(year), after = ta_cal_hebrew_elapsed(year + 1);
    int64_t correction = after - now == 356 ? 2 : now - before == 382 ? 1 : 0;
    return ta_cal_hebrew_epoch + now + correction;
}

/* A Hebrew month's days, by its code. */
static int32_t ta_cal_hebrew_month_days(int64_t year, int32_t code)
{
    int64_t length = ta_cal_hebrew_new_year(year + 1) - ta_cal_hebrew_new_year(year);
    switch (code) {
        case 2: return length % 10 == 5 ? 30 : 29; /* Heshvan: long in a complete year (355, 385) */
        case 3: return length % 10 == 3 ? 29 : 30; /* Kislev: short in a deficient year (353, 383) */
        case 4: case 6: case 8: case 10: case 12: return 29;
        default: return 30;
    }
}

/* Indian national (Saka): the year begins on 22 March, 21 March in a Gregorian leap year. */
enum { TA_CAL_SAKA = 78 };

static int64_t ta_cal_indian_new_year(int64_t year)
{
    int64_t gregorian = year + TA_CAL_SAKA;
    return ta_cal_rd_of_iso((ta_iso_date){gregorian, 3, ta_iso_leap(gregorian) ? 21 : 22});
}

/* ---- Host tables: chinese, dangi, islamic-umalqura ---- */

/* A table word: bit i set when month i + 1 has 30 days, then the leap month's ordinal. */
enum { TA_CAL_LEAP_SHIFT = 13, TA_CAL_LEAP_MASK = 0xf };

static bool ta_cal_table_word(const ta_calendar *calendar, int64_t year, uint32_t *word)
{
    int64_t index = year - calendar->first_year;
    if (index < 0 || index >= (int64_t)calendar->count) return false;
    *word = (uint32_t)ta_unpack_scalar((ta_binary64){.bits = calendar->years[index]});
    return true;
}

static int32_t ta_cal_table_months(uint32_t word)
{
    return (word >> TA_CAL_LEAP_SHIFT & TA_CAL_LEAP_MASK) ? 13 : 12;
}

static int64_t ta_cal_table_year_days(uint32_t word)
{
    int64_t days = 0;
    for (int32_t month = 0; month < ta_cal_table_months(word); ++month) days += (word >> month & 1) ? 30 : 29;
    return days;
}

/* The first day of a tabled year: the table's first year's, and the lengths of the years
 * between. */
static int64_t ta_cal_table_new_year(const ta_calendar *calendar, int64_t year)
{
    int64_t rd = calendar->first_day + ta_cal_unix_rd;
    uint32_t word;
    for (int64_t at = calendar->first_year; at < year && ta_cal_table_word(calendar, at, &word); ++at) rd += ta_cal_table_year_days(word);
    return rd;
}

/* ---- Chinese and dangi without a table ---- */

/* Outside the host's table the Chinese and Korean calendars are approximated with Calendrical
 * Calculations' rules for the year: month 11 holds the December solstice, a year from solstice to
 * solstice with 13 months has a leap month, the first without a major solar term, and the new
 * year is the second month after month 11's, or the third when one between is leap. The new moons
 * are the mean lunations with the largest of Meeus's periodic terms (Astronomical Algorithms,
 * 49), and the major solar terms the mean sun's with its equation of center; days are local:
 * Beijing's (UTC+8) for chinese, Seoul's (UTC+9) for dangi. A month can start a day away from
 * ICU's, whose astronomy is fuller. */
typedef struct { double epoch, period, zone; bool moon; } ta_cal_series;

/* The mean new moon of 2000-01-06 14:20 UT, and the mean sun at longitude 270 degrees on
 * 2000-12-21 (the true solstice is at 13:37 UT), as R.D. moments; the mean synodic month and
 * tropical year in days. */
static const double ta_cal_new_moon_epoch = 730125.59766, ta_cal_solstice_epoch = 730475.146;
static const double ta_cal_synodic_month = 29.530588861, ta_cal_tropical_year = 365.242189;
static const double ta_cal_radians = 3.14159265358979323846 / 180;

static int64_t ta_cal_floor(double x)
{
    int64_t whole = (int64_t)x;
    return whole - (x < (double)whole);
}

/* The moment of the series' event k: the new moon k after 2000-01-06's, or the major solar term
 * k after 2000's December solstice, each its mean moment corrected. */
static double ta_cal_event_moment(const ta_cal_series *series, int64_t k)
{
    double n = (double)k, moment = series->epoch + n * series->period;
    if (series->moon) {
        double sun = (2.5534 + 29.10535670 * n) * ta_cal_radians, moon = (201.5643 + 385.81693528 * n) * ta_cal_radians,
               node = (160.7108 + 390.67050284 * n) * ta_cal_radians;
        return moment - 0.40720 * ta_math_sin(moon) + 0.17241 * ta_math_sin(sun) + 0.01608 * ta_math_sin(2 * moon) +
            0.01039 * ta_math_sin(2 * node) + 0.00739 * ta_math_sin(moon - sun) - 0.00514 * ta_math_sin(moon + sun) +
            0.00208 * ta_math_sin(2 * sun);
    }
    /* The true sun leads the mean one by the equation of center, so it reaches the term earlier. */
    double anomaly = (347.48 + 29.9985 * n) * ta_cal_radians;
    return moment - (1.9148 * ta_math_sin(anomaly) + 0.0200 * ta_math_sin(2 * anomaly)) / 0.98564736;
}

/* The local day of the series' event k, and the first event on or after a day. */
static int64_t ta_cal_event_day(const ta_cal_series *series, int64_t k)
{
    return ta_cal_floor(ta_cal_event_moment(series, k) + series->zone);
}

static int64_t ta_cal_event_on_or_after(const ta_cal_series *series, int64_t day)
{
    int64_t k = ta_cal_floor(((double)day - series->zone - series->epoch) / series->period);
    while (ta_cal_event_day(series, k) < day) ++k;
    while (ta_cal_event_day(series, k - 1) >= day) --k;
    return k;
}

typedef struct { ta_cal_series moons, terms; } ta_cal_lunar;

static ta_cal_lunar ta_cal_lunar_of(ta_calendar_id id)
{
    double zone = id == TA_CALENDAR_ID_DANGI ? 9.0 / 24 : 8.0 / 24;
    return (ta_cal_lunar){{ta_cal_new_moon_epoch, ta_cal_synodic_month, zone, true},
                          {ta_cal_solstice_epoch, ta_cal_tropical_year / 12, zone, false}};
}

/* Whether the month from new moon k has no major solar term. */
static bool ta_cal_no_major_term(const ta_cal_lunar *lunar, int64_t k)
{
    int64_t start = ta_cal_event_day(&lunar->moons, k);
    return ta_cal_event_day(&lunar->terms, ta_cal_event_on_or_after(&lunar->terms, start)) >= ta_cal_event_day(&lunar->moons, k + 1);
}

/* The new moon that starts a year (whose new year falls in the ISO year of the same number). */
static int64_t ta_cal_lunar_new_moon(const ta_cal_lunar *lunar, int64_t year)
{
    int64_t before = ta_cal_event_day(&lunar->terms, 12 * (year - 2001)), after = ta_cal_event_day(&lunar->terms, 12 * (year - 2000));
    int64_t twelfth = ta_cal_event_on_or_after(&lunar->moons, before + 1), next_eleventh = ta_cal_event_on_or_after(&lunar->moons, after + 1) - 1;
    bool leap = next_eleventh - twelfth == 12;
    return leap && (ta_cal_no_major_term(lunar, twelfth) || ta_cal_no_major_term(lunar, twelfth + 1)) ? twelfth + 2 : twelfth + 1;
}

static int64_t ta_cal_lunar_new_year(ta_calendar_id id, int64_t year)
{
    ta_cal_lunar lunar = ta_cal_lunar_of(id);
    return ta_cal_event_day(&lunar.moons, ta_cal_lunar_new_moon(&lunar, year));
}

/* A year as the host's table words it: the months with 30 days, and the leap month's ordinal (the
 * first month without a major term, never the first month) in a year of 13 months. */
static uint32_t ta_cal_lunar_word(ta_calendar_id id, int64_t year)
{
    ta_cal_lunar lunar = ta_cal_lunar_of(id);
    int64_t first = ta_cal_lunar_new_moon(&lunar, year), count = ta_cal_lunar_new_moon(&lunar, year + 1) - first;
    uint32_t word = 0, leap = 0;
    for (int64_t i = 0; i < count; ++i) {
        if (ta_cal_event_day(&lunar.moons, first + i + 1) - ta_cal_event_day(&lunar.moons, first + i) == 30) word |= 1u << i;
        if (count == 13 && !leap && i > 0 && ta_cal_no_major_term(&lunar, first + i)) leap = (uint32_t)i + 1;
    }
    if (count == 13 && !leap) leap = 13;
    return word | leap << TA_CAL_LEAP_SHIFT;
}

/* A tabled calendar's year: the host's table's word, else for chinese and dangi the
 * approximation's; false for islamic-umalqura outside its table, which islamic-civil's rules
 * count. */
static bool ta_cal_word(const ta_calendar *calendar, int64_t year, uint32_t *word)
{
    if (!ta_calendar_tabled(calendar->id)) return false;
    if (ta_cal_table_word(calendar, year, word)) return true;
    if (calendar->id == TA_CALENDAR_ID_ISLAMIC_UMALQURA) return false;
    *word = ta_cal_lunar_word(calendar->id, year);
    return true;
}

/* ---- Per calendar ---- */

/* The calendar a tabled one falls back to outside its table. */
static ta_calendar_id ta_cal_rule(const ta_calendar *calendar)
{
    return calendar->id == TA_CALENDAR_ID_ISLAMIC_UMALQURA ? TA_CALENDAR_ID_ISLAMIC_CIVIL : calendar->id;
}

int32_t ta_calendar_months_in_year(const ta_calendar *calendar, int64_t year)
{
    uint32_t word;
    if (ta_cal_word(calendar, year, &word)) return ta_cal_table_months(word);
    switch (calendar->id) {
        case TA_CALENDAR_ID_COPTIC: case TA_CALENDAR_ID_ETHIOPIC: case TA_CALENDAR_ID_ETHIOAA: return 13;
        case TA_CALENDAR_ID_HEBREW: return ta_cal_hebrew_leap(year) ? 13 : 12;
        default: return 12;
    }
}

int32_t ta_calendar_code_of(const ta_calendar *calendar, ta_calendar_month month)
{
    uint32_t word;
    if (ta_cal_word(calendar, month.year, &word)) {
        int32_t leap = (int32_t)(word >> TA_CAL_LEAP_SHIFT & TA_CAL_LEAP_MASK);
        if (!leap || month.month < leap) return month.month;
        return month.month == leap ? TA_CALENDAR_LEAP_CODE + month.month - 1 : month.month - 1;
    }
    if (calendar->id == TA_CALENDAR_ID_HEBREW && ta_cal_hebrew_leap(month.year) && month.month >= 6)
        return month.month == 6 ? TA_CALENDAR_LEAP_CODE + 5 : month.month - 1;
    return month.month;
}

int32_t ta_calendar_month_of_code(const ta_calendar *calendar, const ta_calendar_code_query *query)
{
    int32_t count = ta_calendar_months_in_year(calendar, query->year);
    for (int32_t month = 1; month <= count; ++month)
        if (ta_calendar_code_of(calendar, (ta_calendar_month){query->year, month}) == query->code) return month;
    if (!query->constrain) return 0;
    /* A leap month the year lacks: the month after its base (Adar for Adar I), else the base. */
    if (query->code > TA_CALENDAR_LEAP_CODE) {
        int32_t base = query->code - TA_CALENDAR_LEAP_CODE;
        if (calendar->id == TA_CALENDAR_ID_HEBREW) base += 1;
        for (int32_t month = 1; month <= count; ++month)
            if (ta_calendar_code_of(calendar, (ta_calendar_month){query->year, month}) == base) return month;
    }
    return count;
}

bool ta_calendar_code_valid(ta_calendar_id id, int32_t code)
{
    switch (id) {
        case TA_CALENDAR_ID_CHINESE: case TA_CALENDAR_ID_DANGI:
            return (code >= 1 && code <= 12) || (code > TA_CALENDAR_LEAP_CODE && code <= TA_CALENDAR_LEAP_CODE + 12);
        case TA_CALENDAR_ID_HEBREW: return (code >= 1 && code <= 12) || code == TA_CALENDAR_LEAP_CODE + 5;
        case TA_CALENDAR_ID_COPTIC: case TA_CALENDAR_ID_ETHIOPIC: case TA_CALENDAR_ID_ETHIOAA: return code >= 1 && code <= 13;
        default: return code >= 1 && code <= 12;
    }
}

int32_t ta_calendar_days_in_month(const ta_calendar *calendar, ta_calendar_month month)
{
    uint32_t word;
    if (ta_cal_word(calendar, month.year, &word)) return (word >> (month.month - 1) & 1) ? 30 : 29;
    int64_t year = month.year;
    switch (ta_cal_rule(calendar)) {
        case TA_CALENDAR_ID_COPTIC: case TA_CALENDAR_ID_ETHIOPIC: case TA_CALENDAR_ID_ETHIOAA:
            if (month.month < 13) return 30;
            if (calendar->id == TA_CALENDAR_ID_ETHIOAA) year -= TA_CAL_AMETE_ALEM;
            return ta_cal_mod(year, 4) == 3 ? 6 : 5;
        case TA_CALENDAR_ID_HEBREW: {
            int32_t code = ta_calendar_code_of(calendar, month);
            return code == TA_CALENDAR_LEAP_CODE + 5 ? 30 : ta_cal_hebrew_month_days(year, code); /* Adar I has 30 */
        }
        case TA_CALENDAR_ID_INDIAN:
            if (month.month == 1) return ta_iso_leap(year + TA_CAL_SAKA) ? 31 : 30;
            return month.month <= 6 ? 31 : 30;
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA:
            return month.month % 2 || (month.month == 12 && ta_cal_islamic_leap(year)) ? 30 : 29;
        case TA_CALENDAR_ID_PERSIAN:
            if (month.month <= 6) return 31;
            return month.month < 12 || ta_cal_persian_leap(year) ? 30 : 29;
        case TA_CALENDAR_ID_BUDDHIST: return ta_iso_days_in_month(year - 543, month.month);
        case TA_CALENDAR_ID_ROC: return ta_iso_days_in_month(year + 1911, month.month);
        default: return ta_iso_days_in_month(year, month.month);
    }
}

int32_t ta_calendar_days_in_year(const ta_calendar *calendar, int64_t year)
{
    int32_t days = 0, count = ta_calendar_months_in_year(calendar, year);
    for (int32_t month = 1; month <= count; ++month) days += ta_calendar_days_in_month(calendar, (ta_calendar_month){year, month});
    return days;
}

bool ta_calendar_leap_year(const ta_calendar *calendar, int64_t year)
{
    uint32_t word;
    if (ta_cal_word(calendar, year, &word)) {
        if (calendar->id != TA_CALENDAR_ID_ISLAMIC_UMALQURA) return ta_cal_table_months(word) == 13;
        return ta_calendar_days_in_year(calendar, year) == 355;
    }
    switch (ta_cal_rule(calendar)) {
        case TA_CALENDAR_ID_HEBREW: return ta_cal_hebrew_leap(year);
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA: return ta_cal_islamic_leap(year);
        case TA_CALENDAR_ID_PERSIAN: return ta_cal_persian_leap(year);
        default: return ta_calendar_days_in_year(calendar, year) == 366;
    }
}

/* The R.D. of a calendar's year's first day. */
static int64_t ta_cal_new_year(const ta_calendar *calendar, int64_t year)
{
    uint32_t word;
    if (ta_calendar_tabled(calendar->id) && ta_cal_table_word(calendar, year, &word)) return ta_cal_table_new_year(calendar, year);
    if (calendar->id == TA_CALENDAR_ID_CHINESE || calendar->id == TA_CALENDAR_ID_DANGI) return ta_cal_lunar_new_year(calendar->id, year);
    switch (ta_cal_rule(calendar)) {
        case TA_CALENDAR_ID_COPTIC: case TA_CALENDAR_ID_ETHIOPIC: case TA_CALENDAR_ID_ETHIOAA: {
            if (calendar->id == TA_CALENDAR_ID_ETHIOAA) year -= TA_CAL_AMETE_ALEM;
            return ta_cal_coptic_epoch_of(calendar->id == TA_CALENDAR_ID_COPTIC ? TA_CALENDAR_ID_COPTIC : TA_CALENDAR_ID_ETHIOPIC) - 1 +
                365 * (year - 1) + ta_cal_floor_div(year, 4) + 1;
        }
        case TA_CALENDAR_ID_HEBREW: return ta_cal_hebrew_new_year(year);
        case TA_CALENDAR_ID_INDIAN: return ta_cal_indian_new_year(year);
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA:
            return ta_cal_islamic_rd(ta_cal_rule(calendar), &(ta_calendar_date){year, 1, 1, 1});
        case TA_CALENDAR_ID_PERSIAN: return ta_cal_persian_new_year(year);
        case TA_CALENDAR_ID_BUDDHIST: return ta_cal_rd_of_iso((ta_iso_date){year - 543, 1, 1});
        case TA_CALENDAR_ID_ROC: return ta_cal_rd_of_iso((ta_iso_date){year + 1911, 1, 1});
        default: return ta_cal_rd_of_iso((ta_iso_date){year, 1, 1});
    }
}

/* A year whose first day is at or before rd, close to it: the search's start. */
static int64_t ta_cal_year_guess(const ta_calendar *calendar, int64_t rd)
{
    ta_iso_date iso = ta_cal_iso_of_rd(rd);
    switch (ta_cal_rule(calendar)) {
        case TA_CALENDAR_ID_BUDDHIST: return iso.year + 543;
        case TA_CALENDAR_ID_ROC: return iso.year - 1911;
        case TA_CALENDAR_ID_COPTIC: return iso.year - 283;
        case TA_CALENDAR_ID_ETHIOPIC: return iso.year - 7;
        case TA_CALENDAR_ID_ETHIOAA: return iso.year - 7 + TA_CAL_AMETE_ALEM;
        case TA_CALENDAR_ID_HEBREW: return iso.year + 3760;
        case TA_CALENDAR_ID_INDIAN: return iso.year - TA_CAL_SAKA;
        case TA_CALENDAR_ID_PERSIAN: return iso.year - 621;
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA:
            return ta_cal_islamic_of_rd(ta_cal_rule(calendar), rd).year;
        default: return iso.year;
    }
}

ta_calendar_date ta_calendar_from_iso(const ta_calendar *calendar, ta_iso_date date)
{
    if (calendar->id == TA_CALENDAR_ID_ISO8601 || calendar->id == TA_CALENDAR_ID_GREGORY || calendar->id == TA_CALENDAR_ID_JAPANESE)
        return (ta_calendar_date){date.year, date.month, date.month, date.day};
    if (calendar->id == TA_CALENDAR_ID_BUDDHIST) return (ta_calendar_date){date.year + 543, date.month, date.month, date.day};
    if (calendar->id == TA_CALENDAR_ID_ROC) return (ta_calendar_date){date.year - 1911, date.month, date.month, date.day};
    int64_t rd = ta_cal_rd_of_iso(date), year = ta_cal_year_guess(calendar, rd);
    while (ta_cal_new_year(calendar, year) > rd) --year;
    while (ta_cal_new_year(calendar, year + 1) <= rd) ++year;
    int64_t day = rd - ta_cal_new_year(calendar, year);
    int32_t month = 1, count = ta_calendar_months_in_year(calendar, year);
    for (int32_t length; month < count && day >= (length = ta_calendar_days_in_month(calendar, (ta_calendar_month){year, month})); ++month)
        day -= length;
    return (ta_calendar_date){year, month, ta_calendar_code_of(calendar, (ta_calendar_month){year, month}), (int32_t)day + 1};
}

ta_iso_date ta_calendar_to_iso(const ta_calendar *calendar, const ta_calendar_date *date)
{
    if (calendar->id == TA_CALENDAR_ID_ISO8601 || calendar->id == TA_CALENDAR_ID_GREGORY || calendar->id == TA_CALENDAR_ID_JAPANESE)
        return (ta_iso_date){date->year, date->month, date->day};
    if (calendar->id == TA_CALENDAR_ID_BUDDHIST) return (ta_iso_date){date->year - 543, date->month, date->day};
    if (calendar->id == TA_CALENDAR_ID_ROC) return (ta_iso_date){date->year + 1911, date->month, date->day};
    int64_t rd = ta_cal_new_year(calendar, date->year);
    for (int32_t month = 1; month < date->month; ++month) rd += ta_calendar_days_in_month(calendar, (ta_calendar_month){date->year, month});
    return ta_cal_iso_of_rd(rd + date->day - 1);
}

/* ---- Eras ---- */

/* Japan's modern eras, each from its first day (Meiji from 1873, when Japan took the Gregorian
 * calendar; dates before are ce or bce), its year 1 the ISO year after the offset. */
static const struct { const char *code; ta_iso_date start; int64_t offset; } ta_cal_japanese_eras[] = {
    {"reiwa", {2019, 5, 1}, 2018}, {"heisei", {1989, 1, 8}, 1988}, {"showa", {1926, 12, 25}, 1925},
    {"taisho", {1912, 7, 30}, 1911}, {"meiji", {1873, 1, 1}, 1867},
};

bool ta_calendar_has_eras(ta_calendar_id id)
{
    return id != TA_CALENDAR_ID_ISO8601 && id != TA_CALENDAR_ID_CHINESE && id != TA_CALENDAR_ID_DANGI;
}

/* A calendar's eras: the code of the era from year 1 on and of the one before it (NULL for a
 * calendar whose single era counts negative years). */
typedef struct { const char *now, *before; } ta_cal_eras;

static ta_cal_eras ta_cal_eras_of(ta_calendar_id id)
{
    switch (id) {
        case TA_CALENDAR_ID_GREGORY: case TA_CALENDAR_ID_JAPANESE: return (ta_cal_eras){"ce", "bce"};
        case TA_CALENDAR_ID_ROC: return (ta_cal_eras){"roc", "broc"};
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA: case TA_CALENDAR_ID_ISLAMIC_UMALQURA: return (ta_cal_eras){"ah", "bh"};
        case TA_CALENDAR_ID_ETHIOPIC: return (ta_cal_eras){"am", "aa"};
        case TA_CALENDAR_ID_BUDDHIST: return (ta_cal_eras){"be", NULL};
        case TA_CALENDAR_ID_COPTIC: case TA_CALENDAR_ID_HEBREW: return (ta_cal_eras){"am", NULL};
        case TA_CALENDAR_ID_ETHIOAA: return (ta_cal_eras){"aa", NULL};
        case TA_CALENDAR_ID_INDIAN: return (ta_cal_eras){"shaka", NULL};
        case TA_CALENDAR_ID_PERSIAN: return (ta_cal_eras){"ap", NULL};
        default: return (ta_cal_eras){NULL, NULL};
    }
}

bool ta_calendar_era_of(const ta_calendar *calendar, const ta_calendar_date *date, ta_calendar_era *era)
{
    ta_cal_eras eras = ta_cal_eras_of(calendar->id);
    if (!eras.now) return false;
    if (calendar->id == TA_CALENDAR_ID_JAPANESE) {
        ta_iso_date iso = {date->year, date->month, date->day};
        for (unsigned i = 0; i < sizeof ta_cal_japanese_eras / sizeof ta_cal_japanese_eras[0]; ++i)
            if (ta_iso_compare_date(iso, ta_cal_japanese_eras[i].start) >= 0) {
                *era = (ta_calendar_era){ta_cal_japanese_eras[i].code, date->year - ta_cal_japanese_eras[i].offset};
                return true;
            }
    }
    if (date->year > 0 || !eras.before) *era = (ta_calendar_era){eras.now, date->year};
    else if (calendar->id == TA_CALENDAR_ID_ETHIOPIC) *era = (ta_calendar_era){eras.before, date->year + TA_CAL_AMETE_ALEM};
    else *era = (ta_calendar_era){eras.before, 1 - date->year};
    return true;
}

bool ta_calendar_year_of_era(ta_calendar_id id, const ta_calendar_era_input *input, int64_t *year)
{
    ta_cal_eras eras = ta_cal_eras_of(id);
    if (!eras.now) return false;
    ta_bytes era = input->era;
    if (id == TA_CALENDAR_ID_GREGORY || id == TA_CALENDAR_ID_JAPANESE) {
        if (ta_cal_same(era, "ad")) era = ta_text("ce");
        else if (ta_cal_same(era, "bc")) era = ta_text("bce");
    }
    if (id == TA_CALENDAR_ID_JAPANESE)
        for (unsigned i = 0; i < sizeof ta_cal_japanese_eras / sizeof ta_cal_japanese_eras[0]; ++i)
            if (ta_equal(era, ta_text(ta_cal_japanese_eras[i].code))) {
                *year = input->year + ta_cal_japanese_eras[i].offset;
                return true;
            }
    if (ta_equal(era, ta_text(eras.now))) {
        *year = input->year;
        return true;
    }
    if (!eras.before || !ta_equal(era, ta_text(eras.before))) return false;
    *year = id == TA_CALENDAR_ID_ETHIOPIC ? input->year - TA_CAL_AMETE_ALEM : 1 - input->year;
    return true;
}

/* ---- Arithmetic ---- */

/* Whether a calendar's months are ISO's (its years an offset of ISO's): ISO 8601's arithmetic. */
static bool ta_cal_iso_months(ta_calendar_id id)
{
    return id == TA_CALENDAR_ID_ISO8601 || id == TA_CALENDAR_ID_GREGORY || id == TA_CALENDAR_ID_JAPANESE ||
        id == TA_CALENDAR_ID_BUDDHIST || id == TA_CALENDAR_ID_ROC;
}

/* Whether a calendar's years have different counts of months (a leap month). */
static bool ta_cal_leap_months(ta_calendar_id id)
{
    return id == TA_CALENDAR_ID_HEBREW || id == TA_CALENDAR_ID_CHINESE || id == TA_CALENDAR_ID_DANGI;
}

/* A month count past which no date is within Temporal's limits, in any calendar. */
static const int64_t ta_cal_most_months = 13 * 600000;

/* BalanceNonISODate for a month: a year and an ordinal that may lie outside its year's months, as
 * the year and month it names; false past ta_cal_most_months. */
typedef struct { int64_t year, month; } ta_cal_month_count;
static bool ta_cal_balance_month(const ta_calendar *calendar, ta_cal_month_count count, ta_calendar_month *out)
{
    if (count.month > ta_cal_most_months || count.month < -ta_cal_most_months) return false;
    if (!ta_cal_leap_months(calendar->id)) {
        int64_t months = ta_calendar_months_in_year(calendar, count.year);
        *out = (ta_calendar_month){count.year + ta_cal_floor_div(count.month - 1, months), (int32_t)(ta_cal_mod(count.month - 1, months) + 1)};
        return true;
    }
    while (count.month < 1) count.month += ta_calendar_months_in_year(calendar, --count.year);
    for (int32_t months; count.month > (months = ta_calendar_months_in_year(calendar, count.year)); ++count.year) count.month -= months;
    *out = (ta_calendar_month){count.year, (int32_t)count.month};
    return true;
}

bool ta_calendar_add(const ta_calendar *calendar, const ta_calendar_addition *addition, ta_iso_date *date)
{
    const ta_date_duration *duration = addition->duration;
    if (ta_cal_iso_months(calendar->id)) return ta_iso_date_add(date, duration, addition->overflow);
    double days = duration->days + 7 * duration->weeks;
    if (!(duration->years > -3e6 && duration->years < 3e6) || !(duration->months > -1e8 && duration->months < 1e8) ||
        !(days > -1e9 && days < 1e9)) return false;
    /* The month code in the year the years reach (constrained, or none: reject), the months added
     * to its ordinal, the day regulated in that month, and the days added. */
    ta_calendar_date parts = ta_calendar_from_iso(calendar, *date);
    int64_t year = parts.year + (int64_t)duration->years;
    int32_t month = ta_calendar_month_of_code(calendar, &(ta_calendar_code_query){year, parts.code, addition->overflow == TA_OVERFLOW_CONSTRAIN});
    ta_calendar_month reached;
    if (!month || !ta_cal_balance_month(calendar, (ta_cal_month_count){year, month + (int64_t)duration->months}, &reached)) return false;
    int32_t day = parts.day, length = ta_calendar_days_in_month(calendar, reached);
    if (day > length) {
        if (addition->overflow == TA_OVERFLOW_REJECT) return false;
        day = length;
    }
    *date = ta_iso_add_days(ta_calendar_to_iso(calendar, &(ta_calendar_date){reached.year, reached.month, 0, day}), (int64_t)days);
    return ta_iso_date_within_limits(*date);
}

/* NonISODateUntil's search: the dates as the calendar has them, and the direction. */
typedef struct { const ta_calendar *calendar; ta_calendar_date from, to; int sign; } ta_cal_until;

/* A month code's place in the year's order: a leap month after the month of its number. */
static int32_t ta_cal_code_order(int32_t code)
{
    return code > TA_CALENDAR_LEAP_CODE ? 2 * (code - TA_CALENDAR_LEAP_CODE) + 1 : 2 * code;
}

/* CompareSurpasses: whether a year, a month (its code, or by_code false its ordinal) and a day lie
 * past the end in the search's direction. */
typedef struct { ta_calendar_date at; bool by_code; } ta_cal_place;
static bool ta_cal_past(const ta_cal_until *until, const ta_cal_place *place)
{
    const ta_calendar_date *at = &place->at, *to = &until->to;
    if (at->year != to->year) return until->sign * (at->year < to->year ? -1 : 1) > 0;
    if (place->by_code && at->code != to->code) return until->sign * (ta_cal_code_order(at->code) - ta_cal_code_order(to->code)) > 0;
    if (!place->by_code && at->month != to->month) return until->sign * (at->month - to->month) > 0;
    return until->sign * (at->day - to->day) > 0;
}

/* The start date moved by years (its month code constrained in the year reached) and then months,
 * before its day is regulated; false past the limits. */
static bool ta_cal_moved(const ta_cal_until *until, const ta_cal_month_count *by, ta_calendar_month *out)
{
    int64_t year = until->from.year + by->year;
    int32_t month = ta_calendar_month_of_code(until->calendar, &(ta_calendar_code_query){year, until->from.code, true});
    return ta_cal_balance_month(until->calendar, (ta_cal_month_count){year, month + by->month}, out);
}

/* NonISODateSurpasses for years and months: whether the start moved by them lies past the end. */
static bool ta_cal_surpasses(const ta_cal_until *until, const ta_cal_month_count *by)
{
    ta_calendar_month moved;
    if (ta_cal_past(until, &(ta_cal_place){{until->from.year + by->year, 0, until->from.code, until->from.day}, true})) return true;
    if (!ta_cal_moved(until, by, &moved)) return true;
    return ta_cal_past(until, &(ta_cal_place){{moved.year, moved.month, 0, until->from.day}, false});
}

/* The largest count (of years, or of months after the years) in the direction of the search whose
 * move does not pass the end, from an estimate. */
typedef struct { ta_cal_month_count base; int64_t estimate; bool months; } ta_cal_count_query;
static int64_t ta_cal_count(const ta_cal_until *until, const ta_cal_count_query *query)
{
    int sign = until->sign;
    ta_cal_month_count by = query->base;
    int64_t *count = query->months ? &by.month : &by.year;
    *count = query->estimate;
    while (sign * *count > 0 && ta_cal_surpasses(until, &by)) *count -= sign;
    if (sign * *count < 0) *count = 0;
    for (;;) {
        *count += sign;
        if (ta_cal_surpasses(until, &by)) break;
    }
    return *count - sign;
}

ta_date_duration ta_calendar_until(const ta_calendar *calendar, const ta_calendar_span *span)
{
    if (ta_cal_iso_months(calendar->id) || (span->largest != TA_UNIT_YEAR && span->largest != TA_UNIT_MONTH))
        return ta_iso_date_until(span->one, span->two, span->largest);
    ta_cal_until until = {calendar, ta_calendar_from_iso(calendar, span->one), ta_calendar_from_iso(calendar, span->two), 0};
    until.sign = -ta_iso_compare_date(span->one, span->two);
    if (!until.sign) return (ta_date_duration){0, 0, 0, 0};
    int64_t years = 0;
    if (span->largest == TA_UNIT_YEAR)
        years = ta_cal_count(&until, &(ta_cal_count_query){{0, 0}, until.to.year - until.from.year, false});
    /* The months from the start's month in the year reached to the end's, estimated from the
     * years between by the calendar's mean count of months. */
    int64_t year = until.from.year + years;
    int32_t month = ta_calendar_month_of_code(calendar, &(ta_calendar_code_query){year, until.from.code, true});
    double mean = ta_cal_leap_months(calendar->id) ? 235.0 / 19 : ta_calendar_months_in_year(calendar, year);
    int64_t estimate = ta_cal_floor((double)(until.to.year - year) * mean + 0.5) + until.to.month - month;
    int64_t months = ta_cal_count(&until, &(ta_cal_count_query){{years, 0}, estimate, true});
    /* The days from the moved date, its day regulated, to the end. */
    ta_calendar_month moved;
    if (!ta_cal_moved(&until, &(ta_cal_month_count){years, months}, &moved)) return (ta_date_duration){0, 0, 0, 0};
    int32_t length = ta_calendar_days_in_month(calendar, moved), day = until.from.day < length ? until.from.day : length;
    ta_iso_date start = ta_calendar_to_iso(calendar, &(ta_calendar_date){moved.year, moved.month, 0, day});
    return (ta_date_duration){(double)years, (double)months, 0, (double)(ta_iso_epoch_days(span->two) - ta_iso_epoch_days(start))};
}
