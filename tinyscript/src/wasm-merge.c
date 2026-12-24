/* One WebAssembly module from a --target wasm module and tinyscript-runtime.wasm
 * (docs/wasm-host.md, one module). The runtime's sections come first and keep their indices, but for
 * the functions nothing reaches, which go; the module's follow, its indices moved past the runtime's.
 * The module's imports of the runtime's intrinsics become calls of the runtime's functions, its
 * memory and exception tag the runtime's. Its sections, with locals instead of code, go in custom
 * section tinyscript.metadata, which the runtime prepares (ta_wasm_host_open). Nothing but the two
 * modules is read: no linker. */
#include "runtime.h"

enum {
    TA_MERGE_CUSTOM = 0, TA_MERGE_TYPE = 1, TA_MERGE_IMPORT = 2, TA_MERGE_FUNCTION = 3, TA_MERGE_TABLE = 4,
    TA_MERGE_MEMORY = 5, TA_MERGE_GLOBAL = 6, TA_MERGE_EXPORT = 7, TA_MERGE_START = 8, TA_MERGE_ELEMENT = 9,
    TA_MERGE_CODE = 10, TA_MERGE_DATA = 11, TA_MERGE_DATA_COUNT = 12, TA_MERGE_TAG = 13, TA_MERGE_SECTIONS = 14,
    TA_MERGE_LOCALS = 14,
    TA_MERGE_EXTERNAL_FUNCTION = 0, TA_MERGE_EXTERNAL_TABLE = 1, TA_MERGE_EXTERNAL_MEMORY = 2,
    TA_MERGE_EXTERNAL_GLOBAL = 3, TA_MERGE_EXTERNAL_TAG = 4,
};
static const uint32_t TA_MERGE_REMOVED = UINT32_MAX; /* A function the merged module leaves out. */

/* One input module: its sections, and the counts of each index space. */
typedef struct {
    ta_bytes bytes;
    ta_bytes sections[TA_MERGE_SECTIONS]; /* Each known section's contents, after its size. */
    uint32_t types, imports, function_imports, functions, tables, table_imports, globals, global_imports;
    uint32_t tags, tag_imports, elements;
    ta_bytes *bodies; /* Each defined function's body (code section). */
    uint32_t *function_types; /* Each defined function's type (function section). */
    size_t widest; /* The longest body. */
} ta_merge_module;

/* How one input's indices become the merged module's. */
typedef struct {
    const uint32_t *functions; /* By the input's function index; TA_MERGE_REMOVED for one dropped. */
    const uint32_t *tables, *tags;
    uint32_t types, globals, elements;
    /* Reachability: while reach is set, every function index found is marked there and queued. */
    uint8_t *reach;
    uint32_t *queue, *queued;
} ta_merge_map;

/* An instruction stream being copied with its indices moved. */
typedef struct {
    ta_input input;
    ta_writer *output;
    const ta_merge_map *map;
} ta_merge_code;

static ta_bytes ta_merge_rest(const ta_input *input)
{
    return (ta_bytes){input->bytes.data + input->position, input->bytes.length - input->position};
}

static uint32_t ta_merge_function(const ta_merge_map *map, uint32_t index)
{
    if (map->reach && !map->reach[index]) {
        map->reach[index] = 1;
        map->queue[(*map->queued)++] = index;
    }
    return map->functions ? map->functions[index] : index;
}

/* A signed LEB128 number copied as it is (a constant, a heap type). */
static void ta_merge_copy_signed(ta_merge_code *code)
{
    uint8_t byte;
    do {
        byte = ta_byte(&code->input);
        ta_write_byte(code->output, byte);
    } while ((byte & 128) && !code->input.failed);
}

static void ta_merge_copy_unsigned(ta_merge_code *code)
{
    ta_write_unsigned(code->output, ta_unsigned(&code->input));
}

static void ta_merge_copy_bytes(ta_merge_code *code, size_t count)
{
    ta_write(code->output, ta_slice(&code->input, count));
}

/* A signed LEB128 number of up to 33 bits. */
static int64_t ta_merge_signed(ta_input *input)
{
    int64_t value = 0;
    unsigned shift = 0;
    uint8_t byte;
    do {
        byte = ta_byte(input);
        value |= (int64_t)(byte & 127) << shift;
        shift += 7;
    } while ((byte & 128) && shift < 35 && !input->failed);
    if (shift < 64 && (byte & 64)) value |= -((int64_t)1 << shift);
    return value;
}

/* A block's type: empty, one value type, or a type index. */
static void ta_merge_block_type(ta_merge_code *code)
{
    size_t at = code->input.position;
    uint8_t first = at < code->input.bytes.length ? code->input.bytes.data[at] : 0;
    if (first == 0x40 || (first >= 0x6f && first <= 0x7f) || first == 0x69) {
        ta_write_byte(code->output, ta_byte(&code->input));
        return;
    }
    int64_t index = ta_merge_signed(&code->input);
    if (index < 0) code->input.failed = true;
    ta_write_signed(code->output, (int32_t)(index + code->map->types));
}

static void ta_merge_memarg(ta_merge_code *code)
{
    uint32_t align = ta_unsigned(&code->input);
    ta_write_unsigned(code->output, align);
    if (align & 64) ta_merge_copy_unsigned(code); /* A memory index (multiple memories). */
    ta_merge_copy_unsigned(code);
}

/* The 0xfc instructions: saturating truncations, bulk memory and tables. */
static bool ta_merge_prefixed(ta_merge_code *code)
{
    const ta_merge_map *map = code->map;
    uint32_t operation = ta_unsigned(&code->input);
    ta_write_unsigned(code->output, operation);
    switch (operation) {
    case 8: ta_merge_copy_unsigned(code); ta_merge_copy_unsigned(code); return true; /* memory.init */
    case 9: ta_merge_copy_unsigned(code); return true;                                  /* data.drop */
    case 10: ta_merge_copy_unsigned(code); ta_merge_copy_unsigned(code); return true;  /* memory.copy */
    case 11: ta_merge_copy_unsigned(code); return true;                                 /* memory.fill */
    case 12:                                                                             /* table.init */
        ta_write_unsigned(code->output, ta_unsigned(&code->input) + map->elements);
        ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]);
        return true;
    case 13: ta_write_unsigned(code->output, ta_unsigned(&code->input) + map->elements); return true;
    case 14:                                                                             /* table.copy */
        ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]);
        ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]);
        return true;
    case 15: case 16: case 17: ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]); return true;
    default: return operation <= 7;
    }
}

/* One instruction; false for one the merger does not know (SIMD, atomics, typed references). */
static bool ta_merge_instruction(ta_merge_code *code)
{
    const ta_merge_map *map = code->map;
    uint8_t opcode = ta_byte(&code->input);
    ta_write_byte(code->output, opcode);
    if ((opcode >= 0x45 && opcode <= 0xc4) || opcode <= 0x01 || opcode == 0x05 || opcode == 0x0a || opcode == 0x0b ||
        opcode == 0x0f || opcode == 0x19 || opcode == 0x1a || opcode == 0x1b || opcode == 0xd1)
        return true;
    switch (opcode) {
    case 0x02: case 0x03: case 0x04: case 0x06: ta_merge_block_type(code); return true;
    case 0x07: case 0x08: ta_write_unsigned(code->output, map->tags[ta_unsigned(&code->input)]); return true;
    case 0x09: case 0x0c: case 0x0d: case 0x18: case 0x20: case 0x21: case 0x22: ta_merge_copy_unsigned(code); return true;
    case 0x0e: { /* br_table: its labels, then the default. */
        uint32_t count = ta_unsigned(&code->input);
        ta_write_unsigned(code->output, count);
        for (uint32_t i = 0; i <= count && !code->input.failed; ++i) ta_merge_copy_unsigned(code);
        return true;
    }
    case 0x10: case 0x12: case 0xd2: ta_write_unsigned(code->output, ta_merge_function(map, ta_unsigned(&code->input))); return true;
    case 0x11: case 0x13:
        ta_write_unsigned(code->output, ta_unsigned(&code->input) + map->types);
        ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]);
        return true;
    case 0x1c: {
        uint32_t count = ta_unsigned(&code->input);
        ta_write_unsigned(code->output, count);
        ta_merge_copy_bytes(code, count);
        return true;
    }
    case 0x1f: {
        ta_merge_block_type(code);
        uint32_t count = ta_unsigned(&code->input);
        ta_write_unsigned(code->output, count);
        for (uint32_t i = 0; i < count && !code->input.failed; ++i) {
            uint8_t kind = ta_byte(&code->input);
            ta_write_byte(code->output, kind);
            if (kind < 2) ta_write_unsigned(code->output, map->tags[ta_unsigned(&code->input)]);
            ta_merge_copy_unsigned(code);
        }
        return true;
    }
    case 0x23: case 0x24: ta_write_unsigned(code->output, ta_unsigned(&code->input) + map->globals); return true;
    case 0x25: case 0x26: ta_write_unsigned(code->output, map->tables[ta_unsigned(&code->input)]); return true;
    case 0x3f: case 0x40: ta_merge_copy_unsigned(code); return true;
    case 0x41: case 0x42: case 0xd0: ta_merge_copy_signed(code); return true;
    case 0x43: ta_merge_copy_bytes(code, 4); return true;
    case 0x44: ta_merge_copy_bytes(code, 8); return true;
    case 0xfc: return ta_merge_prefixed(code);
    default:
        if (opcode >= 0x28 && opcode <= 0x3e) {
            ta_merge_memarg(code);
            return true;
        }
        return false;
    }
}

/* Instructions to the end of the input (a body) or through the end of an expression. */
static bool ta_merge_instructions(ta_merge_code *code, bool expression)
{
    while (code->input.position < code->input.bytes.length && !code->input.failed) {
        bool end = code->input.bytes.data[code->input.position] == 0x0b;
        if (!ta_merge_instruction(code)) return false;
        if (expression && end) return true;
    }
    return !code->input.failed && !expression;
}

static bool ta_merge_expression(ta_input *input, ta_writer *output, const ta_merge_map *map)
{
    ta_merge_code code = {*input, output, map};
    bool ok = ta_merge_instructions(&code, true);
    input->position = code.input.position;
    return ok;
}

/* A function body: its locals as they are, then its instructions. When requested, keep the original
 * locals declaration after linking, so metadata needs neither another decode nor another table. */
static bool ta_merge_body(ta_merge_code *code, ta_bytes *locals)
{
    uint32_t groups = ta_unsigned(&code->input);
    for (uint32_t i = 0; i < groups && !code->input.failed; ++i) {
        (void)ta_unsigned(&code->input);
        (void)ta_byte(&code->input);
    }
    if (code->input.failed) return false;
    /* Inspection compares the declaration with the executable prefix. Preserve
     * even the original width of padded LEB encodings in both places. */
    ta_bytes declaration = {code->input.bytes.data, code->input.position};
    ta_write(code->output, declaration);
    if (!ta_merge_instructions(code, false)) return false;
    if (locals) *locals = declaration;
    return true;
}

/* -- Reading the inputs --------------------------------------------------------------------------- */

/* The module's sections and function bodies: INVALID for bytes that are no such module, LIMIT when
 * the scratch has no room for its tables. */
static ta_tinyscript_status ta_merge_read(ta_merge_module *module, ta_arena *arena)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    if (module->bytes.length < sizeof header || !ta_equal((ta_bytes){module->bytes.data, sizeof header}, (ta_bytes){header, sizeof header}))
        return TA_TINYSCRIPT_INVALID;
    ta_input input = {module->bytes, sizeof header, false};
    while (input.position < input.bytes.length && !input.failed) {
        uint8_t kind = ta_byte(&input);
        ta_bytes section = ta_slice(&input, ta_unsigned(&input));
        if (kind >= TA_MERGE_SECTIONS) return TA_TINYSCRIPT_INVALID;
        if (kind != TA_MERGE_CUSTOM) module->sections[kind] = section;
    }
    if (input.failed) return TA_TINYSCRIPT_INVALID;
    ta_input types = {module->sections[TA_MERGE_TYPE], 0, false};
    module->types = module->sections[TA_MERGE_TYPE].length ? ta_unsigned(&types) : 0;
    ta_input imports = {module->sections[TA_MERGE_IMPORT], 0, false};
    module->imports = imports.bytes.length ? ta_unsigned(&imports) : 0;
    for (uint32_t i = 0; i < module->imports && !imports.failed; ++i) {
        (void)ta_read_name(&imports);
        (void)ta_read_name(&imports);
        uint8_t kind = ta_byte(&imports);
        if (kind == TA_MERGE_EXTERNAL_FUNCTION) {
            (void)ta_unsigned(&imports);
            ++module->function_imports;
        } else if (kind == TA_MERGE_EXTERNAL_TABLE) {
            (void)ta_byte(&imports);
            if (ta_byte(&imports) & 1u) (void)ta_unsigned(&imports);
            (void)ta_unsigned(&imports);
            ++module->table_imports;
        } else if (kind == TA_MERGE_EXTERNAL_MEMORY) {
            if (ta_byte(&imports) & 1u) (void)ta_unsigned(&imports);
            (void)ta_unsigned(&imports);
        } else if (kind == TA_MERGE_EXTERNAL_GLOBAL) {
            (void)ta_byte(&imports);
            (void)ta_byte(&imports);
            ++module->global_imports;
        } else if (kind == TA_MERGE_EXTERNAL_TAG) {
            (void)ta_byte(&imports);
            (void)ta_unsigned(&imports);
            ++module->tag_imports;
        } else {
            return TA_TINYSCRIPT_INVALID;
        }
    }
    ta_input functions = {module->sections[TA_MERGE_FUNCTION], 0, false};
    module->functions = functions.bytes.length ? ta_unsigned(&functions) : 0;
    module->function_types = ta_allocate(arena, (module->functions + 1) * sizeof *module->function_types, _Alignof(uint32_t));
    module->bodies = ta_allocate(arena, (module->functions + 1) * sizeof *module->bodies, _Alignof(ta_bytes));
    if (!module->function_types || !module->bodies) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < module->functions; ++i) module->function_types[i] = ta_unsigned(&functions);
    ta_input code = {module->sections[TA_MERGE_CODE], 0, false};
    if ((code.bytes.length ? ta_unsigned(&code) : 0) != module->functions) return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < module->functions && !code.failed; ++i) {
        module->bodies[i] = ta_slice(&code, ta_unsigned(&code));
        if (module->bodies[i].length > module->widest) module->widest = module->bodies[i].length;
    }
    ta_input counts[] = {{module->sections[TA_MERGE_TABLE], 0, false}, {module->sections[TA_MERGE_GLOBAL], 0, false},
                         {module->sections[TA_MERGE_TAG], 0, false}, {module->sections[TA_MERGE_ELEMENT], 0, false}};
    uint32_t *targets[] = {&module->tables, &module->globals, &module->tags, &module->elements};
    for (unsigned i = 0; i < 4; ++i) *targets[i] = counts[i].bytes.length ? ta_unsigned(&counts[i]) : 0;
    return functions.failed || code.failed || imports.failed || types.failed ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK;
}

/* The runtime's export of that name and kind: its index, or TA_MERGE_REMOVED. */
static uint32_t ta_merge_export(const ta_merge_module *runtime, ta_bytes name, uint8_t kind)
{
    ta_input exports = {runtime->sections[TA_MERGE_EXPORT], 0, false};
    uint32_t count = exports.bytes.length ? ta_unsigned(&exports) : 0;
    for (uint32_t i = 0; i < count && !exports.failed; ++i) {
        ta_bytes found = ta_read_name(&exports);
        uint8_t external = ta_byte(&exports);
        uint32_t index = ta_unsigned(&exports);
        if (external == kind && ta_equal(found, name)) return index;
    }
    return TA_MERGE_REMOVED;
}

/* -- Sections ------------------------------------------------------------------------------------- */

static void ta_merge_section(ta_writer *out, uint8_t kind, ta_writer *body)
{
    /* A body the scratch could not hold: a count from here on would be short, so it is unknown. */
    if (body->failed) {
        out->failed = true;
        if (ta_counting(out->output)) out->output->length = out->output->capacity = SIZE_MAX;
    }
    ta_write_byte(out, kind);
    ta_write_unsigned(out, (uint32_t)body->output->length);
    ta_write(out, (ta_bytes){body->output->data, body->output->length});
    body->output->length = 0;
    body->failed = false;
}

/* A section's entries after its count. */
static ta_bytes ta_merge_entries(ta_bytes section)
{
    ta_input input = {section, 0, false};
    if (section.length) (void)ta_unsigned(&input);
    return ta_merge_rest(&input);
}

/* An element section's segments, each with its table, offset and functions moved; a segment of a
 * table that is no longer table 0 names its table. */
static bool ta_merge_elements(ta_bytes section, ta_writer *out, const ta_merge_map *map)
{
    ta_input input = {section, 0, false};
    uint32_t count = section.length ? ta_unsigned(&input) : 0;
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        uint32_t flags = ta_unsigned(&input);
        bool passive = flags & 1u, expressions = flags & 4u;
        uint32_t table = !passive && (flags & 2u) ? ta_unsigned(&input) : 0;
        uint32_t mapped = passive ? 0 : map->tables[table];
        uint32_t written = passive ? flags : (flags & 4u) | ((flags & 2u) || mapped ? 2u : 0u);
        ta_write_unsigned(out, written);
        if (!passive && (written & 2u)) ta_write_unsigned(out, mapped);
        if (!passive && !ta_merge_expression(&input, out, map)) return false;
        uint8_t kind = (flags & 3u) ? ta_byte(&input) : (expressions ? 0x70 : 0x00);
        if (written & 3u) ta_write_byte(out, kind);
        uint32_t entries = ta_unsigned(&input);
        ta_write_unsigned(out, entries);
        for (uint32_t e = 0; e < entries && !input.failed; ++e) {
            if (expressions) {
                if (!ta_merge_expression(&input, out, map)) return false;
            } else {
                ta_write_unsigned(out, ta_merge_function(map, ta_unsigned(&input)));
            }
        }
    }
    return !input.failed && input.position == input.bytes.length;
}

/* A global section's globals, each initializer moved. */
static bool ta_merge_globals(ta_bytes section, ta_writer *out, const ta_merge_map *map)
{
    ta_input input = {section, 0, false};
    uint32_t count = section.length ? ta_unsigned(&input) : 0;
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        ta_write(out, ta_slice(&input, 2)); /* Its value type and mutability. */
        if (!ta_merge_expression(&input, out, map)) return false;
    }
    return !input.failed;
}

/* Retain the runtime's exports too: dynamically compiled modules import intrinsics that the
 * original program need not use. Counts what it wrote, with every index moved. */
typedef struct { const ta_merge_map *map; uint32_t *count; } ta_merge_exports;

static bool ta_merge_write_exports(ta_bytes section, ta_writer *out, const ta_merge_exports *exports)
{
    const ta_merge_map *map = exports->map;
    ta_input input = {section, 0, false};
    uint32_t count = section.length ? ta_unsigned(&input) : 0;
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        ta_bytes name = ta_read_name(&input);
        uint8_t kind = ta_byte(&input);
        uint32_t index = ta_unsigned(&input);
        uint32_t moved = kind == TA_MERGE_EXTERNAL_FUNCTION ? map->functions[index] :
            kind == TA_MERGE_EXTERNAL_TABLE ? map->tables[index] : kind == TA_MERGE_EXTERNAL_GLOBAL ? index + map->globals :
            kind == TA_MERGE_EXTERNAL_TAG ? map->tags[index] : index;
        ta_write_unsigned(out, (uint32_t)name.length);
        ta_write(out, name);
        ta_write_byte(out, kind);
        ta_write_unsigned(out, moved);
        ++*exports->count;
    }
    return !input.failed;
}

/* -- Reachability --------------------------------------------------------------------------------- */

/* Marks the runtime's functions something can call: its imports, the exports a host calls, its
 * table's functions (any may be called through it), its globals' and start's references, and the
 * intrinsics the module calls; then every function their code calls. */
typedef struct { const ta_merge_module *runtime; ta_merge_map *map; const uint32_t *wanted; uint32_t wanted_count; } ta_merge_reach;

static bool ta_merge_mark(const ta_merge_reach *reach, ta_buffer *sink)
{
    const ta_merge_module *runtime = reach->runtime;
    ta_merge_map *map = reach->map;
    ta_writer discard = {sink, false};
    for (uint32_t i = 0; i < runtime->function_imports; ++i) (void)ta_merge_function(map, i);
    for (uint32_t i = 0; i < reach->wanted_count; ++i) (void)ta_merge_function(map, reach->wanted[i]);
    ta_input exports = {runtime->sections[TA_MERGE_EXPORT], 0, false};
    uint32_t count = exports.bytes.length ? ta_unsigned(&exports) : 0;
    for (uint32_t i = 0; i < count && !exports.failed; ++i) {
        (void)ta_read_name(&exports);
        uint8_t kind = ta_byte(&exports);
        uint32_t index = ta_unsigned(&exports);
        if (kind == TA_MERGE_EXTERNAL_FUNCTION) (void)ta_merge_function(map, index);
    }
    if (runtime->sections[TA_MERGE_START].length) {
        ta_input start = {runtime->sections[TA_MERGE_START], 0, false};
        (void)ta_merge_function(map, ta_unsigned(&start));
    }
    if (!ta_merge_elements(runtime->sections[TA_MERGE_ELEMENT], &discard, map) ||
        !ta_merge_globals(runtime->sections[TA_MERGE_GLOBAL], &discard, map))
        return false;
    for (uint32_t next = 0; next < *map->queued; ++next) {
        uint32_t function = map->queue[next];
        if (function < runtime->function_imports) continue;
        discard.failed = false;
        sink->length = 0;
        ta_merge_code code = {{runtime->bodies[function - runtime->function_imports], 0, false}, &discard, map};
        if (!ta_merge_body(&code, NULL)) return false;
    }
    return true;
}

/* -- The merged module ---------------------------------------------------------------------------- */

static uint32_t *ta_merge_indices(ta_arena *arena, uint32_t count)
{
    return ta_allocate(arena, ((size_t)count + 1) * sizeof(uint32_t), _Alignof(uint32_t));
}

/* The module's imports: each function the runtime export of its name, each tag the runtime's. */
typedef struct { uint32_t *functions, *tags; } ta_merge_imports;

static bool ta_merge_resolve(const ta_merge_module *runtime, const ta_merge_module *module, ta_merge_imports *imports)
{
    ta_input input = {module->sections[TA_MERGE_IMPORT], 0, false};
    uint32_t count = module->imports, function = 0, tag = 0;
    bool memory = false;
    if (input.bytes.length) (void)ta_unsigned(&input);
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        ta_bytes from = ta_read_name(&input), name = ta_read_name(&input);
        uint8_t kind = ta_byte(&input);
        if (!ta_equal(from, ta_text("tinyscript"))) return false;
        if (kind == TA_MERGE_EXTERNAL_FUNCTION) {
            (void)ta_unsigned(&input);
            imports->functions[function] = ta_merge_export(runtime, name, kind);
            if (imports->functions[function++] == TA_MERGE_REMOVED) return false;
        } else if (kind == TA_MERGE_EXTERNAL_TAG) {
            (void)ta_byte(&input);
            (void)ta_unsigned(&input);
            imports->tags[tag] = ta_merge_export(runtime, name, kind);
            if (imports->tags[tag++] == TA_MERGE_REMOVED) return false;
        } else if (kind == TA_MERGE_EXTERNAL_MEMORY) {
            if (ta_byte(&input) & 1u) (void)ta_unsigned(&input);
            (void)ta_unsigned(&input);
            memory = ta_merge_export(runtime, ta_text("memory"), kind) != TA_MERGE_REMOVED;
        } else {
            return false;
        }
    }
    return memory && !input.failed;
}

/* Both inputs read, their maps made: the merged module's sections, in order. */
typedef struct {
    const ta_merge_module *runtime, *module;
    const ta_merge_map *runtime_map, *module_map;
    uint32_t kept; /* The runtime's defined functions kept. */
    ta_writer *out, *body;
    ta_buffer *function; /* Room for one body. */
} ta_merge_output;

/* The guest's bodies now hold just their original locals declarations. */
static void ta_merge_locals(const ta_merge_module *module, ta_writer *out)
{
    ta_write_unsigned(out, module->functions);
    for (uint32_t i = 0; i < module->functions; ++i) {
        ta_write_unsigned(out, (uint32_t)module->bodies[i].length);
        ta_write(out, module->bodies[i]);
    }
}

/* Preserve the guest's section framing and order, including its names for disassembly. Only code
 * changes: kind 14 contains the locals captured while linking the guest's functions. */
static bool ta_merge_metadata(const ta_merge_module *module, ta_writer *out)
{
    static const uint8_t header[] = {'T', 'S', 'M', 0, 1, 0, 0, 0};
    ta_write(out, (ta_bytes){header, sizeof header});
    ta_input input = {module->bytes, sizeof header, false};
    while (input.position < input.bytes.length && !input.failed) {
        size_t start = input.position;
        uint8_t kind = ta_byte(&input);
        ta_bytes section = ta_slice(&input, ta_unsigned(&input));
        if (kind == TA_MERGE_CODE) {
            ta_buffer counted = ta_counting_buffer();
            ta_writer count = {&counted, false};
            ta_merge_locals(module, &count);
            ta_write_byte(out, TA_MERGE_LOCALS);
            ta_write_unsigned(out, (uint32_t)ta_counted(&counted));
            ta_merge_locals(module, out);
        } else {
            if (kind == TA_MERGE_CUSTOM) {
                ta_input custom = {section, 0, false};
                ta_bytes name = ta_read_name(&custom), prefix = ta_text("tinyscript.");
                if (custom.failed) return false;
                if (!ta_equal(name, ta_text("name")) &&
                    !(name.length >= prefix.length && ta_equal((ta_bytes){name.data, prefix.length}, prefix))) continue;
            }
            ta_write(out, (ta_bytes){module->bytes.data + start, input.position - start});
        }
    }
    return !input.failed;
}

/* Inspection only. The linker remains the authority, including imports that alias one runtime
 * function or tag: repeated mapped indices are intentional, not a one-to-one correspondence. */
static void ta_merge_relocations(const ta_merge_output *merge, ta_writer *out)
{
    const ta_merge_module *runtime = merge->runtime, *module = merge->module;
    ta_write_unsigned(out, 1);
    ta_write_unsigned(out, merge->kept);
    ta_write_unsigned(out, runtime->function_imports);
    ta_write_unsigned(out, runtime->types);
    ta_write_unsigned(out, runtime->globals);
    ta_write_unsigned(out, runtime->tables);
    ta_write_unsigned(out, runtime->elements);
    ta_write_unsigned(out, module->function_imports);
    for (uint32_t i = 0; i < module->function_imports; ++i) ta_write_unsigned(out, merge->module_map->functions[i]);
    ta_write_unsigned(out, module->tag_imports + module->tags);
    for (uint32_t i = 0; i < module->tag_imports + module->tags; ++i) ta_write_unsigned(out, merge->module_map->tags[i]);
}

static bool ta_merge_sections(const ta_merge_output *merge)
{
    const ta_merge_module *runtime = merge->runtime, *module = merge->module;
    ta_writer *out = merge->out, *body = merge->body;
    ta_write_unsigned(body, runtime->types + module->types);
    ta_write(body, ta_merge_entries(runtime->sections[TA_MERGE_TYPE]));
    ta_write(body, ta_merge_entries(module->sections[TA_MERGE_TYPE]));
    ta_merge_section(out, TA_MERGE_TYPE, body);
    if (runtime->imports) {
        ta_write(body, runtime->sections[TA_MERGE_IMPORT]);
        ta_merge_section(out, TA_MERGE_IMPORT, body);
    }
    ta_write_unsigned(body, merge->kept + module->functions);
    for (uint32_t i = 0; i < runtime->functions; ++i)
        if (merge->runtime_map->functions[runtime->function_imports + i] != TA_MERGE_REMOVED) ta_write_unsigned(body, runtime->function_types[i]);
    for (uint32_t i = 0; i < module->functions; ++i) ta_write_unsigned(body, module->function_types[i] + runtime->types);
    ta_merge_section(out, TA_MERGE_FUNCTION, body);
    if (runtime->tables + module->tables) {
        ta_write_unsigned(body, runtime->tables + module->tables);
        ta_write(body, ta_merge_entries(runtime->sections[TA_MERGE_TABLE]));
        ta_write(body, ta_merge_entries(module->sections[TA_MERGE_TABLE]));
        ta_merge_section(out, TA_MERGE_TABLE, body);
    }
    if (runtime->sections[TA_MERGE_MEMORY].length) {
        ta_write(body, runtime->sections[TA_MERGE_MEMORY]);
        ta_merge_section(out, TA_MERGE_MEMORY, body);
    }
    if (runtime->tags + module->tags) {
        ta_write_unsigned(body, runtime->tags + module->tags);
        ta_write(body, ta_merge_entries(runtime->sections[TA_MERGE_TAG]));
        ta_input tags = {module->sections[TA_MERGE_TAG], 0, false};
        for (uint32_t i = 0, count = tags.bytes.length ? ta_unsigned(&tags) : 0; i < count && !tags.failed; ++i) {
            ta_write_byte(body, ta_byte(&tags));
            ta_write_unsigned(body, ta_unsigned(&tags) + runtime->types);
        }
        ta_merge_section(out, TA_MERGE_TAG, body);
    }
    if (runtime->globals + module->globals) {
        ta_write_unsigned(body, runtime->globals + module->globals);
        if (!ta_merge_globals(runtime->sections[TA_MERGE_GLOBAL], body, merge->runtime_map) ||
            !ta_merge_globals(module->sections[TA_MERGE_GLOBAL], body, merge->module_map)) return false;
        ta_merge_section(out, TA_MERGE_GLOBAL, body);
    }
    /* The exports: the module's, then the runtime's a host calls; their count goes first. */
    uint32_t exports = 0;
    ta_buffer *function = merge->function;
    ta_writer listed = {function, false};
    function->length = 0;
    if (!ta_merge_write_exports(module->sections[TA_MERGE_EXPORT], &listed, &(ta_merge_exports){merge->module_map, &exports}) ||
        !ta_merge_write_exports(runtime->sections[TA_MERGE_EXPORT], &listed, &(ta_merge_exports){merge->runtime_map, &exports}) ||
        listed.failed) return false;
    ta_write_unsigned(body, exports);
    ta_write(body, (ta_bytes){function->data, function->length});
    ta_merge_section(out, TA_MERGE_EXPORT, body);
    if (runtime->sections[TA_MERGE_START].length) {
        ta_input start = {runtime->sections[TA_MERGE_START], 0, false};
        ta_write_unsigned(body, merge->runtime_map->functions[ta_unsigned(&start)]);
        ta_merge_section(out, TA_MERGE_START, body);
    }
    if (runtime->elements + module->elements) {
        ta_write_unsigned(body, runtime->elements + module->elements);
        if (!ta_merge_elements(runtime->sections[TA_MERGE_ELEMENT], body, merge->runtime_map) ||
            !ta_merge_elements(module->sections[TA_MERGE_ELEMENT], body, merge->module_map)) return false;
        ta_merge_section(out, TA_MERGE_ELEMENT, body);
    }
    if (runtime->sections[TA_MERGE_DATA_COUNT].length) {
        ta_write(body, runtime->sections[TA_MERGE_DATA_COUNT]);
        ta_merge_section(out, TA_MERGE_DATA_COUNT, body);
    }
    ta_write_unsigned(body, merge->kept + module->functions);
    const ta_merge_module *inputs[] = {runtime, module};
    const ta_merge_map *maps[] = {merge->runtime_map, merge->module_map};
    for (unsigned m = 0; m < 2; ++m) {
        for (uint32_t i = 0; i < inputs[m]->functions; ++i) {
            if (maps[m]->functions[inputs[m]->function_imports + i] == TA_MERGE_REMOVED) continue;
            ta_writer one = {function, false};
            function->length = 0;
            ta_merge_code code = {{inputs[m]->bodies[i], 0, false}, &one, maps[m]};
            if (!ta_merge_body(&code, m == 1 ? &module->bodies[i] : NULL) || one.failed) return false;
            ta_write_unsigned(body, (uint32_t)function->length);
            ta_write(body, (ta_bytes){function->data, function->length});
        }
    }
    ta_merge_section(out, TA_MERGE_CODE, body);
    if (runtime->sections[TA_MERGE_DATA].length) {
        ta_write(body, runtime->sections[TA_MERGE_DATA]);
        ta_merge_section(out, TA_MERGE_DATA, body);
    }
    /* The guest's metadata, without a second copy of its instructions. */
    ta_bytes name = ta_text("tinyscript.metadata");
    ta_write_unsigned(body, (uint32_t)name.length);
    ta_write(body, name);
    if (!ta_merge_metadata(module, body)) return false;
    ta_merge_section(out, TA_MERGE_CUSTOM, body);
    name = ta_text("tinyscript.relocations");
    ta_write_unsigned(body, (uint32_t)name.length);
    ta_write(body, name);
    ta_merge_relocations(merge, body);
    ta_merge_section(out, TA_MERGE_CUSTOM, body);
    return !ta_writer_full(out) && !(ta_counting(out->output) && out->output->length == SIZE_MAX);
}

/* The merged module, written into output from its start. */
static ta_tinyscript_status ta_merge_pass(const ta_tinyscript_merge_request *request, ta_buffer *output)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    ta_arena arena = {request->scratch.data, request->scratch.capacity, 0, NULL};
    ta_merge_module runtime = {.bytes = {request->runtime.data, request->runtime.length}};
    ta_merge_module module = {.bytes = {request->module.data, request->module.length}};
    ta_tinyscript_status read = ta_merge_read(&runtime, &arena);
    if (read == TA_TINYSCRIPT_OK) read = ta_merge_read(&module, &arena);
    if (read != TA_TINYSCRIPT_OK) return read;
    /* A wasm-host module: it defines no memory, data or start of its own, and imports no tables or
     * globals. */
    if (module.sections[TA_MERGE_MEMORY].length || module.sections[TA_MERGE_DATA].length || module.sections[TA_MERGE_START].length ||
        module.table_imports || module.global_imports || runtime.table_imports || runtime.global_imports || runtime.tag_imports)
        return TA_TINYSCRIPT_INVALID;
    uint32_t runtime_functions = runtime.function_imports + runtime.functions;
    uint32_t module_functions = module.function_imports + module.functions;
    ta_merge_imports imports = {ta_merge_indices(&arena, module.function_imports), ta_merge_indices(&arena, module.tag_imports)};
    uint32_t *runtime_indices = ta_merge_indices(&arena, runtime_functions), *queue = ta_merge_indices(&arena, runtime_functions);
    uint32_t *module_indices = ta_merge_indices(&arena, module_functions);
    uint32_t *runtime_tables = ta_merge_indices(&arena, runtime.tables), *module_tables = ta_merge_indices(&arena, module.tables);
    uint32_t *runtime_tags = ta_merge_indices(&arena, runtime.tags), *module_tags = ta_merge_indices(&arena, module.tag_imports + module.tags);
    uint8_t *reached = ta_allocate(&arena, runtime_functions + 1, 1);
    if (!imports.functions || !imports.tags || !runtime_indices || !queue || !module_indices || !runtime_tables ||
        !module_tables || !runtime_tags || !module_tags || !reached) return TA_TINYSCRIPT_LIMIT;
    if (!ta_merge_resolve(&runtime, &module, &imports)) return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < runtime.tables; ++i) runtime_tables[i] = i;
    for (uint32_t i = 0; i < module.tables; ++i) module_tables[i] = runtime.tables + i;
    for (uint32_t i = 0; i < runtime.tags; ++i) runtime_tags[i] = i;
    for (uint32_t i = 0; i < module.tag_imports; ++i) module_tags[i] = imports.tags[i];
    for (uint32_t i = 0; i < module.tags; ++i) module_tags[module.tag_imports + i] = runtime.tags + i;
    for (uint32_t i = 0; i < runtime_functions; ++i) reached[i] = 0;

    /* Room for one body and one section, past what the maps took. */
    size_t widest = (runtime.widest > module.widest ? runtime.widest : module.widest) * 2 + 4096;
    widest = widest > runtime.sections[TA_MERGE_EXPORT].length + module.sections[TA_MERGE_EXPORT].length + 4096 ? widest :
        runtime.sections[TA_MERGE_EXPORT].length + module.sections[TA_MERGE_EXPORT].length + 4096;
    uint8_t *one = ta_allocate(&arena, widest, 1);
    if (!one) return TA_TINYSCRIPT_LIMIT;
    ta_buffer function = {one, widest, 0};
    uint32_t queued = 0;
    ta_merge_map runtime_map = {NULL, runtime_tables, runtime_tags, 0, 0, 0, reached, queue, &queued};
    if (!ta_merge_mark(&(ta_merge_reach){&runtime, &runtime_map, imports.functions, module.function_imports}, &function))
        return TA_TINYSCRIPT_INVALID;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < runtime_functions; ++i)
        runtime_indices[i] = i < runtime.function_imports ? i : reached[i] ? runtime.function_imports + kept++ : TA_MERGE_REMOVED;
    for (uint32_t i = 0; i < module_functions; ++i)
        module_indices[i] = i < module.function_imports ? runtime_indices[imports.functions[i]] : runtime.function_imports + kept + i - module.function_imports;
    runtime_map = (ta_merge_map){runtime_indices, runtime_tables, runtime_tags, 0, 0, 0, NULL, NULL, NULL};
    ta_merge_map module_map = {module_indices, module_tables, module_tags, runtime.types, runtime.globals, runtime.elements, NULL, NULL, NULL};

    size_t room = arena.capacity - arena.used;
    ta_buffer section = {arena.data + arena.used, room, 0};
    ta_writer out = {output, false}, body = {&section, false};
    ta_write(&out, (ta_bytes){header, sizeof header});
    bool merged = ta_merge_sections(&(ta_merge_output){&runtime, &module, &runtime_map, &module_map, kept, &out, &body, &function});
    /* A count the scratch cut short is a LIMIT no larger output helps. */
    bool unknown = ta_counting(output) && output->length == SIZE_MAX;
    if (!merged) return ta_writer_full(&out) || body.failed || unknown ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_merge(const ta_tinyscript_merge_request *request, ta_tinyscript_buffer *merged)
{
    if (!request || !merged || (merged->capacity && !merged->data) || (request->scratch.capacity && !request->scratch.data))
        return TA_TINYSCRIPT_INVALID;
    ta_buffer output = {merged->data, merged->capacity, 0};
    ta_tinyscript_status status = ta_merge_pass(request, &output);
    if (status == TA_TINYSCRIPT_OK) merged->length = output.length;
    if (status != TA_TINYSCRIPT_LIMIT) return status;
    /* Merged again into a counting buffer: the capacity it needs, or 0 when the scratch ran out. */
    ta_buffer counted = ta_counting_buffer();
    status = ta_merge_pass(request, &counted);
    merged->length = status == TA_TINYSCRIPT_OK ? ta_counted(&counted) : 0;
    return status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_LIMIT : status;
}
