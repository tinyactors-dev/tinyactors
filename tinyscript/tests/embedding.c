#include "tinyscript.h"
#include "wire.h"

#include <stdio.h>
#include <stdlib.h>

enum { COMPILE_BYTES = 16 * 1024 * 1024, IMAGE_BYTES = 65536, RUN_BYTES = 512 * 1024 };

static int check(int truth, const char *description)
{
    if (!truth) fprintf(stderr, "embedding: %s\n", description);
    return truth;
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
        "let processed = yield start + 1; yield start - processed; return start; }";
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
        {memory.image, compiled.image.length}, {memory.module, RUN_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare generator")) return 0;

    double start = 10;
    ta_tinyscript_invoke_request invoke = {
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
               outcome.number == 7 && outcome.request == 2, "old invocation preserves its code and frame")) return 0;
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

static int fuel(regions memory)
{
    static const uint8_t filename[] = "loop.js";
    static const uint8_t source[] =
        "function weight(i) { let base = i * (i + 1); if (i < 10) { return base; } return base + 10; } "
        "export function main() { let sum = 0; "
        "for (let i = 0; i < 20; i++) { let term = weight(i); sum = sum + term; } return sum; }";
    static const uint8_t name[] = "main";
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_compiler *compiler;
    if (!check(ta_tinyscript_compiler_init((ta_tinyscript_buffer){memory.compiler, COMPILE_BYTES, 0},
                                        &compiler) == TA_TINYSCRIPT_OK, "initialize reusable compiler")) return 0;
    if (!check(ta_tinyscript_compile_with(compiler, &request, &compiled) == TA_TINYSCRIPT_OK,
               "compile with retained grammar")) return 0;
    ta_tinyscript_compile_result repeated = {.image = {memory.other_frames, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile_with(compiler, &request, &repeated) == TA_TINYSCRIPT_OK &&
               repeated.image.length == compiled.image.length, "compile again with retained grammar")) return 0;
    for (size_t byte = 0; byte < compiled.image.length; ++byte) {
        if (!check(compiled.image.data[byte] == repeated.image.data[byte], "deterministic compiler output")) return 0;
    }
    const ta_tinyscript_prepare_request prepare = {
        {memory.image, compiled.image.length}, {memory.module, RUN_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare loop")) return 0;
    ta_tinyscript_invoke_request invoke = {.name = {name, sizeof name - 1}, .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start whole loop")) return 0;
    invoke.workspace.data = memory.other_frames;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start stepped loop")) return 0;
    ta_tinyscript_outcome whole;
    if (!check(ta_tinyscript_run(first, 2000, &whole) == TA_TINYSCRIPT_DONE && whole.number == 2760,
               "whole loop result")) return 0;
    ta_tinyscript_outcome step;
    for (uint64_t instruction = 1; instruction <= whole.instructions; ++instruction) {
        ta_tinyscript_status expected = instruction == whole.instructions ? TA_TINYSCRIPT_DONE : TA_TINYSCRIPT_YIELD;
        if (!check(ta_tinyscript_run(second, 1, &step) == expected && step.instructions == 1,
                   "stepping preserves decoded operation count")) return 0;
    }
    return check(step.has_result && step.number == whole.number, "stepped loop result");
}

static ta_tinyscript_status reply(ta_tinyscript_invocation *invocation, ta_wire_reply response)
{
    uint8_t bytes[TA_WIRE_REPLY_BYTES];
    ta_buffer output = {bytes, sizeof bytes, 0};
    if (!ta_wire_write_reply(&output, &response)) return TA_TINYSCRIPT_INVALID;
    return ta_tinyscript_reply(invocation, (ta_bytes){output.data, output.length});
}

static int check_request(ta_tinyscript_outcome outcome, const char *method, ta_wire_reply wanted)
{
    ta_wire_request request;
    return ta_wire_read_request(outcome.message, &request) && ta_equal(request.method, ta_text(method)) &&
        request.id == wanted.id &&
        (wanted.value.kind == TA_WIRE_NULL ? request.argument_count == 0 :
            request.argument_count == 1 && request.argument.kind == wanted.value.kind &&
            request.argument.number == wanted.value.number);
}

int main(void)
{
    static const uint8_t filename[] = "clock.js";
    static const uint8_t source[] =
        "export function main() { let now = Date.now(); console.log(now); console.log(-1n); "
        "return now + Math.random(); }";
    static const uint8_t name[] = "main";
    void *compilation = malloc(COMPILE_BYTES);
    void *image = malloc(IMAGE_BYTES);
    void *module = malloc(RUN_BYTES);
    void *frames = malloc(RUN_BYTES);
    void *other_frames = malloc(RUN_BYTES);
    void *compiler = malloc(COMPILE_BYTES);
    if (!compilation || !image || !module || !frames || !other_frames || !compiler) return 1;
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile")) return 1;
    ta_tinyscript_prepare_request prepare = {{image, compiled.image.length}, {module, RUN_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare")) return 1;

    ta_tinyscript_invoke_request invoke = {.name = {name, sizeof name - 1}, .workspace = {frames, RUN_BYTES, 0}};
    ta_tinyscript_invocation *first;
    ta_tinyscript_invocation *second;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start first")) return 1;
    invoke.workspace.data = other_frames;
    if (!check(ta_tinyscript_invoke(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start second")) return 1;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_run(first, 0, &outcome) == TA_TINYSCRIPT_YIELD, "zero fuel pauses")) return 1;
    static const uint8_t clock_request[] = {0x84, 0x01, 0x01, 0x69,
        'c', 'l', 'o', 'c', 'k', '.', 'n', 'o', 'w', 0x80};
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){clock_request, sizeof clock_request}), "request clock as CBOR")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               outcome.instructions == 0, "parked clock is stable")) return 1;
    static const uint8_t invalid_reply[] = {0x83, 0x01, 0x18, 0x01, 0xf6};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){invalid_reply, sizeof invalid_reply}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NULL, 0, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){1, {TA_WIRE_NUMBER, 0.25, {0}}}) == TA_TINYSCRIPT_INVALID,
               "refuse malformed, stale, and invalid clock replies")) return 1;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "clock.now", (ta_wire_reply){.id = 1}) &&
               reply(second, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1000, {0}}}) == TA_TINYSCRIPT_OK,
               "advance second clock first")) return 1;
    static const uint8_t clock_reply[] = {0x83, 0x01, 0x01, 0x18, 123};
    if (!check(ta_tinyscript_reply(first, (ta_bytes){clock_reply, sizeof clock_reply}) == TA_TINYSCRIPT_OK,
               "reply to first clock")) return 1;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 1000, {0}}}),
               "second invocation owns its clock")) return 1;
    static const uint8_t output_reply[] = {0x83, 0x01, 0x02, 0xf6};
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "console.write", (ta_wire_reply){2, {TA_WIRE_NUMBER, 123, {0}}}) &&
               ta_tinyscript_reply(first, (ta_bytes){output_reply, sizeof output_reply}) == TA_TINYSCRIPT_OK,
               "accept first log")) return 1;
    static const uint8_t integer_request[] = {0x84, 0x01, 0x03, 0x6d,
        'c', 'o', 'n', 's', 'o', 'l', 'e', '.', 'w', 'r', 'i', 't', 'e', 0x81, 0xc3, 0x40};
    static const uint8_t integer_reply[] = {0x83, 0x01, 0x03, 0xf6};
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               ta_equal(outcome.message, (ta_bytes){integer_request, sizeof integer_request}) &&
               ta_tinyscript_reply(first, (ta_bytes){integer_reply, sizeof integer_reply}) == TA_TINYSCRIPT_OK,
               "encode minus one as an empty tag-3 magnitude")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               check_request(outcome, "random.next", (ta_wire_reply){.id = 4}), "request random")) return 1;
    if (!check(reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 1, {0}}}) == TA_TINYSCRIPT_INVALID &&
               reply(first, (ta_wire_reply){4, {TA_WIRE_NUMBER, 0.5, {0}}}) == TA_TINYSCRIPT_OK,
               "validate random range")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 1;
    regions memory = {compilation, image, module, frames, other_frames, compiler};
    if (!generator(memory) || !fuel(memory)) return 1;
    free(compiler);
    free(other_frames);
    free(frames);
    free(module);
    free(image);
    free(compilation);
    return 0;
}
