/* The compiler: runtime compilation, library images, small workspaces, resumable compilation and image targets. */
#include "support.h"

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
        passed = passed && check(run_to_end(realm, (slot_call){.name = round ? "huge" : "imports", .slot = 0}, &out) == TA_TINYSCRIPT_UNSUPPORTED &&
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

/* A compile request's files (d-compile-rounds): without a resolver, an import reads them by name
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
                   ta_equal((ta_bytes){utf8.data, utf8.length}, ta_text("25.00 EUR rejected till-3")),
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
    /* The image has no register code: it prepares, and runs in a WebAssembly host only. */
    return check(ta_tinyscript_invoke(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
                 ta_tinyscript_run(state, 1000, &outcome) == TA_TINYSCRIPT_UNSUPPORTED, "a --target wasm image does not run here");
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
    ta_tinyscript_source input = {ta_text("orders-target.ts"), ta_text(code_text)};
    ta_tinyscript_compile_request bad = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
        .target = 99u};
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&bad, &compiled) == TA_TINYSCRIPT_INVALID, "refuse unknown compile target")) return 0;

    /* Backend B only (--target=wasm): omits tinyscript.bc, prepares (to be listed), and runs in a
     * WebAssembly host only. */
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
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_UNSUPPORTED,
               "wasm-only target does not run here")) return 0;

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
    /* A workspace too small for any step is LIMIT, never a malformed image; the smallest that prepares
     * runs main on its register code, whose stub bodies never run. */
    size_t smallest = 0;
    for (size_t size = 1024; size <= MODULE_BYTES && !smallest; size += size / 16 + 64) {
        prepare.workspace = (ta_tinyscript_buffer){memory.module, size, 0};
        ta_tinyscript_status status = ta_tinyscript_prepare(&prepare, &prepared);
        if (!check(status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_LIMIT, "a small prepare workspace is LIMIT"))
            return 0;
        if (status == TA_TINYSCRIPT_OK) smallest = size;
    }
    if (!check(smallest && ta_tinyscript_invoke(prepared.module, &invoke, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 55,
               "the smallest workspace that prepares runs register code")) return 0;
    prepare.workspace = (ta_tinyscript_buffer){memory.module, MODULE_BYTES, 0};
    if (!check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_OK, "prepare bytecode target again")) return 0;
    for (uint64_t budget = 1; budget <= 32; ++budget) {
        if (ta_tinyscript_invoke(prepared.module, &invoke, &state) != TA_TINYSCRIPT_OK) return 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
        while (status == TA_TINYSCRIPT_YIELD) status = ta_tinyscript_run(state, budget, &outcome);
        if (!check(status == TA_TINYSCRIPT_DONE && outcome.number == 55, "register code matches across fuel budgets")) return 0;
    }
    ta_tinyscript_invoke_request boom_call = {.host_protocol = host_protocol, .name = ta_text("boom"), .workspace = {memory.frames, RUN_BYTES, 0}};
    if (!check(ta_tinyscript_invoke(prepared.module, &boom_call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 10000, &outcome) == TA_TINYSCRIPT_THROWN, "register code throws on null read")) return 0;
    uint8_t error_bytes[256];
    ta_buffer error_storage = {error_bytes, sizeof error_bytes, 0};
    ta_tinyscript_exception exception = {0};
    if (!check(ta_tinyscript_read_exception(state, &error_storage, &exception) == TA_TINYSCRIPT_OK &&
               ta_equal(exception.file, ta_text("orders-target.ts")) && exception.line == 9,
               "register code reports accurate exception source position")) return 0;

    /* Corrupt tinyscript.bc version byte: prepare must refuse cleanly. */
    size_t version_pos = bc_at + ta_text("tinyscript.bc").length;
    uint8_t saved = compiled.image.data[version_pos];
    compiled.image.data[version_pos] = 99;
    int rejected = check(ta_tinyscript_prepare(&prepare, &prepared) == TA_TINYSCRIPT_INVALID,
                         "reject malformed tinyscript.bc section");
    compiled.image.data[version_pos] = saved;
    return rejected;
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

/* An unannotated export parameter the body passes on to what takes any value (new Set(b), a call of
 * it) takes any value from the host; one only arithmetic reads stays a number, which a raw double
 * reaches. */
static int export_parameter_widening(regions memory)
{
    ta_tinyscript_source input = {ta_text("lines.js"), ta_text(
        "export function distinct(skus) { return new Set(skus).size; } "
        "export function cents(total) { return Math.round(total * 100); }")};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result code = {.image = {memory.image, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &code) == TA_TINYSCRIPT_OK, "compile exports with unannotated parameters")) return 0;
    ta_tinyscript_prepare_request prepare = {{code.image.data, code.image.length}, {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_prepare(&prepare, &image) == TA_TINYSCRIPT_OK, "prepare exports with unannotated parameters")) return 0;
    const uint8_t units[] = {'a', 0, 'b', 0, 'c', 0, 'a', 0};
    ta_tinyscript_value skus = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {units, sizeof units}};
    ta_tinyscript_invoke_request call = {.host_protocol = host_protocol, .name = ta_text("distinct"), .argument_count = 1,
                                         .workspace = {memory.frames, RUN_BYTES, 0}, .values = &skus};
    ta_tinyscript_invocation *state;
    ta_tinyscript_outcome outcome;
    if (!check(ta_tinyscript_invoke_values(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 3,
               "a parameter passed to new Set takes the host's string as it is")) return 0;
    double total = 12.345;
    call = (ta_tinyscript_invoke_request){.host_protocol = host_protocol, .name = ta_text("cents"), .argument_count = 1,
                                          .workspace = {memory.frames, RUN_BYTES, 0}, .arguments = &total};
    if (!check(ta_tinyscript_invoke(image.module, &call, &state) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_run(state, 100000, &outcome) == TA_TINYSCRIPT_DONE && outcome.number == 1235,
               "a parameter only arithmetic and Math read stays a number a raw double reaches")) return 0;
    call.name = ta_text("distinct");
    return check(ta_tinyscript_invoke(image.module, &call, &state) == TA_TINYSCRIPT_UNSUPPORTED,
                 "a widened parameter is no scalar entry point");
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

#include "embedding/compiler.inc"
