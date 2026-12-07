/* Temporal's time zones: UTC and its aliases, offsets, the Etc/GMT zones, and named IANA zones,
 * whose rules come from the host's intl.timeZone reply, the same as Intl.DateTimeFormat's. A session
 * keeps each named zone it has met in a table in the function registry, so that a time zone
 * (ta_time_zone) stays a value: its index there. The table and its entries are arrays: an entry is
 * the zone's identifier, its primary identifier (the zone a Link names), its offset before its first
 * transition, then each transition's instant and the offset from it on, all in milliseconds. A
 * session that names no zone has no table. */
#include "temporal.h"
#include "intl-builtin.h"

/* UTC's identifiers; a UTC zone's minutes are the index of the one it was named by. */
const char *const ta_utc_names[] = {"UTC", "Etc/UTC", "GMT", "Etc/GMT", "Etc/UCT", "UCT", "Etc/Universal", "Universal", "Etc/Zulu",
                                    "Zulu", "Etc/Greenwich", "Greenwich", "GMT0", "Etc/GMT0", "GMT+0", "GMT-0", "Etc/GMT+0", "Etc/GMT-0",
                                    NULL};

/* An entry's fields, then its transitions' pairs. */
enum { TA_ZONE_ID, TA_ZONE_PRIMARY, TA_ZONE_INITIAL, TA_ZONE_TRANSITIONS };

static const int64_t ta_zone_millisecond = 1000000;

static uint8_t ta_zone_lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }

static bool ta_zone_same_name(ta_bytes text, ta_bytes name)
{
    if (text.length != name.length) return false;
    for (size_t i = 0; i < text.length; ++i)
        if (ta_zone_lower(text.data[i]) != ta_zone_lower(name.data[i])) return false;
    return true;
}

/* The Intl cache (ta_intl_zone_rules fills it) keeps the table under index 0: its own fields are
 * locale tags and "tz:" names, never index keys. */
static ta_key ta_zone_table_key(void) { return ta_index_key(0); }

static const ta_record *ta_zone_cache(const ta_tinyscript_executor *state)
{
    uint32_t registry = ta_well_known_id(state, TA_WELL_KNOWN_FUNCTION_REGISTRY);
    if (!registry) return NULL;
    ta_key key = ta_index_key(-(double)TA_NATIVE_INTL_LOCALE_DATA);
    uint64_t bits;
    if (!ta_record_lookup(state, (ta_record_key){ta_record_at(state, registry), &key}, &bits) || ta_tag_kind(bits) != TA_RECORD) return NULL;
    return ta_record_at(state, (uint32_t)ta_unpack_scalar((ta_binary64){.bits = bits}));
}

static const ta_array *ta_zone_table(const ta_tinyscript_executor *state)
{
    const ta_record *cache = ta_zone_cache(state);
    ta_key key = ta_zone_table_key();
    uint64_t bits;
    if (!cache || !ta_record_lookup(state, (ta_record_key){cache, &key}, &bits) || ta_tag_kind(bits) != TA_ARRAY) return NULL;
    return ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = bits}));
}

static const ta_array *ta_zone_entry(const ta_tinyscript_executor *state, ta_time_zone zone)
{
    const ta_array *table = zone.kind == TA_ZONE_NAMED ? ta_zone_table(state) : NULL;
    if (!table || zone.minutes < 0 || (uint32_t)zone.minutes >= table->elements.size) return NULL;
    const ta_array *entry = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = table->elements.values[zone.minutes]}));
    return entry && entry->elements.size >= TA_ZONE_TRANSITIONS ? entry : NULL;
}

static double ta_zone_number(const ta_array *entry, uint32_t index)
{
    return ta_unpack_scalar((ta_binary64){.bits = entry->elements.values[index]});
}

static uint32_t ta_zone_count(const ta_array *entry) { return (entry->elements.size - TA_ZONE_TRANSITIONS) / 2; }

static ta_wide ta_zone_instant(const ta_array *entry, uint32_t transition)
{
    return ta_wide_multiply(ta_wide_of((int64_t)ta_zone_number(entry, TA_ZONE_TRANSITIONS + 2 * transition)), ta_zone_millisecond);
}

static int64_t ta_zone_offset_after(const ta_array *entry, uint32_t transitions)
{
    double offset = transitions ? ta_zone_number(entry, TA_ZONE_TRANSITIONS + 2 * transitions - 1) : ta_zone_number(entry, TA_ZONE_INITIAL);
    return (int64_t)offset * ta_zone_millisecond;
}

/* How many of the entry's transitions are at or before the instant. */
static uint32_t ta_zone_passed(const ta_array *entry, ta_wide epoch)
{
    uint32_t low = 0, high = ta_zone_count(entry);
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (ta_wide_compare(ta_zone_instant(entry, middle), epoch) <= 0) low = middle + 1;
        else high = middle;
    }
    return low;
}

int64_t ta_zone_offset_at(const ta_tinyscript_executor *state, ta_time_zone zone, ta_wide epoch)
{
    if (zone.kind == TA_ZONE_UTC) return 0;
    if (zone.kind != TA_ZONE_NAMED) return (int64_t)zone.minutes * 60000000000;
    const ta_array *entry = ta_zone_entry(state, zone);
    return entry ? ta_zone_offset_after(entry, ta_zone_passed(entry, epoch)) : 0;
}

ta_iso_date_time ta_temporal_local(const ta_tinyscript_executor *state, ta_time_zone zone, ta_wide epoch)
{
    return ta_iso_from_epoch_nanoseconds(ta_wide_add(epoch, ta_wide_of(ta_zone_offset_at(state, zone, epoch))));
}

static ta_wide ta_zone_day(void) { return ta_wide_of(86400000000000); }

void ta_zone_possible(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_zone_candidates *out)
{
    ta_wide local = ta_iso_epoch_nanoseconds(&query->local);
    out->count = 0;
    const ta_array *entry = ta_zone_entry(state, query->zone);
    if (!entry) {
        out->epochs[out->count++] = ta_wide_subtract(local, ta_wide_of(ta_zone_offset_at(state, query->zone, local)));
        return;
    }
    /* Each offset that holds within two days of the wall-clock time, tried in turn: a candidate is
     * an instant whose offset is the one it was found with. */
    ta_wide from = ta_wide_subtract(local, ta_wide_multiply(ta_zone_day(), 2)), to = ta_wide_add(local, ta_wide_multiply(ta_zone_day(), 2));
    uint32_t first = ta_zone_passed(entry, from), last = ta_zone_passed(entry, to);
    for (uint32_t passed = first; passed <= last && out->count < sizeof out->epochs / sizeof out->epochs[0]; ++passed) {
        int64_t offset = ta_zone_offset_after(entry, passed);
        ta_wide candidate = ta_wide_subtract(local, ta_wide_of(offset));
        if (ta_zone_offset_after(entry, ta_zone_passed(entry, candidate)) != offset) continue;
        bool known = false;
        for (unsigned i = 0; i < out->count; ++i) known = known || ta_wide_compare(out->epochs[i], candidate) == 0;
        if (known) continue;
        unsigned at = out->count++;
        while (at && ta_wide_compare(out->epochs[at - 1], candidate) > 0) {
            out->epochs[at] = out->epochs[at - 1];
            --at;
        }
        out->epochs[at] = candidate;
    }
}

static bool ta_zone_candidates_valid(const ta_zone_candidates *candidates)
{
    for (unsigned i = 0; i < candidates->count; ++i)
        if (!ta_epoch_valid(candidates->epochs[i])) return false;
    return true;
}

bool ta_zone_epoch_for(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_wide *epoch)
{
    ta_zone_candidates possible;
    ta_zone_possible(state, query, &possible);
    if (!ta_zone_candidates_valid(&possible)) return false;
    uint8_t disambiguation = query->disambiguation;
    if (possible.count == 1 || (possible.count && disambiguation != TA_DISAMBIGUATE_REJECT)) {
        *epoch = possible.epochs[disambiguation == TA_DISAMBIGUATE_LATER ? possible.count - 1 : 0];
        return true;
    }
    if (disambiguation == TA_DISAMBIGUATE_REJECT) return false;
    /* A skipped time: moved by the gap, forward unless earlier is asked for (DisambiguatePossibleEpochNanoseconds). */
    ta_wide local = ta_iso_epoch_nanoseconds(&query->local);
    ta_wide before = ta_wide_subtract(local, ta_zone_day()), after = ta_wide_add(local, ta_zone_day());
    if (!ta_epoch_valid(before) || !ta_epoch_valid(after)) return false;
    int64_t gap = ta_zone_offset_at(state, query->zone, after) - ta_zone_offset_at(state, query->zone, before);
    bool earlier = disambiguation == TA_DISAMBIGUATE_EARLIER;
    ta_time_sum moved = ta_iso_add_time(query->local.time, ta_wide_of(earlier ? -gap : gap));
    ta_zone_query shifted = {query->zone, {ta_iso_add_days(query->local.date, moved.days), moved.time}, disambiguation};
    if (!ta_iso_date_time_within_limits(&shifted.local)) return false;
    ta_zone_possible(state, &shifted, &possible);
    if (!possible.count || !ta_zone_candidates_valid(&possible)) return false;
    *epoch = possible.epochs[earlier ? 0 : possible.count - 1];
    return true;
}

bool ta_zone_transition(const ta_tinyscript_executor *state, const ta_zone_transition_query *query, ta_wide *found)
{
    const ta_array *entry = ta_zone_entry(state, query->zone);
    if (!entry) return false;
    uint32_t count = ta_zone_count(entry), passed = ta_zone_passed(entry, query->epoch);
    if (query->next) {
        /* The first transition after the instant that changes the offset. */
        for (uint32_t i = passed; i < count; ++i) {
            if (ta_zone_offset_after(entry, i + 1) == ta_zone_offset_after(entry, i)) continue;
            *found = ta_zone_instant(entry, i);
            return ta_epoch_valid(*found);
        }
        return false;
    }
    /* The last one before it: one at the instant itself is not before it. */
    uint32_t i = passed;
    if (i && ta_wide_compare(ta_zone_instant(entry, i - 1), query->epoch) == 0) --i;
    for (; i; --i) {
        if (ta_zone_offset_after(entry, i) == ta_zone_offset_after(entry, i - 1)) continue;
        *found = ta_zone_instant(entry, i - 1);
        return ta_epoch_valid(*found);
    }
    return false;
}

bool ta_zone_start_of_day(const ta_tinyscript_executor *state, const ta_zone_query *query, ta_wide *epoch)
{
    ta_zone_query midnight = {query->zone, {query->local.date, {0, 0, 0, 0, 0, 0}}, TA_DISAMBIGUATE_COMPATIBLE};
    ta_zone_candidates possible;
    ta_zone_possible(state, &midnight, &possible);
    if (possible.count) {
        *epoch = possible.epochs[0];
        return ta_epoch_valid(*epoch);
    }
    /* Midnight is skipped: the day starts at the transition that skips it. */
    ta_wide day_before = ta_wide_subtract(ta_iso_epoch_nanoseconds(&midnight.local), ta_zone_day());
    return ta_zone_transition(state, &(ta_zone_transition_query){query->zone, day_before, true}, epoch);
}

/* An entry's String field, ASCII, into text. */
static void ta_zone_field_text(const ta_tinyscript_executor *state, uint64_t field, ta_temporal_text *text)
{
    ta_string_view view;
    ta_binary64 value = {.bits = field};
    if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), &view)) return;
    for (size_t i = 0; i + 1 < view.units.length && text->length + 1 < sizeof text->characters; i += 2)
        text->characters[text->length++] = (char)view.units.data[i];
    text->characters[text->length] = '\0';
}

bool ta_zone_equal(const ta_tinyscript_executor *state, ta_time_zone one, ta_time_zone two)
{
    if (one.kind != two.kind) return false;
    if (one.kind == TA_ZONE_UTC) return true;
    if (one.kind != TA_ZONE_NAMED || one.minutes == two.minutes) return one.minutes == two.minutes;
    /* TimeZoneEquals: named zones are the same when their primary identifiers are. */
    const ta_array *first = ta_zone_entry(state, one), *second = ta_zone_entry(state, two);
    if (!first || !second) return false;
    ta_temporal_text left = {.length = 0}, right = {.length = 0};
    ta_zone_field_text(state, first->elements.values[TA_ZONE_PRIMARY], &left);
    ta_zone_field_text(state, second->elements.values[TA_ZONE_PRIMARY], &right);
    return ta_zone_same_name((ta_bytes){(const uint8_t *)left.characters, left.length}, (ta_bytes){(const uint8_t *)right.characters, right.length});
}

void ta_format_zone(const ta_tinyscript_executor *state, ta_temporal_text *text, ta_time_zone zone)
{
    if (zone.kind == TA_ZONE_UTC) {
        uint32_t names = 0;
        while (ta_utc_names[names]) ++names;
        ta_text_put(text, ta_utc_names[zone.minutes >= 0 && (uint32_t)zone.minutes < names ? zone.minutes : 0]);
    } else if (zone.kind == TA_ZONE_NAMED) {
        const ta_array *entry = ta_zone_entry(state, zone);
        if (entry) ta_zone_field_text(state, entry->elements.values[TA_ZONE_ID], text);
    } else if (zone.kind == TA_ZONE_ETC) {
        ta_text_put(text, zone.minutes > 0 ? "Etc/GMT-" : "Etc/GMT+");
        ta_text_digits(text, (zone.minutes > 0 ? zone.minutes : -zone.minutes) / 60, 1);
    } else ta_format_offset(text, (int64_t)zone.minutes * 60000000000, true);
}

/* The entry of the rules' zone: found by identifier in the table, else made and added to it. */
static bool ta_zone_register(ta_tinyscript_executor *state, ta_binary64 rules, ta_time_zone *zone)
{
    uint64_t id, primary, initial, transitions;
    double record = ta_unpack_scalar(rules);
    if (!ta_intl_field_get(state, &(ta_intl_field){record, ta_text("id")}, &id) ||
        !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("primary")}, &primary) ||
        !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("initialOffset")}, &initial) ||
        !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("transitions")}, &transitions)) return false;
    if (ta_tag_kind(id) != TA_STRING) return ta_temporal_range_error(state, "Unknown time zone");
    if (ta_tag_kind(primary) != TA_STRING) primary = id;
    ta_intl_text name = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = id}, &name)) return false;
    const ta_array *table = ta_zone_table(state);
    uint32_t count = table ? table->elements.size : 0;
    for (uint32_t index = 0; index < count; ++index) {
        ta_time_zone known = {TA_ZONE_NAMED, (int32_t)index};
        const ta_array *entry = ta_zone_entry(state, known);
        ta_temporal_text text = {.length = 0};
        if (entry) ta_zone_field_text(state, entry->elements.values[TA_ZONE_ID], &text);
        if (ta_equal((ta_bytes){(const uint8_t *)text.characters, text.length}, ta_intl_bytes(&name))) {
            *zone = known;
            return true;
        }
    }
    /* The new entry: identifiers, the initial offset, then the transitions' numbers, which a pair
     * that is not two numbers ends. */
    uint32_t base = ta_stack_depth(state);
    if (!ta_push_slot(state, (ta_binary64){.bits = id}) || !ta_push_slot(state, (ta_binary64){.bits = primary}) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_tag_kind(initial) == TA_NUMBER ? ta_unpack_scalar((ta_binary64){.bits = initial}) : 0)))
        return false;
    const ta_array *list = ta_tag_kind(transitions) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = transitions})) : NULL;
    uint32_t pairs = list && list->elements.dense ? list->elements.size : 0;
    for (uint32_t index = 0; index < pairs; ++index) {
        ta_binary64 pair = {.bits = list->elements.values[index]};
        const ta_array *values = ta_tag_kind(pair.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(pair)) : NULL;
        if (!values || !values->elements.dense || values->elements.size < 2 || ta_tag_kind(values->elements.values[0]) != TA_NUMBER ||
            ta_tag_kind(values->elements.values[1]) != TA_NUMBER) break;
        if (!ta_push_slot(state, (ta_binary64){.bits = values->elements.values[0]}) || !ta_push_slot(state, (ta_binary64){.bits = values->elements.values[1]}))
            return false;
    }
    /* Pushing allocates nothing, so the arrays stay where they are while their values are copied. */
    if (!ta_intl_array_of(state, ta_stack_depth(state) - base)) return false;
    ta_binary64 entry = *ta_stack_at(state, base);
    for (uint32_t index = 0; index < count; ++index)
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_zone_table(state)->elements.values[index]})) return false;
    if (!ta_push_slot(state, entry) || !ta_intl_array_of(state, count + 1)) return false;
    /* The new table, and under it the entry, which it now keeps. */
    ta_binary64 grown = ta_pop_slot(state);
    (void)ta_pop_slot(state);
    const ta_record *cache = ta_zone_cache(state);
    ta_record *writable = cache ? ta_writable_record(state, cache) : NULL;
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_key key = ta_zone_table_key();
    if (!ta_record_put(writable, &(ta_map_pair){.key = key, .value = grown.bits}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *zone = (ta_time_zone){TA_ZONE_NAMED, (int32_t)count};
    return true;
}

bool ta_temporal_named_zone(ta_tinyscript_executor *state, ta_bytes name, ta_time_zone *zone)
{
    for (int32_t i = 0; ta_utc_names[i]; ++i)
        if (ta_zone_same_name(name, ta_text(ta_utc_names[i]))) {
            *zone = (ta_time_zone){TA_ZONE_UTC, i};
            return true;
        }
    ta_binary64 rules;
    if (!ta_intl_zone_rules(state, name, &rules)) return false;
    if (ta_tag_kind(rules.bits) != TA_RECORD) return ta_temporal_range_error(state, "Unknown time zone");
    return ta_zone_register(state, rules, zone);
}

bool ta_zoned_add(const ta_tinyscript_executor *state, const ta_zoned_addition *addition, ta_wide *epoch)
{
    const ta_internal_duration *duration = addition->duration;
    const ta_date_duration *date = &duration->date;
    if (date->years != 0 || date->months != 0 || date->weeks != 0 || date->days != 0) {
        ta_iso_date_time local = ta_temporal_local(state, addition->zone, *epoch);
        ta_calendar calendar = ta_calendar_rules(state, addition->calendar);
        if (!ta_calendar_add(&calendar, &(ta_calendar_addition){date, addition->overflow}, &local.date) || !ta_iso_date_time_within_limits(&local) ||
            !ta_zone_epoch_for(state, &(ta_zone_query){addition->zone, local, TA_DISAMBIGUATE_COMPATIBLE}, epoch)) return false;
    }
    *epoch = ta_wide_add(*epoch, duration->time);
    return ta_epoch_valid(*epoch);
}

/* DifferenceZonedDateTime in a date unit: the calendar days between the wall-clock dates, corrected
 * when the time left would run against the duration's sign, and the exact time left. */
static bool ta_zoned_until(const ta_tinyscript_executor *state, const ta_zoned_difference *request, ta_internal_duration *out)
{
    *out = (ta_internal_duration){{0, 0, 0, 0}, ta_wide_of(0)};
    int sign = ta_wide_compare(request->two, request->one);
    if (!sign) return true;
    ta_iso_date_time start = ta_temporal_local(state, request->zone, request->one), end = ta_temporal_local(state, request->zone, request->two);
    if (!ta_iso_compare_date(start.date, end.date)) {
        out->time = ta_wide_subtract(request->two, request->one);
        return true;
    }
    int correction = 0, maximum = sign > 0 ? 2 : 1;
    ta_wide time = ta_wide_of(ta_iso_time_nanoseconds(end.time) - ta_iso_time_nanoseconds(start.time));
    if (ta_wide_sign(time) == -sign) ++correction;
    ta_iso_date_time intermediate;
    for (bool found = false; !found; ++correction) {
        if (correction > maximum) return false;
        intermediate = (ta_iso_date_time){ta_iso_add_days(end.date, -(int64_t)correction * sign), start.time};
        ta_wide epoch;
        if (!ta_iso_date_time_within_limits(&intermediate) ||
            !ta_zone_epoch_for(state, &(ta_zone_query){request->zone, intermediate, TA_DISAMBIGUATE_COMPATIBLE}, &epoch)) return false;
        time = ta_wide_subtract(request->two, epoch);
        found = ta_wide_sign(time) != -sign;
    }
    ta_calendar calendar = ta_calendar_rules(state, request->calendar);
    out->date = ta_calendar_until(&calendar, &(ta_calendar_span){start.date, intermediate.date, request->largest});
    out->time = time;
    return true;
}

bool ta_zoned_difference_rounded(const ta_tinyscript_executor *state, const ta_zoned_difference *request, ta_internal_duration *out)
{
    ta_temporal_unit unit = request->total ? request->rounding.unit : request->largest;
    if (!ta_unit_date(unit)) {
        /* DifferenceInstant. */
        *out = (ta_internal_duration){{0, 0, 0, 0}, ta_wide_subtract(request->two, request->one)};
        if (request->total) {
            *request->total = ta_wide_ratio(out->time, ta_wide_of(ta_unit_nanoseconds(unit)));
            return true;
        }
        return ta_round_time_duration(&out->time, &request->rounding);
    }
    ta_zoned_difference until = *request;
    until.largest = unit;
    if (!ta_zoned_until(state, &until, out)) return false;
    ta_iso_date_time origin = ta_temporal_local(state, request->zone, request->one);
    if (!ta_iso_date_time_within_limits(&origin)) return false;
    ta_relative_rounding relative = {origin, request->two, unit, request->rounding, true, state, request->zone, request->one, request->calendar};
    if (request->total) return ta_total_relative(out, &relative, request->total);
    if (request->rounding.unit == TA_UNIT_NANOSECOND && request->rounding.increment == 1) return true;
    return ta_round_relative(out, &relative, NULL);
}
