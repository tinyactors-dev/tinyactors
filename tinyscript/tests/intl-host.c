/* Intl's host request (spec/host-protocol.xml, intl.localeData): a locale other than "en" is
 * asked of the host once per session, its answer (data, null, or a thrown reply) cached; "en" and
 * "en-US" never ask, another English asks and falls back to "en"; a realm without host buffers
 * never asks and formats every locale as "en". */
#include "tinyscript.h"
#include "wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMPILE_BYTES = 16 * 1024 * 1024, IMAGE_BYTES = 262144, RUN_BYTES = 1024 * 1024, MODULE_BYTES = 1024 * 1024 };

static const char source[] =
    "export function de(){"
    "const a=new Intl.NumberFormat('de-DE').format(1234.5);"
    "const b=new Intl.NumberFormat(['de-DE'],{minimumFractionDigits:2}).format(2);"
    "return a+'|'+b+'|'+Intl.NumberFormat.supportedLocalesOf(['de-DE','fr']).join();}"
    "export function en(){return new Intl.NumberFormat('en-GB').format(1234.5);}";

static unsigned checks_passed;

static int check(int truth, const char *description)
{
    if (truth) ++checks_passed;
    else fprintf(stderr, "intl-host: %s\n", description);
    return truth;
}

/* A session of the module. */
typedef struct {
    ta_tinyscript_session *realm;
} intl_host;

/* Runs an export, or the parked call after a reply, to the next pause or the end. */
typedef struct { intl_host *session; const char *name; } export_run;

static ta_tinyscript_status run(const export_run *call, ta_tinyscript_step *out)
{
    if (call->name) {
        ta_tinyscript_status status = ta_tinyscript_call(call->session->realm, &(ta_tinyscript_call_request){.name = ta_text(call->name), .slots = NULL, .argument_count = 0});
        if (status != TA_TINYSCRIPT_OK) return status;
    }
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(call->session->realm, 10000000, out); while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

/* Whether the result is the string expected, as UTF-8. */
static int result_is(intl_host *session, const char *expected)
{
    uint8_t units[512], utf8[256];
    ta_buffer storage = {units, sizeof units, 0};
    ta_tinyscript_buffer text = {utf8, sizeof utf8, 0};
    ta_tinyscript_value value;
    return ta_tinyscript_read_result(session->realm, &storage, &value) == TA_TINYSCRIPT_OK && value.kind == TA_TINYSCRIPT_STRING_VALUE &&
        ta_tinyscript_encode_utf8(value.bytes, &text) == TA_TINYSCRIPT_OK && ta_equal((ta_bytes){utf8, text.length}, ta_text(expected));
}

/* The request the run paused on: intl.localeData for the tag; its id. */
static int locale_request(ta_tinyscript_step out, const char *tag, uint64_t *id)
{
    ta_wire_frame frame;
    ta_bytes arguments, text;
    uint64_t count;
    if (!ta_wire_read_frame(out.message, &frame) || frame.kind != TA_WIRE_REQUEST || !ta_equal(frame.method, ta_text("intl.localeData"))) return 0;
    arguments = frame.arguments;
    *id = frame.id;
    return ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) && count == 1 && ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &text) &&
        ta_equal(text, ta_text(tag)) && out.request == frame.id;
}

/* A reply frame: its kind (value or thrown), the id, and the value's CBOR. */
typedef struct { uint64_t kind, id; ta_bytes value; } host_reply;

static ta_tinyscript_status reply(intl_host *session, const host_reply *answer)
{
    uint8_t bytes[256];
    ta_buffer output = {bytes, sizeof bytes, 0};
    ta_writer writer = {&output, false, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, answer->kind, answer->id});
    ta_write(&writer, answer->value);
    if (writer.failed) return TA_TINYSCRIPT_INVALID;
    return ta_tinyscript_reply(session->realm, (ta_bytes){output.data, output.length});
}

int main(void)
{
    uint8_t *compilation = malloc(COMPILE_BYTES), *image = malloc(IMAGE_BYTES), *module_memory = malloc(MODULE_BYTES);
    uint8_t *engine_memory[2] = {malloc(RUN_BYTES), malloc(RUN_BYTES)}, *workspaces[2] = {malloc(RUN_BYTES), malloc(RUN_BYTES)};
    static uint8_t packet[4096], scratch[4096];
    intl_host *hosts = malloc(2 * sizeof *hosts);
    if (!compilation || !image || !module_memory || !engine_memory[0] || !engine_memory[1] || !workspaces[0] ||
        !workspaces[1] || !hosts) return 1;
    ta_tinyscript_source unit = {ta_text("intl-host.js"), ta_text(source)};
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    ta_tinyscript_program *program;
    ta_tinyscript_engine *bare_engine, *host_engine;
    if (!check(ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &unit, .source_count = 1, .workspace = {compilation, COMPILE_BYTES, 0}},
                                     &compiled) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_program_open(&(ta_tinyscript_program_request){.image = {image, compiled.image.length},
                   .workspace = {module_memory, MODULE_BYTES, 0}}, &program, NULL) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {engine_memory[0], RUN_BYTES, 0}}, &bare_engine) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {engine_memory[1], RUN_BYTES, 0},
                   .host_packet = {packet, sizeof packet, 0}, .host_scratch = {scratch, sizeof scratch, 0}}, &host_engine) == TA_TINYSCRIPT_OK,
               "compile and open the program, an engine without host buffers and one with them")) return 1;
    intl_host *bare = &hosts[0], *host = &hosts[1];
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = bare_engine, .program = program,
                   .workspace = {workspaces[0], RUN_BYTES, 0}}, &bare->realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = host_engine, .program = program,
                   .workspace = {workspaces[1], RUN_BYTES, 0}}, &host->realm) == TA_TINYSCRIPT_OK,
               "open a session on each engine")) return 1;
    ta_tinyscript_step out;
    if (!check(run(&(export_run){bare, "de"}, &out) == TA_TINYSCRIPT_DONE && result_is(bare, "1,234.5|2.00|"),
               "without host buffers it asks nothing: every locale but en formats as en and none is supported")) return 1;
    uint64_t id;
    static const uint8_t no_data[] = {0xf6};
    if (!check(run(&(export_run){host, "en"}, &out) == TA_TINYSCRIPT_EFFECT && locale_request(out, "en-GB", &id),
               "en-GB is not the built-in en's: it is asked of the host")) return 1;
    if (!check(reply(host, &(host_reply){TA_WIRE_REPLY, id, {no_data, sizeof no_data}}) == TA_TINYSCRIPT_OK &&
                   run(&(export_run){host, NULL}, &out) == TA_TINYSCRIPT_DONE && result_is(host, "1,234.5") &&
                   run(&(export_run){host, "en"}, &out) == TA_TINYSCRIPT_DONE && result_is(host, "1,234.5"),
               "a null answer falls back to en, and is cached: the second en-GB call asks nothing")) return 1;
    /* {"locale": "de", "number": {"decimal": ",", "group": "."}} */
    static const uint8_t german[] = {0xa2, 0x66, 'l', 'o', 'c', 'a', 'l', 'e', 0x62, 'd', 'e', 0x66, 'n', 'u', 'm', 'b', 'e', 'r',
                                     0xa2, 0x67, 'd', 'e', 'c', 'i', 'm', 'a', 'l', 0x61, ',', 0x65, 'g', 'r', 'o', 'u', 'p', 0x61, '.'};
    static const uint8_t thrown[] = {0x64, 'b', 'o', 'o', 'm'};
    if (!check(run(&(export_run){host, "de"}, &out) == TA_TINYSCRIPT_EFFECT && locale_request(out, "de-DE", &id),
               "de-DE parks the call on intl.localeData [\"de-DE\"]")) return 1;
    if (!check(reply(host, &(host_reply){TA_WIRE_REPLY, id, {german, sizeof german}}) == TA_TINYSCRIPT_OK &&
                   run(&(export_run){host, NULL}, &out) == TA_TINYSCRIPT_EFFECT && locale_request(out, "fr", &id),
               "the data answers every later de-DE call; the next request is fr's, from supportedLocalesOf")) return 1;
    if (!check(reply(host, &(host_reply){TA_WIRE_THROWN_REPLY, id, {thrown, sizeof thrown}}) == TA_TINYSCRIPT_OK &&
                   run(&(export_run){host, NULL}, &out) == TA_TINYSCRIPT_DONE && result_is(host, "1.234,5|2,00|de-DE"),
               "the host's symbols format de-DE; a thrown reply is no data for fr")) return 1;
    if (!check(run(&(export_run){host, "de"}, &out) == TA_TINYSCRIPT_DONE && result_is(host, "1.234,5|2,00|de-DE"),
               "a second call asks nothing: answers, the negative one included, are cached for the session")) return 1;
    ta_tinyscript_session_close(bare->realm);
    ta_tinyscript_session_close(host->realm);
    printf("intl-host: %u checks passed\n", checks_passed);
    return 0;
}
