/* The embedding suite's runner and the helpers its groups share (support.h). */
#include "support.h"

/* The one executor every realm of the tests runs on, as a host thread's would be: a new one for
 * each pass of the suite (run_all), whose realms outlive the pass's memory. */
static ta_tinyscript_engine *shared;

ta_tinyscript_engine *executor(void)
{
    static void *memory;
    static uint8_t packet[64 * 1024], scratch[RUN_BYTES];
    if (!shared) {
        memory = malloc(RUN_BYTES);
        if (!memory || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory, RUN_BYTES, 0},
                .host_packet = {packet, sizeof packet, 0}, .host_scratch = {scratch, sizeof scratch, 0}}, &shared) != TA_TINYSCRIPT_OK)
            exit(1);
    }
    return shared;
}

ta_tinyscript_status open_call(const ta_tinyscript_program *program, const call_start *start, ta_tinyscript_session **session)
{
    ta_tinyscript_status status = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program,
        .engine = start->engine ? start->engine : executor(), .workspace = start->workspace}, session);
    if (status != TA_TINYSCRIPT_OK) return status;
    ta_tinyscript_value numbers[8];
    const ta_tinyscript_value *values = start->values;
    if (start->arguments) {
        if (start->argument_count > 8) return TA_TINYSCRIPT_INVALID;
        for (uint32_t i = 0; i < start->argument_count; ++i)
            numbers[i] = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = start->arguments[i]};
        values = numbers;
    }
    status = ta_tinyscript_call(*session, &(ta_tinyscript_call_request){.name = start->name,
        .argument_count = start->argument_count, .values = start->argument_count ? values : NULL});
    if (status != TA_TINYSCRIPT_OK) {
        ta_tinyscript_session_close(*session);
        *session = NULL;
    }
    return status;
}

/* How many checks passed: land counts them (the ratchet, tests/counts.txt). */
static unsigned checks_passed;

/* The status a run pauses with for an effect: EFFECT, or a notification's NOTIFY. */
bool effect_status(ta_tinyscript_status status)
{
    return status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_NOTIFY;
}

/* Takes the console.write the run paused on: a notification, which takes no reply. */
bool take_log(const ta_tinyscript_step *out)
{
    return out->message.length > 2 && out->message.data[1] == TA_WIRE_NOTIFICATION;
}

/* A request or notification the run paused on: [0, id, method, args] or [4, method, args] (id 0). */
bool read_request(ta_bytes message, ta_wire_request *request)
{
    ta_wire_frame frame;
    uint64_t count;
    if (!ta_wire_read_frame(message, &frame) || (frame.kind != TA_WIRE_REQUEST && frame.kind != TA_WIRE_NOTIFICATION)) return false;
    ta_bytes arguments = frame.arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) || count > 1) return false;
    *request = (ta_wire_request){.id = frame.id, .method = frame.method, .argument_count = (uint32_t)count};
    return count == 0 || ta_wire_value_read(&arguments, &request->argument);
}

int check(int truth, const char *description)
{
    if (truth) ++checks_passed;
    if (!truth) fprintf(stderr, "embedding: %s\n", description);
    return truth;
}

/* Answers the request the run paused on with [2, id, value]. console.write is a notification, which
 * takes no reply: its null "reply" is nothing to send, and the next run goes on. */
ta_tinyscript_status reply(ta_tinyscript_session *invocation, ta_wire_reply response)
{
    if (response.value.kind == TA_WIRE_NULL) return TA_TINYSCRIPT_OK;
    uint8_t bytes[TA_WIRE_REPLY_BYTES];
    ta_buffer output = {bytes, sizeof bytes, 0};
    ta_writer writer = {&output, false, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, response.id});
    ta_wire_value_write(&writer, &response.value, NULL);
    if (writer.failed) return TA_TINYSCRIPT_INVALID;
    return ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length});
}


int check_request(ta_tinyscript_step outcome, const char *method, ta_wire_reply wanted)
{
    ta_wire_request request;
    return read_request(outcome.message, &request) && ta_equal(request.method, ta_text(method)) &&
        request.id == wanted.id &&
        (wanted.value.kind == TA_WIRE_NULL ? request.argument_count == 0 :
            request.argument_count == 1 && request.argument.kind == wanted.value.kind &&
            request.argument.number == wanted.value.number);
}

const ta_tinyscript_program *prepare_fixture(regions memory, const char *path)
{
    FILE *fixture = fopen(path, "rb");
    if (fixture == NULL) return NULL;
    uint8_t *source = memory.other_frames;
    size_t length = fread(source, 1, RUN_BYTES, fixture);
    bool complete = feof(fixture) && !ferror(fixture);
    fclose(fixture);
    if (!complete) return NULL;
    return prepare_source(memory, (ta_tinyscript_source){ta_text(path), {source, length}});
}

const ta_tinyscript_program *prepare_source(regions memory, ta_tinyscript_source input)
{
    const char *path = (const char *)input.name.data;
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, path)) return NULL;
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, path)) return NULL;
    return prepared.module;
}

ta_tinyscript_status run_export(ta_tinyscript_session *realm, export_call export, ta_tinyscript_step *out)
{
    ta_tinyscript_call_request call = {.name = ta_text(export.name), .slots = export.slots, .argument_count = export.count};
    ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(realm, export.fuel ? export.fuel : 100000, out) : status;
}

/* A host allocator over malloc that counts its blocks and bytes, as tinyactors-core's would. */
void *counted_allocate(void *context, size_t size, size_t align)
{
    heap_count *count = context;
    (void)align;
    void *block = malloc(size);
    if (block) {
        ++count->allocations;
        ++count->blocks;
        count->bytes += size;
        if (count->bytes > count->most) count->most = count->bytes;
        count->taken += size;
    }
    return block;
}

void counted_release(void *context, void *pointer, size_t size)
{
    heap_count *count = context;
    --count->blocks;
    count->bytes -= size;
    free(pointer);
}

void *rationed_allocate(void *context, size_t size, size_t align)
{
    ration *ration = context;
    if (ration->left == 0) return NULL;
    --ration->left;
    return counted_allocate(&ration->count, size, align);
}

void rationed_release(void *context, void *pointer, size_t size)
{
    counted_release(&((ration *)context)->count, pointer, size);
}

ta_tinyscript_status run_to_end(ta_tinyscript_session *realm, slot_call export, ta_tinyscript_step *out)
{
    ta_tinyscript_call_request call = {.name = ta_text(export.name), .slots = &export.slot, .argument_count = 1};
    ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
    if (status != TA_TINYSCRIPT_OK) return status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

/* An export called with no arguments, run until it ends. */
ta_tinyscript_status run_whole(ta_tinyscript_session *realm, const char *name, ta_tinyscript_step *out)
{
    ta_tinyscript_status status = ta_tinyscript_call(realm, &(ta_tinyscript_call_request){.name = ta_text(name), .slots = NULL, .argument_count = 0});
    if (status != TA_TINYSCRIPT_OK) return status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

size_t image_pattern(ta_buffer image, ta_bytes pattern)
{
    for (size_t i = 0; i + pattern.length <= image.length; ++i)
        if (ta_equal((ta_bytes){image.data + i, pattern.length}, pattern)) return i;
    return image.length;
}

/* The groups in suite.xml's order, each with its tests in its XML's order (generate.xsl). */
#include "embedding-suite.inc"

/* The groups the command line names; none names every group. */
typedef struct {
    int count;
    char **names;
} group_selection;

static bool selected(group_selection selection, const char *name)
{
    if (selection.count == 0) return true;
    for (int i = 0; i < selection.count; ++i)
        if (strcmp(selection.names[i], name) == 0) return true;
    return false;
}

/* One pass of the suite: every selected group's tests in order, until one fails. They share the
 * executor and these regions, so a test may find what an earlier one left in them. */
static int run_all(group_selection selection)
{
    /* Frames zeroed: the second pass reuses the first one's memory, and ta_executor_in leaves
     * regexp_stack as it finds it (reported to the coordinator). */
    regions memory = {malloc(COMPILE_BYTES), malloc(IMAGE_BYTES), malloc(MODULE_BYTES),
                      calloc(1, RUN_BYTES), calloc(1, RUN_BYTES), malloc(COMPILE_BYTES)};
    int status = memory.compilation && memory.image && memory.module && memory.frames && memory.other_frames &&
        memory.compiler ? 0 : 1;
    for (size_t g = 0; status == 0 && g < sizeof embedding_groups / sizeof embedding_groups[0]; ++g) {
        const embedding_group *group = embedding_groups[g];
        if (!selected(selection, group->name)) continue;
        for (size_t t = 0; status == 0 && t < group->count; ++t)
            if (!group->tests[t].run(memory)) {
                fprintf(stderr, "embedding: %s/%s failed\n", group->name, group->tests[t].name);
                status = 1;
            }
    }
    free(memory.compiler);
    free(memory.other_frames);
    free(memory.frames);
    free(memory.module);
    free(memory.image);
    free(memory.compilation);
    return status;
}

/* embedding-test [group...]: runs the named groups (suite.xml lists them), or all of them. */
int main(int argc, char **argv)
{
    group_selection selection = {argc - 1, argv + 1};
    for (int i = 0; i < selection.count; ++i) {
        bool known = false;
        for (size_t g = 0; g < sizeof embedding_groups / sizeof embedding_groups[0]; ++g)
            known = known || strcmp(embedding_groups[g]->name, selection.names[i]) == 0;
        if (!known) {
            fprintf(stderr, "embedding: no group %s (tests/embedding/suite.xml lists them)\n", selection.names[i]);
            return 2;
        }
    }
    int status = run_all(selection);
    printf("embedding: %u checks passed\n", checks_passed);
    return status;
}
