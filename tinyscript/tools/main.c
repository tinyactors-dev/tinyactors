#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

enum {
    SOURCE_LIMIT = 256,
    COMPILE_BYTES = 16 * 1024 * 1024,
    ARTIFACT_BYTES = 2 * 1024 * 1024,
    INVOCATION_BYTES = 512 * 1024,
};

typedef struct {
    ta_tinyscript_source sources[SOURCE_LIMIT];
    char *names[SOURCE_LIMIT];
    uint32_t count;
} source_set;

typedef struct {
    const char *path;
    const char *entry;
    const char *output;
    int first_argument;
    int argument_count;
    char **arguments;
    uint32_t debug;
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

static int add_source(source_set *set, const char *root, const char *name)
{
    if (set->count == SOURCE_LIMIT) return 0;
    char *path = join_path(root, name, "/");
    char *copy = strdup(name);
    if (path == NULL || copy == NULL) {
        free(path);
        free(copy);
        return 0;
    }
    ta_tinyscript_bytes source = read_file(path);
    free(path);
    if (source.data == NULL) {
        free(copy);
        return 0;
    }
    uint32_t index = set->count++;
    set->names[index] = copy;
    set->sources[index] = (ta_tinyscript_source){text(copy), source};
    return 1;
}

static void free_sources(source_set *set)
{
    for (uint32_t index = 0; index < set->count; ++index) {
        free(set->names[index]);
        free((void *)set->sources[index].text.data);
    }
}

static int collect_folder(source_set *set, const char *root, const char *entry)
{
    char *folders[SOURCE_LIMIT] = {strdup("")};
    uint32_t pending = 1;
    int good = folders[0] != NULL;
    while (good && pending != 0) {
        char *relative = folders[--pending];
        char *path = join_path(root, relative, "/");
        DIR *folder = path != NULL ? opendir(path) : NULL;
        if (folder == NULL) good = 0;
        struct dirent *item;
        while (good && (item = readdir(folder)) != NULL) {
            if (item->d_name[0] == '.' || strcmp(item->d_name, "node_modules") == 0 ||
                strcmp(item->d_name, "build") == 0) continue;
            char *name = join_path(relative, item->d_name, relative[0] ? "/" : "");
            char *full = name != NULL ? join_path(root, name, "/") : NULL;
            struct stat status;
            if (full == NULL || lstat(full, &status) != 0) good = 0;
            else if (S_ISDIR(status.st_mode)) {
                if (pending == SOURCE_LIMIT) good = 0;
                else {
                    folders[pending++] = name;
                    name = NULL;
                }
            } else if (S_ISREG(status.st_mode) && strcmp(name, entry) != 0 &&
                       !suffix(name, ".d.ts") && (suffix(name, ".js") || suffix(name, ".ts"))) {
                good = add_source(set, root, name);
            }
            free(name);
            free(full);
        }
        if (folder != NULL) closedir(folder);
        free(relative);
        free(path);
    }
    while (pending != 0) free(folders[--pending]);
    return good;
}

static int compare_sources(const void *left, const void *right)
{
    const ta_tinyscript_source *a = left;
    const ta_tinyscript_source *b = right;
    return strcmp((const char *)a->name.data, (const char *)b->name.data);
}

static char *source_root(const char *path, const char **entry)
{
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        *entry = path;
        return strdup(".");
    }
    *entry = slash + 1;
    return slash == path ? strdup("/") : strndup(path, (size_t)(slash - path));
}

static int source_input(const command *options, source_set *set, const char **entry)
{
    int directory = is_directory(options->path);
    char *root;
    if (directory) {
        root = strdup(options->path);
        *entry = options->entry;
        if (*entry == NULL) {
            char *candidate = join_path(options->path, "index.ts", "/");
            if (candidate == NULL) { free(root); return 0; }
            FILE *file = fopen(candidate, "rb");
            *entry = file != NULL ? "index.ts" : "index.js";
            if (file != NULL) fclose(file);
            free(candidate);
        }
    } else {
        if (options->entry != NULL) return 0;
        root = source_root(options->path, entry);
    }
    int good = root != NULL && add_source(set, root, *entry);
    if (good && directory) {
        good = collect_folder(set, root, *entry);
        if (good && set->count > 1)
            qsort(set->sources + 1, set->count - 1, sizeof set->sources[0], compare_sources);
    }
    free(root);
    return good;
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
    ta_tinyscript_compile_request request = {
        set.sources, set.count, 0, options->debug, {workspace, COMPILE_BYTES, 0},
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
            fprintf(stderr, "tinyscript: %s:%zu:%zu: %s\n",
                    (const char *)source.name.data, line, column, diagnostic.message);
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

static int output_effect(const command *options, const ta_tinyscript_outcome *effect)
{
    if (effect->effect_kind == TA_TINYSCRIPT_LOG_NUMBER)
        return printf("%.17g\n", effect->number) >= 0;
    if (effect->effect_kind == TA_TINYSCRIPT_LOG_TEXT)
        return print_text(effect->text) && putchar('\n') != EOF;
    for (int index = options->first_argument; index < options->argument_count; ++index) {
        if (index != options->first_argument && !print_text(effect->text)) return 0;
        if (fputs(options->arguments[index], stdout) == EOF) return 0;
    }
    return putchar('\n') != EOF;
}

static int reply_value(ta_tinyscript_invocation *invocation, const ta_tinyscript_outcome *effect)
{
    double number;
    if (effect->effect_kind == TA_TINYSCRIPT_CLOCK_NOW) {
        struct timespec time;
        if (clock_gettime(CLOCK_REALTIME, &time) != 0) return 0;
        number = (double)time.tv_sec * 1000 + (double)(time.tv_nsec / 1000000);
    } else {
        FILE *entropy = fopen("/dev/urandom", "rb");
        if (entropy == NULL) return 0;
        uint64_t bits;
        int good = fread(&bits, 1, sizeof bits, entropy) == sizeof bits;
        fclose(entropy);
        if (!good) return 0;
        number = (double)(bits >> 11) / 9007199254740992.0;
    }
    return ta_tinyscript_reply(invocation, effect->request, number) == TA_TINYSCRIPT_OK;
}

static int service_effect(const command *options, ta_tinyscript_invocation *invocation,
                          const ta_tinyscript_outcome *effect)
{
    if (effect->effect_kind == TA_TINYSCRIPT_CLOCK_NOW ||
        effect->effect_kind == TA_TINYSCRIPT_RANDOM_NEXT)
        return reply_value(invocation, effect);
    return output_effect(options, effect) && ta_tinyscript_ack(invocation) == TA_TINYSCRIPT_OK;
}

static int execute(const command *options, const ta_tinyscript_module *module)
{
    void *workspace = malloc(INVOCATION_BYTES);
    ta_tinyscript_invoke_request request = {
        .name = text("main"), .workspace = {workspace, INVOCATION_BYTES, 0},
    };
    if (options->first_argument < options->argument_count)
        request.input = text(options->arguments[options->first_argument]);
    ta_tinyscript_invocation *invocation = NULL;
    ta_tinyscript_status status = ta_tinyscript_invoke(module, &request, &invocation);
    if (status != TA_TINYSCRIPT_OK) {
        free(workspace);
        return message("image has no callable main export");
    }
    uint64_t remaining = UINT64_C(1000000000);
    for (;;) {
        ta_tinyscript_outcome outcome;
        status = ta_tinyscript_run(invocation, remaining, &outcome);
        remaining -= outcome.instructions;
        if (status == TA_TINYSCRIPT_DONE) {
            if (outcome.has_result) printf("%.17g\n", outcome.number);
            break;
        }
        if (status != TA_TINYSCRIPT_EFFECT || !service_effect(options, invocation, &outcome)) break;
    }
    free(workspace);
    if (status == TA_TINYSCRIPT_DONE) return 0;
    if (status == TA_TINYSCRIPT_YIELD) return message("instruction budget exhausted");
    return message("execution trapped or output failed");
}

static int process_image(const command *options, ta_tinyscript_bytes image, int disassemble)
{
    size_t size = image.length * 32 + 131072;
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
        code = execute(options, result.module);
    }
    free(workspace);
    return code;
}

static void help(void)
{
    puts("Usage: tinyscript run <file|directory|image.wasm> [-- args...]\n"
         "       tinyscript compile [-g] [--entrypoint file] [--out path] <file|directory>\n"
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
