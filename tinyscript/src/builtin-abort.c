/* Web-platform built-ins of the DOM standard: AbortController and AbortSignal (3.1, 3.2), as values.
 * An AbortSignal is a boxed record of brand TA_BRAND_ABORTSIGNAL whose primitive is its abort reason,
 * undefined while it is not aborted (abort() with no reason gives an AbortError DOMException, so an
 * aborted signal's reason is never undefined). An AbortController is a boxed record of brand
 * TA_BRAND_ABORTCONTROLLER whose primitive is its signal. Event listeners, onabort, AbortSignal.any
 * and AbortSignal.timeout are refused by name: they need guest calls and the host's clock. */
#include "builtin.h"

static const ta_boxed_record *ta_abort_box(const ta_tinyscript_executor *state, ta_binary64 value, unsigned brand)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == brand ? (const ta_boxed_record *)object->value.ordinary.record : NULL;
}

/* A new AbortSignal, not aborted, pushed. */
static bool ta_signal_new(ta_tinyscript_executor *state)
{
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ABORTSIGNAL), &prototype) ||
        !ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), ta_pack_value(TA_VOID, 0))) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_ABORTSIGNAL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* The signal aborted with the reason, or an AbortError DOMException for undefined; nothing when it
 * is aborted already (DOM 3.2, "signal abort"). */
static bool ta_signal_abort(ta_tinyscript_executor *state, ta_binary64 signal, ta_binary64 reason)
{
    const ta_boxed_record *box = ta_abort_box(state, signal, TA_BRAND_ABORTSIGNAL);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(box->primitive.bits) != TA_VOID) return true;
    if (ta_tag_kind(reason.bits) == TA_VOID) {
        if (!ta_exception_new(state, "AbortError", "This operation was aborted")) return false;
        reason = ta_pop_slot(state);
        box = ta_abort_box(state, signal, TA_BRAND_ABORTSIGNAL);
    }
    ta_boxed_record *writable = (ta_boxed_record *)ta_writable_record(state, &box->ordinary);
    if (!writable) return false;
    writable->primitive = reason;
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
            return ta_signal_abort(state, signal, first) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        }
        default: break;
    }
    const ta_boxed_record *signal = ta_abort_box(state, call->receiver, TA_BRAND_ABORTSIGNAL);
    if (!signal) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not an AbortSignal");
    ta_binary64 reason = signal->primitive;
    bool aborted = ta_tag_kind(reason.bits) != TA_VOID;
    switch (id) {
        case TA_NATIVE_GET_ABORTSIGNAL_ABORTED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, aborted));
        case TA_NATIVE_GET_ABORTSIGNAL_REASON: return ta_push_slot(state, reason);
        case TA_NATIVE_PROTO_ABORTSIGNAL_THROWIFABORTED:
            return aborted ? ta_throw_pending(state, reason) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_NATIVE_GET_ABORTSIGNAL_ABORT_EVENT: return ta_push_slot(state, ta_pack_value(TA_NULL, 0)); /* No handler is ever set. */
        default: /* onabort's setter. An EventHandler attribute takes null for a value that is not an object: nothing to store. */
            if (!ta_object_type(ta_tag_kind(first.bits))) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            return ta_unsupported(state, "AbortSignal's onabort handler");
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

/* AbortController.prototype or AbortSignal.prototype (native is the constructor), over
 * Object.prototype: the constructor, the members (enumerable and configurable) and @@toStringTag;
 * its handle pushed. AbortSignal's EventTarget methods are its prototype's own until EventTarget
 * exists. */
bool ta_abort_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool controller = native == TA_NATIVE_GLOBAL_ABORTCONTROLLER;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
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
