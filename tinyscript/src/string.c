#include "internal.h"
#include "number.h"
#define TA_UNICODE_CASE
#include "unicode.inc"

#include "instructions.inc"

unsigned ta_type_name(uint8_t kind)
{
    return ta_type_atoms[kind] ? ta_type_atoms[kind] - 1u : TA_NAME_COUNT;
}

ta_bytes ta_type_name_units(unsigned index)
{
    if (index >= TA_NAME_COUNT) return (ta_bytes){0};
    return (ta_bytes){ta_name_atoms[index].units, ta_name_atoms[index].length};
}

static uint32_t ta_hex_digit(uint8_t byte)
{
    if (byte >= '0' && byte <= '9') return byte - (uint32_t)'0';
    if (byte >= 'A' && byte <= 'F') return byte - (uint32_t)'A' + 10;
    if (byte >= 'a' && byte <= 'f') return byte - (uint32_t)'a' + 10;
    return 16;
}

/* The escape \x or \u whose digits start at *position: *point holds its letter, x or u, on entry
 * and the code point it names on success, and *position moves past it. */
static bool ta_hex_escape(ta_bytes text, size_t *position, uint32_t *point)
{
    uint32_t kind = *point;
    bool braced = kind == 'u' && *position < text.length && text.data[*position] == '{';
    if (braced) ++*position;
    size_t start = *position;
    size_t width = kind == 'x' ? 2u : 4u;
    uint32_t value = 0;
    while (*position < text.length && (braced || *position - start < width)) {
        uint8_t byte = text.data[*position];
        if (braced && byte == '}') break;
        uint32_t digit = ta_hex_digit(byte);
        if (digit == 16 || value > 0x10ffffu / 16) return false;
        value = value * 16 + digit;
        ++*position;
    }
    if (braced) {
        if (*position == start || *position == text.length || value > 0x10ffff) return false;
        ++*position;
    } else if (*position - start != width) return false;
    *point = value;
    return true;
}

static void ta_write_unit(ta_writer *out, uint32_t unit)
{
    ta_write_byte(out, (uint8_t)unit);
    ta_write_byte(out, (uint8_t)(unit >> 8));
}

static void ta_write_point(ta_writer *out, uint32_t point)
{
    if (point >= 0x10000) {
        point -= 0x10000;
        ta_write_unit(out, 0xd800 + (point >> 10));
        point = 0xdc00 + (point & 0x3ff);
    }
    ta_write_unit(out, point);
}

/* Text at the embedding boundary is literal, including backslashes and
 * embedded NULs. Source escapes are handled only by the compiler. */
ta_tinyscript_status ta_tinyscript_decode_utf8(ta_bytes text, ta_buffer *output)
{
    if (!output || (output->capacity && !output->data) || (text.length && !text.data))
        return TA_TINYSCRIPT_INVALID;
    /* Into the output, then, when it is short, counted: malformed UTF-8 past its end is INVALID too. */
    ta_buffer result = {output->data, output->capacity, 0}, counted = {0};
    ta_writer writer = {&result, false, false};
    for (size_t position = 0; position < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &position, &point)) return TA_TINYSCRIPT_INVALID;
        size_t before = writer.output->length;
        ta_write_point(&writer, point);
        if (ta_writer_full(&writer)) {
            /* The count goes on from the bytes before this point, which may have half fit. */
            counted.length = counted.capacity = before;
            writer = (ta_writer){&counted, true, true};
            ta_write_point(&writer, point);
        }
    }
    output->length = writer.counting ? ta_counted(&counted) : result.length;
    return writer.counting ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

bool ta_identifier_point(ta_bytes text, size_t *position, uint32_t *point)
{
    if (!ta_source_point(text, position, point)) return false;
    if (*point != '\\') return true;
    if (*position >= text.length || text.data[(*position)++] != 'u') return false;
    *point = 'u';
    return ta_hex_escape(text, position, point);
}

bool ta_identifier_string(ta_bytes text, ta_buffer *units)
{
    ta_writer writer = {units, false, false};
    for (size_t pos = 0; pos < text.length;) {
        uint32_t point;
        if (!ta_identifier_point(text, &pos, &point)) return false;
        ta_write_point(&writer, point);
        if (writer.failed) return false;
    }
    return true;
}

static bool ta_cook_string(ta_bytes text, ta_buffer *units, uint8_t quote)
{
    ta_writer out = {units, false, false};
    for (size_t position = 0; position < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &position, &point)) return false;
        if (quote && (point == '\r' || point == '\n' || point == quote)) return false;
        if (!quote && point == '\r') {
            if (position < text.length && text.data[position] == '\n') ++position;
            point = '\n';
        }
        if (point == '\\') {
            if (position == text.length || !ta_source_point(text, &position, &point)) return false;
            switch (point) {
                case '\r':
                    if (position < text.length && text.data[position] == '\n') ++position;
                    continue;
                case '\n': case 0x2028: case 0x2029: continue;
                case 'b': point = 8; break;
                case 't': point = 9; break;
                case 'n': point = 10; break;
                case 'v': point = 11; break;
                case 'f': point = 12; break;
                case 'r': point = 13; break;
                case '0':
                    if (position < text.length && text.data[position] >= '0' && text.data[position] <= '9')
                        return false;
                    point = 0;
                    break;
                case 'x': case 'u':
                    if (!ta_hex_escape(text, &position, &point)) return false;
                    break;
                default:
                    if (point >= '1' && point <= '9') return false;
            }
        }
        ta_write_point(&out, point);
        if (out.failed) return false;
    }
    return true;
}

bool ta_string_decode(ta_bytes literal, ta_buffer *units)
{
    if (literal.length < 2 || (literal.data[0] != '\'' && literal.data[0] != '"') ||
        literal.data[literal.length - 1] != literal.data[0]) return false;
    ta_bytes text = {literal.data + 1, literal.length - 2};
    return ta_cook_string(text, units, literal.data[0]);
}

bool ta_template_decode(ta_bytes text, ta_buffer *units)
{
    return ta_cook_string(text, units, 0);
}

/* A template chunk's raw text (TRV, ECMA-262 13.2.8.6): the source as written, its line terminators
 * CR and CR LF read as LF. */
bool ta_template_raw(ta_bytes text, ta_buffer *units)
{
    ta_writer out = {units, false, false};
    for (size_t position = 0; position < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &position, &point)) return false;
        if (point == '\r') {
            if (position < text.length && text.data[position] == '\n') ++position;
            point = '\n';
        }
        ta_write_point(&out, point);
        if (out.failed) return false;
    }
    return true;
}

static uint32_t ta_unit_at(ta_bytes units, size_t pos)
{
    return units.data[pos] | ((uint32_t)units.data[pos + 1] << 8);
}

void ta_write_utf8_point(ta_writer *out, uint32_t point)
{
    if (point < 0x80) {
        ta_write_byte(out, (uint8_t)point);
        return;
    }
    unsigned tail = point < 0x800 ? 1u : point < 0x10000 ? 2u : 3u;
    static const uint8_t prefix[] = {0, 0xc0, 0xe0, 0xf0};
    ta_write_byte(out, (uint8_t)(prefix[tail] | (point >> (tail * 6))));
    while (tail != 0) {
        --tail;
        ta_write_byte(out, (uint8_t)(0x80 | ((point >> (tail * 6)) & 0x3f)));
    }
}

bool ta_string_utf8(ta_bytes units, ta_buffer *output)
{
    if ((units.length & 1u) != 0) return false;
    ta_writer out = {output, false, false};
    for (size_t pos = 0; pos < units.length;) {
        uint32_t point = ta_next_codepoint(units, &pos);
        if (point >= 0xd800 && point <= 0xdfff) point = 0xfffd;
        ta_write_utf8_point(&out, point);
        if (out.failed) return false;
    }
    return true;
}

static bool ta_uri_reserved(uint32_t unit)
{
    switch (unit) {
        case ';': case '/': case '?': case ':': case '@': case '&':
        case '=': case '+': case '$': case ',': case '#': return true;
        default: return false;
    }
}

static bool ta_ascii_alphanumeric(uint32_t unit)
{
    return (unit >= 'A' && unit <= 'Z') || (unit >= 'a' && unit <= 'z') || (unit >= '0' && unit <= '9');
}

static bool ta_uri_unescaped(uint32_t unit)
{
    if (ta_ascii_alphanumeric(unit)) return true;
    switch (unit) {
        case '-': case '_': case '.': case '!': case '~': case '*': case '\'': case '(': case ')': return true;
        default: return false;
    }
}

static bool ta_percent_byte(ta_bytes input, size_t *cursor, uint8_t *value)
{
    if (input.length - *cursor < 6 || ta_unit_at(input, *cursor) != '%') return false;
    uint32_t high = ta_unit_at(input, *cursor + 2), low = ta_unit_at(input, *cursor + 4);
    if (high > 127 || low > 127) return false;
    high = ta_hex_digit((uint8_t)high);
    low = ta_hex_digit((uint8_t)low);
    if (high == 16 || low == 16) return false;
    *value = (uint8_t)((high << 4) | low);
    *cursor += 6;
    return true;
}

/* Each scalar occupies one to four percent-encoded UTF-8 bytes. The UTF-8
 * reader also rejects overlong sequences, surrogates and non-scalars. */
static bool ta_percent_point(ta_bytes input, size_t *cursor, uint32_t *point)
{
    uint8_t bytes[4];
    if (!ta_percent_byte(input, cursor, &bytes[0])) return false;
    unsigned width = bytes[0] < 0x80 ? 1u : bytes[0] < 0xe0 ? 2u : bytes[0] < 0xf0 ? 3u : 4u;
    for (unsigned i = 1; i < width; ++i)
        if (!ta_percent_byte(input, cursor, &bytes[i])) return false;
    size_t position = 0;
    return ta_source_point((ta_bytes){bytes, width}, &position, point);
}

static void ta_write_percent_hex(ta_writer *out, uint32_t value, unsigned digits)
{
    static const uint8_t hex[] = "0123456789ABCDEF";
    ta_write_unit(out, '%');
    if (digits == 4) ta_write_unit(out, 'u');
    while (digits > 0) {
        --digits;
        ta_write_unit(out, hex[(value >> (4 * digits)) & 15u]);
    }
}

static void ta_write_percent_point(ta_writer *output, uint32_t point)
{
    uint8_t bytes[4];
    ta_buffer encoded = {bytes, sizeof bytes, 0};
    ta_write_utf8_point(&(ta_writer){&encoded, false, false}, point);
    for (size_t i = 0; i < encoded.length; ++i) ta_write_percent_hex(output, bytes[i], 2);
}

/* ECMA-262 Encode/Decode. Keep runs of unchanged UTF-16 as slices. In
 * particular, decodeURI preserves the original hex case of a reserved byte
 * and leaves literal UTF-16 units (including lone surrogates) untouched. */
ta_tinyscript_status ta_string_uri(ta_escape_operation operation, ta_bytes input, ta_buffer *output)
{
    bool encode = operation == TA_URI_ENCODE || operation == TA_URI_ENCODE_COMPONENT;
    bool preserve = operation == TA_URI_ENCODE || operation == TA_URI_DECODE;
    size_t copied = 0;
    ta_writer out = {output, false, false};
    for (size_t cursor = 0; cursor < input.length;) {
        size_t start = cursor;
        uint32_t point;
        if (encode) {
            point = ta_next_codepoint(input, &cursor);
            if (point >= 0xd800 && point <= 0xdfff) return TA_TINYSCRIPT_INVALID;
            if (ta_uri_unescaped(point)) continue;
        } else {
            if (ta_unit_at(input, cursor) != '%') {
                cursor += 2;
                continue;
            }
            if (!ta_percent_point(input, &cursor, &point)) return TA_TINYSCRIPT_INVALID;
        }
        if (preserve && ta_uri_reserved(point)) continue;
        ta_write(&out, (ta_bytes){input.data + copied, start - copied});
        if (encode) ta_write_percent_point(&out, point);
        else ta_write_point(&out, point);
        if (out.failed) return TA_TINYSCRIPT_LIMIT;
        copied = cursor;
    }
    if (copied) ta_write(&out, (ta_bytes){input.data + copied, input.length - copied});
    return out.failed ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

/* Annex B uses code units and two escape widths. Malformed input remains
 * literal. A failed %u attempt still permits escapes at later positions. */
static bool ta_legacy_safe(uint32_t unit)
{
    if (ta_ascii_alphanumeric(unit)) return true;
    switch (unit) {
        case '@': case '*': case '_': case '+': case '-': case '.': case '/': return true;
        default: return false;
    }
}

static bool ta_legacy_hex(ta_bytes digits, uint32_t *value)
{
    uint32_t unit = 0;
    for (size_t i = 0; i < digits.length; i += 2) {
        uint32_t code = ta_unit_at(digits, i);
        if (code > 127) return false;
        uint32_t digit = ta_hex_digit((uint8_t)code);
        if (digit == 16) return false;
        unit = 16 * unit + digit;
    }
    *value = unit;
    return true;
}

ta_tinyscript_status ta_string_legacy_escape(ta_escape_operation operation, ta_bytes input, ta_buffer *output)
{
    size_t copied = 0;
    ta_writer out = {output, false, false};
    for (size_t cursor = 0; cursor < input.length;) {
        size_t start = cursor;
        uint32_t unit = ta_unit_at(input, cursor);
        cursor += 2;
        if (operation == TA_LEGACY_ESCAPE) {
            if (ta_legacy_safe(unit)) continue;
            ta_write(&out, (ta_bytes){input.data + copied, start - copied});
            ta_write_percent_hex(&out, unit, unit <= 255 ? 2u : 4u);
        } else {
            if (unit != '%' || input.length - cursor < 4) continue;
            bool wide = ta_unit_at(input, cursor) == 'u';
            size_t bytes = wide ? 8u : 4u, prefix = wide ? 2u : 0u;
            if (input.length - cursor < bytes + prefix ||
                !ta_legacy_hex((ta_bytes){input.data + cursor + prefix, bytes}, &unit)) continue;
            cursor += prefix + bytes;
            ta_write(&out, (ta_bytes){input.data + copied, start - copied});
            ta_write_unit(&out, unit);
        }
        if (out.failed) return TA_TINYSCRIPT_LIMIT;
        copied = cursor;
    }
    if (copied) ta_write(&out, (ta_bytes){input.data + copied, input.length - copied});
    return out.failed ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

static void ta_write_escape_hex(ta_writer *out, uint32_t value, unsigned digits)
{
    static const uint8_t hex[] = "0123456789abcdef";
    ta_write_unit(out, '\\');
    ta_write_unit(out, digits == 4 ? 'u' : 'x');
    while (digits > 0) {
        --digits;
        ta_write_unit(out, hex[(value >> (4 * digits)) & 15u]);
    }
}

/* RegExp.escape (22.2.5.1): EncodeForRegExpEscape of each code point, after \x escapes of a leading
 * ASCII letter or digit. Syntax characters and / take a backslash; the other punctuators, white
 * space, line terminators and lone surrogates become \xHH at most 0xFF, else \uHHHH per code unit;
 * the control escapes 9 to 13 their letters. A string that needs none leaves output empty. */
ta_tinyscript_status ta_string_regexp_escape(ta_bytes input, ta_buffer *output)
{
    static const char control[] = "tnvfr";
    size_t copied = 0;
    ta_writer out = {output, false, false};
    for (size_t cursor = 0; cursor < input.length;) {
        size_t start = cursor;
        uint32_t point = ta_next_codepoint(input, &cursor);
        bool alphanumeric = (point >= '0' && point <= '9') || ((point | 32u) >= 'a' && (point | 32u) <= 'z');
        bool syntax = false, punctuator = false;
        switch (point) {
            case '^': case '$': case '\\': case '.': case '*': case '+': case '?': case '(': case ')':
            case '[': case ']': case '{': case '}': case '|': case '/': syntax = true; break;
            case ',': case '-': case '=': case '<': case '>': case '#': case '&': case '!': case '%':
            case ':': case ';': case '@': case '~': case '\'': case '`': case '"': punctuator = true; break;
            default: break;
        }
        bool surrogate = point >= 0xd800 && point <= 0xdfff;
        if (!(start == 0 && alphanumeric) && !syntax && !punctuator && !surrogate && !ta_js_space(point)) continue;
        ta_write(&out, (ta_bytes){input.data + copied, start - copied});
        if (syntax) {
            ta_write_unit(&out, '\\');
            ta_write_unit(&out, point);
        } else if (point >= 9 && point <= 13) {
            ta_write_unit(&out, '\\');
            ta_write_unit(&out, (uint8_t)control[point - 9]);
        } else if (point <= 0xff) ta_write_escape_hex(&out, point, 2);
        else for (size_t unit = start; unit < cursor; unit += 2) ta_write_escape_hex(&out, ta_unit_at(input, unit), 4);
        if (out.failed) return TA_TINYSCRIPT_LIMIT;
        copied = cursor;
    }
    if (copied) ta_write(&out, (ta_bytes){input.data + copied, input.length - copied});
    return out.failed ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_encode_utf8(ta_bytes units, ta_buffer *output)
{
    if (!output || (output->capacity && !output->data) || (units.length && !units.data) || (units.length & 1u))
        return TA_TINYSCRIPT_INVALID;
    ta_buffer result = {output->data, output->capacity, 0};
    if (ta_string_utf8(units, &result)) {
        output->length = result.length;
        return TA_TINYSCRIPT_OK;
    }
    /* Short: the bytes it needs, each unpaired surrogate U+FFFD's three. */
    size_t needed = 0;
    for (size_t position = 0; position < units.length;) {
        uint32_t point = ta_next_codepoint(units, &position);
        needed += point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
    }
    output->length = needed;
    return TA_TINYSCRIPT_LIMIT;
}

bool ta_equals_ascii(ta_bytes utf16, ta_bytes ascii)
{
    if (utf16.length / 2 != ascii.length || (utf16.length & 1)) return false;
    for (size_t i = 0; i < ascii.length; ++i)
        if (utf16.data[2*i] != ascii.data[i] || utf16.data[2*i + 1] != 0) return false;
    return true;
}

/* Unicode's case tables: the full mappings in the root locale (ECMA-262, 22.1.3.28 and 22.1.3.30). */

static bool ta_ucd_has(const uint32_t *bounds, size_t count, uint32_t point)
{
    size_t low = 0, high = count; /* low becomes the number of bounds at or below point */
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (bounds[middle] <= point) low = middle + 1;
        else high = middle;
    }
    return low & 1;
}

bool ta_unicode_cased(uint32_t point)
{
    return ta_ucd_has(ta_ucd_cased, sizeof ta_ucd_cased / sizeof *ta_ucd_cased, point);
}

bool ta_unicode_case_ignorable(uint32_t point)
{
    return ta_ucd_has(ta_ucd_case_ignorable, sizeof ta_ucd_case_ignorable / sizeof *ta_ucd_case_ignorable, point);
}

uint32_t ta_unicode_simple_case(uint32_t point, bool upper)
{
    if (point < 128) {
        if (upper) return point >= 'a' && point <= 'z' ? point - 32 : point;
        return point >= 'A' && point <= 'Z' ? point + 32 : point;
    }
    const uint32_t *runs = upper ? ta_ucd_upper_runs : ta_ucd_lower_runs;
    const int32_t *deltas = upper ? ta_ucd_upper_deltas : ta_ucd_lower_deltas;
    size_t low = 0, high = upper ? sizeof ta_ucd_upper_runs / sizeof *ta_ucd_upper_runs
                                 : sizeof ta_ucd_lower_runs / sizeof *ta_ucd_lower_runs;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if ((runs[middle] & 0x1FFFFF) <= point) low = middle + 1;
        else high = middle;
    }
    if (!low) return point;
    uint32_t run = runs[low - 1], start = run & 0x1FFFFF, count = ((run >> 21) & 0x3FF) + 1, stride = (run >> 31) + 1;
    uint32_t offset = point - start;
    if (offset % stride || offset / stride >= count) return point;
    return (uint32_t)((int32_t)point + deltas[low - 1]);
}

/* SpecialCasing's mapping of point, packed as (offset << 2) | length, or 0. */
uint16_t ta_unicode_special_case(uint32_t point, bool upper)
{
    size_t low = 0, high = sizeof ta_ucd_specials / sizeof *ta_ucd_specials, end = high;
    if (point < ta_ucd_specials[0].code) return 0;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_ucd_specials[middle].code < point) low = middle + 1;
        else high = middle;
    }
    if (low == end || ta_ucd_specials[low].code != point) return 0;
    return upper ? ta_ucd_specials[low].upper : ta_ucd_specials[low].lower;
}

const uint16_t *ta_unicode_special_units(uint16_t special)
{
    return ta_ucd_special_pool + (special >> 2);
}

const uint32_t *ta_unicode_cased_bounds(size_t *count)
{
    *count = sizeof ta_ucd_cased / sizeof *ta_ucd_cased;
    return ta_ucd_cased;
}
