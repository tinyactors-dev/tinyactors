/* The host shell of the tool's TypeScript layer (shell.h). It opens apps/cli/cli.ts's image, which
 * tools/compile-app.c built into the tool (build/cli-app.inc), on an engine and a session of its
 * own, calls main(args) and answers what the layer asks, through the public API and host protocol
 * version 2 alone:
 *
 *   [0, id, "cli.table", []]       answered [2, id, table], the table the request's write_table writes
 *   [4, "stdout.write", [text]]    text written to standard output
 *   [4, "stderr.write", [text]]    text written to standard error
 *
 * Any other frame stops the run, as a layer the shell does not understand. */
#include "shell.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli-app.inc"

/* The engine's own storage, the most a run of the layer may take, and the instructions it may run:
 * the layer prints a few kilobytes, so each is far above what it needs. */
enum { ENGINE_BYTES = 256 * 1024 };
static const size_t heap_cap = (size_t)64 << 20, packet_bytes = (size_t)64 << 10, scratch_bytes = (size_t)1 << 20;
static const uint64_t fuel = UINT64_C(100000000);

static void *shell_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    (void)align; /* At most 8, which malloc gives. */
    return malloc(size);
}

static void shell_release(void *context, void *pointer, size_t size)
{
    (void)context;
    (void)size;
    free(pointer);
}

static const ta_tinyscript_allocator allocator = {NULL, shell_allocate, shell_release};

static ta_tinyscript_bytes text(const char *string)
{
    return (ta_tinyscript_bytes){(const uint8_t *)string, strlen(string)};
}

static int refuse(const char *what)
{
    fprintf(stderr, "tinyscript: the TypeScript layer %s\n", what);
    return 1;
}

/* What writes one CBOR value: the call's arguments, or a reply. */
typedef struct {
    const shell_run_request *request;
    uint64_t id; /* A reply's request. */
} shell_message;
typedef void (*shell_content)(ta_tinyscript_cbor_writer *writer, const shell_message *message);

/* main's arguments: one array of strings, [[action, operand, ...]]. */
static void write_arguments(ta_tinyscript_cbor_writer *writer, const shell_message *message)
{
    const shell_run_request *request = message->request;
    ta_tinyscript_cbor_write_array(writer, 1);
    ta_tinyscript_cbor_write_array(writer, request->argument_count);
    for (uint32_t index = 0; index < request->argument_count; ++index)
        ta_tinyscript_cbor_write_text(writer, text(request->arguments[index]));
}

/* cli.table's reply: [2, id, table]. */
static void write_table_reply(ta_tinyscript_cbor_writer *writer, const shell_message *message)
{
    ta_tinyscript_cbor_write_frame(writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_REPLY, .id = message->id});
    message->request->write_table(writer);
}

/* The CBOR content writes, in a buffer from malloc as large as it is (the caller frees it); no data
 * without memory or for content the writer refuses. */
static ta_tinyscript_bytes cbor_message(shell_content content, const shell_message *message)
{
    ta_tinyscript_buffer output = {NULL, 0, 0};
    for (;;) {
        ta_tinyscript_cbor_writer writer;
        ta_tinyscript_cbor_writer_init(&writer, &output);
        content(&writer, message);
        /* LIMIT says how large the value is: it is written again into that much. */
        ta_tinyscript_status status = ta_tinyscript_cbor_writer_end(&writer);
        if (status == TA_TINYSCRIPT_OK) return (ta_tinyscript_bytes){output.data, output.length};
        if (status != TA_TINYSCRIPT_LIMIT || output.data != NULL || (output.data = malloc(output.length)) == NULL) break;
        output.capacity = output.length;
    }
    free(output.data);
    return (ta_tinyscript_bytes){0};
}

/* A run of the layer: its session, its request, and whether a write failed. */
typedef struct {
    ta_tinyscript_session *session;
    const shell_run_request *request;
    bool write_failed;
} shell_state;

/* A stdout.write or stderr.write notification's text, written as it is. */
static bool write_notification(shell_state *state, const ta_tinyscript_cbor_frame *frame, FILE *stream)
{
    ta_tinyscript_cbor_item items[2];
    ta_tinyscript_cbor_document arguments = {frame->arguments, items, 2, 0};
    if (ta_tinyscript_cbor_decode(&arguments) != TA_TINYSCRIPT_OK || arguments.count != 2 ||
        items[0].count != 1 || items[1].kind != TA_TINYSCRIPT_CBOR_TEXT) return false;
    ta_tinyscript_bytes written = items[1].bytes;
    if (written.length != 0 && fwrite(written.data, 1, written.length, stream) != written.length) state->write_failed = true;
    return true;
}

static bool is_method(const ta_tinyscript_cbor_frame *frame, const char *name)
{
    return frame->method.length == strlen(name) && memcmp(frame->method.data, name, frame->method.length) == 0;
}

/* The frame a run stopped at, answered: false for one the shell does not know. */
static bool answer(shell_state *state, ta_tinyscript_bytes message)
{
    ta_tinyscript_cbor_frame frame;
    if (ta_tinyscript_cbor_read_frame(message, &frame) != TA_TINYSCRIPT_OK) return false;
    if (frame.kind == TA_TINYSCRIPT_FRAME_NOTIFICATION && is_method(&frame, "stdout.write"))
        return write_notification(state, &frame, stdout);
    if (frame.kind == TA_TINYSCRIPT_FRAME_NOTIFICATION && is_method(&frame, "stderr.write"))
        return write_notification(state, &frame, stderr);
    if (frame.kind != TA_TINYSCRIPT_FRAME_REQUEST || !is_method(&frame, "cli.table")) return false;
    ta_tinyscript_bytes reply = cbor_message(write_table_reply, &(shell_message){state->request, frame.id});
    bool replied = reply.data != NULL && ta_tinyscript_reply(state->session, reply) == TA_TINYSCRIPT_OK;
    free((void *)reply.data);
    return replied;
}

/* main(args) called and run to its end, answering the layer; its result is the exit status. */
static int run_main(shell_state *state)
{
    ta_tinyscript_bytes arguments = cbor_message(write_arguments, &(shell_message){state->request, 0});
    if (arguments.data == NULL) return refuse("has no memory for its arguments");
    ta_tinyscript_status status = ta_tinyscript_call(state->session, &(ta_tinyscript_call_request){
        .name = text("main"), .argument_count = 1, .cbor_args = arguments});
    free((void *)arguments.data);
    if (status != TA_TINYSCRIPT_OK) return refuse("cannot call main(args)");
    ta_tinyscript_step step = {0};
    for (;;) {
        status = ta_tinyscript_run(state->session, fuel, &step);
        if (status != TA_TINYSCRIPT_EFFECT && status != TA_TINYSCRIPT_NOTIFY) break;
        if (!answer(state, step.message)) return refuse("asked for something the shell does not answer");
    }
    if (status != TA_TINYSCRIPT_DONE || !step.has_result) return refuse("did not end with an exit status");
    ta_tinyscript_value value;
    ta_tinyscript_buffer storage = {NULL, 0, 0};
    if (ta_tinyscript_read_result(state->session, &storage, &value) != TA_TINYSCRIPT_OK || value.kind != TA_TINYSCRIPT_NUMBER_VALUE ||
        !(value.number >= 0 && value.number <= 255)) return refuse("ended with no exit status");
    if (state->write_failed || fflush(stdout) != 0) {
        fputs("tinyscript: cannot write to standard output\n", stderr);
        return 1;
    }
    return (int)value.number;
}

int shell_run(const shell_run_request *request)
{
    void *storage = malloc(ENGINE_BYTES);
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_session *session = NULL;
    int code;
    if (storage == NULL || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
            .workspace = {storage, ENGINE_BYTES, 0}, .allocator = allocator,
            .host_packet = {NULL, packet_bytes, 0}, .host_scratch = {NULL, scratch_bytes, 0}}, &engine) != TA_TINYSCRIPT_OK)
        code = refuse("cannot open its engine");
    else if (ta_tinyscript_program_open(&(ta_tinyscript_program_request){
            .image = {cli_app_image, sizeof cli_app_image}, .allocator = allocator}, &program, NULL) != TA_TINYSCRIPT_OK)
        code = refuse("cannot open its image");
    else if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){
            .program = program, .engine = engine, .workspace = {NULL, heap_cap, 0}}, &session) != TA_TINYSCRIPT_OK)
        code = refuse("cannot open its session");
    else
        code = run_main(&(shell_state){session, request, false});
    if (session != NULL) ta_tinyscript_session_close(session);
    if (program != NULL) ta_tinyscript_program_close(program);
    if (engine != NULL) ta_tinyscript_engine_close(engine);
    free(storage);
    return code;
}
