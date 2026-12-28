/* The compiler: runtime compilation, library images, small workspaces, resumable compilation and image targets. */
#include "support.h"
#include "suspend.h"

/* A compile costs more fuel than a run of 1000 has: the first run pauses before the compile takes
 * its operands, taking no workspace, and ends spent; the next compiles anyway and ends spent too;
 * the program then finishes. A cache hit costs its key and pauses nothing. */
static int paced_compile(ta_tinyscript_session *realm, const heap_count *count)
{
    uint32_t slot = 0;
    ta_tinyscript_step out;
    ta_tinyscript_call_request call = {.name = ta_text("paced"), .slots = &slot, .argument_count = 1};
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

/* A function compiled at run time (tinyscript:compiler) is called, held while the session can reach
 * it, collected after its last reference, and compiled again from the executor's cache: a hit takes
 * no compile workspace from the allocator. With a ceiling below one entry, the collection that
 * releases the last reference evicts it (d-linked-images). */
static int runtime_compiler(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/compile-runtime.ts");
    if (!module) return 0;
    int passed = 1;
    for (unsigned round = 0; round < 2; ++round) {
        heap_count count = {0};
        ta_tinyscript_engine *executor;
        if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = round ? 1 : 4u << 20}, &executor) == TA_TINYSCRIPT_OK,
            "an executor with a compile cache")) return 0;
        ta_tinyscript_session *realm = NULL;
        ta_tinyscript_step out;
        ta_tinyscript_collection gc;
        const ta_tinyscript_value seed = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4};
        if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK, "a realm for compiled code")) return 0;
        size_t before = count.taken;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 42 &&
            count.taken - before > (1u << 20), "a function compiled at run time is called");
        size_t entry = count.blocks;
        before = count.taken;
        passed = passed && check(run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43 &&
            count.taken == before && count.blocks == entry, "the same source again is the cache's");
        passed = passed && check(ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
            count.blocks == entry, "a collection keeps the code a session still reaches");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "drop", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
            count.blocks < entry, "a collection after the last reference lets the code go: a number retains none");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "keepText", .slot = 0}, &out) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_collect(realm, &gc) == TA_TINYSCRIPT_OK &&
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
        ta_tinyscript_session *other = NULL;
        passed = passed && check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {NULL, RUN_BYTES, 0}, .slot_count = 1}, &other) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(other, 0, &seed) == TA_TINYSCRIPT_OK &&
            run_to_end(other, (slot_call){.name = "holds", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_session_close(other) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_INVALID,
            "an executor with a realm open is not closed");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
            "the refused close leaves the realm's compiled code");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "throwing", .slot = 0}, &out) == TA_TINYSCRIPT_THROWN &&
            run_to_end(realm, (slot_call){.name = "again", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 43,
            "after a run that ends with what compiled code threw, the next call runs the program's export");
        passed = passed && check(run_to_end(realm, (slot_call){.name = "stringify", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
            "a compiled library body that constructs prepares and reads the program's literal keys");
        if (!round) passed = passed && paced_compile(realm, &count);
        passed = passed && check(run_to_end(realm, (slot_call){.name = "huge", .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 5,
            "a source above 256 KiB compiles");
        /* UNSUPPORTED ends the realm: one such case a round. */
        passed = passed && check(run_to_end(realm, (slot_call){.name = "imports", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED,
            "a body a linked image cannot hold is UNSUPPORTED");
        ta_tinyscript_session_close(realm);
        passed = passed && check(ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK && count.blocks == 0 && count.bytes == 0,
            "closing the executor gives back its compile cache");
    }
    /* A cache whose next base passed its range's end (an image with no data at the end would put it
     * 8 past) refuses every compile; a compile there must not wrap the room left. Reaching the end
     * in a test would take some 500 MB of compiled literals, so the test moves it. */
    ta_tinyscript_engine *spent;
    heap_count spent_count = {0};
    ta_tinyscript_session *realm = NULL;
    ta_tinyscript_step out;
    passed = passed && check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&spent_count, counted_allocate, counted_release}, .compile_cache_bytes = 4u << 20}, &spent) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = spent, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4}) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_DONE, "an executor whose literal range is spent");
    if (passed) spent->linked->next_base = TA_LINKED_RANGE_END + 8;
    passed = passed && check(run_to_end(realm, (slot_call){.name = "spent", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED,
        "a compile past the end of the literal range is UNSUPPORTED");
    if (realm) ta_tinyscript_session_close(realm);
    if (passed) ta_tinyscript_engine_close(spent);
    realm = NULL;
    /* A limit no larger workspace lifts (a function past the calling convention's parameters) is
     * not compiled again in a larger one: the compile stops at its first full-size workspace. */
    ta_tinyscript_engine *wide;
    heap_count wide_count = {0};
    passed = passed && check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&wide_count, counted_allocate, counted_release}, .compile_cache_bytes = 4u << 20}, &wide) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = wide, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4}) == TA_TINYSCRIPT_OK,
        "an executor for a compile that meets a format limit");
    size_t before_wide = wide_count.taken;
    passed = passed && check(run_to_end(realm, (slot_call){.name = "wide", .slot = 0}, &out) == TA_TINYSCRIPT_LIMIT &&
        wide_count.taken - before_wide < (32u << 20), "a format limit stops the compile without a larger workspace");
    if (realm) ta_tinyscript_session_close(realm);
    if (passed) ta_tinyscript_engine_close(wide);
    realm = NULL;
    /* Without compile_cache_bytes an executor compiles nothing at run time. */
    ta_tinyscript_engine *plain;
    passed = passed && check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}}, &plain) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = plain, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_write_slot(realm, 0, &(ta_tinyscript_value){.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4}) == TA_TINYSCRIPT_OK &&
        run_to_end(realm, (slot_call){.name = "make", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED, "compiling at run time needs a compile cache");
    if (realm) ta_tinyscript_session_close(realm);
    return passed;
}

/* Built-ins reached through a computed key whose arguments convert in guest code run in the
 * built-ins' bytecode: with or without a compile cache, and compiling nothing at run time. */
static int computed_members(regions memory)
{
    const ta_tinyscript_program *module = prepare_fixture(memory, "tests/computed-members.ts");
    if (!module) return 0;
    const ta_tinyscript_value seed = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 4};
    static const char *const names[] = {"primitive", "concatenated", "searched", "padded", "fromCodes", "raw", "largest",
        "converted", "fixed", "split", "replaced", "flattened", "localized", "sliced"};
    int passed = 1;
    for (unsigned cached = 0; cached < 2; ++cached) {
        heap_count count = {0};
        ta_tinyscript_engine *executor;
        ta_tinyscript_session *realm = NULL;
        ta_tinyscript_step out;
        if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
                .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = cached ? 16u << 20 : 0}, &executor) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor, .program = module,
                .workspace = {memory.frames, RUN_BYTES, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_write_slot(realm, 0, &seed) == TA_TINYSCRIPT_OK, "a realm for computed members")) return 0;
        for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i)
            passed = passed && check(run_to_end(realm, (slot_call){.name = names[i], .slot = 0}, &out) == TA_TINYSCRIPT_DONE && out.number == 4,
                cached ? "a computed member converts its object arguments with a compile cache" : "a computed member converts its object arguments without a compile cache");
        passed = passed && check(count.taken == 0, "a computed member compiles nothing at run time");
        ta_tinyscript_session_close(realm);
        passed = passed && check(ta_tinyscript_engine_close(executor) == TA_TINYSCRIPT_OK, "the executor closes");
    }
    return passed;
}

static int small_compile_workspace(regions memory)
{
    static const uint8_t filename[] = "order.js", source[] = "export function total(): number { return 3; }";
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    static const char exhausted[] = "parser workspace exhausted";
    return check(ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
            .workspace = {memory.compilation, 8u << 10, 0}}, &compiled) == TA_TINYSCRIPT_LIMIT &&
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

/* A string literal past the room the image buffer leaves the data, here a JSON module's text, is a
 * LIMIT that names the buffer, never "not lowered yet: string"; the same program compiles with a
 * larger buffer. */
static int small_image_literal(regions memory)
{
    static char catalog[8192];
    size_t length = (size_t)snprintf(catalog, sizeof catalog, "{\"sku\":\"");
    for (unsigned i = 0; i < 3000; ++i) catalog[length++] = (char)('a' + i % 26);
    length += (size_t)snprintf(catalog + length, sizeof catalog - length, "\"}");
    static const char main_text[] =
        "import catalog from './catalog.json' with { type: 'json' };\n"
        "export function main() { return catalog.sku.length; }\n";
    static const uint8_t main_name[] = "orders.js", catalog_name[] = "catalog.json";
    ta_tinyscript_source inputs[] = {
        {{main_name, sizeof main_name - 1}, {(const uint8_t *)main_text, sizeof main_text - 1}},
        {{catalog_name, sizeof catalog_name - 1}, {(const uint8_t *)catalog, length}}};
    static const char full[] = "the image exceeds its output buffer";
    ta_tinyscript_compile_result small = {.image = {memory.image, 4096, 0}};
    ta_tinyscript_status status = ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = inputs, .source_count = 2,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}}, &small);
    if (!check(status == TA_TINYSCRIPT_LIMIT && small.diagnostic.message && strcmp(small.diagnostic.message, full) == 0,
            "a string literal past the image buffer is LIMIT, naming the buffer"))
        return 0;
    ta_tinyscript_compile_result large = {.image = {memory.image, IMAGE_BYTES, 0}};
    return check(ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = inputs, .source_count = 2,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}}, &large) == TA_TINYSCRIPT_OK,
        "the same program compiles with a larger image buffer");
}

/* A compile workspace too small for the parse is LIMIT, a retry with more room, not a parser that
 * failed. The grammar takes no room (the generated parser reads its static tables in place): 16 KiB's
 * half for the parser is too small for the parse itself, 32 KiB is enough. */
/* A compile whose workspace runs out while a function is lowered is a LIMIT, which a caller meets
 * with a larger workspace, never a refusal ("not lowered yet"), nor one that blames the image's
 * buffer, far larger than the image (once the workspace is big enough for that buffer to bound the
 * code and data, the image was blamed): every size from too small to enough. */
static int lowering_workspace(regions memory)
{
    static const char full[] = "the image exceeds its output buffer";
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
        if (!check(status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_LIMIT, "a lowering short of workspace is LIMIT, not a refusal") ||
            !check(status == TA_TINYSCRIPT_OK || (compiled.diagnostic.message && strcmp(compiled.diagnostic.message, full) != 0),
                "a lowering short of workspace names the workspace, not the image's buffer"))
            return 0;
        compiled_once = compiled_once || status == TA_TINYSCRIPT_OK;
    }
    return check(compiled_once, "the lowering sweep's largest workspace compiles");
}

/* A class whose bytecode emission outgrows the compile workspace is a LIMIT naming the workspace,
 * which a host meets with a larger one, never a refusal that blames the function's frame; the same
 * class compiles in a larger workspace and runs. */
static int emission_workspace(regions memory)
{
    static char text[1 << 16];
    static const uint8_t filename[] = "fields.ts";
    size_t length = (size_t)snprintf(text, sizeof text, "class Order {\n");
    for (unsigned field = 1; field <= 1000; ++field)
        length += (size_t)snprintf(text + length, sizeof text - length, "  #line%u = %u;\n", field, field);
    length += (size_t)snprintf(text + length, sizeof text - length,
        "  total(): number { return this.#line1 + this.#line1000; }\n}\n"
        "export function main(): number { return new Order().total(); }\n");
    static uint8_t image[1 << 20];
    ta_tinyscript_source input = {{filename, sizeof filename - 1}, {(const uint8_t *)text, length}};
    ta_tinyscript_compile_result small = {.image = {image, sizeof image, 0}};
    ta_tinyscript_status status = ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
        .workspace = {memory.compilation, 8u << 20, 0}}, &small);
    if (!check(status == TA_TINYSCRIPT_LIMIT && small.diagnostic.message &&
            strstr(small.diagnostic.message, "workspace") != NULL && strstr(small.diagnostic.message, "frame") == NULL,
            "register bytecode past the workspace is LIMIT, naming the workspace"))
        return 0;
    ta_tinyscript_compile_result large = {.image = {image, sizeof image, 0}};
    if (!check(ta_tinyscript_compile(&(ta_tinyscript_compile_request){.sources = &input, .source_count = 1,
            .workspace = {memory.compilation, COMPILE_BYTES, 0}}, &large) == TA_TINYSCRIPT_OK,
            "the class compiles in a larger workspace"))
        return 0;
    ta_tinyscript_program_request prepare = {.image = {large.image.data, large.image.length},
        .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_step out = {0};
    bool ok = check(ta_tinyscript_program_open(&prepare, &program, NULL) == TA_TINYSCRIPT_OK,
            "open the class compiled in a larger workspace") &&
        check(open_call(program, &(call_start){.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}},
                &session) == TA_TINYSCRIPT_OK, "call the class compiled in a larger workspace");
    if (ok) {
        ta_tinyscript_status run = TA_TINYSCRIPT_YIELD;
        while (run == TA_TINYSCRIPT_YIELD) run = ta_tinyscript_run(session, 1000000, &out);
        ok = check(run == TA_TINYSCRIPT_DONE && out.has_result && out.number == 1001,
            "the class compiled in a larger workspace returns its fields");
    }
    if (session) ta_tinyscript_session_close(session);
    if (program) ta_tinyscript_program_close(program);
    return ok;
}

/* A compile request's files (d-compile-rounds): an import reads them by name
 * and a name they do not hold is missing (a closed world). Here an extensionless TypeScript import
 * finds tax.js after tax.ts is missing, a package resolves through node_modules/ and its
 * package.json, a node: specifier is the file the request names so, and an import() of a module the
 * files lack rejects when it runs. A node: specifier the files lack is still refused. */
static int request_files(regions memory)
{
    static const char main_text[] =
        "import { rate } from './tax';\n"
        "import { format } from 'receipts';\n"
        "import { hostname } from 'node:os';\n"
        "export async function main(): Promise<string> {\n"
        "  let missing = 'loaded';\n"
        "  try { await import('./absent.js'); } catch (e) { missing = 'rejected'; }\n"
        "  return format(100 * rate) + ' ' + missing + ' ' + hostname();\n"
        "}\n";
    const ta_tinyscript_source sources[] = {{ta_text("main.ts"), ta_text(main_text)}};
    const ta_tinyscript_source files[] = {
        {ta_text("tax.js"), ta_text("export const rate = 0.25;")},
        {ta_text("node_modules/receipts/package.json"), ta_text("{\"name\": \"receipts\", \"type\": \"module\", \"exports\": \"./index.js\"}")},
        {ta_text("node_modules/receipts/index.js"), ta_text("export function format(n) { return n.toFixed(2) + ' EUR'; }")},
        {ta_text("node:os"), ta_text("export function hostname() { return 'till-3'; }")},
    };
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .files = files, .file_count = 3,
    };
    /* The async main links the promise driver: an image and module larger than the suite's buffers. */
    enum { FILES_IMAGE_BYTES = 1 << 20, FILES_MODULE_BYTES = 4 << 20 };
    static uint8_t image[FILES_IMAGE_BYTES], module[FILES_MODULE_BYTES];
    ta_tinyscript_compile_result compiled = {.image = {image, sizeof image, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_UNSUPPORTED && compiled.diagnostic.message &&
               strstr(compiled.diagnostic.message, "node: or URL specifier") != NULL,
               "a node: specifier the request's files lack is refused")) return 0;
    request.file_count = 4;
    compiled = (ta_tinyscript_compile_result){.image = {image, sizeof image, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile with the request's files")) return 0;
    ta_tinyscript_program_request prepare = {.image = {image, compiled.image.length}, .workspace = {module, sizeof module, 0}};
    ta_tinyscript_prepare_result prepared;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
                   .program = prepared.module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE, "run the program the files make")) return 0;
    uint8_t storage[256], text[64];
    ta_tinyscript_buffer buffer = {storage, sizeof storage, 0}, utf8 = {text, sizeof text, 0};
    ta_tinyscript_settled settled;
    int ok = check(ta_tinyscript_read_settled(realm, &buffer, &settled) == TA_TINYSCRIPT_OK &&
                   settled.state == TA_TINYSCRIPT_PROMISE_FULFILLED && settled.value.kind == TA_TINYSCRIPT_STRING_VALUE &&
                   ta_tinyscript_encode_utf8(settled.value.bytes, &utf8) == TA_TINYSCRIPT_OK &&
                   ta_equal((ta_bytes){utf8.data, utf8.length}, ta_text("25.00 EUR rejected till-3")),
                   "imports read the request's files, and a name they lack is missing");
    ta_tinyscript_session_close(realm);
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
    if (!check(ta_tinyscript_compile_begin(&start, &compilation) == TA_TINYSCRIPT_OK, "begin a compile that asks for its files"))
        return 0;
    ta_tinyscript_compile_result result = {.image = {asked, sizeof asked, 0}};
    ta_tinyscript_step outcome;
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
    ok = ok && check(ta_tinyscript_compile_begin(&small, &compilation) == TA_TINYSCRIPT_LIMIT && compilation == NULL,
                     "a discovery workspace too small to begin is a limit");
    if (!ok) return 0;
    /* A host error other than NotFoundError ends the compile with its message; an unknown id is refused. */
    static const uint8_t failed[] = {0x83,3,1,0xa2,0x64,'n','a','m','e',0x65,'E','r','r','o','r',
        0x67,'m','e','s','s','a','g','e',0x6c,'d','i','s','k',' ','o','f','f','l','i','n','e'};
    static const uint8_t unknown[] = {0x83,2,99,0x40};
    start.workspace.length = 0;
    result = (ta_tinyscript_compile_result){.image = {asked, sizeof asked, 0}};
    ok = check(ta_tinyscript_compile_begin(&start, &compilation) == TA_TINYSCRIPT_OK &&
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

/* An import() by a computed name loads a source the compile request names but nothing imports by
 * name, while the file a static import names comes from the host in a round: the request's sources
 * are modules a computed import() may load, whichever way the other files arrive. */
static int computed_import_rounds(regions memory)
{
    const ta_tinyscript_source sources[] = {
        {ta_text("index.js"), ta_text(
            "import { rate } from './rate.js';\n"
            "const name = ['./tax', 'js'].join('.');\n"
            "export async function main() { const loaded = await import(name); return loaded.tax * rate; }\n")},
        {ta_text("tax.js"), ta_text("export const tax = 2;")},
    };
    const ta_tinyscript_source files[] = {{ta_text("rate.js"), ta_text("export const rate = 7;")}};
    const file_table table = {files, 1};
    enum { ROUND_IMAGE_BYTES = 1 << 20, ROUND_MODULE_BYTES = 4 << 20, DISCOVERY_BYTES = 8 << 20, FRAME_BYTES = 128, MOST_REQUESTS = 8 };
    static uint8_t image[ROUND_IMAGE_BYTES], module[ROUND_MODULE_BYTES], discovery[DISCOVERY_BYTES];
    static uint8_t replies[MOST_REQUESTS][FRAME_BYTES];
    size_t lengths[MOST_REQUESTS];
    ta_tinyscript_compile_request request = {
        .sources = sources, .source_count = 2, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compilation *compilation;
    ta_tinyscript_compile_start start = {&request, {discovery, sizeof discovery, 0}};
    if (!check(ta_tinyscript_compile_begin(&start, &compilation) == TA_TINYSCRIPT_OK, "begin a compile with a computed import()"))
        return 0;
    ta_tinyscript_compile_result compiled = {.image = {image, sizeof image, 0}};
    ta_tinyscript_step step;
    ta_tinyscript_status status;
    uint32_t requests = 0, answered = 0;
    int ok = 1;
    while (ok && ((status = ta_tinyscript_compile_run(compilation, &compiled, &step)) == TA_TINYSCRIPT_NOTIFY ||
                  status == TA_TINYSCRIPT_WAITING)) {
        if (status == TA_TINYSCRIPT_WAITING) {
            for (; ok && answered < requests; ++answered)
                ok = check(ta_tinyscript_compile_reply(compilation, (ta_bytes){replies[answered], lengths[answered]}) == TA_TINYSCRIPT_OK,
                           "the compile takes its answer");
            continue;
        }
        ta_wire_frame frame;
        ta_buffer reply = {replies[requests], FRAME_BYTES, 0};
        ok = check(requests < MOST_REQUESTS && ta_wire_read_frame(step.message, &frame) &&
                   (lengths[requests] = source_reply(table, &frame, &reply)) != 0, "a source.read request is answered");
        ++requests;
    }
    ta_tinyscript_compile_close(compilation);
    if (!ok || !check(status == TA_TINYSCRIPT_DONE && requests >= 1, "the compile asks for the imported file and ends")) return 0;
    ta_tinyscript_program_request prepare = {.image = {image, compiled.image.length}, .workspace = {module, sizeof module, 0}};
    ta_tinyscript_prepare_result prepared;
    ta_tinyscript_session *realm;
    ta_tinyscript_step out;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
                   .program = prepared.module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK &&
               run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE, "run the program")) return 0;
    uint8_t storage[256];
    ta_tinyscript_buffer buffer = {storage, sizeof storage, 0};
    ta_tinyscript_settled settled;
    ok = check(ta_tinyscript_read_settled(realm, &buffer, &settled) == TA_TINYSCRIPT_OK &&
               settled.state == TA_TINYSCRIPT_PROMISE_FULFILLED && settled.value.kind == TA_TINYSCRIPT_NUMBER_VALUE &&
               settled.value.number == 14, "an import() by a computed name loads a source the request names");
    ta_tinyscript_session_close(realm);
    return ok;
}

static int literal_images(regions memory)
{
    /* Return the record so scalar replacement cannot erase the descriptor under test. */
    ta_tinyscript_source input = {ta_text("record.js"), ta_text(
        "export function main(){return {a:1,b:2,c:3};}")};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_WASM};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "compile record descriptor")) return 0;
    /* The module's listing: every body as the engine runs it and no register code, so prepare decodes
     * the WebAssembly this edits in place. */
    uint8_t *halves = memory.compilation;
    ta_tinyscript_buffer code = {halves, COMPILE_BYTES / 2, 0};
    ta_tinyscript_runtime_image_request listing = {{compiled.image.data, compiled.image.length},
        {halves + COMPILE_BYTES / 2, COMPILE_BYTES / 2, 0}, 1};
    if (!check(ta_tinyscript_runtime_image(&listing, &code) == TA_TINYSCRIPT_OK, "list the module")) return 0;
    ta_tinyscript_program_request prepare = {.image = {code.data, code.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    /* Edit specific WASM encodings in a known-good compiler-produced image. */
    ta_bytes section = ta_text("tinyscript.layouts");
    size_t fields = image_pattern(code, section) + section.length;
    static const uint8_t signature[] = {0x60, 4, 0x7f, 0x7e, 0x7e, 0x7e, 1, 0x7f};
    size_t type = image_pattern(code, (ta_bytes){signature, sizeof signature});
    /* Acyclic record construction keeps the ordinary descriptor and folded constant. */
    static const uint8_t first_value[] = {0x41, 0, 0x42};
    size_t ordinal = image_pattern(code, (ta_bytes){first_value, sizeof first_value});
    if (!check(fields + 6 <= code.length && type < code.length && ordinal < code.length &&
               code.data[fields] == 1 && code.data[fields + 1] == 1 &&
               code.data[fields + 2] == 3, "locate literal ABI and three named keys")) return 0;
    struct { size_t position; uint8_t byte; } invalid[] = {
        {type + 2, 0x7e}, {type + 5, 0x7c}, {type + 7, 0x7e},
        {fields, 2}, {fields + 2, 0}, {fields + 2, 33}, {fields + 2, 2},
        {fields + 4, code.data[fields + 3]}, {fields + 5, 127}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *at = code.data + invalid[i].position;
        uint8_t saved = *at;
        *at = invalid[i].byte;
        if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) != TA_TINYSCRIPT_OK, "reject malformed literal image")) return 0;
        *at = saved;
    }
    code.data[ordinal + 1] = 1;
    if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) == TA_TINYSCRIPT_OK, "prepare dynamic layout ordinal")) return 0;
    call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_session *state;
    ta_tinyscript_step outcome;
    /* A listing has no register code: it prepares, and does not run. */
    return check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 1000, &outcome) == TA_TINYSCRIPT_UNSUPPORTED &&
                 ta_tinyscript_session_close(state) == TA_TINYSCRIPT_OK, "a listing does not run");
}

/* Both WASM and TSM sections start after their eight-byte header. Return a custom section's
 * payload after its name, so the checks below cannot accidentally find a name in executable data. */
static ta_bytes merge_section(ta_bytes image, uint8_t kind, ta_bytes name)
{
    ta_input input = {image, 8, false};
    while (!input.failed && input.position < image.length) {
        uint8_t found = ta_byte(&input);
        uint32_t length = ta_unsigned(&input);
        ta_input section = {ta_slice(&input, length), 0, false};
        if (input.failed) break;
        if (found != kind || (!kind && !ta_equal(ta_read_name(&section), name))) continue;
        return ta_slice(&section, section.bytes.length - section.position);
    }
    return (ta_bytes){0};
}

static int merge_inspection(regions memory)
{
    /* The runtime has a dead function before a retained one, plus its own type, table and global
     * indices. The guest's indirect call, direct call and global read must all be unrelocated for
     * inspection. Its first body has two local groups; the second encodes zero with a padded LEB. */
    static const uint8_t runtime[] = {0, 'a', 's', 'm', 1, 0, 0, 0,
        1, 9, 2, 0x60, 0, 1, 0x7c, 0x60, 1, 0x7e, 0,
        3, 3, 2, 0, 0,
        4, 4, 1, 0x70, 0, 1,
        5, 3, 1, 0, 1,
        13, 3, 1, 0, 1,
        6, 6, 1, 0x7f, 0, 0x41, 7, 0x0b,
        7, 29, 3, 6, 'm', 'e', 'm', 'o', 'r', 'y', 2, 0,
        9, 'e', 'x', 'c', 'e', 'p', 't', 'i', 'o', 'n', 4, 0,
        4, 'h', 'o', 's', 't', 0, 1,
        10, 25, 2, 11, 0, 0x44, 0, 0, 0, 0, 0, 0, 0x22, 0x40, 0x0b,
        11, 0, 0x44, 0, 0, 0, 0, 0, 0, 0x14, 0x40, 0x0b};
    static const uint8_t guest[] = {0, 'a', 's', 'm', 1, 0, 0, 0,
        0, 22, 17, 't', 'i', 'n', 'y', 's', 'c', 'r', 'i', 'p', 't', '.', 'e', 'n', 'g', 'i', 'n', 'e', 1, 0, 0, 0,
        1, 9, 2, 0x60, 0, 1, 0x7c, 0x60, 1, 0x7e, 0,
        2, 46, 2, 10, 't', 'i', 'n', 'y', 's', 'c', 'r', 'i', 'p', 't', 6, 'm', 'e', 'm', 'o', 'r', 'y', 2, 0, 1,
        10, 't', 'i', 'n', 'y', 's', 'c', 'r', 'i', 'p', 't', 9, 'e', 'x', 'c', 'e', 'p', 't', 'i', 'o', 'n', 4, 0, 1,
        3, 3, 2, 0, 0,
        4, 4, 1, 0x70, 0, 1,
        6, 13, 1, 0x7c, 0, 0x44, 0, 0, 0, 0, 0, 0, 0xf0, 0x3f, 0x0b,
        7, 8, 1, 4, 'm', 'a', 'i', 'n', 0, 1,
        9, 7, 1, 0, 0x41, 0, 0x0b, 1, 0,
        10, 32, 2, 15, 2, 1, 0x7c, 2, 0x7f, 0x44, 0, 0, 0, 0, 0, 0x80, 0x44, 0x40, 0x0b,
        14, 0x80, 0, 0x41, 0, 0x11, 0, 0, 0x23, 0, 0xa0, 0x10, 0, 0xa0, 0x0b,
        0, 18, 15, 't', 'i', 'n', 'y', 's', 'c', 'r', 'i', 'p', 't', '.', 'd', 'a', 't', 'a', 1, 0};
    ta_tinyscript_program_request request = {.image = {guest, sizeof guest},
        .workspace = {memory.module, MODULE_BYTES, 0}, .inspection = 1};
    ta_tinyscript_program *original = NULL, *program = NULL;
    ta_buffer expected = {memory.frames, RUN_BYTES, 0}, listing = {memory.other_frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_program_open(&request, &original, NULL) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_disassemble(original, &expected) == TA_TINYSCRIPT_OK,
               "the relocation fixture is independently valid guest WebAssembly")) return 0;
    ta_tinyscript_merge_request merge = {{runtime, sizeof runtime}, {guest, sizeof guest},
        {memory.compilation, COMPILE_BYTES, 0}};
    ta_buffer counted = {0};
    if (!check(ta_tinyscript_merge(&merge, &counted) == TA_TINYSCRIPT_LIMIT && counted.length <= IMAGE_BYTES,
               "count merged metadata, relocations and executable bodies without output storage")) return 0;
    ta_buffer output = {memory.image, counted.length, 0};
    if (!check(ta_tinyscript_merge(&merge, &output) == TA_TINYSCRIPT_OK && output.length == counted.length,
               "the exact counted capacity holds a guest whose index spaces move past the runtime")) return 0;
    ta_bytes binary = {output.data, output.length};
    ta_bytes metadata = merge_section(binary, 0, ta_text("tinyscript.metadata"));
    ta_bytes relocations = merge_section(binary, 0, ta_text("tinyscript.relocations"));
    static const uint8_t header[] = {'T', 'S', 'M', 0, 1, 0, 0, 0};
    if (!check(metadata.length >= sizeof header && relocations.length &&
               ta_equal((ta_bytes){metadata.data, sizeof header}, (ta_bytes){header, sizeof header}) &&
               !merge_section(binary, 0, ta_text("tinyscript.module")).data &&
               !merge_section(metadata, 10, (ta_bytes){0}).data,
               "merge retains versioned metadata and outer relocations, never a second executable")) return 0;
    static const uint8_t locals[] = {2, 5, 2, 1, 0x7c, 2, 0x7f, 2, 0x80, 0};
    ta_bytes declarations = merge_section(metadata, 14, (ta_bytes){0});
    if (!check(ta_equal(declarations, (ta_bytes){locals, sizeof locals}),
               "kind 14 is a ULEB body count and length-prefixed locals, including zero groups")) return 0;
    ta_input before = {{guest, sizeof guest}, 8, false}, after = {metadata, 8, false};
    while (!before.failed && before.position < before.bytes.length) {
        uint8_t kind = ta_byte(&before), retained = ta_byte(&after);
        uint32_t length = ta_unsigned(&before), kept = ta_unsigned(&after);
        ta_bytes bytes = ta_slice(&before, length), copy = ta_slice(&after, kept);
        if (!check(!before.failed && !after.failed && retained == (kind == 10 ? 14 : kind) &&
                   (kind == 10 || ta_equal(bytes, copy)),
                   "metadata preserves guest declarations and TinyScript custom sections in order")) return 0;
    }
    if (!check(after.position == metadata.length, "metadata contains no extra sections")) return 0;
    heap_count count = {0};
    for (uint32_t storage = 0; storage < 2; ++storage) {
        request = (ta_tinyscript_program_request){.image = metadata,
            .workspace = storage ? (ta_buffer){0} : (ta_buffer){memory.compiler, COMPILE_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}};
        bool good = ta_tinyscript_program_open(&request, &program, NULL) == TA_TINYSCRIPT_OK &&
            program->engine_image && program->function_count == original->function_count &&
            program->import_count == original->import_count && program->functions[0].local_count == 3 &&
            !program->functions[1].local_count;
        for (uint32_t index = 0; good && index < program->function_count; ++index)
            good = !program->functions[index].instructions && !program->functions[index].count;
        ta_tinyscript_program_close(program);
        request.inspection = 1;
        good = good && ta_tinyscript_program_open(&request, &program, NULL) == TA_TINYSCRIPT_INVALID && !program &&
            !count.blocks && !count.bytes;
        if (!check(good, "runtime opens bare metadata, but inspection refuses it in both storage modes")) return 0;
        request.image = binary;
        listing.length = 0;
        good = ta_tinyscript_program_open(&request, &program, NULL) == TA_TINYSCRIPT_OK &&
            program->function_count == original->function_count && program->type_count == original->type_count &&
            program->global_count == original->global_count && program->table_count == original->table_count &&
            ta_find_export(program, ta_text("main")) == &program->functions[1] &&
            ta_tinyscript_disassemble(program, &listing) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){expected.data, expected.length}, (ta_bytes){listing.data, listing.length});
        ta_tinyscript_program_close(program);
        if (!check(good && !count.blocks && !count.bytes,
                   "full merged inspection restores guest bodies and function, type, table and global indices")) return 0;
    }
    request = (ta_tinyscript_program_request){.image = binary,
        .workspace = {memory.compiler, COMPILE_BYTES, 0}, .inspection = 1};
    ta_tinyscript_program_request short_request = request;
    short_request.workspace.capacity = sizeof(ta_tinyscript_module);
    if (!check(ta_tinyscript_program_open(&short_request, &program, NULL) == TA_TINYSCRIPT_LIMIT && !program,
               "merged inspection refuses a short workspace without publishing a program")) return 0;
    ta_input code = {merge_section(binary, 10, (ta_bytes){0}), 0, false};
    if (!check(ta_unsigned(&code) == 3, "merge removes the dead runtime body and retains two guest bodies")) return 0;
    uint32_t length = ta_unsigned(&code);
    (void)ta_slice(&code, length); /* The retained runtime function. */
    length = ta_unsigned(&code);
    ta_bytes body = ta_slice(&code, length);
    if (!check(!code.failed && body.length == 15 && body.data[5] == TA_OP_F64_CONST,
               "locate the real executable guest body outside metadata")) return 0;
    uint8_t *constant = output.data + (body.data - output.data) + 11;
    *constant = 0; constant[1] = 0x45; /* f64.const 41 becomes f64.const 42. */
    bool changed = ta_tinyscript_program_open(&request, &program, NULL) == TA_TINYSCRIPT_OK &&
        program->functions[0].instructions[0].opcode == TA_OP_F64_CONST &&
        program->functions[0].instructions[0].number == 42;
    ta_tinyscript_program_close(program);
    *constant = 0x80; constant[1] = 0x44;
    if (!check(changed, "a valid executable-only constant mutation changes merged inspection")) return 0;
    struct { const uint8_t *byte; uint8_t value; bool bare; } damage[] = {
        {metadata.data, 'X', true}, {metadata.data + 4, 2, true},
        {metadata.data - ta_text("tinyscript.metadata").length, 'x', false},
        {declarations.data, 1, true}, {declarations.data + 1, 4, true}, {declarations.data + 2, 127, true},
        {relocations.data, 255, false},
        {relocations.data - ta_text("tinyscript.relocations").length, 'x', false},
        {code.bytes.data, 2, false}, {body.data + 5, 255, false}
    };
    for (uint32_t storage = 0; storage < 2; ++storage) {
        request.workspace = storage ? (ta_buffer){0} : (ta_buffer){memory.compiler, COMPILE_BYTES, 0};
        request.allocator = (ta_tinyscript_allocator){&count, counted_allocate, counted_release};
        for (size_t index = 0; index < sizeof damage / sizeof damage[0]; ++index) {
            uint8_t *byte = output.data + (damage[index].byte - output.data);
            uint8_t saved = *byte;
            *byte = damage[index].value;
            ta_tinyscript_diagnostic diagnostic = {0};
            ta_tinyscript_status status = ta_tinyscript_program_open(&request, &program, &diagnostic);
            bool refused = status == TA_TINYSCRIPT_INVALID && !program && diagnostic.message && !count.blocks && !count.bytes;
            ta_tinyscript_program_close(program);
            if (refused && damage[index].bare) {
                request.image = metadata;
                request.inspection = 0;
                status = ta_tinyscript_program_open(&request, &program, &diagnostic);
                refused = status == TA_TINYSCRIPT_INVALID && !program && diagnostic.message && !count.blocks && !count.bytes;
                ta_tinyscript_program_close(program);
                request.image = binary;
                request.inspection = 1;
            }
            *byte = saved;
            if (!refused) fprintf(stderr, "embedding: merged damage %zu, storage %u: status %u\n", index, storage, status);
            if (!check(refused, "damaged or missing metadata, locals, relocations and executable bodies fail inspection cleanly")) return 0;
        }
    }
    return 1;
}

/* A short output reports the exact merged length; short scratch reports 0, since no output helps. */
static int merge_limits(regions memory)
{
    if (!merge_inspection(memory)) return 0;
    static const uint8_t runtime[] = {0, 'a', 's', 'm', 1, 0, 0, 0,
        5, 3, 1, 0, 1,                                  /* memory: one, of one page */
        7, 10, 1, 6, 'm', 'e', 'm', 'o', 'r', 'y', 2, 0}; /* export "memory", memory 0 */
    static const uint8_t module[] = {0, 'a', 's', 'm', 1, 0, 0, 0,
        2, 22, 1, 10, 't', 'i', 'n', 'y', 's', 'c', 'r', 'i', 'p', 't', 6, 'm', 'e', 'm', 'o', 'r', 'y', 2, 0, 1};
    uint8_t *scratch = memory.compilation, *merged = memory.image;
    ta_tinyscript_merge_request request = {{runtime, sizeof runtime}, {module, sizeof module}, {scratch, 1 << 20, 0}};
    ta_tinyscript_buffer short_output = {merged, 1, 0};
    if (!check(ta_tinyscript_merge(&request, &short_output) == TA_TINYSCRIPT_LIMIT &&
                   short_output.length > sizeof runtime + sizeof module,
               "a short merge output reports the length it needs")) return 0;
    ta_tinyscript_buffer output = {merged, short_output.length, 0};
    if (!check(ta_tinyscript_merge(&request, &output) == TA_TINYSCRIPT_OK && output.length == short_output.length &&
                   merge_section((ta_bytes){merged, output.length}, 0, ta_text("tinyscript.metadata")).data &&
                   !merge_section((ta_bytes){merged, output.length}, 0, ta_text("tinyscript.module")).data,
               "the merged module fits in the length LIMIT reported")) return 0;
    output = (ta_buffer){NULL, 0, 7};
    if (!check(ta_tinyscript_merge(&request, &output) == TA_TINYSCRIPT_LIMIT && output.length == short_output.length,
               "a merge count-only call reports the same exact output length")) return 0;
    request.scratch.capacity = 16;
    output = (ta_tinyscript_buffer){merged, IMAGE_BYTES, 7};
    return check(ta_tinyscript_merge(&request, &output) == TA_TINYSCRIPT_LIMIT && output.length == 0,
                 "a short merge scratch is LIMIT with length 0");
}

static ta_bytes backend_fixture(void)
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
        "}\n"
        "export function guarded(n: number): number {\n"
        "  let s = 0;\n"
        "  try { s += total(n) * total(n + 1) - total(s); } catch { s = -1; }\n"
        "  try { s += total(n) * total(n + 2) - total(s); } catch { s = -2; }\n"
        "  try { s += total(n) * total(n + 3) - total(s); } catch { s = -3; }\n"
        "  try { s += total(n) * total(n + 4) - total(s); } catch { s = -4; }\n"
        "  try { s += total(n) * total(n + 5) - total(s); } catch { s = -5; }\n"
        "  try { s += total(n) * total(n + 6) - total(s); } catch { s = -6; }\n"
        "  try { s += total(n) * total(n + 7) - total(s); } catch { s = -7; }\n"
        "  try { s += total(n) * total(n + 8) - total(s); } catch { s = -8; }\n"
        "  try { s += total(n) * total(n + 9) - total(s); } catch { s = -9; }\n"
        "  try { s += total(n) * total(n + 10) - total(s); } catch { s = -10; }\n"
        "  try { s += total(n) * total(n + 11) - total(s); } catch { s = -11; }\n"
        "  try { s += total(n) * total(n + 12) - total(s); } catch { s = -12; }\n"
        "  try { s += total(n) * total(n + 13) - total(s); } catch { s = -13; }\n"
        "  try { s += total(n) * total(n + 14) - total(s); } catch { s = -14; }\n"
        "  try { s += total(n) * total(n + 15) - total(s); } catch { s = -15; }\n"
        "  try { s += total(n) * total(n + 16) - total(s); } catch { s = -16; }\n"
        "  try { s += total(n) * total(n + 17) - total(s); } catch { s = -17; }\n"
        "  try { s += total(n) * total(n + 18) - total(s); } catch { s = -18; }\n"
        "  return s;\n"
        "}\n";
    return ta_text(code_text);
}

/* Deliberately refuse the old 32x workspace without actually allocating hundreds of MiB. */
static void *metadata_allocate(void *context, size_t size, size_t alignment)
{
    return size <= 8u * 1024u * 1024u ? counted_allocate(context, size, alignment) : NULL;
}

static int large_owned_metadata(ta_bytes image)
{
    enum { padding_bytes = 5 * 1024 * 1024 };
    ta_buffer padded = {malloc(image.length + padding_bytes + 32), image.length + padding_bytes + 32, 0};
    if (!check(padded.data != NULL, "allocate large metadata image fixture")) return 0;
    ta_writer writer = {&padded, false};
    ta_write(&writer, image);
    ta_write_byte(&writer, 0);
    ta_write_unsigned(&writer, padding_bytes + 1);
    ta_write_byte(&writer, 0); /* An unnamed custom section, ignored by the metadata decoder. */
    ta_zero(padded.data + padded.length, padding_bytes);
    padded.length += padding_bytes;
    heap_count count = {0};
    ta_tinyscript_program_request request = {.image = {padded.data, padded.length},
        .allocator = {&count, metadata_allocate, counted_release}};
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_status status = ta_tinyscript_program_open(&request, &program, NULL);
    bool good = !writer.failed && status == TA_TINYSCRIPT_OK && count.allocations == 1 &&
        count.bytes == padded.length + 262144 && program->engine_image;
    for (uint32_t i = 0; good && i < program->function_count; ++i)
        good = !program->functions[i].instructions && !program->functions[i].bc;
    ta_tinyscript_program_close(program);
    request.inspection = 1;
    status = ta_tinyscript_program_open(&request, &program, NULL);
    good = good && status == TA_TINYSCRIPT_LIMIT && !program && !count.blocks && !count.bytes;
    ta_tinyscript_program_close(program);
    free(padded.data);
    return check(good && !count.blocks && !count.bytes,
        "large metadata opens and closes within its budget, while inspection keeps its larger workspace");
}

static int dual_backend_targets(regions memory)
{
    ta_tinyscript_source input = {ta_text("orders-target.ts"), backend_fixture()};
    ta_tinyscript_compile_request bad = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = 99u};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&bad, &compiled) == TA_TINYSCRIPT_INVALID, "refuse unknown compile target")) return 0;

    /* Backend B imports the runtime's memory and runs only in a WebAssembly engine. The same
     * program's result (55) is exercised there by wasm-host/ladder/22-backend-target.ts. */
    ta_tinyscript_compile_request wasm_req = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_WASM};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&wasm_req, &compiled) == TA_TINYSCRIPT_OK, "compile wasm target")) return 0;
    if (!check(image_pattern(compiled.image, ta_text("tinyscript.bc")) == compiled.image.length &&
               image_pattern(compiled.image, ta_text("tinyscript.bc-positions")) == compiled.image.length &&
               image_pattern(compiled.image, ta_text("tinyscript.interpreted")) == compiled.image.length,
               "wasm target has no bytecode or interpreted fallback")) return 0;
    ta_tinyscript_program_request prepare = {.image = {compiled.image.data, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK &&
               prepared.module->engine_image && !prepared.module->native_image && !prepared.module->bc_records.data,
               "open raw wasm engine metadata without interpreter code")) return 0;
    uint32_t function_count = prepared.module->function_count;
    if (!check(function_count > prepared.module->import_count, "engine metadata declares guest functions")) return 0;
    for (uint32_t i = prepared.module->import_count; i < function_count; ++i)
        if (!check(!prepared.module->functions[i].instructions && !prepared.module->functions[i].count &&
                   !prepared.module->functions[i].bc, "raw engine metadata does not prepare guest instructions")) return 0;
    uint8_t *halves = memory.compilation;
    ta_tinyscript_buffer converted = {halves, COMPILE_BYTES / 2, 0};
    ta_tinyscript_runtime_image_request conversion = {{compiled.image.data, compiled.image.length},
        {halves + COMPILE_BYTES / 2, COMPILE_BYTES / 2, 0}, 0};
    prepare.image = (ta_tinyscript_bytes){converted.data, 0};
    for (uint32_t mode = 0; mode < 2; ++mode) {
        conversion.listing = mode;
        ta_tinyscript_buffer short_image = {halves, 1, 0};
        if (!check(ta_tinyscript_runtime_image(&conversion, &short_image) == TA_TINYSCRIPT_LIMIT && short_image.length > 1,
                   "a short image buffer reports the length it needs")) return 0;
        ta_tinyscript_runtime_image_request cramped = conversion;
        cramped.scratch.capacity = 16;
        converted = (ta_tinyscript_buffer){halves, COMPILE_BYTES / 2, 7};
        if (!check(ta_tinyscript_runtime_image(&cramped, &converted) == TA_TINYSCRIPT_LIMIT && converted.length == 0,
                   "a short conversion scratch is LIMIT with length 0")) return 0;
        converted.capacity = short_image.length;
        if (!check(ta_tinyscript_runtime_image(&conversion, &converted) == TA_TINYSCRIPT_OK && converted.length == short_image.length,
                   "convert the wasm module in the length LIMIT reported")) return 0;
        if (!check((image_pattern(converted, ta_text("tinyscript.engine")) < converted.length) == (mode == 0),
                   "only listing conversion removes the engine metadata marker")) return 0;
        prepare.image.length = converted.length;
        if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK &&
                   prepared.module->function_count == function_count && prepared.module->engine_image == (mode == 0) &&
                   !prepared.module->bc_records.data, "open converted metadata or listing with unchanged function indices")) return 0;
        for (uint32_t i = prepared.module->import_count; i < function_count; ++i) {
            const ta_prepared_function *function = &prepared.module->functions[i];
            if (!check(!function->bc && (mode ? function->instructions != NULL && function->count > 0 :
                       function->instructions == NULL && function->count == 0),
                       "only listing conversion decodes actual guest instructions")) return 0;
        }
    }
    ta_tinyscript_buffer listing = {memory.other_frames, 1, 0};
    size_t needed;
    if (!check(ta_tinyscript_disassemble(prepared.module, &listing) == TA_TINYSCRIPT_LIMIT && listing.length > 1 &&
               listing.length <= RUN_BYTES, "a short listing buffer reports the length it needs")) return 0;
    needed = listing.length;
    listing = (ta_tinyscript_buffer){memory.other_frames, needed, 0};
    if (!check(ta_tinyscript_disassemble(prepared.module, &listing) == TA_TINYSCRIPT_OK && listing.length == needed,
               "the listing fits in the length LIMIT reported")) return 0;
    if (!check(image_pattern(listing, ta_text("  f64.add")) < listing.length &&
                 image_pattern(listing, ta_text("  local.get ")) < listing.length &&
                 image_pattern(listing, ta_text("  call ")) < listing.length &&
                 image_pattern(listing, ta_text("  registers=")) == listing.length,
                 "the wasm listing contains arithmetic, local reads and calls, not just function names")) return 0;

    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "reopen the original metadata beside its inspection")) return 0;
    const ta_tinyscript_program *metadata = prepared.module;
    ta_tinyscript_program_request inspect = {.image = prepare.image,
        .workspace = {halves + COMPILE_BYTES / 2, COMPILE_BYTES / 2, 0}, .inspection = 7};
    ta_tinyscript_program *inspected = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    if (!check(ta_tinyscript_program_open(&inspect, &inspected, &diagnostic) == TA_TINYSCRIPT_OK && inspected->engine_image &&
               inspected->dispatch_bypass == metadata->dispatch_bypass &&
               inspected->dispatch_hook_count == metadata->dispatch_hook_count &&
               inspected->plain_native_dispatch == metadata->plain_native_dispatch,
               "direct inspection retains validated engine dispatch metadata")) return 0;
    uint32_t original_calls = 0;
    for (uint32_t i = inspected->import_count; i < inspected->function_count; ++i) {
        const ta_prepared_function *function = &inspected->functions[i];
        if (!check(function->instructions && function->count && !metadata->functions[i].instructions &&
                   !metadata->functions[i].count, "inspection never mutates an already opened metadata program")) return 0;
        for (uint32_t j = 0; j < function->count; ++j)
            if (function->instructions[j].opcode == TA_OP_CALL) {
                if (!check(function->instructions[j].argument < inspected->function_count,
                           "inspection keeps original call targets")) return 0;
                ++original_calls;
            }
    }
    if (!check(original_calls > 0, "inspection retains the program's original calls")) return 0;
    ta_tinyscript_buffer direct = {memory.frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_disassemble(inspected, &direct) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){listing.data, listing.length}, (ta_bytes){direct.data, direct.length}),
               "original-body inspection matches the public listing converter byte for byte")) return 0;
    if (!check(ta_tinyscript_disassemble(inspected, &direct) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){listing.data, listing.length}, (ta_bytes){direct.data, direct.length}),
               "repeated disassembly leaves the immutable inspection unchanged")) return 0;

    heap_count count = {0};
    ta_tinyscript_program_request owned = {.image = prepare.image,
        .allocator = {&count, counted_allocate, counted_release}};
    for (uint32_t mode = 0; mode < 2; ++mode) {
        owned.inspection = mode ? UINT32_MAX : 0;
        ta_tinyscript_program *program = NULL;
        ta_tinyscript_status status = ta_tinyscript_program_open(&owned, &program, &diagnostic);
        bool good = status == TA_TINYSCRIPT_OK && count.blocks == 1 && program->engine_image &&
            program->dispatch_bypass == metadata->dispatch_bypass &&
            program->dispatch_hook_count == metadata->dispatch_hook_count &&
            program->plain_native_dispatch == metadata->plain_native_dispatch;
        for (uint32_t i = metadata->import_count; good && i < metadata->function_count; ++i)
            good = mode ? program->functions[i].instructions && program->functions[i].count :
                !program->functions[i].instructions && !program->functions[i].count;
        if (good && mode)
            good = ta_tinyscript_disassemble(program, &direct) == TA_TINYSCRIPT_OK &&
                ta_equal((ta_bytes){listing.data, listing.length}, (ta_bytes){direct.data, direct.length});
        ta_tinyscript_program_close(program);
        if (!check(good && !count.blocks && !count.bytes,
                   "allocator loading honors metadata or inspection and close releases its storage")) return 0;
    }
    if (!large_owned_metadata(prepare.image)) return 0;

    ta_tinyscript_program_request cramped = inspect;
    cramped.workspace.capacity = sizeof(ta_tinyscript_module);
    if (!check(ta_tinyscript_program_open(&cramped, &inspected, &diagnostic) == TA_TINYSCRIPT_LIMIT && !inspected,
               "direct inspection refuses a short workspace without publishing a program")) return 0;
    uint8_t *opcode = compiled.image.data + (metadata->bodies[0].data - compiled.image.data);
    uint8_t saved = *opcode;
    *opcode = 0xff;
    ta_tinyscript_status invalid = ta_tinyscript_program_open(&inspect, &inspected, &diagnostic);
    bool refused = invalid == TA_TINYSCRIPT_INVALID && !inspected && diagnostic.message;
    bool metadata_only = ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK;
    ta_tinyscript_program *program = NULL;
    invalid = ta_tinyscript_program_open(&owned, &program, &diagnostic);
    bool owned_refused = invalid == TA_TINYSCRIPT_INVALID && !program && !count.blocks && !count.bytes;
    owned.inspection = 0;
    bool owned_metadata = ta_tinyscript_program_open(&owned, &program, NULL) == TA_TINYSCRIPT_OK;
    ta_tinyscript_program_close(program);
    *opcode = saved;
    if (!check(refused && metadata_only && owned_refused && owned_metadata && !count.blocks && !count.bytes,
               "both storage modes validate malformed bodies only for inspection and release failed allocations")) return 0;

    input = (ta_tinyscript_source){ta_text("recursive-invoices.ts"), ta_text(
        "export function leaf(n:number):number{return n+1;}"
        "export function hot(n:number):number{return leaf(n)+leaf(n+1);}"
        "export function recur(n:number):number{return n?1+recur(n-1):0;}"
        "export function tail(n:number,total:number):number{return n?tail(n-1,total+1):total;}"
        "export function invoke(n:number):number{return recur(n)+1;}"
        "export function pending(n:number):number{return n?1+handoff(n-1):0;}"
        "export function handoff(n:number):number{return forward(n);}"
        "export function mixed(n:number):number{if(!n)return 0;return n%2?1+mixed(n-1):mixed(n-1);}"
        "export function forward(n:number):number{return pending(n);}"
        "export function invoice(n:number):number{if(!n)return 1;"
        "const operand={valueOf(){return invoice(n-1);}};return +operand+1;}")};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&wasm_req, &compiled) == TA_TINYSCRIPT_OK,
               "compile selective recursive activations")) return 0;
    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "load synchronous recursive engine metadata")) return 0;
    static const char *const names[] = {"leaf", "hot", "recur", "tail", "invoke", "pending", "handoff", "mixed", "forward", "invoice"};
    for (uint32_t index = 0; index < sizeof names / sizeof names[0]; ++index) {
        const ta_prepared_function *function = ta_find_export(prepared.module, ta_text(names[index]));
        if (!check(function != NULL && !function->bc &&
                   function->continuation != TA_CONTINUATION_COMPILED,
                   "synchronous recursion and tail-only bridges use no saved continuation frames")) return 0;
    }
    inspect.image = prepare.image;
    if (!check(ta_tinyscript_program_open(&inspect, &inspected, &diagnostic) == TA_TINYSCRIPT_OK,
               "inspect selective recursive bodies")) return 0;
    static const char *const transfers[] = {"tail", "handoff", "mixed", "forward"};
    for (uint32_t index = 0; index < sizeof transfers / sizeof transfers[0]; ++index) {
        const ta_prepared_function *function = ta_find_export(inspected, ta_text(transfers[index]));
        bool tail = false;
        for (uint32_t operation = 0; operation < function->count; ++operation)
            tail |= function->instructions[operation].opcode == TA_OP_RETURN_CALL;
        if (!check(tail, "synchronous recursive and bridging bodies retain genuine engine tail transfers")) return 0;
    }
    for (uint32_t index = inspected->import_count; index < inspected->function_count; ++index) {
        const ta_prepared_function *function = &inspected->functions[index];
        const ta_prepared_function *retained = &prepared.module->functions[index];
        if (!check(function->frame_width == retained->frame_width &&
                   function->suspended_width == retained->suspended_width &&
                   function->continuation == retained->continuation &&
                   function->continuation != TA_CONTINUATION_COMPILED,
                   "inspection and metadata agree that every synchronous definition has no saved continuation")) return 0;
    }
    bool coercion_saved = false, coercion_found = false;
    for (uint32_t index = 0; index < prepared.module->import_count; ++index) {
        const ta_prepared_function *function = &prepared.module->functions[index];
        if (!function->coercion) continue;
        coercion_found = true;
        const ta_prepared_function *adapter = &prepared.module->functions[function->coercion - 1];
        coercion_saved |= adapter->continuation == TA_CONTINUATION_COMPILED;
    }
    if (!check(coercion_found && !coercion_saved, "synchronous coercion adapters use the engine stack, not saved frames")) return 0;
    if (!check(prepared.module->dispatch &&
               prepared.module->functions[prepared.module->dispatch - 1].continuation != TA_CONTINUATION_COMPILED,
               "synchronous dispatch uses the engine stack, not a saved callback tail chain")) return 0;

    input = (ta_tinyscript_source){ta_text("suspended-invoices.ts"), ta_text(
        "export async function settle(n:number):Promise<number>{return await Promise.resolve(n+1);}"
        "function* quotes(n:number){yield n;return n+1;}"
        "export function quote(n:number):unknown{return quotes(n).next().value;}")};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&wasm_req, &compiled) == TA_TINYSCRIPT_OK,
               "compile actual async and generator continuations with parameters")) return 0;
    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "load actual async and generator continuation metadata")) return 0;
    const ta_prepared_function *wrapper = ta_find_export(prepared.module, ta_text("settle"));
    if (!check(wrapper && !wrapper->bc && wrapper->continuation != TA_CONTINUATION_COMPILED,
               "the exported wrapper returns the promise without a saved frame")) return 0;
    const ta_prepared_function *generator = NULL, *async_body = NULL;
    for (uint32_t index = prepared.module->import_count; index < prepared.module->function_count; ++index) {
        const ta_prepared_function *function = &prepared.module->functions[index];
        if (function->callable_kind == TA_JS_GENERATOR) generator = function;
        if (function != wrapper && function->callable_kind == TA_JS_ASYNC) async_body = function;
    }
    const ta_prepared_function *suspended[] = {async_body, generator};
    for (uint32_t index = 0; index < sizeof suspended / sizeof suspended[0]; ++index) {
        const ta_prepared_function *function = suspended[index];
        if (!check(function && !function->bc && function->type->count &&
                   function->continuation == TA_CONTINUATION_COMPILED &&
                   function->frame_width == function->suspended_width &&
                   function->frame_width >= TA_SUSPEND_HEADER + function->type->count,
                   "only actual async and generator bodies retain their parameters in saved frames")) return 0;
    }

    size_t continuation_at = image_pattern(compiled.image, ta_text("tinyscript.continuations")) +
        ta_text("tinyscript.continuations").length;
    if (!check(continuation_at < compiled.image.length && compiled.image.data[continuation_at] == 3,
               "compiled continuation metadata uses only version 3")) return 0;
    ta_input records = {{compiled.image.data, compiled.image.length}, continuation_at + 1, false};
    (void)ta_unsigned(&records); /* The continuation table slot. */
    uint32_t entries = ta_unsigned(&records);
    size_t width_at = 0, width_end = 0;
    uint32_t parameter_count = 0;
    for (uint32_t index = 0; index < entries && !records.failed; ++index) {
        uint32_t function = ta_unsigned(&records);
        size_t start = records.position;
        (void)ta_unsigned(&records);
        if (function == (uint32_t)(generator - prepared.module->functions)) {
            width_at = start;
            width_end = records.position;
            parameter_count = generator->type->count;
            break;
        }
    }
    if (!check(!records.failed && width_at && width_end - width_at <= 5,
               "negative ABI checks select the actual generator's saved parameter frame")) return 0;
    static const uint8_t incompatible[] = {0, 1, 2, 4, 255};
    for (uint32_t storage = 0; storage < 2; ++storage) {
        for (uint32_t inspection = 0; inspection < 2; ++inspection) {
            ta_tinyscript_program_request damaged = prepare;
            damaged.inspection = inspection;
            if (storage) {
                damaged.workspace = (ta_buffer){0};
                damaged.allocator = (ta_tinyscript_allocator){&count, counted_allocate, counted_release};
            }
            for (size_t index = 0; index < sizeof incompatible; ++index) {
                compiled.image.data[continuation_at] = incompatible[index];
                ta_tinyscript_program *unpublished = NULL;
                ta_tinyscript_status status = ta_tinyscript_program_open(&damaged, &unpublished, &diagnostic);
                compiled.image.data[continuation_at] = 3;
                if (!check(status == TA_TINYSCRIPT_INVALID && !unpublished && diagnostic.message &&
                           strcmp(diagnostic.message, "incompatible tinyscript.continuations version: expected 3; recompile the program") == 0 &&
                           !count.blocks && !count.bytes,
                           "incompatible continuation versions fail loading with a durable diagnostic, not a published program")) return 0;
            }
            uint8_t original[5]; /* A uint32_t LEB128 occupies at most five bytes. */
            uint32_t narrow = TA_SUSPEND_HEADER + parameter_count - 1u;
            for (size_t index = width_at; index < width_end; ++index) {
                original[index - width_at] = compiled.image.data[index];
                compiled.image.data[index] = (uint8_t)((narrow & 127u) | (index + 1 < width_end ? 128u : 0u));
                narrow >>= 7;
            }
            ta_tinyscript_program *unpublished = NULL;
            ta_tinyscript_status status = ta_tinyscript_program_open(&damaged, &unpublished, &diagnostic);
            ta_copy(compiled.image.data + width_at, original, width_end - width_at);
            if (!check(status == TA_TINYSCRIPT_INVALID && !unpublished && diagnostic.message &&
                       strcmp(diagnostic.message, "invalid compiled continuation frame width") == 0 &&
                       !count.blocks && !count.bytes,
                       "a saved frame missing its last parameter slot is refused before publication")) return 0;
        }
    }
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "restored version 3 continuation metadata loads")) return 0;

    input = (ta_tinyscript_source){ta_text("synchronous-invoice.ts"),
        ta_text("export function main():number{return 42;}")};
    compiled = (ta_tinyscript_compile_result){.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&wasm_req, &compiled) == TA_TINYSCRIPT_OK &&
               image_pattern(compiled.image, ta_text("tinyscript.continuations")) == compiled.image.length,
               "synchronous WASM omits continuation metadata")) return 0;
    size_t shadow_at = image_pattern(compiled.image, ta_text("tinyscript.shadow")) +
        ta_text("tinyscript.shadow").length;
    if (!check(shadow_at < compiled.image.length && compiled.image.data[shadow_at] == 3,
               "synchronous WASM still carries mandatory version 3 shadow metadata")) return 0;
    prepare.image = (ta_bytes){compiled.image.data, compiled.image.length};
    for (uint32_t storage = 0; storage < 2; ++storage) {
        for (uint32_t inspection = 0; inspection < 2; ++inspection) {
            ta_tinyscript_program_request damaged = prepare;
            damaged.inspection = inspection;
            if (storage) {
                damaged.workspace = (ta_buffer){0};
                damaged.allocator = (ta_tinyscript_allocator){&count, counted_allocate, counted_release};
            }
            for (size_t index = 0; index < sizeof incompatible; ++index) {
                compiled.image.data[shadow_at] = incompatible[index];
                ta_tinyscript_program *unpublished = NULL;
                ta_tinyscript_status status = ta_tinyscript_program_open(&damaged, &unpublished, &diagnostic);
                compiled.image.data[shadow_at] = 3;
                if (!check(status == TA_TINYSCRIPT_INVALID && !unpublished && diagnostic.message &&
                           strcmp(diagnostic.message, "incompatible tinyscript.shadow version: expected 3; recompile the program") == 0 &&
                           !count.blocks && !count.bytes,
                           "incompatible shadow versions refuse even synchronous WASM before publication")) return 0;
            }
        }
    }
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "restored version 3 synchronous shadow metadata loads")) return 0;
    return 1;
}

typedef struct {
    uint8_t code, arity;
    ta_binary64 left, right, result;
    bool trap, check_result;
} native_scalar_test;

/* Load an actual scalar record rather than relying on the JS compiler's smaller scalar subset.
 * The module supplies an exported numeric entry; its replacement body goes through the loader. */
static int native_scalar_case(regions memory, ta_tinyscript_module *module, const native_scalar_test *test)
{
    ta_prepared_function *function = &ta_preparing_functions(module)[ta_find_export(module, ta_text("main")) - module->functions];
    uint32_t index = (uint32_t)(function - module->functions) - module->import_count;
    uint32_t roots = function->local_count + 1u;
    ta_buffer bytes = {memory.compilation, 4096, 0};
    ta_writer writer = {&bytes, false};
    const uint32_t header[] = {1, index, roots, 2, 2, 0, 0, 0, roots, 0};
    for (size_t k = 0; k < sizeof header / sizeof *header; ++k) ta_write_unsigned(&writer, header[k]);
    ta_write_double(&writer, test->left.number);
    ta_write_double(&writer, test->right.number);
    ta_bc_op ops[] = {
        {.opcode = TA_BC_SCALAR, .cost = 3, .dst = (uint8_t)roots, .a = (uint8_t)roots,
         .b = (uint8_t)(roots + 1u), .c = test->code, .aux = test->arity},
        {.opcode = TA_BC_RETURN, .cost = 1, .dst = (uint8_t)roots, .a = 1}
    };
    size_t ops_at = bytes.length;
    for (size_t k = 0; k < sizeof ops / sizeof *ops; ++k) {
        const ta_bc_op *op = &ops[k];
        ta_write_byte(&writer, op->opcode); ta_write_byte(&writer, op->cost);
        ta_write_byte(&writer, op->dst); ta_write_byte(&writer, op->a);
        ta_write_byte(&writer, op->b); ta_write_byte(&writer, op->c);
        ta_write_byte(&writer, (uint8_t)op->aux); ta_write_byte(&writer, 0);
    }
    function->bc = NULL;
    module->bc_records = (ta_bytes){bytes.data, bytes.length};
    ta_arena arena = {.data = (uint8_t *)memory.compilation + 4096, .capacity = COMPILE_BYTES - 4096};
    if (test->code == TA_OP_I64_AND) {
        const struct { uint8_t offset, value; } invalid[] = {
            {1, 0}, {2, (uint8_t)(roots + 2u)}, {3, (uint8_t)(roots + 2u)},
            {4, (uint8_t)(roots + 2u)}, {6, 1}
        };
        for (size_t k = 0; k < sizeof invalid / sizeof *invalid; ++k) {
            uint8_t *at = bytes.data + ops_at + invalid[k].offset;
            uint8_t saved = *at;
            *at = invalid[k].value;
            ta_tinyscript_status rejected = ta_load_bc_section(module, &arena, 0);
            *at = saved;
            arena.used = 0;
            if (!check(rejected == TA_TINYSCRIPT_INVALID,
                       "mask rejects zero cost, invalid registers and wrong arity")) return 0;
        }
    }
    ta_tinyscript_status loaded = ta_load_bc_section(module, &arena, 0);
    if (!test->arity) return check(loaded == TA_TINYSCRIPT_INVALID, "non-scalar opcode refused");
    if (!check(!writer.failed && loaded == TA_TINYSCRIPT_OK, "full native scalar set loads")) return 0;
    const uint64_t budgets[] = {1, 2, 3, 4, 64};
    for (size_t k = 0; k < sizeof budgets / sizeof *budgets; ++k) {
        /* Both source registers may also be the destination, including raw f32/i64 lanes. */
        ta_bc_op *loaded_ops = (ta_bc_op *)(void *)function->bc;
        loaded_ops[0].dst = loaded_ops[1].dst = (uint8_t)(roots + (k & 1u));
        ta_tinyscript_session *session = NULL;
        call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
        if (!check(open_call(module, &call, &session) == TA_TINYSCRIPT_OK, "open scalar call")) return 0;
        session->executor->session.input = ta_text("order-7");
        if (module->memory_writable) session->executor->session.workspace_end[-TA_PAGE_BYTES] = 0x42;
        ta_tinyscript_step out = {0};
        ta_tinyscript_status status;
        uint64_t spent = 0;
        do {
            status = ta_tinyscript_run(session, budgets[k], &out);
            if (!check(out.instructions <= budgets[k], "scalar fuel stays bounded")) return 0;
            spent += out.instructions;
        } while (status == TA_TINYSCRIPT_YIELD);
        bool ok = status == (test->trap ? TA_TINYSCRIPT_TRAP : TA_TINYSCRIPT_DONE) &&
            (!test->check_result || test->trap || session->executor->session.result_bits == test->result.bits) &&
            spent == (test->trap ? 3u : 4u);
        if (!ok) fprintf(stderr, "scalar opcode %u, fuel %llu, status %u, bits %llx expected %llx, spent %llu\n",
            test->code, (unsigned long long)budgets[k], status,
            (unsigned long long)session->executor->session.result_bits, (unsigned long long)test->result.bits,
            (unsigned long long)spent);
        ta_tinyscript_session_close(session);
        if (!check(ok, "native scalar result, trap and fuel")) return 0;
    }
    if (test->code == TA_OP_I64_AND) {
        /* Masking must not absorb the next instruction, even a trap. Stop exactly between
         * them, including a zero-fuel resume, and observe the trap at its own position. */
        ta_bc_op *loaded_ops = (ta_bc_op *)(void *)function->bc;
        loaded_ops[1] = (ta_bc_op){.opcode = TA_BC_TRAP, .cost = 1};
        ta_tinyscript_session *session = NULL;
        call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
        if (!check(open_call(module, &call, &session) == TA_TINYSCRIPT_OK, "open mask before trap")) return 0;
        ta_tinyscript_step out = {0};
        bool ok = ta_tinyscript_run(session, 3, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 3;
        ta_tinyscript_executor *state = session->executor;
        ok = ok && ta_frame_top(state)->position == 1 &&
            (!test->check_result || ta_frame_top(state)->locals[loaded_ops[0].dst].bits == test->result.bits) &&
            ta_tinyscript_run(session, 0, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 0 &&
            ta_frame_top(state)->position == 1 &&
            ta_tinyscript_run(session, 1, &out) == TA_TINYSCRIPT_TRAP && out.instructions == 1 &&
            ta_frame_top(state)->position == 2;
        ta_tinyscript_session_close(session);
        if (!check(ok, "mask preserves the following trap's position and fuel boundary")) return 0;
    }
    return 1;
}

typedef struct {
    uint32_t def_index, root_count, const_count, op_count, arg_count, dropped;
    const double *constants;
    const ta_bc_op *ops;
    const uint8_t *args;
} multi_entry_spec;

static void multi_write_entry(ta_writer *writer, const multi_entry_spec *entry)
{
    const uint32_t header[] = {entry->def_index, entry->root_count, entry->const_count, entry->op_count,
        entry->arg_count, 0, 0, entry->root_count, entry->dropped};
    for (size_t k = 0; k < sizeof header / sizeof *header; ++k) ta_write_unsigned(writer, header[k]);
    for (uint32_t k = 0; k < entry->const_count; ++k) ta_write_double(writer, entry->constants[k]);
    for (uint32_t k = 0; k < entry->op_count; ++k) {
        const ta_bc_op *op = &entry->ops[k];
        ta_write_byte(writer, op->opcode); ta_write_byte(writer, op->cost);
        ta_write_byte(writer, op->dst); ta_write_byte(writer, op->a);
        ta_write_byte(writer, op->b); ta_write_byte(writer, op->c);
        ta_write_byte(writer, (uint8_t)op->aux); ta_write_byte(writer, (uint8_t)(op->aux >> 8));
    }
    for (uint32_t k = 0; k < entry->arg_count; ++k) ta_write_byte(writer, entry->args[k]);
}

typedef struct {
    ta_tinyscript_module *module;
    ta_prepared_function *callee, *main;
    ta_arena *arena;
} multi_load_state;

static ta_tinyscript_status multi_load(multi_load_state *state, const multi_entry_spec *entries, uint32_t count)
{
    uint8_t storage[1024];
    ta_buffer bytes = {storage, sizeof storage, 0};
    ta_writer writer = {&bytes, false};
    ta_write_unsigned(&writer, count);
    for (uint32_t k = 0; k < count; ++k) multi_write_entry(&writer, &entries[k]);
    if (writer.failed) return TA_TINYSCRIPT_INVALID;
    state->callee->bc = NULL;
    state->main->bc = NULL;
    state->arena->used = 0;
    state->module->bc_records = (ta_bytes){bytes.data, bytes.length};
    ta_tinyscript_status loaded = ta_load_bc_section(state->module, state->arena, 0);
    state->module->bc_records = (ta_bytes){0};
    return loaded;
}

/* A private multi-result entry returns its lanes through return_multi and a call_guest_multi caller
 * binds them; ordinary calls to it, mixed returns, wrong arity, bounds and exported/tabled/start
 * targets are refused. */
static int native_multi_return(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("multi.ts"),
        ta_text("function result(a: number, b: number): void { if (a < 0) throw new Error('neg'); }\n"
                "export function main(): number { result(1, 2); return 0; }\n")});
    if (!program) return 0;
    ta_tinyscript_module *module = (ta_tinyscript_module *)(void *)program;
    const ta_prepared_function *main = ta_find_export(module, ta_text("main"));
    if (!check(main != NULL, "the multi-result probe exports main")) return 0;
    uint32_t main_index = (uint32_t)(main - module->functions), callee_index = 0;
    ta_prepared_function *callee = NULL;
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        ta_prepared_function *fn = &ta_preparing_functions(module)[i];
        if (i == main_index) continue;
        if (fn->type->count == 2 && fn->type->result == TA_VOID && fn->name.length == 0) {
            callee = fn;
            callee_index = i;
            break;
        }
    }
    if (!check(callee != NULL, "the multi-result probe has an unexported void two-argument helper")) return 0;
    ta_prepared_function *main_fn = &ta_preparing_functions(module)[main_index];
    const uint32_t callee_def = callee_index - module->import_count, main_def = main_index - module->import_count;
    const double constants[] = {1.0, 2.0};
    const uint8_t args[] = {4, 5, 8, 9};
    const ta_bc_op callee_ops[] = {
        {.opcode = TA_BC_F64_ADD, .cost = 4, .dst = 2, .a = 0, .b = 1},
        {.opcode = TA_BC_F64_MUL, .cost = 4, .dst = 3, .a = 0, .b = 1},
        {.opcode = TA_BC_RETURN_MULTI, .cost = 3, .dst = 2, .a = 2},
    };
    const ta_bc_op main_ops[] = {
        {.opcode = TA_BC_CALL_GUEST_MULTI, .cost = 6, .dst = 2, .a = 0, .b = 0, .c = 2, .aux = (uint16_t)callee_index},
        {.opcode = TA_BC_F64_ADD, .cost = 4, .dst = 6, .a = 4, .b = 5},
        {.opcode = TA_BC_RETURN, .cost = 1, .dst = 6, .a = 1},
    };
    multi_entry_spec entries[] = {
        {.def_index = callee_def, .root_count = 8, .const_count = 0, .op_count = 3, .arg_count = 0,
         .constants = NULL, .ops = callee_ops, .args = NULL},
        {.def_index = main_def, .root_count = 8, .const_count = 2, .op_count = 3, .arg_count = 4,
         .constants = constants, .ops = main_ops, .args = args},
    };
    ta_arena arena = {.data = (uint8_t *)memory.compilation + 4096, .capacity = COMPILE_BYTES - 4096};
    multi_load_state state = {.module = module, .callee = callee, .main = main_fn, .arena = &arena};
    ta_bc_op bad_callee[3], bad_main[3], mixed[4];
    memcpy(bad_callee, callee_ops, sizeof bad_callee);
    memcpy(bad_main, main_ops, sizeof bad_main);
    memcpy(mixed, callee_ops, sizeof bad_callee);
    bad_callee[2].a = 1;
    entries[0].ops = bad_callee;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi with one result is refused")) return 0;
    bad_callee[2].a = 2;
    bad_callee[2].dst = 7;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi past the frame is refused")) return 0;
    bad_callee[2].dst = 2;
    bad_callee[2].a = 3;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a call whose arity differs from its callee is refused")) return 0;
    bad_callee[2].a = 2;
    mixed[3] = (ta_bc_op){.opcode = TA_BC_RETURN_MULTI, .cost = 3, .dst = 2, .a = 2};
    mixed[2] = (ta_bc_op){.opcode = TA_BC_RETURN, .cost = 1};
    entries[0].ops = mixed;
    entries[0].op_count = 4;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a function mixing return and return_multi is refused")) return 0;
    entries[0].ops = callee_ops;
    entries[0].op_count = 3;
    bad_main[0].opcode = TA_BC_CALL_GUEST;
    entries[1].ops = bad_main;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "an ordinary call to a multi-result entry is refused")) return 0;
    bad_main[0].opcode = TA_BC_CALL_GUEST_MULTI;
    bad_main[0].aux = (uint16_t)main_index;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a multi call to an ordinary function is refused")) return 0;
    bad_main[0].aux = (uint16_t)callee_index;
    bad_main[0].a = 2;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a multi call whose operand list overruns is refused")) return 0;
    {
        /* A private multi-result entry may not trim generic lanes: its frame keeps fewer parameters
         * than its type declares, which the fast multi call would copy past the frame. */
        ta_bc_op dropped_callee[3];
        memcpy(dropped_callee, callee_ops, sizeof dropped_callee);
        dropped_callee[2].dst = 0;
        const ta_bc_op dropped_main_ops[] = {
            {.opcode = TA_BC_CALL_GUEST_MULTI, .cost = 6, .dst = 2, .a = 0, .b = 0, .c = 31, .aux = (uint16_t)callee_index},
            {.opcode = TA_BC_RETURN, .cost = 1, .dst = 0, .a = 1, .b = 0, .c = 0, .aux = 0},
        };
        uint8_t dropped_args[33];
        for (uint32_t k = 0; k < 33; ++k) dropped_args[k] = (uint8_t)k;
        multi_entry_spec dropped_entries[2] = {
            {.def_index = callee_def, .root_count = 4, .const_count = 0, .op_count = 3, .arg_count = 0,
             .dropped = 27, .constants = NULL, .ops = dropped_callee, .args = NULL},
            {.def_index = main_def, .root_count = 4092, .const_count = 0, .op_count = 2, .arg_count = 33,
             .dropped = 0, .constants = NULL, .ops = dropped_main_ops, .args = dropped_args},
        };
        ta_type dropped_type = {.arguments = NULL, .count = 31, .result = TA_VOID};
        const ta_type *saved_type = callee->type;
        uint32_t saved_locals = callee->local_count;
        uint8_t saved_dropped = callee->dropped_lanes;
        callee->type = &dropped_type;
        callee->local_count = 31;
        ta_tinyscript_status loaded = multi_load(&state, dropped_entries, 2);
        callee->type = saved_type;
        callee->local_count = saved_locals;
        callee->dropped_lanes = saved_dropped;
        if (!check(loaded == TA_TINYSCRIPT_INVALID, "a private multi-result entry with dropped generic lanes is refused")) return 0;
    }
    entries[1].ops = main_ops;
    callee->name = ta_text("leak");
    int exported = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "an exported multi-result entry is refused");
    callee->name = (ta_bytes){0};
    if (!exported) return 0;
    module->start_function = callee_index + 1u;
    int started = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a start multi-result entry is refused");
    module->start_function = 0;
    if (!started) return 0;
    uint32_t slot = callee_index + 1u;
    ta_funcref_table table = {&slot, 1};
    const ta_funcref_table *tables = module->tables;
    uint32_t table_count = module->table_count;
    module->tables = &table;
    module->table_count = 1;
    int tabled = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a tabled multi-result entry is refused");
    module->tables = tables;
    module->table_count = table_count;
    if (!tabled) return 0;
    uint32_t own_driver = module->own_value_driver;
    module->own_value_driver = callee_index + 1u;
    int driven = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a driver multi-result entry is refused");
    module->own_value_driver = own_driver;
    if (!driven) return 0;
    uint32_t import_coercion = ta_preparing_functions(module)[0].coercion;
    ta_preparing_functions(module)[0].coercion = callee_index + 1u;
    int coerced = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a coercion multi-result target is refused");
    ta_preparing_functions(module)[0].coercion = import_coercion;
    if (!coerced) return 0;
    callee->callable_kind = TA_JS_CALLABLE;
    int callable = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a callable multi-result entry is refused");
    callee->callable_kind = 0;
    if (!callable) return 0;
    callee->source_signature = (const uint8_t *)&slot;
    int signature = check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a source-signature multi-result entry is refused");
    callee->source_signature = NULL;
    if (!signature) return 0;
    bad_callee[2] = callee_ops[2];
    bad_callee[2].dst = 255;
    entries[0].ops = bad_callee;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi at the top register is refused")) return 0;
    bad_callee[2] = callee_ops[2];
    bad_callee[2].b = 1;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi with an unused operand is refused")) return 0;
    bad_callee[2] = callee_ops[2];
    bad_callee[2].a = 33;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi above the field limit is refused")) return 0;
    bad_callee[2] = callee_ops[2];
    bad_callee[2].cost = 0;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi with zero cost is refused")) return 0;
    entries[0].ops = callee_ops;
    ta_bc_op differing[4] = {callee_ops[0], callee_ops[1], callee_ops[2],
        {.opcode = TA_BC_RETURN_MULTI, .cost = 3, .dst = 2, .a = 3}};
    entries[0].ops = differing;
    entries[0].op_count = 4;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi counts that disagree are refused")) return 0;
    ta_bc_op nonterminal[4] = {callee_ops[0], callee_ops[1], callee_ops[2], callee_ops[0]};
    entries[0].ops = nonterminal;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "return_multi followed by a nonterminal op is refused")) return 0;
    ta_bc_op ordinary_void[3] = {callee_ops[0], callee_ops[1], {.opcode = TA_BC_RETURN, .cost = 1}};
    entries[0].ops = ordinary_void;
    entries[0].op_count = 3;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "a multi call to a void function without return_multi is refused")) return 0;
    entries[0].ops = callee_ops;
    bad_main[0] = main_ops[0];
    bad_main[0].dst = 1;
    entries[1].ops = bad_main;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi with one result is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].dst = 33;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi above the field limit is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].c = 1;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi with the wrong argument count is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].c = 255;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi with a full-byte argument count is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].cost = 0;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi with zero cost is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].a = 0xff;
    bad_main[0].b = 0xff;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi with a far operand offset is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].aux = 0;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi to an import is refused")) return 0;
    bad_main[0] = main_ops[0];
    bad_main[0].aux = (uint16_t)module->function_count;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi past the function table is refused")) return 0;
    entries[1].ops = main_ops;
    uint8_t bad_args[4];
    memcpy(bad_args, args, sizeof bad_args);
    bad_args[0] = 8;
    entries[1].args = bad_args;
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_INVALID, "call_guest_multi destination in a constant slot is refused")) return 0;
    entries[1].args = args;
    const uint8_t wide_args[] = {200, 201, 253, 254};
    const ta_bc_op wide_main_ops[] = {
        {.opcode = TA_BC_CALL_GUEST_MULTI, .cost = 6, .dst = 2, .a = 0, .b = 0, .c = 2, .aux = (uint16_t)callee_index},
        {.opcode = TA_BC_F64_ADD, .cost = 4, .dst = 202, .a = 200, .b = 201},
        {.opcode = TA_BC_RETURN, .cost = 1, .dst = 202, .a = 1},
    };
    multi_entry_spec wide_entries[2] = {
        {.def_index = callee_def, .root_count = 8, .const_count = 0, .op_count = 3, .arg_count = 0,
         .constants = NULL, .ops = callee_ops, .args = NULL},
        {.def_index = main_def, .root_count = 256, .const_count = 2, .op_count = 3, .arg_count = 4,
         .constants = constants, .ops = wide_main_ops, .args = wide_args},
    };
    uint8_t wide_bad[4];
    memcpy(wide_bad, wide_args, sizeof wide_bad);
    wide_bad[0] = 253;
    wide_entries[1].args = wide_bad;
    if (!check(multi_load(&state, wide_entries, 2) == TA_TINYSCRIPT_INVALID, "a wide call_guest_multi destination in constants is refused")) return 0;
    memcpy(wide_bad, wide_args, sizeof wide_bad);
    wide_bad[2] = 255;
    if (!check(multi_load(&state, wide_entries, 2) == TA_TINYSCRIPT_INVALID, "a wide call_guest_multi argument past the window is refused")) return 0;
    wide_entries[1].args = wide_args;
    multi_entry_spec reversed[2] = {entries[1], entries[0]};
    if (!check(multi_load(&state, reversed, 2) == TA_TINYSCRIPT_OK, "caller-before-callee multi-result bytecode loads")) return 0;
    if (!check(multi_load(&state, wide_entries, 2) == TA_TINYSCRIPT_OK, "the wide multi-result bytecode loads")) return 0;
    {
        call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out = {0};
        if (!check(open_call(program, &call, &session) == TA_TINYSCRIPT_OK, "open a wide multi-result call")) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, 100000, &out);
        bool ok = status == TA_TINYSCRIPT_DONE && out.number == 5.0;
        ta_tinyscript_session_close(session);
        if (!check(ok, "the wide multi-result call returns both lanes")) return 0;
    }
    if (!check(multi_load(&state, entries, 2) == TA_TINYSCRIPT_OK, "the multi-result bytecode loads")) return 0;
    for (uint64_t budget = 1; budget <= 64; ++budget) {
        call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out = {0};
        if (!check(open_call(program, &call, &session) == TA_TINYSCRIPT_OK, "open a multi-result call")) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, budget, &out);
        bool ok = status == TA_TINYSCRIPT_DONE && out.number == 5.0;
        ta_tinyscript_session_close(session);
        if (!ok) {
            fprintf(stderr, "multi-result budget %llu: status %d result %f\n", (unsigned long long)budget,
                (int)status, out.number);
            return check(0, "a multi-result call returns both lanes across fuel budgets");
        }
    }
    {
        static uint8_t blob[1 << 16];
        ta_tinyscript_buffer offloaded = {blob, sizeof blob, 0};
        ta_tinyscript_engine *first = NULL, *second = NULL;
        ta_tinyscript_session *session = NULL, *back = NULL;
        ta_tinyscript_step out = {0};
        bool ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}}, &first) == TA_TINYSCRIPT_OK &&
            open_call(program, &(call_start){.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}, .engine = first}, &session) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(session, 1, &out) == TA_TINYSCRIPT_YIELD &&
            ta_tinyscript_session_offload(session, NULL, &offloaded) == TA_TINYSCRIPT_OK && offloaded.length != 0,
            "offload a paused multi-result call");
        if (session) ta_tinyscript_session_close(session);
        if (first) ta_tinyscript_engine_close(first);
        if (ok) {
            ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}}, &second) == TA_TINYSCRIPT_OK &&
                ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = second,
                    .workspace = {memory.frames, RUN_BYTES, 0}, .image = {blob, offloaded.length}}, &back, NULL) == TA_TINYSCRIPT_OK,
                "reload a paused multi-result call");
            ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
            while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(back, 1, &out);
            ok = ok && check(status == TA_TINYSCRIPT_DONE && out.number == 5.0,
                "an offloaded multi-result call resumes to both lanes");
        }
        if (back) ta_tinyscript_session_close(back);
        if (second) ta_tinyscript_engine_close(second);
        if (!ok) return 0;
    }
    {
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out = {0};
        if (!check(open_call(program, &(call_start){.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK,
                "open a multi-result collection check")) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        bool collected = true;
        uint32_t collections = 0;
        while (status == TA_TINYSCRIPT_YIELD) {
            status = ta_tinyscript_run(session, 1, &out);
            if (status == TA_TINYSCRIPT_YIELD) {
                ta_tinyscript_collection collection;
                collected = collected && ta_tinyscript_collect(session, &collection) == TA_TINYSCRIPT_OK;
                ++collections;
            }
        }
        bool ok = collected && collections > 0 && status == TA_TINYSCRIPT_DONE && out.number == 5.0;
        ta_tinyscript_session_close(session);
        if (!check(ok, "multi-result call lanes survive collections while paused")) return 0;
    }
    return 1;
}

/* A fused instruction stands for one intrinsic, and the loader holds an image to it: the registers
 * the instruction reads and writes are that intrinsic's, so an image that points one at another
 * import is refused, and so is a compare or arithmetic instruction whose operator in c is none
 * that instruction knows. */
static size_t fused_op_image_at(ta_buffer image, ta_bc_op op)
{
    uint8_t bytes[8] = {op.opcode, op.cost, op.dst, op.a, op.b, op.c, (uint8_t)op.aux, (uint8_t)(op.aux >> 8)};
    return image_pattern(image, (ta_bytes){bytes, sizeof bytes});
}

static int fused_op_validation(regions memory)
{
    static const char code_text[] =
        "export function unitPrice(prices: number[], line: number): number { return prices[line]; }\n"
        "export function overdue(due: number, today: number): boolean { return due < today; }\n"
        "export function choose(due: number, today: number): number { if (due < today) return 1; return 2; }\n"
        "export function bits(a: number, b: number): number { return (a | 0) & (b | 0); }\n"
        "export function boolEq(a: boolean, b: boolean): boolean { return a === b; }\n"
        "export function boolBranch(a: boolean, b: boolean): number { if (a === b) return 1; return 2; }\n";
    ta_tinyscript_source input = {ta_text("order-lines.ts"), ta_text(code_text)};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_BYTECODE};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, "the order lines compile")) return 0;
    ta_tinyscript_program_request prepare = {.image = {compiled.image.data, compiled.image.length},
        .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
               "the image prepares")) return 0;
    const ta_tinyscript_module *module = (const ta_tinyscript_module *)prepared.module;
    ta_bc_op read = {0}, compare = {0}, branch = {0}, arith = {0}, icmp = {0}, ibranch = {0}, i64branch = {0};
    for (uint32_t index = module->import_count; index < module->function_count; ++index)
        for (uint32_t at = 0; at < module->functions[index].bc_count; ++at) {
            ta_bc_op op = module->functions[index].bc[at];
            if (op.opcode == TA_BC_ARRAY_READ) read = op;
            if (op.opcode == TA_BC_F64_CMP) compare = op;
            if (op.opcode == TA_BC_JMP_F64_CMP) branch = op;
            if (op.opcode == TA_BC_I32_ARITH) arith = op;
            if (op.opcode == TA_BC_I32_CMP) icmp = op;
            if (op.opcode == TA_BC_JMP_I32_CMP) ibranch = op;
            if (op.opcode == TA_BC_JMP_I64_CMP) i64branch = op;
        }
    uint32_t imports = module->import_count;
    if (!check(read.opcode == TA_BC_ARRAY_READ && compare.opcode == TA_BC_F64_CMP &&
               branch.opcode == TA_BC_JMP_F64_CMP && arith.opcode == TA_BC_I32_ARITH && icmp.opcode == TA_BC_I32_CMP &&
               ibranch.opcode == TA_BC_JMP_I32_CMP && i64branch.opcode == TA_BC_JMP_I64_CMP,
               "the image has the fused array, compare, branch and arithmetic instructions")) return 0;
    size_t at = fused_op_image_at(compiled.image, read);
    if (!check(at < compiled.image.length, "the array read is in the image")) return 0;
    /* Opening the damaged image reuses the module's workspace. Choose the import first. */
    uint32_t other = 0;
    while (other < imports && module->imports[other] == module->imports[read.aux]) ++other;
    if (!check(other < imports, "the image contains another intrinsic")) return 0;
    compiled.image.data[at + 6] = (uint8_t)other;
    compiled.image.data[at + 7] = (uint8_t)(other >> 8);
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
               "an array read that names another import is refused")) return 0;
    compiled.image.data[at + 6] = (uint8_t)read.aux;
    compiled.image.data[at + 7] = (uint8_t)(read.aux >> 8);
    const struct { ta_bc_op op; uint8_t operator; const char *description; } invalid[] = {
        {compare, TA_OP_I32_ADD, "a compare whose operator is not a compare is refused"},
        {branch, TA_OP_I32_ADD, "a compare-and-branch whose operator is not a compare is refused"},
        {arith, TA_OP_F64_ADD, "an integer instruction whose operator is not an integer one is refused"},
        {icmp, TA_OP_I32_ADD, "an integer compare whose operator is not a compare is refused"},
        {ibranch, TA_OP_I32_ADD, "an integer compare-and-branch whose operator is not a compare is refused"},
        {i64branch, TA_OP_I32_ADD, "an i64 compare-and-branch whose operator is not an equality is refused"}
    };
    for (size_t k = 0; k < sizeof invalid / sizeof invalid[0]; ++k) {
        at = fused_op_image_at(compiled.image, invalid[k].op);
        if (!check(at < compiled.image.length, "the fused instruction is in the image")) return 0;
        compiled.image.data[at + 5] = invalid[k].operator;
        if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
                   invalid[k].description)) return 0;
        compiled.image.data[at + 5] = invalid[k].op.c;
    }
    return check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
                 "the image as compiled prepares again");
}

/* Intrinsic imports follow the surviving bodies: a dead string.length is pruned like an empty
 * program, a live one stays, and an import removed before a live one shifts its index in both
 * targets. Reachable dispatch drivers keep the intrinsics their own calls use. */
static int intrinsic_imports(regions memory)
{
    static const struct { const char *name, *source; } sources[] = {
        {"empty.ts", "export function main(): number { return 0; }\n"},
        {"dead-length.ts", "function dead(s: string): number { return s.length; }\n"
            "export function main(): number { return 0; }\n"},
        {"live-length.ts", "export function main(s: string): number { return s.length; }\n"},
        {"live-remap.ts", "export const values = [7, 9];\nexport function main(): number { return values[1]; }\n"},
        {"remap.ts", "function dead(s: string): number { return s.length; }\n"
            "export const values = [7, 9];\nexport function main(): number { return values[1]; }\n"},
        {"dead-call.ts", "function dead(f: any): any { return f(); }\n"
            "export function main(): number { return 0; }\n"},
        {"live-call.ts", "export function main(f: any): any { return f(); }\n"}
    };
    enum { EMPTY, DEAD_LENGTH, LIVE_LENGTH, LIVE_REMAP, REMAP, DEAD_CALL, LIVE_CALL, SOURCE_COUNT };
    for (uint32_t target_index = 0; target_index < 2; ++target_index) {
        uint32_t target = target_index ? TA_TINYSCRIPT_TARGET_WASM : TA_TINYSCRIPT_TARGET_BYTECODE;
        uint32_t import_count[SOURCE_COUNT] = {0};
        uint16_t first_import[SOURCE_COUNT] = {0};
        for (uint32_t source = 0; source < SOURCE_COUNT; ++source) {
            ta_tinyscript_source input = {ta_text(sources[source].name), ta_text(sources[source].source)};
            ta_tinyscript_compile_request request = {
                .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
                .target = target};
            ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
            if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK, sources[source].name)) return 0;
            ta_tinyscript_program_request prepare = {.image = {compiled.image.data, compiled.image.length},
                .workspace = {memory.module, MODULE_BYTES, 0}};
            ta_tinyscript_prepare_result prepared;
            if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK,
                       sources[source].name)) return 0;
            const ta_tinyscript_module *module = (const ta_tinyscript_module *)prepared.module;
            import_count[source] = module->import_count;
            first_import[source] = UINT16_MAX;
            for (uint32_t index = 0; index < module->import_count; ++index)
                if (module->imports[index] == TA_INTRINSIC_ARRAY_READ) first_import[source] = (uint16_t)index;
            if (source == LIVE_LENGTH)
                check(module->import_count == 1 && module->imports[0] == TA_INTRINSIC_STRING_LENGTH,
                      "a live string.length keeps its intrinsic import");
            if (source == REMAP) {
                check(module->import_count == import_count[LIVE_REMAP] && first_import[REMAP] != UINT16_MAX &&
                      first_import[REMAP] == first_import[LIVE_REMAP],
                      "pruning a dead string.length leaves the live imports at their live indices");
                if (target == TA_TINYSCRIPT_TARGET_BYTECODE) {
                    call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
                    ta_tinyscript_session *session = NULL;
                    ta_tinyscript_step out;
                    if (!check(open_call(prepared.module, &call, &session) == TA_TINYSCRIPT_OK &&
                               ta_tinyscript_run(session, 1000, &out) == TA_TINYSCRIPT_DONE && out.number == 9 &&
                               ta_tinyscript_session_close(session) == TA_TINYSCRIPT_OK,
                               "remapped bytecode imports still run the live body")) return 0;
                } else {
                    uint8_t *halves = memory.compilation;
                    ta_tinyscript_buffer code = {halves, COMPILE_BYTES / 2, 0};
                    ta_tinyscript_runtime_image_request listing = {{compiled.image.data, compiled.image.length},
                        {halves + COMPILE_BYTES / 2, COMPILE_BYTES / 2, 0}, 1};
                    if (!check(ta_tinyscript_runtime_image(&listing, &code) == TA_TINYSCRIPT_OK,
                               "list the remapped wasm module")) return 0;
                    ta_tinyscript_program_request list_prepare = {.image = {code.data, code.length},
                        .workspace = {memory.module, MODULE_BYTES, 0}};
                    ta_tinyscript_prepare_result listed;
                    if (!check(ta_tinyscript_program_open(&list_prepare, &listed.module, NULL) == TA_TINYSCRIPT_OK,
                               "open the remapped wasm listing")) return 0;
                    const ta_prepared_function *main = ta_find_export(listed.module, ta_text("main"));
                    bool remapped = false;
                    for (uint32_t index = 0; main && index < main->count; ++index)
                        if (main->instructions[index].opcode == TA_OP_CALL && main->instructions[index].argument == first_import[LIVE_REMAP])
                            remapped = true;
                    check(remapped, "wasm remaps the live array_read call to its new import index");
                    ta_tinyscript_program_close(listed.module);
                }
            }
            ta_tinyscript_program_close(prepared.module);
        }
        check(import_count[EMPTY] == 0 && import_count[DEAD_LENGTH] == 0,
              "an unreachable string.length imports no intrinsic, like the empty control");
        check(import_count[LIVE_CALL] > 0 && import_count[DEAD_CALL] <= import_count[LIVE_CALL],
              "reachable dynamic-call drivers keep their intrinsics, and an unreachable caller adds none");
    }
    return 1;
}

static int native_register_scalars(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("scalar.ts"),
        ta_text("export function main(): number { return 0; }")});
    if (!program) return 0;
    ta_tinyscript_module *module = (ta_tinyscript_module *)(void *)program;
    module->pages = 1;
    /* Preserve the complete loader-accepted set, not just operations emitted for JS today. */
    for (unsigned code = 0; code < 256; ++code) {
        uint8_t arity = 0;
        if (code >= TA_OP_I32_LOAD && code <= TA_OP_I64_LOAD32_U) arity = 1;
        else if (code >= TA_OP_I32_EQZ && code <= TA_OP_I64_EXTEND32_S) {
            arity = code == TA_OP_I32_EQZ || code == TA_OP_I64_EQZ ||
                (code >= TA_OP_I32_CLZ && code <= TA_OP_I32_POPCNT) ||
                (code >= TA_OP_I64_CLZ && code <= TA_OP_I64_POPCNT) ||
                (code >= TA_OP_F32_ABS && code <= TA_OP_F32_SQRT) ||
                (code >= TA_OP_F64_ABS && code <= TA_OP_F64_SQRT) || code >= TA_OP_I32_WRAP_I64 ? 1 : 2;
        }
        native_scalar_test test = {.code = (uint8_t)code, .arity = arity, .left.number = 1, .right.number = 1};
        if (!native_scalar_case(memory, module, &test)) return 0;
    }
    static const native_scalar_test cases[] = {
        /* Raw masking, not numeric conversion: cover tagged payloads, signed zero and NaNs.
         * native_scalar_case also aliases each operand and checks the exact accumulated cost. */
        {TA_OP_I64_AND, 2, {.bits = UINT64_C(0xfff9000012345678)}, {.bits = UINT64_C(0xffffff0000000000)}, {.bits = UINT64_C(0xfff9000000000000)}, false, true},
        {TA_OP_I64_AND, 2, {.bits = UINT64_C(0x8000000000000000)}, {.bits = UINT64_MAX}, {.bits = UINT64_C(0x8000000000000000)}, false, true},
        {TA_OP_I64_AND, 2, {.bits = UINT64_C(0x7ff8000012345678)}, {.bits = UINT64_MAX}, {.bits = UINT64_C(0x7ff8000012345678)}, false, true},
        {TA_OP_I64_AND, 2, {.bits = UINT64_MAX}, {.bits = 0}, {.bits = 0}, false, true},
        {TA_OP_I64_AND, 2, {.bits = UINT64_C(0xaaaaaaaaaaaaaaaa)}, {.bits = UINT64_C(0x5555555555555555)}, {.bits = 0}, false, true},
        {TA_OP_I32_DIV_S, 2, {.number = -2147483648.0}, {.number = -1}, {0}, true, true},
        {TA_OP_I32_REM_S, 2, {.number = -2147483648.0}, {.number = -1}, {.number = 0}, false, true},
        {TA_OP_I64_DIV_S, 2, {.bits = UINT64_C(0x8000000000000000)}, {.bits = UINT64_MAX}, {0}, true, true},
        {TA_OP_I64_REM_S, 2, {.bits = UINT64_C(0x8000000000000000)}, {.bits = UINT64_MAX}, {.bits = 0}, false, true},
        {TA_OP_I64_DIV_U, 2, {.bits = UINT64_MAX}, {.bits = 3}, {.bits = UINT64_C(0x5555555555555555)}, false, true},
        {TA_OP_I64_DIV_U, 2, {.bits = 1}, {.bits = 0}, {0}, true, true},
        {TA_OP_I64_SHR_S, 2, {.bits = UINT64_C(0x8000000000000000)}, {.bits = 63}, {.bits = UINT64_MAX}, false, true},
        {TA_OP_I64_EXTEND8_S, 1, {.bits = 128}, {0}, {.bits = UINT64_C(0xffffffffffffff80)}, false, true},
        {TA_OP_F32_ADD, 2, {.bits = UINT32_C(0x3fc00000)}, {.bits = UINT32_C(0x40200000)}, {.bits = UINT32_C(0x40800000)}, false, true},
        {TA_OP_F32_SQRT, 1, {.bits = UINT32_C(0x40800000)}, {0}, {.bits = UINT32_C(0x40000000)}, false, true},
        {TA_OP_F32_COPYSIGN, 2, {.bits = 0}, {.bits = UINT32_C(0x80000000)}, {.bits = UINT32_C(0x80000000)}, false, true},
        {TA_OP_I32_TRUNC_F32_S, 1, {.bits = UINT32_C(0x7fc00000)}, {0}, {0}, true, true},
        {TA_OP_I64_TRUNC_F64_U, 1, {.number = 0x1p64}, {0}, {0}, true, true},
        {TA_OP_F64_COPYSIGN, 2, {.number = 0}, {.number = -1}, {.bits = UINT64_C(0x8000000000000000)}, false, true},
        {TA_OP_I32_LOAD, 1, {.number = 65536}, {0}, {0}, true, true}
    };
    for (size_t k = 0; k < sizeof cases / sizeof *cases; ++k)
        if (!native_scalar_case(memory, module, &cases[k])) return 0;
    static const uint8_t data[] = {0x80, 0xff, 0xff, 0xff, 0, 0, 0, 0};
    module->data = (ta_bytes){data, sizeof data};
    native_scalar_test load = {.code = TA_OP_I32_LOAD8_S, .arity = 1, .check_result = true, .result.number = -128};
    if (!native_scalar_case(memory, module, &load)) return 0;
    load.code = TA_OP_I64_LOAD32_S;
    load.result.bits = UINT64_C(0xffffffffffffff80);
    if (!native_scalar_case(memory, module, &load)) return 0;
    load.code = TA_OP_I64_LOAD;
    load.result.bits = UINT64_C(0xffffff80);
    if (!native_scalar_case(memory, module, &load)) return 0;
    load.code = TA_OP_I32_LOAD8_U;
    load.left.number = 32;
    load.result.number = 0;
    if (!native_scalar_case(memory, module, &load)) return 0; /* Zero fill past contiguous data. */
    static const ta_data_segment segments[] = {{.offset = 32, .bytes = {data, sizeof data}},
                                              {.offset = 32, .bytes = {data + 1, 1}}};
    module->data = (ta_bytes){0};
    module->segments = segments;
    module->segment_count = 2;
    load.result.number = 255;
    if (!native_scalar_case(memory, module, &load)) return 0; /* Last segment wins. */
    module->input_memory = true;
    module->pages = 2;
    load.left.number = TA_INPUT_ADDRESS;
    load.code = TA_OP_I32_LOAD;
    load.result.number = 7;
    if (!native_scalar_case(memory, module, &load)) return 0;
    load.left.number = TA_INPUT_ADDRESS + 4;
    load.code = TA_OP_I32_LOAD8_U;
    load.result.number = 'o';
    if (!native_scalar_case(memory, module, &load)) return 0;
    module->memory_writable = true;
    module->data = (ta_bytes){data, sizeof data};
    load.left.number = 0;
    load.result.number = 0x42;
    if (!native_scalar_case(memory, module, &load)) return 0; /* Runtime pages, not image bytes. */
    return 1;
}

/* A checked table call must reload the guest frame, keep it across an effect, and write its
 * returned register. Empty, out-of-range and differently typed slots trap before starting it. */
static int native_register_indirect(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("indirect.ts"),
        ta_text("export function main(): number { return 0; }\n"
                "export function target(n: number): number { console.log(n); return n + 1; }\n"
                "export function mismatch(): number { return 2; }\n")});
    if (!program) return 0;
    ta_tinyscript_module *module = (ta_tinyscript_module *)(void *)program;
    ta_prepared_function *main = &ta_preparing_functions(module)[ta_find_export(module, ta_text("main")) - module->functions];
    const ta_prepared_function *target = ta_find_export(module, ta_text("target"));
    const ta_prepared_function *mismatch = ta_find_export(module, ta_text("mismatch"));
    if (!check(target && mismatch && target->type->count == 1, "numeric indirect target signature")) return 0;
    uint32_t slots[] = {(uint32_t)(target - module->functions) + 1u, 0, (uint32_t)(mismatch - module->functions) + 1u};
    ta_funcref_table table = {slots, 3};
    module->tables = &table;
    module->table_count = 1;
    double constants[] = {41, 0};
    ta_bc_op ops[] = {
        {.opcode = TA_BC_CALL_INDIRECT, .cost = 3, .dst = 0, .a = 2, .b = 3, .c = 0x82,
         .aux = (uint16_t)(target->type - module->types)},
        {.opcode = TA_BC_RETURN, .cost = 1, .dst = 0, .a = 1}
    };
    main->bc = ops;
    main->bc_count = 2;
    main->root_count = main->suspended_width = 2;
    main->frame_width = 4;
    main->constants = constants;
    main->constant_count = 2;
    main->const_base = 2;
    main->fast_entry = false;
    const double selections[] = {0, 1, 2, 3, -1};
    const uint64_t budgets[] = {1, 3, 10000};
    for (size_t i = 0; i < sizeof selections / sizeof *selections; ++i) {
        constants[1] = selections[i];
        for (size_t k = 0; k < sizeof budgets / sizeof *budgets; ++k) {
            ta_tinyscript_session *session = NULL;
            call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
            if (!check(open_call(module, &call, &session) == TA_TINYSCRIPT_OK, "open checked indirect call")) return 0;
            ta_tinyscript_step out = {0};
            ta_tinyscript_status status;
            unsigned notifications = 0;
            do {
                status = ta_tinyscript_run(session, budgets[k], &out);
                if (!check(out.instructions <= budgets[k], "indirect call fuel stays bounded")) return 0;
                if (effect_status(status)) {
                    if (!check(take_log(&out), "indirect callee's log survives reload")) return 0;
                    ++notifications;
                }
            } while (status == TA_TINYSCRIPT_YIELD || effect_status(status));
            bool ok = i == 0 ? status == TA_TINYSCRIPT_DONE && out.number == 42 && notifications == 1 :
                status == TA_TINYSCRIPT_TRAP && notifications == 0;
            ta_tinyscript_session_close(session);
            if (!check(ok, "indirect call result or checked table trap")) return 0;
        }
    }
    return 1;
}

static int native_backend_target(regions memory)
{
    /* Backend A is a native image, not a WebAssembly envelope with another executable body. */
    ta_tinyscript_source input = {ta_text("orders-target.ts"), backend_fixture()};
    ta_tinyscript_compile_request bc_req = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = TA_TINYSCRIPT_TARGET_BYTECODE};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&bc_req, &compiled) == TA_TINYSCRIPT_OK, "compile bytecode target")) return 0;
    static const uint8_t native_header[] = {'T', 'S', 'B', 0, 1, 0, 0, 0};
    if (!check(compiled.image.length >= sizeof native_header &&
               ta_equal((ta_bytes){compiled.image.data, sizeof native_header}, (ta_bytes){native_header, sizeof native_header}),
               "bytecode has its own native image header")) return 0;
    size_t bc_at = image_pattern(compiled.image, ta_text("tinyscript.bc"));
    if (!check(bc_at < compiled.image.length, "bytecode target emits tinyscript.bc")) return 0;
    ta_tinyscript_program_request prepare = {.image = {compiled.image.data, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare bytecode target")) return 0;
    if (!check(prepared.module->native_image && !prepared.module->bodies, "native preparation needs no WebAssembly bodies")) return 0;
    for (uint32_t i = prepared.module->import_count; i < prepared.module->function_count; ++i)
        if (!check(prepared.module->functions[i].bc && !prepared.module->functions[i].instructions,
                   "every native definition has bytecode and no decoded WebAssembly")) return 0;
    ta_tinyscript_buffer listing = {memory.frames, RUN_BYTES, 0};
    if (!check(ta_tinyscript_disassemble(prepared.module, &listing) == TA_TINYSCRIPT_OK,
               "list native code before inspection")) return 0;
    heap_count count = {0};
    for (uint32_t storage = 0; storage < 2; ++storage) {
        ta_tinyscript_program_request inspection = prepare;
        inspection.inspection = UINT32_MAX;
        inspection.allocator = (ta_tinyscript_allocator){&count, counted_allocate, counted_release};
        if (storage) inspection.workspace = (ta_tinyscript_buffer){0};
        ta_tinyscript_program *program = NULL;
        ta_tinyscript_status status = ta_tinyscript_program_open(&inspection, &program, NULL);
        ta_tinyscript_buffer direct = {memory.other_frames, RUN_BYTES, 0};
        bool good = status == TA_TINYSCRIPT_OK && program->native_image && !program->bodies &&
            count.blocks == storage && ta_tinyscript_disassemble(program, &direct) == TA_TINYSCRIPT_OK &&
            ta_equal((ta_bytes){listing.data, listing.length}, (ta_bytes){direct.data, direct.length});
        ta_tinyscript_program_close(program);
        if (!check(good && !count.blocks && !count.bytes,
                   "inspection leaves native loading unchanged in workspace and allocator modes")) return 0;
    }
    size_t policy = (size_t)(prepared.module->data.data + prepared.module->data.length - compiled.image.data);
    ta_input declarations = {.bytes = prepare.image, .position = sizeof native_header};
    (void)ta_unsigned(&declarations);
    (void)ta_unsigned(&declarations);
    size_t frame_width = declarations.position;
    struct { size_t position; uint8_t byte; } invalid_native[] = {
        {frame_width, 0}, {policy, 2}, {policy + 1, 2}, {policy + 2, 5}
    };
    for (size_t i = 0; i < sizeof invalid_native / sizeof *invalid_native; ++i) {
        uint8_t *at = compiled.image.data + invalid_native[i].position;
        uint8_t saved_byte = *at;
        *at = invalid_native[i].byte;
        if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
                   "reject malformed native frame and dispatch policy")) return 0;
        *at = saved_byte;
    }
    for (size_t i = 0; i < sizeof native_header; ++i) {
        uint8_t saved_header = compiled.image.data[i];
        compiled.image.data[i] ^= 0x40;
        if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
                   "reject unknown native magic and version")) return 0;
        compiled.image.data[i] = saved_header;
    }
    for (size_t i = 0; i < 20; ++i) {
        prepare.image.length = i;
        if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
                   "reject truncated native declarations")) return 0;
    }
    prepare.image.length = compiled.image.length;
    /* A workspace too small for any step is LIMIT, never a malformed image. */
    ta_tinyscript_engine *engine = NULL;
    if (!check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
            .workspace = {memory.compiler, COMPILE_BYTES, 0}}, &engine) == TA_TINYSCRIPT_OK,
            "open isolated native target engine")) return 0;
    call_start invoke = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}, .engine = engine};
    ta_tinyscript_session *state = NULL;
    ta_tinyscript_step outcome;
    size_t smallest = 0;
    for (size_t size = 1024; size <= MODULE_BYTES && !smallest; size += size / 16 + 64) {
        prepare.workspace = (ta_tinyscript_buffer){memory.module, size, 0};
        ta_tinyscript_status status = ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic);
        if (!check(status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_LIMIT, "a small prepare workspace is LIMIT"))
            return 0;
        if (status == TA_TINYSCRIPT_OK) smallest = size;
    }
    if (!check(smallest && open_call(prepared.module, &invoke, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 55,
               "the smallest workspace that prepares runs register code")) return 0;
    if (!check(ta_tinyscript_session_close(state) == TA_TINYSCRIPT_OK, "close native workspace check")) return 0;
    prepare.workspace = (ta_tinyscript_buffer){memory.module, MODULE_BYTES, 0};
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare bytecode target again")) return 0;
    for (uint64_t budget = 1; budget <= 32; ++budget) {
        if (open_call(prepared.module, &invoke, &state) != TA_TINYSCRIPT_OK) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(state, budget, &outcome);
        if (!check(status == TA_TINYSCRIPT_DONE && outcome.number == 55, "register code matches across fuel budgets")) return 0;
        if (!check(ta_tinyscript_session_close(state) == TA_TINYSCRIPT_OK, "close native fuel check")) return 0;
    }
    call_start boom_call = {.name = ta_text("boom"), .workspace = {memory.frames, RUN_BYTES, 0}, .engine = engine};
    if (!check(open_call(prepared.module, &boom_call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_THROWN, "register code throws on null read")) return 0;
    uint8_t error_bytes[256];
    ta_buffer error_storage = {error_bytes, sizeof error_bytes, 0};
    ta_tinyscript_exception exception = {0};
    if (!check(ta_tinyscript_read_exception(state, &error_storage, &exception) == TA_TINYSCRIPT_OK &&
               ta_equal(exception.file, ta_text("orders-target.ts")) && exception.line == 9,
               "register code reports accurate exception source position")) return 0;
    if (!check(ta_tinyscript_session_close(state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_engine_close(engine) == TA_TINYSCRIPT_OK, "close native target engine")) return 0;

    /* Corrupt tinyscript.bc version byte: prepare must refuse cleanly. */
    size_t version_pos = bc_at + ta_text("tinyscript.bc").length;
    uint8_t saved = compiled.image.data[version_pos];
    compiled.image.data[version_pos] = 99;
    int rejected = check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_INVALID,
                         "reject malformed tinyscript.bc section");
    compiled.image.data[version_pos] = saved;
    if (!rejected) return 0;
    input.text = ta_text("");
    compiled.image.length = 0;
    if (!check(ta_tinyscript_compile(&bc_req, &compiled) == TA_TINYSCRIPT_OK, "compile empty native module")) return 0;
    prepare.image = (ta_tinyscript_bytes){compiled.image.data, compiled.image.length};
    return check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK &&
                 prepared.module->native_image && prepared.module->function_count == prepared.module->import_count &&
                 !prepared.module->bc_records.data, "empty native module needs no bytecode records");
}

static int dynamic_roundtrip(const ta_tinyscript_program *module, regions memory)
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
    call_start request = { 
        .name = ta_text("delayed"), .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        ta_tinyscript_session *state;
        ta_tinyscript_step event;
        request.values = &cases[i];
        if (!check(open_call(module, &request, &state) == TA_TINYSCRIPT_OK &&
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

/* An unannotated export parameter the body passes on to what takes any value (new Set(b), a call of
 * it) takes any value from the host; one only arithmetic reads stays a number, which a raw double
 * reaches. */
static int export_parameter_widening(regions memory)
{
    ta_tinyscript_source input = {ta_text("lines.js"), ta_text(
        "export function distinct(skus) { return new Set(skus).size; } "
        "export function count(skus) { const Number = value => value.length; return Number(/* items */ (skus)); } "
        "export function cents(total) { return Math.round(total * 100); }")};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile exports with unannotated parameters")) return 0;
    ta_tinyscript_program_request prepare = {.image = {code.image.data, code.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) == TA_TINYSCRIPT_OK, "prepare exports with unannotated parameters")) return 0;
    const uint8_t units[] = {'a', 0, 'b', 0, 'c', 0, 'a', 0};
    ta_tinyscript_value skus = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, sizeof units}};
    call_start call = {.name = ta_text("distinct"), .argument_count = 1,
                                         .workspace = {memory.frames, RUN_BYTES, 0}, .values = &skus};
    ta_tinyscript_session *state;
    ta_tinyscript_step outcome;
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 3,
               "a parameter passed to new Set takes the host's string as it is")) return 0;
    call.name = ta_text("count");
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 4,
               "a shadowed Number receives the string through parentheses and comments")) return 0;
    double total = 12.345;
    call = (call_start){.name = ta_text("cents"), .argument_count = 1,
                                          .workspace = {memory.frames, RUN_BYTES, 0}, .arguments = &total};
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 1235,
               "a parameter only arithmetic and Math read stays a number a raw double reaches")) return 0;
    call.name = ta_text("distinct");
    return check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_THROWN,
                 "a number reaches a widened parameter as a value: new Set(12.345) throws");
}

/* The host calls an entry's export with any argument, whatever the modules pass it: here the
 * consumer the entry imports calls it with numbers only (an import cycle), so a link between the
 * modules must not close it. Its parameter is passed on, so its export takes the host's string as
 * it is (export_parameter_widening); closed with the consumer's numbers, it would take a number. */
static int imported_export_host(regions memory)
{
    const ta_tinyscript_source inputs[] = {
        {ta_text("entry.js"), ta_text("import './consumer.js';\nexport function identity(x) { return String(x); }\n")},
        {ta_text("consumer.js"), ta_text("import { identity } from './entry.js';\nidentity(1); identity(2);\n")}};
    ta_tinyscript_compile_request request = {
        .sources = inputs, .source_count = 2, .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile an export its importer calls with numbers")) return 0;
    ta_tinyscript_program_request prepare = {.image = {code.image.data, code.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) == TA_TINYSCRIPT_OK,
               "prepare an export its importer calls with numbers")) return 0;
    const uint8_t units[] = {'i', 0, 'n', 0, 'v', 0, 'o', 0, 'i', 0, 'c', 0, 'e', 0};
    ta_tinyscript_value invoice = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, sizeof units}};
    call_start call = {.name = ta_text("identity"), .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}, .values = &invoice};
    ta_tinyscript_session *state = NULL;
    ta_tinyscript_step outcome;
    uint8_t bytes[64];
    ta_buffer storage = {bytes, sizeof bytes, 0};
    ta_tinyscript_value value;
    int passed = check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                       ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE &&
                       ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
                       value.kind == TA_TINYSCRIPT_STRING_VALUE && ta_equal(value.bytes, (ta_bytes){units, sizeof units}),
                       "the host calls an imported export with a string and gets the string back");
    if (state) ta_tinyscript_session_close(state);
    return passed;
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
    ta_tinyscript_program_request prepare = {.image = {code.image.data, code.image.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) == TA_TINYSCRIPT_OK, "validate typed export ABI")) return 0;
    if (!dynamic_roundtrip(image.module, memory)) return 0;
    call_start call = {.name = ta_text("append"), .argument_count = 1,
                                         .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_session *state;
    double raw_handle = 0;
    call.arguments = &raw_handle;
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_INVALID && state == NULL,
               "reject number for string")) return 0;
    call.arguments = NULL;
    uint8_t units[] = {0, 0xd8, 0, 0};
    ta_tinyscript_value argument = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, sizeof units}};
    call.values = &argument;
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK, "pass UTF-16LE")) return 0;
    units[0] = 45;
    ta_tinyscript_step outcome;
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
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_INVALID &&
               state == NULL, "reject string for BigInt")) return 0;
    const uint8_t magnitude[] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    argument = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE, .bytes = {magnitude, sizeof magnitude}};
    const uint8_t doubled[] = {2, 0, 0, 0, 0, 0, 0, 0, 1};
    if (!check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100, &outcome) == TA_TINYSCRIPT_DONE &&
               ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
               value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE && ta_equal(value.bytes, (ta_bytes){doubled, sizeof doubled}),
               "negative bignum round trip beyond 64 bits")) return 0;
    call.name = ta_text("passthrough");
    argument = (ta_tinyscript_value){.kind = TA_TINYSCRIPT_NULL_VALUE};
    return check(open_call(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 100, &outcome) == TA_TINYSCRIPT_DONE &&
                 ta_tinyscript_read_result(state, &storage, &value) == TA_TINYSCRIPT_OK &&
                 value.kind == TA_TINYSCRIPT_NULL_VALUE, "null round trip");
}

/* The scheduler's compact window uses the existing dispatcher without either synthetic frame.
 * Exercise that internal entry natively; engine execution of the same fixture is a ladder test. */
static int synthetic_dispatch(regions memory)
{
    const ta_tinyscript_program *program = prepare_fixture(memory, "tests/wasm-host/ladder/29-synthetic-dispatch.js");
    ta_tinyscript_session *realm = NULL;
    if (!check(program && program->dispatch_bypass &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
                .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK,
            "open the synthetic dispatch fixture")) return 0;
    ta_tinyscript_step out;
    bool good = run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
    static const struct { const char *factory; double result; } calls[] = {
        {"guest", 43}, {"native", 2}, {"bound", 55}, {"proxy", 102}, {"hooked", -1}
    };
    for (uint32_t index = 0; good && index < sizeof calls / sizeof calls[0]; ++index) {
        good = run_export(realm, (export_call){.name = calls[index].factory}, &out) == TA_TINYSCRIPT_DONE;
        ta_tinyscript_engine *state = ta_enter(realm);
        if (!good || !state || state->session.frame_count || state->hot.value_count) { good = false; break; }
        ta_binary64 target = ta_terminal_value(state);
        state->session.result_type = TA_DYNAMIC;
        state->hot.status = TA_TINYSCRIPT_YIELD;
        good = ta_push(state, 40) && ta_push_slot(state, target) && ta_push(state, 2) && ta_push(state, 999) &&
            ta_call_dispatch(state, program->dispatch - 1u, 4);
        if (!good) break;
        if (index == 1) {
            good = !state->session.frame_count && state->hot.value_count == 1 && ta_pop(state) == calls[index].result;
            state->hot.status = TA_TINYSCRIPT_DONE;
        } else {
            const ta_frame *frame = ta_frame_top(state);
            good = state->session.frame_count == 1 &&
                ((frame->function == &program->functions[program->dispatch - 1u]) == (index >= 2));
            ta_tinyscript_collection collected;
            good = good && ta_tinyscript_collect(realm, &collected) == TA_TINYSCRIPT_OK &&
                ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && out.number == calls[index].result;
        }
    }
    good = ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK && good;
    if (!check(good, "compact scheduler calls retain real guest frames, native width, guarded fallbacks and roots")) return 0;

    ta_tinyscript_source input = {ta_text("invoice-dispatch.js"), ta_text(
        "export function wide(next){return next(1,2,3,4);}"
        "export function invoice(next,n){return n?1+next(next,n-1):0;}"
        "export function main(){return invoice(invoice,3);}")};
    ta_tinyscript_compile_request request = {.sources = &input, .source_count = 1,
        .workspace = {memory.compilation, COMPILE_BYTES, 0}, .target = TA_TINYSCRIPT_TARGET_WASM};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_program *inspected = NULL;
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_program_open(&(ta_tinyscript_program_request){
                .image = {compiled.image.data, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0},
                .inspection = 1}, &inspected, NULL) == TA_TINYSCRIPT_OK,
            "inspect synchronous calls through synthetic adapters")) return 0;
    for (uint32_t function = inspected->import_count; function < inspected->function_count; ++function) {
        const ta_prepared_function *body = &inspected->functions[function];
        if (!check(!body->bc && body->continuation != TA_CONTINUATION_COMPILED,
                   "synchronous synthetic adapters have no bytecode fallback or saved continuations")) return 0;
    }
    const ta_prepared_function *invoice = ta_find_export(inspected, ta_text("invoice"));
    const ta_prepared_function *main = ta_find_export(inspected, ta_text("main"));
    if (!check(invoice && main, "synthetic adapter fixture retains its synchronous exports")) return 0;
    bool called = false, tail = false;
    for (uint32_t operation = 0; operation < invoice->count; ++operation)
        called |= invoice->instructions[operation].opcode == TA_OP_CALL &&
            invoice->instructions[operation].argument >= inspected->import_count;
    for (uint32_t operation = 0; operation < main->count; ++operation)
        tail |= main->instructions[operation].opcode == TA_OP_RETURN_CALL;
    return check(called && tail, "compact calls use synchronous engine adapters and preserve genuine tail transfers");
}

/* The array iterator materialization intrinsic takes a full-width index: an index past 2^30 reaches
 * the created iterator untruncated, without a loop walking there, and an out-of-range, fractional
 * or non-array source traps. */
static int array_iterator_at_index(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("array-iterator-at.ts"),
        ta_text("export function main(): number { return 0; }\n")});
    ta_tinyscript_session *realm = NULL;
    if (!check(program && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
            .program = program, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK,
            "open a session for array_iterator_at")) return 0;
    ta_tinyscript_step out;
    int ok = run_export(realm, (export_call){.name = "main"}, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
    ta_tinyscript_engine *state = ok ? ta_enter(realm) : NULL;
    ok = ok && state && !state->session.frame_count && !state->hot.value_count &&
        ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW);
    double array_handle = ok ? ta_pop(state) : 0;
    ta_binary64 array = ta_pack_value(TA_ARRAY, array_handle);
    const struct { double index; uint64_t expected; } positions[] = {
        {0, 0}, {(double)((uint32_t)1 << 30) + 1, ((uint64_t)1 << 30) + 1}, {(double)UINT32_MAX, UINT32_MAX}
    };
    for (uint32_t i = 0; ok && i < sizeof positions / sizeof positions[0]; ++i) {
        ok = ta_push_slot(state, array) && ta_push(state, positions[i].index) &&
            ta_iter_instruction(state, TA_INTRINSIC_ARRAY_ITERATOR_AT);
        double iterator = ok ? ta_pop(state) : 0;
        const ta_object *object = ok ? ta_iterator_object(state, iterator) : NULL;
        const ta_iterator *it = object ? object->value.iterator : NULL;
        ok = ok && it && it->source == TA_ARRAY && it->mode == TA_ITER_VALUES && it->receiver == array_handle &&
            it->index == positions[i].expected;
    }
    const double invalid[] = {-1, (double)UINT32_MAX + 1, 1.5};
    for (uint32_t i = 0; ok && i < sizeof invalid / sizeof invalid[0]; ++i) {
        ok = ta_push_slot(state, array) && ta_push(state, invalid[i]) &&
            !ta_iter_instruction(state, TA_INTRINSIC_ARRAY_ITERATOR_AT) && state->hot.status == TA_TINYSCRIPT_TRAP &&
            !state->hot.value_count;
        state->hot.status = TA_TINYSCRIPT_OK;
    }
    ok = ok && ta_push_slot(state, ta_pack_value(TA_NUMBER, 1)) && ta_push(state, 0) &&
        !ta_iter_instruction(state, TA_INTRINSIC_ARRAY_ITERATOR_AT) && state->hot.status == TA_TINYSCRIPT_TRAP;
    state->hot.status = TA_TINYSCRIPT_OK;
    ok = ok && ta_tinyscript_session_close(realm) == TA_TINYSCRIPT_OK;
    return check(ok, "array_iterator_at keeps indices past 2^30 and traps out-of-range, fractional and non-array sources");
}

/* Calls array_pristine with a clean value stack, checking that it allocates no object and grows no
 * arena; -1 when the call itself failed. */
static double array_pristine_result(ta_tinyscript_engine *state)
{
    uint32_t objects = state->hot.object_count;
    size_t managed = state->hot.managed.used;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_PRISTINE) || state->hot.value_count != 1) return -1;
    double result = ta_pop(state);
    return state->hot.value_count == 0 && state->hot.object_count == objects && state->hot.managed.used == managed ? result : -1;
}

/* array_pristine reports the running realm's pristine array iteration and push built-ins from own
 * storage only: it fails on replaced @@iterator/next/push, own numeric properties, a return hook
 * and a changed prototype link, never runs getters or setters, allocates nothing, and reflects
 * each mutation after a cached answer (its cache is keyed by the field epoch that prototype,
 * element, return-hook and realm/session/collection changes move). */
static int array_pristine_realm(regions memory)
{
    static const char source[] =
        "const proto:any=Array.prototype;\n"
        "const root:any=Object.prototype;\n"
        "const arrayIterator:any=Object.getPrototypeOf([].values());\n"
        "const iterator:any=Object.getPrototypeOf(arrayIterator);\n"
        "const nativePush=proto.push;\n"
        "const nativeIterator=proto[Symbol.iterator];\n"
        "const nativeNext=arrayIterator.next;\n"
        "let probes=0;\n"
        "export function replaceIterator():number{proto[Symbol.iterator]=function(){return{next:function(){return{done:true};}};};return 0;}\n"
        "export function restoreIterator():number{proto[Symbol.iterator]=nativeIterator;return 0;}\n"
        "export function replacePush():number{proto.push=function(){return 0;};return 0;}\n"
        "export function restorePush():number{proto.push=nativePush;return 0;}\n"
        "export function deletePush():number{delete proto.push;return 0;}\n"
        "export function arrayIndexData():number{proto[3]=4;return 0;}\n"
        "export function deleteArrayIndex():number{delete proto[3];return 0;}\n"
        "export function arrayIndexGetter():number{Object.defineProperty(proto,'2',{get:function(){probes++;return 5;},configurable:true});return 0;}\n"
        "export function deleteArrayIndexGetter():number{delete proto[2];return 0;}\n"
        "export function objectIndexSetter():number{Object.defineProperty(root,'2',{set:function(v:any){probes++;},configurable:true});return 0;}\n"
        "export function objectIndexData():number{root[4]=6;return 0;}\n"
        "export function deleteObjectIndex():number{delete root[4];return 0;}\n"
        "export function objectReturn():number{root['return']=function(){return {};};return 0;}\n"
        "export function deleteObjectReturn():number{delete root['return'];return 0;}\n"
        "export function objectReturnGetter():number{Object.defineProperty(root,'return',{get:function(){probes++;return undefined;},configurable:true});return 0;}\n"
        "export function iteratorReturn():number{iterator['return']=function(){return {};};return 0;}\n"
        "export function deleteIteratorReturn():number{delete iterator['return'];return 0;}\n"
        "export function arrayIteratorReturn():number{arrayIterator['return']=function(){return {};};return 0;}\n"
        "export function deleteArrayIteratorReturn():number{delete arrayIterator['return'];return 0;}\n"
        "export function arrayIteratorNext():number{arrayIterator.next=function(){return{done:true};};return 0;}\n"
        "export function restoreArrayIteratorNext():number{arrayIterator.next=nativeNext;return 0;}\n"
        "export function deleteNext():number{delete arrayIterator.next;return 0;}\n"
        "export function arrayProtoLink():number{Object.setPrototypeOf(proto,null);return 0;}\n"
        "export function restoreArrayProtoLink():number{Object.setPrototypeOf(proto,root);return 0;}\n"
        "export function iteratorProtoLink():number{Object.setPrototypeOf(iterator,null);return 0;}\n"
        "export function restoreIteratorProtoLink():number{Object.setPrototypeOf(iterator,root);return 0;}\n"
        "export function arrayIteratorProtoLink():number{Object.setPrototypeOf(arrayIterator,null);return 0;}\n"
        "export function restoreArrayIteratorProtoLink():number{Object.setPrototypeOf(arrayIterator,iterator);return 0;}\n"
        "export function accessorIterator():number{Object.defineProperty(proto,Symbol.iterator,{get:function(){probes++;return nativeIterator;},configurable:true});return 0;}\n"
        "export function restoreIteratorData():number{Object.defineProperty(proto,Symbol.iterator,{value:nativeIterator,writable:true,configurable:true});return 0;}\n"
        "export function accessorPush():number{Object.defineProperty(proto,'push',{get:function(){probes++;return nativePush;},configurable:true});return 0;}\n"
        "export function restorePushData():number{Object.defineProperty(proto,'push',{value:nativePush,writable:true,configurable:true});return 0;}\n"
        "export function accessorNext():number{Object.defineProperty(arrayIterator,'next',{get:function(){probes++;return function(){return{done:true};};},configurable:true});return 0;}\n"
        "export function restoreNextData():number{Object.defineProperty(arrayIterator,'next',{value:nativeNext,writable:true,configurable:true});return 0;}\n"
        "export function probesRun():number{return probes;}\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("array-pristine.ts"),
        {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    static const struct { const char *mutation, *restore; double expected, restored; bool quiet; } cases[] = {
        {NULL, NULL, 1, 1, false},
        {"replaceIterator", "restoreIterator", 0, 1, false},
        {"replacePush", "restorePush", 0, 1, false},
        {"deletePush", "restorePush", 0, 1, false},
        {"arrayIndexData", NULL, 0, 0, false},
        {"arrayIndexData", "deleteArrayIndex", 0, 1, false},
        {"arrayIndexGetter", NULL, 0, 0, true},
        {"arrayIndexGetter", "deleteArrayIndexGetter", 0, 1, true},
        {"objectIndexSetter", NULL, 0, 0, true},
        {"objectIndexData", "deleteObjectIndex", 0, 1, false},
        {"objectReturn", "deleteObjectReturn", 0, 1, false},
        {"objectReturnGetter", NULL, 0, 0, true},
        {"iteratorReturn", "deleteIteratorReturn", 0, 1, false},
        {"arrayIteratorReturn", "deleteArrayIteratorReturn", 0, 1, false},
        {"arrayIteratorNext", "restoreArrayIteratorNext", 0, 1, false},
        {"deleteNext", "restoreArrayIteratorNext", 0, 1, false},
        {"arrayProtoLink", "restoreArrayProtoLink", 0, 1, false},
        {"iteratorProtoLink", "restoreIteratorProtoLink", 0, 1, false},
        {"arrayIteratorProtoLink", "restoreArrayIteratorProtoLink", 0, 1, false},
        {"accessorIterator", "restoreIteratorData", 0, 1, true},
        {"accessorPush", "restorePushData", 0, 1, true},
        {"accessorNext", "restoreNextData", 0, 1, true},
    };
    int ok = 1;
    for (uint32_t i = 0; ok && i < sizeof cases / sizeof cases[0]; ++i) {
        ta_tinyscript_session *realm = NULL;
        if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
                .program = module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK,
                "open a session for array_pristine")) return 0;
        ta_tinyscript_step out;
        if (cases[i].mutation) {
            double before = -1;
            ta_tinyscript_engine *state = ta_enter(realm);
            ok = state && !state->session.frame_count && !state->hot.value_count;
            if (ok) before = array_pristine_result(state);
            ok = ok && check(before == 1, "array_pristine starts pristine") &&
                run_whole(realm, cases[i].mutation, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
        }
        double result = -1;
        if (ok) {
            ta_tinyscript_engine *state = ta_enter(realm);
            ok = state && !state->session.frame_count && !state->hot.value_count;
            if (ok) result = array_pristine_result(state);
        }
        ok = ok && check(result == cases[i].expected, cases[i].mutation ? cases[i].mutation : "pristine realm");
        if (ok && cases[i].quiet) {
            ok = run_whole(realm, "probesRun", &out) == TA_TINYSCRIPT_DONE && out.number == 0;
            check(ok, "array_pristine reads own storage without invoking getters or setters");
        }
        if (ok && cases[i].restore) {
            ok = run_whole(realm, cases[i].restore, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
            double restored = -1;
            if (ok) {
                ta_tinyscript_engine *state = ta_enter(realm);
                ok = state && !state->session.frame_count && !state->hot.value_count;
                if (ok) restored = array_pristine_result(state);
            }
            ok = ok && check(restored == cases[i].restored, "array_pristine reflects a restored mutation");
        }
        if (realm) ta_tinyscript_session_close(realm);
    }
    return ok;
}

/* array_pristine reads %IteratorPrototype%'s own numeric keys as well as %ArrayIteratorPrototype%'s:
 * an own data property or accessor there fails the snapshot, its getter never runs, and deleting the
 * key restores the answer after the cache was filled. */
static int array_pristine_iterator(regions memory)
{
    static const char source[] =
        "const arrayIterator:any=Object.getPrototypeOf([].values());\n"
        "const iterator:any=Object.getPrototypeOf(arrayIterator);\n"
        "let probes=0;\n"
        "export function baseData(){iterator[3]=4;return 0;}\n"
        "export function baseGetter(){Object.defineProperty(iterator,'2',{get:function(){probes++;return 5;},configurable:true});return 0;}\n"
        "export function deleteBase(){delete iterator[2];delete iterator[3];return 0;}\n"
        "export function probesRun(){return probes;}\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("array-pristine-base.ts"),
        {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    static const struct { const char *mutation; double expected, restored; bool quiet; } cases[] = {
        {NULL, 1, 1, false},
        {"baseData", 0, 1, false},
        {"baseGetter", 0, 1, true},
    };
    int ok = 1;
    for (uint32_t i = 0; ok && i < sizeof cases / sizeof cases[0]; ++i) {
        ta_tinyscript_session *realm = NULL;
        if (!check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(),
                .program = module, .workspace = {memory.frames, RUN_BYTES, 0}}, &realm) == TA_TINYSCRIPT_OK,
                "open a session for %IteratorPrototype% numeric keys")) return 0;
        ta_tinyscript_step out;
        double before = -1, result = -1;
        if (cases[i].mutation) {
            ta_tinyscript_engine *state = ta_enter(realm);
            ok = state && !state->session.frame_count && !state->hot.value_count;
            if (ok) before = array_pristine_result(state);
            ok = ok && check(before == 1, "array_pristine starts pristine before %IteratorPrototype% changes") &&
                run_whole(realm, cases[i].mutation, &out) == TA_TINYSCRIPT_DONE && out.number == 0;
        }
        if (ok) {
            ta_tinyscript_engine *state = ta_enter(realm);
            ok = state && !state->session.frame_count && !state->hot.value_count;
            if (ok) result = array_pristine_result(state);
        }
        ok = ok && check(result == cases[i].expected, cases[i].mutation ? cases[i].mutation : "%IteratorPrototype% pristine");
        if (ok && cases[i].quiet) {
            ok = run_whole(realm, "probesRun", &out) == TA_TINYSCRIPT_DONE && out.number == 0;
            check(ok, "array_pristine reads %IteratorPrototype%'s own storage without invoking its getter");
        }
        if (ok && cases[i].mutation) {
            ok = run_whole(realm, "deleteBase", &out) == TA_TINYSCRIPT_DONE && out.number == 0;
            double restored = -1;
            if (ok) {
                ta_tinyscript_engine *state = ta_enter(realm);
                ok = state && !state->session.frame_count && !state->hot.value_count;
                if (ok) restored = array_pristine_result(state);
            }
            ok = ok && check(restored == cases[i].restored, "array_pristine reflects a restored %IteratorPrototype%");
        }
        if (realm) ta_tinyscript_session_close(realm);
    }
    return ok;
}

/* A session that copied Array.prototype before an offload keeps its copy a prototype after reload:
 * the copy's numeric writes move field_epoch and a cached array_pristine answer cannot stay stale. */
static int array_pristine_reload(regions memory)
{
    static const char source[] =
        "const nativePush=Array.prototype.push;\n"
        "export function replacePush(){Array.prototype.push=function(){return 0;};return 0;}\n"
        "export function restorePush(){Array.prototype.push=nativePush;return 0;}\n"
        "export function addNumeric(){(Array.prototype as any)[1]=42;return 0;}\n"
        "export function deleteNumeric(){delete (Array.prototype as any)[1];return 0;}\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("array-pristine-reload.ts"),
        {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    ta_tinyscript_engine *engine = NULL, *engine2 = NULL;
    ta_tinyscript_session *session = NULL, *back = NULL;
    ta_tinyscript_step out;
    static uint8_t blob[1 << 20];
    ta_tinyscript_buffer offload = {blob, sizeof blob, 0};
    bool ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
            &engine) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK &&
        run_whole(session, "replacePush", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
        ta_tinyscript_session_offload(session, NULL, &offload) == TA_TINYSCRIPT_OK && offload.length != 0,
        "offload a session whose Array.prototype copy replaced push");
    if (session) ta_tinyscript_session_close(session);
    if (engine) ta_tinyscript_engine_close(engine);
    if (ok) ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
            &engine2) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = module, .engine = engine2,
            .workspace = {memory.frames, RUN_BYTES, 0}, .image = {blob, offload.length}}, &back, NULL) == TA_TINYSCRIPT_OK,
        "reload the session with an overridden Array.prototype copy");
    if (ok) {
        ta_tinyscript_engine *state = ta_enter(back);
        const ta_array *prototype = state ? ta_array_at(state, ta_well_known_id(state, TA_WELL_KNOWN_ARRAY_PROTOTYPE)) : NULL;
        ok = check(state && prototype && prototype->is_prototype, "a reloaded Array.prototype copy stays a prototype") &&
            check(run_whole(back, "restorePush", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(back)) == 1, "array_pristine is true after restoring push after reload") &&
            check(run_whole(back, "addNumeric", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(back)) == 0, "a numeric write after reload invalidates cached array_pristine") &&
            check(run_whole(back, "deleteNumeric", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(back)) == 1, "deleting the reloaded numeric key restores array_pristine");
    }
    if (back) ta_tinyscript_session_close(back);
    if (engine2) ta_tinyscript_engine_close(engine2);
    return ok;
}

/* A clean session of a shared image keeps its pristine answer while another session of the program
 * copies and changes Array.prototype; neither session's cache answers for the other. */
static int array_pristine_sessions(regions memory)
{
    static const char source[] =
        "const nativePush=Array.prototype.push;\n"
        "export function replacePush(){Array.prototype.push=function(){return 0;};return 0;}\n"
        "export function restorePush(){Array.prototype.push=nativePush;return 0;}\n"
        "export function addNumeric(){(Array.prototype as any)[1]=42;return 0;}\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("array-pristine-sessions.ts"),
        {(const uint8_t *)source, sizeof source - 1}});
    if (!module) return 0;
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *clean = NULL, *dirty = NULL;
    ta_tinyscript_step out;
    static uint8_t dirty_frames[RUN_BYTES];
    bool ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
            &engine) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = module,
            .workspace = {memory.frames, RUN_BYTES, 0}}, &clean) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = engine, .program = module,
            .workspace = {dirty_frames, RUN_BYTES, 0}}, &dirty) == TA_TINYSCRIPT_OK,
        "open two sessions of one program sharing the image");
    if (ok) {
        ok = check(array_pristine_result(ta_enter(clean)) == 1, "the clean session starts pristine") &&
            check(run_whole(dirty, "replacePush", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(dirty)) == 0, "the dirty session replaces push") &&
            check(array_pristine_result(ta_enter(clean)) == 1, "the clean session stays pristine while the other changes") &&
            check(run_whole(dirty, "restorePush", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(dirty)) == 1, "the dirty session restores push") &&
            check(run_whole(dirty, "addNumeric", &out) == TA_TINYSCRIPT_DONE && out.number == 0 &&
                array_pristine_result(ta_enter(dirty)) == 0, "the dirty session adds a numeric key") &&
            check(array_pristine_result(ta_enter(clean)) == 1, "the clean session stays pristine after a numeric write elsewhere");
    }
    if (dirty) ta_tinyscript_session_close(dirty);
    if (clean) ta_tinyscript_session_close(clean);
    if (engine) ta_tinyscript_engine_close(engine);
    return ok;
}

/* Source-level private multi-result results: a private function returns a plain record literal and
 * its caller destructures the result. The program runs across fuel budgets, collections while
 * paused mid-run and offload/reload while paused, so once the caller emits call_multi the result
 * lanes stay rooted and resumable. */
static int native_multi_source_lifetime(regions memory)
{
    static const char source[] =
        "class Line {\n"
        "  qty: number;\n"
        "  cents: number;\n"
        "  constructor(qty: number, cents: number) {\n"
        "    this.qty = qty;\n"
        "    this.cents = cents;\n"
        "  }\n"
        "}\n"
        "function price(qty: number, cents: number) {\n"
        "  return { qty: qty, cents: cents };\n"
        "}\n"
        "function entry(qty: number, cents: number) {\n"
        "  return { line: new Line(qty, cents), total: qty * cents };\n"
        "}\n"
        "export function main(): number {\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    const { qty, cents } = price(i, i + 1);\n"
        "    const { line, total } = entry(i, i + 2);\n"
        "    sum += qty + cents + line.qty + line.cents + total;\n"
        "  }\n"
        "  return sum;\n"
        "}\n";
    const double expected = 97632;
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("private-results.ts"),
        {(const uint8_t *)source, sizeof source - 1}});
    if (!program) return 0;
    ta_tinyscript_module *module = (ta_tinyscript_module *)(void *)program;
    uint32_t multi_returns = 0, multi_calls = 0;
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        const ta_prepared_function *fn = &module->functions[i];
        for (uint32_t k = 0; fn->bc != NULL && k < fn->bc_count; ++k) {
            if (fn->bc[k].opcode == TA_BC_RETURN_MULTI) ++multi_returns;
            if (fn->bc[k].opcode == TA_BC_CALL_GUEST_MULTI) ++multi_calls;
        }
    }
    if (!check(multi_returns > 0 && multi_calls > 0, "the source lifetime program compiles to multi-result calls")) return 0;
    static const uint64_t budgets[] = {1, 2, 3, 5, 7, 13, 100000};
    bool ok = true;
    for (size_t budget = 0; budget < sizeof budgets / sizeof budgets[0] && ok; ++budget) {
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out;
        ok = check(open_call(program, &(call_start){.name = ta_text("main"),
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK,
            "open a session for the private-result fuel check");
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        uint64_t runs = 0;
        bool bounded = true;
        while (ok && status == TA_TINYSCRIPT_YIELD && runs < 1000000) {
            status = ta_tinyscript_run(session, budgets[budget], &out);
            ++runs;
            bounded = bounded && out.instructions <= budgets[budget];
        }
        ok = ok && check(bounded && runs < 1000000, "each private-result fuel slice stays within its budget") &&
            check(status == TA_TINYSCRIPT_DONE && out.has_result && out.number == expected,
                "the private-result program returns the same value across fuel budgets");
        if (session) ta_tinyscript_session_close(session);
    }
    if (ok) {
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out;
        ok = check(open_call(program, &(call_start){.name = ta_text("main"),
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(session, 0, &out) == TA_TINYSCRIPT_YIELD && out.instructions == 0,
            "a zero-fuel run pauses at once in a private-result call");
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(session, 100000, &out);
        ok = ok && check(status == TA_TINYSCRIPT_DONE && out.has_result && out.number == expected,
            "the private-result program resumes after a zero-fuel pause");
        if (session) ta_tinyscript_session_close(session);
    }
    if (ok) {
        ta_tinyscript_session *session = NULL;
        ta_tinyscript_step out;
        ok = check(open_call(program, &(call_start){.name = ta_text("main"),
                .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK,
            "open a session for the private-result collection check");
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        uint32_t collections = 0;
        bool collected = true;
        while (ok && status == TA_TINYSCRIPT_YIELD) {
            status = ta_tinyscript_run(session, 7, &out);
            if (status == TA_TINYSCRIPT_YIELD) {
                ta_tinyscript_collection collection;
                collected = collected && ta_tinyscript_collect(session, &collection) == TA_TINYSCRIPT_OK;
                ++collections;
            }
        }
        ok = ok && check(collected && collections > 0 && status == TA_TINYSCRIPT_DONE && out.has_result && out.number == expected,
            "private-result lanes survive collections while paused");
        if (session) ta_tinyscript_session_close(session);
    }
    static const uint32_t offload_at[] = {1, 5, 41, 257};
    for (size_t target = 0; target < sizeof offload_at / sizeof offload_at[0] && ok; ++target) {
        static uint8_t blob[1 << 20];
        ta_tinyscript_buffer offloaded = {blob, sizeof blob, 0};
        ta_tinyscript_engine *first = NULL, *second = NULL;
        ta_tinyscript_session *session = NULL, *back = NULL;
        ta_tinyscript_step out;
        ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
                &first) == TA_TINYSCRIPT_OK &&
            open_call(program, &(call_start){.name = ta_text("main"),
                .workspace = {memory.frames, RUN_BYTES, 0}, .engine = first}, &session) == TA_TINYSCRIPT_OK,
            "open a session for the private-result offload check");
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        uint32_t yields = 0;
        while (ok && status == TA_TINYSCRIPT_YIELD && yields < offload_at[target]) {
            status = ta_tinyscript_run(session, 5, &out);
            if (status == TA_TINYSCRIPT_YIELD) ++yields;
        }
        ok = ok && check(status == TA_TINYSCRIPT_YIELD && yields == offload_at[target] &&
            ta_tinyscript_session_offload(session, NULL, &offloaded) == TA_TINYSCRIPT_OK && offloaded.length != 0,
            "offload a session paused in a private-result call");
        if (session) ta_tinyscript_session_close(session);
        session = NULL;
        if (first) ta_tinyscript_engine_close(first);
        first = NULL;
        if (ok) {
            ok = check(ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0}},
                    &second) == TA_TINYSCRIPT_OK &&
                ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = second,
                    .workspace = {memory.frames, RUN_BYTES, 0}, .image = {blob, offloaded.length}}, &back, NULL) == TA_TINYSCRIPT_OK,
                "reload the paused private-result session");
            status = TA_TINYSCRIPT_YIELD;
            while (ok && status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(back, 5, &out);
            ok = ok && check(status == TA_TINYSCRIPT_DONE && out.has_result && out.number == expected,
                "a private-result call offloaded mid-run resumes to the same value");
        }
        if (back) ta_tinyscript_session_close(back);
        if (second) ta_tinyscript_engine_close(second);
    }
    return ok;
}

#include "embedding/compiler.inc"
