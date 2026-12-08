/* The image dump of mise run images (mise/lib/tinyscript/images.rb).
 *
 * The task compiles the transcripts' replay driver and the SCXML datamodel
 * with their calls of ta_tinyscript_compile and ta_tinyscript_compile_with
 * renamed to the two functions below, and links this file beside the
 * library: each compilation goes to the library, then its image, or its
 * refusal, is written to $TA_IMAGE_DUMP.N.wasm or $TA_IMAGE_DUMP.N.refused,
 * N the first number not yet taken (the process's Nth compilation). With
 * $TA_IMAGE_DUMP_ONLY set the process exits after its first compilation:
 * the replay driver need not run the program. Without $TA_IMAGE_DUMP the
 * calls only pass through. The file is the workspace's and is compiled into
 * a base commit's drivers too, so it uses the public header only. */
#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"

#include <stdio.h>
#include <stdlib.h>

ta_tinyscript_status ta_image_dump_compile(const ta_tinyscript_compile_request *request,
                                           ta_tinyscript_compile_result *result);
ta_tinyscript_status ta_image_dump_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result);
/* A base commit's library before ADR 0024 has ta_tinyscript_compile_with, which its drivers call; a
 * later one has none (its compile takes the compiler in the request), and its drivers do not call
 * ta_image_dump_compile_with. Weak, so this file links against both. */
__attribute__((weak)) ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                                     const ta_tinyscript_compile_request *request,
                                                                     ta_tinyscript_compile_result *result);

static const char *const status_names[] = {"OK", "INVALID", "UNSUPPORTED", "LIMIT"};

/* A file name for the next compilation: the prefix, a number no file has, the ending. */
typedef struct {
    const char *prefix;
    unsigned number;
    const char *ending;
} dump_name;

static const char longest_ending[] = ".refused";

static int exists(char *path, size_t size, const dump_name *name)
{
    snprintf(path, size, "%s.%u%s", name->prefix, name->number, name->ending);
    FILE *file = fopen(path, "rb");
    if (file != NULL) fclose(file);
    return file != NULL;
}

static char *next_path(const char *prefix, const char *ending)
{
    for (unsigned number = 0;; ++number) {
        int length = snprintf(NULL, 0, "%s.%u%s", prefix, number, longest_ending);
        char *path = length < 0 ? NULL : malloc((size_t)length + 1);
        if (path == NULL) return NULL;
        size_t size = (size_t)length + 1;
        if (!exists(path, size, &(dump_name){prefix, number, ".wasm"}) &&
            !exists(path, size, &(dump_name){prefix, number, ".refused"})) {
            snprintf(path, size, "%s.%u%s", prefix, number, ending);
            return path;
        }
        free(path);
    }
}

static ta_tinyscript_status dump(ta_tinyscript_status status, const ta_tinyscript_compile_result *result)
{
    const char *prefix = getenv("TA_IMAGE_DUMP");
    if (prefix == NULL) return status;
    char *path = next_path(prefix, status == TA_TINYSCRIPT_OK ? ".wasm" : ".refused");
    FILE *file = path != NULL ? fopen(path, "wb") : NULL;
    if (file == NULL) {
        fprintf(stderr, "image dump: cannot write %s\n", path != NULL ? path : prefix);
        exit(2);
    }
    if (status == TA_TINYSCRIPT_OK) {
        fwrite(result->image.data, 1, result->image.length, file);
    } else {
        const ta_tinyscript_diagnostic *diagnostic = &result->diagnostic;
        unsigned code = (unsigned)status;
        fprintf(file, "%s source %u offset %u: %s\n",
                code < sizeof status_names / sizeof *status_names ? status_names[code] : "status",
                (unsigned)diagnostic->source, (unsigned)diagnostic->offset,
                diagnostic->message != NULL ? diagnostic->message : "");
    }
    fclose(file);
    free(path);
    if (getenv("TA_IMAGE_DUMP_ONLY") != NULL) exit(0);
    return status;
}

ta_tinyscript_status ta_image_dump_compile(const ta_tinyscript_compile_request *request,
                                           ta_tinyscript_compile_result *result)
{
    return dump(ta_tinyscript_compile(request, result), result);
}

ta_tinyscript_status ta_image_dump_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result)
{
    if (!ta_tinyscript_compile_with) return TA_TINYSCRIPT_UNSUPPORTED;
    return dump(ta_tinyscript_compile_with(compiler, request, result), result);
}
