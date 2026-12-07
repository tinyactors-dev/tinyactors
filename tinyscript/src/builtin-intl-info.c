/* Intl.Locale.prototype's info methods (Intl Locale Info): getCalendars, getCollations,
 * getHourCycles, getNumberingSystems, getTextInfo, getTimeZones and getWeekInfo. A locale's own
 * keyword answers first (ca, co, hc, nu, fw); otherwise the region RegionPreference picks keys
 * CLDR's supplemental data, compiled in (src/intl-info.inc, by tools/intl-info-data.mjs), and the
 * numbering system is the default of the locale's data, the host's for a locale other than "en". */
#include "intl-builtin.h"
#include "intl-info.inc"

static const char *ta_info_find(const ta_intl_alias *table, size_t count, ta_bytes key)
{
    size_t low = 0, high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        int order = ta_intl_compare(ta_text(table[middle].from), key);
        if (!order) return table[middle].to;
        if (order < 0) low = middle + 1;
        else high = middle;
    }
    return NULL;
}

/* A region code, uppercase: two letters or three digits. */
typedef struct { uint8_t text[3]; size_t length; } ta_info_region;

static bool ta_info_region_code(ta_bytes from, ta_info_region *region)
{
    size_t length = from.length >= 3 && ta_intl_digits((ta_bytes){from.data, 3}) ? 3 :
        from.length >= 2 && ta_intl_alpha((ta_bytes){from.data, 2}) ? 2 : 0;
    if (!length) return false;
    for (size_t i = 0; i < length; ++i) region->text[i] = ta_intl_upper(from.data[i]);
    region->length = length;
    return true;
}

static ta_bytes ta_info_region_bytes(const ta_info_region *region) { return (ta_bytes){region->text, region->length}; }

/* RegionPreference: the rg keyword's region, the region subtag, the sd keyword's region, the
 * region Add Likely Subtags gives, or 001. */
static bool ta_info_region_of(ta_tinyscript_executor *state, const ta_intl_locale *locale, ta_info_region *region)
{
    ta_bytes value;
    if (ta_intl_keyword_value(locale, "rg", &value) && value.length >= 6 && ta_info_region_code(value, region)) return true;
    if (locale->region.length && ta_info_region_code(locale->region, region)) return true;
    if (ta_intl_keyword_value(locale, "sd", &value) && value.length >= 3 && ta_info_region_code(value, region)) return true;
    ta_intl_locale maximal = *locale;
    ta_intl_tag_status status = ta_intl_likely_subtags(ta_heap_arena(state), &maximal, TA_INTL_MAXIMIZE);
    if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (status == TA_INTL_TAG_OK && maximal.region.length && ta_info_region_code(maximal.region, region)) return true;
    *region = (ta_info_region){{'0', '0', '1'}, 3};
    return true;
}

/* A list of names separated by spaces, as an array. */
static bool ta_info_push_names(ta_tinyscript_executor *state, ta_bytes names)
{
    uint32_t count = 0;
    size_t start = 0;
    for (size_t i = 0; i <= names.length; ++i) {
        if (i < names.length && names.data[i] != ' ') continue;
        if (i > start) {
            if (!ta_ascii_value(state, (ta_bytes){names.data + start, i - start})) return false;
            ++count;
        }
        start = i + 1;
    }
    return ta_intl_array_of(state, count);
}

/* The value of a table at a region, else at 001. */
typedef struct { const ta_intl_alias *table; size_t count; } ta_info_table;

static ta_bytes ta_info_by_region(const ta_info_table *table, const ta_info_region *region)
{
    const char *found = ta_info_find(table->table, table->count, ta_info_region_bytes(region));
    if (!found) found = ta_info_find(table->table, table->count, ta_text("001"));
    return found ? ta_text(found) : (ta_bytes){0};
}

static bool ta_info_put(ta_tinyscript_executor *state, double handle, const char *name)
{
    ta_key key;
    ta_binary64 value = ta_pop_slot(state);
    return ta_ascii_value(state, ta_text(name)) && ta_property_key(state, ta_pop_slot(state), &key) &&
        ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits});
}

/* TextDirectionOfLocale: the direction of the script, or of the one Add Likely Subtags gives. */
static bool ta_info_text(ta_tinyscript_executor *state, const ta_intl_locale *locale)
{
    ta_bytes script = locale->script;
    if (!script.length) {
        ta_intl_locale maximal = *locale;
        ta_intl_tag_status status = ta_intl_likely_subtags(ta_heap_arena(state), &maximal, TA_INTL_MAXIMIZE);
        if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (status == TA_INTL_TAG_OK) script = maximal.script;
    }
    const char *direction = NULL;
    if (script.length == 4) {
        uint8_t cased[4] = {ta_intl_upper(script.data[0]), ta_intl_lower(script.data[1]), ta_intl_lower(script.data[2]), ta_intl_lower(script.data[3])};
        ta_bytes code = {cased, 4};
        for (size_t i = 0; i < sizeof ta_intl_info_rtl_scripts / sizeof ta_intl_info_rtl_scripts[0] && !direction; ++i)
            if (ta_equal(code, ta_text(ta_intl_info_rtl_scripts[i]))) direction = "rtl";
        for (size_t i = 0; i < sizeof ta_intl_info_ltr_scripts / sizeof ta_intl_info_ltr_scripts[0] && !direction; ++i)
            if (ta_equal(code, ta_text(ta_intl_info_ltr_scripts[i]))) direction = "ltr";
    }
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!(direction ? ta_ascii_value(state, ta_text(direction)) : ta_push_slot(state, ta_pack_value(TA_VOID, 0))) ||
        !ta_info_put(state, handle, "direction")) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* WeekInfoOfLocale: the first day, the fw keyword's when it names a day, and the weekend, sorted. */
static bool ta_info_week(ta_tinyscript_executor *state, const ta_intl_locale *locale)
{
    static const char *const days[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
    ta_info_region region;
    if (!ta_info_region_of(state, locale, &region)) return false;
    ta_bytes week = ta_info_by_region(&(ta_info_table){ta_intl_info_weeks, sizeof ta_intl_info_weeks / sizeof ta_intl_info_weeks[0]}, &region);
    if (week.length != 3) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t first = (uint32_t)(week.data[0] - '0'), from = (uint32_t)(week.data[1] - '0'), to = (uint32_t)(week.data[2] - '0');
    ta_bytes value;
    if (ta_intl_keyword_value(locale, "fw", &value))
        for (uint32_t day = 0; day < 7; ++day)
            if (ta_equal(value, ta_text(days[day]))) first = day + 1;
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, first)) || !ta_info_put(state, handle, "firstDay")) return false;
    uint32_t count = 0;
    for (uint32_t day = 1; day <= 7; ++day) {
        bool weekend = from <= to ? day >= from && day <= to : day >= from || day <= to;
        if (weekend && !ta_push_slot(state, ta_pack_value(TA_NUMBER, day))) return false;
        count += weekend;
    }
    if (!ta_intl_array_of(state, count) || !ta_info_put(state, handle, "weekend")) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* HourCyclesOfLocale: the hc keyword's, else the preferred cycle of the language in the region,
 * or of the region. */
static bool ta_info_hour_cycles(ta_tinyscript_executor *state, const ta_intl_locale *locale)
{
    ta_bytes value;
    if (ta_intl_keyword_value(locale, "hc", &value)) return ta_ascii_value(state, value) && ta_intl_array_of(state, 1);
    ta_info_region region;
    if (!ta_info_region_of(state, locale, &region)) return false;
    static const ta_info_table table = {ta_intl_info_hour_cycles, sizeof ta_intl_info_hour_cycles / sizeof ta_intl_info_hour_cycles[0]};
    const char *found = NULL;
    if (locale->language.length && !ta_equal(locale->language, ta_text("und"))) {
        ta_intl_text key = ta_intl_new_text(state);
        ta_intl_append(&key, locale->language);
        ta_intl_put(&key, '-');
        ta_intl_append(&key, ta_info_region_bytes(&region));
        if (key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        found = ta_info_find(table.table, table.count, ta_intl_bytes(&key));
    }
    return ta_info_push_names(state, found ? ta_text(found) : ta_info_by_region(&table, &region));
}

/* NumberingSystemsOfLocale: the nu keyword's, else those of the first locale a lookup by prefix
 * finds in CLDR's table (the default first, then the native one), else latn. */
static bool ta_info_numbering(ta_tinyscript_executor *state, const ta_intl_locale *locale)
{
    ta_bytes value;
    if (ta_intl_keyword_value(locale, "nu", &value)) return ta_ascii_value(state, value) && ta_intl_array_of(state, 1);
    ta_intl_text text = ta_intl_new_text(state);
    ta_intl_write_locale(&text, &(ta_intl_write){locale, true});
    if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    const char *found = NULL;
    for (ta_bytes tag = ta_intl_bytes(&text); tag.length && !found;) {
        found = ta_info_find(ta_intl_info_numbering, sizeof ta_intl_info_numbering / sizeof ta_intl_info_numbering[0], tag);
        size_t cut = tag.length;
        while (cut && tag.data[cut - 1] != '-') --cut;
        tag.length = cut ? cut - 1 : 0;
    }
    return ta_info_push_names(state, ta_text(found ? found : "latn"));
}

bool ta_intl_locale_info(ta_tinyscript_executor *state, const ta_intl_info_request *request)
{
    const ta_intl_locale *locale = request->locale;
    uint32_t id = (uint32_t)request->invocation->method.bits;
    ta_bytes value;
    switch (id) {
        case TA_NATIVE_INTL_LOCALE_GETCALENDARS: {
            if (ta_intl_keyword_value(locale, "ca", &value)) return ta_ascii_value(state, value) && ta_intl_array_of(state, 1);
            ta_info_region region;
            if (!ta_info_region_of(state, locale, &region)) return false;
            return ta_info_push_names(state, ta_info_by_region(&(ta_info_table){ta_intl_info_calendars,
                sizeof ta_intl_info_calendars / sizeof ta_intl_info_calendars[0]}, &region));
        }
        case TA_NATIVE_INTL_LOCALE_GETCOLLATIONS: {
            if (ta_intl_keyword_value(locale, "co", &value)) return ta_ascii_value(state, value) && ta_intl_array_of(state, 1);
            const char *found = ta_info_find(ta_intl_info_collations, sizeof ta_intl_info_collations / sizeof ta_intl_info_collations[0], locale->language);
            return ta_info_push_names(state, ta_text(found ? found : "emoji eor"));
        }
        case TA_NATIVE_INTL_LOCALE_GETHOURCYCLES: return ta_info_hour_cycles(state, locale);
        case TA_NATIVE_INTL_LOCALE_GETNUMBERINGSYSTEMS: return ta_info_numbering(state, locale);
        case TA_NATIVE_INTL_LOCALE_GETTEXTINFO: return ta_info_text(state, locale);
        case TA_NATIVE_INTL_LOCALE_GETTIMEZONES: {
            ta_info_region region;
            if (!locale->region.length || !ta_info_region_code(locale->region, &region)) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            const char *found = ta_info_find(ta_intl_info_time_zones, sizeof ta_intl_info_time_zones / sizeof ta_intl_info_time_zones[0],
                ta_info_region_bytes(&region));
            return ta_info_push_names(state, found ? ta_text(found) : (ta_bytes){0});
        }
        case TA_NATIVE_INTL_LOCALE_GETWEEKINFO: return ta_info_week(state, locale);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_intl_collation_supported(ta_bytes language, ta_bytes collation)
{
    const char *found = ta_info_find(ta_intl_info_collations, sizeof ta_intl_info_collations / sizeof ta_intl_info_collations[0], language);
    ta_bytes names = ta_text(found ? found : "emoji eor");
    size_t start = 0;
    for (size_t i = 0; i <= names.length; ++i) {
        if (i < names.length && names.data[i] != ' ') continue;
        if (ta_equal((ta_bytes){names.data + start, i - start}, collation)) return true;
        start = i + 1;
    }
    return false;
}
