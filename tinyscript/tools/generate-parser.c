#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tinyparse.h"

/* The emitter packs the grammar, loads it back and freezes it to write it as
 * static tables: TypeScript's needs between 72 and 80 MiB. */
enum { GRANT_BYTES = 128 * 1024 * 1024 };

static tinyparse_string read_grammar(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return (tinyparse_string){0};
    uint8_t *bytes = NULL;
    long length = 0;
    if (fseek(file, 0, SEEK_END) == 0) {
        length = ftell(file);
        if (length > 0 && (unsigned long)length <= UINT32_MAX && fseek(file, 0, SEEK_SET) == 0) {
            bytes = malloc((size_t)length);
            if (bytes != NULL && fread(bytes, 1, (size_t)length, file) != (size_t)length) {
                free(bytes);
                bytes = NULL;
            }
        }
    }
    fclose(file);
    return (tinyparse_string){bytes, bytes == NULL ? 0 : (uint32_t)length};
}

typedef struct {
    tinyparse_string javascript;
    tinyparse_string typescript;
} grammar_sources;

static int name_is(tinyparse_string name, const char *target)
{
    size_t length = strlen(target);
    return name.length == length && memcmp(name.pointer, target, length) == 0;
}

static tinyparse_result resolve_grammar(void *context, tinyparse_string name, tinyparse_source *out)
{
    const grammar_sources *sources = context;
    if (name_is(name, "std.javascript")) out->bytes = sources->javascript;
    else if (name_is(name, "std.typescript")) out->bytes = sources->typescript;
    else return TINYPARSE_INVALID;
    return out->bytes.pointer == NULL ? TINYPARSE_INVALID : TINYPARSE_OK;
}

/* What the generator writes: the parser's C, the grammar's node types as
 * tinyparse emits them, its interned names, which number the symbols and
 * fields a tree reports (tools/grammar-symbols.xq makes the enums from the
 * last two), or the grammar's schemes as C arrays, which tinyscript-runtime.wasm
 * compiles for tinyparse's VM (tools/wasm-runtime/typescript-vm.c). */
typedef enum { OUTPUT_PARSER, OUTPUT_NODE_TYPES, OUTPUT_NAMES, OUTPUT_SCHEMES } output_kind;

typedef struct {
    tinyparse_engine *engine;
    tinyparse_grammar *grammar;
} compiled_grammar;

/* One line per symbol, in id order: its id and its bytes in hexadecimal, so a
 * name holding a line break or a byte that is not text stays one line. The
 * ids are the interner's, which the packed grammar the generated parser loads
 * keeps in order; a tree of an empty source reads them back through the
 * public API. */
static int write_names(compiled_grammar compiled)
{
    tinyparse_parser *parser = NULL;
    if (tinyparse_parser_new(compiled.engine, compiled.grammar, (tinyparse_string){0}, &parser) != TINYPARSE_OK) return 0;
    tinyparse_result parsed = tinyparse_finish(parser);
    const tinyparse_tree *tree = tinyparse_parser_tree(parser);
    if ((parsed != TINYPARSE_OK && parsed != TINYPARSE_SYNTAX_ERROR) || tree == NULL) return 0;
    for (uint32_t id = 0;; ++id) {
        tinyparse_string name = tinyparse_tree_symbol_name(tree, (tinyparse_symbol){id});
        if (name.length == 0) return id != 0;
        if (printf("%u ", id) < 0) return 0;
        for (uint32_t at = 0; at < name.length; ++at)
            if (printf("%02x", name.pointer[at]) < 0) return 0;
        if (putchar('\n') == EOF) return 0;
    }
}

static int generate(compiled_grammar compiled, tinyparse_string grammar_source, output_kind kind)
{
    tinyparse_string output = {0};
    int good = grammar_source.pointer != NULL &&
        tinyparse_compile_scheme(compiled.engine, (tinyparse_source){.bytes = grammar_source}, &compiled.grammar) == TINYPARSE_OK;
    if (good && kind == OUTPUT_NAMES) good = write_names(compiled);
    else if (good && kind != OUTPUT_SCHEMES) {
        good = (kind == OUTPUT_NODE_TYPES ?
                tinyparse_emit_node_types(compiled.engine, compiled.grammar, &output) :
                tinyparse_emit_c(compiled.engine, compiled.grammar, TINYPARSE_EMIT_PARSER | TINYPARSE_EMIT_PARSER_LIB,
                                 &output)) == TINYPARSE_OK &&
            fwrite(output.pointer, 1, output.length, stdout) == output.length;
    }
    if (!good) {
        tinyparse_string fault = tinyparse_fault(compiled.engine);
        fprintf(stderr, "tinyscript parser generation failed: %.*s\n",
                (int)fault.length, fault.pointer == NULL ? "" : (const char *)fault.pointer);
    }
    return good;
}

/* One scheme as a C array: ta_scheme_<name>, its bytes and a final NUL, which the length leaves out. */
static int write_scheme(const char *name, tinyparse_string scheme)
{
    if (printf("static const uint8_t ta_scheme_%s[] = {", name) < 0) return 0;
    for (uint32_t at = 0; at < scheme.length; ++at)
        if (printf("%s%u,", at % 24 == 0 ? "\n    " : "", scheme.pointer[at]) < 0) return 0;
    return printf("0\n};\n\n") >= 0;
}

/* The schemes the grammar compiles from, which it was compiled from here to check them: the
 * resolver's two and the extension, and an accessor for each. */
static int write_schemes(const grammar_sources *sources, tinyparse_string extension)
{
    return printf("/* Generated by tools/generate-parser.c --schemes: the TypeScript grammar's schemes. */\n"
                  "#include \"tinyparse.h\"\n\n") >= 0 &&
        write_scheme("javascript", sources->javascript) && write_scheme("typescript", sources->typescript) &&
        write_scheme("extension", extension) &&
        printf("tinyparse_string ta_typescript_scheme(unsigned index);\n"
               "tinyparse_string ta_typescript_scheme(unsigned index)\n{\n"
               "    static const tinyparse_string schemes[] = {\n"
               "        {ta_scheme_javascript, sizeof ta_scheme_javascript - 1},\n"
               "        {ta_scheme_typescript, sizeof ta_scheme_typescript - 1},\n"
               "        {ta_scheme_extension, sizeof ta_scheme_extension - 1},\n"
               "    };\n"
               "    return index < 3 ? schemes[index] : (tinyparse_string){0};\n}\n") >= 0;
}

/* generate-parser [--node-types | --names | --schemes] javascript.scm [typescript.scm extension.scm] */
int main(int count, char **arguments)
{
    output_kind kind = OUTPUT_PARSER;
    if (count > 1 && strcmp(arguments[1], "--node-types") == 0) kind = OUTPUT_NODE_TYPES;
    else if (count > 1 && strcmp(arguments[1], "--names") == 0) kind = OUTPUT_NAMES;
    else if (count > 1 && strcmp(arguments[1], "--schemes") == 0) kind = OUTPUT_SCHEMES;
    if (kind != OUTPUT_PARSER) {
        --count;
        ++arguments;
    }
    if (count != 2 && count != 4) return 1;
    grammar_sources sources = {.javascript = read_grammar(arguments[1])};
    tinyparse_string source = sources.javascript;
    if (count == 4) {
        sources.typescript = read_grammar(arguments[2]);
        source = read_grammar(arguments[3]);
    }
    void *grant = malloc(GRANT_BYTES);
    tinyparse_engine *engine = grant == NULL ? NULL : tinyparse_open((tinyparse_configuration){
        .memory = {.base = grant, .size = GRANT_BYTES},
    });
    static const uint8_t types[] = "types";
    int good = engine != NULL && sources.javascript.pointer != NULL &&
        tinyparse_set_module_resolver(engine, resolve_grammar, &sources) == TINYPARSE_OK &&
        tinyparse_set_param(engine, (tinyparse_string){types, sizeof types - 1}, count == 4) == TINYPARSE_OK &&
        generate((compiled_grammar){engine, NULL}, source, kind) &&
        (kind != OUTPUT_SCHEMES || (count == 4 && write_schemes(&sources, source)));
    free(grant);
    if (count == 4) free((void *)source.pointer);
    free((void *)sources.typescript.pointer);
    free((void *)sources.javascript.pointer);
    return good ? 0 : 1;
}
