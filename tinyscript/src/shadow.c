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
#include "shadow.h"
#include "suspend.h"

typedef struct {
    const uint8_t *data;
    size_t length, position;
    bool failed;
} ta_code_input;

static uint8_t ta_code_byte(ta_code_input *input)
{
    if (input->position >= input->length) {
        input->failed = true;
        return 0;
    }
    return input->data[input->position++];
}

static uint32_t ta_code_unsigned(ta_code_input *input)
{
    uint32_t value = 0;
    for (uint32_t shift = 0; shift < 35; shift += 7) {
        uint8_t byte = ta_code_byte(input);
        if (input->failed) return 0;
        value |= (uint32_t)(byte & 127) << shift;
        if ((byte & 128) == 0) return value;
    }
    input->failed = true;
    return 0;
}

static void ta_code_skip_number(ta_code_input *input)
{
    while (!input->failed && (ta_code_byte(input) & 128) != 0) {}
}

static void ta_code_skip(ta_code_input *input, size_t count)
{
    if (input->length - input->position < count) input->failed = true;
    else input->position += count;
}

/* One instruction: its opcode, the index it names (a call's function or type, a local, a global, a
 * branch's depth), its block type, and where it starts and ends in the code. */
typedef struct {
    uint8_t opcode, block;
    uint32_t index; /* A br_table's: its deepest label. */
    size_t start, end;
} ta_code_instruction;

static bool ta_lane(uint8_t type)
{
    return type == TA_I64 || type == TA_BOOLEAN || type == TA_NUMBER || type == TA_F32;
}

static bool ta_code_next(ta_code_input *input, ta_code_instruction *op)
{
    op->start = input->position;
    op->opcode = ta_code_byte(input);
    op->index = 0;
    op->block = TA_VOID;
    switch (ta_instructions[op->opcode].operand) {
        case TA_NONE: break;
        case TA_INDEX: op->index = ta_code_unsigned(input); break;
        case TA_SIGNED: case TA_SIGNED64: ta_code_skip_number(input); break;
        case TA_SINGLE: ta_code_skip(input, 4); break;
        case TA_DOUBLE: ta_code_skip(input, 8); break;
        case TA_BLOCK:
            op->block = ta_code_byte(input);
            if (op->block != TA_VOID && !ta_lane(op->block)) input->failed = true; /* Multi-value types: none emitted. */
            break;
        case TA_MEMORY:
            ta_code_unsigned(input);
            op->index = ta_code_unsigned(input);
            break;
        case TA_INDIRECT:
            op->index = ta_code_unsigned(input);
            ta_code_unsigned(input);
            break;
        case TA_HANDLERS: {
            op->block = ta_code_byte(input);
            if (op->block != TA_VOID && !ta_lane(op->block)) input->failed = true;
            uint32_t count = ta_code_unsigned(input);
            for (uint32_t i = 0; i < count && !input->failed; ++i) {
                uint8_t kind = ta_code_byte(input);
                if (kind == 0 || kind == 1) ta_code_unsigned(input);
                ta_code_unsigned(input);
            }
            break;
        }
        case TA_LABELS: {
            uint32_t count = ta_code_unsigned(input);
            for (uint32_t i = 0; i <= count && !input->failed; ++i) {
                uint32_t label = ta_code_unsigned(input);
                if (label > op->index) op->index = label;
            }
            break;
        }
        default: input->failed = true; break;
    }
    if (op->opcode == TA_OP_MEMORY_SIZE || op->opcode == TA_OP_MEMORY_GROW) ta_code_byte(input);
    op->end = input->position;
    return !input->failed;
}

bool ta_shadow_calls_of(const ta_shadow_module *module, const ta_function *function, ta_shadow_calls *calls)
{
    uint32_t imports = module->image->import_count;
    ta_code_input input = {function->code.data, function->code.length, 0, false};
    calls->calls_runtime = false;
    calls->callee_count = 0;
    while (input.position < input.length) {
        ta_code_instruction op;
        if (!ta_code_next(&input, &op)) return false;
        if (op.opcode == TA_OP_CALL_INDIRECT || (op.opcode == TA_OP_CALL && op.index < imports)) calls->calls_runtime = true;
        else if (op.opcode == TA_OP_CALL) {
            if (calls->callee_count == calls->callee_capacity) return false;
            calls->callees[calls->callee_count++] = op.index - imports;
        }
    }
    return true;
}

/* -- The operand stack's lanes, instruction by instruction ------------------------------------- */

typedef struct { uint8_t lane; bool written; size_t producer; } ta_shadow_value;
/* A block a catch of a try_table branches to is a landing: the pointer is set again after its end. */
typedef struct { uint8_t result; uint32_t base; bool unreachable, landing; } ta_shadow_block;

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
typedef struct { uint32_t frame, wide, narrow, real; } ta_shadow_locals;

typedef struct {
    const ta_shadow_module *module;
    const ta_function *function;
    ta_shadow_locals locals;
    ta_shadow_value *values;
    ta_shadow_block *blocks;
    ta_shadow_insertion *insertions;
    uint32_t *local_slots; /* Each local's slot, UINT32_MAX for one that holds no reference. */
    uint32_t value_count, value_capacity, block_count, block_capacity;
    uint32_t insertion_count, insertion_capacity;
    uint32_t reference_locals, spilled_depth;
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

static ta_shadow_block *ta_current_block(ta_shadow_state *state)
{
    return &state->blocks[state->block_count - 1];
}

static void ta_push_lane(ta_shadow_state *state, uint8_t lane, size_t producer)
{
    if (ta_current_block(state)->unreachable || lane == TA_VOID) return;
    if (state->value_count == state->value_capacity) {
        state->failed = true;
        return;
    }
    state->values[state->value_count++] = (ta_shadow_value){lane, false, producer};
}

static void ta_pop_lanes(ta_shadow_state *state, uint32_t count)
{
    ta_shadow_block *block = ta_current_block(state);
    if (block->unreachable) return;
    if (state->value_count < block->base + count) {
        state->failed = true;
        return;
    }
    state->value_count -= count;
}

static void ta_insert(ta_shadow_state *state, ta_shadow_insertion insertion)
{
    if (state->insertion_count == state->insertion_capacity) {
        state->failed = true;
        return;
    }
    state->insertions[state->insertion_count++] = insertion;
}

/* A call of operands operands that may collect: each reference lane below them is written to its
 * depth's slot as it is pushed, and the function gets a frame. */
static void ta_collecting_call(ta_shadow_state *state, uint32_t operands)
{
    if (ta_current_block(state)->unreachable) return;
    if (state->value_count < operands) {
        state->failed = true;
        return;
    }
    uint32_t below = state->value_count - operands;
    for (uint32_t depth = 0; depth < below; ++depth) {
        ta_shadow_value *value = &state->values[depth];
        if (value->written || (value->lane != TA_I64 && value->lane != TA_BOOLEAN)) continue;
        value->written = true;
        if (depth + 1 > state->spilled_depth) state->spilled_depth = depth + 1;
        ta_insert(state, (ta_shadow_insertion){value->producer, depth, TA_SHADOW_VALUE, value->lane, 0});
    }
    state->collects = true;
}

static void ta_unreachable_rest(ta_shadow_state *state)
{
    ta_shadow_block *block = ta_current_block(state);
    state->value_count = block->base;
    block->unreachable = true;
}

/* An operation's lanes: what it pops, then what it pushes (the MVP's numeric instructions by their
 * ranges of opcodes). */
typedef struct { uint8_t pop, pops, push; } ta_numeric_effect;

static bool ta_numeric(uint8_t opcode, ta_numeric_effect *effect)
{
    static const struct { uint8_t first, last; ta_numeric_effect effect; } ranges[] = {
        {TA_OP_I32_EQZ, TA_OP_I32_EQZ, {TA_BOOLEAN, 1, TA_BOOLEAN}},
        {TA_OP_I32_EQ, TA_OP_I32_GE_U, {TA_BOOLEAN, 2, TA_BOOLEAN}},
        {TA_OP_I64_EQZ, TA_OP_I64_EQZ, {TA_I64, 1, TA_BOOLEAN}},
        {TA_OP_I64_EQ, TA_OP_I64_GE_U, {TA_I64, 2, TA_BOOLEAN}},
        {TA_OP_F32_EQ, TA_OP_F32_GE, {TA_F32, 2, TA_BOOLEAN}},
        {TA_OP_F64_EQ, TA_OP_F64_GE, {TA_NUMBER, 2, TA_BOOLEAN}},
        {TA_OP_I32_CLZ, TA_OP_I32_POPCNT, {TA_BOOLEAN, 1, TA_BOOLEAN}},
        {TA_OP_I32_ADD, TA_OP_I32_ROTR, {TA_BOOLEAN, 2, TA_BOOLEAN}},
        {TA_OP_I64_CLZ, TA_OP_I64_POPCNT, {TA_I64, 1, TA_I64}},
        {TA_OP_I64_ADD, TA_OP_I64_ROTR, {TA_I64, 2, TA_I64}},
        {TA_OP_F32_ABS, TA_OP_F32_SQRT, {TA_F32, 1, TA_F32}},
        {TA_OP_F32_ADD, TA_OP_F32_COPYSIGN, {TA_F32, 2, TA_F32}},
        {TA_OP_F64_ABS, TA_OP_F64_SQRT, {TA_NUMBER, 1, TA_NUMBER}},
        {TA_OP_F64_ADD, TA_OP_F64_COPYSIGN, {TA_NUMBER, 2, TA_NUMBER}},
        {TA_OP_I32_WRAP_I64, TA_OP_I32_WRAP_I64, {TA_I64, 1, TA_BOOLEAN}},
        {TA_OP_I32_TRUNC_F32_S, TA_OP_I32_TRUNC_F32_U, {TA_F32, 1, TA_BOOLEAN}},
        {TA_OP_I32_TRUNC_F64_S, TA_OP_I32_TRUNC_F64_U, {TA_NUMBER, 1, TA_BOOLEAN}},
        {TA_OP_I64_EXTEND_I32_S, TA_OP_I64_EXTEND_I32_U, {TA_BOOLEAN, 1, TA_I64}},
        {TA_OP_I64_TRUNC_F32_S, TA_OP_I64_TRUNC_F32_U, {TA_F32, 1, TA_I64}},
        {TA_OP_I64_TRUNC_F64_S, TA_OP_I64_TRUNC_F64_U, {TA_NUMBER, 1, TA_I64}},
        {TA_OP_F32_CONVERT_I32_S, TA_OP_F32_CONVERT_I32_U, {TA_BOOLEAN, 1, TA_F32}},
        {TA_OP_F32_CONVERT_I64_S, TA_OP_F32_CONVERT_I64_U, {TA_I64, 1, TA_F32}},
        {TA_OP_F32_DEMOTE_F64, TA_OP_F32_DEMOTE_F64, {TA_NUMBER, 1, TA_F32}},
        {TA_OP_F64_CONVERT_I32_S, TA_OP_F64_CONVERT_I32_U, {TA_BOOLEAN, 1, TA_NUMBER}},
        {TA_OP_F64_CONVERT_I64_S, TA_OP_F64_CONVERT_I64_U, {TA_I64, 1, TA_NUMBER}},
        {TA_OP_F64_PROMOTE_F32, TA_OP_F64_PROMOTE_F32, {TA_F32, 1, TA_NUMBER}},
        {TA_OP_I32_REINTERPRET_F32, TA_OP_I32_REINTERPRET_F32, {TA_F32, 1, TA_BOOLEAN}},
        {TA_OP_I64_REINTERPRET_F64, TA_OP_I64_REINTERPRET_F64, {TA_NUMBER, 1, TA_I64}},
        {TA_OP_F32_REINTERPRET_I32, TA_OP_F32_REINTERPRET_I32, {TA_BOOLEAN, 1, TA_F32}},
        {TA_OP_F64_REINTERPRET_I64, TA_OP_F64_REINTERPRET_I64, {TA_I64, 1, TA_NUMBER}},
        {TA_OP_I32_EXTEND8_S, TA_OP_I32_EXTEND16_S, {TA_BOOLEAN, 1, TA_BOOLEAN}},
        {TA_OP_I64_EXTEND8_S, TA_OP_I64_EXTEND32_S, {TA_I64, 1, TA_I64}},
    };
    for (size_t i = 0; i < sizeof ranges / sizeof ranges[0]; ++i) {
        if (opcode >= ranges[i].first && opcode <= ranges[i].last) {
            *effect = ranges[i].effect;
            return true;
        }
    }
    return false;
}

/* The lane a load pushes, from i32.load (0x28) to i64.load32_u (0x35). */
static uint8_t ta_load_lane(uint8_t opcode)
{
    if (opcode == TA_OP_I64_LOAD || (opcode >= TA_OP_I64_LOAD8_S && opcode <= TA_OP_I64_LOAD32_U)) return TA_I64;
    if (opcode == TA_OP_F32_LOAD) return TA_F32;
    if (opcode == TA_OP_F64_LOAD) return TA_NUMBER;
    return TA_BOOLEAN;
}

/* A call's callee: its type, and whether it may collect. */
typedef struct { ta_shadow_signature signature; bool collects; } ta_shadow_callee;

/* Marks the blocks a try_table's catches branch to (their labels count from outside the try_table).
 * A catch to the function's own label would return without the pointer's reset: none is emitted. */
static void ta_mark_landings(ta_shadow_state *state, const ta_code_instruction *op)
{
    ta_code_input input = {state->function->code.data, op->end, op->start + 1, false};
    ta_code_byte(&input);
    uint32_t count = ta_code_unsigned(&input);
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        uint8_t kind = ta_code_byte(&input);
        if (kind == 0 || kind == 1) ta_code_unsigned(&input);
        uint32_t label = ta_code_unsigned(&input);
        if (label + 1 >= state->block_count) state->failed = true;
        else {
            state->blocks[state->block_count - 1 - label].landing = true;
            state->lands = true;
        }
    }
    if (input.failed) state->failed = true;
}

/* Whether the instruction is a call that may collect. */
static bool ta_collecting(const ta_shadow_module *module, const ta_code_instruction *op)
{
    uint32_t imports = module->image->import_count;
    if (op->opcode == TA_OP_CALL_INDIRECT) return true;
    return op->opcode == TA_OP_CALL && (op->index < imports || module->may_collect[op->index - imports]);
}

/* The locals a collection can find live: those read after a call that may collect, or in a loop
 * with such a call (where the next iteration reads them after it). A local only passed to a call
 * is on the run loop's stack during it. One decode marks the loops with such a call (by their
 * order), another the locals read after one or inside a marked loop. Each such local gets the
 * next slot in state->local_slots (UINT32_MAX for the others); returns how many, or UINT32_MAX when
 * the code does not decode. */
static uint32_t ta_live_locals(const ta_shadow_state *state, ta_arena *arena)
{
    const ta_shadow_module *module = state->module;
    const ta_function *function = state->function;
    uint32_t *slots = state->local_slots;
    ta_bytes code = function->code;
    uint32_t locals = function->parameter_count + function->local_count, capacity = (uint32_t)code.length + 1;
    bool *marked = ta_allocate(arena, capacity, 1);
    uint32_t *open = ta_allocate(arena, capacity * sizeof *open, _Alignof(uint32_t));
    if (!marked || !open) return UINT32_MAX;
    ta_zero(marked, capacity);
    for (uint32_t local = 0; local < locals; ++local) slots[local] = UINT32_MAX;
    /* open: the block stack, each block's loop ordinal (UINT32_MAX for another block). */
    uint32_t loops = 0, depth = 0;
    ta_code_input input = {code.data, code.length, 0, false};
    while (input.position < input.length) {
        ta_code_instruction op;
        if (!ta_code_next(&input, &op) || depth == capacity) return UINT32_MAX;
        if (op.opcode == TA_OP_BLOCK || op.opcode == TA_OP_IF || op.opcode == TA_OP_TRY_TABLE) open[depth++] = UINT32_MAX;
        else if (op.opcode == TA_OP_LOOP) open[depth++] = loops++;
        else if (op.opcode == TA_OP_END && depth > 0) --depth;
        else if (ta_collecting(module, &op))
            for (uint32_t i = 0; i < depth; ++i)
                if (open[i] != UINT32_MAX) marked[open[i]] = true;
    }
    bool called = false;
    uint32_t marked_open = 0, count = 0;
    loops = depth = 0;
    input = (ta_code_input){code.data, code.length, 0, false};
    while (input.position < input.length) {
        ta_code_instruction op;
        if (!ta_code_next(&input, &op)) return UINT32_MAX;
        if (op.opcode == TA_OP_BLOCK || op.opcode == TA_OP_IF || op.opcode == TA_OP_TRY_TABLE) open[depth++] = UINT32_MAX;
        else if (op.opcode == TA_OP_LOOP) {
            marked_open += marked[loops];
            open[depth++] = loops++;
        } else if (op.opcode == TA_OP_END && depth > 0) {
            uint32_t loop = open[--depth];
            if (loop != UINT32_MAX) marked_open -= marked[loop];
        } else if (ta_collecting(module, &op)) called = true;
        else if (op.opcode == TA_OP_LOCAL_GET && op.index < locals && slots[op.index] == UINT32_MAX && (called || marked_open) &&
                 ta_reference_local(function, op.index))
            slots[op.index] = count++;
    }
    return count;
}

static void ta_call(ta_shadow_state *state, const ta_code_instruction *op, ta_shadow_callee callee)
{
    uint32_t operands = callee.signature.count + (op->opcode == TA_OP_CALL_INDIRECT ? 1u : 0u);
    if (callee.collects) ta_collecting_call(state, operands);
    ta_pop_lanes(state, operands);
    ta_push_lane(state, callee.signature.result, op->end);
}

static void ta_step(ta_shadow_state *state, const ta_code_instruction *op)
{
    const ta_shadow_module *module = state->module;
    const ta_function *function = state->function;
    uint8_t opcode = op->opcode;
    ta_numeric_effect effect;
    if (ta_numeric(opcode, &effect)) {
        ta_pop_lanes(state, effect.pops);
        ta_push_lane(state, effect.push, op->end);
        return;
    }
    if (opcode >= TA_OP_I32_LOAD && opcode <= TA_OP_I64_LOAD32_U) {
        ta_pop_lanes(state, 1);
        ta_push_lane(state, ta_load_lane(opcode), op->end);
        return;
    }
    if (opcode >= TA_OP_I32_STORE && opcode <= TA_OP_I64_STORE32) {
        ta_pop_lanes(state, 2);
        return;
    }
    switch (opcode) {
        case TA_OP_RETURN: case TA_OP_BR:
            /* A branch to the function's own label returns too. */
            if (opcode == TA_OP_RETURN || op->index + 1 == state->block_count) ta_insert(state, (ta_shadow_insertion){op->start, 0, TA_SHADOW_LEAVE, 0, 0});
            ta_unreachable_rest(state);
            return;
        case TA_OP_UNREACHABLE: case TA_OP_BR_TABLE: case TA_OP_THROW:
            /* Returns the pass does not place its pointer's reset before: none are emitted. */
            if (opcode == TA_OP_BR_TABLE && op->index + 1 >= state->block_count) state->failed = true;
            ta_unreachable_rest(state);
            return;
        case TA_OP_BLOCK: case TA_OP_LOOP: case TA_OP_IF: case TA_OP_TRY_TABLE: {
            if (opcode == TA_OP_IF) ta_pop_lanes(state, 1);
            if (state->block_count == state->block_capacity) {
                state->failed = true;
                return;
            }
            if (opcode == TA_OP_TRY_TABLE) ta_mark_landings(state, op);
            bool unreachable = ta_current_block(state)->unreachable;
            state->blocks[state->block_count++] = (ta_shadow_block){op->block, state->value_count, unreachable, false};
            return;
        }
        case TA_OP_ELSE: {
            ta_shadow_block *block = ta_current_block(state);
            state->value_count = block->base;
            block->unreachable = state->block_count > 1 && state->blocks[state->block_count - 2].unreachable;
            return;
        }
        case TA_OP_END: {
            ta_shadow_block block = *ta_current_block(state);
            state->value_count = block.base;
            if (state->block_count == 1) { /* The function's end. */
                ta_insert(state, (ta_shadow_insertion){op->start, 0, TA_SHADOW_LEAVE, 0, 0});
                return;
            }
            --state->block_count;
            if (block.landing) ta_insert(state, (ta_shadow_insertion){op->end, 0, TA_SHADOW_LAND, 0, 0});
            ta_push_lane(state, block.result, op->end);
            return;
        }
        case TA_OP_BR_IF:
            if (op->index + 1 >= state->block_count) state->failed = true;
            ta_pop_lanes(state, 1);
            return;
        case TA_OP_DROP: ta_pop_lanes(state, 1); return;
        case TA_OP_LOCAL_GET: ta_push_lane(state, ta_local_lane(function, op->index), op->end); return;
        case TA_OP_LOCAL_SET: case TA_OP_LOCAL_TEE: {
            bool reachable = !ta_current_block(state)->unreachable;
            ta_pop_lanes(state, 1);
            if (opcode == TA_OP_LOCAL_TEE) ta_push_lane(state, ta_local_lane(function, op->index), op->end);
            if (reachable && op->index < function->parameter_count + function->local_count &&
                state->local_slots[op->index] != UINT32_MAX)
                ta_insert(state, (ta_shadow_insertion){op->end, op->index, TA_SHADOW_LOCAL, ta_local_lane(function, op->index), 0});
            return;
        }
        case TA_OP_GLOBAL_GET: case TA_OP_GLOBAL_SET: {
            bool writable;
            uint8_t lane = ta_global_lane(module->image, op->index, &writable);
            if (opcode == TA_OP_GLOBAL_GET) ta_push_lane(state, lane, op->end);
            else ta_pop_lanes(state, 1);
            /* A mutable global lives in the realm's globals (unreachable code's too, which then
             * refers to the module's global no more). */
            if (op->index < module->global_count && module->global_offsets[op->index] != UINT32_MAX) {
                ta_insert(state, (ta_shadow_insertion){op->start, module->global_offsets[op->index],
                    opcode == TA_OP_GLOBAL_GET ? TA_SHADOW_READ : TA_SHADOW_WRITE, lane, (uint32_t)(op->end - op->start)});
                state->globals = true;
            }
            return;
        }
        case TA_OP_MEMORY_SIZE: ta_push_lane(state, TA_BOOLEAN, op->end); return;
        case TA_OP_MEMORY_GROW: ta_pop_lanes(state, 1); ta_push_lane(state, TA_BOOLEAN, op->end); return;
        case TA_OP_I32_CONST: ta_push_lane(state, TA_BOOLEAN, op->end); return;
        case TA_OP_I64_CONST: ta_push_lane(state, TA_I64, op->end); return;
        case TA_OP_F32_CONST: ta_push_lane(state, TA_F32, op->end); return;
        case TA_OP_F64_CONST: ta_push_lane(state, TA_NUMBER, op->end); return;
        case TA_OP_CALL: {
            ta_shadow_signature signature;
            if (!module->call_type(module, op->index, &signature)) break;
            ta_call(state, op, (ta_shadow_callee){signature, ta_collecting(module, op)});
            return;
        }
        case TA_OP_CALL_INDIRECT: {
            ta_shadow_signature signature;
            if (!module->indirect_type(module, op->index, &signature)) break;
            ta_call(state, op, (ta_shadow_callee){signature, true});
            return;
        }
        default: break;
    }
    state->failed = true;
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

bool ta_shadow_rewrite(const ta_shadow_module *module, const ta_function *function, ta_shadow_output *output)
{
    output->rewritten = false;
    ta_arena *arena = output->arena;
    size_t mark = arena->used;
    ta_bytes code = function->code;
    uint32_t capacity = code.length < UINT32_MAX / 2 ? (uint32_t)code.length + 1 : UINT32_MAX / 2;
    ta_shadow_state state = {.module = module, .function = function, .value_capacity = capacity, .block_capacity = capacity,
                             .insertion_capacity = 2 * capacity};
    state.values = ta_allocate(arena, capacity * sizeof *state.values, _Alignof(ta_shadow_value));
    state.blocks = ta_allocate(arena, capacity * sizeof *state.blocks, _Alignof(ta_shadow_block));
    state.insertions = ta_allocate(arena, 2u * capacity * sizeof *state.insertions, _Alignof(ta_shadow_insertion));
    ta_shadow_insertion *scratch = ta_allocate(arena, 2u * capacity * sizeof *scratch, _Alignof(ta_shadow_insertion));
    uint32_t locals = function->parameter_count + function->local_count;
    state.local_slots = ta_allocate(arena, (locals + 1) * sizeof *state.local_slots, _Alignof(uint32_t));
    if (!state.values || !state.blocks || !state.insertions || !scratch || !state.local_slots) return false;
    state.reference_locals = ta_live_locals(&state, arena);
    if (state.reference_locals == UINT32_MAX) {
        arena->used = mark;
        return false;
    }
    state.blocks[state.block_count++] = (ta_shadow_block){function->result_type == TA_VOID ? TA_VOID : ta_wasm_type(function->result_type), 0, false, false};
    ta_code_input input = {code.data, code.length, 0, false};
    while (input.position < input.length && !state.failed) {
        ta_code_instruction op;
        if (!ta_code_next(&input, &op)) state.failed = true;
        else ta_step(&state, &op);
    }
    /* A frame only for a function with a collecting call and something to keep, or a catch. */
    bool framed = state.collects && (state.reference_locals + state.spilled_depth != 0 || state.lands);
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
    state.locals = (ta_shadow_locals){locals, locals + 1, locals + 2, locals + 3};
    ta_writer *writer = output->output;
    if (framed) {
        /* The frame starts at the pointer on entry, which moves to its end until the function returns. */
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
        ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, state.locals.frame);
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
    ta_write(writer, (ta_bytes){code.data + copied, code.length - copied});
    arena->used = mark;
    output->rewritten = true;
    return !writer->failed;
}

/* -- Compiled suspension states --------------------------------------------------------------- */

typedef struct ta_suspend_instruction ta_suspend_instruction;
struct ta_suspend_instruction {
    ta_code_instruction code;
    uint32_t target, alternate, base, height, handler, handler_base;
    uint32_t pops, resume_slot;
    uint8_t result;
    bool reachable;
    uint8_t *arguments;
    uint32_t branch_count;
    ta_suspend_instruction *branches;
};

typedef struct {
    const ta_shadow_module *module;
    const ta_function *function;
    ta_suspend_output *output;
    ta_suspend_instruction *instructions;
    uint32_t count, width, locals, frame, position, handler, handler_base, temporary;
    uint32_t saved_locals;
    uint32_t *local_slots; /* NULL: conservative identity mapping; UINT32_MAX: engine-only local. */
} ta_suspend_state;

static uint32_t ta_suspend_local_slot(const ta_suspend_state *state, uint32_t local)
{
    return state->local_slots == NULL ? TA_SUSPEND_HEADER + local : state->local_slots[local];
}

static void ta_suspend_local_slots(ta_suspend_state *state, ta_arena *arena)
{
    const ta_frame_live *live = state->module->image->frame_liveness;
    while (live != NULL && live->code.data != state->function->code.data) live = live->previous;
    state->saved_locals = state->locals;
    if (live == NULL || live->count != state->locals || live->code.length != state->function->code.length) return;
    uint32_t *slots = ta_allocate(arena, (state->locals + 1) * sizeof *slots, _Alignof(uint32_t));
    if (slots == NULL) return;
    state->saved_locals = 0;
    state->local_slots = slots;
    for (uint32_t local = 0; local < state->locals; ++local)
        slots[local] = live->locals[local] ? TA_SUSPEND_HEADER + state->saved_locals++ : UINT32_MAX;
}

static void ta_suspend_constant(ta_writer *writer, uint32_t value)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)value);
}

static void ta_suspend_load(ta_suspend_state *state, uint32_t slot, uint8_t lane)
{
    ta_writer *writer = state->output->output.output;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_globals_operation(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD : lane == TA_BOOLEAN ? TA_OP_I32_LOAD : TA_OP_I64_LOAD, 8 * slot);
}

/* A value on the engine's operand stack into a traced frame slot, preserving its raw lane. */
static void ta_suspend_store(ta_suspend_state *state, uint32_t slot, uint8_t lane)
{
    ta_writer *writer = state->output->output.output;
    if (lane == TA_NUMBER) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
    if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
    ta_globals_operation(writer, TA_OP_I64_STORE, 8 * slot);
}

static void ta_suspend_header(ta_suspend_state *state, uint32_t slot, uint32_t value)
{
    ta_suspend_constant(state->output->output.output, value);
    ta_suspend_store(state, slot, TA_BOOLEAN);
}

static uint32_t ta_suspend_intrinsic(const ta_shadow_module *module, const ta_code_instruction *op)
{
    if (op->opcode != TA_OP_CALL || op->index >= module->image->import_count) return UINT32_MAX;
    return module->image->imports[op->index];
}

static bool ta_suspend_operation(uint32_t intrinsic)
{
    return intrinsic == TA_INTRINSIC_GENERATOR_START || intrinsic == TA_INTRINSIC_ASYNC_START ||
        intrinsic == TA_INTRINSIC_GENERATOR_YIELD || intrinsic == TA_INTRINSIC_GENERATOR_DELEGATE ||
        intrinsic == TA_INTRINSIC_GENERATOR_RETURN;
}

/* Stack signatures are the same ones the ordinary root pass checks. The continuation pass makes
 * the operand stack explicit as well as the locals, so even a partially evaluated expression has
 * exactly one evaluation before a suspension. */
static bool ta_suspend_effect(ta_suspend_state *state, ta_suspend_instruction *instruction)
{
    const ta_code_instruction *op = &instruction->code;
    uint8_t opcode = op->opcode;
    ta_numeric_effect effect;
    ta_shadow_signature signature;
    if (ta_numeric(opcode, &effect)) {
        instruction->pops = effect.pops;
        instruction->result = effect.push;
    } else if (opcode == TA_OP_CALL || opcode == TA_OP_CALL_INDIRECT) {
        bool ok = opcode == TA_OP_CALL ? state->module->call_type(state->module, op->index, &signature) :
            state->module->indirect_type(state->module, op->index, &signature);
        if (!ok) return false;
        instruction->pops = signature.count + (opcode == TA_OP_CALL_INDIRECT);
        instruction->result = signature.result;
    } else if (opcode >= TA_OP_I32_LOAD && opcode <= TA_OP_I64_LOAD32_U) {
        instruction->pops = 1;
        instruction->result = ta_load_lane(opcode);
    } else if (opcode >= TA_OP_I32_STORE && opcode <= TA_OP_I64_STORE32) instruction->pops = 2;
    else switch (opcode) {
        case TA_OP_LOCAL_GET: instruction->result = ta_local_lane(state->function, op->index); break;
        case TA_OP_GLOBAL_GET: {
            bool writable;
            instruction->result = ta_global_lane(state->module->image, op->index, &writable);
            break;
        }
        case TA_OP_LOCAL_TEE:
            instruction->result = ta_local_lane(state->function, op->index);
            instruction->pops = 1;
            break;
        case TA_OP_LOCAL_SET: case TA_OP_GLOBAL_SET: case TA_OP_DROP: case TA_OP_IF:
        case TA_OP_BR_IF: case TA_OP_BR_TABLE: case TA_OP_THROW: instruction->pops = 1; break;
        case TA_OP_I32_CONST: case TA_OP_MEMORY_SIZE: instruction->result = TA_BOOLEAN; break;
        case TA_OP_I64_CONST: instruction->result = TA_I64; break;
        case TA_OP_F64_CONST: instruction->result = TA_NUMBER; break;
        case TA_OP_MEMORY_GROW: instruction->pops = 1; instruction->result = TA_BOOLEAN; break;
        case TA_OP_RETURN: case TA_OP_END: case TA_OP_ELSE: case TA_OP_BLOCK: case TA_OP_LOOP:
        case TA_OP_TRY_TABLE: case TA_OP_BR: case TA_OP_UNREACHABLE: break;
        default: return false;
    }
    return true;
}

static bool ta_suspend_analyze(ta_suspend_state *state, ta_arena *arena)
{
    const ta_function *function = state->function;
    uint32_t capacity = (uint32_t)function->code.length + 1;
    state->instructions = ta_allocate(arena, capacity * sizeof *state->instructions, _Alignof(ta_suspend_instruction));
    uint32_t *open = ta_allocate(arena, capacity * sizeof *open, _Alignof(uint32_t));
    uint32_t *handlers = ta_allocate(arena, capacity * sizeof *handlers, _Alignof(uint32_t));
    ta_shadow_state analysis = {.module = state->module, .function = function,
        .value_capacity = capacity, .block_capacity = capacity, .insertion_capacity = 2 * capacity};
    analysis.values = ta_allocate(arena, capacity * sizeof *analysis.values, _Alignof(ta_shadow_value));
    analysis.blocks = ta_allocate(arena, capacity * sizeof *analysis.blocks, _Alignof(ta_shadow_block));
    analysis.insertions = ta_allocate(arena, 2u * capacity * sizeof *analysis.insertions, _Alignof(ta_shadow_insertion));
    analysis.local_slots = ta_allocate(arena, (state->locals + 1) * sizeof *analysis.local_slots, _Alignof(uint32_t));
    if (!state->instructions || !open || !handlers || !analysis.values || !analysis.blocks || !analysis.insertions || !analysis.local_slots)
        return false;
    for (uint32_t i = 0; i <= state->locals; ++i) analysis.local_slots[i] = UINT32_MAX;
    analysis.blocks[analysis.block_count++] = (ta_shadow_block){ta_wasm_type(function->result_type), 0, false, false};
    uint32_t depth = 0, active_handler = UINT32_MAX, maximum = 0;
    ta_code_input input = {function->code.data, function->code.length, 0, false};
    while (input.position < input.length && !analysis.failed) {
        uint32_t index = state->count++;
        ta_suspend_instruction *instruction = &state->instructions[index];
        *instruction = (ta_suspend_instruction){.target = UINT32_MAX, .alternate = UINT32_MAX,
            .handler = active_handler, .result = TA_VOID, .resume_slot = UINT32_MAX};
        if (!ta_code_next(&input, &instruction->code) || !ta_suspend_effect(state, instruction)) return false;
        ta_code_instruction *op = &instruction->code;
        instruction->height = analysis.value_count;
        instruction->reachable = !ta_current_block(&analysis)->unreachable;
        if (instruction->reachable && instruction->pops) {
            if (instruction->pops > analysis.value_count) return false;
            instruction->arguments = ta_allocate(arena, instruction->pops, 1);
            if (!instruction->arguments) return false;
            for (uint32_t i = 0; i < instruction->pops; ++i)
                instruction->arguments[i] = analysis.values[analysis.value_count - instruction->pops + i].lane;
        }
        uint8_t opcode = op->opcode;
        if (opcode == TA_OP_BR || opcode == TA_OP_BR_IF) {
            instruction->target = op->index < depth ? open[depth - 1 - op->index] : UINT32_MAX;
        } else if (opcode == TA_OP_BR_TABLE) {
            ta_code_input labels = {function->code.data, op->end, op->start + 1, false};
            instruction->branch_count = ta_code_unsigned(&labels) + 1;
            instruction->branches = ta_allocate(arena, instruction->branch_count * sizeof *instruction->branches, _Alignof(ta_suspend_instruction));
            if (!instruction->branches) return false;
            for (uint32_t branch = 0; branch < instruction->branch_count; ++branch) {
                uint32_t label = ta_code_unsigned(&labels);
                instruction->branches[branch] = (ta_suspend_instruction){.height = instruction->height - 1,
                    .target = label < depth ? open[depth - 1 - label] : UINT32_MAX, .result = TA_VOID};
            }
            if (labels.failed) return false;
        } else if (opcode == TA_OP_BLOCK || opcode == TA_OP_LOOP || opcode == TA_OP_IF || opcode == TA_OP_TRY_TABLE) {
            instruction->base = analysis.value_count - (opcode == TA_OP_IF && instruction->reachable);
            handlers[depth] = active_handler;
            if (opcode == TA_OP_TRY_TABLE) {
                ta_code_input catches = {function->code.data, op->end, op->start + 2, false};
                uint32_t count = ta_code_unsigned(&catches);
                if (count != 1 || ta_code_byte(&catches) != 0 || ta_code_unsigned(&catches) != 0) return false;
                uint32_t label = ta_code_unsigned(&catches);
                if (label >= depth || catches.failed) return false;
                instruction->handler = open[depth - 1 - label];
                active_handler = instruction->handler;
            }
            open[depth++] = index;
        } else if (opcode == TA_OP_ELSE) {
            if (!depth) return false;
            instruction->target = open[depth - 1];
            state->instructions[open[depth - 1]].alternate = index + 1;
        } else if (opcode == TA_OP_END && depth) {
            uint32_t opening = open[--depth];
            state->instructions[opening].target = index + 1;
            active_handler = handlers[depth];
        }
        ta_step(&analysis, op);
        if (analysis.value_count > maximum) maximum = analysis.value_count;
    }
    if (analysis.failed || input.failed || depth) return false;
    state->width = TA_SUSPEND_HEADER + state->saved_locals + maximum;
    if (state->width > TA_MAX_LOCALS) return false;
    for (uint32_t index = 0; index < state->count; ++index) {
        ta_suspend_instruction *instruction = &state->instructions[index];
        uint8_t opcode = instruction->code.opcode;
        for (uint32_t branch = 0; branch < instruction->branch_count; ++branch) {
            ta_suspend_instruction *edge = &instruction->branches[branch];
            if (edge->target == UINT32_MAX) continue;
            const ta_suspend_instruction *label = &state->instructions[edge->target];
            edge->base = label->base;
            edge->result = label->code.opcode == TA_OP_LOOP ? TA_VOID : label->code.block;
            edge->target = label->code.opcode == TA_OP_LOOP ? edge->target + 1 : label->target;
        }
        if (opcode == TA_OP_BR || opcode == TA_OP_BR_IF || opcode == TA_OP_ELSE) {
            if (instruction->target != UINT32_MAX) {
                ta_suspend_instruction *label = &state->instructions[instruction->target];
                instruction->base = label->base;
                instruction->result = opcode != TA_OP_ELSE && label->code.opcode == TA_OP_LOOP ? TA_VOID : label->code.block;
                instruction->target = label->code.opcode == TA_OP_LOOP ? instruction->target + 1 : label->target;
            }
        }
        if (instruction->handler != UINT32_MAX) {
            const ta_suspend_instruction *label = &state->instructions[instruction->handler];
            instruction->handler_base = label->base;
            instruction->handler = label->target;
        }
        if (index + 1 < state->count && ta_suspend_operation(ta_suspend_intrinsic(state->module, &instruction->code)))
            state->instructions[index + 1].resume_slot = TA_SUSPEND_HEADER + state->saved_locals + instruction->height - instruction->pops;
    }
    return true;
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

static void ta_suspend_result(ta_suspend_state *state)
{
    ta_writer *writer = state->output->output.output;
    uint8_t result = state->function->result_type == TA_VOID ? TA_VOID : ta_wasm_type(state->function->result_type);
    if (result == TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    else if (result != TA_I64) {
        ta_write_byte(writer, TA_OP_F64_REINTERPRET_I64);
        if (result == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I32_TRUNC_F64_S);
    }
    ta_write_byte(writer, TA_OP_RETURN);
}

static void ta_suspend_jump(ta_suspend_state *state, const ta_suspend_instruction *instruction, uint32_t depth)
{
    ta_writer *writer = state->output->output.output;
    if (instruction->target == UINT32_MAX || instruction->target >= state->count) {
        if (state->function->result_type != TA_VOID)
            ta_suspend_load(state, TA_SUSPEND_HEADER + state->saved_locals + instruction->height - 1, ta_wasm_type(state->function->result_type));
        ta_suspend_pointer(state, true);
        ta_write_byte(writer, TA_OP_RETURN);
        return;
    }
    if (instruction->result != TA_VOID) {
        ta_suspend_load(state, TA_SUSPEND_HEADER + state->saved_locals + instruction->height - 1, instruction->result);
        ta_suspend_store(state, TA_SUSPEND_HEADER + state->saved_locals + instruction->base, instruction->result);
    }
    ta_suspend_constant(writer, instruction->target);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->position);
    ta_index_instruction(writer, TA_OP_BR, depth);
}

static void ta_suspend_case(ta_suspend_state *state, uint32_t index, uint32_t depth)
{
    ta_suspend_instruction *instruction = &state->instructions[index];
    const ta_code_instruction *op = &instruction->code;
    ta_writer *writer = state->output->output.output;
    uint8_t opcode = op->opcode;
    uint32_t values = TA_SUSPEND_HEADER + state->saved_locals;
    ta_suspend_constant(writer, instruction->handler);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->handler);
    ta_suspend_constant(writer, values + instruction->handler_base);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->handler_base);
    if (!instruction->reachable && opcode != TA_OP_END && opcode != TA_OP_ELSE) {
        ta_write_byte(writer, TA_OP_UNREACHABLE);
        return;
    }
    if (opcode == TA_OP_RETURN || (opcode == TA_OP_END && index + 1 == state->count)) {
        ta_suspend_instruction returned = *instruction;
        returned.target = UINT32_MAX;
        ta_suspend_jump(state, &returned, depth);
        return;
    }
    if (opcode == TA_OP_BR || opcode == TA_OP_ELSE) {
        ta_suspend_jump(state, instruction, depth);
        return;
    }
    if (opcode == TA_OP_BR_IF) {
        ta_suspend_load(state, values + instruction->height - 1, TA_BOOLEAN);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ta_suspend_instruction branch = *instruction;
        --branch.height;
        ta_suspend_jump(state, &branch, depth + 1);
        ta_write_byte(writer, TA_OP_END);
    } else if (opcode == TA_OP_IF) {
        ta_suspend_load(state, values + instruction->height - 1, TA_BOOLEAN);
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ta_suspend_instruction branch = *instruction;
        branch.target = instruction->alternate == UINT32_MAX ? instruction->target : instruction->alternate;
        branch.result = TA_VOID;
        ta_suspend_jump(state, &branch, depth + 1);
        ta_write_byte(writer, TA_OP_END);
    } else if (opcode == TA_OP_BR_TABLE) {
        for (uint32_t branch = 0; branch + 1 < instruction->branch_count; ++branch) {
            ta_suspend_load(state, values + instruction->height - 1, TA_BOOLEAN);
            ta_suspend_constant(writer, branch);
            ta_write_byte(writer, TA_OP_I32_EQ);
            ta_write_byte(writer, TA_OP_IF);
            ta_write_byte(writer, TA_VOID);
            ta_suspend_jump(state, &instruction->branches[branch], depth + 1);
            ta_write_byte(writer, TA_OP_END);
        }
        ta_suspend_jump(state, &instruction->branches[instruction->branch_count - 1], depth);
        return;
    } else if (opcode != TA_OP_BLOCK && opcode != TA_OP_LOOP && opcode != TA_OP_TRY_TABLE && opcode != TA_OP_END) {
        uint32_t intrinsic = ta_suspend_intrinsic(state->module, op);
        if (ta_suspend_operation(intrinsic)) {
            ta_suspend_header(state, TA_SUSPEND_POSITION, index + 1);
            ta_suspend_pointer(state, true);
            ta_suspend_constant(writer, intrinsic);
            ta_index_instruction(writer, TA_OP_LOCAL_GET, state->frame);
            ta_suspend_load(state, values + instruction->height - 1, instruction->arguments[instruction->pops - 1]);
            if (instruction->arguments[instruction->pops - 1] == TA_BOOLEAN) {
                ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
                ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
            }
            ta_suspend_constant(writer, state->output->helper_slot);
            ta_index_instruction(writer, TA_OP_CALL_INDIRECT, state->output->helper_type);
            ta_write_unsigned(writer, 0);
            ta_suspend_result(state);
            return;
        }
        if (intrinsic == TA_INTRINSIC_RESUME_KIND) ta_suspend_load(state, TA_SUSPEND_KIND, TA_BOOLEAN);
        else {
            for (uint32_t argument = 0; argument < instruction->pops; ++argument)
                ta_suspend_load(state, values + instruction->height - instruction->pops + argument, instruction->arguments[argument]);
            if ((opcode == TA_OP_GLOBAL_GET || opcode == TA_OP_GLOBAL_SET) && op->index < state->module->global_count &&
                state->module->global_offsets[op->index] != UINT32_MAX) {
                bool writable;
                uint8_t lane = ta_global_lane(state->module->image, op->index, &writable);
                if (opcode == TA_OP_GLOBAL_SET) {
                    if (lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
                    if (lane != TA_I64) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
                    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->temporary);
                }
                ta_index_instruction(writer, TA_OP_GLOBAL_GET, state->module->globals_global);
                if (opcode == TA_OP_GLOBAL_SET) ta_index_instruction(writer, TA_OP_LOCAL_GET, state->temporary);
                ta_globals_operation(writer, opcode == TA_OP_GLOBAL_SET ? TA_OP_I64_STORE : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_F64_LOAD,
                    state->module->global_offsets[op->index]);
                if (opcode == TA_OP_GLOBAL_GET && lane == TA_BOOLEAN) ta_write_byte(writer, TA_OP_I32_TRUNC_F64_S);
            } else ta_write(writer, (ta_bytes){state->function->code.data + op->start, op->end - op->start});
        }
        if (instruction->result != TA_VOID)
            ta_suspend_store(state, values + instruction->height - instruction->pops, instruction->result);
        if (opcode == TA_OP_LOCAL_SET || opcode == TA_OP_LOCAL_TEE) {
            uint32_t slot = ta_suspend_local_slot(state, op->index);
            if (slot != UINT32_MAX) {
                ta_index_instruction(writer, TA_OP_LOCAL_GET, op->index);
                ta_suspend_store(state, slot, ta_local_lane(state->function, op->index));
            }
        }
    }
    ta_suspend_constant(writer, index + 1);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state->position);
    ta_index_instruction(writer, TA_OP_BR, depth);
}

bool ta_suspend_rewrite(const ta_shadow_module *module, const ta_function *function, ta_suspend_output *output)
{
    ta_arena *arena = output->output.arena;
    size_t mark = arena->used;
    ta_suspend_state state = {.module = module, .function = function, .output = output,
        .locals = function->parameter_count + function->local_count};
    state.frame = state.locals;
    state.position = state.locals + 1;
    state.handler = state.locals + 2;
    state.handler_base = state.locals + 3;
    state.temporary = state.locals + 4;
    ta_suspend_state conservative = state;
    conservative.saved_locals = conservative.locals;
    ta_suspend_local_slots(&state, arena);
    if (!ta_suspend_analyze(&state, arena)) {
        bool compact = state.local_slots != NULL;
        arena->used = mark;
        if (!compact) return false;
        /* The optional mapping must not consume scratch needed by the original full layout. */
        state = conservative;
        if (!ta_suspend_analyze(&state, arena)) { arena->used = mark; return false; }
    }
    ta_writer *writer = output->output.output;
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, module->globals_global);
    ta_globals_operation(writer, TA_OP_I32_LOAD, module->pointer_offset);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.frame);
    /* Clear every slot, including dead operand slots: all of them are conservative GC roots. */
    for (uint32_t slot = 0; slot < state.width; ++slot) ta_suspend_header(&state, slot, 0);
    ta_suspend_pointer(&state, false);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_VOID);
    for (uint32_t slot = 0; slot < state.width; ++slot) {
        ta_index_instruction(writer, TA_OP_GLOBAL_GET, output->resume_global);
        ta_globals_operation(writer, TA_OP_I64_LOAD, 8 * slot);
        ta_suspend_store(&state, slot, TA_I64);
    }
    ta_suspend_constant(writer, 0);
    ta_index_instruction(writer, TA_OP_GLOBAL_SET, output->resume_global);
    for (uint32_t local = 0; local < state.locals; ++local) {
        uint32_t slot = ta_suspend_local_slot(&state, local);
        if (slot == UINT32_MAX) continue;
        ta_suspend_load(&state, slot, ta_local_lane(function, local));
        ta_index_instruction(writer, TA_OP_LOCAL_SET, local);
    }
    ta_suspend_load(&state, TA_SUSPEND_POSITION, TA_BOOLEAN);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state.position);
    for (uint32_t index = 0; index < state.count; ++index) {
        uint32_t slot = state.instructions[index].resume_slot;
        if (slot == UINT32_MAX) continue;
        ta_index_instruction(writer, TA_OP_LOCAL_GET, state.position);
        ta_suspend_constant(writer, index);
        ta_write_byte(writer, TA_OP_I32_EQ);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_VOID);
        ta_suspend_load(&state, TA_SUSPEND_INPUT, TA_I64);
        ta_suspend_store(&state, slot, TA_I64);
        ta_write_byte(writer, TA_OP_END);
    }
    ta_write_byte(writer, TA_OP_ELSE);
    ta_suspend_header(&state, TA_SUSPEND_FUNCTION, output->function);
    ta_suspend_header(&state, TA_SUSPEND_WIDTH, state.width);
    for (uint32_t local = 0; local < state.locals; ++local) {
        uint32_t slot = ta_suspend_local_slot(&state, local);
        if (slot == UINT32_MAX) continue;
        ta_index_instruction(writer, TA_OP_LOCAL_GET, local);
        ta_suspend_store(&state, slot, ta_local_lane(function, local));
    }
    ta_write_byte(writer, TA_OP_END);
    /* Each instruction is a compiled state. br_table selects it; every edge empties the engine's
     * operand stack. The surrounding handler converts a WebAssembly exception back into the original
     * control-flow edge, so resume enters under the same catch/finally as the suspension. */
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
    for (uint32_t index = 0; index < state.count; ++index) {
        ta_write_byte(writer, TA_OP_BLOCK);
        ta_write_byte(writer, TA_VOID);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state.position);
    ta_write_byte(writer, TA_OP_BR_TABLE);
    ta_write_unsigned(writer, state.count);
    for (uint32_t index = 0; index < state.count; ++index) ta_write_unsigned(writer, index);
    ta_write_unsigned(writer, state.count - 1);
    for (uint32_t index = 0; index < state.count; ++index) {
        ta_write_byte(writer, TA_OP_END);
        ta_suspend_case(&state, index, state.count - index + 1);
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
