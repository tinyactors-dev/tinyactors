/* WebAssembly images prepare and are validated; they run only in a WebAssembly host. */
#include "support.h"

/* The runtime sizes its function table from the image: 600 defined functions, each returning its
 * index, and a main that calls and sums them all, prepare. */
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

static void wasm_put(ta_buffer *out, const void *data, size_t length)
{
    memcpy(out->data + out->length, data, length);
    out->length += length;
}

static void wasm_put_byte(ta_buffer *out, uint8_t value)
{
    out->data[out->length++] = value;
}

static void wasm_put_name(ta_buffer *out, const char *name)
{
    size_t length = strlen(name);
    wasm_unsigned(out, (uint32_t)length);
    wasm_put(out, name, length);
}

typedef struct {
    const uint8_t *arguments, *results;
    uint32_t argument_count, result_count;
} wasm_type_spec;

static void wasm_put_type(ta_buffer *out, wasm_type_spec type)
{
    wasm_put_byte(out, 0x60);
    wasm_unsigned(out, type.argument_count);
    wasm_put(out, type.arguments, type.argument_count);
    wasm_unsigned(out, type.result_count);
    wasm_put(out, type.results, type.result_count);
}

static void wasm_put_code(ta_buffer *out, const uint8_t *code, size_t length)
{
    wasm_unsigned(out, (uint32_t)length);
    wasm_put(out, code, length);
}

static void wasm_start(ta_buffer *out)
{
    out->length = 0;
    wasm_put_byte(out, 0);
    wasm_put_byte(out, 'a');
    wasm_put_byte(out, 's');
    wasm_put_byte(out, 'm');
    wasm_put_byte(out, 1);
    wasm_put_byte(out, 0);
    wasm_put_byte(out, 0);
    wasm_put_byte(out, 0);
}

static ta_tinyscript_status wasm_open_module(regions memory, ta_buffer *module)
{
    ta_tinyscript_program_request request = {.image = {module->data, module->length},
        .workspace = {memory.module, MODULE_BYTES, 0}, .inspection = 1};
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_status status = ta_tinyscript_program_open(&request, &program, NULL);
    if (program != NULL) ta_tinyscript_program_close(program);
    return status;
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
    ta_tinyscript_program_request prepare = {.image = {image, out.length}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    return check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK,
                 "an image of more than 256 functions prepares");
}

/* Tail transfers have the caller's result type, valid targets and a typed table selector. */
static int wasm_tail_transfers(regions memory)
{
    uint8_t direct[] = {
        0,97,115,109,1,0,0,0,
        1,9,2,96,0,1,124,96,0,1,127,
        3,3,2,0,0,
        7,8,1,4,'m','a','i','n',0,0,
        10,10,2,4,0,18,1,11,3,0,0,11
    };
    ta_tinyscript_program_request request = {.image = {direct, sizeof direct},
        .workspace = {memory.module, MODULE_BYTES, 0}, .inspection = true};
    ta_tinyscript_prepare_result module;
    if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK,
               "return_call validates and prepares for inspection")) return 0;
    direct[sizeof direct - 6] = 2; /* Unknown callee. */
    if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
               "return_call refuses an unknown function")) return 0;
    direct[sizeof direct - 6] = 1;
    direct[23] = 1; /* The callee returns i32 while the caller returns f64. */
    if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
               "return_call refuses a mismatched result")) return 0;

    uint8_t indirect[] = {
        0,97,115,109,1,0,0,0,
        1,9,2,96,0,1,124,96,0,1,127,
        3,2,1,0,
        4,4,1,112,0,1,
        7,8,1,4,'m','a','i','n',0,0,
        10,9,1,7,0,65,0,19,0,0,11
    };
    request.image = (ta_bytes){indirect, sizeof indirect};
    if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK,
               "return_call_indirect validates and prepares for inspection")) return 0;
    for (uint8_t type = 1; type <= 2; ++type) {
        indirect[sizeof indirect - 3] = type;
        if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
                   "return_call_indirect refuses a mismatched or unknown signature")) return 0;
    }
    indirect[sizeof indirect - 3] = 0;
    indirect[sizeof indirect - 2] = 1;
    if (!check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
               "return_call_indirect refuses an unknown table")) return 0;
    indirect[sizeof indirect - 2] = 0;
    indirect[sizeof indirect - 6] = 66; /* An i64 table selector. */
    return check(ta_tinyscript_program_open(&request, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
                 "return_call_indirect requires an i32 selector");
}

/* 'step' increments a mutable i32 by an immutable i32; writes to the immutable global or to one
 * that does not exist are refused. */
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
    ta_tinyscript_program_request prepare = {.image = {bytes, sizeof bytes}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK, "WASM globals prepare")) return 0;
    bytes[sizeof bytes - 5] = 0; /* global.set immutable */
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) != TA_TINYSCRIPT_OK, "immutable global write rejected")) return 0;
    bytes[sizeof bytes - 5] = 2;
    return check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) != TA_TINYSCRIPT_OK, "unknown global index rejected");
}

/* Bulk memory is inspection-only, like other WASM instructions. Both operations
 * consume three i32s, require memory zero and mark the image memory writable. */
static int wasm_bulk_memory(regions memory)
{
    enum { VALID, NO_MEMORY, DESTINATION, SOURCE, BAD_OPERATION, WIDE_OPERATION,
        DESTINATION_TYPE, SOURCE_TYPE, LENGTH_TYPE, UNDERFLOW, TRUNCATED_OPERATION,
        TRUNCATED_MEMORY, SCENARIOS };
    for (uint32_t operation = TA_MEMORY_COPY; operation <= TA_MEMORY_FILL; ++operation) {
        for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
            if (operation == TA_MEMORY_FILL && scenario == SOURCE) continue;
            static const uint8_t header[] = {0,97,115,109,1,0,0,0,
                1,4,1,96,0,0, 3,2,1,0};
            uint8_t instructions[] = {0,65,0,65,1,65,8,TA_OP_BULK_MEMORY,0,0,0,11};
            instructions[8] = (uint8_t)operation;
            size_t length = sizeof instructions;
            if (operation == TA_MEMORY_FILL) instructions[--length - 1] = TA_OP_END;
            if (scenario == DESTINATION) instructions[9] = 1;
            if (scenario == SOURCE) instructions[10] = 1;
            if (scenario == BAD_OPERATION) instructions[8] = 12;
            if (scenario == WIDE_OPERATION) {
                /* 0x10a is not memory.copy; do not truncate the subopcode. */
                instructions[8] = 0x8a;
                instructions[9] = 2;
            }
            if (scenario >= DESTINATION_TYPE && scenario <= LENGTH_TYPE)
                instructions[1 + 2 * (scenario - DESTINATION_TYPE)] = TA_OP_I64_CONST;
            if (scenario == UNDERFLOW) {
                memmove(instructions + 1, instructions + 3, length - 3);
                length -= 2;
            }
            if (scenario == TRUNCATED_OPERATION) { instructions[8] = 0x80; length = 9; }
            if (scenario == TRUNCATED_MEMORY) { instructions[9] = 0x80; length = 10; }
            ta_buffer out = {memory.image, IMAGE_BYTES, sizeof header};
            memcpy(out.data, header, sizeof header);
            if (scenario != NO_MEMORY) {
                uint8_t declaration[] = {1,0,1};
                ta_buffer body = {declaration, sizeof declaration, sizeof declaration};
                wasm_section(&out, 5, &body);
            }
            uint8_t code[2 + sizeof instructions];
            ta_buffer body = {code, sizeof code, 0};
            wasm_unsigned(&body, 1);
            wasm_unsigned(&body, (uint32_t)length);
            memcpy(body.data + body.length, instructions, length);
            body.length += length;
            wasm_section(&out, 10, &body);
            ta_tinyscript_program_request request = {.image = {out.data, out.length},
                .workspace = {memory.module, MODULE_BYTES, 0}, .inspection = true};
            ta_tinyscript_prepare_result prepared;
            ta_tinyscript_status status = ta_tinyscript_program_open(&request, &prepared.module, &prepared.diagnostic);
            if (!check(status == (scenario == VALID ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID),
                       "bulk memory validates only declared memory zero and three i32 operands")) return 0;
            if (scenario != VALID) continue;
            ta_buffer listing = {memory.frames, RUN_BYTES - 1, 0};
            if (!check(prepared.module->memory_writable &&
                       ta_tinyscript_disassemble(prepared.module, &listing) == TA_TINYSCRIPT_OK,
                       "bulk memory marks writes and disassembles")) return 0;
            listing.data[listing.length] = 0;
            if (!check(strstr((const char *)listing.data, operation == TA_MEMORY_COPY ?
                             "memory.copy 0 0\n" : "memory.fill 0\n") != NULL,
                       "bulk memory listing names the operation and its memory indices")) return 0;
            /* Merge the same body against an exported runtime memory, then
             * compare the actual code section, not its embedded guest bytes. */
            static const uint8_t runtime[] = {0,97,115,109,1,0,0,0,
                5,3,1,0,1, 7,10,1,6,'m','e','m','o','r','y',2,0};
            uint8_t imported[] = {1,10,'t','i','n','y','s','c','r','i','p','t',
                6,'m','e','m','o','r','y',2,0,1};
            out.length = sizeof header - 4; /* Before the function section. */
            ta_buffer imports = {imported, sizeof imported, sizeof imported};
            wasm_section(&out, 2, &imports);
            memcpy(out.data + out.length, header + sizeof header - 4, 4);
            out.length += 4;
            wasm_section(&out, 10, &body);
            ta_tinyscript_merge_request merge = {{runtime, sizeof runtime}, {out.data, out.length},
                {memory.compilation, COMPILE_BYTES, 0}};
            ta_buffer merged = {memory.other_frames, RUN_BYTES, 0};
            if (!check(ta_tinyscript_merge(&merge, &merged) == TA_TINYSCRIPT_OK,
                       "merge preserves bulk-memory instructions")) return 0;
            ta_input sections = {{merged.data, merged.length}, 8, false};
            bool found = false;
            while (!sections.failed && sections.position < sections.bytes.length) {
                uint8_t kind = ta_byte(&sections);
                uint32_t size = ta_unsigned(&sections);
                ta_bytes section = ta_slice(&sections, size);
                if (kind == 10) found = ta_equal(section, (ta_bytes){body.data, body.length});
            }
            if (!check(!sections.failed && found, "merged code retains exact bulk-memory operands")) return 0;
        }
    }
    return 1;
}

/* Release invalidates and poisons the allocation, but keeps the backing region alive so the test
 * can reject a diagnostic into it without ever reading released diagnostic text. */
static void *poison_allocate(void *context, size_t size, size_t alignment)
{
    ta_buffer *storage = context;
    (void)alignment;
    if (storage->length || size > storage->capacity) return NULL;
    storage->length = size;
    return storage->data;
}

static void poison_release(void *context, void *pointer, size_t size)
{
    ta_buffer *storage = context;
    memset(pointer, 0xa5, size);
    storage->length = 0;
}

/* An unknown Tinyscript section is refused: named in caller workspace, static in allocator mode.
 * The image may need what it says; a custom section of another tool's is skipped. */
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
    ta_tinyscript_program_request prepare = {.image = {bytes, sizeof bytes}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result module;
    for (uint32_t inspection = 0; inspection < 2; ++inspection) {
        prepare.inspection = inspection;
        if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID &&
                   !module.module && module.diagnostic.message &&
                   strcmp(module.diagnostic.message, "unknown image section tinyscript.future") == 0,
                   "caller workspace keeps the unknown section's name in either inspection mode")) return 0;
        uint32_t offset = module.diagnostic.offset;
        ta_buffer storage = {memory.compilation, COMPILE_BYTES, 0};
        ta_tinyscript_program_request owned = {.image = prepare.image, .inspection = inspection,
            .allocator = {&storage, poison_allocate, poison_release}};
        ta_tinyscript_status status = ta_tinyscript_program_open(&owned, &module.module, &module.diagnostic);
        uintptr_t message = (uintptr_t)module.diagnostic.message;
        bool outside = message < (uintptr_t)storage.data || message >= (uintptr_t)(storage.data + storage.capacity);
        if (!check(status == TA_TINYSCRIPT_INVALID && !module.module && !storage.length && storage.data[0] == 0xa5 &&
                   outside && module.diagnostic.message && strcmp(module.diagnostic.message, "unknown image section") == 0 &&
                   module.diagnostic.offset == offset,
                   "allocator refusal keeps a static diagnostic after released-storage poisoning")) return 0;

        bytes[0] = 0xff;
        status = ta_tinyscript_program_open(&owned, &module.module, &module.diagnostic);
        bytes[0] = 0;
        message = (uintptr_t)module.diagnostic.message;
        outside = message < (uintptr_t)storage.data || message >= (uintptr_t)(storage.data + storage.capacity);
        if (!check(status == TA_TINYSCRIPT_INVALID && !module.module && !storage.length && storage.data[0] == 0xa5 &&
                   outside && module.diagnostic.message &&
                   strcmp(module.diagnostic.message, "invalid or unsupported program image") == 0,
                   "allocator ownership does not mask a malformed image with an unknown-section diagnostic")) return 0;
    }
    prepare.inspection = 0;
    memcpy(bytes + 30, "othertools", 10); /* Another tool's section: othertools.future. */
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK,
               "a custom section of another tool is skipped")) return 0;

    /* Valid register metadata still cannot turn WebAssembly into a hybrid image, whether it
     * precedes or follows the declarations and code. Both records describe zero entries. */
    static const char *const native_sections[] = {"tinyscript.bc", "tinyscript.bc-positions"};
    for (size_t i = 0; i < sizeof native_sections / sizeof native_sections[0]; ++i) {
        ta_bytes name = ta_text(native_sections[i]);
        ta_buffer body = {memory.compilation, COMPILE_BYTES, 0};
        wasm_unsigned(&body, (uint32_t)name.length);
        memcpy(body.data + body.length, name.data, name.length);
        body.length += name.length;
        body.data[body.length++] = 1; /* Version. */
        body.data[body.length++] = 0; /* Bytecode entries, or position-file names. */
        if (i) body.data[body.length++] = 0; /* Position entries. */
        for (unsigned trailing = 0; trailing < 2; ++trailing) {
            ta_buffer out = {memory.image, IMAGE_BYTES, 0};
            size_t prefix = trailing ? sizeof bytes : 8;
            memcpy(out.data, bytes, prefix);
            out.length = prefix;
            wasm_section(&out, 0, &body);
            memcpy(out.data + out.length, bytes + prefix, sizeof bytes - prefix);
            out.length += sizeof bytes - prefix;
            prepare.image = (ta_bytes){out.data, out.length};
            if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_INVALID,
                       "WebAssembly refuses native register metadata in either section order")) return 0;
        }
    }
    /* This is real listing-only WASM, not a hybrid function's missing-bytecode stub. */
    static const uint8_t trapping[] = {
        0,97,115,109,1,0,0,0, 1,4,1,96,0,0, 3,2,1,0,
        7,8,1,4,'m','a','i','n',0,0, 10,5,1,3,0,0,11
    };
    prepare.image = (ta_bytes){trapping, sizeof trapping};
    if (!check(ta_tinyscript_program_open(&prepare, &module.module, &module.diagnostic) == TA_TINYSCRIPT_OK &&
                 module.module->functions[0].count == 2 && module.module->functions[0].instructions &&
                 !module.module->functions[0].bc,
                 "listing-only WebAssembly decodes unreachable and end without a bytecode fallback")) return 0;
    call_start call = {.name = ta_text("main"), .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_session *session;
    if (!check(open_call(module.module, &call, &session) == TA_TINYSCRIPT_OK, "open a listing-only call")) return 0;
    ta_tinyscript_step outcome;
    int passed = check(ta_tinyscript_run(session, 10, &outcome) == TA_TINYSCRIPT_UNSUPPORTED && outcome.instructions == 0,
                       "a listing's unreachable is not executed or charged as a register trap");
    return check(ta_tinyscript_session_close(session) == TA_TINYSCRIPT_OK, "close the refused listing call") && passed;
}

/* (param i64) (result i64): an i64 argument is an I64 value of all eight bytes. */
static int exact_wasm_words(regions memory)
{
    static const uint8_t module[] = {
        0,97,115,109,1,0,0,0, 1,6,1,96,1,126,1,126, 3,3,2,0,0,
        7,8,1,4,'m','a','i','n',0,1,
        10,28,2,4,0,32,0,11,
        21,1,1,126,32,0,16,0,33,1,2,126,66,42,32,1,191,189,12,0,11,11
    };
    ta_tinyscript_program_request prepare = {.image = {module, sizeof module}, .workspace = {memory.module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result image;
    if (!check(ta_tinyscript_program_open(&prepare, &image.module, &image.diagnostic) == TA_TINYSCRIPT_OK, "prepare two i64 functions")) return 0;
    call_start request = { 
        .name = ta_text("main"), .argument_count = 1, .workspace = {memory.frames, RUN_BYTES, 0}
    };
    ta_tinyscript_session *state;
    double zero = 0;
    request.arguments = &zero;
    if (!check(open_call(image.module, &request, &state) == TA_TINYSCRIPT_INVALID && state == NULL,
               "an i64 lane refuses a number value")) return 0;
    request.arguments = NULL;
    uint8_t payload[] = {1,0,0,0,0,0,0xf0,0x7f};
    ta_tinyscript_value argument = {.kind = TA_TINYSCRIPT_I64_VALUE, .bytes = {payload, 7}};
    request.values = &argument;
    if (!check(open_call(image.module, &request, &state) == TA_TINYSCRIPT_INVALID,
               "reject truncated i64 argument")) return 0;
    return 1;
}

/* Native WASM multi-value types belong only to private direct-called entries: a defined
 * unexported, untabled function. Malformed uses (export, table, tail call, indirect call,
 * imported, start, short return) are refused before execution. */
static int wasm_multi_results(regions memory)
{
    static const uint8_t multi_results[] = {TA_BOOLEAN, TA_NUMBER};
    static const uint8_t i32_result[] = {TA_BOOLEAN};
    static const uint8_t number_argument[] = {TA_NUMBER};
    static const uint8_t callee[] = {0, 0x41, 7, 0x44, 0,0,0,0,0,0,0xf8,0x3f, 0x0b};
    static const uint8_t caller[] = {2, 1, 0x7f, 1, 0x7c, 0x10, 0, 0x21, 1, 0x21, 0, 0x20, 0, 0x0b};
    ta_buffer module = {memory.image, IMAGE_BYTES, 0};
    ta_buffer body = {memory.compilation, COMPILE_BYTES, 0};
    wasm_type_spec multi = {NULL, multi_results, 0, 2};
    wasm_type_spec single = {NULL, i32_result, 0, 1};

    /* Valid: private multi-result callee, exported ordinary caller. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 2); wasm_put_type(&body, multi); wasm_put_type(&body, single);
    wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 2); wasm_unsigned(&body, 0); wasm_unsigned(&body, 1);
    wasm_section(&module, 3, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_name(&body, "main"); wasm_put_byte(&body, 0);
    wasm_unsigned(&body, 1); wasm_section(&module, 7, &body);
    body.length = 0; wasm_unsigned(&body, 2); wasm_put_code(&body, callee, sizeof callee);
    wasm_put_code(&body, caller, sizeof caller); wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_OK,
               "a private multi-result function and its direct caller validate")) return 0;

    /* Exported multi-result function. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 2); wasm_put_type(&body, multi); wasm_put_type(&body, single);
    wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_unsigned(&body, 0); wasm_section(&module, 3, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_name(&body, "main"); wasm_put_byte(&body, 0);
    wasm_unsigned(&body, 0); wasm_section(&module, 7, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_code(&body, callee, sizeof callee);
    wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "an exported multi-result function is refused")) return 0;

    /* Tabled multi-result function. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_type(&body, multi); wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_unsigned(&body, 0); wasm_section(&module, 3, &body);
    body.length = 0; wasm_put_byte(&body, 1); wasm_put_byte(&body, 0x70); wasm_put_byte(&body, 0);
    wasm_put_byte(&body, 1); wasm_section(&module, 4, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_byte(&body, 0); wasm_put_byte(&body, 0x41);
    wasm_put_byte(&body, 0); wasm_put_byte(&body, 0x0b); wasm_unsigned(&body, 1); wasm_unsigned(&body, 0);
    wasm_section(&module, 9, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_code(&body, callee, sizeof callee);
    wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "a table-addressed multi-result function is refused")) return 0;

    /* return_call to a multi-result function. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_type(&body, multi); wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 2); wasm_unsigned(&body, 0); wasm_unsigned(&body, 0);
    wasm_section(&module, 3, &body);
    static const uint8_t tail[] = {0, 0x12, 0, 0x0b};
    body.length = 0; wasm_unsigned(&body, 2); wasm_put_code(&body, callee, sizeof callee);
    wasm_put_code(&body, tail, sizeof tail); wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "return_call to a multi-result function is refused")) return 0;

    /* call_indirect through a multi-result type. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_type(&body, multi); wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_unsigned(&body, 0); wasm_section(&module, 3, &body);
    body.length = 0; wasm_put_byte(&body, 1); wasm_put_byte(&body, 0x70); wasm_put_byte(&body, 0);
    wasm_put_byte(&body, 1); wasm_section(&module, 4, &body);
    static const uint8_t indirect[] = {0, 0x41, 0, 0x11, 0, 0, 0x0b};
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_code(&body, indirect, sizeof indirect);
    wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "call_indirect through a multi-result type is refused")) return 0;

    /* Short return from a two-result function. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_type(&body, multi); wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_unsigned(&body, 0); wasm_section(&module, 3, &body);
    static const uint8_t short_body[] = {0, 0x41, 7, 0x0b};
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_code(&body, short_body, sizeof short_body);
    wasm_section(&module, 10, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "a short multi-result return is refused")) return 0;

    /* Multi-result import. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1);
    wasm_put_type(&body, (wasm_type_spec){number_argument, multi_results, 1, 2});
    wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_name(&body, "tinyscript");
    wasm_put_name(&body, "log_number"); wasm_put_byte(&body, 0); wasm_unsigned(&body, 0);
    wasm_section(&module, 2, &body);
    if (!check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
               "a multi-result import is refused")) return 0;

    /* Multi-result start function. */
    wasm_start(&module);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_type(&body, multi); wasm_section(&module, 1, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_unsigned(&body, 0); wasm_section(&module, 3, &body);
    body.length = 0; wasm_unsigned(&body, 0); wasm_section(&module, 8, &body);
    body.length = 0; wasm_unsigned(&body, 1); wasm_put_code(&body, callee, sizeof callee);
    wasm_section(&module, 10, &body);
    return check(wasm_open_module(memory, &module) == TA_TINYSCRIPT_INVALID,
                 "a multi-result start function is refused");
}

#include "embedding/wasm.inc"
