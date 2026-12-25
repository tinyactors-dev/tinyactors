/* Backend B's shadow stack of roots for a wasm-host module (docs/wasm-host.md, collection).
 *
 * The runtime may collect inside a call from the module (at an intrinsic's entry, once its
 * operands are on the run loop's stack), while the module's frames below hold references in
 * WebAssembly locals and on the operand stack, which the collector cannot see. So each function
 * with a call that may collect gets a frame of eight-byte slots in the runtime's memory, at the
 * module's shadow pointer (a slot of the realm's globals, below, which the runtime reads):
 *
 *   - its i64 and i32 locals that a collection can find live (read after such a call, or in a loop
 *     with one: a dynamic value; an object, string, cell or other reference's handle; a boolean,
 *     harmless as a root) have a slot each, written as the local is: the parameters on entry, the
 *     others after each local.set and local.tee;
 *   - a value an operand stack holds below such a call's operands (an i64 or i32 lane) is written
 *     to the slot of its depth right after the instruction that pushed it;
 *   - the frame starts at the pointer the function finds on entry, and the pointer moves to the
 *     frame's end, so a callee's frame starts past it. Before each return the pointer moves back.
 *     A throw out of the function skips that: the function that catches it sets the pointer to its
 *     own frame's end again after the catch's landing (the runtime calls the module's functions
 *     through tinyscript.call, which catches every throw), and each call of an export starts the
 *     pointer at the region's base.
 *
 * A call may collect when it calls the runtime (an import, or a table slot) or a module function
 * that may. The roots are conservative (the collector ignores what names no live handle), so a slot
 * holding a stale value is harmless.
 *
 * The pass also moves the module's mutable globals into the realm's globals, the slots the run loop
 * reads for the same module's register code: each global.get and global.set of one becomes a load
 * and a store at its slot, from the address the module keeps in its globals global. A function with
 * neither a frame nor a mutable global is left as it is. */
#include "compiler-internal.h"
#include "ir.h"
#include "shadow.h"
#include "suspend.h"

static bool ta_lane(uint8_t type)
{
    return type == TA_I64 || type == TA_BOOLEAN || type == TA_NUMBER || type == TA_F32;
}

/* What the pass adds at a place in the code: after an instruction, the value it pushed written to
 * its slot (TA_SHADOW_VALUE) or the local it wrote (TA_SHADOW_LOCAL, slot the local's index); before
 * the function returns, the pointer set back to the frame's start (TA_SHADOW_LEAVE); after a catch's
 * landing, the pointer set to the frame's end again (TA_SHADOW_LAND). In place of a mutable global's
 * global.get and global.set (skip: its bytes), a load and a store of its slot in the realm's globals
 * (TA_SHADOW_READ, TA_SHADOW_WRITE; slot: the slot's offset). */
enum { TA_SHADOW_VALUE, TA_SHADOW_LOCAL, TA_SHADOW_LEAVE, TA_SHADOW_LAND, TA_SHADOW_READ, TA_SHADOW_WRITE };
typedef struct { size_t at; uint32_t slot; uint8_t kind, lane; uint32_t skip; } ta_shadow_insertion;

/* The locals the pass adds after the function's own: the frame's address, then an i64, an i32 and an
 * f64 to hold a value while it is written. */
typedef struct { uint32_t frame, wide, narrow, real, budget; } ta_shadow_locals;

typedef struct {
    const ta_shadow_module *module;
    const ta_function *function;
    ta_shadow_locals locals;
    ta_shadow_insertion *insertions;
    uint32_t *local_slots; /* Each local's slot, UINT32_MAX for one that holds no reference. */
    uint32_t insertion_count, insertion_capacity;
    uint32_t reference_locals, spilled_depth, charge;
    bool collects, lands, globals, failed;
} ta_shadow_state;

/* Any i64 or i32 local: an i32 typed TA_BOOLEAN holds a cell's handle too. */
static bool ta_reference_type(uint8_t type)
{
    uint8_t lane = ta_wasm_type(type);
    return lane == TA_I64 || lane == TA_BOOLEAN;
}

static uint8_t ta_local_lane(const ta_function *function, uint32_t index)
{
    if (index < function->parameter_count) return ta_wasm_type(function->parameter_types[index]);
    return ta_wasm_type(ta_local_type(function, index - function->parameter_count));
}

static bool ta_reference_local(const ta_function *function, uint32_t index)
{
    if (index < function->parameter_count) return ta_reference_type(function->parameter_types[index]);
    return ta_reference_type(ta_local_type(function, index - function->parameter_count));
}

static void ta_insert(ta_shadow_state *state, ta_shadow_insertion insertion)
{
    if (state->insertion_count == state->insertion_capacity) {
        state->failed = true;
        return;
    }
    state->insertions[state->insertion_count++] = insertion;
}

/* -- Writing the frame ------------------------------------------------------------------------- */

static void ta_shadow_store(ta_writer *writer, uint8_t lane, uint32_t slot)
{
    if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_write_byte(writer, TA_OP_I64_STORE);
    ta_write_unsigned(writer, 3);
    ta_write_unsigned(writer, 8 * slot);
}

/* An operation on the realm's globals at offset: the address is the module's globals global. */
static void ta_globals_operation(ta_writer *writer, uint8_t opcode, uint32_t offset)
{
    ta_write_byte(writer, opcode);
    ta_write_unsigned(writer, opcode == TA_OP_I32_LOAD || opcode == TA_OP_I32_STORE ? 2 : 3);
    ta_write_unsigned(writer, offset);
}

/* Budget never occupies a root slot. Saturation forbids a narrow unsigned wraparound
 * from making an over-budget ordinary bridge eligible for another raw activation. */
static void ta_shadow_budget(ta_writer *writer, const ta_shadow_state *state, bool leave)
{
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, state->module->globals_global);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->locals.budget);
    if (!leave) {
        ta_integer(writer, state->charge);
        ta_write_byte(writer, TA_OP_I32_GE_U);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_BOOLEAN);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, state->locals.budget);
        ta_integer(writer, state->charge);
        ta_write_byte(writer, TA_OP_I32_SUB);
        ta_write_byte(writer, TA_OP_ELSE);
        ta_integer(writer, 0);
        ta_write_byte(writer, TA_OP_END);
    }
    ta_globals_operation(writer, TA_OP_I32_STORE, state->module->pointer_offset + 4);
}

/* A mutable global's read or write of its slot: an i64 lane as bits, an f64 lane as itself, an i32
 * lane as a number (the run loop's lanes). */
static void ta_write_global(ta_writer *writer, const ta_shadow_state *state, const ta_shadow_insertion *insertion)
{
    const ta_shadow_module *module = state->module;
    ta_shadow_locals locals = state->locals;
    uint8_t lane = insertion->lane;
    if (insertion->kind == TA_SHADOW_READ) {
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
        ta_globals_operation(writer, lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_F64_LOAD, insertion->slot);
        if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I32_TRUNC_F64_S);
        return;
    }
    uint32_t held = lane == TA_I64 ? locals.wide : lane == TA_NUMBER ? locals.real : locals.narrow;
    ta_index_instruction(writer, TA_OP_LOCAL_SET, held);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, held);
    if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
    ta_globals_operation(writer, lane == TA_I64 ? TA_OP_I64_STORE : TA_OP_F64_STORE, insertion->slot);
}

static void ta_write_insertion(ta_writer *writer, const ta_shadow_state *state, const ta_shadow_insertion *insertion)
{
    ta_shadow_locals locals = state->locals;
    const ta_shadow_module *module = state->module;
    if (insertion->kind == TA_SHADOW_READ || insertion->kind == TA_SHADOW_WRITE) {
        ta_write_global(writer, state, insertion);
        return;
    }
    if (insertion->kind == TA_SHADOW_VALUE) {
        uint32_t held = insertion->lane == TA_I64 ? locals.wide : locals.narrow;
        ta_index_instruction(writer, TA_OP_LOCAL_SET, held);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, locals.frame);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, held);
        ta_shadow_store(writer, insertion->lane, state->reference_locals + insertion->slot);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, held);
        return;
    }
    if (insertion->kind == TA_SHADOW_LOCAL) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, locals.frame);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, insertion->slot);
        ta_shadow_store(writer, insertion->lane, state->local_slots[insertion->slot]);
        return;
    }
    /* The pointer is an i32 in its slot's low four bytes. */
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, locals.frame);
    if (insertion->kind == TA_SHADOW_LAND) {
        ta_integer(writer, 8 * (state->reference_locals + state->spilled_depth));
        ta_write_byte(writer, TA_OP_I32_ADD);
    }
    ta_globals_operation(writer, TA_OP_I32_STORE, module->pointer_offset);
    ta_shadow_budget(writer, state, insertion->kind == TA_SHADOW_LEAVE);
}

/* Insertions by place; at one place a value's write (after the instruction before) comes before a
 * call's (before the instruction there). A merge sort through scratch. */
static bool ta_insertion_before(const ta_shadow_insertion *a, const ta_shadow_insertion *b)
{
    return a->at < b->at || (a->at == b->at && a->kind < b->kind);
}

static void ta_sort_insertions(ta_shadow_insertion *items, ta_shadow_insertion *scratch, uint32_t count)
{
    for (uint32_t width = 1; width < count; width *= 2) {
        for (uint32_t low = 0; low < count; low += 2 * width) {
            uint32_t middle = low + width < count ? low + width : count;
            uint32_t high = low + 2 * width < count ? low + 2 * width : count;
            uint32_t left = low, right = middle, out = low;
            while (left < middle && right < high)
                scratch[out++] = ta_insertion_before(&items[right], &items[left]) ? items[right++] : items[left++];
            while (left < middle) scratch[out++] = items[left++];
            while (right < high) scratch[out++] = items[right++];
        }
        ta_copy(items, scratch, count * sizeof *items);
    }
}

bool ta_shadow_roots(ta_shadow_module *module, ta_arena *arena)
{
    const ta_image *image = module->image;
    size_t mark = arena->used;
    const ta_root_body **roots;
    if ((image->count != 0 && image->functions == NULL) ||
        (uint64_t)image->count + 1 > SIZE_MAX / sizeof *roots) return false;
    size_t bytes = ((size_t)image->count + 1) * sizeof *roots;
    roots = ta_allocate(arena, bytes, _Alignof(const ta_root_body *));
    if (roots == NULL) return false;
    ta_zero(roots, bytes);
    for (const ta_root_body *body = image->root_bodies; body != NULL; body = body->previous) {
        if (body->owner >= image->count) goto failed;
        if (roots[body->owner] != NULL) continue; /* Superseded completed header. */
        ta_bytes code = image->functions[body->owner].code;
        if (body->code.data != code.data || body->code.length != code.length) goto failed;
        roots[body->owner] = body;
    }
    module->roots = roots;
    return true;
failed:
    arena->used = mark;
    return false;
}

bool ta_shadow_call_collects(const ta_shadow_module *module, const ta_root_call *call)
{
    if (call->runtime) return true;
    if (call->resolved == NULL) return false;
    uint32_t target = *call->resolved, imports = module->image->import_count;
    return target < imports || (target - imports < module->image->count && module->may_collect[target - imports]);
}

/* Resolve only retained root candidates. Prefix counts answer whether a read's outermost loop
 * contains a collecting call; shared operand tails are visited once, not once per callee.
 * A same-region write after the last collecting call kills the incoming local's liveness.
 * This never skips individual updates of a selected slot: an older reference must not stand
 * in for the local's new value when some other read still needs that slot. */
static bool ta_shadow_select(ta_shadow_state *state, const ta_root_selection *selection, ta_arena *arena)
{
    uint32_t locals = state->function->parameter_count + state->function->local_count;
    uint32_t *prefix = ta_allocate(arena, ((size_t)selection->call_count + 1) * sizeof *prefix, _Alignof(uint32_t));
    uint8_t *seen = ta_allocate(arena, (size_t)selection->value_count + 1, 1);
    const ta_root_site **sites = ta_allocate(arena, ((size_t)selection->site_count + 1) * sizeof *sites,
        _Alignof(const ta_root_site *));
    if (prefix == NULL || seen == NULL || sites == NULL) return false;
    ta_zero(seen, (size_t)selection->value_count + 1);
    ta_zero(prefix, ((size_t)selection->call_count + 1) * sizeof *prefix);
    ta_bytes code = state->function->code;
    const uint8_t *first = code.data + code.length;
    for (const ta_root_call *call = selection->calls; call != NULL; call = call->previous) {
        if (!ta_shadow_call_collects(state->module, call)) continue;
        prefix[call->ordinal + 1] = 1;
        if (call->at < first) first = call->at;
        if (!call->reachable) continue;
        state->collects = true;
        for (const ta_root_value *value = call->pending; value != NULL && !seen[value->ordinal]; value = value->previous) {
            seen[value->ordinal] = 1;
            if (value->lane != TA_I64 && value->lane != TA_BOOLEAN) continue;
            if (value->depth + 1 > state->spilled_depth) state->spilled_depth = value->depth + 1;
            ta_insert(state, (ta_shadow_insertion){(size_t)(value->after - code.data), value->depth,
                TA_SHADOW_VALUE, value->lane, 0});
        }
    }
    for (uint32_t index = 0; index < selection->call_count; ++index) prefix[index + 1] += prefix[index];
    uint32_t count = selection->site_count;
    for (const ta_root_site *site = selection->sites; site != NULL; site = site->previous) sites[--count] = site;
    /* Until compaction, local_slots holds a last-write site index, UINT32_MAX for none, or
     * site_count (not an index) for a local already selected. Reuse it instead of another map. */
    uint32_t selected = selection->site_count;
    for (uint32_t local = 0; local < locals; ++local) state->local_slots[local] = UINT32_MAX;
    for (uint32_t index = 0; index < selection->site_count; ++index) {
        const ta_root_site *site = sites[index];
        if ((site->kind != TA_ROOT_READ_LOCAL && site->kind != TA_ROOT_WRITE_LOCAL) || site->index >= locals) continue;
        uint32_t *slot = &state->local_slots[site->index];
        if (*slot == selected) continue;
        if (site->kind == TA_ROOT_WRITE_LOCAL) *slot = index;
        bool loop = site->loop != NULL && prefix[site->loop->last_call] != prefix[site->loop->first_call];
        const ta_root_site *written = *slot < selected ? sites[*slot] : NULL;
        bool fresh = written != NULL && written->access.local.region == site->access.local.region &&
            prefix[written->access.local.calls] == prefix[site->access.local.calls];
        if (site->kind == TA_ROOT_READ_LOCAL && ((site->at > first && !fresh) || loop) &&
            ta_reference_local(state->function, site->index))
            *slot = selected;
    }
    for (uint32_t local = 0; local < locals; ++local)
        state->local_slots[local] = state->local_slots[local] == selected ? state->reference_locals++ : UINT32_MAX;
    for (uint32_t index = 0; index < selection->site_count; ++index) {
        const ta_root_site *site = sites[index];
        size_t at = (size_t)(site->at - code.data);
        if (site->kind == TA_ROOT_WRITE_LOCAL && site->index < locals && state->local_slots[site->index] != UINT32_MAX)
            ta_insert(state, (ta_shadow_insertion){at, site->index, TA_SHADOW_LOCAL, site->lane, 0});
        else if (site->kind == TA_ROOT_LEAVE || site->kind == TA_ROOT_LAND) {
            ta_insert(state, (ta_shadow_insertion){at, 0, site->kind == TA_ROOT_LEAVE ? TA_SHADOW_LEAVE : TA_SHADOW_LAND, 0, 0});
            state->lands |= site->kind == TA_ROOT_LAND;
        } else if ((site->kind == TA_ROOT_READ_GLOBAL || site->kind == TA_ROOT_WRITE_GLOBAL) &&
            site->access.global.index < state->module->global_count &&
            state->module->global_offsets[site->access.global.index] != UINT32_MAX) {
            ta_insert(state, (ta_shadow_insertion){at, state->module->global_offsets[site->access.global.index],
                site->kind == TA_ROOT_READ_GLOBAL ? TA_SHADOW_READ : TA_SHADOW_WRITE, site->lane, site->access.global.length});
            state->globals = true;
        }
    }
    ta_insert(state, (ta_shadow_insertion){code.length - 1, 0, TA_SHADOW_LEAVE, 0, 0});
    return !state->failed;
}

bool ta_shadow_rewrite(const ta_shadow_module *module, uint32_t owner, ta_shadow_output *output)
{
    output->rewritten = false;
    ta_arena *arena = output->arena;
    size_t mark = arena->used;
    if (owner >= module->image->count || module->image->functions == NULL || module->roots == NULL) return false;
    const ta_function *function = &module->image->functions[owner];
    ta_bytes code = function->code;
    const ta_root_body *body = module->roots[owner];
    if (body == NULL || body->owner != owner || body->code.data != code.data || body->code.length != code.length ||
        code.length == 0) return false;
    const ta_root_selection *selection = &body->selection;
    if (selection->value_count >= UINT32_MAX - selection->site_count) return false;
    uint32_t capacity = selection->value_count + selection->site_count + 1;
    if ((uint64_t)capacity * sizeof(ta_shadow_insertion) > SIZE_MAX) return false;
    ta_shadow_state state = {.module = module, .function = function, .insertion_capacity = capacity};
    state.insertions = ta_allocate(arena, (size_t)capacity * sizeof *state.insertions, _Alignof(ta_shadow_insertion));
    ta_shadow_insertion *scratch = ta_allocate(arena, (size_t)capacity * sizeof *scratch, _Alignof(ta_shadow_insertion));
    uint32_t locals = function->parameter_count + function->local_count;
    state.local_slots = ta_allocate(arena, (locals + 1) * sizeof *state.local_slots, _Alignof(uint32_t));
    if (!state.insertions || !scratch || !state.local_slots || !ta_shadow_select(&state, selection, arena)) {
        arena->used = mark;
        return false;
    }
    /* Every potentially dangerous ordinary path pays a positive engine-stack charge, even
     * with no GC roots. Locals and the machine plan's maximum include non-reference lanes. */
    bool framed = output->fast || state.collects || (module->may_collect && module->may_collect[owner]);
    uint32_t maximum = 0;
    for (const ta_continuation_piece *piece = body->pieces; piece; piece = piece->previous)
        if (piece->plan.maximum > maximum) maximum = piece->plan.maximum;
    uint64_t charge = 512u + 16u * ((uint64_t)locals + maximum + 7u);
    if (charge > INT32_MAX) { arena->used = mark; return false; }
    /* Without a machine plan we cannot bound the operand height of this bridge. */
    state.charge = body->pieces ? (uint32_t)charge : INT32_MAX;
    if (state.failed || (!framed && !state.globals)) {
        arena->used = mark;
        return !state.failed;
    }
    if (!framed) { /* Only the globals' reads and writes. */
        uint32_t kept = 0;
        for (uint32_t i = 0; i < state.insertion_count; ++i)
            if (state.insertions[i].kind == TA_SHADOW_READ || state.insertions[i].kind == TA_SHADOW_WRITE)
                state.insertions[kept++] = state.insertions[i];
        state.insertion_count = kept;
    }
    ta_sort_insertions(state.insertions, scratch, state.insertion_count);
    state.locals = (ta_shadow_locals){locals, locals + 1, locals + 2, locals + 3, locals + 4};
    /* Guarded entries now tail-transfer to a separate saved body: their scratch
     * lanes have the ordinary layout, independent of the saved machine's locals. */
    ta_writer *writer = output->output;
    if (output->fast) {
        /* An absent budget is zero, so old runtimes select saved code. Resume and
         * scheduler-invoke selectors must never run the ordinary prefix. */
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
        ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset + 4);
        ta_integer(writer, state.charge);
        ta_write_byte(writer, TA_OP_I32_GE_U);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
    }
    if (framed) {
        /* The frame starts at the pointer on entry, which moves to its end until the function returns. */
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
        ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state.locals.frame);
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
        ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset + 4);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state.locals.budget);
        ta_shadow_insertion land = {0, 0, TA_SHADOW_LAND, 0, 0};
        ta_write_insertion(writer, &state, &land);
        for (uint32_t parameter = 0; parameter < function->parameter_count; ++parameter) {
            if (state.local_slots[parameter] == UINT32_MAX) continue;
            ta_shadow_insertion written = {0, parameter, TA_SHADOW_LOCAL, ta_local_lane(function, parameter), 0};
            ta_write_insertion(writer, &state, &written);
        }
    }
    size_t copied = 0;
    for (uint32_t i = 0; i < state.insertion_count; ++i) {
        const ta_shadow_insertion *insertion = &state.insertions[i];
        ta_write(writer, (ta_bytes){code.data + copied, insertion->at - copied});
        ta_write_insertion(writer, &state, insertion);
        copied = insertion->at + insertion->skip; /* A global's access replaces its instruction. */
    }
    ta_write(writer, (ta_bytes){code.data + copied, code.length - copied - (output->fast ? 1u : 0u)});
    if (output->fast) {
        ta_write_byte(writer, TA_OP_RETURN);
        ta_write_byte(writer, TA_OP_END);
        ta_write_byte(writer, TA_OP_END);
    }
    arena->used = mark;
    output->rewritten = true;
    return !writer->failed;
}

/* -- Compiled suspension states --------------------------------------------------------------- */

/* Bindings of a machine-plan step, not another instruction representation. Targets remain
 * local to their piece; offset translates them only when emitting an edge. */
typedef struct {
    const ta_continuation_step *step;
    ta_continuation_selection selected;
    uint32_t offset, count, state;
} ta_suspend_binding;

typedef struct {
    const ta_shadow_module *module;
    const ta_function *function;
    ta_suspend_output *output;
    ta_suspend_binding *bindings;
    uint32_t count, width, locals, frame, position, handler, handler_base, temporary;
    uint32_t saved_locals, states, arguments;
    uint32_t *local_slots; /* NULL: conservative identity mapping; UINT32_MAX: engine-only local. */
    uint8_t *stack_lanes; /* Plan-typed engine-stack suffix; the prefix remains in frame slots. */
    uint32_t stack_base, stack_count;
    uint32_t active_handler, active_handler_base;
    bool has_handlers, handler_known, handler_base_known, call_out;
} ta_suspend_state;

static uint32_t ta_suspend_local_slot(const ta_suspend_state *state, uint32_t local)
{
    return state->local_slots == NULL ? TA_SUSPEND_HEADER + local : state->local_slots[local];
}

static void ta_suspend_local_slots(ta_suspend_state *state, const ta_frame_live *live, ta_arena *arena)
{
    state->saved_locals = state->locals;
    if (live->count != state->locals) return;
    uint32_t *slots = ta_allocate(arena, (state->locals + 1) * sizeof *slots, _Alignof(uint32_t));
    if (slots == NULL) return;
    state->saved_locals = 0;
    state->local_slots = slots;
    for (uint32_t local = 0; local < state->locals; ++local)
        slots[local] = live->locals[local] || local < state->function->parameter_count ?
            TA_SUSPEND_HEADER + state->saved_locals++ : UINT32_MAX;
    /* Point identities belong to one final graph. Multiple pieces, missing facts, large
     * functions or a short scratch gap retain the existing distinct-slot layout. Parameters
     * always keep private slots: entry writes must not destroy another local's default zero. */
    if (live->intervals == NULL || state->locals > TA_FRAME_LOCAL_INTERVALS ||
        live->pieces == NULL || live->pieces->previous != NULL) return;
    ta_arena scratch = *arena;
    scratch.spill = NULL;
    ta_frame_interval *occupied = ta_allocate(&scratch, (size_t)state->locals * sizeof *occupied,
        _Alignof(ta_frame_interval));
    if (occupied == NULL) return;
    uint32_t parameters = state->function->parameter_count;
    state->saved_locals = parameters;
    /* First fit over interval unions: at most 256 squared comparisons, no graph-sized
     * work or memory here. Keeping each slot's bounding interval deliberately forgoes holes. */
    for (uint32_t local = parameters; local < state->locals; ++local) {
        if (slots[local] == UINT32_MAX) continue;
        ta_frame_interval interval = live->intervals[local];
        uint32_t slot = parameters;
        for (; slot < state->saved_locals; ++slot)
            if (interval.last < occupied[slot].first || occupied[slot].last < interval.first) break;
        if (slot == state->saved_locals) {
            occupied[slot] = interval;
            ++state->saved_locals;
        } else {
            if (interval.first < occupied[slot].first) occupied[slot].first = interval.first;
            if (interval.last > occupied[slot].last) occupied[slot].last = interval.last;
        }
        slots[local] = TA_SUSPEND_HEADER + slot;
    }
}

static void ta_suspend_constant(ta_writer *writer, uint32_t value)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)value);
}

static void ta_suspend_load(ta_suspend_state *state, uint32_t slot, uint8_t lane)
{
    ta_writer *writer = state->output->output.output;
    lane = ta_wasm_type(lane);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_globals_operation(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD :
        lane == TA_BOOLEAN || lane == TA_F32 ? TA_OP_I32_LOAD : TA_OP_I64_LOAD, 8 * slot);
    if (lane == TA_F32) ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
}

/* A value on the engine's operand stack into a traced frame slot, preserving its raw lane. */
static void ta_suspend_store(ta_suspend_state *state, uint32_t slot, uint8_t lane)
{
    ta_writer *writer = state->output->output.output;
    lane = ta_wasm_type(lane);
    if (lane == TA_NUMBER) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
    if (lane == TA_F32) ta_write_byte(writer, TA_OP_I32_REINTERPRET_F32);
    if (lane == TA_BOOLEAN || lane == TA_F32) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_globals_operation(writer, TA_OP_I64_STORE, 8 * slot);
}

/* Only straight-line leaves may retain engine operands. In particular, even a nonreentrant
 * import can collect: all call kinds use the existing fully materialized frame path. */
static bool ta_suspend_ordinary(const ta_continuation_step *step)
{
    if (step->suspend) return false;
    switch (step->kind) {
        case TA_IR_I32_CONST: case TA_IR_I64_CONST: case TA_IR_F64_CONST:
        case TA_IR_LOCAL_GET: case TA_IR_LOCAL_SET: case TA_IR_LOCAL_TEE:
        case TA_IR_GLOBAL_GET: case TA_IR_GLOBAL_SET:
        case TA_IR_UNARY: case TA_IR_BINARY: case TA_IR_LOAD: case TA_IR_DROP: return true;
        default: return false;
    }
}

static void ta_suspend_flush(ta_suspend_state *state)
{
    uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
    while (state->stack_count != 0) {
        uint32_t depth = state->stack_base + --state->stack_count;
        ta_suspend_store(state, values + depth, state->stack_lanes[depth]);
    }
}

/* Reload only when an operation reaches below the resident suffix. Its verified argument lanes
 * describe every value loaded here; no encoded instruction is inspected to recover stack types. */
static bool ta_suspend_operands(ta_suspend_state *state, const ta_continuation_step *step)
{
    if (state->stack_count != 0 && state->stack_base + state->stack_count != step->height) {
        state->output->output.output->failed = true;
        return false;
    }
    if (state->stack_count < step->pops) ta_suspend_flush(state);
    if (state->stack_count == 0) {
        state->stack_base = step->height - step->pops;
        for (uint32_t argument = 0; argument < step->pops; ++argument) {
            uint32_t depth = state->stack_base + argument;
            state->stack_lanes[depth] = ta_wasm_type(step->arguments[argument]);
            ta_suspend_load(state, TA_SUSPEND_HEADER + state->saved_locals + depth, step->arguments[argument]);
        }
        state->stack_count = step->pops;
    }
    for (uint32_t argument = 0; argument < step->pops; ++argument)
        if (state->stack_lanes[step->height - step->pops + argument] != ta_wasm_type(step->arguments[argument])) {
            state->output->output.output->failed = true;
            return false;
        }
    return true;
}

static void ta_suspend_header(ta_suspend_state *state, uint32_t slot, uint32_t value)
{
    ta_writer *writer = state->output->output.output;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, value);
    ta_globals_operation(writer, TA_OP_I64_STORE, 8 * slot);
}

static bool ta_suspend_call(const ta_suspend_state *state, const ta_suspend_binding *binding);

/* The same tail decision governs emission and whether a call needs a saved resume successor. */
static bool ta_suspend_engine_tail(const ta_suspend_state *state, const ta_suspend_binding *binding)
{
    const ta_continuation_step *step = binding->step;
    if (!binding->selected.tail) return false;
    if (step->kind == TA_IR_CALL_INDIRECT) return true;
    const ta_image *image = state->module->image;
    if (step->kind != TA_IR_CALL_DEFINITION || binding->selected.resolved == NULL ||
        *binding->selected.resolved < image->import_count) return false;
    uint32_t target = *binding->selected.resolved - image->import_count;
    if (target >= image->count) {
        state->output->output.output->failed = true;
        return false;
    }
    const ta_function *function = &image->functions[target];
    return !function->pending_suspending_path || ta_function_suspends(function,
        image->module_body ? &image->functions[image->module_body - 1] : NULL);
}

/* The selected pieces are linked newest first. Fill backwards so step indices, fallthrough and
 * the implicit return follow source order, including across empty pieces. No WASM is decoded. */
static bool ta_suspend_bind(ta_suspend_state *state, const ta_frame_live *live, ta_arena *arena)
{
    uint32_t maximum = state->function->result_type != TA_VOID;
    for (const ta_continuation_piece *piece = live->pieces; piece != NULL; piece = piece->previous) {
        if (piece->plan.count > UINT32_MAX - state->count - 1) return false;
        state->count += piece->plan.count;
        if (piece->plan.maximum > maximum) maximum = piece->plan.maximum;
        if (piece->plan.count != 0 && (piece->plan.steps == NULL || piece->selected == NULL)) return false;
    }
    if (maximum > TA_MAX_LOCALS - TA_SUSPEND_HEADER) return false;
    state->width = TA_SUSPEND_HEADER + maximum;
    if ((size_t)state->count + 1 > SIZE_MAX / sizeof *state->bindings) return false;
    state->bindings = ta_allocate(arena, ((size_t)state->count + 1) * sizeof *state->bindings, _Alignof(ta_suspend_binding));
    state->stack_lanes = ta_allocate(arena, (size_t)maximum + 1, 1);
    if (state->bindings == NULL || state->stack_lanes == NULL) return false;
    uint32_t offset = state->count;
    for (const ta_continuation_piece *piece = live->pieces; piece != NULL; piece = piece->previous) {
        offset -= piece->plan.count;
        for (uint32_t index = 0; index < piece->plan.count; ++index) {
            const ta_continuation_step *step = &piece->plan.steps[index];
            if (step->height > maximum || step->pops > step->height ||
                (step->pops != 0 && step->arguments == NULL) ||
                (step->result != TA_VOID && (step->height - step->pops >= maximum || !ta_lane(ta_wasm_type(step->result)))) ||
                (step->handler != UINT32_MAX && step->handler_base >= maximum) ||
                (index == 0 && !step->leader)) return false;
            for (uint32_t argument = 0; argument < step->pops; ++argument)
                if (!ta_lane(ta_wasm_type(step->arguments[argument]))) return false;
            state->bindings[offset + index] = (ta_suspend_binding){.step = step,
                .selected = piece->selected[index], .offset = offset, .count = piece->plan.count,
                .state = UINT32_MAX};
        }
    }
    /* Mark real entries before assigning dense IDs. A piece-end successor is the next nonempty
     * piece's first step (or the implicit return), already adjacent in the bound sequence. */
    state->bindings[state->count] = (ta_suspend_binding){.state = 0};
    for (uint32_t index = 0; index < state->count; ++index) {
        const ta_suspend_binding *binding = &state->bindings[index];
        if (binding->step->leader) state->bindings[index].state = 0;
        if (binding->step->suspend ||
            (!ta_suspend_engine_tail(state, binding) && ta_suspend_call(state, binding)))
            state->bindings[index + 1].state = 0;
    }
    /* A body's implicit return is also a legal edge or resume target, but is not a plan step. */
    for (uint32_t index = 0; index <= state->count; ++index)
        if (state->bindings[index].state != UINT32_MAX) state->bindings[index].state = state->states++;
    return true;
}

/* Resolving a plan edge is just a bounds check and a lookup of a leader's dense state ID. */
static uint32_t ta_suspend_target(ta_suspend_state *state, const ta_suspend_binding *binding, uint32_t target)
{
    if (target == UINT32_MAX) return UINT32_MAX;
    if (target > binding->count || state->bindings[binding->offset + target].state == UINT32_MAX) {
        state->output->output.output->failed = true;
        return UINT32_MAX;
    }
    return state->bindings[binding->offset + target].state;
}

static void ta_suspend_pointer(ta_suspend_state *state, bool leave)
{
    ta_writer *writer = state->output->output.output;
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, state->module->globals_global);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    if (!leave) {
        ta_suspend_constant(writer, 8 * state->width);
        ta_write_byte(writer, TA_OP_I32_ADD);
    }
    ta_globals_operation(writer, TA_OP_I32_STORE, state->module->pointer_offset);
}

/* Convert the top raw machine lane to the run loop's numeric/tagged slot convention. */
static void ta_suspend_numeric(ta_writer *writer, uint8_t lane)
{
    lane = ta_wasm_type(lane);
    if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
    if (lane == TA_F32) {
        ta_write_byte(writer, TA_OP_I32_REINTERPRET_F32);
        ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    } else if (lane != TA_I64) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
}

/* With a numeric/tagged value on the stack, hand off and leave this engine activation. */
static void ta_suspend_request(ta_suspend_state *state, uint32_t operation)
{
    ta_writer *writer = state->output->output.output;
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
    ta_suspend_pointer(state, true);
    ta_suspend_constant(writer, operation);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_suspend_constant(writer, state->output->helper_slot);
    ta_index_instruction(writer, TA_OP_CALL_INDIRECT, state->output->helper_type);
    ta_write_unsigned(writer, 0);
}

static void ta_suspend_result(ta_suspend_state *state)
{
    ta_writer *writer = state->output->output.output;
    uint8_t result = state->function->result_type == TA_VOID ? TA_VOID : ta_wasm_type(state->function->result_type);
    if (result == TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    else if (result == TA_F32) {
        ta_write_byte(writer, TA_OP_I32_WRAP_I64);
        ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
    } else if (result != TA_I64) {
        ta_write_byte(writer, TA_OP_F64_REINTERPRET_I64);
        if (result == TA_BOOLEAN) {
            ta_write_byte(writer, TA_OP_I64_TRUNC_F64_S);
            ta_write_byte(writer, TA_OP_I32_WRAP_I64);
        }
    }
    ta_write_byte(writer, TA_OP_RETURN);
}

static void ta_suspend_return(ta_suspend_state *state, uint32_t height)
{
    ta_writer *writer = state->output->output.output;
    if (state->function->result_type != TA_VOID) {
        if (height == 0) { writer->failed = true; return; }
        ta_suspend_load(state, TA_SUSPEND_HEADER + state->saved_locals + height - 1, state->function->result_type);
        ta_suspend_numeric(writer, state->function->result_type);
    } else {
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, 0);
    }
    ta_suspend_request(state, TA_SUSPEND_RETURN);
    ta_suspend_result(state);
}

static uint32_t ta_suspend_call_count(const ta_suspend_state *state, const ta_suspend_binding *binding)
{
    const ta_continuation_step *step = binding->step;
    if (step->kind != TA_IR_CALL_DEFINITION) return step->pops - (step->kind == TA_IR_CALL_INDIRECT);
    const ta_image *image = state->module->image;
    uint32_t target = binding->selected.resolved ? *binding->selected.resolved : binding->selected.target;
    if (target >= image->import_count && target - image->import_count < image->count)
        return image->functions[target - image->import_count].parameter_count;
    if (target < image->import_count) {
        uint32_t intrinsic = image->imports[target];
        if (intrinsic >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS)
            return intrinsic - TA_ALL_INTRINSICS - TA_LITERAL_FIELDS + 3;
        if (intrinsic < TA_ALL_INTRINSICS && ta_signatures[ta_intrinsics[intrinsic].type].frame)
            return image->call_arity + ta_signatures[ta_intrinsics[intrinsic].type].count - 3u;
    }
    return UINT32_MAX;
}

static uint8_t ta_suspend_call_lane(const ta_suspend_state *state, const ta_suspend_binding *binding, uint32_t argument)
{
    if (binding->step->kind != TA_IR_CALL_DEFINITION) return binding->step->arguments[argument];
    const ta_image *image = state->module->image;
    uint32_t target = binding->selected.resolved ? *binding->selected.resolved : binding->selected.target;
    if (target >= image->import_count) return image->functions[target - image->import_count].parameter_types[argument];
    return argument + 1 == ta_suspend_call_count(state, binding) ? TA_BOOLEAN : TA_I64;
}

static bool ta_suspend_call(const ta_suspend_state *state, const ta_suspend_binding *binding)
{
    const ta_continuation_step *step = binding->step;
    if (step->suspend || binding->selected.nonreentrant) return false;
    if (step->kind == TA_IR_CALL_INDIRECT) return true;
    if (step->kind == TA_IR_CALL_INTRINSIC) return ta_intrinsic_reenters(step->index);
    if (step->kind != TA_IR_CALL_DEFINITION) return false;
    if (binding->selected.tail) return true;
    const ta_image *image = state->module->image;
    uint32_t target = binding->selected.resolved ? *binding->selected.resolved : binding->selected.target;
    if (target < image->import_count) return ta_intrinsic_reenters(image->imports[target]);
    return target - image->import_count < image->count &&
        (image->functions[target - image->import_count].suspending_path ||
         ta_function_suspends(&image->functions[target - image->import_count],
            image->module_body ? &image->functions[image->module_body - 1] : NULL));
}

/* Own queries do not invoke accessors or walk the receiver's prototype.
 * Even the general runtime paths for indexed/boxed records only inspect their
 * storage (or materialize an intrinsic prototype). A string key needs no guest
 * conversion. Exact tags exclude proxies, callable proxies and other objects;
 * testing only the kind byte would also accept numerical bit patterns. */
static bool ta_suspend_own_guard(ta_suspend_state *state, const ta_suspend_binding *binding)
{
    const ta_continuation_step *step = binding->step;
    uint32_t count;
    switch (step->index) {
        case TA_INTRINSIC_OBJECT_PROTOTYPE: case TA_INTRINSIC_OBJECT_KEYS:
        case TA_INTRINSIC_OBJECT_NAMES: count = 1; break;
        case TA_INTRINSIC_OWN_ENUMERABLE: case TA_INTRINSIC_OBJECT_HAS_OWN: count = 2; break;
        default: return false;
    }
    if (step->pops != count) return false;
    for (uint32_t argument = 0; argument < count; ++argument) {
        uint8_t expected = argument ? TA_STRING : TA_RECORD;
        if (step->arguments[argument] != expected && step->arguments[argument] != TA_DYNAMIC &&
            step->arguments[argument] != TA_I64) return false;
    }
    ta_writer *writer = state->output->output.output;
    uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
    bool guarded = false;
    for (uint32_t argument = 0; argument < count; ++argument) {
        if (ta_wasm_type(step->arguments[argument]) != TA_I64) continue;
        uint8_t expected = argument ? TA_STRING : TA_RECORD;
        ta_suspend_load(state, values + step->height - step->pops + argument, TA_I64);
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, 32);
        ta_write_byte(writer, TA_OP_I64_SHR_U);
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, ta_tag_prefix(expected) >> 32);
        ta_write_byte(writer, TA_OP_I64_EQ);
        if (guarded) ta_write_byte(writer, TA_OP_I32_AND);
        guarded = true;
    }
    if (!guarded) ta_suspend_constant(writer, 1);
    return true;
}

/* Numeric operands cannot invoke ToPrimitive callbacks. Addition also accepts
 * the other primitives: string concatenation may allocate and primitive
 * errors may throw, but neither can call guest code. Operands are already in
 * traced frame slots and the step installed its handler before this guard.
 * Objects still leave a saved activation before any conversion hook runs. */
static bool ta_suspend_intrinsic_guard(ta_suspend_state *state, const ta_suspend_binding *binding)
{
    const ta_continuation_step *step = binding->step;
    if (step->kind != TA_IR_CALL_INTRINSIC) return false;
    switch (step->index) {
        case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_BIGINT: case TA_INTRINSIC_VALUE_TO_STRING:
        case TA_INTRINSIC_VALUE_ADD: case TA_INTRINSIC_VALUE_ARITHMETIC:
        case TA_INTRINSIC_VALUE_RELATIONAL: case TA_INTRINSIC_VALUE_LOOSE_EQUAL:
        case TA_INTRINSIC_VALUE_BIT_NOT: case TA_INTRINSIC_VALUE_NEGATE:
        case TA_INTRINSIC_VALUE_UPDATE: break;
        default: return ta_suspend_own_guard(state, binding);
    }
    ta_writer *writer = state->output->output.output;
    bool guarded = false;
    uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
    for (uint32_t argument = 0; argument < step->pops; ++argument) {
        if (ta_wasm_type(step->arguments[argument]) != TA_I64) continue;
        ta_suspend_load(state, values + step->height - step->pops + argument, TA_I64);
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, 40);
        ta_write_byte(writer, TA_OP_I64_SHR_U);
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, UINT64_C(0xfff900));
        ta_write_byte(writer, TA_OP_I64_NE);
        if (step->index == TA_INTRINSIC_VALUE_ADD) {
            /* Keep the existing Number test first. Only addition widens its
             * guard; ToNumber and unary plus retain their numeric identity. */
            static const uint8_t primitives[] = {TA_STRING, TA_BIGINT, TA_BOOLEAN, TA_NULL, TA_VOID, TA_SYMBOL};
            ta_write_byte(writer, TA_OP_IF);
            ta_write_byte(writer, TA_BOOLEAN);
            ta_suspend_constant(writer, 1);
            ta_write_byte(writer, TA_OP_ELSE);
            ta_suspend_load(state, values + step->height - step->pops + argument, TA_I64);
            ta_write_byte(writer, TA_OP_I64_CONST);
            ta_write_signed64(writer, 32);
            ta_write_byte(writer, TA_OP_I64_SHR_U);
            ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
            for (size_t primitive = 0; primitive < sizeof primitives / sizeof *primitives; ++primitive) {
                ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
                ta_write_byte(writer, TA_OP_I64_CONST);
                ta_write_signed64(writer, ta_tag_prefix(primitives[primitive]) >> 32);
                ta_write_byte(writer, TA_OP_I64_EQ);
                if (primitive) ta_write_byte(writer, TA_OP_I32_OR);
            }
            ta_write_byte(writer, TA_OP_END);
        }
        if (guarded) ta_write_byte(writer, TA_OP_I32_AND);
        guarded = true;
    }
    return guarded;
}

/* Retain the known destination and representation once, at the operation that leaves the engine.
 * The descriptor is frame-relative, so moving a saved frame never invalidates it. */
static void ta_suspend_destination(ta_suspend_state *state, const ta_continuation_step *step, bool numeric)
{
    uint32_t descriptor = 0;
    if (step->result != TA_VOID) {
        uint32_t slot = TA_SUSPEND_HEADER + state->saved_locals + step->height - step->pops;
        descriptor = 8 * slot;
        if (numeric && ta_wasm_type(step->result) == TA_BOOLEAN) descriptor |= TA_SUSPEND_RESULT_NUMERIC_I32;
    }
    ta_suspend_header(state, TA_SUSPEND_RESULT, descriptor);
}

/* One delivery block for every resume, independent of the number of suspension sites. position
 * is scratch until its real state ID is loaded below. Thrown inputs belong to the handler, not
 * the normal result slot. A void operation leaves that slot alone too. */
static void ta_suspend_deliver(ta_suspend_state *state)
{
    ta_writer *writer = state->output->output.output;
    ta_suspend_load(state, TA_SUSPEND_RESULT, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_TEE, state->position);
    ta_write_byte(writer, TA_OP_I32_EQZ);
    ta_write_byte(writer, TA_OP_I32_EQZ);
    ta_suspend_load(state, TA_SUSPEND_COMPLETION, TA_BOOLEAN);
    ta_suspend_constant(writer, TA_SUSPEND_THROWN);
    ta_write_byte(writer, TA_OP_I32_NE);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->position);
    ta_suspend_constant(writer, ~(uint32_t)TA_SUSPEND_RESULT_NUMERIC_I32);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->position);
    ta_suspend_constant(writer, TA_SUSPEND_RESULT_NUMERIC_I32);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_I64);
    /* An i64 truncation accepts both signed i32s and unsigned descriptors with bit 31 set. */
    ta_suspend_load(state, TA_SUSPEND_INPUT, TA_I64);
    ta_write_byte(writer, TA_OP_F64_REINTERPRET_I64);
    ta_write_byte(writer, TA_OP_I64_TRUNC_F64_S);
    ta_write_byte(writer, TA_OP_ELSE);
    ta_suspend_load(state, TA_SUSPEND_INPUT, TA_I64);
    ta_write_byte(writer, TA_OP_END);
    ta_globals_operation(writer, TA_OP_I64_STORE, 0);
    ta_write_byte(writer, TA_OP_END);
}

/* A call without synthesized operands already has a contiguous, traced window.
 * Copy raw i64/f64 runs directly to the outgoing window: their saved slots
 * have exactly the driver's bits. i32 lanes need the numeric conversion, and
 * f32 lanes must discard any high bits before entering the driver's window.
 * The windows do not overlap (arguments starts past all operand slots), and no
 * call or collection occurs while preparing them. Keep prefixed adapters on the
 * selected-stack path, which also supplies their padding and count operands. */
static bool ta_suspend_arguments(ta_suspend_state *state, const ta_suspend_binding *binding, uint32_t count)
{
    const ta_continuation_step *step = binding->step;
    if (binding->selected.prefix != 0 || step->pops != count + (step->kind == TA_IR_CALL_INDIRECT)) return false;
    for (uint32_t argument = 0; argument < count; ++argument)
        if (ta_wasm_type(step->arguments[argument]) != ta_wasm_type(ta_suspend_call_lane(state, binding, argument)))
            return false;
    ta_writer *writer = state->output->output.output;
    uint32_t source = TA_SUSPEND_HEADER + state->saved_locals + step->height - step->pops;
    for (uint32_t argument = 0; argument < count;) {
        uint32_t end = argument;
        while (end < count && ta_wasm_type(step->arguments[end]) != TA_BOOLEAN &&
            ta_wasm_type(step->arguments[end]) != TA_F32) ++end;
        if (end - argument >= 2) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
            ta_suspend_constant(writer, 8 * (state->arguments + argument));
            ta_write_byte(writer, TA_OP_I32_ADD);
            ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
            ta_suspend_constant(writer, 8 * (source + argument));
            ta_write_byte(writer, TA_OP_I32_ADD);
            ta_suspend_constant(writer, 8 * (end - argument));
            ta_write_byte(writer, TA_OP_BULK_MEMORY);
            ta_write_unsigned(writer, TA_MEMORY_COPY);
            ta_write_unsigned(writer, 0);
            ta_write_unsigned(writer, 0);
            argument = end;
        } else {
            /* Put the destination below the value, instead of spilling the
             * whole argument list through the emitter's temporary local. */
            ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
            uint8_t lane = ta_wasm_type(step->arguments[argument]);
            ta_suspend_load(state, source + argument, lane == TA_BOOLEAN || lane == TA_F32 ? TA_BOOLEAN : TA_I64);
            if (lane == TA_BOOLEAN) {
                ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
                ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
            } else if (lane == TA_F32) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
            ta_globals_operation(writer, TA_OP_I64_STORE, 8 * (state->arguments + argument));
            ++argument;
        }
    }
    if (step->kind == TA_IR_CALL_INDIRECT) {
        ta_suspend_load(state, source + count, TA_BOOLEAN);
        ta_suspend_store(state, TA_SUSPEND_TARGET, TA_BOOLEAN);
    }
    return true;
}

static void ta_suspend_dispatch(ta_suspend_state *state, uint32_t index, uint32_t depth)
{
    const ta_suspend_binding *binding = &state->bindings[index];
    const ta_continuation_step *step = binding->step;
    ta_writer *writer = state->output->output.output;
    uint32_t count = ta_suspend_call_count(state, binding), values = TA_SUSPEND_HEADER + state->saved_locals;
    bool compact = false;
    if (count == UINT32_MAX || count > state->width - state->arguments || state->bindings[index + 1].state == UINT32_MAX) {
        writer->failed = true;
        return;
    }
    bool copied = ta_suspend_arguments(state, binding, count);
    if (!copied)
        for (uint32_t argument = 0; argument < step->pops; ++argument)
            ta_suspend_load(state, values + step->height - step->pops + argument, step->arguments[argument]);
    if (step->kind == TA_IR_CALL_INDIRECT) {
        if (!copied) ta_suspend_store(state, TA_SUSPEND_TARGET, TA_BOOLEAN);
    } else {
        ta_write(writer, (ta_bytes){binding->selected.code.data, binding->selected.prefix});
        uint32_t target = binding->selected.resolved ? *binding->selected.resolved : binding->selected.target;
        const ta_image *image = state->module->image;
        /* Only the builder's actual adapters qualify, never a user function with
         * the same signature. Keep their narrow window; the driver widens it
         * only on a nonnative fallback, after the engine caller has returned. */
        uint32_t supplied = count - 3u;
        if (step->kind == TA_IR_CALL_DEFINITION && supplied < TA_COMPACT_ARITIES &&
            image->compact_dispatch && image->compact_dispatch[supplied] &&
            target == image->import_count + image->compact_dispatch[supplied] && image->dispatch &&
            image->functions[image->dispatch - image->import_count - 1u].dispatch_bypass) {
            compact = true;
            target = image->dispatch - 1u;
        }
        ta_suspend_header(state, TA_SUSPEND_TARGET, target);
    }
    if (!copied)
        for (uint32_t argument = count; argument != 0; --argument) {
            ta_suspend_numeric(writer, ta_suspend_call_lane(state, binding, argument - 1));
            ta_suspend_store(state, state->arguments + argument - 1, TA_I64);
        }
    ta_suspend_header(state, TA_SUSPEND_COUNT, count);
    ta_suspend_destination(state, step, true);
    ta_suspend_header(state, TA_SUSPEND_POSITION, state->bindings[index + 1].state);
    uint32_t operation = step->kind == TA_IR_CALL_INDIRECT ?
        (binding->selected.tail ? TA_SUSPEND_TAIL_INDIRECT : TA_SUSPEND_INDIRECT) :
        (binding->selected.tail ? TA_SUSPEND_TAIL_CALL : TA_SUSPEND_CALL);
    if (compact) operation = binding->selected.tail ? TA_SUSPEND_TAIL_DISPATCH : TA_SUSPEND_DISPATCH;
    /* Leave only the operation on the block edge. Arguments, destination, successor and exact
     * handler are already materialized; every site shares the body's call-out below the states.
     * depth names the loop: the call-out, try_table and catch block are its three inner labels. */
    ta_suspend_constant(writer, operation);
    ta_index_instruction(writer, TA_OP_BR, depth - 3);
}

/* The operation arrives from a state edge, inside the same try_table as its throwing step.
 * A synchronous property hit stays in this activation and redispatches to the saved successor;
 * a miss leaves exactly as before. No saved header or runtime protocol is added. */
static void ta_suspend_call_out(ta_suspend_state *state)
{
    ta_writer *writer = state->output->output.output;
    ta_suspend_header(state, TA_SUSPEND_COMPLETION, TA_SUSPEND_WAITING);
    ta_suspend_pointer(state, true);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, 0);
    ta_suspend_constant(writer, state->output->helper_slot);
    ta_index_instruction(writer, TA_OP_CALL_INDIRECT, state->output->helper_type);
    ta_write_unsigned(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
    ta_suspend_load(state, TA_SUSPEND_COMPLETION, TA_BOOLEAN);
    ta_suspend_constant(writer, TA_SUSPEND_NORMAL);
    ta_write_byte(writer, TA_OP_I32_NE);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_suspend_result(state);
    ta_write_byte(writer, TA_OP_END);
    /* A guarded property operation completed without calling guest code or collecting.
     * Its result already has the synchronous raw representation: do not resume-deliver it,
     * which would apply the numeric i32 conversion reserved for scheduler replies. */
    ta_suspend_pointer(state, false);
    ta_suspend_load(state, TA_SUSPEND_RESULT, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_TEE, state->position);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->position);
    ta_suspend_constant(writer, ~(uint32_t)TA_SUSPEND_RESULT_NUMERIC_I32);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_globals_operation(writer, TA_OP_I64_STORE, 0);
    ta_write_byte(writer, TA_OP_END);
    ta_suspend_load(state, TA_SUSPEND_POSITION, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->position);
    ta_index_instruction(writer, TA_OP_BR, 2);
}

typedef struct {
    const ta_suspend_binding *binding;
    ta_continuation_edge edge;
    uint32_t height, depth;
} ta_suspend_transfer;

static void ta_suspend_jump(ta_suspend_state *state, const ta_suspend_transfer *transfer)
{
    ta_writer *writer = state->output->output.output;
    uint32_t target = ta_suspend_target(state, transfer->binding, transfer->edge.target);
    if (target == UINT32_MAX) {
        ta_suspend_return(state, transfer->height);
        return;
    }
    if (transfer->edge.result != TA_VOID) {
        uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
        if (transfer->height == 0 || transfer->edge.base >= state->width - values) { writer->failed = true; return; }
        ta_suspend_load(state, values + transfer->height - 1, transfer->edge.result);
        ta_suspend_store(state, values + transfer->edge.base, transfer->edge.result);
    }
    ta_suspend_constant(writer, target);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->position);
    ta_index_instruction(writer, TA_OP_BR, transfer->depth);
}

/* Mutable globals use the realm's numeric lanes, not the frame's raw machine lanes. */
static void ta_suspend_global(ta_suspend_state *state, const ta_continuation_step *step)
{
    ta_writer *writer = state->output->output.output;
    bool store = step->kind == TA_IR_GLOBAL_SET;
    uint8_t lane = ta_wasm_type(store ? step->arguments[0] : step->result);
    if (store) {
        if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        if (lane == TA_F32) ta_write_byte(writer, TA_OP_F64_PROMOTE_F32);
        if (lane != TA_I64) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
    }
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, state->module->globals_global);
    if (store) ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_globals_operation(writer, store ? TA_OP_I64_STORE : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_F64_LOAD,
        state->module->global_offsets[step->index]);
    if (!store && lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I32_TRUNC_F64_S);
    if (!store && lane == TA_F32) ta_write_byte(writer, TA_OP_F32_DEMOTE_F64);
}

/* Keep the engine catch locals and the saved header coherent at the first throwing operation
 * of a scope. A leader can be entered after a branch or a suspended input, so no fallthrough
 * knowledge crosses it. Bodies without catch targets retain the entry's absent handler forever;
 * the base has no reader while the handler is absent, even in a mixed-handler body. */
static void ta_suspend_handler(ta_suspend_state *state, const ta_suspend_binding *binding)
{
    if (!state->has_handlers) return;
    const ta_continuation_step *step = binding->step;
    uint32_t handler = ta_suspend_target(state, binding, step->handler);
    uint32_t base = TA_SUSPEND_HEADER + state->saved_locals + step->handler_base;
    ta_writer *writer = state->output->output.output;
    if (!state->handler_known || state->active_handler != handler) {
        ta_suspend_constant(writer, handler);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state->handler);
        ta_suspend_header(state, TA_SUSPEND_HANDLER, handler);
        state->active_handler = handler;
        state->handler_known = true;
    }
    if (handler != UINT32_MAX && (!state->handler_base_known || state->active_handler_base != base)) {
        ta_suspend_constant(writer, base);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state->handler_base);
        ta_suspend_header(state, TA_SUSPEND_HANDLER_BASE, base);
        state->active_handler_base = base;
        state->handler_base_known = true;
    }
}

static void ta_suspend_step(ta_suspend_state *state, uint32_t index, uint32_t depth)
{
    const ta_suspend_binding *binding = &state->bindings[index];
    const ta_continuation_step *step = binding->step;
    ta_writer *writer = state->output->output.output;
    uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
    bool ordinary = ta_suspend_ordinary(step);
    if (!ordinary) ta_suspend_flush(state);
    if (binding->state != UINT32_MAX) state->handler_known = state->handler_base_known = false;
    /* Scope changes matter only where a tagged exception can leave an operation. Set the exact
     * handler there, even after direct resume entry; resume_kind itself is just a frame load. */
    if ((step->kind == TA_IR_CALL_INTRINSIC && step->index != TA_INTRINSIC_RESUME_KIND) ||
        step->kind == TA_IR_CALL_DEFINITION || step->kind == TA_IR_CALL_INDIRECT || step->kind == TA_IR_THROW)
        ta_suspend_handler(state, binding);
    if (step->kind == TA_IR_RETURN) {
        ta_suspend_return(state, step->height);
        return;
    }
    /* A br consumes and carries its value; conditional transfers consume only their selector
     * before the edge reads the carried value at height - 1. */
    ta_suspend_transfer transfer = {.binding = binding, .edge = step->branch,
        .height = step->kind == TA_IR_BR ? step->height : step->height - step->pops, .depth = depth};
    if (step->kind == TA_IR_BR) {
        ta_suspend_jump(state, &transfer);
        return;
    }
    if (step->kind == TA_IR_BR_IF || step->kind == TA_IR_IF) {
        if (step->height == 0) { writer->failed = true; return; }
        ta_suspend_load(state, values + step->height - 1, TA_BOOLEAN);
        if (step->kind == TA_IR_IF) ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ++transfer.depth;
        ta_suspend_jump(state, &transfer);
        ta_write_byte(writer, TA_OP_END);
        return;
    }
    if (step->kind == TA_IR_BR_TABLE) {
        if (step->height == 0 || step->branch_count == 0 || step->branches == NULL) { writer->failed = true; return; }
        for (uint32_t branch = 0; branch + 1 < step->branch_count; ++branch) {
            ta_suspend_load(state, values + step->height - 1, TA_BOOLEAN);
            ta_suspend_constant(writer, branch);
            ta_write_byte(writer, TA_OP_I32_EQ);
            ta_write_byte(writer, TA_OP_IF);
            ta_write_byte(writer, TA_VOID);
            transfer.edge = step->branches[branch];
            transfer.depth = depth + 1;
            ta_suspend_jump(state, &transfer);
            ta_write_byte(writer, TA_OP_END);
        }
        transfer.edge = step->branches[step->branch_count - 1];
        transfer.depth = depth;
        ta_suspend_jump(state, &transfer);
        return;
    }
    if (step->suspend) {
        if (step->kind != TA_IR_CALL_INTRINSIC || step->pops == 0 || state->bindings[index + 1].state == UINT32_MAX) {
            writer->failed = true;
            return;
        }
        ta_suspend_destination(state, step, false);
        ta_suspend_header(state, TA_SUSPEND_POSITION, state->bindings[index + 1].state);
        ta_suspend_pointer(state, true);
        ta_suspend_constant(writer, step->index);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
        uint8_t lane = ta_wasm_type(step->arguments[step->pops - 1]);
        ta_suspend_load(state, values + step->height - 1, lane);
        if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        if (lane == TA_F32) ta_write_byte(writer, TA_OP_F64_PROMOTE_F32);
        if (lane != TA_I64) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
        ta_suspend_constant(writer, state->output->helper_slot);
        ta_index_instruction(writer, TA_OP_CALL_INDIRECT, state->output->helper_type);
        ta_write_unsigned(writer, 0);
        ta_suspend_result(state);
        return;
    }
    if (ta_suspend_engine_tail(state, binding)) {
        /* Preserve the selector's genuine engine tail instruction. The helper
         * marks this scheduler record reusable if the tail chain reaches a saved
         * body; a wholly raw chain returns its value through the resume adapter. */
        ta_write_byte(writer, TA_OP_I64_CONST);
        ta_write_signed64(writer, 0);
        ta_suspend_request(state, TA_SUSPEND_ENGINE_TAIL);
        ta_write_byte(writer, TA_OP_DROP);
        for (uint32_t argument = 0; argument < step->pops; ++argument)
            ta_suspend_load(state, values + step->height - step->pops + argument, step->arguments[argument]);
        ta_write(writer, binding->selected.code);
        return;
    }
    if (ta_suspend_call(state, binding)) {
        if (!ta_suspend_intrinsic_guard(state, binding)) {
            ta_suspend_dispatch(state, index, depth);
            return;
        }
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ta_suspend_dispatch(state, index, depth + 1);
        ta_write_byte(writer, TA_OP_END);
    }
    if (step->kind == TA_IR_CALL_INTRINSIC && step->index == TA_INTRINSIC_RESUME_KIND)
        ta_suspend_load(state, TA_SUSPEND_KIND, TA_BOOLEAN);
    else if (step->kind == TA_IR_CALL_INTRINSIC && !binding->selected.nonreentrant &&
             (step->index == TA_INTRINSIC_VALUE_TO_NUMBER || step->index == TA_INTRINSIC_VALUE_NUMERIC_PLUS)) {
        /* The guard above proved Number, for which both conversions are the
         * identity, including NaN and signed zero. The callback path returned
         * to the dispatcher; no import or extra scheduler turn is needed here. */
        if (step->pops != 1 || ta_wasm_type(step->result) != TA_NUMBER) { writer->failed = true; return; }
        ta_suspend_load(state, values + step->height - 1, TA_NUMBER);
    } else {
        if (ordinary) {
            if (!ta_suspend_operands(state, step)) return;
        } else {
            for (uint32_t argument = 0; argument < step->pops; ++argument)
                ta_suspend_load(state, values + step->height - step->pops + argument, step->arguments[argument]);
        }
        if (step->kind == TA_IR_LOCAL_GET || step->kind == TA_IR_LOCAL_SET || step->kind == TA_IR_LOCAL_TEE) {
            if (step->index >= state->locals) { writer->failed = true; return; }
            uint32_t slot = ta_suspend_local_slot(state, step->index);
            if (slot == UINT32_MAX) {
                if (binding->selected.code.data == NULL || binding->selected.code.length == 0) { writer->failed = true; return; }
                ta_write(writer, binding->selected.code);
            } else {
                /* A saved local lives only in its traced slot, including between resumes.
                 * Use the plan's index and the declared raw lane, never the selected bytes. */
                uint8_t lane = ta_local_lane(state->function, step->index);
                if (step->kind != TA_IR_LOCAL_GET) ta_suspend_store(state, slot, lane);
                if (step->kind != TA_IR_LOCAL_SET) ta_suspend_load(state, slot, lane);
            }
        } else if ((step->kind == TA_IR_GLOBAL_GET || step->kind == TA_IR_GLOBAL_SET) &&
            step->index < state->module->global_count && state->module->global_offsets[step->index] != UINT32_MAX)
            ta_suspend_global(state, step);
        else {
            /* The selector already applied the ordinary import/definition fixups to this leaf. */
            if (binding->selected.code.data == NULL || binding->selected.code.length == 0) { writer->failed = true; return; }
            ta_write(writer, binding->selected.code);
        }
    }
    if (ordinary) {
        state->stack_count -= step->pops;
        if (step->result != TA_VOID)
            state->stack_lanes[state->stack_base + state->stack_count++] = ta_wasm_type(step->result);
    } else if (step->result != TA_VOID)
        ta_suspend_store(state, values + step->height - step->pops, step->result);
    /* The next step (even a leader) falls through: only actual transfers redispatch. */
}

bool ta_suspend_rewrite(const ta_shadow_module *module, const ta_function *function, ta_suspend_output *output)
{
    ta_arena *arena = output->output.arena;
    size_t mark = arena->used;
    const ta_frame_live *live = module->image->frame_liveness;
    while (live != NULL && (live->code.data != function->code.data || live->code.length != function->code.length))
        live = live->previous;
    /* Code identity is mandatory even for a conservative local layout. There is no byte decoder
     * or alternate control-flow analysis for a body without its exact machine plan. */
    if (live == NULL || live->pieces == NULL) return false;
    ta_suspend_state state = {.module = module, .function = function, .output = output,
        .locals = function->parameter_count + function->local_count};
    state.frame = state.locals;
    state.position = state.locals + 1;
    state.handler = state.locals + 2;
    state.handler_base = state.locals + 3;
    state.temporary = state.locals + 4;
    if (!ta_suspend_bind(&state, live, arena)) {
        arena->used = mark;
        return false;
    }
    /* Required bindings take scratch first: an optional compact-local map must not starve them. */
    ta_suspend_local_slots(&state, live, arena);
    if (state.saved_locals > TA_MAX_LOCALS - state.width) {
        arena->used = mark;
        return false;
    }
    state.width += state.saved_locals;
    state.arguments = state.width;
    uint32_t arguments = 0;
    for (uint32_t index = 0; index < state.count; ++index) {
        state.has_handlers |= state.bindings[index].step->handler != UINT32_MAX;
        if (!ta_suspend_call(&state, &state.bindings[index])) continue;
        state.call_out |= !ta_suspend_engine_tail(&state, &state.bindings[index]);
        uint32_t count = ta_suspend_call_count(&state, &state.bindings[index]);
        if (count > arguments) arguments = count;
    }
    if (arguments > TA_MAX_LOCALS - state.width) { arena->used = mark; return false; }
    output->width = state.width += arguments;
    ta_writer *writer = output->output.output;
    /* A saved entry's wide machine locals and runtime work are not ordinary fuel.
     * Keep its descendants saved until the next fully unwound engine boundary. */
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
    ta_suspend_constant(writer, 0);
    ta_globals_operation(writer, TA_OP_I32_STORE, module->pointer_offset + 4);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
    ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.frame);
    ta_suspend_pointer(&state, false);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, -1);
    ta_write_byte(writer, TA_OP_I32_NE);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
    ta_write_byte(writer, TA_OP_I32_EQZ);
    ta_write_byte(writer, TA_OP_I32_EQZ);
    ta_write_byte(writer, TA_OP_I32_AND);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    /* The selected frame width is known here. memory.copy preserves overlapping
     * saved and shadow frames without a helper call or scheduler transfer. */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.frame);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
    ta_suspend_constant(writer, 8 * state.width);
    ta_write_byte(writer, TA_OP_BULK_MEMORY);
    ta_write_unsigned(writer, TA_MEMORY_COPY);
    ta_write_unsigned(writer, 0);
    ta_write_unsigned(writer, 0);
    ta_suspend_constant(writer, 0);
    ta_index_instruction(writer, TA_OP_GLOBAL_SET, output->resume_global);
    ta_suspend_deliver(&state);
    ta_suspend_load(&state, TA_SUSPEND_POSITION, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.position);
    ta_write_byte(writer, TA_OP_ELSE);
    ta_suspend_constant(writer, 0);
    ta_index_instruction(writer, TA_OP_GLOBAL_SET, output->resume_global);
    /* Fresh entries clear even dead operand slots: the entire shadow frame is
     * conservatively traced. Write headers and live locals only after the fill. */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.frame);
    ta_suspend_constant(writer, 0);
    ta_suspend_constant(writer, 8 * state.width);
    ta_write_byte(writer, TA_OP_BULK_MEMORY);
    ta_write_unsigned(writer, TA_MEMORY_FILL);
    ta_write_unsigned(writer, 0);
    ta_suspend_header(&state, TA_SUSPEND_FUNCTION, output->function);
    ta_suspend_header(&state, TA_SUSPEND_WIDTH, state.width);
    ta_suspend_header(&state, TA_SUSPEND_HANDLER, UINT32_MAX);
    /* The argument scratch range belongs to the body, not to an individual call. A resume
     * restores the same header, including after engine-tail entry into this body. */
    ta_suspend_header(&state, TA_SUSPEND_ARGUMENTS, state.arguments);
    /* The clear supplied machine zero for nonparameters, including on tail reuse. */
    for (uint32_t local = 0; local < function->parameter_count; ++local) {
        uint32_t slot = ta_suspend_local_slot(&state, local);
        if (slot == UINT32_MAX) continue;
        ta_index_instruction(writer, TA_OP_LOCAL_GET, local);
        ta_suspend_store(&state, slot, ta_local_lane(function, local));
    }
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, 0);
    ta_suspend_request(&state, TA_SUSPEND_ENTER);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.temporary);
    ta_suspend_load(&state, TA_SUSPEND_COMPLETION, TA_BOOLEAN);
    ta_suspend_constant(writer, TA_SUSPEND_TAIL_ENTERED);
    ta_write_byte(writer, TA_OP_I32_NE);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.temporary);
    ta_suspend_result(&state);
    ta_write_byte(writer, TA_OP_END);
    /* A real tail transfer continues immediately, not as another scheduler turn. */
    ta_suspend_pointer(&state, false);
    ta_suspend_header(&state, TA_SUSPEND_COMPLETION, TA_SUSPEND_NORMAL);
    ta_write_byte(writer, TA_OP_END);
    ta_suspend_load(&state, TA_SUSPEND_HANDLER, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.handler);
    ta_suspend_load(&state, TA_SUSPEND_HANDLER_BASE, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.handler_base);
    /* Only basic-block leaders have states. A selected leaf falls through to its successor,
     * including across piece boundaries. A real transfer redispatches with an empty engine stack.
     * The outer handler uses the exact plan's catch edge, including after a resume. */
    ta_write_byte(writer, TA_OP_LOOP);
    ta_write_byte(writer, TA_VOID);
    ta_write_byte(writer, TA_OP_BLOCK);
    ta_write_byte(writer, TA_I64);
    ta_write_byte(writer, TA_OP_TRY_TABLE);
    ta_write_byte(writer, TA_VOID);
    ta_write_unsigned(writer, 1);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, 0);
    ta_write_unsigned(writer, 0);
    ta_suspend_load(&state, TA_SUSPEND_COMPLETION, TA_BOOLEAN);
    ta_suspend_constant(writer, TA_SUSPEND_THROWN);
    ta_write_byte(writer, TA_OP_I32_EQ);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_suspend_header(&state, TA_SUSPEND_COMPLETION, TA_SUSPEND_NORMAL);
    ta_suspend_load(&state, TA_SUSPEND_INPUT, TA_I64);
    ta_index_instruction(writer, TA_OP_THROW, 0);
    ta_write_byte(writer, TA_OP_END);
    if (state.call_out) {
        ta_write_byte(writer, TA_OP_BLOCK);
        ta_write_byte(writer, TA_BOOLEAN); /* Shared call-out's operation. */
    }
    for (uint32_t index = 0; index < state.states; ++index) {
        ta_write_byte(writer, TA_OP_BLOCK);
        ta_write_byte(writer, TA_VOID);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.position);
    ta_write_byte(writer, TA_OP_BR_TABLE);
    ta_write_unsigned(writer, state.states);
    for (uint32_t index = 0; index < state.states; ++index) ta_write_unsigned(writer, index);
    ta_write_unsigned(writer, state.states - 1);
    uint32_t depth = 0;
    for (uint32_t index = 0; index < state.count; ++index) {
        const ta_suspend_binding *binding = &state.bindings[index];
        if (binding->state != UINT32_MAX || (index != 0 &&
            (binding->step->handler != state.bindings[index - 1].step->handler ||
             binding->step->handler_base != state.bindings[index - 1].step->handler_base)))
            ta_suspend_flush(&state);
        if (binding->state != UINT32_MAX) {
            ta_write_byte(writer, TA_OP_END);
            depth = state.states - binding->state + 1 + state.call_out;
        }
        ta_suspend_step(&state, index, depth);
    }
    ta_suspend_flush(&state);
    ta_write_byte(writer, TA_OP_END); /* The implicit-return state's dispatch label. */
    ta_suspend_return(&state, function->result_type != TA_VOID);
    if (state.call_out) {
        ta_write_byte(writer, TA_OP_END); /* Shared call-out's operation. */
        ta_suspend_call_out(&state);
    }
    ta_write_byte(writer, TA_OP_END);
    ta_write_byte(writer, TA_OP_UNREACHABLE);
    ta_write_byte(writer, TA_OP_END);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.temporary);
    /* A callee's throw bypassed its shadow-frame epilogue. The handler owns this frame again. */
    ta_suspend_pointer(&state, false);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.handler);
    ta_suspend_constant(writer, UINT32_MAX);
    ta_write_byte(writer, TA_OP_I32_EQ);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    ta_suspend_pointer(&state, true);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.temporary);
    ta_index_instruction(writer, TA_OP_THROW, 0);
    ta_write_byte(writer, TA_OP_END);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.handler_base);
    ta_suspend_constant(writer, 8);
    ta_write_byte(writer, TA_OP_I32_MUL);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.temporary);
    ta_globals_operation(writer, TA_OP_I64_STORE, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.handler);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.position);
    ta_index_instruction(writer, TA_OP_BR, 0);
    ta_write_byte(writer, TA_OP_END);
    ta_write_byte(writer, TA_OP_UNREACHABLE);
    ta_write_byte(writer, TA_OP_END);
    arena->used = mark;
    output->output.rewritten = true;
    return !writer->failed;
}
