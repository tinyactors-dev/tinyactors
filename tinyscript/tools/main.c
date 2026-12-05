#define _XOPEN_SOURCE 700 /* POSIX 2008 with realpath */
#include "tinyscript.h"
#include "wire.h"
#include "bigint.h"
#include "number.h"

#include <errno.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

enum {
    SOURCE_LIMIT = 256,
    COMPILE_BYTES = 16 * 1024 * 1024,
    ARTIFACT_BYTES = 2 * 1024 * 1024,
    INVOCATION_BYTES = 512 * 1024,
    EXECUTOR_BYTES = 384 * 1024,
};
static const size_t COMPILE_CACHE_BYTES = (size_t)32 << 20;

typedef struct {
    ta_tinyscript_source sources[SOURCE_LIMIT];
    char *root;
    uint32_t count;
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
    int script; /* Compile the entry as a Script (ECMA-262 16.1), not as a module. */
} command;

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
        if (end >= 0 && (unsigned long)end <= ARTIFACT_BYTES && fseek(file, 0, SEEK_SET) == 0) {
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
    if (set->count == SOURCE_LIMIT) return TA_TINYSCRIPT_LIMIT;
    char *copy = strndup((const char *)name.data, name.length);
    if (copy == NULL) return TA_TINYSCRIPT_LIMIT;
    if (!suffix(copy, ".js") && !suffix(copy, ".ts") && !suffix(copy, ".json")) {
        free(copy);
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

static void free_sources(source_set *set)
{
    for (uint32_t index = 0; index < set->count; ++index) {
        free((void *)set->sources[index].name.data);
        free((void *)set->sources[index].text.data);
    }
    free(set->unreadable);
    free(set->root);
}

/* The sources' root for an entry file: the folder of the nearest package.json at or above the entry's
 * folder, whose imports field the compiler reads for # specifiers (d-subpath-imports), else the entry's
 * folder. *entry becomes the entry's name below the root. */
static char *source_root(const char *path, const char **entry)
{
    char *full = realpath(path, NULL);
    if (full == NULL) return NULL;
    char *slash = strrchr(full, '/');
    size_t folder = slash != NULL ? (size_t)(slash - full) : 0;
    for (size_t at = folder;;) {
        char *candidate = malloc(at + sizeof "/package.json");
        if (candidate == NULL) break;
        memcpy(candidate, full, at);
        memcpy(candidate + at, "/package.json", sizeof "/package.json");
        struct stat status;
        int found = stat(candidate, &status) == 0 && S_ISREG(status.st_mode);
        free(candidate);
        if (found) { folder = at; break; }
        if (at == 0) break;
        while (at != 0 && full[at - 1] != '/') --at;
        if (at != 0) --at;
    }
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

static ta_tinyscript_bytes compile(const command *options, const char **entry)
{
    source_set set = {0};
    if (!source_input(options, &set, entry)) {
        free_sources(&set);
        message("could not read source files");
        return (ta_tinyscript_bytes){0};
    }
    void *workspace = malloc(COMPILE_BYTES);
    void *output = malloc(ARTIFACT_BYTES);
    /* A Script is the program's main entry: the CLI starts it as it starts a module's main. */
    const ta_tinyscript_script script = {.source = 0, .export_name = text("main")};
    ta_tinyscript_compile_request request = {
        .sources = set.sources, .source_count = set.count, .debug = options->debug,
        .workspace = {workspace, COMPILE_BYTES, 0}, .resolve = load_source, .resolve_context = &set,
        .scripts = options->script ? &script : NULL, .script_count = options->script ? 1 : 0,
    };
    ta_tinyscript_compile_result result = {.image = {output, ARTIFACT_BYTES, 0}};
    ta_tinyscript_status status = workspace == NULL || output == NULL ? TA_TINYSCRIPT_LIMIT :
        ta_tinyscript_compile(&request, &result);
    if (status != TA_TINYSCRIPT_OK) {
        const ta_tinyscript_diagnostic diagnostic = result.diagnostic;
        if (diagnostic.source < set.count && diagnostic.message != NULL) {
            ta_tinyscript_source source = set.sources[diagnostic.source];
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
            fprintf(stderr, "tinyscript: library source %u, offset %u: %s%s\n", (unsigned)diagnostic.source,
                    (unsigned)diagnostic.offset, kind, diagnostic.message);
        } else message("could not compile within the supported profile and workspace");
        free(output);
        output = NULL;
    }
    free(workspace);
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

/* A primitive as the CLI prints it, on a line of its own; undefined prints nothing. */
static int print_value(ta_tinyscript_value value)
{
    int good = 1;
        switch (value.kind) {
            case TA_TINYSCRIPT_STRING_VALUE: {
                size_t units = value.bytes.length / 2;
                if (units > SIZE_MAX / 3) { good = 0; break; }
                ta_buffer utf8 = {.capacity = units * 3};
                utf8.data = malloc(utf8.capacity);
                good = (utf8.data != NULL || utf8.capacity == 0) && ta_string_utf8(value.bytes, &utf8) &&
                    print_text((ta_bytes){utf8.data, utf8.length}) && putchar('\n') != EOF;
                free(utf8.data);
                break;
            }
            case TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE: case TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE:
                good = output_effect((ta_wire_value){.bytes = value.bytes, .kind =
                    value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE ? TA_WIRE_BIGINT_NEGATIVE : TA_WIRE_BIGINT_POSITIVE});
                break;
            case TA_TINYSCRIPT_I64_VALUE: {
                uint64_t bits = 0;
                for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)value.bytes.data[i] << (8 * i);
                int negative = (int)(bits >> 63);
                good = printf("%s%" PRIu64 "\n", negative ? "-" : "", negative ? 0 - bits : bits) >= 0;
                break;
            }
            case TA_TINYSCRIPT_NULL_VALUE: good = puts("null") != EOF; break;
            case TA_TINYSCRIPT_UNDEFINED_VALUE: break;
            default: good = print_number(value.number); break;
        }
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

static int print_promise(ta_tinyscript_invocation *invocation)
{
    ta_tinyscript_settled settled;
    ta_buffer storage = {0};
    ta_tinyscript_status status = read_settled(invocation, &storage, &settled);
    int outcome = 1;
    if (status == TA_TINYSCRIPT_INVALID || (status == TA_TINYSCRIPT_UNSUPPORTED && settled.state == TA_TINYSCRIPT_PROMISE_FULFILLED))
        outcome = fputs("tinyscript: main returned an object; the CLI prints only primitive results\n", stderr) != EOF;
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
    } else if (status == TA_TINYSCRIPT_OK) outcome = print_value(settled.value);
    else outcome = 0;
    free(storage.data);
    return outcome;
}

static int print_result(ta_tinyscript_invocation *invocation)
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
    /* An object: a promise's settlement, or said. */
    if (status == TA_TINYSCRIPT_UNSUPPORTED) {
        free(storage.data);
        return print_promise(invocation);
    }
    int good = status == TA_TINYSCRIPT_OK && print_value(value);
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

static int service_effect(ta_tinyscript_invocation *invocation, ta_bytes message)
{
    ta_wire_request request;
    if (!ta_wire_read_request(message, &request)) return 0;
    ta_wire_reply reply = {.id = request.id};
    if (ta_equal(request.method, text("console.write"))) {
        if (request.argument_count != 1 || !output_effect(request.argument)) return 0;
        reply.value.kind = TA_WIRE_NULL;
    } else {
        if (request.argument_count != 0 || !effect_value(request.method, &reply.value.number)) return 0;
        reply.value.kind = TA_WIRE_NUMBER;
    }
    uint8_t bytes[TA_WIRE_REPLY_BYTES];
    ta_buffer output = {bytes, sizeof bytes, 0};
    return ta_wire_write_reply(&output, &reply) &&
        ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length}) == TA_TINYSCRIPT_OK;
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
    size_t image_length;
    ta_tinyscript_executor *executor;
} program_run;

static int run_program(const command *options, const program_run *run)
{
    const ta_tinyscript_module *module = run->module;
    size_t image_length = run->image_length;
    uint32_t count = (uint32_t)(options->argument_count - options->first_argument);
    ta_bytes *arguments = count == 0 ? NULL : calloc(count, sizeof *arguments);
    if (count != 0 && arguments == NULL) return message("could not allocate invocation arguments");
    size_t bytes = INVOCATION_BYTES + image_length;
    for (uint32_t index = 0; index < count; ++index) {
        arguments[index] = text(options->arguments[(size_t)options->first_argument + index]);
        if (arguments[index].length > SIZE_MAX - bytes) {
            free(arguments);
            return message("invocation arguments exceed addressable memory");
        }
        bytes += arguments[index].length;
    }
    void *workspace = malloc(bytes);
    ta_tinyscript_invoke_request request = {
        .name = text("main"), .workspace = {workspace, bytes, 0},
        .cli_arguments = arguments, .cli_argument_count = count,
        .input = count == 0 ? (ta_bytes){0} : arguments[0], .executor = run->executor,
    };
    ta_tinyscript_invocation *invocation = NULL;
    ta_tinyscript_status status = ta_tinyscript_start_program(module, &request, &invocation);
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
    ta_tinyscript_outcome outcome = {0};
    for (;;) {
        status = ta_tinyscript_run(invocation, remaining, &outcome);
        remaining -= outcome.instructions;
        if (status == TA_TINYSCRIPT_DONE) {
            int printed = outcome.has_result ? print_result(invocation) : 1;
            if (printed == RESULT_FAILED) {
                ta_tinyscript_close_realm(invocation);
                free(workspace);
                free(arguments);
                return 1;
            }
            if (!printed) status = TA_TINYSCRIPT_TRAP;
            break;
        }
        if (status != TA_TINYSCRIPT_EFFECT || !service_effect(invocation, outcome.message)) break;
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

static int execute(const command *options, const ta_tinyscript_module *module, size_t image_length)
{
    void *storage = malloc(EXECUTOR_BYTES);
    ta_tinyscript_executor *executor = NULL;
    if (!storage || ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){
            .workspace = {storage, EXECUTOR_BYTES, 0}, .allocator = {NULL, cli_allocate, cli_release},
            .compile_cache_bytes = COMPILE_CACHE_BYTES}, &executor) != TA_TINYSCRIPT_OK) {
        free(storage);
        return message("could not open the executor");
    }
    int code = run_program(options, &(program_run){module, image_length, executor});
    ta_tinyscript_close_executor(executor);
    free(storage);
    return code;
}

static int process_image(const command *options, ta_tinyscript_bytes image, int disassemble)
{
    size_t size = image.length * 32 + 131072 + 98304; /* The image heap: about 80 KB while it is built. */
    void *workspace = malloc(size);
    ta_tinyscript_prepare_request request = {image, {workspace, size, 0}};
    ta_tinyscript_prepare_result result = {0};
    ta_tinyscript_status status = ta_tinyscript_prepare(&request, &result);
    if (status != TA_TINYSCRIPT_OK) {
        if (result.diagnostic.message != NULL)
            fprintf(stderr, "tinyscript: image byte %u: %s\n", result.diagnostic.offset, result.diagnostic.message);
        free(workspace);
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
        code = execute(options, result.module, image.length);
    }
    free(workspace);
    return code;
}

static void help(void)
{
    puts("Usage: tinyscript run [--script] <file|directory|image.wasm> [-- args...]\n"
         "       tinyscript compile [-g] [--script] [--entrypoint file] [--out path] <file|directory>\n"
         "       tinyscript disassemble <image.wasm>\n"
         "       tinyscript help");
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
        else if (compiling && strcmp(argument, "--entrypoint") == 0 && index + 1 < options->argument_count)
            options->entry = options->arguments[++index];
        else if (compiling && strcmp(argument, "--out") == 0 && index + 1 < options->argument_count)
            options->output = options->arguments[++index];
        else if (argument[0] == '-' || options->path != NULL) return 0;
        else options->path = argument;
    }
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
