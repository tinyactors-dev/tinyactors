/* Web-platform built-ins of the DOM standard: EventTarget and Event (2.2, 2.7), and the events
 * driver TA_DRIVER_EVENTS (docs/native-drivers.md), which dispatches an event at a target by calling
 * its listeners, each call a request.
 *
 * An EventTarget is a boxed record of brand TA_BRAND_EVENTTARGET whose primitive is the array of its
 * state: its listener list (TA_TARGET_LISTENERS), undefined while it has none; an AbortSignal's
 * state holds its reason after it (builtin-abort.c). A listener is an array of its type, callback,
 * flags and signal. The list is replaced, never changed in place, so a dispatch that holds it holds
 * the DOM standard's clone; a listener removed meanwhile carries the removed flag, and one whose
 * signal is aborted counts as removed. An Event is a boxed record of brand TA_BRAND_EVENT whose
 * primitive is the array of its type, target, current target, flags and time stamp.
 *
 * A target has no parent, so an event is dispatched at its target only: its capture listeners,
 * then the others. An exception a listener throws does not stop the dispatch; with no host to
 * report it to, the first is thrown by the dispatch once every listener ran. */
#include "runtime.h"

enum { TA_EVENT_TYPE, TA_EVENT_TARGET, TA_EVENT_CURRENT, TA_EVENT_FLAGS, TA_EVENT_STAMP, TA_EVENT_WIDTH };
/* An event's flags: its phase in the low bits, then its init's, the DOM standard's flags, and
 * whether a passive listener runs. */
enum { TA_PHASE_NONE, TA_PHASE_CAPTURING, TA_PHASE_AT_TARGET, TA_PHASE_BUBBLING, TA_PHASE_MASK = 3 };
enum {
    TA_EVENT_BUBBLES = 4, TA_EVENT_CANCELABLE = 8, TA_EVENT_COMPOSED = 16, TA_EVENT_CANCELED = 32, TA_EVENT_STOP = 64,
    TA_EVENT_STOP_IMMEDIATE = 128, TA_EVENT_DISPATCH = 256, TA_EVENT_INITIALIZED = 512, TA_EVENT_PASSIVE = 1024, TA_EVENT_TRUSTED = 2048,
};
enum { TA_LISTENER_TYPE, TA_LISTENER_CALLBACK, TA_LISTENER_FLAGS, TA_LISTENER_SIGNAL, TA_LISTENER_WIDTH };
/* A listener's flags: its options, whether it was removed, and whether it is an event handler (an
 * onabort), whose callback the handler's setter replaces. */
enum { TA_LISTENER_CAPTURE = 1, TA_LISTENER_ONCE = 2, TA_LISTENER_PASSIVE = 4, TA_LISTENER_REMOVED = 8, TA_LISTENER_HANDLER = 16 };
/* The driver's operands: the target, the event, the list it dispatches over, the next listener's
 * index, the mode, an abort's queue (the signals aborted, each dispatched an abort event in turn),
 * and the first error a listener threw. */
enum { TA_EVENTS_TARGET = 1, TA_EVENTS_EVENT, TA_EVENTS_LIST, TA_EVENTS_INDEX, TA_EVENTS_MODE, TA_EVENTS_QUEUE, TA_EVENTS_ERROR };
/* The mode: the pass over the non-capture listeners (after the capture ones), an abort's dispatch,
 * which returns undefined, and whether a listener threw; above them, the position in the queue. */
enum { TA_EVENTS_SECOND_PASS = 1, TA_EVENTS_ABORT = 2, TA_EVENTS_THREW = 4, TA_EVENTS_QUEUED = 8 };
/* The steps: the next listener, a listener object's handleEvent read, a listener's call returned. */
enum { TA_EVENTS_NEXT, TA_EVENTS_HANDLE_READ, TA_EVENTS_CALLED };

static ta_binary64 ta_events_undefined(void)
{
    return ta_pack_value(TA_VOID, 0);
}

/* Element index of an internal array, undefined past its end or for a value that is not an array. */
static ta_binary64 ta_events_read(const ta_tinyscript_executor *state, ta_binary64 array, uint32_t index)
{
    const ta_array *elements = ta_tag_kind(array.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(array)) : NULL;
    if (!elements || index >= elements->length) return ta_events_undefined();
    return (ta_binary64){.bits = ta_array_element(state, elements, index)};
}

static uint32_t ta_events_length(const ta_tinyscript_executor *state, ta_binary64 array)
{
    const ta_array *elements = ta_tag_kind(array.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(array)) : NULL;
    return elements ? elements->length : 0;
}

typedef struct { ta_binary64 array; uint32_t index; ta_binary64 value; } ta_events_write;

static bool ta_events_store(ta_tinyscript_executor *state, const ta_events_write *write)
{
    if (!ta_push_slot(state, write->array) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, write->index)) ||
        !ta_push_slot(state, write->value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

static unsigned ta_events_flags(const ta_tinyscript_executor *state, ta_binary64 array, uint32_t index)
{
    ta_binary64 flags = ta_events_read(state, array, index);
    return ta_tag_kind(flags.bits) == TA_NUMBER ? (unsigned)flags.number : 0;
}

/* The primitive of a boxed record of the brand, undefined for any other value. */
typedef struct { ta_binary64 value; unsigned brand, other; } ta_events_branded;

static ta_binary64 ta_events_primitive(const ta_tinyscript_executor *state, const ta_events_branded *branded)
{
    if (ta_tag_kind(branded->value.bits) != TA_RECORD) return ta_events_undefined();
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(branded->value), TA_OBJECT_RECORD);
    if (!object || (object->value.ordinary.brand != branded->brand && object->value.ordinary.brand != branded->other))
        return ta_events_undefined();
    return ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
}

/* An EventTarget's or an AbortSignal's state, undefined for another value. */
static ta_binary64 ta_target_state(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_events_primitive(state, &(ta_events_branded){value, TA_BRAND_EVENTTARGET, TA_BRAND_ABORTSIGNAL});
}

/* An Event's fields, undefined for another value. */
static ta_binary64 ta_event_fields(const ta_tinyscript_executor *state, ta_binary64 value)
{
    return ta_events_primitive(state, &(ta_events_branded){value, TA_BRAND_EVENT, TA_BRAND_EVENT});
}

/* Whether two strings are the same, into *same. */
typedef struct { ta_binary64 left, right; bool *same; } ta_events_comparison;

static bool ta_events_same(ta_tinyscript_executor *state, const ta_events_comparison *comparison)
{
    if (!ta_push_slot(state, comparison->left) || !ta_push_slot(state, comparison->right) ||
        !ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL)) return false;
    *comparison->same = ta_pop(state) != 0;
    return true;
}

/* Whether a listener counts: not removed, and its signal, if any, not aborted. */
static bool ta_listener_live(const ta_tinyscript_executor *state, ta_binary64 listener)
{
    if (ta_events_flags(state, listener, TA_LISTENER_FLAGS) & TA_LISTENER_REMOVED) return false;
    ta_binary64 signal = ta_events_read(state, listener, TA_LISTENER_SIGNAL);
    return ta_tag_kind(signal.bits) == TA_VOID ||
        ta_tag_kind(ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_REASON).bits) == TA_VOID;
}

/* Dependent signals (DOM 3.2, "create a dependent abort signal"). A signal's state holds, after its
 * reason, its source signals (an array, possibly empty, for a dependent signal; undefined for any
 * other) and the dependent signals that follow it. A source holds a dependent weakly, through a
 * weak reference, so a dependent nothing else reaches is collected; while the dependent has
 * listeners and is not aborted, its sources hold it itself, so its listeners still run. */
static bool ta_signal_aborted(const ta_tinyscript_executor *state, ta_binary64 signal)
{
    return ta_tag_kind(ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_REASON).bits) != TA_VOID;
}

/* A source's entry's signal: the entry itself, or its weak reference's target (undefined once
 * collected). */
static ta_binary64 ta_dependent_signal(const ta_tinyscript_executor *state, ta_binary64 entry)
{
    if (ta_tag_kind(entry.bits) != TA_WEAK_REF) return entry;
    const ta_object *reference = ta_object_at(state, ta_unpack_scalar(entry), TA_OBJECT_WEAK_REF);
    return reference ? (ta_binary64){.bits = reference->value.weak_target} : ta_events_undefined();
}

/* The entry by which a source holds the signal: the signal itself (strong) or a weak reference. */
typedef struct { ta_binary64 signal; bool strong; ta_binary64 *entry; } ta_dependent_hold;

static bool ta_dependent_entry(ta_tinyscript_executor *state, const ta_dependent_hold *hold)
{
    ta_binary64 signal = hold->signal, *entry = hold->entry;
    *entry = signal;
    if (hold->strong) return true;
    /* Not through WeakRef's constructor, which keeps its target alive for the job. */
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_WEAK_REF, .value.weak_target = signal.bits})) return false;
    *entry = ta_pack_value(TA_WEAK_REF, ta_pop(state));
    return true;
}

/* Each of the signal's sources holds it strongly or weakly. */
static bool ta_signal_hold(ta_tinyscript_executor *state, ta_binary64 signal, bool strong)
{
    ta_binary64 sources = ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_SOURCES);
    uint32_t count = ta_events_length(state, sources);
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 dependents = ta_events_read(state, ta_target_state(state, ta_events_read(state, sources, i)), TA_SIGNAL_DEPENDENTS);
        uint32_t length = ta_events_length(state, dependents);
        for (uint32_t j = 0; j < length; ++j) {
            ta_binary64 entry = ta_events_read(state, dependents, j);
            if (ta_dependent_signal(state, entry).bits != signal.bits || (ta_tag_kind(entry.bits) != TA_WEAK_REF) == strong) continue;
            if (!ta_dependent_entry(state, &(ta_dependent_hold){signal, strong, &entry}) || !ta_events_store(state, &(ta_events_write){dependents, j, entry})) return false;
        }
    }
    return true;
}

/* A new array stored at the holder's index. */
static bool ta_events_new_array(ta_tinyscript_executor *state, ta_binary64 holder, uint32_t index)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    return ta_events_store(state, &(ta_events_write){holder, index, ta_pack_value(TA_ARRAY, ta_pop(state))});
}

/* The source added to the dependent's sources, once, and the dependent, weakly, to the source's
 * dependents. Those drop the entries of the signals collected meanwhile each time their length
 * reaches a power of two, so an append costs a constant amortized. */
static bool ta_signal_follow(ta_tinyscript_executor *state, ta_binary64 dependent, ta_binary64 source)
{
    ta_binary64 holder = ta_target_state(state, dependent), sources = ta_events_read(state, holder, TA_SIGNAL_SOURCES);
    uint32_t count = ta_events_length(state, sources);
    for (uint32_t i = 0; i < count; ++i)
        if (ta_events_read(state, sources, i).bits == source.bits) return true;
    if (!ta_events_store(state, &(ta_events_write){sources, count, source})) return false;
    ta_binary64 origin = ta_target_state(state, source), dependents = ta_events_read(state, origin, TA_SIGNAL_DEPENDENTS), entry;
    uint32_t kept = ta_events_length(state, dependents);
    if (kept >= 8 && !(kept & (kept - 1))) { /* Compacted into a new array. */
        ta_binary64 old = dependents;
        if (!ta_events_new_array(state, origin, TA_SIGNAL_DEPENDENTS)) return false;
        dependents = ta_events_read(state, origin, TA_SIGNAL_DEPENDENTS);
        uint32_t length = kept;
        kept = 0;
        for (uint32_t j = 0; j < length; ++j) {
            ta_binary64 each = ta_events_read(state, old, j);
            if (ta_tag_kind(ta_dependent_signal(state, each).bits) == TA_VOID) continue;
            if (!ta_events_store(state, &(ta_events_write){dependents, kept++, each})) return false;
        }
    } else if (ta_tag_kind(dependents.bits) != TA_ARRAY) {
        if (!ta_events_new_array(state, origin, TA_SIGNAL_DEPENDENTS)) return false;
        dependents = ta_events_read(state, origin, TA_SIGNAL_DEPENDENTS);
    }
    return ta_dependent_entry(state, &(ta_dependent_hold){dependent, false, &entry}) && ta_events_store(state, &(ta_events_write){dependents, kept, entry});
}

bool ta_signal_dependent(ta_tinyscript_executor *state, ta_binary64 signals)
{
    if (!ta_signal_new(state)) return false;
    ta_binary64 result = *ta_peek(state, 0), holder = ta_target_state(state, result);
    uint32_t count = ta_events_length(state, signals);
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 signal = ta_events_read(state, signals, i);
        if (ta_signal_aborted(state, signal))
            return ta_events_store(state, &(ta_events_write){holder, TA_SIGNAL_REASON,
                ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_REASON)});
    }
    if (!ta_events_new_array(state, holder, TA_SIGNAL_SOURCES)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 signal = ta_events_read(state, signals, i);
        ta_binary64 sources = ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_SOURCES);
        if (ta_tag_kind(sources.bits) != TA_ARRAY) {
            if (!ta_signal_follow(state, result, signal)) return false;
            continue;
        }
        uint32_t length = ta_events_length(state, sources);
        for (uint32_t j = 0; j < length; ++j)
            if (!ta_signal_follow(state, result, ta_events_read(state, sources, j))) return false;
    }
    return true;
}

/* AbortSignal.any(signals): a dependent signal following each, read from an array in C; another
 * iterable is refused by name, since iterating it calls guest code. */
bool ta_signal_any(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 signals = call->args.count ? call->args.values[0] : ta_events_undefined();
    uint8_t kind = ta_tag_kind(signals.bits);
    if (kind != TA_ARRAY) {
        if (ta_object_type(kind)) return ta_unsupported(state, "AbortSignal.any of an iterable other than an array");
        return ta_language_error(state, TA_ERROR_TYPEERROR, "AbortSignal.any: the signals are not iterable");
    }
    uint32_t count = ta_events_length(state, signals);
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 signal = ta_events_read(state, signals, i);
        if (ta_tag_kind(signal.bits) == TA_ACCESSOR) return ta_unsupported(state, "AbortSignal.any of an array with an index getter");
        if (ta_tag_kind(ta_events_primitive(state, &(ta_events_branded){signal, TA_BRAND_ABORTSIGNAL, TA_BRAND_ABORTSIGNAL}).bits) != TA_ARRAY)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "AbortSignal.any: an element is not an AbortSignal");
    }
    return ta_signal_dependent(state, signals);
}

bool ta_signal_abort(ta_tinyscript_executor *state, const ta_signal_abortion *abortion)
{
    ta_binary64 signal = abortion->signal, reason = abortion->reason, holder = ta_target_state(state, signal);
    if (abortion->queue) *abortion->queue = ta_events_undefined();
    if (ta_tag_kind(holder.bits) != TA_ARRAY) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_signal_aborted(state, signal)) return true;
    if (ta_tag_kind(reason.bits) == TA_VOID) {
        if (!ta_exception_new(state, "AbortError", "This operation was aborted")) return false;
        reason = ta_pop_slot(state);
    }
    if (!ta_events_store(state, &(ta_events_write){holder, TA_SIGNAL_REASON, reason}) ||
        !ta_array_from_arguments(state, (ta_native_arguments){&signal, 1}, false)) return false;
    ta_binary64 queue = ta_pop_slot(state), dependents = ta_events_read(state, holder, TA_SIGNAL_DEPENDENTS);
    uint32_t count = 1, length = ta_events_length(state, dependents);
    for (uint32_t i = 0; i < length; ++i) {
        ta_binary64 dependent = ta_dependent_signal(state, ta_events_read(state, dependents, i));
        if (ta_tag_kind(dependent.bits) == TA_VOID || ta_signal_aborted(state, dependent)) continue;
        if (!ta_events_store(state, &(ta_events_write){ta_target_state(state, dependent), TA_SIGNAL_REASON, reason}) ||
            !ta_events_store(state, &(ta_events_write){queue, count++, dependent})) return false;
    }
    /* Aborted, none follows it any more, and its sources need not keep it. */
    if (!ta_events_store(state, &(ta_events_write){holder, TA_SIGNAL_DEPENDENTS, ta_events_undefined()})) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_signal_hold(state, ta_events_read(state, queue, i), false)) return false;
    if (abortion->queue) *abortion->queue = queue;
    return true;
}

/* The first position from start in an abort's queue whose signal has listeners, or its length. */
static uint32_t ta_abort_next(const ta_tinyscript_executor *state, ta_binary64 queue, uint32_t start)
{
    uint32_t length = ta_events_length(state, queue);
    for (; start < length; ++start)
        if (ta_tag_kind(ta_events_read(state, ta_target_state(state, ta_events_read(state, queue, start)), TA_TARGET_LISTENERS).bits) != TA_VOID)
            break;
    return start;
}

/* The target's list replaced by a new one: its live listeners but dropped, then added unless it is
 * undefined; undefined when none is left. */
typedef struct { ta_binary64 target, dropped, added; } ta_listener_edit;

static bool ta_listeners_replace(ta_tinyscript_executor *state, const ta_listener_edit *edit)
{
    ta_binary64 holder = ta_target_state(state, edit->target), old = ta_events_read(state, holder, TA_TARGET_LISTENERS);
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 list = ta_pack_value(TA_ARRAY, ta_pop(state));
    uint32_t count = 0, length = ta_events_length(state, old);
    for (uint32_t index = 0; index < length; ++index) {
        ta_binary64 listener = ta_events_read(state, old, index);
        if (listener.bits == edit->dropped.bits || !ta_listener_live(state, listener)) continue;
        if (!ta_events_store(state, &(ta_events_write){list, count++, listener})) return false;
    }
    if (ta_tag_kind(edit->added.bits) != TA_VOID && !ta_events_store(state, &(ta_events_write){list, count++, edit->added})) return false;
    if (!ta_events_store(state, &(ta_events_write){holder, TA_TARGET_LISTENERS, count ? list : ta_events_undefined()})) return false;
    /* A dependent signal with listeners is held by its sources itself (ta_signal_hold). */
    bool dependent = ta_tag_kind(ta_events_read(state, holder, TA_SIGNAL_SOURCES).bits) == TA_ARRAY;
    return !dependent || ta_signal_aborted(state, edit->target) || ta_signal_hold(state, edit->target, count != 0);
}

/* A listener marked removed and taken out of its target's list. */
static bool ta_listener_remove(ta_tinyscript_executor *state, ta_binary64 target, ta_binary64 listener)
{
    unsigned flags = ta_events_flags(state, listener, TA_LISTENER_FLAGS) | TA_LISTENER_REMOVED;
    return ta_events_store(state, &(ta_events_write){listener, TA_LISTENER_FLAGS, ta_pack_value(TA_NUMBER, flags)}) &&
        ta_listeners_replace(state, &(ta_listener_edit){target, listener, ta_events_undefined()});
}

/* The target's live listener of the type, callback and capture (a handler: of the type, flagged
 * TA_LISTENER_HANDLER), undefined for none. */
typedef struct { ta_binary64 target, type, callback; unsigned flags; } ta_listener_match;

static bool ta_listener_find(ta_tinyscript_executor *state, const ta_listener_match *match, ta_binary64 *found)
{
    *found = ta_events_undefined();
    ta_binary64 list = ta_events_read(state, ta_target_state(state, match->target), TA_TARGET_LISTENERS);
    uint32_t length = ta_events_length(state, list);
    unsigned key = match->flags & (TA_LISTENER_CAPTURE | TA_LISTENER_HANDLER);
    for (uint32_t index = 0; index < length; ++index) {
        ta_binary64 listener = ta_events_read(state, list, index);
        bool same;
        if (!ta_listener_live(state, listener) ||
            (ta_events_flags(state, listener, TA_LISTENER_FLAGS) & (TA_LISTENER_CAPTURE | TA_LISTENER_HANDLER)) != key ||
            (!(key & TA_LISTENER_HANDLER) && ta_events_read(state, listener, TA_LISTENER_CALLBACK).bits != match->callback.bits)) continue;
        if (!ta_events_same(state, &(ta_events_comparison){ta_events_read(state, listener, TA_LISTENER_TYPE), match->type, &same})) return false;
        if (same) {
            *found = listener;
            return true;
        }
    }
    return true;
}

/* A listener appended to the target's list. */
static bool ta_listener_add(ta_tinyscript_executor *state, const ta_listener_match *match, ta_binary64 signal)
{
    const ta_binary64 fields[TA_LISTENER_WIDTH] = {match->type, match->callback, ta_pack_value(TA_NUMBER, match->flags), signal};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_LISTENER_WIDTH}, false)) return false;
    return ta_listeners_replace(state, &(ta_listener_edit){match->target, ta_events_undefined(), ta_pop_slot(state)});
}

/* A member of a dictionary, read without a call: undefined when it is absent; an accessor is refused,
 * since a native calls no guest code. */
typedef struct { ta_binary64 dictionary; const char *name; ta_binary64 *value; } ta_events_member;

static bool ta_events_member_of(ta_tinyscript_executor *state, const ta_events_member *member)
{
    *member->value = ta_events_undefined();
    uint8_t kind = ta_tag_kind(member->dictionary.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The options are not an object");
    ta_key key;
    if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){member->dictionary, &key}, &raw);
    ta_accessor_descriptor accessor;
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_accessor_pair(state, raw, &accessor))
        return ta_unsupported(state, "an event option that is an accessor (a native calls no guest code)");
    member->value->bits = raw;
    return true;
}

/* A boolean's ToBoolean, as a flag. */
typedef struct { ta_binary64 value; unsigned flag, *flags; } ta_events_truth;

static bool ta_events_truth_of(ta_tinyscript_executor *state, const ta_events_truth *truth)
{
    if (!ta_push_slot(state, truth->value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    if (ta_pop(state) != 0) *truth->flags |= truth->flag;
    return true;
}

typedef struct { ta_binary64 dictionary; const char *name; unsigned flag, *flags; } ta_events_option;

static bool ta_events_flag_of(ta_tinyscript_executor *state, const ta_events_option *option)
{
    ta_binary64 value;
    return ta_events_member_of(state, &(ta_events_member){option->dictionary, option->name, &value}) &&
        ta_events_truth_of(state, &(ta_events_truth){value, option->flag, option->flags});
}

/* A DOMString argument: ToString, a Symbol a TypeError. */
static bool ta_events_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string)
{
    if (ta_tag_kind(value.bits) == TA_STRING) {
        *string = value;
        return true;
    }
    if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    if (!ta_value_string(state, value)) return false;
    *string = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* A new event over the prototype (Event.prototype for one that is not a record), pushed. */
typedef struct { ta_binary64 prototype, type; unsigned flags; } ta_event_creation;

static bool ta_event_new(ta_tinyscript_executor *state, const ta_event_creation *creation)
{
    ta_binary64 prototype = creation->prototype;
    if (ta_tag_kind(prototype.bits) != TA_RECORD &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_EVENT), &prototype)) return false;
    const ta_binary64 fields[TA_EVENT_WIDTH] = {creation->type, ta_pack_value(TA_NULL, 0), ta_pack_value(TA_NULL, 0),
        ta_pack_value(TA_NUMBER, creation->flags), ta_pack_value(TA_NUMBER, 0)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_EVENT_WIDTH}, false)) return false;
    ta_binary64 array = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), array)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_EVENT;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* new EventTarget() and new Event(type, init). */
bool ta_events_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    if (call->id == TA_NATIVE_GLOBAL_EVENTTARGET) {
        if (ta_tag_kind(prototype.bits) != TA_RECORD &&
            !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_EVENTTARGET), &prototype)) return false;
        const ta_binary64 fields[] = {ta_events_undefined()};
        if (!ta_array_from_arguments(state, (ta_native_arguments){fields, 1}, false)) return false;
        ta_binary64 holder = ta_pop_slot(state);
        if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), holder)) return false;
        double handle = ta_pop(state);
        ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_EVENTTARGET;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
    }
    if (!call->args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "Failed to construct 'Event': 1 argument required, but only 0 present");
    ta_binary64 type, init = call->args.count > 1 ? call->args.values[1] : ta_events_undefined();
    unsigned flags = TA_EVENT_INITIALIZED;
    if (!ta_events_string(state, call->args.values[0], &type) ||
        !ta_events_flag_of(state, &(ta_events_option){init, "bubbles", TA_EVENT_BUBBLES, &flags}) ||
        !ta_events_flag_of(state, &(ta_events_option){init, "cancelable", TA_EVENT_CANCELABLE, &flags}) ||
        !ta_events_flag_of(state, &(ta_events_option){init, "composed", TA_EVENT_COMPOSED, &flags})) return false;
    return ta_event_new(state, &(ta_event_creation){prototype, type, flags});
}

/* addEventListener's and removeEventListener's options: capture, and for an add once, passive and
 * signal; a value that is not an object is capture's, converted to a boolean. */
typedef struct { ta_binary64 options, *signal; unsigned *flags; } ta_listener_options;

static bool ta_listener_options_of(ta_tinyscript_executor *state, const ta_listener_options *options)
{
    *options->flags = 0;
    if (!ta_object_type(ta_tag_kind(options->options.bits)))
        return ta_events_truth_of(state, &(ta_events_truth){options->options, TA_LISTENER_CAPTURE, options->flags});
    if (!ta_events_flag_of(state, &(ta_events_option){options->options, "capture", TA_LISTENER_CAPTURE, options->flags})) return false;
    if (!options->signal) return true;
    if (!ta_events_flag_of(state, &(ta_events_option){options->options, "once", TA_LISTENER_ONCE, options->flags}) ||
        !ta_events_flag_of(state, &(ta_events_option){options->options, "passive", TA_LISTENER_PASSIVE, options->flags}) ||
        !ta_events_member_of(state, &(ta_events_member){options->options, "signal", options->signal})) return false;
    ta_binary64 signal = *options->signal;
    if (ta_tag_kind(signal.bits) != TA_VOID &&
        ta_tag_kind(ta_events_primitive(state, &(ta_events_branded){signal, TA_BRAND_ABORTSIGNAL, TA_BRAND_ABORTSIGNAL}).bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The signal option is not an AbortSignal");
    return true;
}

/* addEventListener(type, callback, options) and removeEventListener(type, callback, options). */
static bool ta_listener_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    bool add = call->id == TA_NATIVE_PROTO_EVENTTARGET_ADDEVENTLISTENER;
    ta_binary64 undefined = ta_events_undefined(), type, signal = undefined;
    if (call->args.count < 2)
        return ta_language_error(state, TA_ERROR_TYPEERROR, add ? "addEventListener: 2 arguments required" : "removeEventListener: 2 arguments required");
    ta_binary64 callback = call->args.values[1];
    uint8_t kind = ta_tag_kind(callback.bits);
    unsigned flags;
    if (!ta_events_string(state, call->args.values[0], &type)) return false;
    if (kind != TA_VOID && kind != TA_NULL && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The listener is not an object");
    if (!ta_listener_options_of(state, &(ta_listener_options){call->args.count > 2 ? call->args.values[2] : undefined,
            add ? &signal : NULL, &flags})) return false;
    if (kind == TA_VOID || kind == TA_NULL) return ta_push_slot(state, undefined);
    ta_listener_match match = {call->receiver, type, callback, flags};
    ta_binary64 found;
    if (!ta_listener_find(state, &match, &found)) return false;
    if (!add) return (ta_tag_kind(found.bits) == TA_VOID || ta_listener_remove(state, call->receiver, found)) && ta_push_slot(state, undefined);
    bool aborted = ta_tag_kind(signal.bits) != TA_VOID &&
        ta_tag_kind(ta_events_read(state, ta_target_state(state, signal), TA_SIGNAL_REASON).bits) != TA_VOID;
    if (ta_tag_kind(found.bits) == TA_VOID && !aborted && !ta_listener_add(state, &match, signal)) return false;
    return ta_push_slot(state, undefined);
}

/* An AbortSignal's onabort: its handler's callback, or null; and its setter, which replaces the
 * callback, adds the handler where none is, or removes it for a value that is not an object. */
bool ta_event_handler(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 undefined = ta_events_undefined(), type;
    if (!ta_ascii_value(state, ta_text("abort"))) return false;
    type = ta_pop_slot(state);
    ta_listener_match match = {call->receiver, type, undefined, TA_LISTENER_HANDLER};
    ta_binary64 handler;
    if (!ta_listener_find(state, &match, &handler)) return false;
    bool present = ta_tag_kind(handler.bits) != TA_VOID;
    if (call->id == TA_NATIVE_GET_ABORTSIGNAL_ABORT_EVENT)
        return ta_push_slot(state, present ? ta_events_read(state, handler, TA_LISTENER_CALLBACK) : ta_pack_value(TA_NULL, 0));
    ta_binary64 value = call->args.count ? call->args.values[0] : undefined;
    if (!ta_object_type(ta_tag_kind(value.bits)))
        return (!present || ta_listener_remove(state, call->receiver, handler)) && ta_push_slot(state, undefined);
    if (present) return ta_events_store(state, &(ta_events_write){handler, TA_LISTENER_CALLBACK, value}) && ta_push_slot(state, undefined);
    match.callback = value;
    return ta_listener_add(state, &match, undefined) && ta_push_slot(state, undefined);
}

/* A dispatch's start (DOM 2.9, dispatch, steps 1 to 5 for a target with no parent): an
 * InvalidStateError for an event dispatched already or not initialized; else the event at the
 * target, its trusted flag the dispatcher's. */
typedef struct { ta_binary64 target, event; bool trusted; } ta_event_dispatch;

static bool ta_event_begin(ta_tinyscript_executor *state, const ta_event_dispatch *dispatch)
{
    ta_binary64 fields = ta_event_fields(state, dispatch->event);
    unsigned flags = ta_events_flags(state, fields, TA_EVENT_FLAGS);
    if (flags & TA_EVENT_DISPATCH || !(flags & TA_EVENT_INITIALIZED)) {
        if (!ta_exception_new(state, "InvalidStateError", "The event is already being dispatched or is not initialized")) return false;
        return ta_throw_pending(state, ta_pop_slot(state));
    }
    flags = (flags & ~(unsigned)(TA_PHASE_MASK | TA_EVENT_TRUSTED)) | TA_EVENT_DISPATCH | TA_PHASE_AT_TARGET |
        (dispatch->trusted ? TA_EVENT_TRUSTED : 0);
    return ta_events_store(state, &(ta_events_write){fields, TA_EVENT_TARGET, dispatch->target}) &&
        ta_events_store(state, &(ta_events_write){fields, TA_EVENT_CURRENT, dispatch->target}) &&
        ta_events_store(state, &(ta_events_write){fields, TA_EVENT_FLAGS, ta_pack_value(TA_NUMBER, flags)});
}

/* A dispatch's end (steps 9 to 12): no phase and no current target, its flags cleared; *result
 * whether it was not cancelled. */
static bool ta_event_end(ta_tinyscript_executor *state, ta_binary64 event, bool *result)
{
    ta_binary64 fields = ta_event_fields(state, event);
    unsigned flags = ta_events_flags(state, fields, TA_EVENT_FLAGS);
    *result = !(flags & TA_EVENT_CANCELED);
    flags &= ~(unsigned)(TA_PHASE_MASK | TA_EVENT_DISPATCH | TA_EVENT_STOP | TA_EVENT_STOP_IMMEDIATE | TA_EVENT_PASSIVE);
    return ta_events_store(state, &(ta_events_write){fields, TA_EVENT_CURRENT, ta_pack_value(TA_NULL, 0)}) &&
        ta_events_store(state, &(ta_events_write){fields, TA_EVENT_FLAGS, ta_pack_value(TA_NUMBER, flags)});
}

static bool ta_events_answer(ta_tinyscript_executor *state, const ta_iterator_method *call, ta_binary64 value)
{
    state->hot.value_count = call->base;
    return ta_push_slot(state, value) && (!call->truth_result || ta_boolean_result(state));
}

/* A new trusted abort event, not cancelable, into *event. */
static bool ta_abort_event(ta_tinyscript_executor *state, ta_binary64 *event)
{
    if (!ta_ascii_value(state, ta_text("abort"))) return false;
    ta_binary64 type = ta_pop_slot(state);
    if (!ta_event_new(state, &(ta_event_creation){ta_events_undefined(), type, TA_EVENT_INITIALIZED})) return false;
    *event = ta_pop_slot(state);
    return true;
}

/* dispatchEvent(event) and AbortController.prototype.abort(reason) where guest code can run: the
 * listeners, if any, called on the events driver. An abort aborts the signal and its dependents
 * first (nothing once it is aborted already), then dispatches a trusted abort event at each of them
 * that has listeners, the signal first. */
bool ta_events_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_events_undefined(), receiver = call->frame[0];
    ta_binary64 first = call->count ? call->frame[2] : undefined, target = receiver, event = first, queue = undefined;
    unsigned mode = 0;
    if (call->id == TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT) {
        target = ta_events_primitive(state, &(ta_events_branded){receiver, TA_BRAND_ABORTCONTROLLER, TA_BRAND_ABORTCONTROLLER});
        if (ta_tag_kind(target.bits) != TA_RECORD) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an AbortController");
        if (!ta_signal_abort(state, &(ta_signal_abortion){target, first, &queue})) return false;
        uint32_t position = ta_abort_next(state, queue, 0);
        if (position >= ta_events_length(state, queue)) return ta_events_answer(state, call, undefined);
        if (!ta_abort_event(state, &event)) return false;
        target = ta_events_read(state, queue, position);
        mode = TA_EVENTS_ABORT | position * TA_EVENTS_QUEUED;
    } else {
        if (ta_tag_kind(ta_target_state(state, receiver).bits) != TA_ARRAY)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an EventTarget");
        if (ta_tag_kind(ta_event_fields(state, first).bits) != TA_ARRAY)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "dispatchEvent: parameter 1 is not of type 'Event'");
    }
    if (!ta_event_begin(state, &(ta_event_dispatch){target, event, (mode & TA_EVENTS_ABORT) != 0})) return false;
    ta_binary64 list = ta_events_read(state, ta_target_state(state, target), TA_TARGET_LISTENERS);
    if (ta_tag_kind(list.bits) == TA_VOID) {
        bool result;
        if (!ta_event_end(state, event, &result)) return false;
        return ta_events_answer(state, call, ta_pack_value(TA_BOOLEAN, result));
    }
    const ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {target, event, list, ta_pack_value(TA_NUMBER, 0), ta_pack_value(TA_NUMBER, mode),
        queue, undefined};
    state->hot.value_count = call->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_EVENTS, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_EVENTS_NEXT);
    return true;
}

/* The dispatch's end: an abort's next signal in its queue that has listeners dispatched a new abort
 * event; else the first error a listener threw, or the result. */
static bool ta_events_finish(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    bool result;
    if (!ta_event_end(state, locals[TA_EVENTS_EVENT], &result)) return false;
    unsigned mode = (unsigned)locals[TA_EVENTS_MODE].number;
    if (mode & TA_EVENTS_ABORT) {
        uint32_t position = ta_abort_next(state, locals[TA_EVENTS_QUEUE], mode / TA_EVENTS_QUEUED + 1);
        if (position < ta_events_length(state, locals[TA_EVENTS_QUEUE])) {
            ta_binary64 event, target = ta_events_read(state, locals[TA_EVENTS_QUEUE], position);
            if (!ta_abort_event(state, &event) || !ta_event_begin(state, &(ta_event_dispatch){target, event, true})) return false;
            locals = driver->locals;
            locals[TA_EVENTS_TARGET] = target;
            locals[TA_EVENTS_EVENT] = event;
            locals[TA_EVENTS_LIST] = ta_events_read(state, ta_target_state(state, target), TA_TARGET_LISTENERS);
            locals[TA_EVENTS_INDEX].number = 0;
            locals[TA_EVENTS_MODE].number = (mode & (TA_EVENTS_ABORT | TA_EVENTS_THREW)) | position * TA_EVENTS_QUEUED;
            ta_driver_continue(driver, TA_EVENTS_NEXT);
            return true;
        }
    }
    if (mode & TA_EVENTS_THREW) return ta_driver_throw(state, driver, locals[TA_EVENTS_ERROR]);
    return ta_driver_return(state, driver, mode & TA_EVENTS_ABORT ? ta_events_undefined() : ta_pack_value(TA_BOOLEAN, result));
}

/* The listener the last step took. */
static ta_binary64 ta_events_current(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_events_read(state, driver->locals[TA_EVENTS_LIST], (uint32_t)driver->locals[TA_EVENTS_INDEX].number - 1);
}

/* A listener's error, the first kept (DOM 2.10, inner invoke, step 10: reported). */
static void ta_events_caught(ta_frame *driver, ta_binary64 error)
{
    unsigned mode = (unsigned)driver->locals[TA_EVENTS_MODE].number;
    if (mode & TA_EVENTS_THREW) return;
    driver->locals[TA_EVENTS_MODE].number = mode | TA_EVENTS_THREW;
    driver->locals[TA_EVENTS_ERROR] = error;
}

/* The listener's callback called with the event, this the target; a listener object's handleEvent
 * read first, a request when it is a getter. */
static bool ta_events_call(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 listener)
{
    ta_binary64 callback = ta_events_read(state, listener, TA_LISTENER_CALLBACK), event = driver->locals[TA_EVENTS_EVENT];
    if (ta_callable(callback))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){callback, driver->locals[TA_EVENTS_TARGET], &event, 1, TA_EVENTS_CALLED});
    if (ta_events_flags(state, listener, TA_LISTENER_FLAGS) & TA_LISTENER_HANDLER) { /* A handler that is not callable is skipped. */
        ta_driver_continue(driver, TA_EVENTS_NEXT);
        return true;
    }
    if (!ta_ascii_value(state, ta_text("handleEvent"))) return false;
    ta_binary64 key = ta_pop_slot(state), method;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){callback, key, TA_EVENTS_HANDLE_READ, &method});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    if (!ta_callable(method)) {
        if (!ta_ascii_value(state, ta_text("The listener's handleEvent is not a function"))) return false;
        ta_binary64 message = ta_pop_slot(state);
        if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_TYPEERROR, {&message, 1}, ta_events_undefined()})) return false;
        ta_events_caught(driver, ta_pop_slot(state));
        ta_driver_continue(driver, TA_EVENTS_NEXT);
        return true;
    }
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, callback, &event, 1, TA_EVENTS_CALLED});
}

/* The next listener of the event's type for this pass (DOM 2.10, inner invoke), or the next pass,
 * or the end: none is left, or stopImmediatePropagation was called. */
static bool ta_events_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, fields = ta_event_fields(state, locals[TA_EVENTS_EVENT]);
    ta_binary64 type = ta_events_read(state, fields, TA_EVENT_TYPE);
    for (;;) {
        if (ta_events_flags(state, fields, TA_EVENT_FLAGS) & TA_EVENT_STOP_IMMEDIATE) return ta_events_finish(state, driver);
        uint32_t index = (uint32_t)locals[TA_EVENTS_INDEX].number;
        unsigned mode = (unsigned)locals[TA_EVENTS_MODE].number;
        if (index >= ta_events_length(state, locals[TA_EVENTS_LIST])) {
            if (mode & TA_EVENTS_SECOND_PASS) return ta_events_finish(state, driver);
            locals[TA_EVENTS_MODE].number = mode | TA_EVENTS_SECOND_PASS;
            locals[TA_EVENTS_INDEX].number = 0;
            continue;
        }
        locals[TA_EVENTS_INDEX].number = index + 1;
        ta_binary64 listener = ta_events_read(state, locals[TA_EVENTS_LIST], index);
        unsigned flags = ta_events_flags(state, listener, TA_LISTENER_FLAGS);
        bool same;
        if (!ta_listener_live(state, listener) || !(flags & TA_LISTENER_CAPTURE) != !!(mode & TA_EVENTS_SECOND_PASS)) continue;
        if (!ta_events_same(state, &(ta_events_comparison){ta_events_read(state, listener, TA_LISTENER_TYPE), type, &same})) return false;
        if (!same) continue;
        if (flags & TA_LISTENER_ONCE && !ta_listener_remove(state, locals[TA_EVENTS_TARGET], listener)) return false;
        if (flags & TA_LISTENER_PASSIVE) {
            unsigned event_flags = ta_events_flags(state, fields, TA_EVENT_FLAGS) | TA_EVENT_PASSIVE;
            if (!ta_events_store(state, &(ta_events_write){fields, TA_EVENT_FLAGS, ta_pack_value(TA_NUMBER, event_flags)})) return false;
        }
        return ta_events_call(state, driver, listener);
    }
}

/* A listener's call done: its error kept; a handler's false cancels the event (HTML 8.1.8.1, the
 * event handler processing algorithm); the passive flag cleared. */
static bool ta_events_called(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 fields = ta_event_fields(state, driver->locals[TA_EVENTS_EVENT]);
    unsigned flags = ta_events_flags(state, fields, TA_EVENT_FLAGS);
    if (input->how == TA_DRIVER_INPUT_THREW) ta_events_caught(driver, input->value);
    else if (input->value.bits == ta_pack_value(TA_BOOLEAN, 0).bits && input->step == TA_EVENTS_CALLED &&
             ta_events_flags(state, ta_events_current(state, driver), TA_LISTENER_FLAGS) & TA_LISTENER_HANDLER &&
             (flags & (TA_EVENT_CANCELABLE | TA_EVENT_PASSIVE)) == TA_EVENT_CANCELABLE) flags |= TA_EVENT_CANCELED;
    flags &= ~(unsigned)TA_EVENT_PASSIVE;
    return ta_events_store(state, &(ta_events_write){fields, TA_EVENT_FLAGS, ta_pack_value(TA_NUMBER, flags)}) && ta_events_next(state, driver);
}

bool ta_events_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    switch (input->step) {
        case TA_EVENTS_NEXT: return ta_events_next(state, driver);
        case TA_EVENTS_HANDLE_READ: {
            if (input->how == TA_DRIVER_INPUT_THREW) return ta_events_called(state, driver, input);
            ta_binary64 listener = ta_events_current(state, driver), callback = ta_events_read(state, listener, TA_LISTENER_CALLBACK);
            ta_binary64 event = driver->locals[TA_EVENTS_EVENT];
            if (!ta_callable(input->value)) {
                if (!ta_ascii_value(state, ta_text("The listener's handleEvent is not a function"))) return false;
                ta_binary64 message = ta_pop_slot(state);
                if (!ta_invoke_error(state, &(ta_error_construction){TA_ERROR_TYPEERROR, {&message, 1}, ta_events_undefined()})) return false;
                return ta_events_called(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_THREW, TA_EVENTS_HANDLE_READ, ta_pop_slot(state)});
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){input->value, callback, &event, 1, TA_EVENTS_CALLED});
        }
        case TA_EVENTS_CALLED: return ta_events_called(state, driver, input);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* Event.prototype's members on an event: its fields read, or its flags changed. */
static bool ta_event_member(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 fields = ta_event_fields(state, call->receiver), undefined = ta_events_undefined();
    if (ta_tag_kind(fields.bits) != TA_ARRAY) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an Event");
    unsigned flags = ta_events_flags(state, fields, TA_EVENT_FLAGS), changed = flags;
    ta_binary64 first = call->args.count ? call->args.values[0] : undefined;
    bool cancel = (flags & (TA_EVENT_CANCELABLE | TA_EVENT_PASSIVE)) == TA_EVENT_CANCELABLE;
    switch (call->id) {
        case TA_NATIVE_GET_EVENT_TYPE: return ta_push_slot(state, ta_events_read(state, fields, TA_EVENT_TYPE));
        case TA_NATIVE_GET_EVENT_TARGET: case TA_NATIVE_GET_EVENT_SRCELEMENT: return ta_push_slot(state, ta_events_read(state, fields, TA_EVENT_TARGET));
        case TA_NATIVE_GET_EVENT_CURRENTTARGET: return ta_push_slot(state, ta_events_read(state, fields, TA_EVENT_CURRENT));
        case TA_NATIVE_GET_EVENT_TIMESTAMP: return ta_push_slot(state, ta_events_read(state, fields, TA_EVENT_STAMP));
        case TA_NATIVE_GET_EVENT_EVENTPHASE: return ta_push_slot(state, ta_pack_value(TA_NUMBER, flags & TA_PHASE_MASK));
        case TA_NATIVE_GET_EVENT_BUBBLES: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_BUBBLES)));
        case TA_NATIVE_GET_EVENT_CANCELABLE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_CANCELABLE)));
        case TA_NATIVE_GET_EVENT_COMPOSED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_COMPOSED)));
        case TA_NATIVE_GET_EVENT_DEFAULTPREVENTED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_CANCELED)));
        case TA_NATIVE_GET_EVENT_RETURNVALUE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !(flags & TA_EVENT_CANCELED)));
        case TA_NATIVE_GET_EVENT_ISTRUSTED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_TRUSTED)));
        case TA_NATIVE_GET_EVENT_CANCELBUBBLE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, !!(flags & TA_EVENT_STOP)));
        case TA_NATIVE_PROTO_EVENT_COMPOSEDPATH: {
            ta_binary64 current = ta_events_read(state, fields, TA_EVENT_CURRENT);
            bool dispatching = ta_tag_kind(current.bits) != TA_NULL;
            return ta_array_from_arguments(state, (ta_native_arguments){&current, dispatching ? 1 : 0}, false);
        }
        case TA_NATIVE_PROTO_EVENT_PREVENTDEFAULT: if (cancel) changed |= TA_EVENT_CANCELED; break;
        case TA_NATIVE_PROTO_EVENT_STOPPROPAGATION: changed |= TA_EVENT_STOP; break;
        case TA_NATIVE_PROTO_EVENT_STOPIMMEDIATEPROPAGATION: changed |= TA_EVENT_STOP | TA_EVENT_STOP_IMMEDIATE; break;
        case TA_NATIVE_SET_EVENT_CANCELBUBBLE: case TA_NATIVE_SET_EVENT_RETURNVALUE: {
            unsigned set = 0;
            if (!ta_events_truth_of(state, &(ta_events_truth){first, 1, &set})) return false;
            if (call->id == TA_NATIVE_SET_EVENT_CANCELBUBBLE && set) changed |= TA_EVENT_STOP;
            if (call->id == TA_NATIVE_SET_EVENT_RETURNVALUE && !set && cancel) changed |= TA_EVENT_CANCELED;
            break;
        }
        default: { /* initEvent(type, bubbles, cancelable): nothing during a dispatch (DOM 2.5, initialize). */
            if (!call->args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "initEvent: 1 argument required");
            ta_binary64 type;
            if (!ta_events_string(state, first, &type)) return false;
            if (flags & TA_EVENT_DISPATCH) break;
            changed = (flags & (TA_PHASE_MASK | TA_EVENT_COMPOSED | TA_EVENT_PASSIVE)) | TA_EVENT_INITIALIZED;
            if (!ta_events_truth_of(state, &(ta_events_truth){call->args.count > 1 ? call->args.values[1] : undefined, TA_EVENT_BUBBLES, &changed}) ||
                !ta_events_truth_of(state, &(ta_events_truth){call->args.count > 2 ? call->args.values[2] : undefined, TA_EVENT_CANCELABLE, &changed}) ||
                !ta_events_store(state, &(ta_events_write){fields, TA_EVENT_TYPE, type}) ||
                !ta_events_store(state, &(ta_events_write){fields, TA_EVENT_TARGET, ta_pack_value(TA_NULL, 0)})) return false;
            if (changed == flags) return ta_push_slot(state, undefined);
            break;
        }
    }
    if (changed != flags && !ta_events_store(state, &(ta_events_write){fields, TA_EVENT_FLAGS, ta_pack_value(TA_NUMBER, changed)})) return false;
    return ta_push_slot(state, undefined);
}

/* EventTarget's and Event's members, and a call of either without new: the natives from
 * TA_NATIVE_GLOBAL_EVENTTARGET to TA_NATIVE_GET_EVENT_TYPE. dispatchEvent here is a call where no
 * guest code can run: answered when the target has no listener, else refused. */
bool ta_events_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    switch (call->id) {
        case TA_NATIVE_GLOBAL_EVENTTARGET: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor EventTarget requires 'new'");
        case TA_NATIVE_GLOBAL_EVENT: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Event requires 'new'");
        case TA_NATIVE_PROTO_EVENTTARGET_ADDEVENTLISTENER: case TA_NATIVE_PROTO_EVENTTARGET_REMOVEEVENTLISTENER:
        case TA_NATIVE_PROTO_EVENTTARGET_DISPATCHEVENT: break;
        default: return ta_event_member(state, call);
    }
    if (ta_tag_kind(ta_target_state(state, call->receiver).bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an EventTarget");
    if (call->id != TA_NATIVE_PROTO_EVENTTARGET_DISPATCHEVENT) return ta_listener_method(state, call);
    if (ta_tag_kind(ta_events_read(state, ta_target_state(state, call->receiver), TA_TARGET_LISTENERS).bits) != TA_VOID)
        return ta_unsupported(state, "dispatchEvent with listeners where no guest code can run");
    ta_binary64 frame[3] = {call->receiver, ta_pack_value(TA_NATIVE, call->id), call->args.count ? call->args.values[0] : ta_events_undefined()};
    return ta_events_start(state, &(ta_iterator_method){call->id, frame, call->args.count ? 1 : 0, state->hot.value_count, false});
}

/* A member of a prototype in WebIDL's order: a method, or an accessor's getter and setter. */
typedef struct { const char *name; uint16_t method, getter, setter; } ta_events_entry;

static const ta_events_entry ta_events_members[] = {
    {"addEventListener", TA_NATIVE_PROTO_EVENTTARGET_ADDEVENTLISTENER, 0, 0},
    {"removeEventListener", TA_NATIVE_PROTO_EVENTTARGET_REMOVEEVENTLISTENER, 0, 0},
    {"dispatchEvent", TA_NATIVE_PROTO_EVENTTARGET_DISPATCHEVENT, 0, 0},
    {"type", 0, TA_NATIVE_GET_EVENT_TYPE, 0}, {"target", 0, TA_NATIVE_GET_EVENT_TARGET, 0},
    {"srcElement", 0, TA_NATIVE_GET_EVENT_SRCELEMENT, 0}, {"currentTarget", 0, TA_NATIVE_GET_EVENT_CURRENTTARGET, 0},
    {"composedPath", TA_NATIVE_PROTO_EVENT_COMPOSEDPATH, 0, 0}, {"eventPhase", 0, TA_NATIVE_GET_EVENT_EVENTPHASE, 0},
    {"stopPropagation", TA_NATIVE_PROTO_EVENT_STOPPROPAGATION, 0, 0},
    {"cancelBubble", 0, TA_NATIVE_GET_EVENT_CANCELBUBBLE, TA_NATIVE_SET_EVENT_CANCELBUBBLE},
    {"stopImmediatePropagation", TA_NATIVE_PROTO_EVENT_STOPIMMEDIATEPROPAGATION, 0, 0},
    {"bubbles", 0, TA_NATIVE_GET_EVENT_BUBBLES, 0}, {"cancelable", 0, TA_NATIVE_GET_EVENT_CANCELABLE, 0},
    {"returnValue", 0, TA_NATIVE_GET_EVENT_RETURNVALUE, TA_NATIVE_SET_EVENT_RETURNVALUE},
    {"preventDefault", TA_NATIVE_PROTO_EVENT_PREVENTDEFAULT, 0, 0}, {"defaultPrevented", 0, TA_NATIVE_GET_EVENT_DEFAULTPREVENTED, 0},
    {"composed", 0, TA_NATIVE_GET_EVENT_COMPOSED, 0}, {"isTrusted", 0, TA_NATIVE_GET_EVENT_ISTRUSTED, 0},
    {"timeStamp", 0, TA_NATIVE_GET_EVENT_TIMESTAMP, 0}, {"initEvent", TA_NATIVE_PROTO_EVENT_INITEVENT, 0, 0},
};
enum { TA_EVENT_MEMBERS_FIRST = 3, TA_EVENTS_MEMBER_COUNT = sizeof ta_events_members / sizeof ta_events_members[0] };

static const char *const ta_event_phases[] = {"NONE", "CAPTURING_PHASE", "AT_TARGET", "BUBBLING_PHASE"};

/* Event's phase constants, read-only and permanent, on the record (WebIDL 3.7.5): the interface
 * object's and the prototype's. */
bool ta_event_constants_on(ta_tinyscript_executor *state, ta_record *record)
{
    for (size_t index = 0; index < sizeof ta_event_phases / sizeof ta_event_phases[0]; ++index) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(ta_event_phases[index])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = key.permanent = true;
        ta_note_read_only_key(state, &key);
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NUMBER, (double)index).bits};
        if (!ta_record_put(record, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return true;
}

/* EventTarget.prototype or Event.prototype (native is the constructor), over Object.prototype: the
 * constructor, the members (enumerable and configurable), @@toStringTag and, for Event, the phase
 * constants; its handle pushed. */
bool ta_events_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool target = native == TA_NATIVE_GLOBAL_EVENTTARGET;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    size_t first = target ? 0 : TA_EVENT_MEMBERS_FIRST, end = target ? TA_EVENT_MEMBERS_FIRST : TA_EVENTS_MEMBER_COUNT;
    for (size_t index = first; index < end; ++index) {
        const ta_events_entry *member = &ta_events_members[index];
        ta_key key;
        if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NATIVE, member->method).bits};
        if (!member->method) {
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, member->getter),
                member->setter ? ta_pack_value(TA_NATIVE, member->setter) : ta_events_undefined()};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        }
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(target ? "EventTarget" : "Event")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    if (!target && !ta_event_constants_on(state, ta_new_record_at(state, handle))) return false;
    return ta_push(state, handle);
}
