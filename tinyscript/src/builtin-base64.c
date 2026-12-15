/* Uint8Array's Base64 and hex methods (ECMA-262, 23.3.2.2 to 23.3.4): Uint8Array.fromBase64 and
 * fromHex, and Uint8Array.prototype.toBase64, toHex, setFromBase64 and setFromHex. The decoders are
 * pure functions over the string's UTF-16 units: a fresh array runs one twice, to count its bytes and
 * then to write them, and setFrom* writes straight into its target, so what decoded before an error
 * is written, as the specification's steps write it. */
#include "builtin.h"

typedef enum { TA_BASE64_LOOSE, TA_BASE64_STRICT, TA_BASE64_STOP_BEFORE_PARTIAL } ta_last_chunk;

/* A decode: the input's units, hex or Base64 with its alphabet and last-chunk handling, where the
 * bytes go (NULL to count them) and how many may be written. */
typedef struct {
    ta_bytes units;
    bool hex, url;
    ta_last_chunk last;
    uint8_t *out;
    size_t most;
} ta_decode_request;

/* What a decode did: the units it read, the bytes it wrote, and whether it stopped at an error. */
typedef struct { size_t read, written; bool error; } ta_decode_result;

/* A Base64 decode under way: its request, its result so far, and the chunk of sextets it holds. */
typedef struct {
    const ta_decode_request *request;
    ta_decode_result result;
    int sextets[4];
    size_t chunk;
} ta_decoder;

static uint16_t ta_unit_at(ta_bytes units, size_t index)
{
    return (uint16_t)(units.data[2 * index] | units.data[2 * index + 1] << 8);
}

static bool ta_ascii_whitespace(uint16_t unit)
{
    return unit == 0x09 || unit == 0x0A || unit == 0x0C || unit == 0x0D || unit == 0x20;
}

static size_t ta_skip_whitespace(ta_bytes units, size_t index)
{
    size_t length = units.length / 2;
    while (index < length && ta_ascii_whitespace(ta_unit_at(units, index))) ++index;
    return index;
}

/* The six bits of a character of the standard Base64 alphabet, or -1. */
static int ta_base64_value(uint16_t unit)
{
    if (unit >= 'A' && unit <= 'Z') return unit - 'A';
    if (unit >= 'a' && unit <= 'z') return unit - 'a' + 26;
    if (unit >= '0' && unit <= '9') return unit - '0' + 52;
    return unit == '+' ? 62 : unit == '/' ? 63 : -1;
}

/* Appends count of the bytes the decoder's chunk of four sextets makes (DecodeBase64Chunk),
 * counting them only when there is nowhere to write. */
static void ta_put_chunk(ta_decoder *decoder, size_t count)
{
    const int *sextets = decoder->sextets;
    uint32_t bits = (uint32_t)sextets[0] << 18 | (uint32_t)sextets[1] << 12 | (uint32_t)sextets[2] << 6 | (uint32_t)sextets[3];
    for (size_t index = 0; index < count; ++index, ++decoder->result.written)
        if (decoder->request->out) decoder->request->out[decoder->result.written] = (uint8_t)(bits >> (16 - 8 * index));
}

/* DecodeFinalBase64Chunk: the chunk's two or three sextets, padded with zeros; with strict handling,
 * bits left over that are not zero are an error. */
static bool ta_final_chunk(ta_decoder *decoder)
{
    size_t length = decoder->chunk;
    for (size_t index = length; index < 4; ++index) decoder->sextets[index] = 0;
    uint32_t leftover = length == 2 ? (uint32_t)decoder->sextets[1] & 0x0F : (uint32_t)decoder->sextets[2] & 0x03;
    if (decoder->request->last == TA_BASE64_STRICT && leftover) return false;
    ta_put_chunk(decoder, length - 1);
    return true;
}

/* FromBase64 (23.3.2.3.4) up to request->most bytes. */
static ta_decode_result ta_from_base64(const ta_decode_request *request)
{
    ta_decoder decoder = {.request = request};
    ta_decode_result *result = &decoder.result;
    if (!request->most) return *result;
    size_t length = request->units.length / 2, index = 0;
    for (;;) {
        index = ta_skip_whitespace(request->units, index);
        if (index == length) {
            if (decoder.chunk) {
                if (request->last == TA_BASE64_STOP_BEFORE_PARTIAL) return *result;
                if (request->last == TA_BASE64_STRICT || decoder.chunk == 1 || !ta_final_chunk(&decoder)) break;
            }
            result->read = length;
            return *result;
        }
        uint16_t unit = ta_unit_at(request->units, index++);
        if (unit == '=') {
            if (decoder.chunk < 2) break;
            index = ta_skip_whitespace(request->units, index);
            if (decoder.chunk == 2) {
                if (index == length) {
                    if (request->last == TA_BASE64_STOP_BEFORE_PARTIAL) return *result;
                    break;
                }
                if (ta_unit_at(request->units, index) == '=') index = ta_skip_whitespace(request->units, index + 1);
            }
            if (index < length || !ta_final_chunk(&decoder)) break;
            result->read = length;
            return *result;
        }
        if (request->url) {
            if (unit == '+' || unit == '/') break;
            unit = unit == '-' ? '+' : unit == '_' ? '/' : unit;
        }
        int value = ta_base64_value(unit);
        if (value < 0) break;
        size_t remaining = request->most - result->written;
        if ((remaining == 1 && decoder.chunk == 2) || (remaining == 2 && decoder.chunk == 3)) return *result;
        decoder.sextets[decoder.chunk++] = value;
        if (decoder.chunk == 4) {
            ta_put_chunk(&decoder, 3);
            decoder.chunk = 0;
            result->read = index;
            if (result->written == request->most) return *result;
        }
    }
    result->error = true;
    return *result;
}

static int ta_hex_value(uint16_t unit)
{
    if (unit >= '0' && unit <= '9') return unit - '0';
    if (unit >= 'a' && unit <= 'f') return unit - 'a' + 10;
    if (unit >= 'A' && unit <= 'F') return unit - 'A' + 10;
    return -1;
}

/* FromHex (23.3.2.3.6) up to request->most bytes: an odd length is an error before any byte. */
static ta_decode_result ta_from_hex(const ta_decode_request *request)
{
    ta_decode_result result = {0};
    size_t length = request->units.length / 2;
    if (length % 2) {
        result.error = true;
        return result;
    }
    while (result.read < length && result.written < request->most) {
        int high = ta_hex_value(ta_unit_at(request->units, result.read)), low = ta_hex_value(ta_unit_at(request->units, result.read + 1));
        if (high < 0 || low < 0) {
            result.error = true;
            return result;
        }
        if (request->out) request->out[result.written] = (uint8_t)(high << 4 | low);
        ++result.written;
        result.read += 2;
    }
    return result;
}

/* ValidateUint8Array (23.3.2.3.1): a Uint8Array, not another typed array. */
static ta_byte_box *ta_uint8_array(ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_byte_box *box = ta_byte_array_at(state, value);
    if (!box || box->type != TA_ELEMENT_UINT8) {
        ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a Uint8Array");
        return NULL;
    }
    return box;
}

/* The bytes of a Uint8Array that is in bounds (GetUint8ArrayBytes, TypedArrayLength): a TypeError for
 * one whose ArrayBuffer was detached or resized away. */
static bool ta_uint8_bytes(ta_tinyscript_executor *state, ta_binary64 value, ta_byte_box **box)
{
    *box = ta_byte_array_at(state, value);
    if (!(*box)->detached && !(*box)->out_of_bounds) return true;
    return (*box)->detached ? ta_detached_error(state) :
        ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform this operation on an out-of-bounds typed array");
}

/* Whether a string value is the ASCII text. */
static bool ta_string_is(ta_tinyscript_executor *state, ta_binary64 value, const char *ascii)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(value), &view)) return false;
    ta_bytes text = ta_text(ascii);
    if (view.units.length != 2 * text.length) return false;
    for (size_t index = 0; index < text.length; ++index)
        if (ta_unit_at(view.units, index) != text.data[index]) return false;
    return true;
}

/* An option's name and the value Get read. */
typedef struct { const char *name; ta_binary64 value; } ta_option_read;

/* Get(options, name) of GetOptionsObject's options (undefined when options is undefined): a getter or
 * a Proxy replays via TA_DRIVER_REPLAY when called from a restartable Base64 native. */
static bool ta_base64_option(ta_tinyscript_executor *state, ta_binary64 options, ta_option_read *read)
{
    read->value = ta_pack_value(TA_VOID, 0);
    if (ta_tag_kind(options.bits) == TA_VOID) return true;
    if (!ta_ascii_value(state, ta_text(read->name))) return false;
    ta_binary64 name = ta_pop_slot(state);
    if (ta_proxy_object(state, options))
        return ta_replay_trap_get(state, &(ta_trap_read){options, name, "Base64 options that are a Proxy (a native calls no guest code)"}, &read->value);
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){options, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR)
        return ta_replay_getter(state, &(ta_getter_read){raw, options, "a Base64 option that is a getter (a native calls no guest code)"}, &read->value);
    read->value.bits = raw;
    return true;
}

/* A method's text and the options it read, in order: alphabet, then lastChunkHandling (decoding)
 * or omitPadding (encoding). hex and decode are set before the options are read. */
typedef struct { bool hex, decode, url, omit; ta_last_chunk last; } ta_base64_options;

static bool ta_read_base64_options(ta_tinyscript_executor *state, ta_binary64 options, ta_base64_options *out)
{
    uint8_t kind = ta_tag_kind(options.bits);
    if (kind != TA_VOID && !ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The options must be an object");
    bool decode = out->decode;
    ta_option_read alphabet = {"alphabet", {0}}, read = {decode ? "lastChunkHandling" : "omitPadding", {0}};
    if (!ta_base64_option(state, options, &alphabet)) return false;
    if (ta_tag_kind(alphabet.value.bits) != TA_VOID) {
        bool url = ta_tag_kind(alphabet.value.bits) == TA_STRING && ta_string_is(state, alphabet.value, "base64url");
        if (!url && !(ta_tag_kind(alphabet.value.bits) == TA_STRING && ta_string_is(state, alphabet.value, "base64")))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "The alphabet must be \"base64\" or \"base64url\"");
        out->url = url;
    }
    if (!ta_base64_option(state, options, &read)) return false;
    ta_binary64 second = read.value;
    if (!decode) {
        if (!ta_push_slot(state, second) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        out->omit = ta_pop(state) != 0;
        return true;
    }
    if (ta_tag_kind(second.bits) == TA_VOID) return true;
    static const char *const names[] = {"loose", "strict", "stop-before-partial"};
    for (unsigned index = 0; index < 3; ++index)
        if (ta_tag_kind(second.bits) == TA_STRING && ta_string_is(state, second, names[index])) {
            out->last = (ta_last_chunk)index;
            return true;
        }
    return ta_language_error(state, TA_ERROR_TYPEERROR, "lastChunkHandling must be \"loose\", \"strict\" or \"stop-before-partial\"");
}

/* toBase64 and toHex: the in-bounds bytes of the receiver as text, written a group at a time. */
static bool ta_encode(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_base64_options *options)
{
    bool hex = options->hex;
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    static const char digits[] = "0123456789abcdef";
    const char *letters = options->url ? url : alphabet;
    ta_byte_box *box;
    if (!ta_uint8_bytes(state, receiver, &box)) return false;
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        box = ta_byte_array_at(state, receiver); /* The store may move when the text needs more room. */
        const uint8_t *data = box->bytes.data;
        size_t length = box->bytes.length;
        for (size_t at = 0; at < length && !builder.writer.failed; at += hex ? 1 : 3) {
            uint8_t group[4];
            size_t count = 0;
            if (hex) {
                group[count++] = (uint8_t)digits[data[at] >> 4];
                group[count++] = (uint8_t)digits[data[at] & 0x0F];
            } else {
                size_t present = length - at < 3 ? length - at : 3;
                uint32_t bits = (uint32_t)data[at] << 16 | (present > 1 ? (uint32_t)data[at + 1] << 8 : 0) | (present > 2 ? data[at + 2] : 0);
                for (size_t index = 0; index < 4; ++index)
                    if (index <= present) group[count++] = (uint8_t)letters[(bits >> (18 - 6 * index)) & 0x3F];
                    else if (!options->omit) group[count++] = '=';
            }
            ta_write_ascii_units(&builder.writer, (ta_bytes){group, count});
        }
    } while (ta_text_again(state, &builder));
    if (!ta_end_text(state, &builder)) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* A decode of the string value, hex or Base64 as the request says. */
static ta_decode_result ta_decode(ta_tinyscript_executor *state, ta_binary64 string, ta_decode_request *request)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return (ta_decode_result){.error = true};
    request->units = view.units;
    return request->hex ? ta_from_hex(request) : ta_from_base64(request);
}

static bool ta_decode_error(ta_tinyscript_executor *state, bool hex)
{
    return ta_language_error(state, TA_ERROR_SYNTAXERROR, hex ? "Invalid hex string" : "Invalid Base64 string");
}

/* Uint8Array.fromBase64 and fromHex: a new Uint8Array of the bytes, counted, then written. */
static bool ta_decode_new(ta_tinyscript_executor *state, ta_native_arguments args, bool hex)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), string = args.count ? args.values[0] : undefined;
    if (ta_tag_kind(string.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a string");
    ta_base64_options options = {.decode = true};
    if (!hex && !ta_read_base64_options(state, args.count > 1 ? args.values[1] : undefined, &options)) return false;
    ta_decode_request request = {.hex = hex, .url = options.url, .last = options.last, .most = SIZE_MAX};
    ta_decode_result counted = ta_decode(state, string, &request);
    if (counted.error) return ta_decode_error(state, hex);
    ta_byte_box *box = ta_new_byte_array(state, (double)counted.written, undefined);
    if (!box) return false;
    request.out = (uint8_t *)(uintptr_t)box->bytes.data;
    request.most = counted.written;
    (void)ta_decode(state, string, &request);
    return true;
}

/* Uint8Array.prototype.setFromBase64 and setFromHex: the bytes written into the receiver up to its
 * length, those before an error included, and { read, written }. */
static bool ta_decode_into(ta_tinyscript_executor *state, const ta_typedarray_call *call, bool hex)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), string = call->args.count ? call->args.values[0] : undefined;
    if (!ta_uint8_array(state, call->receiver)) return false;
    if (ta_byte_array_at(state, call->receiver)->immutable) return ta_immutable_error(state);
    if (ta_tag_kind(string.bits) != TA_STRING) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a string");
    ta_base64_options options = {.decode = true};
    if (!hex && !ta_read_base64_options(state, call->args.count > 1 ? call->args.values[1] : undefined, &options)) return false;
    ta_byte_box *box;
    if (!ta_uint8_bytes(state, call->receiver, &box)) return false;
    if (box->immutable) return ta_immutable_error(state);
    ta_decode_request request = {.hex = hex, .url = options.url, .last = options.last, .out = (uint8_t *)(uintptr_t)box->bytes.data,
                                 .most = box->bytes.length};
    ta_decode_result result = ta_decode(state, string, &request);
    if (result.error) return ta_decode_error(state, hex);
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    static const char *const names[] = {"read", "written"};
    double numbers[] = {(double)result.read, (double)result.written};
    for (unsigned index = 0; index < 2; ++index) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(names[index])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NUMBER, numbers[index]).bits};
        if (!ta_put_data_field(state, ta_new_record_at(state, handle), &pair)) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_base64_native(uint32_t id)
{
    return id >= TA_NATIVE_UINT8ARRAY_FROMBASE64 && id <= TA_NATIVE_UINT8ARRAY_SETFROMHEX;
}

bool ta_base64_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    switch (call->id) {
        case TA_NATIVE_UINT8ARRAY_FROMBASE64: return ta_decode_new(state, call->args, false);
        case TA_NATIVE_UINT8ARRAY_FROMHEX: return ta_decode_new(state, call->args, true);
        case TA_NATIVE_UINT8ARRAY_SETFROMBASE64: return ta_decode_into(state, call, false);
        case TA_NATIVE_UINT8ARRAY_SETFROMHEX: return ta_decode_into(state, call, true);
        default: {
            ta_base64_options options = {.hex = call->id == TA_NATIVE_UINT8ARRAY_TOHEX};
            if (!ta_uint8_array(state, call->receiver) ||
                (!options.hex && !ta_read_base64_options(state, call->args.count ? call->args.values[0] : undefined, &options))) return false;
            return ta_encode(state, call->receiver, &options);
        }
    }
}

bool ta_base64_install(ta_tinyscript_executor *state, ta_record *record, bool constructor)
{
    uint32_t first = constructor ? TA_NATIVE_UINT8ARRAY_FROMBASE64 : TA_NATIVE_UINT8ARRAY_TOBASE64;
    uint32_t last = constructor ? TA_NATIVE_UINT8ARRAY_FROMHEX : TA_NATIVE_UINT8ARRAY_SETFROMHEX;
    for (uint32_t id = first; id <= last; ++id)
        if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    return true;
}
