/* An application's TypeScript as an image built into it (apps/AGENTS.md): compiles SOURCE, a module
 * that imports nothing but Tinyscript's built-in modules, to register bytecode, and writes it as C,
 * a static const byte array named NAME that the application opens with ta_tinyscript_program_open.
 *
 *   compile-app SOURCE NAME OUTPUT
 *
 * It runs at build time on the machine that builds, linked with the library, as compile-builtins
 * does for builtins/. The C it writes is the same on every target: the image's bytes, never a
 * struct's. */
#include "tinyscript.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The compile's first buffers; one that runs out is doubled, up to the cap. */
static const size_t first_workspace = (size_t)64 << 20, first_image = (size_t)1 << 20, cap = (size_t)1 << 30;

enum { BYTES_PER_LINE = 24 };

/* What the command line names. */
typedef struct {
    const char *source, *name, *output;
} app_paths;

static int fail(const char *what, const char *detail)
{
    fprintf(stderr, "compile-app: %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
    return 1;
}

/* A whole file from malloc; no data when it cannot be read. */
static ta_tinyscript_bytes read_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return (ta_tinyscript_bytes){0};
    size_t capacity = 1 << 16, length = 0;
    uint8_t *data = malloc(capacity);
    while (data != NULL) {
        length += fread(data + length, 1, capacity - length, file);
        if (length < capacity) break;
        uint8_t *grown = realloc(data, capacity * 2);
        if (grown == NULL) free(data);
        data = grown;
        capacity *= 2;
    }
    int failed = ferror(file);
    fclose(file);
    if (failed) {
        free(data);
        data = NULL;
    }
    return (ta_tinyscript_bytes){data, data != NULL ? length : 0};
}

/* The source's name in the image: its last component, as diagnostics and positions name it. */
static ta_tinyscript_bytes base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *name = slash != NULL ? slash + 1 : path;
    return (ta_tinyscript_bytes){(const uint8_t *)name, strlen(name)};
}

/* The source compiled, its image in result (from malloc, the caller frees it); a buffer that runs out
 * is doubled until the cap. */
static ta_tinyscript_status compile_source(const ta_tinyscript_source *source, ta_tinyscript_compile_result *result)
{
    size_t workspace = first_workspace, image = first_image;
    for (;;) {
        void *scratch = malloc(workspace);
        uint8_t *output = malloc(image);
        ta_tinyscript_compile_request request = {.sources = source, .source_count = 1,
            .workspace = {scratch, workspace, 0}, .target = TA_TINYSCRIPT_TARGET_BYTECODE};
        *result = (ta_tinyscript_compile_result){.image = {output, image, 0}};
        ta_tinyscript_status status = scratch != NULL && output != NULL ? ta_tinyscript_compile(&request, result) :
            TA_TINYSCRIPT_LIMIT;
        free(scratch);
        if (status == TA_TINYSCRIPT_OK) return status;
        free(output);
        result->image.data = NULL;
        bool image_full = result->diagnostic.message != NULL && strstr(result->diagnostic.message, "output buffer") != NULL;
        if (status != TA_TINYSCRIPT_LIMIT || workspace + image > cap) return status;
        if (image_full) image *= 2;
        else workspace *= 2;
    }
}

/* The image as C: a static const array of its bytes, aligned for the reader. */
static int write_image(const app_paths *paths, ta_tinyscript_bytes image)
{
    FILE *out = fopen(paths->output, "wb");
    if (out == NULL) return fail("cannot write", paths->output);
    fprintf(out, "/* Generated from %s by tools/compile-app.c: its bytecode image. */\n", paths->source);
    fprintf(out, "static _Alignas(8) const uint8_t %s[%zu] = {", paths->name, image.length);
    for (size_t index = 0; index < image.length; ++index)
        fprintf(out, "%s%u", index == 0 ? "\n    " : index % BYTES_PER_LINE ? ", " : ",\n    ", image.data[index]);
    fputs("\n};\n", out);
    int failed = ferror(out);
    if (fclose(out) != 0 || failed) return fail("cannot write", paths->output);
    return 0;
}

int main(int count, char **arguments)
{
    if (count != 4) return fail("usage: compile-app SOURCE NAME OUTPUT", NULL);
    const app_paths paths = {arguments[1], arguments[2], arguments[3]};
    ta_tinyscript_bytes text = read_file(paths.source);
    if (text.data == NULL) return fail("cannot read", paths.source);
    const ta_tinyscript_source source = {base_name(paths.source), text};
    ta_tinyscript_compile_result result;
    ta_tinyscript_status status = compile_source(&source, &result);
    int code;
    if (status != TA_TINYSCRIPT_OK) {
        /* The place as a line and a column of the source. */
        size_t line = 1, column = 1;
        for (size_t index = 0; index < result.diagnostic.offset && index < text.length; ++index) {
            if (text.data[index] == '\n') ++line, column = 1;
            else ++column;
        }
        fprintf(stderr, "compile-app: %s:%zu:%zu: %s\n", paths.source, line, column,
                result.diagnostic.message ? result.diagnostic.message : "does not compile");
        code = 1;
    } else {
        code = write_image(&paths, (ta_tinyscript_bytes){result.image.data, result.image.length});
    }
    free(result.image.data);
    free((void *)text.data);
    return code;
}
