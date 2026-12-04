#include "internal.h"
#include "tinyparse.h"
tinyparse_result javascript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result javascript_run(tinyparse_parser *parser);
tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result typescript_run(tinyparse_parser *parser);

static uint32_t ta_token_kind(ta_bytes name, ta_bytes text)
{
    if (ta_equal(name, ta_text("number"))) return TA_LITERAL_NUMBER;
    if (ta_equal(name, ta_text("string"))) return TA_LITERAL_STRING;
    if (ta_equal(name, ta_text("regex"))) return TA_LITERAL_REGEX;
    uint8_t head = text.data[0];
    if ((head >= 'a' && head <= 'z') || (head >= 'A' && head <= 'Z') ||
        head == '_' || head == '$' || head >= 0x80) return TA_WORD;
    return TA_PUNCTUATION;
}

static bool ta_trivia(ta_bytes name)
{
    return ta_equal(name, ta_text("Space")) || ta_equal(name, ta_text("line_comment")) ||
        ta_equal(name, ta_text("block_comment")) || ta_equal(name, ta_text("html_comment")) ||
        ta_equal(name, ta_text("hash_bang"));
}

typedef struct {
    ta_compilation *compilation;
    ta_tokens *output;
    uint32_t index;
    tinyparse_parser *parser;
} ta_scan_operation;

struct ta_tinyscript_compiler {
    tinyparse_engine *engine;
    tinyparse_grammar *javascript;
    tinyparse_grammar *typescript;
};

static bool ta_scan_one(ta_scan_operation operation)
{
    ta_compilation *compilation = operation.compilation;
    ta_tokens *output = operation.output;
    const tinyparse_tree *tree = tinyparse_parser_tree(operation.parser);
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    const ta_bytes text = compilation->sources[operation.index].text;
    output->tokens = ta_allocate(&compilation->arena, 0, _Alignof(ta_token));
    if (output->tokens == NULL) return false;
    /* The generated parser has already resolved nested holes, braces in
     * strings, and regexp lexical goals. Record its delimiter positions
     * so raw template text never becomes a binding or a block delimiter. */
    struct { uint32_t begin, end, hole_begin, hole_end; } templates[TA_MAX_LOCALS];
    unsigned template_depth = 0;
    bool function_var = false;
    uint8_t try_clauses = 0;
    uint32_t depth = 0, function_end = 0;
    uint8_t form = TA_FORM_NONE;
    for (;;) {
        tinyparse_string symbol = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(cursor));
        ta_bytes name = {symbol.pointer, symbol.length};
        bool trivia = ta_trivia(name);
        uint8_t node = TA_FORM_NONE;
        if (ta_equal(name, ta_text("arrow_function"))) node = TA_FORM_ARROW;
        else if (ta_equal(name, ta_text("function_expression"))) node = TA_FORM_FUNCTION;
        else if (ta_equal(name, ta_text("function_declaration"))) node = TA_FORM_DECLARATION;
        if (ta_equal(name, ta_text("template_string"))) {
            if (template_depth == TA_MAX_LOCALS) {
                ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
                    "template nesting exceeds workspace", operation.index, tinyparse_tree_cursor_start_byte(cursor)});
                return false;
            }
            templates[template_depth].begin = tinyparse_tree_cursor_start_byte(cursor);
            templates[template_depth].end = tinyparse_tree_cursor_end_byte(cursor);
            templates[template_depth++].hole_end = 0;
        } else if (template_depth && ta_equal(name, ta_text("template_substitution"))) {
            templates[template_depth - 1].hole_begin = tinyparse_tree_cursor_start_byte(cursor);
            templates[template_depth - 1].hole_end = tinyparse_tree_cursor_end_byte(cursor);
        }
        bool declarator = ta_equal(name, ta_text("variable_declarator"));
        if (declarator || (ta_equal(name, ta_text("binding_target")) && output->count &&
                           ta_equal(output->tokens[output->count - 1].text, ta_text("var")))) {
            tinyparse_tree_cursor_storage parent = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(owner));
                ta_bytes parent_name = {kind.pointer, kind.length};
                if (declarator ? (ta_equal(parent_name, ta_text("variable_declaration")) ||
                                  ta_equal(parent_name, ta_text("variable_declaration_noterm"))) :
                                 ta_equal(parent_name, ta_text("for_in_of"))) function_var = true;
            }
        }
        if (ta_equal(name, ta_text("try_statement"))) {
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(child));
                ta_bytes clause = {kind.pointer, kind.length};
                if (ta_equal(clause, ta_text("catch_clause"))) try_clauses |= TA_HAS_CATCH;
                if (ta_equal(clause, ta_text("finally_clause"))) try_clauses |= TA_HAS_FINALLY;
            } while (tinyparse_tree_cursor_goto_next_sibling(child));
        }
        if (node) {
            form = node;
            function_end = tinyparse_tree_cursor_end_byte(cursor);
        }
        if (!trivia && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
        uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
        if (!trivia && start < end) {
            ta_bytes bytes = {text.data + start, end - start};
            ta_token *token = ta_allocate(&compilation->arena, sizeof *token, _Alignof(ta_token));
            if (token == NULL) return false;
            *token = (ta_token){.text = bytes, .offset = start, .kind = ta_token_kind(name, bytes),
                .identifier = ta_equal(name, ta_text("identifier")),
                .function_end = function_end, .form = form, .function_var = function_var, .try_clauses = try_clauses};
            try_clauses = 0;
            function_var = false;
            if (template_depth) {
                unsigned i = template_depth - 1;
                if (start == templates[i].begin) token->kind = TA_TEMPLATE_BEGIN;
                else if (end == templates[i].end) {
                    token->kind = TA_TEMPLATE_END;
                    --template_depth;
                } else if (!templates[i].hole_end) token->kind = TA_TEMPLATE_CHUNK;
                else if (start == templates[i].hole_begin) token->kind = TA_SUBSTITUTION_BEGIN;
                else if (end == templates[i].hole_end) {
                    token->kind = TA_SUBSTITUTION_END;
                    templates[i].hole_end = 0;
                }
            }
            form = TA_FORM_NONE;
            function_end = 0;
            ++output->count;
        }
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            if (depth == 0) return true;
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

bool ta_scan(ta_tinyscript_compiler *scanner, ta_scan_request request)
{
    ta_compilation *compilation = request.compilation;
    uint32_t index = request.source;
    const ta_tinyscript_source source = compilation->sources[index];
    const ta_bytes text = source.text;
    bool use_typescript = source.name.length >= 3 &&
        ta_equal((ta_bytes){source.name.data + source.name.length - 3, 3}, ta_text(".ts"));
    tinyparse_grammar **grammar = use_typescript ? &scanner->typescript : &scanner->javascript;
    tinyparse_parser *parser = NULL;
    if ((*grammar == NULL && (use_typescript ? typescript_load(scanner->engine, grammar) :
            javascript_load(scanner->engine, grammar)) != TINYPARSE_OK) ||
        tinyparse_parser_new(scanner->engine, *grammar, (tinyparse_string){0}, &parser) != TINYPARSE_OK) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"parser workspace exhausted", index, 0});
        return false;
    }
    if (tinyparse_push(parser, (tinyparse_string){text.data, (uint32_t)text.length}) != TINYPARSE_OK) {
        tinyparse_parser_free(parser);
        return false;
    }
    tinyparse_result status = use_typescript ? typescript_run(parser) : javascript_run(parser);
    if (status != TINYPARSE_OK || tinyparse_parser_diagnostic_count(parser) != 0) {
        const tinyparse_diagnostic *diagnostic = tinyparse_parser_diagnostic(parser, 0);
        uint32_t offset = diagnostic && diagnostic->label_count ? diagnostic->labels[0].start_byte : 0;
        ta_fail(compilation, status == TINYPARSE_OUT_OF_MEMORY ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID,
                (ta_tinyscript_diagnostic){"unsupported token or invalid source", index, offset});
        tinyparse_parser_free(parser);
        return false;
    }
    bool good = ta_scan_one((ta_scan_operation){compilation, request.output, index, parser});
    tinyparse_parser_free(parser);
    return good;
}

ta_tinyscript_compiler *ta_scanner_open(ta_arena *arena, size_t grant_size)
{
    ta_tinyscript_compiler *scanner = ta_allocate(arena, sizeof *scanner, _Alignof(ta_tinyscript_compiler));
    if (scanner == NULL) return NULL;
    size_t available = arena->capacity - arena->used;
    if (grant_size > available) grant_size = available >= 16 ? available - 16 : 0;
    void *grant = ta_allocate(arena, grant_size, 16);
    if (grant == NULL) return NULL;
    *scanner = (ta_tinyscript_compiler){ .engine = tinyparse_open((tinyparse_configuration){
        .memory = { .base = grant, .size = grant_size },
    }) };
    if (scanner->engine == NULL) return NULL;
    return scanner;
}


ta_tinyscript_status ta_tinyscript_compiler_init(ta_tinyscript_buffer workspace,
                                                ta_tinyscript_compiler **compiler)
{
    if (workspace.data == NULL || compiler == NULL) return TA_TINYSCRIPT_INVALID;
    ta_arena arena = {workspace.data, workspace.capacity, 0};
    *compiler = ta_scanner_open(&arena, workspace.capacity);
    return *compiler == NULL ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}
