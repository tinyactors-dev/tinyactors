/* Token reader over the generated parser's terminals: peeking, matching, identifiers and statement
 * ends. */
#include "compiler-internal.h"

ta_token ta_peek(const ta_reader *reader)
{
    if (reader->position < reader->source->count)
        return reader->source->tokens[reader->position];
    return (ta_token){.offset = (uint32_t)reader->compilation->sources[reader->source_index].text.length};
}

bool ta_is(ta_token token, const char *spelling)
{
    return token.kind < TA_TEMPLATE_CHUNK && ta_equal(token.text, ta_text(spelling));
}

bool ta_take(ta_reader *reader, const char *spelling)
{
    if (!ta_is(ta_peek(reader), spelling)) return false;
    ++reader->position;
    return true;
}

bool ta_error(ta_reader *reader, const char *message)
{
    ta_fail(reader->compilation, TA_TINYSCRIPT_UNSUPPORTED,
            (ta_tinyscript_diagnostic){message, reader->source_index, ta_peek(reader).offset});
    return false;
}

bool ta_expect(ta_reader *reader, const char *spelling)
{
    return ta_take(reader, spelling) || ta_error(reader, "unexpected token in supported syntax");
}

bool ta_identifier(ta_reader *reader, ta_bytes *name)
{
    static const char *const reserved[] = {
        "if", "else", "return", "while", "function", "import", "export", "let", "const",
        "true", "false", "var", "break", "continue", "class", "new", "this", "super",
        "await", "yield", "null", "throw", "try", "for", "switch", "with", "debugger", "enum",
    };
    ta_token token = ta_peek(reader);
    if (token.kind != TA_WORD || token.text.length == 0) return ta_error(reader, "expected identifier");
    for (size_t index = 0; index < sizeof reserved / sizeof reserved[0]; ++index)
        if (ta_is(token, reserved[index])) return ta_error(reader, "reserved word in binding");
    ++reader->position;
    *name = token.text;
    return true;
}

bool ta_collection_types(ta_reader *reader, bool map)
{
    if (!ta_take(reader, "<")) return true;
    unsigned count = map ? 2u : 1u;
    for (unsigned i = 0; i < count; ++i) {
        if (i && !ta_expect(reader, ",")) return false;
        do {
            if (!(ta_take(reader, "number") || ta_take(reader, "string") || ta_take(reader, "boolean") ||
                  ta_take(reader, "bigint") || ta_take(reader, "null") || ta_take(reader, "undefined") ||
                  ta_take(reader, "unknown") || ta_take(reader, "any") || ta_take(reader, "object") || ta_take(reader, "symbol")))
                return ta_error(reader, "unsupported collection type argument");
        } while (ta_take(reader, "|"));
    }
    return ta_expect(reader, ">");
}

const ta_ts_declaration *ta_type_name_lookup(const ta_tokens *source, const ta_token *type, bool *ambiguous)
{
    const ta_ts_declaration *best = NULL;
    bool duplicate = false;
    for (const ta_ts_declaration *decl = source->type_names; decl; decl = decl->next) {
        if (!ta_equal(decl->name, type->text) ||
            (decl->scope_end && (type->offset < decl->scope_begin || type->offset >= decl->scope_end))) continue;
        if (!best || (decl->scope_end && (!best->scope_end || decl->scope_begin > best->scope_begin))) {
            best = decl;
            duplicate = false;
        } else if (decl->scope_end == best->scope_end && decl->scope_begin == best->scope_begin) duplicate = true;
    }
    if (ambiguous) *ambiguous = duplicate;
    return best;
}

void ta_skip_type_span(ta_reader *reader, unsigned kind)
{
    ta_token token = ta_peek(reader);
    if (token.type_fact == kind) reader->position = ta_token_at_byte(reader, token.type_end);
}

bool ta_line_break(const ta_reader *reader)
{
    if (reader->position == 0 || reader->position >= reader->source->count) return false;
    ta_token previous = reader->source->tokens[reader->position - 1];
    size_t start = previous.source_end;
    size_t end = ta_peek(reader).offset;
    ta_bytes bytes = reader->compilation->sources[reader->source_index].text;
    return ta_has_line_break(bytes, start, end);
}

bool ta_same_line_after(const ta_reader *reader)
{
    ta_reader after = *reader;
    ++after.position;
    return !ta_line_break(&after);
}

bool ta_end_statement(ta_reader *reader)
{
    return ta_take(reader, ";") || ta_is(ta_peek(reader), "}") ||
        ta_peek(reader).text.length == 0 || ta_line_break(reader) ||
        ta_error(reader, "expected a semicolon or line break");
}

uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset)
{
    uint32_t lo = reader->position, hi = reader->source->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (reader->source->tokens[mid].offset < offset) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
