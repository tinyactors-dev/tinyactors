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
