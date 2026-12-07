/* What builtin-intl.c shares with the files of the other Intl constructors (builtin-intl-*.c):
 * the Intl objects' slots, options, locale lists, and locale data and its negotiation. */
#ifndef TA_INTL_BUILTIN_H
#define TA_INTL_BUILTIN_H

#include "builtin.h"
#include "intl.h"
#include "intl-calendar.h"

typedef enum { TA_INTL_KIND_LOCALE = 1, TA_INTL_KIND_NUMBERFORMAT, TA_INTL_KIND_PLURALRULES, TA_INTL_KIND_DATETIMEFORMAT,
               TA_INTL_KIND_COLLATOR, TA_INTL_KIND_LISTFORMAT, TA_INTL_KIND_RELATIVETIMEFORMAT,
               TA_INTL_KIND_DISPLAYNAMES, TA_INTL_KIND_DURATIONFORMAT, TA_INTL_KIND_SEGMENTER,
               TA_INTL_KIND_SEGMENTS, TA_INTL_KIND_SEGMENTITERATOR } ta_intl_kind;
/* Every Intl object's first slots: its kind, then its locale (a String). */
enum { TA_INTL_SLOT_KIND, TA_INTL_SLOT_LOCALE };

/* A list of canonical tags in the heap arena (CanonicalizeLocaleList's result). */
typedef struct { ta_bytes *tags; uint32_t count; } ta_intl_list;

ta_intl_text ta_intl_new_text(ta_tinyscript_executor *state);
/* A String's text as ASCII into out: a unit past ASCII becomes 0x80, which no grammar here takes. */
bool ta_intl_ascii(ta_tinyscript_executor *state, ta_binary64 string, ta_intl_text *out);
/* The slots of an Intl object of the kind, or NULL. */
uint64_t *ta_intl_slots(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_kind kind);
/* Replaces the top count values with an array of them. */
bool ta_intl_array_of(ta_tinyscript_executor *state, uint32_t count);
/* A new Intl object over prototype, its slots the top count values, which it replaces. */
bool ta_intl_object(ta_tinyscript_executor *state, ta_binary64 prototype, uint32_t count);

/* An option of an options bag: its name, and its allowed values (a NULL-terminated list; NULL for
 * any). */
typedef struct { ta_binary64 options; const char *name; const char *const *values; } ta_intl_option;
/* Get(options, name) for an options bag: a data property's value, or undefined. */
bool ta_intl_get(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value);
/* ToString of a value an option or a locale holds, as a String value. */
bool ta_intl_to_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string);
/* GetOption for a string option: undefined, or a String of one of its values. */
bool ta_intl_string_option(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value);
/* GetOption for a string option with allowed values: the index of its value, or fallback when absent. */
typedef struct { const ta_intl_option *option; unsigned fallback; } ta_intl_choice;
bool ta_intl_choice_option(ta_tinyscript_executor *state, const ta_intl_choice *choice, unsigned *index);
/* GetNumberOption (ECMA-402 9.2.15): an integer in [minimum, maximum], or fallback when absent. */
typedef struct { ta_binary64 options; const char *name; int32_t minimum, maximum, fallback; } ta_intl_number_option;
bool ta_intl_integer_option(ta_tinyscript_executor *state, const ta_intl_number_option *option, int32_t *value);
/* The text of an option's String value, ASCII lowercase. */
bool ta_intl_option_text(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_text *out);
/* GetOptionsObject (undefined is an empty bag; a non-object a TypeError) and CoerceOptionsToObject
 * (ToObject; undefined is an empty bag). */
bool ta_intl_options_object(ta_tinyscript_executor *state, ta_binary64 *options, bool coerce);

/* CanonicalizeLocaleList (ECMA-402 9.2.1). */
bool ta_intl_locale_list(ta_tinyscript_executor *state, ta_binary64 locales, ta_intl_list *list);
/* Pushes an array of a list's tags. */
bool ta_intl_push_list(ta_tinyscript_executor *state, const ta_intl_list *list);

/* ToDateTimeOptions' required and defaults (ECMA-402 11.1.2): Intl.DateTimeFormat's "any" and
 * "date", Date.prototype.toLocaleString's "any" and "all", toLocaleDateString's "date" and
 * toLocaleTimeString's "time". */
typedef enum { TA_INTL_DATES_ANY, TA_INTL_DATES_ALL, TA_INTL_DATES_DATE, TA_INTL_DATES_TIME } ta_intl_dates;
/* A native call that needs locale data: the invocation, which is parked and made again once the
 * host has answered for a locale not cached, and whether it is a construction. A constructor
 * reads locales and options from args; a locale-sensitive method of another built-in
 * (localeCompare, toLocaleString) constructs with constructor set, the Intl constructor whose
 * prototype the object takes, and dates set for a DateTimeFormat; zone, when not empty, is the
 * time zone of a Temporal.ZonedDateTime's toLocaleString, which the options may not set. */
typedef struct {
    const ta_native_invocation *invocation;
    bool construct;
    ta_native_arguments args;
    uint32_t constructor;
    ta_intl_dates dates;
    ta_bytes zone;
    /* A constructor called without new: the call a park makes again, in place of the construction. */
    const ta_native_invocation *original;
} ta_intl_call;
/* The prototype of an Intl object constructed with new_target, the constructor's own for a
 * new_target whose prototype is no object, or for a call with constructor set. */
bool ta_intl_prototype(ta_tinyscript_executor *state, const ta_intl_call *call, ta_binary64 *prototype);
/* ResolveLocale's result (ECMA-402 9.2.7) with LookupMatcher: the locale, as ASCII, and its data,
 * a host's map, or null for the built-in "en"; and the requested tag it matched, its u extension's
 * keywords with it (empty when none matched). */
typedef struct { ta_binary64 data; ta_bytes locale, tag; } ta_intl_resolved;
typedef struct { const ta_intl_call *call; const ta_intl_list *requested; } ta_intl_negotiation;
/* A string-keyed own property of a record, by its ASCII name: its value, or undefined. */
typedef struct { double record; ta_bytes name; } ta_intl_field;
bool ta_intl_field_get(ta_tinyscript_executor *state, const ta_intl_field *field, uint64_t *value);
/* The host's answer for a tag, from the session's cache or asked of the host: a map, or null.
 * A locale's tag asks intl.localeData; "tz:" and a time zone's name asks intl.timeZone ("tz:"
 * alone, the host's default zone). false with EFFECT when the call is parked for the answer. */
typedef struct { const ta_intl_call *call; ta_bytes tag; } ta_intl_ask;
bool ta_intl_host_data(ta_tinyscript_executor *state, const ta_intl_ask *ask, ta_binary64 *data);
/* A time zone's rules for Temporal (ASCII name): the session's cache's, or asked of the host by a
 * journaled call of the loader (d-native-coercion-replay), which a restartable native makes. */
bool ta_intl_zone_rules(ta_tinyscript_executor *state, ta_bytes name, ta_binary64 *rules);
/* A tabled calendar's years (chinese, dangi, islamic-umalqura): asked of the host as a zone's rules
 * are, once per session, and kept in the cache, which ta_calendar_rules reads. Temporal loads a
 * calendar where an identifier names it, so its later arithmetic finds the table; nothing for the
 * other calendars. */
bool ta_intl_calendar_load(ta_tinyscript_executor *state, uint8_t calendar);
/* A calendar's rules, with the host's table of years when the session has loaded one (else the
 * arithmetic approximation, intl-calendar.c). */
ta_calendar ta_calendar_rules(const ta_tinyscript_executor *state, uint8_t calendar);
/* false with EFFECT when the call is parked for the host's answer. */
bool ta_intl_resolve(ta_tinyscript_executor *state, const ta_intl_negotiation *negotiation, ta_intl_resolved *out);
/* ResolveLocale's choice for one relevant extension key (9.2.7): the matched tag's keyword when
 * supported takes its value, replaced by the option's (a String, or undefined) when supported
 * takes that and it differs. keep: the keyword stays in the resolved locale (empty value: neither
 * gave one, the locale's default applies). */
typedef struct { ta_bytes tag; const char *key; ta_binary64 option; bool (*supported)(ta_bytes value); } ta_intl_keyword_query;
typedef struct { ta_bytes value; bool keep; } ta_intl_keyword_choice;
/* A numbering system neither the tag nor the option chose (an empty value): the locale data's
 * default ("number.defaultNumberingSystem", ar-EG's arab) when the engine has its digits. */
bool ta_intl_numbering_default(ta_tinyscript_executor *state, ta_binary64 data, ta_intl_keyword_choice *numbering);
bool ta_intl_resolve_keyword(ta_tinyscript_executor *state, const ta_intl_keyword_query *query, ta_intl_keyword_choice *out);
/* Appends a u keyword to a locale being written, with "-u-" before the first. Keywords go in
 * order of their keys. */
void ta_intl_put_keyword(ta_intl_text *locale, ta_intl_keyword keyword);
/* Whether a numbering system has digits here (the "nu" keyword's supported values). */
bool ta_intl_numbering_supported(ta_bytes name);
/* ResolveLocale's "nu" for a service with a numberingSystem option (its String value, or
 * undefined): pushes the resolved locale, with the keyword when it stays, and gives the system
 * chosen (empty for the locale's default, "latn"). */
typedef struct { const ta_intl_resolved *resolved; ta_binary64 option; } ta_intl_numbering_query;
bool ta_intl_numbering_locale(ta_tinyscript_executor *state, const ta_intl_numbering_query *query, ta_bytes *system);
/* SupportedLocales (ECMA-402 9.2.10): the requested locales the data covers, pushed as an array;
 * parks the call as ta_intl_resolve does. */
bool ta_intl_supported_locales(ta_tinyscript_executor *state, const ta_intl_call *call);

/* A value of a locale's data: its section and key ("number", "pattern.decimal"), the host's map's
 * when it has a String there, else the built-in "en" value: UTF-16 units in the heap arena, empty
 * when neither has it. */
/* With whole set, a section the host gives is taken whole: a key it leaves out has no value, as a
 * plural category a language lacks. */
typedef struct { ta_binary64 data; ta_bytes section, key; bool whole; } ta_intl_data_key;
bool ta_intl_data_text(ta_tinyscript_executor *state, const ta_intl_data_key *key, ta_bytes *units);
/* A number symbol ("decimal", "group", "minusSign", ...) as a numbering system writes it: the arab
 * and arabext systems their own, the others the locale data's. */
typedef struct { ta_binary64 data; ta_bytes numbering; const char *key; } ta_intl_symbol_key;
bool ta_intl_symbol(ta_tinyscript_executor *state, const ta_intl_symbol_key *key, ta_bytes *units);
/* An ISO 4217 code's minor digits (2 unless CLDR says otherwise). */
uint32_t ta_intl_currency_digits(ta_bytes code);
/* Pushes a String of UTF-16 units. */
bool ta_intl_units_value(ta_tinyscript_executor *state, ta_bytes units);

/* builtin-intl-number.c: Intl.NumberFormat, and the digit options it shares with PluralRules:
 * SetNumberFormatDigitOptions' result as an Intl object keeps it, in TA_INTL_DIGIT_SLOTS
 * consecutive slots (choices as indexes into the tables below), and the rounding they make. */
enum {
    TA_INTL_DIGIT_MODE, TA_INTL_DIGIT_TYPE, TA_INTL_DIGIT_PRIORITY, TA_INTL_DIGIT_INCREMENT, TA_INTL_DIGIT_TRAILING,
    TA_INTL_DIGIT_MIN_INTEGER, TA_INTL_DIGIT_MIN_FRACTION, TA_INTL_DIGIT_MAX_FRACTION, TA_INTL_DIGIT_MIN_SIGNIFICANT,
    TA_INTL_DIGIT_MAX_SIGNIFICANT, TA_INTL_DIGIT_SLOTS
};
extern const char *const ta_intl_rounding_modes[];
extern const char *const ta_intl_rounding_priorities[];
extern const char *const ta_intl_trailing_zeros[];
typedef struct { ta_binary64 options; int32_t min_fraction_default, max_fraction_default; bool compact; } ta_intl_digit_request;
bool ta_intl_digit_options(ta_tinyscript_executor *state, const ta_intl_digit_request *request, double *digits);
ta_intl_rounding ta_intl_rounding_of(const uint64_t *digits);
/* ToIntlMathematicalValue (15.5.16): a Number, a BigInt or a decimal String, as a decimal. */
bool ta_intl_numeric_value(ta_tinyscript_executor *state, ta_binary64 value, ta_intl_decimal *out);
bool ta_intl_number_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
/* The sanctioned simple units NumberFormat takes (6.6.2), sorted, ending with NULL. */
extern const char *const ta_intl_units[];
/* ComputeExponent (15.5.6) for a notation (0 standard, 1 scientific, 2 engineering, 3 compact, in
 * the locale data's compact patterns of kind: "short", "long" or "currency"), and the finite value
 * rounded by the digit options at that exponent; PluralRules' notation takes it too. */
typedef struct { ta_binary64 data; const ta_intl_decimal *value; const uint64_t *digits; uint8_t notation; ta_bytes kind; } ta_intl_scale_query;
typedef struct { int32_t exponent; ta_intl_rounded rounded; } ta_intl_scaled;
bool ta_intl_scale(ta_tinyscript_executor *state, const ta_intl_scale_query *query, ta_intl_scaled *out);
/* PartitionNumberPattern (15.5.4) of a NumberFormat object, for the services that format numbers
 * through one they hold (RelativeTimeFormat, DurationFormat). */
typedef struct { ta_binary64 format; ta_intl_decimal value; } ta_intl_number_job;
bool ta_intl_number_spans(ta_tinyscript_executor *state, const ta_intl_number_job *job, ta_intl_output *out);
bool ta_intl_number_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-plural.c: Intl.PluralRules, and the plural category of a formatted number in a
 * locale's rules (cardinal or ordinal), which NumberFormat's compact and currency names take. */
typedef struct { ta_binary64 data; const ta_intl_rounded *number; int32_t exponent; bool ordinal; } ta_intl_plural_query;
bool ta_intl_plural_category(ta_tinyscript_executor *state, const ta_intl_plural_query *query, const char **category);
bool ta_intl_plural_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_plural_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-date.c: Intl.DateTimeFormat. */
bool ta_intl_date_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_date_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);
/* Temporal.Instant, PlainDate, PlainDateTime, PlainMonthDay, PlainTime, PlainYearMonth and
 * ZonedDateTime's toLocaleString (ECMA-402's Temporal integration). */
bool ta_intl_date_temporal_string(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* type = alphanum{3,8} ("-" alphanum{3,8})* (UTS 35's unicode_locale_extensions type), and an
 * option that must be one (calendar, numberingSystem): a RangeError otherwise. */
bool ta_intl_type_sequence(ta_bytes text);
bool ta_intl_type_option(ta_tinyscript_executor *state, const ta_intl_option *option, ta_binary64 *value);
/* Pops the value on top and puts it in the record at handle as a data property named name. */
bool ta_intl_put_top(ta_tinyscript_executor *state, double handle, const char *name);
/* Pushes formatToParts' array of an output: { type, value } for each span. */
bool ta_intl_push_parts(ta_tinyscript_executor *state, const ta_intl_output *out);

/* builtin-intl-info.c: Intl.Locale.prototype's info methods (getCalendars ... getWeekInfo) on the
 * receiver's parsed locale; and whether CLDR lists a collation for a language (Intl.Collator). */
typedef struct { const ta_native_invocation *invocation; const ta_intl_locale *locale; } ta_intl_info_request;
bool ta_intl_locale_info(ta_tinyscript_executor *state, const ta_intl_info_request *request);
bool ta_intl_collation_supported(ta_bytes language, ta_bytes collation);

/* builtin-intl-list.c: Intl.ListFormat. */
bool ta_intl_list_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_list_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);
/* A list's elements, each an output of spans, joined by the locale's list patterns of a type
 * (conjunction, disjunction, unit) and style (long, short, narrow) into out; an element's spans keep
 * their types and sources (DurationFormat's groups of number parts). */
typedef struct { ta_binary64 data; unsigned type, style; const ta_intl_output *elements; uint32_t count; } ta_intl_list_job;
bool ta_intl_list_spans(ta_tinyscript_executor *state, const ta_intl_list_job *job, ta_intl_output *out);

/* builtin-intl-relative.c: Intl.RelativeTimeFormat. */
bool ta_intl_relative_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_relative_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-display.c: Intl.DisplayNames. */
bool ta_intl_display_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_display_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-duration.c: Intl.DurationFormat. */
bool ta_intl_duration_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_duration_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-segmenter.c: Intl.Segmenter, its Segments objects and their iterators. */
bool ta_intl_segmenter_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_segmenter_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

/* builtin-intl-collator.c: Intl.Collator. */
bool ta_intl_collator_construct(ta_tinyscript_executor *state, const ta_intl_call *call);
bool ta_intl_collator_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);

#endif
