#include "tinyscript.h"
#include "wire.h"
#include "runtime.h" /* runtime_compiler moves a linked cache past the end of its literal range. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMPILE_BYTES = 16 * 1024 * 1024, IMAGE_BYTES = 131072, RUN_BYTES = 512 * 1024, MODULE_BYTES = 1024 * 1024 };

/* The one executor every realm of the tests runs on, as a host thread's would be. */
/* The executor the suite's realms share; a new one for each pass of the suite (run_all), whose
 * realms outlive the pass's memory. */
static ta_tinyscript_executor *shared;

static ta_tinyscript_executor *executor(void)
{
    static void *memory;
    if (!shared) {
        memory = malloc(RUN_BYTES);
        if (!memory || ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory, RUN_BYTES, 0}}, &shared) != TA_TINYSCRIPT_OK)
            exit(1);
    }
    return shared;
}

/* How many checks passed: land counts them (the ratchet, tests/counts.txt). */
static unsigned checks_passed;

/* The host protocol version every realm and invocation asks for: the suite runs under version 2,
 * then again under version 1 while version 1 ships (run_all). */
static uint32_t host_protocol = 2;

/* The status a run pauses with for an effect: EFFECT, or a version 2 notification's NOTIFY. */
static bool effect_status(ta_tinyscript_status status)
{
    return status == TA_TINYSCRIPT_EFFECT || (host_protocol == 2 && status == TA_TINYSCRIPT_NOTIFY);
}

/* Takes the console.write the run paused on: version 1 answers [1, id, null] (the id is the message's
 * third item); version 2's notification takes no reply. */
static bool take_log(ta_tinyscript_invocation *realm, const ta_tinyscript_outcome *out)
{
    if (host_protocol == 2) return out->message.length > 2 && out->message.data[1] == TA_WIRE_NOTIFICATION;
    const uint8_t reply[] = {0x83, 1, out->message.length > 2 ? out->message.data[2] : 0, 0xf6};
    return reply[2] < 24 && ta_tinyscript_reply(realm, (ta_bytes){reply, sizeof reply}) == TA_TINYSCRIPT_OK;
}

/* A request or notification the run paused on, as version 1's [1, id, method, [argument]] reads:
 * version 2's [0, id, method, args] or [4, method, args] (id 0). */
static bool read_request(ta_bytes message, ta_wire_request *request)
{
    if (host_protocol != 2) return ta_wire_read_request(message, request);
    ta_wire_frame frame;
    uint64_t count;
    if (!ta_wire_read_frame(message, &frame) || (frame.kind != TA_WIRE_REQUEST && frame.kind != TA_WIRE_NOTIFICATION)) return false;
    ta_bytes arguments = frame.arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) || count > 1) return false;
    *request = (ta_wire_request){.id = frame.id, .method = frame.method, .argument_count = (uint32_t)count};
    return count == 0 || ta_wire_value_read(&arguments, &request->argument);
}

static int check(int truth, const char *description)
{
    if (truth) ++checks_passed;
    if (!truth) fprintf(stderr, "embedding: %s\n", description);
    return truth;
}

static int lexical_boundaries(ta_tinyscript_compiler *compiler)
{
    static const char *const spaces[] = {
        "\t", "\v", "\f", " ", "\u00a0", "\u1680", "\u2000", "\u200a", "\u202f",
        "\u205f", "\u3000", "\ufeff", "\r", "\n", "\u2028", "\u2029"
    };
    for (size_t i = 0; i < sizeof spaces / sizeof spaces[0]; ++i) {
        char source[80];
        snprintf(source, sizeof source, "const%sélève%s=%s3", spaces[i], spaces[i], spaces[i]);
        ta_tinyscript_source unit = {ta_text("spaces.js"), ta_text(source)};
        ta_tinyscript_diagnostic d;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &unit, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_OK, "Unicode trivia at keyword and identifier boundaries")) return 0;
    }
    {
        /* A return outside every function is an early error of a Script (an SCXML <script>). */
        ta_tinyscript_source outside = {ta_text("return.js"), ta_text("if (paid) { return; }")};
        ta_tinyscript_source inside = {ta_text("return.js"), ta_text("const total = () => { return 1; }; class Cart { m() { return 2; } }")};
        ta_tinyscript_diagnostic d;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &outside, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_INVALID && d.offset == 12, "a return outside a function is a syntax error")) return 0;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &inside, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_OK, "a return inside a function or method is valid")) return 0;
    }
    static const char *const valid[] = {
        "Ω", "𐐀", "e\u0301", "x\u200c\u200d", "\\u{10400}", "x\\u0030", "({\\u0069f:1}).if",
        "({é:1}).\\u00e9", "typeofΩ", "'\u2028'", "'\u2029'", "'\\\r\n'", "`\u200b`",
        "/😀/", "/[\\u{1f600}]/u", "123 // comment\r", "123 // comment\u2028",
        "\U00016ea0" /* Beria Erfe, newly assigned in Unicode 17.0. */
    };
    static const char *const invalid[] = {
        "😀", "x😀", "\u0301", "\u200c", "\\u0030", "x\\u{1f600}", "\\uD800",
        "\\u{110000}", "\\u0069f", "x.\\u200d", "x\u200b", "x\u2060", "x\xc2\x85", "\u00ad",
        "'a\rb'", "/a\u2028b/", "/[a\u2029b]/", "/a\\\rb/", "\xf0\x80\x80\x80", "'\xed\xa0\x80'"
    };
    for (unsigned group = 0; group < 2; ++group) {
        const char *const *rows = group ? invalid : valid;
        size_t count = group ? sizeof invalid / sizeof invalid[0] : sizeof valid / sizeof valid[0];
        for (size_t i = 0; i < count; ++i) {
            ta_tinyscript_source unit = {ta_text("identifier.ts"), ta_text(rows[i])};
            ta_tinyscript_diagnostic d;
            if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &unit, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &d) ==
                       (group ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK) && d.offset <= unit.text.length,
                       rows[i])) return 0;
        }
    }
    return 1;
}

typedef struct {
    void *compilation;
    void *image;
    void *module;
    void *frames;
    void *other_frames;
    void *compiler;
} regions;

static int generator(regions memory)
{
    static const uint8_t filename[] = "batches.ts";
    static const uint8_t source[] =
        "export function* batches(start: number): number { "
        "const batch = {start, processed: (yield start + 1)}; "
        "yield Number(batch.start) - Number(batch.processed); return start; }";
    static const uint8_t replacement[] =
        "export function* batches(start: number): number { "
        "let processed = yield start + 101; yield start + 100 - processed; return start; }";
    static const uint8_t name[] = "batches";
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile generator")) return 0;
    ta_tinyscript_prepare_request prepare = {
        {memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare generator")) return 0;

    double start = 10;
    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, 
        .name = {name, sizeof name - 1}, .arguments = &start, .argument_count = 1,
        .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start first generator")) return 0;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 11 && outcome.request == 1, "first yield includes its arithmetic operand")) return 0;

    input.text = (ta_bytes){replacement, sizeof replacement - 1};
    compiled.image = (ta_buffer){memory.compiler, IMAGE_BYTES, 0};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile replacement while parked")) return 0;
    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    prepare.workspace = (ta_buffer){(uint8_t *)memory.compiler + IMAGE_BYTES, RUN_BYTES, 0};
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare replacement while parked")) return 0;
    invoke.workspace.data = memory.other_frames;
    start = 20;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start replacement generator")) return 0;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 121 && outcome.request == 1, "new invocation uses the replacement image")) return 0;
    ta_tinyscript_resume_request next = {TA_TINYSCRIPT_NEXT, 1, 5};
    if (!check(ta_tinyscript_resume(second, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 115 && outcome.request == 2, "resume replacement before old invocation")) return 0;
    next.number = 3;
    if (!check(ta_tinyscript_resume(first, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 7 && outcome.request == 2, "old invocation preserves the earlier literal field across yield and image replacement")) return 0;
    next.request = 2;
    next.kind = TA_TINYSCRIPT_THROW;
    next.number = 40;
    if (!check(ta_tinyscript_resume(second, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_THROWN &&
               outcome.number == 40, "throw terminates the suspended generator")) return 0;
    next.kind = TA_TINYSCRIPT_NEXT;
    if (!check(ta_tinyscript_resume(first, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.number == 10, "ordinary generator completion")) return 0;
    return 1;
}

/* A host generator's arguments are the values its invocation passes, before defaults. */
static int generator_arguments(regions memory)
{
    static const uint8_t filename[] = "receipts.js";
    static const uint8_t source[] =
        "export function* receipts(total, fee = 5) { yield arguments.length; yield arguments[1] === undefined ? fee : -1; }";
    static const uint8_t name[] = "receipts";
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile host generator with arguments")) return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare host generator with arguments")) return 0;
    const ta_tinyscript_value values[2] = {{.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 9}, {.kind = TA_TINYSCRIPT_UNDEFINED_VALUE}};
    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, 
        .name = {name, sizeof name - 1}, .argument_count = 2, .values = values, .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_invocation *invocation;
    if (!check(ta_tinyscript_invoke_values(prepared.module, &invoke, &invocation) == TA_TINYSCRIPT_OK, "start host generator with arguments"))
        return 0;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 2,
               "a host generator's arguments count its parameters")) return 0;
    ta_tinyscript_resume_request next = {TA_TINYSCRIPT_NEXT, 1, 0};
    return check(ta_tinyscript_resume(invocation, &next) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 5,
                 "a host generator's arguments hold the value passed, its parameter the default");
}

static int fuel(regions memory)
{
    static const uint8_t filename[] = "loop.js";
    static const uint8_t source[] =
        "function weight(i) { let base = i * (i + 1); if (i < 10) { return base; } return base + 10; } "
        "function low(i) { return i + 2; } function high(i) { return i + 5; } "
        "function rate(i) {switch(i){case -1:return 2;case 0:return 3;case 2:return 4;default:return 6;}} "
        "export function main() { let sum = 0; "
        "for (let i=0; i<10; i++) { const choose=i<5 ? low : high; sum += choose(i); } "
        "for (let i = 0; i < 20; i++) { let term = weight(i); sum = sum + term; } "
        "for (let i=-1;i<4;i++) sum += rate(i); "
        "const records = new Map([[0,1],[1,2]]); "
        "for (const n of records.values()) { if (n === 1) records.set(2,3); sum += Number(n); } return sum; }";
    static const uint8_t name[] = "main";
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_compiler *compiler;
    if (!check(ta_tinyscript_compiler_init((ta_tinyscript_buffer){memory.compiler, COMPILE_BYTES, 0},
                                        &compiler) == TA_TINYSCRIPT_OK, "initialize reusable compiler")) return 0;
    if (!lexical_boundaries(compiler)) return 0;
    const char *fragments[] = {"123", "({x:1}).x", "x => x", "1, 2", "/ok/.test('ok') // trailing",
                               "", "return", "1; 2", "a) + (b", "a); (b", "1 +"};
    for (unsigned i = 0; i < sizeof fragments / sizeof fragments[0]; ++i) {
        ta_tinyscript_source fragment = {ta_text("fragment.js"), ta_text(fragments[i])};
        ta_tinyscript_diagnostic diagnostic;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &fragment, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &diagnostic) ==
                   (i < 5 ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID) && diagnostic.offset <= fragment.text.length,
                   fragments[i])) return 0;
    }
    const ta_tinyscript_source assertion = {ta_text("fragment.ts"), ta_text("value as number")};
    const ta_tinyscript_source empty = {ta_text("fragment.js"), {0}};
    const ta_tinyscript_source control = {ta_text("fragment.js"), ta_text("if (true) { let x = 1; }")};
    ta_tinyscript_source js_assertion = {empty.name, assertion.text};
    ta_tinyscript_diagnostic syntax;
    if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &assertion, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &js_assertion, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &syntax) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &empty, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &control, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK,
               "JS and TS syntax goals")) return 0;
    if (!check(ta_tinyscript_compile_with(compiler, &request, &compiled) == TA_TINYSCRIPT_OK,
               "compile with retained grammar")) return 0;
    ta_tinyscript_compile_result repeated = {.image = {memory.other_frames, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile_with(compiler, &request, &repeated) == TA_TINYSCRIPT_OK &&
               repeated.image.length == compiled.image.length, "compile again with retained grammar")) return 0;
    /* One check, not one per byte: a count per byte would move with the image's size (the ratchet,
     * tests/counts.txt). */
    bool same = true;
    for (size_t byte = 0; same && byte < compiled.image.length; ++byte) same = compiled.image.data[byte] == repeated.image.data[byte];
    if (!check(same, "deterministic compiler output")) return 0;
    const ta_tinyscript_prepare_request prepare = {
        {memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare loop")) return 0;
    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, .name = {name, sizeof name - 1}, .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start whole loop")) return 0;
    invoke.workspace.data = memory.other_frames;
    ta_tinyscript_outcome whole;
    if (!check(ta_tinyscript_run(first, 2000, &whole) == TA_TINYSCRIPT_DONE && whole.number == 2867,
               "whole loop result")) return 0;
    for (uint64_t budget = 1; budget <= 80; ++budget) {
        if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start stepped loop")) return 0;
        uint64_t remaining = whole.instructions;
        ta_tinyscript_outcome step;
        /* One check per budget, not per slice: a count that grew with the slices would rise when
         * the engine got slower (the ratchet, tests/counts.txt). */
        bool preserved = true;
        do {
            uint64_t expected = remaining < budget ? remaining : budget;
            remaining -= expected;
            ta_tinyscript_status status = ta_tinyscript_run(second, budget, &step);
            preserved = status == (remaining == 0 ? TA_TINYSCRIPT_DONE : TA_TINYSCRIPT_YIELD) && step.instructions == expected;
        } while (preserved && remaining != 0);
        if (!check(preserved, "register blocks preserve decoded fuel")) return 0;
        if (!check(step.has_result && step.number == whole.number, "stepped loop result")) return 0;
    }
    return 1;
}

/* Answers the request the run paused on with [1, id, value] (version 1) or [2, id, value] (version 2).
 * Version 2's console.write is a notification, which takes no reply: its null "reply" is nothing
 * to send, and the next run goes on. */
static ta_tinyscript_status reply(ta_tinyscript_invocation *invocation, ta_wire_reply response)
{
    uint8_t bytes[TA_WIRE_REPLY_BYTES];
    ta_buffer output = {bytes, sizeof bytes, 0};
    if (host_protocol == 2) {
        if (response.value.kind == TA_WIRE_NULL) return TA_TINYSCRIPT_OK;
        ta_writer writer = {&output, false};
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, response.id});
        ta_wire_value_write(&writer, &response.value, NULL);
        if (writer.failed) return TA_TINYSCRIPT_INVALID;
    } else if (!ta_wire_write_reply(&output, &response)) return TA_TINYSCRIPT_INVALID;
    return ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length});
}


static int check_request(ta_tinyscript_outcome outcome, const char *method, ta_wire_reply wanted)
{
    ta_wire_request request;
    return read_request(outcome.message, &request) && ta_equal(request.method, ta_text(method)) &&
        request.id == wanted.id &&
        (wanted.value.kind == TA_WIRE_NULL ? request.argument_count == 0 :
            request.argument_count == 1 && request.argument.kind == wanted.value.kind &&
            request.argument.number == wanted.value.number);
}

typedef struct {
    uint32_t kind;
    double input;
    ta_tinyscript_status status;
    double expected;
} generator_step;

typedef struct {
    const char *name;
    const generator_step *steps;
    size_t count;
} generator_case;

static int run_generator_case(const ta_tinyscript_module *module, regions memory, generator_case test)
{
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, 
        .name = ta_text(test.name), .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_invocation *invocation;
    if (!check(ta_tinyscript_invoke(module, &request, &invocation) == TA_TINYSCRIPT_OK, test.name)) return 0;
    ta_tinyscript_outcome outcome = {0};
    for (size_t index = 0; index < test.count; ++index) {
        generator_step step = test.steps[index];
        if (index != 0 && test.steps[index - 1].status == TA_TINYSCRIPT_EFFECT) {
            ta_wire_reply response = {
                .value = {.kind = TA_WIRE_NUMBER, .number = step.input},
            };
            ta_wire_request effect;
            if (!check(read_request(outcome.message, &effect) &&
                       ta_equal(effect.method, ta_text("clock.now")), "cleanup clock request")) return 0;
            response.id = effect.id;
            if (!check(reply(invocation, response) == TA_TINYSCRIPT_OK, "reply to cleanup effect")) return 0;
        } else if (index != 0) {
            const ta_tinyscript_resume_request resume = {step.kind, outcome.request, step.input};
            if (!check(ta_tinyscript_resume(invocation, &resume) == TA_TINYSCRIPT_OK, test.name)) return 0;
        }
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        for (uint32_t fuel = 0; fuel < 4096 && status == TA_TINYSCRIPT_YIELD; ++fuel)
            status = ta_tinyscript_run(invocation, 1, &outcome);
        bool has_result = status != TA_TINYSCRIPT_EFFECT; /* A bare return completes with undefined. */
        if (!check(status == step.status && (outcome.has_result != 0) == has_result &&
                   outcome.number == step.expected, test.name)) return 0;
    }
    return 1;
}

static const ta_tinyscript_module *prepare_source(regions memory, ta_tinyscript_source input);

static const ta_tinyscript_module *prepare_fixture(regions memory, const char *path)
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

static const ta_tinyscript_module *prepare_source(regions memory, ta_tinyscript_source input)
{
    const char *path = (const char *)input.name.data;
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, path)) return NULL;
    ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, path)) return NULL;
    return prepared.module;
}

static int aggregate_effects(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/aggregate-error.js");
    if (!module) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("parked"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *state;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    ta_buffer scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_invoke(module, &request, &state) == TA_TINYSCRIPT_OK, "invoke aggregate protocol")) return 0;
    for (unsigned phase = 1; phase <= 4; ++phase) {
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        /* One check per phase, not one per instruction, as the collection checks below. */
        bool retained = true;
        for (unsigned steps = 0; retained && steps < 10000 && status == TA_TINYSCRIPT_YIELD; ++steps) {
            status = ta_tinyscript_run(state, 1, &out);
            retained = ta_tinyscript_collect(state, scratch, &stats) == TA_TINYSCRIPT_OK;
        }
        if (!check(retained, "retain a partially filled errors list")) return 0;
        if (phase == 4) return check(status == TA_TINYSCRIPT_DONE && out.number == 6, "finish the resumed errors list");
        if (!check(status == TA_TINYSCRIPT_EFFECT && check_request(out, "clock.now", (ta_wire_reply){.id=phase}) &&
                   reply(state, (ta_wire_reply){phase, {TA_WIRE_NUMBER, phase, {0}}}) == TA_TINYSCRIPT_OK,
                   "resume the cause getter and both iterator values")) return 0;
    }
    return 0;
}

static int collection(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/heap.ts");
    if (!module) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("parked"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *inv;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    ta_buffer scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_invoke(module, &request, &inv) == TA_TINYSCRIPT_OK, "invoke GC fixture")) return 0;
    ta_tinyscript_status status;
    /* A collection after every instruction, counted as one check (as below): a count per
     * instruction would rise when the engine got slower. */
    bool collected = true;
    do {
        status = ta_tinyscript_run(inv, 1, &out);
        collected = ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK;
    } while (collected && status == TA_TINYSCRIPT_YIELD);
    if (!check(collected, "collect between generator instructions")) return 0;
    if (!check(status == TA_TINYSCRIPT_SUSPENDED && out.number == 11, "collect suspended generator")) return 0;
    ta_tinyscript_resume_request next = {TA_TINYSCRIPT_NEXT, out.request, 0};
    if (!check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK, "resume collected generator")) return 0;
    if (!check(ta_tinyscript_run(inv, 10000000, &out) == TA_TINYSCRIPT_EFFECT, "park under allocation pressure")) return 0;
    ta_bytes original = out.message;
    uint8_t bytes[128];
    if (original.length > sizeof bytes) return 0;
    ta_copy(bytes, original.data, original.length);
    ta_buffer tiny = {scratch.data, 1, 0};
    if (!check(ta_tinyscript_collect(inv, tiny, &stats) == TA_TINYSCRIPT_LIMIT &&
               ta_tinyscript_collect(inv, request.workspace, &stats) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK, "retry collection with separate scratch")) return 0;
    ta_wire_request pending;
    if (!check(read_request(out.message, &pending), "decode parked clock")) return 0;
    if (!check(stats.after_bytes < stats.before_bytes && stats.live_handles > 0 &&
               ta_equal(original, (ta_bytes){bytes, original.length}) &&
               check_request(out, "clock.now", (ta_wire_reply){.id=pending.id}), "release cycles and preserve borrowed CBOR")) return 0;
    if (!check(reply(inv, (ta_wire_reply){pending.id, {TA_WIRE_NUMBER, 100, {0}}}) == TA_TINYSCRIPT_OK, "reply after collection")) return 0;
    collected = true;
    do {
        status = ta_tinyscript_run(inv, 1, &out);
        collected = ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK;
    } while (collected && status == TA_TINYSCRIPT_YIELD);
    if (!check(collected, "collect after reply")) return 0;
    if (!check(status == TA_TINYSCRIPT_DONE && out.number == 145, "graph, iterators, symbol and closures survive compaction")) return 0;
    request.name = ta_text("taggedValues");
    uint8_t text[4];
    ta_buffer storage = {text, sizeof text, 0};
    ta_tinyscript_value value;
    if (!check(ta_tinyscript_invoke(module, &request, &inv) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(inv, 100000, &out) == TA_TINYSCRIPT_SUSPENDED &&
               ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_read_result(inv, &storage, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE && ta_equal(value.bytes, (ta_bytes){(const uint8_t *)"1\0" "2\0", 4}),
               "suspended tagged yield survives collection")) return 0;
    next = (ta_tinyscript_resume_request){TA_TINYSCRIPT_NEXT, out.request, 0};
    return check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK && ta_tinyscript_run(inv, 100000, &out) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_read_result(inv, &storage, &value) == TA_TINYSCRIPT_OK && value.kind == TA_TINYSCRIPT_STRING_VALUE &&
                 ta_equal(value.bytes, (ta_bytes){(const uint8_t *)"1\0" "2\0", 4}), "tagged generator return survives collection");
}

static int weak_collection(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/weak-collections.ts");
    if (!module) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("parked"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *inv;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_invoke(module, &request, &inv) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_SUSPENDED, "park weak graph")) return 0;
    ta_buffer scratch = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_collection stats;
    if (!check(ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK &&
               stats.live_handles >= 23 && stats.live_handles < 40 && stats.after_bytes < stats.before_bytes,
               "release weak key-value cycles while retaining the chain rooted in a generator")) return 0;
    ta_tinyscript_resume_request next = {TA_TINYSCRIPT_NEXT, out.request, 0};
    return check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_DONE && out.number == 20,
                 "trace a reverse-ordered chain of ephemerons through a suspended key");
}

/* An export to call: its name, the realm's slots it takes as arguments, and the fuel of its run
 * (0: the default 100000). */
typedef struct {
    const char *name;
    const uint32_t *slots;
    uint32_t count;
    uint64_t fuel;
} export_call;

static ta_tinyscript_status run_export(ta_tinyscript_invocation *realm, export_call export, ta_tinyscript_outcome *out)
{
    ta_tinyscript_call_request call = {ta_text(export.name), export.slots, export.count};
    ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(realm, export.fuel ? export.fuel : 100000, out) : status;
}

/* Date.now and console.log read as values are effect natives (d-effect-natives): a call through
 * the value raises the effect the direct call raises, byte for byte (several arguments formatted into
 * the one message), and its session suspends with no native below it, so it parks while another
 * session runs and resumes on the reply. */
static int effect_natives(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("effects.js"), ta_text(
        "export function clockDirect(){return Date.now()+1;}"
        "export function clockValue(){const now=Date.now;return now()+1;}"
        "export function logDirect(){console.log('order 7');return 3;}"
        "export function logValue(){const log=console.log;return log('%s %d','order',7)===undefined?3:0;}")});
    if (!module) return 0;
    static const char *const pairs[2][2] = {{"clockDirect", "clockValue"}, {"logDirect", "logValue"}};
    for (unsigned pair = 0; pair < 2; ++pair) {
        ta_tinyscript_invocation *realms[2];
        ta_tinyscript_outcome out[2];
        ta_wire_request effect[2];
        uint8_t messages[2][64];
        size_t lengths[2];
        void *workspaces[2] = {memory.frames, memory.other_frames};
        for (unsigned i = 0; i < 2; ++i) {
            if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                    .workspace = {workspaces[i], RUN_BYTES, 0}, .slot_count = 0}, &realms[i]) == TA_TINYSCRIPT_OK &&
                    effect_status(run_export(realms[i], (export_call){.name = pairs[pair][i]}, &out[i])) &&
                    read_request(out[i].message, &effect[i]) && out[i].message.length <= sizeof messages[i],
                    "an effect native suspends with its effect")) return 0;
            /* The request is the executor's until its next run: keep a copy. */
            memcpy(messages[i], out[i].message.data, out[i].message.length);
            lengths[i] = out[i].message.length;
        }
        /* Both sessions are suspended: the value's call parked while the direct call ran. */
        if (!check(lengths[0] == lengths[1] && memcmp(messages[0], messages[1], lengths[0]) == 0 &&
                   read_request((ta_bytes){messages[0], lengths[0]}, &effect[0]) &&
                   ta_equal(effect[0].method, ta_text(pair ? "console.write" : "clock.now")),
                   "a call through the value raises the direct call's effect, byte for byte")) return 0;
        ta_wire_reply response = pair ? (ta_wire_reply){effect[0].id, {TA_WIRE_NULL, 0, {0}}} :
            (ta_wire_reply){effect[0].id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}};
        double wanted = pair ? 3 : 1733300000001.0;
        for (unsigned j = 2; j-- > 0;) {
            ta_tinyscript_status status = reply(realms[j], response);
            while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realms[j], 1000000, &out[j]);
            if (!check(status == TA_TINYSCRIPT_DONE && out[j].number == wanted,
                       "the parked call resumes on the reply with the direct call's result")) return 0;
        }
        for (unsigned i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    }
    return 1;
}

/* Date's policies (d-date-policy): local time from the time-zone table the realm request lends, a
 * local time in a gap or an overlap taking the offset before the transition, UTC without a table;
 * new Date() and Date() read the clock as Date.now's effect, and its reply makes the object or the
 * string. The table is Berlin's in 2024: +01:00, +02:00 from 31 March 01:00 UTC, +01:00 from
 * 27 October 01:00 UTC. */
static int date_policies(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("dates.js"), ta_text(
        "export function zone(){"
        "if(new Date(2024,2,31,2,30).getTime()!==Date.UTC(2024,2,31,1,30)) return 1;"
        "if(new Date(2024,2,31,2,30).getHours()!==3) return 2;"
        "if(new Date(2024,9,27,2,30).getTime()!==Date.UTC(2024,9,27,0,30)) return 3;"
        "if(new Date(Date.UTC(2024,6,1)).getTimezoneOffset()!==-120) return 4;"
        "if(new Date(Date.UTC(2024,0,1)).getTimezoneOffset()!==-60) return 5;"
        "if(new Date(Date.UTC(2024,6,1)).toString()!=='Mon Jul 01 2024 02:00:00 GMT+0200') return 6;"
        "if(Date.parse('2024-07-01T02:00')!==Date.UTC(2024,6,1)) return 7;"
        "if(Date.parse('Mon Jul 01 2024 02:00:00 GMT+0200')!==Date.UTC(2024,6,1)) return 8;"
        "const d=new Date(2024,9,27,1,0); d.setHours(2,30); if(d.getTime()!==Date.UTC(2024,9,27,0,30)) return 9;"
        "return 0;}"
        "export function utc(){return new Date(2024,6,1).getTimezoneOffset()===0&&new Date(2024,6,1).getTime()===Date.UTC(2024,6,1)?0:1;}"
        "export function now(){return new Date().getTime()+1;}"
        "export function text(){return Date()==='Wed Dec 04 2024 09:13:20 GMT+0100'?0:1;}")});
    if (!module) return 0;
    static const ta_tinyscript_zone_transition transitions[] = {{1711846800000, 7200000}, {1729990800000, 3600000}};
    ta_tinyscript_time_zone berlin = {transitions, 2, 3600000};
    ta_tinyscript_invocation *realm, *plain;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                   .workspace = {memory.frames, RUN_BYTES, 0}, .time_zone = &berlin}, &realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
                   .workspace = {memory.other_frames, RUN_BYTES, 0}}, &plain) == TA_TINYSCRIPT_OK,
               "open realms with and without a time zone")) return 0;
    if (!check(run_export(realm, (export_call){.name = "zone"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "local time follows the realm's table, gaps and overlaps taking the offset before")) return 0;
    if (!check(run_export(plain, (export_call){.name = "utc"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "a realm without a table keeps local time in UTC")) return 0;
    static const char *const clocks[] = {"now", "text"};
    static const double wanted[] = {1733300000001.0, 0};
    for (unsigned i = 0; i < 2; ++i) {
        ta_wire_request effect;
        if (!check(run_export(realm, (export_call){.name = clocks[i]}, &out) == TA_TINYSCRIPT_EFFECT &&
                   read_request(out.message, &effect) && ta_equal(effect.method, ta_text("clock.now")),
                   "new Date() and Date() read the clock as Date.now's effect")) return 0;
        ta_tinyscript_status status = reply(realm, (ta_wire_reply){effect.id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}});
        while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realm, 1000000, &out);
        if (!check(status == TA_TINYSCRIPT_DONE && out.number == wanted[i],
                   "the clock's reply makes the Date or its string")) return 0;
    }
    ta_tinyscript_close_realm(realm);
    ta_tinyscript_close_realm(plain);
    return 1;
}

static int script_units(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.js"), ta_text("export function inspect(){return typeof items==='undefined' ? 0 : Number(items[0]);}")},
        {ta_text("begin.js"), ta_text("var items=[step()]; function step(){return 4;} "
            "var read=()=>items[0]; if(false){var declared;} var owner=()=>this;")},
        {ta_text("work.js"), ta_text("var items; items[0]=read()+5; for(var i=0;i<2;++i){items[0]=items[0]+1;} "
            "var strictError=false; try { delete items.length; } catch(e){strictError=e.name==='TypeError';} "
            "if(!strictError) throw 13; this.loose=4; if (!delete this.loose || 'loose' in this) throw 11; "
            "if(owner()!==this || !Object.hasOwn(this,'declared') || typeof i!=='number'){throw 12;}")},
    };
    ta_tinyscript_script scripts[] = {{.source = 1, .export_name = ta_text("begin")}, {.source = 2, .export_name = ta_text("work")}};
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 3, .scripts = scripts, .script_count = 2,
        .workspace = {memory.compilation, COMPILE_BYTES, 0}
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK,
               "compile independent script entry points")) return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "inspect"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(realm, (export_call){.name = "begin"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "work"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "inspect"}, &out) == TA_TINYSCRIPT_DONE && out.number == 11 &&
        run_export(realm, (export_call){.name = "begin"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "inspect"}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
        "script declarations appear on evaluation, share globals and can execute again")) return 0;

    scripts[1].export_name = ta_text("inspect");
    if (!check(ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK,
               "a script export cannot mask a module export")) return 0;
    scripts[1].export_name = (ta_bytes){(const uint8_t *)"\xff", 1};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "reject invalid UTF-8 before emitting a WASM export")) return 0;
    scripts[1].export_name = ta_text("work");
    sources[2].text = ta_text("return 3;");
    if (!check(ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK,
               "a script cannot return a value to the embedding function")) return 0;
    /* A Script is strict code without a directive (d-strict). */
    sources[2].text = ta_text("delete unqualified;");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script rejects deletion of a bare reference")) return 0;
    sources[2].text = ta_text("function f() { return () => { delete unqualified; }; }");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script's functions are strict too")) return 0;
    sources[2].text = ta_text("function f(o) { with (o) {} }");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a with statement is strict code's early error, not outside the profile")) return 0;
    sources[2].text = ta_text("var yield = 1;");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "yield is reserved in a Script")) return 0;
    sources[2].text = ta_text("export var shared = 1;");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script holds no export declaration")) return 0;
    sources[2].text = ta_text("import 'begin.js';");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script holds no import declaration")) return 0;
    sources[2].text = ta_text("for (var arguments = 1 in {}) {}");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script binds no arguments")) return 0;
    sources[2].text = ta_text("class let {}");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script binds no reserved word")) return 0;
    sources[2].text = ta_text("{ (() => this)().#hidden }");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
               "a Script names no private name outside a class")) return 0;
    sources[2].text = ta_text("let hidden=3; var hidden;");
    return check(ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK,
                 "reject conflicting declarations in a single script");
}

/* A session variable is a realm slot every source names (d-session-variables): modules and
 * scripts read and write it, a script's var of it declares nothing, it is not on globalThis, and
 * a read-only one refuses writes. The host reaches it through the slot. */
static int session_variables(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.ts"), ta_text("export function bump(){count=count+1;count+=1;count++;return count;} "
            "export function shape(){return typeof count+'/'+typeof missing+'/'+(Object.hasOwn(globalThis,'count')?1:0)+'/'+typeof frozen;} "
            "export function freeze(){try{frozen=2;return 0;}catch(e){return e.name==='TypeError'?1:0;}} "
            "export function nested(){const f=()=>count*2;return f();}")},
        {ta_text("script.js"), ta_text("var count; count = (count|0) + 10; var helper = 7; if (frozen !== 'fixed') throw 1;")},
    };
    ta_tinyscript_script scripts[] = {{.source = 1, .export_name = ta_text("setup")}};
    ta_tinyscript_session_variable variables[] = {{ta_text("count"), 1, 0}, {ta_text("frozen"), 0, 1}};
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 2, .scripts = scripts, .script_count = 1,
        .workspace = {memory.compilation, COMPILE_BYTES, 0}, .session_variables = variables, .session_variable_count = 2,
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile with session variables")) return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    uint16_t units[32];
    ta_tinyscript_buffer text_storage = {(uint8_t *)units, sizeof units, 0};
    ta_tinyscript_value fixed = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {(const uint8_t *)u"fixed", 10}};
    ta_tinyscript_value value;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module,
            .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &fixed) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "setup"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "bump"}, &out) == TA_TINYSCRIPT_DONE && out.number == 13 &&
        run_export(realm, (export_call){.name = "nested"}, &out) == TA_TINYSCRIPT_DONE && out.number == 26 &&
        run_export(realm, (export_call){.name = "freeze"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
        "modules and scripts share the slot; a read-only one throws TypeError")) return 0;
    if (!check(run_export(realm, (export_call){.name = "shape"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_read_result(realm, &text_storage, &value) == TA_TINYSCRIPT_OK &&
        value.kind == TA_TINYSCRIPT_STRING_VALUE &&
        ta_equal(value.bytes, (ta_bytes){(const uint8_t *)u"number/undefined/0/string", 50}),
        "typeof sees a session variable, which is not a property of globalThis")) return 0;
    if (!check(ta_tinyscript_save_result(realm, 1) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "shape"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_read_result(realm, &text_storage, &value) == TA_TINYSCRIPT_OK &&
        ta_equal(value.bytes, (ta_bytes){(const uint8_t *)u"string/undefined/0/string", 50}),
        "the host writes a session variable through its slot")) return 0;
    ta_tinyscript_close_realm(realm);
    sources[1].text = ta_text("let count = 1;");
    if (!check(ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK,
               "a script's lexical declaration of a session variable is a compile error")) return 0;
    sources[1].text = ta_text("function count() {}");
    if (!check(ta_tinyscript_compile(&request, &compiled) != TA_TINYSCRIPT_OK,
               "a script's function declaration of a session variable is a compile error")) return 0;
    sources[1].text = ta_text("var x;");
    variables[1].name = ta_text("count");
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID, "session variable names are distinct")) return 0;
    variables[1].name = ta_text("a-b");
    return check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID, "session variable names are identifiers");
}

/* A session variable never changes the library's code: one named TypeError is the program's, while a
 * library body (Object.groupBy's, from the guest library) throws the realm's TypeError with its own
 * message. */
static int library_ignores_session_variables(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.js"), ta_text("export function main(){ try { Object.groupBy(undefined, (x) => x); return 0; } "
            "catch (e) { return e.message === 'groupBy requires an iterable' && e.name === 'TypeError' && "
            "typeof TypeError === 'undefined' ? 1 : 2; } }")},
    };
    ta_tinyscript_session_variable variables[] = {{ta_text("TypeError"), 0, 0}};
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1,
        .workspace = {memory.compilation, COMPILE_BYTES, 0}, .session_variables = variables, .session_variable_count = 1,
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile with a session variable named TypeError"))
        return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    bool good = ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(),
            .module = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK;
    if (!check(good && run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
               "a library body throws the realm's TypeError whatever a session variable of that name holds")) return 0;
    ta_tinyscript_close_realm(realm);
    return 1;
}

/* A native function's [[Extensible]] is the session's: closing one in a realm leaves it open in
 * another realm of the same module, and a collection keeps it closed. */
static int native_extensible(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.ts"), ta_text("export function close(){Object.preventExtensions(Math.max);return Object.isExtensible(Math.max)?1:0;} "
            "export function open(){return (Object.isExtensible(Math.max)?1:0)+(Object.isExtensible(Math.min)?2:0);}")},
    };
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_prepare_request prepare = {{memory.image, 0}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *first, *second;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile the extensibility fixture")) return 0;
    prepare.image.length = compiled.image.length;
    return check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module,
            .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}}, &first) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module,
            .workspace = (ta_buffer){memory.other_frames, RUN_BYTES, 0}}, &second) == TA_TINYSCRIPT_OK &&
        run_export(first, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 3 &&
        run_export(first, (export_call){.name = "close"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(first, (ta_buffer){memory.compilation, RUN_BYTES, 0}, &stats) == TA_TINYSCRIPT_OK &&
        run_export(first, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2 &&
        run_export(second, (export_call){.name = "open"}, &out) == TA_TINYSCRIPT_DONE && out.number == 3,
        "a native function made non-extensible stays so in its session only, across a collection");
}

/* An UNSUPPORTED outcome names its reason in outcome.message when the runtime has
 * one (a planned global, d-unsupported-reason), and leaves it empty when not. */
static int unsupported_reason(regions memory)
{
    static const char source[] =
        "export function planned() { return WebAssembly.validate(new Map()); } "
        "export function bare() { return Object.defineProperty(new Map(), 'x', {value: 1}); }";
    static const char *const names[] = {"planned", "bare"};
    static const char *const reasons[] = {"WebAssembly", ""};
    const ta_tinyscript_module *module = prepare_source(memory,
        (ta_tinyscript_source){ta_text("unsupported.js"), {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    for (size_t index = 0; index < 2; ++index) {
        ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text(names[index]), .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_invocation *state;
        ta_tinyscript_outcome out = {0};
        size_t length = strlen(reasons[index]);
        if (!check(ta_tinyscript_invoke(module, &request, &state) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_run(state, 100000, &out) == TA_TINYSCRIPT_UNSUPPORTED &&
                   out.message.length == length && (length == 0 || memcmp(out.message.data, reasons[index], length) == 0),
                   index ? "an unsupported operation with no reason leaves the message empty"
                         : "a planned global is refused with its name as the reason")) return 0;
    }
    return 1;
}

/* Evaluate scripts independently so declaration checks run against the actual
 * realm. A failed declaration must leave earlier names in that script absent. */
static int script_lexicals(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.js"), ta_text("export function check(){return typeof secret==='undefined'?0:Number(secret);} "
            "export function leaks(){return Object.hasOwn(globalThis, 'leak')||Object.hasOwn(globalThis, 'leak2')?1:0;} "
            "export function errorName(err){return err.name==='SyntaxError'?1:err.name==='ReferenceError'?2:0;}")},
        {ta_text("setup.js"), ta_text("globalThis.secret = 8; var read=()=>secret;")},
        {ta_text("declare.js"), ta_text("const stride=2; let secret=start(); function start(){return 10;} secret+=stride;")},
        {ta_text("later.js"), ta_text("secret++; if(read()!==13||globalThis.secret!==8)throw 1; "
            "try{stride=9;throw 2;}catch(e){if(e.name!=='TypeError')throw 3;}")},
        {ta_text("conflict.js"), ta_text("var leak; let secret=99;")},
        {ta_text("restricted.js"), ta_text("var leak2; let Infinity=3;")},
        {ta_text("tdz.js"), ta_text("let early=typeof future; const future=2;")},
    };
    ta_tinyscript_script scripts[] = {{.source = 1, .export_name = ta_text("setup")}, {.source = 2, .export_name = ta_text("declare")}, {.source = 3, .export_name = ta_text("later")},
        {.source = 4, .export_name = ta_text("conflict")}, {.source = 5, .export_name = ta_text("restricted")}, {.source = 6, .export_name = ta_text("tdz")}};
    ta_tinyscript_compile_request request = {.sources=sources, .source_count=7, .scripts=scripts, .script_count=6,
        .workspace={memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result image = {.image={memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &image) == TA_TINYSCRIPT_OK, "compile script lexical declarations")) return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, image.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(realm, (export_call){.name = "setup"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 8 &&
        run_export(realm, (export_call){.name = "declare"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(realm, (ta_buffer){memory.other_frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "later"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 13,
        "closures and modules see global lexicals independently of same-name object properties")) return 0;
    const char *rejected[] = {"declare", "conflict", "restricted", "tdz"};
    for (unsigned i = 0; i < 4; ++i)
        if (!check(run_export(realm, (export_call){.name = rejected[i]}, &out) == TA_TINYSCRIPT_THROWN &&
            ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "errorName", .slots = (uint32_t[]){0}, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == (i == 3 ? 2 : 1),
            "declarations reject redeclaration, restricted globals and premature typeof")) return 0;
    return check(run_export(realm, (export_call){.name = "leaks"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "validate every declaration before creating global properties");
}

/* A session's globals leave as values and come back into a new realm (d-session-values): the
 * script's declare entry makes its function and its lexicals again and runs none of its
 * statements, ta_tinyscript_write_globals gives back the vars, the guest's globals and the
 * lexicals' values; a global holding another function refuses the read with its name. */
static int stored_globals(regions memory)
{
    ta_tinyscript_source sources[] = {
        {ta_text("entry.js"), ta_text(
            "export function check(){if(helper()!==2||counter!==3||tally!==11||limit!==5||runs!==1||"
            "extra.items[1]!==2||extra.name!=='crate')return 1;"
            "if(late!==undefined)return 2;"
            "try{limit=6;return 4;}catch(e){if(e.name!=='TypeError')return 5;}"
            "return Object.keys(globalThis).includes('extra')?0:6;}"
            "export function renamed(){return helper;}"
            "export function leak(){globalThis.callback=()=>1;}")},
        {ta_text("chart.js"), ta_text(
            "function helper(){return 2;} var counter=1; let tally=10; const limit=5; let late;"
            "globalThis.runs=(globalThis.runs||0)+1; counter+=helper(); tally+=1;"
            "globalThis.extra={name:'crate',items:[1,2]};")},
        {ta_text("rename.js"), ta_text("helper=7;")},
    };
    ta_tinyscript_script scripts[] = {
        {.source = 1, .export_name = ta_text("chart"), .declare_name = ta_text("chartDeclare")},
        {.source = 2, .export_name = ta_text("rename")}};
    ta_tinyscript_compile_request request = {.sources = sources, .source_count = 3, .scripts = scripts, .script_count = 2,
        .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result image = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &image) == TA_TINYSCRIPT_OK, "compile a script with a declare entry")) return 0;
    ta_tinyscript_prepare_request prepare = {{memory.image, image.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK, "prepare a script with a declare entry")) return 0;
    static uint8_t stored[4096], scratch[65536], name[8];
    ta_buffer state = {stored, sizeof stored, 0}, refused = {name, sizeof name, 0};
    ta_tinyscript_globals_read read = {.scratch = {scratch, sizeof scratch, 0}, .refused = &refused};
    ta_tinyscript_realm_request open = {.executor = executor(), .module = module.module,
                                        .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1};
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_open_realm(&open, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "chart"}, &out) == TA_TINYSCRIPT_DONE &&
               run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
               ta_tinyscript_read_globals(realm, &read, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_close_realm(realm) == TA_TINYSCRIPT_OK,
               "read a session's globals as values")) return 0;
    ta_tinyscript_globals_write write = {.message = {stored, state.length}, .scratch = {scratch, sizeof scratch, 0}};
    if (!check(ta_tinyscript_open_realm(&open, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "chartDeclare"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_write_globals(realm, &write) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "the declare entry and the stored values make the globals again, no statement run")) return 0;
    /* A declared function's name given a value: the value is state, and comes back over the function. */
    static uint8_t other[4096];
    state = (ta_buffer){stored, sizeof stored, 0};
    if (!check(ta_tinyscript_write_globals(realm, &write) == TA_TINYSCRIPT_INVALID &&
               run_export(realm, (export_call){.name = "rename"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_globals(realm, &read, &state) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "leak"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_globals(realm, &read, &(ta_buffer){other, sizeof other, 0}) == TA_TINYSCRIPT_UNSUPPORTED &&
               refused.length == 8 && memcmp(name, "callback", 8) == 0 &&
               ta_tinyscript_close_realm(realm) == TA_TINYSCRIPT_OK,
               "a global holding another function refuses the read with its name")) return 0;
    write.message = (ta_bytes){stored, state.length};
    return check(ta_tinyscript_open_realm(&open, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "chartDeclare"}, &out) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_write_globals(realm, &write) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "renamed"}, &out) == TA_TINYSCRIPT_DONE && out.number == 7 &&
                 ta_tinyscript_close_realm(realm) == TA_TINYSCRIPT_OK,
                 "a value given to a declared function's name comes back over the function");
}

static bool image_imports(ta_buffer image, const char *name)
{
    ta_bytes needle = ta_text(name);
    for (size_t i = 0; i + needle.length <= image.length; ++i)
        if (ta_equal((ta_bytes){image.data + i, needle.length}, needle)) return true;
    return false;
}

static int supplied_layouts(regions memory)
{
    ta_tinyscript_source unit = {ta_text("layouts.js"), ta_text(
        "function bump(entry){return entry.score+=1;} "
        "function captured(entry){return ()=>entry.score;} "
        "export function readGlobal(){return current.score;} "
        "export function main(){let reads=0;"
        "const p={get score(){reads++;return this.raw},set score(n){this.raw=n}};"
        "globalThis.current=Object.create(p);current.raw=4;"
        "if(bump(current)!==5||captured(current)()!==5||readGlobal()!==5||reads!==3)return 1;"
        "const other={score:9,tag:'x'};if(bump(other)!==10)return 2;"
        "Object.defineProperty(other,'score',{writable:false});"
        "try{bump(other);return 3;}catch(e){if(e.name!=='TypeError')return 4;}return 0;}")};
    ta_bytes fields[] = {ta_text("tag"), ta_text("score")};
    ta_tinyscript_record_layout facts[] = {
        {0, ta_text("bump"), ta_text("entry"), fields, 2},
        {0, ta_text("captured"), ta_text("entry"), fields, 2},
        {0, {0}, ta_text("current"), fields, 2},
    };
    ta_tinyscript_compile_request request = {
        .sources = &unit, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .layouts = facts,
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    for (uint32_t hints = 0; hints <= 1; ++hints) {
        request.layout_count = hints * 3;
        if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK &&
            image_imports(compiled.image, "shape_read") == (hints != 0) &&
            image_imports(compiled.image, "shape_write") == (hints != 0),
            "host layout facts specialize plain JavaScript")) return 0;
        ta_tinyscript_prepare_request prepare = {{memory.image, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
        ta_tinyscript_prepare_result module;
        ta_tinyscript_invocation *realm;
        ta_tinyscript_outcome out;
        if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
            "supplied layouts preserve prototype, receiver and descriptor behavior")) return 0;
    }
    fields[0] = fields[1];
    return check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
                 "reject duplicate fields in an embedding layout");
}

static int retained_session_records(regions memory, const char *build, const char *inspect)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/record-layouts.js");
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    const uint32_t slot = 0;
    const ta_tinyscript_value count = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 256};
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, slot, &count) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = build, .slots = &slot, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, slot) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, scratch, &gc) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = inspect, .slots = &slot, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "retained records share a layout while each keeps its own values and prototype after collection");
}


/* A host allocator over malloc that counts its blocks and bytes, as tinyactors-core's would. */
typedef struct { size_t blocks, bytes, most, allocations, taken; } heap_count;

static void *counted_allocate(void *context, size_t size, size_t align)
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

static void counted_release(void *context, void *pointer, size_t size)
{
    heap_count *count = context;
    --count->blocks;
    count->bytes -= size;
    free(pointer);
}

/* An export to call with one argument: its name and the realm's slot it takes. */
typedef struct {
    const char *name;
    uint32_t slot;
} slot_call;

static ta_tinyscript_status run_to_end(ta_tinyscript_invocation *realm, slot_call export, ta_tinyscript_outcome *out)
{
    ta_tinyscript_call_request call = {ta_text(export.name), &export.slot, 1};
    ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
    if (status != TA_TINYSCRIPT_OK) return status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

/* An executor opened on a workspace that is not zeroed starts with nothing of its own from the
 * allocator: closing it at once gives nothing back (its grown backtrack stack is NULL, not the
 * workspace's bytes). */
static int unzeroed_executor(regions memory)
{
    memset(memory.other_frames, 0xff, RUN_BYTES);
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    return check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK && count.blocks == 0 && count.bytes == 0,
        "an executor on a workspace of 0xff bytes closes with no block of its allocator");
}

/* An invocation with no workspace data takes a heap from its executor's allocator that grows up to
 * the workspace's capacity, as a realm's does: a program that needs far more than the opening block
 * finishes, and closing it gives every block back. Without an allocator it is INVALID; a ceiling
 * too low for the program is a LIMIT. */
static int growing_invocation(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-invocation.js");
    if (!module) return 0;
    ta_tinyscript_invocation *invocation = NULL;
    if (!check(ta_tinyscript_invoke(module, &(ta_tinyscript_invoke_request){.host_protocol = host_protocol,
            .name = ta_text("main"), .workspace = {NULL, 64u << 20, 0}}, &invocation) == TA_TINYSCRIPT_INVALID,
            "an invocation with no workspace data and no executor is INVALID")) return 0;
    for (int round = 0; round < 2; ++round) {
        heap_count count = {0};
        ta_tinyscript_executor *executor;
        if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor for a growing invocation"))
            return 0;
        size_t ceiling = round == 0 ? (size_t)64 << 20 : (size_t)64 << 10;
        if (!check(ta_tinyscript_invoke(module, &(ta_tinyscript_invoke_request){.host_protocol = host_protocol,
                .name = ta_text("main"), .workspace = {NULL, ceiling, 0}, .executor = executor}, &invocation) == TA_TINYSCRIPT_OK,
                "an invocation whose heap grows from the executor's allocator")) return 0;
        ta_tinyscript_outcome out;
        ta_tinyscript_status status;
        do status = ta_tinyscript_run(invocation, 100000000, &out);
        while (status == TA_TINYSCRIPT_YIELD);
        bool ran = round == 0 ? status == TA_TINYSCRIPT_DONE && out.number == 228889 && count.most > (1u << 20) :
            status == TA_TINYSCRIPT_LIMIT;
        if (!check(ran, round == 0 ? "a growing invocation finishes past a megabyte" : "a growing invocation stops at its ceiling with LIMIT") ||
            !check(ta_tinyscript_close_realm(invocation) == TA_TINYSCRIPT_OK && ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK &&
                   count.blocks == 0 && count.bytes == 0, "closing a growing invocation gives every block back")) return 0;
    }
    return 1;
}

/* A realm opened without a workspace takes its heap from the executor's allocator: it opens at 1
 * KiB, a built-in that needs far more than its gap still succeeds (overflow blocks, compacted into
 * one main block at the next safe point), it stops at its ceiling with LIMIT, and closing it gives
 * every block back. A heap that went idle shrinks at its second collection (d-heap-sizing). */
static int growing_heap(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor with an allocator"))
        return 0;
    /* A response of 4,000 choices: about 160 KB of Math, ten times the opening heap, in UTF-16. */
    enum { CHOICES = 4000 };
    size_t capacity = 64 + CHOICES * 48, length = 0;
    char *text = malloc(capacity);
    uint8_t *units = malloc(capacity * 2);
    if (!text || !units) return 0;
    length += (size_t)snprintf(text + length, capacity - length, "{\"model\":\"m\",\"choices\":[");
    for (uint32_t i = 0; i < CHOICES; ++i)
        length += (size_t)snprintf(text + length, capacity - length, "%s{\"index\":%u,\"text\":\"done\"}", i ? "," : "", i);
    length += (size_t)snprintf(text + length, capacity - length, "]}");
    for (size_t i = 0; i < length; ++i) { units[2 * i] = (uint8_t)text[i]; units[2 * i + 1] = 0; }
    ta_tinyscript_value response = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, length * 2}};
    ta_tinyscript_invocation *realm = NULL;
    ta_tinyscript_outcome out;
    size_t opened = 0;
    int parsed = check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
            .workspace = {NULL, 16u << 20, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        (opened = count.bytes) < 24 * 1024 &&
        ta_tinyscript_write_slot(realm, 0, &response) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "parse", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        out.number == (double)CHOICES * (CHOICES - 1) / 2 + (double)CHOICES &&
        length * 2 > 10 * 16384,
        "Math.parse of a document ten times the opening heap succeeds in one call");
    const ta_tinyscript_value rows = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3000};
    parsed = parsed && check(ta_tinyscript_write_slot(realm, 0, &rows) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "keep", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && count.most > 4 * opened,
        "a heap that grows past its opening size keeps every row through its moves");
    double expected = 0;
    for (uint32_t i = 0; i < 3000; ++i) {
        char label[32];
        expected += (double)i + i + 1 - snprintf(label, sizeof label, "order %u", i);
    }
    parsed = parsed && check(out.number == expected, "the rows' values after the heap moved");
    const ta_tinyscript_value ids = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 20000};
    parsed = parsed && check(ta_tinyscript_write_slot(realm, 0, &ids) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "listed", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 20000.0 * 7 - 1,
        "ToString of an array far past the gap succeeds in one call");
    const ta_tinyscript_value length_units = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 50000};
    parsed = parsed && check(ta_tinyscript_write_slot(realm, 0, &length_units) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "text", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 100000 * 4 + 1,
        "strings past the gap: replaceAll, toUpperCase, String.raw and concatenation");
    ta_tinyscript_collection gc;
    parsed = parsed && check(ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
        count.bytes < count.most / 4, "two collections of a heap that went idle shrink it");
    if (realm) ta_tinyscript_close_realm(realm);
    parsed = parsed && check(count.blocks == 0 && count.bytes == 0, "closing a realm gives back every block");
    ta_tinyscript_invocation *bounded = NULL;
    const ta_tinyscript_value many = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 1000000};
    int limited = check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
            .workspace = {NULL, 256 * 1024, 0}, .slot_count = 1}, &bounded) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(bounded, 0, &many) == TA_TINYSCRIPT_OK &&
        run_to_end(bounded, (slot_call){.name = "keep", .slot = 0}, &out) == TA_TINYSCRIPT_LIMIT && count.most <= 16u << 20,
        "a realm past its ceiling stops with LIMIT");
    if (bounded) ta_tinyscript_close_realm(bounded);
    limited = limited && check(count.blocks == 0, "closing a realm stopped at its ceiling gives back every block");
    free(text);
    free(units);
    return parsed && limited;
}

/* A run its fuel stopped is abandoned by the next call (d-fuel-abandon): inside a visitor's loop
 * over a large array (the library image's bridge frame on the stack), inside a try whose finally
 * then never runs, inside a generator's body, and inside a paused regular expression. Each next
 * call runs on a consistent realm: the writes the stopped run made stay, the generator reads as
 * completed, and a collection and fresh allocations after it keep every value. */
static int abandoned_runs(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("abandon.js"), ta_text(
        "let visited=0,cleaned=false,orders=[],steps;"
        "function* ticker(){while(true){visited++;}}"
        "export function visit(){orders.push({id:'A-17'});"
        "return Array.from({length:20000},(_,i)=>i).map(function(i){visited++;if(i===10000)while(true){}return i*2;}).length;}"
        "export function guarded(){try{while(true){visited++;}}finally{cleaned=true;}}"
        "export function start(){steps=ticker();steps.next();}"
        "export function match(){return /^(a+)+$/.test('a'.repeat(28)+'b');}"
        "export function check(){if(visited<10001)return 1;if(cleaned)return 2;"
        "if(orders.length!==1||orders[0].id!=='A-17')return 3;"
        "const after=steps?steps.next():{done:true};if(!after.done)return 4;"
        "const doubled=[1,2,3].map(x=>x*2);if(doubled.join()!=='2,4,6')return 5;"
        "const made=[];for(let i=0;i<500;i++)made.push({total:i});"
        "if(made[499].total!==499||orders[0].id!=='A-17')return 6;"
        "return /^[a-z]+-\\d+$/.test('order-17')?0:7;}")});
    if (!module) return 0;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK,
            "open a realm for abandoned runs")) return 0;
    static const char *const stopped[] = {"visit", "guarded", "start", "match"};
    int passed = 1;
    for (unsigned i = 0; i < sizeof stopped / sizeof *stopped && passed; ++i) {
        ta_tinyscript_call_request call = {ta_text(stopped[i]), NULL, 0};
        ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
        if (status == TA_TINYSCRIPT_OK) status = ta_tinyscript_run(realm, 5000000, &out);
        passed = check(status == TA_TINYSCRIPT_YIELD && out.instructions == 5000000, "a runaway export stops on its fuel");
        ta_tinyscript_collection gc;
        passed = passed && check(ta_tinyscript_collect(realm, (ta_buffer){memory.other_frames, RUN_BYTES, 0}, &gc) ==
            TA_TINYSCRIPT_OK, "a stopped run can be collected");
        passed = passed && check(run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
            "the next call abandons the stopped run: its writes stay, no finally runs, the heap and realm work");
    }
    ta_tinyscript_collection gc;
    passed = passed && check(ta_tinyscript_collect(realm, (ta_buffer){memory.other_frames, RUN_BYTES, 0}, &gc) ==
        TA_TINYSCRIPT_OK && run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "after a collection the realm still checks out");
    ta_tinyscript_close_realm(realm);
    return passed;
}

/* A compile costs more fuel than a run of 1000 has: the first run pauses before the compile takes
 * its operands, taking no workspace, and ends spent; the next compiles anyway and ends spent too;
 * the program then finishes. A cache hit costs its key and pauses nothing. */
static int paced_compile(ta_tinyscript_invocation *realm, const heap_count *count)
{
    uint32_t slot = 0;
    ta_tinyscript_outcome out;
    ta_tinyscript_call_request call = {ta_text("paced"), &slot, 1};
    size_t before = count->taken;
    int passed = check(ta_tinyscript_call(realm, &call) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(realm, 1000, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 1000 && count->taken == before,
        "a compile that costs more than the fuel left pauses before it starts");
    passed = passed && check(ta_tinyscript_run(realm, 1000, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 1000 &&
        count->taken - before > (1u << 20), "the next run compiles whatever its fuel, and ends spent");
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(realm, 1000, &out);
    while (status == TA_TINYSCRIPT_YIELD);
    passed = passed && check(status == TA_TINYSCRIPT_DONE && out.number == 12, "the paused compile's function is called");
    passed = passed && check(ta_tinyscript_call(realm, &call) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(realm, 1000, &out) == TA_TINYSCRIPT_DONE && out.number == 12, "a hit runs within a small run's fuel");
    return passed;
}

/* Code compiled at run time binds the program's session variables as the program's own code does
 * (d-eval-session-variables): it reads and writes them, a read-only one refuses a write, and the
 * same text in a program whose variables lie in other slots is compiled for that program. The realms'
 * heaps come from the executor's allocator: a session packed with no handles of its own takes its
 * first handle after a payload filled its main block (its string, its compiled function). */
static const ta_tinyscript_module *prepare_with_variables(uint8_t *image, uint8_t *module_storage,
                                                          const ta_tinyscript_compile_request *request)
{
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(request, &compiled) == TA_TINYSCRIPT_OK, "compile a program with session variables"))
        return NULL;
    ta_tinyscript_prepare_request prepare = {{image, compiled.image.length}, {module_storage, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare a program with session variables"))
        return NULL;
    return prepared.module;
}

/* An export called with no arguments, run until it ends. */
static ta_tinyscript_status run_whole(ta_tinyscript_invocation *realm, const char *name, ta_tinyscript_outcome *out)
{
    ta_tinyscript_status status = ta_tinyscript_call(realm, &(ta_tinyscript_call_request){ta_text(name), NULL, 0});
    if (status != TA_TINYSCRIPT_OK) return status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

static int compiled_session_variables(regions memory)
{
    static const char ledger[] =
        "import {compile} from \"tinyscript:compiler\";\n"
        "export function label(){return ('n'+count+'x').length;}\n"
        "export function reads(){return compile(\"n\",\"return count + n;\")(5);}\n"
        "export function writes(){compile(\"\",\"count = count * 2;\")();return count;}\n"
        "export function frozenWrite(){try{compile(\"\",\"frozen = 1;\")();return 0;}"
        "catch(e){return e.name==='TypeError'?1:0;}}\n"
        "export function scoped(){return compile(\"\",\"return (typeof globalThis.count === 'undefined' ? 1 : 0) + "
        "(frozen === 3 ? 10 : 0);\")();}\n";
    ta_tinyscript_source source = {ta_text("ledger.ts"), ta_text(ledger)};
    ta_tinyscript_session_variable first[] = {{ta_text("count"), 1, 0}, {ta_text("frozen"), 0, 1}};
    ta_tinyscript_session_variable second[] = {{ta_text("count"), 0, 0}};
    uint8_t *storage = malloc(2 * (IMAGE_BYTES + MODULE_BYTES));
    if (!storage) return 0;
    const ta_tinyscript_module *programs[2] = {
        prepare_with_variables(storage, storage + IMAGE_BYTES, &(ta_tinyscript_compile_request){
            .sources = &source, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
            .session_variables = first, .session_variable_count = 2}),
        prepare_with_variables(storage + IMAGE_BYTES + MODULE_BYTES, storage + 2 * IMAGE_BYTES + MODULE_BYTES,
            &(ta_tinyscript_compile_request){.sources = &source, .source_count = 1,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}, .session_variables = second, .session_variable_count = 1}),
    };
    int ok = programs[0] && programs[1];
    heap_count count = {0};
    ta_tinyscript_executor *executor = NULL;
    ok = ok && ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = 8u << 20}, &executor) == TA_TINYSCRIPT_OK;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2 && ok; ++i)
        ok = ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = programs[i],
            .workspace = {NULL, 16u << 20, 0},
            .slot_count = 2 - (uint32_t)i}, &realms[i]) == TA_TINYSCRIPT_OK;
    const ta_tinyscript_value three = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    const ta_tinyscript_value ten = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 10};
    const ta_tinyscript_value hundred = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 100};
    ta_tinyscript_outcome out;
    ok = ok && ta_tinyscript_write_slot(realms[0], 0, &three) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realms[0], 1, &ten) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realms[1], 0, &hundred) == TA_TINYSCRIPT_OK;
    ok = check(ok && run_whole(realms[0], "label", &out) == TA_TINYSCRIPT_DONE && out.number == 4,
        "a packed session's first string takes a handle") && ok;
    ok = check(ok && run_whole(realms[1], "label", &out) == TA_TINYSCRIPT_DONE && out.number == 5 &&
        run_whole(realms[0], "reads", &out) == TA_TINYSCRIPT_DONE && out.number == 15 &&
        run_whole(realms[0], "writes", &out) == TA_TINYSCRIPT_DONE && out.number == 20 &&
        run_whole(realms[0], "reads", &out) == TA_TINYSCRIPT_DONE && out.number == 25,
        "compiled code reads and writes a session variable") && ok;
    ok = check(ok && run_whole(realms[0], "frozenWrite", &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
        run_whole(realms[0], "scoped", &out) == TA_TINYSCRIPT_DONE && out.number == 11,
        "compiled code refuses a write to a read-only session variable, which is not on globalThis") && ok;
    ok = check(ok && run_whole(realms[1], "reads", &out) == TA_TINYSCRIPT_DONE && out.number == 105 &&
        run_whole(realms[0], "reads", &out) == TA_TINYSCRIPT_DONE && out.number == 25,
        "the same text in a program with other slots is that program's") && ok;
    for (int i = 0; i < 2; ++i) if (realms[i]) ta_tinyscript_close_realm(realms[i]);
    free(storage);
    return ok;
}

/* A function compiled at run time (tinyscript:compiler) is called, held while the session can reach
 * it, collected after its last reference, and compiled again from the executor's cache: a hit takes
 * no compile workspace from the allocator. With a ceiling below one entry, the collection that
 * releases the last reference evicts it (d-linked-images). */
static int runtime_compiler(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/compile-runtime.ts");
    if (!module) return 0;
    int passed = 1;
    for (unsigned round = 0; round < 2; ++round) {
        heap_count count = {0};
        ta_tinyscript_executor *executor;
        if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = round ? 1 : 4u << 20}, &executor) == TA_TINYSCRIPT_OK,
            "an executor with a compile cache")) return 0;
        ta_tinyscript_invocation *realm = NULL;
        ta_tinyscript_outcome out;
        ta_tinyscript_collection gc;
        const ta_tinyscript_value seed = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4};
        if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK, "a realm for compiled code")) return 0;
        size_t before = count.taken;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
            count.taken - before > (1u << 20), "a function compiled at run time is called");
        size_t entry = count.blocks;
        before = count.taken;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43 &&
            count.taken == before && count.blocks == entry, "the same source again is the cache's");
        passed = passed && check(ta_tinyscript_collect(realm, (ta_buffer){memory.compilation, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
            count.blocks == entry, "a collection keeps the code a session still reaches");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "drop", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_collect(realm, (ta_buffer){memory.compilation, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
            count.blocks < entry, "a collection after the last reference lets the code go: a number retains none");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "keepText", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_collect(realm, (ta_buffer){memory.compilation, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
            run_to_end(realm, (slot_call){.name = "readText", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
            "a collection keeps the code whose literal strings and keys a session holds");
        size_t released = count.blocks;
        before = count.taken;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
            (round ? count.taken - before > (1u << 20) : count.taken - before < 65536 && count.blocks > released),
            round ? "an evicted source is compiled again" : "a collected function is compiled again from the cache");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "mixed", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 + 10 + 900 + (4 + 2 + 3) * 10000,
            "compiled code reads built-ins, makes literal keys and strings, throws and calls the program");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "invalid", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
            "a body that does not parse, or parameters and a body valid only together, throw a SyntaxError");
        /* A realm at rest while another ran (parked, not current) still holds compiled code. */
        ta_tinyscript_invocation *other = NULL;
        passed = passed && check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, RUN_BYTES, 0}, .slot_count = 1}, &other) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(other, 0, &seed) == TA_TINYSCRIPT_OK &&
            run_to_end(other, (slot_call){.name = "holds", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_close_realm(other) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_INVALID,
            "an executor with a realm open is not closed");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
            "the refused close leaves the realm's compiled code");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "throwing", .slot = 0}, &out) == TA_TINYSCRIPT_THROWN &&
            run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
            "after a run that ends with what compiled code threw, the next call runs the program's export");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "stringify", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
            "a compiled library body that constructs prepares and reads the program's literal keys");
        if (!round) passed = passed && paced_compile(realm, &count);
        /* UNSUPPORTED ends the realm: one such case a round. */
        static const char cap[] = "compiling at run time a source above 256 KiB";
        passed = passed && check(run_to_end(realm, (slot_call){.name = round ? "huge" : "bigint", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED &&
            (!round || (out.message.length == sizeof cap - 1 && memcmp(out.message.data, cap, sizeof cap - 1) == 0)),
            round ? "a source above the cap is UNSUPPORTED" : "a body a linked image cannot hold is UNSUPPORTED");
        ta_tinyscript_close_realm(realm);
        passed = passed && check(ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK && count.blocks == 0 && count.bytes == 0,
            "closing the executor gives back its compile cache");
    }
    /* A cache whose next base passed its range's end (an image with no data at the end would put it
     * 8 past) refuses every compile; a compile there must not wrap the room left. Reaching the end
     * in a test would take some 500 MB of compiled literals, so the test moves it. */
    ta_tinyscript_executor *spent;
    heap_count spent_count = {0};
    ta_tinyscript_invocation *realm = NULL;
    ta_tinyscript_outcome out;
    passed = passed && check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&spent_count, counted_allocate, counted_release}, .compile_cache_bytes = 4u << 20}, &spent) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = spent, .module = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4}) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_DONE, "an executor whose literal range is spent");
    if (passed) spent->linked->next_base = TA_LINKED_RANGE_END + 8;
    passed = passed && check(run_to_end(realm, (slot_call){.name = "spent", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED,
        "a compile past the end of the literal range is UNSUPPORTED");
    if (realm) ta_tinyscript_close_realm(realm);
    if (passed) ta_tinyscript_close_executor(spent);
    realm = NULL;
    /* Without compile_cache_bytes an executor compiles nothing at run time. */
    ta_tinyscript_executor *plain;
    passed = passed && check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0}}, &plain) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = plain, .module = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4}) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED, "compiling at run time needs a compile cache");
    if (realm) ta_tinyscript_close_realm(realm);
    return passed;
}

/* The library image's first compile pauses a run with too little fuel left before it starts, as
 * compile_source does (paced_compile); the next run compiles it whatever its fuel. */
static int paced_library(ta_tinyscript_invocation *realm, const heap_count *count, const char *name)
{
    uint32_t slot = 0;
    ta_tinyscript_outcome out;
    ta_tinyscript_call_request call = {ta_text(name), &slot, 1};
    size_t before = count->taken;
    int passed = check(ta_tinyscript_call(realm, &call) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(realm, 1000, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 1000 && count->taken - before < 4096,
        "a library image that costs more than the fuel left pauses before it compiles (the cache's header aside)");
    passed = passed && check(ta_tinyscript_run(realm, 1000, &out) == TA_TINYSCRIPT_YIELD && count->taken - before > (1u << 20),
        "the next run compiles the library image whatever its fuel");
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(realm, 1000, &out);
    while (status == TA_TINYSCRIPT_YIELD);
    return passed && check(status == TA_TINYSCRIPT_DONE && out.number == 4, "the paused library call answers");
}

/* A compile workspace too small for the parse is LIMIT, a retry with more room, not a parser that
 * failed. The grammar takes no room (the generated parser reads its static tables in place): 16 KiB's
 * half for the parser is too small for the parse itself, 32 KiB is enough. */
/* A compile whose workspace runs out while a function is lowered is a LIMIT, which a caller meets
 * with a larger workspace, never a refusal ("not lowered yet"): every size from too small to enough. */
static int lowering_workspace(regions memory)
{
    static const uint8_t filename[] = "queue.js";
    char source[4096];
    size_t length = (size_t)snprintf(source, sizeof source, "export function drain(queue, events) {\n  const done = [];\n");
    for (int i = 0; i < 10; ++i)
        length += (size_t)snprintf(source + length, sizeof source - length,
            "  if (events?.length > %d) { queue.push(...events, ...[%d]); done.push(...queue.slice(%d)); }\n", i, i, i);
    length += (size_t)snprintf(source + length, sizeof source - length, "  return done.length;\n}\n");
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {(const uint8_t *)source, length}};
    bool compiled_once = false;
    for (size_t size = 16u << 10; size <= COMPILE_BYTES; size += size / 4) {
        ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
        ta_tinyscript_status status = ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
            .workspace = {memory.compilation, size, 0}}, &compiled);
        if (!check(status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_LIMIT, "a lowering short of workspace is LIMIT, not a refusal"))
            return 0;
        compiled_once = compiled_once || status == TA_TINYSCRIPT_OK;
    }
    return check(compiled_once, "the lowering sweep's largest workspace compiles");
}

static int small_compile_workspace(regions memory)
{
    static const uint8_t filename[] = "order.js", source[] = "export function total(): number { return 3; }";
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    static const char exhausted[] = "parser workspace exhausted";
    return check(ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
            .workspace = {memory.compilation, 16u << 10, 0}}, &compiled) == TA_TINYSCRIPT_LIMIT &&
        compiled.diagnostic.message && strcmp(compiled.diagnostic.message, exhausted) == 0,
        "a compile workspace with no room for the parse is LIMIT");
}

/* A module whose top level does not fit the image buffer is a LIMIT that names the buffer, which
 * a host grows and compiles again, as for a function that does not fit: not "not lowered yet". */
static int small_image_module(regions memory)
{
    static char text[32768];
    size_t length = (size_t)snprintf(text, sizeof text, "const totals = [];\n");
    for (unsigned order = 0; order < 400; ++order)
        length += (size_t)snprintf(text + length, sizeof text - length, "totals.push(%u * 3 + 7);\n", order);
    length += (size_t)snprintf(text + length, sizeof text - length, "export function main() { return totals.length; }\n");
    static const uint8_t filename[] = "orders.js";
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {(const uint8_t *)text, length}};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, 4096, 0}};
    ta_tinyscript_status status = ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}}, &compiled);
    static const char full[] = "the image exceeds its output buffer";
    return check(status == TA_TINYSCRIPT_LIMIT && compiled.diagnostic.message && strcmp(compiled.diagnostic.message, full) == 0,
        "a module's top level past the image buffer is LIMIT, naming the buffer");
}

/* Built-ins reached through a computed key in a program that links no wider visitor run in the
 * library image's (d-linked-images): compiled at the executor's first such call, kept in its cache,
 * and not compiled for a call whose arguments are primitives. Without a compile cache the native
 * answers and refuses a conversion that is guest code. */
static int library_image(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/library-image.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = 16u << 20}, &executor) == TA_TINYSCRIPT_OK,
        "an executor with a compile cache")) return 0;
    ta_tinyscript_invocation *realm = NULL;
    ta_tinyscript_outcome out;
    const ta_tinyscript_value seed = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4};
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK, "a realm for the library image")) return 0;
    int passed = check(run_to_end(realm, (slot_call){.name = "primitive", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4 && count.taken == 0,
        "a computed member with primitive arguments compiles no library image");
    passed = passed && paced_library(realm, &count, "concatenated") &&
        check(count.taken > (1u << 20), "a computed String member converts an object argument in the library image");
    passed = passed && check(count.most < (18u << 20) && count.taken < (19u << 20),
        "the library image compiles in one workspace of 16 MiB");
    size_t blocks = count.blocks, taken = count.taken;
    passed = passed && check(run_to_end(realm, (slot_call){.name = "searched", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4 &&
        count.taken - taken < 65536 && count.blocks >= blocks, "a second member runs in the cached library image");
    ta_tinyscript_close_realm(realm);
    passed = passed && check(ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK && count.blocks == 0 && count.bytes == 0,
        "closing the executor gives back the library image");
    ta_tinyscript_executor *plain;
    realm = NULL;
    passed = passed && check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0}}, &plain) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = plain, .module = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "primitive", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4 &&
        run_to_end(realm, (slot_call){.name = "concatenated", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED, "without a compile cache the native answers");
    if (realm) ta_tinyscript_close_realm(realm);
    return passed;
}

/* A member the program links the wider visitor for but does not name runs through its stub in the
 * library image's visitor (d-linked-images); without a compile cache the stub throws a TypeError. */
static int library_stub(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/library-stub.ts");
    if (!module) return 0;
    const ta_tinyscript_value seed = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4};
    int passed = 1;
    for (unsigned cached = 0; cached < 2; ++cached) {
        heap_count count = {0};
        ta_tinyscript_executor *executor;
        ta_tinyscript_invocation *realm = NULL;
        ta_tinyscript_outcome out;
        if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
                .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = cached ? 16u << 20 : 0}, &executor) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK, "a realm for a linked stub")) return 0;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "named", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4 && count.taken == 0,
            "a member the program names runs its own body");
        passed = passed && (cached ? paced_library(realm, &count, "bridged") && check(count.taken > (1u << 20),
                "a stub runs its member in the library image") :
            check(run_to_end(realm, (slot_call){.name = "refused", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
                "without a compile cache a stub throws a TypeError"));
        ta_tinyscript_close_realm(realm);
        passed = passed && check(ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK && count.blocks == 0,
            "closing the executor gives back the library image a stub compiled");
    }
    return passed;
}

/* A session whose live size alternates between two sizes, collected after each change, settles on
 * one main block: the keep rule of d-heap-sizing does not move it at every collection. The host
 * writes a string of one size or the other into a slot, so nothing runs and no garbage spills: each
 * block a collection takes (its scratch is the caller's) is a move of the main block. The larger
 * string is written while the smaller is still live, so the pairs are ones whose larger block holds
 * both. */
static int alternating_heap(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor with an allocator"))
        return 0;
    static const size_t pairs[][2] = {{100, 300}, {400, 900}, {1000, 2000}};
    static uint8_t units[2 * 2000];
    for (size_t i = 0; i < sizeof units; i += 2) { units[i] = 'x'; units[i + 1] = 0; }
    int settled = 1;
    for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; ++p) {
        ta_tinyscript_invocation *realm = NULL;
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 16u << 20, 0}, .slot_count = 1}, &realm) != TA_TINYSCRIPT_OK) return 0;
        size_t moves = 0;
        for (int cycle = 0; cycle < 24; ++cycle) {
            const ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 2 * pairs[p][cycle & 1]}};
            ta_tinyscript_collection gc;
            if (ta_tinyscript_write_slot(realm, 0, &text) != TA_TINYSCRIPT_OK) return 0;
            size_t before = count.allocations;
            if (ta_tinyscript_collect(realm, (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) != TA_TINYSCRIPT_OK) return 0;
            if (cycle >= 4) moves += count.allocations - before;
        }
        ta_tinyscript_close_realm(realm);
        settled = settled && moves == 0;
    }
    return check(settled, "a session alternating between two sizes keeps its main block");
}

/* Two sessions of one executor that add properties key by key in turn each make layouts; the
 * executor indexes the running session's alone, again from its handles once it is swapped back in,
 * so a session finds its own layouts and makes no more of them. */
/* A string's buffer keeps room for appending; a collection keeps only the bytes written. */
static int string_room(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    enum { UNITS = 1100 };
    const ta_tinyscript_value units = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = UNITS};
    ta_tinyscript_invocation *realm = NULL;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc = {0};
    int ok = ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
            .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &units) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "appended", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK;
    /* The text is 2 * (UNITS + 1) bytes, past the 1 KiB heap; its buffer took a block of 4 KiB. */
    ok = ok && gc.after_bytes < 2 * (UNITS + 1) + 1024;
    if (realm) ta_tinyscript_close_realm(realm);
    return check(ok && count.blocks == 0, "a collection gives back a string's room for appending");
}

static int packed_at_park(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value rows = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 300};
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_outcome out;
    int ok = 1;
    size_t bytes[4] = {0};
    for (int round = 0; round < 2 && ok; ++round) {
        /* Session 0 makes rows it drops at once, then keeps an order; session 1 keeps an order only. */
        ok = ta_tinyscript_write_slot(realms[0], 0, &rows) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[0], (slot_call){.name = "keep", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_write_slot(realms[0], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[0], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK;
        bytes[round * 2] = count.bytes;
        ok = ok && ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[1], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realms[1], 1) == TA_TINYSCRIPT_OK;
        bytes[round * 2 + 1] = count.bytes;
    }
    /* The rows leave session 0's heap about 150 KB of gap; parked while session 1 runs, it keeps its
     * live bytes only, and its next run grows it again in overflow blocks (158 KB unpacked). */
    ok = ok && bytes[1] * 4 < bytes[0] && bytes[3] * 4 < bytes[2];
    ok = ok && run_to_end(realms[0], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 7 * 3 + 3;
    /* Packed again while session 1 runs, session 0 logs a line: its message takes an overflow block. */
    ok = ok && run_to_end(realms[1], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE &&
        effect_status(run_to_end(realms[0], (slot_call){.name = "noted", .slot = 0}, &out)) && out.message.length > 8;
    ok = ok && take_log(realms[0], &out);
    ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
    while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realms[0], 1000000, &out);
    ok = ok && status == TA_TINYSCRIPT_DONE && out.number == 7;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "a session parked with a gap gives it back, and runs on");
}

/* Guest calls past the executor's inline frames take frames from its allocator, up to the request's
 * max_call_depth, past which a call throws a catchable RangeError. A session parked 300 calls deep
 * keeps its frames while another session runs as deep on the same executor, and resumes with them;
 * closing the executor gives the frames back. */
static int call_depth(regions memory)
{
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("depth.js"), ta_text(
        "export function deep(n){return n===0?Date.now():1+deep(n-1);}"
        "export function plain(n){return n===0?0:1+plain(n-1);}"
        "export function over(n){function f(k){return f(k+1)+1;}"
        "try{f(n);return 0;}catch(e){return e instanceof RangeError&&e.message==='Maximum call stack size exceeded'?1:2;}}")});
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (!check(ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}, .max_call_depth = 600}, &executor) == TA_TINYSCRIPT_OK,
        "an executor with a call depth")) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_outcome out[2];
    ta_wire_request effect[2];
    int ok = 1;
    for (int i = 0; i < 2 && ok; ++i) {
        const ta_tinyscript_value depth = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = i ? 200 : 300};
        ok = ta_tinyscript_write_slot(realms[i], 0, &depth) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "deep", .slot = 0}, &out[i]) == TA_TINYSCRIPT_EFFECT &&
            read_request(out[i].message, &effect[i]);
    }
    if (!check(ok, "two sessions wait on the clock, 300 and 200 calls deep")) return 0;
    for (int i = 0; i < 2 && ok; ++i) {
        ta_tinyscript_status status = reply(realms[i], (ta_wire_reply){effect[i].id, {TA_WIRE_NUMBER, 1000, {0}}});
        while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realms[i], 1000000, &out[i]);
        ok = status == TA_TINYSCRIPT_DONE && out[i].number == (i ? 1200 : 1300);
    }
    if (!check(ok, "a session parked deep resumes with its frames")) return 0;
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    ok = ta_tinyscript_write_slot(realms[0], 0, &zero) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "over", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1 &&
        run_to_end(realms[0], (slot_call){.name = "over", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1;
    if (!check(ok, "a call past max_call_depth throws a RangeError the guest catches")) return 0;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    if (!check(ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK && count.blocks == 0,
               "closing the executor gives its frames back")) return 0;
    /* With no allocator, the calls past the inline frames take the rest of the executor's own
     * workspace: 1,000 calls in 512 KiB, and past it a RangeError the guest catches. */
    ta_tinyscript_invocation *realm = NULL;
    const ta_tinyscript_value thousand = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 1000};
    ok = ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
            &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor,
            .module = module, .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &thousand) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "plain", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1000 &&
        ta_tinyscript_write_slot(realm, 0, &zero) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "over", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1;
    if (realm) ta_tinyscript_close_realm(realm);
    return check(ok && ta_tinyscript_close_executor(executor) == TA_TINYSCRIPT_OK,
                 "an executor without an allocator calls on in the rest of its workspace");
}

/* Calls on the session that is current, twice in a row, leave it as it is: a swap to the current
 * session would park it, and the park's collection would move its heap under the executor's
 * caches. Session 0 leaves a gap in its heap (a park would pack it) and keeps an order; each entry
 * point is then called on it twice, and the order and a new run still read right, under the
 * sanitizers, before and after session 1 runs. */
static int current_session_calls(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 16u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value rows = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 300};
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    /* A response larger than the heap's gap: written into a block of its own, which a park's
     * collection would move. */
    enum { CHOICES = 3000, CHOICE_BYTES = 32 };
    static char text[32 + CHOICES * CHOICE_BYTES];
    static uint8_t units[2 * sizeof text];
    size_t length = (size_t)snprintf(text, sizeof text, "{\"choices\":[");
    for (uint32_t i = 0; i < CHOICES; ++i)
        length += (size_t)snprintf(text + length, sizeof text - length, "%s{\"index\":%u}", i ? "," : "", i);
    length += (size_t)snprintf(text + length, sizeof text - length, "]}");
    for (size_t i = 0; i < length; ++i) { units[2 * i] = (uint8_t)text[i]; units[2 * i + 1] = 0; }
    const ta_tinyscript_value response = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, length * 2}};
    const double parsed = (double)CHOICES * (CHOICES - 1) / 2 + (double)CHOICES;
    ta_tinyscript_outcome out;
    int ok = 1;
    for (int round = 0; round < 2 && ok; ++round) {
        ok = ta_tinyscript_write_slot(realms[0], 0, &rows) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[0], (slot_call){.name = "keep", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_write_slot(realms[0], 0, &id) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realms[0], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[0], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run_jobs(realms[0]) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_run_jobs(realms[0]) == TA_TINYSCRIPT_DONE &&
            run_to_end(realms[0], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 7 * 3 + 3 &&
            run_to_end(realms[0], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 7 * 3 + 3 &&
            ta_tinyscript_write_slot(realms[0], 0, &response) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run_jobs(realms[0]) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_run_jobs(realms[0]) == TA_TINYSCRIPT_DONE &&
            run_to_end(realms[0], (slot_call){.name = "parse", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == parsed &&
            ta_tinyscript_run_jobs(realms[0]) == TA_TINYSCRIPT_DONE &&
            run_to_end(realms[0], (slot_call){.name = "parse", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == parsed;
        /* Session 1 runs, so session 0 is parked and swapped in again for the next round. */
        ok = ok && ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[1], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_run_jobs(realms[1]) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_run_jobs(realms[1]) == TA_TINYSCRIPT_DONE;
    }
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "calls on the current session, twice in a row, leave it as it is");
}

/* A session closed while it is current, after it ran on from a packed park: the blocks it took
 * since are listed by the executor, beside its tail, and closing it gives them back. Session 0 is
 * packed when session 1 runs, a string written into it moves its heap past the pinned block (its
 * tail), it is parked again (a young collection keeps that tail), and a second string takes blocks
 * once more before it is closed, still current. */
static int closed_while_current(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    static uint8_t units[2 * 600];
    for (size_t i = 0; i < sizeof units; i += 2) { units[i] = 'x'; units[i + 1] = 0; }
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_outcome out;
    int ok = ta_tinyscript_write_slot(realms[0], 0, &id) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK;
    for (int round = 0; round < 3 && ok; ++round) {
        const ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 200u * (unsigned)(round + 1)}};
        ok = ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realms[0], 0, &text) == TA_TINYSCRIPT_OK;
    }
    ta_tinyscript_close_realm(realms[0]);
    ta_tinyscript_close_realm(realms[1]);
    return check(ok && count.blocks == 0, "a session closed while current gives back the blocks it took since its park");
}

/* Two sessions each drive a ledger generator through next (tests/generators.js). Every step logs a
 * line from inside the generator body, so each session parks with its generator running inside
 * next; while it waits for the reply, it is collected and the other session runs, which packs its
 * heap. The suspended frame, its entries and the generator object survive both. A request's
 * message lives until the executor's next run, so its id is kept. */
static int answer_log(ta_tinyscript_invocation *realm, uint8_t id, ta_tinyscript_outcome *out)
{
    const uint8_t reply[] = {0x83, 1, id, 0xf6};
    /* Version 2's log is a notification: no reply, the next run goes on. */
    if (host_protocol != 2 && ta_tinyscript_reply(realm, (ta_bytes){reply, sizeof reply}) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status == TA_TINYSCRIPT_DONE;
}

static int next_driven_generators(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/generators.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_buffer scratch = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_collection gc;
    ta_tinyscript_outcome out[2];
    uint8_t ids[2] = {0, 0};
    int ok = 1;
    const ta_tinyscript_value first = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    for (int i = 0; i < 2 && ok; ++i)
        ok = ta_tinyscript_write_slot(realms[i], 0, &first) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "begin", .slot = 0}, &out[i]) == TA_TINYSCRIPT_DONE && out[i].number == 1;
    /* Steps 1 to 3 add an entry each; step 4 adds none and ends the ledger with the indexes' sum. */
    for (int step = 1; step <= 4 && ok; ++step) {
        const ta_tinyscript_value added = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = step == 4 ? 0 : step};
        for (int i = 0; i < 2 && ok; ++i)
            ok = ta_tinyscript_write_slot(realms[i], 0, &added) == TA_TINYSCRIPT_OK &&
                effect_status(run_to_end(realms[i], (slot_call){.name = "advance", .slot = 0}, &out[i])) &&
                out[i].message.length > 3 && (host_protocol == 2 || (ids[i] = out[i].message.data[2]) < 24) &&
                ta_tinyscript_collect(realms[i], scratch, &gc) == TA_TINYSCRIPT_OK;
        for (int i = 0; i < 2 && ok; ++i)
            ok = answer_log(realms[i], ids[i], &out[i]) && out[i].number == (step == 4 ? 0 + 1 + 2 + 3 : step + 1) &&
                ta_tinyscript_collect(realms[i], scratch, &gc) == TA_TINYSCRIPT_OK;
    }
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "generators driven by next survive a host effect, a collection and a park");
}

/* Two sessions on one executor run tests/regexp-resume.js's ticket checks on a small fuel. Each
 * match outlasts its run: it pauses in its engine run and goes on in a later one (d-native-fuel),
 * also inside a generator's body. Between its runs a session is collected and parked while the
 * other runs its matches over the same engine workspace; its resume object, a heap array its
 * pending handle roots, survives both. With fuel to spare the checks take one run; on the small
 * fuel the engine's steps, about 8.6 million, take each session more than 1000 runs. */
static ta_tinyscript_status paused_check(ta_tinyscript_invocation *realm, uint64_t fuel, ta_tinyscript_outcome *out)
{
    uint32_t slot = 0;
    ta_tinyscript_status status = ta_tinyscript_call(realm, &(ta_tinyscript_call_request){ta_text("check"), &slot, 1});
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(realm, fuel, out) : status;
}

static int paused_matches(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/regexp-resume.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value length = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 14};
    ta_buffer scratch = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_collection gc;
    ta_tinyscript_outcome out;
    const uint64_t spare = UINT64_C(1) << 40, small = 4000;
    int ok = ta_tinyscript_write_slot(realms[0], 0, &length) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realms[1], 0, &length) == TA_TINYSCRIPT_OK &&
        paused_check(realms[0], spare, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
    uint64_t runs[2] = {0, 0};
    ta_tinyscript_status status[2] = {TA_TINYSCRIPT_YIELD, TA_TINYSCRIPT_YIELD};
    while (ok && (status[0] == TA_TINYSCRIPT_YIELD || status[1] == TA_TINYSCRIPT_YIELD)) {
        for (int i = 0; i < 2 && ok; ++i) {
            if (status[i] != TA_TINYSCRIPT_YIELD) continue;
            status[i] = runs[i] ? ta_tinyscript_run(realms[i], small, &out) : paused_check(realms[i], small, &out);
            ++runs[i];
            ok = out.instructions <= small &&
                (status[i] == TA_TINYSCRIPT_YIELD ? ta_tinyscript_collect(realms[i], scratch, &gc) == TA_TINYSCRIPT_OK :
                                                    status[i] == TA_TINYSCRIPT_DONE && out.number == 0);
        }
    }
    ok = ok && runs[0] > 1000 && runs[1] > 1000;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "matches past a run's fuel pause and resume across parks and collections");
}

/* The native job loop over many runs (docs/native-drivers.md): two sessions on one executor drain
 * tests/job-loop.js's 200 reactions on a small fuel, collected between runs and each parked, its job
 * loop's driver frame on its stack, while the other runs; the jobs a drain leaves queued run before
 * the next call's own. Each reaches the outcome a run with fuel to spare reaches. */
static int paced_jobs(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/job-loop.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_buffer scratch = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_collection gc;
    ta_tinyscript_outcome out;
    const uint64_t spare = UINT64_C(1) << 40, small = 300;
    int ok = run_export(realms[0], (export_call){.name = "check", .fuel = spare}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realms[0], (export_call){.name = "summary", .fuel = spare}, &out) == TA_TINYSCRIPT_DONE;
    double expected = out.number;
    /* Each session: check, then the jobs its drains left, until none is queued; a run of either is
     * small, and the sessions take turns, each collected after a run its fuel stopped. */
    uint64_t runs[2] = {0, 0};
    bool finished[2] = {false, false}, started[2] = {false, false};
    ta_tinyscript_status status[2] = {TA_TINYSCRIPT_YIELD, TA_TINYSCRIPT_YIELD};
    while (ok && (!finished[0] || !finished[1])) {
        for (int i = 0; i < 2 && ok; ++i) {
            if (finished[i]) continue;
            if (!started[i]) {
                status[i] = run_export(realms[i], (export_call){.name = "check", .fuel = small}, &out);
                started[i] = true;
            } else if (status[i] == TA_TINYSCRIPT_YIELD) {
                status[i] = ta_tinyscript_run(realms[i], small, &out);
            } else {
                ta_tinyscript_status jobs = ta_tinyscript_run_jobs(realms[i]);
                if (jobs == TA_TINYSCRIPT_DONE) {
                    finished[i] = true;
                    continue;
                }
                ok = jobs == TA_TINYSCRIPT_OK;
                status[i] = ta_tinyscript_run(realms[i], small, &out);
            }
            ++runs[i];
            ok = ok && out.instructions <= small && (status[i] == TA_TINYSCRIPT_YIELD ?
                ta_tinyscript_collect(realms[i], scratch, &gc) == TA_TINYSCRIPT_OK : status[i] == TA_TINYSCRIPT_DONE);
        }
    }
    for (int i = 0; i < 2 && ok; ++i)
        ok = run_export(realms[i], (export_call){.name = "summary", .fuel = spare}, &out) == TA_TINYSCRIPT_DONE && out.number == expected;
    ok = ok && expected > 20000000 && runs[0] > 20 && runs[1] > 20;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "the native job loop pauses between jobs, parks and collects, and reaches the same outcome");
}

/* A packed session's next parks move only its young payloads (d-pack-at-park): its ledger stays
 * pinned while entries made since refer to it and it to them, and once the pinned payloads' dead
 * bytes pass their bound, a park packs the whole heap again. */
static int pinned_and_young(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    ta_tinyscript_outcome out;
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    int ok = ta_tinyscript_write_slot(realms[0], 0, &zero) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "openLedger", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[1], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[1], 1) == TA_TINYSCRIPT_OK;
    double sum = 0, posted = 0;
    size_t blocks[16] = {0}, bytes[16] = {0};
    for (int event = 0; event < 16 && ok; ++event) {
        /* Session 1 runs between session 0's events, so session 0 parks after each. */
        if (event == 10) {
            ok = run_to_end(realms[0], (slot_call){.name = "settle", .slot = 1}, &out) == TA_TINYSCRIPT_DONE;
            sum = posted;
        } else {
            ok = run_to_end(realms[0], (slot_call){.name = "post", .slot = 1}, &out) == TA_TINYSCRIPT_DONE;
            sum += ++posted;
        }
        ok = ok && run_to_end(realms[1], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 3 * 3 + 3 &&
            run_to_end(realms[0], (slot_call){.name = "audit", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == sum &&
            run_to_end(realms[1], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE;
        blocks[event] = count.blocks;
        bytes[event] = count.bytes;
    }
    /* Settling left dead bytes among the pinned payloads past their bound: that park packed the
     * whole heap. Its entries since stay young, in a tail beside the main block. */
    ok = ok && bytes[10] < bytes[9] && blocks[15] == blocks[10] + 1;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "a packed session's young payloads move at its parks, its pinned ones stay");
}

/* The bytes a ledger's session takes from the allocator over 16 events, its heap packed at each park:
 * name posts each entry. */
static size_t ledger_taken(regions memory, const char *name)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    ta_tinyscript_outcome out;
    int ok = ta_tinyscript_write_slot(realms[0], 0, &zero) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "openLedger", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[1], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[1], 1) == TA_TINYSCRIPT_OK;
    size_t before = count.taken;
    for (int event = 0; event < 16 && ok; ++event) {
        ok = run_to_end(realms[0], (slot_call){.name = name, .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == event + 1 &&
            run_to_end(realms[1], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE;
    }
    size_t taken = count.taken - before;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return ok && count.blocks == 0 ? taken : 0;
}

/* A number's text in a packed session's heap: "entry " + amount takes blocks the size of what it
 * makes, never one of the overflow path's opening 4 KiB for a few units. It took 4 KiB twice an
 * event, the number's text and the concatenation's room: 297,312 bytes over the 16 events against
 * 85,145 for an entry noted by a literal; sized, 195,228 (its second handle an entry moves the main
 * block, d-pinned-main). */
static int number_text_in_packed_heap(regions memory)
{
    size_t plain = ledger_taken(memory, "post"), noted = ledger_taken(memory, "postNoted");
    return check(plain && noted && noted < plain * 3, "a number's text in a packed heap takes blocks of its size");
}

/* A collection roots only the well-known slots a session keeps: the image fills the others with its
 * own objects. The global object and the function registry are slots the image leaves empty, which a
 * session fills when it names globalThis or gives a function a property; Math's property is a copy
 * of an image object. Each survives the collection of a packed session's park, and an explicit one. */
static int kept_well_known_roots(regions memory)
{
    static const char source[] =
        "function audit() { return 0; }\n"
        "export function fill(unused) { globalThis.kept = {n: 1}; audit.extra = {n: 2}; Math.kept = {n: 3}; return 0; }\n"
        "export function churn(unused) { const rows = []; for (let i = 0; i < 3000; i++) rows.push({i}); return rows.length; }\n"
        "export function read(unused) { return globalThis.kept.n + audit.extra.n + Math.kept.n; }\n"
        "export function idle(unused) { return 0; }\n";
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("kept-roots.js"), {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return check(0, "kept well-known roots: prepare");
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK ||
            ta_tinyscript_write_slot(realms[i], 0, &zero) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    /* Session 0 fills the slots, then drops 3000 rows: parked while session 1 runs, it is packed. */
    int ok = run_to_end(realms[0], (slot_call){.name = "fill", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        run_to_end(realms[0], (slot_call){.name = "churn", .slot = 0}, &out) == TA_TINYSCRIPT_DONE;
    size_t unpacked = count.bytes;
    ok = ok && run_to_end(realms[1], (slot_call){.name = "idle", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && count.bytes < unpacked &&
        run_to_end(realms[0], (slot_call){.name = "read", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 6 &&
        run_to_end(realms[0], (slot_call){.name = "churn", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(realms[0], (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "read", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 6;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "the well-known slots a session keeps survive its collections");
}

static int layouts_across_swaps(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    int ok = 1;
    uint32_t handles[2] = {0, 0};
    for (int round = 0; round < 8 && ok; ++round) {
        int i = round & 1;
        const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = round};
        ta_tinyscript_outcome out;
        ta_tinyscript_collection gc;
        /* Each session keeps its last order, so its layouts stay live across the other's turn. */
        ok = ta_tinyscript_write_slot(realms[i], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realms[i], 1) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == round * 3 + 3 &&
            ta_tinyscript_collect(realms[i], (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK;
        /* A session that made new layouts in place of its own would leave them live beside the old. */
        if (ok && round >= 2) ok = gc.live_handles == handles[i];
        handles[i] = gc.live_handles;
    }
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "sessions that make layouts in turn each find their own again");
}

static int function_property_roots(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/function-properties.js");
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection before, after;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "retained"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, scratch, &before) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "surviving", .slots = (uint32_t[]){0}, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
        ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK && after.live_handles < before.live_handles &&
        run_export(realm, (export_call){.name = "staticOnly"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
        "collect an unreachable closure/prototype cycle while the realm retains static function properties");
}

static int host_globals(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/global-object.js");
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "channelName"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "channelValue"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(realm, 0, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 1, NULL) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, scratch, &gc) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "inspectChannel"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2,
        "host-owned property remains rooted, hidden and read-only after collection")) return 0;
    return check(run_export(realm, (export_call){.name = "reservedName"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_bind_global(realm, 0, 1) == TA_TINYSCRIPT_INVALID &&
        ta_tinyscript_bind_global(realm, 1, 0) == TA_TINYSCRIPT_INVALID,
        "the host cannot replace a standard global or bind a non-string key");
}

static int global_environment(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/global-object.js");
    ta_tinyscript_invocation *a, *b;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_buffer scratch = {memory.compilation, COMPILE_BYTES, 0};
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(a, scratch, &gc) == TA_TINYSCRIPT_OK &&
        run_export(b, (export_call){.name = "publishedSize"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(a, (export_call){.name = "publishedSize"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2,
        "global properties survive collection between calls and stay private to their realm");
}

/* Every realm of a module reads the intrinsics in one image heap and changes only its own copy:
 * what one session does to the built-ins no other session sees, and the image stays as prepared. */
static int image_isolation(regions memory)
{
    static const char source[] =
        "export function patch() {\n"
        "    Array.prototype.extra = 1; Object.prototype.inherited = 2; Math.answer = 42;\n"
        "    delete globalThis.Number; globalThis.added = 3; Object.preventExtensions(Math);\n"
        "    String.prototype.trim = () => 'patched';\n"
        "    return 0;\n"
        "}\n"
        "export function patched() {\n"
        "    if ([].extra !== 1 || ({}).inherited !== 2 || Math.answer !== 42) return 1;\n"
        "    if (Object.hasOwn(globalThis, 'Number') || globalThis.added !== 3 || Object.isExtensible(Math)) return 2;\n"
        "    return ' x '.trim() === 'patched' ? 0 : 3;\n"
        "}\n"
        "export function pristine() {\n"
        "    if ('extra' in [] || 'inherited' in {} || 'answer' in Math) return 1;\n"
        "    if (!Object.hasOwn(globalThis, 'Number') || Number('8') !== 8 || 'added' in globalThis) return 2;\n"
        "    if (!Object.isExtensible(Math) || ' x '.trim() !== 'x') return 3;\n"
        "    try { Math.PI = 3; return 5; } catch (e) { if (!(e instanceof TypeError) || Math.PI === 3) return 6; }\n"
        "    return Object.getPrototypeOf(globalThis) === Object.prototype ? 0 : 4;\n"
        "}\n";
    const ta_tinyscript_module *module = prepare_source(memory, (ta_tinyscript_source){ta_text("image-isolation.js"), {(const uint8_t *)source, sizeof source - 1}});
    uint8_t *prepared = malloc(MODULE_BYTES);
    if (!module || !prepared) return check(0, "image isolation: prepare");
    memcpy(prepared, memory.module, MODULE_BYTES);
    ta_tinyscript_invocation *a, *b;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_buffer scratch = {memory.compilation, COMPILE_BYTES, 0};
    int ok = check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "patch"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(a, scratch, &gc) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "patched"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(b, (export_call){.name = "pristine"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        memcmp(prepared, memory.module, MODULE_BYTES) == 0,
        "one realm's changes to the built-ins stay its own, and the image heap is not written");
    free(prepared);
    return ok;
}

static int boxed_roots(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/numeric-boxes.js");
    ta_tinyscript_invocation *realm;
    ta_tinyscript_collection stats;
    ta_tinyscript_outcome out;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "storeBoxes"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(realm, scratch, &stats) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "inspectBoxes"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "compaction retains primitive slots, BigInt magnitude and ordinary fields on wrapper objects");
}

static int structured_slots(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/realm.ts");
    ta_tinyscript_invocation *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    uint8_t bytes[128];
    ta_buffer out = {bytes, sizeof bytes, 0};
    static const uint8_t tree[] = {0xa3, 0x61,'x',0x85,0xf5,0xf4,0xf6,0xf7,0xc3,0x41,0x01,
        0x69,'_','_','p','r','o','t','o','_','_',0xa1,0x61,'1',0x64,0xf0,0x9f,0x90,0x9c,
        0x61,'z',0xfb,0x80,0,0,0,0,0,0,0};
    ta_bytes original = {tree, sizeof tree};
    if (!module || !check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = original, .scratch = scratch}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 1, .scratch = scratch}, &out) == TA_TINYSCRIPT_OK &&
            ta_equal(original, (ta_bytes){out.data,out.length}), "CBOR tree preserves named keys, Unicode, minus zero and undefined")) return 0;
    ta_tinyscript_outcome outcome;
    if (!check(run_export(realm, (export_call){.name = "initialize"}, &outcome) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 0, .scratch = scratch}, &out) == TA_TINYSCRIPT_UNSUPPORTED,
            "a cyclic guest record cannot cross a CBOR data boundary")) return 0;
    ta_tinyscript_collection before, after;
    if (ta_tinyscript_collect(realm, scratch, &before) != TA_TINYSCRIPT_OK) return 0;
    /* Leave interior free handles below a live record, then force a
     * malformed import to consume and restore some of those handles. */
    if (ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 0, .message = original, .scratch = scratch}) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = original, .scratch = scratch}) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_write_slot(realm, 0, NULL) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_collect(realm, scratch, &before) != TA_TINYSCRIPT_OK) return 0;
    for (unsigned i = 0; i < sizeof tree; ++i) {
        if (ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = (ta_bytes){tree,i}, .scratch = scratch}) == TA_TINYSCRIPT_OK) return 0;
    }
    const uint8_t duplicate[] = {0xa2,0x61,'x',0,0x61,'x',1}, invalid[] = {0x81,0x62,0xc0,0x80};
    if (!check(ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = (ta_bytes){duplicate,sizeof duplicate}, .scratch = scratch}) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = (ta_bytes){invalid,sizeof invalid}, .scratch = scratch}) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 1, .message = original, .scratch = (ta_buffer){0}}) == TA_TINYSCRIPT_LIMIT &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 1, .scratch = scratch}, &(ta_buffer){bytes,2,0}) == TA_TINYSCRIPT_LIMIT &&
            ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
            before.after_bytes == after.before_bytes && before.live_handles == after.live_handles &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 1, .scratch = scratch}, &out) == TA_TINYSCRIPT_OK &&
            ta_equal(original, (ta_bytes){out.data,out.length}), "failed imports preserve the entire realm for retry")) return 0;
    static const uint8_t forms[] = {0x83,0xf9,0x3e,0x00,0xfa,0x3f,0x80,0x00,0x00,0x1b,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    static const uint8_t normalized[] = {0x83,0xfb,0x3f,0xf8,0,0,0,0,0,0,1,0xc2,0x48,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    if (!check(ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 0, .message = (ta_bytes){forms,sizeof forms}, .scratch = scratch}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 0, .scratch = scratch}, &out) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){normalized,sizeof normalized}, (ta_bytes){out.data,out.length}),
            "decode binary16, binary32 and full-width unsigned CBOR integers")) return 0;
    uint8_t deep[513], copy[sizeof deep];
    for (size_t i = 0; i < sizeof deep - 1; ++i) deep[i] = 0x81;
    deep[sizeof deep - 1] = 0xf6;
    ta_buffer nested = {copy,sizeof copy,0};
    return check(ta_tinyscript_write_cbor_slot(realm, &(ta_tinyscript_cbor_write){.slot = 0, .message = (ta_bytes){deep,sizeof deep}, .scratch = scratch}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, &(ta_tinyscript_cbor_read){.slot = 0, .scratch = scratch}, &nested) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){deep,sizeof deep}, (ta_bytes){copy,nested.length}), "512 nested CBOR arrays use bounded caller scratch");
}

/* A compile request's files (d-compile-rounds): without a resolver, an import reads them by name
 * and a name they do not hold is missing (a closed world). Here an extensionless TypeScript import
 * finds tax.js after tax.ts is missing, a package resolves through node_modules/ and its
 * package.json, and an import() of a module the files lack rejects when it runs. */
static int request_files(regions memory)
{
    static const char main_text[] =
        "import { rate } from './tax';\n"
        "import { format } from 'receipts';\n"
        "export async function main(): Promise<string> {\n"
        "  let missing = 'loaded';\n"
        "  try { await import('./absent.js'); } catch (e) { missing = 'rejected'; }\n"
        "  return format(100 * rate) + ' ' + missing;\n"
        "}\n";
    const ta_tinyscript_source sources[] = {{ta_text("main.ts"), ta_text(main_text)}};
    const ta_tinyscript_source files[] = {
        {ta_text("tax.js"), ta_text("export const rate = 0.25;")},
        {ta_text("node_modules/receipts/package.json"), ta_text("{\"name\": \"receipts\", \"type\": \"module\", \"exports\": \"./index.js\"}")},
        {ta_text("node_modules/receipts/index.js"), ta_text("export function format(n) { return n.toFixed(2) + ' EUR'; }")},
    };
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .files = files, .file_count = 3,
    };
    /* The async main links the promise driver: an image and module larger than the suite's buffers. */
    enum { FILES_IMAGE_BYTES = 1 << 20, FILES_MODULE_BYTES = 4 << 20 };
    static uint8_t image[FILES_IMAGE_BYTES], module[FILES_MODULE_BYTES];
    ta_tinyscript_compile_result compiled = {.image = {image, sizeof image, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile with the request's files")) return 0;
    ta_tinyscript_prepare_request prepare = {{image, compiled.image.length}, {module, sizeof module, 0}};
    ta_tinyscript_prepare_result prepared;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(),
                   .module = prepared.module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE, "run the program the files make")) return 0;
    uint8_t storage[256], text[64];
    ta_tinyscript_buffer buffer = {storage, sizeof storage, 0}, utf8 = {text, sizeof text, 0};
    ta_tinyscript_settled settled;
    int ok = check(ta_tinyscript_read_settled(realm, &buffer, &settled) == TA_TINYSCRIPT_OK &&
                   settled.state == TA_TINYSCRIPT_PROMISE_FULFILLED && settled.value.kind == TA_TINYSCRIPT_STRING_VALUE &&
                   ta_tinyscript_encode_utf8(settled.value.bytes, &utf8) == TA_TINYSCRIPT_OK &&
                   ta_equal((ta_bytes){utf8.data, utf8.length}, ta_text("25.00 EUR rejected")),
                   "imports read the request's files, and a name they lack is missing");
    ta_tinyscript_close_realm(realm);
    return ok;
}

/* A compile that asks for its files (d-compile-rounds): each source.read request is an async
 * request frame, and the answers come back in any order, a file's bytes or NotFoundError. The image
 * is the one the same files compile to as a closed world. */
typedef struct { const ta_tinyscript_source *files; uint32_t count; } file_table;

/* The answer to a source.read request in output: the file's bytes, or NotFoundError. */
static size_t source_reply(file_table table, const ta_wire_frame *frame, ta_buffer *output)
{
    ta_bytes arguments = frame->arguments, name;
    uint64_t count;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) || count != 1 || !ta_cbor_read_span(&arguments, TA_CBOR_TEXT, &name))
        return 0;
    ta_writer writer = {output, false};
    for (uint32_t i = 0; i < table.count; ++i) {
        if (!ta_equal(table.files[i].name, name)) continue;
        ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_REPLY, frame->id});
        ta_cbor_head(&writer, TA_CBOR_BYTES, table.files[i].text.length);
        ta_write(&writer, table.files[i].text);
        return writer.failed ? 0 : output->length;
    }
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_WIRE_THROWN_REPLY, frame->id});
    ta_cbor_head(&writer, TA_CBOR_MAP, 1);
    ta_cbor_head(&writer, TA_CBOR_TEXT, 4);
    ta_write(&writer, ta_text("name"));
    ta_cbor_head(&writer, TA_CBOR_TEXT, 13);
    ta_write(&writer, ta_text("NotFoundError"));
    return writer.failed ? 0 : output->length;
}

static int resumable_compile(regions memory)
{
    static const char main_text[] =
        "import { rate } from './tax';\n"
        "import { format } from 'receipts';\n"
        "import { total } from './cart/total.ts';\n"
        "export async function main(): Promise<string> {\n"
        "  let missing = 'loaded';\n"
        "  try { await import('./absent.js'); } catch (e) { missing = 'rejected'; }\n"
        "  return format(total([40, 60]) * rate) + ' ' + missing;\n"
        "}\n";
    const ta_tinyscript_source sources[] = {{ta_text("main.ts"), ta_text(main_text)}};
    const ta_tinyscript_source files[] = {
        {ta_text("tax.js"), ta_text("export const rate = 0.25;")},
        {ta_text("cart/total.ts"), ta_text("import { sum } from '../lines/sum';\nexport function total(xs: number[]): number { return sum(xs); }")},
        {ta_text("lines/sum.ts"), ta_text("export function sum(xs: number[]): number { let s = 0; for (const x of xs) s += x; return s; }")},
        {ta_text("node_modules/receipts/package.json"), ta_text("{\"name\": \"receipts\", \"type\": \"module\", \"exports\": \"./index.js\"}")},
        {ta_text("node_modules/receipts/index.js"), ta_text("export function format(n) { return n.toFixed(2) + ' EUR'; }")},
    };
    const file_table table = {files, sizeof files / sizeof files[0]};
    enum { FILES_IMAGE_BYTES = 1 << 20, DISCOVERY_BYTES = 8 << 20, FRAME_BYTES = 512, MOST_REQUESTS = 64 };
    static uint8_t closed[FILES_IMAGE_BYTES], asked[FILES_IMAGE_BYTES], discovery[DISCOVERY_BYTES];
    static uint8_t replies[MOST_REQUESTS][FRAME_BYTES];
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .files = files, .file_count = table.count,
    };
    ta_tinyscript_compile_result closed_result = {.image = {closed, sizeof closed, 0}};
    if (!check(ta_tinyscript_compile(&request, &closed_result) == TA_TINYSCRIPT_OK, "compile the files as a closed world")) return 0;
    request.files = NULL;
    request.file_count = 0;
    ta_tinyscript_compilation *compilation;
    ta_tinyscript_compile_start start = {&request, {discovery, sizeof discovery, 0}};
    if (!check(ta_tinyscript_compile_begin(NULL, &start, &compilation) == TA_TINYSCRIPT_OK, "begin a compile that asks for its files"))
        return 0;
    ta_tinyscript_compile_result result = {.image = {asked, sizeof asked, 0}};
    ta_tinyscript_outcome outcome;
    ta_tinyscript_status status;
    uint32_t rounds = 0, requests = 0;
    int ok = 1;
    while ((status = ta_tinyscript_compile_run(compilation, &result, &outcome)) == TA_TINYSCRIPT_NOTIFY ||
           status == TA_TINYSCRIPT_WAITING) {
        ta_bytes reply_frames[MOST_REQUESTS];
        uint32_t pending = 0;
        /* A round: every request the compile hands out until it waits, then the answers, last first. */
        while (status == TA_TINYSCRIPT_NOTIFY) {
            ta_wire_frame frame;
            ok = ok && check(ta_wire_read_frame(outcome.message, &frame) && frame.kind == TA_WIRE_ASYNC_REQUEST &&
                             frame.id == outcome.request && ta_equal(frame.method, ta_text("source.read")) &&
                             requests < MOST_REQUESTS, "a source.read request is an async request frame");
            if (!ok) break;
            ta_buffer reply = {replies[requests], FRAME_BYTES, 0};
            size_t length = source_reply(table, &frame, &reply);
            ok = ok && check(length != 0, "the request names one file");
            if (!ok) break;
            /* An answer while the compile is paused on its request is refused: run it first. */
            ok = ok && check(ta_tinyscript_compile_reply(compilation, (ta_bytes){replies[requests], length}) == TA_TINYSCRIPT_INVALID,
                             "a reply during NOTIFY is refused");
            reply_frames[pending++] = (ta_bytes){replies[requests++], length};
            status = ta_tinyscript_compile_run(compilation, &result, &outcome);
        }
        if (!ok || !check(status == TA_TINYSCRIPT_WAITING && pending != 0, "a round ends waiting for its answers")) { ok = 0; break; }
        ++rounds;
        while (pending != 0) {
            ta_bytes reply = reply_frames[--pending];
            ok = ok && check(ta_tinyscript_compile_reply(compilation, reply) == TA_TINYSCRIPT_OK, "an answer is taken in any order") &&
                 check(ta_tinyscript_compile_reply(compilation, reply) == TA_TINYSCRIPT_INVALID, "an answered request takes no second answer");
        }
        if (!ok) break;
    }
    ok = ok && check(status == TA_TINYSCRIPT_DONE, "the compile ends once every file is answered") &&
         check(rounds >= 2 && requests >= 6, "dependent lookups take more than one round") &&
         check(ta_equal((ta_bytes){asked, result.image.length}, (ta_bytes){closed, closed_result.image.length}),
               "the image is the closed world's, byte for byte");
    if (!ok) fprintf(stderr, "embedding: resumable compile: status %d after %u rounds and %u requests: %s\n", status, rounds, requests,
                     result.diagnostic.message ? result.diagnostic.message : "");
    ta_tinyscript_compile_close(compilation);
    ta_tinyscript_compile_start small = {&request, {discovery, 1024, 0}};
    ok = ok && check(ta_tinyscript_compile_begin(NULL, &small, &compilation) == TA_TINYSCRIPT_LIMIT && compilation == NULL,
                     "a discovery workspace too small to begin is a limit");
    if (!ok) return 0;
    /* A host error other than NotFoundError ends the compile with its message; an unknown id is refused. */
    static const uint8_t failed[] = {0x83,3,1,0xa2,0x64,'n','a','m','e',0x65,'E','r','r','o','r',
        0x67,'m','e','s','s','a','g','e',0x6c,'d','i','s','k',' ','o','f','f','l','i','n','e'};
    static const uint8_t unknown[] = {0x83,2,99,0x40};
    start.workspace.length = 0;
    result = (ta_tinyscript_compile_result){.image = {asked, sizeof asked, 0}};
    ok = check(ta_tinyscript_compile_begin(NULL, &start, &compilation) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_compile_run(compilation, &result, &outcome) == TA_TINYSCRIPT_NOTIFY && outcome.request == 1,
               "a compile's first request has id 1");
    while (ok && (status = ta_tinyscript_compile_run(compilation, &result, &outcome)) == TA_TINYSCRIPT_NOTIFY) {}
    ok = ok && check(status == TA_TINYSCRIPT_WAITING &&
               ta_tinyscript_compile_reply(compilation, (ta_bytes){unknown, sizeof unknown}) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_compile_reply(compilation, (ta_bytes){failed, sizeof failed}) == TA_TINYSCRIPT_OK, "a host error is an answer");
    while (ok && (status = ta_tinyscript_compile_run(compilation, &result, &outcome)) == TA_TINYSCRIPT_NOTIFY) {}
    ok = ok && check(status == TA_TINYSCRIPT_INVALID && result.diagnostic.message != NULL &&
                     strcmp(result.diagnostic.message, "disk offline") == 0, "a host error ends the compile with its message");
    ta_tinyscript_compile_close(compilation);
    return ok;
}

static int host_request(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/host-request.ts");
    ta_tinyscript_invocation *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, gc_scratch = {memory.other_frames, RUN_BYTES, 0};
    uint8_t bytes[256], work[2048];
    ta_buffer packet = {bytes, sizeof bytes, 0}, scratch = {work, sizeof work, 0};
    ta_tinyscript_outcome out;
    /* Slot 0: version 1's version (1) or thrown (2); version 2's request (0), reply (2), thrown (3). */
    const uint8_t request_kind = host_protocol == 2 ? 0 : 1, reply_kind = host_protocol == 2 ? 2 : 1,
        thrown_kind = host_protocol == 2 ? 3 : 2;
    const uint8_t expected[] = {0x84,request_kind,1,0x6a,'q','u','e','u','e','.','r','e','a','d',0x82,
        0xa2,0x65,'q','u','e','u','e',0x64,'j','o','b','s',0x65,'a','f','t','e','r',0xc2,0x41,12,0xf5};
    const uint8_t response[] = {0x83,reply_kind,1,0xa1,0x64,'r','o','w','s',0x81,2};
    const uint8_t stale[] = {0x83,reply_kind,2,0xf6};
    if (!check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_set_host_buffers(realm, packet, packet) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_set_host_buffers(realm, workspace, scratch) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_set_host_buffers(realm, packet, scratch) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_EFFECT &&
            out.request == 1 && out.message.data == bytes &&
            ta_equal(out.message, (ta_bytes){expected, sizeof expected}), "send host method with nested arguments")) return 0;
    ta_tinyscript_collection gc;
    if (!check(ta_tinyscript_collect(realm, gc_scratch, &gc) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_set_host_buffers(realm, packet, scratch) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_reply(realm, (ta_bytes){stale,sizeof stale}) == TA_TINYSCRIPT_INVALID,
            "collect a parked call and reject a stale structured reply")) return 0;
    for (size_t i = 0; i < sizeof response; ++i)
        if (!check(ta_tinyscript_reply(realm, (ta_bytes){response,i}) == TA_TINYSCRIPT_INVALID,
                   "incomplete host reply leaves the call parked")) return 0;
    /* The collection emptied version 2's message; version 1 keeps it in the packet buffer. */
    if (!check(ta_tinyscript_run(realm, 5, &out) == TA_TINYSCRIPT_EFFECT && out.instructions == 0 && out.request == 1 &&
            (host_protocol == 2 ? out.message.length == 0 : ta_equal(out.message, (ta_bytes){expected,sizeof expected})) &&
            ta_tinyscript_reply(realm,(ta_bytes){response,sizeof response}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE && out.number == 42,
            "resume with a decoded record and preserve a live operand beneath the call")) return 0;
    ta_tinyscript_value value;
    if (!check(run_export(realm, (export_call){.name = "invalid"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &packet, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE && value.bytes.length == 18 && bytes[0] == 'T',
               "cyclic request throws TypeError before emission")) return 0;
    /* d-thrown-reply: a thrown reply, [2, id, error] in version 1 and [3, id, error] in version 2, makes the request throw an instance of the named class. */
    const uint8_t thrown[] = {0x83,thrown_kind,2,0xa3,0x64,'n','a','m','e',0x6a,'R','a','n','g','e','E','r','r','o','r',
        0x67,'m','e','s','s','a','g','e',0x62,'n','o',0x64,'c','o','d','e',7};
    static const char refusal[] = "true RangeError no 7 1";
    uint8_t text[64];
    ta_buffer result = {text, sizeof text, 0};
    ta_tinyscript_buffer utf8 = {bytes, sizeof bytes, 0};
    if (!check(run_export(realm, (export_call){.name = "refused"}, &out) == TA_TINYSCRIPT_EFFECT && out.request == 2 &&
               ta_tinyscript_reply(realm, (ta_bytes){thrown, sizeof thrown}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &result, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE &&
               ta_tinyscript_encode_utf8(value.bytes, &utf8) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){utf8.data, utf8.length}, ta_text(refusal)),
               "a thrown reply throws an instance of the named error class from the request")) return 0;
    const uint8_t uncaught[] = {0x83,thrown_kind,3,0x63,'n','o','!'};
    return check(run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_EFFECT && out.request == 3 &&
                 ta_tinyscript_reply(realm, (ta_bytes){uncaught, sizeof uncaught}) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_THROWN &&
                 ta_tinyscript_read_result(realm, &result, &value) == TA_TINYSCRIPT_OK &&
                 value.kind == TA_TINYSCRIPT_STRING_VALUE && value.bytes.length == 6,
                 "a thrown reply no handler takes ends the call as thrown, with the value as it came");
}

static int module_evaluation(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/module-clock.ts");
    ta_tinyscript_invocation *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_collection gc;
    ta_tinyscript_outcome out;
    ta_wire_request effect;
    if (!check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_EFFECT &&
               read_request(out.message, &effect) && ta_equal(effect.method, ta_text("clock.now")) &&
               ta_tinyscript_collect(realm, scratch, &gc) == TA_TINYSCRIPT_OK &&
               reply(realm, (ta_wire_reply){effect.id, {TA_WIRE_NUMBER, 100, {0}}}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &(ta_buffer){0}, &(ta_tinyscript_value){0}) == TA_TINYSCRIPT_OK,
               "effectful module initialization parks and resumes before the requested export")) return 0;
    ta_tinyscript_value value;
    if (!check(ta_tinyscript_read_result(realm, &(ta_buffer){0}, &value) == TA_TINYSCRIPT_OK && value.number == 107 &&
               run_export(realm, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &(ta_buffer){0}, &value) == TA_TINYSCRIPT_OK && value.number == 108,
               "later calls retain the module and never repeat its effect")) return 0;
    module = prepare_fixture(memory, "tests/module-failure.js");
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_THROWN &&
                 ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_collect(realm, scratch, &gc) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_call(realm, &(ta_tinyscript_call_request){.name = ta_text("main")}) == TA_TINYSCRIPT_THROWN,
                 "unhandled initializer exceptions survive collection and keep exports inaccessible");
}

static int module_binding_roots(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/realm.ts");
    ta_tinyscript_invocation *realm, *other;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_collection before, after;
    ta_tinyscript_outcome out;
    return check(module && ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = first, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = second, .slot_count = 0}, &other) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "remember"}, &out) == TA_TINYSCRIPT_DONE &&
                 run_export(other, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == -1 &&
                 /* Resolve the realm's Number binding before measuring which handles the object graph owns. */
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 ta_tinyscript_collect(realm, second, &before) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 run_export(realm, (export_call){.name = "forget"}, &out) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_collect(realm, second, &after) == TA_TINYSCRIPT_OK &&
                 after.live_handles < before.live_handles &&
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == -1,
                 "module binding roots a private object graph across collection and releases it on assignment");
}

static int retained_realm(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/realm.ts");
    if (!module) return 0;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0}, empty = {0};
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome out;
    ta_tinyscript_value value, instant = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_collection before, after;
    const uint32_t inputs[] = {0, 1};
    for (size_t i = 0; i < workspace.capacity; ++i) workspace.data[i] = 0xa5;
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = UINT32_MAX}, &realm) == TA_TINYSCRIPT_LIMIT && !realm &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = workspace, .slot_count = 4}, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "initialize"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_UNSUPPORTED &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK,
               "retain a cyclic guest record in an isolated realm")) return 0;
    if (!check(ta_tinyscript_write_slot(realm, 1, &instant) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "disconnected", .slots = inputs, .count = 2}, &out) == TA_TINYSCRIPT_DONE &&
               run_export(realm, (export_call){.name = "monitor", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_save_result(realm, 2) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "subscribe"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_save_result(realm, 3) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_collect(realm, scratch, &before) == TA_TINYSCRIPT_OK,
               "preserve a guest closure, map and action state through compaction")) return 0;
    ta_tinyscript_invocation *other;
    ta_tinyscript_value bad = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {NULL, 2}};
    if (!check(ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module, .workspace = scratch, .slot_count = 2}, &other) == TA_TINYSCRIPT_OK &&
               run_export(other, (export_call){.name = "initialize"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_save_result(other, 0) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_write_slot(other, 1, &instant) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_write_slot(other, 1, &bad) == TA_TINYSCRIPT_INVALID &&
               run_export(other, (export_call){.name = "retry", .slots = inputs, .count = 2}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(other, &empty, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_BOOLEAN_VALUE && value.number == 0,
               "two realms share an image and keep separate state at identical slot indices")) return 0;
    /* The second realm is finished. Its workspace can be reused as scratch. */
    for (unsigned t = 36; t <= 37; ++t) {
        instant.number = t;
        if (!check(ta_tinyscript_write_slot(realm, 1, &instant) == TA_TINYSCRIPT_OK &&
                   run_export(realm, (export_call){.name = "retry", .slots = inputs, .count = 2}, &out) == TA_TINYSCRIPT_DONE &&
                   ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK &&
                   value.kind == TA_TINYSCRIPT_BOOLEAN_VALUE && value.number == (t == 37),
                   "a later guard observes the same record and the updated retry deadline")) return 0;
    }
    const uint32_t map = 3, closure = 2;
    if (!check(run_export(realm, (export_call){.name = "offset", .slots = &map, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               run_export(realm, (export_call){.name = "offset", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 21,
               "slot type checking preserves the preceding result on a rejected call")) return 0;
    if (!check(ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "inspect", .slots = &closure, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 1,
               "a saved closure retains its record after the original host slot is cleared")) return 0;
    for (uint64_t id = 1; id <= 2; ++id) {
        if (!check(run_export(realm, (export_call){.name = "clock"}, &out) == TA_TINYSCRIPT_EFFECT &&
                   run_export(realm, (export_call){.name = "initialize"}, &out) == TA_TINYSCRIPT_INVALID &&
                   ta_tinyscript_write_slot(realm, 2, NULL) == TA_TINYSCRIPT_INVALID &&
                   check_request(out, "clock.now", (ta_wire_reply){.id = id}) &&
                   reply(realm, (ta_wire_reply){id, {TA_WIRE_NUMBER, 100, {0}}}) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_DONE && out.number == 100,
                   "parked calls retain their roots and request identifiers remain unique across calls")) return 0;
    }
    if (!check(run_export(realm, (export_call){.name = "initialize"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "failAfterClock", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_EFFECT &&
               check_request(out, "clock.now", (ta_wire_reply){.id = 3}) &&
               ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
               reply(realm, (ta_wire_reply){3, {TA_WIRE_NUMBER, 74, {0}}}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 10000, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "observed", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 74,
               "a parked finalizer resumes, mutates, and rethrows the pending object")) return 0;
    uint8_t text[64];
    ta_tinyscript_buffer small = {text, 8, 0}, room = {text, sizeof text, 0};
    ta_tinyscript_exception thrown;
    if (!check(run_export(realm, (export_call){.name = "failWithType"}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_read_exception(realm, &small, &thrown) == TA_TINYSCRIPT_LIMIT && small.length == 42 &&
               ta_tinyscript_read_exception(realm, &room, &thrown) == TA_TINYSCRIPT_OK &&
               ta_equal(thrown.name, (ta_bytes){(const uint8_t *)u"TypeError", 18}) &&
               ta_equal(thrown.message, (ta_bytes){(const uint8_t *)u"disconnected", 24}) &&
               ta_equal(thrown.file, ta_text("tests/realm.ts")) && thrown.line == 29 && thrown.column == 40,
               "an uncaught error reads as its name, message, file, line and column")) return 0;
    if (!check(run_export(realm, (export_call){.name = "failWithType"}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "inspectError", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 1,
               "error brand, message and realm prototypes survive compaction")) return 0;
    if (!check(run_export(realm, (export_call){.name = "failWithRecord"}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_read_exception(realm, &room, &thrown) == TA_TINYSCRIPT_OK && room.length == 0 &&
               thrown.name.length == 0 && thrown.message.length == 0 && thrown.line == 22 && thrown.column == 36 &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_UNSUPPORTED &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "attempts", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 17 &&
               ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK,
               "an uncaught value survives collection and can enter a later call by identity")) return 0;
    /* Compare both collections after the lazily materialized Error constructors have been used. */
    return check(ta_tinyscript_collect(realm, scratch, &before) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_write_slot(realm, 2, NULL) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_write_slot(realm, 3, NULL) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_collect(realm, scratch, &after) == TA_TINYSCRIPT_OK &&
                 after.live_handles < before.live_handles,
                 "clearing the final host roots reclaims the closure, payload and cycle");
}

static int weak_reference_jobs(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/weak-refs.ts");
    if (!module) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("parked"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *inv;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection stats;
    ta_buffer scratch = {memory.other_frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_invoke(module, &request, &inv) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_end_job(inv) == TA_TINYSCRIPT_INVALID, "a runnable invocation is inside a job")) return 0;
    const double expected[] = {101, 41, 41};
    for (unsigned i = 0; i < 3; ++i) {
        if (!check(ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_SUSPENDED && out.number == expected[i],
                   "constructor and deref keep the target during their job")) return 0;
        if (!check(ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK, "collect within JS job")) return 0;
        if (i && !check(ta_tinyscript_end_job(inv) == TA_TINYSCRIPT_OK, "end JavaScript job")) return 0;
        if (i == 2 && !check(ta_tinyscript_collect(inv, scratch, &stats) == TA_TINYSCRIPT_OK,
                             "clear unreachable targets between jobs")) return 0;
        ta_tinyscript_resume_request next = {TA_TINYSCRIPT_NEXT, out.request, 0};
        if (!check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK, "resume weak reference fixture")) return 0;
    }
    return check(ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_DONE && out.number == -1,
                 "deref returns undefined after target collection");
}

static int generator_cleanup(regions memory)
{
    const ta_tinyscript_module *module = prepare_fixture(memory, "tests/generator-cleanup.js");
    if (!module) return 0;
    static const generator_step nested[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 11}, {TA_TINYSCRIPT_RETURN, 40, TA_TINYSCRIPT_SUSPENDED, 22},
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 33}, {0, 0, TA_TINYSCRIPT_DONE, 40},
    };
    static const generator_step replaced[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 11}, {TA_TINYSCRIPT_RETURN, 40, TA_TINYSCRIPT_SUSPENDED, 22},
        {TA_TINYSCRIPT_THROW, 51, TA_TINYSCRIPT_SUSPENDED, 33}, {0, 0, TA_TINYSCRIPT_THROWN, 51},
    };
    static const generator_step override[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 4}, {0, 80, TA_TINYSCRIPT_THROWN, 81},
    };
    static const generator_step clock[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_THROW, 41, TA_TINYSCRIPT_EFFECT, 0},
        {0, 1234, TA_TINYSCRIPT_SUSPENDED, 1234}, {0, 0, TA_TINYSCRIPT_THROWN, 41},
    };
    static const generator_step loops[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 11},
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 12}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 22},
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 23}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 33},
        {0, 0, TA_TINYSCRIPT_DONE, 33},
    };
    static const generator_step replaced_return[] = {{0, 0, TA_TINYSCRIPT_DONE, 2}};
    static const generator_step operand[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 2, TA_TINYSCRIPT_SUSPENDED, 8},
        {TA_TINYSCRIPT_RETURN, 90, TA_TINYSCRIPT_SUSPENDED, 99}, {0, 0, TA_TINYSCRIPT_DONE, 90},
    };
    static const generator_step discarded_operand[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_THROW, 90, TA_TINYSCRIPT_SUSPENDED, 99},
        {0, 0, TA_TINYSCRIPT_THROWN, 90},
    };
    static const generator_step recover[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_THROW, 50, TA_TINYSCRIPT_SUSPENDED, 50},
        {0, 6, TA_TINYSCRIPT_SUSPENDED, 9}, {0, 0, TA_TINYSCRIPT_DONE, 66},
    };
    static const generator_step escape_catch[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 3},
        {TA_TINYSCRIPT_RETURN, 79, TA_TINYSCRIPT_SUSPENDED, 9}, {0, 0, TA_TINYSCRIPT_DONE, 79},
    };
    static const generator_step ignore[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_THROW, 37, TA_TINYSCRIPT_SUSPENDED, 2},
        {0, 0, TA_TINYSCRIPT_DONE, 3},
    };
    static const generator_step empty[] = {{0, 0, TA_TINYSCRIPT_SUSPENDED, 8}, {0, 0, TA_TINYSCRIPT_DONE, 0}};
    static const generator_step ternary[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 3},
        {0, -2, TA_TINYSCRIPT_SUSPENDED, 4}, {0, 0, TA_TINYSCRIPT_DONE, 9},
    };
    static const generator_step cancel_choice[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 1, TA_TINYSCRIPT_SUSPENDED, 2},
        {TA_TINYSCRIPT_RETURN, 79, TA_TINYSCRIPT_SUSPENDED, 4}, {0, 0, TA_TINYSCRIPT_DONE, 79},
    };
    static const generator_step delegated[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {0, 4, TA_TINYSCRIPT_SUSPENDED, 8},
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 99}, {0, 0, TA_TINYSCRIPT_DONE, 105},
    };
    static const generator_step delegated_return[] = {
        /* The inner finally's yield takes the host's next as a normal resume: the yield* ends with
         * the inner's return value, 40, and the body goes on (15.5.5, 7.c.viii's received is normal). */
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_RETURN, 40, TA_TINYSCRIPT_SUSPENDED, 99},
        {0, 0, TA_TINYSCRIPT_DONE, 140},
    };
    static const generator_step delegated_throw[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 1}, {TA_TINYSCRIPT_THROW, 7, TA_TINYSCRIPT_SUSPENDED, 99},
        {0, 0, TA_TINYSCRIPT_THROWN, 7},
    };
    static const generator_step delegated_array[] = {
        {0, 0, TA_TINYSCRIPT_SUSPENDED, 3}, {0, 0, TA_TINYSCRIPT_SUSPENDED, 4}, {0, 0, TA_TINYSCRIPT_DONE, 7},
    };
    static const generator_case cases[] = {
        {"delegate", delegated, 4}, {"delegate", delegated_return, 3}, {"delegate", delegated_throw, 3},
        {"delegateArray", delegated_array, 3},
        {"choose", ternary, 4}, {"choose", cancel_choice, 4},
        {"nested", nested, 4}, {"nested", replaced, 4}, {"override", override, 2},
        {"clock", clock, 4}, {"loops", loops, 7}, {"replaceReturn", replaced_return, 1},
        {"operand", operand, 4}, {"operand", discarded_operand, 3}, {"empty", empty, 2},
        {"recover", recover, 4}, {"recover", escape_catch, 4}, {"ignore", ignore, 3},
    };
    for (size_t index = 0; index < sizeof cases / sizeof cases[0]; ++index)
        if (!run_generator_case(module, memory, cases[index])) return 0;
    return 1;
}

static int dynamic_roundtrip(const ta_tinyscript_module *module, regions memory)
{
    const uint8_t lone_surrogate[] = {0, 0xd8};
    const uint8_t magnitude[] = {1, 0, 0, 0, 0, 0, 0, 0, 1};
    ta_tinyscript_value cases[] = {
        {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = -0.0},
        {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = (ta_binary64){.bits = ta_tag_prefix(TA_STRING) | 2}.number},
        {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {lone_surrogate, sizeof lone_surrogate}},
        {.kind = TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE, .bytes = {magnitude, sizeof magnitude}},
        {.kind = TA_TINYSCRIPT_BOOLEAN_VALUE, .number = 1},
        {.kind = TA_TINYSCRIPT_UNDEFINED_VALUE}, {.kind = TA_TINYSCRIPT_NULL_VALUE}
    };
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, 
        .name = ta_text("delayed"), .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        ta_tinyscript_invocation *state;
        ta_tinyscript_outcome event;
        request.values = &cases[i];
        if (!check(ta_tinyscript_invoke_values(module, &request, &state) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_run(state, 64, &event) == TA_TINYSCRIPT_EFFECT &&
                   reply(state, (ta_wire_reply){1, {TA_WIRE_NUMBER, 0, {0}}}) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_run(state, 64, &event) == TA_TINYSCRIPT_DONE, "carry tagged input through effect")) return 0;
        uint8_t scratch[16];
        ta_buffer storage = {scratch, sizeof scratch, 0};
        ta_tinyscript_value result;
        if (!check(ta_tinyscript_read_result(state, &storage, &result) == TA_TINYSCRIPT_OK &&
                   result.kind == cases[i].kind && ta_equal(result.bytes, cases[i].bytes),
                   "typed result retains JS kind and payload")) return 0;
        if (cases[i].number != cases[i].number) {
            if (!check(result.number != result.number, "NaN with tag-shaped payload remains a Number")) return 0;
        } else if (!check((ta_binary64){.number = result.number}.bits == (ta_binary64){.number = cases[i].number}.bits,
                          "preserve signed zero and scalar payload")) return 0;
    }
    return 1;
}

static size_t image_pattern(ta_buffer image, ta_bytes pattern)
{
    for (size_t i = 0; i + pattern.length <= image.length; ++i)
        if (ta_equal((ta_bytes){image.data + i, pattern.length}, pattern)) return i;
    return image.length;
}

static int literal_images(regions memory)
{
    ta_tinyscript_source input = {ta_text("record.js"), ta_text(
        "export function main(){const row={a:1,b:2,c:3}; return Number(row.a);}")};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_WASM};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile record descriptor")) return 0;
    ta_tinyscript_prepare_request prepare = {{code.image.data, code.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    /* Edit specific WASM encodings in a known-good compiler-produced image. */
    ta_bytes section = ta_text("tinyscript.layouts");
    size_t fields = image_pattern(code.image, section) + section.length;
    static const uint8_t signature[] = {0x60, 4, 0x7f, 0x7e, 0x7e, 0x7e, 1, 0x7f};
    size_t type = image_pattern(code.image, (ta_bytes){signature, sizeof signature});
    static const uint8_t first_value[] = {0x41, 0, 0x42}; /* descriptor; first folded i64.const */
    size_t ordinal = image_pattern(code.image, (ta_bytes){first_value, sizeof first_value});
    if (!check(fields + 6 <= code.image.length && type < code.image.length && ordinal < code.image.length &&
               code.image.data[fields] == 1 && code.image.data[fields + 1] == 1 &&
               code.image.data[fields + 2] == 3, "locate literal ABI and three named keys")) return 0;
    struct { size_t position; uint8_t byte; } invalid[] = {
        {type + 2, 0x7e}, {type + 5, 0x7c}, {type + 7, 0x7e},
        {fields, 2}, {fields + 2, 0}, {fields + 2, 33}, {fields + 2, 2},
        {fields + 4, code.image.data[fields + 3]}, {fields + 5, 127}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *at = code.image.data + invalid[i].position;
        uint8_t saved = *at;
        *at = invalid[i].byte;
        if (!check(ta_tinyscript_prepare(&prepare, &image) != TA_TINYSCRIPT_OK, "reject malformed literal image")) return 0;
        *at = saved;
    }
    code.image.data[ordinal + 1] = 1;
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "prepare dynamic layout ordinal")) return 0;
    ta_tinyscript_invoke_request call = {.host_protocol = host_protocol, .name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *state;
    ta_tinyscript_outcome outcome;
    return check(ta_tinyscript_invoke(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 1000, &outcome) == TA_TINYSCRIPT_TRAP, "reject unknown descriptor at runtime");
}

static int dual_backend_targets(regions memory)
{
    static const char code_text[] =
        "function total(n: number): number {\n"
        "  let s = 0;\n"
        "  for (let i = 1; i <= n; i++) s += i;\n"
        "  return s;\n"
        "}\n"
        "export function main(): number { return total(10); }\n"
        "export function boom(): number {\n"
        "  const x: unknown = null;\n"
        "  return (x as { a: number }).a;\n"
        "}\n";
    ta_tinyscript_source input = {ta_text("orders-target.ts"), ta_text(code_text)};
    ta_tinyscript_compile_request bad = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = 99u};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&bad, &compiled) == TA_TINYSCRIPT_INVALID, "refuse unknown compile target")) return 0;

    /* Backend B only (--target=wasm): must omit tinyscript.bc and run identically. */
    ta_tinyscript_compile_request wasm_req = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_WASM};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&wasm_req, &compiled) == TA_TINYSCRIPT_OK, "compile wasm-only target")) return 0;
    if (!check(image_pattern(compiled.image, ta_text("tinyscript.bc")) == compiled.image.length,
               "wasm-only target omits tinyscript.bc")) return 0;
    ta_tinyscript_prepare_request prepare = {{compiled.image.data, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare wasm-only target")) return 0;
    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, .name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *state = NULL;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 55,
               "wasm-only target executes main")) return 0;

    /* Backend A + B (default): emits tinyscript.bc, preserves fuel stepping and exception positions. */
    ta_tinyscript_compile_request bc_req = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_BYTECODE};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&bc_req, &compiled) == TA_TINYSCRIPT_OK, "compile bytecode target")) return 0;
    size_t bc_at = image_pattern(compiled.image, ta_text("tinyscript.bc"));
    if (!check(bc_at < compiled.image.length, "bytecode target emits tinyscript.bc")) return 0;
    prepare = (ta_tinyscript_prepare_request){{compiled.image.data, compiled.image.length}, {memory.module, MODULE_BYTES, 0}};
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare bytecode target")) return 0;
    for (uint64_t budget = 1; budget <= 32; ++budget) {
        if (ta_tinyscript_invoke(prepared.module, &invoke, &state) != TA_TINYSCRIPT_OK) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(state, budget, &outcome);
        if (!check(status == TA_TINYSCRIPT_DONE && outcome.number == 55, "bc_direct matches across fuel budgets")) return 0;
    }
    ta_tinyscript_invoke_request boom_call = {.host_protocol = host_protocol, .name = ta_text("boom"), .workspace = {memory.frames, RUN_BYTES, 0}};
    if (!check(ta_tinyscript_invoke(prepared.module, &boom_call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_THROWN, "bc_direct throws on null read")) return 0;
    uint8_t error_bytes[256];
    ta_buffer error_storage = {error_bytes, sizeof error_bytes, 0};
    ta_tinyscript_exception exception = {0};
    if (!check(ta_tinyscript_read_exception(state, &error_storage, &exception) == TA_TINYSCRIPT_OK &&
               ta_equal(exception.file, ta_text("orders-target.ts")) && exception.line == 9,
               "bc_direct reports accurate exception source position")) return 0;

    /* Corrupt tinyscript.bc version byte: prepare must refuse cleanly. */
    size_t version_pos = bc_at + ta_text("tinyscript.bc").length;
    uint8_t saved = compiled.image.data[version_pos];
    compiled.image.data[version_pos] = 99;
    int rejected = check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_INVALID,
                         "reject malformed tinyscript.bc section");
    compiled.image.data[version_pos] = saved;
    return rejected;
}

static int typed_exports(regions memory)
{
    ta_tinyscript_source input = {ta_text("values.ts"), ta_text(
        "export function append(s: string): string { Date.now(); return s + '!'; } "
        "export function twice(n: bigint): bigint { return n + n; } "
        "export function passthrough(n: null): null { return n; } "
        "export function delayed(x: unknown): unknown { Date.now(); return x; }")};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile managed exports")) return 0;
    ta_tinyscript_prepare_request prepare = {{code.image.data, code.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "validate typed export ABI")) return 0;
    if (!dynamic_roundtrip(image.module, memory)) return 0;
    ta_tinyscript_invoke_request call = {.host_protocol = host_protocol, .name = ta_text("append"), .argument_count = 1,
                                         .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *state;
    double raw_handle = 0;
    call.arguments = &raw_handle;
    if (!check(ta_tinyscript_invoke(image.module, &call, &state) == TA_TINYSCRIPT_UNSUPPORTED && state == NULL,
               "raw handles cannot cross scalar entry point")) return 0;
    call.arguments = NULL;
    uint8_t units[] = {0, 0xd8, 0, 0};
    ta_tinyscript_value argument = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, sizeof units}};
    call.values = &argument;
    if (!check(ta_tinyscript_invoke_values(image.module, &call, &state) == TA_TINYSCRIPT_OK, "pass UTF-16LE")) return 0;
    units[0] = 45;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(state, 1000, &outcome) == TA_TINYSCRIPT_EFFECT, "suspend with string argument")) return 0;
    ta_buffer storage = {0};
    ta_tinyscript_value value;
    if (!check(ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_INVALID, "cannot read parked result")) return 0;
    if (!check(reply(state, (ta_wire_reply){1, {TA_WIRE_NUMBER, 12, {0}}}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 1000, &outcome) == TA_TINYSCRIPT_DONE && outcome.has_result &&
               outcome.number == 0, "return string after effect")) return 0;
    if (!check(ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_LIMIT && storage.length == 6,
               "size result buffer")) return 0;
    uint8_t bytes[64];
    const uint8_t wanted[] = {0, 0xd8, 0, 0, '!', 0};
    storage = (ta_buffer){bytes, sizeof bytes, 0};
    if (!check(ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_STRING_VALUE && ta_equal(value.bytes, (ta_bytes){wanted, sizeof wanted}),
               "copied argument and lone surrogate survive effect and caller mutation")) return 0;
    call.name = ta_text("twice");
    if (!check(ta_tinyscript_invoke_values(image.module, &call, &state) == TA_TINYSCRIPT_INVALID &&
               state == NULL, "reject string for BigInt")) return 0;
    const uint8_t magnitude[] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    argument = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE, .bytes = {magnitude, sizeof magnitude}};
    const uint8_t doubled[] = {2, 0, 0, 0, 0, 0, 0, 0, 1};
    if (!check(ta_tinyscript_invoke_values(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100, &outcome) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE && ta_equal(value.bytes, (ta_bytes){doubled, sizeof doubled}),
               "negative bignum round trip beyond 64 bits")) return 0;
    call.name = ta_text("passthrough");
    argument = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NULL_VALUE};
    return check(ta_tinyscript_invoke_values(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 100, &outcome) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
                 value.kind == TA_TINYSCRIPT_NULL_VALUE, "null round trip");
}

/* (param i64) (result i64): the exported function calls an identity helper,
 * copies through a local, and branches out of a block with a spare operand. */
static int exact_wasm_words(regions memory)
{
    static const uint8_t module[] = {
        0,97,115,109,1,0,0,0, 1,6,1,96,1,126,1,126, 3,3,2,0,0,
        7,8,1,4,'m','a','i','n',0,1,
        10,28,2,4,0,32,0,11,
        21,1,1,126,32,0,16,0,33,1,2,126,66,42,32,1,191,189,12,0,11,11
    };
    ta_tinyscript_prepare_request prepare = {{module, sizeof module}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "prepare two i64 functions")) return 0;
    ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, 
        .name = ta_text("main"), .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}
    };
    ta_tinyscript_invocation *state;
    double zero = 0;
    request.arguments = &zero;
    if (!check(ta_tinyscript_invoke(image.module, &request, &state) == TA_TINYSCRIPT_UNSUPPORTED,
               "i64 requires the typed boundary")) return 0;
    request.arguments = NULL;
    uint8_t payload[] = {1,0,0,0,0,0,0xf0,0x7f};
    ta_tinyscript_value argument = {.kind = TA_TINYSCRIPT_I64_VALUE, .bytes = {payload, 7}};
    request.values = &argument;
    if (!check(ta_tinyscript_invoke_values(image.module, &request, &state) == TA_TINYSCRIPT_INVALID,
               "reject truncated i64 argument")) return 0;
    argument.bytes.length = sizeof payload;
    for (unsigned fuel = 1; fuel <= 128; fuel *= 128) {
        if (!check(ta_tinyscript_invoke_values(image.module, &request, &state) == TA_TINYSCRIPT_OK,
                   "invoke i64 helper")) return 0;
        ta_tinyscript_outcome outcome;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        for (unsigned step = 0; step < 32 && status == TA_TINYSCRIPT_YIELD; ++step)
            status = ta_tinyscript_run(state, fuel, &outcome);
        if (!check(status == TA_TINYSCRIPT_DONE && outcome.has_result, "finish i64 call across fuel slices")) return 0;
        ta_tinyscript_value value;
        ta_buffer result = {0};
        if (!check(ta_tinyscript_read_result(state, &result, &value) == TA_TINYSCRIPT_LIMIT && result.length == 8,
                   "size raw i64 result")) return 0;
        uint8_t bytes[8];
        result = (ta_buffer){bytes, sizeof bytes, 0};
        if (!check(ta_tinyscript_read_result(state, &result, &value) == TA_TINYSCRIPT_OK &&
                   value.kind == TA_TINYSCRIPT_I64_VALUE && ta_equal(value.bytes, argument.bytes),
                   "preserve all bits across calls, locals, reinterpretation and branch")) return 0;
    }
    return 1;
}

/* Globals belong to the instance. 'step' increments a mutable i32 by
 * an immutable i32. Reusing the image and workspace reinitializes it. */
static int wasm_globals(regions memory)
{
    uint8_t bytes[] = {
        0,97,115,109,1,0,0,0,
        0,17,14,'t','i','n','y','s','c','r','i','p','t','.','a','b','i',1,0,
        1,5,1,96,0,1,124,3,2,1,0,
        6,11,2,127,0,65,3,11,127,1,65,40,11,
        7,8,1,4,'s','t','e','p',0,0,
        10,14,1,12,0,35,0,35,1,106,36,1,35,1,183,11
    };
    ta_tinyscript_prepare_request prepare = {{bytes, sizeof bytes}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *a, *b;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
               run_export(a, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 43 &&
               run_export(b, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 43 &&
               run_export(a, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 46 &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
               run_export(a, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
               "WASM globals are private per realm and reinitialize on reuse")) return 0;
    bytes[sizeof bytes - 5] = 0; /* global.set immutable */
    if (!check(ta_tinyscript_prepare(&prepare, &module) != TA_TINYSCRIPT_OK, "immutable global write rejected")) return 0;
    bytes[sizeof bytes - 5] = 2;
    return check(ta_tinyscript_prepare(&prepare, &module) != TA_TINYSCRIPT_OK, "unknown global index rejected");
}

/* A module namespace object (d-namespace-object) kept in a module binding reads its exports live
 * across a collection and a park that packs its session's heap; prepare refuses a namespace
 * descriptor of another version, or one whose counts do not match its section. */
static int module_namespace(regions memory)
{
    const ta_tinyscript_source inputs[] = {
        {ta_text("index.js"), ta_text(
            "import * as orders from \"./orders.js\";\n"
            "let book = null;\n"
            "export function keep() { book = orders; return 0; }\n"
            "export function churn() { let rows = []; for (let i = 0; i < 300; i++) rows.push({i}); return rows.length; }\n"
            "export function total() { book.place(); return book.placed * 10 + Object.keys(book).length; }\n")},
        {ta_text("orders.js"), ta_text("export let placed = 0;\nexport function place() { placed++; }\n")},
    };
    ta_tinyscript_compile_request request = {
        .sources = inputs, .source_count = 2, .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile a module that imports a namespace")) return 0;
    ta_bytes section = ta_text("tinyscript.namespace");
    size_t body = image_pattern(code.image, section) + section.length;
    if (!check(body + 3 < code.image.length && code.image.data[body] == 1 && code.image.data[body + 1] == 1 &&
               code.image.data[body + 2] == 2, "locate the namespace section: version 1, one descriptor of two exports")) return 0;
    ta_tinyscript_prepare_request prepare = {{code.image.data, code.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    struct { size_t position; uint8_t byte; bool named; } invalid[] = {{body, 2, false}, {body + 1, 2, true}, {body + 2, 3, true}};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *at = code.image.data + invalid[i].position;
        uint8_t saved = *at;
        *at = invalid[i].byte;
        ta_tinyscript_status status = ta_tinyscript_prepare(&prepare, &image);
        *at = saved;
        if (!check(status == TA_TINYSCRIPT_INVALID && (!invalid[i].named || (image.diagnostic.message &&
                   strcmp(image.diagnostic.message, "invalid module namespace descriptor in the image") == 0)),
                   "prepare refuses a corrupted namespace section")) return 0;
    }
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "prepare the namespace image")) return 0;
    heap_count count = {0};
    ta_tinyscript_executor *executor;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_invocation *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor, .module = image.module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_outcome out;
    ta_tinyscript_collection gc;
    int ok = run_whole(realms[0], "keep", &out) == TA_TINYSCRIPT_DONE &&
        run_whole(realms[0], "total", &out) == TA_TINYSCRIPT_DONE && out.number == 12 &&
        run_whole(realms[0], "churn", &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(realms[0], (ta_buffer){memory.frames, RUN_BYTES, 0}, &gc) == TA_TINYSCRIPT_OK &&
        run_whole(realms[0], "total", &out) == TA_TINYSCRIPT_DONE && out.number == 22 &&
        run_whole(realms[0], "churn", &out) == TA_TINYSCRIPT_DONE;
    /* Session 1 runs while session 0 is parked with a gap: session 0's heap is packed. */
    size_t unpacked = count.bytes;
    ok = ok && run_whole(realms[1], "keep", &out) == TA_TINYSCRIPT_DONE &&
        run_whole(realms[1], "total", &out) == TA_TINYSCRIPT_DONE && out.number == 12 && count.bytes * 4 < unpacked &&
        run_whole(realms[0], "total", &out) == TA_TINYSCRIPT_DONE && out.number == 32;
    for (int i = 0; i < 2; ++i) ta_tinyscript_close_realm(realms[i]);
    return check(ok && count.blocks == 0, "a namespace in a module binding survives a collection and a park");
}

/* An image section of Tinyscript's that this runtime does not know is refused with its name, since
 * the image may need what it says; a custom section of another tool's is skipped. */
static int image_sections(regions memory)
{
    uint8_t bytes[] = {
        0,97,115,109,1,0,0,0,
        0,17,14,'t','i','n','y','s','c','r','i','p','t','.','a','b','i',1,0,
        0,19,17,'t','i','n','y','s','c','r','i','p','t','.','f','u','t','u','r','e',1,
        1,5,1,96,0,1,124,3,2,1,0,
        7,8,1,4,'m','a','i','n',0,0,
        10,13,1,11,0,68,0,0,0,0,0,0,69,64,11
    };
    ta_tinyscript_prepare_request prepare = {{bytes, sizeof bytes}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_INVALID && module.diagnostic.message &&
               strcmp(module.diagnostic.message, "unknown image section tinyscript.future") == 0,
               "an unknown tinyscript section is refused with its name")) return 0;
    memcpy(bytes + 30, "othertools", 10); /* Another tool's section: othertools.future. */
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome result;
    return check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "main"}, &result) == TA_TINYSCRIPT_DONE && result.number == 42,
                 "a custom section of another tool is skipped");
}

/* The runtime sizes its function table from the image: 600 defined functions, each returning its
 * index, and a main that calls and sums them all, load and run. */
static void wasm_unsigned(ta_buffer *out, uint32_t value)
{
    do {
        uint8_t byte = (uint8_t)(value & 0x7f);
        value >>= 7;
        out->data[out->length++] = (uint8_t)(byte | (value ? 0x80 : 0));
    } while (value);
}

static void wasm_section(ta_buffer *out, uint8_t kind, const ta_buffer *body)
{
    out->data[out->length++] = kind;
    wasm_unsigned(out, (uint32_t)body->length);
    memcpy(out->data + out->length, body->data, body->length);
    out->length += body->length;
}

static int many_functions(regions memory)
{
    enum { DEFINED = 600 };
    static uint8_t image[32768], scratch[16384];
    static const uint8_t header[] = {0,97,115,109,1,0,0,0, 0,17,14,'t','i','n','y','s','c','r','i','p','t','.','a','b','i',1,0,
                                     1,5,1,96,0,1,124};
    ta_buffer out = {image, sizeof image, 0}, body = {scratch, sizeof scratch, 0};
    memcpy(image, header, sizeof header);
    out.length = sizeof header;
    wasm_unsigned(&body, DEFINED + 1);
    for (uint32_t i = 0; i <= DEFINED; ++i) wasm_unsigned(&body, 0);
    wasm_section(&out, 3, &body);
    static const uint8_t exports[] = {1,4,'m','a','i','n',0};
    body.length = 0;
    memcpy(scratch, exports, sizeof exports);
    body.length = sizeof exports;
    wasm_unsigned(&body, DEFINED);
    wasm_section(&out, 7, &body);
    body.length = 0;
    wasm_unsigned(&body, DEFINED + 1);
    for (uint32_t i = 0; i < DEFINED; ++i) {
        double value = i;
        body.data[body.length++] = 11; /* Body size: no locals, f64.const, end. */
        body.data[body.length++] = 0;
        body.data[body.length++] = 0x44;
        memcpy(body.data + body.length, &value, sizeof value);
        body.length += sizeof value;
        body.data[body.length++] = 0x0b;
    }
    uint8_t main_code[4096];
    ta_buffer code = {main_code, sizeof main_code, 0};
    code.data[code.length++] = 0;
    for (uint32_t i = 0; i < DEFINED; ++i) {
        code.data[code.length++] = 0x10;
        wasm_unsigned(&code, i);
        if (i) code.data[code.length++] = 0xa0; /* f64.add */
    }
    code.data[code.length++] = 0x0b;
    wasm_unsigned(&body, (uint32_t)code.length);
    memcpy(body.data + body.length, main_code, code.length);
    body.length += code.length;
    wasm_section(&out, 10, &body);
    ta_tinyscript_prepare_request prepare = {{image, out.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_tinyscript_outcome result;
    return check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "main"}, &result) == TA_TINYSCRIPT_DONE && result.number == DEFINED * (DEFINED - 1) / 2,
                 "an image of more than 256 functions loads and runs");
}

static int wasm_start(regions memory)
{
    uint8_t bytes[] = {
        0,97,115,109,1,0,0,0,
        0,17,14,'t','i','n','y','s','c','r','i','p','t','.','a','b','i',1,0,
        1,8,2,96,0,0,96,0,1,124,3,3,2,0,1,
        6,6,1,127,1,65,0,11,
        7,8,1,4,'s','t','e','p',0,1,8,1,0,
        10,21,2,6,0,65,40,36,0,11,12,0,35,0,65,1,106,36,0,35,0,183,11
    };
    ta_tinyscript_prepare_request prepare = {{bytes, sizeof bytes}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_call_request call = {.name = ta_text("step")};
    ta_tinyscript_outcome out;
    if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_call(realm, &call) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 1, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 1 &&
               ta_tinyscript_run(realm, 128, &out) == TA_TINYSCRIPT_DONE && out.number == 41 &&
               run_export(realm, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42,
               "WASM start shares fuel and runs once before the first export")) return 0;
    ta_tinyscript_invoke_request entry = {.host_protocol = host_protocol, .workspace = workspace};
    if (!check(ta_tinyscript_start_program(module.module, &entry, &realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 1, &out) == TA_TINYSCRIPT_YIELD &&
               ta_tinyscript_run(realm, 64, &out) == TA_TINYSCRIPT_DONE && !out.has_result &&
               run_export(realm, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_DONE && out.number == 41,
               "explicit evaluation runs just the initializer and retains its state")) return 0;
    /* Preserve the body size while making the initializer trap. */
    size_t body = sizeof bytes - 18;
    bytes[body] = 0;
    bytes[body+1] = 65;
    bytes[body+2] = 0;
    bytes[body+3] = 26;
    int trapped = check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "step"}, &out) == TA_TINYSCRIPT_TRAP &&
                 ta_tinyscript_call(realm, &call) == TA_TINYSCRIPT_TRAP,
                 "failed initialization cannot expose a partially initialized realm");
    /* The trapped realm keeps its frames, which name the module's functions: closed before the next
     * test prepares another module into the same memory. */
    ta_tinyscript_close_realm(realm);
    return trapped;
}

/* Two independent memories share one artifact. The second data segment
 * overwrites the first at offset 5. A rooted guest string shares the
 * invocation workspace with memory that grows across a page boundary. */
static int wasm_memory(regions memory)
{
    static const uint8_t bytes[] = {
        0,97,115,109,1,0,0,0,
        0,17,14,'t','i','n','y','s','c','r','i','p','t','.','a','b','i',1,0,
        1,5,1,96,0,1,124, 3,4,3,0,0,0, 5,4,1,1,1,2,
        7,22,3,4,'t','i','c','k',0,0,4,'g','r','o','w',0,1,4,'s','p','a','n',0,2,
        10,51,3,
        21,0,65,5,65,5,45,0,0,65,1,106,58,0,0,65,5,45,0,0,184,11,
        7,0,65,1,64,0,183,11,
        19,0,65,255,255,3,65,42,54,0,0,65,255,255,3,40,0,0,184,11,
        11,15,2,0,65,4,11,2,1,2,2,0,65,5,11,1,40,
    };
    ta_tinyscript_prepare_request prepare = {{bytes, sizeof bytes}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_invocation *a, *b;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_outcome out;
    static const uint8_t label[] = {'o',0,'k',0};
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {label, sizeof label}};
    ta_tinyscript_collection gc;
    return check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = first, .slot_count = 1}, &a) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.host_protocol = host_protocol, .executor = executor(), .module = module.module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
                 run_export(a, (export_call){.name = "tick"}, &out) == TA_TINYSCRIPT_DONE && out.number == 41 &&
                 run_export(a, (export_call){.name = "tick"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 run_export(b, (export_call){.name = "tick"}, &out) == TA_TINYSCRIPT_DONE && out.number == 41,
                 "separate mutable WASM memories and overlapping data segments") &&
           check(ta_tinyscript_write_slot(a, 0, &value) == TA_TINYSCRIPT_OK &&
                 run_export(a, (export_call){.name = "grow"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
                 run_export(a, (export_call){.name = "span"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 run_export(a, (export_call){.name = "grow"}, &out) == TA_TINYSCRIPT_DONE && out.number == -1 &&
                 run_export(b, (export_call){.name = "span"}, &out) == TA_TINYSCRIPT_TRAP &&
                 ta_tinyscript_collect(a, second, &gc) == TA_TINYSCRIPT_OK && gc.live_handles == 1 &&
                 run_export(a, (export_call){.name = "tick"}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
                 "grow preserves live handles and bytes, and never grows another realm");
}

/* Each body takes one f64 and returns one f64. Construct the standard
 * WASM directly so these checks cover validation and execution as well
 * as the JavaScript compiler's choice of operators. */
static int wasm_numbers(regions memory)
{
    static const struct {
        double input, expected;
        uint8_t count, ops[5];
        bool trap;
    } cases[] = {
        {16777217.0, 16777216.0, 2, {0xb6,0xbb}, false},
        {-0.0, -0.0, 3, {0xb6,0x91,0xbb}, false},
        {0.5, 0, 3, {0xb6,0x90,0xbb}, false}, {1.5, 2, 3, {0xb6,0x90,0xbb}, false},
        {0x1p63, 0, 3, {0xb6,0xae,0xb9}, true},
        {-1.0, -1.0, 4, {0xaa,0xbe,0xbc,0xb7}, false},
        {0.5, 0, 1, {0x9e}, false}, {-0.5, -0.0, 1, {0x9e}, false},
        {2.5, 2, 1, {0x9e}, false}, {-3.5, -4, 1, {0x9e}, false},
        {0x1p-1074, 0x1p-537, 1, {0x9f}, false}, {-0.0, -0.0, 1, {0x9f}, false},
        {-3, 3, 4, {0x41,0x01,0xb7,0xa6}, false},
        {-2147483648.9, -2147483648.0, 2, {0xaa,0xb7}, false},
        {-0.99, 0, 2, {0xab,0xb8}, false}, {4294967295.9, 4294967295.0, 2, {0xab,0xb8}, false},
        {0x1p31, 0, 2, {0xaa,0xb7}, true}, {-1.0, 0, 2, {0xab,0xb8}, true},
        {-0x1p63, -0x1p63, 2, {0xb0,0xb9}, false}, {0x1p63, 0, 2, {0xb0,0xb9}, true},
        {0x1.fffffffffffffp63, 0x1.fffffffffffffp63, 2, {0xb1,0xba}, false}, {0x1p64, 0, 2, {0xb1,0xba}, true},
        {255, -1, 3, {0xaa,0xc0,0xb7}, false}, {32768, -32768, 3, {0xaa,0xc1,0xb7}, false},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        uint8_t image[] = {0,97,115,109,1,0,0,0,1,6,1,96,1,124,1,124,3,2,1,0,
                          7,8,1,4,'m','a','i','n',0,0,10,0,1,0,0,0x20,0,0,0,0,0,0,0};
        size_t body = 37;
        unsigned n = cases[i].count;
        image[31] = (uint8_t)(6 + n);
        image[33] = (uint8_t)(4 + n);
        ta_copy(image + body, cases[i].ops, n);
        image[body + n] = 0x0b;
        ta_tinyscript_prepare_request prepare = {{image, body + n + 1}, {memory.module, MODULE_BYTES, 0}};
        ta_tinyscript_prepare_result module;
        ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("main"), .arguments = &cases[i].input,
            .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_invocation *state;
        if (!check(ta_tinyscript_prepare(&prepare, &module) == TA_TINYSCRIPT_OK &&
                   ta_tinyscript_invoke(module.module, &request, &state) == TA_TINYSCRIPT_OK, "invoke WASM numeric case")) return 0;
        ta_tinyscript_outcome result;
        ta_tinyscript_status status = ta_tinyscript_run(state, 20, &result);
        if (!check(cases[i].trap ? status == TA_TINYSCRIPT_TRAP :
                   status == TA_TINYSCRIPT_DONE && (ta_binary64){.number=result.number}.bits == (ta_binary64){.number=cases[i].expected}.bits,
                   "WASM rounding, truncation or sign extension")) return 0;
    }
    return 1;
}

/* Table 1 contains an ordinary function, an imported clock, a mismatched
 * signature, and null slots. Type indices 0 and 1 are structurally equal. */
static int indirect_calls(regions memory)
{
    static const uint8_t bytes[] = {
        0,97,115,109,1,0,0,0,
        1,14,3,96,0,1,124,96,0,1,124,96,1,127,1,124,
        2,24,1,10,116,105,110,121,115,99,114,105,112,116,9,99,108,111,99,107,95,110,111,119,0,0,
        3,3,2,1,2,
        4,8,2,112,0,0,112,1,5,7,
        7,8,1,4,109,97,105,110,0,2,
        9,21,2,2,1,65,1,11,0,3,1,0,2,6,1,65,4,11,112,1,208,112,11,
        10,21,2,11,0,68,0,0,0,0,0,128,49,64,11,7,0,32,0,17,0,1,11,
    };
    ta_tinyscript_prepare_request prepare = {{bytes, sizeof bytes}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "prepare two function tables")) return 0;
    for (int i = -1; i < 6; ++i) {
        double slot = i;
        ta_tinyscript_invoke_request request = {.host_protocol = host_protocol, .name = ta_text("main"), .arguments = &slot,
            .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_invocation *state;
        if (!check(ta_tinyscript_invoke(image.module, &request, &state) == TA_TINYSCRIPT_OK, "invoke table entry")) return 0;
        ta_tinyscript_outcome outcome;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        bool replied = false;
        for (unsigned step = 0; step < 32 && status == TA_TINYSCRIPT_YIELD; ++step) {
            status = ta_tinyscript_run(state, 1, &outcome);
            if (status == TA_TINYSCRIPT_EFFECT) {
                if (!check(i == 2 && !replied && check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
                           reply(state, (ta_wire_reply){1, {TA_WIRE_NUMBER, 4321, {0}}}) == TA_TINYSCRIPT_OK,
                           "indirect clock call suspends exactly once")) return 0;
                replied = true;
                status = TA_TINYSCRIPT_YIELD;
            }
        }
        if (i == 1 || i == 2) {
            if (!check(status == TA_TINYSCRIPT_DONE && outcome.has_result &&
                       outcome.number == (i == 1 ? 17.5 : 4321), "indirect call returns to caller")) return 0;
        } else if (!check(status == TA_TINYSCRIPT_TRAP, "invalid, null and mismatched slots trap")) return 0;
    }
    return 1;
}

static int uri_workspace(void)
{
    static const uint8_t space[] = {' ', 0};
    static const uint8_t output[] = {'%', 0, '2', 0, '0', 0};
    static const uint8_t reserved[] = {'%', 0, '2', 0, 'f', 0};
    uint8_t memory[sizeof output];
    for (size_t size = 0; size <= sizeof memory; ++size) {
        ta_buffer result = {memory, size, 0};
        ta_tinyscript_status status = ta_string_uri(TA_URI_ENCODE_COMPONENT, (ta_bytes){space, sizeof space}, &result);
        if (size < sizeof output) {
            if (!check(status == TA_TINYSCRIPT_LIMIT, "URI expansion respects the destination capacity")) return 0;
        } else if (!check(status == TA_TINYSCRIPT_OK && ta_equal((ta_bytes){memory, result.length},
                         (ta_bytes){output, sizeof output}), "URI expansion fits exactly")) return 0;
    }
    ta_buffer empty = {memory, 0, 0};
    return check(ta_string_uri(TA_URI_DECODE, (ta_bytes){reserved, sizeof reserved}, &empty) == TA_TINYSCRIPT_OK &&
                 empty.length == 0, "decoding an unchanged reserved escape needs no destination space");
}

static int unicode_boundary(void)
{
    static const uint8_t input[] = {'a',0,0xf0,0x9f,0xaa,0xb2,0x5c,'n'};
    static const uint8_t expected[] = {'a',0,0,0,0x3e,0xd8,0xb2,0xde,0x5c,0,'n',0};
    static const uint8_t invalid[] = {0xed,0xa0,0x80};
    static const uint8_t isolated[] = {0,0xd8,'z',0};
    static const uint8_t replacement[] = {0xef,0xbf,0xbd,'z'};
    uint8_t buffer[32];
    ta_buffer out = {buffer, sizeof buffer, 0};
    if (!check(ta_tinyscript_decode_utf8((ta_bytes){input,sizeof input}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){expected,sizeof expected}) &&
               ta_tinyscript_encode_utf8((ta_bytes){expected,sizeof expected}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){input,sizeof input}),
               "literal Unicode round trip preserves embedded NUL and backslash")) return 0;
    out.capacity = 1;
    if (!check(ta_tinyscript_decode_utf8((ta_bytes){input,sizeof input}, &out) == TA_TINYSCRIPT_LIMIT &&
               out.length == sizeof input, "short UTF-16 destination preserves output length")) return 0;
    out.capacity = sizeof buffer;
    return check(ta_tinyscript_decode_utf8((ta_bytes){invalid,sizeof invalid}, &out) == TA_TINYSCRIPT_INVALID &&
                 ta_tinyscript_encode_utf8((ta_bytes){isolated,1}, &out) == TA_TINYSCRIPT_INVALID &&
                 ta_tinyscript_encode_utf8((ta_bytes){isolated,sizeof isolated}, &out) == TA_TINYSCRIPT_OK &&
                 ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){replacement,sizeof replacement}),
                 "reject malformed UTF-8 and replace unpaired UTF-16 on output");
}

/* Two invocations of the clock program, version 1: each request answered with [1, id, value]. */
static int clock_sequence_v1(ta_tinyscript_invocation *first, ta_tinyscript_invocation *second)
{
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 0, &outcome) == TA_TINYSCRIPT_YIELD, "zero fuel pauses")) return 0;
    static const uint8_t clock_request[] = {0x84, 0x01, 0x01, 0x69,
        'c', 'l', 'o', 'c', 'k', '.', 'n', 'o', 'w', 0x80};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){clock_request, sizeof clock_request}), "request clock as CBOR")) return 0;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               outcome.instructions == 0, "parked clock is stable")) return 0;
    static const uint8_t invalid_reply[] = {0x83, 0x01, 0x18, 0x01, 0xf6};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){invalid_reply, sizeof invalid_reply}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NULL, 0, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NUMBER, 0.25, {0}}}) == TA_TINYSCRIPT_INVALID,
               "refuse malformed, stale, and invalid clock replies")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               reply(second, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1000, {0}}}) == TA_TINYSCRIPT_OK,
               "advance second clock first")) return 0;
    static const uint8_t clock_reply[] = {0x83, 0x01, 0x01, 0x18, 123};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){clock_reply, sizeof clock_reply}) == TA_TINYSCRIPT_OK,
               "reply to first clock")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 1000, {0}}}),
               "second invocation owns its clock")) return 0;
    static const uint8_t output_reply[] = {0x83, 0x01, 0x02, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) &&
               ta_tinyscript_reply(first, (ta_bytes){output_reply, sizeof output_reply}) == TA_TINYSCRIPT_OK,
               "accept first log")) return 0;
    static const uint8_t integer_request[] = {0x84, 0x01, 0x03, 0x6d,
        'c', 'o', 'n', 's', 'o', 'l', 'e', '.', 'w', 'r', 'i', 't', 'e', 0x81, 0x43, '-', '1', 'n'};
    static const uint8_t integer_reply[] = {0x83, 0x01, 0x03, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){integer_request, sizeof integer_request}) &&
               ta_tinyscript_reply(first, (ta_bytes){integer_reply, sizeof integer_reply}) == TA_TINYSCRIPT_OK,
               "a bigint is logged as its formatted text, -1n")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "random.next", (ta_wire_reply){.id = 4}), "request random")) return 0;
    if (!check(reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 1, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 0.5, {0}}}) == TA_TINYSCRIPT_OK,
               "validate random range")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 0;
    return 1;
}

/* The same under version 2: requests [0, id, ...] answered with [2, id, value]; console.write a
 * notification with no id and no reply, which takes no request id, so random.next is request 2. */
static int clock_sequence_v2(ta_tinyscript_invocation *first, ta_tinyscript_invocation *second)
{
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 0, &outcome) == TA_TINYSCRIPT_YIELD, "zero fuel pauses")) return 0;
    static const uint8_t clock_request[] = {0x84, 0x00, 0x01, 0x69,
        'c', 'l', 'o', 'c', 'k', '.', 'n', 'o', 'w', 0x80};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT && outcome.request == 1 &&
               ta_equal(outcome.message, (ta_bytes){clock_request, sizeof clock_request}), "request clock as CBOR")) return 0;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               outcome.instructions == 0, "parked clock is stable")) return 0;
    static const uint8_t non_minimal[] = {0x83, 0x02, 0x18, 0x01, 0xf6}, null_value[] = {0x83, 0x02, 0x01, 0xf6},
        stale[] = {0x83, 0x02, 0x02, 0x18, 123}, fraction[] = {0x83, 0x02, 0x01, 0xfb, 0x3f, 0xd0, 0, 0, 0, 0, 0, 0},
        version_one[] = {0x83, 0x01, 0x01, 0x18, 123}, thrown[] = {0x83, 0x03, 0x01, 0xf6};
    static const ta_bytes refused[] = {{non_minimal, sizeof non_minimal}, {null_value, sizeof null_value},
        {stale, sizeof stale}, {fraction, sizeof fraction}, {version_one, sizeof version_one}, {thrown, sizeof thrown}};
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i)
        if (!check(ta_tinyscript_reply(first, refused[i]) == TA_TINYSCRIPT_INVALID,
                   "refuse malformed, null, stale, fractional, version 1 and thrown clock replies")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               reply(second, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1000, {0}}}) == TA_TINYSCRIPT_OK,
               "advance second clock first")) return 0;
    static const uint8_t clock_reply[] = {0x83, 0x02, 0x01, 0x18, 123};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){clock_reply, sizeof clock_reply}) == TA_TINYSCRIPT_OK,
               "reply to first clock")) return 0;
    if (!check(ta_tinyscript_run(second, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY && outcome.request == 0 &&
               check_request(outcome, "console.write", (ta_wire_reply){0, {TA_WIRE_NUMBER, 1000, {0}}}),
               "second invocation owns its clock")) return 0;
    static const uint8_t output_reply[] = {0x83, 0x02, 0x02, 0xf6};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY &&
               check_request(outcome, "console.write", (ta_wire_reply){0, {TA_WIRE_NUMBER, 123, {0}}}) &&
               ta_tinyscript_reply(first, (ta_bytes){output_reply, sizeof output_reply}) == TA_TINYSCRIPT_INVALID,
               "a log is a notification, which refuses a reply")) return 0;
    static const uint8_t integer_notification[] = {0x83, 0x04, 0x6d,
        'c', 'o', 'n', 's', 'o', 'l', 'e', '.', 'w', 'r', 'i', 't', 'e', 0x81, 0x43, '-', '1', 'n'};
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_NOTIFY &&
               ta_equal(outcome.message, (ta_bytes){integer_notification, sizeof integer_notification}),
               "a bigint is logged as its formatted text, -1n")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_EFFECT && outcome.request == 2 &&
               check_request(outcome, "random.next", (ta_wire_reply){.id = 2}), "request random")) return 0;
    if (!check(reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 1, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 0.5, {0}}}) == TA_TINYSCRIPT_OK,
               "validate random range")) return 0;
    if (!check(ta_tinyscript_run(first, 1000, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 0;
    return 1;
}

static int run_all(void)
{
    static const uint8_t filename[] = "clock.js";
    static const uint8_t source[] =
        "function start(){ let now = 0; const read = () => now; "
        "const fetch = () => { [0].forEach(() => { now = Date.now(); }); }; return {read,fetch}; } "
        "export function main() { const clock = start(); Reflect.apply(clock.fetch,clock,[]); const now = Number(clock.read()); "
        "console.log(now); console.log(-1n); return now + Number(Math.random()); }";
    static const uint8_t name[] = "main";
    void *compilation = malloc(COMPILE_BYTES);
    void *image = malloc(IMAGE_BYTES);
    void *module = malloc(MODULE_BYTES);
    /* Zeroed: the second pass reuses the first one's memory, and ta_executor_in leaves regexp_stack
     * as it finds it (reported to the coordinator). */
    void *frames = calloc(1, RUN_BYTES);
    void *other_frames = calloc(1, RUN_BYTES);
    void *compiler = malloc(COMPILE_BYTES);
    if (!compilation || !image || !module || !frames || !other_frames || !compiler) return 1;
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile")) return 1;
    ta_tinyscript_prepare_request prepare = {{image, compiled.image.length}, {module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare")) return 1;

    ta_tinyscript_invoke_request invoke = {.host_protocol = host_protocol, .name = {name, sizeof name - 1}, .workspace = {frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start first")) return 1;
    invoke.workspace.data = other_frames;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start second")) return 1;
    if (!(host_protocol == 2 ? clock_sequence_v2(first, second) : clock_sequence_v1(first, second))) return 1;
    regions memory = {compilation, image, module, frames, other_frames, compiler};
    if (!uri_workspace() || !unicode_boundary() || !unzeroed_executor(memory) || !growing_heap(memory) || !growing_invocation(memory) || !runtime_compiler(memory) || !library_image(memory) || !library_stub(memory) || !small_compile_workspace(memory) || !small_image_module(memory) || !lowering_workspace(memory) || !alternating_heap(memory) || !layouts_across_swaps(memory) || !string_room(memory) || !packed_at_park(memory) || !call_depth(memory) || !current_session_calls(memory) || !closed_while_current(memory) || !next_driven_generators(memory) || !paused_matches(memory) || !paced_jobs(memory) || !pinned_and_young(memory) || !number_text_in_packed_heap(memory) || !kept_well_known_roots(memory) || !global_environment(memory) || !image_isolation(memory) || !boxed_roots(memory) || !host_globals(memory) || !supplied_layouts(memory) || !effect_natives(memory) || !date_policies(memory) || !function_property_roots(memory) || !retained_session_records(memory, "sessions", "inspect") || !retained_session_records(memory, "connections", "inspectConnections") || !script_units(memory) || !session_variables(memory) || !compiled_session_variables(memory) || !library_ignores_session_variables(memory) || !native_extensible(memory) || !unsupported_reason(memory) || !script_lexicals(memory) || !stored_globals(memory) || !host_request(memory) || !request_files(memory) || !resumable_compile(memory) || !aggregate_effects(memory) || !collection(memory) || !weak_collection(memory) || !weak_reference_jobs(memory) || !structured_slots(memory) || !retained_realm(memory) || !module_binding_roots(memory) || !module_evaluation(memory) || !indirect_calls(memory) || !wasm_start(memory) || !many_functions(memory) || !wasm_globals(memory) || !image_sections(memory) || !module_namespace(memory) || !wasm_memory(memory) || !wasm_numbers(memory) || !exact_wasm_words(memory) || !literal_images(memory) || !dual_backend_targets(memory) || !typed_exports(memory) || !generator(memory) || !generator_arguments(memory) || !generator_cleanup(memory) || !fuel(memory) || !abandoned_runs(memory)) return 1;
    free(compiler);
    free(other_frames);
    free(frames);
    free(module);
    free(image);
    free(compilation);
    return 0;
}

int main(void)
{
    /* Version 2, then the slice that keeps version 1 tested while it ships: the same suite. */
    int status = run_all();
    if (status == 0) {
        host_protocol = 1;
        shared = NULL;
        status = run_all();
    }
    printf("embedding: %u checks passed\n", checks_passed);
    return status;
}
