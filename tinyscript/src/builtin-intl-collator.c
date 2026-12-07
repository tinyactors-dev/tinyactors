/* Intl.Collator (ECMA-402 10): strings compared as CLDR's root collation compares them, without a
 * locale's tailoring: each character a collation element of three weights (its base letter, its
 * accents, its case), compared level by level up to the sensitivity, with punctuation ignorable
 * and digits read as numbers when asked. The ASCII order, the decompositions of precomposed
 * letters and the accents' order come from ICU (src/intl-collation.inc, written by
 * tools/intl-collation-data.mjs); letters of other scripts sort after Latin, by code point. */
#include "intl-builtin.h"
#include "intl-collation.inc"

/* A Collator's slots after the kind and the locale: usage, sensitivity, ignorePunctuation,
 * numeric and caseFirst (indexes of their tables, booleans as 0 and 1), the collation (a String,
 * or undefined for "default"), and the bound compare function, made at its first read. */
enum { TA_COL_USAGE = TA_INTL_SLOT_LOCALE + 1, TA_COL_SENSITIVITY, TA_COL_PUNCTUATION, TA_COL_NUMERIC, TA_COL_CASE_FIRST, TA_COL_COLLATION, TA_COL_BOUND,
       TA_COL_SLOTS };

static const char *const ta_col_usages[] = {"sort", "search", NULL};
static const char *const ta_col_sensitivities[] = {"base", "accent", "case", "variant", NULL};
enum { TA_COL_BASE, TA_COL_ACCENT, TA_COL_CASE, TA_COL_VARIANT };
static const char *const ta_col_case_firsts[] = {"upper", "lower", "false", NULL};
enum { TA_COL_UPPER, TA_COL_LOWER, TA_COL_FALSE };
static const char *const ta_col_matchers[] = {"lookup", "best fit", NULL};

/* ---- Collation elements ---- */

/* Primary weights by group, in root collation's order: variable characters (spaces, punctuation,
 * symbols), digits, Latin letters, then other letters. 0 is an ignorable (a combining mark). */
static const uint32_t ta_col_variable = 0x10000, ta_col_other_symbol = 0x20000, ta_col_digit = 0x40000, ta_col_latin = 0x50000,
                      ta_col_other_letter = 0x60000;
/* Secondary weights: common, then an accent's place in the marks' order; a letter's stroke (ø, đ,
 * ł) after every accent, ð after đ; an expansion's second letter (ß's, æ's) after those. */
enum { TA_COL_COMMON = 1, TA_COL_STROKE = 250, TA_COL_EXPANDED = 260 };
/* A tertiary weight is 1 for uppercase, plus 2 for an expansion's elements. */
enum { TA_COL_TERTIARY_LOWER = 0, TA_COL_TERTIARY_UPPER = 1, TA_COL_TERTIARY_EXPANSION = 2 };

typedef struct { uint32_t primary; uint16_t secondary; uint8_t tertiary; bool variable; } ta_col_element;
typedef struct { ta_col_element *elements; uint32_t count, capacity; bool failed; ta_arena *arena; } ta_col_elements;

static void ta_col_push(ta_col_elements *list, ta_col_element element)
{
    if (list->count == list->capacity) {
        uint32_t capacity = list->capacity ? list->capacity * 2 : 32;
        ta_col_element *elements = ta_allocate(list->arena, capacity * sizeof *elements, _Alignof(ta_col_element));
        if (!elements) { list->failed = true; return; }
        if (list->count) ta_copy(elements, list->elements, list->count * sizeof *elements);
        list->elements = elements;
        list->capacity = capacity;
    }
    list->elements[list->count++] = element;
}

static bool ta_col_mark(uint32_t c)
{
    return (c >= 0x300 && c <= 0x36f) || (c >= 0x1ab0 && c <= 0x1aff) || (c >= 0x1dc0 && c <= 0x1dff) || (c >= 0x20d0 && c <= 0x20ff) ||
        (c >= 0xfe20 && c <= 0xfe2f);
}

static uint16_t ta_col_mark_weight(uint32_t mark)
{
    for (size_t i = 0; i < sizeof ta_collation_mark_order; ++i)
        if (ta_collation_mark_order[i] == mark - 0x300) return (uint16_t)(TA_COL_COMMON + 1 + i);
    return TA_COL_STROKE - 1;
}

static bool ta_col_space(uint32_t c) { return c == 0xa0 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == 0x205f || c == 0x3000 || (c >= 9 && c <= 13); }

/* A letter's lowercase form and whether it was uppercase (the scripts the tables cover). */
static uint32_t ta_col_lower(uint32_t c, bool *upper)
{
    *upper = true;
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f)) return c + 32;
    if (c >= 0x400 && c <= 0x40f) return c + 80;
    if (((c >= 0x100 && c <= 0x137) || (c >= 0x14a && c <= 0x177)) && !(c & 1)) return c + 1;
    if (((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e)) && (c & 1)) return c + 1;
    *upper = false;
    return c;
}

/* The base of a letter with a stroke or another mark Unicode does not decompose. */
static uint32_t ta_col_stroked(uint32_t c)
{
    switch (c) {
        case 0xf8: return 'o';
        case 0x111: case 0xf0: return 'd';
        case 0x127: return 'h';
        case 0x131: return 'i';
        case 0x142: return 'l';
        case 0x167: return 't';
        case 0x180: return 'b';
        case 0x1b6: return 'z';
        default: return 0;
    }
}

static const ta_collation_decomposition *ta_col_decomposition(uint32_t c)
{
    size_t low = 0, high = sizeof ta_collation_decompositions / sizeof ta_collation_decompositions[0];
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_collation_decompositions[middle].letter < c) low = middle + 1;
        else high = middle;
    }
    return low < sizeof ta_collation_decompositions / sizeof ta_collation_decompositions[0] && ta_collation_decompositions[low].letter == c ?
        &ta_collation_decompositions[low] : NULL;
}

/* One code point's elements (an expansion's two, a precomposed letter's base and accent). */
static void ta_col_character(ta_col_elements *list, uint32_t c)
{
    if (ta_col_mark(c)) {
        ta_col_push(list, (ta_col_element){0, ta_col_mark_weight(c), TA_COL_TERTIARY_LOWER, false});
        return;
    }
    const ta_collation_decomposition *decomposition = ta_col_decomposition(c);
    if (decomposition) {
        ta_col_character(list, decomposition->base);
        ta_col_character(list, decomposition->mark);
        return;
    }
    bool upper;
    uint32_t lower = ta_col_lower(c, &upper);
    uint8_t tertiary = upper ? TA_COL_TERTIARY_UPPER : TA_COL_TERTIARY_LOWER;
    static const struct { uint16_t letter; char first, second; bool upper; } expansions[] = {
        {0xdf, 's', 's', false}, {0xe6, 'a', 'e', false}, {0xc6, 'a', 'e', true}, {0x153, 'o', 'e', false}, {0x152, 'o', 'e', true},
        {0xfb01, 'f', 'i', false}, {0xfb02, 'f', 'l', false},
    };
    for (size_t i = 0; i < sizeof expansions / sizeof expansions[0]; ++i) {
        if (expansions[i].letter != c) continue;
        uint8_t weight = (uint8_t)(TA_COL_TERTIARY_EXPANSION + expansions[i].upper);
        ta_col_push(list, (ta_col_element){ta_col_latin + (uint32_t)(expansions[i].first - 'a'), TA_COL_COMMON, weight, false});
        ta_col_push(list, (ta_col_element){ta_col_latin + (uint32_t)(expansions[i].second - 'a'), TA_COL_EXPANDED, weight, false});
        return;
    }
    uint32_t stroked = ta_col_stroked(lower);
    if (stroked) {
        ta_col_push(list, (ta_col_element){ta_col_latin + stroked - 'a', TA_COL_COMMON, tertiary, false});
        ta_col_push(list, (ta_col_element){0, (uint16_t)(lower == 0xf0 ? TA_COL_STROKE + 1 : TA_COL_STROKE), TA_COL_TERTIARY_LOWER, false});
        return;
    }
    ta_col_element element = {0, TA_COL_COMMON, tertiary, false};
    if (lower >= 'a' && lower <= 'z') element.primary = ta_col_latin + lower - 'a';
    else if (lower >= '0' && lower <= '9') element.primary = ta_col_digit + 0x100 + lower - '0';
    else if (lower < 0x80 || ta_col_space(lower)) {
        uint32_t at = 0;
        uint8_t ascii = ta_col_space(lower) ? ' ' : (uint8_t)lower;
        while (ta_collation_ascii_order[at] && (uint8_t)ta_collation_ascii_order[at] != ascii) ++at;
        element.primary = ta_col_variable + at;
        element.variable = true;
    } else if ((lower >= 0xa1 && lower <= 0xbf) || lower == 0xd7 || lower == 0xf7 || (lower >= 0x2010 && lower <= 0x2bff) ||
               (lower >= 0x3001 && lower <= 0x303f) || (lower >= 0xff01 && lower <= 0xff0f)) {
        element.primary = ta_col_other_symbol + lower;
        element.variable = true;
    } else element.primary = ta_col_other_letter + lower;
    ta_col_push(list, element);
}

/* A string's elements; with numeric, a run of digits is one number: its length without leading
 * zeros, then its digits. With German phonebook order (CLDR's de-u-co-phonebk, &AE<<ä), a
 * diaeresis on a, o or u is an e after it, a secondary difference above the spelled-out e. */
typedef struct { ta_bytes units; bool numeric, phonebook; } ta_col_source;

static void ta_col_elements_of(const ta_col_source *source, ta_col_elements *list)
{
    size_t length = source->units.length / 2;
    const uint8_t *data = source->units.data;
    for (size_t i = 0; i < length;) {
        uint32_t c = data[2 * i] | (uint32_t)data[2 * i + 1] << 8;
        ++i;
        if (c >= 0xd800 && c < 0xdc00 && i < length) {
            uint32_t low = data[2 * i] | (uint32_t)data[2 * i + 1] << 8;
            if (low >= 0xdc00 && low < 0xe000) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            }
        }
        if (source->numeric && c >= '0' && c <= '9') {
            size_t start = i - 1, end = start;
            while (end < length && data[2 * end + 1] == 0 && data[2 * end] >= '0' && data[2 * end] <= '9') ++end;
            size_t first = start;
            while (first + 1 < end && data[2 * first] == '0') ++first;
            ta_col_push(list, (ta_col_element){ta_col_digit + (uint32_t)(end - first < 0xff ? end - first : 0xff), TA_COL_COMMON, TA_COL_TERTIARY_LOWER, false});
            for (size_t d = first; d < end; ++d)
                ta_col_push(list, (ta_col_element){ta_col_digit + 0x100 + (uint32_t)(data[2 * d] - '0'), TA_COL_COMMON, TA_COL_TERTIARY_LOWER, false});
            i = end;
            continue;
        }
        uint32_t last = list->count ? list->elements[list->count - 1].primary - ta_col_latin + 'a' : 0;
        if (source->phonebook && c == 0x308 && (last == 'a' || last == 'o' || last == 'u')) {
            ta_col_push(list, (ta_col_element){ta_col_latin + 'e' - 'a', TA_COL_EXPANDED, TA_COL_TERTIARY_LOWER, false});
            continue;
        }
        ta_col_character(list, c);
    }
}

/* ---- Comparison ---- */

/* What to compare by: the sensitivity, caseFirst, ignorePunctuation and numeric. */
typedef struct { unsigned sensitivity, case_first; bool punctuation, numeric, phonebook; } ta_col_rules;
typedef struct { const ta_col_elements *left, *right; const ta_col_rules *rules; } ta_col_pair;

/* One level of two element lists: the first difference, skipping what the level ignores. */
static int ta_col_level(const ta_col_pair *pair, unsigned level)
{
    const ta_col_elements *left = pair->left, *right = pair->right;
    uint32_t i = 0, j = 0;
    for (;;) {
        while (i < left->count && ((pair->rules->punctuation && left->elements[i].variable) || (level != 2 && !left->elements[i].primary))) ++i;
        while (j < right->count && ((pair->rules->punctuation && right->elements[j].variable) || (level != 2 && !right->elements[j].primary))) ++j;
        if (i == left->count || j == right->count) return (i < left->count) - (j < right->count);
        const ta_col_element *a = &left->elements[i++], *b = &right->elements[j++];
        uint32_t x, y;
        if (level == 1) x = a->primary, y = b->primary;
        else if (level == 2) x = a->secondary, y = b->secondary;
        else {
            /* Case: with caseFirst "upper" an uppercase letter first; with sensitivity "case",
             * the case alone. */
            x = a->tertiary, y = b->tertiary;
            if (pair->rules->case_first == TA_COL_UPPER) x ^= TA_COL_TERTIARY_UPPER, y ^= TA_COL_TERTIARY_UPPER;
            if (pair->rules->sensitivity == TA_COL_CASE) x &= TA_COL_TERTIARY_UPPER, y &= TA_COL_TERTIARY_UPPER;
        }
        if (x != y) return x < y ? -1 : 1;
    }
}

/* Two strings compared (CompareStrings, 10.3.3.1): -1, 0 or 1. */
typedef struct { const ta_col_rules *rules; ta_bytes left, right; } ta_col_job;

static bool ta_col_compare(ta_tinyscript_executor *state, const ta_col_job *job, int *result)
{
    const ta_col_rules *rules = job->rules;
    ta_col_elements left = {.arena = ta_heap_arena(state)}, right = {.arena = ta_heap_arena(state)};
    ta_col_elements_of(&(ta_col_source){job->left, rules->numeric, rules->phonebook}, &left);
    ta_col_elements_of(&(ta_col_source){job->right, rules->numeric, rules->phonebook}, &right);
    if (left.failed || right.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_col_pair pair = {&left, &right, rules};
    *result = ta_col_level(&pair, 1);
    if (!*result && (rules->sensitivity == TA_COL_ACCENT || rules->sensitivity == TA_COL_VARIANT)) *result = ta_col_level(&pair, 2);
    if (!*result && (rules->sensitivity == TA_COL_CASE || rules->sensitivity == TA_COL_VARIANT)) *result = ta_col_level(&pair, 3);
    return true;
}

/* ---- The constructor and the methods ---- */

/* GetOption for a boolean option: -1 when absent, else 0 or 1. */
static bool ta_col_boolean(ta_tinyscript_executor *state, const ta_intl_option *option, int *value)
{
    ta_binary64 raw;
    *value = -1;
    if (!ta_intl_get(state, option, &raw)) return false;
    if (ta_tag_kind(raw.bits) == TA_VOID) return true;
    if (!ta_push_slot(state, raw) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *value = ta_pop(state) != 0;
    return true;
}

/* ResolveLocale's u extension keywords for a Collator (10.2.3, relevant keys co, kf and kn): a
 * keyword of the matched tag sets the collation, numeric or caseFirst when its option is absent
 * (-1, TA_COL_ABSENT, or an empty collation) and stays in the locale when the option, if any,
 * agrees with it. A collation, from the keyword or the option, counts only when the locale's
 * language has it; it is left empty for "default". */
enum { TA_COL_ABSENT = TA_COL_FALSE + 1 };
typedef struct { ta_bytes tag, locale; int *numeric; unsigned *case_first; ta_bytes *collation; } ta_col_keywords;
static bool ta_col_locale(ta_tinyscript_executor *state, const ta_col_keywords *keywords, ta_intl_text *out)
{
    ta_intl_append(out, keywords->locale);
    ta_intl_locale locale = {0};
    ta_bytes value;
    if (keywords->tag.length) {
        ta_intl_tag_status status = ta_intl_parse(ta_heap_arena(state), keywords->tag, &locale);
        if (status == TA_INTL_TAG_NO_MEMORY) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    bool extension = false;
    ta_bytes language = keywords->locale;
    for (size_t i = 0; i < language.length; ++i)
        if (language.data[i] == '-') language.length = i;
    ta_bytes option = *keywords->collation;
    if (option.length && !ta_intl_collation_supported(language, option)) option.length = 0;
    *keywords->collation = option;
    if (ta_intl_keyword_value(&locale, "co", &value) && value.length && ta_intl_collation_supported(language, value) &&
        (!option.length || ta_equal(option, value))) {
        *keywords->collation = value;
        ta_intl_append(out, ta_text("-u-co-"));
        ta_intl_append(out, value);
        extension = true;
    }
    if (ta_intl_keyword_value(&locale, "kf", &value)) {
        unsigned found = TA_COL_ABSENT;
        for (unsigned i = 0; ta_col_case_firsts[i]; ++i)
            if (ta_equal(value, ta_text(ta_col_case_firsts[i]))) found = i;
        if (found != TA_COL_ABSENT && (*keywords->case_first == TA_COL_ABSENT || *keywords->case_first == found)) {
            *keywords->case_first = found;
            ta_intl_append(out, extension ? ta_text("-kf-") : ta_text("-u-kf-"));
            ta_intl_append(out, value);
            extension = true;
        }
    }
    if (ta_intl_keyword_value(&locale, "kn", &value)) {
        int found = !value.length || ta_equal(value, ta_text("true")) ? 1 : ta_equal(value, ta_text("false")) ? 0 : -1;
        if (found >= 0 && (*keywords->numeric < 0 || *keywords->numeric == found)) {
            *keywords->numeric = found;
            ta_intl_append(out, extension ? ta_text("-kn") : ta_text("-u-kn"));
            if (!found) ta_intl_append(out, ta_text("-false"));
        }
    }
    if (*keywords->case_first == TA_COL_ABSENT) *keywords->case_first = TA_COL_FALSE;
    return !out->failed || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* new Intl.Collator(locales, options) (10.1.1, InitializeCollator). */
bool ta_intl_collator_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher, collation;
    unsigned usage, case_first, sensitivity;
    int numeric, punctuation;
    if (!ta_intl_options_object(state, &options, true) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "usage", ta_col_usages}, 0}, &usage) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_col_matchers}, &matcher) ||
        !ta_intl_type_option(state, &(ta_intl_option){options, "collation", NULL}, &collation) ||
        !ta_col_boolean(state, &(ta_intl_option){options, "numeric", NULL}, &numeric) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "caseFirst", ta_col_case_firsts}, TA_COL_ABSENT}, &case_first))
        return false;
    ta_intl_resolved resolved;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "sensitivity", ta_col_sensitivities}, TA_COL_VARIANT}, &sensitivity) ||
        !ta_col_boolean(state, &(ta_intl_option){options, "ignorePunctuation", NULL}, &punctuation)) return false;
    /* CLDR tailors only Thai to ignore punctuation by default ([alternate shifted]). */
    ta_bytes base = resolved.locale;
    if (punctuation < 0) punctuation = base.length >= 2 && base.data[0] == 't' && base.data[1] == 'h' && (base.length == 2 || base.data[2] == '-');
    ta_intl_text locale = ta_intl_new_text(state), name = ta_intl_new_text(state);
    if (ta_tag_kind(collation.bits) != TA_VOID && !ta_intl_option_text(state, collation, &name)) return false;
    ta_bytes chosen = ta_intl_bytes(&name);
    if (!ta_col_locale(state, &(ta_col_keywords){resolved.tag, resolved.locale, &numeric, &case_first, &chosen}, &locale)) return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_COLLATOR)) || !ta_ascii_value(state, ta_intl_bytes(&locale)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, usage)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, sensitivity)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, punctuation == 1)) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, numeric == 1)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, case_first)) ||
        !(chosen.length ? ta_ascii_value(state, chosen) : ta_push_slot(state, ta_pack_value(TA_VOID, 0))) ||
        !ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return false;
    return ta_intl_object(state, prototype, TA_COL_SLOTS);
}

static unsigned ta_col_slot(const uint64_t *slots, unsigned slot) { return (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[slot]}); }

/* A value made a String's units (ToString) in NFD, so that canonically equivalent strings compare
 * equal, copied into the heap arena. */
static bool ta_col_units(ta_tinyscript_executor *state, ta_binary64 value, ta_bytes *units)
{
    ta_binary64 string;
    ta_string_view view;
    if (!ta_intl_to_string(state, value, &string) || !ta_ascii_value(state, ta_text("NFD"))) return false;
    ta_binary64 form = ta_pop_slot(state);
    if (!ta_invoke_text_method(state, &(ta_method_call){TA_NATIVE_PROTO_STRING_NORMALIZE, string, form, ta_pack_value(TA_VOID, 0)})) return false;
    string = ta_pop_slot(state);
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_intl_text copy = ta_intl_new_text(state);
    ta_intl_append(&copy, view.units);
    if (copy.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *units = ta_intl_bytes(&copy);
    return true;
}

static bool ta_col_resolved_options(ta_tinyscript_executor *state, const uint64_t *slots)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    typedef struct { const char *name; unsigned slot; const char *const *values; } ta_col_field;
    static const ta_col_field fields[] = {
        {"locale", TA_INTL_SLOT_LOCALE, NULL}, {"usage", TA_COL_USAGE, ta_col_usages}, {"sensitivity", TA_COL_SENSITIVITY, ta_col_sensitivities},
        {"ignorePunctuation", TA_COL_PUNCTUATION, NULL}, {"collation", TA_COL_COLLATION, NULL}, {"numeric", TA_COL_NUMERIC, NULL},
        {"caseFirst", TA_COL_CASE_FIRST, ta_col_case_firsts},
    };
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        const ta_col_field *field = &fields[i];
        bool ok;
        if (field->slot == TA_INTL_SLOT_LOCALE) ok = ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]});
        else if (field->slot == TA_COL_COLLATION)
            ok = ta_tag_kind(slots[TA_COL_COLLATION]) == TA_VOID ? ta_ascii_value(state, ta_text("default")) :
                                                                   ta_push_slot(state, (ta_binary64){.bits = slots[TA_COL_COLLATION]});
        else if (field->values) ok = ta_ascii_value(state, ta_text(field->values[ta_col_slot(slots, field->slot)]));
        else ok = ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_col_slot(slots, field->slot)));
        ta_key key;
        if (!ok) return false;
        ta_binary64 value = ta_pop_slot(state);
        if (!ta_ascii_value(state, ta_text(field->name)) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = value.bits})) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_intl_collator_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_COLLATOR);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.Collator");
    ta_native_arguments args = invocation->args;
    switch (id) {
        case TA_NATIVE_INTL_COLLATOR_COMPARE: {
            /* The bound compare function, made once per Collator. */
            ta_binary64 bound = {.bits = slots[TA_COL_BOUND]};
            if (ta_tag_kind(bound.bits) != TA_VOID) return ta_push_slot(state, bound);
            if (!ta_make_promise_closure(state, &(ta_promise_closure){TA_NATIVE_INTL_COLLATOR_BOUNDCOMPARE, invocation->receiver, 2})) return false;
            const ta_object *object = ta_object_at(state, ta_unpack_scalar(invocation->receiver), TA_OBJECT_RECORD);
            ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
            ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(list)), ta_unpack_scalar(list));
            if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            array->elements.values[TA_COL_BOUND] = ta_stack_at(state, ta_stack_depth(state) - 1)->bits;
            return true;
        }
        case TA_NATIVE_INTL_COLLATOR_BOUNDCOMPARE: {
            ta_bytes left, right;
            if (!ta_col_units(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &left) ||
                !ta_col_units(state, args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), &right)) return false;
            ta_col_rules rules = {ta_col_slot(slots, TA_COL_SENSITIVITY), ta_col_slot(slots, TA_COL_CASE_FIRST),
                                  ta_col_slot(slots, TA_COL_PUNCTUATION) != 0, ta_col_slot(slots, TA_COL_NUMERIC) != 0, false};
            if (ta_tag_kind(slots[TA_COL_COLLATION]) != TA_VOID) {
                ta_intl_text name = ta_intl_new_text(state);
                if (!ta_intl_ascii(state, (ta_binary64){.bits = slots[TA_COL_COLLATION]}, &name)) return false;
                rules.phonebook = ta_equal(ta_intl_bytes(&name), ta_text("phonebk"));
            }
            /* CLDR's German search collation tailors the umlauts as phonebook order does (&AE<<ä). */
            if (ta_col_slot(slots, TA_COL_USAGE) == 1) {
                ta_intl_text locale = ta_intl_new_text(state);
                if (!ta_intl_ascii(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}, &locale)) return false;
                ta_bytes tag = ta_intl_bytes(&locale);
                rules.phonebook = rules.phonebook || (tag.length >= 2 && tag.data[0] == 'd' && tag.data[1] == 'e' && (tag.length == 2 || tag.data[2] == '-'));
            }
            int result;
            return ta_col_compare(state, &(ta_col_job){&rules, left, right}, &result) && ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
        }
        case TA_NATIVE_INTL_COLLATOR_RESOLVEDOPTIONS: return ta_col_resolved_options(state, slots);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
