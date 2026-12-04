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

static bool ta_report(ta_reader *reader, ta_tinyscript_status status, const char *message)
{
    ta_fail(reader->compilation, status, (ta_tinyscript_diagnostic){message, reader->source_index, ta_peek(reader).offset});
    return false;
}

bool ta_error(ta_reader *reader, const char *message)
{
    return ta_report(reader, TA_TINYSCRIPT_UNSUPPORTED, message);
}

bool ta_early_error(ta_reader *reader, const char *message)
{
    return ta_report(reader, TA_TINYSCRIPT_INVALID, message);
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
        if (ta_is(token, reserved[index])) return ta_early_error(reader, "reserved word in binding");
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

/* Skip a bracketed group from its opening token through its matching close.
 * Template text and substitution delimiters are not punctuation. */
static bool ta_skip_group(ta_reader *reader, const char *open, const char *close)
{
    if (!ta_expect(reader, open)) return false;
    uint32_t depth = 1;
    while (reader->position < reader->source->count) {
        ta_token token = reader->source->tokens[reader->position++];
        if (ta_is(token, open)) ++depth;
        else if (ta_is(token, close) && --depth == 0) return true;
    }
    return ta_error(reader, "unclosed group");
}

/* Advance past one statement of a script or module's top level, using the
 * grammar's spans where it records them. Nested statements are pending
 * continuations on an explicit stack, so the C stack never grows with them. */
/* `using x` (no line break between) starts a using declaration, which,
 * like let and const, needs a block (explicit resource management). */
bool ta_using_declaration(const ta_reader *reader)
{
    if (!ta_is(ta_peek(reader), "using") || reader->position + 1 >= reader->source->count) return false;
    ta_reader next = *reader;
    ++next.position;
    return ta_peek(&next).kind == TA_WORD && !ta_line_break(&next);
}

bool ta_statement_extent(ta_reader *reader)
{
    enum { TA_AFTER_IF, TA_AFTER_DO };
    uint8_t pending[TA_MAX_LOCALS];
    uint32_t depth = 0;
    bool nested = false;
    for (;;) {
        ta_token head = ta_peek(reader);
        bool complete = true;
        if (ta_using_declaration(reader))
            return nested ? ta_early_error(reader, "lexical declarations require a block here") : ta_error(reader, "unsupported using declaration");
        if (ta_is(head, "{")) {
            if (!ta_skip_group(reader, "{", "}")) return false;
        } else if (ta_take(reader, "if") || ta_take(reader, "while") || ta_take(reader, "with")) {
            if (ta_is(head, "if")) {
                if (depth == TA_MAX_LOCALS) return ta_error(reader, "statements nest too deeply");
                pending[depth++] = TA_AFTER_IF;
            }
            if (!ta_skip_group(reader, "(", ")")) return false;
            complete = false;
        } else if (ta_take(reader, "for")) {
            ta_take(reader, "await");
            if (!ta_skip_group(reader, "(", ")")) return false;
            complete = false;
        } else if (ta_take(reader, "do")) {
            if (depth == TA_MAX_LOCALS) return ta_error(reader, "statements nest too deeply");
            pending[depth++] = TA_AFTER_DO;
            complete = false;
        } else if (ta_take(reader, "try")) {
            if (!ta_skip_group(reader, "{", "}")) return false;
            if (ta_take(reader, "catch") && ((ta_is(ta_peek(reader), "(") && !ta_skip_group(reader, "(", ")")) ||
                                             !ta_skip_group(reader, "{", "}"))) return false;
            if (ta_take(reader, "finally") && !ta_skip_group(reader, "{", "}")) return false;
        } else if (ta_take(reader, "switch")) {
            if (!ta_skip_group(reader, "(", ")") || !ta_skip_group(reader, "{", "}")) return false;
        } else if (head.kind == TA_WORD && head.identifier && reader->position + 1 < reader->source->count &&
                   ta_is(reader->source->tokens[reader->position + 1], ":")) {
            reader->position += 2;
            complete = false;
        } else if (ta_take(reader, ";")) {
        } else if (head.statement_end) {
            reader->position = ta_token_at_byte(reader, head.statement_end);
            if (head.lexical) ta_take(reader, ";");
        } else if (head.form == TA_FORM_DECLARATION) {
            reader->position = ta_token_at_byte(reader, head.function_end);
        } else if (head.class_declaration) {
            reader->position = ta_token_at_byte(reader, head.class_end);
        } else if (ta_take(reader, "var")) {
            do {
                uint32_t end = ta_peek(reader).declarator_end;
                if (!end) return ta_error(reader, "unsupported var binding");
                reader->position = ta_token_at_byte(reader, end);
            } while (ta_take(reader, ","));
            ta_take(reader, ";");
        } else if (ta_take(reader, "break") || ta_take(reader, "continue") || ta_take(reader, "debugger")) {
            if (ta_peek(reader).identifier && !ta_line_break(reader)) ++reader->position;
            ta_take(reader, ";");
        } else return ta_error(reader, "unexpected token in supported syntax");
        nested = !complete;
        if (!complete) continue;
        bool resumed = false;
        while (depth && !resumed) {
            if (pending[--depth] == TA_AFTER_IF) {
                resumed = ta_take(reader, "else");
            } else {
                if (!ta_expect(reader, "while") || !ta_skip_group(reader, "(", ")")) return false;
                ta_take(reader, ";");
            }
        }
        if (!resumed) return true;
        nested = true;
    }
}
