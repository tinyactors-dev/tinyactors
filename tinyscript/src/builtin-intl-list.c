/* Intl.ListFormat (ECMA-402 13): a list of strings joined by a locale's CLDR list patterns, a
 * conjunction ("a, b, and c"), a disjunction ("a, b, or c") or a list of units ("a, b, c"), each in
 * a long, short or narrow style. The patterns come from the locale data's "list" section
 * ("conjunction.long.end": "{0}, and {1}"), which a host gives whole. */
#include "intl-builtin.h"

/* A ListFormat's slots after the kind and the locale: its data, type and style. */
enum { TA_LF_DATA = TA_INTL_SLOT_LOCALE + 1, TA_LF_TYPE, TA_LF_STYLE, TA_LF_SLOTS };

static const char *const ta_lf_types[] = {"conjunction", "disjunction", "unit", NULL};
static const char *const ta_lf_styles[] = {"long", "short", "narrow", NULL};
static const char *const ta_lf_matchers[] = {"lookup", "best fit", NULL};

/* new Intl.ListFormat(locales, options) (13.1.1). */
bool ta_intl_list_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher;
    if (!ta_intl_options_object(state, &options, false) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_lf_matchers}, &matcher)) return false;
    ta_intl_resolved resolved;
    unsigned type, style;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "type", ta_lf_types}, 0}, &type) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "style", ta_lf_styles}, 0}, &style)) return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_LISTFORMAT)) || !ta_ascii_value(state, resolved.locale) ||
        !ta_push_slot(state, resolved.data) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, type)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, style))) return false;
    return ta_intl_object(state, prototype, TA_LF_SLOTS);
}

/* StringListFromIterable (13.5.3): the strings of an iterable, undefined being none; any other
 * value is a TypeError. */
typedef struct { ta_bytes *items; uint32_t count, capacity; } ta_lf_strings;

/* Appends a yielded String's units, copied: the string is not kept alive while the next ones are read. */
static bool ta_lf_append(ta_tinyscript_executor *state, ta_binary64 string, ta_lf_strings *out)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (out->count == out->capacity) {
        out->capacity = out->capacity ? out->capacity * 2 : 8;
        ta_bytes *items = ta_allocate(ta_heap_arena(state), out->capacity * sizeof *items, _Alignof(ta_bytes));
        if (!items) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (out->count) ta_copy(items, out->items, out->count * sizeof *items);
        out->items = items;
    }
    ta_intl_text copy = ta_intl_new_text(state);
    ta_intl_append(&copy, view.units);
    if (copy.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->items[out->count++] = ta_intl_bytes(&copy);
    return true;
}

static const char ta_lf_guest[] = "an Intl.ListFormat list whose iterator is guest code, where no guest frame runs it";

/* StringListFromIterable through an iterator method that is guest code: GetIterator and each
 * IteratorStepValue are calls and reads the replay journal makes on guest frames
 * (d-native-coercion-replay); a value that is not a String closes the iterator. A return that
 * throws throws its own error, where IteratorClose would keep the TypeError. */
static bool ta_lf_guest_strings(ta_tinyscript_executor *state, const ta_replay_invocation *start, ta_lf_strings *out)
{
    ta_binary64 iterator, next, result, done, value;
    if (!ta_replay_invoke(state, start, &iterator)) return false;
    if (!ta_object_type(ta_tag_kind(iterator.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object");
    if (!ta_intl_get(state, &(ta_intl_option){iterator, "next", NULL}, &next)) return false;
    for (;;) {
        if (!ta_callable(next)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The iterator's next is not a function");
        if (!ta_replay_invoke(state, &(ta_replay_invocation){next, iterator, ta_lf_guest}, &result)) return false;
        if (!ta_object_type(ta_tag_kind(result.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator result is not an object");
        if (!ta_intl_get(state, &(ta_intl_option){result, "done", NULL}, &done) || !ta_push_slot(state, done) ||
            !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        if (ta_pop(state) != 0) return true;
        if (!ta_intl_get(state, &(ta_intl_option){result, "value", NULL}, &value)) return false;
        if (ta_tag_kind(value.bits) != TA_STRING) {
            ta_binary64 close, ignored;
            if (!ta_intl_get(state, &(ta_intl_option){iterator, "return", NULL}, &close)) return false;
            if (ta_callable(close) && !ta_replay_invoke(state, &(ta_replay_invocation){close, iterator, ta_lf_guest}, &ignored)) return false;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterable yielded a value that is not a string");
        }
        if (!ta_lf_append(state, value, out)) return false;
    }
}

static bool ta_lf_strings_of(ta_tinyscript_executor *state, ta_binary64 iterable, ta_lf_strings *out)
{
    *out = (ta_lf_strings){0};
    if (ta_tag_kind(iterable.bits) == TA_VOID) return true;
    if (ta_tag_kind(iterable.bits) == TA_RECORD) {
        /* An object's @@iterator: guest code, or a native whose steps are (a generator's next). */
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
        uint64_t raw = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){iterable, &key}, &raw);
        ta_binary64 method = {.bits = raw};
        if (ta_tag_kind(raw) == TA_ACCESSOR && !ta_replay_getter(state, &(ta_getter_read){raw, iterable, ta_lf_guest}, &method)) return false;
        if (ta_callable(method))
            return ta_lf_guest_strings(state, &(ta_replay_invocation){method, iterable, ta_lf_guest}, out);
    }
    ta_binary64 iterator;
    if (!ta_native_iterator(state, iterable, &iterator)) return false;
    if (ta_tag_kind(iterator.bits) == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "The list is not iterable");
    for (;;) {
        ta_list_step step;
        if (!ta_native_iterator_step(state, iterator, &step)) return false;
        if (!step.more) return true;
        if (ta_tag_kind(step.value.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterable yielded a value that is not a string");
        if (!ta_lf_append(state, step.value, out)) return false;
    }
}

/* A list pattern split at its placeholders: the text before {0}, between {0} and {1}, after {1}. */
typedef struct { ta_bytes before, between, after; } ta_lf_pattern;
typedef struct { ta_binary64 data; unsigned type, style; const char *part; } ta_lf_key;

static size_t ta_lf_find(ta_bytes units, uint8_t digit)
{
    for (size_t i = 0; i + 6 <= units.length; i += 2)
        if (units.data[i] == '{' && !units.data[i + 1] && units.data[i + 2] == digit && !units.data[i + 3] && units.data[i + 4] == '}' && !units.data[i + 5])
            return i;
    return units.length;
}

static bool ta_lf_pattern_of(ta_tinyscript_executor *state, const ta_lf_key *key, ta_lf_pattern *out)
{
    ta_intl_text name = ta_intl_new_text(state);
    ta_intl_append(&name, ta_text(ta_lf_types[key->type]));
    ta_intl_put(&name, '.');
    ta_intl_append(&name, ta_text(ta_lf_styles[key->style]));
    ta_intl_put(&name, '.');
    ta_intl_append(&name, ta_text(key->part));
    if (name.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_bytes units;
    if (!ta_intl_data_text(state, &(ta_intl_data_key){key->data, ta_text("list"), ta_intl_bytes(&name), true}, &units)) return false;
    size_t first = ta_lf_find(units, '0'), second = ta_lf_find(units, '1');
    if (first >= second || second == units.length) return ta_language_error(state, TA_ERROR_RANGEERROR, "The locale's list pattern has no {0} and {1}");
    *out = (ta_lf_pattern){{units.data, first}, {units.data + first + 6, second - first - 6}, {units.data + second + 6, units.length - second - 6}};
    return true;
}

/* An element's spans copied into out, each with its own source. */
static void ta_lf_element(ta_intl_output *out, const ta_intl_output *element)
{
    for (uint32_t i = 0; i < element->count; ++i) {
        const ta_intl_span *span = &element->spans[i];
        out->source = span->source;
        ta_intl_emit(out, span->type, (ta_bytes){element->units.data + span->start, span->end - span->start});
    }
    out->source = 0;
}

/* CreatePartsFromList (13.5.2): the list through the patterns, left to right. Every CLDR list
 * pattern has {0} before {1}, so the nested patterns open in order and close together at the end:
 * start(e0, middle(e1, ... end(e[n-2], e[n-1]))). */
bool ta_intl_list_spans(ta_tinyscript_executor *state, const ta_intl_list_job *job, ta_intl_output *out)
{
    const ta_intl_output *items = job->elements;
    uint32_t n = job->count;
    ta_binary64 data = job->data;
    unsigned type = job->type, style = job->style;
    if (n == 1) ta_lf_element(out, &items[0]);
    if (n < 2) return true;
    ta_lf_pattern start, middle, end;
    if (!ta_lf_pattern_of(state, &(ta_lf_key){data, type, style, n == 2 ? "2" : "end"}, &end)) return false;
    if (n > 2 && (!ta_lf_pattern_of(state, &(ta_lf_key){data, type, style, "start"}, &start) ||
                  !ta_lf_pattern_of(state, &(ta_lf_key){data, type, style, "middle"}, &middle))) return false;
    for (uint32_t i = 0; i + 2 < n; ++i) {
        const ta_lf_pattern *pattern = i == 0 ? &start : &middle;
        ta_intl_emit(out, TA_INTL_SPAN_LITERAL, pattern->before);
        ta_lf_element(out, &items[i]);
        ta_intl_emit(out, TA_INTL_SPAN_LITERAL, pattern->between);
    }
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, end.before);
    ta_lf_element(out, &items[n - 2]);
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, end.between);
    ta_lf_element(out, &items[n - 1]);
    ta_intl_emit(out, TA_INTL_SPAN_LITERAL, end.after);
    for (uint32_t i = n - 2; i-- > 0;) ta_intl_emit(out, TA_INTL_SPAN_LITERAL, i == 0 ? start.after : middle.after);
    return true;
}

bool ta_intl_list_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    const uint64_t *slots = ta_intl_slots(state, invocation->receiver, TA_INTL_KIND_LISTFORMAT);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not an Intl.ListFormat");
    if (id == TA_NATIVE_INTL_LISTFORMAT_RESOLVEDOPTIONS) {
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        double handle = ta_pop(state);
        unsigned type = (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_LF_TYPE]});
        unsigned style = (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_LF_STYLE]});
        return ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}) && ta_intl_put_top(state, handle, "locale") &&
            ta_ascii_value(state, ta_text(ta_lf_types[type])) && ta_intl_put_top(state, handle, "type") &&
            ta_ascii_value(state, ta_text(ta_lf_styles[style])) && ta_intl_put_top(state, handle, "style") &&
            ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
    }
    ta_native_arguments args = invocation->args;
    ta_lf_strings strings;
    if (!ta_lf_strings_of(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &strings)) return false;
    /* Each string an element of one span. */
    ta_intl_output *elements = strings.count ? ta_allocate(ta_heap_arena(state), strings.count * sizeof *elements, _Alignof(ta_intl_output)) : NULL;
    ta_intl_span *spans = strings.count ? ta_allocate(ta_heap_arena(state), strings.count * sizeof *spans, _Alignof(ta_intl_span)) : NULL;
    if (strings.count && (!elements || !spans)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < strings.count; ++i) {
        ta_bytes item = strings.items[i];
        spans[i] = (ta_intl_span){.type = TA_INTL_SPAN_ELEMENT, .start = 0, .end = (uint32_t)item.length};
        elements[i] = (ta_intl_output){.units = {.data = (uint8_t *)item.data, .length = (uint32_t)item.length}, .spans = &spans[i], .count = 1};
    }
    ta_intl_output out = {.units = ta_intl_new_text(state)};
    ta_intl_list_job job = {{.bits = slots[TA_LF_DATA]}, (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_LF_TYPE]}),
                            (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_LF_STYLE]}), elements, strings.count};
    if (!ta_intl_list_spans(state, &job, &out)) return false;
    if (out.units.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (id == TA_NATIVE_INTL_LISTFORMAT_FORMATTOPARTS) return ta_intl_push_parts(state, &out);
    return ta_intl_units_value(state, ta_intl_bytes(&out.units));
}
