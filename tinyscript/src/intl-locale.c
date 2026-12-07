/* Unicode BCP 47 locale identifiers (UTS 35, 3.2), as ECMA-402 6.2 reads them: the parser and its
 * structural validity, canonicalization with CLDR's aliases (UTS 35, annex C) and likely subtags
 * (UTS 35, 4.4). Freestanding and apart from any executor: memory comes from the caller's arena. */
#include "intl.h"
#include "intl-data.inc"

void ta_intl_put(ta_intl_text *text, uint8_t byte)
{
    ta_intl_append(text, (ta_bytes){&byte, 1});
}

void ta_intl_append(ta_intl_text *text, ta_bytes bytes)
{
    if (text->failed) return;
    if (text->length + bytes.length > text->capacity) {
        uint32_t capacity = text->capacity ? text->capacity : 32;
        while (capacity < text->length + bytes.length) capacity *= 2;
        uint8_t *data = ta_allocate(text->arena, capacity, 1);
        if (!data) {
            text->failed = true;
            return;
        }
        if (text->length) ta_copy(data, text->data, text->length);
        text->data = data;
        text->capacity = capacity;
    }
    if (bytes.length) ta_copy(text->data + text->length, bytes.data, bytes.length);
    text->length += (uint32_t)bytes.length;
}

static bool ta_intl_alnum(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

bool ta_intl_alpha(ta_bytes text)
{
    for (size_t i = 0; i < text.length; ++i)
        if (!(text.data[i] >= 'a' && text.data[i] <= 'z')) return false;
    return text.length > 0;
}

bool ta_intl_digits(ta_bytes text)
{
    for (size_t i = 0; i < text.length; ++i)
        if (!(text.data[i] >= '0' && text.data[i] <= '9')) return false;
    return text.length > 0;
}

/* Lowercase alphanumerics, low to high of them. */
bool ta_intl_subtag(ta_bytes text, uint32_t low, uint32_t high)
{
    if (text.length < low || text.length > high) return false;
    for (size_t i = 0; i < text.length; ++i)
        if (!ta_intl_alnum(text.data[i])) return false;
    return true;
}

int ta_intl_compare(ta_bytes left, ta_bytes right)
{
    size_t count = left.length < right.length ? left.length : right.length;
    for (size_t i = 0; i < count; ++i)
        if (left.data[i] != right.data[i]) return left.data[i] < right.data[i] ? -1 : 1;
    return left.length == right.length ? 0 : left.length < right.length ? -1 : 1;
}

static bool ta_intl_is(ta_bytes text, const char *ascii) { return ta_equal(text, ta_text(ascii)); }

/* unicode_language_subtag, unicode_script_subtag, unicode_region_subtag, unicode_variant_subtag. */
static bool ta_intl_language_subtag(ta_bytes s) { return ta_intl_alpha(s) && (s.length == 2 || s.length == 3 || (s.length >= 5 && s.length <= 8)); }
static bool ta_intl_script_subtag(ta_bytes s) { return s.length == 4 && ta_intl_alpha(s); }
static bool ta_intl_region_subtag(ta_bytes s) { return (s.length == 2 && ta_intl_alpha(s)) || (s.length == 3 && ta_intl_digits(s)); }
static bool ta_intl_variant_subtag(ta_bytes s)
{
    return ta_intl_subtag(s, 5, 8) || (s.length == 4 && s.data[0] >= '0' && s.data[0] <= '9' && ta_intl_subtag(s, 4, 4));
}

/* The tag's subtags, lowercased, read one at a time. */
typedef struct {
    ta_bytes *subtags;
    uint32_t count, next;
} ta_intl_reader;

static ta_bytes ta_intl_peek(const ta_intl_reader *reader)
{
    return reader->next < reader->count ? reader->subtags[reader->next] : (ta_bytes){0};
}

static void *ta_intl_array(ta_arena *arena, uint32_t count, size_t size)
{
    return ta_allocate(arena, (count ? count : 1) * size, _Alignof(ta_bytes));
}

/* unicode_language_id after its language subtag: script, region and variants, without duplicates. */
static ta_intl_tag_status ta_intl_parse_language_id(ta_arena *arena, ta_intl_reader *reader, ta_intl_locale *locale)
{
    locale->language = reader->subtags[reader->next++];
    if (ta_intl_script_subtag(ta_intl_peek(reader))) locale->script = reader->subtags[reader->next++];
    if (ta_intl_region_subtag(ta_intl_peek(reader))) locale->region = reader->subtags[reader->next++];
    locale->variants = ta_intl_array(arena, reader->count - reader->next, sizeof(ta_bytes));
    if (!locale->variants) return TA_INTL_TAG_NO_MEMORY;
    while (ta_intl_variant_subtag(ta_intl_peek(reader))) {
        ta_bytes variant = reader->subtags[reader->next++];
        for (uint32_t i = 0; i < locale->variant_count; ++i)
            if (ta_equal(locale->variants[i], variant)) return TA_INTL_TAG_INVALID;
        locale->variants[locale->variant_count++] = variant;
    }
    return TA_INTL_TAG_OK;
}

/* Joins the subtags first to last - 1 with hyphens, as a view of the tag's own copy: they lie in it
 * in order, one hyphen apart. */
static ta_bytes ta_intl_joined(const ta_intl_reader *reader, uint32_t first, uint32_t last)
{
    if (first == last) return (ta_bytes){0};
    const uint8_t *start = reader->subtags[first].data, *end = reader->subtags[last - 1].data + reader->subtags[last - 1].length;
    return (ta_bytes){start, (size_t)(end - start)};
}

/* A key and its value's subtags (UTS 35: keyword = key (sep type)?; tfield = tkey tvalue). */
static uint32_t ta_intl_value_end(const ta_intl_reader *reader, uint32_t at)
{
    while (at < reader->count && reader->subtags[at].length >= 3) ++at;
    return at;
}

static ta_intl_tag_status ta_intl_parse_unicode(ta_arena *arena, ta_intl_reader *reader, ta_intl_locale *locale)
{
    uint32_t room = reader->count - reader->next;
    locale->attributes = ta_intl_array(arena, room, sizeof(ta_bytes));
    locale->keywords = ta_intl_array(arena, room, sizeof(ta_intl_keyword));
    if (!locale->attributes || !locale->keywords) return TA_INTL_TAG_NO_MEMORY;
    locale->has_unicode = true;
    while (ta_intl_subtag(ta_intl_peek(reader), 3, 8)) locale->attributes[locale->attribute_count++] = reader->subtags[reader->next++];
    while (reader->next < reader->count && reader->subtags[reader->next].length == 2) {
        ta_bytes key = reader->subtags[reader->next++];
        if (!ta_intl_alnum(key.data[0]) || !(key.data[1] >= 'a' && key.data[1] <= 'z')) return TA_INTL_TAG_INVALID;
        uint32_t first = reader->next, last = ta_intl_value_end(reader, first);
        for (uint32_t i = first; i < last; ++i)
            if (!ta_intl_subtag(reader->subtags[i], 3, 8)) return TA_INTL_TAG_INVALID;
        reader->next = last;
        locale->keywords[locale->keyword_count++] = (ta_intl_keyword){key, ta_intl_joined(reader, first, last)};
    }
    return locale->attribute_count || locale->keyword_count ? TA_INTL_TAG_OK : TA_INTL_TAG_INVALID;
}

static ta_intl_tag_status ta_intl_parse_transform(ta_arena *arena, ta_intl_reader *reader, ta_intl_locale *locale)
{
    locale->has_transform = true;
    if (ta_intl_language_subtag(ta_intl_peek(reader))) {
        locale->transform_language = ta_allocate(arena, sizeof *locale->transform_language, _Alignof(ta_intl_locale));
        if (!locale->transform_language) return TA_INTL_TAG_NO_MEMORY;
        ta_zero(locale->transform_language, sizeof *locale->transform_language);
        ta_intl_tag_status status = ta_intl_parse_language_id(arena, reader, locale->transform_language);
        if (status != TA_INTL_TAG_OK) return status;
    }
    locale->transform_fields = ta_intl_array(arena, reader->count - reader->next, sizeof(ta_intl_keyword));
    if (!locale->transform_fields) return TA_INTL_TAG_NO_MEMORY;
    while (reader->next < reader->count && reader->subtags[reader->next].length == 2) {
        ta_bytes key = reader->subtags[reader->next];
        if (!(key.data[0] >= 'a' && key.data[0] <= 'z') || !(key.data[1] >= '0' && key.data[1] <= '9')) return TA_INTL_TAG_INVALID;
        uint32_t first = ++reader->next, last = ta_intl_value_end(reader, first);
        if (first == last) return TA_INTL_TAG_INVALID;
        for (uint32_t i = first; i < last; ++i)
            if (!ta_intl_subtag(reader->subtags[i], 3, 8)) return TA_INTL_TAG_INVALID;
        reader->next = last;
        locale->transform_fields[locale->transform_field_count++] = (ta_intl_keyword){key, ta_intl_joined(reader, first, last)};
    }
    return locale->transform_language || locale->transform_field_count ? TA_INTL_TAG_OK : TA_INTL_TAG_INVALID;
}

ta_intl_tag_status ta_intl_parse(ta_arena *arena, ta_bytes tag, ta_intl_locale *locale)
{
    ta_zero(locale, sizeof *locale);
    if (!tag.length) return TA_INTL_TAG_INVALID;
    uint8_t *copy = ta_allocate(arena, tag.length, 1);
    uint32_t count = 1;
    for (size_t i = 0; i < tag.length; ++i) count += tag.data[i] == '-';
    ta_intl_reader reader = {ta_intl_array(arena, count, sizeof(ta_bytes)), 0, 0};
    if (!copy || !reader.subtags) return TA_INTL_TAG_NO_MEMORY;
    size_t start = 0;
    for (size_t i = 0; i <= tag.length; ++i) {
        if (i < tag.length && tag.data[i] != '-') {
            copy[i] = ta_intl_lower(tag.data[i]);
            if (!ta_intl_alnum(copy[i])) return TA_INTL_TAG_INVALID;
            continue;
        }
        if (i == start || i - start > 8) return TA_INTL_TAG_INVALID;
        if (i < tag.length) copy[i] = '-';
        reader.subtags[reader.count++] = (ta_bytes){copy + start, i - start};
        start = i + 1;
    }
    if (!ta_intl_language_subtag(reader.subtags[0])) return TA_INTL_TAG_INVALID;
    ta_intl_tag_status status = ta_intl_parse_language_id(arena, &reader, locale);
    if (status != TA_INTL_TAG_OK) return status;
    locale->extensions = ta_intl_array(arena, reader.count, sizeof(ta_bytes));
    if (!locale->extensions) return TA_INTL_TAG_NO_MEMORY;
    uint32_t seen[2] = {0};
    while (reader.next < reader.count) {
        ta_bytes singleton = reader.subtags[reader.next];
        if (singleton.length != 1) return TA_INTL_TAG_INVALID;
        uint8_t letter = singleton.data[0];
        if (letter == 'x') {
            if (reader.next + 1 == reader.count) return TA_INTL_TAG_INVALID;
            locale->private_use = ta_intl_joined(&reader, reader.next, reader.count);
            return TA_INTL_TAG_OK;
        }
        uint32_t bit = letter >= 'a' ? (uint32_t)(letter - 'a') + 10 : (uint32_t)(letter - '0');
        if (seen[bit / 32] & (1u << (bit % 32))) return TA_INTL_TAG_INVALID;
        seen[bit / 32] |= 1u << (bit % 32);
        uint32_t first = reader.next++;
        if (letter == 'u') status = ta_intl_parse_unicode(arena, &reader, locale);
        else if (letter == 't') status = ta_intl_parse_transform(arena, &reader, locale);
        else {
            while (ta_intl_subtag(ta_intl_peek(&reader), 2, 8)) ++reader.next;
            status = reader.next > first + 1 ? TA_INTL_TAG_OK : TA_INTL_TAG_INVALID;
            locale->extensions[locale->extension_count++] = ta_intl_joined(&reader, first, reader.next);
        }
        if (status != TA_INTL_TAG_OK) return status;
        if (reader.next < reader.count && reader.subtags[reader.next].length != 1) return TA_INTL_TAG_INVALID;
    }
    return TA_INTL_TAG_OK;
}

/* A table's entry by its from (the tables are sorted, in ASCII order, by the generator). */
static const char *ta_intl_find(const ta_intl_alias *table, size_t count, ta_bytes key)
{
    size_t low = 0, high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        int order = ta_intl_compare(ta_text(table[middle].from), key);
        if (order == 0) return table[middle].to;
        if (order < 0) low = middle + 1;
        else high = middle;
    }
    return NULL;
}

/* A lowercase copy of an ASCII text, in the arena. */
static ta_bytes ta_intl_lowered(ta_arena *arena, ta_bytes text)
{
    uint8_t *copy = ta_allocate(arena, text.length ? text.length : 1, 1);
    if (!copy) return (ta_bytes){0};
    for (size_t i = 0; i < text.length; ++i) copy[i] = ta_intl_lower(text.data[i]);
    return (ta_bytes){copy, text.length};
}

static bool ta_intl_has_variant(const ta_intl_locale *locale, ta_bytes variant)
{
    for (uint32_t i = 0; i < locale->variant_count; ++i)
        if (ta_equal(locale->variants[i], variant)) return true;
    return false;
}

static void ta_intl_remove_variant(ta_intl_locale *locale, ta_bytes variant)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < locale->variant_count; ++i)
        if (!ta_equal(locale->variants[i], variant)) locale->variants[kept++] = locale->variants[i];
    locale->variant_count = kept;
}

/* Each hyphen-separated subtag of text, in turn: *at moves past it. */
static ta_bytes ta_intl_next_subtag(ta_bytes text, size_t *at)
{
    size_t start = *at, end = start;
    while (end < text.length && text.data[end] != '-' && text.data[end] != ' ') ++end;
    *at = end < text.length ? end + 1 : end;
    return (ta_bytes){text.data + start, end - start};
}

/* What a replacement tag adds: its language replaces (when replace_language), its script and region
 * are added when the locale has none, and its variants are added (UTS 35, annex C, step 2). */
typedef struct { const char *replacement; bool replace_language; } ta_intl_replacement;

static ta_intl_tag_status ta_intl_apply(ta_arena *arena, ta_intl_locale *locale, ta_intl_replacement replacement)
{
    ta_bytes text = ta_intl_lowered(arena, ta_text(replacement.replacement));
    if (!text.data) return TA_INTL_TAG_NO_MEMORY;
    size_t at = 0;
    ta_bytes language = ta_intl_next_subtag(text, &at);
    if (replacement.replace_language && !ta_intl_is(language, "und")) locale->language = language;
    while (at < text.length) {
        ta_bytes subtag = ta_intl_next_subtag(text, &at);
        if (ta_intl_script_subtag(subtag)) {
            if (!locale->script.length) locale->script = subtag;
        } else if (ta_intl_region_subtag(subtag)) {
            if (!locale->region.length) locale->region = subtag;
        } else if (!ta_intl_has_variant(locale, subtag)) locale->variants[locale->variant_count++] = subtag;
    }
    return TA_INTL_TAG_OK;
}

/* Whether every variant a rule names is the locale's. */
static bool ta_intl_has_variants(const ta_intl_locale *locale, ta_bytes variants)
{
    size_t at = 0;
    while (at < variants.length)
        if (!ta_intl_has_variant(locale, ta_intl_next_subtag(variants, &at))) return false;
    return true;
}

static ta_intl_tag_status ta_intl_canonical_language_id(ta_arena *arena, ta_intl_locale *locale)
{
    /* The variants grow by at most what a replacement adds; room for that is made once. */
    ta_bytes *variants = ta_intl_array(arena, locale->variant_count + 8, sizeof(ta_bytes));
    if (!variants) return TA_INTL_TAG_NO_MEMORY;
    if (locale->variant_count) ta_copy(variants, locale->variants, locale->variant_count * sizeof *variants);
    locale->variants = variants;
    /* A language with variants, and a sign language by its region. */
    for (size_t i = 0; i < sizeof ta_intl_variant_aliases / sizeof ta_intl_variant_aliases[0]; ++i) {
        const ta_intl_variant_alias *rule = &ta_intl_variant_aliases[i];
        bool any = ta_equal(ta_text(rule->language), ta_text("und"));
        if (!any && !ta_equal(ta_text(rule->language), locale->language)) continue;
        if (!ta_intl_has_variants(locale, ta_text(rule->variants))) continue;
        size_t at = 0;
        ta_bytes names = ta_text(rule->variants);
        while (at < names.length) ta_intl_remove_variant(locale, ta_intl_next_subtag(names, &at));
        ta_intl_tag_status status = ta_intl_apply(arena, locale, (ta_intl_replacement){rule->to, !any});
        if (status != TA_INTL_TAG_OK) return status;
    }
    if (ta_intl_is(locale->language, "sgn") && locale->region.length) {
        uint8_t region[3] = {0};
        for (size_t i = 0; i < locale->region.length; ++i) region[i] = ta_intl_upper(locale->region.data[i]);
        const char *sign = ta_intl_find(ta_intl_sign_aliases, sizeof ta_intl_sign_aliases / sizeof ta_intl_sign_aliases[0],
                                        (ta_bytes){region, locale->region.length});
        if (sign) {
            locale->region = (ta_bytes){0};
            ta_intl_tag_status status = ta_intl_apply(arena, locale, (ta_intl_replacement){sign, true});
            if (status != TA_INTL_TAG_OK) return status;
        }
    }
    const char *language = ta_intl_find(ta_intl_language_aliases, sizeof ta_intl_language_aliases / sizeof ta_intl_language_aliases[0], locale->language);
    if (language) {
        ta_intl_tag_status status = ta_intl_apply(arena, locale, (ta_intl_replacement){language, true});
        if (status != TA_INTL_TAG_OK) return status;
    }
    if (locale->script.length) {
        uint8_t script[4] = {ta_intl_upper(locale->script.data[0]), locale->script.data[1], locale->script.data[2], locale->script.data[3]};
        const char *alias = ta_intl_find(ta_intl_script_aliases, sizeof ta_intl_script_aliases / sizeof ta_intl_script_aliases[0], (ta_bytes){script, 4});
        if (alias && !(locale->script = ta_intl_lowered(arena, ta_text(alias))).data) return TA_INTL_TAG_NO_MEMORY;
    }
    if (locale->region.length) {
        uint8_t region[3] = {0};
        for (size_t i = 0; i < locale->region.length; ++i) region[i] = ta_intl_upper(locale->region.data[i]);
        const char *alias = ta_intl_find(ta_intl_region_aliases, sizeof ta_intl_region_aliases / sizeof ta_intl_region_aliases[0],
                                         (ta_bytes){region, locale->region.length});
        if (alias) {
            /* Several regions: the language's likely region when it is one of them, else the first. */
            ta_bytes choices = ta_text(alias);
            size_t at = 0;
            ta_bytes chosen = ta_intl_next_subtag(choices, &at);
            if (at < choices.length) {
                ta_intl_locale probe = {.language = locale->language, .script = locale->script};
                ta_intl_tag_status status = ta_intl_likely_subtags(arena, &probe, TA_INTL_MAXIMIZE);
                if (status != TA_INTL_TAG_OK) return status;
                for (size_t from = 0; from < choices.length;) {
                    ta_bytes choice = ta_intl_next_subtag(choices, &from);
                    if (probe.region.length == choice.length) {
                        bool same = true;
                        for (size_t i = 0; i < choice.length; ++i) same = same && ta_intl_upper(probe.region.data[i]) == choice.data[i];
                        if (same) chosen = choice;
                    }
                }
            }
            if (!(locale->region = ta_intl_lowered(arena, chosen)).data) return TA_INTL_TAG_NO_MEMORY;
        }
    }
    /* Variants sort in ASCII order (UTS 35, 3.2.1). */
    for (uint32_t i = 1; i < locale->variant_count; ++i)
        for (uint32_t j = i; j > 0 && ta_intl_compare(locale->variants[j - 1], locale->variants[j]) > 0; --j) {
            ta_bytes swap = locale->variants[j];
            locale->variants[j] = locale->variants[j - 1];
            locale->variants[j - 1] = swap;
        }
    return TA_INTL_TAG_OK;
}

/* A u keyword's value aliases (CLDR's bcp47 data): key, alias, canonical value. */
typedef struct { const char *key, *alias, *name; } ta_intl_value_alias;
static const ta_intl_value_alias ta_intl_value_aliases[] = {
    {"ca", "ethiopic-amete-alem", "ethioaa"}, {"ca", "islamicc", "islamic-civil"},
    {"kb", "yes", "true"}, {"kc", "yes", "true"}, {"kh", "yes", "true"}, {"kk", "yes", "true"}, {"kn", "yes", "true"},
    {"ks", "primary", "level1"}, {"ks", "tertiary", "level3"}, {"ms", "imperial", "uksystem"},
    {"rg", "no23", "no50"}, {"rg", "cn11", "cnbj"}, {"rg", "cz10a", "cz110"}, {"rg", "fra", "frges"}, {"rg", "frg", "frges"},
    {"rg", "lud", "lucl"}, {"sd", "no23", "no50"}, {"sd", "cn11", "cnbj"}, {"sd", "cz10a", "cz110"}, {"sd", "fra", "frges"},
    {"sd", "frg", "frges"}, {"sd", "lud", "lucl"},
    {"tz", "cnckg", "cnsha"}, {"tz", "cnhrb", "cnsha"}, {"tz", "cnkhg", "cnurc"}, {"tz", "eire", "iedub"}, {"tz", "est", "papty"},
    {"tz", "gmt0", "gmt"}, {"tz", "uct", "utc"}, {"tz", "zulu", "utc"}, {"tz", "aqams", "nzakl"}, {"tz", "utcw01", "cvrai"},
};

/* A t field's value aliases. */
static const ta_intl_value_alias ta_intl_field_aliases[] = {
    {"m0", "names", "prprname"},
};

static void ta_intl_alias_value(const ta_intl_value_alias *table, size_t count, ta_intl_keyword *keyword)
{
    for (size_t i = 0; i < count; ++i)
        if (ta_equal(keyword->key, ta_text(table[i].key)) && ta_equal(keyword->value, ta_text(table[i].alias))) {
            keyword->value = ta_text(table[i].name);
            return;
        }
}

static void ta_intl_sort_keywords(ta_intl_keyword *keywords, uint32_t count)
{
    for (uint32_t i = 1; i < count; ++i)
        for (uint32_t j = i; j > 0 && ta_intl_compare(keywords[j - 1].key, keywords[j].key) > 0; --j) {
            ta_intl_keyword swap = keywords[j];
            keywords[j] = keywords[j - 1];
            keywords[j - 1] = swap;
        }
}

ta_intl_tag_status ta_intl_canonicalize(ta_arena *arena, ta_intl_locale *locale)
{
    ta_intl_tag_status status = ta_intl_canonical_language_id(arena, locale);
    if (status != TA_INTL_TAG_OK) return status;
    /* Attributes sort and lose their duplicates; keywords keep the first of a key and sort by it;
     * a value is replaced by its canonical name, and "true" is dropped (UTS 35, 3.2.1). */
    for (uint32_t i = 1; i < locale->attribute_count; ++i)
        for (uint32_t j = i; j > 0 && ta_intl_compare(locale->attributes[j - 1], locale->attributes[j]) > 0; --j) {
            ta_bytes swap = locale->attributes[j];
            locale->attributes[j] = locale->attributes[j - 1];
            locale->attributes[j - 1] = swap;
        }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < locale->attribute_count; ++i)
        if (!kept || !ta_equal(locale->attributes[kept - 1], locale->attributes[i])) locale->attributes[kept++] = locale->attributes[i];
    locale->attribute_count = kept;
    kept = 0;
    for (uint32_t i = 0; i < locale->keyword_count; ++i) {
        bool repeated = false;
        for (uint32_t j = 0; j < kept; ++j) repeated = repeated || ta_equal(locale->keywords[j].key, locale->keywords[i].key);
        if (repeated) continue;
        ta_intl_keyword keyword = locale->keywords[i];
        ta_intl_alias_value(ta_intl_value_aliases, sizeof ta_intl_value_aliases / sizeof ta_intl_value_aliases[0], &keyword);
        if (ta_intl_is(keyword.value, "true")) keyword.value = (ta_bytes){0};
        locale->keywords[kept++] = keyword;
    }
    locale->keyword_count = kept;
    ta_intl_sort_keywords(locale->keywords, locale->keyword_count);
    if (locale->transform_language) {
        status = ta_intl_canonical_language_id(arena, locale->transform_language);
        if (status != TA_INTL_TAG_OK) return status;
    }
    for (uint32_t i = 0; i < locale->transform_field_count; ++i)
        ta_intl_alias_value(ta_intl_field_aliases, sizeof ta_intl_field_aliases / sizeof ta_intl_field_aliases[0], &locale->transform_fields[i]);
    ta_intl_sort_keywords(locale->transform_fields, locale->transform_field_count);
    for (uint32_t i = 1; i < locale->extension_count; ++i)
        for (uint32_t j = i; j > 0 && locale->extensions[j - 1].data[0] > locale->extensions[j].data[0]; --j) {
            ta_bytes swap = locale->extensions[j];
            locale->extensions[j] = locale->extensions[j - 1];
            locale->extensions[j - 1] = swap;
        }
    return TA_INTL_TAG_OK;
}

static void ta_intl_write_language_id(ta_intl_text *out, const ta_intl_locale *locale)
{
    ta_intl_append(out, locale->language);
    if (locale->script.length) {
        ta_intl_put(out, '-');
        ta_intl_put(out, ta_intl_upper(locale->script.data[0]));
        ta_intl_append(out, (ta_bytes){locale->script.data + 1, 3});
    }
    if (locale->region.length) {
        ta_intl_put(out, '-');
        for (size_t i = 0; i < locale->region.length; ++i) ta_intl_put(out, ta_intl_upper(locale->region.data[i]));
    }
    for (uint32_t i = 0; i < locale->variant_count; ++i) {
        ta_intl_put(out, '-');
        ta_intl_append(out, locale->variants[i]);
    }
}

static void ta_intl_write_keywords(ta_intl_text *out, const ta_intl_keyword *keywords, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        ta_intl_put(out, '-');
        ta_intl_append(out, keywords[i].key);
        if (keywords[i].value.length) {
            ta_intl_put(out, '-');
            ta_intl_append(out, keywords[i].value);
        }
    }
}

void ta_intl_write_locale(ta_intl_text *out, const ta_intl_write *write)
{
    const ta_intl_locale *locale = write->locale;
    ta_intl_write_language_id(out, locale);
    if (write->base) return;
    /* Extensions in singleton order: the others are sorted already; t and u take their places. */
    uint32_t next = 0;
    for (uint8_t letter = '0'; letter <= 'z'; ++letter) {
        while (next < locale->extension_count && locale->extensions[next].data[0] == letter) {
            ta_intl_put(out, '-');
            ta_intl_append(out, locale->extensions[next++]);
        }
        if (letter == 't' && locale->has_transform) {
            ta_intl_append(out, ta_text("-t"));
            if (locale->transform_language) { /* tlang is written in lowercase (UTS 35, 3.2.1). */
                ta_intl_put(out, '-');
                uint32_t start = out->length;
                ta_intl_write_language_id(out, locale->transform_language);
                for (uint32_t i = start; !out->failed && i < out->length; ++i) out->data[i] = ta_intl_lower(out->data[i]);
            }
            ta_intl_write_keywords(out, locale->transform_fields, locale->transform_field_count);
        }
        if (letter == 'u' && locale->has_unicode) {
            ta_intl_append(out, ta_text("-u"));
            for (uint32_t i = 0; i < locale->attribute_count; ++i) {
                ta_intl_put(out, '-');
                ta_intl_append(out, locale->attributes[i]);
            }
            ta_intl_write_keywords(out, locale->keywords, locale->keyword_count);
        }
    }
    if (locale->private_use.length) {
        ta_intl_put(out, '-');
        ta_intl_append(out, locale->private_use);
    }
}

ta_intl_tag_status ta_intl_canonical_tag(ta_intl_text *out, ta_bytes tag)
{
    ta_intl_locale locale;
    ta_intl_tag_status status = ta_intl_parse(out->arena, tag, &locale);
    if (status == TA_INTL_TAG_OK) status = ta_intl_canonicalize(out->arena, &locale);
    if (status != TA_INTL_TAG_OK) return status;
    ta_intl_write_locale(out, &(ta_intl_write){&locale, false});
    return out->failed ? TA_INTL_TAG_NO_MEMORY : TA_INTL_TAG_OK;
}

bool ta_intl_keyword_value(const ta_intl_locale *locale, const char *key, ta_bytes *value)
{
    for (uint32_t i = 0; i < locale->keyword_count; ++i)
        if (ta_intl_is(locale->keywords[i].key, key)) {
            *value = locale->keywords[i].value;
            return true;
        }
    return false;
}

/* A likely-subtags table's entry for key, written as the tables write it (Titlecase script,
 * uppercase region). */
typedef struct { const ta_intl_alias *table; size_t count; } ta_intl_table;

static const char *ta_intl_likely_find(ta_arena *arena, ta_intl_table table, const ta_intl_locale *key)
{
    ta_intl_text text = {.arena = arena};
    ta_intl_write_language_id(&text, key);
    if (text.failed) return NULL;
    return ta_intl_find(table.table, table.count, ta_intl_bytes(&text));
}

/* Fills what the found likely tag has and the locale lacks; an und language is replaced. The tables
 * write a script in Titlecase and a region in uppercase, so a subtag's case says what it is. */
static ta_intl_tag_status ta_intl_fill_likely(ta_arena *arena, ta_intl_locale *locale, const char *found)
{
    ta_bytes text = ta_text(found);
    size_t at = 0;
    while (at < text.length) {
        ta_bytes subtag = ta_intl_next_subtag(text, &at), lowered = ta_intl_lowered(arena, subtag);
        if (!lowered.data) return TA_INTL_TAG_NO_MEMORY;
        bool upper = subtag.data[0] >= 'A' && subtag.data[0] <= 'Z';
        if (upper && subtag.length == 4) {
            if (!locale->script.length) locale->script = lowered;
        } else if (upper || (subtag.data[0] >= '0' && subtag.data[0] <= '9')) {
            if (!locale->region.length) locale->region = lowered;
        } else if (ta_intl_is(locale->language, "und")) locale->language = lowered;
    }
    return TA_INTL_TAG_OK;
}

/* Add Likely Subtags: the exceptions (language-script-region, language-region, language-script) and,
 * for und, the script and region tables, then the language's own entry (tools/intl-data.mjs runs
 * the same lookups to find the exceptions). */
static ta_intl_tag_status ta_intl_maximize(ta_arena *arena, ta_intl_locale *locale)
{
    static const ta_intl_table pairs = {ta_intl_likely_pairs, sizeof ta_intl_likely_pairs / sizeof ta_intl_likely_pairs[0]};
    static const ta_intl_table scripts = {ta_intl_likely_scripts, sizeof ta_intl_likely_scripts / sizeof ta_intl_likely_scripts[0]};
    static const ta_intl_table regions = {ta_intl_likely_regions, sizeof ta_intl_likely_regions / sizeof ta_intl_likely_regions[0]};
    bool und = ta_intl_is(locale->language, "und");
    const char *found = NULL;
    if (locale->script.length && locale->region.length)
        found = ta_intl_likely_find(arena, pairs, &(ta_intl_locale){.language = locale->language, .script = locale->script, .region = locale->region});
    if (!found && locale->region.length) {
        ta_intl_locale key = {.language = locale->language, .region = locale->region};
        if (und) {
            ta_intl_text text = {.arena = arena};
            ta_intl_write_language_id(&text, &key);
            found = text.failed ? NULL : ta_intl_find(regions.table, regions.count, (ta_bytes){text.data + 4, text.length - 4});
            /* With a script too, the region's entry counts only when it has that script. */
            if (found && locale->script.length) {
                ta_bytes entry = ta_text(found);
                bool same = entry.length >= 4;
                for (size_t i = 0; same && i < 4; ++i) same = ta_intl_lower(entry.data[entry.length - 4 + i]) == locale->script.data[i];
                if (!same) found = NULL;
            }
        } else found = ta_intl_likely_find(arena, pairs, &key);
    }
    if (!found && locale->script.length) {
        ta_intl_locale key = {.language = locale->language, .script = locale->script};
        if (und) {
            ta_intl_text text = {.arena = arena};
            ta_intl_write_language_id(&text, &key);
            found = text.failed ? NULL : ta_intl_find(scripts.table, scripts.count, (ta_bytes){text.data + 4, text.length - 4});
        } else found = ta_intl_likely_find(arena, pairs, &key);
    }
    if (!found && und && locale->script.length && locale->region.length) {
        /* A script the script table lacks: the region's entry, whatever its script. */
        ta_intl_text text = {.arena = arena};
        ta_intl_write_language_id(&text, &(ta_intl_locale){.language = locale->language, .region = locale->region});
        found = text.failed ? NULL : ta_intl_find(regions.table, regions.count, (ta_bytes){text.data + 4, text.length - 4});
    }
    if (!found) found = ta_intl_find(ta_intl_likely_languages, sizeof ta_intl_likely_languages / sizeof ta_intl_likely_languages[0], locale->language);
    return found ? ta_intl_fill_likely(arena, locale, found) : TA_INTL_TAG_OK;
}

ta_intl_tag_status ta_intl_likely_subtags(ta_arena *arena, ta_intl_locale *locale, ta_intl_likely operation)
{
    if (operation == TA_INTL_MAXIMIZE) return ta_intl_maximize(arena, locale);
    ta_intl_locale maximal = {.language = locale->language, .script = locale->script, .region = locale->region};
    ta_intl_tag_status status = ta_intl_maximize(arena, &maximal);
    if (status != TA_INTL_TAG_OK) return status;
    /* The shortest of language, language-region, language-script that maximizes to the same. */
    ta_intl_locale trials[3] = {
        {.language = maximal.language},
        {.language = maximal.language, .region = maximal.region},
        {.language = maximal.language, .script = maximal.script},
    };
    for (unsigned i = 0; i < 3; ++i) {
        ta_intl_locale trial = trials[i];
        status = ta_intl_maximize(arena, &trial);
        if (status != TA_INTL_TAG_OK) return status;
        if (ta_equal(trial.language, maximal.language) && ta_equal(trial.script, maximal.script) && ta_equal(trial.region, maximal.region)) {
            locale->language = trials[i].language;
            locale->script = trials[i].script;
            locale->region = trials[i].region;
            return TA_INTL_TAG_OK;
        }
    }
    locale->language = maximal.language;
    locale->script = maximal.script;
    locale->region = maximal.region;
    return TA_INTL_TAG_OK;
}

const ta_intl_numbering *ta_intl_numbering_of(ta_bytes name)
{
    for (size_t i = 0; i < sizeof ta_intl_numberings / sizeof ta_intl_numberings[0]; ++i)
        if (ta_equal(name, ta_text(ta_intl_numberings[i].name))) return &ta_intl_numberings[i];
    return NULL;
}

const ta_intl_numbering *ta_intl_numbering_at(size_t i)
{
    return i < sizeof ta_intl_numberings / sizeof ta_intl_numberings[0] ? &ta_intl_numberings[i] : NULL;
}
