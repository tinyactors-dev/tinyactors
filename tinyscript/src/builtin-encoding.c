/* Web-platform built-ins of the Encoding standard: TextEncoder and TextDecoder ("Interface
 * TextEncoder", "Interface TextDecoder"). TextEncoder encodes UTF-8; TextDecoder decodes UTF-8,
 * UTF-16LE and UTF-16BE, and resolves every label of the standard, refusing the other encodings as
 * unsupported, by name. */
#include "builtin.h"

/* The indices of the encodings Tinyscript decodes, and of replacement, which no TextDecoder has. */
enum { TA_ENCODING_UTF8 = 0, TA_ENCODING_REPLACEMENT = 36, TA_ENCODING_UTF16BE = 37, TA_ENCODING_UTF16LE = 38 };

/* The Encoding standard's encodings by index, each with the refusal of an encoding Tinyscript does not
 * decode (encodings.json, as the Web Platform Tests' encoding/resources/encodings.js holds it at the
 * commit wpt/pin.txt names). */
static const char *const ta_encoding_refusals[] = {
    "TextDecoder of the encoding UTF-8 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding IBM866 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-2 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-3 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-4 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-5 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-6 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-7 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-8 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-8-I (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-10 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-13 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-14 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-15 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-8859-16 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding KOI8-R (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding KOI8-U (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding macintosh (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-874 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1250 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1251 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1252 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1253 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1254 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1255 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1256 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1257 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding windows-1258 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding x-mac-cyrillic (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding GBK (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding gb18030 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding Big5 (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding EUC-JP (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding ISO-2022-JP (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding Shift_JIS (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding EUC-KR (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding replacement (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding UTF-16BE (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding UTF-16LE (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
    "TextDecoder of the encoding x-user-defined (only UTF-8, UTF-16LE and UTF-16BE are decoded)",
};

/* Every label of the Encoding standard, sorted, with its encoding's index (the same source). */
static const struct { const char *label; uint8_t encoding; } ta_encoding_labels[] = {
    {"866", 1}, {"ansi_x3.4-1968", 21}, {"arabic", 6}, {"ascii", 21},
    {"asmo-708", 6}, {"big5", 31}, {"big5-hkscs", 31}, {"chinese", 29},
    {"cn-big5", 31}, {"cp1250", 19}, {"cp1251", 20}, {"cp1252", 21},
    {"cp1253", 22}, {"cp1254", 23}, {"cp1255", 24}, {"cp1256", 25},
    {"cp1257", 26}, {"cp1258", 27}, {"cp819", 21}, {"cp866", 1},
    {"csbig5", 31}, {"cseuckr", 35}, {"cseucpkdfmtjapanese", 32}, {"csgb2312", 29},
    {"csibm866", 1}, {"csiso2022jp", 33}, {"csiso2022kr", 36}, {"csiso58gb231280", 29},
    {"csiso88596e", 6}, {"csiso88596i", 6}, {"csiso88598e", 8}, {"csiso88598i", 9},
    {"csisolatin1", 21}, {"csisolatin2", 2}, {"csisolatin3", 3}, {"csisolatin4", 4},
    {"csisolatin5", 23}, {"csisolatin6", 10}, {"csisolatin9", 13}, {"csisolatinarabic", 6},
    {"csisolatincyrillic", 5}, {"csisolatingreek", 7}, {"csisolatinhebrew", 8}, {"cskoi8r", 15},
    {"csksc56011987", 35}, {"csmacintosh", 17}, {"csshiftjis", 34}, {"csunicode", 38},
    {"cyrillic", 5}, {"dos-874", 18}, {"ecma-114", 6}, {"ecma-118", 7},
    {"elot_928", 7}, {"euc-jp", 32}, {"euc-kr", 35}, {"gb18030", 30},
    {"gb2312", 29}, {"gb_2312", 29}, {"gb_2312-80", 29}, {"gbk", 29},
    {"greek", 7}, {"greek8", 7}, {"hebrew", 8}, {"hz-gb-2312", 36},
    {"ibm819", 21}, {"ibm866", 1}, {"iso-10646-ucs-2", 38}, {"iso-2022-cn", 36},
    {"iso-2022-cn-ext", 36}, {"iso-2022-jp", 33}, {"iso-2022-kr", 36}, {"iso-8859-1", 21},
    {"iso-8859-10", 10}, {"iso-8859-11", 18}, {"iso-8859-13", 11}, {"iso-8859-14", 12},
    {"iso-8859-15", 13}, {"iso-8859-16", 14}, {"iso-8859-2", 2}, {"iso-8859-3", 3},
    {"iso-8859-4", 4}, {"iso-8859-5", 5}, {"iso-8859-6", 6}, {"iso-8859-6-e", 6},
    {"iso-8859-6-i", 6}, {"iso-8859-7", 7}, {"iso-8859-8", 8}, {"iso-8859-8-e", 8},
    {"iso-8859-8-i", 9}, {"iso-8859-9", 23}, {"iso-ir-100", 21}, {"iso-ir-101", 2},
    {"iso-ir-109", 3}, {"iso-ir-110", 4}, {"iso-ir-126", 7}, {"iso-ir-127", 6},
    {"iso-ir-138", 8}, {"iso-ir-144", 5}, {"iso-ir-148", 23}, {"iso-ir-149", 35},
    {"iso-ir-157", 10}, {"iso-ir-58", 29}, {"iso8859-1", 21}, {"iso8859-10", 10},
    {"iso8859-11", 18}, {"iso8859-13", 11}, {"iso8859-14", 12}, {"iso8859-15", 13},
    {"iso8859-2", 2}, {"iso8859-3", 3}, {"iso8859-4", 4}, {"iso8859-5", 5},
    {"iso8859-6", 6}, {"iso8859-7", 7}, {"iso8859-8", 8}, {"iso8859-9", 23},
    {"iso88591", 21}, {"iso885910", 10}, {"iso885911", 18}, {"iso885913", 11},
    {"iso885914", 12}, {"iso885915", 13}, {"iso88592", 2}, {"iso88593", 3},
    {"iso88594", 4}, {"iso88595", 5}, {"iso88596", 6}, {"iso88597", 7},
    {"iso88598", 8}, {"iso88599", 23}, {"iso_8859-1", 21}, {"iso_8859-15", 13},
    {"iso_8859-1:1987", 21}, {"iso_8859-2", 2}, {"iso_8859-2:1987", 2}, {"iso_8859-3", 3},
    {"iso_8859-3:1988", 3}, {"iso_8859-4", 4}, {"iso_8859-4:1988", 4}, {"iso_8859-5", 5},
    {"iso_8859-5:1988", 5}, {"iso_8859-6", 6}, {"iso_8859-6:1987", 6}, {"iso_8859-7", 7},
    {"iso_8859-7:1987", 7}, {"iso_8859-8", 8}, {"iso_8859-8:1988", 8}, {"iso_8859-9", 23},
    {"iso_8859-9:1989", 23}, {"koi", 15}, {"koi8", 15}, {"koi8-r", 15},
    {"koi8-ru", 16}, {"koi8-u", 16}, {"koi8_r", 15}, {"korean", 35},
    {"ks_c_5601-1987", 35}, {"ks_c_5601-1989", 35}, {"ksc5601", 35}, {"ksc_5601", 35},
    {"l1", 21}, {"l2", 2}, {"l3", 3}, {"l4", 4},
    {"l5", 23}, {"l6", 10}, {"l9", 13}, {"latin1", 21},
    {"latin2", 2}, {"latin3", 3}, {"latin4", 4}, {"latin5", 23},
    {"latin6", 10}, {"logical", 9}, {"mac", 17}, {"macintosh", 17},
    {"ms932", 34}, {"ms_kanji", 34}, {"replacement", 36}, {"shift-jis", 34},
    {"shift_jis", 34}, {"sjis", 34}, {"sun_eu_greek", 7}, {"tis-620", 18},
    {"ucs-2", 38}, {"unicode", 38}, {"unicode-1-1-utf-8", 0}, {"unicode11utf8", 0},
    {"unicode20utf8", 0}, {"unicodefeff", 38}, {"unicodefffe", 37}, {"us-ascii", 21},
    {"utf-16", 38}, {"utf-16be", 37}, {"utf-16le", 38}, {"utf-8", 0},
    {"utf8", 0}, {"visual", 8}, {"windows-1250", 19}, {"windows-1251", 20},
    {"windows-1252", 21}, {"windows-1253", 22}, {"windows-1254", 23}, {"windows-1255", 24},
    {"windows-1256", 25}, {"windows-1257", 26}, {"windows-1258", 27}, {"windows-31j", 34},
    {"windows-874", 18}, {"windows-949", 35}, {"x-cp1250", 19}, {"x-cp1251", 20},
    {"x-cp1252", 21}, {"x-cp1253", 22}, {"x-cp1254", 23}, {"x-cp1255", 24},
    {"x-cp1256", 25}, {"x-cp1257", 26}, {"x-cp1258", 27}, {"x-euc-jp", 32},
    {"x-gbk", 29}, {"x-mac-cyrillic", 28}, {"x-mac-roman", 17}, {"x-mac-ukrainian", 28},
    {"x-sjis", 34}, {"x-unicode20utf8", 0}, {"x-user-defined", 39}, {"x-x-big5", 31},
};

static const uint32_t ta_replacement_character = 0xFFFD;

/* The utf-8 decoder's or a utf-16 decoder's state, as the Encoding standard names it (9.1.1, 14.2.1):
 * a fresh decoder's for a new stream. */
static ta_decoder_state ta_fresh_decoder(void)
{
    return (ta_decoder_state){.lower = 0x80, .upper = 0xBF, .lead_byte = -1};
}

/* Where decoded code points go: counted only when units is NULL, else written as UTF-16 units. The
 * BOM is skipped by the serialization of the I/O queue (TextDecoder's decode, step 4.2). */
typedef struct {
    ta_decoder_box *decoder;
    uint8_t *units;
    size_t count;
    bool failed; /* A decoding error with the fatal flag set. */
} ta_decode_sink;

static void ta_emit_code_point(ta_decode_sink *sink, uint32_t code_point)
{
    ta_decoder_box *decoder = sink->decoder;
    if (!decoder->ignore_bom && !decoder->bom_seen) {
        decoder->bom_seen = true;
        if (code_point == 0xFEFF) return;
    }
    uint32_t units[2] = {code_point, 0};
    size_t count = 1;
    if (code_point >= 0x10000) {
        units[0] = 0xD800 + ((code_point - 0x10000) >> 10);
        units[1] = 0xDC00 + ((code_point - 0x10000) & 0x3FF);
        count = 2;
    }
    for (size_t index = 0; index < count; ++index) {
        if (sink->units) {
            sink->units[2 * (sink->count + index)] = (uint8_t)units[index];
            sink->units[2 * (sink->count + index) + 1] = (uint8_t)(units[index] >> 8);
        }
    }
    sink->count += count;
}

/* An error: U+FFFD, or, with the fatal flag, the end of the decode (the error mode fatal). */
static void ta_decode_error(ta_decode_sink *sink)
{
    if (sink->decoder->fatal) sink->failed = true;
    else ta_emit_code_point(sink, ta_replacement_character);
}

/* The utf-8 decoder's handler for one byte (Encoding 9.1.1); false when the byte is to be read again. */
static bool ta_utf8_byte(ta_decode_sink *sink, uint8_t byte)
{
    ta_decoder_state *state = &sink->decoder->decoder;
    if (state->needed == 0) {
        if (byte <= 0x7F) ta_emit_code_point(sink, byte);
        else if (byte >= 0xC2 && byte <= 0xDF) {
            state->needed = 1;
            state->code_point = byte & 0x1F;
        } else if (byte >= 0xE0 && byte <= 0xEF) {
            if (byte == 0xE0) state->lower = 0xA0;
            if (byte == 0xED) state->upper = 0x9F;
            state->needed = 2;
            state->code_point = byte & 0xF;
        } else if (byte >= 0xF0 && byte <= 0xF4) {
            if (byte == 0xF0) state->lower = 0x90;
            if (byte == 0xF4) state->upper = 0x8F;
            state->needed = 3;
            state->code_point = byte & 0x7;
        } else ta_decode_error(sink);
        return true;
    }
    if (byte < state->lower || byte > state->upper) {
        *state = ta_fresh_decoder();
        ta_decode_error(sink);
        return false; /* Restore the byte to the I/O queue. */
    }
    state->lower = 0x80;
    state->upper = 0xBF;
    state->code_point = state->code_point << 6 | (byte & 0x3F);
    if (++state->seen != state->needed) return true;
    uint32_t code_point = state->code_point;
    *state = ta_fresh_decoder();
    ta_emit_code_point(sink, code_point);
    return true;
}

/* A shared utf-16 decoder's handler for one code unit (Encoding 14.2.1, from step 4). */
static void ta_utf16_unit(ta_decode_sink *sink, uint32_t unit)
{
    ta_decoder_state *state = &sink->decoder->decoder;
    if (state->code_point) { /* A lead surrogate. */
        uint32_t lead = state->code_point;
        state->code_point = 0;
        if (unit >= 0xDC00 && unit <= 0xDFFF) {
            ta_emit_code_point(sink, 0x10000 + ((lead - 0xD800) << 10) + (unit - 0xDC00));
            return;
        }
        ta_decode_error(sink); /* The unit's bytes are restored to the I/O queue: read it again. */
    }
    if (unit >= 0xD800 && unit <= 0xDBFF) state->code_point = unit;
    else if (unit >= 0xDC00 && unit <= 0xDFFF) ta_decode_error(sink);
    else ta_emit_code_point(sink, unit);
}

/* The bytes through the decoder, then, unless the stream goes on, its end of queue. */
typedef struct { ta_bytes bytes; bool stream; } ta_decode_input;

static void ta_decode_bytes(ta_decode_sink *sink, ta_decode_input input)
{
    ta_decoder_box *decoder = sink->decoder;
    ta_decoder_state *state = &decoder->decoder;
    for (size_t index = 0; index < input.bytes.length && !sink->failed; ++index) {
        uint8_t byte = input.bytes.data[index];
        if (decoder->encoding == TA_ENCODING_UTF8) {
            if (!ta_utf8_byte(sink, byte)) --index;
        } else if (state->lead_byte < 0) state->lead_byte = byte;
        else {
            uint32_t lead = (uint32_t)state->lead_byte;
            state->lead_byte = -1;
            ta_utf16_unit(sink, decoder->encoding == TA_ENCODING_UTF16BE ? lead << 8 | byte : (uint32_t)byte << 8 | lead);
        }
    }
    if (input.stream || sink->failed) return;
    /* End of queue: a sequence left open is an error. */
    bool open = decoder->encoding == TA_ENCODING_UTF8 ? state->needed != 0 : state->lead_byte >= 0 || state->code_point != 0;
    *state = ta_fresh_decoder();
    if (open) ta_decode_error(sink);
}

static ta_decoder_box *ta_decoder_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_TEXTDECODER ? (ta_decoder_box *)object->value.ordinary.record : NULL;
}

static bool ta_encoder_is(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return false;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_TEXTENCODER;
}

/* The argument's text as UTF-16 units (DOMString: ToString, a guest conversion refused). */
static bool ta_text_units(ta_tinyscript_executor *state, ta_binary64 argument, ta_bytes *units)
{
    if (ta_tag_kind(argument.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol value to a string");
    if (!ta_value_string(state, argument)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_pop(state), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *units = view.units;
    return true;
}

static uint32_t ta_text_unit(ta_bytes units, size_t index)
{
    return (uint32_t)units.data[2 * index] | (uint32_t)units.data[2 * index + 1] << 8;
}

/* The code point at index of the units as a USVString reads it (a lone surrogate is U+FFFD), and
 * the units it takes. */
typedef struct { uint32_t code_point; size_t units; } ta_scalar;

static ta_scalar ta_scalar_at(ta_bytes units, size_t index)
{
    uint32_t unit = ta_text_unit(units, index);
    if (unit < 0xD800 || unit > 0xDFFF) return (ta_scalar){unit, 1};
    if (unit <= 0xDBFF && index + 1 < units.length / 2) {
        uint32_t trail = ta_text_unit(units, index + 1);
        if (trail >= 0xDC00 && trail <= 0xDFFF) return (ta_scalar){0x10000 + ((unit - 0xD800) << 10) + (trail - 0xDC00), 2};
    }
    return (ta_scalar){ta_replacement_character, 1};
}

static size_t ta_utf8_length(uint32_t code_point)
{
    return code_point < 0x80 ? 1 : code_point < 0x800 ? 2 : code_point < 0x10000 ? 3 : 4;
}

/* Writes the code point's UTF-8 at out, which has room for it. */
static void ta_put_utf8(uint8_t *out, uint32_t code_point)
{
    size_t length = ta_utf8_length(code_point);
    if (length == 1) {
        out[0] = (uint8_t)code_point;
        return;
    }
    static const uint8_t leads[] = {0, 0, 0xC0, 0xE0, 0xF0};
    for (size_t index = length - 1; index > 0; --index) {
        out[index] = (uint8_t)(0x80 | (code_point & 0x3F));
        code_point >>= 6;
    }
    out[0] = (uint8_t)(leads[length] | code_point);
}

/* A data property of an ASCII name on the record. */
typedef struct { const char *name; ta_binary64 value; } ta_named_value;

static bool ta_put_named(ta_tinyscript_executor *state, double handle, ta_named_value field)
{
    ta_key key;
    if (!ta_ascii_value(state, ta_text(field.name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_map_pair pair = {.key = key, .value = field.value.bits};
    return ta_put_data_field(state, ta_new_record_at(state, handle), &pair);
}

/* A boolean member of a dictionary (WebIDL 3.2.18): false when it is absent or undefined, else the
 * value's ToBoolean; an accessor is refused, since a native calls no guest code. */
typedef struct { ta_binary64 dictionary; const char *name; bool *flag; } ta_dictionary_flag;

static bool ta_read_flag(ta_tinyscript_executor *state, const ta_dictionary_flag *member)
{
    *member->flag = false;
    uint8_t kind = ta_tag_kind(member->dictionary.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The options are not an object");
    ta_key key;
    if (!ta_ascii_value(state, ta_text(member->name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){member->dictionary, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) return ta_unsupported(state, "a TextDecoder option that is an accessor (a native calls no guest code)");
    if (!ta_push_slot(state, (ta_binary64){.bits = raw}) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *member->flag = ta_pop(state) != 0;
    return true;
}

static bool ta_ascii_space(uint32_t unit)
{
    return unit == '\t' || unit == '\n' || unit == '\f' || unit == '\r' || unit == ' ';
}

/* The encoding of a label (Encoding 4.2, "get an encoding"): ASCII whitespace trimmed, ASCII
 * lowercased, looked up; -1 for no encoding. */
static int ta_label_encoding(ta_bytes units)
{
    size_t first = 0, end = units.length / 2;
    while (first < end && ta_ascii_space(ta_text_unit(units, first))) ++first;
    while (end > first && ta_ascii_space(ta_text_unit(units, end - 1))) --end;
    uint8_t label[24]; /* Longer than every label. */
    if (end - first > sizeof label) return -1;
    for (size_t index = first; index < end; ++index) {
        uint32_t unit = ta_text_unit(units, index);
        if (unit > 0x7F) return -1;
        label[index - first] = (uint8_t)(unit >= 'A' && unit <= 'Z' ? unit + ('a' - 'A') : unit);
    }
    for (size_t index = 0; index < sizeof ta_encoding_labels / sizeof ta_encoding_labels[0]; ++index)
        if (ta_equal(ta_text(ta_encoding_labels[index].label), (ta_bytes){label, end - first})) return ta_encoding_labels[index].encoding;
    return -1;
}

/* A new TextEncoder or TextDecoder of the call (its receiver the new target), pushed. */
bool ta_encoding_construct(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    ta_native_arguments args = call->args;
    if (call->id == TA_NATIVE_GLOBAL_TEXTENCODER) { /* A branded record with no state of its own. */
        ta_record *record = ta_allocate(ta_heap_arena(state), sizeof *record, _Alignof(ta_record));
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *record = (ta_record){.prototype = prototype, .indices = TA_INDICES_NONE};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary = {.record = record, .brand = TA_BRAND_TEXTENCODER}}))
            return false;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    }
    int encoding = TA_ENCODING_UTF8;
    if (args.count && ta_tag_kind(args.values[0].bits) != TA_VOID) {
        ta_bytes label;
        if (!ta_text_units(state, args.values[0], &label)) return false;
        encoding = ta_label_encoding(label);
        if (encoding < 0 || encoding == TA_ENCODING_REPLACEMENT)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "The encoding label provided is invalid");
        if (encoding != TA_ENCODING_UTF8 && encoding != TA_ENCODING_UTF16LE && encoding != TA_ENCODING_UTF16BE)
            return ta_unsupported(state, ta_encoding_refusals[encoding]);
    }
    ta_binary64 options = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    bool fatal, ignore_bom;
    if (!ta_read_flag(state, &(ta_dictionary_flag){options, "fatal", &fatal}) ||
        !ta_read_flag(state, &(ta_dictionary_flag){options, "ignoreBOM", &ignore_bom})) return false;
    ta_decoder_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_decoder_box));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_decoder_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_NONE}, .decoder = ta_fresh_decoder(),
        .encoding = (uint8_t)encoding, .fatal = fatal, .ignore_bom = ignore_bom};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_TEXTDECODER}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* TextEncoder's encode: the input's UTF-8 as a new Uint8Array. */
static bool ta_encode(ta_tinyscript_executor *state, ta_binary64 input)
{
    ta_bytes units = {0};
    if (ta_tag_kind(input.bits) != TA_VOID && !ta_text_units(state, input, &units)) return false;
    size_t count = units.length / 2, length = 0;
    for (size_t index = 0; index < count;) {
        ta_scalar scalar = ta_scalar_at(units, index);
        length += ta_utf8_length(scalar.code_point);
        index += scalar.units;
    }
    ta_byte_box *made = ta_new_byte_array(state, (double)length, ta_pack_value(TA_VOID, 0));
    if (!made) return false;
    uint8_t *out = (uint8_t *)(uintptr_t)made->bytes.data;
    for (size_t index = 0, at = 0; index < count;) {
        ta_scalar scalar = ta_scalar_at(units, index);
        ta_put_utf8(out + at, scalar.code_point);
        at += ta_utf8_length(scalar.code_point);
        index += scalar.units;
    }
    return true;
}

/* TextEncoder's encodeInto: as much of the source's UTF-8 as fits the destination, whole code
 * points only; {read, written} in units and bytes. */
static bool ta_encode_into(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_bytes units;
    if (!ta_text_units(state, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), &units)) return false;
    ta_byte_box *destination = ta_byte_array_at(state, args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0));
    if (!destination || destination->type != TA_ELEMENT_UINT8) return ta_language_error(state, TA_ERROR_TYPEERROR, "The destination is not a Uint8Array");
    uint8_t *out = (uint8_t *)(uintptr_t)destination->bytes.data;
    size_t count = units.length / 2, read = 0, written = 0;
    while (read < count) {
        ta_scalar scalar = ta_scalar_at(units, read);
        size_t length = ta_utf8_length(scalar.code_point);
        if (length > destination->bytes.length - written) break;
        ta_put_utf8(out + written, scalar.code_point);
        written += length;
        read += scalar.units;
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    return ta_put_named(state, handle, (ta_named_value){"read", ta_pack_value(TA_NUMBER, (double)read)}) &&
        ta_put_named(state, handle, (ta_named_value){"written", ta_pack_value(TA_NUMBER, (double)written)}) &&
        ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

/* TextDecoder's decode (Encoding 7.2): the input's bytes, after those its last streaming call left. */
static bool ta_decode(ta_tinyscript_executor *state, const ta_web_call *call)
{
    ta_decoder_box *decoder = ta_decoder_at(state, call->receiver);
    ta_native_arguments args = call->args;
    ta_binary64 input = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_bytes bytes = {0};
    if (ta_tag_kind(input.bits) != TA_VOID) {
        const ta_byte_box *source = ta_byte_array_at(state, input);
        if (!source) {
            if (ta_object_type(ta_tag_kind(input.bits))) return ta_unsupported(state, "TextDecoder's decode of a buffer other than a Uint8Array");
            return ta_language_error(state, TA_ERROR_TYPEERROR, "The input is not an ArrayBuffer or an ArrayBufferView");
        }
        bytes = source->bytes;
    }
    bool stream;
    if (!ta_read_flag(state, &(ta_dictionary_flag){args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0), "stream", &stream}))
        return false;
    if (!decoder->do_not_flush) {
        decoder->decoder = ta_fresh_decoder();
        decoder->bom_seen = false;
    }
    decoder->do_not_flush = stream;
    /* Counted on a copy first: the string is made at its length, and a fatal error leaves the stream
     * where the call found it. */
    ta_decoder_box counting = *decoder;
    ta_decode_sink sink = {.decoder = &counting};
    ta_decode_bytes(&sink, (ta_decode_input){bytes, stream});
    if (sink.failed) return ta_language_error(state, TA_ERROR_TYPEERROR, "The encoded data was not valid");
    ta_buffer *storage = ta_new_units(state, sink.count);
    if (!storage) return false;
    sink = (ta_decode_sink){.decoder = decoder, .units = storage->data};
    ta_decode_bytes(&sink, (ta_decode_input){bytes, stream});
    return ta_finish_units(state, storage);
}

static bool ta_encoding_getter(ta_tinyscript_executor *state, const ta_web_call *call)
{
    if (call->id == TA_NATIVE_GET_TEXTENCODER_ENCODING) {
        if (!ta_encoder_is(state, call->receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a TextEncoder");
        return ta_ascii_value(state, ta_text("utf-8"));
    }
    const ta_decoder_box *decoder = ta_decoder_at(state, call->receiver);
    if (!decoder) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a TextDecoder");
    if (call->id == TA_NATIVE_GET_TEXTDECODER_FATAL) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, decoder->fatal));
    if (call->id == TA_NATIVE_GET_TEXTDECODER_IGNOREBOM) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, decoder->ignore_bom));
    return ta_ascii_value(state, ta_text(decoder->encoding == TA_ENCODING_UTF8 ? "utf-8" :
                                         decoder->encoding == TA_ENCODING_UTF16LE ? "utf-16le" : "utf-16be"));
}

bool ta_encoding_method(ta_tinyscript_executor *state, const ta_web_call *call)
{
    switch (call->id) {
        case TA_NATIVE_GLOBAL_TEXTENCODER: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor TextEncoder requires 'new'");
        case TA_NATIVE_GLOBAL_TEXTDECODER: return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor TextDecoder requires 'new'");
        case TA_NATIVE_PROTO_TEXTENCODER_ENCODE: case TA_NATIVE_PROTO_TEXTENCODER_ENCODEINTO:
            if (!ta_encoder_is(state, call->receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a TextEncoder");
            if (call->id == TA_NATIVE_PROTO_TEXTENCODER_ENCODEINTO) return ta_encode_into(state, call->args);
            return ta_encode(state, call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0));
        case TA_NATIVE_PROTO_TEXTDECODER_DECODE:
            if (!ta_decoder_at(state, call->receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Illegal invocation: not a TextDecoder");
            return ta_decode(state, call);
        default: return ta_encoding_getter(state, call);
    }
}

/* TextEncoder.prototype or TextDecoder.prototype, over Object.prototype: the constructor, the
 * methods, the getters (enumerable and configurable, as WebIDL's attributes are) and @@toStringTag;
 * its handle pushed. */
bool ta_encoding_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    bool encoder = native == TA_NATIVE_GLOBAL_TEXTENCODER;
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}))
        return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == (encoder ? TA_TEXTENCODER : TA_TEXTDECODER) &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)})) return false;
    static const struct { const char *name; uint32_t getter; } getters[] = {
        {"encoding", TA_NATIVE_GET_TEXTENCODER_ENCODING}, {"encoding", TA_NATIVE_GET_TEXTDECODER_ENCODING},
        {"fatal", TA_NATIVE_GET_TEXTDECODER_FATAL}, {"ignoreBOM", TA_NATIVE_GET_TEXTDECODER_IGNOREBOM},
    };
    for (size_t index = encoder ? 0 : 1; index < (encoder ? 1 : sizeof getters / sizeof getters[0]); ++index) {
        ta_key key;
        ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, getters[index].getter), ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(getters[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor})) return false;
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits};
        if (!ta_record_put(ta_new_record_at(state, handle), &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(encoder ? "TextEncoder" : "TextDecoder")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}
