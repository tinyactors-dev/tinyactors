/* Web-platform built-ins of the DOM standard: AbortController and AbortSignal (3.1, 3.2). An
 * AbortSignal is an EventTarget (events.c): a boxed record of brand TA_BRAND_ABORTSIGNAL whose
 * primitive is the array of its state, its listener list (TA_TARGET_LISTENERS) and its abort reason
 * (TA_SIGNAL_REASON), undefined while it is not aborted (abort() with no reason gives an AbortError
 * DOMException, so an aborted signal's reason is never undefined). An AbortController is a boxed
 * record of brand TA_BRAND_ABORTCONTROLLER whose primitive is its signal. AbortController.abort's
 * abort event is dispatched on the events driver (events.c); AbortSignal.any and AbortSignal.timeout
 * are refused by name: they need dependent signals and the host's clock. */
#include "builtin.h"

static const ta_boxed_record *ta_abort_box(const ta_tinyscript_executor *state, ta_binary64 value, unsigned brand)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == brand ? (const ta_boxed_record *)object->value.ordinary.record : NULL;
}

/* A signal's state, an array, and its element index (undefined for none). */
static ta_binary64 ta_signal_field(const ta_tinyscript_executor *state, ta_binary64 signal, uint32_t index)
{
    const ta_boxed_record *box = ta_abort_box(state, signal, TA_BRAND_ABORTSIGNAL);
    const ta_array *fields = box && ta_tag_kind(box->primitive.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(box->primitive)) : NULL;
    if (!fields || index >= fields->length) return ta_pack_value(TA_VOID, 0);
    return (ta_binary64){.bits = ta_array_element(state, fields, index)};
}

/* A new AbortSignal, not aborted and with no listeners, pushed. */
static bool ta_signal_new(ta_tinyscript_executor *state)
{
    ta_binary64 prototype;
    const ta_binary64 fields[TA_SIGNAL_WIDTH] = {ta_pack_value(TA_VOID, 0), ta_pack_value(TA_VOID, 0)};
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ABORTSIGNAL), &prototype) ||
        !ta_array_from_arguments(state, (ta_native_arguments){fields, TA_SIGNAL_WIDTH}, false)) return false;
    ta_binary64 state_array = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), state_array)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_ABORTSIGNAL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_signal_abort(ta_tinyscript_executor *state, ta_binary64 signal, ta_binary64 reason)
{
    const ta_boxed_record *box = ta_abort_box(state, signal, TA_BRAND_ABORTSIGNAL);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(ta_signal_field(state, signal, TA_SIGNAL_REASON).bits) != TA_VOID) return true;
    if (ta_tag_kind(reason.bits) == TA_VOID) {
        if (!ta_exception_new(state, "AbortError", "This operation was aborted")) return false;
        reason = ta_pop_slot(state);
    }
    if (!ta_push_slot(state, ta_abort_box(state, signal, TA_BRAND_ABORTSIGNAL)->primitive) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_SIGNAL_REASON)) || !ta_push_slot(state, reason) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* new AbortController(): a controller and its signal, not aborted. */
bool ta_abort_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    if (call->id == TA_NATIVE_GLOBAL_ABORTSIGNAL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal constructor");
    ta_binary64 prototype;
    if (!ta_signal_new(state) ||
        !ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    if (ta_tag_kind(prototype.bits) != TA_RECORD &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ABORTCONTROLLER), &prototype)) return false;
    ta_binary64 signal = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), signal)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_ABORTCONTROLLER;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* AbortController's and AbortSignal's members and statics, and a call of either without new. */
bool ta_abort_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    uint32_t id = call->id;
    ta_binary64 first = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    switch (id) {
        case TA_NATIVE_GLOBAL_ABORTCONTROLLER: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor AbortController requires 'new'");
        case TA_NATIVE_GLOBAL_ABORTSIGNAL: return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal constructor");
        case TA_NATIVE_STATIC_ABORTSIGNAL_ABORT:
            return ta_signal_new(state) && ta_signal_abort(state, *ta_peek(state, 0), first);
        case TA_NATIVE_STATIC_ABORTSIGNAL_TIMEOUT: return ta_unsupported(state, "AbortSignal.timeout, which needs the host's timers");
        case TA_NATIVE_STATIC_ABORTSIGNAL_ANY: return ta_unsupported(state, "AbortSignal.any");
        case TA_NATIVE_GET_ABORTCONTROLLER_SIGNAL: case TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT: {
            const ta_boxed_record *controller = ta_abort_box(state, call->receiver, TA_BRAND_ABORTCONTROLLER);
            if (!controller) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an AbortController");
            ta_binary64 signal = controller->primitive;
            if (id == TA_NATIVE_GET_ABORTCONTROLLER_SIGNAL) return ta_push_slot(state, signal);
            /* Where guest code can run, abort is events.c's, which dispatches the abort event. */
            if (ta_tag_kind(ta_signal_field(state, signal, TA_SIGNAL_REASON).bits) == TA_VOID &&
                ta_tag_kind(ta_signal_field(state, signal, TA_TARGET_LISTENERS).bits) != TA_VOID)
                return ta_unsupported(state, "abort with abort listeners where no guest code can run");
            return ta_signal_abort(state, signal, first) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        }
        default: break;
    }
    const ta_boxed_record *signal = ta_abort_box(state, call->receiver, TA_BRAND_ABORTSIGNAL);
    if (!signal) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an AbortSignal");
    ta_binary64 reason = ta_signal_field(state, call->receiver, TA_SIGNAL_REASON);
    bool aborted = ta_tag_kind(reason.bits) != TA_VOID;
    switch (id) {
        case TA_NATIVE_GET_ABORTSIGNAL_ABORTED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, aborted));
        case TA_NATIVE_GET_ABORTSIGNAL_REASON: return ta_push_slot(state, reason);
        case TA_NATIVE_PROTO_ABORTSIGNAL_THROWIFABORTED:
            return aborted ? ta_throw_pending(state, reason) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        default: return ta_event_handler(state, call); /* onabort's getter and setter (events.c). */
    }
}

/* A member of a prototype in WebIDL's order: a method, or an accessor's getter and setter. */
typedef struct { const char *name; uint16_t method, getter, setter; } ta_abort_member;

static const ta_abort_member ta_abort_members[] = {
    {"signal", 0, TA_NATIVE_GET_ABORTCONTROLLER_SIGNAL, 0}, {"abort", TA_NATIVE_PROTO_ABORTCONTROLLER_ABORT, 0, 0},
    {"aborted", 0, TA_NATIVE_GET_ABORTSIGNAL_ABORTED, 0}, {"reason", 0, TA_NATIVE_GET_ABORTSIGNAL_REASON, 0},
    {"throwIfAborted", TA_NATIVE_PROTO_ABORTSIGNAL_THROWIFABORTED, 0, 0},
    {"onabort", 0, TA_NATIVE_GET_ABORTSIGNAL_ABORT_EVENT, TA_NATIVE_SET_ABORTSIGNAL_ABORT_EVENT},
};
enum { TA_ABORT_SIGNAL_FIRST = 2, TA_ABORT_MEMBER_COUNT = sizeof ta_abort_members / sizeof ta_abort_members[0] };

/* AbortController.prototype, over Object.prototype, or AbortSignal.prototype, over
 * EventTarget.prototype (native is the constructor): the constructor, the members (enumerable and
 * configurable) and @@toStringTag; its handle pushed. */
bool ta_abort_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool controller = native == TA_NATIVE_GLOBAL_ABORTCONTROLLER;
    ta_binary64 base;
    if (!ta_ensure_root(state)) return false;
    if (!controller && !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_EVENTTARGET), &base)) return false;
    if (!ta_new_record(state, controller ? ta_object_prototype(state) : ta_record_at(state, ta_unpack_scalar(base)), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    size_t first = controller ? 0 : TA_ABORT_SIGNAL_FIRST, end = controller ? TA_ABORT_SIGNAL_FIRST : TA_ABORT_MEMBER_COUNT;
    for (size_t index = first; index < end; ++index) {
        const ta_abort_member *member = &ta_abort_members[index];
        ta_key key;
        if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NATIVE, member->method).bits};
        if (!member->method) {
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, member->getter),
                member->setter ? ta_pack_value(TA_NATIVE, member->setter) : ta_pack_value(TA_VOID, 0)};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        }
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(controller ? "AbortController" : "AbortSignal")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}
