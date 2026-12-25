/* Heaps: growth, packing, the roots a collection keeps, and the host allocator. */
#include "support.h"
#include "../../tools/wasm-runtime/collection-limit.h"

#include <pthread.h>

/* The compiled WASM host uses the same scheduling arithmetic on wasm32. Keep its failure path,
 * burst decay, large-live-heap scratch reserve and saturating addition independent of an engine. */
static int wasm_collection_schedule(regions memory)
{
    (void)memory;
    enum { MIB = 1024 * 1024 };
    static const struct {
        ta_host_collection_size size;
        size_t limit;
    } cases[] = {
        {{0, 256 * MIB, 0, true}, 2 * MIB},
        {{MIB, 256 * MIB, 2 * MIB, true}, 3 * MIB},
        {{16 * MIB, 256 * MIB, 2 * MIB, true}, 32 * MIB},
        {{MIB, 256 * MIB, 12 * MIB, true}, 7 * MIB},
        {{MIB, 256 * MIB, 64 * MIB, true}, 9 * MIB},
        {{MIB, 256 * MIB, 8 * MIB, true}, 5 * MIB},
        {{MIB, 256 * MIB, 4 * MIB, true}, 3 * MIB},
        {{MIB, 256 * MIB, 2 * MIB, true}, 3 * MIB},
        {{160 * MIB, 256 * MIB, 16 * MIB, true}, 208 * MIB},
        {{256 * MIB - 1024, 256 * MIB, 1024, true}, 256 * MIB - 1024 + 65536},
        {{32 * MIB, 256 * MIB, 16 * MIB, false}, 34 * MIB},
        {{256 * MIB - 1024, 256 * MIB, 1024, false}, 258 * MIB - 1024},
        {{SIZE_MAX - 1, SIZE_MAX, SIZE_MAX, true}, SIZE_MAX},
        {{SIZE_MAX - 1, SIZE_MAX, SIZE_MAX, false}, SIZE_MAX},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i)
        if (!check(ta_host_collection_limit(&cases[i].size) == cases[i].limit,
                   "WASM collection follows live size, bounded burst pressure and failure backoff")) return 0;
    /* Identical transient loads settle back to the minimum rather than accumulating pressure. */
    size_t allocated = 64 * MIB;
    for (uint32_t i = 0; i < 8; ++i) {
        size_t limit = ta_host_collection_limit(&(ta_host_collection_size){MIB, 256 * MIB, allocated, true});
        if (!check(limit >= 3 * MIB && limit <= 9 * MIB, "WASM burst headroom remains bounded")) return 0;
        allocated = limit - MIB;
    }
    return check(allocated == 2 * MIB, "WASM burst pressure decays without an idle timer");
}

/* Force the collector's real scratch refusal. Its unchanged used bytes are not live bytes, and
 * the next target must advance even though there was no successful collection to sample. */
static int wasm_collection_failure(regions memory)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){
        ta_text("wasm-collection-failure.js"), ta_text(
            "let order = {total: 42}; export function main() { return order.total; }")});
    if (!module) return 0;
    ta_tinyscript_session *realm = NULL;
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK,
            "open a session for a refused WASM-style collection")) return 0;
    ta_tinyscript_step out;
    bool ok = run_whole(realm, "main", &out) == TA_TINYSCRIPT_DONE && out.number == 42;
    ta_tinyscript_engine *state = executor();
    size_t used = state->hot.managed.used;
    uint32_t handles = state->hot.object_count;
    ta_tinyscript_collection result;
    bool collected = ta_collect_paused(state, (ta_buffer){0}, &result);
    ok = ok && !collected && state->hot.managed.used == used && state->hot.object_count == handles &&
        ta_host_collection_limit(&(ta_host_collection_size){used, state->hot.managed.capacity, used, collected}) ==
            used + TA_HOST_COLLECT_MINIMUM &&
        run_whole(realm, "main", &out) == TA_TINYSCRIPT_DONE && out.number == 42;
    ta_tinyscript_session_close(realm);
    return check(ok, "failed collection preserves values and advances the ordinary retry target");
}

/* An executor opened on a workspace that is not zeroed starts with nothing of its own from the
 * allocator: closing it at once gives nothing back (its grown backtrack stack is NULL, not the
 * workspace's bytes). */
static int unzeroed_executor(regions memory)
{
    memset(memory.other_frames, 0xff, RUN_BYTES);
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    return check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK && count.blocks == 0 && count.bytes == 0,
        "an executor on a workspace of 0xff bytes closes with no block of its allocator");
}

/* An invocation with no workspace data takes a heap from its executor's allocator that grows up to
 * the workspace's capacity, as a realm's does: a program that needs far more than the opening block
 * finishes, and closing it gives every block back. Without an allocator it is INVALID; a ceiling
 * too low for the program is a LIMIT. */
static int growing_invocation(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-invocation.js");
    if (!module) return 0;
    ta_tinyscript_session *invocation = NULL;
    if (!check(open_call(module, &(call_start){
            .name = ta_text("main"), .workspace = {NULL, 64u << 20, 0}}, &invocation) == TA_TINYSCRIPT_INVALID,
            "an invocation with no workspace data and no executor is INVALID")) return 0;
    for (int round = 0; round < 2; ++round) {
        heap_count count = {0};
        ta_tinyscript_engine *executor;
        if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor for a growing invocation"))
            return 0;
        size_t ceiling = round == 0 ? (size_t)64 << 20 : (size_t)64 << 10;
        if (!check(open_call(module, &(call_start){
                .name = ta_text("main"), .workspace = {NULL, ceiling, 0}, .engine = executor}, &invocation) == TA_TINYSCRIPT_OK,
                "an invocation whose heap grows from the executor's allocator")) return 0;
        ta_tinyscript_step out;
        ta_tinyscript_status status;
        do status = ta_tinyscript_run(invocation, 100000000, &out);
        while (status == TA_TINYSCRIPT_YIELD);
        bool ran = round == 0 ? status == TA_TINYSCRIPT_DONE && out.number == 228889 && count.most > (1u << 20) :
            status == TA_TINYSCRIPT_LIMIT;
        if (!check(ran, round == 0 ? "a growing invocation finishes past a megabyte" : "a growing invocation stops at its ceiling with LIMIT") ||
            !check(ta_tinyscript_session_close(invocation) == TA_TINYSCRIPT_OK && ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK &&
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
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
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
    ta_tinyscript_session *realm = NULL;
    ta_tinyscript_step out;
    size_t opened = 0;
    int parsed = check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 0, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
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
        ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
        count.bytes < count.most / 4, "two collections of a heap that went idle shrink it");
    if (realm) ta_tinyscript_session_close(realm);
    parsed = parsed && check(count.blocks == 0 && count.bytes == 0, "closing a realm gives back every block");
    ta_tinyscript_session *bounded = NULL;
    enum { CAP = 256 * 1024 };
    count.most = 0; /* The capped realm's own peak: every block of the first one went back. */
    const ta_tinyscript_value many = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 1000000};
    int limited = check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, CAP, 0}, .slot_count = 1}, &bounded) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(bounded, 0, &many) == TA_TINYSCRIPT_OK &&
        run_to_end(bounded, (slot_call){.name = "keep", .slot = 0}, &out) == TA_TINYSCRIPT_LIMIT && count.most <= CAP,
        "a realm past its cap stops with LIMIT, never holding more than the cap");
    if (bounded) ta_tinyscript_session_close(bounded);
    limited = limited && check(count.blocks == 0, "closing a realm stopped at its ceiling gives back every block");
    free(text);
    free(units);
    return parsed && limited;
}

/* Repeated calls that each allocate a burst and keep little of it, under a ceiling a call's blocks
 * reach: once they do, the next collection moves the few live payloads down into the main block
 * and gives every overflow block back, so every call finishes and the realm keeps no more than its
 * cap. Before, such a collection had no room under the ceiling for a new block, every settle
 * failed, and a later call stopped with LIMIT though little of the heap was live. */
static int repeated_bursts(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor with an allocator"))
        return 0;
    enum { CAP = 4 << 20, CALLS = 20 };
    ta_tinyscript_session *realm = NULL;
    int ok = check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor,
        .program = module, .workspace = {NULL, CAP, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK, "a realm capped at 4 MB");
    for (uint32_t call = 0; ok && call < CALLS; ++call) {
        uint32_t rows = 2000 * (1 + call % 5);
        double expected = 0;
        for (uint32_t i = 0; i < rows; ++i) {
            char label[32];
            expected += (double)i + i + 1 - snprintf(label, sizeof label, "order %u", i);
        }
        const ta_tinyscript_value size = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = rows};
        ta_tinyscript_step out;
        ta_tinyscript_status status = ta_tinyscript_write_slot(realm, 0, &size) == TA_TINYSCRIPT_OK ?
            run_to_end(realm, (slot_call){.name = "keep", .slot = 0}, &out) : TA_TINYSCRIPT_INVALID;
        if (status != TA_TINYSCRIPT_DONE || out.number != expected)
            ok = check(0, "a burst under the ceiling finishes with its rows' values"), fprintf(stderr, "  call %u status %d\n", call, status);
    }
    if (realm) ta_tinyscript_session_close(realm);
    return ok && check(count.blocks == 0 && count.bytes == 0, "closing the realm gives back every block");
}

/* A session whose live size alternates between two sizes, collected after each change, settles on
 * one main block: the keep rule of d-heap-sizing does not move it at every collection. The host
 * writes a string of one size or the other into a slot, so nothing runs and no garbage spills: each
 * block a collection takes (its scratch is the caller's) is a move of the main block. The larger
 * string is written while the smaller is still live, so the pairs are ones whose larger block holds
 * both. */
static int alternating_heap(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK, "an executor with an allocator"))
        return 0;
    static const size_t pairs[][2] = {{100, 300}, {400, 900}, {1000, 2000}};
    static uint8_t units[2 * 2000];
    for (size_t i = 0; i < sizeof units; i += 2) { units[i] = 'x'; units[i + 1] = 0; }
    int settled = 1;
    for (size_t p = 0; p < sizeof pairs / sizeof pairs[0]; ++p) {
        ta_tinyscript_session *realm = NULL;
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 16u << 20, 0}, .slot_count = 1}, &realm) != TA_TINYSCRIPT_OK) return 0;
        size_t moves = 0;
        for (int cycle = 0; cycle < 24; ++cycle) {
            const ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 2 * pairs[p][cycle & 1]}};
            ta_tinyscript_collection gc;
            if (ta_tinyscript_write_slot(realm, 0, &text) != TA_TINYSCRIPT_OK) return 0;
            size_t before = count.allocations;
            if (ta_tinyscript_collect(realm, &gc) != TA_TINYSCRIPT_OK) return 0;
            if (cycle >= 4) moves += count.allocations - before;
        }
        ta_tinyscript_session_close(realm);
        settled = settled && moves == 0;
    }
    return check(settled, "a session alternating between two sizes keeps its main block");
}

static int layouts_across_swaps(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    int ok = 1;
    uint32_t handles[2] = {0, 0};
    for (int round = 0; round < 8 && ok; ++round) {
        int i = round & 1;
        const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = round};
        ta_tinyscript_step out;
        ta_tinyscript_collection gc;
        /* Each session keeps its last order, so its layouts stay live across the other's turn. */
        ok = ta_tinyscript_write_slot(realms[i], 0, &id) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realms[i], 1) == TA_TINYSCRIPT_OK &&
            run_to_end(realms[i], (slot_call){.name = "orderTotal", .slot = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == round * 3 + 3 &&
            ta_tinyscript_collect(realms[i], &gc) == TA_TINYSCRIPT_OK;
        /* A session that made new layouts in place of its own would leave them live beside the old. */
        if (ok && round >= 2) ok = gc.live_handles == handles[i];
        handles[i] = gc.live_handles;
    }
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "sessions that make layouts in turn each find their own again");
}

/* Two sessions of one executor that add properties key by key in turn each make layouts; the
 * executor indexes the running session's alone, again from its handles once it is swapped back in,
 * so a session finds its own layouts and makes no more of them. */
/* A string's buffer keeps room for appending; a collection keeps only the bytes written. */
static int string_room(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    enum { UNITS = 1100 };
    const ta_tinyscript_value units = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = UNITS};
    ta_tinyscript_session *realm = NULL;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc = {0};
    int ok = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &units) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "appended", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 1) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK;
    /* The text is 2 * (UNITS + 1) bytes, past the 1 KiB heap; its buffer took a block of 4 KiB. */
    ok = ok && gc.after_bytes < 2 * (UNITS + 1) + 1024;
    if (realm) ta_tinyscript_session_close(realm);
    return check(ok && count.blocks == 0, "a collection gives back a string's room for appending");
}

static int packed_at_park(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value rows = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 300};
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_step out;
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
    ok = ok && take_log(&out);
    ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
    while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(realms[0], 1000000, &out);
    ok = ok && status == TA_TINYSCRIPT_DONE && out.number == 7;
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "a session parked with a gap gives it back, and runs on");
}

/* Guest calls past the executor's inline frames take frames from its allocator, up to the request's
 * max_call_depth, past which a call throws a catchable RangeError. A session parked 300 calls deep
 * keeps its frames while another session runs as deep on the same executor, and resumes with them;
 * closing the executor gives the frames back. */
static int call_depth(regions memory)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("depth.js"), ta_text(
        "export function deep(n){return n===0?Date.now():1+deep(n-1);}"
        "export function plain(n){return n===0?0:1+plain(n-1);}"
        "export function over(n){function f(k){return f(k+1)+1;}"
        "try{f(n);return 0;}catch(e){return e instanceof RangeError&&e.message==='Maximum call stack size exceeded'?1:2;}}")});
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}, .max_call_depth = 600}, &executor) == TA_TINYSCRIPT_OK,
        "an executor with a call depth")) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_step out[2];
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
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    if (!check(ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK && count.blocks == 0,
               "closing the executor gives its frames back")) return 0;
    /* With no allocator, the calls past the inline frames take the rest of the executor's own
     * workspace: 1,000 calls in 512 KiB, and past it a RangeError the guest catches. */
    ta_tinyscript_session *realm = NULL;
    const ta_tinyscript_value thousand = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 1000};
    ok = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
            &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor,
            .program = module, .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &thousand) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "plain", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1000 &&
        ta_tinyscript_write_slot(realm, 0, &zero) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "over", .slot = 0}, &out[0]) == TA_TINYSCRIPT_DONE && out[0].number == 1;
    if (realm) ta_tinyscript_session_close(realm);
    return check(ok && ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK,
                 "an executor without an allocator calls on in the rest of its workspace");
}

/* A packed session's next parks move only its young payloads (d-pack-at-park): its ledger stays
 * pinned while entries made since refer to it and it to them, and once the pinned payloads' dead
 * bytes pass their bound, a park packs the whole heap again. */
static int pinned_and_young(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    ta_tinyscript_step out;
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
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "a packed session's young payloads move at its parks, its pinned ones stay");
}

/* The bytes a ledger's session takes from the allocator over 16 events, its heap packed at each park:
 * name posts each entry. */
static size_t ledger_taken(regions memory, const char *name)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/growing-heap.ts");
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 2}, &realms[i]) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    ta_tinyscript_step out;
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
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return ok && count.blocks == 0 ? taken : 0;
}

/* A number's text in a packed session's heap: "entry " + amount takes blocks the size of what it
 * makes, never one of the overflow path's opening 4 KiB for a few units. It took 4 KiB twice an
 * event, the number's text and the concatenation's room: 297,312 bytes over the 16 events against
 * 85,145 for an entry noted by a literal; sized, 195,228 (its second handle an entry moves the main
 * block, d-pinned-main). With 64-byte records, 123,720 against 40,856: the difference, not the
 * ratio, tells the two apart, below the two 4 KiB blocks an event that the overflow path took. */
static int number_text_in_packed_heap(regions memory)
{
    enum { TA_EVENTS = 16, TA_OPENING_BLOCK = 4096 };
    size_t plain = ledger_taken(memory, "post"), noted = ledger_taken(memory, "postNoted");
    return check(plain && noted && noted < plain + TA_EVENTS * 2 * TA_OPENING_BLOCK, "a number's text in a packed heap takes blocks of its size");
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
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("kept-roots.js"), {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return check(0, "kept well-known roots: prepare");
    heap_count count = {0};
    ta_tinyscript_engine *executor;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}}, &executor) != TA_TINYSCRIPT_OK) return 0;
    const ta_tinyscript_value zero = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 0};
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2; ++i)
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realms[i]) != TA_TINYSCRIPT_OK ||
            ta_tinyscript_write_slot(realms[i], 0, &zero) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    /* Session 0 fills the slots, then drops 3000 rows: parked while session 1 runs, it is packed. */
    int ok = run_to_end(realms[0], (slot_call){.name = "fill", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        run_to_end(realms[0], (slot_call){.name = "churn", .slot = 0}, &out) == TA_TINYSCRIPT_DONE;
    size_t unpacked = count.bytes;
    ok = ok && run_to_end(realms[1], (slot_call){.name = "idle", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && count.bytes < unpacked &&
        run_to_end(realms[0], (slot_call){.name = "read", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 6 &&
        run_to_end(realms[0], (slot_call){.name = "churn", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(realms[0], &gc) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "read", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 6;
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "the well-known slots a session keeps survive its collections");
}

static int boxed_roots(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/numeric-boxes.js");
    ta_tinyscript_session *realm;
    ta_tinyscript_collection stats;
    ta_tinyscript_step out;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    return check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "storeBoxes"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(realm, &stats) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "inspectBoxes"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "compaction retains primitive slots, BigInt magnitude and ordinary fields on wrapper objects");
}

static int function_property_roots(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/function-properties.js");
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    ta_tinyscript_collection before, after;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    return check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "retained"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, &before) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "surviving", .slots = (uint32_t[]){0}, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
        ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK && after.live_handles < before.live_handles &&
        run_export(realm, (export_call){.name = "staticOnly"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
        "collect an unreachable closure/prototype cycle while the realm retains static function properties");
}

static int structured_slots(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/realm.ts");
    ta_tinyscript_session *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    uint8_t bytes[128];
    ta_buffer out = {bytes, sizeof bytes, 0};
    static const uint8_t tree[] = {0xa3, 0x61,'x',0x85,0xf5,0xf4,0xf6,0xf7,0xc3,0x41,0x01,
        0x69,'_','_','p','r','o','t','o','_','_',0xa1,0x61,'1',0x64,0xf0,0x9f,0x90,0x9c,
        0x61,'z',0xfb,0x80,0,0,0,0,0,0,0};
    ta_bytes original = {tree, sizeof tree};
    if (!module || !check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_cbor_slot(realm, 1, original) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, 1, &out) == TA_TINYSCRIPT_OK &&
            ta_equal(original, (ta_bytes){out.data,out.length}), "CBOR tree preserves named keys, Unicode, minus zero and undefined")) return 0;
    ta_buffer short_slot = {bytes, 2, 0};
    if (!check(ta_tinyscript_read_cbor_slot(realm, 1, &short_slot) == TA_TINYSCRIPT_LIMIT && short_slot.length == sizeof tree &&
            ta_tinyscript_read_cbor_slot(realm, 1, &(ta_buffer){bytes, sizeof tree, 0}) == TA_TINYSCRIPT_OK,
            "a short slot buffer reports the length it needs, and that length is enough")) return 0;
    ta_tinyscript_step outcome;
    if (!check(run_export(realm, (export_call){.name = "initialize"}, &outcome) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, 0, &out) == TA_TINYSCRIPT_UNSUPPORTED,
            "a cyclic guest record cannot cross a CBOR data boundary")) return 0;
    ta_tinyscript_collection before, after;
    if (ta_tinyscript_collect(realm, &before) != TA_TINYSCRIPT_OK) return 0;
    /* Leave interior free handles below a live record, then force a
     * malformed import to consume and restore some of those handles. */
    if (ta_tinyscript_write_cbor_slot(realm, 0, original) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_write_cbor_slot(realm, 1, original) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_write_slot(realm, 0, NULL) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_collect(realm, &before) != TA_TINYSCRIPT_OK) return 0;
    for (unsigned i = 0; i < sizeof tree; ++i) {
        if (ta_tinyscript_write_cbor_slot(realm, 1, (ta_bytes){tree,i}) == TA_TINYSCRIPT_OK) return 0;
    }
    const uint8_t duplicate[] = {0xa2,0x61,'x',0,0x61,'x',1}, invalid[] = {0x81,0x62,0xc0,0x80};
    if (!check(ta_tinyscript_write_cbor_slot(realm, 1, (ta_bytes){duplicate,sizeof duplicate}) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_write_cbor_slot(realm, 1, (ta_bytes){invalid,sizeof invalid}) == TA_TINYSCRIPT_INVALID &&
            ta_tinyscript_read_cbor_slot(realm, 1, &(ta_buffer){bytes,2,0}) == TA_TINYSCRIPT_LIMIT &&
            ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
            before.after_bytes == after.before_bytes && before.live_handles == after.live_handles &&
            ta_tinyscript_read_cbor_slot(realm, 1, &out) == TA_TINYSCRIPT_OK &&
            ta_equal(original, (ta_bytes){out.data,out.length}), "failed imports preserve the entire realm for retry")) return 0;
    static const uint8_t forms[] = {0x83,0xf9,0x3e,0x00,0xfa,0x3f,0x80,0x00,0x00,0x1b,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    static const uint8_t normalized[] = {0x83,0xfb,0x3f,0xf8,0,0,0,0,0,0,1,0xc2,0x48,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    if (!check(ta_tinyscript_write_cbor_slot(realm, 0, (ta_bytes){forms,sizeof forms}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, 0, &out) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){normalized,sizeof normalized}, (ta_bytes){out.data,out.length}),
            "decode binary16, binary32 and full-width unsigned CBOR integers")) return 0;
    uint8_t deep[513], copy[sizeof deep];
    for (size_t i = 0; i < sizeof deep - 1; ++i) deep[i] = 0x81;
    deep[sizeof deep - 1] = 0xf6;
    ta_buffer nested = {copy,sizeof copy,0};
    return check(ta_tinyscript_write_cbor_slot(realm, 0, (ta_bytes){deep,sizeof deep}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_read_cbor_slot(realm, 0, &nested) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){deep,sizeof deep}, (ta_bytes){copy,nested.length}), "512 nested CBOR arrays use bounded caller scratch");
}

static int module_binding_roots(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/realm.ts");
    ta_tinyscript_session *realm, *other;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    ta_tinyscript_collection before, after;
    ta_tinyscript_step out;
    return check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = first, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = second, .slot_count = 0}, &other) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "remember"}, &out) == TA_TINYSCRIPT_DONE &&
                 run_export(other, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == -1 &&
                 /* Resolve the realm's Number binding before measuring which handles the object graph owns. */
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 ta_tinyscript_collect(realm, &before) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
                 run_export(realm, (export_call){.name = "forget"}, &out) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
                 after.live_handles < before.live_handles &&
                 run_export(realm, (export_call){.name = "recall"}, &out) == TA_TINYSCRIPT_DONE && out.number == -1,
                 "module binding roots a private object graph across collection and releases it on assignment");
}

/* A run its fuel stopped is abandoned by the next call (d-fuel-abandon): inside a visitor's loop
 * over a large array (the library image's bridge frame on the stack), inside a try whose finally
 * then never runs, inside a generator's body, and inside a paused regular expression. Each next
 * call runs on a consistent realm: the writes the stopped run made stay, the generator reads as
 * completed, and a collection and fresh allocations after it keep every value. */
static int abandoned_runs(regions memory)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("abandon.js"), ta_text(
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
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK,
            "open a realm for abandoned runs")) return 0;
    static const char *const stopped[] = {"visit", "guarded", "start", "match"};
    int passed = 1;
    for (unsigned i = 0; i < sizeof stopped / sizeof *stopped && passed; ++i) {
        ta_tinyscript_call_request call = {.name = ta_text(stopped[i]), .slots = NULL, .argument_count = 0};
        ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
        if (status == TA_TINYSCRIPT_OK) status = ta_tinyscript_run(realm, 5000000, &out);
        passed = check(status == TA_TINYSCRIPT_YIELD && out.instructions == 5000000, "a runaway export stops on its fuel");
        ta_tinyscript_collection gc;
        passed = passed && check(ta_tinyscript_collect(realm, &gc) ==
            TA_TINYSCRIPT_OK, "a stopped run can be collected");
        passed = passed && check(run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
            "the next call abandons the stopped run: its writes stay, no finally runs, the heap and realm work");
    }
    ta_tinyscript_collection gc;
    passed = passed && check(ta_tinyscript_collect(realm, &gc) ==
        TA_TINYSCRIPT_OK && run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "after a collection the realm still checks out");
    ta_tinyscript_session_close(realm);
    return passed;
}

/* A host's shared memory for one test: up to eight blocks of 32 bytes, each with the references
 * the engine holds, and the calls counted. */
typedef struct {
    ta_tinyscript_shared_block blocks[8];
    uint64_t words[8][4];
    uint32_t references[8];
    uint32_t count, created, opened, released;
} shared_host;

static ta_tinyscript_shared_block *shared_create(void *context, const ta_tinyscript_shared_request *request)
{
    shared_host *host = context;
    if (host->count == 8 || request->max_length > sizeof host->words[0]) return NULL;
    uint32_t at = host->count++;
    host->blocks[at] = (ta_tinyscript_shared_block){(uint8_t *)host->words[at], request->max_length, request->length, at + 1u, request->growable};
    host->references[at] = 1;
    ++host->created;
    return &host->blocks[at];
}

static ta_tinyscript_shared_block *shared_open(void *context, uint64_t id)
{
    shared_host *host = context;
    if (id == 0 || id > host->count || host->references[id - 1] == 0) return NULL;
    ++host->references[id - 1];
    ++host->opened;
    return &host->blocks[id - 1];
}

static void shared_release(void *context, ta_tinyscript_shared_block *block)
{
    shared_host *host = context;
    --host->references[block->id - 1];
    ++host->released;
}

/* SharedArrayBuffer's blocks go back to the host that lent them: a collection releases the ones
 * no value reaches and keeps a global's; a value naming a block opens it (version 2), and a
 * refused import gives back what it opened; reading the globals of a session that holds shared
 * memory is INVALID; closing the realm releases the rest. Without the host's shared memory, new
 * SharedArrayBuffer is UNSUPPORTED. */
static int shared_blocks(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/shared-blocks.js");
    if (!module) return 0;
    ta_tinyscript_session *realm;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
            .program = module, .workspace = workspace, .slot_count = 2}, &realm) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "drop"}, &out) == TA_TINYSCRIPT_UNSUPPORTED &&
            ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
            "new SharedArrayBuffer without the host's shared memory is UNSUPPORTED")) return 0;
    shared_host *host = calloc(1, sizeof *host);
    void *storage = malloc(RUN_BYTES);
    ta_tinyscript_engine *lender;
    static uint8_t scratch[65536];
    if (!host || !storage || !check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {storage, RUN_BYTES, 0},
            .shared = {host, shared_create, shared_open, shared_release}, .host_scratch = {scratch, sizeof scratch, 0}}, &lender) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {storage, RUN_BYTES, 0},
            .shared = {host, shared_create, NULL, shared_release}}, &(ta_tinyscript_engine *){NULL}) == TA_TINYSCRIPT_INVALID,
            "an executor takes the host's shared memory whole")) return 0;
    ta_tinyscript_collection collected;
    ta_tinyscript_status status = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = lender,
        .program = module, .workspace = workspace, .slot_count = 2}, &realm);
    if (!check(status == TA_TINYSCRIPT_OK && run_export(realm, (export_call){.name = "drop"}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK && host->created == 3 && host->released == 0 &&
            ta_tinyscript_collect(realm, &collected) == TA_TINYSCRIPT_OK && host->released == 3,
            "a collection releases the blocks of SharedArrayBuffers no value reaches")) return 0;
    uint8_t bytes[256];
    ta_buffer globals = {bytes, sizeof bytes, 0};
    if (!check(run_export(realm, (export_call){.name = "keep"}, &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_collect(realm, &collected) == TA_TINYSCRIPT_OK && host->created == 4 && host->released == 3 &&
            host->references[3] == 1 && host->words[3][0] == 7 &&
            ta_tinyscript_read_globals(realm, &globals, NULL) == TA_TINYSCRIPT_INVALID,
            "a global's SharedArrayBuffer keeps its block, and its session's globals are not state")) return 0;
    /* {"b": tag 42000 over [4]}, the kept block; then the tag in an array whose second item is not UTF-8. */
    static const uint8_t named[] = {0xa1, 0x61, 'b', 0xd9, 0xa4, 0x10, 0x81, 0x04}, refused[] = {0x82, 0xd9, 0xa4, 0x10, 0x81, 0x04, 0x62, 0xc0, 0x80};
    static const uint32_t argument[] = {1};
    if (!check(ta_tinyscript_write_cbor_slot(realm, 1, (ta_bytes){named, sizeof named}) == TA_TINYSCRIPT_OK &&
            host->opened == 1 && host->references[3] == 2 &&
            run_export(realm, (export_call){.name = "read", .slots = argument, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 7,
            "a value naming a block opens it, over the same bytes")) return 0;
    if (!check(ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_cbor_slot(realm, 0, (ta_bytes){refused, sizeof refused}) == TA_TINYSCRIPT_INVALID &&
            host->opened == 2 && host->references[3] == 2 && host->released == 4,
            "a refused import gives back the block it opened")) return 0;
    static const uint8_t unknown[] = {0xd9, 0xa4, 0x10, 0x81, 0x09};
    if (!check(ta_tinyscript_write_cbor_slot(realm, 0, (ta_bytes){unknown, sizeof unknown}) == TA_TINYSCRIPT_INVALID,
            "a value naming a block the host does not know is INVALID")) return 0;
    uint32_t held = host->created + host->opened;
    if (!check(ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK && host->released == held &&
            host->references[3] == 0 && ta_tinyscript_engine_close(lender) == TA_TINYSCRIPT_OK,
            "closing the realm gives back every block it holds")) return 0;
    free(storage);
    free(host);
    return 1;
}

/* The Atomics request the run paused on, [0, id, method, [shared [block], values...]]: its id, its
 * block and its values (Numbers), and how many there are. */
typedef struct { uint64_t id, block; double values[5]; uint64_t count; } atomics_frame;

static bool read_atomics(ta_bytes message, const char *method, atomics_frame *frame)
{
    ta_wire_frame read;
    uint64_t tag, items;
    if (!ta_wire_read_frame(message, &read) || read.kind != TA_WIRE_REQUEST || !ta_equal(read.method, ta_text(method))) return false;
    ta_bytes arguments = read.arguments;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &frame->count) || frame->count < 2 || frame->count > 6 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_TAG, &tag) || tag != TA_CBOR_TAG_SHARED ||
        !ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &items) || items != 1 || !ta_cbor_read_head(&arguments, TA_CBOR_UNSIGNED, &frame->block))
        return false;
    frame->id = read.id;
    --frame->count;
    for (uint64_t i = 0; i < frame->count; ++i) {
        ta_wire_value value;
        if (!ta_wire_value_read(&arguments, &value) || value.kind != TA_WIRE_NUMBER) return false;
        frame->values[i] = value.number;
    }
    return arguments.length == 0;
}

static ta_tinyscript_status answer_text(ta_tinyscript_session *realm, uint64_t id, const char *text)
{
    return reply(realm, (ta_wire_reply){id, {.kind = TA_WIRE_TEXT, .bytes = ta_text(text)}});
}

/* Atomics.wait, notify and waitAsync on shared memory pause on host requests (version 2) whose
 * frames name the block, the byte index and the values; a reply that is no answer is refused and
 * leaves the request parked; a thrown reply to wait is the TypeError of an agent that cannot
 * suspend. waitAsync's promise is an async request the host answers later; a "not-equal" answer
 * drops it. */
static int atomics_requests(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/atomics-requests.js");
    shared_host *host = calloc(1, sizeof *host);
    void *storage = malloc(RUN_BYTES);
    ta_tinyscript_engine *lender;
    ta_tinyscript_session *realm;
    static uint8_t packet[4096], traversal[4096];
    ta_tinyscript_step out;
    if (!module || !host || !storage || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {storage, RUN_BYTES, 0},
            .shared = {host, shared_create, shared_open, shared_release}, .host_packet = {packet, sizeof packet, 0},
            .host_scratch = {traversal, sizeof traversal, 0}}, &lender) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = lender, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 2}, &realm) != TA_TINYSCRIPT_OK)
        return 0;
    int passed = 0;
    atomics_frame frame;
    /* wait: [block, 4 (Int32Array words[1]), 4, 3, 50]; a Number reply is refused, "not-equal" answers. */
    if (!check(run_export(realm, (export_call){.name = "wait"}, &out) == TA_TINYSCRIPT_EFFECT &&
            read_atomics(out.message, "atomics.wait", &frame) && frame.count == 4 && frame.block == host->blocks[0].id &&
            frame.values[0] == 4 && frame.values[1] == 4 && frame.values[2] == 3 && frame.values[3] == 50 &&
            reply(realm, (ta_wire_reply){frame.id, {.kind = TA_WIRE_NUMBER, .number = 5}}) == TA_TINYSCRIPT_INVALID &&
            answer_text(realm, frame.id, "maybe") == TA_TINYSCRIPT_INVALID &&
            answer_text(realm, frame.id, "not-equal") == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
            "Atomics.wait asks the host, which answers \"not-equal\"; another reply is refused")) goto done;
    /* A thrown reply: this agent cannot suspend. */
    uint8_t thrown[32] = {0x83, 0x03, 0, 0xa1, 0x64, 'n', 'a', 'm', 'e', 0x69, 'T', 'y', 'p', 'e', 'E', 'r', 'r', 'o', 'r'};
    if (!check(run_export(realm, (export_call){.name = "wait"}, &out) == TA_TINYSCRIPT_EFFECT &&
            read_atomics(out.message, "atomics.wait", &frame) && frame.id < 24 && (thrown[2] = (uint8_t)frame.id, true) &&
            ta_tinyscript_reply(realm, (ta_bytes){thrown, 19}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && out.number == 10,
            "a thrown reply to atomics.wait is the TypeError of an agent that cannot suspend")) goto done;
    if (!check(run_export(realm, (export_call){.name = "notify"}, &out) == TA_TINYSCRIPT_EFFECT &&
            read_atomics(out.message, "atomics.notify", &frame) && frame.count == 2 && frame.values[0] == 4 && frame.values[1] == 2 &&
            answer_text(realm, frame.id, "ok") == TA_TINYSCRIPT_INVALID && ta_tinyscript_reply(realm, (ta_bytes){thrown, 19}) == TA_TINYSCRIPT_INVALID &&
            reply(realm, (ta_wire_reply){frame.id, {.kind = TA_WIRE_NUMBER, .number = 2}}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && out.number == 2,
            "Atomics.notify asks the host for up to count waiters and answers how many it woke")) goto done;
    /* waitAsync: the request carries the async request's id, the one before its own. */
    uint64_t async;
    if (!check(run_export(realm, (export_call){.name = "waitAsync"}, &out) == TA_TINYSCRIPT_EFFECT &&
            read_atomics(out.message, "atomics.waitAsync", &frame) && frame.count == 5 && frame.values[3] > 1e308 &&
            (async = (uint64_t)frame.values[4]) + 1 == frame.id && answer_text(realm, frame.id, "ok") == TA_TINYSCRIPT_INVALID &&
            answer_text(realm, frame.id, "async") == TA_TINYSCRIPT_OK && ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE &&
            out.number == 1 && ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK && answer_text(realm, async, "ok") == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run_jobs(realm) == TA_TINYSCRIPT_OK && ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK && run_export(realm, (export_call){.name = "answer"}, &out) == TA_TINYSCRIPT_DONE &&
            out.number == 0, "Atomics.waitAsync's promise is fulfilled by the host's later answer to its async request")) goto done;
    if (!check(ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK && run_export(realm, (export_call){.name = "waitAsync"}, &out) == TA_TINYSCRIPT_EFFECT &&
            read_atomics(out.message, "atomics.waitAsync", &frame) && (async = (uint64_t)frame.values[4], true) &&
            answer_text(realm, frame.id, "not-equal") == TA_TINYSCRIPT_OK && ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE &&
            out.number == 0 && ta_tinyscript_end_job(realm) == TA_TINYSCRIPT_OK && answer_text(realm, async, "ok") == TA_TINYSCRIPT_INVALID &&
            run_export(realm, (export_call){.name = "answer"}, &out) == TA_TINYSCRIPT_DONE && out.number == 21,
            "a \"not-equal\" answer to atomics.waitAsync drops its async request")) goto done;
    passed = 1;
done:
    passed = check(ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK && ta_tinyscript_engine_close(lender) == TA_TINYSCRIPT_OK &&
        host->released == host->created + host->opened, "closing the realm gives back the blocks Atomics used") && passed;
    free(storage);
    free(host);
    return passed;
}

/* One realm's run of count on a thread of its own. */
typedef struct {
    ta_tinyscript_session *realm;
    ta_tinyscript_status status;
    double result;
} counting_run;

static void *count_on_thread(void *argument)
{
    counting_run *run = argument;
    static const uint32_t arguments[] = {1, 0};
    ta_tinyscript_step out;
    run->status = run_export(run->realm, (export_call){.name = "count", .slots = arguments, .count = 2, .fuel = 1u << 30}, &out);
    run->result = out.number;
    return NULL;
}

enum { COUNTS_PER_THREAD = 20000 };

/* Two executors on two host threads, each running a realm of its own module, add to the same
 * block, which the host made, at once with Atomics.add: no addition is lost, and each realm's
 * close gives back the references it took. A block crosses into a realm as a value that names it. */
static int shared_threads(regions memory)
{
    regions second = memory;
    second.image = malloc(IMAGE_BYTES);
    second.module = malloc(MODULE_BYTES);
    const ta_tinyscript_program *modules[2] = {prepare_fixture(memory, "tests/atomics-requests.js"), NULL};
    if (second.image && second.module) modules[1] = prepare_fixture(second, "tests/atomics-requests.js");
    shared_host *host = calloc(1, sizeof *host);
    void *storage[2] = {malloc(RUN_BYTES), malloc(RUN_BYTES)}, *heaps[2] = {memory.frames, memory.other_frames};
    ta_tinyscript_engine *executors[2] = {NULL, NULL};
    counting_run runs[2] = {{0}};
    /* {"b": tag 42000 over [1]}: the block the host makes, holding a reference of its own. */
    static const uint8_t named[] = {0xa1, 0x61, 'b', 0xd9, 0xa4, 0x10, 0x81, 0x01};
    int passed = modules[0] && modules[1] && host && storage[0] && storage[1] &&
        shared_create(host, &(ta_tinyscript_shared_request){8, 8, 0}) != NULL;
    static uint8_t scratches[2][4096];
    for (int i = 0; passed && i < 2; ++i)
        passed = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {storage[i], RUN_BYTES, 0},
                .shared = {host, shared_create, shared_open, shared_release},
                .host_scratch = {scratches[i], sizeof scratches[i], 0}}, &executors[i]) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executors[i], .program = modules[i],
                .workspace = {heaps[i], RUN_BYTES, 0}, .slot_count = 2}, &runs[i].realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_cbor_slot(runs[i].realm, 1, (ta_bytes){named, sizeof named}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(runs[i].realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = COUNTS_PER_THREAD}) == TA_TINYSCRIPT_OK;
    pthread_t threads[2];
    int started[2] = {0, 0};
    for (int i = 0; passed && i < 2; ++i) started[i] = passed = pthread_create(&threads[i], NULL, count_on_thread, &runs[i]) == 0;
    for (int i = 0; i < 2; ++i)
        if (started[i]) pthread_join(threads[i], NULL);
    passed = check(passed && runs[0].status == TA_TINYSCRIPT_DONE && runs[1].status == TA_TINYSCRIPT_DONE &&
            host->words[0][0] == 2 * COUNTS_PER_THREAD && host->opened == 2 &&
            (runs[0].result == 2 * COUNTS_PER_THREAD || runs[1].result == 2 * COUNTS_PER_THREAD),
            "two realms on two threads add to one block with Atomics.add, and no addition is lost");
    for (int i = 0; i < 2; ++i) {
        if (runs[i].realm) ta_tinyscript_session_close(runs[i].realm);
        if (executors[i]) ta_tinyscript_engine_close(executors[i]);
        free(storage[i]);
    }
    passed = check(passed && host->released == host->created - 1 + host->opened && host->references[0] == 1,
        "closing both realms gives back every reference they took; the host's own stays") && passed;
    free(host);
    free(second.image);
    free(second.module);
    return passed;
}

/* A large active session (>= 2 KiB) caps its parked gap at 64 KiB instead of 1x live, and stays
 * parked without reallocating when swapped in and out across small calls. */
static int parked_headroom_cap(regions memory)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("parked-cap.js"), ta_text(
        "let rows = [];\n"
        "export function fill(n) {\n"
        "  rows = [];\n"
        "  for (let i = 0; i < n; ++i) rows.push({ id: 'ord-' + i, note: 'payload-' + i + '-value' });\n"
        "  return rows.length;\n"
        "}\n"
        "export function touch(i) { rows[i % rows.length].note = 'u-' + i; return rows.length; }\n"
        "export function noop() { return rows.length; }\n")});
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor = NULL;
    ta_tinyscript_session *big = NULL, *other = NULL;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 16u << 20, 0}, .slot_count = 1}, &big) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 16u << 20, 0}, .slot_count = 1}, &other) == TA_TINYSCRIPT_OK,
        "open two sessions for parked headroom cap")) return 0;
    ta_tinyscript_step out;
    const ta_tinyscript_value n = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 2000};
    bool ok = ta_tinyscript_write_slot(big, 0, &n) == TA_TINYSCRIPT_OK &&
        run_to_end(big, (slot_call){.name = "fill", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 2000;
    /* Swap to other so big parks with its capped headroom, then back to big and other so both are settled. */
    const ta_tinyscript_value one = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 1};
    ok = ok && ta_tinyscript_write_slot(other, 0, &one) == TA_TINYSCRIPT_OK &&
        run_to_end(other, (slot_call){.name = "fill", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        run_whole(big, "noop", &out) == TA_TINYSCRIPT_DONE &&
        run_whole(other, "noop", &out) == TA_TINYSCRIPT_DONE;
    size_t parked_bytes = count.bytes;
    /* Live data for 2,000 rows is ~600 KiB; with a 64 KiB cap (not 1x live), parked total stays well below 900 KiB. */
    ok = ok && parked_bytes < 900u * 1024u;
    /* Swapping in for a tiny update and parking again does not thrash allocations. */
    size_t allocs_before = count.allocations;
    for (int i = 0; ok && i < 4; ++i) {
        const ta_tinyscript_value arg = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = i};
        ok = ta_tinyscript_write_slot(big, 0, &arg) == TA_TINYSCRIPT_OK &&
            run_to_end(big, (slot_call){.name = "touch", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            run_whole(other, "noop", &out) == TA_TINYSCRIPT_DONE;
    }
    size_t moves = count.allocations - allocs_before;
    ta_tinyscript_session_close(big);
    ta_tinyscript_session_close(other);
    ta_tinyscript_engine_close(executor);
    return check(ok && moves == 0 && count.blocks == 0 && count.bytes == 0,
                 "a large parked session caps its gap at 64 KiB and does not thrash on small updates");
}

/* Flattened strings survive full linear GC, range-planned young GC, shared prefix slices, boxed
 * String objects, Map/record keys, and TypedArray/ArrayBuffer views without sharing data spans. */
static int flat_strings_gc(regions memory)
{
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("flat-strings.js"), ta_text(
        "let full = '', p1 = '', p2 = '', boxed = null, table = null, view = null;\n"
        "export function setup() {\n"
        "  full = 'order-' + 'alpha-' + 'beta-' + 'gamma';\n"
        "  p1 = full.slice(0, 6);\n"
        "  p2 = full.slice(0, 12);\n"
        "  boxed = new String(p2);\n"
        "  table = new Map([[p1, 10], [p2, 20], [full, 30]]);\n"
        "  view = new Uint8Array([3, 7, 11, 15, 19]);\n"
        "  return table.size + view.length;\n"
        "}\n"
        "export function append() {\n"
        "  full += '-delta';\n"
        "  return full.length;\n"
        "}\n"
        "export function check() {\n"
        "  const bufLen = view.buffer.byteLength;\n"
        "  const sum = table.get(p1) + table.get(p2) + table.get('order-alpha-beta-gamma');\n"
        "  return (p1 === 'order-' && p2 === 'order-alpha-' && boxed.valueOf() === 'order-alpha-' && "
        "          full === 'order-alpha-beta-gamma-delta' && bufLen === 5 && view[4] === 19 && sum === 60) ? 1 : 0;\n"
        "}\n"
        "export function noop() { return 0; }\n")});
    if (!module) return 0;
    heap_count count = {0};
    ta_tinyscript_engine *executor = NULL;
    ta_tinyscript_session *s0 = NULL, *s1 = NULL;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}}, &executor) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 1u << 20, 0}, .slot_count = 0}, &s0) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
            .workspace = {NULL, 1u << 20, 0}, .slot_count = 0}, &s1) == TA_TINYSCRIPT_OK,
        "open sessions for flat string GC")) return 0;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    /* Setup creates shared prefix slices + buffered concat; park pin-packs via linear GC (flattening
     * all strings into unshared bytes); append allocates a young string; next park runs young range-
     * planned GC over both pinned flat strings and young strings; explicit collect runs full GC again. */
    bool ok = run_whole(s0, "setup", &out) == TA_TINYSCRIPT_DONE && out.number == 8 &&
        run_whole(s1, "noop", &out) == TA_TINYSCRIPT_DONE &&
        run_whole(s0, "append", &out) == TA_TINYSCRIPT_DONE && out.number == 28 &&
        run_whole(s1, "noop", &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(s0, &gc) == TA_TINYSCRIPT_OK &&
        run_whole(s0, "check", &out) == TA_TINYSCRIPT_DONE && out.number == 1;
    ta_tinyscript_session_close(s0);
    ta_tinyscript_session_close(s1);
    ta_tinyscript_engine_close(executor);
    return check(ok && count.blocks == 0 && count.bytes == 0,
                 "flattened strings, shared prefixes, boxed strings, keys and TypedArray views survive linear and young GC");
}

#include "embedding/heap.inc"
