#include "internal.h"
#include "instructions.inc"
#include "shadow.h"

static void ta_name(ta_writer *writer, ta_bytes name)
{
    ta_write_unsigned(writer, (uint32_t)name.length);
    ta_write(writer, name);
}

static void ta_section(ta_writer *writer, uint8_t section, ta_writer *body)
{
    if (body->failed) {
        writer->failed = true;
        return;
    }
    ta_write_byte(writer, section);
    ta_write_unsigned(writer, (uint32_t)body->output->length);
    ta_write(writer, (ta_bytes){body->output->data, body->output->length});
    body->output->length = 0;
}

static void ta_type(ta_writer *writer, ta_bytes arguments, uint8_t result)
{
    ta_write_byte(writer, 0x60);
    ta_write_unsigned(writer, (uint32_t)arguments.length);
    for (size_t index = 0; index < arguments.length; ++index)
        ta_write_byte(writer, ta_wasm_type(arguments.data[index]));
    ta_write_byte(writer, result == TA_VOID ? 0 : 1);
    if (result != TA_VOID) ta_write_byte(writer, ta_wasm_type(result));
}

static bool ta_host_abi(const ta_image *image)
{
    return image->target == TA_TINYSCRIPT_TARGET_WASM;
}

/* A wasm-host module's function past its own, tinyscript.globals(address): the runtime gives it the
 * address of the realm's globals, where the module's mutable globals live (docs/wasm-host.md,
 * globals). Its type follows every other. */
enum { TA_HOST_GLOBAL_FUNCTIONS = 1 };

/* A wasm-host module with guest callables has another, tinyscript.call(slot, window): the
 * runtime calls it when a native calls one of the module's functions (state->external_call), so the
 * function runs as the engine's code rather than on the runtime's run loop. It reads the generic
 * entry's window from the runtime's memory (receiver, arguments, callee, new.target: eight bytes
 * each; the count as a number), calls the table slot, and writes the result's bits over the
 * receiver; a value thrown out of the call is caught and written there instead, and the call
 * answers 1 for it (0 for a return). Its type follows tinyscript.globals'. */
static bool ta_host_call(const ta_image *image)
{
    return ta_host_abi(image) && image->table_count != 0;
}

static uint32_t ta_host_functions(const ta_image *image)
{
    return ta_host_abi(image) ? TA_HOST_GLOBAL_FUNCTIONS + ta_host_call(image) : 0;
}

/* The module's exception tag: the program's own, or for tinyscript.call, which catches what its
 * call throws, the runtime's. */
static bool ta_tag(const ta_image *image)
{
    return image->exception_tag || ta_host_call(image);
}

/* A wasm-host module's suspending function (a generator, an async function, the body a top-level
 * await runs the module steps in) runs on the runtime's run loop, whose frames a suspension can
 * save: its body in the module only hands its arguments to the runtime's run_interpreted/N, which
 * runs the function's register code (tinyscript.bc) there (docs/wasm-host.md, suspension). The call goes through a slot of the module's table past the
 * image's own, one per parameter count, which the host fills with the runtime's export. An
 * exported generator keeps its body: the embedder's generator parks its run, which an engine's
 * call cannot. Such a function has nothing else to run on: the compile refuses one the register
 * walk declined (ta_compile_lowered). */
bool ta_runs_on_registers(const ta_image *image, const ta_function *function)
{
    bool suspends = function->generator || function->async || function->callable_kind == TA_JS_GENERATOR ||
        function->callable_kind == TA_JS_ASYNC || function->callable_kind == TA_JS_ASYNC_GENERATOR ||
        (image->module_body && function == &image->functions[image->module_body - 1]);
    return ta_host_abi(image) && suspends && !(function->exported && function->generator && !function->async);
}

static bool ta_interpreted(const ta_image *image, const ta_function *function)
{
    return ta_runs_on_registers(image, function) && function->bc_code.length != 0;
}

/* The parameter counts of the module's interpreted functions, one bit each. */
static uint32_t ta_interpreted_widths(const ta_image *image)
{
    uint32_t widths = 0;
    for (uint32_t i = 0; i < image->count; ++i)
        if (ta_interpreted(image, &image->functions[i])) widths |= 1u << image->functions[i].parameter_count;
    return widths;
}

/* The rank of a width among the module's: its table slot past the image's, and its type past the
 * module's others. */
static uint32_t ta_width_rank(uint32_t widths, uint32_t width)
{
    return (uint32_t)__builtin_popcount(widths & ((1u << width) - 1u));
}

/* An interpreted function's body: run_interpreted/N(function, arguments as value bits) through its
 * width's table slot, the result back in the function's lane (an i32 lane is a number to the run
 * loop). */
typedef struct { uint32_t index, slot, type; } ta_interpreted_call;

static void ta_interpreted_body(ta_writer *body, const ta_function *function, ta_interpreted_call call)
{
    ta_write_unsigned(body, 0);
    ta_write_byte(body, TA_OP_I32_CONST);
    ta_write_signed(body, (int32_t)call.index);
    for (uint32_t i = 0; i < function->parameter_count; ++i) {
        uint8_t lane = ta_wasm_type(function->parameter_types[i]);
        ta_write_byte(body, TA_OP_LOCAL_GET);
        ta_write_unsigned(body, i);
        if (lane == TA_BOOLEAN) ta_write_byte(body, TA_OP_F64_CONVERT_I32_S);
        if (lane != TA_I64) ta_write_byte(body, TA_OP_I64_REINTERPRET_F64);
    }
    ta_write_byte(body, TA_OP_I32_CONST);
    ta_write_signed(body, (int32_t)call.slot);
    ta_write_byte(body, TA_OP_CALL_INDIRECT);
    ta_write_unsigned(body, call.type);
    ta_write_unsigned(body, 0);
    uint8_t result = function->result_type == TA_VOID ? TA_VOID : ta_wasm_type(function->result_type);
    if (result == TA_VOID) ta_write_byte(body, TA_OP_DROP);
    if (result == TA_NUMBER || result == TA_BOOLEAN) ta_write_byte(body, TA_OP_F64_REINTERPRET_I64);
    if (result == TA_BOOLEAN) ta_write_byte(body, TA_OP_I32_TRUNC_F64_S);
    ta_write_byte(body, TA_OP_END);
}

typedef struct {
    uint16_t signatures[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS];
    uint16_t slots[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS];
    uint32_t count;
} ta_import_types;

/* Each literal arity has a distinct WASM type but all import the same
 * Tinyscript operation. The descriptor and guest value lanes are typed. */
static unsigned ta_import_signature(unsigned entry)
{
    return entry < TA_ALL_INTRINSICS ? ta_intrinsics[entry].type : TA_ALL_SIGNATURES + entry - TA_ALL_INTRINSICS;
}

/* A wasm-host module's pass (shadow.c): what it reads of the module, the lanes of the last callee
 * type it asked for, and which functions it rewrote. The module has two globals past the bindings'
 * and flags' (used): the shadow pointer, which lives in the realm's globals, and the address of
 * those, which tinyscript.globals sets. */
typedef struct {
    ta_shadow_module module;
    const ta_import_types *types;
    bool *may_collect, *rewritten;
    uint32_t *offsets;
    bool used;
    uint8_t lanes[TA_MAX_PARAMETERS + TA_LITERAL_FIELDS + 4];
} ta_shadow_plan;

/* A signature of the import table's (an intrinsic's, a frame call's or a shape literal's) as lanes. */
static void ta_shadow_signature_lanes(ta_shadow_plan *plan, unsigned signature, ta_shadow_signature *lanes)
{
    const ta_image *image = plan->module.image;
    uint8_t *out = plan->lanes;
    if (signature >= TA_ALL_SIGNATURES) {
        uint32_t count = 2 + signature - TA_ALL_SIGNATURES;
        out[0] = TA_BOOLEAN;
        for (uint32_t i = 1; i < count; ++i) out[i] = TA_I64;
        *lanes = (ta_shadow_signature){out, count, TA_BOOLEAN};
    } else if (ta_signatures[signature].frame) {
        uint32_t count = image->call_arity + (ta_signatures[signature].count - 3u);
        for (uint32_t i = 0; i < count; ++i) out[i] = TA_I64;
        out[count - 1] = TA_BOOLEAN;
        *lanes = (ta_shadow_signature){out, count, TA_I64};
    } else {
        uint32_t count = ta_signatures[signature].count;
        for (uint32_t i = 0; i < count; ++i) out[i] = ta_wasm_type(ta_signatures[signature].arguments[i]);
        uint8_t result = ta_signatures[signature].result;
        *lanes = (ta_shadow_signature){out, count, result == TA_VOID ? TA_VOID : ta_wasm_type(result)};
    }
}

static void ta_shadow_function_lanes(ta_shadow_plan *plan, const ta_function *function, ta_shadow_signature *lanes)
{
    for (uint32_t i = 0; i < function->parameter_count; ++i) plan->lanes[i] = ta_wasm_type(function->parameter_types[i]);
    uint8_t result = function->result_type;
    *lanes = (ta_shadow_signature){plan->lanes, function->parameter_count, result == TA_VOID ? TA_VOID : ta_wasm_type(result)};
}

static bool ta_shadow_call_type(const ta_shadow_module *module, uint32_t function, ta_shadow_signature *lanes)
{
    ta_shadow_plan *plan = module->context;
    const ta_image *image = module->image;
    if (function < image->import_count) {
        ta_shadow_signature_lanes(plan, ta_import_signature(image->imports[function]), lanes);
        return true;
    }
    if (function - image->import_count >= image->count) return false;
    ta_shadow_function_lanes(plan, &image->functions[function - image->import_count], lanes);
    return true;
}

/* A type of the module's type section (ta_types): the guest frame's, an import's, a function's. */
static bool ta_shadow_indirect_type(const ta_shadow_module *module, uint32_t type, ta_shadow_signature *lanes)
{
    ta_shadow_plan *plan = module->context;
    const ta_image *image = module->image;
    if (image->table_count) {
        if (type == 0) {
            for (uint32_t i = 0; i < image->call_arity; ++i) plan->lanes[i] = TA_I64;
            plan->lanes[image->call_arity] = TA_BOOLEAN;
            *lanes = (ta_shadow_signature){plan->lanes, image->call_arity + 1, TA_I64};
            return true;
        }
        --type;
    }
    if (type < plan->types->count) {
        ta_shadow_signature_lanes(plan, plan->types->signatures[type], lanes);
        return true;
    }
    type -= plan->types->count;
    if (type >= image->count) return false;
    ta_shadow_function_lanes(plan, &image->functions[type], lanes);
    return true;
}

/* Which functions may reach a collection: an interpreted one, one that calls the runtime or a table
 * slot, and one that calls a function that may, to a fixed point. */
static bool ta_shadow_plan_open(ta_shadow_plan *plan, ta_arena *arena)
{
    const ta_image *image = plan->module.image;
    uint32_t count = image->count;
    size_t total = 0;
    for (uint32_t i = 0; i < count; ++i) total += image->functions[i].code.length / 2 + 1;
    plan->may_collect = ta_allocate(arena, count + 1, 1);
    plan->rewritten = ta_allocate(arena, count + 1, 1);
    uint32_t *starts = ta_allocate(arena, (count + 1) * sizeof *starts, _Alignof(uint32_t));
    uint32_t *edges = total < UINT32_MAX ? ta_allocate(arena, total * sizeof *edges, _Alignof(uint32_t)) : NULL;
    if (!plan->may_collect || !plan->rewritten || !starts || !edges) return false;
    ta_zero(plan->rewritten, count + 1);
    plan->module.may_collect = plan->may_collect;
    uint32_t used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const ta_function *function = &image->functions[i];
        starts[i] = used;
        plan->may_collect[i] = ta_interpreted(image, function);
        if (plan->may_collect[i]) continue;
        ta_shadow_calls calls = {.callees = edges + used, .callee_capacity = (uint32_t)(total - used)};
        if (!ta_shadow_calls_of(&plan->module, function, &calls)) return false;
        plan->may_collect[i] = calls.calls_runtime;
        used += calls.callee_count;
    }
    starts[count] = used;
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (plan->may_collect[i]) continue;
            for (uint32_t e = starts[i]; e < starts[i + 1]; ++e) {
                if (edges[e] < count && plan->may_collect[edges[e]]) {
                    plan->may_collect[i] = changed = true;
                    break;
                }
            }
        }
    }
    /* Each mutable global's offset in the realm's globals: the runtime image's slots, in order. */
    uint32_t globals = image->binding_count + image->flag_count + 2, slot = 0;
    plan->offsets = ta_allocate(arena, globals * sizeof *plan->offsets, _Alignof(uint32_t));
    if (!plan->offsets) return false;
    for (uint32_t g = 0; g < globals; ++g) {
        bool writable;
        (void)ta_global_lane(image, g, &writable);
        plan->offsets[g] = writable ? 8 * slot++ : UINT32_MAX;
    }
    uint32_t pointer = globals - 2;
    plan->module.pointer_offset = plan->offsets[pointer];
    plan->module.globals_global = pointer + 1;
    plan->offsets[pointer] = plan->offsets[pointer + 1] = UINT32_MAX; /* No code of the module's names them. */
    plan->module.global_offsets = plan->offsets;
    plan->module.global_count = globals;
    plan->used = true;
    return true;
}

static void ta_types(ta_writer *writer, const ta_image *image, ta_import_types *types)
{
    for (uint32_t index = 0; index < image->import_count; ++index) {
        unsigned signature = ta_import_signature(image->imports[index]);
        if (types->slots[signature] != 0) continue;
        types->signatures[types->count++] = (uint16_t)signature;
        types->slots[signature] = (uint16_t)types->count;
    }
    uint32_t widths = ta_interpreted_widths(image);
    ta_write_unsigned(writer, image->count + types->count + (image->table_count != 0) + ta_tag(image) + (ta_host_abi(image) ? 1u : 0u) +
                      ta_host_call(image) + (uint32_t)__builtin_popcount(widths));
    uint8_t frame[TA_MAX_PARAMETERS];
    for (uint32_t i = 0; i < image->call_arity; ++i) frame[i] = TA_DYNAMIC;
    if (image->table_count) {
        frame[image->call_arity] = TA_BOOLEAN; /* Guest frame has a new.target lane. */
        ta_type(writer, (ta_bytes){frame, image->call_arity + 1}, TA_DYNAMIC);
    }
    for (uint32_t index = 0; index < types->count; ++index) {
        unsigned signature = types->signatures[index];
        if (signature >= TA_ALL_SIGNATURES) {
            uint8_t params[TA_LITERAL_FIELDS + 1] = {TA_BOOLEAN};
            unsigned count = 2 + signature - TA_ALL_SIGNATURES;
            for (unsigned i = 1; i < count; ++i) params[i] = TA_DYNAMIC;
            ta_type(writer, (ta_bytes){params, count}, TA_BOOLEAN);
            continue;
        }
        if (ta_signatures[signature].frame) {
            uint32_t count = image->call_arity + (ta_signatures[signature].count - 3);
            frame[count - 1] = TA_BOOLEAN;
            ta_type(writer, (ta_bytes){frame, count}, TA_DYNAMIC);
            frame[count - 1] = TA_DYNAMIC;
            continue;
        }
        ta_type(writer, (ta_bytes){ta_signatures[signature].arguments, ta_signatures[signature].count},
                ta_signatures[signature].result);
    }
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        ta_type(writer, (ta_bytes){function->parameter_types, function->parameter_count}, function->result_type);
    }
    if (ta_tag(image)) {
        const uint8_t payload = TA_DYNAMIC;
        ta_type(writer, (ta_bytes){&payload, 1}, TA_VOID);
    }
    if (ta_host_abi(image)) {
        const uint8_t address = TA_BOOLEAN;
        ta_type(writer, (ta_bytes){&address, 1}, TA_VOID);
    }
    if (ta_host_call(image)) { /* tinyscript.call(slot, window) -> thrown. */
        static const uint8_t operands[] = {TA_BOOLEAN, TA_BOOLEAN};
        ta_type(writer, (ta_bytes){operands, sizeof operands}, TA_BOOLEAN);
    }
    /* run_interpreted/N: the function's index, then its N arguments' bits. */
    uint8_t lanes[TA_MAX_PARAMETERS + 1] = {TA_BOOLEAN};
    for (uint32_t width = 0; width <= TA_MAX_PARAMETERS; ++width) {
        if (width) lanes[width] = TA_I64;
        if (widths & (1u << width)) ta_type(writer, (ta_bytes){lanes, width + 1}, TA_I64);
    }
}

/* The type of the first run_interpreted/N, past every other type of the module. */
static uint32_t ta_interpreted_types(const ta_image *image, const ta_import_types *types)
{
    return image->count + types->count + (image->table_count != 0) + ta_tag(image) + 1u + ta_host_call(image);
}

/* An import whose WASM type follows the image (a frame's lanes follow its call arity, a literal's its
 * field count) takes, for an external host, its parameter count after a slash: the runtime exports
 * one function per count, as an engine links an import to an export of exactly its type. */
static uint32_t ta_import_width(const ta_image *image, unsigned entry)
{
    unsigned signature = ta_import_signature(entry);
    if (signature >= TA_ALL_SIGNATURES) return 2 + signature - TA_ALL_SIGNATURES;
    if (ta_signatures[signature].frame) return image->call_arity + (ta_signatures[signature].count - 3u);
    return 0;
}

static void ta_imports(ta_writer *writer, const ta_image *image, const ta_import_types *types)
{
    uint32_t count = image->import_count;
    bool host = ta_host_abi(image);
    ta_write_unsigned(writer, count + (host ? 1u + ta_tag(image) : 0u));
    for (uint32_t index = 0; index < count; ++index) {
        unsigned entry = image->imports[index];
        unsigned intrinsic = entry < TA_ALL_INTRINSICS ? entry : TA_INTRINSIC_SHAPE_LITERAL;
        ta_bytes name = ta_text(ta_intrinsics[intrinsic].name);
        uint32_t width = host ? ta_import_width(image, entry) : 0;
        ta_name(writer, ta_text("tinyscript"));
        if (width == 0) {
            ta_name(writer, name);
        } else {
            uint32_t digits = width < 10 ? 1u : width < 100 ? 2u : 3u;
            ta_write_unsigned(writer, (uint32_t)name.length + 1u + digits);
            ta_write(writer, name);
            ta_write_byte(writer, '/');
            ta_write_decimal(writer, width);
        }
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, types->slots[ta_import_signature(entry)] - 1u + (image->table_count != 0));
    }
    if (!host) return;
    /* The runtime's memory, unbounded, and its exception tag, which a guest throw and the runtime's
     * thrown errors share. */
    ta_name(writer, ta_text("tinyscript"));
    ta_name(writer, ta_text("memory"));
    ta_write_byte(writer, 2);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, 0);
    if (!ta_tag(image)) return;
    ta_name(writer, ta_text("tinyscript"));
    ta_name(writer, ta_text("exception"));
    ta_write_byte(writer, 4);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, image->count + types->count + (image->table_count != 0));
}

static bool ta_visible_export(const ta_image *image, const ta_function *fn)
{
    return fn->exported && (fn->script || fn->source == image->entry_source);
}

static void ta_exports(ta_writer *writer, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t index = 0; index < image->count; ++index)
        if (ta_visible_export(image, &image->functions[index]))
            ++count;
    if (ta_host_abi(image)) {
        /* The start function is the host's to call, once it has given the runtime the globals
         * functions a run of the runtime's own needs (docs/wasm-host.md). */
        uint32_t widths = ta_interpreted_widths(image);
        ta_write_unsigned(writer, count + ta_host_functions(image) + (image->start_function != 0) + (widths != 0));
        if (widths) { /* For the host to put the runtime's run_interpreted/N in their slots. */
            ta_name(writer, ta_text("tinyscript.table"));
            ta_write_byte(writer, 1);
            ta_write_unsigned(writer, 0);
        }
        if (image->start_function) {
            ta_name(writer, ta_text("tinyscript.start"));
            ta_write_byte(writer, 0);
            ta_write_unsigned(writer, image->start_function - 1 + image->import_count);
        }
        static const char *const names[] = {"tinyscript.globals", "tinyscript.call"};
        for (uint32_t i = 0; i < ta_host_functions(image); ++i) {
            ta_name(writer, ta_text(names[i]));
            ta_write_byte(writer, 0);
            ta_write_unsigned(writer, image->import_count + image->count + i);
        }
    } else {
        ta_write_unsigned(writer, count + image->export_memory + ta_tag(image));
    }
    if (ta_tag(image) && !ta_host_abi(image)) {
        ta_name(writer, ta_text("tinyscript.exception"));
        ta_write_byte(writer, 4);
        ta_write_byte(writer, 0);
    }
    if (image->export_memory && !ta_host_abi(image)) {
        ta_name(writer, ta_text("memory"));
        ta_write_byte(writer, 2);
        ta_write_byte(writer, 0);
    }
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        if (!ta_visible_export(image, function)) continue;
        ta_name(writer, function->name);
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, image->import_count + index);
    }
}

/* A body's local declarations: one {count, type} per run of locals of one type, then the runs of
 * tail (count and type byte pairs, each count below 128) as they are. */
static void ta_locals(ta_writer *writer, const ta_function *function, ta_bytes tail)
{
    uint32_t runs = 0;
    for (uint32_t index = 0; index < function->local_count; ++index)
        if (index == 0 || ta_wasm_type(ta_local_type(function, index)) != ta_wasm_type(ta_local_type(function, index - 1)))
            ++runs;
    ta_write_unsigned(writer, runs + (uint32_t)(tail.length / 2));
    for (uint32_t index = 0, start = 0; index < function->local_count; ++index) {
        uint8_t type = ta_wasm_type(ta_local_type(function, index));
        if (index + 1 < function->local_count && ta_wasm_type(ta_local_type(function, index + 1)) == type) continue;
        ta_write_unsigned(writer, index + 1 - start);
        ta_write_byte(writer, type);
        start = index + 1;
    }
    ta_write(writer, tail);
}

/* The global's lane: a binding's, or a TDZ flag's i32 (and the shadow pointer's, past them). */
uint8_t ta_global_lane(const ta_image *image, uint32_t index, bool *writable)
{
    uint32_t i = 0;
    for (const ta_module_binding *b = image->bindings; b; b = b->next, ++i)
        if (i == index) {
            *writable = image->start_function || b->writable;
            return ta_wasm_type(b->type);
        }
    *writable = true;
    return TA_BOOLEAN;
}

static void ta_memory_operation(ta_writer *body, uint8_t opcode, uint32_t offset)
{
    ta_write_byte(body, opcode);
    ta_write_unsigned(body, 3); /* Eight-byte alignment. */
    ta_write_unsigned(body, offset);
}

/* tinyscript.globals(address): the address of the realm's globals, kept in the module's global for
 * it, through which its code reads and writes its mutable globals (shadow.c). */
static void ta_host_globals(ta_writer *writer, uint32_t globals_global)
{
    uint8_t body[16];
    ta_buffer output = {body, sizeof body, 0};
    ta_writer code = {&output, false, false};
    ta_write_unsigned(&code, 0);
    ta_write_byte(&code, TA_OP_LOCAL_GET);
    ta_write_unsigned(&code, 0);
    ta_write_byte(&code, TA_OP_GLOBAL_SET);
    ta_write_unsigned(&code, globals_global);
    ta_write_byte(&code, TA_OP_END);
    if (code.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)output.length);
    ta_write(writer, (ta_bytes){body, output.length});
}

/* tinyscript.call(slot, window): the window's lanes, call_indirect, and its result or what it threw
 * stored over the receiver (ta_host_call). Local 2 is the answer, 1 when the catch ran. */
static void ta_host_call_body(ta_writer *writer, const ta_image *image, ta_buffer *scratch)
{
    ta_writer body = {scratch, false, false};
    scratch->length = 0;
    static const uint8_t answer[] = {1, 1, TA_BOOLEAN};
    ta_write(&body, (ta_bytes){answer, sizeof answer});
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_OP_BLOCK);
    ta_write_byte(&body, TA_I64);
    ta_write_byte(&body, TA_OP_BLOCK);
    ta_write_byte(&body, TA_I64);
    ta_write_byte(&body, TA_OP_TRY_TABLE);
    ta_write_byte(&body, TA_I64);
    static const uint8_t catches[] = {1, 0, 0, 0}; /* catch the tag (index 0), to the inner block. */
    ta_write(&body, (ta_bytes){catches, sizeof catches});
    for (uint32_t i = 0; i < image->call_arity; ++i) {
        ta_write_byte(&body, TA_OP_LOCAL_GET);
        ta_write_unsigned(&body, 1);
        ta_memory_operation(&body, TA_OP_I64_LOAD, 8 * i);
    }
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 1);
    ta_memory_operation(&body, TA_OP_F64_LOAD, 8 * image->call_arity);
    ta_write_byte(&body, TA_OP_I32_TRUNC_F64_S);
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 0);
    ta_write_byte(&body, TA_OP_CALL_INDIRECT);
    ta_write_unsigned(&body, 0); /* The guest frame's type. */
    ta_write_unsigned(&body, 0);
    ta_write_byte(&body, TA_OP_END);
    ta_write_byte(&body, TA_OP_BR);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_OP_END);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, 1);
    ta_write_byte(&body, TA_OP_LOCAL_SET);
    ta_write_unsigned(&body, 2);
    ta_write_byte(&body, TA_OP_END);
    ta_memory_operation(&body, TA_OP_I64_STORE, 0);
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 2);
    ta_write_byte(&body, TA_OP_END);
    if (body.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)scratch->length);
    ta_write(writer, (ta_bytes){scratch->data, scratch->length});
}

/* The code section's room beside it (a wasm-host module's globals functions and interpreted bodies
 * are written there first), and the type of its first run_interpreted/N. */
typedef struct { ta_buffer *scratch; uint32_t interpreted_types; ta_shadow_plan *shadow; ta_arena *arena; } ta_body_parts;

/* A function's body with its shadow frame (shadow.c), when a call of it may collect: its locals and
 * the frame's, then the code rewritten in scratch. False when it has none. */
static bool ta_shadow_body(ta_writer *writer, const ta_function *function, ta_body_parts parts)
{
    ta_buffer *scratch = parts.scratch;
    ta_writer code = {scratch, false, false};
    scratch->length = 0;
    ta_shadow_output rewritten = {&code, parts.arena, false};
    if (!ta_shadow_rewrite(&parts.shadow->module, function, &rewritten) || code.failed) {
        writer->failed = true;
        return true;
    }
    if (!rewritten.rewritten) return false;
    static const uint8_t frame[] = {1, TA_BOOLEAN, 1, TA_I64, 1, TA_BOOLEAN, 1, TA_NUMBER};
    _Static_assert(sizeof frame / 2 == TA_SHADOW_EXTRA_LOCALS, "one run per extra local");
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5 + sizeof frame];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false, false};
    ta_locals(&locals, function, (ta_bytes){frame, sizeof frame});
    if (locals.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)(local_output.length + scratch->length));
    ta_write(writer, (ta_bytes){local_bytes, local_output.length});
    ta_write(writer, (ta_bytes){scratch->data, scratch->length});
    return true;
}

/* Whether only the register machine runs the definition: an image for this tinyscript whose
 * register code for it survived linking (ta_bc_link), so prepare never decodes its WebAssembly body,
 * and a function that is neither the dispatch nor a table's slot 1, whose bodies prepare reads as
 * patterns for the direct dispatch call (ta_plain_dispatch, ta_plain_native_entry). Its body is the
 * stub ta_tree_attempt writes, with its locals, which give the register frame its width. */
static bool ta_register_only(const ta_image *image, uint32_t definition)
{
    if (image->target != TA_TINYSCRIPT_TARGET_DEFAULT && image->target != TA_TINYSCRIPT_TARGET_BYTECODE) return false;
    if (image->functions[definition].bc_code.length == 0) return false;
    if (image->dispatch == image->import_count + definition + 1) return false;
    return image->table_count <= 1 || image->table_functions[1] != definition + 1;
}

static void ta_bodies(ta_writer *writer, const ta_image *image, ta_body_parts parts)
{
    static const uint8_t unreached[] = {TA_OP_UNREACHABLE, TA_OP_END};
    ta_buffer *scratch = parts.scratch;
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false, false};
    uint32_t widths = ta_interpreted_widths(image);
    ta_write_unsigned(writer, image->count + ta_host_functions(image));
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        if (ta_interpreted(image, function)) {
            ta_writer stub = {scratch, false, false};
            scratch->length = 0;
            uint32_t rank = ta_width_rank(widths, function->parameter_count);
            ta_interpreted_body(&stub, function, (ta_interpreted_call){image->import_count + index, image->table_count + rank,
                                                                       parts.interpreted_types + rank});
            if (stub.failed) writer->failed = true;
            ta_write_unsigned(writer, (uint32_t)scratch->length);
            ta_write(writer, (ta_bytes){scratch->data, scratch->length});
            continue;
        }
        if (parts.shadow && ta_shadow_body(writer, function, parts)) {
            parts.shadow->rewritten[index] = true;
            continue;
        }
        ta_bytes code = ta_register_only(image, index) ? (ta_bytes){unreached, sizeof unreached} : function->code;
        ta_locals(&locals, function, (ta_bytes){0});
        ta_write_unsigned(writer, (uint32_t)(local_output.length + code.length));
        ta_write(writer, (ta_bytes){local_bytes, local_output.length});
        ta_write(writer, code);
        local_output.length = 0;
    }
    if (ta_host_abi(image)) {
        ta_host_globals(writer, parts.shadow->module.globals_global);
        if (ta_host_call(image)) ta_host_call_body(writer, image, scratch);
    }
}

static void ta_names(ta_writer *writer, const ta_image *image, ta_buffer *scratch)
{
    ta_name(writer, ta_text("name"));
    size_t start = writer->output->length;
    ta_writer names = {scratch, false, false};
    ta_write_unsigned(&names, image->count);
    for (uint32_t index = 0; index < image->count; ++index) {
        ta_write_unsigned(&names, image->import_count + index);
        ta_name(&names, image->functions[index].name);
    }
    if (!names.failed) {
        ta_write_byte(writer, 1);
        ta_write_unsigned(writer, (uint32_t)scratch->length);
        ta_write(writer, (ta_bytes){scratch->data, scratch->length});
    } else {
        writer->failed = true;
    }
    if (writer->failed) writer->output->length = start;
}

static bool ta_has_managed_abi(const ta_function *function)
{
    if (ta_wasm_type(function->result_type) != function->result_type) return true;
    for (uint32_t i = 0; i < function->parameter_count; ++i)
        if (ta_wasm_type(function->parameter_types[i]) != function->parameter_types[i]) return true;
    return false;
}

static void ta_export_abi(ta_writer *body, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < image->count; ++i) {
        const ta_function *fn = &image->functions[i];
        if (ta_visible_export(image, fn) && ta_has_managed_abi(fn)) ++count;
    }
    ta_name(body, ta_text("tinyscript.abi"));
    ta_write_byte(body, count == 0 ? 1 : 2);
    ta_write_byte(body, image->input_memory ? 1 : 0);
    if (count == 0) return;
    ta_write_unsigned(body, count);
    for (uint32_t i = 0; i < image->count; ++i) {
        const ta_function *fn = &image->functions[i];
        if (!ta_visible_export(image, fn) || !ta_has_managed_abi(fn)) continue;
        ta_write_unsigned(body, image->import_count + i);
        ta_write_byte(body, fn->result_type);
        ta_write(body, (ta_bytes){fn->parameter_types, fn->parameter_count});
    }
}

/* Whether a function of this source keeps its text: the program's own sources do, debug or not, so
 * Function.prototype.toString gives a function's source text (d-tostring-sources); the library's
 * (tinyscript:promise.js, tinyscript:host.ts, ...) do not, and their functions print as built-ins. */
static bool ta_kept_source(const ta_image *image, uint32_t source)
{
    ta_bytes name = image->sources[source].name;
    ta_bytes prefix = ta_text("tinyscript:");
    return !(name.length >= prefix.length && ta_equal((ta_bytes){name.data, prefix.length}, prefix));
}

/* Group ranges by source. An arrow nested inside a class method reuses the
 * same source bytes as the method and class. */
static void ta_debug_sources(ta_writer *module, ta_writer *body, const ta_image *image)
{
    if (image->table_count <= TA_FIRST_GUEST_SLOT) return;
    ta_name(body, ta_text("tinyscript.sources"));
    ta_write_byte(body, 1);
    for (uint32_t source = 0; source < image->source_count; ++source) {
        if (!ta_kept_source(image, source)) continue;
        uint32_t count = 0;
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (ref && image->functions[ref - 1].source == source && image->functions[ref - 1].text_end) ++count;
        }
        if (!count) continue;
        ta_name(body, image->sources[source].text);
        ta_write_unsigned(body, count);
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (!ref) continue;
            const ta_function *fn = &image->functions[ref - 1];
            if (fn->source != source || !fn->text_end) continue;
            ta_write_unsigned(body, slot);
            ta_write_unsigned(body, fn->text_start);
            ta_write_unsigned(body, fn->text_end);
        }
    }
    ta_section(module, 0, body);
}

/* tinyscript.modules: the name and the text of each source the program did not read, which a
 * ShadowRealm's importValue compiles at run time; no section when every source was read. */
static void ta_module_texts(ta_writer *module, ta_writer *body, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t source = 0; image->read && source < image->source_count; ++source)
        count += !image->read[source] && ta_kept_source(image, source) && image->sources[source].text.length;
    if (!count) return;
    ta_name(body, ta_text("tinyscript.modules"));
    ta_write_byte(body, 1);
    ta_write_unsigned(body, count);
    for (uint32_t source = 0; source < image->source_count; ++source) {
        if (image->read[source] || !ta_kept_source(image, source) || !image->sources[source].text.length) continue;
        ta_name(body, image->sources[source].name);
        ta_name(body, image->sources[source].text);
    }
    ta_section(module, 0, body);
}

ta_emit_outcome ta_emit(const ta_image *image, ta_buffer *output, ta_arena *arena)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    /* A wasm-host module's shares: the globals' functions' scratch, and its shadow stack pass. */
    size_t available = (arena->capacity - arena->used) / (1u + (image->debug ? 1u : 0u) + (ta_host_abi(image) ? 2u : 0u));
    size_t capacity = available < output->capacity ? available : output->capacity;
    uint8_t *storage = ta_allocate(arena, capacity, 1);
    if (storage == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
    ta_buffer section = {storage, capacity, 0};
    ta_writer body = {&section, false, false};
    ta_writer module = {output, false, false};
    ta_write(&module, (ta_bytes){header, sizeof header});
    ta_export_abi(&body, image);
    ta_section(&module, 0, &body);
    if (image->dispatch) {
        ta_name(&body, ta_text("tinyscript.dispatch"));
        ta_write_byte(&body, 3);
        ta_write_unsigned(&body, image->dispatch);
        ta_write_unsigned(&body, image->definition_driver);
        ta_write_unsigned(&body, image->own_value_driver);
        ta_section(&module, 0, &body);
    }
    unsigned adapters = 0;
    for (unsigned i = 0; i < image->import_count; ++i)
        if (image->coercions && image->imports[i] < TA_ALL_INTRINSICS && image->coercions[image->imports[i]]) ++adapters;
    if (adapters) {
        ta_name(&body, ta_text("tinyscript.coercion"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, adapters);
        for (unsigned i = 0; i < image->import_count; ++i) {
            if (image->imports[i] >= TA_ALL_INTRINSICS) continue;
            unsigned adapter = image->coercions[image->imports[i]];
            if (!adapter) continue;
            ta_write_unsigned(&body, i);
            ta_write_unsigned(&body, image->import_count + adapter);
        }
        ta_section(&module, 0, &body);
    }
    if (image->table_count > TA_FIRST_GUEST_SLOT) {
        ta_name(&body, ta_text("tinyscript.functions"));
        ta_write_byte(&body, 2); /* 2: each callable's argument reach follows its name. */
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (!ref) continue;
            const ta_function *fn = &image->functions[ref - 1];
            ta_write_unsigned(&body, slot);
            ta_write_byte(&body, fn->callable_kind);
            ta_write_unsigned(&body, fn->source_arity);
            ta_write_unsigned(&body, fn->name_offset - image->literal_base);
            ta_write_byte(&body, fn->argument_reach);
        }
        ta_section(&module, 0, &body);
    }
    if (image->families != TA_FAMILY_ALL) { /* d-intrinsic-families: the families the program can reach. */
        ta_name(&body, ta_text("tinyscript.intrinsics"));
        ta_write_byte(&body, TA_FAMILIES_VERSION);
        ta_write_unsigned(&body, image->families);
        ta_section(&module, 0, &body);
    }
    if (image->regexps.length) {
        ta_name(&body, ta_text("tinyscript.regexp"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->regexps);
        ta_section(&module, 0, &body);
    }
    if (image->session_variable_count) { /* d-eval-session-variables: what code compiled at run time binds. */
        ta_name(&body, ta_text("tinyscript.session-variables"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, image->session_variable_count);
        for (uint32_t i = 0; i < image->session_variable_count; ++i) {
            const ta_tinyscript_session_variable *variable = &image->session_variables[i];
            ta_name(&body, (ta_bytes){variable->name.data, variable->name.length});
            ta_write_unsigned(&body, variable->slot);
            ta_write_byte(&body, variable->read_only ? 1 : 0);
        }
        ta_section(&module, 0, &body);
    }
    if (image->namespaces.length) {
        ta_name(&body, ta_text("tinyscript.namespace"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->namespaces);
        ta_section(&module, 0, &body);
    }
    if (ta_interpreted_widths(image)) {
        /* For the host and the runtime image: each run_interpreted/N's width and table slot, then the
         * functions whose bodies call them. */
        uint32_t widths = ta_interpreted_widths(image), functions = 0;
        ta_name(&body, ta_text("tinyscript.interpreted"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, (uint32_t)__builtin_popcount(widths));
        for (uint32_t width = 0; width <= TA_MAX_PARAMETERS; ++width) {
            if (!(widths & (1u << width))) continue;
            ta_write_unsigned(&body, width);
            ta_write_unsigned(&body, image->table_count + ta_width_rank(widths, width));
        }
        for (uint32_t i = 0; i < image->count; ++i) functions += ta_interpreted(image, &image->functions[i]);
        ta_write_unsigned(&body, functions);
        for (uint32_t i = 0; i < image->count; ++i)
            if (ta_interpreted(image, &image->functions[i])) ta_write_unsigned(&body, image->import_count + i);
        ta_section(&module, 0, &body);
    }
    ta_import_types types = {0};
    ta_types(&body, image, &types);
    ta_section(&module, 1, &body);
    ta_shadow_plan shadow = {.module = {.image = image, .call_type = ta_shadow_call_type, .indirect_type = ta_shadow_indirect_type},
                             .types = &types};
    shadow.module.context = &shadow;
    if (ta_host_abi(image) && !ta_shadow_plan_open(&shadow, arena)) return TA_EMIT_WORKSPACE_EXHAUSTED;
    if (image->import_count != 0 || ta_host_abi(image)) {
        ta_imports(&body, image, &types);
        ta_section(&module, 2, &body);
    }
    ta_write_unsigned(&body, image->count + ta_host_functions(image));
    for (uint32_t index = 0; index < image->count; ++index)
        ta_write_unsigned(&body, index + types.count + (image->table_count != 0));
    for (uint32_t index = 0; index < ta_host_functions(image); ++index)
        ta_write_unsigned(&body, image->count + types.count + (image->table_count != 0) + ta_tag(image) +
                          (index == TA_HOST_GLOBAL_FUNCTIONS));
    ta_section(&module, 3, &body);
    uint32_t widths = ta_interpreted_widths(image);
    if (image->table_count || widths) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0x70); /* funcref */
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->table_count + (uint32_t)__builtin_popcount(widths));
        ta_section(&module, 4, &body);
    }
    if ((image->export_memory || image->data.length != 0) && !ta_host_abi(image)) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->input_memory ? 2u :
                          (uint32_t)((image->data.length + TA_PAGE_BYTES - 1) / TA_PAGE_BYTES));
        ta_section(&module, 5, &body);
    }
    if (ta_tag(image) && !ta_host_abi(image)) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->count + types.count + (image->table_count != 0));
        ta_section(&module, 13, &body);
    }
    if (image->binding_count || image->flag_count || shadow.used) {
        ta_write_unsigned(&body, image->binding_count + image->flag_count + (shadow.used ? 2u : 0u));
        for (const ta_module_binding *b = image->bindings; b; b = b->next) {
            uint8_t lane = ta_wasm_type(b->type);
            ta_write_byte(&body, lane);
            ta_write_byte(&body, image->start_function || b->writable);
            uint64_t bits = image->start_function ? (b->type == TA_DYNAMIC ? ta_tag_prefix(TA_VOID) : 0) : b->bits;
            if (lane == TA_I64) {
                ta_write_byte(&body, TA_OP_I64_CONST);
                ta_write_signed64(&body, bits);
            } else if (lane == TA_NUMBER) {
                ta_write_byte(&body, TA_OP_F64_CONST);
                ta_write_double(&body, (ta_binary64){.bits = bits}.number);
            } else {
                ta_write_byte(&body, TA_OP_I32_CONST);
                ta_write_signed(&body, (int32_t)bits);
            }
            ta_write_byte(&body, TA_OP_END);
        }
        for (uint32_t i = 0; i < image->flag_count; ++i) {
            static const uint8_t unset[] = {TA_BOOLEAN, 1, TA_OP_I32_CONST, 0, TA_OP_END};
            ta_write(&body, (ta_bytes){unset, sizeof unset});
        }
        if (shadow.used) { /* The shadow pointer and the realm's globals' address. */
            static const uint8_t pointer[] = {TA_BOOLEAN, 1, TA_OP_I32_CONST, 0, TA_OP_END};
            ta_write(&body, (ta_bytes){pointer, sizeof pointer});
            ta_write(&body, (ta_bytes){pointer, sizeof pointer});
        }
        ta_section(&module, 6, &body);
    }
    ta_exports(&body, image);
    ta_section(&module, 7, &body);
    if (image->start_function && !ta_host_abi(image)) {
        ta_write_unsigned(&body, image->start_function - 1 + image->import_count);
        ta_section(&module, 8, &body);
    }
    if (image->table_count) {
        uint32_t live = 0;
        for (uint32_t i = 0; i < image->table_count; ++i)
            if (image->table_functions[i]) ++live;
        ta_write_unsigned(&body, live);
        for (uint32_t i = 0; i < image->table_count; ++i) {
            if (!image->table_functions[i]) continue;
            ta_write_byte(&body, 0); /* Active index segment in the default table. */
            ta_write_byte(&body, TA_OP_I32_CONST);
            ta_write_signed(&body, (int32_t)i);
            ta_write_byte(&body, TA_OP_END);
            ta_write_byte(&body, 1);
            ta_write_unsigned(&body, image->import_count + image->table_functions[i] - 1);
        }
        ta_section(&module, 9, &body);
    }
    if (ta_host_abi(image)) {
        /* The globals' functions are written in the arena's other half, beside the code section. */
        uint8_t *globals = ta_allocate(arena, capacity, 1);
        if (globals == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
        ta_buffer scratch = {globals, capacity, 0};
        ta_bodies(&body, image, (ta_body_parts){&scratch, ta_interpreted_types(image, &types), &shadow, arena});
    } else {
        ta_bodies(&body, image, (ta_body_parts){NULL, 0, NULL, NULL});
    }
    ta_section(&module, 10, &body);
    if (shadow.used) {
        /* For the runtime: the shadow pointer's global (docs/wasm-host.md, collection). */
        ta_name(&body, ta_text("tinyscript.shadow"));
        ta_write_byte(&body, 2);
        ta_write_unsigned(&body, shadow.module.globals_global - 1);
        /* And the functions the pass rewrote, whose register code the runtime image runs instead of
         * them (ta_tinyscript_runtime_image). */
        uint32_t framed = 0;
        for (uint32_t i = 0; i < image->count; ++i) framed += shadow.rewritten[i];
        ta_write_unsigned(&body, framed);
        for (uint32_t i = 0; i < image->count; ++i)
            if (shadow.rewritten[i]) ta_write_unsigned(&body, image->import_count + i);
        ta_section(&module, 0, &body);
    }
    if ((image->data.length != 0 || image->export_memory) && ta_host_abi(image)) {
        /* The literals stay with the image for the runtime, which reads them from its prepared copy;
         * the shared memory's addresses are the runtime's (ta_tinyscript_runtime_image). */
        ta_name(&body, ta_text("tinyscript.data"));
        ta_write_byte(&body, 1);
        ta_write_byte(&body, image->export_memory ? 1 : 0);
        ta_write(&body, image->data);
        ta_section(&module, 0, &body);
    } else if (image->data.length != 0) {
        static const uint8_t data_header[] = {1, 0, 0x41, 0, 0x0b};
        ta_write(&body, (ta_bytes){data_header, sizeof data_header});
        ta_write_unsigned(&body, (uint32_t)image->data.length);
        ta_write(&body, image->data);
        ta_section(&module, 11, &body);
    }
    if (image->positions.length) {
        ta_name(&body, ta_text("tinyscript.positions"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->positions);
        ta_section(&module, 0, &body);
    }
    uint32_t bc_entries = 0;
    for (uint32_t i = 0; i < image->count; ++i)
        if (image->functions[i].bc_code.length != 0) ++bc_entries;
    if (bc_entries != 0) {
        ta_name(&body, ta_text("tinyscript.bc"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, bc_entries);
        for (uint32_t i = 0; i < image->count; ++i) {
            if (image->functions[i].bc_code.length == 0) continue;
            ta_write_unsigned(&body, i);
            ta_write(&body, image->functions[i].bc_code);
        }
        ta_section(&module, 0, &body);
    }
    if (image->bc_positions.length != 0) {
        ta_name(&body, ta_text("tinyscript.bc-positions"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->bc_positions);
        ta_section(&module, 0, &body);
    }
    if (image->layouts) {
        ta_name(&body, ta_text("tinyscript.layouts"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, image->layouts->index + 1);
        /* Linked in reverse discovery order; the decoder fills indices
         * backwards so instructions retain their zero-based ordinals. */
        for (const ta_image_layout *layout = image->layouts; layout; layout = layout->previous) {
            ta_write_unsigned(&body, layout->count);
            for (unsigned i = 0; i < layout->count; ++i) ta_write_unsigned(&body, layout->names[i]);
        }
        ta_section(&module, 0, &body);
    }
    ta_debug_sources(&module, &body, image);
    ta_module_texts(&module, &body, image);
    if (image->debug) {
        uint8_t *names = ta_allocate(arena, capacity, 1);
        if (names == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
        ta_buffer scratch = {names, capacity, 0};
        ta_names(&body, image, &scratch);
        ta_section(&module, 0, &body);
    }
    if (!module.failed) return TA_EMITTED;
    /* A section that outgrew its room ran out of the workspace when the workspace, not the image's
     * buffer, bounded that room. */
    return body.failed && capacity < output->capacity ? TA_EMIT_WORKSPACE_EXHAUSTED : TA_EMIT_IMAGE_FULL;
}
