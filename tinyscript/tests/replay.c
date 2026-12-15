/* Replay a transcript on Tinyscript.
 *
 *   replay [--source NAME | --javascript NAME] DATA.cbor
 *
 * DATA is a transcript compiled by tests/transcripts/compile.xq. The driver
 * compiles its sources with the public API, starts the program, answers each
 * tinyscript:host request from the transcript and checks the output, the
 * result and the exit. A request that differs from the expected one stops
 * the run with both shown. --source prints a module as Tinyscript gets it,
 * --javascript as QuickJS-ng gets it, its types erased.
 * Exit status: 0 when the run matches the transcript, 1 when it does not. */
#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"
#include "transcripts/replay-data.h"

#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    COMPILE_BYTES = 64 * 1024 * 1024,
    IMAGE_BYTES = 16 * 1024 * 1024,
    PACKET_BYTES = 1024 * 1024,
    EXECUTOR_BYTES = 384 * 1024,
    SLICE = 100000000,
    SLICES = 100,
};
/* What a program's heap may grow to: the CLI's default is the machine's memory; a replay keeps to 4 GiB. */
static const size_t RUN_CEILING = (size_t)4 << 30;

typedef struct {
    session session;
    const replay *replay;
    ta_tinyscript_source *sources;
    ta_tinyscript_session *invocation;
} driver;

static ta_tinyscript_bytes engine_bytes(replay_bytes bytes)
{
    return (ta_tinyscript_bytes){bytes.data, bytes.length};
}

static bool read_source(const replay *data, ta_tinyscript_bytes name, ta_tinyscript_bytes *source);

static void diagnose(const driver *state, ta_tinyscript_diagnostic diagnostic, const char *stage)
{
    /* The source by its name, from the replay or the checkout as the compiler read it: the index also
     * counts sources the compiler added itself. */
    ta_tinyscript_bytes text = {0};
    bool found = diagnostic.message != NULL && diagnostic.name.data != NULL &&
        read_source(state->replay, diagnostic.name, &text);
    if (!found) {
        /* Whatever the diagnostic holds, so a failure without a place still says what failed. */
        fprintf(stderr, "%s failed: %s (source %u %.*s, byte %u)\n", stage, diagnostic.message ? diagnostic.message : "no message",
                diagnostic.source, (int)diagnostic.name.length, diagnostic.name.data ? (const char *)diagnostic.name.data : "",
                diagnostic.offset);
        return;
    }
    size_t line = 1, column = 1;
    for (size_t index = 0; index < diagnostic.offset && index < text.length; ++index) {
        if (text.data[index] == '\n') { ++line; column = 1; }
        else ++column;
    }
    fprintf(stderr, "%s: %.*s:%zu:%zu: %s\n", stage, (int)diagnostic.name.length,
            (const char *)diagnostic.name.data, line, column, diagnostic.message);
}

/* A source the compiler asks for (corpus/README.md, "Transcripts"): one of the replay's by its path below
 * tinyscript/ (a test program, its harness's specifiers rewritten), else the file at that path in the
 * checkout, read as the CLI reads it, so packages resolve through corpus/node_modules by the
 * compiler's own rules. The bytes stay until the driver exits. */
static bool read_source(const replay *data, ta_tinyscript_bytes name, ta_tinyscript_bytes *source)
{
    for (size_t index = 0; index < data->source_count; ++index)
        if (data->sources[index].path.length == name.length &&
            memcmp(data->sources[index].path.data, name.data, name.length) == 0) {
            *source = engine_bytes(data->sources[index].text);
            return true;
        }
    char *path = replay_allocate(name.length + 1);
    memcpy(path, name.data, name.length);
    path[name.length] = 0;
    struct stat status;
    FILE *file = stat(path, &status) == 0 && S_ISREG(status.st_mode) ? fopen(path, "rb") : NULL;
    free(path);
    if (file == NULL) return false;
    uint8_t *bytes = replay_allocate((size_t)status.st_size + 1);
    size_t length = fread(bytes, 1, (size_t)status.st_size, file);
    fclose(file);
    *source = (ta_tinyscript_bytes){bytes, length};
    return true;
}

/* The reply to a source.read request: [2, id, bytes] with the file, or [3, id, {"name":
 * "NotFoundError"}] without one; its bytes stay until the driver exits. False for a request that
 * is no source.read. */
static bool source_reply(const replay *data, ta_tinyscript_bytes message, ta_tinyscript_bytes *reply)
{
    ta_tinyscript_cbor_frame frame;
    ta_tinyscript_cbor_item items[2];
    if (ta_tinyscript_cbor_read_frame(message, &frame) != TA_TINYSCRIPT_OK) return false;
    ta_tinyscript_cbor_document document = {frame.arguments, items, 2, 0};
    if (ta_tinyscript_cbor_decode(&document) != TA_TINYSCRIPT_OK || document.count != 2 ||
        items[1].kind != TA_TINYSCRIPT_CBOR_TEXT) return false;
    ta_tinyscript_bytes file;
    bool found = read_source(data, items[1].bytes, &file);
    ta_tinyscript_buffer output = {NULL, 0, 0};
    for (;;) {
        ta_tinyscript_cbor_writer writer;
        ta_tinyscript_cbor_writer_init(&writer, &output);
        ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){
            .kind = found ? TA_TINYSCRIPT_FRAME_REPLY : TA_TINYSCRIPT_FRAME_THROWN, .id = frame.id});
        if (found) ta_tinyscript_cbor_write_bytes(&writer, file);
        else {
            ta_tinyscript_cbor_write_map(&writer, 1);
            ta_tinyscript_cbor_write_text(&writer, (ta_tinyscript_bytes){(const uint8_t *)"name", 4});
            ta_tinyscript_cbor_write_text(&writer, (ta_tinyscript_bytes){(const uint8_t *)"NotFoundError", 13});
        }
        ta_tinyscript_status status = ta_tinyscript_cbor_writer_end(&writer);
        if (status == TA_TINYSCRIPT_OK) {
            *reply = (ta_tinyscript_bytes){output.data, output.length};
            return true;
        }
        /* LIMIT says how large the reply is: it is written again into that much. */
        if (status != TA_TINYSCRIPT_LIMIT || output.data != NULL) return false;
        output = (ta_tinyscript_buffer){replay_allocate(output.length), output.length, 0};
    }
}

/* A resumable compile (d-compile-rounds) driven to its end: each round's source.read requests
 * answered once the round waits. */
static ta_tinyscript_status compile_rounds(const replay *data, const ta_tinyscript_compile_start *start,
                                           ta_tinyscript_compile_result *result)
{
    ta_tinyscript_compilation *compilation;
    ta_tinyscript_status status = ta_tinyscript_compile_begin(start, &compilation);
    if (status != TA_TINYSCRIPT_OK) return status;
    ta_tinyscript_bytes *replies = NULL;
    size_t count = 0, capacity = 0, answered = 0;
    ta_tinyscript_step step;
    for (;;) {
        status = ta_tinyscript_compile_run(compilation, result, &step);
        if (status == TA_TINYSCRIPT_NOTIFY) {
            if (count == capacity) {
                capacity = capacity ? capacity * 2 : 64;
                ta_tinyscript_bytes *grown = replay_allocate(capacity * sizeof *grown);
                if (count) memcpy(grown, replies, count * sizeof *grown);
                free(replies);
                replies = grown;
            }
            if (!source_reply(data, step.message, &replies[count])) break;
            ++count;
            continue;
        }
        if (status != TA_TINYSCRIPT_WAITING) break;
        for (; answered < count; ++answered)
            if (ta_tinyscript_compile_reply(compilation, replies[answered]) != TA_TINYSCRIPT_OK) break;
        if (answered < count) break;
    }
    ta_tinyscript_compile_close(compilation);
    free(replies);
    if (status == TA_TINYSCRIPT_DONE) return TA_TINYSCRIPT_OK;
    if (status == TA_TINYSCRIPT_NOTIFY || status == TA_TINYSCRIPT_WAITING) {
        result->diagnostic = (ta_tinyscript_diagnostic){"could not answer the compiler's source.read request", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    return status;
}

static ta_tinyscript_program *prepare(driver *state)
{
    const replay *data = state->replay;
    /* The entry alone, by its path: the compiler asks for the rest (read_source). */
    state->sources = replay_allocate(sizeof(ta_tinyscript_source));
    state->sources[0] = (ta_tinyscript_source){engine_bytes(data->sources[0].path), engine_bytes(data->sources[0].text)};
    /* A workspace or an image buffer that ran out is doubled and the compile run again, as the CLI
     * does, up to 1 GiB each; any other result stands. */
    size_t workspace = COMPILE_BYTES, image = IMAGE_BYTES;
    ta_tinyscript_compile_request request;
    ta_tinyscript_compile_result compiled;
    void *discovery;
    for (;;) {
        request = (ta_tinyscript_compile_request){
            .sources = state->sources, .source_count = 1, .entry_source = 0,
            .workspace = {replay_allocate(workspace), workspace, 0},
        };
        discovery = replay_allocate(workspace);
        compiled = (ta_tinyscript_compile_result){.image = {replay_allocate(image), image, 0}};
        ta_tinyscript_status status = compile_rounds(data, &(ta_tinyscript_compile_start){&request, {discovery, workspace, 0}}, &compiled);
        if (status == TA_TINYSCRIPT_OK) break;
        const char *named = compiled.diagnostic.message;
        bool output = named != NULL && strstr(named, "output buffer") != NULL;
        bool exhausted = named != NULL && strstr(named, "workspace") != NULL;
        if (status != TA_TINYSCRIPT_LIMIT || (!output && !exhausted) ||
            (output ? image : workspace) >= (size_t)1 << 30) {
            diagnose(state, compiled.diagnostic, "compile");
            return NULL;
        }
        free(request.workspace.data);
        free(discovery);
        free(compiled.image.data);
        if (output) image *= 2;
        else workspace *= 2;
    }
    free(request.workspace.data);
    free(discovery);
    /* The image heap is about 80 KB while it is built, whatever the image's length; a workspace
     * that ran out is doubled and the image opened again, as the compile's is. */
    for (size_t size = compiled.image.length * 32 + 131072 + 98304;; size *= 2) {
        ta_tinyscript_program_request preparation = {.image = {compiled.image.data, compiled.image.length}, .workspace = {replay_allocate(size), size, 0}};
        ta_tinyscript_program *program;
        ta_tinyscript_diagnostic diagnostic = {0};
        ta_tinyscript_status status = ta_tinyscript_program_open(&preparation, &program, &diagnostic);
        if (status == TA_TINYSCRIPT_OK) return program;
        if (status != TA_TINYSCRIPT_LIMIT || size >= (size_t)1 << 30) {
            fprintf(stderr, "prepare: image byte %u: %s\n", diagnostic.offset,
                    diagnostic.message ? diagnostic.message : "invalid image");
            return NULL;
        }
        free(preparation.workspace.data);
    }
}

static void write_head(text *output, uint8_t major, uint64_t argument)
{
    uint8_t bytes[9];
    size_t length = 1;
    if (argument < 24) bytes[0] = (uint8_t)((uint64_t)major << 5 | argument);
    else {
        size_t width = argument < 256 ? 1 : argument < 65536 ? 2 : argument <= UINT32_MAX ? 4 : 8;
        bytes[0] = (uint8_t)((unsigned)major << 5 | (width == 1 ? 24 : width == 2 ? 25 : width == 4 ? 26 : 27));
        for (size_t index = 0; index < width; ++index)
            bytes[1 + index] = (uint8_t)(argument >> (8 * (width - 1 - index)));
        length = 1 + width;
    }
    text_append(output, (const char *)bytes, length);
}

static void write_number(text *output, double number)
{
    if (number >= 0 && number < 9007199254740992.0 && number == (double)(uint64_t)number) {
        write_head(output, 0, (uint64_t)number);
        return;
    }
    uint64_t bits;
    memcpy(&bits, &number, sizeof bits);
    uint8_t bytes[9] = {0xfb};
    for (size_t index = 0; index < 8; ++index) bytes[1 + index] = (uint8_t)(bits >> (8 * (7 - index)));
    text_append(output, (const char *)bytes, sizeof bytes);
}

/* Reply [2, id, value], or [3, id, error] for a host request whose reply throws (host protocol
 * version 2, d-thrown-reply). An intrinsic's value is a number. */
typedef struct { uint64_t id; const step *answer; double number; } reply_plan;

static bool reply(driver *state, const reply_plan *plan)
{
    text message = {0};
    write_head(&message, 4, 3);
    write_head(&message, 0, plan->answer != NULL && plan->answer->throws ? 3 : 2);
    write_head(&message, 0, plan->id);
    if (plan->answer != NULL) {
        text_append(&message, (const char *)plan->answer->reply.span.data, plan->answer->reply.span.length);
    } else {
        write_number(&message, plan->number);
    }
    ta_tinyscript_status status = ta_tinyscript_reply(state->invocation,
        (ta_tinyscript_bytes){(const uint8_t *)message.data, message.length});
    free(message.data);
    if (status != TA_TINYSCRIPT_OK) session_fail(&state->session, "Tinyscript refused the reply");
    return status == TA_TINYSCRIPT_OK;
}

/* A timer's reply, [2, id, undefined]. */
static bool timer_reply(driver *state, uint64_t id)
{
    text message = {0};
    write_head(&message, 4, 3);
    write_head(&message, 0, 2);
    write_head(&message, 0, id);
    text_append(&message, "\xf7", 1);
    ta_tinyscript_status status = ta_tinyscript_reply(state->invocation,
        (ta_tinyscript_bytes){(const uint8_t *)message.data, message.length});
    free(message.data);
    if (status != TA_TINYSCRIPT_OK) session_fail(&state->session, "Tinyscript refused a timer's reply");
    return status == TA_TINYSCRIPT_OK;
}

/* A frame the run paused on (the host protocol): a notification, [4, method, arguments], is
 * taken (console.write logged) with no reply; a request, [0, id, method, arguments], is answered. */
static bool effect(driver *state, ta_tinyscript_bytes message)
{
    replay_bytes input = {message.data, message.length};
    value packet;
    bool notification = value_read(&input, &packet) && packet.kind == VALUE_ARRAY && packet.count == 3 &&
        packet.items[0].kind == VALUE_NUMBER && packet.items[0].number == 4;
    if (notification) {
        const value *arguments = &packet.items[2];
        bool one = packet.items[1].kind == VALUE_STRING && arguments->kind == VALUE_ARRAY && arguments->count == 1;
        if (one && bytes_equal(packet.items[1].bytes, bytes_of("timer.cancel")) && arguments->items[0].kind == VALUE_NUMBER) {
            session_timer_cancel(&state->session, (uint64_t)arguments->items[0].number);
            return true;
        }
        if (!one || !bytes_equal(packet.items[1].bytes, bytes_of("console.write"))) {
            session_fail(&state->session, "a notification that is not [4, \"console.write\", [value]] or [4, \"timer.cancel\", [id]]");
            return false;
        }
        value logged = arguments->items[0];
        if (logged.kind == VALUE_BYTES) logged.kind = VALUE_STRING; /* The CLI's text is UTF-8 bytes. */
        session_log(&state->session, &logged);
        return true;
    }
    if (packet.kind == VALUE_ARRAY && packet.count == 4 && packet.items[0].kind == VALUE_NUMBER && packet.items[0].number == 1 &&
        packet.items[1].kind == VALUE_NUMBER && packet.items[2].kind == VALUE_STRING &&
        bytes_equal(packet.items[2].bytes, bytes_of("timer.set")) && packet.items[3].kind == VALUE_ARRAY &&
        packet.items[3].count == 1 && packet.items[3].items[0].kind == VALUE_NUMBER) {
        /* setTimeout's async request: answered when the run has nothing else to do (run). */
        session_timer_set(&state->session, (uint64_t)packet.items[1].number, packet.items[3].items[0].number);
        return true;
    }
    if (packet.kind != VALUE_ARRAY || packet.count != 4 || packet.items[0].kind != VALUE_NUMBER ||
        packet.items[0].number != 0 || packet.items[1].kind != VALUE_NUMBER || packet.items[2].kind != VALUE_STRING ||
        packet.items[3].kind != VALUE_ARRAY) {
        session_fail(&state->session, "a host request that is not [0, id, method, arguments] or [1, id, \"timer.set\", [delay]]");
        return false;
    }
    reply_plan plan = {.id = (uint64_t)packet.items[1].number};
    replay_bytes method = packet.items[2].bytes;
    const value *arguments = &packet.items[3];
    if (bytes_equal(method, bytes_of("clock.now"))) {
        plan.number = session_now(&state->session);
    } else if (bytes_equal(method, bytes_of("random.next"))) {
        plan.number = session_random(&state->session);
    } else {
        request_call call = {method, arguments};
        if (!session_request(&state->session, &call, &plan.answer)) return false;
    }
    return reply(state, &plan);
}

static bool read_value(const driver *state, value *result)
{
    ta_tinyscript_value read;
    ta_tinyscript_buffer storage = {0};
    ta_tinyscript_status status = ta_tinyscript_read_result(state->invocation, &storage, &read);
    if (status == TA_TINYSCRIPT_LIMIT && storage.length != 0) {
        storage = (ta_tinyscript_buffer){replay_allocate(storage.length), storage.length, 0};
        status = ta_tinyscript_read_result(state->invocation, &storage, &read);
    }
    if (status != TA_TINYSCRIPT_OK) return false;
    *result = (value){0};
    switch (read.kind) {
    case TA_TINYSCRIPT_UNDEFINED_VALUE: result->kind = VALUE_UNDEFINED; break;
    case TA_TINYSCRIPT_NULL_VALUE: result->kind = VALUE_NULL; break;
    case TA_TINYSCRIPT_BOOLEAN_VALUE: result->kind = read.number != 0 ? VALUE_TRUE : VALUE_FALSE; break;
    case TA_TINYSCRIPT_NUMBER_VALUE: result->kind = VALUE_NUMBER; result->number = read.number; break;
    case TA_TINYSCRIPT_STRING_VALUE: {
        ta_tinyscript_buffer utf8 = {replay_allocate(read.bytes.length * 2 + 1), read.bytes.length * 2 + 1, 0};
        if (ta_tinyscript_encode_utf8(read.bytes, &utf8) != TA_TINYSCRIPT_OK) return false;
        result->kind = VALUE_STRING;
        result->bytes = (replay_bytes){utf8.data, utf8.length};
        break;
    }
    case TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE: case TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE: {
        uint8_t *magnitude = replay_allocate(read.bytes.length);
        memcpy(magnitude, read.bytes.data, read.bytes.length);
        result->kind = VALUE_BIGINT;
        result->negative = read.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE && read.bytes.length != 0;
        result->bytes = (replay_bytes){magnitude, read.bytes.length};
        break;
    }
    }
    return true;
}

/* The executor's allocator, as the CLI's: its frames and locals past the inline ones (a deep
 * recursion), from malloc. */
static void *executor_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    (void)align; /* At most 8, which malloc gives. */
    return malloc(size);
}

static void executor_release(void *context, void *pointer, size_t size)
{
    (void)context;
    (void)size;
    free(pointer);
}

static int run(driver *state, const ta_tinyscript_program *module)
{
    const replay *data = state->replay;
    /* An executor with an allocator and a compile cache, as the CLI runs a program: calls go as
     * deep as its max_call_depth, not only as deep as its inline frames, and source compiled at run
     * time (new Function, zod's JIT) runs. */
    ta_tinyscript_engine *executor = NULL;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
            .workspace = {replay_allocate(EXECUTOR_BYTES), EXECUTOR_BYTES, 0},
            .allocator = {NULL, executor_allocate, executor_release},
            .compile_cache_bytes = (size_t)32 << 20,
            .host_packet = {NULL, PACKET_BYTES, 0}, .host_scratch = {NULL, PACKET_BYTES, 0}}, &executor) != TA_TINYSCRIPT_OK) {
        session_fail(&state->session, "could not open the executor");
        return 2;
    }
    /* The program's heap grows from the executor's allocator, as the CLI's does, up to RUN_CEILING. */
    if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = module, .engine = executor,
            .workspace = {NULL, RUN_CEILING, 0}}, &state->invocation) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_call(state->invocation, &(ta_tinyscript_call_request){
            .name = data->has_export ? engine_bytes(data->export_name) : (ta_tinyscript_bytes){0}}) != TA_TINYSCRIPT_OK) {
        session_fail(&state->session, "could not start the program");
        return 2;
    }
    ta_tinyscript_status status;
    ta_tinyscript_step outcome;
    for (unsigned slices = 0;;) {
        status = ta_tinyscript_run(state->invocation, SLICE, &outcome);
        if (status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_NOTIFY) {
            if (!effect(state, outcome.message)) return 1;
        } else if (status == TA_TINYSCRIPT_WAITING) {
            /* The module start waits on a timer (a top-level await): it fires, and the run goes on. */
            uint64_t id;
            if (!session_timer_next(&state->session, &id)) {
                session_fail(&state->session, "the module start waits with no timer pending");
                return 1;
            }
            if (!timer_reply(state, id)) return 1;
        } else if (status == TA_TINYSCRIPT_DONE) {
            /* Pending timers fire on the transcript's clock, each answered [2, id, undefined] and
             * followed by the jobs it queued; the result is read once none is left. */
            ta_tinyscript_status jobs = TA_TINYSCRIPT_DONE;
            uint64_t id;
            while (jobs == TA_TINYSCRIPT_DONE && session_timer_next(&state->session, &id))
                jobs = timer_reply(state, id) ? ta_tinyscript_run_jobs(state->invocation) : TA_TINYSCRIPT_TRAP;
            if (jobs != TA_TINYSCRIPT_OK) {
                if (jobs != TA_TINYSCRIPT_DONE) status = jobs;
                break;
            }
        } else if (status != TA_TINYSCRIPT_YIELD || ++slices == SLICES) break;
    }
    value result;
    if (status == TA_TINYSCRIPT_DONE) {
        if (!outcome.has_result || !read_value(state, &result)) result = (value){.kind = VALUE_UNDEFINED};
        ending end = {0, &result, NULL};
        return session_finish(&state->session, &end) ? 0 : 1;
    }
    if (status == TA_TINYSCRIPT_THROWN) {
        text message = {0};
        text_string(&message, "uncaught exception");
        if (read_value(state, &result)) {
            text_string(&message, ": ");
            value_print(&message, &result);
        }
        ending end = {1, NULL, message.data};
        int code = session_finish(&state->session, &end) ? 0 : 1;
        free(message.data);
        return code;
    }
    static const char *const names[] = {"OK", "INVALID", "UNSUPPORTED", "LIMIT", "TRAP", "YIELD",
                                        "EFFECT", "DONE", "SUSPENDED", "THROWN", "NOTIFY"};
    /* An UNSUPPORTED outcome names its gap, borrowed from the invocation: the reason goes after the status. */
    char message[256];
    if (status == TA_TINYSCRIPT_UNSUPPORTED && outcome.message.length)
        snprintf(message, sizeof message, "the engine stopped with UNSUPPORTED: %.*s", (int)outcome.message.length,
                 (const char *)outcome.message.data);
    else snprintf(message, sizeof message, "the engine stopped with %s", (unsigned)status < 11 ? names[status] : "?");
    session_fail(&state->session, message);
    return 1;
}

int main(int count, char **arguments)
{
    const char *show = NULL;
    const char *path = NULL;
    bool javascript = false;
    for (int index = 1; index < count; ++index) {
        if ((strcmp(arguments[index], "--source") == 0 || strcmp(arguments[index], "--javascript") == 0) &&
            index + 1 < count) {
            javascript = arguments[index][2] == 'j';
            show = arguments[++index];
        } else path = arguments[index];
    }
    replay data;
    if (path == NULL || !replay_load(path, &data)) {
        fprintf(stderr, "usage: replay [--source NAME | --javascript NAME] DATA.cbor\n");
        return 2;
    }
    if (show != NULL) {
        for (size_t index = 0; index < data.source_count; ++index)
            if (bytes_equal(data.sources[index].name, bytes_of(show))) {
                replay_bytes shown = javascript ? data.sources[index].javascript : data.sources[index].text;
                fwrite(shown.data, 1, shown.length, stdout);
            }
        return 0;
    }
    driver state = {.replay = &data};
    session_start(&state.session, &data);
    ta_tinyscript_program *module = prepare(&state);
    if (module == NULL) {
        session_fail(&state.session, "the program did not compile");
        return 1;
    }
    return run(&state, module);
}
