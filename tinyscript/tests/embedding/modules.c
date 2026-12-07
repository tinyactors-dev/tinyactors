/* Modules: evaluation, namespaces and indirect calls. */
#include "support.h"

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

#include "embedding/modules.inc"
