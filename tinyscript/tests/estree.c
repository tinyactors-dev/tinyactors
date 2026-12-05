/* The ESTree projection over files (src/estree.c): reads lines "script PATH" or "module PATH" on
 * standard input and writes, for each, a line "PATH<TAB>json<TAB>JSON" with the source's ESTree,
 * or "PATH<TAB>error<TAB>REASON" when it does not parse or the mapping has no form for a node. A line
 * "tree PATH" prints the source's tree instead, a node a line, to see what a mapping reads.
 * tools/estree-check.mjs compares the JSON with acorn's for test262 (mise run estree). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "estree.h"

enum { TA_TEST_COMPILER = 64 << 20, TA_TEST_WORKSPACE = 64 << 20, TA_TEST_OUTPUT = 64 << 20, TA_TEST_LINE = 4096 };

typedef struct {
    uint8_t *data;
    size_t length;
} ta_test_file;

static bool ta_test_read(const char *path, ta_test_file *file)
{
    FILE *stream = fopen(path, "rb");
    if (stream == NULL) return false;
    fseek(stream, 0, SEEK_END);
    long size = ftell(stream);
    fseek(stream, 0, SEEK_SET);
    file->data = malloc(size > 0 ? (size_t)size : 1);
    file->length = size > 0 ? fread(file->data, 1, (size_t)size, stream) : 0;
    fclose(stream);
    return true;
}

/* The tree, depth first: each node's field, kind and text when it is a leaf, indented by depth. */
static void ta_test_tree(const ta_tinyscript_source *source, const ta_parsed_tree *parsed)
{
    const tinyparse_tree *tree = tinyparse_parser_tree(parsed->parser);
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)(void *)&storage;
    tinyparse_tree_cursor_init(&storage, tree);
    for (;;) {
        tinyparse_string kind = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_kind(cursor));
        tinyparse_string field = tinyparse_tree_symbol_name(tree, tinyparse_tree_cursor_field(cursor));
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor), end = tinyparse_tree_cursor_end_byte(cursor);
        printf("%*s%.*s%s%.*s", (int)tinyparse_tree_cursor_depth(cursor) * 2, "", (int)field.length,
               (const char *)field.pointer, field.length ? ": " : "", (int)kind.length, (const char *)kind.pointer);
        if (tinyparse_tree_cursor_child_count(cursor) == 0)
            printf(" '%.*s'", (int)(end - start), (const char *)source->text.data + start);
        printf("\n");
        if (tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return;
    }
}

int main(void)
{
    static const char *const statuses[] = {"ok", "invalid", "unsupported", "limit"};
    uint8_t *compiler_memory = malloc(TA_TEST_COMPILER), *workspace = malloc(TA_TEST_WORKSPACE);
    uint8_t *output_memory = malloc(TA_TEST_OUTPUT);
    char line[TA_TEST_LINE];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        bool module = strncmp(line, "module ", 7) == 0;
        const char *path = strchr(line, ' ');
        if (path == NULL) continue;
        ++path;
        ta_test_file file;
        if (!ta_test_read(path, &file)) {
            printf("%s\terror\tcannot read\n", path);
            continue;
        }
        /* A compiler per file: tinyparse's engine keeps what it loads. */
        ta_tinyscript_compiler *compiler = NULL;
        ta_tinyscript_compiler_init((ta_tinyscript_buffer){compiler_memory, TA_TEST_COMPILER, 0}, &compiler);
        ta_tinyscript_source source = {{(const uint8_t *)path, strlen(path)}, {file.data, file.length}};
if (strncmp(line, "tree ", 5) == 0) {
    ta_parsed_tree parsed = {0};
    if (ta_parse_tree(compiler, &source, &parsed) == TA_TINYSCRIPT_OK) ta_test_tree(&source, &parsed);
    if (parsed.parser) tinyparse_parser_free(parsed.parser);
    free(file.data);
    continue;
}
        ta_buffer output = {output_memory, TA_TEST_OUTPUT, 0};
        ta_tinyscript_diagnostic diagnostic;
        ta_tinyscript_status status = ta_estree_write(compiler, &(ta_estree_request){
            .source = &source, .module = module, .workspace = {workspace, TA_TEST_WORKSPACE, 0}, .output = &output,
        }, &diagnostic);
        if (status == TA_TINYSCRIPT_OK) printf("%s\tjson\t%.*s\n", path, (int)output.length, (const char *)output.data);
        else printf("%s\terror\t%s at %u: %s\n", path, (unsigned)status < 4 ? statuses[status] : "status", diagnostic.offset,
                    diagnostic.message ? diagnostic.message : "");
        free(file.data);
    }
    return 0;
}
