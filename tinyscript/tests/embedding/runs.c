/* Paused and resumed runs: generators, matches, jobs. */
#include "support.h"

/* Two sessions each drive a ledger generator through next (tests/generators.js). Every step logs a
 * line from inside the generator body, so each session parks with its generator running inside
 * next; while it waits for the reply, it is collected and the other session runs, which packs its
 * heap. The suspended frame, its entries and the generator object survive both. The log is a
 * notification: no reply, the next run goes on. */
static int answer_log(ta_tinyscript_session *realm, ta_tinyscript_step *out)
{
    ta_tinyscript_status status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status == TA_TINYSCRIPT_DONE;
}

static int next_driven_generators(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/generators.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_collection gc;
    ta_tinyscript_step out[2];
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
                out[i].message.length > 3 &&
                ta_tinyscript_collect(realms[i], &gc) == TA_TINYSCRIPT_OK;
        for (int i = 0; i < 2 && ok; ++i)
            ok = answer_log(realms[i], &out[i]) && out[i].number == (step == 4 ? 0 + 1 + 2 + 3 : step + 1) &&
                ta_tinyscript_collect(realms[i], &gc) == TA_TINYSCRIPT_OK;
    }
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "generators driven by next survive a host effect, a collection and a park");
}

/* Two sessions on one executor run tests/regexp-resume.js's ticket checks on a small fuel. Each
 * match outlasts its run: it pauses in its engine run and goes on in a later one (d-native-fuel),
 * also inside a generator's body. Between its runs a session is collected and parked while the
 * other runs its matches over the same engine workspace; its resume object, a heap array its
 * pending handle roots, survives both. With fuel to spare the checks take one run; on the small
 * fuel the engine's steps, about 8.6 million, take each session more than 1000 runs. */
static ta_tinyscript_status paused_check(ta_tinyscript_session *realm, uint64_t fuel, ta_tinyscript_step *out)
{
    uint32_t slot = 0;
    ta_tinyscript_status status = ta_tinyscript_call(realm, &(ta_tinyscript_call_request){.name = ta_text("check"), .slots = &slot, .argument_count = 1});
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(realm, fuel, out) : status;
}

static int paused_matches(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/regexp-resume.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value length = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 14};
    ta_tinyscript_collection gc;
    ta_tinyscript_step out;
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
                (status[i] == TA_TINYSCRIPT_YIELD ? ta_tinyscript_collect(realms[i], &gc) == TA_TINYSCRIPT_OK :
                                                    status[i] == TA_TINYSCRIPT_DONE && out.number == 0);
        }
    }
    ok = ok && runs[0] > 1000 && runs[1] > 1000;
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "matches past a run's fuel pause and resume across parks and collections");
}

/* The native job loop over many runs (docs/native-drivers.md): two sessions on one executor drain
 * tests/job-loop.js's 200 reactions on a small fuel, collected between runs and each parked, its job
 * loop's driver frame on its stack, while the other runs; the jobs a drain leaves queued run before
 * the next call's own. Each reaches the outcome a run with fuel to spare reaches. */
static int paced_jobs(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/job-loop.js");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_collection gc;
    ta_tinyscript_step out;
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
                ta_tinyscript_collect(realms[i], &gc) == TA_TINYSCRIPT_OK : status[i] == TA_TINYSCRIPT_DONE);
        }
    }
    for (int i = 0; i < 2 && ok; ++i)
        ok = run_export(realms[i], (export_call){.name = "summary", .fuel = spare}, &out) == TA_TINYSCRIPT_DONE && out.number == expected;
    ok = ok && expected > 20000000 && runs[0] > 20 && runs[1] > 20;
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "the native job loop pauses between jobs, parks and collects, and reaches the same outcome");
}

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
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare generator")) return 0;

    double start = 10;
    call_start invoke = { 
        .name = {name, sizeof name - 1}, .arguments = &start, .argument_count = 1,
        .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_session *first;
    ta_tinyscript_session *second;
    if (!check(open_call(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start first generator")) return 0;
    ta_tinyscript_step outcome;
    if (!check(ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 11 && outcome.request == 1, "first yield includes its arithmetic operand")) return 0;

    input.text = (ta_bytes){replacement, sizeof replacement - 1};
    compiled.image = (ta_buffer){memory.compiler, IMAGE_BYTES, 0};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile replacement while parked")) return 0;
    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    prepare.workspace = (ta_buffer){(uint8_t *)memory.compiler + IMAGE_BYTES, RUN_BYTES, 0};
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare replacement while parked")) return 0;
    invoke.workspace.data = memory.other_frames;
    start = 20;
    if (!check(open_call(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start replacement generator")) return 0;
    if (!check(ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 121 && outcome.request == 1, "new invocation uses the replacement image")) return 0;
    ta_tinyscript_value sent = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 5};
    ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = 1, .value = &sent};
    if (!check(ta_tinyscript_resume(second, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(second, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 115 && outcome.request == 2, "resume replacement before old invocation")) return 0;
    sent.number = 3;
    if (!check(ta_tinyscript_resume(first, &next) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(first, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED &&
               outcome.number == 7 && outcome.request == 2, "old invocation preserves the earlier literal field across yield and image replacement")) return 0;
    next.request = 2;
    next.kind = TA_TINYSCRIPT_THROW;
    sent.number = 40;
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare host generator with arguments")) return 0;
    const ta_tinyscript_value values[2] = {{.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 9}, {.kind = TA_TINYSCRIPT_UNDEFINED_VALUE}};
    call_start invoke = { 
        .name = {name, sizeof name - 1}, .argument_count = 2, .values = values, .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_session *invocation;
    if (!check(open_call(prepared.module, &invoke, &invocation) == TA_TINYSCRIPT_OK, "start host generator with arguments"))
        return 0;
    ta_tinyscript_step outcome;
    if (!check(ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 2,
               "a host generator's arguments count its parameters")) return 0;
    const ta_tinyscript_value sent = {.kind = TA_TINYSCRIPT_NUMBER_VALUE};
    ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = 1, .value = &sent};
    return check(ta_tinyscript_resume(invocation, &next) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 5,
                 "a host generator's arguments hold the value passed, its parameter the default");
}

/* A host generator with a rest parameter: the invocation passes a value for each parameter, the
 * rest's slot too, whose array is empty; its arguments are the parameters before the rest. */
static int generator_rest_arguments(regions memory)
{
    static const uint8_t filename[] = "receipts.js";
    static const uint8_t source[] =
        "export function* receipts(total, ...fees) { yield arguments.length * 10 + fees.length; yield arguments[0]; }";
    static const uint8_t name[] = "receipts";
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile host generator with a rest and arguments")) return 0;
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "prepare host generator with a rest and arguments")) return 0;
    const ta_tinyscript_value values[2] = {{.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 42}, {.kind = TA_TINYSCRIPT_UNDEFINED_VALUE}};
    call_start invoke = {
        .name = {name, sizeof name - 1}, .argument_count = 2, .values = values, .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_session *invocation;
    if (!check(open_call(prepared.module, &invoke, &invocation) == TA_TINYSCRIPT_OK, "start host generator with a rest and arguments"))
        return 0;
    ta_tinyscript_step outcome;
    if (!check(ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 10,
               "a host generator's arguments are its parameters before the rest, which is empty")) return 0;
    const ta_tinyscript_value sent = {.kind = TA_TINYSCRIPT_NUMBER_VALUE};
    ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = 1, .value = &sent};
    return check(ta_tinyscript_resume(invocation, &next) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(invocation, 100, &outcome) == TA_TINYSCRIPT_SUSPENDED && outcome.number == 42,
                 "a host generator's arguments hold the value passed before its rest");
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

static int run_generator_case(const ta_tinyscript_program *module, regions memory, generator_case test)
{
    call_start request = { 
        .name = ta_text(test.name), .workspace = {memory.frames, RUN_BYTES, 0},
    };
    ta_tinyscript_session *invocation;
    if (!check(open_call(module, &request, &invocation) == TA_TINYSCRIPT_OK, test.name)) return 0;
    ta_tinyscript_step outcome = {0};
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
            const ta_tinyscript_value sent = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = step.input};
            const ta_tinyscript_resume_request resume = {.kind = step.kind, .request = outcome.request, .value = &sent};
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

static int generator_cleanup(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/generator-cleanup.js");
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

/* An order's checkout as a host generator: it yields for each step and takes what the host sends. */
static const char checkout_source[] =
    "let released = 0;\n"
    "export function* label() { const name = yield 1; yield typeof name === 'string' ? name.length : -1; }\n"
    "export function* total() { const order = yield 2; yield order.lines.length * 10 + order.total; }\n"
    "export function* payment() {\n"
    "  try { yield 3; } catch (error) { yield error.message === 'declined' ? 7 : -7; }\n"
    "  return 0;\n"
    "}\n"
    "export function* reservation() { try { yield 4; } finally { released = 1; } }\n"
    "export function* plain() { yield 5; yield 6; }\n"
    "export function wasReleased() { return released; }\n"
    "export function now() { return Date.now() + 1; }\n";

static ta_tinyscript_session *open_checkout(regions memory, void *workspace)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.js"), ta_text(checkout_source)});
    ta_tinyscript_session *realm = NULL;
    if (!module || ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
            .program = module, .workspace = {workspace, RUN_BYTES, 0}}, &realm) != TA_TINYSCRIPT_OK) return NULL;
    return realm;
}

/* Cancels the generator a test left suspended, then calls an export with no arguments. */
static ta_tinyscript_status start(ta_tinyscript_session *realm, const char *name, ta_tinyscript_step *out)
{
    ta_tinyscript_status status = ta_tinyscript_cancel(realm);
    return status == TA_TINYSCRIPT_OK ? run_whole(realm, name, out) : status;
}

/* Resumes the suspended call with request and runs it to its next stop. */
static ta_tinyscript_status resume_with(ta_tinyscript_session *realm, ta_tinyscript_resume_request request, ta_tinyscript_step *out)
{
    request.request = out->request;
    ta_tinyscript_status status = ta_tinyscript_resume(realm, &request);
    if (status != TA_TINYSCRIPT_OK) return status;
    do status = ta_tinyscript_run(realm, 1000000, out);
    while (status == TA_TINYSCRIPT_YIELD);
    return status;
}

/* A resume carries any value, as a ta_tinyscript_value or as the value table's CBOR: a string or an
 * object for next, an error object for a throw a catch takes, a string for a return that runs a
 * finally block, and a string for a return or a throw no try guards. */
static int resume_values(regions memory)
{
    ta_tinyscript_session *realm = open_checkout(memory, memory.frames);
    if (!check(realm != NULL, "open the checkout realm")) return 0;
    ta_tinyscript_step out;
    static const uint8_t name_units[] = {'g', 0, 'i', 0, 'f', 0, 't', 0};
    const ta_tinyscript_value name = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {name_units, sizeof name_units}};
    if (!check(start(realm, "label", &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 1 &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .value = &name}, &out) == TA_TINYSCRIPT_SUSPENDED &&
               out.number == 4, "next resumes a yield with a string")) return 0;
    /* {"lines": [1, 2], "total": 5} */
    static const uint8_t order[] = {0xa2, 0x65, 'l', 'i', 'n', 'e', 's', 0x82, 1, 2, 0x65, 't', 'o', 't', 'a', 'l', 5};
    if (!check(start(realm, "total", &out) == TA_TINYSCRIPT_SUSPENDED &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .cbor = {order, sizeof order}}, &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 25,
               "next resumes a yield with an object from CBOR")) return 0;
    static const uint8_t malformed[] = {0xa1, 0x65, 'l'};
    if (!check(start(realm, "total", &out) == TA_TINYSCRIPT_SUSPENDED &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .cbor = {malformed, sizeof malformed}}, &out) == TA_TINYSCRIPT_INVALID &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .cbor = {order, sizeof order}}, &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 25,
               "a malformed CBOR resume is refused and the yield stays suspended")) return 0;
    /* {"message": "declined"} */
    static const uint8_t declined[] = {0xa1, 0x67, 'm', 'e', 's', 's', 'a', 'g', 'e', 0x68, 'd', 'e', 'c', 'l', 'i', 'n', 'e', 'd'};
    if (!check(start(realm, "payment", &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 3 &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_THROW, .cbor = {declined, sizeof declined}}, &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 7,
               "a throw resume's object reaches the catch around the yield")) return 0;
    uint8_t storage[64];
    ta_tinyscript_buffer text = {storage, sizeof storage, 0};
    ta_tinyscript_value result;
    static const uint8_t done_units[] = {'k', 0, 'e', 0, 'p', 0, 't', 0};
    const ta_tinyscript_value kept = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {done_units, sizeof done_units}};
    if (!check(start(realm, "reservation", &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 4 &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_RETURN, .value = &kept}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &text, &result) == TA_TINYSCRIPT_OK && result.kind == TA_TINYSCRIPT_STRING_VALUE &&
               ta_equal(result.bytes, kept.bytes) &&
               start(realm, "wasReleased", &out) == TA_TINYSCRIPT_DONE && out.number == 1,
               "a return resume's string completes the call after the finally block ran")) return 0;
    text.length = 0;
    if (!check(start(realm, "plain", &out) == TA_TINYSCRIPT_SUSPENDED && out.number == 5 &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_RETURN, .value = &kept}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &text, &result) == TA_TINYSCRIPT_OK && ta_equal(result.bytes, kept.bytes),
               "an unguarded return resume's string is the result")) return 0;
    text.length = 0;
    if (!check(start(realm, "plain", &out) == TA_TINYSCRIPT_SUSPENDED &&
               resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_THROW, .value = &name}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_read_result(realm, &text, &result) == TA_TINYSCRIPT_OK && ta_equal(result.bytes, name.bytes),
               "an unguarded throw resume's string is thrown")) return 0;
    return check(start(realm, "plain", &out) == TA_TINYSCRIPT_SUSPENDED &&
                 resume_with(realm, (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT}, &out) == TA_TINYSCRIPT_SUSPENDED &&
                 out.number == 6 && ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
                 "a resume with no value sends undefined");
}

/* Cancel unwinds a suspended generator without its finally block, and a call paused on an effect,
 * whose reply is then refused; between calls it changes nothing. The session takes calls after. */
static int cancelled_calls(regions memory)
{
    ta_tinyscript_session *realm = open_checkout(memory, memory.frames);
    if (!check(realm != NULL, "open the checkout realm to cancel")) return 0;
    ta_tinyscript_step out;
    if (!check(run_whole(realm, "reservation", &out) == TA_TINYSCRIPT_SUSPENDED &&
               ta_tinyscript_cancel(realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_resume(realm, &(ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .request = out.request}) == TA_TINYSCRIPT_INVALID &&
               run_whole(realm, "wasReleased", &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "cancel unwinds a suspended generator and runs no finally block")) return 0;
    ta_wire_request effect;
    if (!check(run_whole(realm, "now", &out) == TA_TINYSCRIPT_EFFECT && read_request(out.message, &effect) &&
               ta_tinyscript_cancel(realm) == TA_TINYSCRIPT_OK &&
               reply(realm, (ta_wire_reply){effect.id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}}) == TA_TINYSCRIPT_INVALID,
               "cancel unwinds a call paused on an effect, and its reply is refused")) return 0;
    if (!check(ta_tinyscript_call(realm, &(ta_tinyscript_call_request){.name = ta_text("plain"), .slots = NULL, .argument_count = 0}) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(realm, 1, &out) == TA_TINYSCRIPT_YIELD && ta_tinyscript_cancel(realm) == TA_TINYSCRIPT_OK,
               "cancel unwinds a run its fuel stopped")) return 0;
    if (!check(run_whole(realm, "wasReleased", &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_cancel(realm) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_INVALID,
               "cancel between calls is OK")) return 0;
    uint8_t storage[16];
    ta_tinyscript_buffer text = {storage, sizeof storage, 0};
    ta_tinyscript_value result;
    return check(run_whole(realm, "wasReleased", &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_cancel(realm) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_read_result(realm, &text, &result) == TA_TINYSCRIPT_OK && result.number == 0 &&
                 ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
                 "cancel between calls keeps the preceding result");
}

/* A session parked on a built-in effect, while another session on its executor runs and parks it:
 * the message the first run gave is a view until the next call into the executor, and the run that
 * swaps the session in again gives it back empty, never the bytes the park wrote over it. The
 * reply still answers the request. */
static int parked_effect_message(regions memory)
{
    ta_tinyscript_session *first = open_checkout(memory, memory.frames);
    ta_tinyscript_session *second = first ? open_checkout(memory, memory.other_frames) : NULL;
    if (!check(second != NULL, "open two checkout realms")) return 0;
    ta_tinyscript_step out;
    ta_wire_request effect;
    if (!check(run_whole(first, "now", &out) == TA_TINYSCRIPT_EFFECT && read_request(out.message, &effect) &&
               ta_equal(effect.method, ta_text("clock.now")), "the first session parks on clock.now")) return 0;
    uint8_t copy[64];
    if (!check(out.message.length <= sizeof copy, "the clock request fits")) return 0;
    size_t length = out.message.length;
    memcpy(copy, out.message.data, length);
    ta_tinyscript_step other;
    if (!check(run_whole(second, "label", &other) == TA_TINYSCRIPT_SUSPENDED, "the second session runs and parks the first")) return 0;
    if (!check(ta_tinyscript_run(first, 1000000, &out) == TA_TINYSCRIPT_EFFECT &&
               (out.message.length == 0 || ta_equal(out.message, (ta_bytes){copy, length})),
               "the parked session's message is empty or the request, never overwritten")) return 0;
    ta_tinyscript_status status = reply(first, (ta_wire_reply){effect.id, {TA_WIRE_NUMBER, 1733300000000.0, {0}}});
    while (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(first, 1000000, &out);
    return check(status == TA_TINYSCRIPT_DONE && out.number == 1733300000001.0 &&
                 ta_tinyscript_session_close(first) == TA_TINYSCRIPT_OK && ta_tinyscript_session_close(second) == TA_TINYSCRIPT_OK,
                 "the reply answers the parked request");
}

/* A module start whose top-level await waits on an async request stops WAITING; a collection there
 * keeps it waiting, so the reply still answers it and the call finishes with the awaited value. */
static int collected_while_waiting(regions memory)
{
    static const char source[] =
        "import { requestAsync } from \"tinyscript:host\";\n"
        "const price = await requestAsync(\"catalog.price\", [\"sku-1\"]) as number;\n"
        "export function main() { return price * 3; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("waiting.ts"), ta_text(source)});
    ta_tinyscript_session *session = NULL;
    if (!check(program && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
                   .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open the waiting session")) return 0;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    bool ok = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("main")}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &out) == TA_TINYSCRIPT_NOTIFY && out.request != 0;
    uint64_t request = out.request;
    ok = ok && ta_tinyscript_run(session, 1000000, &out) == TA_TINYSCRIPT_WAITING &&
        ta_tinyscript_collect(session, &gc) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &out) == TA_TINYSCRIPT_WAITING;
    /* [2, request, 14] */
    uint8_t frame[] = {0x83, 0x02, (uint8_t)request, 0x0e};
    ok = ok && request < 24 && ta_tinyscript_reply(session, (ta_bytes){frame, sizeof frame}) == TA_TINYSCRIPT_OK;
    ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
    while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, 1000000, &out);
    ok = ok && status == TA_TINYSCRIPT_DONE && out.number == 42;
    ta_tinyscript_session_close(session);
    return check(ok, "a module start collected while it waits on an async reply still takes the reply");
}

/* An exported main(xs: Array<string>) receives cli_arguments as a JS string[] array when called with
 * zero arguments on a fresh session, and can also be called with an explicit CBOR array argument. */
static int main_cli_arguments_array(regions memory)
{
    static const char source[] =
        "export function main(xs: Array<string>): number {\n"
        "  return xs.length === 2 && xs[0] === \"alpha\" && xs[1] === \"beta\" ? 42 : 0;\n"
        "}\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("main-args.ts"), ta_text(source)});
    static const ta_bytes arguments[] = {{(const uint8_t *)"alpha", 5}, {(const uint8_t *)"beta", 4}};
    ta_tinyscript_session *session = NULL;
    if (!check(program && ta_tinyscript_session_open(&(ta_tinyscript_session_request){
                   .engine = executor(), .program = program, .workspace = {memory.frames, RUN_BYTES, 0},
                   .cli_arguments = arguments, .cli_argument_count = 2}, &session) == TA_TINYSCRIPT_OK,
               "open session for main(xs: Array<string>)")) return 0;
    ta_tinyscript_step out = {0};
    bool ok = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("main")}) == TA_TINYSCRIPT_OK;
    ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
    while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, 1000000, &out);
    ok = ok && status == TA_TINYSCRIPT_DONE && out.has_result && out.number == 42;
    /* A second call with zero args is rejected (cli_arguments are only for the fresh call), while an
     * explicit 1-arg CBOR call still works. */
    ok = ok && ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("main")}) == TA_TINYSCRIPT_INVALID;
    /* CBOR: [ ["alpha", "beta"] ] */
    static const uint8_t cbor[] = {
        0x81, 0x82, 0x65, 'a', 'l', 'p', 'h', 'a', 0x64, 'b', 'e', 't', 'a'
    };
    ok = ok && ta_tinyscript_call(session, &(ta_tinyscript_call_request){
        .name = ta_text("main"), .argument_count = 1, .cbor_args = {cbor, sizeof cbor}}) == TA_TINYSCRIPT_OK;
    status = TA_TINYSCRIPT_YIELD;
    while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, 1000000, &out);
    ok = ok && status == TA_TINYSCRIPT_DONE && out.has_result && out.number == 42;
    ta_tinyscript_session_close(session);
    return check(ok, "main(xs: Array<string>) receives CLI arguments as an array and accepts explicit calls");
}

/* A Promise constructor getter and a flatMap callback throw objects across an await driver and a
 * built-in bridge. Slice at each instruction, collect at each yield, and reload
 * the two caught-throw continuations. Copies of their metadata must work too: neither execution,
 * unwinding nor offloading may use the address of the shared function as its discriminator. */
static int continuation_frames(regions memory)
{
    static const char source[] =
        "let total = 0;\n"
        "async function settle() {\n"
        "  const promise = Promise.resolve(1);\n"
        "  Object.defineProperty(promise, 'constructor', {get() { throw {amount: 40}; }});\n"
        "  try { await promise; } catch (error) { total = error.amount; }\n"
        "  try { [1].flatMap(value => { throw {amount: value + 1}; }); } catch (error) { total += error.amount; }\n"
        "}\n"
        "export function check() { settle(); return 0; }\n"
        "export function summary() { return total; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.js"), ta_text(source)});
    if (!program) return 0;
    ta_tinyscript_session *session = NULL;
    bool ok = open_call(program, &(call_start){.name = ta_text("check"),
        .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK;
    const ta_prepared_function driver = ta_driver_function, bridge = ta_bridge_function;
    ok = ok && !driver.instructions && !driver.handlers && !driver.count &&
        !bridge.instructions && !bridge.handlers && !bridge.count;
    uint32_t driver_states = 0, bridge_states = 0, moved = 0;
    ta_tinyscript_step out = {0};
    bool finished = false;
    for (unsigned slices = 0; ok && !finished && slices < 10000; ++slices) {
        ta_tinyscript_status status = ta_tinyscript_run(session, 1, &out);
        ok = out.instructions <= 1;
        if (status == TA_TINYSCRIPT_DONE) {
            status = ta_tinyscript_run_jobs(session);
            finished = status == TA_TINYSCRIPT_DONE;
            ok = ok && (finished || status == TA_TINYSCRIPT_OK);
            continue;
        }
        ok = ok && status == TA_TINYSCRIPT_YIELD;
        ta_tinyscript_executor *state = session->executor;
        for (uint32_t i = 0; ok && i < state->session.frame_count; ++i) {
            ta_frame *frame = ta_frame_at(state, i);
            if (frame->function->continuation == TA_CONTINUATION_DRIVER) {
                driver_states |= 1u << frame->position;
                frame->function = &driver;
            } else if (frame->function->continuation == TA_CONTINUATION_BRIDGE) {
                bridge_states |= 1u << frame->position;
                frame->function = &bridge;
            }
        }
        if (!ok) break;
        const ta_frame *top = ta_frame_top(state);
        uint32_t kind = top->function->continuation, position = top->position;
        ok = ta_tinyscript_run(session, 0, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 0 &&
            ta_frame_top(state)->position == position;
        ta_tinyscript_collection collected;
        ok = ok && ta_tinyscript_collect(session, &collected) == TA_TINYSCRIPT_OK;
        if (ok && kind != TA_CONTINUATION_NONE && position == TA_CONTINUATION_THREW && !(moved & (1u << kind))) {
            ta_buffer blob = {memory.compiler, COMPILE_BYTES, 0};
            ok = ta_tinyscript_session_offload(session, NULL, &blob) == TA_TINYSCRIPT_OK;
            if (!ok) break;
            ta_tinyscript_session_close(session);
            session = NULL;
            ok = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = executor(),
                .workspace = {memory.frames, RUN_BYTES, 0}, .image = {blob.data, blob.length}}, &session, NULL) == TA_TINYSCRIPT_OK;
            moved |= 1u << kind;
        }
    }
    bool reported = session && finished && run_export(session, (export_call){.name = "summary"}, &out) == TA_TINYSCRIPT_DONE;
    const uint32_t request_states = (1u << TA_CONTINUATION_RETURNED) | (1u << TA_CONTINUATION_THREW);
    const uint32_t all_driver_states = request_states | (1u << TA_CONTINUATION_CONTINUE);
    const uint32_t moved_kinds = (1u << TA_CONTINUATION_DRIVER) | (1u << TA_CONTINUATION_BRIDGE);
    ok = ok && reported && driver_states == all_driver_states && bridge_states == request_states &&
        moved == moved_kinds && out.number == 42;
    if (!ok) fprintf(stderr, "continuations: finished=%u driver=%u bridge=%u moved=%u result=%g\n",
        (unsigned)finished, driver_states, bridge_states, moved, out.number);
    if (session) ta_tinyscript_session_close(session);
    return check(ok, "explicit continuations return, catch, collect and reload without instruction or function identity");
}

/* The external engine's frame is a boundary, not a trap instruction: return and throw stop with
 * the boundary intact, an inactive boundary catches nothing, and a genuine bytecode trap stays a
 * trap in its guest frame. Exercise both a register run reaching it and a run starting on it. */
static int host_continuation_boundary(regions memory)
{
    static const char source[] = "export function check() { return 42; } export function fail() { throw 17; }";
    static const ta_type type = {.result = TA_DYNAMIC};
    static const ta_prepared_function host = {.type = &type, .continuation = TA_CONTINUATION_HOST};
    static const ta_bc_op trap = {.opcode = TA_BC_TRAP};
    static const ta_prepared_function trapped = {.type = &type, .bc = &trap, .bc_count = 1};
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.js"), ta_text(source)});
    if (!program) return 0;
    bool ok = true;
    for (unsigned scenario = 0; ok && scenario < 4; ++scenario) {
        ta_tinyscript_session *session = NULL;
        ok = open_call(program, &(call_start){.name = ta_text("check"),
            .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK;
        if (!ok) break;
        ta_tinyscript_executor *state = ta_swap_in(session);
        if (!state) { ta_tinyscript_session_close(session); return 0; }
        ta_clear_frames(state);
        state->hot.value_count = 0;
        ok = ta_start_frame(state, &host);
        if (ok) ta_frame_top(state)->position = scenario == 3 ? TA_CONTINUATION_CONTINUE : TA_CONTINUATION_RETURNED;
        ok = ok && ta_start_frame(state, scenario == 2 ? &trapped :
            ta_find_export(program, ta_text(scenario == 0 ? "check" : "fail")));
        ta_tinyscript_step out;
        ta_tinyscript_status status = ok ? ta_executor_run(state, 10000, &out) : TA_TINYSCRIPT_INVALID;
        if (scenario == 2) ok = status == TA_TINYSCRIPT_TRAP && state->session.frame_count == 2;
        else if (scenario == 3) ok = status == TA_TINYSCRIPT_THROWN && state->session.frame_count == 0;
        else {
            ok = status == TA_TINYSCRIPT_YIELD && state->session.frame_count == 1 &&
                ta_frame_top(state)->function->continuation == TA_CONTINUATION_HOST &&
                ta_frame_top(state)->position == (scenario ? TA_CONTINUATION_THREW : TA_CONTINUATION_RETURNED) &&
                (scenario ? (ta_binary64){.bits = state->thrown.bits}.number == 17 :
                    state->hot.value_count == 1 && state->hot.values[0].number == 42);
            ok = ok && ta_executor_run(state, 0, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 0 &&
                ta_executor_run(state, 1, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 1 &&
                state->session.frame_count == 1;
        }
        ta_tinyscript_session_close(session);
    }
    return check(ok, "host continuations stop nested runs and catch requests without disguising genuine traps");
}

#include "embedding/runs.inc"
