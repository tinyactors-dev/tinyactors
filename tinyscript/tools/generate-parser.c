#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tinyparse.h"

enum { GRANT_BYTES = 64 * 1024 * 1024 };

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

static int generate(tinyparse_engine *engine, tinyparse_string grammar_source, tinyparse_string *output)
{
    tinyparse_grammar *grammar = NULL;
    if (grammar_source.pointer == NULL ||
        tinyparse_compile_scheme(engine, (tinyparse_source){.bytes = grammar_source}, &grammar) != TINYPARSE_OK ||
        tinyparse_emit_c(engine, grammar, TINYPARSE_EMIT_PARSER | TINYPARSE_EMIT_PARSER_LIB,
                         output) != TINYPARSE_OK) {
        tinyparse_string fault = tinyparse_fault(engine);
        fprintf(stderr, "tinyscript parser generation failed: %.*s\n",
                (int)fault.length, fault.pointer == NULL ? "" : (const char *)fault.pointer);
        return 0;
    }
    return 1;
}

int main(int count, char **arguments)
{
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
    tinyparse_string output;
    int good = engine != NULL && sources.javascript.pointer != NULL &&
        tinyparse_set_module_resolver(engine, resolve_grammar, &sources) == TINYPARSE_OK &&
        tinyparse_set_param(engine, (tinyparse_string){types, sizeof types - 1}, count == 4) == TINYPARSE_OK &&
        generate(engine, source, &output);
    if (good) good = fwrite(output.pointer, 1, output.length, stdout) == output.length;
    free(grant);
    if (count == 4) free((void *)source.pointer);
    free((void *)sources.typescript.pointer);
    free((void *)sources.javascript.pointer);
    return good ? 0 : 1;
}
