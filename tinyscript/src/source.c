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

static bool ta_parent_is(tinyparse_tree_cursor *cursor, const tinyparse_tree *tree, const char *name)
{
    if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(cursor));
    return ta_equal((ta_bytes){kind.pointer, kind.length}, ta_text(name));
}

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
    uint8_t lexical = TA_LEXICAL_NONE;
    uint32_t declarator_end = 0, statement_end = 0, case_colon = 0;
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
        /* A computed method name executes in the enclosing scope. Start its
         * closure at the parameter list, after any effects or nested arrows
         * in the property key. A method has no lexical self-name. */
        if (ta_equal(name, ta_text("arguments"))) {
            /* The grammar projects each argument as one direct child, even
             * when nested calls contain commas or a template substitution. */
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            uint32_t count = 0;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(child));
                ta_bytes symbol_name = {kind.pointer, kind.length};
                if (ta_trivia(symbol_name) || ta_equal(symbol_name, ta_text("(")) ||
                    ta_equal(symbol_name, ta_text(",")) || ta_equal(symbol_name, ta_text(")"))) continue;
                ++count;
            } while (tinyparse_tree_cursor_goto_next_sibling(child));
            if (count > compilation->supplied_arguments) compilation->supplied_arguments = count;
        }
        if (ta_equal(name, ta_text("formal_parameters"))) {
            tinyparse_tree_cursor_storage parent = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(owner));
                if (ta_equal((ta_bytes){kind.pointer, kind.length}, ta_text("method_definition"))) {
                    form = TA_FORM_METHOD;
                    function_end = tinyparse_tree_cursor_end_byte(owner);
                }
            }
        }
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
        if (ta_equal(name, ta_text("expression_statement")) || ta_equal(name, ta_text("throw_statement")) ||
            ta_equal(name, ta_text("lexical_declaration_noterm")))
            statement_end = tinyparse_tree_cursor_end_byte(cursor);
        if (ta_equal(name, ta_text("switch_case")) || ta_equal(name, ta_text("switch_default"))) {
            statement_end = tinyparse_tree_cursor_end_byte(cursor);
            tinyparse_tree_cursor_storage direct = storage;
            tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&direct;
            if (tinyparse_tree_cursor_goto_first_child(child)) do {
                uint32_t begin = tinyparse_tree_cursor_start_byte(child), end = tinyparse_tree_cursor_end_byte(child);
                if (end == begin + 1 && text.data[begin] == ':') { case_colon = begin; break; }
            } while (tinyparse_tree_cursor_goto_next_sibling(child));
        }
        bool declarator = ta_equal(name, ta_text("variable_declarator"));
        if (declarator) declarator_end = tinyparse_tree_cursor_end_byte(cursor);
        if (declarator || (ta_equal(name, ta_text("binding_target")) && output->count &&
                           ta_equal(output->tokens[output->count - 1].text, ta_text("var")))) {
            tinyparse_tree_cursor_storage parent = storage;
            tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
            if (tinyparse_tree_cursor_goto_parent(owner)) {
                tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(owner));
                ta_bytes parent_name = {kind.pointer, kind.length};
                if (declarator && (ta_equal(parent_name, ta_text("lexical_declaration")) ||
                                   ta_equal(parent_name, ta_text("lexical_declaration_noterm")))) {
                    /* All declarators inherit the same let/const keyword,
                     * including those following a nested initializer. */
                    uint32_t start = tinyparse_tree_cursor_start_byte(owner);
                    lexical = text.data[start] == 'l' ? TA_LEXICAL_LET : TA_LEXICAL_CONST;
                }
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
                .statement_end = statement_end, .case_colon = case_colon, .declarator_end = declarator_end, .function_end = function_end, .form = form, .lexical = lexical, .function_var = function_var, .try_clauses = try_clauses};
            if (bytes.length == 1 && bytes.data[0] == ',') {
                tinyparse_tree_cursor_storage parent = storage;
                tinyparse_tree_cursor *owner = (tinyparse_tree_cursor *)&parent;
                token->for_separator = ta_parent_is(owner, tree, "expression_sequence") &&
                                       ta_parent_is(owner, tree, "for_classic");
            }
            statement_end = declarator_end = case_colon = 0;
            try_clauses = 0;
            function_var = false;
            lexical = TA_LEXICAL_NONE;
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

/* Both syntax-only checks and lowering use the same generated C parser.
 * An expression gets a synthetic pair of parentheses. Check the actual
 * span of that node to rule out a closing delimiter supplied by the input. */
static bool ta_wrapped_expression(const tinyparse_tree *tree, uint32_t length)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    do {
        tinyparse_string symbol = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(cursor));
        if (ta_equal((ta_bytes){symbol.pointer, symbol.length}, ta_text("parenthesized_expression")))
            return tinyparse_tree_cursor_start_byte(cursor) == 0 && tinyparse_tree_cursor_end_byte(cursor) == length;
    } while (tinyparse_tree_cursor_goto_first_child(cursor));
    return false;
}

static ta_tinyscript_status ta_parse_source(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                             bool expression, tinyparse_parser **out, ta_tinyscript_diagnostic *diagnostic)
{
    bool typescript = source->name.length >= 3 &&
        ta_equal((ta_bytes){source->name.data + source->name.length - 3, 3}, ta_text(".ts"));
    tinyparse_grammar **grammar = typescript ? &scanner->typescript : &scanner->javascript;
    tinyparse_parser *parser = NULL;
    tinyparse_result status = TINYPARSE_OK;
    if (*grammar == NULL) status = typescript ? typescript_load(scanner->engine, grammar) : javascript_load(scanner->engine, grammar);
    if (status == TINYPARSE_OK) status = tinyparse_parser_new(scanner->engine, *grammar, (tinyparse_string){0}, &parser);
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"(", 1});
    if (source->text.length && status == TINYPARSE_OK)
        status = tinyparse_push(parser, (tinyparse_string){source->text.data, (uint32_t)source->text.length});
    if (expression && status == TINYPARSE_OK) status = tinyparse_push(parser, (tinyparse_string){(const uint8_t *)"\n)", 2});
    if (status == TINYPARSE_OK) status = typescript ? typescript_run(parser) : javascript_run(parser);
    if (status == TINYPARSE_OK && !tinyparse_parser_diagnostic_count(parser) &&
        (!expression || ta_wrapped_expression(tinyparse_parser_tree(parser), (uint32_t)source->text.length + 3))) {
        *out = parser;
        return TA_TINYSCRIPT_OK;
    }
    const tinyparse_diagnostic *d = parser ? tinyparse_parser_diagnostic(parser, 0) : NULL;
    uint32_t offset = d && d->label_count ? d->labels[0].start_byte : 0;
    if (expression && offset) --offset;
    if (offset > source->text.length) offset = (uint32_t)source->text.length;
    tinyparse_string fault = tinyparse_fault(scanner->engine);
    bool limit = status == TINYPARSE_OUT_OF_MEMORY || (status == TINYPARSE_INVALID &&
        ta_equal((ta_bytes){fault.pointer, fault.length}, ta_text("out of memory")));
    bool syntax = status == TINYPARSE_OK || status == TINYPARSE_SYNTAX_ERROR;
    *diagnostic = (ta_tinyscript_diagnostic){limit ? "parser workspace exhausted" :
        syntax ? "unsupported token or invalid source" : "generated parser failed", 0, offset};
    if (parser) tinyparse_parser_free(parser);
    return limit ? TA_TINYSCRIPT_LIMIT : syntax ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_UNSUPPORTED;
}

ta_tinyscript_status ta_tinyscript_check_syntax(ta_tinyscript_compiler *compiler, const ta_tinyscript_source *source,
                                                ta_tinyscript_syntax_goal goal, ta_tinyscript_diagnostic *diagnostic)
{
    if (!compiler || !source || !diagnostic || (source->name.length && !source->name.data) ||
        (source->text.length && !source->text.data) ||
        (goal != TA_TINYSCRIPT_PROGRAM_SYNTAX && goal != TA_TINYSCRIPT_EXPRESSION_SYNTAX)) return TA_TINYSCRIPT_INVALID;
    *diagnostic = (ta_tinyscript_diagnostic){0};
    bool expression = goal == TA_TINYSCRIPT_EXPRESSION_SYNTAX;
    if (source->text.length > UINT32_MAX - (expression ? 3u : 0u)) return TA_TINYSCRIPT_LIMIT;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_status status = ta_parse_source(compiler, source, expression, &parser, diagnostic);
    if (parser) tinyparse_parser_free(parser);
    return status;
}

bool ta_scan(ta_tinyscript_compiler *scanner, ta_scan_request request)
{
    ta_compilation *compilation = request.compilation;
    uint32_t index = request.source;
    tinyparse_parser *parser = NULL;
    ta_tinyscript_diagnostic diagnostic;
    ta_tinyscript_status status = ta_parse_source(scanner, &compilation->sources[index], false, &parser, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        diagnostic.source = index;
        ta_fail(compilation, status, diagnostic);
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
