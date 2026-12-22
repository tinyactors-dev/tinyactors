/* Sessions and realms: script units, session variables, globals and retained records. */
#include "support.h"

/* Calls on the session that is current, twice in a row, leave it as it is: a swap to the current
 * session would park it, and the park's collection would move its heap under the executor's
 * caches. Session 0 leaves a gap in its heap (a park would pack it) and keeps an order; each entry
 * point is then called on it twice, and the order and a new run still read right, under the
 * sanitizers, before and after session 1 runs. */
static int current_session_calls(regions memory)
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
    ta_tinyscript_step out;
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
    for (int i = 0; i < 2; ++i) ta_tinyscript_session_close(realms[i]);
    return check(ok && count.blocks == 0, "calls on the current session, twice in a row, leave it as it is");
}

/* A session closed while it is current, after it ran on from a packed park: the blocks it took
 * since are listed by the executor, beside its tail, and closing it gives them back. Session 0 is
 * packed when session 1 runs, a string written into it moves its heap past the pinned block (its
 * tail), it is parked again (a young collection keeps that tail), and a second string takes blocks
 * once more before it is closed, still current. */
static int closed_while_current(regions memory)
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
    static uint8_t units[2 * 600];
    for (size_t i = 0; i < sizeof units; i += 2) { units[i] = 'x'; units[i + 1] = 0; }
    const ta_tinyscript_value id = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_step out;
    int ok = ta_tinyscript_write_slot(realms[0], 0, &id) == TA_TINYSCRIPT_OK &&
        run_to_end(realms[0], (slot_call){.name = "makeOrder", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realms[0], 1) == TA_TINYSCRIPT_OK;
    for (int round = 0; round < 3 && ok; ++round) {
        const ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, 200u * (unsigned)(round + 1)}};
        ok = ta_tinyscript_write_slot(realms[1], 0, &id) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realms[0], 0, &text) == TA_TINYSCRIPT_OK;
    }
    ta_tinyscript_session_close(realms[0]);
    ta_tinyscript_session_close(realms[1]);
    return check(ok && count.blocks == 0, "a session closed while current gives back the blocks it took since its park");
}

static int global_environment(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/global-object.js");
    ta_tinyscript_session *a, *b;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    return check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(a, &gc) == TA_TINYSCRIPT_OK &&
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
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("image-isolation.js"), {(const uint8_t *)source, sizeof source - 1}});
    uint8_t *prepared = malloc(MODULE_BYTES);
    if (!module || !prepared) return check(0, "image isolation: prepare");
    memcpy(prepared, memory.module, MODULE_BYTES);
    ta_tinyscript_session *a, *b;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    int ok = check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "patch"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_collect(a, &gc) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "patched"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(b, (export_call){.name = "pristine"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        memcmp(prepared, memory.module, MODULE_BYTES) == 0,
        "one realm's changes to the built-ins stay its own, and the image heap is not written");
    free(prepared);
    return ok;
}

/* The executor keeps the answers of reads whose chain is the image's (Array.prototype's includes,
 * String.prototype's at) across swaps between sessions of a program, while each sees the image as
 * built. Two sessions take turns: each reads, at the same sites, an inherited field of a prototype
 * of its own (the same literal layout and, in each heap, the same handle, with another value), and
 * two built-ins. Once session b patches Array.prototype.includes, b reads its own and a still reads
 * the built-in, whichever ran last. */
static int shared_answers(regions memory)
{
    static const char source[] =
        "const defaults = { currency: 'USD', tier: 'standard' };\n"
        "let order = null;\n"
        "function setup(tier) { order = Object.create(defaults); order.n = tier.length; defaults.tier = tier; return 0; }\n"
        "export function setupA() { return setup('a'); }\n"
        "export function setupB() { return setup('bbb'); }\n"
        "export function read() {\n"
        "    let sum = 0;\n"
        "    for (let i = 0; i < 20; ++i) {\n"
        "        sum += order.tier.length;\n"
        "        const found = [1, 2, 3].includes(2);\n"
        "        sum += found === true ? 10 : found === 'patched' ? 1000 : 0;\n"
        "        sum += 'ab'.at(0) === 'a' ? 100000 : 0;\n"
        "    }\n"
        "    return sum;\n"
        "}\n"
        "export function patch() { Array.prototype.includes = function () { return 'patched'; }; return 0; }\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("shared-answers.js"), {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return check(0, "shared answers: prepare");
    ta_tinyscript_session *a, *b;
    ta_tinyscript_step out;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    static const double A_CLEAN = 20 * (1 + 10 + 100000), B_CLEAN = 20 * (3 + 10 + 100000), B_PATCHED = 20 * (3 + 1000 + 100000);
    int ok = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = first, .slot_count = 0}, &a) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = second, .slot_count = 0}, &b) == TA_TINYSCRIPT_OK &&
        run_export(a, (export_call){.name = "setupA"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(b, (export_call){.name = "setupB"}, &out) == TA_TINYSCRIPT_DONE;
    for (int round = 0; round < 2 && ok; ++round)
        ok = run_export(a, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == A_CLEAN &&
            run_export(b, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == B_CLEAN;
    ok = ok && run_export(b, (export_call){.name = "patch"}, &out) == TA_TINYSCRIPT_DONE;
    for (int round = 0; round < 2 && ok; ++round)
        ok = run_export(b, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == B_PATCHED &&
            run_export(a, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == A_CLEAN;
    return check(ok, "sessions of a program share the image's answers, but not a session's own prototypes or patches");
}

/* A program closed with its last session, and another prepared where it was (prepare_source makes
 * each in the same memory): the executor keeps none of the first program's answers for the
 * second's. The two differ only in their data, so the same read sites (total's: it makes an array,
 * so the run loop runs it) find an inherited field of the image's prototype with another value,
 * and count in another slot of a literal layout (nine fields: a shaped record). */
static int program_at_same_address(regions memory)
{
    static const char *const sources[] = {
        "const base = { kind: 1, size: 1 };\n"
        "function total(order, line) { return order.kind + line.count + [0].indexOf(0); }\n"
        "export function read() {\n"
        "    const order = { __proto__: base, n: 1 };\n"
        "    const line = { price: 10, count: 2, a1: 0, a2: 0, a3: 0, a4: 0, a5: 0, a6: 0, a7: 0 };\n"
        "    let sum = 0;\n"
        "    for (let i = 0; i < 20; ++i) sum += total(order, line);\n"
        "    return sum;\n"
        "}\n",
        "const base = { kind: 5, size: 1 };\n"
        "function total(order, line) { return order.kind + line.count + [0].indexOf(0); }\n"
        "export function read() {\n"
        "    const order = { __proto__: base, n: 1 };\n"
        "    const line = { count: 2, price: 10, a1: 0, a2: 0, a3: 0, a4: 0, a5: 0, a6: 0, a7: 0 };\n"
        "    let sum = 0;\n"
        "    for (let i = 0; i < 20; ++i) sum += total(order, line);\n"
        "    return sum;\n"
        "}\n",
    };
    static const double expected[] = {20 * (1 + 2), 20 * (5 + 2)};
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    ta_tinyscript_step out;
    const ta_tinyscript_program *first = NULL;
    int ok = 1;
    for (int round = 0; round < 2 && ok; ++round) {
        const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("order.js"), ta_text(sources[round])});
        if (round == 0) first = program;
        ta_tinyscript_session *session = NULL;
        ok = program && program == first &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program, .workspace = workspace}, &session) == TA_TINYSCRIPT_OK &&
            run_export(session, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == expected[round];
        if (session) ta_tinyscript_session_close(session);
    }
    return check(ok, "a program prepared where a closed one was reads none of its answers");
}

/* A session that patched a built-in, reloaded on an executor where a clean session of its program
 * just ran: it reads its own method, not the answer the clean session left for the program's
 * sessions; and the clean session still reads the built-in. */
static int reloaded_patch(regions memory)
{
    static const char source[] =
        "export function read() { const found = [1, 2, 3].includes(2); return found === true ? 1 : found === 'patched' ? 2 : 0; }\n"
        "export function patch() { Array.prototype.includes = function () { return 'patched'; }; return 0; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("reloaded-patch.js"), ta_text(source)});
    static uint8_t blob[1 << 20];
    ta_tinyscript_buffer image = {blob, sizeof blob, 0};
    ta_tinyscript_session *patched = NULL, *clean = NULL, *back = NULL;
    ta_tinyscript_step out;
    ta_buffer first = {memory.frames, RUN_BYTES, 0}, second = {memory.other_frames, RUN_BYTES, 0};
    int ok = program && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program, .workspace = first}, &patched) == TA_TINYSCRIPT_OK &&
        run_export(patched, (export_call){.name = "patch"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_session_offload(patched, NULL, &image) == TA_TINYSCRIPT_OK;
    if (patched) ta_tinyscript_session_close(patched);
    ok = ok && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program, .workspace = second}, &clean) == TA_TINYSCRIPT_OK &&
        run_export(clean, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
        ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = executor(),
            .workspace = first, .image = {blob, image.length}}, &back, NULL) == TA_TINYSCRIPT_OK;
    for (int round = 0; round < 2 && ok; ++round)
        ok = run_export(back, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == 2 &&
            run_export(clean, (export_call){.name = "read"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1;
    if (back) ta_tinyscript_session_close(back);
    if (clean) ta_tinyscript_session_close(clean);
    return check(ok, "a reloaded session that patched a built-in reads its own, beside a clean one");
}

static bool program_imports(const ta_tinyscript_program *program, uint32_t intrinsic)
{
    for (uint32_t i = 0; i < program->import_count; ++i)
        if (program->imports[i] == intrinsic) return true;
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
        if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK,
            "compile plain JavaScript with and without layout facts")) return 0;
        ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
        ta_tinyscript_prepare_result module;
        ta_tinyscript_session *realm;
        ta_tinyscript_step out;
        if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
            program_imports(module.module, TA_INTRINSIC_SHAPE_READ) == (hints != 0) &&
            program_imports(module.module, TA_INTRINSIC_SHAPE_WRITE) == (hints != 0),
            "host layout facts specialize plain JavaScript")) return 0;
        if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
            run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
            "supplied layouts preserve prototype, receiver and descriptor behavior")) return 0;
    }
    fields[0] = fields[1];
    return check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_INVALID,
                 "reject duplicate fields in an embedding layout");
}

static int retained_session_records(regions memory, const char *build, const char *inspect)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/record-layouts.js");
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0};
    const uint32_t slot = 0;
    const ta_tinyscript_value count = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 256};
    return check(module && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, slot, &count) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = build, .slots = &slot, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(realm, slot) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = inspect, .slots = &slot, .count = 1}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
        "retained records share a layout while each keeps its own values and prototype after collection");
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 0}, &realm) == TA_TINYSCRIPT_OK &&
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    uint16_t units[32];
    ta_tinyscript_buffer text_storage = {(uint8_t *)units, sizeof units, 0};
    ta_tinyscript_value fixed = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {(const uint8_t *)u"fixed", 10}};
    ta_tinyscript_value value;
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module.module,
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
    ta_tinyscript_session_close(realm);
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

/* Code compiled at run time binds the program's session variables as the program's own code does
 * (d-eval-session-variables): it reads and writes them, a read-only one refuses a write, and the
 * same text in a program whose variables lie in other slots is compiled for that program. The realms'
 * heaps come from the executor's allocator: a session packed with no handles of its own takes its
 * first handle after a payload filled its main block (its string, its compiled function). */
static const ta_tinyscript_program *prepare_with_variables(uint8_t *image, uint8_t *module_storage,
                                                          const ta_tinyscript_compile_request *request)
{
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(request, &compiled) == TA_TINYSCRIPT_OK, "compile a program with session variables"))
        return NULL;
    ta_tinyscript_program_request prepare = {.image = {image, compiled.image.length}, .workspace = {module_storage, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare a program with session variables"))
        return NULL;
    return prepared.module;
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
    const ta_tinyscript_program *programs[2] = {
        prepare_with_variables(storage, storage + IMAGE_BYTES, &(ta_tinyscript_compile_request){
            .sources = &source, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
            .session_variables = first, .session_variable_count = 2}),
        prepare_with_variables(storage + IMAGE_BYTES + MODULE_BYTES, storage + 2 * IMAGE_BYTES + MODULE_BYTES,
            &(ta_tinyscript_compile_request){.sources = &source, .source_count = 1,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}, .session_variables = second, .session_variable_count = 1}),
    };
    int ok = programs[0] && programs[1];
    heap_count count = {0};
    ta_tinyscript_engine *executor = NULL;
    ok = ok && ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
        .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = 8u << 20}, &executor) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session *realms[2] = {NULL, NULL};
    for (int i = 0; i < 2 && ok; ++i)
        ok = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = programs[i],
            .workspace = {NULL, 16u << 20, 0},
            .slot_count = 2 - (uint32_t)i}, &realms[i]) == TA_TINYSCRIPT_OK;
    const ta_tinyscript_value three = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3};
    const ta_tinyscript_value ten = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 10};
    const ta_tinyscript_value hundred = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 100};
    ta_tinyscript_step out;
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
    for (int i = 0; i < 2; ++i) if (realms[i]) ta_tinyscript_session_close(realms[i]);
    free(storage);
    return ok;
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    bool good = ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
            .program = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK;
    if (!check(good && run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1,
               "a library body throws the realm's TypeError whatever a session variable of that name holds")) return 0;
    ta_tinyscript_session_close(realm);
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, image.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    ta_tinyscript_collection gc;
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module.module, .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        run_export(realm, (export_call){.name = "setup"}, &out) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 8 &&
        run_export(realm, (export_call){.name = "declare"}, &out) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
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
    ta_tinyscript_program_request prepare = {.image = {memory.image, image.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK, "prepare a script with a declare entry")) return 0;
    static uint8_t stored[4096], other_state[4096], name[8];
    ta_buffer state = {stored, sizeof stored, 0}, refused = {name, sizeof name, 0};
    ta_tinyscript_session_request open = {.engine = executor(), .program = module.module,
                                        .workspace = (ta_buffer){memory.frames, RUN_BYTES, 0}, .slot_count = 1};
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_session_open(&open, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "chart"}, &out) == TA_TINYSCRIPT_DONE &&
               run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
               ta_tinyscript_read_globals(realm, &state, &refused) == TA_TINYSCRIPT_OK,
               "read a session's globals as values")) return 0;
    ta_buffer short_state = {other_state, 1, 0};
    if (!check(ta_tinyscript_read_globals(realm, &short_state, &refused) == TA_TINYSCRIPT_LIMIT && short_state.length == state.length &&
               ta_tinyscript_read_globals(realm, &(ta_buffer){other_state, state.length, 0}, &refused) == TA_TINYSCRIPT_OK &&
               memcmp(other_state, stored, state.length) == 0 &&
               ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
               "a short globals buffer reports the length it needs, and that length is enough")) return 0;
    ta_bytes write = {stored, state.length};
    if (!check(ta_tinyscript_session_open(&open, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "chartDeclare"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_write_globals(realm, write) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "check"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0,
               "the declare entry and the stored values make the globals again, no statement run")) return 0;
    /* A declared function's name given a value: the value is state, and comes back over the function. */
    static uint8_t other[4096];
    state = (ta_buffer){stored, sizeof stored, 0};
    if (!check(ta_tinyscript_write_globals(realm, write) == TA_TINYSCRIPT_INVALID &&
               run_export(realm, (export_call){.name = "rename"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_globals(realm, &state, &refused) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "leak"}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_globals(realm, &(ta_buffer){other, sizeof other, 0}, &refused) == TA_TINYSCRIPT_UNSUPPORTED &&
               refused.length == 8 && memcmp(name, "callback", 8) == 0 &&
               ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
               "a global holding another function refuses the read with its name")) return 0;
    write = (ta_bytes){stored, state.length};
    return check(ta_tinyscript_session_open(&open, &realm) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "chartDeclare"}, &out) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_write_globals(realm, write) == TA_TINYSCRIPT_OK &&
                 run_export(realm, (export_call){.name = "renamed"}, &out) == TA_TINYSCRIPT_DONE && out.number == 7 &&
                 ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK,
                 "a value given to a declared function's name comes back over the function");
}

static int retained_realm(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/realm.ts");
    if (!module) return 0;
    ta_buffer workspace = {memory.frames, RUN_BYTES, 0}, scratch = {memory.other_frames, RUN_BYTES, 0}, empty = {0};
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    ta_tinyscript_value value, instant = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 7};
    ta_tinyscript_collection before, after;
    const uint32_t inputs[] = {0, 1};
    for (size_t i = 0; i < workspace.capacity; ++i) workspace.data[i] = 0xa5;
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = UINT32_MAX}, &realm) == TA_TINYSCRIPT_LIMIT && !realm &&
               ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = workspace, .slot_count = 4}, &realm) == TA_TINYSCRIPT_OK &&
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
               ta_tinyscript_collect(realm, &before) == TA_TINYSCRIPT_OK,
               "preserve a guest closure, map and action state through compaction")) return 0;
    ta_tinyscript_session *other;
    ta_tinyscript_value bad = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {NULL, 2}};
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = module, .workspace = scratch, .slot_count = 2}, &other) == TA_TINYSCRIPT_OK &&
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
               ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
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
               ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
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
               ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_read_exception(realm, &small, &thrown) == TA_TINYSCRIPT_LIMIT && small.length == 42 &&
               ta_tinyscript_read_exception(realm, &room, &thrown) == TA_TINYSCRIPT_OK &&
               ta_equal(thrown.name, (ta_bytes){(const uint8_t *)u"TypeError", 18}) &&
               ta_equal(thrown.message, (ta_bytes){(const uint8_t *)u"disconnected", 24}) &&
               ta_equal(thrown.file, ta_text("tests/realm.ts")) && thrown.line == 29 && thrown.column == 40,
               "an uncaught error reads as its name, message, file, line and column")) return 0;
    if (!check(run_export(realm, (export_call){.name = "failWithType"}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "inspectError", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 1,
               "error brand, message and realm prototypes survive compaction")) return 0;
    if (!check(run_export(realm, (export_call){.name = "failWithRecord"}, &out) == TA_TINYSCRIPT_THROWN &&
               ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_read_exception(realm, &room, &thrown) == TA_TINYSCRIPT_OK && room.length == 0 &&
               thrown.name.length == 0 && thrown.message.length == 0 && thrown.line == 22 && thrown.column == 36 &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_UNSUPPORTED &&
               ta_tinyscript_save_result(realm, 0) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "attempts", .slots = inputs, .count = 1}, &out) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(realm, &empty, &value) == TA_TINYSCRIPT_OK && value.number == 17 &&
               ta_tinyscript_write_slot(realm, 0, NULL) == TA_TINYSCRIPT_OK,
               "an uncaught value survives collection and can enter a later call by identity")) return 0;
    /* Compare both collections after the lazily materialized Error constructors have been used. */
    return check(ta_tinyscript_collect(realm, &before) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_write_slot(realm, 2, NULL) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_write_slot(realm, 3, NULL) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_collect(realm, &after) == TA_TINYSCRIPT_OK &&
                 after.live_handles < before.live_handles,
                 "clearing the final host roots reclaims the closure, payload and cycle");
}

/* A session in a caller's workspace parks only where that workspace has room. A loop 200 calls
 * deep, in the smallest workspace it runs in, leaves no room for its live frames, so a call on
 * another session of the engine answers INVALID, which no larger buffer fixes, and leaves the loop's
 * session running. */
static int unparkable_session(regions memory)
{
    static const char text[] =
        "function deep(n: number): number {\n"
        "  if (n === 0) { let s = 0; for (let i = 0; i < 100000; i++) s += i; return s; }\n"
        "  return deep(n - 1);\n"
        "}\n"
        "export function spin(): number { return deep(200); }\n"
        "export function one(): number { return 1; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("park.ts"), ta_text(text)});
    if (!check(program != NULL, "prepare the loop")) return 0;
    ta_tinyscript_session *other, *loop = NULL;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
                   .workspace = {memory.frames, RUN_BYTES, 0}}, &other) == TA_TINYSCRIPT_OK,
               "open a session with room")) return 0;
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    for (size_t capacity = 1024; capacity <= RUN_BYTES && status != TA_TINYSCRIPT_YIELD; capacity += 64) {
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
                .workspace = {memory.other_frames, capacity, 0}}, &loop) != TA_TINYSCRIPT_OK) continue;
        status = ta_tinyscript_call(loop, &(ta_tinyscript_call_request){.name = ta_text("spin")});
        if (status == TA_TINYSCRIPT_OK) status = ta_tinyscript_run(loop, 20000, &out);
        if (status != TA_TINYSCRIPT_YIELD) ta_tinyscript_session_close(loop);
    }
    if (!check(status == TA_TINYSCRIPT_YIELD, "the loop stops mid-call in the smallest workspace it runs in")) return 0;
    if (!check(ta_tinyscript_call(other, &(ta_tinyscript_call_request){.name = ta_text("one")}) == TA_TINYSCRIPT_INVALID,
               "a call whose session cannot park the running one is INVALID, not LIMIT")) return 0;
    while ((status = ta_tinyscript_run(loop, 1000000, &out)) == TA_TINYSCRIPT_YIELD) {}
    return check(status == TA_TINYSCRIPT_DONE && out.number == 4999950000.0 &&
                     ta_tinyscript_session_close(loop) == TA_TINYSCRIPT_OK &&
                     run_export(other, (export_call){.name = "one"}, &out) == TA_TINYSCRIPT_DONE && out.number == 1 &&
                     ta_tinyscript_session_close(other) == TA_TINYSCRIPT_OK,
                 "the running session goes on, and the other runs once it is closed");
}

#include "embedding/sessions.inc"
