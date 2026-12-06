/* Whole-function compact register bytecode compiler: lowers a function's validated WASM
 * instructions into 8-byte register instructions operating directly on frame->locals[]. Every
 * emitted instruction covers a contiguous WASM slice [wasm_pc, wasm_pc + cost) with canonical
 * operand stack depth at wasm_pc, preserving exact fuel accounting and clean bailout. */
#include "runtime.h"

enum {
    TA_BC_MAX_REGISTERS = 256,
    TA_BC_MAX_STACK = 64,
    TA_BC_MAX_COST = 200,
    TA_BC_NO_INDEX = 0xffffu
};

typedef enum {
    TA_SYM_TEMP = 0,
    TA_SYM_LOCAL = 1,
    TA_SYM_CONST = 2
} ta_sym_kind;

typedef struct {
    uint16_t source_pc;
    uint8_t reg;
    uint8_t kind;
} ta_sym_slot;

typedef struct {
    uint32_t base;
    uint8_t result;
    bool unreachable;
} ta_bc_control;

typedef enum {
    TA_BC_FUSE_NONE = 0,
    TA_BC_FUSE_SET = 1,
    TA_BC_FUSE_TEE = 2,
    TA_BC_FUSE_DROP = 3
} ta_bc_fuse;

typedef struct {
    const ta_tinyscript_module *module;
    const ta_prepared_function *function;
    uint8_t *targets;
    ta_bc_op *ops;
    ta_bc_meta *meta;
    uint16_t *jump_targets;
    uint16_t *wasm_to_bc;
    uint8_t *args;
    uint8_t *stack_maps;
    uint32_t op_count;
    uint32_t op_capacity;
    uint32_t arg_count;
    uint32_t arg_capacity;
    uint32_t map_count;
    uint32_t map_capacity;
    double constants[TA_BC_MAX_REGISTERS];
    uint32_t const_count;
    uint32_t temp_base;
    uint32_t const_base;
    ta_sym_slot stack[TA_BC_MAX_STACK];
    uint32_t depth;
    uint32_t pending_start;
    uint32_t pending_base;
    bool failed;
} ta_bc_builder;

static uint8_t ta_bc_const(ta_bc_builder *builder, uint64_t bits)
{
    for (uint32_t i = 0; i < builder->const_count; ++i) {
        ta_binary64 existing = {.number = builder->constants[i]};
        if (existing.bits == bits) return (uint8_t)(builder->const_base + i);
    }
    if (builder->const_base + builder->const_count >= TA_BC_MAX_REGISTERS) {
        builder->failed = true;
        return 0;
    }
    ta_binary64 value = {.bits = bits};
    uint32_t slot = builder->const_count++;
    builder->constants[slot] = value.number;
    return (uint8_t)(builder->const_base + slot);
}

static bool ta_bc_emit(ta_bc_builder *builder, ta_bc_op op, ta_bc_meta meta)
{
    if (builder->failed || builder->op_count >= builder->op_capacity) {
        builder->failed = true;
        return false;
    }
    builder->ops[builder->op_count] = op;
    builder->meta[builder->op_count] = meta;
    builder->jump_targets[builder->op_count] = TA_BC_NO_INDEX;
    ++builder->op_count;
    return true;
}

static bool ta_bc_emit_jump(ta_bc_builder *builder, ta_bc_op op, ta_bc_meta meta)
{
    uint16_t target_pc = op.aux;
    if (!ta_bc_emit(builder, op, meta)) return false;
    builder->jump_targets[builder->op_count - 1] = target_pc;
    return true;
}

static uint16_t ta_bc_stack_map(ta_bc_builder *builder, uint32_t count)
{
    if (count == 0 || builder->failed) return TA_BC_NO_INDEX;
    bool canonical = true;
    for (uint32_t k = 0; k < count; ++k) {
        if (builder->stack[k].reg != (uint8_t)(builder->temp_base + k)) {
            canonical = false;
            break;
        }
    }
    if (canonical) return TA_BC_NO_INDEX;
    if (builder->map_count + count > builder->map_capacity || builder->map_count >= TA_BC_NO_INDEX) {
        builder->failed = true;
        return TA_BC_NO_INDEX;
    }
    uint16_t offset = (uint16_t)builder->map_count;
    for (uint32_t k = 0; k < count; ++k) builder->stack_maps[builder->map_count++] = builder->stack[k].reg;
    return offset;
}

static ta_bc_meta ta_bc_meta_at(ta_bc_builder *builder, uint32_t pc, uint32_t base)
{
    uint32_t map_depth = builder->pending_base > base ? builder->pending_base : base;
    uint16_t map = ta_bc_stack_map(builder, map_depth);
    return (ta_bc_meta){
        .wasm_pc = (uint16_t)builder->pending_start,
        .stack_map = map,
        .throw_delta = (uint8_t)(pc - builder->pending_start),
        .entry_depth = (uint8_t)builder->pending_base,
        .base_depth = (uint8_t)base,
    };
}

/* Copies any non-canonical stack slot at index j < limit (already past pending_base) into its
 * canonical temporary register with zero fuel cost so merge points and branches agree on layout. */
static void ta_bc_canonicalize(ta_bc_builder *builder, uint32_t limit)
{
    uint32_t end = limit < builder->pending_base ? limit : builder->pending_base;
    for (uint32_t j = 0; j < end && !builder->failed; ++j) {
        uint8_t target = (uint8_t)(builder->temp_base + j);
        if (builder->stack[j].reg == target) continue;
        ta_bc_op move = {.opcode = TA_BC_MOV, .cost = 0, .dst = target, .a = builder->stack[j].reg};
        ta_bc_meta info = ta_bc_meta_at(builder, builder->pending_start, builder->pending_base);
        if (!ta_bc_emit(builder, move, info)) return;
        builder->stack[j] = (ta_sym_slot){.source_pc = (uint16_t)builder->pending_start, .reg = target, .kind = TA_SYM_TEMP};
    }
}

/* Materializes every un-emitted symbolic stack item at indices [pending_base .. limit - 1] into
 * its canonical temporary register (temp_base + j), charging each item's exact WASM cost. */
static void ta_bc_materialize_below(ta_bc_builder *builder, uint32_t limit)
{
    if (limit <= builder->pending_base || builder->failed) return;
    for (uint32_t j = builder->pending_base; j < limit; ++j) {
        uint32_t start = builder->pending_start;
        uint32_t end = (j + 1 < builder->depth) ? builder->stack[j + 1].source_pc : start + 1u;
        if (end <= start) end = start + 1u;
        uint32_t span = end - start;
        if (span > 255u) {
            builder->failed = true;
            return;
        }
        uint8_t target = (uint8_t)(builder->temp_base + j);
        ta_bc_op move = {.opcode = TA_BC_MOV, .cost = (uint8_t)span, .dst = target, .a = builder->stack[j].reg};
        ta_bc_meta info = ta_bc_meta_at(builder, start, j);
        if (!ta_bc_emit(builder, move, info)) return;
        builder->stack[j] = (ta_sym_slot){.source_pc = (uint16_t)start, .reg = target, .kind = TA_SYM_TEMP};
        builder->pending_start = end;
        builder->pending_base = j + 1u;
    }
}

/* Snapshots any live TA_SYM_LOCAL slot below `limit` that aliases `reg` before `reg` is written. */
static void ta_bc_save_alias(ta_bc_builder *builder, uint32_t limit, uint8_t reg)
{
    if (builder->failed || limit == 0) return;
    uint32_t high = 0;
    for (uint32_t j = 0; j < limit; ++j) {
        if (builder->stack[j].kind != TA_SYM_LOCAL || builder->stack[j].reg != reg) continue;
        if (j < builder->pending_base) {
            uint8_t target = (uint8_t)(builder->temp_base + j);
            ta_bc_op move = {.opcode = TA_BC_MOV, .cost = 0, .dst = target, .a = reg};
            ta_bc_meta info = ta_bc_meta_at(builder, builder->pending_start, builder->pending_base);
            if (!ta_bc_emit(builder, move, info)) return;
            builder->stack[j] = (ta_sym_slot){.source_pc = (uint16_t)builder->pending_start, .reg = target, .kind = TA_SYM_TEMP};
        } else {
            high = j + 1u;
        }
    }
    if (high > builder->pending_base) ta_bc_materialize_below(builder, high);
}

/* Flushes all un-emitted instructions up to `pc`, including any pending symbolic pushes and any
 * skipped no-op instructions (BLOCK/LOOP/END/TRY_TABLE) between pending_start and pc. */
static void ta_bc_flush(ta_bc_builder *builder, uint32_t pc)
{
    if (builder->failed) return;
    ta_bc_canonicalize(builder, builder->pending_base);
    while (builder->pending_base < builder->depth && !builder->failed) {
        uint32_t j = builder->pending_base;
        uint32_t start = builder->pending_start;
        uint32_t end = (j + 1 < builder->depth) ? builder->stack[j + 1].source_pc : pc;
        if (end <= start || end - start > 255u) {
            builder->failed = true;
            return;
        }
        uint8_t target = (uint8_t)(builder->temp_base + j);
        ta_bc_op move = {.opcode = TA_BC_MOV, .cost = (uint8_t)(end - start), .dst = target, .a = builder->stack[j].reg};
        ta_bc_meta info = {.wasm_pc = (uint16_t)start, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)j, .base_depth = (uint8_t)j};
        if (!ta_bc_emit(builder, move, info)) return;
        builder->stack[j] = (ta_sym_slot){.source_pc = (uint16_t)start, .reg = target, .kind = TA_SYM_TEMP};
        builder->pending_start = end;
        builder->pending_base = j + 1u;
    }
    while (builder->pending_start < pc && !builder->failed) {
        uint32_t chunk = pc - builder->pending_start;
        if (chunk > 255u) chunk = 255u;
        ta_bc_op nop = {.opcode = TA_BC_NOP, .cost = (uint8_t)chunk};
        ta_bc_meta info = {.wasm_pc = (uint16_t)builder->pending_start, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)builder->depth, .base_depth = (uint8_t)builder->depth};
        if (!ta_bc_emit(builder, nop, info)) return;
        builder->pending_start += chunk;
    }
}

/* Prepares to emit a single instruction at `pc` that consumes `consume` stack items. Returns the
 * base stack depth after consuming them. */
static uint32_t ta_bc_prepare_op(ta_bc_builder *builder, uint32_t pc, uint32_t consume)
{
    if (builder->depth < consume) {
        builder->failed = true;
        return 0;
    }
    uint32_t after = builder->depth - consume;
    if (pc >= builder->pending_start && pc - builder->pending_start > TA_BC_MAX_COST) {
        ta_bc_flush(builder, pc);
    }
    return after;
}

static ta_bc_fuse ta_bc_check_fuse(const ta_bc_builder *builder, uint32_t next_pc, bool allow_set_tee)
{
    if (next_pc >= builder->function->count || builder->targets[next_pc]) return TA_BC_FUSE_NONE;
    uint8_t op = builder->function->instructions[next_pc].opcode;
    if (op == TA_OP_DROP) return TA_BC_FUSE_DROP;
    if (allow_set_tee && op == TA_OP_LOCAL_SET) return TA_BC_FUSE_SET;
    if (allow_set_tee && op == TA_OP_LOCAL_TEE &&
        next_pc + 1u < builder->function->count && !builder->targets[next_pc + 1u])
        return TA_BC_FUSE_TEE;
    return TA_BC_FUSE_NONE;
}

static uint8_t ta_bc_push_args(ta_bc_builder *builder, const uint8_t *regs, uint32_t count)
{
    if (builder->arg_count + count > builder->arg_capacity || builder->arg_count > 255u) {
        builder->failed = true;
        return 0;
    }
    uint8_t offset = (uint8_t)builder->arg_count;
    for (uint32_t i = 0; i < count; ++i) builder->args[builder->arg_count++] = regs[i];
    return offset;
}

typedef struct {
    uint32_t pop;
    uint32_t push;
    bool known;
} ta_wasm_effect;

static ta_wasm_effect ta_bc_wasm_effect(const ta_tinyscript_module *module, const ta_instruction *op)
{
    switch (op->opcode) {
        case TA_OP_LOCAL_GET: case TA_OP_GLOBAL_GET:
        case TA_OP_I32_CONST: case TA_OP_I64_CONST: case TA_OP_F64_CONST:
        case TA_OP_MEMORY_SIZE:
            return (ta_wasm_effect){0, 1, true};
        case TA_OP_LOCAL_SET: case TA_OP_GLOBAL_SET: case TA_OP_DROP:
            return (ta_wasm_effect){1, 0, true};
        case TA_OP_LOCAL_TEE:
        case TA_OP_I32_EQZ: case TA_OP_I32_CLZ: case TA_OP_I32_WRAP_I64:
        case TA_OP_I64_EXTEND_I32_U: case TA_OP_I64_EXTEND_I32_S:
        case TA_OP_F64_CONVERT_I32_S: case TA_OP_F64_CONVERT_I32_U:
        case TA_OP_F64_REINTERPRET_I64: case TA_OP_I64_REINTERPRET_F64:
        case TA_OP_I32_TRUNC_F64_S: case TA_OP_I32_TRUNC_F64_U:
        case TA_OP_F64_ABS: case TA_OP_F64_NEG: case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR:
        case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST: case TA_OP_F64_SQRT:
        case TA_OP_F32_DEMOTE_F64: case TA_OP_F64_PROMOTE_F32:
        case TA_OP_I32_LOAD: case TA_OP_I32_LOAD8_U: case TA_OP_I32_LOAD16_U:
        case TA_OP_I64_LOAD: case TA_OP_F64_LOAD: case TA_OP_MEMORY_GROW:
            return (ta_wasm_effect){1, 1, true};
        case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_I32_LT_S: case TA_OP_I32_LT_U:
        case TA_OP_I32_GT_S: case TA_OP_I32_GT_U: case TA_OP_I32_LE_S: case TA_OP_I32_LE_U:
        case TA_OP_I32_GE_S: case TA_OP_I32_GE_U:
        case TA_OP_I32_ADD: case TA_OP_I32_SUB: case TA_OP_I32_MUL:
        case TA_OP_I32_DIV_S: case TA_OP_I32_DIV_U: case TA_OP_I32_REM_S: case TA_OP_I32_REM_U:
        case TA_OP_I32_AND: case TA_OP_I32_OR: case TA_OP_I32_XOR:
        case TA_OP_I32_SHL: case TA_OP_I32_SHR_S: case TA_OP_I32_SHR_U:
        case TA_OP_I64_EQ: case TA_OP_I64_NE: case TA_OP_I64_AND: case TA_OP_I64_OR:
        case TA_OP_I64_XOR: case TA_OP_I64_SHL: case TA_OP_I64_SHR_U: case TA_OP_I64_SHR_S:
        case TA_OP_I64_ADD: case TA_OP_I64_SUB:
        case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_GT:
        case TA_OP_F64_LE: case TA_OP_F64_GE:
        case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
        case TA_OP_F64_MIN: case TA_OP_F64_MAX: case TA_OP_F64_COPYSIGN:
            return (ta_wasm_effect){2, 1, true};
        case TA_OP_I32_STORE: case TA_OP_I32_STORE8: case TA_OP_I32_STORE16:
        case TA_OP_I64_STORE: case TA_OP_F64_STORE: case TA_OP_F32_STORE:
        case TA_OP_I64_STORE8: case TA_OP_I64_STORE16: case TA_OP_I64_STORE32:
            return (ta_wasm_effect){2, 0, true};
        case TA_OP_F32_CONST:
            return (ta_wasm_effect){0, 1, true};
        case TA_OP_CALL:
        case TA_OP_DISPATCH_CALL: {
            const ta_type *type = module->functions[op->argument].type;
            return (ta_wasm_effect){type->count, type->result != TA_VOID ? 1u : 0u, true};
        }
        case TA_OP_CALL_INDIRECT: {
            const ta_type *type = &module->types[op->argument];
            return (ta_wasm_effect){type->count + 1u, type->result != TA_VOID ? 1u : 0u, true};
        }
        default:
            return (ta_wasm_effect){0, 0, false};
    }
}

typedef struct {
    const ta_tinyscript_module *module;
    const ta_prepared_function *function;
    uint8_t *targets;
    uint32_t max_depth;
} ta_bc_analysis;

/* Pre-pass: marks every WASM PC that can be targeted by a jump, catch handler, or call return,
 * and computes the maximum operand stack depth across the function. */
static bool ta_bc_analyze(ta_bc_analysis *analysis)
{
    const ta_tinyscript_module *module = analysis->module;
    const ta_prepared_function *fn = analysis->function;
    uint8_t *targets = analysis->targets;
    ta_zero(targets, fn->count);
    targets[0] = 1;
    targets[fn->count - 1] = 1;
    for (uint32_t h = 0; h < fn->handler_count; ++h)
        if (fn->handlers[h].target < fn->count) targets[fn->handlers[h].target] = 1;
    for (uint32_t i = 0; i < fn->count; ++i) {
        const ta_instruction *op = &fn->instructions[i];
        if (op->opcode == TA_OP_IF || op->opcode == TA_OP_ELSE || op->opcode == TA_OP_BR || op->opcode == TA_OP_BR_IF) {
            if (op->target != TA_NO_TARGET && op->target < fn->count) targets[op->target] = 1;
        } else if (op->opcode == TA_OP_BR_TABLE) {
            for (uint32_t k = 0; k <= op->argument; ++k)
                if (op->jumps[k].target != TA_NO_TARGET && op->jumps[k].target < fn->count)
                    targets[op->jumps[k].target] = 1;
        } else if (op->opcode == TA_OP_DISPATCH_CALL || op->opcode == TA_OP_CALL_INDIRECT ||
                   (op->opcode == TA_OP_CALL && op->argument >= module->import_count) ||
                   op->opcode == TA_OP_THROW || op->opcode == TA_OP_TRY_TABLE) {
            if (i + 1 < fn->count) targets[i + 1] = 1;
        }
    }
    ta_bc_control ctrl[TA_CONTROL_DEPTH];
    uint32_t ctrl_count = 1;
    ctrl[0] = (ta_bc_control){.base = 0, .result = fn->type->result, .unreachable = false};
    uint32_t depth = 0, max_depth = 0;
    for (uint32_t i = 0; i < fn->count; ++i) {
        const ta_instruction *op = &fn->instructions[i];
        ta_bc_control *top = &ctrl[ctrl_count - 1];
        if (op->opcode == TA_OP_BLOCK || op->opcode == TA_OP_LOOP || op->opcode == TA_OP_IF || op->opcode == TA_OP_TRY_TABLE) {
            if (op->opcode == TA_OP_IF && !top->unreachable) {
                if (depth == 0) return false;
                --depth;
            }
            if (ctrl_count == TA_CONTROL_DEPTH) return false;
            ctrl[ctrl_count++] = (ta_bc_control){.base = depth, .result = (uint8_t)op->number, .unreachable = top->unreachable};
            continue;
        }
        if (op->opcode == TA_OP_ELSE) {
            if (ctrl_count <= 1) return false;
            depth = top->base;
            top->unreachable = ctrl[ctrl_count - 2].unreachable;
            continue;
        }
        if (op->opcode == TA_OP_END) {
            if (ctrl_count == 0) return false;
            depth = top->base + (ctrl_count > 1 && top->result != TA_VOID ? 1u : 0u);
            if (depth > max_depth) max_depth = depth;
            --ctrl_count;
            continue;
        }
        if (top->unreachable) continue;
        if (op->opcode == TA_OP_BR) {
            top->unreachable = true;
            depth = top->base;
            continue;
        }
        if (op->opcode == TA_OP_BR_IF) {
            if (depth == 0) return false;
            --depth;
            continue;
        }
        if (op->opcode == TA_OP_BR_TABLE || op->opcode == TA_OP_RETURN || op->opcode == TA_OP_UNREACHABLE ||
            op->opcode == TA_OP_THROW) {
            top->unreachable = true;
            depth = top->base;
            continue;
        }
        if (op->dispatch_pad != 0) {
            uint32_t pad = op->dispatch_pad;
            bool interior = false;
            for (uint32_t k = 1; k <= pad + 1u; ++k)
                if (i + k >= fn->count || targets[i + k]) interior = true;
            if (!interior) {
                uint32_t supplied = (uint32_t)(int32_t)fn->instructions[i + pad].number;
                uint32_t used = supplied + 2u;
                if (depth < used) return false;
                depth = depth - used + 1u;
                if (depth > max_depth) max_depth = depth;
                i += pad + 1u;
                continue;
            }
        }
        ta_wasm_effect effect = ta_bc_wasm_effect(module, op);
        if (!effect.known || depth < effect.pop) return false;
        depth = depth - effect.pop + effect.push;
        if (depth > max_depth) max_depth = depth;
    }
    if (max_depth >= TA_BC_MAX_STACK) return false;
    analysis->max_depth = max_depth;
    return true;
}

static bool ta_bc_is_i32_arith(uint8_t opcode)
{
    return opcode == TA_OP_I32_ADD || opcode == TA_OP_I32_SUB || opcode == TA_OP_I32_MUL ||
           opcode == TA_OP_I32_AND || opcode == TA_OP_I32_OR || opcode == TA_OP_I32_XOR ||
           opcode == TA_OP_I32_SHL || opcode == TA_OP_I32_SHR_S || opcode == TA_OP_I32_SHR_U;
}

static bool ta_bc_is_i32_cmp(uint8_t opcode)
{
    return opcode == TA_OP_I32_EQ || opcode == TA_OP_I32_NE || opcode == TA_OP_I32_LT_S ||
           opcode == TA_OP_I32_GT_S || opcode == TA_OP_I32_LE_S || opcode == TA_OP_I32_GE_S;
}

static bool ta_bc_is_f64_cmp(uint8_t opcode)
{
    return opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE;
}

typedef struct {
    bool invert;
    uint16_t target;
} ta_bc_branch_fusion;

static bool ta_bc_can_fuse_branch(const ta_bc_builder *builder, uint32_t next_pc, ta_bc_branch_fusion *fusion)
{
    if (next_pc >= builder->function->count || builder->targets[next_pc]) return false;
    const ta_instruction *next = &builder->function->instructions[next_pc];
    if (next->opcode == TA_OP_IF) {
        fusion->invert = true;
        fusion->target = (uint16_t)next->target;
        return next->target < builder->function->count;
    }
    if (next->opcode == TA_OP_BR_IF && !next->trims_stack && !next->carries_value &&
        next->target != TA_NO_TARGET && next->target < builder->function->count) {
        fusion->invert = false;
        fusion->target = (uint16_t)next->target;
        return true;
    }
    return false;
}

/* Emits a specialized hot intrinsic instruction or falls back to TA_BC_CALL_INTRINSIC.
 * Returns the next WASM PC to continue from. */
static uint32_t ta_bc_emit_intrinsic(ta_bc_builder *builder, uint32_t pc, uint32_t intrinsic)
{
    const ta_prepared_function *fn = builder->function;
    const ta_instruction *op = &fn->instructions[pc];
    const ta_type *type = builder->module->functions[op->argument].type;
    uint32_t argc = type->count;
    bool has_result = type->result != TA_VOID;
    uint8_t bc_op = 0;
    bool can_fuse_set = false;
    switch (intrinsic) {
        case TA_INTRINSIC_VALUE_NUMBER: bc_op = TA_BC_VALUE_NUMBER; can_fuse_set = true; break;
        case TA_INTRINSIC_NUMBER_INT32: bc_op = TA_BC_NUMBER_INT32; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_ADD: bc_op = TA_BC_VALUE_ADD; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_ARITHMETIC: bc_op = TA_BC_VALUE_ARITH; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_RELATIONAL: bc_op = TA_BC_VALUE_REL; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_EQUAL: bc_op = TA_BC_VALUE_EQUAL; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_TRUTH: bc_op = TA_BC_VALUE_TRUTH; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_READ_FIELD: bc_op = TA_BC_VALUE_READ_FIELD; can_fuse_set = true; break;
        case TA_INTRINSIC_OBJECT_READ_FIELD: bc_op = TA_BC_OBJECT_READ_FIELD; can_fuse_set = true; break;
        case TA_INTRINSIC_SHAPE_READ: bc_op = TA_BC_SHAPE_READ; can_fuse_set = true; break;
        case TA_INTRINSIC_SHAPE_WRITE: bc_op = TA_BC_SHAPE_WRITE; break;
        case TA_INTRINSIC_CELL_READ: bc_op = TA_BC_CELL_READ; can_fuse_set = true; break;
        case TA_INTRINSIC_CELL_WRITE: bc_op = TA_BC_CELL_WRITE; break;
        case TA_INTRINSIC_CLOSURE_CELL: bc_op = TA_BC_CLOSURE_CELL; can_fuse_set = true; break;
        case TA_INTRINSIC_READ_INTRINSIC_BINDING: bc_op = TA_BC_INTRINSIC_BINDING; can_fuse_set = true; break;
        case TA_INTRINSIC_STATIC_ORIGINAL: bc_op = TA_BC_STATIC_ORIGINAL; can_fuse_set = true; break;
        case TA_INTRINSIC_GLOBAL_OBJECT: bc_op = TA_BC_GLOBAL_OBJECT; can_fuse_set = true; break;
        case TA_INTRINSIC_REQUIRE_OBJECT: bc_op = TA_BC_REQUIRE_OBJECT; break;
        case TA_INTRINSIC_RESUME_KIND: bc_op = TA_BC_RESUME_KIND; can_fuse_set = true; break;
        case TA_INTRINSIC_DISPATCH_SLOT: bc_op = TA_BC_DISPATCH_SLOT; can_fuse_set = true; break;
        case TA_INTRINSIC_NUMBER_CASE_INDEX: bc_op = TA_BC_CASE_INDEX; can_fuse_set = true; break;
        case TA_INTRINSIC_MODULE_INITIALIZED: bc_op = TA_BC_MODULE_INITIALIZED; break;
        case TA_INTRINSIC_PROPERTY_READ: bc_op = TA_BC_PROPERTY_READ; can_fuse_set = true; break;
        case TA_INTRINSIC_PROPERTY_WRITE: bc_op = TA_BC_PROPERTY_WRITE; break;
        case TA_INTRINSIC_PROPERTY_HAS: bc_op = TA_BC_PROPERTY_HAS; break;
        case TA_INTRINSIC_NUMBER_REMAINDER: bc_op = TA_BC_REMAINDER; can_fuse_set = true; break;
        case TA_INTRINSIC_CALL_UNARY: bc_op = TA_BC_CALL_UNARY; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_DEFAULT: bc_op = TA_BC_DEFAULT; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_NUMBER: bc_op = TA_BC_TO_NUMBER; can_fuse_set = true; break;
        case TA_INTRINSIC_MAP_GET: bc_op = TA_BC_MAP_GET; can_fuse_set = true; break;
        case TA_INTRINSIC_MAP_HAS: bc_op = TA_BC_MAP_HAS; can_fuse_set = true; break;
        case TA_INTRINSIC_ITER_STEP: bc_op = TA_BC_ITER_STEP; can_fuse_set = true; break;
        case TA_INTRINSIC_ARRAY_NEW: bc_op = TA_BC_ARRAY_NEW; can_fuse_set = true; break;
        case TA_INTRINSIC_ARRAY_APPEND: bc_op = TA_BC_ARRAY_APPEND; can_fuse_set = true; break;
        case TA_INTRINSIC_ARRAY_READ: bc_op = TA_BC_ARRAY_READ; can_fuse_set = true; break;
        case TA_INTRINSIC_ARRAY_WRITE: bc_op = TA_BC_ARRAY_WRITE; can_fuse_set = true; break;
        case TA_INTRINSIC_SHAPE_LITERAL: bc_op = TA_BC_SHAPE_LITERAL; can_fuse_set = true; break;
        case TA_INTRINSIC_OBJECT_LITERAL: bc_op = TA_BC_OBJECT_LITERAL; can_fuse_set = true; break;
        case TA_INTRINSIC_STRING_EQUAL: bc_op = TA_BC_STRING_EQUAL; can_fuse_set = true; break;
        case TA_INTRINSIC_VALUE_TYPEOF: bc_op = TA_BC_VALUE_TYPEOF; can_fuse_set = true; break;
        default: break;
    }
    uint32_t base = ta_bc_prepare_op(builder, pc, argc);
    if (builder->failed) return pc + 1;
    uint8_t regs[TA_BC_MAX_STACK];
    for (uint32_t i = 0; i < argc; ++i) regs[i] = builder->stack[base + i].reg;
    bool can_fuse = intrinsic != TA_INTRINSIC_PROPERTY_READ && intrinsic != TA_INTRINSIC_PROPERTY_WRITE &&
        intrinsic != TA_INTRINSIC_PROPERTY_HAS && intrinsic != TA_INTRINSIC_PROPERTY_DELETE;
    uint32_t next_pc = pc + 1u;
    if (bc_op != 0 && bc_op != TA_BC_SHAPE_LITERAL && argc <= 3u) {
        ta_bc_fuse fuse = (has_result && can_fuse) ? ta_bc_check_fuse(builder, next_pc, can_fuse_set) : TA_BC_FUSE_NONE;
        uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
            ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder->temp_base + base);
        if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(builder, base, dst);
        if (fuse != TA_BC_FUSE_NONE) ++next_pc;
        uint32_t cost = next_pc - builder->pending_start;
        ta_bc_op emitted = {
            .opcode = bc_op, .cost = (uint8_t)cost, .dst = dst,
            .a = argc >= 1 ? regs[0] : 0,
            .b = argc >= 2 ? regs[1] : 0,
            .c = argc >= 3 ? regs[2] : 0,
            .aux = (uint16_t)op->argument,
        };
        ta_bc_meta info = ta_bc_meta_at(builder, pc, base);
        ta_bc_emit(builder, emitted, info);
        builder->pending_start = next_pc;
        if (has_result && fuse == TA_BC_FUSE_NONE) {
            builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
            builder->depth = base + 1u;
        } else if (fuse == TA_BC_FUSE_TEE) {
            builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
            builder->depth = base + 1u;
        } else {
            builder->depth = base;
        }
        builder->pending_base = builder->depth;
        if (next_pc < fn->count && builder->wasm_to_bc[next_pc] == TA_BC_NO_INDEX)
            builder->wasm_to_bc[next_pc] = (uint16_t)builder->op_count;
        return next_pc;
    }
    /* SHAPE_WRITE (4 args) and SHAPE_LITERAL (1 + count args) carry their operands in bc_args. */
    if ((bc_op == TA_BC_SHAPE_WRITE && argc == 4u) || (bc_op == TA_BC_SHAPE_LITERAL && argc >= 2u)) {
        uint8_t offset = ta_bc_push_args(builder, regs, argc);
        ta_bc_fuse fuse = ta_bc_check_fuse(builder, next_pc, true);
        uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
            ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder->temp_base + base);
        if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(builder, base, dst);
        if (fuse != TA_BC_FUSE_NONE) ++next_pc;
        ta_bc_op emitted = {
            .opcode = bc_op, .cost = (uint8_t)(next_pc - builder->pending_start),
            .dst = dst, .a = (uint8_t)argc, .b = offset, .c = 0, .aux = (uint16_t)op->argument,
        };
        ta_bc_meta info = ta_bc_meta_at(builder, pc, base);
        ta_bc_emit(builder, emitted, info);
        if (fuse == TA_BC_FUSE_NONE) {
            builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
            builder->depth = base + 1u;
        } else if (fuse == TA_BC_FUSE_TEE) {
            builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
            builder->depth = base + 1u;
        } else {
            builder->depth = base;
        }
        builder->pending_start = next_pc;
        builder->pending_base = builder->depth;
        if (next_pc < fn->count && builder->wasm_to_bc[next_pc] == TA_BC_NO_INDEX)
            builder->wasm_to_bc[next_pc] = (uint16_t)builder->op_count;
        return next_pc;
    }
    /* Generic intrinsic call: fuses trailing LOCAL_SET/LOCAL_TEE/DROP when safe; if the intrinsic
     * pushes a JS frame (Proxy/getter/toString) or yields, ta_bc_intrinsic_slow leaves position at
     * pc + 1 so WASM executes the fused op on return and re-enters bytecode at next_pc. */
    uint8_t arg_a = argc >= 1 ? regs[0] : 0;
    uint8_t arg_b = argc >= 2 ? regs[1] : 0;
    uint8_t flags = (uint8_t)(argc | (has_result ? 0x80u : 0u));
    if (argc > 2u) {
        arg_a = ta_bc_push_args(builder, regs, argc);
        arg_b = 0;
    }
    ta_bc_fuse fuse = (has_result && can_fuse) ? ta_bc_check_fuse(builder, next_pc, true) : TA_BC_FUSE_NONE;
    uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
        ? (uint8_t)fn->instructions[next_pc].argument :
          (has_result ? (uint8_t)(builder->temp_base + base) : 0);
    if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(builder, base, dst);
    if (fuse != TA_BC_FUSE_NONE) ++next_pc;
    ta_bc_op emitted = {
        .opcode = TA_BC_CALL_INTRINSIC, .cost = (uint8_t)(next_pc - builder->pending_start),
        .dst = dst, .a = arg_a, .b = arg_b, .c = flags, .aux = (uint16_t)op->argument,
    };
    ta_bc_meta info = ta_bc_meta_at(builder, pc, base);
    ta_bc_emit(builder, emitted, info);
    if (has_result && fuse == TA_BC_FUSE_NONE) {
        builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
        builder->depth = base + 1u;
    } else if (fuse == TA_BC_FUSE_TEE) {
        builder->stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
        builder->depth = base + 1u;
    } else {
        builder->depth = base;
    }
    builder->pending_start = next_pc;
    builder->pending_base = builder->depth;
    if (next_pc < fn->count && builder->wasm_to_bc[next_pc] == TA_BC_NO_INDEX)
        builder->wasm_to_bc[next_pc] = (uint16_t)builder->op_count;
    return next_pc;
}

static void ta_bc_emit_fallback(ta_bc_builder *builder, uint32_t pc, ta_wasm_effect effect)
{
    ta_bc_flush(builder, pc);
    if (builder->failed) return;
    ta_bc_op fb = {.opcode = TA_BC_FALLBACK, .cost = 1u};
    ta_bc_meta info = {.wasm_pc = (uint16_t)pc, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)builder->depth, .base_depth = (uint8_t)builder->depth};
    ta_bc_emit(builder, fb, info);
    builder->depth = builder->depth - effect.pop + effect.push;
    for (uint32_t j = 0; j < builder->depth; ++j)
        builder->stack[j] = (ta_sym_slot){.source_pc = (uint16_t)(pc + 1u), .reg = (uint8_t)(builder->temp_base + j), .kind = TA_SYM_TEMP};
    builder->pending_start = pc + 1u;
    builder->pending_base = builder->depth;
}

void ta_compile_bytecode(const ta_tinyscript_module *module, ta_prepared_function *fn, ta_arena *arena)
{
    if (fn->fast_entry || fn->count < 2 || fn->count >= TA_BC_NO_INDEX || fn->local_count >= 224) return;
    size_t before = arena->used;
    uint8_t *targets = ta_allocate(arena, fn->count, 1);
    if (targets == NULL) return;
    ta_bc_analysis analysis = {.module = module, .function = fn, .targets = targets, .max_depth = 0};
    if (!ta_bc_analyze(&analysis) || fn->local_count + analysis.max_depth >= 248) {
        arena->used = before;
        return;
    }
    uint32_t max_depth = analysis.max_depth;
    uint32_t op_capacity = fn->count * 2u + 8u;
    uint32_t arg_capacity = 256u;
    uint32_t map_capacity = fn->count * 2u + 64u;
    ta_bc_op *ops = ta_allocate(arena, op_capacity * sizeof *ops, _Alignof(ta_bc_op));
    ta_bc_meta *meta = ta_allocate(arena, op_capacity * sizeof *meta, _Alignof(ta_bc_meta));
    uint16_t *jump_targets = ta_allocate(arena, op_capacity * sizeof *jump_targets, _Alignof(uint16_t));
    uint16_t *wasm_to_bc = ta_allocate(arena, fn->count * sizeof *wasm_to_bc, _Alignof(uint16_t));
    uint8_t *args = ta_allocate(arena, arg_capacity, 1);
    uint8_t *stack_maps = ta_allocate(arena, map_capacity, 1);
    if (!ops || !meta || !jump_targets || !wasm_to_bc || !args || !stack_maps) {
        arena->used = before;
        return;
    }
    for (uint32_t i = 0; i < fn->count; ++i) wasm_to_bc[i] = TA_BC_NO_INDEX;

    ta_bc_builder builder = {
        .module = module,
        .function = fn,
        .targets = targets,
        .ops = ops,
        .meta = meta,
        .jump_targets = jump_targets,
        .wasm_to_bc = wasm_to_bc,
        .args = args,
        .stack_maps = stack_maps,
        .op_capacity = op_capacity,
        .arg_capacity = arg_capacity,
        .map_capacity = map_capacity,
        .temp_base = fn->local_count,
        .const_base = fn->local_count + max_depth,
    };
    ta_bc_control ctrl[TA_CONTROL_DEPTH];
    uint32_t ctrl_count = 1;
    ctrl[0] = (ta_bc_control){.base = 0, .result = fn->type->result, .unreachable = false};

    for (uint32_t pc = 0; pc < fn->count && !builder.failed;) {
        const ta_instruction *op = &fn->instructions[pc];
        ta_bc_control *top = &ctrl[ctrl_count - 1];

        if (targets[pc] && top->unreachable && pc == fn->count - 1 && ctrl_count == 1) {
            top->unreachable = false;
            builder.depth = fn->type->result != TA_VOID ? 1u : 0u;
            builder.pending_start = pc;
            builder.pending_base = builder.depth;
        }
        if (targets[pc] && !top->unreachable) {
            ta_bc_flush(&builder, pc);
            if (builder.failed) break;
            if (builder.op_count >= TA_BC_NO_INDEX) { builder.failed = true; break; }
            wasm_to_bc[pc] = (uint16_t)builder.op_count;
            for (uint32_t j = 0; j < builder.depth; ++j)
                builder.stack[j] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = (uint8_t)(builder.temp_base + j), .kind = TA_SYM_TEMP};
            builder.pending_start = pc;
            builder.pending_base = builder.depth;
        }

        if (op->opcode == TA_OP_BLOCK || op->opcode == TA_OP_LOOP || op->opcode == TA_OP_TRY_TABLE) {
            if (ctrl_count == TA_CONTROL_DEPTH) { builder.failed = true; break; }
            ctrl[ctrl_count++] = (ta_bc_control){.base = builder.depth, .result = (uint8_t)op->number, .unreachable = top->unreachable};
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_IF) {
            if (top->unreachable) {
                if (ctrl_count == TA_CONTROL_DEPTH) { builder.failed = true; break; }
                ctrl[ctrl_count++] = (ta_bc_control){.base = builder.depth, .result = (uint8_t)op->number, .unreachable = true};
                ++pc;
                continue;
            }
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            if (base > 0) {
                ta_bc_canonicalize(&builder, base);
                ta_bc_materialize_below(&builder, base);
            }
            uint8_t cond = builder.stack[base].reg;
            ta_bc_op jmp = {
                .opcode = TA_BC_JMP_FALSE, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                .a = cond, .aux = (uint16_t)op->target,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit_jump(&builder, jmp, info);
            builder.depth = base;
            builder.pending_start = pc + 1u;
            builder.pending_base = base;
            if (ctrl_count == TA_CONTROL_DEPTH) { builder.failed = true; break; }
            ctrl[ctrl_count++] = (ta_bc_control){.base = base, .result = (uint8_t)op->number, .unreachable = false};
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_ELSE) {
            if (ctrl_count <= 1) { builder.failed = true; break; }
            if (!top->unreachable) {
                if (builder.depth == builder.pending_base && pc + 1u - builder.pending_start <= 255u) {
                    ta_bc_canonicalize(&builder, builder.depth);
                    ta_bc_op jmp = {
                        .opcode = TA_BC_JMP, .cost = (uint8_t)(pc + 1u - builder.pending_start), .aux = (uint16_t)op->target,
                    };
                    ta_bc_meta info = ta_bc_meta_at(&builder, pc, builder.depth);
                    ta_bc_emit_jump(&builder, jmp, info);
                } else {
                    ta_bc_flush(&builder, pc);
                    ta_bc_op jmp = {
                        .opcode = TA_BC_JMP, .cost = 1u, .aux = (uint16_t)op->target,
                    };
                    ta_bc_meta info = {.wasm_pc = (uint16_t)pc, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)builder.depth, .base_depth = (uint8_t)builder.depth};
                    ta_bc_emit_jump(&builder, jmp, info);
                }
            }
            builder.depth = top->base;
            top->unreachable = ctrl[ctrl_count - 2].unreachable;
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            for (uint32_t j = 0; j < builder.depth; ++j)
                builder.stack[j] = (ta_sym_slot){.source_pc = (uint16_t)(pc + 1u), .reg = (uint8_t)(builder.temp_base + j), .kind = TA_SYM_TEMP};
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_END) {
            if (ctrl_count == 0) { builder.failed = true; break; }
            bool outer = ctrl_count == 1;
            if (outer) {
                if (!top->unreachable) {
                    bool has_res = fn->type->result != TA_VOID;
                    uint32_t base = ta_bc_prepare_op(&builder, pc, has_res ? 1u : 0u);
                    if (builder.failed) break;
                    uint8_t ret_reg = has_res ? builder.stack[base].reg : 0;
                    ta_bc_op ret = {
                        .opcode = TA_BC_RETURN, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                        .dst = ret_reg, .a = has_res ? 1u : 0u,
                    };
                    ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                    ta_bc_emit(&builder, ret, info);
                }
                --ctrl_count;
                ++pc;
                continue;
            }
            bool was_unreachable = top->unreachable;
            uint8_t result = top->result;
            uint32_t end_depth = top->base + (result != TA_VOID ? 1u : 0u);
            if (!was_unreachable && result != TA_VOID) {
                /* Ensure value-producing block leaves its result in its canonical slot before merge. */
                ta_bc_flush(&builder, pc);
            }
            --ctrl_count;
            builder.depth = end_depth;
            if (was_unreachable) {
                builder.pending_start = pc + 1u;
                builder.pending_base = end_depth;
                for (uint32_t j = 0; j < end_depth; ++j)
                    builder.stack[j] = (ta_sym_slot){.source_pc = (uint16_t)(pc + 1u), .reg = (uint8_t)(builder.temp_base + j), .kind = TA_SYM_TEMP};
            }
            ++pc;
            continue;
        }

        if (top->unreachable) {
            ++pc;
            continue;
        }

        /* Constant-packed tagged word: [i32.const, i64.extend_i32_u, i64.const tag, i64.or]. */
        if (op->packs_word && pc + 4 <= fn->count && !targets[pc + 1] && !targets[pc + 2] && !targets[pc + 3]) {
            if (op->opcode != TA_OP_LOCAL_GET) {
                uint64_t packed = ta_integer_bits(op->number) | fn->instructions[pc + 2].bits;
                uint8_t reg = ta_bc_const(&builder, packed);
                if (builder.failed || builder.depth >= TA_BC_MAX_STACK) { builder.failed = true; break; }
                builder.stack[builder.depth++] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = reg, .kind = TA_SYM_CONST};
                pc += 4u;
                continue;
            }
            uint32_t base = ta_bc_prepare_op(&builder, pc, 0u);
            uint8_t tag_reg = ta_bc_const(&builder, fn->instructions[pc + 2].bits);
            if (builder.failed) break;
            uint32_t next_pc = pc + 4u;
            ta_bc_fuse fuse = ta_bc_check_fuse(&builder, next_pc, true);
            uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
                ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder.temp_base + base);
            if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(&builder, base, dst);
            if (fuse != TA_BC_FUSE_NONE) ++next_pc;
            ta_bc_op pack = {
                .opcode = TA_BC_PACK_WORD, .cost = (uint8_t)(next_pc - builder.pending_start),
                .dst = dst, .a = (uint8_t)op->argument, .b = tag_reg,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, pack, info);
            if (fuse == TA_BC_FUSE_NONE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else if (fuse == TA_BC_FUSE_TEE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = next_pc;
            builder.pending_base = builder.depth;
            pc = next_pc;
            continue;
        }

        /* Fused padded dispatch: [i64.const undef * pad, i32.const supplied, DISPATCH_CALL]. */
        if (op->dispatch_pad != 0) {
            uint32_t pad = op->dispatch_pad;
            bool interior_target = false;
            for (uint32_t k = 1; k <= pad + 1u; ++k)
                if (pc + k >= fn->count || targets[pc + k]) interior_target = true;
            if (!interior_target) {
                uint32_t supplied = (uint32_t)(int32_t)fn->instructions[pc + pad].number;
                const ta_instruction *dispatch_op = &fn->instructions[pc + pad + 1u];
                uint32_t used = supplied + 2u;
                uint32_t base = ta_bc_prepare_op(&builder, pc, used);
                if (builder.failed) break;
                uint8_t regs[TA_BC_MAX_STACK];
                for (uint32_t i = 0; i < used; ++i) regs[i] = builder.stack[base + i].reg;
                uint8_t offset = ta_bc_push_args(&builder, regs, used);
                uint32_t next_pc = pc + pad + 2u;
                if (next_pc - builder.pending_start > 255u) { builder.failed = true; break; }
                uint8_t dst = (uint8_t)(builder.temp_base + base);
                ta_bc_op call = {
                    .opcode = TA_BC_DISPATCH_CALL, .cost = (uint8_t)(next_pc - builder.pending_start),
                    .dst = dst, .a = (uint8_t)supplied, .b = offset, .c = 0,
                    .aux = (uint16_t)dispatch_op->argument,
                };
                ta_bc_meta info = ta_bc_meta_at(&builder, pc + pad + 1u, base);
                ta_bc_emit(&builder, call, info);
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
                builder.pending_start = next_pc;
                builder.pending_base = builder.depth;
                pc = next_pc;
                continue;
            }
        }

        /* Fused module binding read: [global.get flag, call module_initialized, global.get val]. */
        if (op->opcode == TA_OP_GLOBAL_GET && op->global_slot != 0 && op->global_slot <= 255u &&
            pc + 2 < fn->count && !targets[pc + 1] && !targets[pc + 2] &&
            fn->instructions[pc + 1].opcode == TA_OP_CALL &&
            fn->instructions[pc + 1].argument < module->import_count &&
            module->imports[fn->instructions[pc + 1].argument] == TA_INTRINSIC_MODULE_INITIALIZED &&
            fn->instructions[pc + 2].opcode == TA_OP_GLOBAL_GET &&
            fn->instructions[pc + 2].global_slot != 0 && fn->instructions[pc + 2].global_slot <= UINT16_MAX) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 0u);
            if (builder.failed) break;
            uint32_t next_pc = pc + 3u;
            ta_bc_fuse fuse = ta_bc_check_fuse(&builder, next_pc, true);
            uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
                ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder.temp_base + base);
            if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(&builder, base, dst);
            if (fuse != TA_BC_FUSE_NONE) ++next_pc;
            ta_bc_op get = {
                .opcode = TA_BC_GLOBAL_INIT_GET, .cost = (uint8_t)(next_pc - builder.pending_start),
                .dst = dst, .a = (uint8_t)op->global_slot, .aux = (uint16_t)fn->instructions[pc + 2].global_slot,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc + 1u, base);
            ta_bc_emit(&builder, get, info);
            if (fuse == TA_BC_FUSE_NONE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else if (fuse == TA_BC_FUSE_TEE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = next_pc;
            builder.pending_base = builder.depth;
            pc = next_pc;
            continue;
        }

        /* Symbolic pushes (zero runtime cost when consumed by the immediately following op!). */
        if (op->opcode == TA_OP_LOCAL_GET) {
            if (builder.depth >= TA_BC_MAX_STACK) { builder.failed = true; break; }
            builder.stack[builder.depth++] = (ta_sym_slot){
                .source_pc = (uint16_t)pc, .reg = (uint8_t)op->argument, .kind = TA_SYM_LOCAL,
            };
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_I64_CONST || op->opcode == TA_OP_I32_CONST || op->opcode == TA_OP_F64_CONST ||
            (op->opcode == TA_OP_GLOBAL_GET && op->global_slot == 0)) {
            uint64_t bits = (op->opcode == TA_OP_I64_CONST || op->opcode == TA_OP_GLOBAL_GET)
                ? op->bits : (ta_binary64){.number = op->number}.bits;
            uint8_t reg = ta_bc_const(&builder, bits);
            if (builder.failed || builder.depth >= TA_BC_MAX_STACK) { builder.failed = true; break; }
            builder.stack[builder.depth++] = (ta_sym_slot){
                .source_pc = (uint16_t)pc, .reg = reg, .kind = TA_SYM_CONST,
            };
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_F64_REINTERPRET_I64 || op->opcode == TA_OP_I64_REINTERPRET_F64) {
            /* Reinterprets are bit-identical in ta_binary64; cost stays accounted in pending_start. */
            ++pc;
            continue;
        }

        if (op->opcode == TA_OP_LOCAL_SET) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            uint8_t src = builder.stack[base].reg;
            uint8_t dst = (uint8_t)op->argument;
            ta_bc_save_alias(&builder, base, dst);
            ta_bc_op move = {
                .opcode = src == dst ? TA_BC_NOP : TA_BC_MOV,
                .cost = (uint8_t)(pc + 1u - builder.pending_start), .dst = dst, .a = src,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, move, info);
            builder.depth = base;
            builder.pending_start = pc + 1u;
            builder.pending_base = base;
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_LOCAL_TEE) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            uint8_t src = builder.stack[base].reg;
            uint8_t dst = (uint8_t)op->argument;
            ta_bc_save_alias(&builder, base, dst);
            ta_bc_op move = {
                .opcode = src == dst ? TA_BC_NOP : TA_BC_MOV,
                .cost = (uint8_t)(pc + 1u - builder.pending_start), .dst = dst, .a = src,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, move, info);
            builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
            builder.depth = base + 1u;
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_DROP) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            ta_bc_op nop = {.opcode = TA_BC_NOP, .cost = (uint8_t)(pc + 1u - builder.pending_start)};
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, nop, info);
            builder.depth = base;
            builder.pending_start = pc + 1u;
            builder.pending_base = base;
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_GLOBAL_GET) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 0u);
            if (builder.failed || op->global_slot > UINT16_MAX) { builder.failed = true; break; }
            uint32_t next_pc = pc + 1u;
            ta_bc_fuse fuse = ta_bc_check_fuse(&builder, next_pc, true);
            uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
                ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder.temp_base + base);
            if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(&builder, base, dst);
            if (fuse != TA_BC_FUSE_NONE) ++next_pc;
            ta_bc_op get = {
                .opcode = TA_BC_GLOBAL_GET, .cost = (uint8_t)(next_pc - builder.pending_start),
                .dst = dst, .aux = (uint16_t)op->global_slot,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, get, info);
            if (fuse == TA_BC_FUSE_NONE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else if (fuse == TA_BC_FUSE_TEE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = next_pc;
            builder.pending_base = builder.depth;
            pc = next_pc;
            continue;
        }
        if (op->opcode == TA_OP_GLOBAL_SET) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed || op->global_slot > UINT16_MAX) { builder.failed = true; break; }
            ta_bc_op set = {
                .opcode = TA_BC_GLOBAL_SET, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                .a = builder.stack[base].reg, .aux = (uint16_t)op->global_slot,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, set, info);
            builder.depth = base;
            builder.pending_start = pc + 1u;
            builder.pending_base = base;
            ++pc;
            continue;
        }

        /* Unary scalar ops. */
        if (op->opcode == TA_OP_I32_EQZ || op->opcode == TA_OP_I64_EXTEND_I32_U ||
            op->opcode == TA_OP_I32_WRAP_I64 || op->opcode == TA_OP_F64_CONVERT_I32_S ||
            op->opcode == TA_OP_F64_NEG) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            uint8_t src = builder.stack[base].reg;
            if (op->opcode == TA_OP_I32_EQZ) {
                ta_bc_branch_fusion fusion = {0};
                if (ta_bc_can_fuse_branch(&builder, pc + 1u, &fusion)) {
                    if (base > 0) {
                        ta_bc_canonicalize(&builder, base);
                        ta_bc_materialize_below(&builder, base);
                    }
                    uint32_t next_pc = pc + 2u;
                    ta_bc_op jmp = {
                        .opcode = fusion.invert ? TA_BC_JMP_TRUE : TA_BC_JMP_FALSE,
                        .cost = (uint8_t)(next_pc - builder.pending_start),
                        .a = src, .aux = fusion.target,
                    };
                    ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                    ta_bc_emit_jump(&builder, jmp, info);
                    builder.depth = base;
                    builder.pending_start = next_pc;
                    builder.pending_base = base;
                    if (fn->instructions[pc + 1u].opcode == TA_OP_IF) {
                        if (ctrl_count == TA_CONTROL_DEPTH) { builder.failed = true; break; }
                        ctrl[ctrl_count++] = (ta_bc_control){
                            .base = base, .result = (uint8_t)fn->instructions[pc + 1u].number, .unreachable = false,
                        };
                    }
                    pc = next_pc;
                    continue;
                }
            }
            uint8_t code = op->opcode == TA_OP_I32_EQZ ? TA_BC_I32_EQZ :
                op->opcode == TA_OP_I64_EXTEND_I32_U ? TA_BC_I64_EXTEND_I32_U :
                op->opcode == TA_OP_I32_WRAP_I64 ? TA_BC_I32_WRAP_I64 :
                op->opcode == TA_OP_F64_CONVERT_I32_S ? TA_BC_F64_CONVERT_I32_S : TA_BC_F64_NEG;
            uint32_t next_pc = pc + 1u;
            ta_bc_fuse fuse = ta_bc_check_fuse(&builder, next_pc, true);
            uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
                ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder.temp_base + base);
            if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(&builder, base, dst);
            if (fuse != TA_BC_FUSE_NONE) ++next_pc;
            ta_bc_op unary = {
                .opcode = code, .cost = (uint8_t)(next_pc - builder.pending_start), .dst = dst, .a = src,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, unary, info);
            if (fuse == TA_BC_FUSE_NONE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else if (fuse == TA_BC_FUSE_TEE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = next_pc;
            builder.pending_base = builder.depth;
            pc = next_pc;
            continue;
        }

        /* Binary scalar ops + fused compare-and-branch. */
        if (op->opcode == TA_OP_F64_ADD || op->opcode == TA_OP_F64_SUB || op->opcode == TA_OP_F64_MUL ||
            op->opcode == TA_OP_F64_DIV || op->opcode == TA_OP_I64_EQ || op->opcode == TA_OP_I64_NE ||
            op->opcode == TA_OP_I64_OR || ta_bc_is_f64_cmp(op->opcode) || ta_bc_is_i32_arith(op->opcode) ||
            ta_bc_is_i32_cmp(op->opcode)) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 2u);
            if (builder.failed) break;
            uint8_t left = builder.stack[base].reg, right = builder.stack[base + 1u].reg;
            if (op->opcode == TA_OP_I64_EQ || op->opcode == TA_OP_I64_NE ||
                ta_bc_is_f64_cmp(op->opcode) || ta_bc_is_i32_cmp(op->opcode)) {
                ta_bc_branch_fusion fusion = {0};
                if (ta_bc_can_fuse_branch(&builder, pc + 1u, &fusion)) {
                    if (base > 0) {
                        ta_bc_canonicalize(&builder, base);
                        ta_bc_materialize_below(&builder, base);
                    }
                    uint32_t next_pc = pc + 2u;
                    uint8_t jmp_op = (op->opcode == TA_OP_I64_EQ || op->opcode == TA_OP_I64_NE) ? TA_BC_JMP_I64_CMP :
                        ta_bc_is_f64_cmp(op->opcode) ? TA_BC_JMP_F64_CMP : TA_BC_JMP_I32_CMP;
                    ta_bc_op jmp = {
                        .opcode = jmp_op, .cost = (uint8_t)(next_pc - builder.pending_start),
                        .dst = fusion.invert ? 1u : 0u, .a = left, .b = right, .c = op->opcode, .aux = fusion.target,
                    };
                    ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                    ta_bc_emit_jump(&builder, jmp, info);
                    builder.depth = base;
                    builder.pending_start = next_pc;
                    builder.pending_base = base;
                    if (fn->instructions[pc + 1u].opcode == TA_OP_IF) {
                        if (ctrl_count == TA_CONTROL_DEPTH) { builder.failed = true; break; }
                        ctrl[ctrl_count++] = (ta_bc_control){
                            .base = base, .result = (uint8_t)fn->instructions[pc + 1u].number, .unreachable = false,
                        };
                    }
                    pc = next_pc;
                    continue;
                }
            }
            uint8_t code = op->opcode == TA_OP_F64_ADD ? TA_BC_F64_ADD :
                op->opcode == TA_OP_F64_SUB ? TA_BC_F64_SUB :
                op->opcode == TA_OP_F64_MUL ? TA_BC_F64_MUL :
                op->opcode == TA_OP_F64_DIV ? TA_BC_F64_DIV :
                op->opcode == TA_OP_I64_EQ ? TA_BC_I64_EQ :
                op->opcode == TA_OP_I64_NE ? TA_BC_I64_NE :
                op->opcode == TA_OP_I64_OR ? TA_BC_I64_OR :
                ta_bc_is_f64_cmp(op->opcode) ? TA_BC_F64_CMP :
                ta_bc_is_i32_arith(op->opcode) ? TA_BC_I32_ARITH : TA_BC_I32_CMP;
            uint32_t next_pc = pc + 1u;
            ta_bc_fuse fuse = ta_bc_check_fuse(&builder, next_pc, true);
            uint8_t dst = (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE)
                ? (uint8_t)fn->instructions[next_pc].argument : (uint8_t)(builder.temp_base + base);
            if (fuse == TA_BC_FUSE_SET || fuse == TA_BC_FUSE_TEE) ta_bc_save_alias(&builder, base, dst);
            if (fuse != TA_BC_FUSE_NONE) ++next_pc;
            ta_bc_op bin = {
                .opcode = code, .cost = (uint8_t)(next_pc - builder.pending_start),
                .dst = dst, .a = left, .b = right, .c = op->opcode,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, bin, info);
            if (fuse == TA_BC_FUSE_NONE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else if (fuse == TA_BC_FUSE_TEE) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_LOCAL};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = next_pc;
            builder.pending_base = builder.depth;
            pc = next_pc;
            continue;
        }

        /* Control flow: BR, BR_IF, BR_TABLE, RETURN. */
        if (op->opcode == TA_OP_BR) {
            if (op->target == TA_NO_TARGET) {
                bool has_res = fn->type->result != TA_VOID;
                uint32_t base = ta_bc_prepare_op(&builder, pc, has_res ? 1u : 0u);
                if (builder.failed) break;
                uint8_t ret_reg = has_res ? builder.stack[base].reg : 0;
                ta_bc_op ret = {
                    .opcode = TA_BC_RETURN, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                    .dst = ret_reg, .a = has_res ? 1u : 0u,
                };
                ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                ta_bc_emit(&builder, ret, info);
            } else if (!op->carries_value) {
                if (builder.depth == builder.pending_base && pc + 1u - builder.pending_start <= 255u) {
                    ta_bc_canonicalize(&builder, builder.depth);
                    ta_bc_op jmp = {.opcode = TA_BC_JMP, .cost = (uint8_t)(pc + 1u - builder.pending_start), .aux = (uint16_t)op->target};
                    ta_bc_meta info = ta_bc_meta_at(&builder, pc, builder.depth);
                    ta_bc_emit_jump(&builder, jmp, info);
                } else {
                    ta_bc_flush(&builder, pc);
                    ta_bc_op jmp = {.opcode = TA_BC_JMP, .cost = 1u, .aux = (uint16_t)op->target};
                    ta_bc_meta info = {.wasm_pc = (uint16_t)pc, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)builder.depth, .base_depth = (uint8_t)builder.depth};
                    ta_bc_emit_jump(&builder, jmp, info);
                }
            } else {
                uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
                if (builder.failed) break;
                if (op->block_end > 0) {
                    ta_bc_canonicalize(&builder, op->block_end);
                    ta_bc_materialize_below(&builder, op->block_end);
                }
                uint8_t val = builder.stack[base].reg;
                uint8_t target_slot = (uint8_t)(builder.temp_base + op->block_end);
                ta_bc_op jmp = {
                    .opcode = TA_BC_JMP, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                    .dst = target_slot, .a = val, .c = target_slot != val ? 1u : 0u,
                    .aux = (uint16_t)op->target,
                };
                ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                ta_bc_emit_jump(&builder, jmp, info);
            }
            top->unreachable = true;
            builder.depth = top->base;
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_BR_IF && !op->carries_value && op->target != TA_NO_TARGET && op->target < fn->count) {
            uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
            if (builder.failed) break;
            if (base > 0) {
                ta_bc_canonicalize(&builder, base);
                ta_bc_materialize_below(&builder, base);
            }
            ta_bc_op jmp = {
                .opcode = TA_BC_JMP_TRUE, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                .a = builder.stack[base].reg, .aux = (uint16_t)op->target,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit_jump(&builder, jmp, info);
            builder.depth = base;
            builder.pending_start = pc + 1u;
            builder.pending_base = base;
            ++pc;
            continue;
        }
        if (op->opcode == TA_OP_BR_TABLE) {
            bool simple = !op->carries_value;
            for (uint32_t k = 0; simple && k <= op->argument; ++k)
                if (op->jumps[k].target == TA_NO_TARGET || op->jumps[k].target >= fn->count)
                    simple = false;
            if (simple) {
                uint32_t base = ta_bc_prepare_op(&builder, pc, 1u);
                if (builder.failed) break;
                if (base > 0) {
                    ta_bc_canonicalize(&builder, base);
                    ta_bc_materialize_below(&builder, base);
                }
                ta_bc_op tbl = {
                    .opcode = TA_BC_BR_TABLE, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                    .a = builder.stack[base].reg, .aux = (uint16_t)pc,
                };
                ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                ta_bc_emit(&builder, tbl, info);
                top->unreachable = true;
                builder.depth = top->base;
                builder.pending_start = pc + 1u;
                builder.pending_base = builder.depth;
                ++pc;
                continue;
            }
        }
        if (op->opcode == TA_OP_RETURN) {
            bool has_res = fn->type->result != TA_VOID;
            uint32_t base = ta_bc_prepare_op(&builder, pc, has_res ? 1u : 0u);
            if (builder.failed) break;
            uint8_t ret_reg = has_res ? builder.stack[base].reg : 0;
            ta_bc_op ret = {
                .opcode = TA_BC_RETURN, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                .dst = ret_reg, .a = has_res ? 1u : 0u,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, ret, info);
            top->unreachable = true;
            builder.depth = top->base;
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            ++pc;
            continue;
        }

        /* Unpadded DISPATCH_CALL (supplied == dispatch_arity, pad == 0). */
        if (op->opcode == TA_OP_DISPATCH_CALL && op->argument <= UINT16_MAX) {
            const ta_type *type = builder.module->functions[op->argument].type;
            uint32_t width = type->count;
            if (width >= 3u && builder.depth >= width &&
                builder.stack[builder.depth - 1u].kind == TA_SYM_CONST) {
                uint8_t sup_reg = builder.stack[builder.depth - 1u].reg;
                double sup_num = builder.constants[sup_reg - builder.const_base];
                uint32_t arity = width - 3u;
                if (sup_num == (double)arity) {
                    uint32_t supplied = arity;
                    uint32_t used = supplied + 2u;
                    uint32_t base = ta_bc_prepare_op(&builder, pc, width);
                    if (builder.failed) break;
                    uint8_t regs[TA_BC_MAX_STACK];
                    for (uint32_t i = 0; i < used; ++i) regs[i] = builder.stack[base + i].reg;
                    uint8_t offset = ta_bc_push_args(&builder, regs, used);
                    uint32_t next_pc = pc + 1u;
                    if (next_pc - builder.pending_start <= 255u) {
                        uint8_t dst = (uint8_t)(builder.temp_base + base);
                        ta_bc_op call = {
                            .opcode = TA_BC_DISPATCH_CALL, .cost = (uint8_t)(next_pc - builder.pending_start),
                            .dst = dst, .a = (uint8_t)supplied, .b = offset, .c = 0,
                            .aux = (uint16_t)op->argument,
                        };
                        ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
                        ta_bc_emit(&builder, call, info);
                        builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                        builder.depth = base + 1u;
                        builder.pending_start = next_pc;
                        builder.pending_base = builder.depth;
                        pc = next_pc;
                        continue;
                    }
                }
            }
        }

        /* Calls: intrinsics and direct guest calls. */
        if (op->opcode == TA_OP_CALL) {
            if (op->argument < module->import_count) {
                pc = ta_bc_emit_intrinsic(&builder, pc, module->imports[op->argument]);
                continue;
            }
            const ta_type *type = module->functions[op->argument].type;
            uint32_t argc = type->count;
            bool has_res = type->result != TA_VOID;
            uint32_t base = ta_bc_prepare_op(&builder, pc, argc);
            if (builder.failed || op->argument > UINT16_MAX) { builder.failed = true; break; }
            uint8_t regs[TA_BC_MAX_STACK];
            for (uint32_t i = 0; i < argc; ++i) regs[i] = builder.stack[base + i].reg;
            uint8_t arg_a = argc >= 1 ? regs[0] : 0;
            uint8_t arg_b = argc >= 2 ? regs[1] : 0;
            if (argc > 2u) {
                arg_a = ta_bc_push_args(&builder, regs, argc);
                arg_b = 0;
            }
            uint8_t dst = has_res ? (uint8_t)(builder.temp_base + base) : 0;
            ta_bc_op call = {
                .opcode = TA_BC_CALL_GUEST, .cost = (uint8_t)(pc + 1u - builder.pending_start),
                .dst = dst, .a = arg_a, .b = arg_b, .c = (uint8_t)(argc | (has_res ? 0x80u : 0u)),
                .aux = (uint16_t)op->argument,
            };
            ta_bc_meta info = ta_bc_meta_at(&builder, pc, base);
            ta_bc_emit(&builder, call, info);
            if (has_res) {
                builder.stack[base] = (ta_sym_slot){.source_pc = (uint16_t)pc, .reg = dst, .kind = TA_SYM_TEMP};
                builder.depth = base + 1u;
            } else {
                builder.depth = base;
            }
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            ++pc;
            continue;
        }

        /* Fallback to WASM interpreter for rare opcodes (THROW, RETHROW, CALL_INDIRECT, MEMORY_*, etc.). */
        if (op->opcode == TA_OP_UNREACHABLE || op->opcode == TA_OP_THROW ||
            op->opcode == TA_OP_BR_TABLE) {
            ta_bc_flush(&builder, pc);
            ta_bc_op fb = {.opcode = TA_BC_FALLBACK, .cost = 1u};
            ta_bc_meta info = {.wasm_pc = (uint16_t)pc, .stack_map = TA_BC_NO_INDEX, .throw_delta = 0, .entry_depth = (uint8_t)builder.depth, .base_depth = (uint8_t)builder.depth};
            ta_bc_emit(&builder, fb, info);
            top->unreachable = true;
            builder.depth = top->base;
            builder.pending_start = pc + 1u;
            builder.pending_base = builder.depth;
            ++pc;
            continue;
        }
        ta_wasm_effect effect = ta_bc_wasm_effect(module, op);
        if (!effect.known) {
            /* Unhandled BR_IF carrying value or unknown op: fallback cleanly if possible, else abort. */
            if (op->opcode == TA_OP_BR_IF) {
                ta_bc_emit_fallback(&builder, pc, (ta_wasm_effect){1u, 0u, true});
                ++pc;
                continue;
            }
            builder.failed = true;
            break;
        }
        ta_bc_emit_fallback(&builder, pc, effect);
        ++pc;
    }

    /* Patch forward jump targets from WASM PCs to bytecode indices and validate br_table. */
    for (uint32_t i = 0; i < builder.op_count && !builder.failed; ++i) {
        if (ops[i].opcode == TA_BC_BR_TABLE) {
            const ta_instruction *tbl = &fn->instructions[ops[i].aux];
            for (uint32_t k = 0; k <= tbl->argument; ++k) {
                uint32_t dest = tbl->jumps[k].target;
                if (dest >= fn->count || wasm_to_bc[dest] == TA_BC_NO_INDEX) {
                    builder.failed = true;
                    break;
                }
            }
            continue;
        }
        if (jump_targets[i] == TA_BC_NO_INDEX) continue;
        uint16_t target_wasm = jump_targets[i];
        if (target_wasm >= fn->count || wasm_to_bc[target_wasm] == TA_BC_NO_INDEX) {
            builder.failed = true;
            break;
        }
        ops[i].aux = wasm_to_bc[target_wasm];
    }

    if (builder.failed || builder.op_count == 0) {
        arena->used = before;
        return;
    }

    /* Compact arrays into the module arena and install on fn. */
    double *constants = NULL;
    if (builder.const_count != 0) {
        constants = ta_allocate(arena, builder.const_count * sizeof *constants, _Alignof(double));
        if (!constants) { arena->used = before; return; }
        ta_copy(constants, builder.constants, builder.const_count * sizeof *constants);
    }
    fn->bc = ops;
    fn->bc_meta = meta;
    fn->bc_args = args;
    fn->bc_stack_maps = stack_maps;
    fn->wasm_to_bc = wasm_to_bc;
    fn->bc_count = builder.op_count;
    fn->blocks = NULL;
    fn->constants = constants;
    fn->constant_count = builder.const_count;
    fn->root_count = fn->local_count + max_depth;
    fn->const_base = builder.const_base;
    fn->frame_width = builder.const_base + builder.const_count;
}
