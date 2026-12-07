/* ECMA-402's locale identifiers (intl-locale.c), apart from any executor: Unicode BCP 47 locale
 * identifiers parsed, checked for structural validity (UTS 35, 3.2) and canonicalized (UTS 35,
 * 3.2.1 and annex C), with CLDR's aliases and likely subtags compiled in (intl-data.inc). The
 * executor's side, the Intl objects, is builtin-intl.c. */
#ifndef TA_INTL_H
#define TA_INTL_H

#include "internal.h"

/* A code and what replaces it, or what it maximizes to (intl-data.inc). */
typedef struct { const char *from, *to; } ta_intl_alias;
/* A language (or "und", for any) with one or more variants, and the tag that replaces them. */
typedef struct { const char *language, *variants, *to; } ta_intl_variant_alias;
/* A numbering system with ten digits: its name and its digits 0 to 9, as code points. */
typedef struct { const char *name; uint32_t digits[10]; } ta_intl_numbering;
/* The numbering system of a name, or NULL; and the i-th one, or NULL past the last. */
const ta_intl_numbering *ta_intl_numbering_of(ta_bytes name);
const ta_intl_numbering *ta_intl_numbering_at(size_t i);

/* ASCII text that grows in an arena; a failed allocation sets failed and keeps what was written. */
typedef struct {
    ta_arena *arena;
    uint8_t *data;
    uint32_t length, capacity;
    bool failed;
} ta_intl_text;

void ta_intl_put(ta_intl_text *text, uint8_t byte);
void ta_intl_append(ta_intl_text *text, ta_bytes bytes);
static inline ta_bytes ta_intl_bytes(const ta_intl_text *text) { return (ta_bytes){text->data, text->length}; }

typedef enum { TA_INTL_TAG_OK, TA_INTL_TAG_INVALID, TA_INTL_TAG_NO_MEMORY } ta_intl_tag_status;

/* The subtags of a parsed identifier, lowercase, each a view of the parse's own copy. The u
 * extension is kept apart (its attributes, then its keywords as key and value, a value's subtags
 * joined by hyphens, empty for none); the other extensions, the t extension included, are kept
 * whole from their singleton on, and private use from its x on. */
typedef struct { ta_bytes key, value; } ta_intl_keyword;
typedef struct ta_intl_locale ta_intl_locale;
struct ta_intl_locale {
    ta_bytes language, script, region;
    ta_bytes *variants;
    uint32_t variant_count;
    ta_bytes *attributes;
    uint32_t attribute_count;
    ta_intl_keyword *keywords;
    uint32_t keyword_count;
    bool has_unicode, has_transform;
    ta_intl_locale *transform_language; /* The t extension's tlang, or NULL. */
    ta_intl_keyword *transform_fields;
    uint32_t transform_field_count;
    ta_bytes *extensions; /* Other extensions, "a-..." whole, in the order met; sorted on output. */
    uint32_t extension_count;
    ta_bytes private_use; /* "x-...", or empty. */
};

/* Parses tag into locale, its views in the arena: INVALID unless tag is a structurally valid
 * language tag (ECMA-402 6.2.1, IsStructurallyValidLanguageTag). */
ta_intl_tag_status ta_intl_parse(ta_arena *arena, ta_bytes tag, ta_intl_locale *locale);
/* Replaces the aliases of a parsed identifier's language, script, region and variants, and of its u
 * extension's values, and orders its variants, attributes and keywords (UTS 35, annex C): what
 * CanonicalizeUnicodeLocaleId does before it writes. */
ta_intl_tag_status ta_intl_canonicalize(ta_arena *arena, ta_intl_locale *locale);
/* Writes a locale in canonical form (case and order); with base set, only its unicode_language_id. */
typedef struct { const ta_intl_locale *locale; bool base; } ta_intl_write;
void ta_intl_write_locale(ta_intl_text *out, const ta_intl_write *write);
/* Parses and canonicalizes tag into out (ECMA-402 6.2.3, CanonicalizeUnicodeLocaleId). */
ta_intl_tag_status ta_intl_canonical_tag(ta_intl_text *out, ta_bytes tag);
/* Add Likely Subtags and Remove Likely Subtags (UTS 35, 4.4) on a canonical locale's language, script
 * and region; the rest stays. */
typedef enum { TA_INTL_MAXIMIZE, TA_INTL_MINIMIZE } ta_intl_likely;
ta_intl_tag_status ta_intl_likely_subtags(ta_arena *arena, ta_intl_locale *locale, ta_intl_likely operation);
/* Whether text matches a subtag grammar: alphanum{low,high} (type is 0), alpha (1) or digits (2). */
bool ta_intl_subtag(ta_bytes text, uint32_t low, uint32_t high);
bool ta_intl_alpha(ta_bytes text);
bool ta_intl_digits(ta_bytes text);
/* The ASCII lowercase of a byte. */
static inline uint8_t ta_intl_lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }
static inline uint8_t ta_intl_upper(uint8_t c) { return c >= 'a' && c <= 'z' ? (uint8_t)(c - 32) : c; }
/* ASCII text compared: <0, 0, >0. */
int ta_intl_compare(ta_bytes left, ta_bytes right);
/* A u extension keyword's value in a parsed locale, or false. */
bool ta_intl_keyword_value(const ta_intl_locale *locale, const char *key, ta_bytes *value);

/* ---- Text segmentation (intl-segment.c) ---- */

/* UAX #29's boundaries in UTF-16 text (units little-endian, as a String's storage holds them):
 * the boundary after the one at from (the text's length at its end), the boundary at or before
 * at (the start of the segment holding it), and whether a word segment is word-like (it has a
 * letter, a digit, kana or an ideograph). */
typedef enum { TA_SEGMENT_GRAPHEME, TA_SEGMENT_WORD, TA_SEGMENT_SENTENCE } ta_segment_granularity;
typedef struct { ta_bytes units; ta_segment_granularity granularity; } ta_segment_text;
uint32_t ta_segment_next(const ta_segment_text *text, uint32_t from);
uint32_t ta_segment_start(const ta_segment_text *text, uint32_t at);
bool ta_segment_word_like(const ta_segment_text *text, uint32_t start, uint32_t end);

/* ---- Numbers (intl-number.c) ---- */

/* Appends a UTF-16 unit, little-endian, as a String's storage holds it. */
void ta_intl_put_unit(ta_intl_text *text, uint32_t unit);

/* A decimal: 0.d1d2...dn × 10^exponent, its digits ASCII with no leading or trailing zero (none for
 * zero); or NaN or an infinity. */
typedef enum { TA_INTL_FINITE, TA_INTL_NAN, TA_INTL_INFINITE } ta_intl_special;
typedef struct {
    const uint8_t *digits;
    int32_t count, exponent;
    bool negative;
    ta_intl_special special;
} ta_intl_decimal;
/* Reads a decimal numeral, [-+]digits[.digits][(e|E)[-+]digits] or [-+]Infinity or NaN, as
 * Number::toString, BigInt's toString and a decimal StringNumericLiteral write them; false for any
 * other text or when the arena is full (out->digits NULL). */
bool ta_intl_decimal_read(ta_arena *arena, ta_bytes numeral, ta_intl_decimal *out);

/* FormatNumericToString's options (ECMA-402 15.5.3): the rounding type and mode, the digit counts,
 * the rounding increment (1 for none) and trailingZeroDisplay's stripIfInteger. */
typedef enum {
    TA_INTL_ROUND_CEIL, TA_INTL_ROUND_FLOOR, TA_INTL_ROUND_EXPAND, TA_INTL_ROUND_TRUNC, TA_INTL_ROUND_HALF_CEIL,
    TA_INTL_ROUND_HALF_FLOOR, TA_INTL_ROUND_HALF_EXPAND, TA_INTL_ROUND_HALF_TRUNC, TA_INTL_ROUND_HALF_EVEN
} ta_intl_rounding_mode;
typedef enum { TA_INTL_ROUND_FRACTION, TA_INTL_ROUND_SIGNIFICANT, TA_INTL_ROUND_MORE, TA_INTL_ROUND_LESS } ta_intl_rounding_type;
typedef struct {
    uint8_t type, mode, min_integer, min_fraction, max_fraction, min_significant, max_significant;
    bool strip_if_integer;
    uint16_t increment;
} ta_intl_rounding;
/* A rounded value's digits, ASCII, in the arena: its integer part (at least min_integer digits) and
 * its fraction part (empty for none). */
typedef struct { ta_bytes integer, fraction; } ta_intl_rounded;
typedef struct { const ta_intl_decimal *value; const ta_intl_rounding *rounding; } ta_intl_round_input;
/* Rounds a finite decimal's magnitude; false when the arena is full. */
bool ta_intl_round(ta_arena *arena, const ta_intl_round_input *input, ta_intl_rounded *out);
bool ta_intl_rounded_zero(const ta_intl_rounded *rounded);

/* A CLDR number pattern read (UTS 35, part 3, 3.2): the affixes of its positive subpattern and of
 * its negative one when it has one, views of its units; its grouping sizes (0 for none); whether
 * it has an exponent; the zeros of its integer part (a compact pattern's "000K" has three). */
typedef struct {
    ta_bytes prefix, suffix, negative_prefix, negative_suffix;
    uint8_t primary, secondary, zeros;
    bool negative, exponent;
} ta_intl_pattern;
void ta_intl_pattern_read(ta_bytes units, ta_intl_pattern *out);

/* A formatted value as spans of UTF-16 units: each span a part's type (formatToParts' type) and its
 * units in the output, and its source in a range (0 shared, 1 start, 2 end). */
typedef enum {
    TA_INTL_SPAN_LITERAL, TA_INTL_SPAN_INTEGER, TA_INTL_SPAN_GROUP, TA_INTL_SPAN_DECIMAL, TA_INTL_SPAN_FRACTION, TA_INTL_SPAN_MINUS,
    TA_INTL_SPAN_PLUS, TA_INTL_SPAN_PERCENT, TA_INTL_SPAN_CURRENCY, TA_INTL_SPAN_NAN, TA_INTL_SPAN_INFINITY, TA_INTL_SPAN_COMPACT,
    TA_INTL_SPAN_EXPONENT_SEPARATOR, TA_INTL_SPAN_EXPONENT_MINUS, TA_INTL_SPAN_EXPONENT_INTEGER, TA_INTL_SPAN_UNIT,
    TA_INTL_SPAN_APPROXIMATELY,
    /* A date's (DateTimeFormat). */
    TA_INTL_SPAN_ERA, TA_INTL_SPAN_YEAR, TA_INTL_SPAN_MONTH, TA_INTL_SPAN_DAY, TA_INTL_SPAN_WEEKDAY, TA_INTL_SPAN_DAY_PERIOD,
    TA_INTL_SPAN_HOUR, TA_INTL_SPAN_MINUTE, TA_INTL_SPAN_SECOND, TA_INTL_SPAN_FRACTIONAL_SECOND, TA_INTL_SPAN_TIME_ZONE_NAME,
    TA_INTL_SPAN_RELATED_YEAR, TA_INTL_SPAN_YEAR_NAME,
    /* A list's element (ListFormat). */
    TA_INTL_SPAN_ELEMENT,
    TA_INTL_SPAN_TYPE_COUNT
} ta_intl_span_type;
typedef struct { uint8_t type, source; uint32_t start, end; } ta_intl_span;
typedef struct {
    ta_intl_text units;
    ta_intl_span *spans;
    uint32_t count, capacity;
    uint8_t source; /* The source of the spans emitted next. */
} ta_intl_output;
/* Appends units as a span of the type; adjacent literals merge. A failed allocation sets
 * out->units.failed. */
void ta_intl_emit(ta_intl_output *out, uint32_t type, ta_bytes units);

/* A locale's number symbols, as UTF-16 units, the currency's text that replaces ¤, and the digits
 * (NULL for ASCII's). */
typedef struct {
    ta_bytes decimal, group, minus, plus, percent, permille, exponential, infinity, nan, approximately, currency;
    const uint32_t *digits;
} ta_intl_symbols;
typedef enum { TA_INTL_SIGN_NONE, TA_INTL_SIGN_MINUS, TA_INTL_SIGN_PLUS } ta_intl_sign;
/* One number written through a pattern: the affixes (a compact pattern's, or the number pattern's),
 * the grouping (sizes from the number pattern; minimum_grouping 0 for none), the sign to show, the
 * value's digits (NULL for NaN or an infinity), its exponent in scientific and engineering notation,
 * and the span type of an affix's letters (literal, or compact). */
typedef struct {
    const ta_intl_symbols *symbols;
    const ta_intl_pattern *affixes;
    const ta_intl_rounded *number;
    uint8_t primary, secondary, minimum_grouping, sign, affix_span;
    ta_intl_special special;
    bool scientific, approximately;
    int32_t exponent;
} ta_intl_number_parts;
void ta_intl_format_number(ta_intl_output *out, const ta_intl_number_parts *parts);

/* A CLDR plural rule (UTS 35, part 3, 5.1), ASCII and without its samples, against the operands of
 * a formatted number: its integer and visible fraction digits and its compact exponent (c, e). An
 * empty rule matches nothing. */
typedef struct { ta_bytes integer, fraction; int32_t exponent; } ta_intl_plural_operands;
bool ta_intl_plural_matches(ta_bytes rule, const ta_intl_plural_operands *operands);

#endif
