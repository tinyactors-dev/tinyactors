/* Intl.DateTimeFormat (ECMA-402 11) over the Gregorian calendar: the options resolved to a pattern
 * of CLDR's date field symbols (UTS 35, part 4), from the locale data's styles or, for components,
 * from the skeleton of its available formats that matches them best (as ICU's pattern generator
 * picks one); the time zone UTC, an offset, or a named zone whose rules the host gives
 * (intl.timeZone); format, formatToParts, formatRange with CLDR's interval formats, and
 * resolvedOptions. Locale data is the "date" section of what intl.localeData gives, the built-in
 * "en" for a key a host leaves out. */
#include "intl-builtin.h"
#include "intl-calendar.h"

/* A DateTimeFormat's slots after the kind and the locale: its data; the pattern (a String of
 * UTF-16 units); the skeleton it was made from (an ASCII String, which formatRange matches
 * again); the time zone's name (a String) and its rules (a Number of minutes for a fixed offset,
 * or the host's map); the hour cycle (an index of ta_dtf_hour_cycles, or TA_DTF_UNSET when the
 * pattern has no hour); the date and time styles (indexes of ta_dtf_styles, or TA_DTF_UNSET); and
 * the numbering system's name (a String); the components the options set, as an ASCII skeleton
 * after the locale's hour letter, from which a Temporal object's format is made when it is
 * formatted; the calendar (an ASCII String, a calendar's canonical identifier); the data the zones'
 * names are read from (the locale's, or the host's "en" when a format may show a named zone's name
 * and the locale's data is the built-in "en"; null when there is none); and the bound format
 * function, made at its first read. */
enum {
    TA_DTF_DATA = TA_INTL_SLOT_LOCALE + 1, TA_DTF_PATTERN, TA_DTF_REQUEST, TA_DTF_ZONE_NAME, TA_DTF_ZONE, TA_DTF_HOUR_CYCLE,
    TA_DTF_DATE_STYLE, TA_DTF_TIME_STYLE, TA_DTF_NUMBERING, TA_DTF_EXPLICIT, TA_DTF_CALENDAR, TA_DTF_NAMES, TA_DTF_BOUND_FORMAT, TA_DTF_SLOTS
};
enum { TA_DTF_UNSET = 15 };

/* A DateTimeFormat's locale data and its calendar (ta_calendar_id), whose keys it reads first, and
 * the data its zones' names are read from (TA_DTF_NAMES). */
typedef struct { ta_binary64 data; uint8_t calendar; ta_binary64 names; } ta_dtf_data;
static const double ta_dtf_day_ms = 86400000;

static const char *const ta_dtf_matchers[] = {"lookup", "best fit", NULL};
static const char *const ta_dtf_format_matchers[] = {"basic", "best fit", NULL};
static const char *const ta_dtf_hour_cycles[] = {"h11", "h12", "h23", "h24", NULL};
static const char ta_dtf_hour_letters[] = "KhHk";
static const char *const ta_dtf_styles[] = {"full", "long", "medium", "short", NULL};

/* The components (Table 16), in the order they are read, each value's skeleton field: its
 * letter and count. timeZoneName's letters differ by value. */
static const char *const ta_dtf_texts[] = {"narrow", "short", "long", NULL};
static const char *const ta_dtf_numbers[] = {"2-digit", "numeric", NULL};
static const char *const ta_dtf_months[] = {"2-digit", "numeric", "narrow", "short", "long", NULL};
static const char *const ta_dtf_zone_names[] = {"short", "long", "shortOffset", "longOffset", "shortGeneric", "longGeneric", NULL};
typedef struct { const char *name; const char *const *values; char letters[7]; uint8_t counts[6]; } ta_dtf_component;
enum {
    TA_DTF_WEEKDAY, TA_DTF_ERA, TA_DTF_YEAR, TA_DTF_MONTH, TA_DTF_DAY, TA_DTF_DAY_PERIOD, TA_DTF_HOUR, TA_DTF_MINUTE,
    TA_DTF_SECOND, TA_DTF_FRACTION, TA_DTF_ZONE_NAME_OPTION, TA_DTF_COMPONENTS
};
static const ta_dtf_component ta_dtf_components[] = {
    {"weekday", ta_dtf_texts, "EEE", {5, 3, 4}}, {"era", ta_dtf_texts, "GGG", {5, 1, 4}}, {"year", ta_dtf_numbers, "yy", {2, 1}},
    {"month", ta_dtf_months, "MMMMM", {2, 1, 5, 3, 4}}, {"day", ta_dtf_numbers, "dd", {2, 1}},
    {"dayPeriod", ta_dtf_texts, "BBB", {5, 1, 4}}, {"hour", ta_dtf_numbers, "jj", {2, 1}}, {"minute", ta_dtf_numbers, "mm", {2, 1}},
    {"second", ta_dtf_numbers, "ss", {2, 1}}, {"fractionalSecondDigits", NULL, "", {0}},
    {"timeZoneName", ta_dtf_zone_names, "zzOOvv", {1, 4, 1, 4, 1, 4}},
};

/* ---- Patterns and skeletons ---- */

/* What a field symbol is about. The order is the interval formats' order of greatness. */
typedef enum {
    TA_DTF_C_NONE, TA_DTF_C_ERA, TA_DTF_C_YEAR, TA_DTF_C_MONTH, TA_DTF_C_DAY, TA_DTF_C_WEEKDAY, TA_DTF_C_AMPM, TA_DTF_C_PERIOD,
    TA_DTF_C_HOUR12, TA_DTF_C_HOUR24, TA_DTF_C_MINUTE, TA_DTF_C_SECOND, TA_DTF_C_FRACTION, TA_DTF_C_ZONE
} ta_dtf_class;

static ta_dtf_class ta_dtf_class_of(uint32_t letter)
{
    switch (letter) {
        case 'G': return TA_DTF_C_ERA;
        case 'y': case 'Y': case 'u': case 'U': case 'r': return TA_DTF_C_YEAR;
        case 'M': case 'L': return TA_DTF_C_MONTH;
        case 'd': return TA_DTF_C_DAY;
        case 'E': case 'c': case 'e': return TA_DTF_C_WEEKDAY;
        case 'a': case 'b': return TA_DTF_C_AMPM;
        case 'B': return TA_DTF_C_PERIOD;
        case 'h': case 'K': return TA_DTF_C_HOUR12;
        case 'H': case 'k': case 'j': return TA_DTF_C_HOUR24;
        case 'm': return TA_DTF_C_MINUTE;
        case 's': return TA_DTF_C_SECOND;
        case 'S': return TA_DTF_C_FRACTION;
        case 'z': case 'Z': case 'O': case 'v': case 'V': case 'X': case 'x': return TA_DTF_C_ZONE;
        default: return TA_DTF_C_NONE;
    }
}

static bool ta_dtf_letter(uint32_t unit) { return (unit >= 'A' && unit <= 'Z') || (unit >= 'a' && unit <= 'z'); }
static uint32_t ta_dtf_unit(ta_bytes units, size_t index) { return units.data[2 * index] | (uint32_t)units.data[2 * index + 1] << 8; }

/* A skeleton or a pattern's fields: each a letter and how many times it repeats. */
enum { TA_DTF_MAX_FIELDS = 24 };
typedef struct { uint8_t letter, count; } ta_dtf_field;
typedef struct { ta_dtf_field fields[TA_DTF_MAX_FIELDS]; uint32_t count; } ta_dtf_skeleton;

static void ta_dtf_add_field(ta_dtf_skeleton *skeleton, ta_dtf_field field)
{
    if (skeleton->count < TA_DTF_MAX_FIELDS) skeleton->fields[skeleton->count++] = field;
}

static void ta_dtf_parse_skeleton(ta_bytes ascii, ta_dtf_skeleton *out)
{
    out->count = 0;
    for (size_t i = 0; i < ascii.length;) {
        size_t start = i;
        while (i < ascii.length && ascii.data[i] == ascii.data[start]) ++i;
        ta_dtf_add_field(out, (ta_dtf_field){ascii.data[start], (uint8_t)(i - start < 255 ? i - start : 255)});
    }
}

static void ta_dtf_write_skeleton(const ta_dtf_skeleton *skeleton, ta_intl_text *out)
{
    for (uint32_t i = 0; i < skeleton->count; ++i)
        for (uint32_t n = 0; n < skeleton->fields[i].count; ++n) ta_intl_put(out, skeleton->fields[i].letter);
}

/* The classes a skeleton's fields match by: all but the day period's a, fractions and zones,
 * which are added to the pattern a match gives. */
static uint32_t ta_dtf_mask(const ta_dtf_skeleton *skeleton)
{
    uint32_t mask = 0;
    for (uint32_t i = 0; i < skeleton->count; ++i) {
        ta_dtf_class class = ta_dtf_class_of(skeleton->fields[i].letter);
        if (class != TA_DTF_C_AMPM && class != TA_DTF_C_FRACTION && class != TA_DTF_C_ZONE) mask |= 1u << class;
    }
    return mask;
}

static const uint32_t ta_dtf_date_mask = 1u << TA_DTF_C_ERA | 1u << TA_DTF_C_YEAR | 1u << TA_DTF_C_MONTH | 1u << TA_DTF_C_DAY | 1u << TA_DTF_C_WEEKDAY;

static bool ta_dtf_textual(ta_dtf_field field)
{
    switch (ta_dtf_class_of(field.letter)) {
        case TA_DTF_C_ERA: case TA_DTF_C_AMPM: case TA_DTF_C_PERIOD: return true;
        case TA_DTF_C_WEEKDAY: return field.letter == 'E' || field.count >= 3;
        case TA_DTF_C_MONTH: return field.count >= 3;
        case TA_DTF_C_YEAR: return field.letter == 'U'; /* the cyclic year's name */
        default: return false;
    }
}

static const ta_dtf_field *ta_dtf_find(const ta_dtf_skeleton *skeleton, ta_dtf_class class)
{
    for (uint32_t i = 0; i < skeleton->count; ++i)
        if (ta_dtf_class_of(skeleton->fields[i].letter) == class) return &skeleton->fields[i];
    return NULL;
}

/* How far a candidate is from the request, over the candidate's classes: a text field for a
 * number (or the reverse) far, a difference of width near. */
static uint32_t ta_dtf_distance(const ta_dtf_skeleton *request, const ta_dtf_skeleton *candidate)
{
    uint32_t distance = 0;
    for (uint32_t i = 0; i < candidate->count; ++i) {
        ta_dtf_field field = candidate->fields[i];
        ta_dtf_class class = ta_dtf_class_of(field.letter);
        if (class == TA_DTF_C_AMPM) continue;
        const ta_dtf_field *wanted = ta_dtf_find(request, class);
        if (!wanted) return UINT32_MAX;
        /* A text field's widths 1 to 3 are all its abbreviated form. */
        uint32_t want = wanted->count, have = field.count;
        if (ta_dtf_textual(field)) {
            if (want < 3) want = 3;
            if (have < 3) have = 3;
        }
        distance += ta_dtf_textual(*wanted) != ta_dtf_textual(field) ? 256u : want > have ? want - have : have - want;
    }
    return distance;
}

static uint32_t ta_dtf_popcount(uint32_t bits)
{
    uint32_t count = 0;
    for (; bits; bits &= bits - 1) ++count;
    return count;
}

/* UTF-16 units as ASCII in the heap arena (a unit past ASCII becomes '?'). */
static bool ta_dtf_ascii(ta_tinyscript_executor *state, ta_bytes units, ta_bytes *ascii)
{
    uint8_t *text = ta_allocate(ta_heap_arena(state), units.length / 2 + 1, 1);
    if (!text) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < units.length / 2; ++i) text[i] = units.data[2 * i + 1] ? '?' : units.data[2 * i];
    *ascii = (ta_bytes){text, units.length / 2};
    return true;
}

/* The name of a calendar's keys in the data (date.cal.<name>.<key>): the islamic calendars share
 * one; NULL for the Gregorian ones, whose keys are the section's own. */
static const char *ta_dtf_calendar_data_name(uint8_t calendar)
{
    switch (calendar) {
        case TA_CALENDAR_ID_GREGORY: case TA_CALENDAR_ID_ISO8601: return NULL;
        case TA_CALENDAR_ID_ISLAMIC_CIVIL: case TA_CALENDAR_ID_ISLAMIC_TBLA: case TA_CALENDAR_ID_ISLAMIC_UMALQURA: return "islamic";
        default: return ta_calendar_name((ta_calendar_id)calendar);
    }
}

/* A value of the locale's "date" section, by its key, as UTF-16 units (empty when it has none):
 * the calendar's own key, then its parents' (date.cal.<name>.parent), then the Gregorian one. */
typedef struct { ta_dtf_data data; ta_bytes key; } ta_dtf_lookup;
enum { TA_DTF_CALENDAR_DEPTH = 4 };

static bool ta_dtf_text(ta_tinyscript_executor *state, const ta_dtf_lookup *lookup, ta_bytes *units)
{
    const char *calendar = ta_dtf_calendar_data_name(lookup->data.calendar);
    ta_bytes name = calendar ? ta_text(calendar) : (ta_bytes){0};
    for (unsigned depth = 0; name.length && depth < TA_DTF_CALENDAR_DEPTH; ++depth) {
        ta_intl_text key = ta_intl_new_text(state), parent = ta_intl_new_text(state);
        ta_intl_append(&key, ta_text("cal."));
        ta_intl_append(&key, name);
        ta_intl_put(&key, '.');
        ta_intl_append(&parent, ta_intl_bytes(&key));
        ta_intl_append(&key, lookup->key);
        ta_intl_append(&parent, ta_text("parent"));
        if (key.failed || parent.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        /* A host's date section is read whole: a key it leaves out is its parent's, never "en"'s. */
        if (!ta_intl_data_text(state, &(ta_intl_data_key){lookup->data.data, ta_text("date"), ta_intl_bytes(&key), true}, units)) return false;
        if (units->length) return true;
        ta_bytes next;
        if (!ta_intl_data_text(state, &(ta_intl_data_key){lookup->data.data, ta_text("date"), ta_intl_bytes(&parent), true}, &next) ||
            !ta_dtf_ascii(state, next, &name)) return false;
    }
    return ta_intl_data_text(state, &(ta_intl_data_key){lookup->data.data, ta_text("date"), lookup->key, false}, units);
}

/* A key of two or three parts joined by dots ("skeleton.yMd", "interval.yMd.d"). */
typedef struct { ta_dtf_data data; const char *first; ta_bytes second; const char *third; } ta_dtf_key;

static bool ta_dtf_keyed(ta_tinyscript_executor *state, const ta_dtf_key *key, ta_bytes *units)
{
    ta_intl_text text = ta_intl_new_text(state);
    ta_intl_append(&text, ta_text(key->first));
    ta_intl_put(&text, '.');
    ta_intl_append(&text, key->second);
    if (key->third) {
        ta_intl_put(&text, '.');
        ta_intl_append(&text, ta_text(key->third));
    }
    if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_dtf_text(state, &(ta_dtf_lookup){key->data, ta_intl_bytes(&text)}, units);
}

/* The skeleton of the locale's available formats nearest the request among those over exactly
 * its classes, or with subset, the one over the most of them and no others; empty when none. */
/* Its distance goes to *distance when that is not NULL. */
typedef struct { ta_dtf_data data; const ta_dtf_skeleton *request; uint32_t mask; bool subset; uint32_t *distance; } ta_dtf_query;

static bool ta_dtf_best(ta_tinyscript_executor *state, const ta_dtf_query *query, ta_bytes *best)
{
    ta_bytes list;
    if (!ta_dtf_text(state, &(ta_dtf_lookup){query->data, ta_text("skeletons")}, &list) || !ta_dtf_ascii(state, list, &list)) return false;
    *best = (ta_bytes){0};
    if (query->distance) *query->distance = UINT32_MAX;
    uint32_t best_distance = UINT32_MAX, best_count = 0;
    for (size_t i = 0; i < list.length;) {
        size_t start = i;
        while (i < list.length && list.data[i] != ' ') ++i;
        ta_bytes name = {list.data + start, i - start};
        ++i;
        ta_dtf_skeleton candidate;
        ta_dtf_parse_skeleton(name, &candidate);
        uint32_t mask = ta_dtf_mask(&candidate);
        if (!name.length || (query->subset ? (mask & ~query->mask) != 0 || !mask : mask != query->mask)) continue;
        uint32_t distance = ta_dtf_distance(query->request, &candidate), count = ta_dtf_popcount(mask);
        if (distance == UINT32_MAX) continue;
        if (count > best_count || (count == best_count && distance < best_distance)) {
            *best = name;
            best_distance = distance;
            best_count = count;
            if (query->distance) *query->distance = distance;
        }
    }
    return true;
}

/* A pattern's tokens: a field (its letter and count) or a literal (its raw units, quotes kept). */
typedef struct { uint32_t start, end; uint8_t letter, count; } ta_dtf_token;
typedef struct { ta_dtf_token *tokens; uint32_t count; } ta_dtf_tokens;

static bool ta_dtf_tokenize(ta_tinyscript_executor *state, ta_bytes pattern, ta_dtf_tokens *out)
{
    size_t length = pattern.length / 2;
    out->tokens = ta_allocate(ta_heap_arena(state), (length + 1) * sizeof *out->tokens, _Alignof(ta_dtf_token));
    out->count = 0;
    if (!out->tokens) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (size_t i = 0; i < length;) {
        size_t start = i;
        uint32_t unit = ta_dtf_unit(pattern, i);
        if (ta_dtf_letter(unit)) {
            while (i < length && ta_dtf_unit(pattern, i) == unit) ++i;
            out->tokens[out->count++] = (ta_dtf_token){(uint32_t)start, (uint32_t)i, (uint8_t)unit, (uint8_t)(i - start < 255 ? i - start : 255)};
            continue;
        }
        bool quoted = false;
        while (i < length) {
            uint32_t next = ta_dtf_unit(pattern, i);
            if (next == '\'') quoted = !quoted;
            else if (!quoted && ta_dtf_letter(next)) break;
            ++i;
        }
        if (out->count && !out->tokens[out->count - 1].letter) out->tokens[out->count - 1].end = (uint32_t)i;
        else out->tokens[out->count++] = (ta_dtf_token){(uint32_t)start, (uint32_t)i, 0, 0};
    }
    return true;
}

static void ta_dtf_put_field(ta_intl_text *out, ta_dtf_field field)
{
    for (uint32_t n = 0; n < field.count; ++n) ta_intl_put_unit(out, field.letter);
}

/* A matched pattern made to show the request, as ICU's pattern generator adjusts it: an hour's
 * letter the request's hour cycle; for a skeleton that is not an exact match, the fields at the
 * request's widths (minutes and seconds as the pattern has them, the hour too for a style); the
 * request's fraction after the seconds. */
typedef struct { ta_bytes pattern; const ta_dtf_skeleton *request; ta_bytes decimal; bool exact, styled; } ta_dtf_adjust;

static bool ta_dtf_adjust_pattern(ta_tinyscript_executor *state, const ta_dtf_adjust *adjust, ta_intl_text *out)
{
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, adjust->pattern, &tokens)) return false;
    const ta_dtf_field *fraction = ta_dtf_find(adjust->request, TA_DTF_C_FRACTION);
    bool fraction_placed = false;
    for (uint32_t i = 0; i < tokens.count; ++i) {
        const ta_dtf_token *token = &tokens.tokens[i];
        if (!token->letter) {
            ta_intl_append(out, (ta_bytes){adjust->pattern.data + 2 * token->start, 2 * (token->end - token->start)});
            continue;
        }
        ta_dtf_field field = {token->letter, token->count};
        ta_dtf_class class = ta_dtf_class_of(field.letter);
        const ta_dtf_field *wanted = class == TA_DTF_C_HOUR12 || class == TA_DTF_C_HOUR24 ?
            (ta_dtf_find(adjust->request, TA_DTF_C_HOUR12) ? ta_dtf_find(adjust->request, TA_DTF_C_HOUR12) : ta_dtf_find(adjust->request, TA_DTF_C_HOUR24)) :
            ta_dtf_find(adjust->request, class);
        if (wanted && (class == TA_DTF_C_HOUR12 || class == TA_DTF_C_HOUR24)) {
            field.letter = wanted->letter;
            if (adjust->styled || ta_dtf_find(adjust->request, TA_DTF_C_ZONE)) {
                if (wanted->count > field.count) field.count = wanted->count;
            } else if (!adjust->exact) field.count = wanted->count;
        } else if (wanted && !adjust->exact && ta_dtf_textual(*wanted) == ta_dtf_textual(field)) switch (class) {
            case TA_DTF_C_MINUTE: case TA_DTF_C_SECOND: case TA_DTF_C_AMPM: break;
            case TA_DTF_C_YEAR: if (wanted->count == 2) field.count = 2; break;
            default: field.count = wanted->count; break;
        }
        ta_dtf_put_field(out, field);
        if (class == TA_DTF_C_SECOND && fraction) {
            ta_intl_append(out, adjust->decimal);
            ta_dtf_put_field(out, *fraction);
            fraction_placed = true;
        }
    }
    /* With no seconds in the pattern the fraction goes after them, where the subset fallback adds them. */
    if (fraction && !fraction_placed && !ta_dtf_find(adjust->request, TA_DTF_C_SECOND)) {
        ta_intl_put_unit(out, ' ');
        ta_dtf_put_field(out, *fraction);
    }
    if (out->failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* A glue pattern ("{1}, {0}") with {1} the date's pattern and {0} the time's. */
typedef struct { ta_bytes glue, date, time; } ta_dtf_glue;

static void ta_dtf_glue_patterns(const ta_dtf_glue *glue, ta_intl_text *out)
{
    size_t length = glue->glue.length / 2;
    for (size_t i = 0; i < length; ++i) {
        uint32_t unit = ta_dtf_unit(glue->glue, i);
        if (unit == '{' && i + 2 < length && ta_dtf_unit(glue->glue, i + 2) == '}') {
            uint32_t which = ta_dtf_unit(glue->glue, i + 1);
            if (which == '0' || which == '1') {
                ta_intl_append(out, which == '0' ? glue->time : glue->date);
                i += 2;
                continue;
            }
        }
        ta_intl_put_unit(out, unit);
    }
}

/* How a request was matched: one skeleton, or a date and a time skeleton joined by a glue
 * pattern (empty skeletons for a part the subset fallback built). */
typedef struct { ta_bytes skeleton, date, time; bool split; uint32_t glue_style; } ta_dtf_plan;

/* The skeleton requested with only the classes in mask (and the a, fraction and zone with the
 * time's). */
static void ta_dtf_part_of(const ta_dtf_skeleton *request, uint32_t mask, ta_dtf_skeleton *out)
{
    out->count = 0;
    for (uint32_t i = 0; i < request->count; ++i) {
        ta_dtf_class class = ta_dtf_class_of(request->fields[i].letter);
        bool time_extra = class == TA_DTF_C_AMPM || class == TA_DTF_C_FRACTION;
        if ((mask & (1u << class)) || (time_extra && !(mask & ta_dtf_date_mask))) ta_dtf_add_field(out, request->fields[i]);
    }
}

/* styled: the request is a style's skeleton, whose hours keep the pattern's width. */
typedef struct { ta_dtf_data data; const ta_dtf_skeleton *request; ta_bytes decimal; ta_intl_text *out; bool styled; } ta_dtf_build;

/* One part's pattern: its exact match, else the nearest subset with each missing field after it. */
static bool ta_dtf_part_pattern(ta_tinyscript_executor *state, const ta_dtf_build *build, ta_bytes *skeleton)
{
    const ta_dtf_skeleton *request = build->request;
    ta_intl_text *out = build->out;
    uint32_t mask = ta_dtf_mask(request);
    uint32_t distance;
    if (!ta_dtf_best(state, &(ta_dtf_query){build->data, request, mask, false, &distance}, skeleton)) return false;
    bool exact = skeleton->length != 0;
    if (!exact && !ta_dtf_best(state, &(ta_dtf_query){build->data, request, mask, true, &distance}, skeleton)) return false;
    ta_bytes pattern = {0};
    if (skeleton->length && !ta_dtf_keyed(state, &(ta_dtf_key){build->data, "skeleton", *skeleton, NULL}, &pattern)) return false;
    if (!ta_dtf_adjust_pattern(state, &(ta_dtf_adjust){pattern, request, build->decimal, exact && distance == 0, build->styled}, out)) return false;
    if (!exact) {
        ta_dtf_skeleton matched;
        ta_dtf_parse_skeleton(*skeleton, &matched);
        for (uint32_t i = 0; i < request->count; ++i) {
            ta_dtf_field field = request->fields[i];
            ta_dtf_class class = ta_dtf_class_of(field.letter);
            if (!(mask & (1u << class)) || ta_dtf_find(&matched, class)) continue;
            if (field.letter == 'j') field.letter = 'H';
            if (out->length) ta_intl_put_unit(out, ' ');
            ta_dtf_put_field(out, field);
            const ta_dtf_field *fraction = ta_dtf_find(request, TA_DTF_C_FRACTION);
            if (class == TA_DTF_C_SECOND && fraction) {
                ta_intl_append(out, build->decimal);
                ta_dtf_put_field(out, *fraction);
            }
            if (class == TA_DTF_C_HOUR12) {
                ta_intl_put_unit(out, ' ');
                ta_intl_put_unit(out, 'a');
            }
        }
        *skeleton = (ta_bytes){0};
    }
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The style whose glue joins a date and a time (as ICU picks it from the month and weekday). */
static uint32_t ta_dtf_glue_style(const ta_dtf_skeleton *request)
{
    const ta_dtf_field *month = ta_dtf_find(request, TA_DTF_C_MONTH);
    if (month && month->count >= 4) return ta_dtf_find(request, TA_DTF_C_WEEKDAY) ? 0 : 1;
    return month && month->count == 3 ? 2 : 3;
}

/* A request's pattern from the available formats (with a requested zone after it), and the plan
 * formatRange matches by. */
static bool ta_dtf_skeleton_pattern(ta_tinyscript_executor *state, const ta_dtf_build *build, ta_dtf_plan *plan)
{
    const ta_dtf_skeleton *request = build->request;
    ta_intl_text *out = build->out;
    uint32_t mask = ta_dtf_mask(request);
    *plan = (ta_dtf_plan){0};
    ta_bytes skeleton;
    if (!ta_dtf_best(state, &(ta_dtf_query){build->data, request, mask, false, NULL}, &skeleton)) return false;
    if (skeleton.length || !(mask & ta_dtf_date_mask) || !(mask & ~ta_dtf_date_mask)) {
        if (!ta_dtf_part_pattern(state, build, &plan->skeleton)) return false;
    } else {
        ta_dtf_skeleton date, time;
        ta_dtf_part_of(request, mask & ta_dtf_date_mask, &date);
        ta_dtf_part_of(request, mask & ~ta_dtf_date_mask, &time);
        ta_intl_text date_pattern = ta_intl_new_text(state), time_pattern = ta_intl_new_text(state);
        if (!ta_dtf_part_pattern(state, &(ta_dtf_build){build->data, &date, build->decimal, &date_pattern, build->styled}, &plan->date) ||
            !ta_dtf_part_pattern(state, &(ta_dtf_build){build->data, &time, build->decimal, &time_pattern, build->styled}, &plan->time)) return false;
        plan->split = true;
        plan->glue_style = ta_dtf_glue_style(request);
        ta_bytes glue;
        if (!ta_dtf_keyed(state, &(ta_dtf_key){build->data, "dateTimeFormat", ta_text(ta_dtf_styles[plan->glue_style]), NULL}, &glue)) return false;
        ta_dtf_glue_patterns(&(ta_dtf_glue){glue, ta_intl_bytes(&date_pattern), ta_intl_bytes(&time_pattern)}, out);
    }
    /* A zone goes with the time, after it; with only a date, the date and the zone are joined as
     * a date and a time are. */
    const ta_dtf_field *zone = ta_dtf_find(request, TA_DTF_C_ZONE);
    if (zone && mask && !(mask & ~ta_dtf_date_mask)) {
        ta_intl_text date_pattern = *out, zone_pattern = ta_intl_new_text(state);
        *out = ta_intl_new_text(state);
        ta_dtf_put_field(&zone_pattern, *zone);
        ta_bytes glue;
        if (!ta_dtf_keyed(state, &(ta_dtf_key){build->data, "dateTimeFormat", ta_text(ta_dtf_styles[ta_dtf_glue_style(request)]), NULL}, &glue)) return false;
        ta_dtf_glue_patterns(&(ta_dtf_glue){glue, ta_intl_bytes(&date_pattern), ta_intl_bytes(&zone_pattern)}, out);
    } else if (zone) {
        if (out->length) ta_intl_put_unit(out, ' ');
        ta_dtf_put_field(out, *zone);
    }
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* ---- Time zones ---- */

/* The offset in milliseconds a zone's local time is ahead of UTC at a time value: a Number zone
 * is fixed (in minutes), a map the host's rules ({"initialOffset", "transitions": [[instant,
 * offset], ...]}, milliseconds, instants ascending). */
typedef struct { ta_binary64 zone; double time; } ta_dtf_instant;

static bool ta_dtf_offset(ta_tinyscript_executor *state, const ta_dtf_instant *instant, double *offset)
{
    ta_binary64 zone = instant->zone;
    if (ta_tag_kind(zone.bits) == TA_NUMBER) {
        *offset = zone.number * 60000;
        return true;
    }
    *offset = 0;
    if (ta_tag_kind(zone.bits) != TA_RECORD) return true;
    double record = ta_unpack_scalar(zone);
    uint64_t initial, transitions;
    if (!ta_intl_field_get(state, &(ta_intl_field){record, ta_text("initialOffset")}, &initial) ||
        !ta_intl_field_get(state, &(ta_intl_field){record, ta_text("transitions")}, &transitions)) return false;
    if (ta_tag_kind(initial) == TA_NUMBER) *offset = ((ta_binary64){.bits = initial}).number;
    if (ta_tag_kind(transitions) != TA_ARRAY) return true;
    const ta_array *list = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = transitions}));
    if (!list || !list->elements.dense) return true;
    uint32_t low = 0, high = list->elements.size;
    while (low < high) { /* The first transition after the time. */
        uint32_t middle = low + (high - low) / 2;
        ta_binary64 pair = {.bits = list->elements.values[middle]};
        const ta_array *entry = ta_tag_kind(pair.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(pair)) : NULL;
        if (!entry || !entry->elements.dense || entry->elements.size < 2) return true;
        ta_binary64 at = {.bits = entry->elements.values[0]};
        if (ta_tag_kind(at.bits) == TA_NUMBER && at.number <= instant->time) low = middle + 1;
        else high = middle;
    }
    if (low) {
        ta_binary64 pair = {.bits = list->elements.values[low - 1]};
        ta_binary64 value = {.bits = ta_array_at(state, ta_unpack_scalar(pair))->elements.values[1]};
        if (ta_tag_kind(value.bits) == TA_NUMBER) *offset = value.number;
    }
    return true;
}

/* The names that are UTC, as IANA spells them: a DateTimeFormat keeps the one it was given, case
 * normalized (GetAvailableNamedTimeZoneIdentifier), and formats each as UTC. */

/* Whether ASCII text is a name, ignoring case. */
static bool ta_dtf_same_name(ta_bytes text, const char *name)
{
    ta_bytes expected = ta_text(name);
    if (text.length != expected.length) return false;
    for (size_t i = 0; i < text.length; ++i)
        if (ta_intl_lower(text.data[i]) != ta_intl_lower(expected.data[i])) return false;
    return true;
}

static bool ta_dtf_digit(uint8_t c) { return c >= '0' && c <= '9'; }

/* An offset time zone ("+01", "+0130", "-01:30"), as minutes; false when the text is not one. */
static bool ta_dtf_offset_zone(ta_bytes text, int32_t *minutes)
{
    if (text.length < 3 || (text.data[0] != '+' && text.data[0] != '-') || !ta_dtf_digit(text.data[1]) || !ta_dtf_digit(text.data[2])) return false;
    int32_t hours = (text.data[1] - '0') * 10 + (text.data[2] - '0'), rest = 0;
    size_t at = 3;
    if (at < text.length && text.data[at] == ':') ++at;
    if (at < text.length) {
        if (at + 2 != text.length || !ta_dtf_digit(text.data[at]) || !ta_dtf_digit(text.data[at + 1]) || (at == 3 && text.length != 5)) return false;
        rest = (text.data[at] - '0') * 10 + (text.data[at + 1] - '0');
    } else if (at != 3) return false;
    if (hours > 23 || rest > 59) return false;
    *minutes = (hours * 60 + rest) * (text.data[0] == '-' ? -1 : 1);
    return true;
}

/* A fixed-offset IANA zone, "Etc/GMT-14" to "Etc/GMT+12" in any case, as minutes (its sign is
 * POSIX's, the opposite of the offset's); false when the text is not one. "Etc/GMT+0" and
 * "Etc/GMT-0" are among the UTC names. */
static bool ta_dtf_etc_zone(ta_bytes text, int32_t *minutes)
{
    if (text.length < 9 || text.length > 10 || !ta_dtf_same_name((ta_bytes){text.data, 7}, "Etc/GMT") ||
        (text.data[7] != '+' && text.data[7] != '-'))
        return false;
    int32_t hours = 0;
    for (size_t i = 8; i < text.length; ++i) {
        if (!ta_dtf_digit(text.data[i]) || (i == 8 && text.data[i] == '0')) return false;
        hours = hours * 10 + (text.data[i] - '0');
    }
    if (hours > (text.data[7] == '+' ? 12 : 14)) return false;
    *minutes = (text.data[7] == '+' ? -hours : hours) * 60;
    return true;
}

static void ta_dtf_put_two(ta_intl_text *out, int32_t value)
{
    ta_intl_put(out, (uint8_t)('0' + value / 10));
    ta_intl_put(out, (uint8_t)('0' + value % 10));
}

/* The time zone option resolved: its name (ASCII) and rules. Parks the call when a named zone is
 * asked of the host. */
typedef struct { ta_bytes name; ta_binary64 zone; } ta_dtf_zone;

static bool ta_dtf_time_zone(ta_tinyscript_executor *state, const ta_intl_ask *ask, ta_dtf_zone *out)
{
    ta_bytes text = ask->tag;
    *out = (ta_dtf_zone){ta_text("UTC"), ta_pack_value(TA_NUMBER, 0)};
    if (text.data) {
        for (size_t i = 0; ta_utc_names[i]; ++i)
            if (ta_dtf_same_name(text, ta_utc_names[i])) {
                out->name = ta_text(ta_utc_names[i]);
                return true;
            }
        int32_t minutes;
        if (ta_dtf_etc_zone(text, &minutes)) {
            ta_intl_text name = ta_intl_new_text(state);
            ta_intl_append(&name, ta_text("Etc/GMT"));
            ta_intl_append(&name, (ta_bytes){text.data + 7, text.length - 7});
            if (name.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *out = (ta_dtf_zone){ta_intl_bytes(&name), ta_pack_value(TA_NUMBER, minutes)};
            return true;
        }
        if (ta_dtf_offset_zone(text, &minutes)) {
            ta_intl_text name = ta_intl_new_text(state);
            int32_t magnitude = minutes < 0 ? -minutes : minutes;
            ta_intl_put(&name, minutes < 0 ? '-' : '+');
            ta_dtf_put_two(&name, magnitude / 60);
            ta_intl_put(&name, ':');
            ta_dtf_put_two(&name, magnitude % 60);
            if (name.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *out = (ta_dtf_zone){ta_intl_bytes(&name), ta_pack_value(TA_NUMBER, minutes)};
            return true;
        }
        /* An IANA name: ASCII letters, digits, '_', '+', '-' and '/', which the host is asked for. */
        bool valid = text.length > 0 && text.length <= 64;
        for (size_t i = 0; valid && i < text.length; ++i) {
            uint8_t c = text.data[i];
            valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || ta_dtf_digit(c) || c == '_' || c == '+' || c == '-' || c == '/';
        }
        if (!valid) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid time zone specified");
    }
    ta_intl_text tag = ta_intl_new_text(state);
    ta_intl_append(&tag, ta_text("tz:"));
    ta_intl_append(&tag, text);
    if (tag.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_binary64 data;
    if (!ta_intl_host_data(state, &(ta_intl_ask){ask->call, ta_intl_bytes(&tag)}, &data)) return false;
    uint64_t id = ta_tag_prefix(TA_VOID);
    if (ta_tag_kind(data.bits) == TA_RECORD && !ta_intl_field_get(state, &(ta_intl_field){ta_unpack_scalar(data), ta_text("id")}, &id)) return false;
    if (ta_tag_kind(id) != TA_STRING) {
        /* No rules: the default zone is UTC; a name is unknown. */
        if (!text.data) return true;
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid time zone specified");
    }
    ta_intl_text name = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, (ta_binary64){.bits = id}, &name)) return false;
    for (size_t i = 0; ta_utc_names[i]; ++i)
        if (ta_dtf_same_name(ta_intl_bytes(&name), ta_utc_names[i])) {
            out->name = ta_text(ta_utc_names[i]);
            return true;
        }
    *out = (ta_dtf_zone){ta_intl_bytes(&name), data};
    return true;
}

/* ---- Formatting ---- */

/* A time value's fields in a zone's local time. */
/* A time value's fields in a zone's local time, its date in the DateTimeFormat's calendar: the
 * year (the calendar's arithmetic year, the related ISO year in chinese and dangi), the era (its
 * key in the data: "0" and "1" in the Gregorian calendars, a Temporal era code in the others;
 * NULL in a calendar without eras) and the year in it, the month's number in the data (CLDR's,
 * which in the Hebrew calendar counts Adar I as 6) and how its name differs (ta_dtf_month_form),
 * and the month code (ta_calendar_date's) the interval formats compare. */
typedef enum { TA_DTF_MONTH_PLAIN, TA_DTF_MONTH_LEAP, TA_DTF_MONTH_LEAP_YEAR } ta_dtf_month_form;
typedef struct {
    int64_t year, era_year;
    const char *era;
    int32_t month, code, day, weekday, hour, minute, second, millisecond;
    uint8_t month_form;
    double offset, instant;
} ta_dtf_time;

static int64_t ta_dtf_floor_div(double value, double divisor)
{
    int64_t quotient = (int64_t)(value / divisor);
    if ((double)quotient * divisor > value) --quotient;
    return quotient;
}

static bool ta_dtf_fields(ta_tinyscript_executor *state, const ta_dtf_instant *instant, ta_dtf_time *out)
{
    if (!ta_dtf_offset(state, instant, &out->offset)) return false;
    double local = instant->time + out->offset;
    out->instant = instant->time;
    int64_t days = ta_dtf_floor_div(local, ta_dtf_day_ms);
    int64_t ms = (int64_t)(local - (double)days * ta_dtf_day_ms);
    out->hour = (int32_t)(ms / 3600000);
    out->minute = (int32_t)(ms / 60000 % 60);
    out->second = (int32_t)(ms / 1000 % 60);
    out->millisecond = (int32_t)(ms % 1000);
    out->weekday = (int32_t)(((days % 7) + 11) % 7); /* 0 is Sunday; day 0 a Thursday. */
    /* Civil from days (H. Hinnant's algorithm). */
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    out->day = (int32_t)(doy - (153 * mp + 2) / 5 + 1);
    out->month = (int32_t)(mp < 10 ? mp + 3 : mp - 9);
    out->year = yoe + era * 400 + (out->month <= 2);
    out->code = out->month;
    out->month_form = TA_DTF_MONTH_PLAIN;
    out->era = out->year > 0 ? "1" : "0";
    out->era_year = out->year > 0 ? out->year : 1 - out->year;
    return true;
}

/* A time's date in another calendar than the Gregorian (as ta_calendar_from_iso counts it). */
static void ta_dtf_in_calendar(const ta_calendar *calendar, ta_dtf_time *time)
{
    ta_calendar_date date = ta_calendar_from_iso(calendar, (ta_iso_date){time->year, time->month, time->day});
    ta_calendar_era era;
    time->year = date.year;
    time->day = date.day;
    time->code = date.code;
    time->month = date.month;
    time->month_form = TA_DTF_MONTH_PLAIN;
    time->era = NULL;
    time->era_year = date.year;
    if (ta_calendar_era_of(calendar, &date, &era)) {
        time->era = era.era;
        time->era_year = era.year;
    }
    int32_t number = date.code % TA_CALENDAR_LEAP_CODE;
    bool leap = date.code >= TA_CALENDAR_LEAP_CODE;
    if (calendar->id == TA_CALENDAR_ID_CHINESE || calendar->id == TA_CALENDAR_ID_DANGI) {
        time->month = number;
        time->month_form = leap ? TA_DTF_MONTH_LEAP : TA_DTF_MONTH_PLAIN;
    } else if (calendar->id == TA_CALENDAR_ID_HEBREW) {
        /* CLDR's Hebrew months: Tishri to Shevat 1 to 5, Adar I 6, Adar 7 (Adar II in a leap year),
         * Nisan to Elul 8 to 13. */
        time->month = leap ? 6 : number <= 5 ? number : number + 1;
        if (!leap && number == 6 && ta_calendar_leap_year(calendar, date.year)) time->month_form = TA_DTF_MONTH_LEAP_YEAR;
    }
}

/* What a field is written with: the DateTimeFormat's data and zone, and the time. */
typedef struct { ta_dtf_data data; ta_bytes zone_name; bool utc; const ta_dtf_time *time; const uint32_t *digits; ta_binary64 zone; } ta_dtf_context;

static void ta_dtf_number(ta_intl_text *out, int64_t value, uint32_t width)
{
    char digits[24];
    uint32_t count = 0;
    uint64_t magnitude = value < 0 ? (uint64_t)-value : (uint64_t)value;
    do digits[count++] = (char)('0' + magnitude % 10); while ((magnitude /= 10) && count < sizeof digits);
    if (value < 0) ta_intl_put_unit(out, '-');
    for (uint32_t i = count; i < width; ++i) ta_intl_put_unit(out, '0');
    while (count) ta_intl_put_unit(out, (uint8_t)digits[--count]);
}

static const char *ta_dtf_width(uint32_t count) { return count == 4 ? "wide" : count == 5 ? "narrow" : count == 6 ? "short" : "abbreviated"; }

/* Where a field's text goes, and what it is written with. */
typedef struct { const ta_dtf_context *context; ta_intl_text *out; } ta_dtf_writer;

/* A name from the data, its key the parts joined by dots (a part with no data ends it). */
static bool ta_dtf_name(ta_tinyscript_executor *state, const ta_dtf_writer *writer, const ta_bytes parts[4])
{
    ta_intl_text key = ta_intl_new_text(state);
    for (unsigned i = 0; i < 4 && parts[i].data; ++i) {
        if (i) ta_intl_put(&key, '.');
        ta_intl_append(&key, parts[i]);
    }
    ta_bytes units;
    if (key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_dtf_text(state, &(ta_dtf_lookup){writer->context->data, ta_intl_bytes(&key)}, &units)) return false;
    ta_intl_append(writer->out, units);
    return true;
}

/* The localized GMT format of an offset: short "GMT+1", "GMT+5:30"; long "GMT+01:00"; zero
 * gmtZeroFormat. */
static bool ta_dtf_gmt(ta_tinyscript_executor *state, const ta_dtf_writer *writer, bool longer)
{
    const ta_dtf_context *context = writer->context;
    ta_intl_text *out = writer->out;
    int64_t minutes = (int64_t)(context->time->offset / 60000);
    ta_bytes format, hours;
    if (!minutes) return ta_dtf_text(state, &(ta_dtf_lookup){context->data, ta_text("gmtZeroFormat")}, &format) && (ta_intl_append(out, format), true);
    if (!ta_dtf_text(state, &(ta_dtf_lookup){context->data, ta_text("gmtFormat")}, &format) || !ta_dtf_text(state, &(ta_dtf_lookup){context->data, ta_text("hourFormat")}, &hours)) return false;
    /* hourFormat is "+HH:mm;-HH:mm": the side for the sign. */
    size_t split = 0, length = hours.length / 2;
    while (split < length && ta_dtf_unit(hours, split) != ';') ++split;
    ta_bytes side = minutes > 0 || split == length ? (ta_bytes){hours.data, 2 * split} : (ta_bytes){hours.data + 2 * (split + 1), 2 * (length - split - 1)};
    int64_t magnitude = minutes < 0 ? -minutes : minutes;
    ta_intl_text offset = ta_intl_new_text(state);
    size_t side_length = side.length / 2;
    for (size_t i = 0; i < side_length; ++i) {
        uint32_t unit = ta_dtf_unit(side, i);
        if (unit == 'H') {
            size_t run = 1;
            while (i + run < side_length && ta_dtf_unit(side, i + run) == 'H') ++run;
            ta_dtf_number(&offset, magnitude / 60, longer ? (uint32_t)run : 1);
            i += run - 1;
        } else if (unit == 'm') {
            size_t run = 1;
            while (i + run < side_length && ta_dtf_unit(side, i + run) == 'm') ++run;
            ta_dtf_number(&offset, magnitude % 60, (uint32_t)run);
            i += run - 1;
        } else if (!longer && magnitude % 60 == 0 && i + 1 < side_length && ta_dtf_unit(side, i + 1) == 'm') {
            break; /* The short form leaves zero minutes out, with their separator. */
        } else ta_intl_put_unit(&offset, unit);
    }
    size_t format_length = format.length / 2;
    for (size_t i = 0; i < format_length; ++i) {
        if (ta_dtf_unit(format, i) == '{' && i + 2 < format_length && ta_dtf_unit(format, i + 1) == '0') {
            ta_intl_append(out, ta_intl_bytes(&offset));
            i += 2;
        } else ta_intl_put_unit(out, ta_dtf_unit(format, i));
    }
    return !offset.failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* 'B': the locale's flexible day period at the time, from its rules ("name@at" and
 * "name@from-before" in minutes): a view of the name, am or pm when no rule matches. */
static bool ta_dtf_flexible_period(ta_tinyscript_executor *state, const ta_dtf_context *context, ta_bytes *name)
{
    ta_bytes rules;
    if (!ta_dtf_text(state, &(ta_dtf_lookup){context->data, ta_text("dayPeriodRules")}, &rules) || !ta_dtf_ascii(state, rules, &rules)) return false;
    int32_t minute = context->time->hour * 60 + context->time->minute;
    bool exact = context->time->second == 0 && context->time->millisecond == 0;
    *name = ta_text(context->time->hour < 12 ? "am" : "pm");
    for (size_t i = 0; i < rules.length;) {
        size_t start = i;
        while (i < rules.length && rules.data[i] != ' ') ++i;
        ta_bytes rule = {rules.data + start, i - start};
        ++i;
        size_t at = 0;
        while (at < rule.length && rule.data[at] != '@') ++at;
        int32_t from = 0, before = -1;
        size_t c = at + 1;
        for (; c < rule.length && ta_dtf_digit(rule.data[c]); ++c) from = from * 10 + (rule.data[c] - '0');
        if (c < rule.length && rule.data[c] == '-')
            for (before = 0, ++c; c < rule.length && ta_dtf_digit(rule.data[c]); ++c) before = before * 10 + (rule.data[c] - '0');
        bool midnight = ta_equal((ta_bytes){rule.data, at}, ta_text("midnight"));
        bool match = before < 0 ? exact && !midnight && minute == from :
            from < before ? minute >= from && minute < before : minute >= from || minute < before;
        if (!match) continue;
        *name = (ta_bytes){rule.data, at};
        if (before < 0) return true; /* An exact time ("noon") wins over its range. */
    }
    return true;
}

/* A month's number or name, a leap month's in the calendar's leap pattern (\"{0}bis\"), Adar in a
 * Hebrew leap year Adar II. */
static bool ta_dtf_month(ta_tinyscript_executor *state, const ta_dtf_writer *writer, ta_dtf_field field)
{
    const ta_dtf_time *time = writer->context->time;
    const char *context = field.letter == 'L' ? "stand-alone" : "format";
    ta_intl_text text = ta_intl_new_text(state), key = ta_intl_new_text(state);
    ta_dtf_number(&key, time->month, 1);
    if (time->month_form == TA_DTF_MONTH_LEAP_YEAR)
        for (const char *suffix = "-yeartype-leap"; *suffix; ++suffix) ta_intl_put_unit(&key, (uint8_t)*suffix);
    ta_bytes ascii;
    if (key.failed || !ta_dtf_ascii(state, ta_intl_bytes(&key), &ascii)) return key.failed ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : false;
    if (field.count <= 2) ta_dtf_number(&text, time->month, field.count);
    else if (!ta_dtf_name(state, &(ta_dtf_writer){writer->context, &text},
                          (const ta_bytes[4]){ta_text("month"), ta_text(context), ta_text(ta_dtf_width(field.count)), ascii})) return false;
    if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (time->month_form != TA_DTF_MONTH_LEAP) {
        ta_intl_append(writer->out, ta_intl_bytes(&text));
        return true;
    }
    ta_intl_text pattern_key = ta_intl_new_text(state);
    ta_intl_append(&pattern_key, ta_text("monthPattern."));
    ta_intl_append(&pattern_key, field.count <= 2 ? ta_text("numeric.all") : ta_text(context));
    if (field.count > 2) {
        ta_intl_put(&pattern_key, '.');
        ta_intl_append(&pattern_key, ta_text(ta_dtf_width(field.count)));
    }
    ta_intl_append(&pattern_key, ta_text(".leap"));
    ta_bytes pattern;
    if (pattern_key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_dtf_text(state, &(ta_dtf_lookup){writer->context->data, ta_intl_bytes(&pattern_key)}, &pattern)) return false;
    if (!pattern.length) pattern = (ta_bytes){(const uint8_t *)"{\0" "0\0}\0", 6};
    ta_dtf_glue_patterns(&(ta_dtf_glue){pattern, {0}, ta_intl_bytes(&text)}, writer->out);
    return true;
}

/* A text of the zones' names data (TA_DTF_NAMES), by a key of parts: empty when it has none. */
typedef struct { const ta_dtf_writer *writer; const char *const *parts; } ta_dtf_names_key;

static bool ta_dtf_names_text(ta_tinyscript_executor *state, const ta_dtf_names_key *names_key, ta_bytes *units)
{
    const ta_dtf_writer *writer = names_key->writer;
    const char *const *parts = names_key->parts;
    ta_intl_text key = ta_intl_new_text(state);
    for (unsigned i = 0; i < 4; ++i) {
        if (i) ta_intl_put(&key, '.');
        ta_intl_append(&key, ta_text(parts[i]));
    }
    if (key.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *units = (ta_bytes){0};
    ta_binary64 names = writer->context->data.names;
    return ta_tag_kind(names.bits) != TA_RECORD ||
        ta_intl_data_text(state, &(ta_intl_data_key){names, ta_text("date"), ta_intl_bytes(&key), true}, units);
}

/* 'z' and 'v': a named zone's name (UTS 35's specific and generic names), the zone's own or its
 * metazone's at the time, from the "metazones" of its rules ([[instant, metazone], ...]). A time is
 * daylight time when its offset is ahead of the offset half a year away. *named is false when the
 * data has no name, and the field is then the GMT format. */
typedef struct { const ta_dtf_writer *writer; ta_dtf_field field; } ta_dtf_zone_field;

static bool ta_dtf_zone_name(ta_tinyscript_executor *state, const ta_dtf_zone_field *zone_field, bool *named)
{
    const ta_dtf_writer *writer = zone_field->writer;
    ta_dtf_field field = zone_field->field;
    const ta_dtf_context *context = writer->context;
    *named = false;
    if (ta_tag_kind(context->zone.bits) != TA_RECORD || ta_tag_kind(context->data.names.bits) != TA_RECORD) return true;
    uint64_t list_bits;
    if (!ta_intl_field_get(state, &(ta_intl_field){ta_unpack_scalar(context->zone), ta_text("metazones")}, &list_bits)) return false;
    const ta_array *list = ta_tag_kind(list_bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = list_bits})) : NULL;
    if (!list || !list->elements.dense) return true;
    ta_binary64 metazone = ta_pack_value(TA_VOID, 0);
    for (uint32_t i = 0; i < list->elements.size; ++i) {
        ta_binary64 pair = {.bits = list->elements.values[i]};
        const ta_array *entry = ta_tag_kind(pair.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(pair)) : NULL;
        if (!entry || !entry->elements.dense || entry->elements.size < 2) return true;
        ta_binary64 at = {.bits = entry->elements.values[0]};
        if (ta_tag_kind(at.bits) != TA_NUMBER || at.number > context->time->instant) break;
        metazone.bits = entry->elements.values[1];
    }
    if (ta_tag_kind(metazone.bits) != TA_STRING) return true;
    ta_intl_text metazone_text = ta_intl_new_text(state), zone_text = ta_intl_new_text(state);
    if (!ta_intl_ascii(state, metazone, &metazone_text)) return false;
    ta_intl_append(&zone_text, context->zone_name);
    ta_intl_put(&zone_text, 0);
    ta_intl_put(&metazone_text, 0);
    if (zone_text.failed || metazone_text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    const char *type = "generic";
    if (field.letter == 'z') {
        double half_year = 182.5 * ta_dtf_day_ms, other;
        if (!ta_dtf_offset(state, &(ta_dtf_instant){context->zone, context->time->instant + half_year}, &other)) return false;
        type = context->time->offset > other ? "daylight" : "standard";
    }
    const char *width = field.count == 4 ? "long" : "short";
    ta_bytes units;
    if (!ta_dtf_names_text(state, &(ta_dtf_names_key){writer, (const char *const[4]){"zone", (const char *)zone_text.data, width, type}}, &units)) return false;
    if (!units.length && !ta_dtf_names_text(state, &(ta_dtf_names_key){writer, (const char *const[4]){"zone", (const char *)metazone_text.data, width, type}}, &units))
        return false;
    if (!units.length) return true;
    ta_intl_append(writer->out, units);
    *named = true;
    return true;
}

/* One field's text at the time. */
static bool ta_dtf_field_text(ta_tinyscript_executor *state, const ta_dtf_writer *writer, ta_dtf_field field)
{
    const ta_dtf_context *context = writer->context;
    const ta_dtf_time *time = context->time;
    ta_intl_text *out = writer->out;
    static const char *const days[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
    uint32_t count = field.count;
    switch (field.letter) {
        case 'G': {
            const char *width = count == 4 ? "eraNames" : count == 5 ? "eraNarrow" : "eraAbbr";
            return !time->era || ta_dtf_name(state, writer, (const ta_bytes[4]){ta_text("era"), ta_text(width), ta_text(time->era), {0}});
        }
        case 'y': case 'Y': case 'u': case 'r': {
            int64_t year = field.letter == 'y' || field.letter == 'Y' ? time->era_year : time->year;
            if (count == 2 && field.letter != 'r') ta_dtf_number(out, (year % 100 + 100) % 100, 2);
            else ta_dtf_number(out, year, count);
            return true;
        }
        case 'U': {
            /* The year's name in the 60 years' cycle, which began in 1984 (ISO 4 is its first). */
            ta_intl_text number = ta_intl_new_text(state);
            ta_dtf_number(&number, ((time->year - 4) % 60 + 60) % 60 + 1, 1);
            ta_bytes ascii;
            if (number.failed || !ta_dtf_ascii(state, ta_intl_bytes(&number), &ascii)) return number.failed ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : false;
            return ta_dtf_name(state, writer, (const ta_bytes[4]){ta_text("cyclic"), ta_text("abbreviated"), ascii, {0}});
        }
        case 'M': case 'L':
            return ta_dtf_month(state, writer, field);
        case 'd': ta_dtf_number(out, time->day, count); return true;
        case 'E': case 'c': case 'e':
            if (field.letter != 'E' && count <= 2) { ta_dtf_number(out, time->weekday + 1, count); return true; }
            return ta_dtf_name(state, writer, (const ta_bytes[4]){ta_text("day"), ta_text(field.letter == 'c' ? "stand-alone" : "format"),
                                                                 ta_text(ta_dtf_width(count < 3 ? 3 : count)), ta_text(days[time->weekday])});
        case 'a': case 'b': case 'B': {
            ta_bytes period = ta_text(time->hour < 12 ? "am" : "pm");
            if (field.letter == 'B' && !ta_dtf_flexible_period(state, context, &period)) return false;
            return ta_dtf_name(state, writer, (const ta_bytes[4]){ta_text("dayPeriod"), ta_text("format"), ta_text(ta_dtf_width(count < 4 ? 3 : count)), period});
        }
        case 'h': ta_dtf_number(out, time->hour % 12 ? time->hour % 12 : 12, count); return true;
        case 'K': ta_dtf_number(out, time->hour % 12, count); return true;
        case 'H': ta_dtf_number(out, time->hour, count); return true;
        case 'k': ta_dtf_number(out, time->hour ? time->hour : 24, count); return true;
        case 'm': ta_dtf_number(out, time->minute, count); return true;
        case 's': ta_dtf_number(out, time->second, count); return true;
        case 'S':
            for (uint32_t i = 0, divisor = 100; i < count; ++i, divisor /= 10)
                ta_intl_put_unit(out, (uint8_t)('0' + (divisor ? (uint32_t)time->millisecond / divisor % 10 : 0)));
            return true;
        case 'z': case 'v':
            if (context->utc) return ta_dtf_name(state, writer, (const ta_bytes[4]){ta_text("utc"), ta_text(count == 4 ? "long" : "short"), {0}, {0}});
            {
                bool named;
                if (!ta_dtf_zone_name(state, &(ta_dtf_zone_field){writer, field}, &named)) return false;
                if (named) return true;
            }
            return ta_dtf_gmt(state, writer, count == 4);
        case 'O': case 'Z': case 'V': case 'X': case 'x': return ta_dtf_gmt(state, writer, count == 4);
        default: return true;
    }
}

static ta_intl_span_type ta_dtf_span_of(uint32_t letter)
{
    if (letter == 'r') return TA_INTL_SPAN_RELATED_YEAR;
    if (letter == 'U') return TA_INTL_SPAN_YEAR_NAME;
    switch (ta_dtf_class_of(letter)) {
        case TA_DTF_C_ERA: return TA_INTL_SPAN_ERA;
        case TA_DTF_C_YEAR: return TA_INTL_SPAN_YEAR;
        case TA_DTF_C_MONTH: return TA_INTL_SPAN_MONTH;
        case TA_DTF_C_DAY: return TA_INTL_SPAN_DAY;
        case TA_DTF_C_WEEKDAY: return TA_INTL_SPAN_WEEKDAY;
        case TA_DTF_C_AMPM: case TA_DTF_C_PERIOD: return TA_INTL_SPAN_DAY_PERIOD;
        case TA_DTF_C_HOUR12: case TA_DTF_C_HOUR24: return TA_INTL_SPAN_HOUR;
        case TA_DTF_C_MINUTE: return TA_INTL_SPAN_MINUTE;
        case TA_DTF_C_SECOND: return TA_INTL_SPAN_SECOND;
        case TA_DTF_C_FRACTION: return TA_INTL_SPAN_FRACTIONAL_SECOND;
        case TA_DTF_C_ZONE: return TA_INTL_SPAN_TIME_ZONE_NAME;
        default: return TA_INTL_SPAN_LITERAL;
    }
}

/* A literal token's text: its units with the quoting taken away ('' is a quote). */
static void ta_dtf_literal(ta_bytes raw, ta_intl_text *out)
{
    size_t length = raw.length / 2;
    for (size_t i = 0; i < length; ++i) {
        uint32_t unit = ta_dtf_unit(raw, i);
        if (unit == '\'') {
            if (i + 1 < length && ta_dtf_unit(raw, i + 1) == '\'') ta_intl_put_unit(out, '\'');
            else continue;
            ++i;
            continue;
        }
        ta_intl_put_unit(out, unit);
    }
}

/* Emits one token of a pattern at a time. */
typedef struct { const ta_dtf_context *context; ta_bytes pattern; const ta_dtf_token *token; } ta_dtf_emission;

static bool ta_dtf_emit_token(ta_tinyscript_executor *state, const ta_dtf_emission *emission, ta_intl_output *out)
{
    const ta_dtf_token *token = emission->token;
    ta_intl_text text = ta_intl_new_text(state);
    ta_bytes raw = {emission->pattern.data + 2 * token->start, 2 * (token->end - token->start)};
    if (!token->letter) ta_dtf_literal(raw, &text);
    else if (!ta_dtf_field_text(state, &(ta_dtf_writer){emission->context, &text}, (ta_dtf_field){token->letter, token->count})) return false;
    if (text.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t type = token->letter ? ta_dtf_span_of(token->letter) : TA_INTL_SPAN_LITERAL;
    const uint32_t *digits = emission->context->digits;
    if (digits && type != TA_INTL_SPAN_LITERAL && type != TA_INTL_SPAN_TIME_ZONE_NAME) {
        /* A field's digits in the numbering system's. */
        ta_intl_text local = ta_intl_new_text(state);
        for (uint32_t i = 0; i + 1 < text.length; i += 2) {
            uint32_t unit = text.data[i] | (uint32_t)text.data[i + 1] << 8;
            if (unit >= '0' && unit <= '9') unit = digits[unit - '0'];
            if (unit >= 0x10000) {
                ta_intl_put_unit(&local, 0xd800 + ((unit - 0x10000) >> 10));
                unit = 0xdc00 + ((unit - 0x10000) & 0x3ff);
            }
            ta_intl_put_unit(&local, unit);
        }
        if (local.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        text = local;
    }
    ta_intl_emit(out, type, ta_intl_bytes(&text));
    return true;
}

/* A whole pattern at one time. */
static bool ta_dtf_emit_pattern(ta_tinyscript_executor *state, const ta_dtf_emission *emission, ta_intl_output *out)
{
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, emission->pattern, &tokens)) return false;
    for (uint32_t i = 0; i < tokens.count; ++i)
        if (!ta_dtf_emit_token(state, &(ta_dtf_emission){emission->context, emission->pattern, &tokens.tokens[i]}, out)) return false;
    return true;
}

/* ---- The constructor ---- */

/* The ca and hc keywords' values this DateTimeFormat takes. */
/* A calendar Temporal takes, an alias or in any case (canonicalized after ResolveLocale). */
static bool ta_dtf_calendar_supported(ta_bytes value)
{
    ta_calendar_id id;
    return ta_calendar_named(value, &id);
}

static bool ta_dtf_cycle_supported(ta_bytes value)
{
    for (unsigned i = 0; ta_dtf_hour_cycles[i]; ++i)
        if (ta_equal(value, ta_text(ta_dtf_hour_cycles[i]))) return true;
    return false;
}

/* The first unit of a value of the data, as an ASCII letter (an hour cycle's 'h', 'H', 'K', 'k'). */
static bool ta_dtf_data_letter(ta_tinyscript_executor *state, const ta_dtf_lookup *lookup, uint8_t *letter)
{
    ta_bytes units;
    if (!ta_dtf_text(state, lookup, &units)) return false;
    *letter = units.length >= 2 && !units.data[1] ? units.data[0] : 'h';
    return true;
}

static int ta_dtf_hour_index(uint8_t letter)
{
    for (int i = 0; i < 4; ++i)
        if ((uint8_t)ta_dtf_hour_letters[i] == letter) return i;
    return -1;
}

/* A pattern's hour letters made the hour cycle's. */
static bool ta_dtf_replace_hours(ta_tinyscript_executor *state, ta_intl_text *pattern, uint8_t letter)
{
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, ta_intl_bytes(pattern), &tokens)) return false;
    for (uint32_t i = 0; i < tokens.count; ++i)
        if (ta_dtf_hour_index(tokens.tokens[i].letter) >= 0)
            for (uint32_t n = tokens.tokens[i].start; n < tokens.tokens[i].end; ++n) pattern->data[2 * n] = letter;
    return true;
}

/* The hour letter a pattern shows, or 0. */
static uint8_t ta_dtf_pattern_hour(ta_tinyscript_executor *state, ta_bytes pattern)
{
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, pattern, &tokens)) return 0;
    for (uint32_t i = 0; i < tokens.count; ++i)
        if (ta_dtf_hour_index(tokens.tokens[i].letter) >= 0) return tokens.tokens[i].letter;
    return 0;
}

/* A text value of the data copied into a growing text. */
static bool ta_dtf_copy_text(ta_tinyscript_executor *state, const ta_dtf_key *key, ta_intl_text *out)
{
    ta_bytes units;
    if (!ta_dtf_keyed(state, key, &units)) return false;
    ta_intl_append(out, units);
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The skeleton of a style's pattern from the data, its hours the hour cycle's (ASCII). */
typedef struct { ta_dtf_data data; unsigned date_style, time_style; uint8_t hour; } ta_dtf_styled;

static bool ta_dtf_style_skeleton(ta_tinyscript_executor *state, const ta_dtf_styled *styled, ta_intl_text *out)
{
    ta_bytes units;
    if (styled->date_style != TA_DTF_UNSET) {
        if (!ta_dtf_keyed(state, &(ta_dtf_key){styled->data, "dateSkeleton", ta_text(ta_dtf_styles[styled->date_style]), NULL}, &units) ||
            !ta_dtf_ascii(state, units, &units)) return false;
        ta_intl_append(out, units);
    }
    if (styled->time_style != TA_DTF_UNSET) {
        if (!ta_dtf_keyed(state, &(ta_dtf_key){styled->data, "timeSkeleton", ta_text(ta_dtf_styles[styled->time_style]), NULL}, &units) ||
            !ta_dtf_ascii(state, units, &units)) return false;
        bool twelve = styled->hour == 'h' || styled->hour == 'K';
        for (size_t i = 0; i < units.length; ++i) {
            uint8_t c = units.data[i];
            if (ta_dtf_hour_index(c) >= 0 || c == 'j') c = styled->hour;
            if (c == 'a' && !twelve) continue;
            ta_intl_put(out, c);
        }
    }
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The components chosen (an index of each one's values, the digits of a fraction, or
 * TA_DTF_UNSET), written as a skeleton with the hour letter given. */
typedef struct { const unsigned *chosen; uint8_t hour; } ta_dtf_choices;

static void ta_dtf_skeleton_of(const ta_dtf_choices *choices, ta_intl_text *out)
{
    ta_dtf_skeleton skeleton = {0};
    for (unsigned i = 0; i < TA_DTF_COMPONENTS; ++i) {
        const ta_dtf_component *component = &ta_dtf_components[i];
        unsigned value = choices->chosen[i];
        if (value == TA_DTF_UNSET) continue;
        if (i == TA_DTF_FRACTION) ta_dtf_add_field(&skeleton, (ta_dtf_field){'S', (uint8_t)value});
        else if (i == TA_DTF_HOUR) ta_dtf_add_field(&skeleton, (ta_dtf_field){choices->hour, component->counts[value]});
        else ta_dtf_add_field(&skeleton, (ta_dtf_field){(uint8_t)component->letters[value], component->counts[value]});
    }
    ta_dtf_write_skeleton(&skeleton, out);
}

/* new Intl.DateTimeFormat(locales, options) (11.1.2, CreateDateTimeFormat). */
bool ta_intl_date_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher, hour12_value, calendar, numbering_option;
    unsigned hour_cycle;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_dtf_matchers}, &matcher) ||
        !ta_intl_type_option(state, &(ta_intl_option){options, "calendar", NULL}, &calendar) ||
        !ta_intl_type_option(state, &(ta_intl_option){options, "numberingSystem", NULL}, &numbering_option) ||
        !ta_intl_get(state, &(ta_intl_option){options, "hour12", NULL}, &hour12_value)) return false;
    int hour12 = -1;
    if (ta_tag_kind(hour12_value.bits) != TA_VOID) {
        if (!ta_push_slot(state, hour12_value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        hour12 = ta_pop(state) != 0;
    }
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "hourCycle", ta_dtf_hour_cycles}, TA_DTF_UNSET}, &hour_cycle)) return false;
    if (hour12 >= 0) hour_cycle = TA_DTF_UNSET;
    ta_intl_resolved resolved;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved)) return false;
    /* ResolveLocale's keywords: ca, hc (an hour12 option drops it) and nu, in that order. */
    ta_intl_keyword_choice calendar_keyword, cycle_keyword, numbering;
    ta_binary64 cycle_option = ta_pack_value(TA_VOID, 0);
    if (hour_cycle != TA_DTF_UNSET) {
        if (!ta_ascii_value(state, ta_text(ta_dtf_hour_cycles[hour_cycle]))) return false;
        cycle_option = ta_pop_slot(state);
    }
    if (!ta_intl_resolve_keyword(state, &(ta_intl_keyword_query){resolved.tag, "ca", calendar, ta_dtf_calendar_supported}, &calendar_keyword) ||
        !ta_intl_resolve_keyword(state, &(ta_intl_keyword_query){resolved.tag, "hc", cycle_option, ta_dtf_cycle_supported}, &cycle_keyword) ||
        !ta_intl_resolve_keyword(state, &(ta_intl_keyword_query){resolved.tag, "nu", numbering_option, ta_intl_numbering_supported}, &numbering))
        return false;
    if (!ta_intl_numbering_default(state, resolved.data, &numbering)) return false;
    /* The calendar canonical (islamicc is islamic-civil, ISO8601 iso8601); gregory by default. A
     * calendar whose years are the host's table loads it now, as Temporal does. */
    ta_calendar_id calendar_id = TA_CALENDAR_ID_GREGORY;
    if (calendar_keyword.value.length && ta_calendar_named(calendar_keyword.value, &calendar_id))
        calendar_keyword.value = ta_text(ta_calendar_name(calendar_id));
    if (!ta_intl_calendar_load(state, (uint8_t)calendar_id)) return false;
    if (hour12 >= 0) cycle_keyword = (ta_intl_keyword_choice){{0}, false};
    ta_intl_text locale = ta_intl_new_text(state);
    ta_intl_append(&locale, resolved.locale);
    if (calendar_keyword.keep) ta_intl_put_keyword(&locale, (ta_intl_keyword){ta_text("ca"), calendar_keyword.value});
    if (cycle_keyword.keep) ta_intl_put_keyword(&locale, (ta_intl_keyword){ta_text("hc"), cycle_keyword.value});
    if (numbering.keep) ta_intl_put_keyword(&locale, (ta_intl_keyword){ta_text("nu"), numbering.value});
    if (locale.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* An hc keyword is the hour cycle when no option says one. */
    for (unsigned i = 0; hour12 < 0 && hour_cycle == TA_DTF_UNSET && cycle_keyword.keep && i < 4; ++i)
        if (ta_equal(cycle_keyword.value, ta_text(ta_dtf_hour_cycles[i]))) hour_cycle = i;
    /* The time zone: undefined is the host's default zone. */
    ta_binary64 zone_value;
    if (!ta_intl_get(state, &(ta_intl_option){options, "timeZone", NULL}, &zone_value)) return false;
    ta_intl_text zone_text = ta_intl_new_text(state);
    ta_bytes zone_request = call->zone;
    if (ta_tag_kind(zone_value.bits) != TA_VOID && call->zone.length)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Temporal.ZonedDateTime.prototype.toLocaleString takes no timeZone option: it formats in its own");
    if (ta_tag_kind(zone_value.bits) != TA_VOID) {
        if (!ta_intl_to_string(state, zone_value, &zone_value) || !ta_intl_ascii(state, zone_value, &zone_text)) return false;
        zone_request = zone_text.length ? ta_intl_bytes(&zone_text) : ta_text("");
    }
    ta_dtf_zone zone;
    if (!ta_dtf_time_zone(state, &(ta_intl_ask){call, zone_request}, &zone)) return false;
    /* The components, then formatMatcher, dateStyle and timeStyle. */
    unsigned chosen[TA_DTF_COMPONENTS];
    bool any = false;
    for (unsigned i = 0; i < TA_DTF_COMPONENTS; ++i) {
        const ta_dtf_component *component = &ta_dtf_components[i];
        if (!component->values) {
            int32_t digits;
            if (!ta_intl_integer_option(state, &(ta_intl_number_option){options, component->name, 1, 3, 0}, &digits)) return false;
            chosen[i] = digits ? (unsigned)digits : TA_DTF_UNSET;
        } else if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, component->name, component->values}, TA_DTF_UNSET}, &chosen[i]))
            return false;
        any = any || chosen[i] != TA_DTF_UNSET;
    }
    unsigned format_matcher, date_style, time_style;
    if (!ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "formatMatcher", ta_dtf_format_matchers}, 1}, &format_matcher) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "dateStyle", ta_dtf_styles}, TA_DTF_UNSET}, &date_style) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "timeStyle", ta_dtf_styles}, TA_DTF_UNSET}, &time_style)) return false;
    bool styled = date_style != TA_DTF_UNSET || time_style != TA_DTF_UNSET;
    if (styled && any) return ta_language_error(state, TA_ERROR_TYPEERROR, "Can't set option with dateStyle or timeStyle");
    if ((call->dates == TA_INTL_DATES_DATE && time_style != TA_DTF_UNSET) || (call->dates == TA_INTL_DATES_TIME && date_style != TA_DTF_UNSET))
        return ta_language_error(state, TA_ERROR_TYPEERROR, call->dates == TA_INTL_DATES_DATE ? "Invalid option : timeStyle" : "Invalid option : dateStyle");
    /* The hour cycle: hour12's from the data, else hourCycle, else the locale's. */
    ta_dtf_data data = {resolved.data, (uint8_t)calendar_id, resolved.data};
    uint8_t hour;
    bool explicit_hour = hour12 >= 0 || hour_cycle != TA_DTF_UNSET;
    if (hour12 >= 0) {
        if (!ta_dtf_data_letter(state, &(ta_dtf_lookup){data, ta_text(hour12 ? "hourCycle12" : "hourCycle24")}, &hour)) return false;
    } else if (hour_cycle != TA_DTF_UNSET) hour = (uint8_t)ta_dtf_hour_letters[hour_cycle];
    else if (!ta_dtf_data_letter(state, &(ta_dtf_lookup){data, ta_text("hourCycle")}, &hour)) return false;
    ta_bytes decimal;
    if (!ta_intl_symbol(state, &(ta_intl_symbol_key){data.data, numbering.value.length ? numbering.value : ta_text("latn"), "decimal"}, &decimal)) return false;
    /* The skeleton requested, then the pattern. */
    ta_intl_text request_text = ta_intl_new_text(state), pattern = ta_intl_new_text(state), explicit = ta_intl_new_text(state);
    ta_intl_put(&explicit, hour);
    ta_dtf_skeleton_of(&(ta_dtf_choices){chosen, hour}, &explicit);
    if (styled) {
        if (!ta_dtf_style_skeleton(state, &(ta_dtf_styled){data, date_style, time_style, hour}, &request_text)) return false;
        ta_intl_text time_pattern = ta_intl_new_text(state);
        if (time_style != TA_DTF_UNSET) {
            if (!ta_dtf_copy_text(state, &(ta_dtf_key){data, "timeFormat", ta_text(ta_dtf_styles[time_style]), NULL}, &time_pattern)) return false;
            uint8_t shown = ta_dtf_pattern_hour(state, ta_intl_bytes(&time_pattern));
            bool twelve = hour == 'h' || hour == 'K', shown_twelve = shown == 'h' || shown == 'K';
            if (explicit_hour && shown && twelve != shown_twelve) {
                /* The other half of the clock: the time skeleton's pattern from the available formats. */
                ta_intl_text time_request = ta_intl_new_text(state);
                if (!ta_dtf_style_skeleton(state, &(ta_dtf_styled){data, TA_DTF_UNSET, time_style, hour}, &time_request)) return false;
                ta_dtf_skeleton skeleton;
                ta_dtf_parse_skeleton(ta_intl_bytes(&time_request), &skeleton);
                ta_dtf_plan plan;
                time_pattern = ta_intl_new_text(state);
                if (!ta_dtf_skeleton_pattern(state, &(ta_dtf_build){data, &skeleton, decimal, &time_pattern, true}, &plan)) return false;
            } else if (explicit_hour && shown && !ta_dtf_replace_hours(state, &time_pattern, hour)) return false;
        }
        if (date_style == TA_DTF_UNSET) pattern = time_pattern;
        else {
            ta_intl_text date_pattern = ta_intl_new_text(state);
            if (!ta_dtf_copy_text(state, &(ta_dtf_key){data, "dateFormat", ta_text(ta_dtf_styles[date_style]), NULL}, &date_pattern)) return false;
            if (time_style == TA_DTF_UNSET) pattern = date_pattern;
            else {
                ta_bytes glue;
                if (!ta_dtf_keyed(state, &(ta_dtf_key){data, "dateTimeAtTime", ta_text(ta_dtf_styles[date_style]), NULL}, &glue)) return false;
                ta_dtf_glue_patterns(&(ta_dtf_glue){glue, ta_intl_bytes(&date_pattern), ta_intl_bytes(&time_pattern)}, &pattern);
            }
        }
    } else {
        /* ToDateTimeOptions' defaults when no component of those required is set: numeric year,
         * month and day, and hour, minute and second. */
        bool needed = true;
        unsigned first = call->dates == TA_INTL_DATES_TIME ? TA_DTF_DAY_PERIOD : TA_DTF_WEEKDAY;
        unsigned last = call->dates == TA_INTL_DATES_DATE ? TA_DTF_DAY : TA_DTF_FRACTION;
        for (unsigned i = first; i <= last; ++i)
            if (i != TA_DTF_ERA && chosen[i] != TA_DTF_UNSET) needed = false;
        if (needed && call->dates != TA_INTL_DATES_TIME) chosen[TA_DTF_YEAR] = chosen[TA_DTF_MONTH] = chosen[TA_DTF_DAY] = 1;
        if (needed && (call->dates == TA_INTL_DATES_ALL || call->dates == TA_INTL_DATES_TIME))
            chosen[TA_DTF_HOUR] = chosen[TA_DTF_MINUTE] = chosen[TA_DTF_SECOND] = 1;
        /* A 24-hour clock shows no day period (as ICU's patterns have none). */
        if (chosen[TA_DTF_HOUR] != TA_DTF_UNSET && (hour == 'H' || hour == 'k')) chosen[TA_DTF_DAY_PERIOD] = TA_DTF_UNSET;
        ta_dtf_skeleton_of(&(ta_dtf_choices){chosen, hour}, &request_text);
        ta_dtf_skeleton skeleton;
        ta_dtf_parse_skeleton(ta_intl_bytes(&request_text), &skeleton);
        ta_dtf_plan plan;
        if (!ta_dtf_skeleton_pattern(state, &(ta_dtf_build){data, &skeleton, decimal, &pattern, false}, &plan)) return false;
    }
    if (request_text.failed || pattern.failed || explicit.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* A named zone's name, which the built-in "en" leaves out: the host's "en" data, asked for only
     * when a format may show it (a timeZoneName option, a full or long time style, a zoned
     * date-time's toLocaleString). */
    bool names = chosen[TA_DTF_ZONE_NAME_OPTION] != TA_DTF_UNSET || time_style <= 1 || call->zone.length;
    if (names && ta_tag_kind(zone.zone.bits) == TA_RECORD && ta_tag_kind(data.names.bits) != TA_RECORD &&
        !ta_intl_host_data(state, &(ta_intl_ask){call, ta_text("en")}, &data.names)) return false;
    int shown = ta_dtf_hour_index(ta_dtf_pattern_hour(state, ta_intl_bytes(&pattern)));
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_DATETIMEFORMAT)) || !ta_ascii_value(state, ta_intl_bytes(&locale)) ||
        !ta_push_slot(state, data.data) || !ta_intl_units_value(state, ta_intl_bytes(&pattern)) ||
        !ta_ascii_value(state, ta_intl_bytes(&request_text)) || !ta_ascii_value(state, zone.name) || !ta_push_slot(state, zone.zone) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, shown < 0 ? TA_DTF_UNSET : shown)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, date_style)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, time_style)) ||
        !ta_ascii_value(state, numbering.value.length ? numbering.value : ta_text("latn")) || !ta_ascii_value(state, ta_intl_bytes(&explicit)) ||
        !ta_ascii_value(state, calendar_keyword.value.length ? calendar_keyword.value : ta_text("gregory")) || !ta_push_slot(state, data.names) ||
        !ta_push_slot(state, ta_pack_value(TA_VOID, 0)))
        return false;
    return ta_intl_object(state, prototype, TA_DTF_SLOTS);
}

/* ---- The methods ---- */

typedef struct { const uint64_t *slots; ta_dtf_data data; } ta_dtf;

static double ta_dtf_slot(const ta_dtf *format, unsigned slot) { return ta_unpack_scalar((ta_binary64){.bits = format->slots[slot]}); }

/* A String slot's text, copied into the heap arena (UTF-16 units). */
static bool ta_dtf_slot_units(ta_tinyscript_executor *state, ta_binary64 string, ta_bytes *units)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_intl_text copy = ta_intl_new_text(state);
    ta_intl_append(&copy, view.units);
    if (copy.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *units = ta_intl_bytes(&copy);
    return true;
}

/* ToDateTimeFormattable (15.5.x): a Temporal object other than a Duration, by a copy of its slots
 * (kind 0: none), or ToNumber of the value (a Date's time value for a Date). */
typedef struct { ta_temporal_slots temporal; double number; } ta_dtf_formattable;

static bool ta_dtf_to_formattable(ta_tinyscript_executor *state, ta_binary64 value, ta_dtf_formattable *out)
{
    const ta_temporal_slots *temporal = ta_temporal_at(state, value, 0);
    out->temporal = (ta_temporal_slots){0};
    if (temporal && temporal->kind != TA_TEMPORAL_DURATION) {
        out->temporal = *temporal;
        return true;
    }
    const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    if (object && object->value.ordinary.brand == TA_BRAND_DATE) {
        out->number = ((const ta_boxed_record *)object->value.ordinary.record)->primitive.number;
        return true;
    }
    return ta_require_number(state, value, &out->number);
}

/* HandleDateTimeValue: the time in milliseconds the value is formatted at, floored, and the kind of
 * format it takes (0: the DateTimeFormat's own). A plain date, time or date-time is a wall-clock
 * time, formatted in UTC: a date at noon, a time on 1970-01-01. */
typedef struct { double time; uint8_t kind; } ta_dtf_value;

static bool ta_dtf_handle(ta_tinyscript_executor *state, const ta_dtf_formattable *x, ta_dtf_value *out)
{
    const ta_temporal_slots *temporal = &x->temporal;
    *out = (ta_dtf_value){0, temporal->kind};
    bool plain = temporal->kind >= TA_TEMPORAL_PLAIN_DATE && temporal->kind <= TA_TEMPORAL_PLAIN_MONTH_DAY;
    ta_iso_time time = plain ? temporal->value.plain.time : (ta_iso_time){0};
    double date_ms = plain && temporal->kind != TA_TEMPORAL_PLAIN_TIME ? (double)ta_iso_epoch_days(temporal->value.plain.date) * ta_dtf_day_ms : 0;
    double time_ms = (double)(((int64_t)time.hour * 60 + time.minute) * 60 + time.second) * 1000 + time.millisecond;
    switch (temporal->kind) {
        case 0: {
            /* TimeClip. */
            double number = x->number;
            if (!(number >= -8.64e15 && number <= 8.64e15)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid time value");
            double truncated = (double)(int64_t)number;
            out->time = truncated == 0 ? 0 : truncated;
            return true;
        }
        case TA_TEMPORAL_ZONED_DATE_TIME:
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Intl.DateTimeFormat cannot format a Temporal.ZonedDateTime: use its toLocaleString");
        case TA_TEMPORAL_INSTANT: {
            ta_wide_division ms = ta_wide_divide(temporal->value.epoch, ta_wide_of(1000000));
            if (ta_wide_sign(ms.remainder) < 0) ms.quotient = ta_wide_subtract(ms.quotient, ta_wide_of(1));
            out->time = ta_wide_number(ms.quotient);
            return true;
        }
        case TA_TEMPORAL_PLAIN_DATE: case TA_TEMPORAL_PLAIN_YEAR_MONTH: case TA_TEMPORAL_PLAIN_MONTH_DAY:
            out->time = date_ms + ta_dtf_day_ms / 2;
            return true;
        case TA_TEMPORAL_PLAIN_TIME: out->time = time_ms; return true;
        default: out->time = date_ms + time_ms; return true;
    }
}

/* What formatting one DateTimeFormat needs: its pattern and the skeleton it was made from (and
 * whether that is a style's), zone and data. */
typedef struct { ta_bytes pattern, request, zone_name, numbering; ta_binary64 zone; ta_dtf_data data; bool utc, styled; const uint32_t *digits; } ta_dtf_setup;

/* A format's classes, as ta_dtf_class bits. */
enum {
    TA_DTF_M_WEEKDAY = 1u << TA_DTF_C_WEEKDAY, TA_DTF_M_ERA = 1u << TA_DTF_C_ERA, TA_DTF_M_YEAR = 1u << TA_DTF_C_YEAR,
    TA_DTF_M_MONTH = 1u << TA_DTF_C_MONTH, TA_DTF_M_DAY = 1u << TA_DTF_C_DAY, TA_DTF_M_ZONE = 1u << TA_DTF_C_ZONE,
    TA_DTF_M_TIME = 1u << TA_DTF_C_AMPM | 1u << TA_DTF_C_PERIOD | 1u << TA_DTF_C_HOUR12 | 1u << TA_DTF_C_HOUR24 | 1u << TA_DTF_C_MINUTE |
        1u << TA_DTF_C_SECOND | 1u << TA_DTF_C_FRACTION,
    TA_DTF_M_DATE = TA_DTF_M_WEEKDAY | TA_DTF_M_ERA | TA_DTF_M_YEAR | TA_DTF_M_MONTH | TA_DTF_M_DAY
};

/* GetDateTimeFormat's and AdjustDateTimeStyleFormat's lists for a Temporal kind: the classes its
 * format may show, those of its required options, its defaults (a skeleton, j the hour), and
 * whether it inherits every option (an Instant) or only the era and the hour cycle. */
typedef struct { uint32_t allowed, required; const char *defaults; bool all; } ta_dtf_temporal_kind;

static ta_dtf_temporal_kind ta_dtf_temporal_kind_of(uint8_t kind)
{
    const uint32_t date = TA_DTF_M_WEEKDAY | TA_DTF_M_YEAR | TA_DTF_M_MONTH | TA_DTF_M_DAY, time = TA_DTF_M_TIME & ~(1u << TA_DTF_C_AMPM);
    switch (kind) {
        case TA_TEMPORAL_PLAIN_DATE: return (ta_dtf_temporal_kind){TA_DTF_M_DATE, date, "yMd", false};
        case TA_TEMPORAL_PLAIN_YEAR_MONTH: return (ta_dtf_temporal_kind){TA_DTF_M_ERA | TA_DTF_M_YEAR | TA_DTF_M_MONTH, TA_DTF_M_YEAR | TA_DTF_M_MONTH, "yM", false};
        case TA_TEMPORAL_PLAIN_MONTH_DAY: return (ta_dtf_temporal_kind){TA_DTF_M_MONTH | TA_DTF_M_DAY, TA_DTF_M_MONTH | TA_DTF_M_DAY, "Md", false};
        case TA_TEMPORAL_PLAIN_TIME: return (ta_dtf_temporal_kind){TA_DTF_M_TIME, time, "jms", false};
        case TA_TEMPORAL_PLAIN_DATE_TIME: return (ta_dtf_temporal_kind){TA_DTF_M_DATE | TA_DTF_M_TIME, date | time, "yMdjms", false};
        default: return (ta_dtf_temporal_kind){UINT32_MAX, date | time, "yMdjms", true};
    }
}

/* A field's place in the components' table, which a skeleton keeps. */
static unsigned ta_dtf_rank(ta_dtf_field field)
{
    static const uint8_t ranks[] = {
        [TA_DTF_C_WEEKDAY] = 0, [TA_DTF_C_ERA] = 1, [TA_DTF_C_YEAR] = 2, [TA_DTF_C_MONTH] = 3, [TA_DTF_C_DAY] = 4, [TA_DTF_C_AMPM] = 5,
        [TA_DTF_C_PERIOD] = 5, [TA_DTF_C_HOUR12] = 6, [TA_DTF_C_HOUR24] = 6, [TA_DTF_C_MINUTE] = 7, [TA_DTF_C_SECOND] = 8,
        [TA_DTF_C_FRACTION] = 9, [TA_DTF_C_ZONE] = 10, [TA_DTF_C_NONE] = 11,
    };
    return ranks[ta_dtf_class_of(field.letter)];
}

static void ta_dtf_add_ranked(ta_dtf_skeleton *skeleton, ta_dtf_field field)
{
    if (ta_dtf_find(skeleton, ta_dtf_class_of(field.letter)) || skeleton->count >= TA_DTF_MAX_FIELDS) return;
    uint32_t at = skeleton->count++;
    for (; at > 0 && ta_dtf_rank(skeleton->fields[at - 1]) > ta_dtf_rank(field); --at) skeleton->fields[at] = skeleton->fields[at - 1];
    skeleton->fields[at] = field;
}

/* A Temporal kind's format (CreateDateTimeFormat's [[TemporalPlainDateFormat]] and the others),
 * made when a value of that kind is formatted: from a style, the style's format, or the nearest
 * with only the fields the kind allows (AdjustDateTimeStyleFormat); else from the components the
 * options set (GetDateTimeFormat). zoned: a ZonedDateTime's toLocaleString, whose defaults add a
 * short zone name. A kind the format leaves nothing to show of is a TypeError. */
typedef struct { const ta_dtf *format; uint8_t kind; bool zoned; } ta_dtf_setup_query;

static bool ta_dtf_temporal_format(ta_tinyscript_executor *state, const ta_dtf_setup_query *query, ta_dtf_setup *out)
{
    const ta_dtf *format = query->format;
    ta_dtf_temporal_kind kind = ta_dtf_temporal_kind_of(query->kind);
    unsigned date_style = (unsigned)ta_dtf_slot(format, TA_DTF_DATE_STYLE), time_style = (unsigned)ta_dtf_slot(format, TA_DTF_TIME_STYLE);
    static const char none[] = "The DateTimeFormat's options leave nothing to format of this Temporal object";
    ta_dtf_skeleton skeleton = {0};
    if (date_style != TA_DTF_UNSET || time_style != TA_DTF_UNSET) {
        bool dated = query->kind == TA_TEMPORAL_PLAIN_DATE || query->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH || query->kind == TA_TEMPORAL_PLAIN_MONTH_DAY;
        if ((dated && date_style == TA_DTF_UNSET) || (query->kind == TA_TEMPORAL_PLAIN_TIME && time_style == TA_DTF_UNSET))
            return ta_language_error(state, TA_ERROR_TYPEERROR, none);
        ta_dtf_skeleton base;
        ta_dtf_parse_skeleton(out->request, &base);
        uint32_t conflicting = 0;
        for (uint32_t i = 0; i < base.count; ++i) {
            ta_dtf_class class = ta_dtf_class_of(base.fields[i].letter);
            if (class != TA_DTF_C_NONE && !(kind.allowed & (1u << class))) conflicting |= 1u << class;
            else ta_dtf_add_field(&skeleton, base.fields[i]);
        }
        if (!conflicting) return true;
        ta_intl_text request = ta_intl_new_text(state), pattern = ta_intl_new_text(state);
        if (conflicting == TA_DTF_M_ZONE) {
            /* A date-time of a time style with a zone: the style's pattern without its zone. */
            ta_dtf_tokens tokens;
            if (!ta_dtf_tokenize(state, out->pattern, &tokens)) return false;
            for (uint32_t i = 0; i < tokens.count; ++i) {
                const ta_dtf_token *token = &tokens.tokens[i];
                if (token->letter && ta_dtf_class_of(token->letter) == TA_DTF_C_ZONE) {
                    while (pattern.length >= 2) {
                        uint32_t last = pattern.data[pattern.length - 2] | (uint32_t)pattern.data[pattern.length - 1] << 8;
                        if (last != ' ' && last != 0xa0 && last != 0x202f) break;
                        pattern.length -= 2;
                    }
                } else ta_intl_append(&pattern, (ta_bytes){out->pattern.data + 2 * token->start, 2 * (size_t)(token->end - token->start)});
            }
            ta_dtf_write_skeleton(&skeleton, &request);
        } else if (query->kind == TA_TEMPORAL_PLAIN_DATE) {
            /* A date of a date and a time style: the date style's own pattern. */
            if (!ta_dtf_copy_text(state, &(ta_dtf_key){out->data, "dateFormat", ta_text(ta_dtf_styles[date_style]), NULL}, &pattern) ||
                !ta_dtf_style_skeleton(state, &(ta_dtf_styled){out->data, date_style, TA_DTF_UNSET, 0}, &request)) return false;
        }
        if (request.failed || pattern.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (pattern.length) {
            out->request = ta_intl_bytes(&request);
            out->pattern = ta_intl_bytes(&pattern);
            return true;
        }
    } else {
        ta_bytes explicit_units, explicit;
        if (!ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_EXPLICIT]}, &explicit_units) || !ta_dtf_ascii(state, explicit_units, &explicit))
            return false;
        uint8_t hour = explicit.data[0];
        ta_dtf_skeleton options;
        ta_dtf_parse_skeleton((ta_bytes){explicit.data + 1, explicit.length - 1}, &options);
        const uint32_t any = TA_DTF_M_WEEKDAY | TA_DTF_M_YEAR | TA_DTF_M_MONTH | TA_DTF_M_DAY | (TA_DTF_M_TIME & ~(1u << TA_DTF_C_AMPM));
        bool any_present = false, need_defaults = true;
        for (uint32_t i = 0; i < options.count; ++i) {
            uint32_t bit = 1u << ta_dtf_class_of(options.fields[i].letter);
            any_present = any_present || (bit & any);
            bool required = (bit & kind.required) != 0;
            need_defaults = need_defaults && !required;
            /* An era goes with a date's format, the hour cycle with a time's (its hour letter). */
            if (kind.all || required || (bit == TA_DTF_M_ERA && (kind.required & TA_DTF_M_YEAR))) ta_dtf_add_ranked(&skeleton, options.fields[i]);
        }
        if (need_defaults) {
            if (any_present && !kind.all) return ta_language_error(state, TA_ERROR_TYPEERROR, none);
            for (const char *letter = kind.defaults; *letter; ++letter) ta_dtf_add_ranked(&skeleton, (ta_dtf_field){*letter == 'j' ? hour : (uint8_t)*letter, 1});
            if (query->zoned) ta_dtf_add_ranked(&skeleton, (ta_dtf_field){'z', 1});
        }
        /* A 24-hour clock shows no day period, as the constructor's formats do. */
        const ta_dtf_field *hours = ta_dtf_find(&skeleton, TA_DTF_C_HOUR24), *period = ta_dtf_find(&skeleton, TA_DTF_C_PERIOD);
        if (hours && period) {
            ta_dtf_skeleton kept = {0};
            for (uint32_t i = 0; i < skeleton.count; ++i)
                if (&skeleton.fields[i] != period) ta_dtf_add_field(&kept, skeleton.fields[i]);
            skeleton = kept;
        }
        out->styled = false;
    }
    ta_bytes decimal;
    ta_intl_text request = ta_intl_new_text(state), pattern = ta_intl_new_text(state);
    ta_dtf_write_skeleton(&skeleton, &request);
    ta_dtf_plan plan;
    if (!ta_intl_symbol(state, &(ta_intl_symbol_key){out->data.data, out->numbering, "decimal"}, &decimal) ||
        !ta_dtf_skeleton_pattern(state, &(ta_dtf_build){out->data, &skeleton, decimal, &pattern, out->styled}, &plan)) return false;
    if (request.failed || pattern.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->request = ta_intl_bytes(&request);
    out->pattern = ta_intl_bytes(&pattern);
    return true;
}

/* The setup for a value of a kind (0: a time value): a Temporal kind's format, and a plain value's
 * zone UTC. */
static bool ta_dtf_setup_of(ta_tinyscript_executor *state, const ta_dtf_setup_query *query, ta_dtf_setup *out)
{
    const ta_dtf *format = query->format;
    ta_bytes name_units;
    if (!ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_PATTERN]}, &out->pattern) ||
        !ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_REQUEST]}, &out->request) || !ta_dtf_ascii(state, out->request, &out->request) ||
        !ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_ZONE_NAME]}, &name_units) ||
        !ta_dtf_ascii(state, name_units, &out->zone_name)) return false;
    out->styled = (unsigned)ta_dtf_slot(format, TA_DTF_DATE_STYLE) != TA_DTF_UNSET || (unsigned)ta_dtf_slot(format, TA_DTF_TIME_STYLE) != TA_DTF_UNSET;
    out->zone = (ta_binary64){.bits = format->slots[TA_DTF_ZONE]};
    out->data = format->data;
    out->utc = false;
    for (size_t i = 0; ta_utc_names[i]; ++i) out->utc = out->utc || ta_equal(out->zone_name, ta_text(ta_utc_names[i]));
    ta_bytes numbering_units, numbering;
    if (!ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_NUMBERING]}, &numbering_units) ||
        !ta_dtf_ascii(state, numbering_units, &numbering)) return false;
    const ta_intl_numbering *system = ta_intl_numbering_of(numbering);
    out->digits = system && !ta_equal(numbering, ta_text("latn")) ? system->digits : NULL;
    out->numbering = numbering;
    if (!query->kind) return true;
    if (query->kind != TA_TEMPORAL_INSTANT) {
        out->zone = ta_pack_value(TA_NUMBER, 0);
        out->utc = true;
    }
    return ta_dtf_temporal_format(state, query, out);
}

/* A time's fields and the context to write them with. */
typedef struct { const ta_dtf_setup *setup; double time; } ta_dtf_moment;

static bool ta_dtf_context_of(ta_tinyscript_executor *state, const ta_dtf_moment *moment, ta_dtf_time *time)
{
    if (!ta_dtf_fields(state, &(ta_dtf_instant){moment->setup->zone, moment->time}, time)) return false;
    uint8_t calendar = moment->setup->data.calendar;
    if (calendar != TA_CALENDAR_ID_GREGORY && calendar != TA_CALENDAR_ID_ISO8601) {
        ta_calendar rules = ta_calendar_rules(state, calendar);
        ta_dtf_in_calendar(&rules, time);
    }
    return true;
}

static const char *const ta_dtf_span_names[TA_INTL_SPAN_TYPE_COUNT] = {
    [TA_INTL_SPAN_LITERAL] = "literal", [TA_INTL_SPAN_ERA] = "era", [TA_INTL_SPAN_YEAR] = "year", [TA_INTL_SPAN_MONTH] = "month",
    [TA_INTL_SPAN_DAY] = "day", [TA_INTL_SPAN_WEEKDAY] = "weekday", [TA_INTL_SPAN_DAY_PERIOD] = "dayPeriod", [TA_INTL_SPAN_HOUR] = "hour",
    [TA_INTL_SPAN_MINUTE] = "minute", [TA_INTL_SPAN_SECOND] = "second", [TA_INTL_SPAN_FRACTIONAL_SECOND] = "fractionalSecond",
    [TA_INTL_SPAN_TIME_ZONE_NAME] = "timeZoneName", [TA_INTL_SPAN_RELATED_YEAR] = "relatedYear", [TA_INTL_SPAN_YEAR_NAME] = "yearName",
};

/* Pushes formatToParts' array: { type, value } for each span, and source in a range. */
static bool ta_dtf_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out, bool range)
{
    static const char *const sources[] = {"shared", "startRange", "endRange"};
    for (uint32_t i = 0; i < out->count; ++i) {
        const ta_intl_span *span = &out->spans[i];
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        const char *names[] = {"type", "value", "source"};
        for (unsigned field = 0; field < (range ? 3u : 2u); ++field) {
            const char *type = ta_dtf_span_names[span->type] ? ta_dtf_span_names[span->type] : "literal";
            bool ok = field == 0 ? ta_ascii_value(state, ta_text(type)) :
                field == 1 ? ta_intl_units_value(state, (ta_bytes){out->units.data + span->start, span->end - span->start}) :
                ta_ascii_value(state, ta_text(sources[span->source]));
            ta_key key;
            if (!ok) return false;
            ta_binary64 value = ta_pop_slot(state);
            if (!ta_ascii_value(state, ta_text(names[field])) || !ta_property_key(state, ta_pop_slot(state), &key) ||
                !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits})) return false;
        }
        if (!ta_push_slot(state, ta_pack_value(TA_RECORD, handle))) return false;
    }
    return ta_intl_array_of(state, out->count);
}

static bool ta_dtf_this(ta_tinyscript_executor *state, ta_binary64 receiver, ta_dtf *format)
{
    const uint64_t *slots = ta_intl_slots(state, receiver, TA_INTL_KIND_DATETIMEFORMAT);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.DateTimeFormat");
    ta_bytes units, name;
    ta_calendar_id calendar = TA_CALENDAR_ID_GREGORY;
    if (!ta_dtf_slot_units(state, (ta_binary64){.bits = slots[TA_DTF_CALENDAR]}, &units) || !ta_dtf_ascii(state, units, &name)) return false;
    (void)ta_calendar_named(name, &calendar);
    *format = (ta_dtf){slots, {(ta_binary64){.bits = slots[TA_DTF_DATA]}, (uint8_t)calendar, (ta_binary64){.bits = slots[TA_DTF_NAMES]}}};
    return true;
}

/* A format call: the DateTimeFormat, the arguments, and whether it gives parts. */
typedef struct { const ta_dtf *format; ta_native_arguments args; bool parts; } ta_dtf_request;

/* One time through a pattern into an output. */
typedef struct { const ta_dtf_setup *setup; ta_bytes pattern; double time; } ta_dtf_job;

static bool ta_dtf_format_into(ta_tinyscript_executor *state, const ta_dtf_job *job, ta_intl_output *out)
{
    ta_dtf_time time;
    if (!ta_dtf_context_of(state, &(ta_dtf_moment){job->setup, job->time}, &time)) return false;
    ta_dtf_context context = {job->setup->data, job->setup->zone_name, job->setup->utc, &time, job->setup->digits, job->setup->zone};
    return ta_dtf_emit_pattern(state, &(ta_dtf_emission){&context, job->pattern, NULL}, out);
}

/* A Temporal value's calendar against the DateTimeFormat's: a year-month's or a month-day's must be
 * it, a date's, a date-time's or a zoned date-time's it or iso8601. */
static bool ta_dtf_calendar_check(ta_tinyscript_executor *state, const ta_dtf *format, const ta_temporal_slots *temporal)
{
    if (!temporal->kind || temporal->kind == TA_TEMPORAL_INSTANT || temporal->kind == TA_TEMPORAL_PLAIN_TIME) return true;
    bool partial = temporal->kind == TA_TEMPORAL_PLAIN_YEAR_MONTH || temporal->kind == TA_TEMPORAL_PLAIN_MONTH_DAY;
    if (!partial && temporal->calendar == TA_CALENDAR_ID_ISO8601) return true;
    ta_bytes calendar;
    if (!ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_CALENDAR]}, &calendar) || !ta_dtf_ascii(state, calendar, &calendar)) return false;
    return ta_equal(calendar, ta_text(ta_calendar_name((ta_calendar_id)temporal->calendar))) ||
        ta_language_error(state, TA_ERROR_RANGEERROR, "The calendar of a Temporal object must be the DateTimeFormat's");
}

/* FormatDateTime or FormatDateTimeToParts of a formattable value; zoned as ta_dtf_setup_query's. */
typedef struct { const ta_dtf *format; const ta_dtf_formattable *x; bool parts, zoned; } ta_dtf_formatting;

static bool ta_dtf_format_value(ta_tinyscript_executor *state, const ta_dtf_formatting *formatting)
{
    ta_dtf_value value;
    ta_dtf_setup setup;
    if (!ta_dtf_handle(state, formatting->x, &value) || !ta_dtf_calendar_check(state, formatting->format, &formatting->x->temporal) ||
        !ta_dtf_setup_of(state, &(ta_dtf_setup_query){formatting->format, value.kind, formatting->zoned}, &setup)) return false;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    if (!ta_dtf_format_into(state, &(ta_dtf_job){&setup, setup.pattern, value.time}, &out)) return false;
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return formatting->parts ? ta_dtf_push_parts(state, &out, false) : ta_intl_units_value(state, ta_intl_bytes(&out.units));
}

static bool ta_dtf_format(ta_tinyscript_executor *state, const ta_dtf_request *request)
{
    ta_binary64 value = request->args.count ? request->args.values[0] : ta_pack_value(TA_VOID, 0);
    /* No date is now: Date.now's clock effect, made on the replay driver's frame and journaled. */
    if (ta_tag_kind(value.bits) == TA_VOID &&
        !ta_replay_invoke(state, &(ta_replay_invocation){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_DATE_NOW), value,
            "Intl.DateTimeFormat reading the clock outside a call it can make again"}, &value)) return false;
    ta_dtf_formattable x;
    return ta_dtf_to_formattable(state, value, &x) && ta_dtf_format_value(state, &(ta_dtf_formatting){request->format, &x, request->parts, false});
}

/* ---- formatRange ---- */

/* An interval pattern ("MMM d – d, y") for two times: the fields before the first repeated one
 * show the start, the rest the end; a field in both halves is the start's or the end's source,
 * one in a single half shared, as is a literal between fields of different sources. */
typedef struct { const ta_dtf_setup *setup; ta_bytes pattern; double start, end; } ta_dtf_interval;

static bool ta_dtf_emit_interval(ta_tinyscript_executor *state, const ta_dtf_interval *interval, ta_intl_output *out)
{
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, interval->pattern, &tokens)) return false;
    uint32_t split = tokens.count, seen = 0, first = 0, second = 0;
    for (uint32_t i = 0; i < tokens.count; ++i) {
        if (!tokens.tokens[i].letter) continue;
        uint32_t bit = 1u << ta_dtf_class_of(tokens.tokens[i].letter);
        if (split == tokens.count && (seen & bit)) split = i;
        seen |= bit;
        if (i < split) first |= bit;
        else second |= bit;
    }
    ta_dtf_time times[2];
    if (!ta_dtf_context_of(state, &(ta_dtf_moment){interval->setup, interval->start}, &times[0]) ||
        !ta_dtf_context_of(state, &(ta_dtf_moment){interval->setup, interval->end}, &times[1])) return false;
    uint8_t *sources = ta_allocate(ta_heap_arena(state), tokens.count + 1, 1);
    if (!sources) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < tokens.count; ++i) {
        uint32_t bit = tokens.tokens[i].letter ? 1u << ta_dtf_class_of(tokens.tokens[i].letter) : 0;
        sources[i] = bit && (first & bit) && (second & bit) ? (i < split ? 1 : 2) : 0;
    }
    for (uint32_t i = 0; i < tokens.count; ++i) {
        uint8_t source = sources[i];
        if (!tokens.tokens[i].letter) {
            uint8_t before = i ? sources[i - 1] : 0, after = i + 1 < tokens.count ? sources[i + 1] : 0;
            source = before == after ? before : 0;
        }
        out->source = source;
        ta_dtf_context context = {interval->setup->data, interval->setup->zone_name, interval->setup->utc, &times[i < split ? 0 : 1], interval->setup->digits,
                                  interval->setup->zone};
        if (!ta_dtf_emit_token(state, &(ta_dtf_emission){&context, interval->pattern, &tokens.tokens[i]}, out)) return false;
    }
    out->source = 0;
    return true;
}

/* A glue or fallback pattern ("{0} – {1}") with each placeholder written by a job; a placeholder
 * without one is the interval, or else the inner pattern (the times' fallback in a date's glue). */
typedef struct ta_dtf_placed {
    const ta_dtf_setup *setup;
    ta_bytes glue;
    const ta_dtf_job *jobs[2];
    const ta_dtf_interval *interval;
    uint8_t sources[2];
    const struct ta_dtf_placed *inner;
} ta_dtf_placed;

static bool ta_dtf_emit_placed(ta_tinyscript_executor *state, const ta_dtf_placed *placed, ta_intl_output *out)
{
    size_t length = placed->glue.length / 2, literal = 0;
    for (size_t i = 0; i < length; ++i) {
        if (ta_dtf_unit(placed->glue, i) != '{' || i + 2 >= length || ta_dtf_unit(placed->glue, i + 2) != '}') continue;
        uint32_t which = ta_dtf_unit(placed->glue, i + 1) - '0';
        if (which > 1) continue;
        ta_intl_text text = ta_intl_new_text(state);
        ta_dtf_literal((ta_bytes){placed->glue.data + 2 * literal, 2 * (i - literal)}, &text);
        out->source = 0;
        ta_intl_emit(out, TA_INTL_SPAN_LITERAL, ta_intl_bytes(&text));
        out->source = placed->sources[which];
        if (placed->jobs[which]) {
            if (!ta_dtf_format_into(state, placed->jobs[which], out)) return false;
        } else if (placed->interval) {
            if (!ta_dtf_emit_interval(state, placed->interval, out)) return false;
        } else if (!ta_dtf_emit_placed(state, placed->inner, out)) return false;
        out->source = 0;
        i += 2;
        literal = i + 1;
    }
    ta_intl_text text = ta_intl_new_text(state);
    ta_dtf_literal((ta_bytes){placed->glue.data + 2 * literal, placed->glue.length - 2 * literal}, &text);
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, ta_intl_bytes(&text));
    return !text.failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* The greatest field in which two times differ (TA_DTF_C_NONE when none), in interval order. */
static ta_dtf_class ta_dtf_difference(const ta_dtf_time *a, const ta_dtf_time *b)
{
    if (a->era != b->era && (!a->era || !b->era || !ta_equal(ta_text(a->era), ta_text(b->era)))) return TA_DTF_C_ERA;
    if (a->year != b->year) return TA_DTF_C_YEAR;
    if (a->code != b->code) return TA_DTF_C_MONTH;
    if (a->day != b->day) return TA_DTF_C_DAY;
    if ((a->hour < 12) != (b->hour < 12)) return TA_DTF_C_AMPM;
    if (a->hour != b->hour) return TA_DTF_C_HOUR12;
    if (a->minute != b->minute) return TA_DTF_C_MINUTE;
    if (a->second != b->second) return TA_DTF_C_SECOND;
    if (a->millisecond != b->millisecond) return TA_DTF_C_FRACTION;
    return TA_DTF_C_NONE;
}

/* The finest field a pattern shows, in interval order. */
static ta_dtf_class ta_dtf_finest(const ta_dtf_tokens *tokens)
{
    ta_dtf_class finest = TA_DTF_C_NONE;
    for (uint32_t i = 0; i < tokens->count; ++i) {
        ta_dtf_class class = ta_dtf_class_of(tokens->tokens[i].letter);
        if (class == TA_DTF_C_WEEKDAY) class = TA_DTF_C_DAY;
        if (class == TA_DTF_C_HOUR24 || class == TA_DTF_C_PERIOD) class = TA_DTF_C_HOUR12;
        if (class == TA_DTF_C_ZONE || class == TA_DTF_C_AMPM) continue;
        if (class > finest) finest = class;
    }
    return finest;
}

/* The interval pattern of a skeleton for the greatest difference, made to show the request; empty
 * when the data has none. */
typedef struct { ta_dtf_data data; ta_bytes skeleton; ta_dtf_class difference; const ta_dtf_skeleton *request; ta_bytes decimal; bool styled; } ta_dtf_interval_query;

static bool ta_dtf_interval_pattern(ta_tinyscript_executor *state, const ta_dtf_interval_query *query, ta_intl_text *out)
{
    if (!query->skeleton.length) return true;
    const char *letter = NULL;
    switch (query->difference) {
        case TA_DTF_C_ERA: letter = "G"; break;
        case TA_DTF_C_YEAR: letter = "y"; break;
        case TA_DTF_C_MONTH: letter = "M"; break;
        case TA_DTF_C_DAY: letter = "d"; break;
        case TA_DTF_C_AMPM: letter = "a"; break;
        case TA_DTF_C_HOUR12: {
            ta_dtf_skeleton skeleton;
            ta_dtf_parse_skeleton(query->skeleton, &skeleton);
            letter = ta_dtf_find(&skeleton, TA_DTF_C_HOUR24) ? "H" : "h";
            break;
        }
        case TA_DTF_C_MINUTE: letter = "m"; break;
        default: return true;
    }
    ta_bytes pattern;
    if (!ta_dtf_keyed(state, &(ta_dtf_key){query->data, "interval", query->skeleton, letter}, &pattern)) return false;
    if (!pattern.length && query->difference == TA_DTF_C_AMPM &&
        !ta_dtf_keyed(state, &(ta_dtf_key){query->data, "interval", query->skeleton, "h"}, &pattern)) return false;
    if (!pattern.length) return true;
    ta_dtf_skeleton skeleton;
    ta_dtf_parse_skeleton(query->skeleton, &skeleton);
    bool exact = ta_dtf_distance(query->request, &skeleton) == 0;
    return ta_dtf_adjust_pattern(state, &(ta_dtf_adjust){pattern, query->request, query->decimal, exact, query->styled}, out);
}

static bool ta_dtf_format_range(ta_tinyscript_executor *state, const ta_dtf_request *request)
{
    const ta_dtf *format = request->format;
    ta_native_arguments args = request->args;
    ta_binary64 start_value = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), end_value = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    if (ta_tag_kind(start_value.bits) == TA_VOID || ta_tag_kind(end_value.bits) == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "startDate and endDate are required in formatRange");
    ta_dtf_formattable x, y;
    if (!ta_dtf_to_formattable(state, start_value, &x) || !ta_dtf_to_formattable(state, end_value, &y)) return false;
    if (x.temporal.kind != y.temporal.kind)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "formatRange's startDate and endDate must be of the same Temporal type");
    ta_dtf_value from, to;
    ta_dtf_setup setup;
    if (!ta_dtf_handle(state, &x, &from) || !ta_dtf_handle(state, &y, &to) || !ta_dtf_calendar_check(state, format, &x.temporal) ||
        !ta_dtf_calendar_check(state, format, &y.temporal) ||
        !ta_dtf_setup_of(state, &(ta_dtf_setup_query){format, from.kind, false}, &setup)) return false;
    double start = from.time, end = to.time;
    ta_dtf_time first, second;
    if (!ta_dtf_context_of(state, &(ta_dtf_moment){&setup, start}, &first) || !ta_dtf_context_of(state, &(ta_dtf_moment){&setup, end}, &second)) return false;
    ta_dtf_tokens tokens;
    if (!ta_dtf_tokenize(state, setup.pattern, &tokens)) return false;
    ta_dtf_class difference = ta_dtf_difference(&first, &second);
    if (difference == TA_DTF_C_AMPM) {
        /* A 24-hour pattern has no a: the hours differ. */
        uint8_t hour = ta_dtf_pattern_hour(state, setup.pattern);
        if (hour == 'H' || hour == 'k') difference = TA_DTF_C_HOUR12;
    }
    ta_dtf_class finest = ta_dtf_finest(&tokens);
    bool styled = setup.styled;
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    ta_dtf_job start_job = {&setup, setup.pattern, start}, end_job = {&setup, setup.pattern, end};
    if (difference == TA_DTF_C_NONE || difference > finest || (difference == TA_DTF_C_AMPM && finest < TA_DTF_C_HOUR12)) {
        if (!ta_dtf_format_into(state, &start_job, &out)) return false;
    } else {
        /* The request's plan: one skeleton, or a date and a time joined. */
        ta_bytes decimal;
        ta_dtf_skeleton skeleton;
        if (!ta_intl_symbol(state, &(ta_intl_symbol_key){setup.data.data, setup.numbering, "decimal"}, &decimal)) return false;
        ta_dtf_parse_skeleton(setup.request, &skeleton);
        ta_intl_text scratch = ta_intl_new_text(state), interval = ta_intl_new_text(state);
        ta_dtf_plan plan;
        if (!ta_dtf_skeleton_pattern(state, &(ta_dtf_build){setup.data, &skeleton, decimal, &scratch, styled}, &plan)) return false;
        const ta_dtf_field *zone = ta_dtf_find(&skeleton, TA_DTF_C_ZONE);
        bool time_only = plan.split && difference > TA_DTF_C_DAY;
        if (!plan.split || time_only) {
            ta_dtf_skeleton part;
            if (time_only) ta_dtf_part_of(&skeleton, ta_dtf_mask(&skeleton) & ~ta_dtf_date_mask, &part);
            if (!ta_dtf_interval_pattern(state, &(ta_dtf_interval_query){setup.data, time_only ? plan.time : plan.skeleton, difference,
                                                                       time_only ? &part : &skeleton, decimal, styled}, &interval)) return false;
            if (interval.length && zone) {
                ta_intl_put_unit(&interval, ' ');
                ta_dtf_put_field(&interval, *zone);
            }
        }
        if (interval.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_dtf_interval job = {&setup, ta_intl_bytes(&interval), start, end};
        if (interval.length && !time_only) {
            if (!ta_dtf_emit_interval(state, &job, &out)) return false;
        } else if (time_only) {
            /* The date once, then the time's interval, joined as the pattern joins them; without an
             * interval for the time (one with seconds), the two times in the fallback pattern. */
            ta_dtf_skeleton date, time;
            ta_dtf_part_of(&skeleton, ta_dtf_mask(&skeleton) & ta_dtf_date_mask, &date);
            ta_dtf_part_of(&skeleton, ta_dtf_mask(&skeleton) & ~ta_dtf_date_mask, &time);
            ta_intl_text date_pattern = ta_intl_new_text(state), time_pattern = ta_intl_new_text(state);
            ta_bytes ignored, glue, fallback;
            if (!ta_dtf_part_pattern(state, &(ta_dtf_build){setup.data, &date, decimal, &date_pattern, styled}, &ignored) ||
                !ta_dtf_part_pattern(state, &(ta_dtf_build){setup.data, &time, decimal, &time_pattern, styled}, &ignored) ||
                !ta_dtf_keyed(state, &(ta_dtf_key){setup.data, "dateTimeFormat", ta_text(ta_dtf_styles[plan.glue_style]), NULL}, &glue) ||
                !ta_dtf_text(state, &(ta_dtf_lookup){setup.data, ta_text("interval.fallback")}, &fallback)) return false;
            ta_dtf_job date_job = {&setup, ta_intl_bytes(&date_pattern), start};
            ta_dtf_job time_start = {&setup, ta_intl_bytes(&time_pattern), start}, time_end = {&setup, ta_intl_bytes(&time_pattern), end};
            ta_dtf_placed times = {&setup, fallback, {&time_start, &time_end}, NULL, {1, 2}, NULL};
            if (!ta_dtf_emit_placed(state, &(ta_dtf_placed){&setup, glue, {NULL, &date_job}, interval.length ? &job : NULL, {0, 0}, &times}, &out))
                return false;
        } else {
            /* Two whole dates: a time-only pattern gets the date's fields when the days differ. */
            if (difference <= TA_DTF_C_DAY && !(ta_dtf_mask(&skeleton) & ta_dtf_date_mask)) {
                ta_dtf_add_field(&skeleton, (ta_dtf_field){'y', 1});
                ta_dtf_add_field(&skeleton, (ta_dtf_field){'M', 1});
                ta_dtf_add_field(&skeleton, (ta_dtf_field){'d', 1});
                ta_intl_text dated = ta_intl_new_text(state);
                if (!ta_dtf_skeleton_pattern(state, &(ta_dtf_build){setup.data, &skeleton, decimal, &dated, styled}, &plan)) return false;
                start_job.pattern = end_job.pattern = ta_intl_bytes(&dated);
            }
            ta_bytes fallback;
            if (!ta_dtf_text(state, &(ta_dtf_lookup){setup.data, ta_text("interval.fallback")}, &fallback)) return false;
            if (!ta_dtf_emit_placed(state, &(ta_dtf_placed){&setup, fallback, {&start_job, &end_job}, NULL, {1, 2}, NULL}, &out)) return false;
        }
    }
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return request->parts ? ta_dtf_push_parts(state, &out, true) : ta_intl_units_value(state, ta_intl_bytes(&out.units));
}

/* ---- resolvedOptions (11.3.7) ---- */

/* A pattern field's component and the option's value (its index, or a fraction's digits). */
static int ta_dtf_component_of(ta_dtf_field field, unsigned *value)
{
    uint32_t count = field.count;
    unsigned text = count == 4 ? 2 : count == 5 ? 0 : 1; /* long, narrow, short */
    unsigned number = count == 2 ? 0 : 1;
    switch (field.letter) {
        case 'E': case 'c': case 'e': *value = text; return TA_DTF_WEEKDAY;
        case 'G': *value = text; return TA_DTF_ERA;
        case 'y': case 'Y': case 'u': *value = number; return TA_DTF_YEAR;
        case 'M': case 'L': *value = count == 1 ? 1 : count == 2 ? 0 : count == 3 ? 3 : count == 4 ? 4 : 2; return TA_DTF_MONTH;
        case 'd': *value = number; return TA_DTF_DAY;
        case 'B': *value = text; return TA_DTF_DAY_PERIOD;
        case 'h': case 'H': case 'K': case 'k': *value = number; return TA_DTF_HOUR;
        case 'm': *value = number; return TA_DTF_MINUTE;
        case 's': *value = number; return TA_DTF_SECOND;
        case 'S': *value = count; return TA_DTF_FRACTION;
        case 'z': *value = count == 4 ? 1 : 0; return TA_DTF_ZONE_NAME_OPTION;
        case 'O': *value = count == 4 ? 3 : 2; return TA_DTF_ZONE_NAME_OPTION;
        case 'v': *value = count == 4 ? 5 : 4; return TA_DTF_ZONE_NAME_OPTION;
        default: return -1;
    }
}

static bool ta_dtf_put_option(ta_tinyscript_executor *state, double handle, const char *name)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_key key;
    return ta_ascii_value(state, ta_text(name)) && ta_property_key(state, ta_pop_slot(state), &key) &&
        ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits});
}

static bool ta_dtf_resolved_options(ta_tinyscript_executor *state, const ta_dtf *format)
{
    ta_bytes pattern;
    ta_dtf_tokens tokens;
    if (!ta_dtf_slot_units(state, (ta_binary64){.bits = format->slots[TA_DTF_PATTERN]}, &pattern) || !ta_dtf_tokenize(state, pattern, &tokens)) return false;
    unsigned values[TA_DTF_COMPONENTS];
    for (unsigned i = 0; i < TA_DTF_COMPONENTS; ++i) values[i] = TA_DTF_UNSET;
    for (uint32_t i = 0; i < tokens.count; ++i) {
        unsigned value;
        int component = tokens.tokens[i].letter ? ta_dtf_component_of((ta_dtf_field){tokens.tokens[i].letter, tokens.tokens[i].count}, &value) : -1;
        if (component >= 0 && values[component] == TA_DTF_UNSET) values[component] = value;
    }
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    unsigned hour_cycle = (unsigned)ta_dtf_slot(format, TA_DTF_HOUR_CYCLE);
    unsigned date_style = (unsigned)ta_dtf_slot(format, TA_DTF_DATE_STYLE), time_style = (unsigned)ta_dtf_slot(format, TA_DTF_TIME_STYLE);
    bool styled = date_style != TA_DTF_UNSET || time_style != TA_DTF_UNSET;
    if (!ta_push_slot(state, (ta_binary64){.bits = format->slots[TA_INTL_SLOT_LOCALE]}) || !ta_dtf_put_option(state, handle, "locale") ||
        !ta_push_slot(state, (ta_binary64){.bits = format->slots[TA_DTF_CALENDAR]}) || !ta_dtf_put_option(state, handle, "calendar") ||
        !ta_push_slot(state, (ta_binary64){.bits = format->slots[TA_DTF_NUMBERING]}) || !ta_dtf_put_option(state, handle, "numberingSystem") ||
        !ta_push_slot(state, (ta_binary64){.bits = format->slots[TA_DTF_ZONE_NAME]}) || !ta_dtf_put_option(state, handle, "timeZone")) return false;
    if (hour_cycle != TA_DTF_UNSET &&
        (!ta_ascii_value(state, ta_text(ta_dtf_hour_cycles[hour_cycle])) || !ta_dtf_put_option(state, handle, "hourCycle") ||
         !ta_push_slot(state, ta_pack_value(TA_BOOLEAN, hour_cycle < 2)) || !ta_dtf_put_option(state, handle, "hour12"))) return false;
    for (unsigned i = 0; !styled && i < TA_DTF_COMPONENTS; ++i) {
        if (values[i] == TA_DTF_UNSET) continue;
        const ta_dtf_component *component = &ta_dtf_components[i];
        bool ok = component->values ? ta_ascii_value(state, ta_text(component->values[values[i]])) : ta_push_slot(state, ta_pack_value(TA_NUMBER, values[i]));
        if (!ok || !ta_dtf_put_option(state, handle, component->name)) return false;
    }
    if (date_style != TA_DTF_UNSET && (!ta_ascii_value(state, ta_text(ta_dtf_styles[date_style])) || !ta_dtf_put_option(state, handle, "dateStyle"))) return false;
    if (time_style != TA_DTF_UNSET && (!ta_ascii_value(state, ta_text(ta_dtf_styles[time_style])) || !ta_dtf_put_option(state, handle, "timeStyle"))) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* Temporal's toLocaleString methods but Duration's: a DateTimeFormat made for the call, with the
 * required and defaults of the receiver's kind, formatting the receiver; a ZonedDateTime is
 * formatted as its Instant, in its own time zone. */
bool ta_intl_date_temporal_string(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    static const struct { uint32_t native; uint8_t kind; ta_intl_dates dates; } methods[] = {
        {TA_NATIVE_TEMPORAL_INSTANT_TOLOCALESTRING, TA_TEMPORAL_INSTANT, TA_INTL_DATES_ALL},
        {TA_NATIVE_TEMPORAL_PLAINDATE_TOLOCALESTRING, TA_TEMPORAL_PLAIN_DATE, TA_INTL_DATES_DATE},
        {TA_NATIVE_TEMPORAL_PLAINDATETIME_TOLOCALESTRING, TA_TEMPORAL_PLAIN_DATE_TIME, TA_INTL_DATES_ALL},
        {TA_NATIVE_TEMPORAL_PLAINMONTHDAY_TOLOCALESTRING, TA_TEMPORAL_PLAIN_MONTH_DAY, TA_INTL_DATES_DATE},
        {TA_NATIVE_TEMPORAL_PLAINTIME_TOLOCALESTRING, TA_TEMPORAL_PLAIN_TIME, TA_INTL_DATES_TIME},
        {TA_NATIVE_TEMPORAL_PLAINYEARMONTH_TOLOCALESTRING, TA_TEMPORAL_PLAIN_YEAR_MONTH, TA_INTL_DATES_DATE},
        {TA_NATIVE_TEMPORAL_ZONEDDATETIME_TOLOCALESTRING, TA_TEMPORAL_ZONED_DATE_TIME, TA_INTL_DATES_ALL},
    };
    uint32_t id = (uint32_t)invocation->method.bits;
    size_t i = 0;
    while (i + 1 < sizeof methods / sizeof methods[0] && methods[i].native != id) ++i;
    const ta_temporal_slots *slots = ta_temporal_at(state, invocation->receiver, methods[i].kind);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "toLocaleString called on an object of another Temporal type");
    ta_dtf_formattable x = {*slots, 0};
    ta_temporal_text zone = {{0}, 0};
    if (x.temporal.kind == TA_TEMPORAL_ZONED_DATE_TIME) {
        ta_format_zone(state, &zone, x.temporal.zone);
        x.temporal.kind = TA_TEMPORAL_INSTANT;
    }
    ta_bytes zone_name = zone.length ? (ta_bytes){(const uint8_t *)zone.characters, zone.length} : (ta_bytes){0};
    ta_intl_call call = {invocation, false, invocation->args, TA_NATIVE_INTL_DATETIMEFORMAT, methods[i].dates, zone_name, NULL};
    if (!ta_intl_date_construct(state, &call)) return false;
    /* The DateTimeFormat stays on the stack while it is used. */
    ta_dtf format;
    /* A zoned date-time's calendar is checked as its own, before it formats as an Instant. */
    if (!ta_dtf_this(state, *ta_stack_at(state, ta_stack_depth(state) - 1), &format) || !ta_dtf_calendar_check(state, &format, slots) ||
        !ta_dtf_format_value(state, &(ta_dtf_formatting){&format, &x, false, zone.length != 0})) return false;
    ta_binary64 result = ta_pop_slot(state);
    ta_pop_slot(state);
    return ta_push_slot(state, result);
}

bool ta_intl_date_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_dtf format;
    if (!ta_dtf_this(state, invocation->receiver, &format)) return false;
    ta_native_arguments args = invocation->args;
    switch (id) {
        case TA_NATIVE_INTL_DATETIMEFORMAT_FORMAT: {
            /* The bound format function, made once per DateTimeFormat. */
            ta_binary64 bound = {.bits = format.slots[TA_DTF_BOUND_FORMAT]};
            if (ta_tag_kind(bound.bits) != TA_VOID) return ta_push_slot(state, bound);
            if (!ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_INTL_DATETIMEFORMAT_BOUNDFORMAT, invocation->receiver, 1})) return false;
            const ta_object *object = ta_object_at(state, ta_unpack_scalar(invocation->receiver), TA_OBJECT_RECORD);
            ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
            ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(list)), ta_unpack_scalar(list));
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            array->elements.values[TA_DTF_BOUND_FORMAT] = ta_stack_at(state, ta_stack_depth(state) - 1)->bits;
            return true;
        }
        case TA_NATIVE_INTL_DATETIMEFORMAT_BOUNDFORMAT: return ta_dtf_format(state, &(ta_dtf_request){&format, args, false});
        case TA_NATIVE_INTL_DATETIMEFORMAT_FORMATTOPARTS: return ta_dtf_format(state, &(ta_dtf_request){&format, args, true});
        case TA_NATIVE_INTL_DATETIMEFORMAT_FORMATRANGE: return ta_dtf_format_range(state, &(ta_dtf_request){&format, args, false});
        case TA_NATIVE_INTL_DATETIMEFORMAT_FORMATRANGETOPARTS: return ta_dtf_format_range(state, &(ta_dtf_request){&format, args, true});
        case TA_NATIVE_INTL_DATETIMEFORMAT_RESOLVEDOPTIONS: return ta_dtf_resolved_options(state, &format);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
