#include "json.h"

static uint32_t ta_json_peek(const ta_json_reader *reader)
{
    if (reader->position >= reader->source.length) return UINT32_MAX;
    const uint8_t *p = reader->source.data + reader->position;
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t ta_json_take(ta_json_reader *reader)
{
    uint32_t unit = ta_json_peek(reader);
    if (unit != UINT32_MAX) reader->position += 2;
    return unit;
}

static uint32_t ta_json_escape(ta_json_reader *reader)
{
    uint32_t unit = ta_json_take(reader);
    switch (unit) {
        case '"': case '/': case '\\': return unit;
        case 'b': return 8;
        case 'f': return 12;
        case 'n': return 10;
        case 'r': return 13;
        case 't': return 9;
        case 'u': break;
        default: return UINT32_MAX;
    }
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        unit = ta_json_take(reader);
        if (unit >= '0' && unit <= '9') value = value * 16 + unit - '0';
        else if (unit >= 'a' && unit <= 'f') value = value * 16 + unit - 'a' + 10;
        else if (unit >= 'A' && unit <= 'F') value = value * 16 + unit - 'A' + 10;
        else return UINT32_MAX;
    }
    return value;
}

static ta_json_token ta_json_text(ta_json_reader *reader)
{
    size_t start = reader->position, decoded = 0;
    for (;;) {
        uint32_t unit = ta_json_take(reader);
        if (unit == '"') return (ta_json_token){TA_JSON_TEXT,
            {reader->source.data + start, reader->position - start - 2}, decoded};
        if (unit < 32 || unit == UINT32_MAX || (unit == '\\' && ta_json_escape(reader) == UINT32_MAX))
            return (ta_json_token){0};
        decoded += 2;
    }
}

void ta_json_unescape(const ta_json_token *token, uint8_t *output)
{
    if (token->decoded_bytes == token->text.length) {
        ta_copy(output, token->text.data, token->text.length);
        return;
    }
    ta_json_reader reader = {token->text, 0};
    for (size_t i = 0; i < token->decoded_bytes; i += 2) {
        uint32_t unit = ta_json_take(&reader);
        if (unit == '\\') unit = ta_json_escape(&reader);
        output[i] = (uint8_t)unit;
        output[i + 1] = (uint8_t)(unit >> 8);
    }
}

static bool ta_json_digit(uint32_t unit)
{
    return unit >= '0' && unit <= '9';
}

static ta_json_token ta_json_number(ta_json_reader *reader, uint32_t first)
{
    size_t start = reader->position - 2;
    if (first == '-') first = ta_json_take(reader);
    if (!ta_json_digit(first)) return (ta_json_token){0};
    if (first != '0') while (ta_json_digit(ta_json_peek(reader))) reader->position += 2;
    if (ta_json_peek(reader) == '.') {
        reader->position += 2;
        if (!ta_json_digit(ta_json_take(reader))) return (ta_json_token){0};
        while (ta_json_digit(ta_json_peek(reader))) reader->position += 2;
    }
    uint32_t next = ta_json_peek(reader);
    if (next == 'e' || next == 'E') {
        reader->position += 2;
        next = ta_json_peek(reader);
        if (next == '+' || next == '-') reader->position += 2;
        if (!ta_json_digit(ta_json_take(reader))) return (ta_json_token){0};
        while (ta_json_digit(ta_json_peek(reader))) reader->position += 2;
    }
    return (ta_json_token){TA_JSON_NUMBER, {reader->source.data + start, reader->position - start}, 0};
}

ta_json_token ta_json_next(ta_json_reader *reader)
{
    uint32_t unit;
    do unit = ta_json_take(reader); while (unit == ' ' || unit == '\t' || unit == '\n' || unit == '\r');
    ta_json_kind kind;
    const char *suffix;
    switch (unit) {
        case UINT32_MAX: return (ta_json_token){.kind = TA_JSON_END};
        case '{': return (ta_json_token){.kind = TA_JSON_OBJECT};
        case '[': return (ta_json_token){.kind = TA_JSON_ARRAY};
        case '}': return (ta_json_token){.kind = TA_JSON_CLOSE_OBJECT};
        case ']': return (ta_json_token){.kind = TA_JSON_CLOSE_ARRAY};
        case ':': return (ta_json_token){.kind = TA_JSON_COLON};
        case ',': return (ta_json_token){.kind = TA_JSON_COMMA};
        case '"': return ta_json_text(reader);
        case 'f': kind = TA_JSON_FALSE; suffix = "alse"; break;
        case 't': kind = TA_JSON_TRUE; suffix = "rue"; break;
        case 'n': kind = TA_JSON_NULL; suffix = "ull"; break;
        default: return ta_json_number(reader, unit);
    }
    while (*suffix) if (ta_json_take(reader) != (uint32_t)*suffix++) return (ta_json_token){0};
    return (ta_json_token){.kind = kind};
}

/* Geometric growth bounds copying across the entire traversal. The final
 * buffer becomes the guest string's backing store. */
static bool ta_json_reserve(ta_json_output *out, size_t bytes)
{
    ta_buffer *buffer = &out->text;
    if (bytes <= buffer->capacity - buffer->length) return true;
    if (bytes > SIZE_MAX - buffer->length) return false;
    size_t needed = buffer->length + bytes;
    size_t room = ta_arena_room(out->arena);
    if (needed > room || needed / 2 > INT32_MAX) return false;
    size_t capacity = buffer->capacity ? buffer->capacity : 256;
    while (capacity < needed && capacity <= room / 2) capacity *= 2;
    if (capacity < needed || capacity > room) capacity = needed;
    uint8_t *storage = ta_allocate(out->arena, capacity, 1);
    if (!storage) return false;
    ta_copy(storage, buffer->data, buffer->length);
    buffer->capacity = capacity;
    buffer->data = storage;
    return true;
}

bool ta_json_units(ta_json_output *out, ta_bytes text)
{
    if (!text.length) return true;
    if (!ta_json_reserve(out, text.length)) return false;
    ta_copy(out->text.data + out->text.length, text.data, text.length);
    out->text.length += text.length;
    return true;
}

bool ta_json_ascii(ta_json_output *out, ta_bytes text)
{
    if (text.length > SIZE_MAX / 2 || !ta_json_reserve(out, text.length * 2)) return false;
    for (size_t i = 0; i < text.length; ++i) {
        out->text.data[out->text.length++] = text.data[i];
        out->text.data[out->text.length++] = 0;
    }
    return true;
}

bool ta_json_quote(ta_json_output *out, ta_bytes text)
{
    const uint8_t *data = text.data;
    size_t bytes = text.length;
    if (bytes <= SIZE_MAX - 4u && ta_json_reserve(out, bytes + 4u)) {
        uint8_t *dst = out->text.data + out->text.length;
        dst[0] = '"';
        dst[1] = 0;
        size_t at = 0;
        for (; at + 1u < bytes; at += 2u) {
            uint8_t low = data[at], high = data[at + 1u];
            if (__builtin_expect(high == 0u && low >= 32u && low != '"' && low != '\\', 1)) {
                dst[2u + at] = low;
                dst[3u + at] = 0;
                continue;
            }
            uint32_t unit = (uint32_t)low | ((uint32_t)high << 8);
            if (__builtin_expect(unit < 32u || unit == '"' || unit == '\\' || (unit >= 0xd800u && unit <= 0xdfffu), 0))
                break;
            dst[2u + at] = low;
            dst[3u + at] = high;
        }
        if (__builtin_expect(at >= bytes, 1)) {
            dst[bytes + 2u] = '"';
            dst[bytes + 3u] = 0;
            out->text.length += bytes + 4u;
            return true;
        }
    }
    const ta_bytes quote = ta_text("\"");
    if (!ta_json_ascii(out, quote)) return false;
    size_t start = 0;
    ta_json_reader reader = {text, 0};
    while (reader.position < text.length) {
        size_t at = reader.position;
        uint32_t unit = ta_json_take(&reader);
        if (unit >= 0xd800 && unit <= 0xdbff && ta_json_peek(&reader) >= 0xdc00 && ta_json_peek(&reader) <= 0xdfff) {
            reader.position += 2;
            continue;
        }
        if (unit >= 32 && unit != '"' && unit != '\\' && (unit < 0xd800 || unit > 0xdfff)) continue;
        if (at > start && !ta_json_units(out, (ta_bytes){text.data + start, at - start})) return false;
        start = reader.position;
        uint8_t escaped[6] = {'\\', 0};
        size_t length = 2;
        switch (unit) {
            case '"': case '\\': escaped[1] = (uint8_t)unit; break;
            case 8: escaped[1] = 'b'; break;
            case 9: escaped[1] = 't'; break;
            case 10: escaped[1] = 'n'; break;
            case 12: escaped[1] = 'f'; break;
            case 13: escaped[1] = 'r'; break;
            default:
                escaped[1] = 'u'; length = 6;
                for (unsigned i = 0; i < 4; ++i) escaped[5 - i] = (uint8_t)"0123456789abcdef"[(unit >> (i * 4)) & 15u];
                break;
        }
        if (!ta_json_ascii(out, (ta_bytes){escaped, length})) return false;
    }
    return (start == text.length || ta_json_units(out, (ta_bytes){text.data + start, text.length - start})) &&
        ta_json_ascii(out, quote);
}
