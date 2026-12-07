/* Intl.Segmenter (ECMA-402 19): a string's grapheme clusters, words or sentences, as a Segments
 * object (containing, and [Symbol.iterator] to a Segment Iterator) whose segments are found by
 * intl-segment.c's UAX #29 rules. The two prototypes, %IntlSegmentsPrototype% and
 * %IntlSegmentIteratorPrototype%, are made at their first use and kept in the function registry
 * under natives of their own, which name no function. */
#include "intl-builtin.h"

/* A Segmenter's slots after the kind and the locale: its granularity. A Segments object's and a
 * Segment Iterator's: the granularity, the string, and the iterator's position. */
enum { TA_SEG_GRANULARITY = TA_INTL_SLOT_LOCALE + 1, TA_SEG_SEGMENTER_SLOTS, TA_SEG_STRING = TA_SEG_SEGMENTER_SLOTS, TA_SEG_SEGMENTS_SLOTS,
       TA_SEG_POSITION = TA_SEG_SEGMENTS_SLOTS, TA_SEG_ITERATOR_SLOTS };

static const char *const ta_seg_granularities[] = {"grapheme", "word", "sentence", NULL};
static const char *const ta_seg_matchers[] = {"lookup", "best fit", NULL};

/* new Intl.Segmenter(locales, options) (19.1.1). */
bool ta_intl_segmenter_construct(ta_tinyscript_executor *state, const ta_intl_call *call)
{
    ta_native_arguments args = call->args;
    ta_binary64 prototype;
    if (!ta_intl_prototype(state, call, &prototype)) return false;
    ta_intl_list requested;
    if (!ta_intl_locale_list(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &requested)) return false;
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), matcher;
    if (!ta_intl_options_object(state, &options, false) ||
        !ta_intl_string_option(state, &(ta_intl_option){options, "localeMatcher", ta_seg_matchers}, &matcher)) return false;
    ta_intl_resolved resolved;
    unsigned granularity;
    if (!ta_intl_resolve(state, &(ta_intl_negotiation){call, &requested}, &resolved) ||
        !ta_intl_choice_option(state, &(ta_intl_choice){&(ta_intl_option){options, "granularity", ta_seg_granularities}, 0}, &granularity))
        return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_INTL_KIND_SEGMENTER)) || !ta_ascii_value(state, resolved.locale) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, granularity))) return false;
    return ta_intl_object(state, prototype, TA_SEG_SEGMENTER_SLOTS);
}

/* %IntlSegmentsPrototype% (19.5.2) or %IntlSegmentIteratorPrototype% (19.6.2), made once. */
static bool ta_seg_prototype(ta_tinyscript_executor *state, bool iterator, ta_binary64 *prototype)
{
    ta_key slot = ta_index_key(-(double)(iterator ? TA_NATIVE_INTL_SEGMENT_ITERATOR_PROTOTYPE : TA_NATIVE_INTL_SEGMENTS_PROTOTYPE));
    uint32_t native = iterator ? TA_NATIVE_INTL_SEGMENT_ITERATOR_NEXT : TA_NATIVE_INTL_SEGMENTS_CONTAINING;
    ta_record *registry = ta_get_function_registry(state);
    if (!registry) return false;
    if (ta_record_lookup(state, (ta_record_key){registry, &slot}, &prototype->bits)) return true;
    const ta_record *parent = ta_object_prototype(state);
    if (iterator) {
        if (!ta_ensure_iterator_species(state, 0)) return false;
        parent = ta_record_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE));
    }
    if (!ta_new_record(state, parent, NULL)) return false;
    double handle = ta_pop(state);
    ta_property_entry method = {.key = ta_native_key(native), .value = ta_pack_value(TA_NATIVE, native)};
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), method)) return false;
    if (iterator) {
        ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
        tag.read_only = true;
        if (!ta_ascii_value(state, ta_text("Segmenter String Iterator")) ||
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    } else if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR),
                                                                                         .value = ta_pack_value(TA_NATIVE, TA_NATIVE_INTL_SEGMENTS_ITERATOR)}))
        return false;
    *prototype = ta_pack_value(TA_RECORD, handle);
    if (!(registry = ta_get_function_registry(state))) return false;
    return ta_record_put(registry, &(ta_map_pair){.key = slot, .value = prototype->bits}, ta_heap_arena(state)) ||
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* A Segments object's or a Segment Iterator's string, its units copied into the heap arena. */
typedef struct { ta_binary64 string; ta_segment_text text; } ta_seg_subject;

static bool ta_seg_subject_of(ta_tinyscript_executor *state, const uint64_t *slots, ta_seg_subject *out)
{
    out->string = (ta_binary64){.bits = slots[TA_SEG_STRING]};
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(out->string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_intl_text copy = ta_intl_new_text(state);
    ta_intl_append(&copy, view.units);
    if (copy.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->text = (ta_segment_text){ta_intl_bytes(&copy), (ta_segment_granularity)ta_unpack_scalar((ta_binary64){.bits = slots[TA_SEG_GRANULARITY]})};
    return true;
}

/* CreateSegmentDataObject (19.7.1): { segment, index, input }, and isWordLike for words. */
typedef struct { const ta_seg_subject *subject; uint32_t start, end; } ta_seg_segment;

static bool ta_seg_data(ta_tinyscript_executor *state, const ta_seg_segment *segment)
{
    const ta_segment_text *text = &segment->subject->text;
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    ta_bytes units = {text->units.data + 2 * segment->start, 2 * (size_t)(segment->end - segment->start)};
    if (!ta_intl_units_value(state, units) || !ta_intl_put_top(state, handle, "segment") ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, segment->start)) || !ta_intl_put_top(state, handle, "index") ||
        !ta_push_slot(state, segment->subject->string) || !ta_intl_put_top(state, handle, "input")) return false;
    if (text->granularity == TA_SEGMENT_WORD &&
        (!ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_segment_word_like(text, segment->start, segment->end))) ||
         !ta_intl_put_top(state, handle, "isWordLike"))) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* A Segments object or a Segment Iterator over a string, from the slots of its maker. */
typedef struct { const uint64_t *slots; ta_binary64 string; bool iterator; } ta_seg_make;

static bool ta_seg_object(ta_tinyscript_executor *state, const ta_seg_make *make)
{
    ta_binary64 prototype;
    if (!ta_seg_prototype(state, make->iterator, &prototype) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, make->iterator ? TA_INTL_KIND_SEGMENTITERATOR : TA_INTL_KIND_SEGMENTS)) ||
        !ta_push_slot(state, (ta_binary64){.bits = make->slots[TA_INTL_SLOT_LOCALE]}) ||
        !ta_push_slot(state, (ta_binary64){.bits = make->slots[TA_SEG_GRANULARITY]}) || !ta_push_slot(state, make->string)) return false;
    if (make->iterator && !ta_push_slot(state, ta_pack_value(TA_NUMBER, 0))) return false;
    return ta_intl_object(state, prototype, make->iterator ? TA_SEG_ITERATOR_SLOTS : TA_SEG_SEGMENTS_SLOTS);
}

/* %IntlSegmentIteratorPrototype%.next (19.6.2.1): the next segment, and the position after it. */
static bool ta_seg_next(ta_tinyscript_executor *state, ta_binary64 receiver, const uint64_t *slots)
{
    ta_seg_subject subject;
    if (!ta_seg_subject_of(state, slots, &subject)) return false;
    uint32_t start = (uint32_t)ta_unpack_scalar((ta_binary64){.bits = slots[TA_SEG_POSITION]}), length = (uint32_t)(subject.text.units.length / 2);
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double result = ta_pop(state);
    bool done = start >= length;
    if (done) {
        if (!ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return false;
    } else {
        uint32_t end = ta_segment_next(&subject.text, start);
        const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
        ta_binary64 list = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
        ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(list)), ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        array->elements.values[TA_SEG_POSITION] = ta_pack_value(TA_NUMBER, end).bits;
        if (!ta_seg_data(state, &(ta_seg_segment){&subject, start, end})) return false;
    }
    return ta_intl_put_top(state, result, "value") && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, done)) &&
        ta_intl_put_top(state, result, "done") && ta_push_slot(state, ta_pack_value(TA_RECORD, result));
}

bool ta_intl_segmenter_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation)
{
    uint32_t id = (uint32_t)invocation->method.bits;
    ta_binary64 receiver = invocation->receiver, first = invocation->args.count ? invocation->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_intl_kind kind = id == TA_NATIVE_INTL_SEGMENT_ITERATOR_NEXT ? TA_INTL_KIND_SEGMENTITERATOR :
                        id == TA_NATIVE_INTL_SEGMENTS_CONTAINING || id == TA_NATIVE_INTL_SEGMENTS_ITERATOR ? TA_INTL_KIND_SEGMENTS : TA_INTL_KIND_SEGMENTER;
    const uint64_t *slots = ta_intl_slots(state, receiver, kind);
    if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Receiver is not of the expected Intl.Segmenter kind");
    switch (id) {
        case TA_NATIVE_INTL_SEGMENTER_RESOLVEDOPTIONS: {
            if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
            double handle = ta_pop(state);
            unsigned granularity = (unsigned)ta_unpack_scalar((ta_binary64){.bits = slots[TA_SEG_GRANULARITY]});
            return ta_push_slot(state, (ta_binary64){.bits = slots[TA_INTL_SLOT_LOCALE]}) && ta_intl_put_top(state, handle, "locale") &&
                ta_ascii_value(state, ta_text(ta_seg_granularities[granularity])) && ta_intl_put_top(state, handle, "granularity") &&
                ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
        }
        case TA_NATIVE_INTL_SEGMENTER_SEGMENT: {
            ta_binary64 string;
            return ta_intl_to_string(state, first, &string) && ta_seg_object(state, &(ta_seg_make){slots, string, false});
        }
        case TA_NATIVE_INTL_SEGMENTS_ITERATOR:
            return ta_seg_object(state, &(ta_seg_make){slots, {.bits = slots[TA_SEG_STRING]}, true});
        case TA_NATIVE_INTL_SEGMENTS_CONTAINING: {
            double index;
            if (!ta_require_number(state, first, &index)) return false;
            ta_seg_subject subject;
            if (!ta_seg_subject_of(state, slots, &subject)) return false;
            double length = (double)(subject.text.units.length / 2);
            if (index != index) index = 0;
            if (index < 0 || index >= length) {
                if (index > -1 && index < 0) index = 0;
                else return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            }
            uint32_t at = (uint32_t)index, start = ta_segment_start(&subject.text, at);
            return ta_seg_data(state, &(ta_seg_segment){&subject, start, ta_segment_next(&subject.text, start)});
        }
        default: return ta_seg_next(state, receiver, slots);
    }
}
