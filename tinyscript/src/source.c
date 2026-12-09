#include "resolve.h"
#include "lower-tree.h"
#include "number.h"
#include "regexp.h"
#include "tinyparse.h"
#include "grammar-symbols.h"
#include "grammar-tables.inc"
#include "estree.h"
tinyparse_result javascript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result javascript_run(tinyparse_parser *parser);
tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result typescript_run(tinyparse_parser *parser);

/* The names strict code reserves (ECMA-262 13.1.1, 12.7.2) that the std grammars read as
 * identifiers: an IdentifierReference, BindingIdentifier or LabelIdentifier spelled so is a
 * SyntaxError (Tinyscript compiles strict code only, d-strict). */
static const char *const ta_strict_reserved[] = {
    "implements", "interface", "let", "package", "private", "protected", "public", "static", "yield"
};

static bool ta_strict_reserved_name(ta_bytes raw)
{
    /* The first byte first: most names differ there, and the word is not measured. */
    for (size_t i = 0; i < sizeof ta_strict_reserved / sizeof ta_strict_reserved[0]; ++i)
        if (raw.length != 0 && raw.data[0] == (uint8_t)ta_strict_reserved[i][0] && ta_equal(raw, ta_text(ta_strict_reserved[i])))
            return true;
    return false;
}

static bool ta_name_byte(uint8_t byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        byte == '_' || byte == '$';
}

typedef struct {
    bool names;     /* A `\u` escape, a non-ASCII character or a strict reserved word: names to check at their leaves. */
    size_t invalid; /* The offset of invalid UTF-8, or SIZE_MAX. */
} ta_lexical_view;

/* tinyparse's std grammars read UTF-8 as it is: Unicode spaces and line
 * terminators by their bytes, and every other non-ASCII character as part of a
 * name, since a byte lexer holds no ID_Start or ID_Continue table. So the source
 * is pushed unchanged once it is valid UTF-8, and a name holding a non-ASCII
 * character or an escape is checked at its leaf (ta_invalid_name). */
static tinyparse_result ta_push_source(tinyparse_parser *parser, ta_bytes text, ta_lexical_view *view)
{
    size_t pos = 0;
    while (pos < text.length) {
        uint8_t byte = text.data[pos];
        if (byte < 0x80) {
            if (byte == '\\' && pos + 1 < text.length && text.data[pos + 1] == 'u') view->names = true;
            if (!view->names && ta_name_byte(byte) && (pos == 0 || !ta_name_byte(text.data[pos - 1]))) {
                size_t end = pos;
                while (end < text.length && ta_name_byte(text.data[end])) ++end;
                view->names = ta_strict_reserved_name((ta_bytes){text.data + pos, end - pos});
                pos = end;
                continue;
            }
            ++pos;
            continue;
        }
        size_t start = pos;
        uint32_t point;
        if (!ta_source_point(text, &pos, &point)) {
            view->invalid = start;
            return TINYPARSE_SYNTAX_ERROR;
        }
        view->names = true;
    }
    return tinyparse_push(parser, (tinyparse_string){text.data, (uint32_t)text.length});
}

static bool ta_name_terminal(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name ||
           symbol == TA_GRAMMAR_private_property_identifier;
}

/* Bound only the reserved-word comparison. An identifier itself can be long. */
static bool ta_valid_name(ta_bytes raw, bool binding)
{
    static const char *const reserved[] = {
        "break", "case", "catch", "class", "const", "continue", "debugger", "default",
        "delete", "do", "else", "enum", "export", "extends", "false", "finally", "for",
        "function", "if", "import", "in", "instanceof", "new", "null", "return", "super",
        "switch", "this", "throw", "true", "try", "typeof", "var", "void", "while", "with",
    };
    uint8_t spelling[10];
    size_t count = 0, pos = raw.length && raw.data[0] == '#' ? 1u : 0u;
    while (pos < raw.length) {
        uint32_t point;
        if (!ta_identifier_point(raw, &pos, &point)) return false;
        if (!ta_unicode_identifier(point, count == 0)) return false;
        if (count < sizeof spelling) spelling[count] = point < 0x80 ? (uint8_t)point : 0;
        ++count;
    }
    if (binding && count <= sizeof spelling) {
        for (size_t i = 0; i < sizeof reserved / sizeof reserved[0]; ++i)
            if (ta_equal((ta_bytes){spelling, count}, ta_text(reserved[i]))) return false;
        if (ta_strict_reserved_name((ta_bytes){spelling, count})) return false;
    }
    return count != 0;
}

/* A name the grammar admitted unchecked: one with an escape or a non-ASCII character. */
static bool ta_unchecked_name(ta_bytes raw)
{
    for (size_t i = 0; i < raw.length; ++i)
        if (raw.data[i] == '\\' || raw.data[i] >= 0x80) return true;
    return false;
}

static uint32_t ta_invalid_name(const ta_syntax *syntax, ta_bytes source, bool expression)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cur = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        if (!tinyparse_tree_cursor_goto_first_child(cur)) {
            ta_grammar_symbol symbol = ta_symbol(syntax, cur);
            if (ta_name_terminal(symbol)) {
                uint32_t start = tinyparse_tree_cursor_start_byte(cur) - (expression ? 1u : 0u);
                uint32_t end = tinyparse_tree_cursor_end_byte(cur) - (expression ? 1u : 0u);
                if (start > end || end > source.length) return 0;
                ta_bytes raw = {source.data + start, end - start};
                if (ta_unchecked_name(raw) ? !ta_valid_name(raw, symbol == TA_GRAMMAR_identifier) :
                    symbol == TA_GRAMMAR_identifier && ta_strict_reserved_name(raw))
                    return start;
            }
            while (!tinyparse_tree_cursor_goto_next_sibling(cur))
                if (!tinyparse_tree_cursor_goto_parent(cur)) return UINT32_MAX;
        }
    }
}


/* A block a growing scanner took from its arena, ahead of the block's bytes. */
typedef struct ta_parse_block {
    struct ta_parse_block *next;
    size_t size;
} ta_parse_block;

/* A growing scanner's blocks are taken in steps of this many bytes, or the size the engine asks for
 * when that is more: few blocks, and little of one left unused when the engine moves to the next. */
enum { TA_PARSE_BLOCK_STEP = 256u << 10, TA_PARSE_FIRST_BLOCK = 16u << 10 };

/* The engine that parses. The grammars are the generated parsers' static tables, read in place:
 * javascript_load and typescript_load hand them out and take nothing from the grant. */
struct ta_tinyscript_compiler {
    tinyparse_engine *engine;
    tinyparse_configuration configuration; /* Its grant, which ta_scanner_reset opens the engine over again. */
    /* A growing scanner (ta_scanner_open with no grant size): the arena its blocks come from while it
     * grows, and the blocks taken: those the engine holds since its last reset first, then the
     * link after them, where the rest, which a reset engine may take back, start. */
    ta_arena *growing;
    ta_parse_block *blocks, **replay;
    /* The last syntax error's message when it names what the parser expected ("expected `)` here"),
     * valid until the next parse; one that does not fit keeps the generic message, never cut. */
    char message[256];
};


static bool ta_typescript_source(const ta_tinyscript_source *source)
{
    size_t n = source->name.length;
    return n >= 3 && ta_equal((ta_bytes){source->name.data + n - 3, 3}, ta_text(".ts"));
}

/* Both syntax-only checks and lowering use the same generated C parser.
 * An expression gets a synthetic pair of parentheses. Check the actual
 * span of that node to rule out a closing delimiter supplied by the input. */
static bool ta_wrapped_expression(const ta_syntax *syntax, uint32_t length)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    do {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_parenthesized_expression)
            return tinyparse_tree_cursor_start_byte(cursor) == 0 && tinyparse_tree_cursor_end_byte(cursor) == length;
    } while (tinyparse_tree_cursor_goto_first_child(cursor));
    return false;
}

/* What to parse: a source, whether it is one expression (parsed in parentheses), and whether it is
 * module code, whose top level is [+Await] (16.2.1.1): the grammar's await flag, set before the parse. */
typedef struct { const ta_tinyscript_source *source; bool expression; bool module; } ta_parse_request;

/* Starts a parse of module code with the grammar's await flag set, where await is an operator. */
static tinyparse_result ta_parse_goal(tinyparse_parser *parser, bool module)
{
    static const char await_flag[] = "await";
    if (!module) return TINYPARSE_OK;
    return tinyparse_parser_set_flag(parser, (tinyparse_string){(const uint8_t *)await_flag, sizeof await_flag - 1}, 1);
}
/* Where a parse goes: the parser that holds the tree, and the diagnostic of a source that does not parse. */
typedef struct { tinyparse_parser **parser; ta_tinyscript_diagnostic *diagnostic; } ta_parse_output;

/* Whether byte is part of a name or a literal that ends an expression. */
static bool ta_word_byte(uint8_t byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        byte == '_' || byte == '$' || byte >= 0x80;
}

/* The reason of a syntax error at offset, the farthest place the parse failed: a line break after
 * throw (14.14), two statements on one line with no semicolon between them (12.10), or neither. */
static const char *ta_syntax_reason(ta_bytes text, uint32_t offset)
{
    static const char throw_word[] = "throw";
    uint32_t at = offset;
    if (at + 5 <= text.length && (at == 0 || !ta_word_byte(text.data[at - 1])) &&
        ta_equal((ta_bytes){text.data + at, 5}, (ta_bytes){(const uint8_t *)throw_word, 5})) {
        uint32_t after = at + 5;
        while (after < text.length && (text.data[after] == ' ' || text.data[after] == '\t')) ++after;
        if (after < text.length && (text.data[after] == '\n' || text.data[after] == '\r')) return "line break after throw";
    }
    if (at >= text.length) return "unsupported token or invalid source";
    uint8_t next = text.data[at];
    uint32_t before = at;
    while (before > 0 && (text.data[before - 1] == ' ' || text.data[before - 1] == '\t')) --before;
    if (before == at || before == 0) return "unsupported token or invalid source";
    uint8_t last = text.data[before - 1];
    bool ends = ta_word_byte(last) || last == ')' || last == ']' || last == '"' || last == '\'' || last == '`';
    bool starts = ta_word_byte(next) || next == '"' || next == '\'' || next == '`';
    /* Inside parentheses or brackets opened on this line (f(a b), [a b]) a semicolon is not what is missing. */
    int32_t open = 0;
    for (uint32_t i = before; i > 0 && text.data[i - 1] != '\n' && text.data[i - 1] != '\r'; --i) {
        uint8_t byte = text.data[i - 1];
        if (byte == ')' || byte == ']') --open;
        else if ((byte == '(' || byte == '[') && ++open > 0) return "unsupported token or invalid source";
    }
    return ends && starts ? "missing semicolon" : "unsupported token or invalid source";
}

/* The start of the word `await` nearest before offset, the farthest failure, on its line, when an
 * operand follows it (a name, a literal, `(` or `[`); else UINT32_MAX. Outside async code the
 * grammar reads await as a name ([~Await]), so `await 1` fails at or after the operand: an await
 * expression where none may be. */
static uint32_t ta_await_before(ta_bytes text, uint32_t offset)
{
    static const char await_word[] = "await";
    for (uint32_t end = offset; end >= 5 && text.data[end - 1] != '\n' && text.data[end - 1] != '\r'; --end) {
        uint32_t start = end - 5;
        if ((start > 0 && ta_word_byte(text.data[start - 1])) || (end < text.length && ta_word_byte(text.data[end])) ||
            !ta_equal((ta_bytes){text.data + start, 5}, (ta_bytes){(const uint8_t *)await_word, 5})) continue;
        uint32_t operand = end;
        while (operand < text.length && (text.data[operand] == ' ' || text.data[operand] == '\t')) ++operand;
        if (operand == end || operand >= text.length) return UINT32_MAX;
        uint8_t next = text.data[operand];
        return ta_word_byte(next) || next == '"' || next == '\'' || next == '`' || next == '(' || next == '[' ? start : UINT32_MAX;
    }
    return UINT32_MAX;
}

/* The scanner's message from tinyparse's help, "expected `)`, kw_new or identifier", with each
 * keyword token written as its text ("expected `)`, `new` or identifier here"); false when it does
 * not fit. */
static bool ta_expected_message(ta_tinyscript_compiler *scanner, ta_bytes help)
{
    static const char where[] = " here";
    size_t length = 0, capacity = sizeof scanner->message - sizeof where;
    for (size_t i = 0; i < help.length; ++i) {
        bool word_start = i == 0 || !ta_word_byte(help.data[i - 1]);
        if (word_start && i + 3 < help.length && help.data[i] == 'k' && help.data[i + 1] == 'w' && help.data[i + 2] == '_') {
            size_t end = i + 3;
            while (end < help.length && ta_word_byte(help.data[end])) ++end;
            if (length + (end - i - 3) + 2 > capacity) return false;
            scanner->message[length++] = '`';
            ta_copy(scanner->message + length, help.data + i + 3, end - i - 3);
            length += end - i - 3;
            scanner->message[length++] = '`';
            i = end - 1;
            continue;
        }
        if (length + 1 > capacity) return false;
        scanner->message[length++] = (char)help.data[i];
    }
    ta_copy(scanner->message + length, where, sizeof where);
    return true;
}

/* Whether a JavaScript source that does not parse would parse as TypeScript: its syntax error is
 * then the dialect's (a type annotation in a .js file), said as such. Only on the error path. */
static bool ta_parses_as_typescript(ta_tinyscript_compiler *scanner, ta_parse_request request)
{
    ta_bytes text = request.source->text;
    tinyparse_grammar *grammar = NULL;
    tinyparse_parser *parser = NULL;
    ta_lexical_view view = {.invalid = SIZE_MAX};
    tinyparse_result status = typescript_load(scanner->engine, &grammar);
    if (status == TINYPARSE_OK) status = tinyparse_parser_new(scanner->engine, grammar, (tinyparse_string){0}, &parser);
    if (status == TINYPARSE_OK) status = ta_parse_goal(parser, request.module);
    if (text.length && status == TINYPARSE_OK) status = ta_push_source(parser, text, &view);
    if (status == TINYPARSE_OK && view.invalid == SIZE_MAX) status = typescript_run(parser);
    bool parsed = status == TINYPARSE_OK && view.invalid == SIZE_MAX && !tinyparse_parser_diagnostic_count(parser);
    if (parser) tinyparse_parser_free(parser);
    return parsed;
}

static ta_tinyscript_status ta_parse_source(ta_tinyscript_compiler *scanner, ta_parse_request request, ta_parse_output output)
{
    const ta_tinyscript_source *source = request.source;
    bool expression = request.expression;
    tinyparse_parser **out = output.parser;
    ta_tinyscript_diagnostic *diagnostic = output.diagnostic;
    bool typescript = ta_typescript_source(source);
    tinyparse_grammar *grammar = NULL;
    const ta_grammar_table *tables = typescript ? &ta_typescript_grammar : &ta_javascript_grammar;
    tinyparse_parser *parser = NULL;
    tinyparse_result status = typescript ? typescript_load(scanner->engine, &grammar) : javascript_load(scanner->engine, &grammar);
    ta_lexical_view view = {.invalid = SIZE_MAX};
    if (status == TINYPARSE_OK) status = tinyparse_parser_new(scanner->engine, grammar, (tinyparse_string){0}, &parser);
    if (status == TINYPARSE_OK) status = ta_parse_goal(parser, request.module);
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"(", 1});
    if (source->text.length && status == TINYPARSE_OK) status = ta_push_source(parser, source->text, &view);
    if (view.invalid != SIZE_MAX) {
        *diagnostic = (ta_tinyscript_diagnostic){"invalid UTF-8 in source", 0, (uint32_t)view.invalid, {0}};
        tinyparse_parser_free(parser);
        return TA_TINYSCRIPT_INVALID;
    }
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"\n)", 2});
    if (status == TINYPARSE_OK)
        status = typescript ? typescript_run(parser) : javascript_run(parser);
    if (status == TINYPARSE_OK && !tinyparse_parser_diagnostic_count(parser) &&
        (!expression || ta_wrapped_expression(&(ta_syntax){tinyparse_parser_tree(parser), tables}, (uint32_t)source->text.length + 3))) {
        if (view.names) {
            uint32_t invalid = ta_invalid_name(&(ta_syntax){tinyparse_parser_tree(parser), tables}, source->text, expression);
            if (invalid != UINT32_MAX) {
                *diagnostic = (ta_tinyscript_diagnostic){"invalid identifier", 0, invalid, {0}};
                tinyparse_parser_free(parser);
                return TA_TINYSCRIPT_INVALID;
            }
        }
        *out = parser;
        return TA_TINYSCRIPT_OK;
    }
    const tinyparse_diagnostic *d = parser ? tinyparse_parser_diagnostic(parser, 0) : NULL;
    uint32_t offset = d && d->label_count ? d->labels[0].start_byte : 0;
    if (expression && offset) --offset;
    if (offset > source->text.length) offset = (uint32_t)source->text.length;
    bool limit = status == TINYPARSE_OUT_OF_MEMORY;
    bool syntax = status == TINYPARSE_OK || status == TINYPARSE_SYNTAX_ERROR;
    const char *reason = syntax ? ta_syntax_reason(source->text, offset) : "generated parser failed";
    uint32_t await_start = syntax ? ta_await_before(source->text, offset) : UINT32_MAX;
    if (await_start != UINT32_MAX) {
        reason = "await outside an async function";
        offset = await_start;
    }
    /* What the parser expected at the farthest failure, from tinyparse's help, where the text names
     * no reason of its own. */
    static const char generic[] = "unsupported token or invalid source";
    if (syntax && d != NULL && d->help.length > 0 && ta_equal(ta_text(reason), ta_text(generic)) &&
        ta_expected_message(scanner, (ta_bytes){d->help.pointer, d->help.length})) reason = scanner->message;
    if (syntax && !typescript && !expression && await_start == UINT32_MAX && ta_parses_as_typescript(scanner, request))
        reason = "TypeScript syntax in a JavaScript source (a .ts file reads it)";
    *diagnostic = (ta_tinyscript_diagnostic){limit ? "parser workspace exhausted" : reason, 0, offset, {0}};
    if (parser) tinyparse_parser_free(parser);
    return limit ? TA_TINYSCRIPT_LIMIT : syntax ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_UNSUPPORTED;
}

tinyparse_parser *ta_tree_parse(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                ta_tree_parsed *parsed)
{
    tinyparse_parser *parser = NULL;
    parsed->status = ta_parse_source(scanner, (ta_parse_request){.source = source, .module = parsed->module},
                                     (ta_parse_output){&parser, &parsed->diagnostic});
    if (parsed->status != TA_TINYSCRIPT_OK) return NULL;
    parsed->grammar = ta_typescript_source(source) ? &ta_typescript_grammar : &ta_javascript_grammar;
    return parser;
}

/* The start of a return statement outside every function (a Script's or a Module's top level, or a
 * class static block: ECMA-262 15.7.1 and 16.1.1, an early error), or UINT32_MAX for none. */
static uint32_t ta_misplaced_return(const ta_syntax *syntax)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        /* A function's body may return; its parameters hold no statement. */
        bool function = symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_method_definition;
        if (symbol == TA_GRAMMAR_return_statement) return tinyparse_tree_cursor_start_byte(cursor);
        if (function || !tinyparse_tree_cursor_goto_first_child(cursor)) {
            while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
                if (!tinyparse_tree_cursor_goto_parent(cursor)) return UINT32_MAX;
        }
    }
}

ta_tinyscript_status ta_tinyscript_check_syntax(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_syntax_request *request,
                                                ta_tinyscript_diagnostic *diagnostic)
{
    if (!compiler || !request || !diagnostic) return TA_TINYSCRIPT_INVALID;
    const ta_tinyscript_source *source = request->source;
    ta_tinyscript_syntax_goal goal = request->goal;
    if (!source || (source->name.length && !source->name.data) ||
        (source->text.length && !source->text.data) ||
        (goal != TA_TINYSCRIPT_PROGRAM_SYNTAX && goal != TA_TINYSCRIPT_EXPRESSION_SYNTAX)) return TA_TINYSCRIPT_INVALID;
    *diagnostic = (ta_tinyscript_diagnostic){0};
    bool expression = goal == TA_TINYSCRIPT_EXPRESSION_SYNTAX;
    if (source->text.length > UINT32_MAX - (expression ? 3u : 0u)) return TA_TINYSCRIPT_LIMIT;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_status status = ta_parse_source(compiler, (ta_parse_request){.source = source, .expression = expression}, (ta_parse_output){&parser, diagnostic});
    if (status == TA_TINYSCRIPT_OK && !expression) {
        const ta_grammar_table *tables = ta_typescript_source(source) ? &ta_typescript_grammar : &ta_javascript_grammar;
        uint32_t misplaced = ta_misplaced_return(&(ta_syntax){tinyparse_parser_tree(parser), tables});
        if (misplaced != UINT32_MAX) {
            *diagnostic = (ta_tinyscript_diagnostic){"return outside a function", 0, misplaced, {0}};
            status = TA_TINYSCRIPT_INVALID;
        }
    }
    if (parser) tinyparse_parser_free(parser);
    return status;
}

/* A field of a node and the bytes its child must span. */
typedef struct { ta_grammar_field field; uint32_t start, end; } ta_field_span;

/* Whether the node has a child under the field spanning exactly the bytes given. */
static bool ta_field_spans(ta_syntax_node node, const ta_field_span *span)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    return ta_goto_field(node.syntax, cursor, span->field) &&
        tinyparse_tree_cursor_start_byte(cursor) == span->start && tinyparse_tree_cursor_end_byte(cursor) == span->end;
}

/* Whether a function compiled at run time has its parameters and its body each where the wrapper put
 * them (ta_wrapped_function): the first function expression, in document order, is the wrapper's,
 * and neither part reached past its own delimiters, as parsing each alone would show
 * (CreateDynamicFunction, 20.2.1.1.1: new Function("", "}; {") is a SyntaxError). */
static bool ta_wrapped_parts(const ta_syntax *syntax, const ta_wrapped_function *wrapped)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_function_expression) break;
        if (tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    }
    return tinyparse_tree_cursor_start_byte(cursor) == wrapped->function_start &&
        ta_field_spans((ta_syntax_node){syntax, storage},
                       &(ta_field_span){TA_GRAMMAR_FIELD_parameters, wrapped->parameters_open, wrapped->parameters_close + 1}) &&
        ta_field_spans((ta_syntax_node){syntax, storage},
                       &(ta_field_span){TA_GRAMMAR_FIELD_body, wrapped->body_open, wrapped->body_close + 1});
}

bool ta_scan(ta_tinyscript_compiler *scanner, ta_scan_request request)
{
    ta_compilation *compilation = request.compilation;
    uint32_t index = request.source;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_diagnostic diagnostic;
    ta_tinyscript_status status = ta_parse_source(scanner, (ta_parse_request){.source = &compilation->sources[index], .module = ta_source_module(compilation, index)}, (ta_parse_output){&parser, &diagnostic});
    /* The pool reuses its freed chunks without merging them, and kept trees hold some of it, so after
     * many sources a parse can run out of a grant it fits: every kept tree is freed (no lowering is
     * running during a scan), and with no parser alive the engine starts over. */
    if (status == TA_TINYSCRIPT_LIMIT && compilation->trees) ta_tree_release(compilation->trees);
    if (status == TA_TINYSCRIPT_LIMIT && ta_scanner_reset(scanner))
        status = ta_parse_source(scanner, (ta_parse_request){.source = &compilation->sources[index], .module = ta_source_module(compilation, index)}, (ta_parse_output){&parser, &diagnostic});
    if (status == TA_TINYSCRIPT_OK && index == 0 && compilation->wrapped.body_close &&
        !ta_wrapped_parts(&(ta_syntax){tinyparse_parser_tree(parser), ta_typescript_source(&compilation->sources[index]) ?
                                       &ta_typescript_grammar : &ta_javascript_grammar}, &compilation->wrapped)) {
        tinyparse_parser_free(parser);
        status = TA_TINYSCRIPT_INVALID;
        diagnostic = (ta_tinyscript_diagnostic){"the parameters or the body of a function compiled at run time are not valid alone",
            0, compilation->wrapped.parameters_open, {0}};
    }
    if (status != TA_TINYSCRIPT_OK) {
        diagnostic.source = index;
        ta_fail(compilation, status, diagnostic);
        return false;
    }
    /* The resolve pass's tables, made while the tree is alive (lower-tree.c), then the reader's facts. */
    ta_syntax syntax = {tinyparse_parser_tree(parser),
        ta_typescript_source(&compilation->sources[index]) ? &ta_typescript_grammar : &ta_javascript_grammar};
    bool good = ta_tree_scan(&(ta_resolve_request){compilation, &syntax, index}, request.output);
    if (good && request.read)
        good = request.read(&(ta_source_tree){&syntax, compilation->sources[index].text, index, request.output}, request.context);
    /* Lowering parses the source's functions from this tree (ta_tree_hold): kept, not parsed again. */
    if (good && compilation->trees)
        ta_tree_retain(compilation->trees, (ta_tree_source){parser, syntax, index, compilation->sources[index].text});
    else tinyparse_parser_free(parser);
    return good;
}

static size_t ta_parse_block_header(void)
{
    return (sizeof(ta_parse_block) + 15u) & ~(size_t)15u;
}

/* Gives the engine block: it joins the blocks the engine holds, before the rest. */
static void *ta_scanner_give(ta_tinyscript_compiler *scanner, ta_parse_block *block, size_t *got)
{
    block->next = *scanner->replay;
    *scanner->replay = block;
    scanner->replay = &block->next;
    *got = block->size;
    return (uint8_t *)block + ta_parse_block_header();
}

/* The engine's grow callback. A reset engine first takes back the smallest of the blocks the
 * scanner already took that holds what it asks for, the others kept for its later requests, which
 * need not come in the order or sizes they came before; past them, a growing scanner takes a new
 * block from the arena's end, and a stopped one refuses. */
static void *ta_scanner_grow(void *user, size_t need, size_t *got)
{
    ta_tinyscript_compiler *scanner = user;
    ta_parse_block **fits = NULL;
    for (ta_parse_block **link = scanner->replay; *link != NULL; link = &(*link)->next)
        if ((*link)->size >= need && (fits == NULL || (*link)->size < (*fits)->size)) fits = link;
    if (fits != NULL) {
        ta_parse_block *block = *fits;
        *fits = block->next;
        return ta_scanner_give(scanner, block, got);
    }
    ta_arena *arena = scanner->growing;
    size_t header = ta_parse_block_header();
    if (arena == NULL || need > SIZE_MAX - header - 16u) return NULL;
    size_t room = ta_arena_room(arena), size = need > TA_PARSE_BLOCK_STEP ? need : TA_PARSE_BLOCK_STEP;
    if (header + size + 16u > room && header + need + 16u <= room) size = room - header - 16u;
    ta_parse_block *block = ta_allocate(arena, header + size, 16);
    if (block == NULL) return NULL;
    *block = (ta_parse_block){NULL, size};
    return ta_scanner_give(scanner, block, got);
}

ta_tinyscript_compiler *ta_scanner_open(ta_arena *arena, size_t grant_size)
{
    ta_tinyscript_compiler *scanner = ta_allocate(arena, sizeof *scanner, _Alignof(ta_tinyscript_compiler));
    if (scanner == NULL) return NULL;
    bool growing = grant_size == 0;
    if (growing) grant_size = TA_PARSE_FIRST_BLOCK;
    size_t available = arena->capacity - arena->used;
    if (grant_size > available) grant_size = available >= 16 ? available - 16 : 0;
    void *grant = ta_allocate(arena, grant_size, 16);
    if (grant == NULL) return NULL;
    *scanner = (ta_tinyscript_compiler){.growing = growing ? arena : NULL};
    scanner->replay = &scanner->blocks;
    scanner->configuration = (tinyparse_configuration){
        .memory = {.base = grant, .size = grant_size, .grow = growing ? ta_scanner_grow : NULL, .user = scanner},
    };
    scanner->engine = tinyparse_open(scanner->configuration);
    if (scanner->engine == NULL) return NULL;
    return scanner;
}

void ta_scanner_stop_growing(ta_tinyscript_compiler *scanner)
{
    scanner->growing = NULL;
}

bool ta_scanner_reset(ta_tinyscript_compiler *scanner)
{
    scanner->replay = &scanner->blocks;
    tinyparse_engine *engine = tinyparse_open(scanner->configuration);
    if (engine == NULL) return false;
    tinyparse_close(scanner->engine);
    scanner->engine = engine;
    return true;
}

ta_tinyscript_status ta_tinyscript_compiler_init(ta_tinyscript_buffer workspace,
                                                ta_tinyscript_compiler **compiler)
{
    if (workspace.data == NULL || compiler == NULL) return TA_TINYSCRIPT_INVALID;
    ta_arena arena = {workspace.data, workspace.capacity, 0, NULL};
    *compiler = ta_scanner_open(&arena, workspace.capacity);
    return *compiler == NULL ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_parse_tree(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                   ta_parsed_tree *tree)
{
    tree->grammar = ta_typescript_source(source) ? &ta_typescript_grammar : &ta_javascript_grammar;
    tree->parser = NULL;
    return ta_parse_source(scanner, (ta_parse_request){.source = source, .module = tree->module},
                           (ta_parse_output){&tree->parser, &tree->diagnostic});
}
