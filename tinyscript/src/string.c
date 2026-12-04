#include "internal.h"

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

/* Source text is UTF-8. JavaScript strings are sequences of UTF-16 code
 * units and may contain an unpaired surrogate, including in strict mode. */
static bool ta_source_point(ta_bytes text, size_t *position, uint32_t *point)
{
    uint8_t first = text.data[(*position)++];
    if (first < 0x80) {
        *point = first;
        return true;
    }
    if (first < 0xc2 || first > 0xf4) return false;
    size_t count = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
    if (count > text.length - *position) return false;
    uint32_t value = first & (0x3fu >> count);
    for (size_t i = 0; i < count; ++i) {
        uint8_t next = text.data[(*position)++];
        if ((next & 0xc0) != 0x80) return false;
        value = (value << 6) | (next & 0x3fu);
    }
    static const uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
    if (value < minimum[count] || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    *point = value;
    return true;
}

bool ta_valid_utf8(ta_bytes text)
{
    for (size_t offset = 0; offset < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &offset, &point)) return false;
    }
    return true;
}

static uint32_t ta_hex_digit(uint8_t byte)
{
    if (byte >= '0' && byte <= '9') return byte - (uint32_t)'0';
    if (byte >= 'A' && byte <= 'F') return byte - (uint32_t)'A' + 10;
    if (byte >= 'a' && byte <= 'f') return byte - (uint32_t)'a' + 10;
    return 16;
}

static bool ta_hex_escape(ta_bytes text, size_t *position, uint32_t kind, uint32_t *point)
{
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
    ta_buffer result = {output->data, output->capacity, 0};
    ta_writer writer = {&result, false};
    for (size_t position = 0; position < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &position, &point)) return TA_TINYSCRIPT_INVALID;
        ta_write_point(&writer, point);
        if (writer.failed) return TA_TINYSCRIPT_LIMIT;
    }
    output->length = result.length;
    return TA_TINYSCRIPT_OK;
}

bool ta_identifier_string(ta_bytes text, ta_buffer *units)
{
    ta_writer writer = {units, false};
    for (size_t pos = 0; pos < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &pos, &point)) return false;
        if (point == '\\' && (pos == text.length || text.data[pos++] != 'u' || !ta_hex_escape(text, &pos, 'u', &point))) return false;
        ta_write_point(&writer, point);
        if (writer.failed) return false;
    }
    return true;
}

static bool ta_cook_string(ta_bytes text, ta_buffer *units, uint8_t quote)
{
    ta_writer out = {units, false};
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
                    if (!ta_hex_escape(text, &position, point, &point)) return false;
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

static uint32_t ta_unit_at(ta_bytes units, size_t pos)
{
    return units.data[pos] | ((uint32_t)units.data[pos + 1] << 8);
}

bool ta_string_utf8(ta_bytes units, ta_buffer *output)
{
    if ((units.length & 1u) != 0) return false;
    ta_writer out = {output, false};
    for (size_t pos = 0; pos < units.length; pos += 2) {
        uint32_t point = ta_unit_at(units, pos);
        if (point >= 0xd800 && point <= 0xdfff) {
            uint32_t next = pos + 2 < units.length ? ta_unit_at(units, pos + 2) : 0;
            if (point <= 0xdbff && next >= 0xdc00 && next <= 0xdfff) {
                point = 0x10000 + ((point - 0xd800) << 10) + next - 0xdc00;
                pos += 2;
            } else point = 0xfffd;
        }
        if (point < 0x80) ta_write_byte(&out, (uint8_t)point);
        else {
            unsigned tail = point < 0x800 ? 1u : point < 0x10000 ? 2u : 3u;
            static const uint8_t prefix[] = {0, 0xc0, 0xe0, 0xf0};
            ta_write_byte(&out, (uint8_t)(prefix[tail] | (point >> (tail * 6))));
            while (tail != 0) {
                --tail;
                ta_write_byte(&out, (uint8_t)(0x80 | ((point >> (tail * 6)) & 0x3f)));
            }
        }
        if (out.failed) return false;
    }
    return true;
}

ta_tinyscript_status ta_tinyscript_encode_utf8(ta_bytes units, ta_buffer *output)
{
    if (!output || (output->capacity && !output->data) || (units.length && !units.data) || (units.length & 1u))
        return TA_TINYSCRIPT_INVALID;
    ta_buffer result = {output->data, output->capacity, 0};
    if (!ta_string_utf8(units, &result)) return TA_TINYSCRIPT_LIMIT;
    output->length = result.length;
    return TA_TINYSCRIPT_OK;
}
