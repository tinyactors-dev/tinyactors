/* WebAssembly images: start, functions, globals, sections, memory and numbers. */
#include "support.h"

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

#include "embedding/wasm.inc"
