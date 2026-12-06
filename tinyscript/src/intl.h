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

#endif
