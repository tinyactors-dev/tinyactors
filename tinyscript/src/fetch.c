/* Web-platform built-ins of the Fetch standard: Request and Response (5.4, 5.5), as values; fetch
 * itself is a host capability. A Request or Response is a boxed record of brand TA_BRAND_REQUEST or
 * TA_BRAND_RESPONSE whose primitive is the array of its fields (TA_REQUEST_*, TA_RESPONSE_*). A
 * body is null, a string (from a string, a URLSearchParams or another primitive) or an ArrayBuffer
 * holding a copy of a BufferSource's bytes, which nothing else sees; a Blob, a FormData and a
 * ReadableStream are refused by name, as are the readers that give those (blob, formData, body).
 * text, json, arrayBuffer and bytes give a promise, settled at once: a string reads as its UTF-8
 * and bytes as their UTF-8 decoding.
 * Headers guards are not built. A Request's signal is a dependent AbortSignal of its own, which
 * follows its init's signal or its input Request's. In runtime.h's layer, not a builtin-*.c, for
 * the promises. */
#include "builtin.h"
#include "runtime.h"

enum {
    TA_REQUEST_METHOD, TA_REQUEST_URL, TA_REQUEST_HEADERS, TA_REQUEST_BODY, TA_REQUEST_USED, TA_REQUEST_SIGNAL, TA_REQUEST_MODE,
    TA_REQUEST_CREDENTIALS, TA_REQUEST_CACHE, TA_REQUEST_REDIRECT, TA_REQUEST_REFERRER, TA_REQUEST_POLICY, TA_REQUEST_INTEGRITY,
    TA_REQUEST_KEEPALIVE, TA_REQUEST_WIDTH
};
enum {
    TA_RESPONSE_TYPE, TA_RESPONSE_URL, TA_RESPONSE_STATUS, TA_RESPONSE_STATUS_TEXT, TA_RESPONSE_HEADERS, TA_RESPONSE_BODY,
    TA_RESPONSE_USED, TA_RESPONSE_REDIRECTED, TA_RESPONSE_WIDTH
};

/* The fields of a Request (brand TA_BRAND_REQUEST) or a Response, or NULL; *ref is their array's. */
typedef struct { ta_binary64 value; unsigned brand; double *ref; } ta_fetch_object;

static const ta_array *ta_fetch_fields(const ta_tinyscript_executor *state, const ta_fetch_object *object)
{
    if (ta_tag_kind(object->value.bits) != TA_RECORD) return NULL;
    const ta_object *slot = ta_object_at(state, ta_unpack_scalar(object->value), TA_OBJECT_RECORD);
    if (!slot || slot->value.ordinary.brand != object->brand) return NULL;
    *object->ref = ta_unpack_scalar(((const ta_boxed_record *)slot->value.ordinary.record)->primitive);
    return ta_array_at(state, *object->ref);
}

static ta_binary64 ta_field(const ta_array *fields, unsigned index)
{
    return (ta_binary64){.bits = ta_array_slots(fields)[index]};
}

/* An ASCII text as a string value. */
static bool ta_fetch_text(ta_tinyscript_executor *state, const char *text, ta_binary64 *value)
{
    if (!ta_ascii_value(state, ta_text(text))) return false;
    *value = ta_pop_slot(state);
    return true;
}

/* A new object of the brand from its fields, over the prototype of new_target (or of the
 * constructor, native), pushed. */
typedef struct { const ta_binary64 *fields; uint32_t count; ta_binary64 new_target; uint32_t native; unsigned brand; } ta_fetch_creation;

static bool ta_fetch_new(ta_tinyscript_executor *state, const ta_fetch_creation *creation)
{
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (ta_tag_kind(creation->new_target.bits) != TA_VOID && !ta_constructor_prototype(state, creation->new_target, &prototype)) return false;
    if (ta_tag_kind(prototype.bits) != TA_RECORD &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, creation->native), &prototype)) return false;
    if (!ta_push_slot(state, prototype) || !ta_array_from_arguments(state, (ta_native_arguments){creation->fields, creation->count}, false))
        return false;
    ta_binary64 fields = ta_pop_slot(state);
    prototype = ta_pop_slot(state);
    if (!ta_new_boxed_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), fields)) return false;
    double handle = ta_pop(state);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = (uint8_t)creation->brand;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* A dictionary member (WebIDL 3.2.18): undefined for a dictionary that is undefined or null; a
 * TypeError for another primitive; an accessor refused, since a native calls no guest code. */
typedef struct { ta_binary64 dictionary; const char *name; ta_binary64 *value; } ta_fetch_member;

static bool ta_member_of(ta_tinyscript_executor *state, const ta_fetch_member *member)
{
    *member->value = ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(member->dictionary.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The init argument is not an object");
    ta_key key;
    if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){member->dictionary, &key}, &raw);
    ta_accessor_descriptor accessor;
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_accessor_pair(state, raw, &accessor))
        return ta_unsupported(state, "a Request or Response init member that is an accessor (a native calls no guest code)");
    member->value->bits = raw;
    return true;
}

/* A DOMString or USVString value: ToString, a Symbol a TypeError. */
static bool ta_fetch_string(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *string)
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

/* Whether the string's units are the ASCII text, compared ASCII case-insensitively when folded. */
typedef struct { ta_binary64 string; const char *text; bool folded; } ta_fetch_match;

static bool ta_fetch_matches(const ta_tinyscript_executor *state, const ta_fetch_match *match)
{
    ta_string_view view;
    size_t length = 0;
    while (match->text[length]) ++length;
    if (!ta_string_view_at(state, ta_unpack_scalar(match->string), &view) || view.units.length != 2 * length) return false;
    ta_bytes units = view.units;
    for (size_t i = 0; i < length; ++i) {
        uint16_t unit = (uint16_t)(units.data[2 * i] | units.data[2 * i + 1] << 8);
        if (match->folded && unit >= 'a' && unit <= 'z') unit = (uint16_t)(unit - 32);
        uint16_t expected = (uint8_t)match->text[i];
        if (match->folded && expected >= 'a' && expected <= 'z') expected = (uint16_t)(expected - 32);
        if (unit != expected) return false;
    }
    return true;
}

/* An enumeration member (WebIDL 3.2.20): the value's string, one of the values (NULL-terminated),
 * else a TypeError; *field keeps its default for undefined. */
typedef struct { ta_binary64 dictionary; const char *name; const char *const *values; ta_binary64 *field; } ta_fetch_enumeration;

static bool ta_enumeration_of(ta_tinyscript_executor *state, const ta_fetch_enumeration *member)
{
    ta_binary64 value, string;
    if (!ta_member_of(state, &(ta_fetch_member){member->dictionary, member->name, &value})) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_fetch_string(state, value, &string)) return false;
    for (const char *const *candidate = member->values; *candidate; ++candidate)
        if (ta_fetch_matches(state, &(ta_fetch_match){string, *candidate, false})) {
            *member->field = string;
            return true;
        }
    return ta_language_error(state, TA_ERROR_TYPEERROR, "The provided value is not a valid enum value of its type");
}

/* A new Headers made from init (undefined for none), pushed. */
static bool ta_fetch_headers(ta_tinyscript_executor *state, ta_binary64 init, ta_binary64 *headers)
{
    ta_binary64 arguments[] = {init};
    if (!ta_headers_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_HEADERS, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_HEADERS),
            {arguments, ta_tag_kind(init.bits) == TA_VOID ? 0u : 1u}})) return false;
    *headers = ta_pop_slot(state);
    return true;
}

/* The bytes of a store, NULL for none. */
static const uint8_t *ta_store_bytes(const ta_tinyscript_executor *state, uint32_t store)
{
    return store ? ta_store_data(state, store) : NULL;
}

/* The bytes a BufferSource (an ArrayBuffer, a typed array or a DataView) holds now, into *bytes;
 * false, with no error, for another value. A detached buffer or a view out of bounds holds none. */
static bool ta_buffer_source(const ta_tinyscript_executor *state, ta_binary64 value, ta_bytes *bytes)
{
    *bytes = (ta_bytes){0};
    if (ta_tag_kind(value.bits) != TA_RECORD) return false;
    const ta_byte_box *typed = ta_byte_array_at(state, value);
    if (typed) {
        *bytes = typed->bytes;
        return true;
    }
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object) return false;
    if (object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER) {
        const ta_buffer_box *buffer = (const ta_buffer_box *)object->value.ordinary.record;
        if (!buffer->detached) *bytes = (ta_bytes){ta_store_bytes(state, buffer->store), buffer->length};
        return true;
    }
    if (object->value.ordinary.brand != TA_BRAND_DATAVIEW) return false;
    const ta_data_view_box *view = (const ta_data_view_box *)object->value.ordinary.record;
    const ta_object *owner = ta_object_at(state, view->buffer, TA_OBJECT_RECORD);
    const ta_buffer_box *buffer = owner ? (const ta_buffer_box *)owner->value.ordinary.record : NULL;
    if (!buffer || buffer->detached || view->offset > buffer->length) return true;
    size_t length = view->tracking ? buffer->length - view->offset : view->length;
    if (view->offset + length <= buffer->length) *bytes = (ta_bytes){ta_store_bytes(state, buffer->store) + view->offset, length};
    return true;
}

/* A new ArrayBuffer holding a copy of a BufferSource's bytes, pushed. */
static bool ta_buffer_copy_of(ta_tinyscript_executor *state, ta_binary64 source)
{
    ta_bytes bytes;
    ta_buffer_source(state, source, &bytes);
    ta_binary64 length = ta_pack_value(TA_NUMBER, (double)bytes.length);
    if (!ta_arraybuffer_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_ARRAYBUFFER, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAYBUFFER),
            {&length, 1}})) return false;
    ta_bytes copy;
    ta_buffer_source(state, *ta_peek(state, 0), &copy);
    ta_buffer_source(state, source, &bytes); /* Read again: the allocation may have moved the stores. */
    if (bytes.length) ta_copy((uint8_t *)(uintptr_t)copy.data, bytes.data, bytes.length);
    return true;
}

/* A body and its type (Fetch 5.2, "extract a body"), the type NULL for none. */
typedef struct { ta_binary64 body; const char *type; } ta_fetch_body;

static bool ta_extract_body(ta_tinyscript_executor *state, ta_binary64 init, ta_fetch_body *out)
{
    uint8_t kind = ta_tag_kind(init.bits);
    *out = (ta_fetch_body){ta_pack_value(TA_NULL, 0), NULL};
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (kind == TA_RECORD) {
        const ta_object *object = ta_object_at(state, ta_unpack_scalar(init), TA_OBJECT_RECORD);
        if (object && object->value.ordinary.brand == TA_BRAND_URLSEARCHPARAMS) {
            if (!ta_url_method(state, &(ta_native_call){TA_NATIVE_PROTO_URLSEARCHPARAMS_TOSTRING, init, {NULL, 0}})) return false;
            *out = (ta_fetch_body){ta_pop_slot(state), "application/x-www-form-urlencoded;charset=UTF-8"};
            return true;
        }
    }
    ta_bytes bytes;
    if (ta_buffer_source(state, init, &bytes)) { /* A BufferSource: a copy of its bytes, no type. */
        if (!ta_buffer_copy_of(state, init)) return false;
        out->body = ta_pop_slot(state);
        return true;
    }
    if (ta_object_type(kind))
        return ta_unsupported(state, "a body that is an object other than a URLSearchParams or a BufferSource (Blob, FormData and ReadableStream bodies)");
    out->type = "text/plain;charset=UTF-8";
    return ta_fetch_string(state, init, &out->body);
}

/* The body's type set as Content-Type unless the headers have one (Fetch 5.4, step 36.4). */
static bool ta_body_type(ta_tinyscript_executor *state, ta_binary64 headers, const char *type)
{
    if (!type) return true;
    ta_binary64 pair[2];
    if (!ta_fetch_text(state, "content-type", &pair[0]) ||
        !ta_headers_method(state, &(ta_native_call){TA_NATIVE_PROTO_HEADERS_HAS, headers, {pair, 1}})) return false;
    if (ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, true).bits) return true;
    if (!ta_fetch_text(state, type, &pair[1]) || !ta_headers_method(state, &(ta_native_call){TA_NATIVE_PROTO_HEADERS_APPEND, headers, {pair, 2}}))
        return false;
    ta_drop(state, 1);
    return true;
}

/* An error of the kind with the message, pushed. */
static bool ta_fetch_error(ta_tinyscript_executor *state, unsigned kind, const char *message)
{
    ta_binary64 text;
    if (!ta_fetch_text(state, message, &text) || !ta_push(state, kind) || !ta_push_slot(state, text) ||
        !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* How a body is read: text(), json(), arrayBuffer() or bytes(). */
enum { TA_BODY_TEXT, TA_BODY_JSON, TA_BODY_ARRAYBUFFER, TA_BODY_BYTES };

/* A body as a string, pushed: a string as it is, bytes UTF-8 decoded (a BOM dropped, an invalid
 * sequence replaced), through a TextDecoder. */
static bool ta_body_text(ta_tinyscript_executor *state, ta_binary64 body)
{
    if (ta_tag_kind(body.bits) == TA_STRING) return ta_push_slot(state, body);
    if (!ta_typedarray_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_UINT8ARRAY, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY),
            {&body, 1}}) ||
        !ta_encoding_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_TEXTDECODER, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TEXTDECODER), {NULL, 0}}))
        return false;
    ta_binary64 decoder = ta_pop_slot(state), view = ta_pop_slot(state);
    return ta_encoding_method(state, &(ta_native_call){TA_NATIVE_PROTO_TEXTDECODER_DECODE, decoder, {&view, 1}});
}

/* A body as a new Uint8Array (bytes) or ArrayBuffer, pushed: a string's UTF-8 through a TextEncoder,
 * a copy of bytes, nothing for null. */
static bool ta_body_bytes(ta_tinyscript_executor *state, ta_binary64 body, bool array)
{
    if (ta_tag_kind(body.bits) == TA_STRING) {
        if (!ta_encoding_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_TEXTENCODER, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TEXTENCODER), {NULL, 0}}))
            return false;
        ta_binary64 encoder = ta_pop_slot(state);
        if (!ta_encoding_method(state, &(ta_native_call){TA_NATIVE_PROTO_TEXTENCODER_ENCODE, encoder, {&body, 1}})) return false;
        if (array) return true;
        ta_binary64 view = ta_pop_slot(state);
        return ta_typedarray_method(state, &(ta_native_call){TA_NATIVE_GET_TYPEDARRAY_BUFFER, view, {NULL, 0}});
    }
    if (!ta_buffer_copy_of(state, body)) return false;
    if (!array) return true;
    ta_binary64 buffer = ta_pop_slot(state);
    return ta_typedarray_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_UINT8ARRAY, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY),
        {&buffer, 1}});
}

/* text(), json(), arrayBuffer() and bytes() (Fetch 5.2, "consume body"): a promise, fulfilled with
 * the body's text, its JSON value, an ArrayBuffer or a Uint8Array of its bytes, or rejected with a
 * TypeError for a body already read or the SyntaxError of JSON that does not parse. Reading marks a
 * body used; a null body reads as "" or no bytes. */
typedef struct { ta_binary64 receiver; double ref; unsigned body, used, as; } ta_body_read;

static bool ta_consume_body(ta_tinyscript_executor *state, const ta_body_read *read)
{
    if (!ta_promise_make(state)) return false;
    ta_binary64 promise = ta_pop_slot(state);
    const ta_array *fields = ta_array_at(state, read->ref);
    ta_binary64 body = ta_field(fields, read->body), outcome;
    bool rejected = ta_field(fields, read->used).bits == ta_pack_value(TA_BOOLEAN, true).bits;
    if (rejected) {
        if (!ta_fetch_error(state, TA_ERROR_TYPEERROR, "Body is unusable: Body has already been read")) return false;
        outcome = ta_pop_slot(state);
    } else {
        if (ta_tag_kind(body.bits) == TA_NULL) {
            if (!ta_fetch_text(state, "", &body)) return false;
        } else {
            ta_array *writable = ta_writable_array(state, fields, read->ref);
            if (!writable) return false;
            ta_array_slots(writable)[read->used] = ta_pack_value(TA_BOOLEAN, true).bits;
        }
        if (read->as >= TA_BODY_ARRAYBUFFER) {
            if (!ta_body_bytes(state, body, read->as == TA_BODY_BYTES)) return false;
        } else if (!ta_body_text(state, body)) return false;
        outcome = body = ta_pop_slot(state);
        if (read->as == TA_BODY_JSON) {
            uint32_t base = state->hot.value_count, running = state->hot.status;
            if (!ta_push_slot(state, body) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0))) return false;
            if (ta_parse_json(state)) outcome = ta_pop_slot(state);
            else {
                /* A language error (the SyntaxError) rejects the promise; anything else ends the call. */
                unsigned kind = state->hot.pending_error;
                if (state->hot.status != running || kind == TA_ERROR_NONE || kind >= TA_ERROR_COUNT) return false;
                const char *message = state->hot.error_message;
                state->hot.pending_error = 0;
                state->hot.value_count = base;
                if (!ta_fetch_error(state, kind, message ? message : "Invalid JSON")) return false;
                outcome = ta_pop_slot(state);
                rejected = true;
            }
        }
    }
    return ta_promise_conclude(state, &(ta_promise_conclusion){promise, outcome, rejected}) && ta_push_slot(state, promise);
}

/* Whether a unit may be in a method, a token (RFC 9110 5.6.2). */
static bool ta_method_unit(uint16_t unit)
{
    if ((unit >= '0' && unit <= '9') || (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z')) return true;
    static const char others[] = "!#$%&'*+-.^_`|~";
    for (size_t i = 0; i < sizeof others - 1; ++i)
        if (unit == (uint8_t)others[i]) return true;
    return false;
}

/* init.method (Fetch 5.4, step 25): a token, not CONNECT, TRACE or TRACK, normalized to upper case
 * when it is one of DELETE, GET, HEAD, OPTIONS, POST and PUT in any case. */
static bool ta_request_method(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *method)
{
    ta_binary64 string;
    ta_string_view view;
    if (!ta_fetch_string(state, value, &string) || !ta_string_view_at(state, ta_unpack_scalar(string), &view)) return false;
    ta_bytes units = view.units;
    bool token = units.length != 0;
    for (size_t i = 0; token && i < units.length / 2; ++i) token = ta_method_unit((uint16_t)(units.data[2 * i] | units.data[2 * i + 1] << 8));
    if (!token) return ta_language_error(state, TA_ERROR_TYPEERROR, "The method is not a valid HTTP method");
    static const char *const forbidden[] = {"CONNECT", "TRACE", "TRACK"};
    for (size_t i = 0; i < sizeof forbidden / sizeof forbidden[0]; ++i)
        if (ta_fetch_matches(state, &(ta_fetch_match){string, forbidden[i], true}))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "The method is a forbidden HTTP method");
    static const char *const normalized[] = {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"};
    for (size_t i = 0; i < sizeof normalized / sizeof normalized[0]; ++i)
        if (ta_fetch_matches(state, &(ta_fetch_match){string, normalized[i], true})) return ta_fetch_text(state, normalized[i], method);
    *method = string;
    return true;
}

/* A URL parsed with no base, as the URL constructor does (a TypeError when it does not parse):
 * its serialization; credentials refused when the caller says. */
typedef struct { ta_binary64 input; bool credentials; ta_binary64 *href; } ta_fetch_url;

static bool ta_parse_fetch_url(ta_tinyscript_executor *state, const ta_fetch_url *request)
{
    ta_binary64 arguments[] = {request->input};
    if (!ta_url_construct(state, &(ta_native_call){TA_NATIVE_GLOBAL_URL, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_URL), {arguments, 1}})) return false;
    ta_binary64 url = ta_pop_slot(state);
    if (request->credentials) {
        static const uint32_t parts[] = {TA_NATIVE_GET_URL_USERNAME, TA_NATIVE_GET_URL_PASSWORD};
        for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i) {
            ta_string_view view;
            if (!ta_url_method(state, &(ta_native_call){parts[i], url, {NULL, 0}}) || !ta_string_view_at(state, ta_unpack_scalar(ta_pop_slot(state)), &view)) return false;
            if (view.units.length) return ta_language_error(state, TA_ERROR_TYPEERROR, "Request cannot be constructed from a URL that includes credentials");
        }
    }
    if (!ta_url_method(state, &(ta_native_call){TA_NATIVE_GET_URL_HREF, url, {NULL, 0}})) return false;
    *request->href = ta_pop_slot(state);
    return true;
}

static bool ta_is_signal(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    return object && object->value.ordinary.brand == TA_BRAND_ABORTSIGNAL;
}

static const char *const ta_request_modes[] = {"same-origin", "no-cors", "cors", "navigate", NULL};
static const char *const ta_request_credentials[] = {"omit", "same-origin", "include", NULL};
static const char *const ta_request_caches[] = {"default", "no-store", "reload", "no-cache", "force-cache", "only-if-cached", NULL};
static const char *const ta_request_redirects[] = {"follow", "error", "manual", NULL};
static const char *const ta_referrer_policies[] = {"", "no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin",
    "origin-when-cross-origin", "strict-origin-when-cross-origin", "unsafe-url", NULL};

/* The members of a RequestInit read into the fields (Fetch 5.4, steps 12 to 37). */
typedef struct { ta_binary64 init, *fields; } ta_request_init;

static bool ta_request_options(ta_tinyscript_executor *state, const ta_request_init *request)
{
    ta_binary64 init = request->init, *fields = request->fields, value;
    if (!ta_member_of(state, &(ta_fetch_member){init, "window", &value})) return false;
    if (ta_tag_kind(value.bits) != TA_VOID && ta_tag_kind(value.bits) != TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The window member of a RequestInit must be null");
    if (!ta_member_of(state, &(ta_fetch_member){init, "referrer", &value})) return false;
    if (ta_tag_kind(value.bits) != TA_VOID) {
        ta_binary64 string;
        if (!ta_fetch_string(state, value, &string)) return false;
        if (!ta_fetch_matches(state, &(ta_fetch_match){string, "", false}) && !ta_fetch_matches(state, &(ta_fetch_match){string, "about:client", false}))
            return ta_unsupported(state, "a Request referrer other than \"\" or \"about:client\"");
        fields[TA_REQUEST_REFERRER] = string;
    }
    if (!ta_enumeration_of(state, &(ta_fetch_enumeration){init, "referrerPolicy", ta_referrer_policies, &fields[TA_REQUEST_POLICY]}) ||
        !ta_enumeration_of(state, &(ta_fetch_enumeration){init, "mode", ta_request_modes, &fields[TA_REQUEST_MODE]}) ||
        !ta_enumeration_of(state, &(ta_fetch_enumeration){init, "credentials", ta_request_credentials, &fields[TA_REQUEST_CREDENTIALS]}) ||
        !ta_enumeration_of(state, &(ta_fetch_enumeration){init, "cache", ta_request_caches, &fields[TA_REQUEST_CACHE]}) ||
        !ta_enumeration_of(state, &(ta_fetch_enumeration){init, "redirect", ta_request_redirects, &fields[TA_REQUEST_REDIRECT]})) return false;
    if (ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_MODE], "navigate", false}))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot construct a Request with a RequestInit whose mode is navigate");
    if (ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_CACHE], "only-if-cached", false}) &&
        !ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_MODE], "same-origin", false}))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The cache only-if-cached can be set only with the mode same-origin");
    if (!ta_member_of(state, &(ta_fetch_member){init, "integrity", &value})) return false;
    if (ta_tag_kind(value.bits) != TA_VOID && !ta_fetch_string(state, value, &fields[TA_REQUEST_INTEGRITY])) return false;
    if (!ta_member_of(state, &(ta_fetch_member){init, "keepalive", &value})) return false;
    if (ta_tag_kind(value.bits) != TA_VOID) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        fields[TA_REQUEST_KEEPALIVE] = ta_pack_value(TA_BOOLEAN, ta_pop(state) != 0);
    }
    if (!ta_member_of(state, &(ta_fetch_member){init, "method", &value})) return false;
    if (ta_tag_kind(value.bits) != TA_VOID && !ta_request_method(state, value, &fields[TA_REQUEST_METHOD])) return false;
    if (!ta_member_of(state, &(ta_fetch_member){init, "signal", &value})) return false;
    if (ta_tag_kind(value.bits) == TA_NULL) fields[TA_REQUEST_SIGNAL] = ta_pack_value(TA_VOID, 0); /* Follows none. */
    else if (ta_tag_kind(value.bits) != TA_VOID) {
        if (!ta_is_signal(state, value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The signal member of a RequestInit is not an AbortSignal");
        fields[TA_REQUEST_SIGNAL] = value;
    }
    return true;
}

/* *signal replaced by a new dependent signal following it, or following none for undefined. */
static bool ta_request_signal(ta_tinyscript_executor *state, ta_binary64 *signal)
{
    bool follows = ta_tag_kind(signal->bits) != TA_VOID;
    if (!ta_array_from_arguments(state, (ta_native_arguments){signal, follows ? 1 : 0}, false)) return false;
    ta_binary64 signals = ta_pop_slot(state);
    if (!ta_signal_dependent(state, signals)) return false;
    *signal = ta_pop_slot(state);
    return true;
}

/* new Request(input, init) (Fetch 5.4). */
static bool ta_request_construct(ta_tinyscript_executor *state, const ta_native_call *call)
{
    ta_binary64 input = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 init = call->args.count > 1 ? call->args.values[1] : ta_pack_value(TA_VOID, 0);
    ta_binary64 fields[TA_REQUEST_WIDTH], value;
    double source_ref = 0;
    const ta_array *source = ta_fetch_fields(state, &(ta_fetch_object){input, TA_BRAND_REQUEST, &source_ref});
    if (source) {
        for (unsigned i = 0; i < TA_REQUEST_WIDTH; ++i) fields[i] = ta_field(source, i);
        if (fields[TA_REQUEST_USED].bits == ta_pack_value(TA_BOOLEAN, true).bits)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot construct a Request with a Request whose body was already used");
    } else {
        static const struct { unsigned field; const char *text; } defaults[] = {
            {TA_REQUEST_METHOD, "GET"}, {TA_REQUEST_MODE, "cors"}, {TA_REQUEST_CREDENTIALS, "same-origin"}, {TA_REQUEST_CACHE, "default"},
            {TA_REQUEST_REDIRECT, "follow"}, {TA_REQUEST_REFERRER, "about:client"}, {TA_REQUEST_POLICY, ""}, {TA_REQUEST_INTEGRITY, ""},
        };
        if (!ta_parse_fetch_url(state, &(ta_fetch_url){input, true, &fields[TA_REQUEST_URL]})) return false;
        for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; ++i)
            if (!ta_fetch_text(state, defaults[i].text, &fields[defaults[i].field])) return false;
        fields[TA_REQUEST_BODY] = ta_pack_value(TA_NULL, 0);
        fields[TA_REQUEST_USED] = fields[TA_REQUEST_KEEPALIVE] = ta_pack_value(TA_BOOLEAN, false);
        fields[TA_REQUEST_SIGNAL] = fields[TA_REQUEST_HEADERS] = ta_pack_value(TA_VOID, 0);
    }
    if (!ta_request_options(state, &(ta_request_init){init, fields})) return false;
    if (ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_MODE], "no-cors", false}) &&
        !ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_METHOD], "GET", false}) &&
        !ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_METHOD], "HEAD", false}) &&
        !ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_METHOD], "POST", false}))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The method is unsupported in no-cors mode");
    /* A dependent signal of its own, following the signal it was given, if any (Fetch 5.4, step 30). */
    if (!ta_request_signal(state, &fields[TA_REQUEST_SIGNAL])) return false;
    if (!ta_member_of(state, &(ta_fetch_member){init, "headers", &value})) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) value = source ? fields[TA_REQUEST_HEADERS] : value;
    if (!ta_fetch_headers(state, value, &fields[TA_REQUEST_HEADERS])) return false;
    if (!ta_member_of(state, &(ta_fetch_member){init, "body", &value})) return false;
    bool get = ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_METHOD], "GET", false}) ||
        ta_fetch_matches(state, &(ta_fetch_match){fields[TA_REQUEST_METHOD], "HEAD", false});
    if (ta_tag_kind(value.bits) != TA_VOID && ta_tag_kind(value.bits) != TA_NULL && get)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Request with GET/HEAD method cannot have body");
    if (ta_tag_kind(value.bits) != TA_VOID) {
        ta_fetch_body body;
        if (!ta_extract_body(state, value, &body) || !ta_body_type(state, fields[TA_REQUEST_HEADERS], body.type)) return false;
        fields[TA_REQUEST_BODY] = body.body;
    } else if (source && ta_tag_kind(fields[TA_REQUEST_BODY].bits) != TA_NULL) {
        /* The input's body moves to the new Request: the input's reads as used (step 41). */
        ta_array *writable = ta_writable_array(state, ta_array_at(state, source_ref), source_ref);
        if (!writable) return false;
        ta_array_slots(writable)[TA_REQUEST_USED] = ta_pack_value(TA_BOOLEAN, true).bits;
    }
    fields[TA_REQUEST_USED] = ta_pack_value(TA_BOOLEAN, false);
    return ta_fetch_new(state, &(ta_fetch_creation){fields, TA_REQUEST_WIDTH, call->receiver, TA_NATIVE_GLOBAL_REQUEST, TA_BRAND_REQUEST});
}

/* A status in [200, 599] (Fetch 5.5, "initialize a response"), from WebIDL's unsigned short. */
static bool ta_response_status(ta_tinyscript_executor *state, ta_binary64 value, double *status)
{
    *status = 200;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    double number = ta_pop(state);
    /* ToUint16: truncated, modulo 2^16. NaN and the infinities give 0, as does a magnitude past 2^63,
     * a multiple of 2048 whose remainder is never in [200, 599] either. */
    bool small = number == number && number > -9223372036854775808.0 && number < 9223372036854775808.0;
    number = small ? (double)((uint64_t)(int64_t)number & UINT64_C(0xFFFF)) : 0;
    *status = number;
    if (number < 200 || number > 599) return ta_language_error(state, TA_ERROR_RANGEERROR, "The status is outside the range [200, 599]");
    return true;
}

/* A Response's parts, before its fields are made. */
typedef struct { const char *type; ta_binary64 url, headers, body, new_target; double status; ta_binary64 status_text; } ta_response_parts;

static bool ta_response_new(ta_tinyscript_executor *state, const ta_response_parts *parts)
{
    ta_binary64 fields[TA_RESPONSE_WIDTH];
    if (!ta_fetch_text(state, parts->type, &fields[TA_RESPONSE_TYPE])) return false;
    fields[TA_RESPONSE_URL] = parts->url;
    fields[TA_RESPONSE_STATUS] = ta_pack_value(TA_NUMBER, parts->status);
    fields[TA_RESPONSE_STATUS_TEXT] = parts->status_text;
    fields[TA_RESPONSE_HEADERS] = parts->headers;
    fields[TA_RESPONSE_BODY] = parts->body;
    fields[TA_RESPONSE_USED] = fields[TA_RESPONSE_REDIRECTED] = ta_pack_value(TA_BOOLEAN, false);
    return ta_fetch_new(state, &(ta_fetch_creation){fields, TA_RESPONSE_WIDTH, parts->new_target, TA_NATIVE_GLOBAL_RESPONSE, TA_BRAND_RESPONSE});
}

/* new Response(body, init) and Response.json(data, init) (Fetch 5.5), body already a string for
 * json, whose type is application/json. */
typedef struct { ta_binary64 body, init, new_target; bool json; } ta_response_input;

static bool ta_response_initialize(ta_tinyscript_executor *state, const ta_response_input *input)
{
    ta_response_parts parts = {.type = "default", .new_target = input->new_target};
    ta_binary64 value;
    if (!ta_member_of(state, &(ta_fetch_member){input->init, "status", &value}) || !ta_response_status(state, value, &parts.status) ||
        !ta_member_of(state, &(ta_fetch_member){input->init, "statusText", &value})) return false;
    if (ta_tag_kind(value.bits) == TA_VOID) {
        if (!ta_fetch_text(state, "", &parts.status_text)) return false;
    } else {
        ta_string_view view;
        if (!ta_fetch_string(state, value, &parts.status_text) || !ta_string_view_at(state, ta_unpack_scalar(parts.status_text), &view)) return false;
        ta_bytes units = view.units;
        for (size_t i = 0; i < units.length / 2; ++i) {
            uint16_t unit = (uint16_t)(units.data[2 * i] | units.data[2 * i + 1] << 8);
            if (unit > 0xFF || unit == '\r' || unit == '\n' || (unit < 0x20 && unit != '\t') || unit == 0x7F)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "The statusText is not a valid reason phrase");
        }
    }
    if (!ta_member_of(state, &(ta_fetch_member){input->init, "headers", &value}) || !ta_fetch_headers(state, value, &parts.headers) ||
        !ta_fetch_text(state, "", &parts.url)) return false;
    ta_fetch_body body = {input->body, "application/json"};
    if (!input->json && !ta_extract_body(state, input->body, &body)) return false;
    double status = parts.status;
    if (ta_tag_kind(body.body.bits) != TA_NULL && (status == 101 || status == 103 || status == 204 || status == 205 || status == 304))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "A Response with a null body status cannot have a body");
    parts.body = body.body;
    return ta_body_type(state, parts.headers, body.type) && ta_response_new(state, &parts);
}

/* Response.error(), Response.redirect(url, status) and Response.json(data, init). */
static bool ta_response_static(ta_tinyscript_executor *state, const ta_native_call *call)
{
    ta_binary64 first = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 second = call->args.count > 1 ? call->args.values[1] : ta_pack_value(TA_VOID, 0);
    ta_response_parts parts = {.type = "default", .body = ta_pack_value(TA_NULL, 0), .new_target = ta_pack_value(TA_VOID, 0)};
    if (!ta_fetch_text(state, "", &parts.url) || !ta_fetch_text(state, "", &parts.status_text) ||
        !ta_fetch_headers(state, ta_pack_value(TA_VOID, 0), &parts.headers)) return false;
    if (call->id == TA_NATIVE_STATIC_RESPONSE_ERROR) {
        parts.type = "error";
        return ta_response_new(state, &parts);
    }
    if (call->id == TA_NATIVE_STATIC_RESPONSE_REDIRECT) {
        ta_binary64 pair[2];
        if (!ta_parse_fetch_url(state, &(ta_fetch_url){first, false, &pair[1]})) return false;
        parts.status = 302;
        if (ta_tag_kind(second.bits) != TA_VOID) {
            if (!ta_push_slot(state, second) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
            parts.status = ta_pop(state);
        }
        double status = parts.status;
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "The status is not a redirect status");
        if (!ta_fetch_text(state, "location", &pair[0]) ||
            !ta_headers_method(state, &(ta_native_call){TA_NATIVE_PROTO_HEADERS_APPEND, parts.headers, {pair, 2}})) return false;
        ta_drop(state, 1);
        return ta_response_new(state, &parts);
    }
    if (!ta_push_slot(state, first) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_stringify_json(state)) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (ta_tag_kind(text.bits) == TA_NULL)
        return ta_unsupported(state, "Response.json of a value with a toJSON, an accessor or a proxy (a native calls no guest code)");
    if (ta_tag_kind(text.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "The data is not JSON serializable");
    return ta_response_initialize(state, &(ta_response_input){text, second, ta_pack_value(TA_VOID, 0), true});
}

bool ta_response_json(ta_tinyscript_executor *state, ta_binary64 text, ta_binary64 init)
{
    return ta_response_initialize(state, &(ta_response_input){text, init, ta_pack_value(TA_VOID, 0), true});
}

bool ta_fetch_construct(ta_tinyscript_executor *state, const ta_native_call *call)
{
    if (call->id == TA_NATIVE_GLOBAL_REQUEST) return ta_request_construct(state, call);
    ta_binary64 body = call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 init = call->args.count > 1 ? call->args.values[1] : ta_pack_value(TA_VOID, 0);
    return ta_response_initialize(state, &(ta_response_input){body, init, call->receiver, false});
}

/* clone() (Fetch 5.4, 5.5): a TypeError once the body is used; the same fields, its own Headers. */
static bool ta_fetch_clone(ta_tinyscript_executor *state, const ta_fetch_object *object)
{
    double ref = *object->ref;
    bool request = object->brand == TA_BRAND_REQUEST;
    uint32_t width = request ? TA_REQUEST_WIDTH : TA_RESPONSE_WIDTH, headers = request ? TA_REQUEST_HEADERS : TA_RESPONSE_HEADERS;
    const ta_array *source = ta_array_at(state, ref);
    if (ta_field(source, request ? TA_REQUEST_USED : TA_RESPONSE_USED).bits == ta_pack_value(TA_BOOLEAN, true).bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot clone a body that was already used");
    ta_binary64 fields[TA_REQUEST_WIDTH];
    for (uint32_t i = 0; i < width; ++i) fields[i] = ta_field(source, i);
    if (!ta_fetch_headers(state, fields[headers], &fields[headers])) return false;
    if (request && !ta_request_signal(state, &fields[TA_REQUEST_SIGNAL])) return false; /* A clone's signal follows this one's. */
    return ta_fetch_new(state, &(ta_fetch_creation){fields, width, ta_pack_value(TA_VOID, 0),
        request ? TA_NATIVE_GLOBAL_REQUEST : TA_NATIVE_GLOBAL_RESPONSE, object->brand});
}

/* Request's and Response's members and statics, and a call of either without new. */
bool ta_fetch_method(ta_tinyscript_executor *state, const ta_native_call *call)
{
    uint32_t id = call->id;
    switch (id) {
        case TA_NATIVE_GLOBAL_REQUEST: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Request requires 'new'");
        case TA_NATIVE_GLOBAL_RESPONSE: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor Response requires 'new'");
        case TA_NATIVE_STATIC_RESPONSE_ERROR: case TA_NATIVE_STATIC_RESPONSE_REDIRECT: case TA_NATIVE_STATIC_RESPONSE_JSON:
            return ta_response_static(state, call);
        default: break;
    }
    bool request = id < TA_NATIVE_GLOBAL_RESPONSE;
    double ref = 0;
    ta_fetch_object object = {call->receiver, request ? TA_BRAND_REQUEST : TA_BRAND_RESPONSE, &ref};
    const ta_array *fields = ta_fetch_fields(state, &object);
    if (!fields) return ta_language_error(state, TA_ERROR_TYPEERROR, request ? "Illegal invocation: not a Request" : "Illegal invocation: not a Response");
    unsigned body = request ? TA_REQUEST_BODY : TA_RESPONSE_BODY, used = request ? TA_REQUEST_USED : TA_RESPONSE_USED;
    ta_binary64 text;
    switch (id) {
        case TA_NATIVE_GET_REQUEST_METHOD: return ta_push_slot(state, ta_field(fields, TA_REQUEST_METHOD));
        case TA_NATIVE_GET_REQUEST_URL: return ta_push_slot(state, ta_field(fields, TA_REQUEST_URL));
        case TA_NATIVE_GET_REQUEST_HEADERS: return ta_push_slot(state, ta_field(fields, TA_REQUEST_HEADERS));
        case TA_NATIVE_GET_REQUEST_DESTINATION: return ta_fetch_text(state, "", &text) && ta_push_slot(state, text);
        case TA_NATIVE_GET_REQUEST_REFERRER: return ta_push_slot(state, ta_field(fields, TA_REQUEST_REFERRER));
        case TA_NATIVE_GET_REQUEST_REFERRERPOLICY: return ta_push_slot(state, ta_field(fields, TA_REQUEST_POLICY));
        case TA_NATIVE_GET_REQUEST_MODE: return ta_push_slot(state, ta_field(fields, TA_REQUEST_MODE));
        case TA_NATIVE_GET_REQUEST_CREDENTIALS: return ta_push_slot(state, ta_field(fields, TA_REQUEST_CREDENTIALS));
        case TA_NATIVE_GET_REQUEST_CACHE: return ta_push_slot(state, ta_field(fields, TA_REQUEST_CACHE));
        case TA_NATIVE_GET_REQUEST_REDIRECT: return ta_push_slot(state, ta_field(fields, TA_REQUEST_REDIRECT));
        case TA_NATIVE_GET_REQUEST_INTEGRITY: return ta_push_slot(state, ta_field(fields, TA_REQUEST_INTEGRITY));
        case TA_NATIVE_GET_REQUEST_KEEPALIVE: return ta_push_slot(state, ta_field(fields, TA_REQUEST_KEEPALIVE));
        case TA_NATIVE_GET_REQUEST_ISRELOADNAVIGATION: case TA_NATIVE_GET_REQUEST_ISHISTORYNAVIGATION:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, false));
        case TA_NATIVE_GET_REQUEST_SIGNAL: return ta_push_slot(state, ta_field(fields, TA_REQUEST_SIGNAL));
        case TA_NATIVE_GET_REQUEST_DUPLEX: return ta_fetch_text(state, "half", &text) && ta_push_slot(state, text);
        case TA_NATIVE_GET_RESPONSE_TYPE: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_TYPE));
        case TA_NATIVE_GET_RESPONSE_URL: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_URL));
        case TA_NATIVE_GET_RESPONSE_REDIRECTED: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_REDIRECTED));
        case TA_NATIVE_GET_RESPONSE_STATUS: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_STATUS));
        case TA_NATIVE_GET_RESPONSE_OK: {
            double status = ta_field(fields, TA_RESPONSE_STATUS).number;
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, status >= 200 && status <= 299));
        }
        case TA_NATIVE_GET_RESPONSE_STATUSTEXT: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_STATUS_TEXT));
        case TA_NATIVE_GET_RESPONSE_HEADERS: return ta_push_slot(state, ta_field(fields, TA_RESPONSE_HEADERS));
        case TA_NATIVE_GET_REQUEST_BODYUSED: case TA_NATIVE_GET_RESPONSE_BODYUSED: return ta_push_slot(state, ta_field(fields, used));
        case TA_NATIVE_GET_REQUEST_BODY: case TA_NATIVE_GET_RESPONSE_BODY:
            if (ta_tag_kind(ta_field(fields, body).bits) == TA_NULL) return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
            return ta_unsupported(state, "a body as a ReadableStream");
        case TA_NATIVE_PROTO_REQUEST_CLONE: case TA_NATIVE_PROTO_RESPONSE_CLONE: return ta_fetch_clone(state, &object);
        case TA_NATIVE_PROTO_REQUEST_TEXT: case TA_NATIVE_PROTO_RESPONSE_TEXT:
            return ta_consume_body(state, &(ta_body_read){call->receiver, ref, body, used, TA_BODY_TEXT});
        case TA_NATIVE_PROTO_REQUEST_JSON: case TA_NATIVE_PROTO_RESPONSE_JSON:
            return ta_consume_body(state, &(ta_body_read){call->receiver, ref, body, used, TA_BODY_JSON});
        case TA_NATIVE_PROTO_REQUEST_ARRAYBUFFER: case TA_NATIVE_PROTO_RESPONSE_ARRAYBUFFER:
            return ta_consume_body(state, &(ta_body_read){call->receiver, ref, body, used, TA_BODY_ARRAYBUFFER});
        case TA_NATIVE_PROTO_REQUEST_BYTES: case TA_NATIVE_PROTO_RESPONSE_BYTES:
            return ta_consume_body(state, &(ta_body_read){call->receiver, ref, body, used, TA_BODY_BYTES});
        default: return ta_unsupported(state, "a body read as a Blob or a FormData");
    }
}

/* A member of a prototype in WebIDL's order: a method or a getter. */
typedef struct { const char *name; uint16_t method, getter; } ta_fetch_member_entry;

static const ta_fetch_member_entry ta_request_members[] = {
    {"method", 0, TA_NATIVE_GET_REQUEST_METHOD}, {"url", 0, TA_NATIVE_GET_REQUEST_URL}, {"headers", 0, TA_NATIVE_GET_REQUEST_HEADERS},
    {"destination", 0, TA_NATIVE_GET_REQUEST_DESTINATION}, {"referrer", 0, TA_NATIVE_GET_REQUEST_REFERRER},
    {"referrerPolicy", 0, TA_NATIVE_GET_REQUEST_REFERRERPOLICY}, {"mode", 0, TA_NATIVE_GET_REQUEST_MODE},
    {"credentials", 0, TA_NATIVE_GET_REQUEST_CREDENTIALS}, {"cache", 0, TA_NATIVE_GET_REQUEST_CACHE},
    {"redirect", 0, TA_NATIVE_GET_REQUEST_REDIRECT}, {"integrity", 0, TA_NATIVE_GET_REQUEST_INTEGRITY},
    {"keepalive", 0, TA_NATIVE_GET_REQUEST_KEEPALIVE}, {"isReloadNavigation", 0, TA_NATIVE_GET_REQUEST_ISRELOADNAVIGATION},
    {"isHistoryNavigation", 0, TA_NATIVE_GET_REQUEST_ISHISTORYNAVIGATION}, {"signal", 0, TA_NATIVE_GET_REQUEST_SIGNAL},
    {"duplex", 0, TA_NATIVE_GET_REQUEST_DUPLEX}, {"clone", TA_NATIVE_PROTO_REQUEST_CLONE, 0},
    {"body", 0, TA_NATIVE_GET_REQUEST_BODY}, {"bodyUsed", 0, TA_NATIVE_GET_REQUEST_BODYUSED},
    {"arrayBuffer", TA_NATIVE_PROTO_REQUEST_ARRAYBUFFER, 0}, {"blob", TA_NATIVE_PROTO_REQUEST_BLOB, 0},
    {"bytes", TA_NATIVE_PROTO_REQUEST_BYTES, 0}, {"formData", TA_NATIVE_PROTO_REQUEST_FORMDATA, 0},
    {"json", TA_NATIVE_PROTO_REQUEST_JSON, 0}, {"text", TA_NATIVE_PROTO_REQUEST_TEXT, 0},
};

static const ta_fetch_member_entry ta_response_members[] = {
    {"type", 0, TA_NATIVE_GET_RESPONSE_TYPE}, {"url", 0, TA_NATIVE_GET_RESPONSE_URL}, {"redirected", 0, TA_NATIVE_GET_RESPONSE_REDIRECTED},
    {"status", 0, TA_NATIVE_GET_RESPONSE_STATUS}, {"ok", 0, TA_NATIVE_GET_RESPONSE_OK}, {"statusText", 0, TA_NATIVE_GET_RESPONSE_STATUSTEXT},
    {"headers", 0, TA_NATIVE_GET_RESPONSE_HEADERS}, {"clone", TA_NATIVE_PROTO_RESPONSE_CLONE, 0},
    {"body", 0, TA_NATIVE_GET_RESPONSE_BODY}, {"bodyUsed", 0, TA_NATIVE_GET_RESPONSE_BODYUSED},
    {"arrayBuffer", TA_NATIVE_PROTO_RESPONSE_ARRAYBUFFER, 0}, {"blob", TA_NATIVE_PROTO_RESPONSE_BLOB, 0},
    {"bytes", TA_NATIVE_PROTO_RESPONSE_BYTES, 0}, {"formData", TA_NATIVE_PROTO_RESPONSE_FORMDATA, 0},
    {"json", TA_NATIVE_PROTO_RESPONSE_JSON, 0}, {"text", TA_NATIVE_PROTO_RESPONSE_TEXT, 0},
};

/* Request.prototype or Response.prototype (native is the constructor), over Object.prototype: the
 * constructor, the members (enumerable and configurable) and @@toStringTag; its handle pushed. */
bool ta_fetch_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool request = native == TA_NATIVE_GLOBAL_REQUEST;
    const ta_fetch_member_entry *members = request ? ta_request_members : ta_response_members;
    size_t count = request ? sizeof ta_request_members / sizeof ta_request_members[0] : sizeof ta_response_members / sizeof ta_response_members[0];
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle),
            (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    for (size_t index = 0; index < count; ++index) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(members[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NATIVE, members[index].method).bits};
        if (!members[index].method) {
            ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, members[index].getter), ta_pack_value(TA_VOID, 0)};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
            pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        }
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(request ? "Request" : "Response")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}
