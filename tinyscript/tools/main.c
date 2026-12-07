#define _XOPEN_SOURCE 700 /* POSIX 2008 with realpath */
#include "tinyscript.h"
#include "wire.h"
#include "bigint.h"
#include "number.h"
#include "json.h"

#include <errno.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <stdbool.h>

enum {
    /* As the replay driver's: the parser takes half, about a hundred bytes per byte of the largest source. */
    COMPILE_BYTES = 80 * 1024 * 1024,
    ARTIFACT_BYTES = 2 * 1024 * 1024,
    EXECUTOR_BYTES = 384 * 1024,
};
static const size_t COMPILE_CACHE_BYTES = (size_t)32 << 20;

typedef struct {
    ta_tinyscript_source *sources; /* Grown as the compiler asks for more. */
    char *root;
    uint32_t count, capacity;
    char *unreadable; /* An import the resolver could not read, for its own diagnostic. */
} source_set;

typedef struct {
    const char *path;
    const char *entry;
    const char *output;
    int first_argument;
    int argument_count;
    char **arguments;
    uint32_t debug;
    uint32_t target; /* --target: TA_TINYSCRIPT_TARGET_DEFAULT, _BYTECODE, or _WASM. */
    int script; /* Compile the entry as a Script (ECMA-262 16.1), not as a module. */
    int raw; /* --raw: a string result, and in --flat every string, printed as its text. */
    size_t max_memory; /* --max-memory: what a compile's workspace and image together may take; 0: the machine's memory. */
    int flat; /* --flat: one path = value line per leaf of the result. */
    /* --global NAME=FILE#EXPORT, with --script: the realm's global NAME is what FILE's EXPORT returns,
     * called before the Script runs; FILE is a module, read as an import of the Script is. */
    const char *global;
    const char *link; /* --link RUNTIME, with --target wasm-host: one module with tinyscript-runtime.wasm. */
} command;

/* A --global's three parts: the global's name, the module's file and its export. */
typedef struct { ta_tinyscript_bytes name, file, export_name; } host_global;

static int host_global_parts(const char *spec, host_global *parts)
{
    const char *equals = spec ? strchr(spec, '=') : NULL, *hash = equals ? strchr(equals, '#') : NULL;
    if (!equals || !hash || equals == spec || hash == equals + 1 || hash[1] == '\0') return 0;
    *parts = (host_global){{(const uint8_t *)spec, (size_t)(equals - spec)},
        {(const uint8_t *)equals + 1, (size_t)(hash - equals - 1)}, {(const uint8_t *)hash + 1, strlen(hash + 1)}};
    return 1;
}

static ta_tinyscript_bytes text(const char *string)
{
    return (ta_tinyscript_bytes){(const uint8_t *)string, strlen(string)};
}

static int message(const char *message_text)
{
    fprintf(stderr, "tinyscript: %s\n", message_text);
    return 1;
}

static char *join_path(const char *left, const char *right, const char *separator)
{
    size_t left_count = strlen(left);
    size_t right_count = strlen(right);
    size_t separator_count = strlen(separator);
    if (left_count > SIZE_MAX - right_count - separator_count - 1) return NULL;
    char *path = malloc(left_count + right_count + separator_count + 1);
    if (path == NULL) return NULL;
    memcpy(path, left, left_count);
    memcpy(path + left_count, separator, separator_count);
    memcpy(path + left_count + separator_count, right, right_count + 1);
    return path;
}


static int suffix(const char *name, const char *ending)
{
    size_t length = strlen(name);
    size_t end = strlen(ending);
    return length >= end && strcmp(name + length - end, ending) == 0;
}

static int is_directory(const char *path)
{
    struct stat status;
    return stat(path, &status) == 0 && S_ISDIR(status.st_mode);
}

static ta_tinyscript_bytes read_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return (ta_tinyscript_bytes){0};
    uint8_t *bytes = NULL;
    size_t length = 0;
    if (fseek(file, 0, SEEK_END) == 0) {
        long end = ftell(file);
        if (end >= 0 && (unsigned long)end < SIZE_MAX && fseek(file, 0, SEEK_SET) == 0) {
            length = (size_t)end;
            bytes = malloc(length + 1);
            if (bytes != NULL && fread(bytes, 1, length, file) != length) {
                free(bytes);
                bytes = NULL;
            }
        }
    }
    fclose(file);
    return (ta_tinyscript_bytes){bytes, length};
}

static ta_tinyscript_status load_source(void *context, ta_tinyscript_bytes name,
                                        ta_tinyscript_bytes *source)
{
    source_set *set = context;
    if (set->count == set->capacity) {
        uint32_t capacity = set->capacity ? set->capacity * 2 : 64;
        ta_tinyscript_source *grown = capacity > set->capacity ? realloc(set->sources, capacity * sizeof *grown) : NULL;
        if (grown == NULL) return TA_TINYSCRIPT_LIMIT;
        set->sources = grown;
        set->capacity = capacity;
    }
    char *copy = strndup((const char *)name.data, name.length);
    if (copy == NULL) return TA_TINYSCRIPT_LIMIT;
    if (!suffix(copy, ".js") && !suffix(copy, ".mjs") && !suffix(copy, ".cjs") && !suffix(copy, ".ts") && !suffix(copy, ".json")) {
        free(set->unreadable);
        set->unreadable = copy;
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
    char *path = join_path(set->root, copy, "/");
    if (path == NULL) {
        free(copy);
        return TA_TINYSCRIPT_LIMIT;
    }
    struct stat status;
    *source = stat(path, &status) == 0 && S_ISREG(status.st_mode) ?
        read_file(path) : (ta_tinyscript_bytes){0};
    free(path);
    if (source->data == NULL) {
        /* The latest: the import that failed the compilation is the last name asked (a package.json
         * looked for in vain before it is not). */
        free(set->unreadable);
        set->unreadable = copy;
        return TA_TINYSCRIPT_INVALID;
    }
    set->sources[set->count++] = (ta_tinyscript_source){text(copy), *source};
    return TA_TINYSCRIPT_OK;
}

/* The sources read after the first keep, given back: a compile run again reads its imports again. */
static void free_reads(source_set *set, uint32_t keep)
{
    for (uint32_t index = keep; index < set->count; ++index) {
        free((void *)set->sources[index].name.data);
        free((void *)set->sources[index].text.data);
    }
    set->count = keep;
    free(set->unreadable);
    set->unreadable = NULL;
}

static void free_sources(source_set *set)
{
    for (uint32_t index = 0; index < set->count; ++index) {
        free((void *)set->sources[index].name.data);
        free((void *)set->sources[index].text.data);
    }
    free(set->unreadable);
    free(set->root);
    free(set->sources);
}

/* The sources' root for an entry file: the folder of the nearest package.json at or above the entry's
 * folder, whose imports field the compiler reads for # specifiers (d-subpath-imports), or the nearest
 * folder holding a node_modules when that is higher, else the entry's folder. *entry becomes the entry's name below the root. */
static char *source_root(const char *path, const char **entry)
{
    char *full = realpath(path, NULL);
    if (full == NULL) return NULL;
    char *slash = strrchr(full, '/');
    size_t folder = slash != NULL ? (size_t)(slash - full) : 0;
    /* The nearest package.json's folder, or, when it is higher, the nearest folder that holds a
     * node_modules: Node looks for packages above a package's own folder too (d-bare-specifiers). */
    size_t package = SIZE_MAX, modules = SIZE_MAX;
    for (size_t at = folder; package == SIZE_MAX || modules == SIZE_MAX;) {
        char *candidate = malloc(at + sizeof "/package.json");
        if (candidate == NULL) break;
        struct stat status;
        memcpy(candidate, full, at);
        memcpy(candidate + at, "/package.json", sizeof "/package.json");
        if (package == SIZE_MAX && stat(candidate, &status) == 0 && S_ISREG(status.st_mode)) package = at;
        memcpy(candidate + at, "/node_modules", sizeof "/node_modules");
        if (modules == SIZE_MAX && stat(candidate, &status) == 0 && S_ISDIR(status.st_mode)) modules = at;
        free(candidate);
        if (at == 0) break;
        while (at != 0 && full[at - 1] != '/') --at;
        if (at != 0) --at;
    }
    if (package != SIZE_MAX || modules != SIZE_MAX) folder = package < modules ? package : modules;
    /* The entry's name below the root (the CLI keeps it until it exits). */
    char *root = folder == 0 ? strdup("/") : strndup(full, folder);
    char *name = root != NULL ? strdup(full + folder + 1) : NULL;
    free(full);
    if (name == NULL) { free(root); return NULL; }
    *entry = name;
    return root;
}


static int source_input(const command *options, source_set *set, const char **entry)
{
    int directory = is_directory(options->path);
    if (directory) {
        set->root = strdup(options->path);
        *entry = options->entry;
        if (*entry == NULL) {
            char *candidate = join_path(options->path, "index.ts", "/");
            if (candidate == NULL) return 0;
            struct stat status;
            *entry = stat(candidate, &status) == 0 && S_ISREG(status.st_mode) ? "index.ts" : "index.js";
            free(candidate);
        }
    } else {
        if (options->entry != NULL) return 0;
        set->root = source_root(options->path, entry);
    }
    ta_tinyscript_bytes source;
    return set->root != NULL && load_source(set, text(*entry), &source) == TA_TINYSCRIPT_OK;
}

/* The machine's memory: the default cap of a compile's retries. _SC_PHYS_PAGES is not
 * POSIX, and macOS hides it under _XOPEN_SOURCE, so without it the cap is 4 GiB. */
static size_t machine_memory(void)
{
#ifdef _SC_PHYS_PAGES
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    if (pages > 0 && size > 0) return (size_t)pages * (size_t)size;
#endif
    return (size_t)1 << 32;
}

/* A compile's two buffers: the workspace and the image's; held is the workspace of the last
 * compile, kept until its diagnostic is reported (a message may be written in it). */
typedef struct {
    size_t workspace, image;
    void *held;
} compile_sizes;

/* One compile with the buffers sizes gives; the status, the image in output (its owner the caller).
 * The previous compile's workspace is given back first. */
static ta_tinyscript_status compile_once(const ta_tinyscript_compile_request *base, compile_sizes *sizes,
                                         ta_tinyscript_compile_result *result)
{
    ta_tinyscript_compile_request request = *base;
    free(sizes->held);
    void *workspace = sizes->held = malloc(sizes->workspace);
    void *output = malloc(sizes->image);
    request.workspace = (ta_tinyscript_buffer){workspace, sizes->workspace, 0};
    *result = (ta_tinyscript_compile_result){.image = {output, sizes->image, 0}};
    ta_tinyscript_status status = workspace == NULL || output == NULL ? TA_TINYSCRIPT_LIMIT : ta_tinyscript_compile(&request, result);
    if (status != TA_TINYSCRIPT_OK) {
        free(output);
        result->image.data = NULL;
    }
    return status;
}

static ta_tinyscript_bytes compile(const command *options, const char **entry)
{
    source_set set = {0};
    if (!source_input(options, &set, entry)) {
        free_sources(&set);
        message("could not read source files");
        return (ta_tinyscript_bytes){0};
    }
    /* With --global, its module is source 0, whose exports the image exports, and the Script follows. */
    host_global global;
    uint32_t script_source = 0;
    if (options->global) {
        ta_tinyscript_bytes loaded;
        if (!host_global_parts(options->global, &global) || set.count != 1 ||
            load_source(&set, global.file, &loaded) != TA_TINYSCRIPT_OK || set.count != 2) {
            free_sources(&set);
            message("could not read the --global module");
            return (ta_tinyscript_bytes){0};
        }
        ta_tinyscript_source first = set.sources[0];
        set.sources[0] = set.sources[1];
        set.sources[1] = first;
        script_source = 1;
    }
    /* A Script is the program's main entry: the CLI starts it as it starts a module's main. */
    const ta_tinyscript_script script = {.source = script_source, .export_name = text("main")};
    ta_tinyscript_compile_request request = {
        .sources = set.sources, .source_count = set.count, .debug = options->debug,
        .resolve = load_source, .resolve_context = &set,
        .scripts = options->script ? &script : NULL, .script_count = options->script ? 1 : 0,
        .target = options->target,
    };
    /* A limit compiles again with the buffer that ran out doubled, until both together would pass
     * the cap: the machine's memory, or --max-memory (d-no-arbitrary-limits). */
    size_t cap = options->max_memory ? options->max_memory : machine_memory();
    compile_sizes sizes = {COMPILE_BYTES, ARTIFACT_BYTES, NULL};
    ta_tinyscript_compile_result result;
    ta_tinyscript_status status;
    for (;;) {
        /* The sources read last time are given back below, and reading may move the table. */
        request.sources = set.sources;
        status = compile_once(&request, &sizes, &result);
        /* Only a buffer that ran out is grown; a limit of the image format or of a function's frame
         * (a LIMIT that names something else) stands. */
        const char *named = result.diagnostic.message;
        bool image = named != NULL && strstr(named, "output buffer") != NULL;
        if (status != TA_TINYSCRIPT_LIMIT || (named != NULL && !image && strstr(named, "workspace") == NULL)) break;
        compile_sizes next = sizes;
        if (image) next.image *= 2;
        else next.workspace *= 2;
        if (next.workspace + next.image > cap || next.workspace < sizes.workspace || next.image < sizes.image) break;
        free_reads(&set, request.source_count);
        sizes.workspace = next.workspace;
        sizes.image = next.image;
    }
    void *output = result.image.data;
    if (status != TA_TINYSCRIPT_OK) {
        const ta_tinyscript_diagnostic diagnostic = result.diagnostic;
        /* The source by its name: the index also counts sources the compiler added itself. */
        const ta_tinyscript_source *found = NULL;
        for (uint32_t index = 0; diagnostic.message != NULL && diagnostic.name.data != NULL && index < set.count; ++index)
            if (set.sources[index].name.length == diagnostic.name.length &&
                memcmp(set.sources[index].name.data, diagnostic.name.data, diagnostic.name.length) == 0)
                found = &set.sources[index];
        if (found != NULL) {
            ta_tinyscript_source source = *found;
            size_t line = 1;
            size_t column = 1;
            for (size_t index = 0; index < diagnostic.offset && index < source.text.length; ++index) {
                if (source.text.data[index] == '\n') { ++line; column = 1; }
                else ++column;
            }
            /* An early error ECMA-262 defines, or a construct outside the profile (d-list-honest);
             * a limit's message names the workspace it exceeded. An import the CLI could not read
             * is neither: it says which file. */
            const char *kind = status == TA_TINYSCRIPT_INVALID ? "syntax error: " :
                status == TA_TINYSCRIPT_UNSUPPORTED ? "outside the supported profile: " : "";
            if (set.unreadable != NULL && strcmp(diagnostic.message, "could not resolve imported source") == 0)
                fprintf(stderr, "tinyscript: %s:%zu:%zu: could not read imported source %s\n",
                        (const char *)source.name.data, line, column, set.unreadable);
            else
                fprintf(stderr, "tinyscript: %s:%zu:%zu: %s%s\n",
                        (const char *)source.name.data, line, column, kind, diagnostic.message);
        } else if (diagnostic.message != NULL) {
            /* A source the compiler linked itself (a library body): no file to point into. */
            const char *kind = status == TA_TINYSCRIPT_INVALID ? "syntax error: " :
                status == TA_TINYSCRIPT_UNSUPPORTED ? "outside the supported profile: " : "";
            fprintf(stderr, "tinyscript: %.*s (source %u), offset %u: %s%s\n", (int)diagnostic.name.length,
                    diagnostic.name.data ? (const char *)diagnostic.name.data : "library", (unsigned)diagnostic.source,
                    (unsigned)diagnostic.offset, kind, diagnostic.message);
        } else message("could not compile within the supported profile and workspace");
        if (status == TA_TINYSCRIPT_LIMIT && (result.diagnostic.message == NULL || strstr(result.diagnostic.message, "workspace") != NULL ||
                                               strstr(result.diagnostic.message, "output buffer") != NULL))
            fprintf(stderr, "tinyscript: at the memory cap of %zu MiB: a workspace of %zu MiB and an image buffer of %zu MiB "
                    "(--max-memory raises the cap)\n", cap >> 20, sizes.workspace >> 20, sizes.image >> 20);
        output = NULL;
    }
    free(sizes.held);
    free_sources(&set);
    return (ta_tinyscript_bytes){output, result.image.length};
}

static int write_image(ta_tinyscript_bytes image, const char *path)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) return message("cannot open output image");
    int good = fwrite(image.data, 1, image.length, file) == image.length;
    if (fclose(file) != 0) good = 0;
    return good ? 0 : message("cannot write output image");
}

/* The compiled module and tinyscript-runtime.wasm as one module (ta_tinyscript_merge), in place of
 * the module; 0 when they do not merge. */
static int link_runtime(const char *runtime_path, ta_tinyscript_bytes *image)
{
    ta_tinyscript_bytes runtime = read_file(runtime_path);
    if (runtime.data == NULL) return 0;
    size_t size = runtime.length * 2 + image->length * 2 + 65536;
    uint8_t *merged = malloc(size), *scratch = malloc(size);
    ta_tinyscript_buffer output = {merged, size, 0};
    ta_tinyscript_merge_request request = {runtime, *image, {scratch, size, 0}};
    int ok = merged && scratch && ta_tinyscript_merge(&request, &output) == TA_TINYSCRIPT_OK;
    free(scratch);
    free((void *)runtime.data);
    if (!ok) {
        free(merged);
        return 0;
    }
    free((void *)image->data);
    *image = (ta_tinyscript_bytes){merged, output.length};
    return 1;
}

static char *output_path(const command *options, const char *entry)
{
    const char *base = strrchr(entry, '/');
    base = base != NULL ? base + 1 : entry;
    const char *dot = strrchr(base, '.');
    char *stem = dot != NULL ? strndup(base, (size_t)(dot - base)) : strdup(base);
    if (stem == NULL) return NULL;
    char *name = join_path(stem, "wasm", ".");
    free(stem);
    if (name == NULL) return NULL;
    if (options->output == NULL) return name;
    const char *path = options->output;
    size_t length = strlen(path);
    if (!is_directory(path) && !(length && path[length - 1] == '/')) {
        free(name);
        return strdup(path);
    }
    if (mkdir(path, 0777) != 0 && errno != EEXIST) {
        free(name);
        return NULL;
    }
    char *result = join_path(path, name, "/");
    free(name);
    return result;
}

static int print_text(ta_tinyscript_bytes bytes)
{
    return bytes.length == 0 || fwrite(bytes.data, 1, bytes.length, stdout) == bytes.length;
}

/* A Number as ECMAScript's Number::toString writes it (NaN, Infinity, 0 for -0, 0.1), to stream. */
static int write_number(double number, FILE *stream)
{
    uint8_t text[32];
    size_t length = ta_number_ascii(number, text);
    return fwrite(text, 1, length, stream) == length;
}

static int print_number(double number)
{
    return write_number(number, stdout) && putchar('\n') != EOF;
}

static int output_effect(ta_wire_value value)
{
    if (value.kind == TA_WIRE_NUMBER) return print_number(value.number);
    if (value.kind == TA_WIRE_BYTES || value.kind == TA_WIRE_TEXT) return print_text(value.bytes) && putchar('\n') != EOF;
    if (value.kind != TA_WIRE_BIGINT_POSITIVE && value.kind != TA_WIRE_BIGINT_NEGATIVE) return 0;
    _Alignas(ta_bigint) uint8_t storage[sizeof(ta_bigint) + TA_BIGINT_BYTES + sizeof(uint32_t)];
    ta_arena arena = {storage, sizeof storage, 0, NULL};
    ta_bigint_encoding encoding = value.kind == TA_WIRE_BIGINT_NEGATIVE ?
        TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE;
    ta_bigint *integer = ta_bigint_decode(&arena, value.bytes, encoding);
    uint8_t digits[TA_BIGINT_BYTES * 3 + 1]; /* A byte contributes at most three decimal digits. */
    ta_buffer output = {digits, sizeof digits, 0};
    return integer != NULL && ta_bigint_format(integer, (ta_bigint_notation){.radix = 10, .utf16 = false}, &output) &&
        print_text((ta_bytes){output.data, output.length}) && putchar('\n') != EOF;
}

static int print_units(ta_bytes units);

/* ---- The result as text (d-cli-results) ------------------------------------------------------
 * main's result is read as the value table's CBOR (ta_tinyscript_read_result_cbor) and written as
 * one JSON document, or with --flat as one path = value line per leaf; --raw prints a string result,
 * and in --flat every string, as its text. NaN and the infinities are null, an undefined property
 * is left out and an undefined element is null, as JSON.stringify does; -0 is 0; a BigInt is its
 * decimal digits and a byte string base64url text (RFC 8949, 6.1). The text is built whole first:
 * a value the tool cannot write is a refusal, never part of a document. */

typedef struct {
    char *data;
    size_t length, capacity;
    int failed;
} text_buffer;

static void put(text_buffer *out, const char *data, size_t length)
{
    if (out->failed || length == 0) return;
    if (out->capacity - out->length < length) {
        size_t capacity = out->capacity ? out->capacity : 256;
        while (capacity - out->length < length) {
            if (capacity > SIZE_MAX / 2) { out->failed = 1; return; }
            capacity *= 2;
        }
        char *grown = realloc(out->data, capacity);
        if (grown == NULL) { out->failed = 1; return; }
        out->data = grown;
        out->capacity = capacity;
    }
    memcpy(out->data + out->length, data, length);
    out->length += length;
}

static void put_text(text_buffer *out, const char *text_value)
{
    put(out, text_value, strlen(text_value));
}

/* One CBOR head: its major type, its additional information and the argument it gives. */
typedef struct {
    uint8_t major, info;
    uint64_t argument;
} cbor_item;

enum { CBOR_UNDEFINED = 0xf7, CBOR_INDEFINITE = 31 };

static int cbor_next(ta_bytes *in, cbor_item *item)
{
    if (in->length == 0) return 0;
    uint8_t head = in->data[0];
    item->major = (uint8_t)(head >> 5);
    item->info = (uint8_t)(head & 31);
    in->data++, in->length--;
    unsigned bytes = item->info < 24 ? 0 : item->info == 24 ? 1 : item->info == 25 ? 2 : item->info == 26 ? 4 : item->info == 27 ? 8 : 9;
    if (bytes == 9 || in->length < bytes) return 0; /* Reserved or indefinite: never in the value table's CBOR. */
    item->argument = item->info < 24 ? item->info : 0;
    for (unsigned i = 0; i < bytes; ++i) item->argument = item->argument << 8 | in->data[i];
    in->data += bytes, in->length -= bytes;
    return 1;
}

/* The bytes of a string item whose head was read. */
static int cbor_payload(ta_bytes *in, const cbor_item *item, ta_bytes *payload)
{
    if (item->argument > in->length) return 0;
    *payload = (ta_bytes){in->data, (size_t)item->argument};
    in->data += payload->length, in->length -= payload->length;
    return 1;
}

static void put_json_string(text_buffer *out, ta_bytes utf8)
{
    static const char hex[] = "0123456789abcdef";
    put(out, "\"", 1);
    for (size_t i = 0; i < utf8.length; ++i) {
        uint8_t unit = utf8.data[i];
        const char *escape = unit == '"' ? "\\\"" : unit == '\\' ? "\\\\" : unit == '\b' ? "\\b" : unit == '\f' ? "\\f" :
            unit == '\n' ? "\\n" : unit == '\r' ? "\\r" : unit == '\t' ? "\\t" : NULL;
        if (escape) put_text(out, escape);
        else if (unit < 0x20) {
            char code[6] = {'\\', 'u', '0', '0', hex[unit >> 4], hex[unit & 15]};
            put(out, code, sizeof code);
        } else put(out, (const char *)&utf8.data[i], 1);
    }
    put(out, "\"", 1);
}

static void put_base64url(text_buffer *out, ta_bytes bytes)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    put(out, "\"", 1);
    for (size_t i = 0; i < bytes.length; i += 3) {
        uint32_t group = (uint32_t)bytes.data[i] << 16 | (i + 1 < bytes.length ? (uint32_t)bytes.data[i + 1] << 8 : 0) |
            (i + 2 < bytes.length ? bytes.data[i + 2] : 0);
        size_t digits = bytes.length - i >= 3 ? 4 : bytes.length - i + 1;
        for (size_t digit = 0; digit < digits; ++digit) put(out, &alphabet[(group >> (18 - 6 * digit)) & 63], 1);
    }
    put(out, "\"", 1);
}

/* A half-precision float's bits as a double's: same sign, exponent rebiased, fraction widened. */
static double cbor_half(uint16_t half)
{
    uint64_t sign = (uint64_t)(half >> 15) << 63, fraction = half & 1023, bits;
    int exponent = (half >> 10) & 31;
    if (exponent == 31) bits = sign | UINT64_C(0x7ff0000000000000) | fraction << 42;
    else if (exponent != 0) bits = sign | (uint64_t)(exponent - 15 + 1023) << 52 | fraction << 42;
    else {
        double magnitude = (double)fraction / 16777216.0; /* A subnormal: fraction * 2^-24. */
        return sign ? -magnitude : magnitude;
    }
    double number;
    memcpy(&number, &bits, sizeof number);
    return number;
}

/* What the result writer keeps: the text, the path of the leaf it is at (--flat), the form. */
typedef struct {
    text_buffer out, path;
    int raw, flat;
    const char *refusal;
} result_writer;

/* A leaf's value as JSON (a raw string's text when raw), from its head item; 0 refuses. */
static int put_leaf(result_writer *writer, ta_bytes *in, const cbor_item *item)
{
    text_buffer *out = &writer->out;
    char digits[32];
    if (item->major == TA_CBOR_UNSIGNED || item->major == TA_CBOR_NEGATIVE) {
        if (item->major == TA_CBOR_UNSIGNED) snprintf(digits, sizeof digits, "%" PRIu64, item->argument);
        else if (item->argument == UINT64_MAX) snprintf(digits, sizeof digits, "-18446744073709551616");
        else snprintf(digits, sizeof digits, "-%" PRIu64, item->argument + 1);
        put_text(out, digits);
        return 1;
    }
    ta_bytes payload;
    if (item->major == TA_CBOR_TEXT || item->major == TA_CBOR_BYTES) {
        if (!cbor_payload(in, item, &payload)) return 0;
        if (item->major == TA_CBOR_BYTES) put_base64url(out, payload);
        else if (writer->raw) put(out, (const char *)payload.data, payload.length);
        else put_json_string(out, payload);
        return 1;
    }
    if (item->major == TA_CBOR_TAG) {
        cbor_item magnitude;
        if ((item->argument != TA_CBOR_POSITIVE_BIGNUM && item->argument != TA_CBOR_NEGATIVE_BIGNUM) ||
            !cbor_next(in, &magnitude) || magnitude.major != TA_CBOR_BYTES || !cbor_payload(in, &magnitude, &payload)) {
            writer->refusal = "a tagged value other than a BigInt";
            return 0;
        }
        if (payload.length > TA_BIGINT_BYTES) return 0;
        _Alignas(ta_bigint) uint8_t storage[sizeof(ta_bigint) + TA_BIGINT_BYTES + sizeof(uint32_t)];
        ta_arena arena = {storage, sizeof storage, 0, NULL};
        ta_bigint *integer = ta_bigint_decode(&arena, payload,
            item->argument == TA_CBOR_NEGATIVE_BIGNUM ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE);
        uint8_t decimal[TA_BIGINT_BYTES * 3 + 2]; /* A byte contributes at most three decimal digits; a sign. */
        ta_buffer formatted = {decimal, sizeof decimal, 0};
        if (integer == NULL || !ta_bigint_format(integer, (ta_bigint_notation){.radix = 10, .utf16 = false}, &formatted)) return 0;
        put(out, (const char *)formatted.data, formatted.length);
        return 1;
    }
    if (item->major != 7) return 0;
    double number;
    if (item->info == 20 || item->info == 21) { put_text(out, item->info == 21 ? "true" : "false"); return 1; }
    if (item->info == 22 || item->info == 23) { put_text(out, "null"); return 1; }
    if (item->info == 25) number = cbor_half((uint16_t)item->argument);
    else if (item->info == 26) {
        uint32_t bits = (uint32_t)item->argument;
        float single;
        memcpy(&single, &bits, sizeof single);
        number = single;
    } else if (item->info == 27) memcpy(&number, &item->argument, sizeof number);
    else return 0;
    uint64_t bits;
    memcpy(&bits, &number, sizeof bits);
    if ((bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000)) put_text(out, "null"); /* NaN, Infinity. */
    else {
        uint8_t ascii[32];
        put(out, (const char *)ascii, ta_number_ascii(number, ascii));
    }
    return 1;
}

/* An identifier name as --flat writes it bare (ASCII, IdentifierName's start and parts). */
static int plain_key(ta_bytes key)
{
    if (key.length == 0) return 0;
    for (size_t i = 0; i < key.length; ++i) {
        uint8_t unit = key.data[i];
        int letter = (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z') || unit == '_' || unit == '$';
        if (!letter && !(i > 0 && unit >= '0' && unit <= '9')) return 0;
    }
    return 1;
}

/* A container being written: its items left, whether it is a map, whether it wrote one yet, its
 * index (an array's) and the length of the path at it. */
typedef struct {
    uint64_t remaining, index;
    size_t path_length;
    int map, written;
} result_frame;

/* A --flat line: the path, " = " when it has one, the value written by put_leaf or as {} or []. */
static void flat_line_start(result_writer *writer)
{
    put(&writer->out, writer->path.data, writer->path.length);
    if (writer->path.length) put_text(&writer->out, " = ");
}

static int write_result(result_writer *writer, ta_bytes cbor)
{
    result_frame *frames = NULL;
    size_t depth = 0, capacity = 0;
    int good = 1;
    cbor_item item;
    if (!cbor_next(&cbor, &item)) return 0;
    if (item.major == 7 && item.info == 23) return 1; /* undefined: nothing, as before. */
    /* --raw prints a string result as its text; in --flat every string value. */
    int raw = writer->raw;
    writer->raw = raw && (writer->flat || item.major == TA_CBOR_TEXT);
    for (;;) {
        if (item.major == TA_CBOR_ARRAY || item.major == TA_CBOR_MAP) {
            if (item.argument == 0) {
                if (writer->flat) flat_line_start(writer);
                put_text(&writer->out, item.major == TA_CBOR_MAP ? "{}" : "[]");
                if (writer->flat) put(&writer->out, "\n", 1);
            } else {
                if (depth == capacity) {
                    size_t grown = capacity ? capacity * 2 : 16;
                    result_frame *more = realloc(frames, grown * sizeof *frames);
                    if (more == NULL) { good = 0; break; }
                    frames = more, capacity = grown;
                }
                frames[depth++] = (result_frame){.remaining = item.argument, .path_length = writer->path.length,
                    .map = item.major == TA_CBOR_MAP};
                if (!writer->flat) put(&writer->out, item.major == TA_CBOR_MAP ? "{" : "[", 1);
            }
        } else {
            if (writer->flat) flat_line_start(writer);
            if (!put_leaf(writer, &cbor, &item)) { good = 0; break; }
            if (writer->flat) put(&writer->out, "\n", 1);
        }
        /* The next item: a member's or an element's, past the containers it ends. */
        int next = 0;
        while (depth && !next) {
            result_frame *frame = &frames[depth - 1];
            writer->path.length = frame->path_length;
            if (frame->remaining == 0) {
                if (!writer->flat) put(&writer->out, frame->map ? "}" : "]", 1);
                --depth;
                continue;
            }
            --frame->remaining;
            uint64_t index = frame->index++;
            ta_bytes key = {0};
            cbor_item name;
            if (frame->map && (!cbor_next(&cbor, &name) || name.major != TA_CBOR_TEXT || !cbor_payload(&cbor, &name, &key))) {
                good = 0;
                break;
            }
            if (!cbor_next(&cbor, &item)) { good = 0; break; }
            /* An undefined property is left out; an undefined element is null. */
            if (frame->map && item.major == 7 && item.info == 23) continue;
            if (!writer->flat && frame->written) put(&writer->out, ",", 1);
            frame->written = 1;
            if (!writer->flat && frame->map) {
                put_json_string(&writer->out, key);
                put(&writer->out, ":", 1);
            } else if (writer->flat && frame->map && plain_key(key)) {
                if (writer->path.length) put(&writer->path, ".", 1);
                put(&writer->path, (const char *)key.data, key.length);
            } else if (writer->flat && frame->map) {
                put(&writer->path, "[", 1);
                put_json_string(&writer->path, key);
                put(&writer->path, "]", 1);
            } else if (writer->flat) {
                char digits[24];
                snprintf(digits, sizeof digits, "%s%" PRIu64, writer->path.length ? "." : "", index);
                put_text(&writer->path, digits);
            }
            next = 1;
        }
        if (!good || !next) break;
    }
    free(frames);
    writer->raw = raw;
    if (good && !writer->flat) put(&writer->out, "\n", 1);
    return good && !writer->out.failed && !writer->path.failed && cbor.length == 0;
}

/* The CBOR of a primitive ta_tinyscript_read_result or read_settled gives, for write_result. */
static int value_cbor(ta_tinyscript_value value, ta_buffer *cbor)
{
    ta_writer writer = {cbor, false};
    switch (value.kind) {
        case TA_TINYSCRIPT_STRING_VALUE: {
            size_t units = value.bytes.length / 2;
            ta_buffer utf8 = {.capacity = units * 3};
            if (units > SIZE_MAX / 3 || (utf8.data = malloc(utf8.capacity ? utf8.capacity : 1)) == NULL) return 0;
            int good = ta_string_utf8(value.bytes, &utf8);
            if (good) {
                ta_cbor_head(&writer, TA_CBOR_TEXT, utf8.length);
                ta_write(&writer, (ta_bytes){utf8.data, utf8.length});
            }
            free(utf8.data);
            if (!good) return 0;
            break;
        }
        case TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE: case TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE:
            ta_cbor_head(&writer, TA_CBOR_TAG, value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE ?
                TA_CBOR_NEGATIVE_BIGNUM : TA_CBOR_POSITIVE_BIGNUM);
            ta_cbor_head(&writer, TA_CBOR_BYTES, value.bytes.length);
            ta_write(&writer, value.bytes);
            break;
        case TA_TINYSCRIPT_I64_VALUE: {
            uint64_t bits = 0;
            for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)value.bytes.data[i] << (8 * i);
            if (bits >> 63) ta_cbor_head(&writer, TA_CBOR_NEGATIVE, ~bits);
            else ta_cbor_head(&writer, TA_CBOR_UNSIGNED, bits);
            break;
        }
        case TA_TINYSCRIPT_NULL_VALUE: ta_write_byte(&writer, TA_CBOR_NULL); break;
        case TA_TINYSCRIPT_UNDEFINED_VALUE: ta_write_byte(&writer, CBOR_UNDEFINED); break;
        case TA_TINYSCRIPT_BOOLEAN_VALUE: ta_write_byte(&writer, value.number != 0 ? 0xf5 : 0xf4); break;
        default: {
            uint64_t bits;
            memcpy(&bits, &value.number, sizeof bits);
            ta_write_byte(&writer, TA_CBOR_FLOAT64);
            for (int shift = 56; shift >= 0; shift -= 8) ta_write_byte(&writer, (uint8_t)(bits >> shift));
            break;
        }
    }
    return !writer.failed;
}

/* Prints a result's CBOR in the form the command asked for; 0 when it cannot be written. */
static int print_cbor_result(const command *options, ta_bytes cbor)
{
    result_writer writer = {.raw = options->raw, .flat = options->flat};
    int good = write_result(&writer, cbor);
    if (good) good = print_text((ta_bytes){(const uint8_t *)writer.out.data, writer.out.length});
    else fprintf(stderr, "tinyscript: main's result cannot be written as JSON: %s\n",
        writer.refusal ? writer.refusal : "malformed data");
    free(writer.out.data);
    free(writer.path.data);
    return good;
}

/* A primitive result or settlement, printed as print_cbor_result prints any result. */
static int print_value(const command *options, ta_tinyscript_value value)
{
    uint8_t storage[64];
    ta_buffer small = {storage, sizeof storage, 0};
    if (value.kind == TA_TINYSCRIPT_UNDEFINED_VALUE) return 1;
    size_t needed = value.bytes.length / 2 * 3 + 32;
    ta_buffer cbor = needed <= sizeof storage ? small : (ta_buffer){malloc(needed), needed, 0};
    int good = cbor.data != NULL && value_cbor(value, &cbor) && print_cbor_result(options, (ta_bytes){cbor.data, cbor.length});
    if (cbor.data != storage) free(cbor.data);
    return good;
}

/* Reads into a buffer from malloc, again with the size a short one reports; NULL data when that fails. */
static ta_tinyscript_status read_settled(ta_tinyscript_invocation *invocation, ta_buffer *storage, ta_tinyscript_settled *settled)
{
    ta_tinyscript_status status = ta_tinyscript_read_settled(invocation, storage, settled);
    if (status == TA_TINYSCRIPT_LIMIT && storage->length != 0) {
        storage->capacity = storage->length;
        storage->data = malloc(storage->capacity);
        if (storage->data == NULL) return TA_TINYSCRIPT_LIMIT;
        status = ta_tinyscript_read_settled(invocation, storage, settled);
    }
    return status;
}

/* main's promise once its jobs ran (an async main's): a fulfilled primitive printed as a result is;
 * a rejection reported as an uncaught exception is, and one that never settles reported: both are
 * failures (RESULT_FAILED). Any other object is said, not printed. */
enum { RESULT_FAILED = 2 };

static int print_promise(const command *options, ta_tinyscript_invocation *invocation)
{
    ta_tinyscript_settled settled;
    ta_buffer storage = {0};
    ta_tinyscript_status status = read_settled(invocation, &storage, &settled);
    int outcome = 1;
    if (status == TA_TINYSCRIPT_INVALID) { /* No promise: a value the value table lacks. */
        fputs("tinyscript: main's result is not data: it holds a function, a symbol, a class instance's private "
              "element or a cycle\n", stderr);
        outcome = RESULT_FAILED;
    } else if (status == TA_TINYSCRIPT_UNSUPPORTED && settled.state == TA_TINYSCRIPT_PROMISE_FULFILLED) {
        /* A fulfilled value is printed through ta_tinyscript_read_result_cbor; one it refuses is not data. */
        fputs("tinyscript: main's promise fulfilled with a value that is not data: a function, a symbol, a class "
              "instance's private element or a cycle\n", stderr);
        outcome = RESULT_FAILED;
    }
    else if (settled.state == TA_TINYSCRIPT_PROMISE_PENDING && status == TA_TINYSCRIPT_OK) {
        fputs("tinyscript: main's promise did not settle\n", stderr);
        outcome = RESULT_FAILED;
    } else if (settled.state == TA_TINYSCRIPT_PROMISE_REJECTED &&
               (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_UNSUPPORTED)) {
        fputs("tinyscript: uncaught exception in main's promise", stderr);
        if (settled.reason_name.length || settled.reason_message.length) {
            fputs(": ", stderr);
            if (settled.reason_name.length) print_units(settled.reason_name);
            else fputs("Error", stderr);
            if (settled.reason_message.length) {
                fputs(": ", stderr);
                print_units(settled.reason_message);
            }
        } else if (status == TA_TINYSCRIPT_OK && settled.value.kind == TA_TINYSCRIPT_STRING_VALUE) {
            fputs(": ", stderr);
            print_units(settled.value.bytes);
        } else if (status == TA_TINYSCRIPT_OK && settled.value.kind == TA_TINYSCRIPT_NUMBER_VALUE) {
            fputs(": ", stderr);
            write_number(settled.value.number, stderr);
        }
        fputc('\n', stderr);
        outcome = RESULT_FAILED;
    } else if (status == TA_TINYSCRIPT_OK) outcome = print_value(options, settled.value);
    else outcome = 0;
    free(storage.data);
    return outcome;
}

static int print_result(const command *options, ta_tinyscript_invocation *invocation)
{
    ta_tinyscript_value value;
    ta_buffer storage = {0};
    ta_tinyscript_status status = ta_tinyscript_read_result(invocation, &storage, &value);
    if (status == TA_TINYSCRIPT_LIMIT && storage.length != 0) {
        storage.capacity = storage.length;
        storage.data = malloc(storage.capacity);
        if (storage.data == NULL) return 0;
        status = ta_tinyscript_read_result(invocation, &storage, &value);
    }
    /* An object: as the value table's CBOR, or a promise's settlement, or refused. */
    if (status == TA_TINYSCRIPT_UNSUPPORTED) {
        free(storage.data);
        ta_buffer cbor = {0}, scratch = {0};
        size_t size = 64 * 1024;
        do {
            free(cbor.data), free(scratch.data);
            cbor = (ta_buffer){malloc(size), size, 0};
            scratch = (ta_buffer){malloc(size), size, 0};
            status = cbor.data && scratch.data ? ta_tinyscript_read_result_cbor(invocation, scratch, &cbor) : TA_TINYSCRIPT_LIMIT;
            size *= 2;
        } while (status == TA_TINYSCRIPT_LIMIT && cbor.data && scratch.data && size <= ((size_t)1 << 31));
        free(scratch.data);
        int printed = status == TA_TINYSCRIPT_OK ? print_cbor_result(options, (ta_bytes){cbor.data, cbor.length}) :
            status == TA_TINYSCRIPT_UNSUPPORTED ? print_promise(options, invocation) : 0;
        free(cbor.data);
        return printed;
    }
    int good = status == TA_TINYSCRIPT_OK && print_value(options, value);
    free(storage.data);
    return good;
}

static int effect_value(ta_bytes method, double *number)
{
    if (ta_equal(method, text("clock.now"))) {
        struct timespec time;
        if (clock_gettime(CLOCK_REALTIME, &time) != 0) return 0;
        *number = (double)time.tv_sec * 1000 + (double)(time.tv_nsec / 1000000);
        return 1;
    }
    if (!ta_equal(method, text("random.next"))) return 0;
    FILE *entropy = fopen("/dev/urandom", "rb");
    if (entropy == NULL) return 0;
    uint64_t bits;
    int good = fread(&bits, 1, sizeof bits, entropy) == sizeof bits;
    fclose(entropy);
    if (!good) return 0;
    *number = (double)(bits >> 11) / 9007199254740992.0;
    return 1;
}

/* --locale-data DIR: the directory whose files answer intl.localeData, DIR/<tag>.json. */
static const char *locale_directory;

/* A JSON value, its first token read, written as CBOR into out: objects as maps, arrays, strings,
 * numbers, booleans and null. */
static int json_cbor(ta_json_reader *reader, ta_json_token token, ta_writer *out)
{
    static const uint8_t simple[] = {0xf4, 0xf5, TA_CBOR_NULL};
    switch (token.kind) {
        case TA_JSON_FALSE: case TA_JSON_TRUE: case TA_JSON_NULL:
            ta_write(out, (ta_bytes){&simple[token.kind - TA_JSON_FALSE], 1});
            return 1;
        case TA_JSON_NUMBER: {
            ta_wire_value number = {.kind = TA_WIRE_NUMBER};
            if (!ta_parse_number(token.text, TA_NUMBER_STRING, &number.number)) return 0;
            ta_wire_value_write(out, &number, NULL);
            return 1;
        }
        case TA_JSON_TEXT: {
            uint8_t *units = malloc(token.decoded_bytes + 1);
            ta_buffer utf8 = {malloc(token.decoded_bytes / 2 * 3 + 1), token.decoded_bytes / 2 * 3 + 1, 0};
            int good = units && utf8.data;
            if (good) {
                ta_json_unescape(&token, units);
                good = ta_string_utf8((ta_bytes){units, token.decoded_bytes}, &utf8);
            }
            if (good) {
                ta_cbor_head(out, TA_CBOR_TEXT, utf8.length);
                ta_write(out, (ta_bytes){utf8.data, utf8.length});
            }
            free(units);
            free(utf8.data);
            return good;
        }
        case TA_JSON_OBJECT: case TA_JSON_ARRAY: {
            /* The members into a buffer of their own, counted, then the head and the members. */
            int object = token.kind == TA_JSON_OBJECT;
            ta_buffer members = {malloc(reader->source.length + 16), reader->source.length + 16, 0};
            ta_writer inner = {&members, false};
            uint64_t count = 0;
            int good = members.data != NULL;
            ta_json_token next = ta_json_next(reader);
            while (good && next.kind != (object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY)) {
                if (count && (next.kind != TA_JSON_COMMA || (next = ta_json_next(reader)).kind == TA_JSON_INVALID)) { good = 0; break; }
                if (object) {
                    good = next.kind == TA_JSON_TEXT && json_cbor(reader, next, &inner) && ta_json_next(reader).kind == TA_JSON_COLON;
                    next = ta_json_next(reader);
                }
                good = good && json_cbor(reader, next, &inner);
                ++count;
                next = ta_json_next(reader);
            }
            if (good && !inner.failed) {
                ta_cbor_head(out, object ? TA_CBOR_MAP : TA_CBOR_ARRAY, count);
                ta_write(out, (ta_bytes){members.data, members.length});
            }
            free(members.data);
            return good && !inner.failed;
        }
        default: return 0;
    }
}

/* A JSON file as CBOR into writer: 1, or 0 when it is unreadable as JSON; -1 when it is missing. */
static int json_file_cbor(const char *path, ta_writer *writer)
{
    ta_tinyscript_bytes json = read_file(path);
    if (!json.data) return -1;
    /* The file's UTF-8 as the UTF-16LE the JSON reader reads. */
    ta_buffer units = {malloc(json.length * 2 + 2), json.length * 2 + 2, 0};
    int good = units.data != NULL;
    for (size_t i = 0; good && i < json.length;) {
        uint32_t point;
        if (!ta_source_point((ta_bytes){json.data, json.length}, &i, &point)) { good = 0; break; }
        ta_writer unit_writer = {&units, false};
        if (point >= 0x10000) {
            uint8_t pair[4] = {(uint8_t)(0xd800 + ((point - 0x10000) >> 10)), (uint8_t)((0xd800 + ((point - 0x10000) >> 10)) >> 8),
                               (uint8_t)(0xdc00 + ((point - 0x10000) & 0x3ff)), (uint8_t)((0xdc00 + ((point - 0x10000) & 0x3ff)) >> 8)};
            ta_write(&unit_writer, (ta_bytes){pair, 4});
        } else ta_write(&unit_writer, (ta_bytes){(const uint8_t[]){(uint8_t)point, (uint8_t)(point >> 8)}, 2});
    }
    ta_json_reader reader = {{units.data, units.length}, 0};
    good = good && json_cbor(&reader, ta_json_next(&reader), writer) && ta_json_next(&reader).kind == TA_JSON_END;
    free(units.data);
    free((void *)json.data);
    return good && !writer->failed;
}

/* intl.localeData's answer: DIR/<tag>.json as CBOR, the tag shortened a subtag at a time until a
 * file is found; null when none is, or without --locale-data. */
static int locale_data(ta_bytes tag, ta_buffer *output)
{
    ta_writer writer = {output, false};
    char path[4096];
    size_t length = tag.length;
    while (locale_directory && length) {
        snprintf(path, sizeof path, "%s/%.*s.json", locale_directory, (int)length, (const char *)tag.data);
        int found = json_file_cbor(path, &writer);
        if (found >= 0) return found;
        while (length && tag.data[length - 1] != '-') --length;
        if (length) --length;
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* --time-zone-data DIR: the directory whose files answer intl.timeZone, DIR/<name>.json
 * (DIR/America/New_York.json). */
static const char *time_zone_directory;

/* intl.timeZone's answer: the named zone's file as CBOR; null for the default zone, for a name
 * with no file, or without --time-zone-data. */
static int time_zone_data(ta_bytes name, ta_buffer *output)
{
    ta_writer writer = {output, false};
    char path[4096];
    int dots = 0;
    for (size_t i = 0; i + 1 < name.length; ++i) dots |= name.data[i] == '.' && name.data[i + 1] == '.';
    if (time_zone_directory && name.length && !dots) {
        snprintf(path, sizeof path, "%s/%.*s.json", time_zone_directory, (int)name.length, (const char *)name.data);
        int found = json_file_cbor(path, &writer);
        if (found >= 0) return found;
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* Host protocol version 2: a console.write notification is written out; a clock.now or random.next
 * request is answered with [2, id, value], an intl.localeData request with the locale's data, an
 * intl.timeZone request with the zone's rules, and
 * a console.write request (a tinyscript:host request() of it) with [2, id, null]. */
static int service_frame(ta_tinyscript_invocation *invocation, ta_bytes message)
{
    ta_wire_frame frame;
    uint64_t count;
    if (!ta_wire_read_frame(message, &frame)) return 0;
    ta_bytes arguments = frame.arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count)) return 0;
    /* console.write: the built-in's notification, or a tinyscript:host request of it, answered null. */
    if (ta_equal(frame.method, text("console.write"))) {
        ta_wire_value argument;
        if (count != 1 || !ta_wire_value_read(&arguments, &argument) || !output_effect(argument)) return 0;
        if (frame.kind == TA_WIRE_NOTIFICATION) return 1;
    }
    ta_wire_value value = {.kind = TA_WIRE_NULL};
    if (frame.kind != TA_WIRE_REQUEST) return 0;
    int zone = ta_equal(frame.method, text("intl.timeZone"));
    if (zone || ta_equal(frame.method, text("intl.localeData"))) {
        /* A locale's tag, or a time zone's name (null for the default zone). */
        ta_bytes tag = {0};
        if (count != 1) return 0;
        if (zone && arguments.length && arguments.data[0] == TA_CBOR_NULL) arguments.length = 0;
        else if (!ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &tag)) return 0;
        ta_buffer reply = {malloc(1 << 22), 1 << 22, 0};
        ta_writer writer = {&reply, false};
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, frame.id});
        int good = reply.data && !writer.failed && (zone ? time_zone_data(tag, &reply) : locale_data(tag, &reply)) &&
            ta_tinyscript_reply(invocation, (ta_bytes){reply.data, reply.length}) == TA_TINYSCRIPT_OK;
        free(reply.data);
        return good;
    }
    if (!ta_equal(frame.method, text("console.write"))) {
        value.kind = TA_WIRE_NUMBER;
        if (count != 0 || !effect_value(frame.method, &value.number)) return 0;
    }
    uint8_t bytes[TA_WIRE_REPLY_BYTES];
    ta_buffer output = {bytes, sizeof bytes, 0};
    ta_writer writer = {&output, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, frame.id});
    ta_wire_value_write(&writer, &value, NULL);
    return !writer.failed && ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length}) == TA_TINYSCRIPT_OK;
}

/* Writes UTF-16LE units to stderr as UTF-8. */
static int print_units(ta_bytes units)
{
    ta_buffer utf8 = {.capacity = units.length / 2 * 3};
    utf8.data = malloc(utf8.capacity);
    int good = (utf8.data != NULL || utf8.capacity == 0) && ta_string_utf8(units, &utf8) &&
        fwrite(utf8.data, 1, utf8.length, stderr) == utf8.length;
    free(utf8.data);
    return good;
}

/* "uncaught exception", then the error's name and message, a thrown string or number, and where it
 * was thrown when the image says. */
static int uncaught(ta_tinyscript_invocation *invocation)
{
    ta_tinyscript_exception exception;
    ta_buffer storage = {0};
    ta_tinyscript_status status = ta_tinyscript_read_exception(invocation, &storage, &exception);
    if (status == TA_TINYSCRIPT_LIMIT && storage.length != 0) {
        storage.capacity = storage.length;
        storage.data = malloc(storage.capacity);
        status = storage.data == NULL ? TA_TINYSCRIPT_LIMIT : ta_tinyscript_read_exception(invocation, &storage, &exception);
    }
    fputs("tinyscript: uncaught exception", stderr);
    if (status == TA_TINYSCRIPT_OK && (exception.name.length || exception.message.length)) {
        fputs(": ", stderr);
        if (exception.name.length) print_units(exception.name);
        else fputs("Error", stderr);
        if (exception.message.length) {
            fputs(": ", stderr);
            print_units(exception.message);
        }
    } else if (status == TA_TINYSCRIPT_OK) {
        ta_tinyscript_value value;
        ta_buffer result = {0};
        ta_tinyscript_status read = ta_tinyscript_read_result(invocation, &result, &value);
        if (read == TA_TINYSCRIPT_LIMIT && result.length != 0) {
            result.capacity = result.length;
            result.data = malloc(result.capacity);
            read = result.data == NULL ? TA_TINYSCRIPT_LIMIT : ta_tinyscript_read_result(invocation, &result, &value);
        }
        if (read == TA_TINYSCRIPT_OK && value.kind == TA_TINYSCRIPT_STRING_VALUE) {
            fputs(": ", stderr);
            print_units(value.bytes);
        } else if (read == TA_TINYSCRIPT_OK && value.kind == TA_TINYSCRIPT_NUMBER_VALUE) {
            fputs(": ", stderr);
            write_number(value.number, stderr);
        }
        free(result.data);
    }
    fputc('\n', stderr);
    if (status == TA_TINYSCRIPT_OK && exception.line != 0)
        fprintf(stderr, "    at %.*s:%" PRIu32 ":%" PRIu32 "\n", (int)exception.file.length,
                (const char *)exception.file.data, exception.line, exception.column);
    free(storage.data);
    return 1;
}

typedef struct {
    const ta_tinyscript_module *module;
    ta_tinyscript_executor *executor;
} program_run;

/* Runs the realm's current call to its end, answering its effects; DONE, or the status it stopped at. */
static ta_tinyscript_status run_call(ta_tinyscript_invocation *invocation, uint64_t *remaining, ta_tinyscript_outcome *outcome)
{
    for (;;) {
        ta_tinyscript_status status = ta_tinyscript_run(invocation, *remaining, outcome);
        *remaining -= outcome->instructions;
        if (status == TA_TINYSCRIPT_DONE || (status != TA_TINYSCRIPT_EFFECT && status != TA_TINYSCRIPT_NOTIFY) ||
            !service_frame(invocation, outcome->message)) return status;
    }
}

/* --global: the module's export called and run, its result bound as the realm's global by name
 * (slot 0 the name, slot 1 the value), then the Script's main called. */
static int bind_host_global(const command *options, ta_tinyscript_invocation *invocation, uint64_t *remaining)
{
    host_global global;
    if (!host_global_parts(options->global, &global)) return 0;
    uint8_t *units = malloc(2 * global.name.length);
    if (!units) return 0;
    for (size_t i = 0; i < global.name.length; ++i) units[2 * i] = global.name.data[i], units[2 * i + 1] = 0;
    ta_tinyscript_outcome outcome = {0};
    const ta_tinyscript_value name = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 2 * global.name.length}};
    int bound = ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){global.export_name, NULL, 0}) == TA_TINYSCRIPT_OK &&
        run_call(invocation, remaining, &outcome) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(invocation, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(invocation, 0, &name) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(invocation, 0, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){text("main"), NULL, 0}) == TA_TINYSCRIPT_OK;
    free(units);
    return bound;
}

static int run_program(const command *options, const program_run *run)
{
    const ta_tinyscript_module *module = run->module;
    uint32_t count = (uint32_t)(options->argument_count - options->first_argument);
    ta_bytes *arguments = count == 0 ? NULL : calloc(count, sizeof *arguments);
    if (count != 0 && arguments == NULL) return message("could not allocate invocation arguments");
    for (uint32_t index = 0; index < count; ++index)
        arguments[index] = text(options->arguments[(size_t)options->first_argument + index]);
    /* The program's heap grows from the executor's allocator up to the cap: the machine's memory, or
     * --max-memory (d-no-arbitrary-limits). */
    void *workspace = NULL;
    size_t cap = options->max_memory ? options->max_memory : machine_memory();
    ta_tinyscript_invoke_request request = {
        .name = text("main"), .workspace = {NULL, cap, 0},
        .cli_arguments = arguments, .cli_argument_count = count,
        .input = count == 0 ? (ta_bytes){0} : arguments[0], .executor = run->executor,
        .host_protocol = 2,
    };
    ta_tinyscript_invocation *invocation = NULL;
    /* With --global, a realm with the slots the binding takes, whose calls the CLI makes itself. */
    ta_tinyscript_status status = options->global ? (count ? TA_TINYSCRIPT_INVALID :
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.module = module, .workspace = {NULL, cap, 0}, .slot_count = 2,
            .executor = run->executor, .host_protocol = 2}, &invocation)) :
        ta_tinyscript_start_program(module, &request, &invocation);
    if (status != TA_TINYSCRIPT_OK) {
        free(workspace);
        free(arguments);
        return message("could not start the program");
    }
    /* The CLI runs a single program. These pages are first touched by an
     * actual structured request. Embedders supply their own transport. */
    static uint8_t packet[64 * 1024], traversal[64 * 1024];
    if (ta_tinyscript_set_host_buffers(invocation, (ta_buffer){packet, sizeof packet, 0},
        (ta_buffer){traversal, sizeof traversal, 0}) != TA_TINYSCRIPT_OK) {
        ta_tinyscript_close_realm(invocation);
        free(workspace);
        free(arguments);
        return message("could not initialize host transport");
    }
    uint64_t remaining = UINT64_C(1000000000);
    if (options->global && !bind_host_global(options, invocation, &remaining)) {
        ta_tinyscript_close_realm(invocation);
        free(workspace);
        free(arguments);
        return message("could not bind the --global");
    }
    ta_tinyscript_outcome outcome = {0};
    for (;;) {
        status = ta_tinyscript_run(invocation, remaining, &outcome);
        remaining -= outcome.instructions;
        if (status == TA_TINYSCRIPT_DONE) {
            int printed = outcome.has_result ? print_result(options, invocation) : 1;
            if (printed == RESULT_FAILED) {
                ta_tinyscript_close_realm(invocation);
                free(workspace);
                free(arguments);
                return 1;
            }
            if (!printed) status = TA_TINYSCRIPT_TRAP;
            break;
        }
        if ((status != TA_TINYSCRIPT_EFFECT && status != TA_TINYSCRIPT_NOTIFY) ||
            !service_frame(invocation, outcome.message)) break;
    }
    if (status == TA_TINYSCRIPT_THROWN) {
        int code = uncaught(invocation);
        ta_tinyscript_close_realm(invocation);
        free(workspace);
        free(arguments);
        return code;
    }
    if (status == TA_TINYSCRIPT_UNSUPPORTED && outcome.message.length) {
        /* The reason is borrowed from the invocation, which the workspace holds. */
        fprintf(stderr, "tinyscript: unsupported runtime operation: %.*s\n", (int)outcome.message.length,
                (const char *)outcome.message.data);
        ta_tinyscript_close_realm(invocation);
        free(workspace);
        free(arguments);
        return 1;
    }
    ta_tinyscript_close_realm(invocation);
    free(workspace);
    free(arguments);
    if (status == TA_TINYSCRIPT_DONE) return 0;
    if (status == TA_TINYSCRIPT_YIELD) return message("instruction budget exhausted");
    if (status == TA_TINYSCRIPT_LIMIT) return message("execution resource limit exceeded");
    if (status == TA_TINYSCRIPT_UNSUPPORTED) return message("unsupported runtime operation");
    return message("execution trapped or output failed");
}

/* The CLI's executor compiles at run time (the tinyscript:compiler import, the library image) into a
 * cache from malloc, bounded by COMPILE_CACHE_BYTES. */
static void *cli_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    (void)align; /* At most 8, which malloc gives. */
    return malloc(size);
}

static void cli_release(void *context, void *pointer, size_t size)
{
    (void)context;
    (void)size;
    free(pointer);
}

static int execute(const command *options, const ta_tinyscript_module *module)
{
    void *storage = malloc(EXECUTOR_BYTES);
    ta_tinyscript_executor *executor = NULL;
    if (!storage || ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){
            .workspace = {storage, EXECUTOR_BYTES, 0}, .allocator = {NULL, cli_allocate, cli_release},
            .compile_cache_bytes = COMPILE_CACHE_BYTES}, &executor) != TA_TINYSCRIPT_OK) {
        free(storage);
        return message("could not open the executor");
    }
    int code = run_program(options, &(program_run){module, executor});
    ta_tinyscript_close_executor(executor);
    free(storage);
    return code;
}

/* A module compiled for an external WebAssembly host runs here as the runtime prepares it. Its image
 * differs from the module by a few sections' heads; NULL for any other image. */
static uint8_t *runtime_image(ta_tinyscript_bytes *image)
{
    size_t size = image->length + 4096;
    uint8_t *converted = malloc(size), *scratch = malloc(size);
    ta_tinyscript_buffer output = {converted, size, 0};
    ta_tinyscript_runtime_image_request request = {*image, {scratch, size, 0}};
    int ok = converted && scratch && ta_tinyscript_runtime_image(&request, &output) == TA_TINYSCRIPT_OK;
    free(scratch);
    if (!ok) {
        free(converted);
        return NULL;
    }
    *image = (ta_tinyscript_bytes){converted, output.length};
    return converted;
}

static int process_image(const command *options, ta_tinyscript_bytes image, int disassemble)
{
    uint8_t *converted = runtime_image(&image);
    /* The image heap: about 260 KB while it is built for a standalone module, which builds every family. */
    size_t size = image.length * 32 + 131072 + 262144;
    void *workspace = malloc(size);
    ta_tinyscript_prepare_request request = {image, {workspace, size, 0}};
    ta_tinyscript_prepare_result result = {0};
    ta_tinyscript_status status = ta_tinyscript_prepare(&request, &result);
    if (status != TA_TINYSCRIPT_OK) {
        if (result.diagnostic.message != NULL)
            fprintf(stderr, "tinyscript: image byte %u: %s\n", result.diagnostic.offset, result.diagnostic.message);
        free(workspace);
        free(converted);
        return 1;
    }
    int code;
    if (disassemble) {
        ta_tinyscript_buffer output = {malloc(size), size, 0};
        status = ta_tinyscript_disassemble(result.module, &output);
        code = status == TA_TINYSCRIPT_OK && print_text((ta_tinyscript_bytes){output.data, output.length}) ?
            0 : message("could not disassemble image");
        free(output.data);
    } else {
        code = execute(options, result.module);
    }
    free(workspace);
    free(converted);
    return code;
}

static int parse_target(const char *name, uint32_t *out)
{
    if (strcmp(name, "default") == 0) { *out = TA_TINYSCRIPT_TARGET_DEFAULT; return 1; }
    if (strcmp(name, "bytecode") == 0) { *out = TA_TINYSCRIPT_TARGET_BYTECODE; return 1; }
    if (strcmp(name, "wasm") == 0) { *out = TA_TINYSCRIPT_TARGET_WASM; return 1; }
    if (strcmp(name, "wasm-host") == 0) { *out = TA_TINYSCRIPT_TARGET_WASM_HOST; return 1; }
    return 0;
}

static void help(void)
{
    puts("Usage: tinyscript run [--script [--global NAME=FILE#EXPORT]] [--target default|bytecode|wasm|wasm-host] [--raw] [--flat] [--max-memory N] [--locale-data DIR] [--time-zone-data DIR] <file|directory|image.wasm> [-- args...]\n"
         "       tinyscript compile [-g] [--script [--global NAME=FILE#EXPORT]] [--target default|bytecode|wasm|wasm-host] [--max-memory N] [--entrypoint file] [--out path] [--link tinyscript-runtime.wasm] <file|directory>\n"
         "       tinyscript disassemble <image.wasm>\n"
         "       tinyscript help\n"
         "\n"
         "run prints main's result as JSON; --raw prints a string result as its text, --flat one\n"
         "path = value line per leaf (with --raw, strings as their text). A compile that runs out of its workspace\n"
         "or image buffer compiles again with it doubled, up to --max-memory (bytes, or with K, M or G; the default\n"
         "is the machine's memory). --global binds the realm's global NAME to what the module FILE's EXPORT returns,\n"
         "called before the Script runs; FILE is read as the Script's imports are, and the Script gets no arguments.\n"
         "A compile with --global exports EXPORT beside the Script's main, for its host to call before main.\n"
         "--link, with --target wasm-host, writes one module: the program and tinyscript-runtime.wasm merged.\n"
         "--locale-data answers Intl's requests for a locale other than en with DIR/<tag>.json (tools/intl-locale-data.mjs\n"
         "writes them); without it, every locale but en formats as en. --time-zone-data answers its requests for a\n"
         "named time zone with DIR/<name>.json (tools/intl-time-zone-data.mjs writes them); without it, only UTC and\n"
         "offsets such as +01:00 are time zones.");
}

static int parse_command(command *options, int compiling)
{
    options->first_argument = options->argument_count;
    for (int index = 2; index < options->argument_count; ++index) {
        const char *argument = options->arguments[index];
        if (!compiling && strcmp(argument, "--") == 0) {
            options->first_argument = index + 1;
            break;
        }
        if (compiling && strcmp(argument, "-g") == 0) options->debug = 1;
        else if (strcmp(argument, "--script") == 0) options->script = 1;
        else if (strcmp(argument, "--target") == 0 && index + 1 < options->argument_count) {
            if (!parse_target(options->arguments[++index], &options->target)) return 0;
        }
        else if (strncmp(argument, "--target=", 9) == 0) {
            if (!parse_target(argument + 9, &options->target)) return 0;
        }
        else if (!compiling && strcmp(argument, "--raw") == 0) options->raw = 1;
        else if (!compiling && strcmp(argument, "--flat") == 0) options->flat = 1;
        else if (!compiling && strcmp(argument, "--locale-data") == 0 && index + 1 < options->argument_count)
            locale_directory = options->arguments[++index];
        else if (!compiling && strcmp(argument, "--time-zone-data") == 0 && index + 1 < options->argument_count)
            time_zone_directory = options->arguments[++index];
        else if (strcmp(argument, "--global") == 0 && index + 1 < options->argument_count && !options->global)
            options->global = options->arguments[++index];
        else if (strcmp(argument, "--max-memory") == 0 && index + 1 < options->argument_count) {
            char *end = NULL;
            unsigned long long amount = strtoull(options->arguments[++index], &end, 10);
            unsigned shift = *end == 'G' ? 30 : *end == 'M' ? 20 : *end == 'K' ? 10 : 0;
            if (end == options->arguments[index] || (shift && end[1] != '\0') || (!shift && *end != '\0') || amount == 0) return 0;
            options->max_memory = (size_t)amount << shift;
        }
        else if (compiling && strcmp(argument, "--entrypoint") == 0 && index + 1 < options->argument_count)
            options->entry = options->arguments[++index];
        else if (compiling && strcmp(argument, "--out") == 0 && index + 1 < options->argument_count)
            options->output = options->arguments[++index];
        else if (compiling && strcmp(argument, "--link") == 0 && index + 1 < options->argument_count)
            options->link = options->arguments[++index];
        else if (argument[0] == '-' || options->path != NULL) return 0;
        else options->path = argument;
    }
    /* A --global's module and the Script beside it: only a Script entry takes one. */
    host_global parts;
    if (options->global && (!options->script || !host_global_parts(options->global, &parts))) return 0;
    if (options->link && options->target != TA_TINYSCRIPT_TARGET_WASM_HOST) return 0;
    return options->path != NULL;
}

int main(int count, char **arguments)
{
    if (count < 2 || strcmp(arguments[1], "help") == 0 || strcmp(arguments[1], "--help") == 0) {
        help();
        return 0;
    }
    int compiling = strcmp(arguments[1], "compile") == 0;
    int disassemble = strcmp(arguments[1], "disassemble") == 0;
    if (!compiling && !disassemble && strcmp(arguments[1], "run") != 0)
        return message("unknown command; use tinyscript help");
    command options = {.argument_count = count, .arguments = arguments};
    if (!parse_command(&options, compiling)) return message("invalid arguments; use tinyscript help");
    const char *entry = NULL;
    ta_tinyscript_bytes image = !compiling && (disassemble || suffix(options.path, ".wasm")) ?
        read_file(options.path) : compile(&options, &entry);
    if (image.data == NULL) return 1;
    int result;
    if (compiling && options.link && !link_runtime(options.link, &image)) {
        free((void *)image.data);
        return message("cannot link the module with the runtime");
    }
    if (compiling) {
        char *path = output_path(&options, entry);
        result = path != NULL ? write_image(image, path) : message("cannot construct output path");
        free(path);
    } else {
        result = process_image(&options, image, disassemble);
    }
    free((void *)image.data);
    return result;
}
