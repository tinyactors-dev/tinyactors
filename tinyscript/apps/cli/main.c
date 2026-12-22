#define _XOPEN_SOURCE 700 /* POSIX 2008 with realpath */
#include "tinyscript.h"
#include "wire.h"
#include "bigint.h"
#include "number.h"
#include "json.h"
#include "agents.h"
#include "runtimes.h"
#include "shell.h"
#include "wasmtime.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
    ta_tinyscript_source *sources; /* The compile request's. */
    char *root;
    uint32_t count, capacity;
    /* The files a compile asked for by name (source.read), kept until the CLI exits: a compile run
     * again asks for them again. Apart from sources, which a compilation borrows while it grows. */
    ta_tinyscript_source *files;
    uint32_t file_count, file_capacity;
    char *unreadable; /* The last file asked for that could not be read, for its own diagnostic. */
} source_set;

#include "cli.inc"

/* One invocation: what spec/cli.xml's tables parsed from the command line, and the input at hand. */
typedef struct {
    /* The flags. --max-memory caps what a compile's workspace and image together, and a program's
     * heap, may take (0: the machine's memory). --global NAME=FILE#EXPORT, with --script: the realm's
     * global NAME is what FILE's EXPORT returns, called before the Script runs; FILE is a module, read
     * as an import of the Script is. */
    cli_options flags;
    const cli_command_spec *spec;
    bool named; /* The command was named, not taken as the default. */
    char **operands; /* Pointers into argv. */
    uint32_t operand_count;
    char **program_arguments; /* What follows FILE, for the program's main. */
    uint32_t program_argument_count;
    const char *path; /* The operand at hand: a source, a directory or an image. */
    /* A source given as text (-e, -p, standard input) in place of path, its name, and the bytes a
     * wrapper put before and after what the user wrote, which diagnostics do not count. */
    ta_tinyscript_bytes source;
    const char *source_name;
    size_t source_prefix, source_suffix;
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

/* Room for one more source in a list of them: 0 when it cannot grow. */
static int reserve_source(ta_tinyscript_source **sources, uint32_t count, uint32_t *capacity)
{
    if (count < *capacity) return 1;
    uint32_t grown_capacity = *capacity ? *capacity * 2 : 64;
    ta_tinyscript_source *grown = grown_capacity > *capacity ? realloc(*sources, grown_capacity * sizeof *grown) : NULL;
    if (grown == NULL) return 0;
    *sources = grown;
    *capacity = grown_capacity;
    return 1;
}

/* The file of that name below the sources' root, its name copied: any file, a module, a JSON source,
 * or what an import with { type: "text" } reads. INVALID when it cannot be read, its name then
 * kept as the set's unreadable one. */
static ta_tinyscript_status read_source(source_set *set, ta_tinyscript_bytes name, ta_tinyscript_source *source)
{
    char *copy = strndup((const char *)name.data, name.length);
    if (copy == NULL) return TA_TINYSCRIPT_LIMIT;
    char *path = join_path(set->root, copy, "/");
    if (path == NULL) {
        free(copy);
        return TA_TINYSCRIPT_LIMIT;
    }
    struct stat status;
    ta_tinyscript_bytes bytes = stat(path, &status) == 0 && S_ISREG(status.st_mode) ? read_file(path) : (ta_tinyscript_bytes){0};
    free(path);
    if (bytes.data == NULL) {
        /* The latest: the import that failed the compilation is the last name asked (a package.json
         * looked for in vain before it is not). */
        free(set->unreadable);
        set->unreadable = copy;
        return TA_TINYSCRIPT_INVALID;
    }
    *source = (ta_tinyscript_source){text(copy), bytes};
    return TA_TINYSCRIPT_OK;
}

/* One more of the compile request's sources, read by name. */
static ta_tinyscript_status load_source(source_set *set, ta_tinyscript_bytes name)
{
    if (!reserve_source(&set->sources, set->count, &set->capacity)) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_status status = read_source(set, name, &set->sources[set->count]);
    if (status == TA_TINYSCRIPT_OK) ++set->count;
    return status;
}

/* The file a compile asked for: the one read before, or read now and kept. INVALID: missing. */
static ta_tinyscript_status asked_file(source_set *set, ta_tinyscript_bytes name, ta_tinyscript_bytes *text_out)
{
    for (uint32_t index = 0; index < set->file_count; ++index) {
        const ta_tinyscript_source *file = &set->files[index];
        if (file->name.length == name.length && memcmp(file->name.data, name.data, name.length) == 0) {
            *text_out = file->text;
            return TA_TINYSCRIPT_OK;
        }
    }
    if (!reserve_source(&set->files, set->file_count, &set->file_capacity)) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_status status = read_source(set, name, &set->files[set->file_count]);
    if (status == TA_TINYSCRIPT_OK) *text_out = set->files[set->file_count++].text;
    return status;
}

static void free_source_list(ta_tinyscript_source *sources, uint32_t count)
{
    for (uint32_t index = 0; index < count; ++index) {
        free((void *)sources[index].name.data);
        free((void *)sources[index].text.data);
    }
    free(sources);
}

static void free_sources(source_set *set)
{
    free_source_list(set->sources, set->count);
    free_source_list(set->files, set->file_count);
    free(set->unreadable);
    free(set->root);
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


/* --global's module, a path from the working directory, read as the second source and named below
 * the sources' root. A module outside the root (the root is the entry's package folder) moves the
 * root up to the folder holding both, and the entry, source 0, is named below the new root. */
static ta_tinyscript_status global_source(source_set *set, ta_tinyscript_bytes file)
{
    char *given = strndup((const char *)file.data, file.length);
    char *full = given != NULL ? realpath(given, NULL) : NULL, *root = realpath(set->root, NULL);
    free(given);
    ta_tinyscript_status status = TA_TINYSCRIPT_INVALID;
    if (full != NULL && root != NULL) {
        /* root[0, folder) is the folder holding both; "" is /. */
        size_t length = strcmp(root, "/") == 0 ? 0 : strlen(root), folder = length;
        while (strncmp(full, root, folder) != 0 || full[folder] != '/')
            while (folder > 0 && root[--folder] != '/') {}
        char *entry = NULL, *moved = NULL;
        if (folder < length) {
            const ta_tinyscript_source first = set->sources[0];
            char *name = strndup((const char *)first.name.data, first.name.length);
            entry = name != NULL ? join_path(root + folder + 1, name, "/") : NULL;
            moved = folder == 0 ? strdup("/") : strndup(root, folder);
            free(name);
        }
        if (folder == length || (entry != NULL && moved != NULL)) {
            if (folder < length) {
                free((void *)set->sources[0].name.data);
                set->sources[0].name = text(entry);
                free(set->root);
                set->root = moved;
                entry = moved = NULL;
            }
            status = load_source(set, text(full + folder + 1));
        }
        free(entry);
        free(moved);
    }
    free(full);
    free(root);
    return status;
}

static int source_input(const command *options, source_set *set, const char **entry)
{
    if (options->source.data != NULL) {
        /* A source given as text: an entry in the current directory, whose imports are read there. */
        set->root = realpath(".", NULL);
        *entry = options->source_name;
        char *name = strdup(options->source_name);
        uint8_t *bytes = malloc(options->source.length + 1);
        if (set->root == NULL || name == NULL || bytes == NULL || !reserve_source(&set->sources, set->count, &set->capacity)) {
            free(name);
            free(bytes);
            return 0;
        }
        memcpy(bytes, options->source.data, options->source.length);
        set->sources[set->count++] = (ta_tinyscript_source){text(name), {bytes, options->source.length}};
        return 1;
    }
    int directory = is_directory(options->path);
    if (directory) {
        set->root = strdup(options->path);
        *entry = options->flags.entrypoint;
        if (*entry == NULL) {
            char *candidate = join_path(options->path, "index.ts", "/");
            if (candidate == NULL) return 0;
            struct stat status;
            *entry = stat(candidate, &status) == 0 && S_ISREG(status.st_mode) ? "index.ts" : "index.js";
            free(candidate);
        }
    } else {
        if (options->flags.entrypoint != NULL) return 0;
        set->root = source_root(options->path, entry);
    }
    return set->root != NULL && load_source(set, text(*entry)) == TA_TINYSCRIPT_OK;
}

/* --import-candidates DIR: DIR's .js, .mjs and .ts files join the request's sources, named below the
 * root as imports are, for a computed import() to name (the compiler reads them only for one). */
static int import_candidates(const char *directory, source_set *set)
{
    char *full = realpath(directory, NULL);
    size_t root = strlen(set->root);
    if (full == NULL || strncmp(full, set->root, root) != 0 || (full[root] != '\0' && full[root] != '/' && root > 1)) {
        free(full);
        return 0;
    }
    /* The folder below the root, "" for the root itself. */
    const char *below = full[root] == '/' ? full + root + 1 : full + root;
    DIR *listing = opendir(full);
    int read = listing != NULL;
    for (struct dirent *item; read && (item = readdir(listing)) != NULL;) {
        if (!suffix(item->d_name, ".js") && !suffix(item->d_name, ".mjs") && !suffix(item->d_name, ".ts")) continue;
        char *name = *below ? join_path(below, item->d_name, "/") : strdup(item->d_name);
        bool known = false;
        for (uint32_t index = 0; name != NULL && index < set->count; ++index)
            known |= set->sources[index].name.length == strlen(name) && memcmp(set->sources[index].name.data, name, strlen(name)) == 0;
        read = name != NULL && (known || load_source(set, text(name)) == TA_TINYSCRIPT_OK);
        free(name);
    }
    if (listing != NULL) closedir(listing);
    free(full);
    return read;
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

/* A compile's buffers: the workspace (and as large a one for discovering its files) and the image's;
 * held are the workspaces of the last compile, kept until its diagnostic is reported (a message may
 * be written in them). */
typedef struct {
    size_t workspace, image;
    void *held, *held_discovery;
} compile_sizes;

/* One compile: the request, the buffers' sizes, and the set whose root answers its files. */
typedef struct {
    const ta_tinyscript_compile_request *request;
    compile_sizes *sizes;
    source_set *set;
} compile_job;

/* The reply to source.read request id: [2, id, bytes] with the file's bytes, or [3, id, {"name":
 * "NotFoundError"}] without a file. Its owner is the caller; no data when there is no memory. */
static ta_tinyscript_bytes source_reply(uint64_t id, const ta_tinyscript_bytes *file)
{
    ta_tinyscript_buffer output = {NULL, 0, 0};
    for (;;) {
        ta_tinyscript_cbor_writer writer;
        ta_tinyscript_cbor_writer_init(&writer, &output);
        ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){
            .kind = file != NULL ? TA_TINYSCRIPT_FRAME_REPLY : TA_TINYSCRIPT_FRAME_THROWN, .id = id});
        if (file != NULL) ta_tinyscript_cbor_write_bytes(&writer, *file);
        else {
            ta_tinyscript_cbor_write_map(&writer, 1);
            ta_tinyscript_cbor_write_text(&writer, text("name"));
            ta_tinyscript_cbor_write_text(&writer, text("NotFoundError"));
        }
        /* LIMIT says how large the reply is: it is written again into that much. */
        ta_tinyscript_status status = ta_tinyscript_cbor_writer_end(&writer);
        if (status == TA_TINYSCRIPT_OK) return (ta_tinyscript_bytes){output.data, output.length};
        if (status != TA_TINYSCRIPT_LIMIT || output.data != NULL || (output.data = malloc(output.length)) == NULL) break;
        output.capacity = output.length;
    }
    free(output.data);
    return (ta_tinyscript_bytes){0};
}

/* The replies of a compilation, given back once it closes: it reads their bytes in place. */
typedef struct {
    ta_tinyscript_bytes *frames;
    uint32_t count, capacity;
} reply_list;

/* The reply to the request a compile handed out, kept in replies: 0 without memory. */
static int answer_request(source_set *set, ta_tinyscript_bytes message, reply_list *replies)
{
    ta_tinyscript_cbor_frame frame;
    if (ta_tinyscript_cbor_read_frame(message, &frame) != TA_TINYSCRIPT_OK) return 0;
    /* The arguments: [name]. */
    ta_tinyscript_cbor_item items[2];
    ta_tinyscript_cbor_document document = {frame.arguments, items, 2, 0};
    if (ta_tinyscript_cbor_decode(&document) != TA_TINYSCRIPT_OK || document.count != 2 ||
        items[1].kind != TA_TINYSCRIPT_CBOR_TEXT) return 0;
    if (replies->count == replies->capacity) {
        uint32_t capacity = replies->capacity ? replies->capacity * 2 : 64;
        ta_tinyscript_bytes *grown = realloc(replies->frames, capacity * sizeof *grown);
        if (grown == NULL) return 0;
        replies->frames = grown;
        replies->capacity = capacity;
    }
    ta_tinyscript_bytes file;
    ta_tinyscript_status read = asked_file(set, items[1].bytes, &file);
    if (read == TA_TINYSCRIPT_LIMIT) return 0;
    ta_tinyscript_bytes reply = source_reply(frame.id, read == TA_TINYSCRIPT_OK ? &file : NULL);
    if (reply.data == NULL) return 0;
    replies->frames[replies->count++] = reply;
    return 1;
}

/* A resumable compile (d-compile-rounds) driven to its end: each round's source.read requests
 * answered from the sources' root once the round waits, then the image. */
static ta_tinyscript_status compile_rounds(const ta_tinyscript_compile_start *start, source_set *set,
                                           ta_tinyscript_compile_result *result)
{
    ta_tinyscript_compilation *compilation;
    ta_tinyscript_status status = ta_tinyscript_compile_begin(start, &compilation);
    if (status != TA_TINYSCRIPT_OK) return status;
    reply_list replies = {NULL, 0, 0};
    uint32_t round = 0; /* The first reply of the round. */
    ta_tinyscript_step step;
    for (;;) {
        status = ta_tinyscript_compile_run(compilation, result, &step);
        if (status == TA_TINYSCRIPT_NOTIFY) {
            if (!answer_request(set, step.message, &replies)) break;
            continue;
        }
        if (status != TA_TINYSCRIPT_WAITING) break;
        for (; round < replies.count; ++round)
            if (ta_tinyscript_compile_reply(compilation, replies.frames[round]) != TA_TINYSCRIPT_OK) break;
        if (round < replies.count) break;
    }
    ta_tinyscript_compile_close(compilation);
    for (uint32_t index = 0; index < replies.count; ++index) free((void *)replies.frames[index].data);
    free(replies.frames);
    if (status == TA_TINYSCRIPT_DONE) return TA_TINYSCRIPT_OK;
    /* A request the CLI could not answer: out of memory, or a frame it does not know. */
    if (status == TA_TINYSCRIPT_NOTIFY || status == TA_TINYSCRIPT_WAITING) {
        result->diagnostic = (ta_tinyscript_diagnostic){"could not answer the compiler's source.read request", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    return status;
}

/* One compile with the buffers sizes gives; the status, the image in output (its owner the caller).
 * The previous compile's workspaces are given back first. */
static ta_tinyscript_status compile_once(const compile_job *job, ta_tinyscript_compile_result *result)
{
    compile_sizes *sizes = job->sizes;
    ta_tinyscript_compile_request request = *job->request;
    free(sizes->held);
    free(sizes->held_discovery);
    void *workspace = sizes->held = malloc(sizes->workspace);
    void *discovery = sizes->held_discovery = malloc(sizes->workspace);
    void *output = malloc(sizes->image);
    request.workspace = (ta_tinyscript_buffer){workspace, sizes->workspace, 0};
    *result = (ta_tinyscript_compile_result){.image = {output, sizes->image, 0}};
    const ta_tinyscript_compile_start start = {&request, {discovery, sizes->workspace, 0}};
    ta_tinyscript_status status = workspace == NULL || discovery == NULL || output == NULL ? TA_TINYSCRIPT_LIMIT :
        compile_rounds(&start, job->set, result);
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
        if (options->source.data == NULL && access(options->path, R_OK) != 0)
            fprintf(stderr, "tinyscript: cannot read %s: %s\n", options->path, strerror(errno));
        else message("could not read source files");
        return (ta_tinyscript_bytes){0};
    }
    /* With --global, its module is source 0, whose exports the image exports, and the Script follows. */
    host_global global;
    uint32_t script_source = 0;
    if (options->flags.global) {
        if (!host_global_parts(options->flags.global, &global) || set.count != 1 ||
            global_source(&set, global.file) != TA_TINYSCRIPT_OK || set.count != 2) {
            free_sources(&set);
            message("could not read the --global module");
            return (ta_tinyscript_bytes){0};
        }
        ta_tinyscript_source first = set.sources[0];
        set.sources[0] = set.sources[1];
        set.sources[1] = first;
        script_source = 1;
    }
    if (options->flags.import_candidates && !import_candidates(options->flags.import_candidates, &set)) {
        free_sources(&set);
        message("could not read the --import-candidates directory");
        return (ta_tinyscript_bytes){0};
    }
    /* A Script is the program's main entry: the CLI starts it as it starts a module's main. */
    const ta_tinyscript_script script = {.source = script_source, .export_name = text("main")};
    ta_tinyscript_compile_request request = {
        .sources = set.sources, .source_count = set.count, .debug = options->flags.debug,
        .scripts = options->flags.script ? &script : NULL, .script_count = options->flags.script ? 1 : 0,
        .target = options->flags.target,
    };
    /* A limit compiles again with the buffer that ran out doubled, until both together would pass
     * the cap: the machine's memory, or --max-memory (d-no-arbitrary-limits). */
    size_t cap = options->flags.max_memory ? options->flags.max_memory : machine_memory();
    compile_sizes sizes = {COMPILE_BYTES, ARTIFACT_BYTES, NULL, NULL};
    const compile_job job = {&request, &sizes, &set};
    ta_tinyscript_compile_result result;
    ta_tinyscript_status status;
    for (;;) {
        status = compile_once(&job, &result);
        /* Only a buffer that ran out is grown; a limit of the image format or of a function's frame
         * (a LIMIT that names something else) stands. */
        const char *named = result.diagnostic.message;
        bool image = named != NULL && strstr(named, "output buffer") != NULL;
        if (status != TA_TINYSCRIPT_LIMIT || (named != NULL && !image && strstr(named, "workspace") == NULL)) break;
        compile_sizes next = sizes;
        if (image) next.image *= 2;
        else next.workspace *= 2;
        if (next.workspace + next.image > cap || next.workspace < sizes.workspace || next.image < sizes.image) break;
        sizes.workspace = next.workspace;
        sizes.image = next.image;
    }
    void *output = result.image.data;
    if (status != TA_TINYSCRIPT_OK) {
        const ta_tinyscript_diagnostic diagnostic = result.diagnostic;
        /* The source by its name: the index also counts sources the compiler added itself. */
        const ta_tinyscript_source *found = NULL;
        for (uint32_t index = 0; diagnostic.message != NULL && diagnostic.name.data != NULL && index < set.count + set.file_count; ++index) {
            const ta_tinyscript_source *candidate = index < set.count ? &set.sources[index] : &set.files[index - set.count];
            if (candidate->name.length == diagnostic.name.length &&
                memcmp(candidate->name.data, diagnostic.name.data, diagnostic.name.length) == 0)
                found = candidate;
        }
        if (found != NULL) {
            ta_tinyscript_source source = *found;
            size_t line = 1;
            size_t column = 1;
            /* -p's wrapper is not the user's: its prefix is not counted, and a place in its suffix is
             * the expression's end. */
            bool wrapped = options->source_name != NULL && strcmp((const char *)source.name.data, options->source_name) == 0;
            size_t start = wrapped && diagnostic.offset >= options->source_prefix ? options->source_prefix : 0;
            size_t end = wrapped ? source.text.length - options->source_suffix : source.text.length;
            for (size_t index = start; index < diagnostic.offset && index < end; ++index) {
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
    free(sizes.held_discovery);
    free_sources(&set);
    return (ta_tinyscript_bytes){output, result.image.length};
}

/* The image to path, or to standard output when path is -. */
static int write_image(ta_tinyscript_bytes image, const char *path)
{
    if (strcmp(path, "-") == 0)
        return fwrite(image.data, 1, image.length, stdout) == image.length && fflush(stdout) == 0 ? 0 :
            message("cannot write the image to standard output");
    FILE *file = fopen(path, "wb");
    if (file == NULL) return message("cannot open output image");
    int good = fwrite(image.data, 1, image.length, file) == image.length;
    if (fclose(file) != 0) good = 0;
    return good ? 0 : message("cannot write output image");
}

/* The compiled module and a runtime as one module (ta_tinyscript_merge), in place of the module; 0
 * when they do not merge. */
static int link_runtime(ta_tinyscript_bytes runtime, ta_tinyscript_bytes *image)
{
    if (runtime.data == NULL) return 0;
    size_t size = runtime.length * 2 + image->length * 2 + 65536;
    uint8_t *merged = malloc(size), *scratch = malloc(size);
    ta_tinyscript_buffer output = {merged, size, 0};
    ta_tinyscript_merge_request request = {runtime, *image, {scratch, size, 0}};
    int ok = merged && scratch && ta_tinyscript_merge(&request, &output) == TA_TINYSCRIPT_OK;
    free(scratch);
    if (!ok) {
        free(merged);
        return 0;
    }
    free((void *)image->data);
    *image = (ta_tinyscript_bytes){merged, output.length};
    return 1;
}

/* The name an image of path takes: its last component, a file's without its extension. */
static char *image_stem(const char *path, bool directory)
{
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') --length;
    size_t start = length;
    while (start > 0 && path[start - 1] != '/') --start;
    char *component = strndup(path + start, length - start);
    if (component == NULL || directory) return component;
    char *dot = strrchr(component, '.');
    if (dot != NULL && dot != component) *dot = '\0';
    return component;
}

/* Whether --out names a directory for the images: one that exists, or a path ending in /. */
static bool out_directory(const command *options)
{
    const char *path = options->flags.out;
    size_t length = path != NULL ? strlen(path) : 0;
    return path == NULL || is_directory(path) || (length && path[length - 1] == '/');
}

/* Where an image named stem goes: in the current directory, or as --out says; stem.tsb for bytecode,
 * which only tinyscript runs, and stem.wasm for WebAssembly. */
static char *output_path(const command *options, const char *stem)
{
    if (stem == NULL) return NULL;
    bool wasm = options->flags.target == TA_TINYSCRIPT_TARGET_WASM;
    char *name = join_path(stem, wasm ? "wasm" : "tsb", ".");
    if (name == NULL) return NULL;
    if (options->flags.out == NULL) return name;
    const char *path = options->flags.out;
    if (!out_directory(options)) {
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
    switch ((uint32_t)value.kind) {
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
    result_writer writer = {.raw = options->flags.raw, .flat = options->flags.flat};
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
static ta_tinyscript_status read_settled(ta_tinyscript_session *invocation, ta_buffer *storage, ta_tinyscript_settled *settled)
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

static int print_promise(const command *options, ta_tinyscript_session *invocation)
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

static int print_result(const command *options, ta_tinyscript_session *invocation)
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
        ta_buffer cbor = {0};
        size_t size = 64 * 1024;
        do {
            free(cbor.data);
            cbor = (ta_buffer){malloc(size), size, 0};
            status = cbor.data ? ta_tinyscript_read_result_cbor(invocation, &cbor) : TA_TINYSCRIPT_LIMIT;
            size *= 2;
        } while (status == TA_TINYSCRIPT_LIMIT && cbor.data && size <= ((size_t)1 << 31));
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

/* --locale-data DIR: the directory whose files answer intl.localeData, DIR/<tag>.json, and
 * intl.calendarData, DIR/calendars/<name>.cbor. */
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

/* The parts of a file's path, joined in order: a directory a flag names, then what a request names. */
typedef struct {
    const ta_bytes *items;
    size_t count;
} path_parts;

/* A file's path from its parts, as long as they are: never cut to a buffer's size. A part holding a
 * NUL names no file. 1 with *path from malloc (the caller frees it), -1 for a name no file has, 0
 * without memory. */
static int file_path(const path_parts *parts, char **path)
{
    text_buffer joined = {0};
    for (size_t index = 0; index < parts->count; ++index) {
        ta_bytes part = parts->items[index];
        if (part.length != 0 && memchr(part.data, 0, part.length) != NULL) {
            free(joined.data);
            return -1;
        }
        put(&joined, (const char *)part.data, part.length);
    }
    put(&joined, "", 1); /* The NUL that ends it. */
    if (joined.failed) {
        free(joined.data);
        return 0;
    }
    *path = joined.data;
    return 1;
}

/* A JSON file under a directory as CBOR into writer, by the path its parts make: 1, 0 when it is
 * unreadable as JSON or there is no memory for its path, -1 when it is missing or no file has such
 * a name. */
static int json_part_file_cbor(const path_parts *parts, ta_writer *writer)
{
    char *path = NULL;
    int named = file_path(parts, &path);
    if (named <= 0) return named == 0 ? 0 : -1;
    int found = json_file_cbor(path, writer);
    free(path);
    return found;
}

/* intl.localeData's answer: DIR/<tag>.json as CBOR, the tag shortened a subtag at a time until a
 * file is found; null when none is, or without --locale-data. */
static int locale_data(ta_bytes tag, ta_buffer *output)
{
    ta_writer writer = {output, false};
    size_t length = tag.length;
    while (locale_directory && length) {
        const ta_bytes parts[] = {text(locale_directory), text("/"), {tag.data, length}, text(".json")};
        int found = json_part_file_cbor(&(path_parts){parts, sizeof parts / sizeof parts[0]}, &writer);
        if (found >= 0) return found;
        while (length && tag.data[length - 1] != '-') --length;
        if (length) --length;
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* intl.calendarData's answer: DIR/calendars/<name>.cbor, the reply written as CBOR
 * (tools/intl-calendar-data.mjs); null when there is none, or without --locale-data. */
static int calendar_data(ta_bytes name, ta_buffer *output)
{
    ta_writer writer = {output, false};
    bool plain = name.length > 0;
    for (size_t i = 0; i < name.length; ++i) plain &= (name.data[i] >= 'a' && name.data[i] <= 'z') || name.data[i] == '-';
    if (locale_directory && plain) {
        const ta_bytes parts[] = {text(locale_directory), text("/calendars/"), name, text(".cbor")};
        char *path = NULL;
        int named = file_path(&(path_parts){parts, sizeof parts / sizeof parts[0]}, &path);
        if (named == 0) return 0;
        ta_tinyscript_bytes file = named > 0 ? read_file(path) : (ta_tinyscript_bytes){0};
        free(path);
        if (file.data) {
            ta_write(&writer, (ta_bytes){file.data, file.length});
            free((void *)file.data);
            return !writer.failed;
        }
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* --time-zone-data DIR: the directory whose files answer intl.timeZone, DIR/<name>.json
 * (DIR/America/New_York.json). */
static const char *time_zone_directory;

/* The path of a zone's file under the directory, whose names match the zone's ignoring case
 * (IANA names are case-insensitive): path holds DIR/<name>.json, its parts from the name's
 * start on replaced by the entries found, each as long as the part it replaces; false when one is
 * not found. */
static bool time_zone_path(char *path, size_t start)
{
    while (path[start]) {
        size_t end = start;
        while (path[end] && path[end] != '/') ++end;
        char separator = path[end];
        path[start - 1] = '\0';
        DIR *directory = opendir(path);
        path[start - 1] = '/';
        if (!directory) return false;
        bool found = false;
        for (struct dirent *entry; !found && (entry = readdir(directory));)
            if (strlen(entry->d_name) == end - start && !strncasecmp(entry->d_name, path + start, end - start)) {
                memcpy(path + start, entry->d_name, end - start);
                found = true;
            }
        closedir(directory);
        if (!found) return false;
        start = separator ? end + 1 : end;
    }
    return true;
}

/* intl.timeZone's answer: the named zone's file as CBOR, the name matched ignoring case; null for
 * the default zone, for a name with no file, or without --time-zone-data. */
static int time_zone_data(ta_bytes name, ta_buffer *output)
{
    ta_writer writer = {output, false};
    int dots = 0;
    for (size_t i = 0; i + 1 < name.length; ++i) dots |= name.data[i] == '.' && name.data[i + 1] == '.';
    if (time_zone_directory && name.length && !dots) {
        const ta_bytes parts[] = {text(time_zone_directory), text("/"), name, text(".json")};
        char *path = NULL;
        int named = file_path(&(path_parts){parts, sizeof parts / sizeof parts[0]}, &path);
        if (named == 0) return 0;
        int found = named > 0 ? json_file_cbor(path, &writer) : -1;
        /* The name starts after the directory and its slash. */
        if (named > 0 && found < 0 && time_zone_path(path, parts[0].length + 1)) found = json_file_cbor(path, &writer);
        free(path);
        if (found >= 0) return found;
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* --host-replies DIR: the directory whose files answer a tinyscript:host request, DIR/METHOD/NAME.json. */
static const char *host_replies_directory;

/* Whether part names one entry of a directory: not empty, no '/', and not "." or "..". */
static bool host_reply_part(ta_bytes part)
{
    if (!part.length || ta_equal(part, text(".")) || ta_equal(part, text(".."))) return false;
    for (size_t i = 0; i < part.length; ++i)
        if (part.data[i] == '/' || part.data[i] == 0) return false;
    return true;
}

/* A tinyscript:host request's answer from --host-replies: DIR/METHOD/NAME.json as CBOR, NAME the
 * request's first argument, a string; null when there is no such file or argument. */
typedef struct { ta_bytes method, arguments; uint64_t count; } host_reply_request;

static int host_reply_data(const host_reply_request *request, ta_buffer *output)
{
    ta_writer writer = {output, false};
    ta_bytes arguments = request->arguments, name = {0};
    if (request->count >= 1 && ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &name) && host_reply_part(request->method) &&
        host_reply_part(name)) {
        const ta_bytes parts[] = {text(host_replies_directory), text("/"), request->method, text("/"), name, text(".json")};
        int found = json_part_file_cbor(&(path_parts){parts, sizeof parts / sizeof parts[0]}, &writer);
        if (found >= 0) return found;
    }
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    return !writer.failed;
}

/* The timers this thread's program set (timer.set), each with its deadline on the monotonic clock
 * in milliseconds, in the order they were set: the first of the earliest deadline fires first. A
 * timer's reply is undefined. Each agent's thread has its own. */
typedef struct { uint64_t id; double deadline; } cli_timer;
static _Thread_local struct { cli_timer *items; size_t count, capacity; } timers;

static int timer_add(uint64_t id, double delay)
{
    if (timers.count == timers.capacity) {
        size_t capacity = timers.capacity ? timers.capacity * 2 : 16;
        cli_timer *items = realloc(timers.items, capacity * sizeof *items);
        if (items == NULL) return 0;
        timers.items = items;
        timers.capacity = capacity;
    }
    timers.items[timers.count++] = (cli_timer){id, agents_now() + delay};
    return 1;
}

static void timer_remove(size_t index)
{
    memmove(&timers.items[index], &timers.items[index + 1], (timers.count - index - 1) * sizeof *timers.items);
    --timers.count;
}

/* The first timer of the earliest deadline, or timers.count when none is set. */
static size_t timer_next(void)
{
    size_t next = timers.count;
    for (size_t index = 0; index < timers.count; ++index)
        if (next == timers.count || timers.items[index].deadline < timers.items[next].deadline) next = index;
    return next;
}

/* The program's next event, answered: this thread's next agent answer (a broadcast, a waitAsync's)
 * or its next timer, whichever comes first, the timer's reply [2, id, undefined]. 1 once one is
 * answered, 0 when the program waits for nothing more, -1 when the reply failed. */
static int next_event(ta_tinyscript_session *invocation)
{
    size_t next = timer_next();
    int answered = agents_next(invocation, next < timers.count ? timers.items[next].deadline : INFINITY);
    if (answered || next == timers.count) return answered;
    double wait = timers.items[next].deadline - agents_now();
    if (wait > 0) {
        struct timespec pause = {(time_t)(wait / 1000), (long)((wait - (double)(time_t)(wait / 1000) * 1000) * 1e6)};
        while (nanosleep(&pause, &pause) != 0 && errno == EINTR) {}
    }
    uint64_t id = timers.items[next].id;
    timer_remove(next);
    uint8_t bytes[TA_WIRE_REPLY_BYTES + 16];
    ta_buffer output = {bytes, sizeof bytes, 0};
    ta_writer writer = {&output, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, id});
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_UNDEFINED}, 1});
    return !writer.failed && ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length}) == TA_TINYSCRIPT_OK ? 1 : -1;
}

/* A timer.set request, [1, id, "timer.set", [delay]], or a timer.cancel notification, [4, "timer.cancel", [id]]. */
static int timer_frame(const ta_wire_frame *frame, ta_bytes arguments, uint64_t count)
{
    ta_wire_value argument;
    if (count != 1 || !ta_wire_value_read(&arguments, &argument) || argument.kind != TA_WIRE_NUMBER) return 0;
    if (frame->kind == TA_WIRE_ASYNC_REQUEST) return ta_equal(frame->method, text("timer.set")) && timer_add(frame->id, argument.number);
    if (frame->kind != TA_WIRE_NOTIFICATION || !ta_equal(frame->method, text("timer.cancel"))) return 0;
    for (size_t index = 0; index < timers.count; ++index)
        if ((double)timers.items[index].id == argument.number) {
            timer_remove(index);
            break;
        }
    return 1;
}

/* A native session consumes replies immediately; a WebAssembly service copies them into the
 * runtime's bounded reply area. The services themselves are shared by both executors. */
typedef struct { ta_tinyscript_session *invocation; ta_buffer *output; } service_target;

static int service_reply(const service_target *target, ta_bytes reply)
{
    if (target->invocation) return ta_tinyscript_reply(target->invocation, reply) == TA_TINYSCRIPT_OK;
    if (reply.length > target->output->capacity) return 0;
    memcpy(target->output->data, reply.data, reply.length);
    target->output->length = reply.length;
    return 1;
}

/* The host protocol: a console.write notification is written out; a clock.now or random.next
 * request is answered with [2, id, value], an intl.localeData request with the locale's data, an
 * intl.timeZone request with the zone's rules, another request, with --host-replies, from its file, and
 * a console.write request (a tinyscript:host request() of it) with [2, id, null]. */
static int service_packet(const service_target *target, ta_bytes message)
{
    ta_tinyscript_session *invocation = target->invocation;
    ta_wire_frame frame;
    uint64_t count;
    if (!ta_wire_read_frame(message, &frame)) return 0;
    ta_bytes arguments = frame.arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count)) return 0;
    if (ta_equal(frame.method, text("timer.set")) || ta_equal(frame.method, text("timer.cancel")))
        return timer_frame(&frame, arguments, count);
    /* gc.collect: test262's $262.gc (host-262.js) collects while the request is parked, and is
     * answered null. The collection drops the message, which only the frame's id is still needed from. */
    if (frame.kind == TA_WIRE_REQUEST && count == 0 && ta_equal(frame.method, text("gc.collect"))) {
        if (!invocation) return 0; /* Collection needs the runtime's own engine hook. */
        uint64_t id = frame.id;
        ta_tinyscript_collection collection;
        ta_tinyscript_status collected = ta_tinyscript_collect(invocation, &collection);
        uint8_t bytes[TA_WIRE_REPLY_BYTES];
        ta_buffer output = {bytes, sizeof bytes, 0};
        ta_writer writer = {&output, false};
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, id});
        ta_wire_value_write(&writer, &(ta_wire_value){.kind = TA_WIRE_NULL}, NULL);
        return collected == TA_TINYSCRIPT_OK && !writer.failed &&
            service_reply(target, (ta_bytes){output.data, output.length});
    }
    /* Atomics' waits and notifies, and test262's agents (apps/cli/agents.c). */
    if ((frame.method.length > 8 && ta_equal((ta_bytes){frame.method.data, 8}, text("atomics."))) ||
        (frame.method.length > 6 && ta_equal((ta_bytes){frame.method.data, 6}, text("agent."))))
        return invocation && agents_frame(invocation, &frame);
    /* console.write: the built-in's notification, or a tinyscript:host request of it, answered null. */
    if (ta_equal(frame.method, text("console.write"))) {
        ta_wire_value argument;
        if (count != 1 || !ta_wire_value_read(&arguments, &argument) || !output_effect(argument)) return 0;
        if (frame.kind == TA_WIRE_NOTIFICATION) return 1;
    }
    ta_wire_value value = {.kind = TA_WIRE_NULL};
    if (frame.kind != TA_WIRE_REQUEST) return 0;
    int zone = ta_equal(frame.method, text("intl.timeZone")), calendar = ta_equal(frame.method, text("intl.calendarData"));
    if (zone || calendar || ta_equal(frame.method, text("intl.localeData"))) {
        /* A locale's tag, a calendar's identifier, or a time zone's name (null for the default zone). */
        ta_bytes tag = {0};
        if (count != 1) return 0;
        if (zone && arguments.length && arguments.data[0] == TA_CBOR_NULL) arguments.length = 0;
        else if (!ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &tag)) return 0;
        ta_buffer reply = {malloc(1 << 22), 1 << 22, 0};
        ta_writer writer = {&reply, false};
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, frame.id});
        int good = reply.data && !writer.failed && (zone ? time_zone_data(tag, &reply) : calendar ? calendar_data(tag, &reply) : locale_data(tag, &reply)) &&
            service_reply(target, (ta_bytes){reply.data, reply.length});
        free(reply.data);
        return good;
    }
    if (host_replies_directory && !ta_equal(frame.method, text("console.write")) && !ta_equal(frame.method, text("clock.now")) &&
        !ta_equal(frame.method, text("random.next"))) {
        ta_buffer reply = {malloc(1 << 22), 1 << 22, 0};
        ta_writer writer = {&reply, false};
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, frame.id});
        int good = reply.data && !writer.failed && host_reply_data(&(host_reply_request){frame.method, arguments, count}, &reply) &&
            service_reply(target, (ta_bytes){reply.data, reply.length});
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
    return !writer.failed && service_reply(target, (ta_bytes){output.data, output.length});
}

static int service_frame(ta_tinyscript_session *invocation, ta_bytes message)
{
    return service_packet(&(service_target){.invocation = invocation}, message);
}

static int wasm_service(void *context, ta_tinyscript_bytes frame, ta_tinyscript_buffer *reply)
{
    (void)context;
    reply->length = 0;
    return service_packet(&(service_target){.output = reply}, frame);
}

static int wasm_result(void *context, ta_tinyscript_bytes value)
{
    return print_cbor_result(context, value);
}

/* WASM's timer queue uses the same deadlines and frames as native execution, but replies are
 * delivered between export calls rather than by entering WASM from a service callback. */
static int wasm_next(void *context, ta_tinyscript_buffer *reply)
{
    (void)context;
    size_t next = timer_next();
    if (next == timers.count) return 0;
    double wait = timers.items[next].deadline - agents_now();
    if (wait > 0) {
        struct timespec pause = {(time_t)(wait / 1000), (long)((wait - (double)(time_t)(wait / 1000) * 1000) * 1e6)};
        while (nanosleep(&pause, &pause) != 0 && errno == EINTR) {}
    }
    uint64_t id = timers.items[next].id;
    timer_remove(next);
    ta_writer writer = {reply, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, id});
    ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_UNDEFINED}, 1});
    return writer.failed ? -1 : 1;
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
static int uncaught(ta_tinyscript_session *invocation)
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
    const ta_tinyscript_program *module;
    ta_tinyscript_engine *executor;
} program_run;

/* Runs the realm's current call to its end, answering its effects; DONE, or the status it stopped at. */
static ta_tinyscript_status run_call(ta_tinyscript_session *invocation, uint64_t *remaining, ta_tinyscript_step *outcome)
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
static int bind_host_global(const command *options, ta_tinyscript_session *invocation, uint64_t *remaining)
{
    host_global global;
    if (!host_global_parts(options->flags.global, &global)) return 0;
    uint8_t *units = malloc(2 * global.name.length);
    if (!units) return 0;
    for (size_t i = 0; i < global.name.length; ++i) units[2 * i] = global.name.data[i], units[2 * i + 1] = 0;
    ta_tinyscript_step outcome = {0};
    const ta_tinyscript_value name = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 2 * global.name.length}};
    int bound = ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){.name = global.export_name}) == TA_TINYSCRIPT_OK &&
        run_call(invocation, remaining, &outcome) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(invocation, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(invocation, 0, &name) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(invocation, 0, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){.name = text("main")}) == TA_TINYSCRIPT_OK;
    free(units);
    return bound;
}

static int run_program(const command *options, const program_run *run)
{
    uint32_t count = options->program_argument_count;
    ta_bytes *arguments = count == 0 ? NULL : calloc(count, sizeof *arguments);
    if (count != 0 && arguments == NULL) return message("could not allocate invocation arguments");
    for (uint32_t index = 0; index < count; ++index)
        arguments[index] = text(options->program_arguments[index]);
    /* The program's heap grows from the engine's allocator up to the cap: the machine's memory, or
     * --max-memory (d-no-arbitrary-limits). With --global, the session has the slots the binding takes,
     * and the CLI makes its calls itself (the command line refused arguments for it). */
    size_t cap = options->flags.max_memory ? options->flags.max_memory : machine_memory();
    ta_tinyscript_session *invocation = NULL;
    ta_tinyscript_status status = ta_tinyscript_session_open(&(ta_tinyscript_session_request){
        .program = run->module, .engine = run->executor, .workspace = {NULL, cap, 0},
        .slot_count = options->flags.global ? 2 : 0, .input = count == 0 ? (ta_bytes){0} : arguments[0],
        .cli_arguments = arguments, .cli_argument_count = count}, &invocation);
    /* The module start, then main when the program exports it. */
    if (status == TA_TINYSCRIPT_OK && !options->flags.global) {
        status = ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){.name = text("main")});
        if (status == TA_TINYSCRIPT_INVALID) status = ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){0});
        if (status != TA_TINYSCRIPT_OK) ta_tinyscript_session_close(invocation);
    }
    if (status != TA_TINYSCRIPT_OK) {
        free(arguments);
        if (status == TA_TINYSCRIPT_LIMIT) {
            fprintf(stderr, "tinyscript: could not start the program within the memory cap of %zu bytes (--max-memory raises it)\n", cap);
            return 1;
        }
        return message("could not start the program");
    }
    uint64_t remaining = UINT64_C(1000000000);
    if (options->flags.global && !bind_host_global(options, invocation, &remaining)) {
        ta_tinyscript_session_close(invocation);
        free(arguments);
        return message("could not bind the --global");
    }
    ta_tinyscript_step outcome = {0};
    for (;;) {
        status = ta_tinyscript_run(invocation, remaining, &outcome);
        remaining -= outcome.instructions;
        if (status == TA_TINYSCRIPT_DONE) {
            /* Pending timers fire one at a time, each followed by the jobs its reply queued; the
             * result is the program's once none is left (an async main's promise settles by then). */
            ta_tinyscript_status jobs = TA_TINYSCRIPT_DONE;
            for (int event; jobs == TA_TINYSCRIPT_DONE && (event = next_event(invocation)) != 0;)
                jobs = event > 0 ? ta_tinyscript_run_jobs(invocation) : TA_TINYSCRIPT_TRAP;
            if (jobs == TA_TINYSCRIPT_OK) continue;
            if (jobs != TA_TINYSCRIPT_DONE) {
                status = jobs;
                break;
            }
            int printed = outcome.has_result ? print_result(options, invocation) : 1;
            if (printed == RESULT_FAILED) {
                ta_tinyscript_session_close(invocation);
                free(arguments);
                return 1;
            }
            if (!printed) status = TA_TINYSCRIPT_TRAP;
            break;
        }
        /* A module start waiting on a timer (a top-level await): the timer fires and the run goes on. */
        if (status == TA_TINYSCRIPT_WAITING) {
            if (next_event(invocation) <= 0) break;
            continue;
        }
        if ((status != TA_TINYSCRIPT_EFFECT && status != TA_TINYSCRIPT_NOTIFY) ||
            !service_frame(invocation, outcome.message)) break;
    }
    if (status == TA_TINYSCRIPT_THROWN) {
        int code = uncaught(invocation);
        ta_tinyscript_session_close(invocation);
        free(arguments);
        return code;
    }
    if (status == TA_TINYSCRIPT_UNSUPPORTED && outcome.message.length) {
        /* The reason is borrowed from the invocation, which the workspace holds. */
        fprintf(stderr, "tinyscript: unsupported runtime operation: %.*s\n", (int)outcome.message.length,
                (const char *)outcome.message.data);
        ta_tinyscript_session_close(invocation);
        free(arguments);
        return 1;
    }
    ta_tinyscript_session_close(invocation);
    free(arguments);
    if (status == TA_TINYSCRIPT_DONE) return 0;
    if (status == TA_TINYSCRIPT_YIELD) return message("instruction budget exhausted");
    if (status == TA_TINYSCRIPT_LIMIT) return message("execution resource limit exceeded");
    if (status == TA_TINYSCRIPT_UNSUPPORTED) return message("unsupported runtime operation");
    return message("execution trapped or output failed");
}

/* The CLI's executor compiles at run time (the tinyscript:compiler import, the library image) into a
 * cache from malloc, bounded by COMPILE_CACHE_BYTES. With a budget, what it holds at once stays
 * within the cap, the machine's memory or --max-memory: a compile's workspace grows until it fits
 * or this refuses. */
typedef struct {
    size_t used;
    size_t cap;
    bool refused; /* An allocation would have passed the cap. */
} allocation_budget;

static void *cli_allocate(void *context, size_t size, size_t align)
{
    (void)align; /* At most 8, which malloc gives. */
    allocation_budget *budget = context;
    if (budget != NULL && size > budget->cap - budget->used) {
        budget->refused = true;
        return NULL;
    }
    void *pointer = malloc(size);
    if (budget != NULL && pointer != NULL) budget->used += size;
    return pointer;
}

static void cli_release(void *context, void *pointer, size_t size)
{
    allocation_budget *budget = context;
    if (budget != NULL && pointer != NULL) budget->used -= size;
    free(pointer);
}

static int execute(const command *options, const ta_tinyscript_program *module)
{
    void *storage = malloc(EXECUTOR_BYTES);
    ta_tinyscript_engine *executor = NULL;
    allocation_budget budget = {0, options->flags.max_memory ? options->flags.max_memory : machine_memory(), false};
    if (!storage || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
            .workspace = {storage, EXECUTOR_BYTES, 0}, .allocator = {&budget, cli_allocate, cli_release},
            .shared = agents_shared_memory,
            .compile_cache_bytes = COMPILE_CACHE_BYTES, .host_packet = {NULL, 64 * 1024, 0},
            .host_scratch = {NULL, 16 << 20, 0}}, &executor) != TA_TINYSCRIPT_OK) {
        free(storage);
        if (budget.refused) {
            fprintf(stderr, "tinyscript: could not start the program within the memory cap of %zu bytes (--max-memory raises it)\n",
                    budget.cap);
            return 1;
        }
        return message("could not open the executor");
    }
    int code = run_program(options, &(program_run){module, executor});
    ta_tinyscript_engine_close(executor);
    free(storage);
    return code;
}

/* A module compiled for an external WebAssembly host runs here as the runtime prepares it, or is
 * listed as the engine runs it. Its image differs from the module by a few sections; NULL for any
 * other image. */
static uint8_t *runtime_image(ta_tinyscript_bytes *image, bool listing)
{
    static const uint8_t wasm_magic[] = {0, 'a', 's', 'm'};
    if (image->length < 8 || memcmp(image->data, wasm_magic, sizeof wasm_magic) != 0) return NULL;
    size_t size = image->length + 4096;
    uint8_t *converted = malloc(size), *scratch = malloc(size);
    ta_tinyscript_buffer output = {converted, size, 0};
    ta_tinyscript_runtime_image_request request = {*image, {scratch, size, 0}, listing};
    int ok = converted && scratch && ta_tinyscript_runtime_image(&request, &output) == TA_TINYSCRIPT_OK;
    free(scratch);
    if (!ok) {
        free(converted);
        return NULL;
    }
    *image = (ta_tinyscript_bytes){converted, output.length};
    return converted;
}

/* An unsigned LEB128 at *at, before end; 0 when it is cut short or too wide. */
static int read_leb(const uint8_t **at, const uint8_t *end, size_t *value)
{
    *value = 0;
    for (unsigned shift = 0; *at < end && shift < 35; shift += 7) {
        uint8_t byte = *(*at)++;
        *value |= (size_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) return 1;
    }
    return 0;
}

/* A custom section to look for: the one of that name, or with prefix, the first whose name starts so. */
typedef struct {
    const char *name;
    bool prefix;
} section_query;

/* A WebAssembly binary's custom section: its payload, inside binary, or data NULL when there is none
 * (or binary is not WebAssembly). */
static ta_tinyscript_bytes custom_section(ta_tinyscript_bytes binary, section_query query)
{
    static const uint8_t magic[4] = {0, 'a', 's', 'm'};
    if (binary.length < 8 || memcmp(binary.data, magic, sizeof magic) != 0) return (ta_tinyscript_bytes){0};
    const uint8_t *at = binary.data + 8, *end = binary.data + binary.length;
    size_t wanted = strlen(query.name), size, length;
    while (at < end) {
        uint8_t id = *at++;
        if (!read_leb(&at, end, &size) || size > (size_t)(end - at)) break;
        const uint8_t *next = at + size;
        if (id == 0 && read_leb(&at, next, &length) && length <= (size_t)(next - at) &&
            (query.prefix ? length >= wanted : length == wanted) && memcmp(at, query.name, wanted) == 0)
            return (ta_tinyscript_bytes){at + length, (size_t)(next - at) - length};
        at = next;
    }
    return (ta_tinyscript_bytes){0};
}

/* Execute the original WASM bytes. A merged image is instantiated as a whole, not stripped back
 * to a program for the native interpreter; its embedded module is only runtime metadata. */
static int execute_wasm(const command *options, ta_tinyscript_bytes image)
{
    ta_tinyscript_bytes module = custom_section(image, (section_query){"tinyscript.module", false});
    bool merged = module.data != NULL && custom_section(image, (section_query){"tinyscript.abi", false}).data == NULL;
    if (!merged) module = image;
    if (custom_section(module, (section_query){"tinyscript.abi", false}).data == NULL)
        return message("this WebAssembly module is not a tinyscript image: run it with Node.js, Wasmtime or another WebAssembly host");
    if (custom_section(module, (section_query){"tinyscript.engine", false}).data == NULL)
        return message("obsolete tinyscript WebAssembly image: missing engine metadata; rebuild it from source");
    ta_tinyscript_bytes runtime = image, read = {0};
    if (!merged) {
        const char *chosen = options->flags.runtime ? options->flags.runtime : "full";
        if (strcmp(chosen, "full") == 0) runtime = runtime_full;
        else if (strcmp(chosen, "core") == 0) runtime = runtime_core;
        else {
            runtime = read = read_file(chosen);
            if (!read.data) {
                fprintf(stderr, "tinyscript: cannot read the runtime %s: %s\n", chosen, strerror(errno));
                return 1;
            }
        }
        if (!runtime.length) return message("the WebAssembly runtime is not embedded in this build; --runtime PATH names one");
    }
    size_t capacity = 9;
    for (uint32_t index = 0; index < options->program_argument_count; ++index) {
        size_t length = strlen(options->program_arguments[index]);
        if (capacity > SIZE_MAX - 9 || length > SIZE_MAX - capacity - 9) {
            free((void *)read.data);
            return message("program arguments are too large");
        }
        capacity += length + 9;
    }
    host_global global = {0};
    if (options->flags.global && !host_global_parts(options->flags.global, &global)) { free((void *)read.data); return 1; }
    ta_tinyscript_buffer arguments = {malloc(capacity), capacity, 0};
    ta_tinyscript_buffer global_name = {malloc(global.name.length + 9), global.name.length + 9, 0};
    char *global_export = options->flags.global ? malloc(global.export_name.length + 1) : NULL;
    if (!arguments.data || !global_name.data || (options->flags.global && !global_export)) {
        free(arguments.data); free(global_name.data); free(global_export); free((void *)read.data);
        return message("could not allocate WebAssembly invocation arguments");
    }
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &arguments);
    ta_tinyscript_cbor_write_array(&writer, options->program_argument_count);
    for (uint32_t index = 0; index < options->program_argument_count; ++index)
        ta_tinyscript_cbor_write_text(&writer, text(options->program_arguments[index]));
    ta_tinyscript_status setup = ta_tinyscript_cbor_writer_end(&writer);
    if (options->flags.global) {
        memcpy(global_export, global.export_name.data, global.export_name.length);
        global_export[global.export_name.length] = '\0';
        ta_tinyscript_cbor_writer_init(&writer, &global_name);
        ta_tinyscript_cbor_write_text(&writer, global.name);
        if (ta_tinyscript_cbor_writer_end(&writer) != TA_TINYSCRIPT_OK) setup = TA_TINYSCRIPT_LIMIT;
    }
    if (setup != TA_TINYSCRIPT_OK) {
        free(arguments.data); free(global_name.data); free(global_export); free((void *)read.data);
        return message("could not encode WebAssembly invocation arguments");
    }
    int code = ta_cli_wasmtime_run(&(ta_cli_wasmtime_request){.runtime = runtime, .module = module,
        .arguments = {arguments.data, arguments.length}, .global_name = {global_name.data, global_name.length},
        .global_export = global_export,
        .merged = merged, .max_memory = options->flags.max_memory ? options->flags.max_memory : machine_memory(),
        .fuel = UINT64_C(1000000000), .context = (void *)options,
        .service = wasm_service, .next = wasm_next, .result = wasm_result});
    free(arguments.data);
    free(global_name.data);
    free(global_export);
    free((void *)read.data);
    /* A trap may have left timers pending. They belong to this run, not the next invocation. */
    free(timers.items);
    timers.items = NULL;
    timers.count = timers.capacity = 0;
    return code;
}

static int process_image(const command *options, ta_tinyscript_bytes image, int disassemble)
{
    if (!disassemble && image.length >= 8 && memcmp(image.data, "\0asm", 4) == 0)
        return execute_wasm(options, image);
    uint8_t *converted = runtime_image(&image, disassemble);
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_program_open(&(ta_tinyscript_program_request){
        .image = image, .allocator = {NULL, cli_allocate, cli_release}}, &program, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        if (status == TA_TINYSCRIPT_LIMIT) fputs("tinyscript: out of memory preparing the image\n", stderr);
        if (diagnostic.message && strcmp(diagnostic.message, "invalid or unsupported program image") == 0 &&
            !(image.length >= 4 && memcmp(image.data, "TSB\0", 4) == 0))
            diagnostic.message = "invalid or unsupported WebAssembly image";
        if (diagnostic.message != NULL)
            fprintf(stderr, "tinyscript: image byte %u: %s\n", diagnostic.offset, diagnostic.message);
        else if (status != TA_TINYSCRIPT_LIMIT)
            fputs("tinyscript: invalid or unsupported WebAssembly image\n", stderr);
        /* WebAssembly without any of tinyscript's sections is some other compiler's module. */
        if (image.length >= 8 && memcmp(image.data, "\0asm", 4) == 0 &&
            custom_section(image, (section_query){"tinyscript.", true}).data == NULL)
            fputs("tinyscript: this WebAssembly module is not a tinyscript image: run it with Node.js, Wasmtime "
                  "or another WebAssembly host\n", stderr);
        free(converted);
        return 1;
    }
    int code;
    if (disassemble) {
        /* The listing's buffer doubles until it fits. */
        ta_tinyscript_buffer output = {NULL, image.length * 32 + 65536, 0};
        for (status = TA_TINYSCRIPT_LIMIT; status == TA_TINYSCRIPT_LIMIT && output.capacity <= SIZE_MAX / 2; output.capacity *= 2) {
            free(output.data);
            output = (ta_tinyscript_buffer){malloc(output.capacity), output.capacity, 0};
            status = output.data != NULL ? ta_tinyscript_disassemble(program, &output) : TA_TINYSCRIPT_INVALID;
            if (status != TA_TINYSCRIPT_LIMIT) break;
        }
        code = status == TA_TINYSCRIPT_OK && print_text((ta_tinyscript_bytes){output.data, output.length}) ?
            0 : message("could not disassemble image");
        free(output.data);
    } else {
        code = execute(options, program);
    }
    ta_tinyscript_program_close(program);
    free(converted);
    return code;
}

/* The command line from the command's name on: spec/cli.xml's tables parse it. */
typedef struct {
    int count;
    char **items;
} argument_list;

/* A -p expression becomes main's return value; the prefix stays on the expression's first line. */
static const char print_prefix[] = "export function main() { return (";
static const char print_suffix[] = "\n); }\n";
static const char eval_name[] = "[eval].ts";
static const char stdin_name[] = "[stdin].ts";

static bool given(const command *options, cli_option_name name)
{
    return (options->flags.given >> name) & 1u;
}

static bool takes(const cli_command_spec *spec, int name)
{
    return (spec->options >> name) & 1u;
}

/* The name closest to a word that names nothing, when it is close enough to be a slip. */
typedef struct {
    const char *best;
    size_t distance;
} suggestion;

/* The Levenshtein distance between two names; SIZE_MAX when there is no memory to count it. */
static size_t edit_distance(const char *left, const char *right)
{
    size_t left_length = strlen(left), right_length = strlen(right);
    size_t *row = malloc((right_length + 1) * sizeof *row);
    if (row == NULL) return SIZE_MAX;
    for (size_t column = 0; column <= right_length; ++column) row[column] = column;
    for (size_t line = 1; line <= left_length; ++line) {
        size_t diagonal = row[0];
        row[0] = line;
        for (size_t column = 1; column <= right_length; ++column) {
            size_t above = row[column];
            size_t replaced = diagonal + (left[line - 1] != right[column - 1]);
            size_t inserted = (above < row[column - 1] ? above : row[column - 1]) + 1;
            row[column] = replaced < inserted ? replaced : inserted;
            diagonal = above;
        }
    }
    size_t distance = row[right_length];
    free(row);
    return distance;
}

static void consider(suggestion *found, const char *word, const char *candidate)
{
    size_t distance = edit_distance(word, candidate);
    if (distance <= 2 && distance < strlen(word) && distance < found->distance) *found = (suggestion){candidate, distance};
}

static const cli_command_spec *find_command(const char *name)
{
    for (size_t index = 0; index < sizeof cli_commands / sizeof cli_commands[0]; ++index)
        if (strcmp(cli_commands[index].name, name) == 0) return &cli_commands[index];
    return NULL;
}

/* spec/cli.xml's tables as the TypeScript layer's cli.table request takes them (apps/cli/cli.ts,
 * Table): {help, version, commands: [{name, hidden, help}], completions: [{shell, lines}]}. */
static void write_cli_table(ta_tinyscript_cbor_writer *writer)
{
    const uint32_t commands = sizeof cli_commands / sizeof cli_commands[0];
    const uint32_t completions = sizeof cli_completions / sizeof cli_completions[0];
    ta_tinyscript_cbor_write_map(writer, 4);
    ta_tinyscript_cbor_write_text(writer, text("help"));
    ta_tinyscript_cbor_write_text(writer, text(cli_help));
    ta_tinyscript_cbor_write_text(writer, text("version"));
    ta_tinyscript_cbor_write_text(writer, text(cli_version));
    ta_tinyscript_cbor_write_text(writer, text("commands"));
    ta_tinyscript_cbor_write_array(writer, commands);
    for (uint32_t index = 0; index < commands; ++index) {
        ta_tinyscript_cbor_write_map(writer, 3);
        ta_tinyscript_cbor_write_text(writer, text("name"));
        ta_tinyscript_cbor_write_text(writer, text(cli_commands[index].name));
        ta_tinyscript_cbor_write_text(writer, text("hidden"));
        ta_tinyscript_cbor_write_simple(writer, cli_commands[index].hidden ? TA_TINYSCRIPT_CBOR_TRUE : TA_TINYSCRIPT_CBOR_FALSE);
        ta_tinyscript_cbor_write_text(writer, text("help"));
        ta_tinyscript_cbor_write_text(writer, text(cli_commands[index].help));
    }
    ta_tinyscript_cbor_write_text(writer, text("completions"));
    ta_tinyscript_cbor_write_array(writer, completions);
    for (uint32_t index = 0; index < completions; ++index) {
        uint32_t lines = 0;
        while (cli_completions[index].lines[lines] != NULL) ++lines;
        ta_tinyscript_cbor_write_map(writer, 2);
        ta_tinyscript_cbor_write_text(writer, text("shell"));
        ta_tinyscript_cbor_write_text(writer, text(cli_completions[index].shell));
        ta_tinyscript_cbor_write_text(writer, text("lines"));
        ta_tinyscript_cbor_write_array(writer, lines);
        for (uint32_t line = 0; line < lines; ++line) ta_tinyscript_cbor_write_text(writer, text(cli_completions[index].lines[line]));
    }
}

/* An action of the TypeScript layer (apps/cli/cli.ts), with its operand when it takes one: its exit
 * status. */
static int typescript_action(const char *action, const char *operand)
{
    const char *const arguments[] = {action, operand};
    return shell_run(&(shell_run_request){arguments, operand != NULL ? 2 : 1, write_cli_table});
}

/* --max-memory's bytes: a number, and a unit in any case: B, K, KB or KiB, M, MB or MiB, G, GB or
 * GiB, each a power of 1024. */
static int parse_size(const char *text, size_t *size)
{
    static const struct { const char *name; unsigned shift; } units[] = {
        {"", 0}, {"b", 0}, {"k", 10}, {"kb", 10}, {"kib", 10}, {"m", 20}, {"mb", 20}, {"mib", 20},
        {"g", 30}, {"gb", 30}, {"gib", 30},
    };
    char *end = NULL;
    errno = 0;
    unsigned long long amount = strtoull(text, &end, 10);
    if (text[0] < '0' || text[0] > '9' || errno != 0 || amount == 0) return 0;
    for (size_t index = 0; index < sizeof units / sizeof units[0]; ++index) {
        if (strcasecmp(end, units[index].name) != 0) continue;
        if (amount > (SIZE_MAX >> units[index].shift)) return 0;
        *size = (size_t)amount << units[index].shift;
        return 1;
    }
    return 0;
}

static int parse_value(const cli_option_spec *spec, const char *text, cli_value *value)
{
    *value = (cli_value){.text = text};
    if (spec->kind == CLI_SIZE && !parse_size(text, &value->size)) {
        fprintf(stderr, "tinyscript: --%s takes bytes, or a number with a unit (512k, 64M, 64MiB, 1gb), not %s\n", spec->name, text);
        return 0;
    }
    if (spec->kind != CLI_CHOICE) return 1;
    for (uint32_t index = 0; index < spec->choice_count; ++index)
        if (strcmp(spec->choices[index].name, text) == 0) {
            value->choice = spec->choices[index].value;
            return 1;
        }
    fprintf(stderr, "tinyscript: --%s takes ", spec->name);
    for (uint32_t index = 0; index < spec->choice_count; ++index)
        fprintf(stderr, "%s%s", index == 0 ? "" : index + 1 == spec->choice_count ? " or " : ", ", spec->choices[index].name);
    fprintf(stderr, ", not %s\n", text);
    return 0;
}

/* A long flag's name, ended by = or the argument's end; CLI_OPTION_COUNT when no option has it. */
static int find_long_option(const char *start, size_t length)
{
    for (int name = 0; name < CLI_OPTION_COUNT; ++name)
        if (strlen(cli_option_specs[name].name) == length && strncmp(cli_option_specs[name].name, start, length) == 0) return name;
    return CLI_OPTION_COUNT;
}

static int unknown_flag(const command *options, const char *start, size_t length)
{
    char *word = strndup(start, length);
    suggestion found = {NULL, SIZE_MAX};
    for (int name = 0; word != NULL && name < CLI_OPTION_COUNT; ++name)
        if (takes(options->spec, name)) consider(&found, word, cli_option_specs[name].name);
    fprintf(stderr, "tinyscript: unknown flag --%.*s", (int)length, start);
    if (found.best != NULL) fprintf(stderr, " (did you mean --%s?)", found.best);
    fputc('\n', stderr);
    free(word);
    return 0;
}

/* A flag the option table knows but this command does not take: which visible command does. */
static int misplaced_flag(const command *options, int name)
{
    const char *owner = NULL;
    for (size_t index = 0; owner == NULL && index < sizeof cli_commands / sizeof cli_commands[0]; ++index)
        if (!cli_commands[index].hidden && takes(&cli_commands[index], name)) owner = cli_commands[index].name;
    fprintf(stderr, "tinyscript: %s does not take --%s", options->named ? options->spec->name : "running a file",
            cli_option_specs[name].name);
    if (owner != NULL) fprintf(stderr, " (%s does)", owner);
    fputc('\n', stderr);
    return 0;
}

/* The flag at *index, and its value: after = or attached to a short flag, else the next argument. */
static int parse_flag(command *options, const argument_list *list, int *index)
{
    const char *argument = list->items[*index];
    const char *value = NULL;
    int name = CLI_OPTION_COUNT;
    if (argument[1] == '-') {
        const char *start = argument + 2, *equals = strchr(start, '=');
        size_t length = equals != NULL ? (size_t)(equals - start) : strlen(start);
        value = equals != NULL ? equals + 1 : NULL;
        name = find_long_option(start, length);
        if (name == CLI_OPTION_COUNT) return unknown_flag(options, start, length);
    } else {
        for (int candidate = 0; candidate < CLI_OPTION_COUNT; ++candidate)
            if (cli_option_specs[candidate].short_name == argument[1]) name = candidate;
        if (name == CLI_OPTION_COUNT) {
            fprintf(stderr, "tinyscript: unknown flag -%c\n", argument[1]);
            return 0;
        }
        value = argument[2] != '\0' ? argument + 2 : NULL;
    }
    if (!takes(options->spec, name)) return misplaced_flag(options, name);
    const cli_option_spec *spec = &cli_option_specs[name];
    cli_value parsed = {0};
    if (spec->kind == CLI_FLAG && value != NULL) {
        fprintf(stderr, "tinyscript: --%s takes no value\n", spec->name);
        return 0;
    }
    if (spec->kind != CLI_FLAG) {
        if (value == NULL && *index + 1 >= list->count) {
            fprintf(stderr, "tinyscript: --%s needs a value\n", spec->name);
            return 0;
        }
        if (value == NULL) value = list->items[++*index];
        if (!parse_value(spec, value, &parsed)) return 0;
    }
    cli_store(&options->flags, (cli_option_name)name, &parsed);
    return 1;
}

/* What a command's operand is called in a complaint about their count. */
static const char *operand_noun(const cli_command_spec *spec)
{
    if (spec->action == CLI_ACTION_HELP) return "COMMAND";
    return spec->action == CLI_ACTION_COMPLETIONS ? "SHELL" : "FILE";
}

/* What the flags need of each other and the operands' count, once all are read. */
static int check_arguments(const command *options)
{
    const cli_command_spec *spec = options->spec;
    const char *command_name = options->named ? spec->name : "tinyscript";
    if (options->operand_count < spec->min_operands) {
        fprintf(stderr, "tinyscript: %s needs a %s\n", command_name, operand_noun(spec));
        return 0;
    }
    if (options->operand_count > spec->max_operands) {
        fprintf(stderr, "tinyscript: %s takes one %s, not %s\n", command_name, operand_noun(spec),
                options->operands[spec->max_operands]);
        return 0;
    }
    if (given(options, CLI_OPTION_EVAL) && given(options, CLI_OPTION_PRINT)) {
        fputs("tinyscript: -e and -p are two programs; give one\n", stderr);
        return 0;
    }
    for (size_t index = 0; index < sizeof cli_requirements / sizeof cli_requirements[0]; ++index) {
        const cli_requirement *requirement = &cli_requirements[index];
        if (!given(options, requirement->option)) continue;
        if (given(options, requirement->required) && (requirement->required_text == NULL ||
            cli_choice_of(&options->flags, requirement->required) == requirement->required_value)) continue;
        fprintf(stderr, "tinyscript: --%s needs --%s%s%s\n", cli_option_specs[requirement->option].name,
                cli_option_specs[requirement->required].name, requirement->required_text ? " " : "",
                requirement->required_text ? requirement->required_text : "");
        return 0;
    }
    host_global parts;
    if (given(options, CLI_OPTION_GLOBAL) && !host_global_parts(options->flags.global, &parts)) {
        fputs("tinyscript: --global takes NAME=FILE#EXPORT\n", stderr);
        return 0;
    }
    if (given(options, CLI_OPTION_GLOBAL) && options->program_argument_count != 0) {
        fprintf(stderr, "tinyscript: a Script run with --global takes no arguments after FILE, not %s\n",
                options->program_arguments[0]);
        return 0;
    }
    if (given(options, CLI_OPTION_RUNTIME) && (given(options, CLI_OPTION_LINK) || options->flags.no_link)) {
        fprintf(stderr, "tinyscript: --runtime and --%s both say what to link; give one\n", options->flags.no_link ? "no-link" : "link");
        return 0;
    }
    if (options->operand_count > 1 && options->spec->action == CLI_ACTION_BUILD && !out_directory(options)) {
        fprintf(stderr, "tinyscript: build writes an image per FILE; for %u files --out names a directory (end it in /)\n",
                (unsigned)options->operand_count);
        return 0;
    }
    return 1;
}

/* Flags until the first operand. For a command whose program takes arguments (rest), the first
 * operand is FILE and what follows is the program's, a -- right after FILE skipped; with -e or -p
 * every operand is the program's. A -- before FILE ends the flags. */
static int parse_arguments(command *options, argument_list list)
{
    options->operands = calloc((size_t)list.count + 1, sizeof *options->operands);
    if (options->operands == NULL) {
        message("could not allocate the operands");
        return 0;
    }
    bool operands_only = false;
    for (int index = 0; index < list.count; ++index) {
        char *argument = list.items[index];
        if (!operands_only && strcmp(argument, "--") == 0) {
            operands_only = true;
            continue;
        }
        if (!operands_only && argument[0] == '-' && argument[1] != '\0') {
            if (!parse_flag(options, &list, &index)) return 0;
            continue;
        }
        if (!options->spec->rest) {
            options->operands[options->operand_count++] = argument;
            continue;
        }
        int first = index;
        if (!given(options, CLI_OPTION_EVAL) && !given(options, CLI_OPTION_PRINT)) {
            options->operands[options->operand_count++] = argument;
            first = index + 1;
            if (!operands_only && first < list.count && strcmp(list.items[first], "--") == 0) ++first;
        }
        options->program_arguments = list.items + first;
        options->program_argument_count = (uint32_t)(list.count - first);
        break;
    }
    /* --global binds a global for a Script: it makes the entry one. */
    if (options->flags.global != NULL) options->flags.script = true;
    /* --help and --version answer whatever else the command line lacks. */
    return options->flags.help || options->flags.version || check_arguments(options);
}

/* All of a stream, as standard input gives a program. */
static int read_stream(FILE *stream, ta_tinyscript_bytes *bytes)
{
    size_t capacity = 65536, length = 0;
    uint8_t *data = malloc(capacity);
    while (data != NULL) {
        length += fread(data + length, 1, capacity - length, stream);
        if (length < capacity) break;
        uint8_t *grown = capacity <= SIZE_MAX / 2 ? realloc(data, capacity * 2) : NULL;
        if (grown == NULL) free(data);
        data = grown;
        capacity *= 2;
    }
    if (data == NULL || ferror(stream)) {
        free(data);
        return 0;
    }
    *bytes = (ta_tinyscript_bytes){data, length};
    return 1;
}

/* Inspection uses a merged image's embedded program for its listing. Running keeps the complete
 * bytes so Wasmtime executes the merged module itself. */
static ta_tinyscript_bytes read_image(const char *path, bool running)
{
    ta_tinyscript_bytes image = read_file(path);
    if (image.data == NULL) {
        fprintf(stderr, "tinyscript: cannot read %s: %s\n", path, strerror(errno));
        return image;
    }
    if (running) return image;
    ta_tinyscript_bytes embedded = custom_section(image, (section_query){"tinyscript.module", false});
    if (embedded.data == NULL || custom_section(image, (section_query){"tinyscript.abi", false}).data != NULL) return image;
    uint8_t *copy = malloc(embedded.length + 1);
    if (copy != NULL) memcpy(copy, embedded.data, embedded.length);
    else message("could not allocate the standalone module's program");
    free((void *)image.data);
    return (ta_tinyscript_bytes){copy, embedded.length};
}

/* Whether path names an image: bytecode (.tsb) or WebAssembly (.wasm). */
static bool image_file(const char *path)
{
    return suffix(path, ".tsb") || suffix(path, ".wasm");
}

/* FILE as an image or a source; a source given as text when options->source holds one. */
static ta_tinyscript_bytes program_image(const command *options)
{
    if (options->source.data != NULL || !image_file(options->path)) {
        const char *entry = NULL;
        return compile(options, &entry);
    }
    return read_image(options->path, options->spec->action == CLI_ACTION_RUN);
}

/* The command the main program runs: an agent's run copies it (agents_run). */
static const command *main_command;
static const char agent_name[] = "[agent].js";

/* An agent of test262's $262.agent (apps/cli/agents.c): its source runs as a Script, its $262 from the
 * main program's --global module, whose agent262 export makes an agent's. */
int agents_run(ta_tinyscript_bytes source)
{
    const char *global = main_command ? main_command->flags.global : NULL, *hash = global ? strrchr(global, '#') : NULL;
    if (hash == NULL) return message("an agent needs the --global module of test262's host");
    size_t head = (size_t)(hash - global) + 1;
    char *agent_global = malloc(head + sizeof "agent262");
    if (agent_global == NULL) return message("could not allocate the agent's --global");
    memcpy(agent_global, global, head);
    memcpy(agent_global + head, "agent262", sizeof "agent262");
    command options = *main_command;
    options.flags.global = agent_global;
    options.flags.script = true;
    options.flags.eval = options.flags.print = NULL;
    options.source = source;
    options.source_name = agent_name;
    options.source_prefix = options.source_suffix = 0;
    options.path = NULL;
    options.program_arguments = NULL;
    options.program_argument_count = 0;
    ta_tinyscript_bytes image = program_image(&options);
    int code = image.data != NULL ? process_image(&options, image, 0) : 1;
    free((void *)image.data);
    free(agent_global);
    return code;
}

static int run_action(command *options)
{
    main_command = options;
    if (options->flags.cannot_block) agents_cannot_block();
    locale_directory = options->flags.locale_data;
    time_zone_directory = options->flags.time_zone_data;
    host_replies_directory = options->flags.host_replies;
    char *wrapped = NULL;
    ta_tinyscript_bytes input = {0};
    if (options->flags.print != NULL) {
        /* The expression without the semicolons and spaces it may end with, as main's result. */
        size_t length = strlen(options->flags.print);
        while (length && (options->flags.print[length - 1] == ';' || strchr(" \t\r\n", options->flags.print[length - 1]))) --length;
        size_t total = sizeof print_prefix - 1 + length + sizeof print_suffix;
        wrapped = malloc(total);
        if (wrapped == NULL) return message("could not allocate the program");
        snprintf(wrapped, total, "%s%.*s%s", print_prefix, (int)length, options->flags.print, print_suffix);
        options->source = text(wrapped);
        options->source_prefix = sizeof print_prefix - 1;
        options->source_suffix = sizeof print_suffix - 1;
        options->source_name = eval_name;
    } else if (options->flags.eval != NULL) {
        options->source = text(options->flags.eval);
        options->source_name = eval_name;
    } else if (options->operand_count == 0 || strcmp(options->operands[0], "-") == 0) {
        if (options->operand_count == 0 && isatty(STDIN_FILENO))
            return message("no program to run: give a FILE, -e CODE, or a program on standard input");
        if (!read_stream(stdin, &input)) return message("cannot read standard input");
        options->source = input;
        options->source_name = stdin_name;
    } else {
        options->path = options->operands[0];
    }
    ta_tinyscript_bytes image = program_image(options);
    int code = image.data != NULL ? process_image(options, image, 0) : 1;
    free((void *)image.data);
    free((void *)input.data);
    free(wrapped);
    return code;
}

/* The runtime a wasm-host build links with: --runtime's full (the default) or core, built into the
 * tool, or its file; --link's file. None with --no-link, for compile without --link, and for another
 * target. *read is a file read, to free; 0 when the runtime is missing, which it reports. */
static int build_runtime(const command *options, ta_tinyscript_bytes *runtime, ta_tinyscript_bytes *read)
{
    *runtime = *read = (ta_tinyscript_bytes){0};
    const char *chosen = options->flags.link ? options->flags.link : options->flags.runtime ? options->flags.runtime : "full";
    bool building = options->spec->action == CLI_ACTION_BUILD;
    if (options->flags.no_link || options->flags.target != TA_TINYSCRIPT_TARGET_WASM || (!building && !options->flags.link))
        return 1;
    bool core = !options->flags.link && strcmp(chosen, "core") == 0, full = !options->flags.link && strcmp(chosen, "full") == 0;
    if (core || full) {
        *runtime = core ? runtime_core : runtime_full;
        if (runtime->length != 0) return 1;
        fprintf(stderr, "tinyscript: this tinyscript was built without %s to link with (mise run wasm-host:build "
                "builds one with it): --runtime names a file, --no-link writes the module alone\n",
                core ? "tinyscript-runtime-core.wasm" : "tinyscript-runtime.wasm");
        return 0;
    }
    *runtime = *read = read_file(chosen);
    if (read->data != NULL) return 1;
    fprintf(stderr, "tinyscript: cannot read the runtime %s: %s\n", chosen, strerror(errno));
    return 0;
}

/* build and compile: an image written to a file. build names it after FILE, a directory included,
 * and links a wasm-host module with the runtime --runtime chooses unless --no-link; compile names it
 * after the entry and links only with --link. */
static int build_one(command *options, ta_tinyscript_bytes runtime)
{
    if (image_file(options->path)) return message("an image is built already; build takes a source");
    const char *entry = NULL;
    ta_tinyscript_bytes image = compile(options, &entry);
    int result = 1;
    if (image.data != NULL && runtime.data != NULL && !link_runtime(runtime, &image)) {
        result = message("cannot link the module with the runtime");
    } else if (image.data != NULL) {
        char *stem = options->spec->action == CLI_ACTION_BUILD ? image_stem(options->path, is_directory(options->path)) :
            image_stem(entry, false);
        char *path = output_path(options, stem);
        result = path != NULL ? write_image(image, path) : message("cannot construct output path");
        free(path);
        free(stem);
    }
    free((void *)image.data);
    return result;
}

/* Each FILE built on its own: a failure is reported and the others still build. */
static int build_action(command *options)
{
    ta_tinyscript_bytes runtime, read;
    if (!build_runtime(options, &runtime, &read)) return 1;
    int failed = 0;
    for (uint32_t index = 0; index < options->operand_count; ++index) {
        options->path = options->operands[index];
        if (build_one(options, runtime) != 0) failed = 1;
    }
    free((void *)read.data);
    return failed;
}

/* check: each FILE compiled and dropped; the diagnostics are compile's. */
static int check_action(command *options)
{
    int failed = 0;
    for (uint32_t index = 0; index < options->operand_count; ++index) {
        options->path = options->operands[index];
        const char *entry = NULL;
        ta_tinyscript_bytes image = compile(options, &entry);
        if (image.data == NULL) failed = 1;
        free((void *)image.data);
    }
    return failed;
}

/* inspect: an image disassembled, a source's compiled with its functions named first. */
static int inspect_action(command *options)
{
    options->path = options->operands[0];
    options->flags.debug = true;
    ta_tinyscript_bytes image = program_image(options);
    int code = image.data != NULL ? process_image(options, image, 1) : 1;
    free((void *)image.data);
    return code;
}

/* A first argument that is neither a command nor a file, when it looks like a misspelt command: a
 * word without a dot or slash that names nothing on disk. The TypeScript layer says so, with the
 * nearest command. */
static bool unknown_command(const char *word)
{
    struct stat status;
    return word[0] != '-' && strchr(word, '.') == NULL && strchr(word, '/') == NULL && stat(word, &status) != 0;
}

int main(int count, char **arguments)
{
    command options = {0};
    options.spec = count > 1 ? find_command(arguments[1]) : NULL;
    options.named = options.spec != NULL;
    if (!options.named) options.spec = &cli_commands[CLI_DEFAULT_COMMAND];
    /* Nothing to do and nothing piped in: the help. What the tool says of itself is the TypeScript
     * layer's (apps/cli/cli.ts). */
    if (count < 2 && isatty(STDIN_FILENO)) return typescript_action("help", NULL);
    if (!options.named && count > 1 && unknown_command(arguments[1])) return typescript_action("unknown", arguments[1]);
    int skip = options.named ? 2 : 1;
    int code;
    if (!parse_arguments(&options, (argument_list){count - skip, arguments + skip})) {
        fprintf(stderr, "tinyscript: see tinyscript help%s%s\n", options.named ? " " : "", options.named ? options.spec->name : "");
        code = 1;
    } else if (options.flags.help) {
        code = typescript_action("help", options.named ? options.spec->name : NULL);
    } else if (options.flags.version) {
        code = typescript_action("version", NULL);
    } else if (options.spec->action == CLI_ACTION_HELP) {
        code = typescript_action("help", options.operand_count != 0 ? options.operands[0] : NULL);
    } else if (options.spec->action == CLI_ACTION_COMPLETIONS) {
        code = typescript_action("completions", options.operands[0]);
    } else {
        switch (options.spec->action) {
        case CLI_ACTION_RUN: code = run_action(&options); break;
        case CLI_ACTION_BUILD:
        case CLI_ACTION_COMPILE: code = build_action(&options); break;
        case CLI_ACTION_CHECK: code = check_action(&options); break;
        case CLI_ACTION_INSPECT: code = inspect_action(&options); break;
        default: code = 1; break;
        }
    }
    free(options.operands);
    return code;
}
