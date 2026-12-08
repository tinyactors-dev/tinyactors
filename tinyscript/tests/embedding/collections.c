/* Collections and weak references. */
#include "support.h"

/* What a generator's yield takes when the test does not use it. */
static const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE};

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
    ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = out.request, .value = &zero};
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
    next = (ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .request = out.request, .value = &zero};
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
    ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = out.request, .value = &zero};
    return check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_DONE && out.number == 20,
                 "trace a reverse-ordered chain of ephemerons through a suspended key");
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
        ta_tinyscript_resume_request next = {.kind = TA_TINYSCRIPT_NEXT, .request = out.request, .value = &zero};
        if (!check(ta_tinyscript_resume(inv, &next) == TA_TINYSCRIPT_OK, "resume weak reference fixture")) return 0;
    }
    return check(ta_tinyscript_run(inv, 1000000, &out) == TA_TINYSCRIPT_DONE && out.number == -1,
                 "deref returns undefined after target collection");
}

#include "embedding/collections.inc"
