#include "tinyscript.h"

#include <stdio.h>
#include <stdlib.h>

enum { COMPILE_BYTES = 16 * 1024 * 1024, IMAGE_BYTES = 65536, RUN_BYTES = 512 * 1024 };

static int check(int truth, const char *description)
{
    if (!truth) fprintf(stderr, "embedding: %s\n", description);
    return truth;
}

int main(void)
{
    static const uint8_t filename[] = "clock.js";
    static const uint8_t source[] =
        "export function main() { let now = Date.now(); console.log(now); return now + Math.random(); }";
    static const uint8_t name[] = "main";
    void *compilation = malloc(COMPILE_BYTES);
    void *image = malloc(IMAGE_BYTES);
    void *module = malloc(RUN_BYTES);
    void *frames = malloc(RUN_BYTES);
    void *other_frames = malloc(RUN_BYTES);
    if (!compilation || !image || !module || !frames || !other_frames) return 1;
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        &input, 1, 0, 0, {compilation, COMPILE_BYTES, 0},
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
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.effect_kind == TA_TINYSCRIPT_CLOCK_NOW && outcome.request == 1, "request clock")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.request == 1 && outcome.instructions == 0, "parked clock is stable")) return 1;
    if (!check(ta_tinyscript_ack(first) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_reply(first, 2, 123) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_reply(first, 1, 0.25) == TA_TINYSCRIPT_INVALID, "refuse incorrect clock reply")) return 1;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.effect_kind == TA_TINYSCRIPT_CLOCK_NOW &&
               ta_tinyscript_reply(second, outcome.request, 1000) == TA_TINYSCRIPT_OK, "advance second clock first")) return 1;
    if (!check(ta_tinyscript_reply(first, 1, 123) == TA_TINYSCRIPT_OK, "reply to first clock")) return 1;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.effect_kind == TA_TINYSCRIPT_LOG_NUMBER && outcome.number == 1000, "second invocation owns its clock")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.effect_kind == TA_TINYSCRIPT_LOG_NUMBER && outcome.number == 123 &&
               ta_tinyscript_ack(first) == TA_TINYSCRIPT_OK, "accept first log")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_EFFECT &&
               outcome.effect_kind == TA_TINYSCRIPT_RANDOM_NEXT, "request random")) return 1;
    if (!check(ta_tinyscript_reply(first, outcome.request, 1) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_reply(first, outcome.request, 0.5) == TA_TINYSCRIPT_OK, "validate random range")) return 1;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_DONE &&
               outcome.has_result && outcome.number == 123.5, "finish first invocation")) return 1;
    free(other_frames);
    free(frames);
    free(module);
    free(image);
    free(compilation);
    return 0;
}
