/* The scenarios of spec/api.xml, the calls every binding makes on a program with what each returns
 * (spec/api-generate.xq writes them as api-scenarios.inc). Each runs in a realm of its own program,
 * with host buffers, on the suite's executor. */
#include "support.h"

typedef enum { API_CALL, API_RUN, API_REPLY, API_RESUME, API_CANCEL } api_step_kind;

/* A step: the call, the status it returns, and what it takes or gives: the export's name or the
 * exception's (text), the run's fuel, the resume's kind, and the bytes, CBOR: the message a run
 * stops on, or with result set the result it finishes with; a reply's frame; a resume's value. */
typedef struct {
    api_step_kind step;
    ta_tinyscript_status expect;
    uint64_t fuel;
    const char *text;
    uint32_t kind;
    bool result;
    ta_bytes bytes;
} api_step;

typedef struct {
    const char *id;
    const char *source;
    const api_step *steps;
    size_t count;
} api_scenario;

#include "api-scenarios.inc"

enum { API_BUFFER_BYTES = 4096 };

/* A scenario's realm, the outcome of its last run, and the buffers its steps lend. */
typedef struct {
    ta_tinyscript_session *realm;
    ta_tinyscript_step outcome;
    uint8_t values[API_BUFFER_BYTES], output[API_BUFFER_BYTES];
} api_session;

static ta_tinyscript_status api_take(api_session *session, const api_step *step)
{
    switch (step->step) {
        case API_CALL:
            return ta_tinyscript_call(session->realm, &(ta_tinyscript_call_request){.name = ta_text(step->text)});
        case API_RUN:
            return ta_tinyscript_run(session->realm, step->fuel, &session->outcome);
        case API_REPLY:
            return ta_tinyscript_reply(session->realm, step->bytes);
        case API_RESUME:
            return ta_tinyscript_resume(session->realm, &(ta_tinyscript_resume_request){.kind = step->kind,
                .request = session->outcome.request, .cbor = step->bytes});
        case API_CANCEL:
            return ta_tinyscript_cancel(session->realm);
    }
    return TA_TINYSCRIPT_INVALID;
}

/* What a run gave besides its status: its result, the exception's name or the message it stopped on. */
static bool api_gave(api_session *session, const api_step *step)
{
    if (step->step != API_RUN) return true;
    if (step->result) {
        ta_tinyscript_buffer output = {session->output, 0, 0};
        /* A buffer too short for the result reports the length it needs. */
        if (ta_tinyscript_read_result_cbor(session->realm, &output) != TA_TINYSCRIPT_LIMIT || output.length != step->bytes.length)
            return false;
        output.capacity = output.length;
        return ta_tinyscript_read_result_cbor(session->realm, &output) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){output.data, output.length}, step->bytes);
    }
    if (step->text) {
        /* The exception's name is UTF-16LE, as every string the API hands out. */
        ta_tinyscript_buffer storage = {session->output, sizeof session->output, 0};
        ta_tinyscript_buffer name = {session->values, sizeof session->values, 0};
        ta_tinyscript_exception exception;
        return ta_tinyscript_read_exception(session->realm, &storage, &exception) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_decode_utf8(ta_text(step->text), &name) == TA_TINYSCRIPT_OK &&
            ta_equal(exception.name, (ta_bytes){name.data, name.length});
    }
    return !step->bytes.length || ta_equal(session->outcome.message, step->bytes);
}

static int api_run(regions memory, const api_scenario *scenario, api_session *session)
{
    char description[160];
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("scenario.ts"), ta_text(scenario->source)});
    session->realm = NULL;
    snprintf(description, sizeof description, "scenario %s: open its realm", scenario->id);
    if (!check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module,
                   .workspace = {memory.frames, RUN_BYTES, 0}}, &session->realm) == TA_TINYSCRIPT_OK, description)) return 0;
    for (size_t i = 0; i < scenario->count; ++i) {
        const api_step *step = &scenario->steps[i];
        ta_tinyscript_status status = api_take(session, step);
        snprintf(description, sizeof description, "scenario %s, step %zu: expected status %d, got %d", scenario->id, i + 1,
                 (int)step->expect, (int)status);
        if (!check(status == step->expect, description)) return 0;
        snprintf(description, sizeof description, "scenario %s, step %zu: what the run gave", scenario->id, i + 1);
        if (!check(api_gave(session, step), description)) return 0;
    }
    return check(ta_tinyscript_session_close(session->realm) == TA_TINYSCRIPT_OK, "close a scenario's realm");
}

static int scenarios(regions memory)
{
    api_session *session = malloc(sizeof *session);
    int passed = check(session != NULL, "the scenarios' buffers");
    for (size_t i = 0; passed && i < sizeof api_scenarios / sizeof api_scenarios[0]; ++i)
        passed = api_run(memory, &api_scenarios[i], session);
    free(session);
    return passed;
}

/* The library linked is the one this header declares, and it speaks host protocol version 1. */
static int versions(regions memory)
{
    (void)memory;
    ta_tinyscript_version_number linked = ta_tinyscript_version();
    return check(linked.major == TA_TINYSCRIPT_VERSION_MAJOR && linked.minor == TA_TINYSCRIPT_VERSION_MINOR &&
                     linked.patch == TA_TINYSCRIPT_VERSION_PATCH && ta_tinyscript_host_protocol_version() == 1,
                 "the linked library's version matches its header's, and its host protocol is version 1");
}

#include "embedding/api.inc"
