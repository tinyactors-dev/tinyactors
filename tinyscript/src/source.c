#include "internal.h"
#include "tinyparse.h"
#include "grammar.inc"

static uint32_t ta_token_kind(tinyparse_string kind)
{
    ta_bytes name = {kind.pointer, kind.length};
    if (ta_equal(name, ta_text("word"))) return TA_WORD;
    if (ta_equal(name, ta_text("number"))) return TA_LITERAL_NUMBER;
    if (ta_equal(name, ta_text("string"))) return TA_LITERAL_STRING;
    if (ta_equal(name, ta_text("operator"))) return TA_PUNCTUATION;
    return UINT32_MAX;
}

typedef struct {
    ta_compilation *compilation;
    ta_tokens *output;
    uint32_t index;
    tinyparse_parser *parser;
} ta_scan_operation;

struct ta_tinyscript_compiler {
    tinyparse_engine *engine;
    tinyparse_grammar *grammar;
};

static bool ta_scan_one(ta_scan_operation operation)
{
    ta_compilation *compilation = operation.compilation;
    ta_tokens *output = operation.output;
    const tinyparse_tree *tree = tinyparse_parser_tree(operation.parser);
    tinyparse_tree_cursor *cursor = NULL;
    if (tinyparse_tree_cursor_new(tree, &cursor) != TINYPARSE_OK) return false;
    const ta_bytes text = compilation->request->sources[operation.index].text;
    output->tokens = ta_allocate(&compilation->arena, 0, _Alignof(ta_token));
    if (output->tokens == NULL) return false;
    uint32_t depth = 0;
    for (;;) {
        uint32_t kind = ta_token_kind(tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(cursor)));
        if (kind != UINT32_MAX) {
            uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
            uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
            ta_token *token = ta_allocate(&compilation->arena, sizeof *token, _Alignof(ta_token));
            if (token == NULL) return false;
            *token = (ta_token){{text.data + start, end - start}, start, kind};
            ++output->count;
        } else if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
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
    const ta_bytes text = compilation->request->sources[index].text;
    tinyparse_parser *parser = NULL;
    if ((text.length != 0 && text.data == NULL) || text.length > UINT32_MAX ||
        tinyparse_parser_new(scanner->engine, scanner->grammar, (tinyparse_string){0}, &parser) != TINYPARSE_OK) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"parser workspace exhausted", index, 0});
        return false;
    }
    if (tinyparse_push(parser, (tinyparse_string){text.data, (uint32_t)text.length}) != TINYPARSE_OK) {
        tinyparse_parser_free(parser);
        return false;
    }
    tinyparse_result status = tinyparse_finish(parser);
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
    if (scanner->engine == NULL ||
        tinyparse_load_binary_grammar(scanner->engine,
            (tinyparse_source){.bytes = {packed_grammar, sizeof packed_grammar}},
            &scanner->grammar) != TINYPARSE_OK)
        return NULL;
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
