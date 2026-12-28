#include "internal.h"
#include "instructions.inc"
#include "shadow.h"
#include "suspend.h"

typedef struct {
    uint32_t source, slot, start, end;
} ta_debug_span;

typedef struct {
    ta_debug_span *items;
    uint32_t count;
} ta_debug_span_array;

typedef struct {
    ta_writer *module, *body;
    ta_arena *arena;
    ta_debug_span_array spans;
} ta_emission;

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

/* Metadata records have the same payload on both targets, but native records are just a
 * length-prefixed record, not WebAssembly custom sections. */
static void ta_metadata(ta_writer *writer, ta_writer *body, const ta_image *image)
{
    if (image->target == TA_TINYSCRIPT_TARGET_WASM) {
        ta_section(writer, 0, body);
        return;
    }
    if (body->failed) writer->failed = true;
    ta_name(writer, (ta_bytes){body->output->data, body->output->length});
    body->output->length = 0;
}

typedef struct {
    ta_bytes arguments;
    const uint8_t *results;
    uint32_t count;
} ta_type_signature;

static void ta_type_write(ta_writer *writer, ta_type_signature signature)
{
    ta_write_byte(writer, 0x60);
    ta_write_unsigned(writer, (uint32_t)signature.arguments.length);
    for (size_t index = 0; index < signature.arguments.length; ++index)
        ta_write_byte(writer, ta_wasm_type(signature.arguments.data[index]));
    ta_write_unsigned(writer, signature.count);
    for (uint32_t index = 0; index < signature.count; ++index)
        ta_write_byte(writer, ta_wasm_type(signature.results[index]));
}

static void ta_type(ta_writer *writer, ta_bytes arguments, uint8_t result)
{
    ta_type_write(writer, (ta_type_signature){arguments, &result, result == TA_VOID ? 0u : 1u});
}

static bool ta_private_multi(const ta_function *function)
{
    return function->result_shape != NULL && function->result_shape->count >= 2;
}

static void ta_function_type(ta_writer *writer, const ta_function *function)
{
    ta_bytes arguments = {function->parameter_types, function->parameter_count};
    if (ta_private_multi(function)) {
        ta_type_write(writer, (ta_type_signature){arguments, function->result_shape->types,
            function->result_shape->count});
        return;
    }
    ta_type(writer, arguments, function->result_type);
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
    return image->table_count != 0;
}

static uint32_t ta_host_functions(const ta_image *image)
{
    return TA_HOST_GLOBAL_FUNCTIONS + ta_host_call(image) + 1u;
}

/* Suspending guest bodies are compiled as explicit resume states, not runtime bytecode calls. */
static bool ta_suspending(const ta_image *image, const ta_function *function)
{
    return ta_function_suspends(function,
        image->module_body ? &image->functions[image->module_body - 1] : NULL);
}

/* Whether the module needs the continuation helper in its table. */
static uint32_t ta_has_suspensions(const ta_image *image)
{
    for (uint32_t i = 0; i < image->count; ++i)
        if (ta_suspending(image, &image->functions[i])) return 1;
    return 0;
}

enum { TA_RESUME_PAGE_BITS = 7, TA_RESUME_PAGE_SIZE = 1 << TA_RESUME_PAGE_BITS, TA_RESUME_LEAF_SIZE = 32 };

/* Scheduler adapters share conversion and retained-frame work by WASM signature
 * and saved-frame convention. Dispatch functions contain only typed direct calls:
 * neither the guest table nor its externally writable continuation slot is used.
 * All helpers follow the original and host functions, preserving their IDs. */
typedef struct {
    uint32_t owner, start, count, filled, root, next, hash;
    bool saved;
} ta_resume_group;

typedef struct { uint32_t start, count, group, left; } ta_resume_node;

typedef struct {
    ta_resume_group *groups;
    ta_resume_node *nodes;
    uint32_t *owners, *members;
    uint32_t count, node_count, pages, first_function, first_type;
} ta_resume_plan;

static bool ta_resume_equivalent(const ta_function *a, const ta_function *b)
{
    if (a->parameter_count != b->parameter_count || (a->result_type == TA_VOID) != (b->result_type == TA_VOID) ||
        ta_wasm_type(a->result_type) != ta_wasm_type(b->result_type)) return false;
    for (uint32_t parameter = 0; parameter < a->parameter_count; ++parameter)
        if (ta_wasm_type(a->parameter_types[parameter]) != ta_wasm_type(b->parameter_types[parameter])) return false;
    return true;
}

static bool ta_resume_plan_open(ta_resume_plan *plan, const ta_image *image, ta_arena *arena)
{
    plan->first_function = image->import_count + image->count + ta_host_functions(image);
    plan->pages = (image->count + TA_RESUME_PAGE_SIZE - 1u) / TA_RESUME_PAGE_SIZE;
    if (image->count == 0) return true;
    plan->groups = ta_allocate(arena, image->count * sizeof *plan->groups, _Alignof(ta_resume_group));
    plan->nodes = ta_allocate(arena, 2u * image->count * sizeof *plan->nodes, _Alignof(ta_resume_node));
    plan->owners = ta_allocate(arena, image->count * sizeof *plan->owners, _Alignof(uint32_t));
    plan->members = ta_allocate(arena, image->count * sizeof *plan->members, _Alignof(uint32_t));
    uint32_t *buckets = ta_allocate(arena, image->count * sizeof *buckets, _Alignof(uint32_t));
    if (!plan->groups || !plan->nodes || !plan->owners || !plan->members || !buckets) return false;
    for (uint32_t index = 0; index < image->count; ++index) buckets[index] = UINT32_MAX;
    for (uint32_t owner = 0; owner < image->count; ++owner) {
        const ta_function *function = &image->functions[owner];
        if (ta_private_multi(function)) {
            plan->owners[owner] = UINT32_MAX;
            continue;
        }
        bool saved = ta_suspending(image, function);
        uint32_t hash = ((uint32_t)ta_wasm_type(function->result_type) * 2u + saved) * 16777619u;
        hash = (hash ^ function->parameter_count) * 16777619u;
        for (uint32_t parameter = 0; parameter < function->parameter_count; ++parameter)
            hash = (hash ^ ta_wasm_type(function->parameter_types[parameter])) * 16777619u;
        uint32_t bucket = hash % image->count, group = buckets[bucket];
        while (group != UINT32_MAX) {
            const ta_resume_group *candidate = &plan->groups[group];
            if (candidate->hash == hash && candidate->saved == saved &&
                ta_resume_equivalent(function, &image->functions[candidate->owner])) break;
            group = candidate->next;
        }
        if (group == UINT32_MAX) {
            group = plan->count++;
            plan->groups[group] = (ta_resume_group){.owner = owner, .saved = saved, .hash = hash, .next = buckets[bucket]};
            buckets[bucket] = group;
        }
        plan->owners[owner] = group;
        ++plan->groups[group].count;
    }
    uint32_t start = 0;
    for (uint32_t group = 0; group < plan->count; ++group) {
        plan->groups[group].start = start;
        start += plan->groups[group].count;
    }
    for (uint32_t owner = 0; owner < image->count; ++owner) {
        if (plan->owners[owner] == UINT32_MAX) continue;
        ta_resume_group *group = &plan->groups[plan->owners[owner]];
        plan->members[group->start + group->filled++] = owner;
    }
    /* Build the balanced dispatch trees iteratively. A leaf has at most 32
     * targets, an internal body two tail calls; no function-sized giant CFG. */
    for (uint32_t group = 0; group < plan->count; ++group) {
        plan->groups[group].root = plan->node_count;
        plan->nodes[plan->node_count++] = (ta_resume_node){.start = plan->groups[group].start,
            .count = plan->groups[group].count, .group = group};
    }
    for (uint32_t index = 0; index < plan->node_count; ++index) {
        ta_resume_node *node = &plan->nodes[index];
        if (node->count <= TA_RESUME_LEAF_SIZE) continue;
        node->left = plan->node_count;
        uint32_t left = node->count / 2u;
        plan->nodes[plan->node_count++] = (ta_resume_node){.start = node->start, .count = left, .group = node->group};
        plan->nodes[plan->node_count++] = (ta_resume_node){.start = node->start + left,
            .count = node->count - left, .group = node->group};
    }
    return true;
}

static uint32_t ta_resume_functions(const ta_resume_plan *plan)
{
    return plan->pages + plan->count + plan->node_count;
}

typedef struct {
    uint16_t signatures[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES];
    uint16_t slots[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES];
    uint32_t count;
    ta_resume_plan *resume;
} ta_import_types;

/* Each literal arity has a distinct WASM type but all import the same
 * Tinyscript operation. The descriptor and guest value lanes are typed. */
static unsigned ta_import_signature(unsigned entry)
{
    return entry < TA_ALL_INTRINSICS ? ta_intrinsics[entry].type : TA_ALL_SIGNATURES + entry - TA_ALL_INTRINSICS;
}

/* A wasm-host module's pass (shadow.c): what it reads of the module and which functions it rewrote.
 * The module has three globals past the bindings'
 * and flags': the shadow pointer, the realm's globals' address and the resume storage address. */
typedef struct {
    ta_shadow_module module;
    bool *may_collect, *rewritten;
    uint32_t *offsets, *widths;
} ta_shadow_plan;

/* Which functions may reach a collection: a suspending one, one that calls the runtime or a table
 * slot, and one that calls a function that may, to a fixed point. */
static bool ta_shadow_plan_open(ta_shadow_plan *plan, ta_arena *arena)
{
    const ta_image *image = plan->module.image;
    uint32_t count = image->count;
    plan->may_collect = ta_allocate(arena, count + 1, 1);
    plan->rewritten = ta_allocate(arena, count + 1, 1);
    plan->widths = ta_allocate(arena, ((size_t)count + 1) * sizeof *plan->widths, _Alignof(uint32_t));
    if (!plan->may_collect || !plan->rewritten || !plan->widths || !ta_shadow_roots(&plan->module, arena)) return false;
    ta_zero(plan->widths, ((size_t)count + 1) * sizeof *plan->widths);
    ta_zero(plan->rewritten, count + 1);
    plan->module.may_collect = plan->may_collect;
    for (uint32_t i = 0; i < count; ++i) {
        const ta_function *function = &image->functions[i];
        plan->may_collect[i] = ta_suspending(image, function);
        if (!plan->may_collect[i] && plan->module.roots[i] == NULL) return false;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (plan->may_collect[i]) continue;
            for (const ta_root_call *call = plan->module.roots[i]->selection.calls; call != NULL; call = call->previous) {
                if (!call->runtime && (call->resolved == NULL || *call->resolved >= image->import_count + count)) return false;
                if (ta_shadow_call_collects(&plan->module, call)) {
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
    uint32_t widths = ta_has_suspensions(image);
    ta_write_unsigned(writer, image->count + types->count + (image->table_count != 0) + 3u +
                      ta_host_call(image) + (widths != 0) + types->resume->count);
    uint8_t frame[TA_MAX_PARAMETERS];
    for (uint32_t i = 0; i < image->call_arity; ++i) frame[i] = TA_DYNAMIC;
    if (image->table_count) {
        frame[image->call_arity] = TA_BOOLEAN; /* Guest frame has a new.target lane. */
        ta_type(writer, (ta_bytes){frame, image->call_arity + 1}, TA_DYNAMIC);
    }
    for (uint32_t index = 0; index < types->count; ++index) {
        unsigned signature = types->signatures[index];
        if (signature >= TA_ALL_SIGNATURES + TA_LITERAL_FIELDS) {
            uint32_t count = signature - TA_ALL_SIGNATURES - TA_LITERAL_FIELDS + 3u;
            frame[count - 1] = TA_BOOLEAN;
            ta_type(writer, (ta_bytes){frame, count}, TA_DYNAMIC);
            frame[count - 1] = TA_DYNAMIC;
            continue;
        }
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
    for (uint32_t index = 0; index < image->count; ++index)
        ta_function_type(writer, &image->functions[index]);
    /* The runtime's exception tag, shared by guest throws and runtime errors. */
    const uint8_t payload = TA_DYNAMIC;
    ta_type(writer, (ta_bytes){&payload, 1}, TA_VOID);
    const uint8_t address = TA_BOOLEAN;
    ta_type(writer, (ta_bytes){&address, 1}, TA_VOID);
    if (ta_host_call(image)) { /* tinyscript.call(slot, window) -> thrown. */
        static const uint8_t operands[] = {TA_BOOLEAN, TA_BOOLEAN};
        ta_type(writer, (ta_bytes){operands, sizeof operands}, TA_BOOLEAN);
    }
    static const uint8_t resume[] = {TA_BOOLEAN, TA_BOOLEAN};
    ta_type(writer, (ta_bytes){resume, sizeof resume}, TA_BOOLEAN);
    if (widths) {
        static const uint8_t operands[] = {TA_BOOLEAN, TA_BOOLEAN, TA_I64};
        ta_type(writer, (ta_bytes){operands, sizeof operands}, TA_I64);
    }
    types->resume->first_type = image->count + types->count + (image->table_count != 0) + 3u +
        ta_host_call(image) + (widths != 0);
    for (uint32_t group = 0; group < types->resume->count; ++group) {
        const ta_function *function = &image->functions[types->resume->groups[group].owner];
        ta_write_byte(writer, 0x60);
        ta_write_unsigned(writer, function->parameter_count + 1u);
        for (uint32_t parameter = 0; parameter < function->parameter_count; ++parameter)
            ta_write_byte(writer, ta_wasm_type(function->parameter_types[parameter]));
        ta_write_byte(writer, TA_BOOLEAN); /* Validated, import-relative target index. */
        ta_write_byte(writer, function->result_type != TA_VOID);
        if (function->result_type != TA_VOID) ta_write_byte(writer, ta_wasm_type(function->result_type));
    }
}

/* The continuation helper's type, past the module's other types. */
static uint32_t ta_continuation_type(const ta_image *image, const ta_import_types *types)
{
    return image->count + types->count + (image->table_count != 0) + 3u + ta_host_call(image);
}

/* An import whose WASM type follows the image (a frame's lanes follow its call arity, a literal's its
 * field count) takes, for an external host, its parameter count after a slash: the runtime exports
 * one function per count, as an engine links an import to an export of exactly its type. */
static uint32_t ta_import_width(const ta_image *image, unsigned entry)
{
    if (entry >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS)
        return entry - TA_ALL_INTRINSICS - TA_LITERAL_FIELDS + 3u;
    unsigned signature = ta_import_signature(entry);
    if (signature >= TA_ALL_SIGNATURES) return 2 + signature - TA_ALL_SIGNATURES;
    if (ta_signatures[signature].frame) return image->call_arity + (ta_signatures[signature].count - 3u);
    return 0;
}

static void ta_imports(ta_writer *writer, const ta_image *image, const ta_import_types *types)
{
    uint32_t count = image->import_count;
    ta_write_unsigned(writer, count + 2u);
    for (uint32_t index = 0; index < count; ++index) {
        unsigned entry = image->imports[index];
        unsigned intrinsic = entry < TA_ALL_INTRINSICS ? entry :
            entry < TA_ALL_INTRINSICS + TA_LITERAL_FIELDS ? TA_INTRINSIC_SHAPE_LITERAL : TA_INTRINSIC_CALL_NATIVE_FRAME;
        ta_bytes name = ta_text(ta_intrinsics[intrinsic].name);
        uint32_t width = ta_import_width(image, entry);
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
    /* The runtime's memory, unbounded, and its exception tag, which a guest throw and the runtime's
     * thrown errors share. */
    ta_name(writer, ta_text("tinyscript"));
    ta_name(writer, ta_text("memory"));
    ta_write_byte(writer, 2);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, 0);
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
    /* The start function is the host's to call, once it has given the runtime the globals
     * functions a run of the runtime's own needs (docs/wasm-host.md). */
    uint32_t widths = ta_has_suspensions(image);
    ta_write_unsigned(writer, count + ta_host_functions(image) + (image->start_function != 0) + (widths != 0));
    if (widths) { /* For the host to bind the runtime's continuation helper. */
        ta_name(writer, ta_text("tinyscript.table"));
        ta_write_byte(writer, 1);
        ta_write_unsigned(writer, 0);
    }
    if (image->start_function) {
        ta_name(writer, ta_text("tinyscript.start"));
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, image->start_function - 1 + image->import_count);
    }
    static const char *const names[] = {"tinyscript.globals", "tinyscript.call", "tinyscript.resume"};
    for (uint32_t i = 0; i < ta_host_functions(image); ++i) {
        ta_name(writer, ta_text(names[i == 0 ? 0 : i == 1 && ta_host_call(image) ? 1 : 2]));
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, image->import_count + image->count + i);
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

static void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index)
{
    ta_write_byte(writer, opcode);
    ta_write_unsigned(writer, index);
}

/* tinyscript.globals(address): the address of the realm's globals, kept in the module's global for
 * it, through which its code reads and writes its mutable globals (shadow.c). */
static void ta_host_globals(ta_writer *writer, uint32_t globals_global)
{
    uint8_t body[16];
    ta_buffer output = {body, sizeof body, 0};
    ta_writer code = {&output, false};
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
    ta_writer body = {scratch, false};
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

/* Scratch for host entry points and continuation bodies, plus the continuation helper's type. */
typedef struct {
    ta_buffer *scratch;
    uint32_t continuation_type;
    ta_shadow_plan *shadow;
    ta_resume_plan *resume;
    ta_arena *arena;
} ta_body_parts;

/* Resolve the runtime's retained language frame before delivering a result or exception.
 * No guest instructions run while resolving this address. */
static void ta_host_resume_frame(ta_writer *writer, const ta_image *image, ta_body_parts parts)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, TA_SUSPEND_FRAME);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, 0);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)image->table_count);
    ta_index_instruction(writer, TA_OP_CALL_INDIRECT, parts.continuation_type);
    ta_write_unsigned(writer, 0);
    ta_write_byte(writer, TA_OP_I32_WRAP_I64);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, 1);
}

typedef struct { ta_body_parts parts; uint32_t group; } ta_resume_entry;

/* One signature, for both selector modes: conversions and result delivery are
 * independent of how many functions have this signature. Local 3 is true for a
 * saved invocation. The outer adapter alone catches the shared exception tag. */
static void ta_host_resume_entry(ta_writer *writer, const ta_image *image, ta_resume_entry entry)
{
    const ta_resume_plan *plan = entry.parts.resume;
    const ta_resume_group *group = &plan->groups[entry.group];
    const ta_function *function = &image->functions[group->owner];
    ta_write_unsigned(writer, 2);
    ta_write_unsigned(writer, 1);
    ta_write_byte(writer, TA_I64);
    ta_write_unsigned(writer, 1);
    ta_write_byte(writer, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, 0);
    ta_write_byte(writer, TA_OP_I32_GE_S);
    ta_index_instruction(writer, TA_OP_LOCAL_TEE, 3);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, group->saved ? TA_BOOLEAN : TA_VOID);
    if (group->saved) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
        ta_write_byte(writer, TA_OP_ELSE);
        ta_write_byte(writer, TA_OP_I32_CONST);
        ta_write_signed(writer, 0); /* Fresh invocation has no frame to restore. */
    } else {
        ta_write_byte(writer, TA_OP_UNREACHABLE);
    }
    ta_write_byte(writer, TA_OP_END);
    if (group->saved) {
        ta_write_byte(writer, TA_OP_GLOBAL_SET);
        ta_write_unsigned(writer, entry.parts.shadow->module.globals_global + 1);
    }
    for (uint32_t parameter = 0; parameter < function->parameter_count; ++parameter) {
        uint8_t lane = ta_wasm_type(function->parameter_types[parameter]);
        if (group->saved) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, 3);
            ta_write_byte(writer, TA_OP_IF);
            ta_write_byte(writer, lane);
            ta_write_byte(writer, lane == TA_I64 ? TA_OP_I64_CONST : lane == TA_NUMBER ? TA_OP_F64_CONST :
                lane == TA_F32 ? TA_OP_F32_CONST : TA_OP_I32_CONST);
            if (lane == TA_NUMBER) ta_write_double(writer, 0);
            else if (lane == TA_F32) {
                static const uint8_t zero[] = {0, 0, 0, 0};
                ta_write(writer, (ta_bytes){zero, sizeof zero});
            } else ta_write_unsigned(writer, 0);
            ta_write_byte(writer, TA_OP_ELSE);
        }
        ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
        ta_memory_operation(writer, lane == TA_I64 || lane == TA_F32 ? TA_OP_I64_LOAD : TA_OP_F64_LOAD, 8 * parameter);
        if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I32_TRUNC_F64_S);
        if (lane == TA_F32) {
            ta_write_byte(writer, TA_OP_I32_WRAP_I64);
            ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
        }
        if (group->saved) ta_write_byte(writer, TA_OP_END);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, INT32_MAX);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)image->import_count);
    ta_write_byte(writer, TA_OP_I32_SUB);
    ta_index_instruction(writer, TA_OP_CALL, plan->first_function + plan->pages + plan->count + group->root);
    if (function->result_type != TA_VOID) {
        uint8_t lane = ta_wasm_type(function->result_type);
        if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        if (lane == TA_NUMBER || lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
        if (lane == TA_F32) {
            ta_write_byte(writer, TA_OP_I32_REINTERPRET_F32);
            ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
        }
        ta_index_instruction(writer, TA_OP_LOCAL_SET, 2);
        if (group->saved) {
            ta_host_resume_frame(writer, image, entry.parts);
            ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
            ta_memory_operation(writer, TA_OP_I64_LOAD, 8 * TA_SUSPEND_OPERATION);
            ta_write_byte(writer, TA_OP_I64_CONST);
            ta_write_signed64(writer, TA_SUSPEND_RETURN);
            ta_write_byte(writer, TA_OP_I64_EQ);
            ta_write_byte(writer, TA_OP_IF);
            ta_write_byte(writer, TA_VOID);
        }
        ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, 2);
        ta_memory_operation(writer, TA_OP_I64_STORE, group->saved ? 8 * TA_SUSPEND_VALUE : 0);
        if (group->saved) ta_write_byte(writer, TA_OP_END);
    }
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_unsigned(writer, 0);
}

static void ta_resume_body_end(ta_writer *writer, ta_writer *body)
{
    ta_write_byte(body, TA_OP_END);
    if (body->failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)body->output->length);
    ta_write(writer, (ta_bytes){body->output->data, body->output->length});
}

/* Each page routes original guest indices to signature wrappers. Repeated
 * signatures share a branch label; partial pages retain an unreachable default. */
static void ta_resume_page(ta_writer *writer, uint32_t page, ta_body_parts parts)
{
    const ta_resume_plan *plan = parts.resume;
    const ta_image *image = parts.shadow->module.image;
    uint32_t start = page * TA_RESUME_PAGE_SIZE, width = image->count - start;
    if (width > TA_RESUME_PAGE_SIZE) width = TA_RESUME_PAGE_SIZE;
    uint32_t groups[TA_RESUME_PAGE_SIZE], labels[TA_RESUME_PAGE_SIZE], count = 0;
    for (uint32_t slot = 0; slot < width; ++slot) {
        uint32_t group = plan->owners[start + slot], label = 0;
        while (label < count && groups[label] != group) ++label;
        if (label == count) groups[count++] = group;
        labels[slot] = label;
    }
    parts.scratch->length = 0;
    ta_writer body = {parts.scratch, false};
    ta_write_unsigned(&body, 0);
    for (uint32_t label = 0; label <= count; ++label) {
        ta_write_byte(&body, TA_OP_BLOCK);
        ta_write_byte(&body, TA_VOID);
    }
    ta_index_instruction(&body, TA_OP_LOCAL_GET, 0);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, INT32_MAX);
    ta_write_byte(&body, TA_OP_I32_AND);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, (int32_t)(image->import_count + start));
    ta_write_byte(&body, TA_OP_I32_SUB);
    ta_write_byte(&body, TA_OP_BR_TABLE);
    ta_write_unsigned(&body, width);
    for (uint32_t slot = 0; slot < width; ++slot) ta_write_unsigned(&body, labels[slot]);
    ta_write_unsigned(&body, count);
    for (uint32_t label = 0; label < count; ++label) {
        ta_write_byte(&body, TA_OP_END);
        if (groups[label] == UINT32_MAX) {
            ta_write_byte(&body, TA_OP_UNREACHABLE);
            continue;
        }
        ta_index_instruction(&body, TA_OP_LOCAL_GET, 0);
        ta_index_instruction(&body, TA_OP_LOCAL_GET, 1);
        ta_index_instruction(&body, TA_OP_RETURN_CALL, plan->first_function + plan->pages + groups[label]);
    }
    ta_write_byte(&body, TA_OP_END);
    ta_write_byte(&body, TA_OP_UNREACHABLE);
    ta_resume_body_end(writer, &body);
}

/* Typed dispatch trees forward lanes without conversion. Internal bodies split
 * at the next member's original index. Leaves check exact membership before a
 * direct tail call, so even a misrouted index cannot select a different group. */
static void ta_resume_dispatch(ta_writer *writer, uint32_t index, ta_body_parts parts)
{
    const ta_resume_plan *plan = parts.resume;
    const ta_image *image = parts.shadow->module.image;
    const ta_resume_node *node = &plan->nodes[index];
    const ta_function *function = &image->functions[plan->groups[node->group].owner];
    uint32_t selector = function->parameter_count;
    parts.scratch->length = 0;
    ta_writer body = {parts.scratch, false};
    ta_write_unsigned(&body, 0);
    if (node->count > TA_RESUME_LEAF_SIZE) {
        ta_index_instruction(&body, TA_OP_LOCAL_GET, selector);
        ta_write_byte(&body, TA_OP_I32_CONST);
        ta_write_signed(&body, (int32_t)plan->members[plan->nodes[node->left + 1u].start]);
        ta_write_byte(&body, TA_OP_I32_LT_U);
        ta_write_byte(&body, TA_OP_IF);
        ta_write_byte(&body, TA_VOID);
        for (uint32_t child = 0; child < 2; ++child) {
            for (uint32_t parameter = 0; parameter <= selector; ++parameter)
                ta_index_instruction(&body, TA_OP_LOCAL_GET, parameter);
            ta_index_instruction(&body, TA_OP_RETURN_CALL,
                plan->first_function + plan->pages + plan->count + node->left + child);
            if (child == 0) ta_write_byte(&body, TA_OP_END);
        }
    } else {
        for (uint32_t member = 0; member < node->count; ++member) {
            uint32_t owner = plan->members[node->start + member];
            ta_index_instruction(&body, TA_OP_LOCAL_GET, selector);
            ta_write_byte(&body, TA_OP_I32_CONST);
            ta_write_signed(&body, (int32_t)owner);
            ta_write_byte(&body, TA_OP_I32_EQ);
            ta_write_byte(&body, TA_OP_IF);
            ta_write_byte(&body, TA_VOID);
            for (uint32_t parameter = 0; parameter < selector; ++parameter)
                ta_index_instruction(&body, TA_OP_LOCAL_GET, parameter);
            ta_index_instruction(&body, TA_OP_RETURN_CALL, image->import_count + owner);
            ta_write_byte(&body, TA_OP_END);
        }
        ta_write_byte(&body, TA_OP_UNREACHABLE);
    }
    ta_resume_body_end(writer, &body);
}

static void ta_host_resume_body(ta_writer *writer, const ta_image *image, ta_body_parts parts)
{
    ta_buffer *scratch = parts.scratch;
    scratch->length = 0;
    ta_writer body = {scratch, false};
    ta_write_unsigned(&body, 2);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_I64);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_BOOLEAN); /* Local 3: the validated, import-relative index. */
    ta_write_byte(&body, TA_OP_BLOCK);
    ta_write_byte(&body, TA_I64);
    ta_write_byte(&body, TA_OP_TRY_TABLE);
    ta_write_byte(&body, TA_VOID);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, 0);
    ta_write_unsigned(&body, 0);
    ta_write_unsigned(&body, 0);
    /* Only bit 31 is a flag. Keep every other bit in the unsigned bounds check,
     * including subtraction's wraparound for imports. No masked high index may
     * alias a guest function. */
    ta_index_instruction(&body, TA_OP_LOCAL_GET, 0);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, INT32_MAX);
    ta_write_byte(&body, TA_OP_I32_AND);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, (int32_t)image->import_count);
    ta_write_byte(&body, TA_OP_I32_SUB);
    ta_index_instruction(&body, TA_OP_LOCAL_TEE, 3);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_signed(&body, (int32_t)image->count);
    ta_write_byte(&body, TA_OP_I32_GE_U);
    ta_write_byte(&body, TA_OP_IF);
    ta_write_byte(&body, TA_VOID);
    ta_write_byte(&body, TA_OP_UNREACHABLE);
    ta_write_byte(&body, TA_OP_END);
    /* Both modes use the same page dispatch. The signature wrapper interprets
     * bit 31; the outer adapter keeps the one shared exception catch active
     * while a page tail-calls that wrapper. */
    uint32_t pages = parts.resume->pages;
    if (image->count == 0) {
        ta_write_byte(&body, TA_OP_UNREACHABLE);
    } else {
        for (uint32_t page = 0; page <= pages; ++page) {
            ta_write_byte(&body, TA_OP_BLOCK);
            ta_write_byte(&body, TA_VOID);
        }
        ta_index_instruction(&body, TA_OP_LOCAL_GET, 3);
        ta_write_byte(&body, TA_OP_I32_CONST);
        ta_write_signed(&body, TA_RESUME_PAGE_BITS);
        ta_write_byte(&body, TA_OP_I32_SHR_U);
        ta_write_byte(&body, TA_OP_BR_TABLE);
        ta_write_unsigned(&body, pages);
        for (uint32_t page = 0; page <= pages; ++page) ta_write_unsigned(&body, page);

        for (uint32_t page = 0; page < pages; ++page) {
            ta_write_byte(&body, TA_OP_END); /* The page's branch target. */
            ta_index_instruction(&body, TA_OP_LOCAL_GET, 0);
            ta_index_instruction(&body, TA_OP_LOCAL_GET, 1);
            ta_index_instruction(&body, TA_OP_CALL, parts.resume->first_function + page);
            ta_write_byte(&body, TA_OP_RETURN);
        }
        ta_write_byte(&body, TA_OP_END); /* Invalid page. */
        ta_write_byte(&body, TA_OP_UNREACHABLE);
    }
    ta_write_byte(&body, TA_OP_END);
    ta_write_byte(&body, TA_OP_UNREACHABLE);
    ta_write_byte(&body, TA_OP_END);
    ta_write_byte(&body, TA_OP_LOCAL_SET);
    ta_write_unsigned(&body, 2);
    if (ta_has_suspensions(image)) ta_host_resume_frame(&body, image, parts);
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_OP_LOCAL_GET);
    ta_write_unsigned(&body, 2);
    ta_memory_operation(&body, TA_OP_I64_STORE, 8 * TA_SUSPEND_VALUE);
    ta_write_byte(&body, TA_OP_I32_CONST);
    ta_write_unsigned(&body, 1);
    ta_write_byte(&body, TA_OP_END);
    if (body.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)scratch->length);
    ta_write(writer, (ta_bytes){scratch->data, scratch->length});
}

/* A function's body with the shadow frame, landing restore or mutable-global rewrites shadow.c
 * selected: its locals and the frame's, then the code rewritten in scratch. False when it has none. */
static bool ta_shadow_body(ta_writer *writer, uint32_t owner, ta_body_parts parts)
{
    const ta_function *function = &parts.shadow->module.image->functions[owner];
    ta_buffer *scratch = parts.scratch;
    ta_writer code = {scratch, false};
    scratch->length = 0;
    ta_shadow_output rewritten = {.output = &code, .arena = parts.arena};
    if (!ta_shadow_rewrite(&parts.shadow->module, owner, &rewritten) || code.failed) {
        writer->failed = true;
        return true;
    }
    if (!rewritten.rewritten) return false;
    static const uint8_t frame[] = {1, TA_BOOLEAN, 1, TA_I64, 1, TA_BOOLEAN, 1, TA_NUMBER};
    _Static_assert(sizeof frame / 2 == TA_SHADOW_EXTRA_LOCALS, "one run per extra local");
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5 + sizeof frame];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false};
    ta_locals(&locals, function, (ta_bytes){frame, sizeof frame});
    if (locals.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)(local_output.length + scratch->length));
    ta_write(writer, (ta_bytes){local_bytes, local_output.length});
    ta_write(writer, (ta_bytes){scratch->data, scratch->length});
    return true;
}

/* Only language-suspending bodies have saved frames and explicit resume states. */
static void ta_saved_body(ta_writer *writer, uint32_t owner, ta_body_parts parts)
{
    const ta_image *image = parts.shadow->module.image;
    const ta_function *function = &image->functions[owner];
    ta_buffer *scratch = parts.scratch;
    ta_writer saved = {scratch, false};
    scratch->length = 0;
    ta_suspend_output output = {.output = {.output = &saved, .arena = parts.arena},
        .function = image->import_count + owner, .resume_global = parts.shadow->module.globals_global + 1,
        .helper_slot = image->table_count, .helper_type = parts.continuation_type};
    if (!ta_suspend_rewrite(&parts.shadow->module, function, &output) || saved.failed) writer->failed = true;
    parts.shadow->widths[owner] = output.width;
    parts.shadow->rewritten[owner] = true;
    static const uint8_t extra[] = {4, TA_BOOLEAN, 1, TA_I64};
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false};
    ta_locals(&locals, function, (ta_bytes){extra, sizeof extra});
    if (locals.failed) writer->failed = true;
    ta_write_unsigned(writer, (uint32_t)(local_output.length + scratch->length));
    ta_write(writer, (ta_bytes){local_bytes, local_output.length});
    ta_write(writer, (ta_bytes){scratch->data, scratch->length});
}

static void ta_bodies(ta_writer *writer, const ta_image *image, ta_body_parts parts)
{
    ta_buffer *scratch = parts.scratch;
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false};
    ta_write_unsigned(writer, image->count + ta_host_functions(image) +
        ta_resume_functions(parts.resume));
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        if (ta_suspending(image, function)) {
            ta_saved_body(writer, index, parts);
            continue;
        }
        if (ta_shadow_body(writer, index, parts)) {
            parts.shadow->rewritten[index] = true;
            continue;
        }
        ta_bytes code = function->code;
        ta_locals(&locals, function, (ta_bytes){0});
        ta_write_unsigned(writer, (uint32_t)(local_output.length + code.length));
        ta_write(writer, (ta_bytes){local_bytes, local_output.length});
        ta_write(writer, code);
        local_output.length = 0;
    }
    ta_host_globals(writer, parts.shadow->module.globals_global);
    if (ta_host_call(image)) ta_host_call_body(writer, image, scratch);
    ta_host_resume_body(writer, image, parts);
    for (uint32_t page = 0; page < parts.resume->pages; ++page) ta_resume_page(writer, page, parts);
    for (uint32_t group = 0; group < parts.resume->count; ++group) {
        scratch->length = 0;
        ta_writer body = {scratch, false};
        ta_host_resume_entry(&body, image, (ta_resume_entry){.parts = parts, .group = group});
        ta_resume_body_end(writer, &body);
    }
    for (uint32_t index = 0; index < parts.resume->node_count; ++index) ta_resume_dispatch(writer, index, parts);
}

static void ta_names(ta_writer *writer, const ta_image *image, ta_buffer *scratch)
{
    ta_name(writer, ta_text("name"));
    size_t start = writer->output->length;
    ta_writer names = {scratch, false};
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

static bool ta_debug_span_before(const ta_debug_span *left, const ta_debug_span *right)
{
    if (left->source != right->source) return left->source < right->source;
    if (left->start != right->start) return left->start < right->start;
    if (left->end != right->end) return left->end < right->end;
    return left->slot < right->slot;
}

/* Heapsort, iterative and in place: no recursion, and the work is bounded by count * log(count). */
static void ta_debug_sift(ta_debug_span_array spans, uint32_t root)
{
    while (root < spans.count / 2u) {
        uint32_t child = root * 2u + 1u;
        if (child + 1u < spans.count && ta_debug_span_before(&spans.items[child], &spans.items[child + 1u])) ++child;
        if (!ta_debug_span_before(&spans.items[root], &spans.items[child])) return;
        ta_debug_span swap = spans.items[root];
        spans.items[root] = spans.items[child];
        spans.items[child] = swap;
        root = child;
    }
}

static void ta_debug_sort(ta_debug_span_array spans)
{
    for (uint32_t start = spans.count / 2u; start > 0; --start) ta_debug_sift(spans, start - 1u);
    for (uint32_t end = spans.count; end > 1; --end) {
        ta_debug_span swap = spans.items[0];
        spans.items[0] = spans.items[end - 1u];
        spans.items[end - 1u] = swap;
        ta_debug_sift((ta_debug_span_array){spans.items, end - 1u}, 0);
    }
}

/* Count before splitting the remaining workspace between section writers. */
static uint32_t ta_debug_spans(const ta_image *image, ta_debug_span *items)
{
    uint32_t count = 0;
    for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
        uint32_t ref = image->table_functions[slot];
        if (!ref) continue;
        const ta_function *fn = &image->functions[ref - 1];
        if (!fn->text_end || fn->source >= image->source_count || !ta_kept_source(image, fn->source)) continue;
        if (items) items[count] = (ta_debug_span){fn->source, slot, fn->text_start, fn->text_end};
        ++count;
    }
    return count;
}

/* Each run of overlapping spans shares one text record. A nested arrow reuses its
 * enclosing method's bytes. Offsets within the record start at the first span. */
static void ta_debug_sources(ta_emission *emission, const ta_image *image)
{
    ta_writer *body = emission->body;
    if (image->table_count <= TA_FIRST_GUEST_SLOT) return;
    ta_name(body, ta_text("tinyscript.sources"));
    ta_write_byte(body, 1);
    ta_debug_span_array spans = emission->spans;
    ta_debug_sort(spans);
    for (uint32_t start = 0; start < spans.count;) {
        uint32_t source = spans.items[start].source;
        uint32_t run_start = spans.items[start].start;
        uint32_t run_end = spans.items[start].end;
        uint32_t end = start + 1u;
        while (end < spans.count && spans.items[end].source == source && spans.items[end].start <= run_end) {
            if (spans.items[end].end > run_end) run_end = spans.items[end].end;
            ++end;
        }
        ta_bytes text = image->sources[source].text;
        ta_name(body, (ta_bytes){text.data + run_start, run_end - run_start});
        ta_write_unsigned(body, end - start);
        for (uint32_t index = start; index < end; ++index) {
            const ta_debug_span *span = &spans.items[index];
            ta_write_unsigned(body, span->slot);
            ta_write_unsigned(body, span->start - run_start);
            ta_write_unsigned(body, span->end - run_start);
        }
        start = end;
    }
    ta_metadata(emission->module, body, image);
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
    ta_metadata(module, body, image);
}

static void ta_dispatch_policy(ta_writer *writer, const ta_image *image)
{
    const ta_function *dispatch = image->dispatch ? &image->functions[image->dispatch - image->import_count - 1u] : NULL;
    ta_write_byte(writer, dispatch && dispatch->dispatch_bypass);
    ta_write_byte(writer, dispatch && dispatch->dispatch_native);
    ta_write_unsigned(writer, dispatch ? dispatch->dispatch_hook_count : 0);
    for (uint32_t i = 0; dispatch && i < dispatch->dispatch_hook_count; ++i)
        ta_write_unsigned(writer, dispatch->dispatch_hooks[i]);
}

/* Native version 1: declarations, initial globals, table, entry and exception tag, literal
 * bytes and dispatch policy, followed by length-delimited metadata records. No instruction in
 * this header is a WebAssembly instruction, and no function carries a second executable body. */
static void ta_native_declarations(ta_writer *writer, const ta_image *image)
{
    static const uint8_t header[] = {'T', 'S', 'B', 0, 1, 0, 0, 0};
    ta_write(writer, (ta_bytes){header, sizeof header});
    ta_write_unsigned(writer, image->import_count);
    ta_write_unsigned(writer, image->count);
    ta_write_unsigned(writer, image->call_arity + 1u);
    for (uint32_t i = 0; i < image->import_count; ++i) {
        unsigned entry = image->imports[i], signature = ta_import_signature(entry);
        uint32_t width = ta_import_width(image, entry);
        uint32_t count = width ? width : ta_signatures[signature].count;
        ta_write_unsigned(writer, entry);
        ta_write_unsigned(writer, count);
        ta_write_byte(writer, signature >= TA_ALL_SIGNATURES ? TA_BOOLEAN : ta_signatures[signature].result);
        for (uint32_t k = 0; k < count; ++k)
            ta_write_byte(writer, signature >= TA_ALL_SIGNATURES ? (k == 0 ? TA_BOOLEAN : TA_I64) :
                          width ? (k + 1 == count ? TA_BOOLEAN : TA_I64) :
                          ta_signatures[signature].arguments[k]);
    }
    for (uint32_t i = 0; i < image->count; ++i) {
        const ta_function *fn = &image->functions[i];
        ta_write_unsigned(writer, fn->parameter_count);
        ta_write_byte(writer, ta_wasm_type(fn->result_type));
        for (uint32_t k = 0; k < fn->parameter_count; ++k)
            ta_write_byte(writer, ta_wasm_type(fn->parameter_types[k]));
        ta_write_unsigned(writer, fn->local_count);
        for (uint32_t k = 0; k < fn->local_count; ++k)
            ta_write_byte(writer, ta_wasm_type(ta_local_type(fn, k)));
        ta_name(writer, ta_visible_export(image, fn) ? fn->name : (ta_bytes){0});
    }
    ta_write_unsigned(writer, image->binding_count + image->flag_count);
    for (const ta_module_binding *binding = image->bindings; binding; binding = binding->next) {
        uint8_t type = ta_wasm_type(binding->type);
        uint64_t bits = image->start_function ? (binding->type == TA_DYNAMIC ? ta_tag_prefix(TA_VOID) : 0) : binding->bits;
        ta_write_byte(writer, type);
        ta_write_byte(writer, image->start_function || binding->writable);
        ta_write_double(writer, (ta_binary64){.bits = bits}.number);
    }
    for (uint32_t i = 0; i < image->flag_count; ++i) {
        ta_write_byte(writer, TA_BOOLEAN);
        ta_write_byte(writer, 1);
        ta_write_double(writer, 0);
    }
    ta_write_unsigned(writer, image->table_count);
    for (uint32_t i = 0; i < image->table_count; ++i)
        ta_write_unsigned(writer, image->table_functions[i] ? image->import_count + image->table_functions[i] : 0);
    ta_write_unsigned(writer, image->start_function ? image->import_count + image->start_function : 0);
    ta_write_byte(writer, image->exception_tag);
    ta_write_byte(writer, image->export_memory);
    ta_write_unsigned(writer, image->input_memory ? 2u : (uint32_t)((image->data.length + TA_PAGE_BYTES - 1) / TA_PAGE_BYTES));
    ta_name(writer, image->data);
    ta_dispatch_policy(writer, image);
}

/* Records preceding either engine's code, in their on-image order. */
static void ta_image_metadata(ta_writer *module, ta_writer *body, const ta_image *image)
{
    if (image->dispatch) {
        ta_name(body, ta_text("tinyscript.dispatch"));
        ta_write_byte(body, 4);
        ta_write_unsigned(body, image->dispatch);
        ta_write_unsigned(body, image->definition_driver);
        ta_write_unsigned(body, image->own_value_driver);
        ta_write_unsigned(body, image->iterable_driver);
        ta_metadata(module, body, image);
    }
    unsigned adapters = 0;
    for (unsigned i = 0; i < image->import_count; ++i)
        if (image->coercions && image->imports[i] < TA_ALL_INTRINSICS && image->coercions[image->imports[i]]) ++adapters;
    if (adapters) {
        ta_name(body, ta_text("tinyscript.coercion"));
        ta_write_byte(body, 1);
        ta_write_unsigned(body, adapters);
        for (unsigned i = 0; i < image->import_count; ++i) {
            if (image->imports[i] >= TA_ALL_INTRINSICS) continue;
            unsigned adapter = image->coercions[image->imports[i]];
            if (!adapter) continue;
            ta_write_unsigned(body, i);
            ta_write_unsigned(body, image->import_count + adapter);
        }
        ta_metadata(module, body, image);
    }
    bool callables = false;
    for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot)
        if (image->table_functions[slot]) callables = true;
    if (callables) {
        ta_name(body, ta_text("tinyscript.functions"));
        ta_write_byte(body, 2); /* 2: each callable's argument reach follows its name. */
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (!ref) continue;
            const ta_function *fn = &image->functions[ref - 1];
            ta_write_unsigned(body, slot);
            ta_write_byte(body, fn->callable_kind);
            ta_write_unsigned(body, fn->source_arity);
            ta_write_unsigned(body, fn->name_offset - image->literal_base);
            ta_write_byte(body, fn->argument_reach);
        }
        ta_metadata(module, body, image);
    }
    if (image->families != TA_FAMILY_ALL) { /* d-intrinsic-families: the families the program can reach. */
        ta_name(body, ta_text("tinyscript.intrinsics"));
        ta_write_byte(body, TA_FAMILIES_VERSION);
        ta_write_unsigned(body, image->families);
        ta_metadata(module, body, image);
    }
    if (image->regexps.length) {
        ta_name(body, ta_text("tinyscript.regexp"));
        ta_write_byte(body, 1);
        ta_write(body, image->regexps);
        ta_metadata(module, body, image);
    }
    if (image->session_variable_count) { /* d-eval-session-variables: what code compiled at run time binds. */
        ta_name(body, ta_text("tinyscript.session-variables"));
        ta_write_byte(body, 1);
        ta_write_unsigned(body, image->session_variable_count);
        for (uint32_t i = 0; i < image->session_variable_count; ++i) {
            const ta_tinyscript_session_variable *variable = &image->session_variables[i];
            ta_name(body, (ta_bytes){variable->name.data, variable->name.length});
            ta_write_unsigned(body, variable->slot);
            ta_write_byte(body, variable->read_only ? 1 : 0);
        }
        ta_metadata(module, body, image);
    }
    if (image->namespaces.length) {
        ta_name(body, ta_text("tinyscript.namespace"));
        ta_write_byte(body, 1);
        ta_write(body, image->namespaces);
        ta_metadata(module, body, image);
    }
}

/* Only the external WebAssembly target reaches this routine and its engine helpers. */
static ta_emit_outcome ta_wasm_engine(ta_emission *emission, const ta_image *image)
{
    ta_writer *module = emission->module, *body = emission->body;
    ta_arena *arena = emission->arena;
    size_t capacity = body->output->capacity;
    ta_resume_plan resume = {0};
    if (!ta_resume_plan_open(&resume, image, arena)) return TA_EMIT_WORKSPACE_EXHAUSTED;
    ta_import_types types = {.resume = &resume};
    ta_types(body, image, &types);
    ta_section(module, 1, body);
    ta_shadow_plan shadow = {.module = {.image = image}};
    if (!ta_shadow_plan_open(&shadow, arena)) return TA_EMIT_WORKSPACE_EXHAUSTED;
    ta_imports(body, image, &types);
    ta_section(module, 2, body);
    ta_write_unsigned(body, image->count + ta_host_functions(image) + ta_resume_functions(&resume));
    for (uint32_t index = 0; index < image->count; ++index)
        ta_write_unsigned(body, index + types.count + (image->table_count != 0));
    for (uint32_t index = 0; index < ta_host_functions(image); ++index)
        ta_write_unsigned(body, image->count + types.count + (image->table_count != 0) + 1u +
                          index);
    uint32_t adapter_type = image->count + types.count + (image->table_count != 0) + 2u + ta_host_call(image);
    for (uint32_t index = 0; index < resume.pages + resume.count; ++index) ta_write_unsigned(body, adapter_type);
    for (uint32_t index = 0; index < resume.node_count; ++index)
        ta_write_unsigned(body, resume.first_type + resume.nodes[index].group);
    ta_section(module, 3, body);
    uint32_t widths = ta_has_suspensions(image);
    if (image->table_count || widths) {
        ta_write_byte(body, 1);
        ta_write_byte(body, 0x70); /* funcref */
        ta_write_byte(body, 0);
        ta_write_unsigned(body, image->table_count + (uint32_t)__builtin_popcount(widths));
        ta_section(module, 4, body);
    }
    ta_write_unsigned(body, image->binding_count + image->flag_count + 3u + image->wasm_undefined_global);
    for (const ta_module_binding *b = image->bindings; b; b = b->next) {
        uint8_t lane = ta_wasm_type(b->type);
        ta_write_byte(body, lane);
        ta_write_byte(body, image->start_function || b->writable);
        uint64_t bits = image->start_function ? (b->type == TA_DYNAMIC ? ta_tag_prefix(TA_VOID) : 0) : b->bits;
        if (lane == TA_I64) {
            ta_write_byte(body, TA_OP_I64_CONST);
            ta_write_signed64(body, bits);
        } else if (lane == TA_NUMBER) {
            ta_write_byte(body, TA_OP_F64_CONST);
            ta_write_double(body, (ta_binary64){.bits = bits}.number);
        } else {
            ta_write_byte(body, TA_OP_I32_CONST);
            ta_write_signed(body, (int32_t)bits);
        }
        ta_write_byte(body, TA_OP_END);
    }
    for (uint32_t i = 0; i < image->flag_count; ++i) {
        static const uint8_t unset[] = {TA_BOOLEAN, 1, TA_OP_I32_CONST, 0, TA_OP_END};
        ta_write(body, (ta_bytes){unset, sizeof unset});
    }
    /* The shadow pointer and the realm's globals' and resume storage addresses. */
    static const uint8_t pointer[] = {TA_BOOLEAN, 1, TA_OP_I32_CONST, 0, TA_OP_END};
    ta_write(body, (ta_bytes){pointer, sizeof pointer});
    ta_write(body, (ta_bytes){pointer, sizeof pointer});
    ta_write(body, (ta_bytes){pointer, sizeof pointer});
    /* Private and immutable: no binding, flag, host-global index or realm slot moves. Old
     * metadata readers already accept ordinary immutable i64 globals. */
    if (image->wasm_undefined_global) {
        ta_write_byte(body, TA_I64);
        ta_write_byte(body, 0);
        ta_write_byte(body, TA_OP_I64_CONST);
        ta_write_signed64(body, ta_tag_prefix(TA_VOID));
        ta_write_byte(body, TA_OP_END);
    }
    ta_section(module, 6, body);
    ta_exports(body, image);
    ta_section(module, 7, body);
    if (image->table_count) {
        uint32_t live = 0;
        for (uint32_t i = 0; i < image->table_count; ++i)
            if (image->table_functions[i]) ++live;
        ta_write_unsigned(body, live);
        for (uint32_t i = 0; i < image->table_count; ++i) {
            if (!image->table_functions[i]) continue;
            ta_write_byte(body, 0); /* Active index segment in the default table. */
            ta_write_byte(body, TA_OP_I32_CONST);
            ta_write_signed(body, (int32_t)i);
            ta_write_byte(body, TA_OP_END);
            ta_write_byte(body, 1);
            ta_write_unsigned(body, image->import_count + image->table_functions[i] - 1);
        }
        ta_section(module, 9, body);
    }
    /* The globals' functions are written in the arena's other half, beside the code section. */
    uint8_t *globals = ta_allocate(arena, capacity, 1);
    if (globals == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
    ta_buffer scratch = {globals, capacity, 0};
    ta_bodies(body, image, (ta_body_parts){.scratch = &scratch, .continuation_type = ta_continuation_type(image, &types),
        .shadow = &shadow, .resume = &resume, .arena = arena});
    ta_section(module, 10, body);
    if (ta_has_suspensions(image)) {
        uint32_t functions = 0;
        ta_name(body, ta_text("tinyscript.continuations"));
        ta_write_byte(body, 3);
        ta_write_unsigned(body, image->table_count);
        for (uint32_t i = 0; i < image->count; ++i) functions += shadow.widths[i] != 0;
        ta_write_unsigned(body, functions);
        for (uint32_t i = 0; i < image->count; ++i) {
            if (!shadow.widths[i]) continue;
            ta_write_unsigned(body, image->import_count + i);
            ta_write_unsigned(body, shadow.widths[i]);
        }
        ta_metadata(module, body, image);
    }
    /* For the runtime: the shadow pointer's global (docs/wasm-host.md, collection). */
    ta_name(body, ta_text("tinyscript.shadow"));
    ta_write_byte(body, 3);
    ta_write_unsigned(body, shadow.module.globals_global - 1);
    /* The functions whose roots the pass placed in shared shadow memory. */
    uint32_t framed = 0;
    for (uint32_t i = 0; i < image->count; ++i) framed += shadow.rewritten[i];
    ta_write_unsigned(body, framed);
    for (uint32_t i = 0; i < image->count; ++i)
        if (shadow.rewritten[i]) ta_write_unsigned(body, image->import_count + i);
    ta_metadata(module, body, image);
    if (image->data.length != 0 || image->export_memory) {
        /* The literals stay with the image for the runtime, which reads them from its prepared copy;
         * the shared memory's addresses are the runtime's (ta_wasm_host_image). */
        ta_name(body, ta_text("tinyscript.data"));
        ta_write_byte(body, 1);
        ta_write_byte(body, image->export_memory ? 1 : 0);
        ta_write(body, image->data);
        ta_metadata(module, body, image);
    }
    if (image->positions.length) {
        ta_name(body, ta_text("tinyscript.positions"));
        ta_write_byte(body, 1);
        ta_write(body, image->positions);
        ta_metadata(module, body, image);
    }
    return TA_EMITTED;
}

static void ta_native_engine(ta_writer *module, ta_writer *body, const ta_image *image)
{
    uint32_t bc_entries = 0;
    for (uint32_t i = 0; i < image->count; ++i)
        if (image->functions[i].bc_code.length != 0) ++bc_entries;
    if (bc_entries != 0) {
        ta_name(body, ta_text("tinyscript.bc"));
        ta_write_byte(body, 1);
        ta_write_unsigned(body, bc_entries);
        for (uint32_t i = 0; i < image->count; ++i) {
            if (image->functions[i].bc_code.length == 0) continue;
            ta_write_unsigned(body, i);
            ta_write(body, image->functions[i].bc_code);
        }
        ta_metadata(module, body, image);
    }
    if (image->bc_positions.length != 0) {
        ta_name(body, ta_text("tinyscript.bc-positions"));
        ta_write_byte(body, 1);
        ta_write(body, image->bc_positions);
        ta_metadata(module, body, image);
    }
}

/* Records following either engine's code, before the optional WebAssembly name section. */
static void ta_image_trailer(ta_emission *emission, const ta_image *image)
{
    ta_writer *module = emission->module, *body = emission->body;
    if (image->layouts) {
        ta_name(body, ta_text("tinyscript.layouts"));
        ta_write_byte(body, 1);
        ta_write_unsigned(body, image->layouts->index + 1);
        /* Linked in reverse discovery order; the decoder fills indices
         * backwards so instructions retain their zero-based ordinals. */
        for (const ta_image_layout *layout = image->layouts; layout; layout = layout->previous) {
            ta_write_unsigned(body, layout->count);
            for (unsigned i = 0; i < layout->count; ++i) ta_write_unsigned(body, layout->names[i]);
        }
        ta_metadata(module, body, image);
    }
    ta_debug_sources(emission, image);
    ta_module_texts(module, body, image);
}

static void ta_emit_native(ta_emission *emission, const ta_image *image)
{
    ta_writer *module = emission->module, *body = emission->body;
    ta_native_declarations(module, image);
    ta_export_abi(body, image);
    ta_metadata(module, body, image);
    ta_image_metadata(module, body, image);
    ta_native_engine(module, body, image);
    ta_image_trailer(emission, image);
}

static ta_emit_outcome ta_emit_wasm(ta_emission *emission, const ta_image *image)
{
    ta_writer *module = emission->module, *body = emission->body;
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    ta_write(module, (ta_bytes){header, sizeof header});
    ta_export_abi(body, image);
    ta_metadata(module, body, image);
    ta_name(body, ta_text("tinyscript.engine"));
    ta_write_byte(body, 1);
    ta_dispatch_policy(body, image);
    ta_metadata(module, body, image);
    ta_image_metadata(module, body, image);
    ta_emit_outcome outcome = ta_wasm_engine(emission, image);
    if (outcome != TA_EMITTED) return outcome;
    ta_image_trailer(emission, image);
    if (image->debug) {
        size_t capacity = body->output->capacity;
        uint8_t *names = ta_allocate(emission->arena, capacity, 1);
        if (names == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
        ta_buffer scratch = {names, capacity, 0};
        ta_names(body, image, &scratch);
        ta_metadata(module, body, image);
    }
    return TA_EMITTED;
}

ta_emit_outcome ta_emit(const ta_image *image, ta_buffer *output, ta_arena *arena)
{
    bool wasm = image->target == TA_TINYSCRIPT_TARGET_WASM;
    ta_debug_span_array spans = {.count = ta_debug_spans(image, NULL)};
    if (spans.count) {
        spans.items = ta_allocate(arena, (size_t)spans.count * sizeof *spans.items, _Alignof(ta_debug_span));
        if (!spans.items) return TA_EMIT_WORKSPACE_EXHAUSTED;
        ta_debug_spans(image, spans.items);
    }
    /* Preserve the workspace shares, including the native target's unused debug share. */
    size_t available = (arena->capacity - arena->used) / (1u + (image->debug ? 1u : 0u) + (wasm ? 2u : 0u));
    size_t capacity = available < output->capacity ? available : output->capacity;
    uint8_t *storage = ta_allocate(arena, capacity, 1);
    if (storage == NULL) return TA_EMIT_WORKSPACE_EXHAUSTED;
    ta_buffer section = {storage, capacity, 0};
    ta_writer body_writer = {&section, false}, module_writer = {output, false};
    ta_emission emission = {&module_writer, &body_writer, arena, spans};
    if (wasm) {
        ta_emit_outcome outcome = ta_emit_wasm(&emission, image);
        if (outcome != TA_EMITTED) return outcome;
    } else {
        ta_emit_native(&emission, image);
    }
    if (!module_writer.failed) return TA_EMITTED;
    /* A section that outgrew its room ran out of the workspace when the workspace, not the image's
     * buffer, bounded that room. */
    return body_writer.failed && capacity < output->capacity ? TA_EMIT_WORKSPACE_EXHAUSTED : TA_EMIT_IMAGE_FULL;
}
