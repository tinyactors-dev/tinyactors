/* Backend A: direct IR-to-register-bytecode emitter (docs/ir.md).
 *
 * Walks an optimized, representation-checked ta_ir tree directly into compact 8-byte
 * ta_bc_op instructions, deduplicated 64-bit constants, operand-list bytes, and register-PC
 * source positions, and a table of try_table catches, without emitting or re-decoding
 * WebAssembly. Constants past the frame's register window go to a pool TA_BC_CONST loads from.
 * A frame or instruction stream outside the backend's limits is refused at compilation;
 * native execution never falls back to a WebAssembly body. */

#define TA_IR_BACKEND_CODES
#include "ir.h"

enum {
    TA_BC_CONST_TAG = 0x8000u,
    /* A temporary's register while the walk runs: its index above TA_BC_TEMP_BASE. The payload puts
     * the temporaries after every local the function has once it is written, so a function written
     * as several trees (ta_bc_series) can take locals after an earlier tree took temporaries. */
    TA_BC_TEMP_BASE = 0x4000u,
    TA_BC_NO_REG = 0xffffu,
    /* A value destination that is returned: the if's arms emit their return in place. */
    TA_BC_RETURN_HINT = 0xfffeu,
    TA_BC_MAX_FRAME = 255u,
    /* The instructions a jump's 16-bit aux addresses; a function of more has far jumps
     * (ta_bc_emit_op), up to TA_BC_MAX_FAR_OPS. */
    TA_BC_MAX_OPS = 0xfffeu,
    TA_BC_MAX_FAR_OPS = 0x10000000u,
    TA_BC_MAX_ARGS = 0xffffu,
    TA_BC_MAY_WRITE_LIMIT = 64u,
    /* The registers a function's constants leave for its temporaries; past them a constant is
     * pooled (TA_BC_CONST). */
    TA_BC_TEMP_RESERVE = 32u,
    /* The cases a br_table compares the index with in turn; past them it is a table (TA_BC_JMP_TABLE). */
    TA_BC_COMPARED_CASES = 32u,
    /* A function's locals past the first TA_BC_WIDE_LOCALS are wide slots: past the 8-bit register
     * window, read and written by TA_BC_WIDE_GET and TA_BC_WIDE_SET (16-bit aux). The window then ends
     * with the constants, and the wide slots start at TA_BC_MAX_FRAME. */
    TA_BC_WIDE_LOCALS = 224u,
    TA_BC_MAX_WIDE_FRAME = 0xffffu,
    /* The locals a function written as several trees (ta_bc_series) is taken to add after the
     * current tree when its constants are placed, before wider slots are needed. */
    TA_BC_SERIES_GROWTH = 64u,
    /* The operand lists ta_bc_push_args remembers to share, by hash. */
    TA_BC_ARG_LISTS = 64u,
};

typedef struct {
    uint8_t opcode;
    uint8_t cost;
    uint16_t destination;
    uint16_t first;
    uint16_t second;
    uint16_t third;
    bool reachable;
    bool intrinsic; /* auxiliary is an intrinsic import slot, fixed up at serialization. */
    uint32_t auxiliary; /* A jump's target or a pooled constant's index: 32 bits until written. */
} ta_bc_raw_op;

typedef struct {
    uint32_t node;
    uint32_t start_pc;
    uint32_t patch_head;
    uint16_t result_register;
    bool is_loop;
    bool has_result;
} ta_bc_label;

typedef struct {
    uint32_t op_index;
    uint32_t next;
} ta_bc_patch;

typedef struct {
    uint32_t node;
    uint32_t child;
    uint32_t else_jump;
    uint32_t end_jump;
    uint16_t hint;
    uint16_t saved_temp;
    uint16_t label_index;
    uint8_t phase;
    uint8_t flags;
} ta_bc_frame;

typedef struct {
    uint32_t op_index;
    uint32_t function;
} ta_bc_pending_call;

/* A try_table's catch: the ops it covers, and its label's index until the label's end resolves it
 * to the op the catch goes on at. */
typedef struct {
    uint32_t start;
    uint32_t end;
    uint32_t label_index;
    uint32_t target;
    uint16_t destination;
    uint16_t tag;
    bool resolved;
} ta_bc_raw_handler;

typedef struct {
    uint32_t op_index;
    uint32_t source;
    uint32_t offset;
} ta_bc_pending_site;

typedef struct {
    const ta_ir *ir;
    ta_body *body;
    ta_arena *arena;
    ta_bc_raw_op *ops;
    uint32_t op_count;
    uint32_t op_capacity;
    uint16_t *args;
    uint32_t arg_count;
    uint32_t arg_capacity;
    uint32_t arg_lists[TA_BC_ARG_LISTS]; /* One past a list's offset, or 0 (ta_bc_push_args). */
    uint64_t *constants;
    uint32_t constant_count;
    uint64_t *pool;
    uint32_t pool_count;
    uint32_t pool_capacity;
    /* The pool by value (ta_bc_pool_slot): pool_mask + 1 entries, more than pool_capacity, each
     * TA_BC_NO_POOL or an index in pool. */
    uint32_t *pool_slots;
    uint32_t pool_mask;
    ta_bc_pending_call *calls;
    uint32_t call_count;
    uint32_t call_capacity;
    ta_bc_pending_site *sites;
    uint32_t site_count;
    uint32_t site_capacity;
    /* The walk's stacks: each holds at most one entry per IR node, so limit is the node count. */
    uint32_t limit;
    ta_bc_frame *stack;
    ta_bc_label *labels;
    uint32_t label_count;
    ta_bc_patch *patches;
    uint32_t patch_count;
    ta_bc_raw_handler *handlers; /* In the order their bodies end: innermost first. */
    uint32_t handler_count;
    uint16_t *eval_registers;
    uint32_t eval_count;
    uint32_t local_count; /* The locals in registers: at most TA_BC_WIDE_LOCALS. */
    uint32_t local_slots; /* The local register slots the frame keeps after coalescing. */
    uint32_t total_locals; /* All of them: the ones past local_count are wide slots. */
    /* Each local's frame slot from liveness coalescing (ta_bc_coalesce_locals), or NULL when no
     * interval proof was available (a function written as several trees). */
    const uint16_t *coalesced;
    /* The function's local lifetimes (ta_frame_interval) and each node's continuation step
     * position: a scalar result reuses an operand's local slot when no local mapped to that slot
     * is live or written after it. NULL when no interval proof was available. */
    const uint32_t *positions;
    const uint32_t *slot_last;
    uint32_t temp_top;
    uint32_t max_temp;
    /* The most temporaries live where the function suspends (a generator's start, yield or yield*,
     * an async function's start): its saved frame keeps its locals and that many. */
    uint32_t suspended_temps;
    /* The registers the constants leave for temporaries: TA_BC_TEMP_RESERVE, or what an earlier
     * walk of the function found it needs (ta_ir_emit_bc). */
    uint32_t temp_reserve;
    /* A function of more instructions than a jump's aux addresses: its jumps are far ones. */
    bool far;
    bool flow_ended;
    bool declined;
} ta_bc_emitter;

static bool ta_bc_is_branch_cmp(uint8_t opcode)
{
    return opcode == TA_OP_I64_EQ || opcode == TA_OP_I64_NE ||
           ta_bc_is_f64_cmp(opcode) || ta_bc_is_i32_cmp(opcode);
}

static bool ta_bc_is_value_type(uint8_t type)
{
    return type != TA_VOID && type != TA_IR_NEVER;
}

static uint16_t ta_bc_alloc_temp(ta_bc_emitter *emitter)
{
    if (emitter->temp_top - TA_BC_TEMP_BASE >= TA_BC_MAX_FRAME) {
        emitter->declined = true;
        return 0;
    }
    uint16_t slot = (uint16_t)emitter->temp_top++;
    if (emitter->temp_top > emitter->max_temp) emitter->max_temp = emitter->temp_top;
    return slot;
}

static uint16_t ta_bc_choose_destination(ta_bc_emitter *emitter, uint16_t hint)
{
    return hint != TA_BC_NO_REG && hint != TA_BC_RETURN_HINT ? hint : ta_bc_alloc_temp(emitter);
}

/* Whether an operand of an enclosing expression still reads this register: a local fetched
 * before a later sibling was evaluated stays live in that slot until the enclosing operation. */
static bool ta_bc_register_held(const ta_bc_emitter *emitter, uint16_t reg)
{
    for (uint32_t index = 0; index < emitter->eval_count; ++index)
        if (emitter->eval_registers[index] == reg) return true;
    return false;
}

typedef struct {
    uint16_t hint;
    uint32_t node;
    const uint16_t *operands;
    uint32_t count;
} ta_bc_scalar_request;

/* A scalar result reuses a dying operand's local slot instead of taking a fresh temporary: the
 * instruction reads its operands before writing its destination, the operand's local has no live
 * value or later write at this point in the function's existing lifetime proof, and no enclosing
 * expression holds that register. Constants and temporaries are not candidates here; temporaries
 * are already reused through temp_top. */
static uint16_t ta_bc_scalar_destination(ta_bc_emitter *emitter, ta_bc_scalar_request request)
{
    if (request.hint != TA_BC_NO_REG && request.hint != TA_BC_RETURN_HINT) return request.hint;
    if (emitter->positions != NULL) {
        uint32_t position = emitter->positions[request.node];
        for (uint32_t index = 0; index < request.count; ++index) {
            uint16_t reg = request.operands[index];
            if (reg < emitter->local_slots && emitter->slot_last[reg] < position &&
                !ta_bc_register_held(emitter, reg)) return reg;
        }
    }
    return ta_bc_alloc_temp(emitter);
}

/* The register a local in the window lives in: the slot liveness coalescing gave it while both
 * locals are in the window, else its own. */
static uint16_t ta_bc_local_register(const ta_bc_emitter *emitter, uint32_t local)
{
    if (emitter->coalesced == NULL || local >= emitter->local_count) return (uint16_t)local;
    uint16_t shared = emitter->coalesced[local];
    return shared < emitter->local_slots ? shared : (uint16_t)local;
}

/* Each local register slot's latest live position and latest write position, from the function's
 * existing local intervals and continuation positions: a scalar result may take a slot that no
 * local mapped to it is live in or writes at or after the instruction. */
static void ta_bc_slot_liveness(ta_bc_emitter *emitter, const ta_ir_continuation_outputs *outputs, uint32_t *last)
{
    if (outputs->positions == NULL) return;
    emitter->positions = outputs->positions;
    emitter->slot_last = last;
    for (uint32_t local = 0; local < emitter->local_count; ++local) {
        const ta_frame_interval *range = &outputs->live->intervals[local];
        uint16_t slot = ta_bc_local_register(emitter, local);
        if (range->first != UINT32_MAX && range->last > last[slot]) last[slot] = range->last;
    }
    for (uint32_t at = 0; at < outputs->plan->count; ++at) {
        const ta_continuation_step *step = &outputs->plan->steps[at];
        uint32_t position = emitter->positions[step->node];
        if (step->kind == TA_IR_CALL_MULTI) {
            const ta_ir_node *call = &emitter->ir->nodes[step->node];
            for (uint32_t child = call->first; child != 0; child = emitter->ir->nodes[child].next) {
                const ta_ir_node *target = &emitter->ir->nodes[child];
                if (target->kind != TA_IR_LOCAL_TARGET || target->index >= emitter->local_count) continue;
                uint16_t slot = ta_bc_local_register(emitter, target->index);
                if (position > last[slot]) last[slot] = position;
            }
            continue;
        }
        if (step->kind != TA_IR_LOCAL_SET && step->kind != TA_IR_LOCAL_TEE) continue;
        const ta_ir_node *entry = &emitter->ir->nodes[step->node];
        if (entry->index >= emitter->local_count) continue;
        uint16_t slot = ta_bc_local_register(emitter, entry->index);
        if (position > last[slot]) last[slot] = position;
    }
}

static uint32_t ta_bc_emit_op(ta_bc_emitter *emitter, ta_bc_raw_op op);

/* A temporary TA_BC_CONST loads the pooled constant into: a constant past the register window. */
static const uint32_t TA_BC_NO_POOL = UINT32_MAX;

/* The slot of bits in the pool's index: the one holding its pool entry, or the empty one it goes in. */
static uint32_t ta_bc_pool_slot(const ta_bc_emitter *emitter, uint64_t bits)
{
    uint64_t hash = bits * UINT64_C(0x9e3779b97f4a7c15);
    uint32_t slot = (uint32_t)(hash >> 32) & emitter->pool_mask;
    while (emitter->pool_slots[slot] != TA_BC_NO_POOL && emitter->pool[emitter->pool_slots[slot]] != bits)
        slot = (slot + 1) & emitter->pool_mask;
    return slot;
}

/* The pool's index for capacity entries in slots, from the pool's entries so far. */
static void ta_bc_pool_index(ta_bc_emitter *emitter, uint32_t *slots, uint32_t slot_count)
{
    emitter->pool_slots = slots;
    emitter->pool_mask = slot_count - 1;
    for (uint32_t slot = 0; slot < slot_count; ++slot) slots[slot] = TA_BC_NO_POOL;
    for (uint32_t index = 0; index < emitter->pool_count; ++index)
        slots[ta_bc_pool_slot(emitter, emitter->pool[index])] = index;
}

/* The index's size for capacity pool entries: a power of two above it, so a slot is always empty.
 * No larger: the walk's block holds it, and a block too large for the scratch makes emission fail.
 * Pools fill far less than their capacity, so probes stay short. */
static uint32_t ta_bc_pool_slots(uint32_t capacity)
{
    uint32_t count = 16;
    while (count <= capacity && count < (UINT32_C(1) << 31)) count *= 2;
    return count;
}

static __attribute__((noinline)) uint16_t ta_bc_pool_constant(ta_bc_emitter *emitter, uint64_t bits)
{
    uint32_t slot = ta_bc_pool_slot(emitter, bits), index = emitter->pool_slots[slot];
    if (index == TA_BC_NO_POOL) {
        if (emitter->pool_count >= emitter->pool_capacity) {
            emitter->declined = true;
            return 0;
        }
        index = emitter->pool_count;
        emitter->pool_slots[slot] = index;
        emitter->pool[emitter->pool_count++] = bits;
    }
    uint16_t loaded = ta_bc_alloc_temp(emitter);
    ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_CONST, .destination = loaded, .auxiliary = index});
    return loaded;
}

/* A constant's register: one of the frame's while the function's locals leave room for it and
 * TA_BC_TEMP_RESERVE temporaries, else a pooled one's temporary. A function written as several
 * trees (ta_bc_series) can take locals until its last tree: its constants leave room for
 * TA_BC_SERIES_GROWTH more than the current tree has, up to a window of TA_BC_WIDE_LOCALS. */
static uint16_t ta_bc_add_constant(ta_bc_emitter *emitter, uint64_t bits)
{
    for (uint32_t index = 0; index < emitter->constant_count; ++index)
        if (emitter->constants[index] == bits) return (uint16_t)(TA_BC_CONST_TAG | index);
    uint32_t locals = emitter->local_slots;
    if (emitter->body->bc_series)
        locals = locals + TA_BC_SERIES_GROWTH < TA_BC_WIDE_LOCALS ? locals + TA_BC_SERIES_GROWTH : TA_BC_WIDE_LOCALS;
    if (locals + emitter->temp_reserve + emitter->constant_count >= TA_BC_MAX_FRAME)
        return ta_bc_pool_constant(emitter, bits);
    uint32_t index = emitter->constant_count++;
    emitter->constants[index] = bits;
    return (uint16_t)(TA_BC_CONST_TAG | index);
}

static uint8_t ta_bc_op_cost(const ta_bc_raw_op *op)
{
    switch (op->opcode) {
        case TA_BC_NOP:
            return 1u;
        case TA_BC_MOV:
        case TA_BC_WIDE_GET:
        case TA_BC_WIDE_SET:
        case TA_BC_CONST:
        case TA_BC_GLOBAL_GET:
        case TA_BC_GLOBAL_SET:
        case TA_BC_JMP:
        case TA_BC_JMP_FALSE:
        case TA_BC_JMP_TRUE:
        case TA_BC_JMP_FAR:
        case TA_BC_JMP_FALSE_FAR:
        case TA_BC_JMP_TRUE_FAR:
        case TA_BC_RETURN:
        case TA_BC_THROW:
        case TA_BC_TRAP:
        case TA_BC_F64_NEG:
        case TA_BC_I32_EQZ:
        case TA_BC_I64_EXTEND_I32_U:
        case TA_BC_I32_WRAP_I64:
        case TA_BC_F64_CONVERT_I32_S:
            return 2u;
        case TA_BC_GLOBAL_INIT_GET:
        case TA_BC_PACK_WORD:
        case TA_BC_F64_ADD: case TA_BC_F64_SUB: case TA_BC_F64_MUL: case TA_BC_F64_DIV:
        case TA_BC_F64_CMP: case TA_BC_I32_ARITH: case TA_BC_I32_CMP:
        case TA_BC_I64_EQ: case TA_BC_I64_NE: case TA_BC_I64_OR:
            return 4u;
        case TA_BC_JMP_I64_CMP:
        case TA_BC_JMP_F64_CMP:
        case TA_BC_JMP_I32_CMP:
        case TA_BC_JMP_I64_CMP_FAR:
        case TA_BC_JMP_F64_CMP_FAR:
        case TA_BC_JMP_I32_CMP_FAR:
            return 4u;
        case TA_BC_FAR_TARGET:
            return 1u; /* Never runs: the loader refuses an instruction of no cost. */
        case TA_BC_DISPATCH_CALL: {
            uint32_t total = (uint32_t)op->first + (uint32_t)op->second + 4u;
            return (uint8_t)(total > 255u ? 255u : total);
        }
        case TA_BC_CALL_INTRINSIC:
        case TA_BC_CALL_GUEST: {
            uint32_t total = (uint32_t)(op->third & 0x7fu) + 2u;
            return (uint8_t)(total > 255u ? 255u : total);
        }
        case TA_BC_RETURN_MULTI:
            return (uint8_t)((uint32_t)op->first + 1u > 255u ? 255u : (uint32_t)op->first + 1u);
        case TA_BC_CALL_GUEST_MULTI: {
            uint32_t total = (uint32_t)op->third + (uint32_t)op->destination + 2u;
            return (uint8_t)(total > 255u ? 255u : total);
        }
        case TA_BC_SHAPE_WRITE:
        case TA_BC_SHAPE_LITERAL: {
            uint32_t total = (uint32_t)op->second + 2u;
            return (uint8_t)(total > 255u ? 255u : total);
        }
        default:
            return 3u;
    }
}

/* The instructions a function can have: those a jump's aux addresses, or with far jumps more. */
static uint32_t ta_bc_op_limit(const ta_bc_emitter *emitter)
{
    return emitter->far ? TA_BC_MAX_FAR_OPS : TA_BC_MAX_OPS;
}

static bool ta_bc_is_jump(uint8_t opcode)
{
    return (opcode >= TA_BC_JMP && opcode <= TA_BC_JMP_I32_CMP) || (opcode >= TA_BC_JMP_FAR && opcode <= TA_BC_JMP_I32_CMP_FAR);
}

/* Appends an instruction; with far jumps, a jump becomes its far form, followed by the
 * TA_BC_FAR_TARGET its target is written into. Its index, which a patch or a call names. */
static uint32_t ta_bc_emit_op(ta_bc_emitter *emitter, ta_bc_raw_op op)
{
    if (emitter->declined) return 0;
    bool far = emitter->far && op.opcode >= TA_BC_JMP && op.opcode <= TA_BC_JMP_I32_CMP;
    if (emitter->op_count + far >= emitter->op_capacity || emitter->op_count + far >= ta_bc_op_limit(emitter)) {
        emitter->declined = true;
        return 0;
    }
    if (far) op.opcode = (uint8_t)(op.opcode - TA_BC_JMP + TA_BC_JMP_FAR);
    op.cost = ta_bc_op_cost(&op);
    op.reachable = !emitter->flow_ended;
    if (op.opcode == TA_BC_RETURN || op.opcode == TA_BC_RETURN_MULTI || op.opcode == TA_BC_THROW || op.opcode == TA_BC_TRAP ||
        op.opcode == TA_BC_JMP || op.opcode == TA_BC_JMP_FAR || op.opcode == TA_BC_JMP_TABLE)
        emitter->flow_ended = true;
    uint32_t index = emitter->op_count++;
    emitter->ops[index] = op;
    if (far) emitter->ops[emitter->op_count++] = (ta_bc_raw_op){.opcode = TA_BC_FAR_TARGET, .cost = 1u};
    return index;
}

/* Flow stays ended through dead instructions, until a reachable branch lands here. */
static bool ta_bc_flow_ended(const ta_bc_emitter *emitter)
{
    return emitter->flow_ended;
}

/* An operand list's offset in the function's lists. A list written before with the same registers is
 * shared (the lists are read-only and remapped register by register), found through a small table of
 * the lists last written by hash: a run of calls that differ only in what they load into the same
 * temporaries (a class's thousands of private names) takes one list, not one per call. */
static uint16_t ta_bc_push_args(ta_bc_emitter *emitter, const uint16_t *registers, uint32_t count)
{
    if (emitter->declined || count > 127u) {
        emitter->declined = true;
        return 0;
    }
    uint16_t list[127];
    uint16_t dead = TA_BC_NO_REG;
    uint32_t hash = count;
    for (uint32_t index = 0; index < count; ++index) {
        uint16_t reg = registers[index];
        /* No value: an operand that never completes (it throws), so the instruction never runs; a
         * register nothing writes stands in for it. */
        if (reg == TA_BC_NO_REG) reg = dead = dead == TA_BC_NO_REG ? ta_bc_alloc_temp(emitter) : dead;
        list[index] = reg;
        hash = (hash ^ reg) * 0x01000193u;
    }
    uint32_t *seen = &emitter->arg_lists[(hash >> 7) & (TA_BC_ARG_LISTS - 1u)];
    if (*seen != 0) {
        uint32_t start = *seen - 1u;
        bool same = start + count <= emitter->arg_count;
        for (uint32_t index = 0; same && index < count; ++index) same = emitter->args[start + index] == list[index];
        if (same) return (uint16_t)start;
    }
    if (emitter->arg_count + count > emitter->arg_capacity) {
        emitter->declined = true;
        return 0;
    }
    uint16_t start = (uint16_t)emitter->arg_count;
    for (uint32_t index = 0; index < count; ++index) emitter->args[emitter->arg_count++] = list[index];
    *seen = start + 1u;
    return start;
}

static void ta_bc_record_site(ta_bc_emitter *emitter, uint32_t op_index, uint32_t token_site)
{
    const ta_place *place = emitter->body->place;
    if (emitter->declined || token_site == 0 || place == NULL || emitter->body->library) return;
    uint32_t offset = token_site - 1u;
    if (emitter->site_count > 0) {
        const ta_bc_pending_site *last = &emitter->sites[emitter->site_count - 1u];
        if ((last->source == place->source_index && last->offset == offset) || last->op_index == op_index)
            return;
    }
    if (emitter->site_count >= emitter->site_capacity) {
        emitter->declined = true;
        return;
    }
    emitter->sites[emitter->site_count++] = (ta_bc_pending_site){
        .op_index = op_index,
        .source = place->source_index,
        .offset = offset,
    };
}

static void ta_bc_record_call(ta_bc_emitter *emitter, uint32_t op_index, uint32_t function)
{
    if (emitter->declined) return;
    if (emitter->call_count >= emitter->call_capacity) {
        emitter->declined = true;
        return;
    }
    emitter->calls[emitter->call_count++] = (ta_bc_pending_call){
        .op_index = op_index,
        .function = function,
    };
}

static void ta_bc_add_patch(ta_bc_emitter *emitter, uint32_t label_index, uint32_t op_index)
{
    if (emitter->declined) return;
    if (emitter->patch_count >= emitter->limit) {
        emitter->declined = true;
        return;
    }
    uint32_t slot = emitter->patch_count++;
    emitter->patches[slot] = (ta_bc_patch){
        .op_index = op_index,
        .next = emitter->labels[label_index].patch_head,
    };
    emitter->labels[label_index].patch_head = slot + 1u;
}

static void ta_bc_resolve_patches(ta_bc_emitter *emitter, uint32_t label_index, uint32_t target_pc)
{
    if (emitter->declined) return;
    if (target_pc >= ta_bc_op_limit(emitter)) {
        emitter->declined = true;
        return;
    }
    for (uint32_t head = emitter->labels[label_index].patch_head; head != 0;) {
        const ta_bc_patch *patch = &emitter->patches[head - 1u];
        emitter->ops[patch->op_index].auxiliary = target_pc;
        if (target_pc == emitter->op_count && emitter->ops[patch->op_index].reachable)
            emitter->flow_ended = false;
        head = patch->next;
    }
    for (uint32_t index = emitter->handler_count; index > 0; --index) {
        ta_bc_raw_handler *handler = &emitter->handlers[index - 1u];
        if (handler->resolved || handler->label_index != label_index) continue;
        handler->target = target_pc;
        handler->resolved = true;
        if (target_pc == emitter->op_count && handler->start < handler->end &&
            emitter->ops[handler->start].reachable)
            emitter->flow_ended = false;
    }
}

static uint32_t ta_bc_find_label(const ta_bc_emitter *emitter, uint32_t target_node)
{
    for (uint32_t index = emitter->label_count; index > 0; --index)
        if (emitter->labels[index - 1u].node == target_node) return index - 1u;
    return UINT32_MAX;
}

/* Conservative check: true if any node inside subtree writes a local variable. */
static bool ta_bc_subtree_writes_local(const ta_ir *ir, uint32_t root)
{
    uint32_t work[TA_BC_MAY_WRITE_LIMIT];
    uint32_t count = 0;
    work[count++] = root;
    while (count > 0) {
        const ta_ir_node *node = &ir->nodes[work[--count]];
        if (node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE || node->kind == TA_IR_LOCAL_TARGET) return true;
        for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) {
            if (count >= TA_BC_MAY_WRITE_LIMIT) return true;
            work[count++] = child;
        }
    }
    return false;
}

/* Conservative check: true if a node inside first_sibling or a later sibling writes the local
 * slot (or the walk outgrows its stack). Used to preserve left-to-right evaluation when an
 * earlier operand evaluated directly to that local's register: only a write to the same slot
 * can change it before it is read. */
static bool ta_bc_siblings_write_slot(const ta_bc_emitter *emitter, uint32_t first_sibling, uint16_t slot)
{
    const ta_ir *ir = emitter->ir;
    for (uint32_t sibling = first_sibling; sibling != 0; sibling = ir->nodes[sibling].next) {
        uint32_t work[TA_BC_MAY_WRITE_LIMIT];
        uint32_t count = 0;
        work[count++] = sibling;
        while (count > 0) {
            const ta_ir_node *node = &ir->nodes[work[--count]];
            if (((node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE || node->kind == TA_IR_LOCAL_TARGET) &&
                 ta_bc_local_register(emitter, node->index) == slot))
                return true;
            for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) {
                if (count >= TA_BC_MAY_WRITE_LIMIT) return true;
                work[count++] = child;
            }
        }
    }
    return false;
}

static uint16_t ta_bc_protect_local(ta_bc_emitter *emitter, uint16_t slot, uint32_t next_sibling)
{
    if (slot >= emitter->local_count || next_sibling == 0) return slot;
    if (!ta_bc_siblings_write_slot(emitter, next_sibling, slot)) return slot;
    uint16_t copy = ta_bc_alloc_temp(emitter);
    ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = TA_BC_MOV, .cost = 1u, .destination = copy, .first = slot,
    });
    return copy;
}

/* A local's frame slot from liveness coalescing. Parameters keep their ABI slots, and a local
 * past the register window keeps its wide slot; only non-parameter locals whose final-graph live
 * ranges do not overlap may share a slot. A function without wide slots also compacts its frame
 * to the slots its live locals use, plus one shared slot when dead locals still appear in the
 * tree. The compact count and slot types are left in the caller's buffers; the function's own
 * metadata is not changed here. */
typedef struct {
    const ta_ir *ir;
    const ta_frame_interval *intervals;
    uint16_t *slots;
    uint8_t *types;
    uint32_t parameters;
    uint32_t first_slot;
    uint32_t locals;
    uint32_t root;
    const ta_function *function;
    uint32_t *register_locals;
    bool compact;
} ta_bc_liveness;

static bool ta_bc_interval_precedes(const ta_frame_interval *intervals, uint16_t left, uint16_t right)
{
    uint32_t left_first = intervals[left].first, right_first = intervals[right].first;
    if (left_first != right_first) return left_first < right_first;
    return left < right;
}

/* First-fit slot sharing in interval order. A direct copy first prefers its source's slot; other
 * locals prefer non-parameter slots, then parameter slots when the interval proves them dead.
 * Parameters keep their ABI slots as candidates; generic entries keep parameter lanes private.
 * One tree walk collects both the surviving copy sources and the surviving local references:
 * detached nodes cannot affect emitted code, so only tree nodes need count. */
static void ta_bc_coalesce_locals(const ta_bc_liveness *live)
{
    if (live->locals > TA_FRAME_LOCAL_INTERVALS) return;
    uint16_t copy_source[TA_FRAME_LOCAL_INTERVALS];
    uint8_t referenced[TA_FRAME_LOCAL_INTERVALS];
    for (uint32_t local = 0; local < live->locals; ++local) {
        copy_source[local] = (uint16_t)UINT16_MAX;
        referenced[local] = 0;
    }
    for (uint32_t at = live->root; at != 0;) {
        const ta_ir_node *entry = &live->ir->nodes[at];
        bool local = entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
            entry->kind == TA_IR_LOCAL_TARGET;
        if (local && entry->index < live->locals) referenced[entry->index] = 1;
        if ((entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) && entry->index < live->locals &&
            entry->first != 0) {
            uint32_t value = entry->first;
            if (live->ir->nodes[value].kind == TA_IR_UNARY && live->ir->nodes[value].first != 0 &&
                (ta_ir_runtime_operation(live->ir->nodes[value].opcode) == TA_OP_F64_REINTERPRET_I64 ||
                 ta_ir_runtime_operation(live->ir->nodes[value].opcode) == TA_OP_I64_REINTERPRET_F64))
                value = live->ir->nodes[value].first;
            if (live->ir->nodes[value].kind == TA_IR_LOCAL_GET && live->ir->nodes[value].index < live->locals &&
                live->ir->nodes[value].index != entry->index && copy_source[entry->index] == (uint16_t)UINT16_MAX)
                copy_source[entry->index] = (uint16_t)live->ir->nodes[value].index;
        }
        if (entry->first != 0) {
            at = entry->first;
            continue;
        }
        while (at != live->root && live->ir->nodes[at].next == 0) at = live->ir->nodes[at].parent;
        at = at == live->root ? 0 : live->ir->nodes[at].next;
    }
    uint16_t order[TA_FRAME_LOCAL_INTERVALS];
    uint32_t count = 0;
    for (uint32_t local = live->parameters; local < live->locals; ++local) {
        if (live->intervals[local].first == UINT32_MAX) continue;
        uint16_t at = (uint16_t)local;
        uint32_t index = count++;
        while (index > 0 && ta_bc_interval_precedes(live->intervals, at, order[index - 1u])) {
            order[index] = order[index - 1u];
            --index;
        }
        order[index] = at;
    }
    /* Starts are ordered, so only the last occupant's exclusive end matters. */
    uint32_t available[TA_FRAME_LOCAL_INTERVALS] = {0};
    for (uint32_t local = 0; local < live->locals; ++local) {
        live->slots[local] = local < live->parameters ? (uint16_t)local : (uint16_t)UINT16_MAX;
        if (local < live->parameters && live->intervals[local].first != UINT32_MAX)
            available[local] = live->intervals[local].last + 1;
    }
    uint32_t used = live->parameters;
    for (uint32_t at = 0; at < count; ++at) {
        uint16_t local = order[at];
        uint32_t first = live->intervals[local].first;
        uint16_t chosen = (uint16_t)UINT16_MAX;
        uint16_t source = copy_source[local];
        if (source != UINT16_MAX && live->slots[source] >= live->first_slot && live->slots[source] < live->locals &&
            available[live->slots[source]] <= first)
            chosen = live->slots[source];
        for (uint32_t slot = live->parameters; chosen == (uint16_t)UINT16_MAX && slot < live->locals; ++slot)
            if (available[slot] <= first) chosen = (uint16_t)slot;
        for (uint32_t slot = live->first_slot; chosen == (uint16_t)UINT16_MAX && slot < live->parameters; ++slot)
            if (available[slot] <= first) chosen = (uint16_t)slot;
        live->slots[local] = chosen;
        if (first != UINT32_MAX) available[chosen] = live->intervals[local].last + 1;
        if (chosen >= live->parameters && (uint32_t)chosen + 1u > used) used = (uint32_t)chosen + 1u;
    }
    /* Dead locals never need a slot of their own; if the tree still mentions one (a dead store
     * whose conversion stayed), all of them share one slot the live locals cannot occupy. */
    bool dead_used = false;
    for (uint32_t local = live->parameters; local < live->locals; ++local)
        if (live->intervals[local].first == UINT32_MAX && referenced[local]) dead_used = true;
    uint16_t dead_slot = (uint16_t)used;
    if (dead_used) ++used;
    for (uint32_t local = live->parameters; local < live->locals; ++local)
        if (live->intervals[local].first == UINT32_MAX) live->slots[local] = dead_used ? dead_slot : (uint16_t)0;
    if (live->register_locals != NULL) *live->register_locals = live->compact ? used : live->locals;
    if (!live->compact || live->function == NULL || live->types == NULL) return;
    ta_zero(live->types, TA_FRAME_LOCAL_INTERVALS);
    for (uint32_t local = live->parameters; local < live->locals; ++local) {
        if (live->intervals[local].first == UINT32_MAX && !dead_used) continue;
        uint16_t slot = live->slots[local];
        if (slot < live->parameters || slot >= used) continue;
        uint8_t type = ta_local_type(live->function, local - live->parameters);
        if (live->types[slot] == 0) live->types[slot] = type;
        else if (live->types[slot] != type && (live->types[slot] == TA_BOOLEAN || type == TA_BOOLEAN))
            live->types[slot] = TA_DYNAMIC;
    }
    if (dead_used) live->types[dead_slot] = TA_DYNAMIC;
}

static uint32_t ta_bc_ensure_intrinsic(ta_bc_emitter *emitter, uint32_t intrinsic)
{
    ta_program *program = emitter->body->program;
    if (intrinsic >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) {
        emitter->declined = true;
        return 0;
    }
    if (intrinsic < TA_ALL_INTRINSICS && emitter->body->original_intrinsics && !ta_intrinsics[intrinsic].preserves_intrinsics)
        emitter->body->effectful = true;
    if (program->intrinsic_slots[intrinsic] == 0) {
        program->intrinsics[program->intrinsic_count++] = (uint16_t)intrinsic;
        program->intrinsic_slots[intrinsic] = (uint16_t)program->intrinsic_count;
    }
    return (uint32_t)program->intrinsic_slots[intrinsic] - 1u;
}

typedef struct {
    uint32_t first;
    uint32_t second;
} ta_bc_pair;

static bool ta_bc_match_module_init_get(const ta_ir *ir, uint32_t node_id, ta_bc_pair *out)
{
    const ta_ir_node *first = &ir->nodes[node_id];
    uint32_t second_id = first->next;
    if (second_id == 0 || first->kind != TA_IR_CALL_INTRINSIC ||
        first->index != TA_INTRINSIC_MODULE_INITIALIZED)
        return false;
    uint32_t flag_node = first->first;
    if (flag_node == 0 || ir->nodes[flag_node].next != 0 ||
        ir->nodes[flag_node].kind != TA_IR_GLOBAL_GET)
        return false;
    const ta_ir_node *second = &ir->nodes[second_id];
    if (second->kind != TA_IR_GLOBAL_GET || second->next != 0) return false;
    if (ir->nodes[flag_node].index > 255u || second->index > UINT16_MAX) return false;
    *out = (ta_bc_pair){ir->nodes[flag_node].index, second->index};
    return true;
}

/* Recognizes (i64.or (i64.extend_i32_u X) Y) or its symmetric form for TA_BC_PACK_WORD. */
static bool ta_bc_match_pack_word(const ta_ir *ir, uint32_t node_id, ta_bc_pair *out)
{
    const ta_ir_node *node = &ir->nodes[node_id];
    if (node->kind != TA_IR_BINARY || ta_ir_runtime_operation(node->opcode) != TA_OP_I64_OR) return false;
    uint32_t left = node->first;
    uint32_t right = left ? ir->nodes[left].next : 0;
    if (left == 0 || right == 0) return false;
    if (ir->nodes[left].kind == TA_IR_UNARY && ta_ir_runtime_operation(ir->nodes[left].opcode) == TA_OP_I64_EXTEND_I32_U &&
        ir->nodes[left].first != 0) {
        *out = (ta_bc_pair){ir->nodes[left].first, right};
        return true;
    }
    if (ir->nodes[right].kind == TA_IR_UNARY && ta_ir_runtime_operation(ir->nodes[right].opcode) == TA_OP_I64_EXTEND_I32_U &&
        ir->nodes[right].first != 0 && !ta_bc_subtree_writes_local(ir, left) &&
        !ta_bc_subtree_writes_local(ir, right) &&
        (ir->nodes[left].kind == TA_IR_I64_CONST || ir->nodes[left].kind == TA_IR_LOCAL_GET)) {
        *out = (ta_bc_pair){ir->nodes[right].first, left};
        return true;
    }
    return false;
}

/* The comparison a branch's condition jumps on, or 0: the condition itself, or the one an i32.eqz
 * negates, which jumps the other way (exactly the negation, NaN included, as IR rewrites of f64
 * orderings cannot be). */
static uint32_t ta_bc_branch_compare(const ta_ir *ir, uint32_t cond_node, bool *negated)
{
    const ta_ir_node *cond = &ir->nodes[cond_node];
    *negated = false;
    if (cond->kind == TA_IR_UNARY && ta_ir_runtime_operation(cond->opcode) == TA_OP_I32_EQZ && cond->first != 0) {
        *negated = true;
        cond_node = cond->first;
        cond = &ir->nodes[cond_node];
    }
    if (cond->kind == TA_IR_BINARY && ta_bc_is_branch_cmp(ta_ir_runtime_operation(cond->opcode)) && cond->first != 0 && ir->nodes[cond->first].next != 0)
        return cond_node;
    *negated = false;
    return 0;
}

static uint32_t ta_bc_emit_condition_jump(ta_bc_emitter *emitter, uint32_t cond_node, bool jump_if_true)
{
    const ta_ir *ir = emitter->ir;
    bool negated = false;
    uint32_t compare = ta_bc_branch_compare(ir, cond_node, &negated);
    const ta_ir_node *cond = &ir->nodes[compare ? compare : cond_node];
    if (compare) {
        jump_if_true = jump_if_true != negated;
        uint16_t right = emitter->eval_registers[--emitter->eval_count];
        uint16_t left = emitter->eval_registers[--emitter->eval_count];
        uint8_t jmp_op = (ta_ir_runtime_operation(cond->opcode) == TA_OP_I64_EQ || ta_ir_runtime_operation(cond->opcode) == TA_OP_I64_NE) ? TA_BC_JMP_I64_CMP :
            ta_bc_is_f64_cmp(ta_ir_runtime_operation(cond->opcode)) ? TA_BC_JMP_F64_CMP : TA_BC_JMP_I32_CMP;
        return ta_bc_emit_op(emitter, (ta_bc_raw_op){
            .opcode = jmp_op,
            .cost = 1u,
            .destination = jump_if_true ? 0u : 1u,
            .first = left,
            .second = right,
            .third = ta_ir_runtime_operation(cond->opcode),
        });
    }
    uint16_t value = emitter->eval_registers[--emitter->eval_count];
    bool invert = cond->kind == TA_IR_UNARY && ta_ir_runtime_operation(cond->opcode) == TA_OP_I32_EQZ;
    uint8_t jmp_op = (jump_if_true != invert) ? TA_BC_JMP_TRUE : TA_BC_JMP_FALSE;
    return ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = jmp_op, .cost = 1u, .first = value,
    });
}

/* A node whose value is in a register without an instruction that could fail: a local in the
 * window or a constant. */
static bool ta_bc_is_leaf(const ta_bc_emitter *emitter, uint32_t leaf)
{
    const ta_ir_node *node = &emitter->ir->nodes[leaf];
    return node->kind == TA_IR_I32_CONST || node->kind == TA_IR_I64_CONST || node->kind == TA_IR_F64_CONST ||
           (node->kind == TA_IR_LOCAL_GET && node->index < emitter->local_count);
}

/* The register a leaf (ta_bc_is_leaf) is in, as the walk gives it. */
static uint16_t ta_bc_leaf_register(ta_bc_emitter *emitter, uint32_t leaf)
{
    const ta_ir_node *node = &emitter->ir->nodes[leaf];
    if (node->kind == TA_IR_LOCAL_GET) return ta_bc_local_register(emitter, node->index);
    if (node->kind == TA_IR_I32_CONST)
        return ta_bc_add_constant(emitter, ta_ir_double_bits((double)(int32_t)(uint32_t)node->bits));
    return ta_bc_add_constant(emitter, node->bits);
}

/* An if's condition i32.or of two comparisons of locals and constants: each a compare-and-branch,
 * the first to the then arm when it holds, the second past it when it does not, in place of
 * computing both, or-ing them and testing the result. Skipping the second comparison when the
 * first holds is unobservable: it reads registers only. Returns the second jump, which the else
 * or the end resolves, or UINT32_MAX when the condition is not of that form (nothing emitted). */
static uint32_t ta_bc_emit_either_jump(ta_bc_emitter *emitter, uint32_t cond_node)
{
    const ta_ir *ir = emitter->ir;
    const ta_ir_node *cond = &ir->nodes[cond_node];
    if (cond->kind != TA_IR_BINARY || ta_ir_runtime_operation(cond->opcode) != TA_OP_I32_OR || cond->first == 0 ||
        ir->nodes[cond->first].next == 0 || emitter->eval_count + 2u > emitter->limit)
        return UINT32_MAX;
    uint32_t sides[2] = {cond->first, ir->nodes[cond->first].next};
    uint32_t leaves[2][2];
    for (uint32_t side = 0; side < 2u; ++side) {
        bool negated = false;
        uint32_t compare = ta_bc_branch_compare(ir, sides[side], &negated);
        if (compare == 0) return UINT32_MAX;
        leaves[side][0] = ir->nodes[compare].first;
        leaves[side][1] = ir->nodes[leaves[side][0]].next;
        if (!ta_bc_is_leaf(emitter, leaves[side][0]) || !ta_bc_is_leaf(emitter, leaves[side][1])) return UINT32_MAX;
    }
    uint32_t jumps[2];
    for (uint32_t side = 0; side < 2u; ++side) {
        emitter->eval_registers[emitter->eval_count++] = ta_bc_leaf_register(emitter, leaves[side][0]);
        emitter->eval_registers[emitter->eval_count++] = ta_bc_leaf_register(emitter, leaves[side][1]);
        jumps[side] = ta_bc_emit_condition_jump(emitter, sides[side], side == 0);
    }
    emitter->ops[jumps[0]].auxiliary = emitter->op_count;
    return jumps[1];
}

static uint16_t ta_bc_emit_intrinsic_node(ta_bc_emitter *emitter, const ta_ir_node *node, uint16_t hint)
{
    uint32_t import_slot = ta_bc_ensure_intrinsic(emitter, node->index);
    if (emitter->declined || import_slot > UINT16_MAX) {
        emitter->declined = true;
        return 0;
    }
    uint32_t arg_count = 0;
    for (uint32_t child = node->first; child != 0; child = emitter->ir->nodes[child].next) ++arg_count;
    if (arg_count > emitter->eval_count || arg_count > 127u) {
        emitter->declined = true;
        return 0;
    }
    uint32_t base = emitter->eval_count - arg_count;
    const uint16_t *operands = emitter->eval_registers + base;
    emitter->eval_count = base;
    bool has_result = ta_bc_is_value_type(node->type);
    uint8_t opcode = ta_bc_intrinsic_opcode(node->index);
    uint16_t destination = has_result ? ta_bc_choose_destination(emitter, hint) : 0;
    if ((node->index == TA_INTRINSIC_GENERATOR_START || node->index == TA_INTRINSIC_GENERATOR_YIELD ||
         node->index == TA_INTRINSIC_GENERATOR_DELEGATE || node->index == TA_INTRINSIC_ASYNC_START) &&
        emitter->temp_top - TA_BC_TEMP_BASE > emitter->suspended_temps)
        emitter->suspended_temps = emitter->temp_top - TA_BC_TEMP_BASE;
    uint32_t op_index = 0;
    if (opcode != 0 && opcode != TA_BC_SHAPE_LITERAL && arg_count <= 3u) {
        op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
            .opcode = opcode,
            .cost = 1u,
            .destination = destination,
            .first = arg_count >= 1u ? operands[0] : 0,
            .second = arg_count >= 2u ? operands[1] : 0,
            .third = arg_count >= 3u ? operands[2] : 0,
            .intrinsic = true,
            .auxiliary = (uint16_t)import_slot,
        });
    } else if ((opcode == TA_BC_SHAPE_WRITE && arg_count == 4u) ||
               (opcode == TA_BC_SHAPE_LITERAL && arg_count >= 2u)) {
        uint16_t offset = ta_bc_push_args(emitter, operands, arg_count);
        op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
            .opcode = opcode,
            .cost = 1u,
            .destination = destination,
            .first = offset,
            .second = (uint16_t)arg_count,
            .third = 1u,
            .intrinsic = true,
            .auxiliary = (uint16_t)import_slot,
        });
    } else {
        uint16_t first = arg_count >= 1u ? operands[0] : 0;
        uint16_t second = arg_count >= 2u ? operands[1] : 0;
        if (arg_count > 2u) {
            first = ta_bc_push_args(emitter, operands, arg_count);
            second = 0;
        }
        op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
            .opcode = TA_BC_CALL_INTRINSIC,
            .cost = 1u,
            .destination = destination,
            .first = first,
            .second = second,
            .third = (uint16_t)(arg_count | (has_result ? 0x80u : 0u)),
            .intrinsic = true,
            .auxiliary = (uint16_t)import_slot,
        });
    }
    ta_bc_record_site(emitter, op_index, node->site);
    return has_result ? destination : TA_BC_NO_REG;
}

static uint16_t ta_bc_emit_definition_node(ta_bc_emitter *emitter, const ta_bc_frame *frame)
{
    const ta_ir_node *node = &emitter->ir->nodes[frame->node];
    uint32_t arg_count = 0;
    for (uint32_t child = node->first; child != 0; child = emitter->ir->nodes[child].next) ++arg_count;
    if (node->index == TA_CALL_DISPATCH && node->bits == TA_IR_CALL_NAMED_INITIALIZER) {
        uint32_t arity = emitter->body->program->arity;
        if (arg_count != 3 || arity == 0 || arity + 3u > 127u || arg_count > emitter->eval_count ||
            arity > emitter->limit - emitter->eval_count) {
            emitter->declined = true;
            return 0;
        }
        /* Retain the hidden key in lane zero, with zero supplied arguments. Expand only
         * here, before releasing operand temporaries: pooled constants must not overwrite
         * the receiver, callee or key. The generic guest call and its fuel stay unchanged. */
        for (uint32_t lane = 1; lane < arity; ++lane)
            emitter->eval_registers[emitter->eval_count++] = ta_bc_add_constant(emitter, ta_tag_prefix(TA_VOID));
        emitter->eval_registers[emitter->eval_count++] = ta_bc_add_constant(emitter, ta_ir_double_bits(0));
        arg_count = arity + 3u;
    }
    emitter->temp_top = frame->saved_temp;
    /* A closure's call (TA_CALL_CLOSURE) is the dispatch call: its call site cache reaches the entry. */
    if ((node->index == TA_CALL_DISPATCH || ta_call_closure(node->index)) && node->bits == TA_IR_CALL_ARGUMENTS) {
        uint32_t used = arg_count;
        if (used < 2u || used - 2u > emitter->body->program->arity || used > emitter->eval_count) {
            emitter->declined = true;
            return 0;
        }
        uint32_t supplied = used - 2u, pad = emitter->body->program->arity - supplied;
        uint32_t base = emitter->eval_count - used;
        uint16_t offset = ta_bc_push_args(emitter, emitter->eval_registers + base, used);
        emitter->eval_count = base;
        uint16_t destination = ta_bc_choose_destination(emitter, frame->hint);
        uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
            .opcode = TA_BC_DISPATCH_CALL,
            .cost = 1u,
            .destination = destination,
            .first = (uint16_t)supplied,
            .second = (uint16_t)pad,
            .third = offset,
            .auxiliary = 0,
        });
        ta_bc_record_call(emitter, op_index, TA_CALL_DISPATCH);
        ta_bc_record_site(emitter, op_index, node->site);
        return destination;
    }
    if (arg_count > emitter->eval_count || arg_count > 127u) {
        emitter->declined = true;
        return 0;
    }
    uint32_t base = emitter->eval_count - arg_count;
    const uint16_t *operands = emitter->eval_registers + base;
    emitter->eval_count = base;
    bool has_result = ta_bc_is_value_type(node->type);
    uint16_t destination = has_result ? ta_bc_choose_destination(emitter, frame->hint) : 0;
    uint16_t first = arg_count >= 1u ? operands[0] : 0;
    uint16_t second = arg_count >= 2u ? operands[1] : 0;
    if (arg_count > 2u) {
        first = ta_bc_push_args(emitter, operands, arg_count);
        second = 0;
    }
    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = TA_BC_CALL_GUEST,
        .cost = 1u,
        .destination = destination,
        .first = first,
        .second = second,
        .third = (uint16_t)(arg_count | (has_result ? 0x80u : 0u)),
        .auxiliary = 0,
    });
    ta_bc_record_call(emitter, op_index, node->index);
    ta_bc_record_site(emitter, op_index, node->site);
    return has_result ? destination : TA_BC_NO_REG;
}

/* A call through the function table: its arguments, the slot last, as an operand list. */
static uint16_t ta_bc_emit_indirect_node(ta_bc_emitter *emitter, const ta_ir_node *node, uint16_t hint)
{
    uint32_t arg_count = 0;
    for (uint32_t child = node->first; child != 0; child = emitter->ir->nodes[child].next) ++arg_count;
    if (arg_count == 0 || arg_count > emitter->eval_count || arg_count > 127u) {
        emitter->declined = true;
        return 0;
    }
    uint32_t base = emitter->eval_count - arg_count;
    const uint16_t *operands = emitter->eval_registers + base;
    emitter->eval_count = base;
    bool has_result = ta_bc_is_value_type(node->type);
    uint16_t destination = has_result ? ta_bc_choose_destination(emitter, hint) : 0;
    uint16_t first = operands[0];
    uint16_t second = arg_count >= 2u ? operands[1] : 0;
    if (arg_count > 2u) {
        first = ta_bc_push_args(emitter, operands, arg_count);
        second = 0;
    }
    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = TA_BC_CALL_INDIRECT,
        .cost = 1u,
        .destination = destination,
        .first = first,
        .second = second,
        .third = (uint16_t)(arg_count | (has_result ? 0x80u : 0u)),
        .auxiliary = 0, /* the generic signature, type 0 */
    });
    ta_bc_record_site(emitter, op_index, node->site);
    return has_result ? destination : TA_BC_NO_REG;
}

static uint16_t ta_bc_emit_binary_node(ta_bc_emitter *emitter, const ta_ir_node *node, uint16_t hint)
{
    if (emitter->eval_count < 2u) {
        emitter->declined = true;
        return 0;
    }
    uint16_t right = emitter->eval_registers[--emitter->eval_count];
    uint16_t left = emitter->eval_registers[--emitter->eval_count];
    uint8_t opcode = 0;
    if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_ADD) opcode = TA_BC_F64_ADD;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_SUB) opcode = TA_BC_F64_SUB;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_MUL) opcode = TA_BC_F64_MUL;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_DIV) opcode = TA_BC_F64_DIV;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_I64_EQ) opcode = TA_BC_I64_EQ;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_I64_NE) opcode = TA_BC_I64_NE;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_I64_OR) opcode = TA_BC_I64_OR;
    else if (ta_bc_is_f64_cmp(ta_ir_runtime_operation(node->opcode))) opcode = TA_BC_F64_CMP;
    else if (ta_bc_is_i32_arith(ta_ir_runtime_operation(node->opcode))) opcode = TA_BC_I32_ARITH;
    else if (ta_bc_is_i32_cmp(ta_ir_runtime_operation(node->opcode))) opcode = TA_BC_I32_CMP;
    else opcode = TA_BC_SCALAR;
    const uint16_t operands[2] = {left, right};
    uint16_t destination = ta_bc_scalar_destination(emitter, (ta_bc_scalar_request){
        .hint = hint, .node = (uint32_t)(node - emitter->ir->nodes), .operands = operands, .count = 2u,
    });
    ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = opcode, .cost = 1u, .destination = destination,
        .first = left, .second = right, .third = ta_ir_runtime_operation(node->opcode), .auxiliary = opcode == TA_BC_SCALAR ? 2u : 0u,
    });
    return destination;
}

static uint16_t ta_bc_emit_unary_node(ta_bc_emitter *emitter, const ta_ir_node *node, uint16_t hint)
{
    if (emitter->eval_count < 1u) {
        emitter->declined = true;
        return 0;
    }
    uint16_t source = emitter->eval_registers[--emitter->eval_count];
    if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_REINTERPRET_I64 || ta_ir_runtime_operation(node->opcode) == TA_OP_I64_REINTERPRET_F64)
        return source;
    uint8_t opcode = 0;
    if (ta_ir_runtime_operation(node->opcode) == TA_OP_I32_EQZ) opcode = TA_BC_I32_EQZ;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_I64_EXTEND_I32_U) opcode = TA_BC_I64_EXTEND_I32_U;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_I32_WRAP_I64) opcode = TA_BC_I32_WRAP_I64;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_CONVERT_I32_S) opcode = TA_BC_F64_CONVERT_I32_S;
    else if (ta_ir_runtime_operation(node->opcode) == TA_OP_F64_NEG) opcode = TA_BC_F64_NEG;
    else opcode = TA_BC_SCALAR;
    uint16_t destination = ta_bc_scalar_destination(emitter, (ta_bc_scalar_request){
        .hint = hint, .node = (uint32_t)(node - emitter->ir->nodes), .operands = &source, .count = 1u,
    });
    ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = opcode, .cost = 1u, .destination = destination, .first = source,
        .third = opcode == TA_BC_SCALAR ? ta_ir_runtime_operation(node->opcode) : 0u, .auxiliary = opcode == TA_BC_SCALAR ? 1u : 0u,
    });
    return destination;
}

static void ta_bc_push_frame(ta_bc_frame *stack, uint32_t *depth, ta_bc_frame frame)
{
    stack[(*depth)++] = frame;
}

/* An if arm whose value is returned directly: the return follows the arm's value. */
static void ta_bc_emit_arm_return(ta_bc_emitter *emitter, uint16_t value)
{
    if (value == TA_BC_NO_REG) return;
    ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = TA_BC_RETURN, .cost = 1u, .destination = value, .first = 1u,
    });
}

/* Emits a private multi-result call: the arguments are already evaluated into eval_registers, its
 * N result lanes go to fresh temporaries and then to the call's target locals. */
static uint16_t ta_bc_emit_multi_call_node(ta_bc_emitter *emitter, const ta_ir_node *node, const ta_bc_frame *frame)
{
    const ta_ir *ir = emitter->ir;
    if (node->index >= emitter->body->program->function_count) { emitter->declined = true; return TA_BC_NO_REG; }
    const ta_function *callee = &emitter->body->program->functions[node->index];
    const ta_ir_result_shape *shape = callee->result_shape;
    if (shape == NULL || shape->count < 2 || shape->count > TA_LITERAL_FIELDS) { emitter->declined = true; return TA_BC_NO_REG; }
    uint32_t result_count = shape->count, arg_count = callee->parameter_count;
    if (arg_count > emitter->eval_count || arg_count > 127u || result_count + arg_count > 127u) {
        emitter->declined = true;
        return TA_BC_NO_REG;
    }
    uint32_t base = emitter->eval_count - arg_count;
    const uint16_t *operands = emitter->eval_registers + base;
    emitter->eval_count = base;
    uint32_t targets[TA_LITERAL_FIELDS], found = 0;
    for (uint32_t child = frame->child; child != 0; child = ir->nodes[child].next) {
        if (ir->nodes[child].kind != TA_IR_LOCAL_TARGET || found >= result_count) { emitter->declined = true; return TA_BC_NO_REG; }
        uint32_t local = ir->nodes[child].index;
        if (local >= emitter->total_locals) { emitter->declined = true; return TA_BC_NO_REG; }
        targets[found++] = local;
    }
    if (found != result_count) { emitter->declined = true; return TA_BC_NO_REG; }
    uint16_t first = (uint16_t)emitter->temp_top;
    for (uint32_t k = 0; k < result_count; ++k) (void)ta_bc_alloc_temp(emitter);
    if (emitter->declined) return TA_BC_NO_REG;
    uint16_t list[TA_LITERAL_FIELDS + TA_MAX_PARAMETERS];
    for (uint32_t k = 0; k < result_count; ++k) list[k] = (uint16_t)(first + k);
    for (uint32_t k = 0; k < arg_count; ++k) list[result_count + k] = operands[k];
    uint16_t offset = ta_bc_push_args(emitter, list, result_count + arg_count);
    if (emitter->declined) return TA_BC_NO_REG;
    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
        .opcode = TA_BC_CALL_GUEST_MULTI, .cost = 1u,
        .destination = (uint16_t)result_count,
        .first = offset,
        .third = (uint16_t)arg_count,
        .auxiliary = node->index,
    });
    ta_bc_record_call(emitter, op_index, node->index);
    ta_bc_record_site(emitter, op_index, node->site);
    for (uint32_t k = 0; k < result_count; ++k) {
        uint16_t temp = (uint16_t)(first + k);
        uint32_t local = targets[k];
        if (local < emitter->local_count) {
            uint16_t slot = ta_bc_local_register(emitter, local);
            if (slot != temp)
                ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_MOV, .cost = 1u, .destination = slot, .first = temp});
        } else {
            ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_WIDE_SET, .cost = 1u, .first = temp, .auxiliary = local});
        }
    }
    emitter->temp_top = frame->saved_temp;
    return TA_BC_NO_REG;
}

/* Walks root iteratively, returning the register holding root's value (or TA_BC_NO_REG if void). */
static uint16_t ta_bc_walk(ta_bc_emitter *emitter, uint32_t root)
{
    const ta_ir *ir = emitter->ir;
    ta_bc_frame *stack = emitter->stack;
    uint32_t depth = 0;
    uint16_t last_result = TA_BC_NO_REG;

    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
        .node = root, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
    });

    while (depth > 0 && !emitter->declined) {
        ta_bc_frame *frame = &stack[depth - 1u];
        const ta_ir_node *node = &ir->nodes[frame->node];

        switch (node->kind) {
            case TA_IR_I32_CONST: {
                double number = (double)(int32_t)(uint32_t)node->bits;
                last_result = ta_bc_add_constant(emitter, ta_ir_double_bits(number));
                --depth;
                break;
            }
            case TA_IR_I64_CONST:
            case TA_IR_F64_CONST:
                last_result = ta_bc_add_constant(emitter, node->bits);
                --depth;
                break;
            case TA_IR_LOCAL_GET:
                if (node->index >= emitter->total_locals) { emitter->declined = true; break; }
                last_result = ta_bc_local_register(emitter, node->index);
                if (node->index >= emitter->local_count) { /* A wide slot: read into a register. */
                    last_result = ta_bc_choose_destination(emitter, frame->hint);
                    ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_WIDE_GET, .destination = last_result,
                        .auxiliary = (uint16_t)node->index});
                }
                --depth;
                break;
            case TA_IR_GLOBAL_GET: {
                if (node->index > UINT16_MAX) { emitter->declined = true; break; }
                uint16_t destination = ta_bc_choose_destination(emitter, frame->hint);
                uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                    .opcode = TA_BC_GLOBAL_GET, .cost = 1u, .destination = destination,
                    .auxiliary = (uint16_t)node->index,
                });
                ta_bc_record_site(emitter, op_index, node->site);
                last_result = destination;
                --depth;
                break;
            }
            case TA_IR_LOCAL_SET:
            case TA_IR_LOCAL_TEE:
                if (frame->phase == 0) {
                    if (node->index >= emitter->total_locals || node->first == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = node->first, .hint = node->index < emitter->local_count ? ta_bc_local_register(emitter, node->index) : TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else if (node->index >= emitter->local_count) { /* A wide slot: written from a register. */
                    if (last_result != TA_BC_NO_REG)
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_WIDE_SET, .first = last_result,
                            .auxiliary = (uint16_t)node->index});
                    emitter->temp_top = frame->saved_temp;
                    if (node->kind == TA_IR_LOCAL_TEE && last_result != TA_BC_NO_REG) {
                        /* The value stays in a register of the parent's: the first one the set gave back. */
                        uint16_t kept = ta_bc_alloc_temp(emitter);
                        if (kept != last_result)
                            ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_MOV, .destination = kept, .first = last_result});
                        last_result = kept;
                    } else last_result = TA_BC_NO_REG;
                    --depth;
                } else {
                    uint16_t slot = ta_bc_local_register(emitter, node->index);
                    if (last_result != slot && last_result != TA_BC_NO_REG) {
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_MOV, .cost = 1u,
                            .destination = slot, .first = last_result,
                        });
                    }
                    emitter->temp_top = frame->saved_temp;
                    last_result = node->kind == TA_IR_LOCAL_TEE ? slot : TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_GLOBAL_SET:
                if (frame->phase == 0) {
                    if (node->index > UINT16_MAX || node->first == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = node->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_GLOBAL_SET, .cost = 1u,
                        .first = last_result, .auxiliary = (uint16_t)node->index,
                    });
                    ta_bc_record_site(emitter, op_index, node->site);
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_DROP:
                if (frame->phase == 0) {
                    if (node->first == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = node->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_RETURN:
                if (ir->result_shape != NULL) { emitter->declined = true; break; }
                if (frame->phase == 0) {
                    if (node->first != 0) {
                        if (depth >= emitter->limit) { emitter->declined = true; break; }
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = node->first, .hint = TA_BC_RETURN_HINT, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                        break;
                    }
                    last_result = 0;
                    frame->phase = 1u;
                }
                /* A value whose if returned in every arm leaves no register to return. */
                if (node->first == 0 || last_result != TA_BC_NO_REG)
                    ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_RETURN, .cost = 1u,
                        .destination = node->first != 0 ? last_result : 0,
                        .first = node->first != 0 ? 1u : 0u,
                    });
                emitter->temp_top = frame->saved_temp;
                last_result = TA_BC_NO_REG;
                --depth;
                break;
            case TA_IR_RETURN_MULTI: {
                const ta_ir_result_shape *shape = ir->result_shape;
                uint32_t count = shape ? shape->count : 0;
                if (shape == NULL || count < 2 || count > TA_LITERAL_FIELDS) { emitter->declined = true; break; }
                if (frame->phase == 0) {
                    uint32_t children = 0;
                    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++children;
                    if (children != count) { emitter->declined = true; break; }
                    uint16_t first = (uint16_t)emitter->temp_top;
                    for (uint32_t k = 0; k < count; ++k) (void)ta_bc_alloc_temp(emitter);
                    if (emitter->declined) break;
                    frame->else_jump = first;
                    frame->child = node->first;
                    frame->flags = 0;
                    frame->phase = 1;
                    if (frame->child == 0 || depth >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t current = frame->child;
                    frame->child = ir->nodes[current].next;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = first, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                    break;
                }
                uint32_t index = frame->flags;
                uint16_t target = (uint16_t)(frame->else_jump + index);
                if (last_result != TA_BC_NO_REG && last_result != target)
                    ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_MOV, .cost = 1u, .destination = target, .first = last_result,
                    });
                ++index;
                frame->flags = (uint8_t)index;
                if (index < count) {
                    if (frame->child == 0 || depth >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t current = frame->child;
                    frame->child = ir->nodes[current].next;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = (uint16_t)(frame->else_jump + index),
                        .saved_temp = (uint16_t)emitter->temp_top,
                    });
                    break;
                }
                ta_bc_emit_op(emitter, (ta_bc_raw_op){
                    .opcode = TA_BC_RETURN_MULTI, .cost = 1u,
                    .destination = (uint16_t)frame->else_jump, .first = (uint16_t)count,
                });
                emitter->temp_top = frame->saved_temp;
                last_result = TA_BC_NO_REG;
                --depth;
                break;
            }
            case TA_IR_LOAD:
                if (frame->phase == 0) {
                    if (node->first == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = node->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    uint16_t address = last_result;
                    emitter->temp_top = frame->saved_temp;
                    uint16_t destination = ta_bc_choose_destination(emitter, frame->hint);
                    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_SCALAR, .cost = 1u, .destination = destination,
                        .first = address, .third = ta_ir_runtime_operation(node->opcode), .auxiliary = 1u,
                    });
                    ta_bc_record_site(emitter, op_index, node->site);
                    last_result = destination;
                    --depth;
                }
                break;
            case TA_IR_UNARY:
                if (frame->phase == 0) {
                    if (node->first == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = node->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    emitter->eval_registers[emitter->eval_count++] = last_result;
                    /* A reinterpret answers its operand's register, so the temporary holding it stays taken. */
                    if (ta_ir_runtime_operation(node->opcode) != TA_OP_F64_REINTERPRET_I64 && ta_ir_runtime_operation(node->opcode) != TA_OP_I64_REINTERPRET_F64)
                        emitter->temp_top = frame->saved_temp;
                    last_result = ta_bc_emit_unary_node(emitter, node, frame->hint);
                    --depth;
                }
                break;
            case TA_IR_BINARY: {
                ta_bc_pair pack = {0};
                if (frame->phase == 0) {
                    bool is_pack = ta_bc_match_pack_word(ir, frame->node, &pack);
                    uint32_t left = is_pack ? pack.first : node->first;
                    uint32_t right = is_pack ? pack.second : (left ? ir->nodes[left].next : 0);
                    if (left == 0 || right == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->flags = is_pack ? 1u : 0u;
                    frame->child = right;
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = left, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else if (frame->phase == 1u) {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    uint16_t left_reg = ta_bc_protect_local(emitter, last_result, frame->child);
                    emitter->eval_registers[emitter->eval_count++] = left_reg;
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 2u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = frame->child, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    emitter->eval_registers[emitter->eval_count++] = last_result;
                    emitter->temp_top = frame->saved_temp;
                    if (frame->flags) {
                        uint16_t tag_reg = emitter->eval_registers[--emitter->eval_count];
                        uint16_t word_reg = emitter->eval_registers[--emitter->eval_count];
                        uint16_t destination = ta_bc_choose_destination(emitter, frame->hint);
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_PACK_WORD, .cost = 1u, .destination = destination,
                            .first = word_reg, .second = tag_reg,
                        });
                        last_result = destination;
                    } else {
                        last_result = ta_bc_emit_binary_node(emitter, node, frame->hint);
                    }
                    --depth;
                }
                break;
            }
            case TA_IR_CALL_MULTI: {
                if (node->index >= emitter->body->program->function_count) { emitter->declined = true; break; }
                const ta_function *callee = &emitter->body->program->functions[node->index];
                if (callee->result_shape == NULL || callee->result_shape->count < 2 ||
                    callee->result_shape->count > TA_LITERAL_FIELDS ||
                    callee->parameter_count > TA_MAX_PARAMETERS) { emitter->declined = true; break; }
                uint32_t arg_count = callee->parameter_count;
                if (frame->phase == 0) {
                    frame->child = node->first;
                    frame->flags = 0;
                    frame->phase = 1;
                } else {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    uint16_t reg = ta_bc_protect_local(emitter, last_result, frame->child);
                    emitter->eval_registers[emitter->eval_count++] = reg;
                    ++frame->flags;
                }
                if (frame->flags < arg_count) {
                    if (frame->child == 0 || depth >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t current = frame->child;
                    frame->child = ir->nodes[current].next;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                    break;
                }
                last_result = ta_bc_emit_multi_call_node(emitter, node, frame);
                --depth;
                break;
            }
            case TA_IR_LOCAL_TARGET:
                emitter->declined = true;
                break;
            case TA_IR_CALL_INTRINSIC:
            case TA_IR_CALL_DEFINITION:
            case TA_IR_CALL_INDIRECT: {
                if (frame->phase == 0) {
                    frame->child = node->first;
                    frame->phase = 1u;
                } else {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t next_child = frame->child;
                    uint16_t reg = ta_bc_protect_local(emitter, last_result, next_child);
                    emitter->eval_registers[emitter->eval_count++] = reg;
                }
                if (frame->child != 0) {
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t current = frame->child;
                    frame->child = ir->nodes[current].next;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    if (node->kind == TA_IR_CALL_DEFINITION) {
                        last_result = ta_bc_emit_definition_node(emitter, frame);
                    } else {
                        emitter->temp_top = frame->saved_temp;
                        if (node->kind == TA_IR_CALL_INTRINSIC)
                            last_result = ta_bc_emit_intrinsic_node(emitter, node, frame->hint);
                        else
                            last_result = ta_bc_emit_indirect_node(emitter, node, frame->hint);
                    }
                    --depth;
                }
                break;
            }
            case TA_IR_SEQUENCE:
            case TA_IR_THEN:
            case TA_IR_ELSE:
                if (frame->phase == 0) {
                    ta_bc_pair init_get = {0};
                    if (node->first != 0 && ta_bc_match_module_init_get(ir, node->first, &init_get)) {
                        uint16_t destination = ta_bc_choose_destination(emitter, frame->hint);
                        uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_GLOBAL_INIT_GET, .cost = 1u, .destination = destination,
                            .first = (uint16_t)init_get.first, .auxiliary = (uint16_t)init_get.second,
                        });
                        ta_bc_record_site(emitter, op_index, ir->nodes[node->first].site);
                        last_result = destination;
                        --depth;
                        break;
                    }
                    frame->child = node->first;
                    frame->phase = 1u;
                    if (frame->child == 0) {
                        last_result = TA_BC_NO_REG;
                        --depth;
                        break;
                    }
                } else {
                    if (frame->child == 0) {
                        --depth;
                        break;
                    }
                    emitter->temp_top = frame->saved_temp;
                }
                if (depth >= emitter->limit) { emitter->declined = true; break; }
                {
                    uint32_t current = frame->child;
                    uint32_t next = ir->nodes[current].next;
                    frame->child = next;
                    uint16_t child_hint = next == 0 ? frame->hint : TA_BC_NO_REG;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = child_hint, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                }
                break;
            case TA_IR_BLOCK:
            case TA_IR_LOOP:
                if (frame->phase == 0) {
                    if (emitter->label_count >= emitter->limit) { emitter->declined = true; break; }
                    bool has_result = ta_bc_is_value_type(node->type);
                    uint16_t result_reg = has_result ? ta_bc_alloc_temp(emitter) : TA_BC_NO_REG;
                    uint32_t label_index = emitter->label_count++;
                    emitter->labels[label_index] = (ta_bc_label){
                        .node = frame->node,
                        .start_pc = emitter->op_count,
                        .patch_head = 0,
                        .result_register = result_reg,
                        .is_loop = node->kind == TA_IR_LOOP,
                        .has_result = has_result,
                    };
                    frame->label_index = (uint16_t)label_index;
                    frame->saved_temp = (uint16_t)emitter->temp_top;
                    frame->child = node->first;
                    frame->phase = 1u;
                    if (frame->child == 0) {
                        ta_bc_resolve_patches(emitter, label_index, emitter->op_count);
                        --emitter->label_count;
                        last_result = result_reg;
                        --depth;
                        break;
                    }
                } else {
                    if (frame->child == 0) {
                        const ta_bc_label *label = &emitter->labels[frame->label_index];
                        if (label->has_result && last_result != TA_BC_NO_REG &&
                            last_result != label->result_register) {
                            ta_bc_emit_op(emitter, (ta_bc_raw_op){
                                .opcode = TA_BC_MOV, .cost = 1u,
                                .destination = label->result_register, .first = last_result,
                            });
                        }
                        ta_bc_resolve_patches(emitter, frame->label_index, emitter->op_count);
                        uint16_t out = label->result_register;
                        --emitter->label_count;
                        emitter->temp_top = frame->saved_temp;
                        last_result = out;
                        --depth;
                        break;
                    }
                    emitter->temp_top = frame->saved_temp;
                }
                if (depth >= emitter->limit) { emitter->declined = true; break; }
                {
                    uint32_t current = frame->child;
                    uint32_t next = ir->nodes[current].next;
                    frame->child = next;
                    const ta_bc_label *label = &emitter->labels[frame->label_index];
                    uint16_t child_hint = (next == 0 && label->has_result) ? label->result_register : TA_BC_NO_REG;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = child_hint, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                }
                break;
            case TA_IR_IF: {
                uint32_t cond_node = node->first;
                uint32_t then_node = cond_node ? ir->nodes[cond_node].next : 0;
                uint32_t else_node = then_node ? ir->nodes[then_node].next : 0;
                if (frame->phase == 0) {
                    if (cond_node == 0 || then_node == 0) { emitter->declined = true; break; }
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    uint32_t either = ta_bc_emit_either_jump(emitter, cond_node);
                    if (either != UINT32_MAX) {
                        frame->flags = 3u; /* two compare-and-branches, emitted */
                        frame->else_jump = either;
                        frame->phase = 1u;
                        break;
                    }
                    bool negated = false;
                    uint32_t compare = ta_bc_branch_compare(ir, cond_node, &negated);
                    const ta_ir_node *cond = &ir->nodes[compare ? compare : cond_node];
                    if (compare) {
                        frame->flags = 1u; /* fused binary cmp */
                        frame->child = ir->nodes[cond->first].next;
                        frame->phase = 10u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    } else if (cond->kind == TA_IR_UNARY && ta_ir_runtime_operation(cond->opcode) == TA_OP_I32_EQZ && cond->first != 0) {
                        frame->flags = 2u; /* fused eqz */
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    } else {
                        frame->flags = 0u;
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond_node, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    }
                } else if (frame->phase == 10u) {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    uint16_t left_reg = ta_bc_protect_local(emitter, last_result, frame->child);
                    emitter->eval_registers[emitter->eval_count++] = left_reg;
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = frame->child, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else if (frame->phase == 1u) {
                    emitter->temp_top = frame->saved_temp;
                    uint32_t condition_count = 0;
                    if (frame->flags != 3u) {
                        if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                        emitter->eval_registers[emitter->eval_count++] = last_result;
                        uint32_t before = emitter->eval_count;
                        frame->else_jump = ta_bc_emit_condition_jump(emitter, cond_node, false);
                        condition_count = before - emitter->eval_count;
                    }
                    if (emitter->label_count >= emitter->limit) { emitter->declined = true; break; }
                    bool has_result = ta_bc_is_value_type(node->type);
                    bool returning = has_result && frame->hint == TA_BC_RETURN_HINT;
                    /* The value goes where its parent wants it (a local it is assigned to): each arm's last
                     * instruction writes it there, after all the arm reads; nothing else leaves an if early.
                     * A return's value has no destination: each arm emits its own return. */
                    uint16_t result_reg = has_result && !returning ? ta_bc_scalar_destination(emitter, (ta_bc_scalar_request){
                        .hint = frame->hint, .node = frame->node,
                        .operands = emitter->eval_registers + emitter->eval_count, .count = condition_count,
                    }) : TA_BC_NO_REG;
                    uint32_t label_index = emitter->label_count++;
                    emitter->labels[label_index] = (ta_bc_label){
                        .node = frame->node,
                        .start_pc = emitter->op_count,
                        .patch_head = 0,
                        .result_register = result_reg,
                        .is_loop = false,
                        .has_result = has_result && !returning,
                    };
                    frame->label_index = (uint16_t)label_index;
                    frame->saved_temp = (uint16_t)emitter->temp_top;
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 2u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = then_node, .hint = returning ? TA_BC_RETURN_HINT : result_reg, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else if (frame->phase == 2u) {
                    const ta_bc_label *label = &emitter->labels[frame->label_index];
                    bool returning = ta_bc_is_value_type(node->type) && frame->hint == TA_BC_RETURN_HINT;
                    if (returning) ta_bc_emit_arm_return(emitter, last_result);
                    else if (label->has_result && last_result != TA_BC_NO_REG &&
                        last_result != label->result_register) {
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_MOV, .cost = 1u,
                            .destination = label->result_register, .first = last_result,
                        });
                    }
                    emitter->temp_top = frame->saved_temp;
                    if (else_node != 0) {
                        if (!ta_bc_flow_ended(emitter)) {
                            uint32_t end_jump = ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_JMP, .cost = 1u});
                            ta_bc_add_patch(emitter, frame->label_index, end_jump);
                        }
                        if (emitter->op_count >= ta_bc_op_limit(emitter)) { emitter->declined = true; break; }
                        emitter->ops[frame->else_jump].auxiliary = emitter->op_count;
                        emitter->flow_ended = !emitter->ops[frame->else_jump].reachable;
                        if (depth >= emitter->limit) { emitter->declined = true; break; }
                        frame->phase = 3u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = else_node, .hint = returning ? TA_BC_RETURN_HINT : label->result_register, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    } else {
                        if (emitter->op_count >= ta_bc_op_limit(emitter)) { emitter->declined = true; break; }
                        emitter->ops[frame->else_jump].auxiliary = emitter->op_count;
                        if (emitter->ops[frame->else_jump].reachable) emitter->flow_ended = false;
                        ta_bc_resolve_patches(emitter, frame->label_index, emitter->op_count);
                        uint16_t out = label->result_register;
                        --emitter->label_count;
                        last_result = out;
                        --depth;
                    }
                } else {
                    const ta_bc_label *label = &emitter->labels[frame->label_index];
                    bool returning = ta_bc_is_value_type(node->type) && frame->hint == TA_BC_RETURN_HINT;
                    if (returning) ta_bc_emit_arm_return(emitter, last_result);
                    else if (label->has_result && last_result != TA_BC_NO_REG &&
                        last_result != label->result_register) {
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_MOV, .cost = 1u,
                            .destination = label->result_register, .first = last_result,
                        });
                    }
                    emitter->temp_top = frame->saved_temp;
                    ta_bc_resolve_patches(emitter, frame->label_index, emitter->op_count);
                    uint16_t out = returning ? TA_BC_NO_REG : label->result_register;
                    --emitter->label_count;
                    last_result = out;
                    --depth;
                }
                break;
            }
            case TA_IR_BR:
                if (frame->phase == 0) {
                    uint32_t label_index = ta_bc_find_label(emitter, node->target);
                    if (label_index == UINT32_MAX) { emitter->declined = true; break; }
                    frame->label_index = (uint16_t)label_index;
                    if (node->first != 0) {
                        if (depth >= emitter->limit) { emitter->declined = true; break; }
                        frame->phase = 1u;
                        const ta_bc_label *label = &emitter->labels[label_index];
                        uint16_t value_hint = (!label->is_loop && label->has_result) ? label->result_register : TA_BC_NO_REG;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = node->first, .hint = value_hint, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                        break;
                    }
                    last_result = TA_BC_NO_REG;
                    frame->phase = 1u;
                }
                {
                    const ta_bc_label *label = &emitter->labels[frame->label_index];
                    bool carries = !label->is_loop && label->has_result && last_result != TA_BC_NO_REG &&
                                   last_result != label->result_register;
                    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_JMP,
                        .cost = 1u,
                        .destination = carries ? label->result_register : 0,
                        .first = carries ? last_result : 0,
                        .third = carries ? 1u : 0u,
                        .auxiliary = label->is_loop ? label->start_pc : 0,
                    });
                    if (!label->is_loop) ta_bc_add_patch(emitter, frame->label_index, op_index);
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_BR_IF: {
                uint32_t cond_node = node->first;
                if (frame->phase == 0) {
                    uint32_t label_index = ta_bc_find_label(emitter, node->target);
                    if (label_index == UINT32_MAX || cond_node == 0) { emitter->declined = true; break; }
                    frame->label_index = (uint16_t)label_index;
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    bool negated = false;
                    uint32_t compare = ta_bc_branch_compare(ir, cond_node, &negated);
                    const ta_ir_node *cond = &ir->nodes[compare ? compare : cond_node];
                    if (compare) {
                        frame->child = ir->nodes[cond->first].next;
                        frame->phase = 10u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    } else if (cond->kind == TA_IR_UNARY && ta_ir_runtime_operation(cond->opcode) == TA_OP_I32_EQZ && cond->first != 0) {
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    } else {
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = cond_node, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                    }
                } else if (frame->phase == 10u) {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    uint16_t left_reg = ta_bc_protect_local(emitter, last_result, frame->child);
                    emitter->eval_registers[emitter->eval_count++] = left_reg;
                    if (depth >= emitter->limit) { emitter->declined = true; break; }
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = frame->child, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    if (emitter->eval_count >= emitter->limit) { emitter->declined = true; break; }
                    emitter->eval_registers[emitter->eval_count++] = last_result;
                    emitter->temp_top = frame->saved_temp;
                    const ta_bc_label *label = &emitter->labels[frame->label_index];
                    uint32_t op_index = ta_bc_emit_condition_jump(emitter, cond_node, true);
                    if (label->is_loop) emitter->ops[op_index].auxiliary = label->start_pc;
                    else ta_bc_add_patch(emitter, frame->label_index, op_index);
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            }
            case TA_IR_UNREACHABLE: {
                /* A branch landing revives flow even immediately after another arm's return. */
                if (!ta_bc_flow_ended(emitter))
                    ta_bc_emit_op(emitter, (ta_bc_raw_op){.opcode = TA_BC_TRAP, .cost = 1u});
                emitter->temp_top = frame->saved_temp;
                last_result = TA_BC_NO_REG;
                --depth;
                break;
            }
            case TA_IR_THROW:
                if (frame->phase == 0) {
                    if (node->index > UINT16_MAX) { emitter->declined = true; break; }
                    if (node->first != 0) {
                        if (ir->nodes[node->first].next != 0 || depth >= emitter->limit) {
                            emitter->declined = true;
                            break;
                        }
                        frame->phase = 1u;
                        ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                            .node = node->first, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                        });
                        break;
                    }
                    last_result = 0;
                    frame->phase = 1u;
                }
                {
                    uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_THROW, .cost = 1u,
                        .first = node->first != 0 ? last_result : 0,
                        .second = node->first != 0 ? 1u : 0u,
                        .auxiliary = (uint16_t)node->index,
                    });
                    ta_bc_record_site(emitter, op_index, node->site);
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_BR_TABLE:
                if (frame->phase == 0) {
                    uint32_t index_node = node->first;
                    uint32_t first_case = index_node ? ir->nodes[index_node].next : 0;
                    if (index_node == 0 || first_case == 0 || depth >= emitter->limit) {
                        emitter->declined = true;
                        break;
                    }
                    uint32_t case_count = 0;
                    for (uint32_t c = first_case; c != 0; c = ir->nodes[c].next) {
                        if (ir->nodes[c].kind != TA_IR_CASE) { emitter->declined = true; break; }
                        uint32_t label_index = ta_bc_find_label(emitter, ir->nodes[c].target);
                        if (label_index == UINT32_MAX ||
                            (!emitter->labels[label_index].is_loop && emitter->labels[label_index].has_result)) {
                            emitter->declined = true;
                            break;
                        }
                        ++case_count;
                    }
                    if (emitter->declined || case_count == 0 || case_count > UINT16_MAX) {
                        emitter->declined = true;
                        break;
                    }
                    frame->child = first_case;
                    frame->phase = 1u;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = index_node, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                } else {
                    uint16_t index_reg = last_result;
                    uint32_t case_ordinal = 0;
                    uint32_t case_count = 0;
                    for (uint32_t c = frame->child; c != 0; c = ir->nodes[c].next) ++case_count;
                    /* Many cases: a table of their targets rather than a comparison and a constant each. */
                    if (case_count > TA_BC_COMPARED_CASES) {
                        bool reachable = !ta_bc_flow_ended(emitter);
                        ta_bc_emit_op(emitter, (ta_bc_raw_op){
                            .opcode = TA_BC_JMP_TABLE, .first = index_reg, .auxiliary = case_count,
                        });
                        for (uint32_t c = frame->child; c != 0 && !emitter->declined; c = ir->nodes[c].next) {
                            uint32_t label_index = ta_bc_find_label(emitter, ir->nodes[c].target);
                            const ta_bc_label *label = &emitter->labels[label_index];
                            uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                                .opcode = TA_BC_FAR_TARGET, .auxiliary = label->is_loop ? label->start_pc : 0,
                            });
                            emitter->ops[op_index].reachable = reachable;
                            if (!label->is_loop) ta_bc_add_patch(emitter, label_index, op_index);
                        }
                    } else for (uint32_t c = frame->child; c != 0 && !emitter->declined; c = ir->nodes[c].next, ++case_ordinal) {
                        uint32_t label_index = ta_bc_find_label(emitter, ir->nodes[c].target);
                        const ta_bc_label *label = &emitter->labels[label_index];
                        uint32_t next_case = ir->nodes[c].next;
                        if (next_case != 0) {
                            uint16_t k_reg = ta_bc_add_constant(emitter, ta_ir_double_bits((double)case_ordinal));
                            uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                                .opcode = TA_BC_JMP_I32_CMP, .cost = 1u,
                                .destination = 0u, .first = index_reg, .second = k_reg, .third = TA_OP_I32_EQ,
                                .auxiliary = label->is_loop ? label->start_pc : 0,
                            });
                            if (!label->is_loop) ta_bc_add_patch(emitter, label_index, op_index);
                        } else {
                            uint32_t op_index = ta_bc_emit_op(emitter, (ta_bc_raw_op){
                                .opcode = TA_BC_JMP, .cost = 1u,
                                .auxiliary = label->is_loop ? label->start_pc : 0,
                            });
                            if (!label->is_loop) ta_bc_add_patch(emitter, label_index, op_index);
                        }
                    }
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                }
                break;
            case TA_IR_TRY_TABLE:
                /* The body's ops, a range a throw of the tag leaves for the label's end with its
                 * payload in the label's result register. */
                if (frame->phase == 0) {
                    uint32_t label_index = ta_bc_find_label(emitter, node->target);
                    if (label_index == UINT32_MAX || node->type != TA_VOID || node->index > UINT8_MAX ||
                        emitter->labels[label_index].is_loop || !emitter->labels[label_index].has_result) {
                        emitter->declined = true;
                        break;
                    }
                    frame->label_index = (uint16_t)label_index;
                    frame->else_jump = emitter->op_count; /* where the range starts */
                    frame->child = node->first;
                    frame->phase = 1u;
                }
                if (frame->child == 0) {
                    if (emitter->op_count > frame->else_jump) {
                        const ta_bc_label *label = &emitter->labels[frame->label_index];
                        emitter->handlers[emitter->handler_count++] = (ta_bc_raw_handler){
                            .start = frame->else_jump, .end = emitter->op_count, .label_index = frame->label_index,
                            .destination = label->result_register, .tag = (uint16_t)node->index,
                        };
                    }
                    emitter->temp_top = frame->saved_temp;
                    last_result = TA_BC_NO_REG;
                    --depth;
                    break;
                }
                emitter->temp_top = frame->saved_temp;
                if (depth >= emitter->limit) { emitter->declined = true; break; }
                {
                    uint32_t current = frame->child;
                    frame->child = ir->nodes[current].next;
                    ta_bc_push_frame(stack, &depth, (ta_bc_frame){
                        .node = current, .hint = TA_BC_NO_REG, .saved_temp = (uint16_t)emitter->temp_top,
                    });
                }
                break;
            default:
                emitter->declined = true;
                break;
        }
    }

    return last_result;
}

/* Where the payload puts a walk's registers: the locals first, then the temporaries, then the
 * constants. */
typedef struct {
    uint32_t locals;
    uint32_t constants;
    uint32_t registers; /* The locals in registers; a wide slot past them is at TA_BC_MAX_FRAME on. */
    /* A generic entry's lanes past kept are dropped: its locals after them move down by dropped. */
    uint32_t kept, dropped;
    /* While a generic entry is scanned: the highest of lanes 1 to lanes it reads or writes. */
    uint32_t lanes, *reach;
} ta_bc_layout;

static uint8_t ta_bc_remap_register(const ta_bc_layout *layout, uint16_t raw, bool *overflow)
{
    /* A value that never completes: the instruction that reads it never runs (ta_bc_push_args). */
    if (raw == TA_BC_NO_REG) return 0;
    uint32_t resolved = raw;
    if (raw & TA_BC_CONST_TAG) resolved = layout->constants + (raw & ~TA_BC_CONST_TAG);
    else if (raw >= TA_BC_TEMP_BASE) resolved = layout->locals + (raw - TA_BC_TEMP_BASE);
    else if (layout->reach && raw <= layout->lanes && raw > *layout->reach) *layout->reach = raw;
    else if (raw > layout->kept + layout->dropped) resolved = raw - layout->dropped;
    else if (raw > layout->kept) *overflow = true; /* A dropped lane: the scan keeps every lane read. */
    if (resolved > TA_BC_MAX_FRAME) {
        *overflow = true;
        return 0;
    }
    return (uint8_t)resolved;
}

static bool ta_bc_remap_op(const ta_bc_raw_op *raw, const ta_bc_layout *layout, ta_bc_op *out)
{
    bool overflow = false;
    uint8_t dst = 0, a = 0, b = 0, c = 0;
    switch (raw->opcode) {
        case TA_BC_NOP:
        case TA_BC_FAR_TARGET: /* Written from its jump (ta_bc_write_payload). */
            break;
        case TA_BC_MOV:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_GLOBAL_GET:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            break;
        case TA_BC_CONST:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            b = (uint8_t)(raw->auxiliary >> 16);
            c = (uint8_t)(raw->auxiliary >> 24);
            break;
        case TA_BC_GLOBAL_SET:
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_JMP_TABLE:
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_WIDE_GET:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            break;
        case TA_BC_WIDE_SET:
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_GLOBAL_INIT_GET:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = (uint8_t)raw->first; /* raw global index for flag */
            break;
        case TA_BC_PACK_WORD:
        case TA_BC_F64_ADD:
        case TA_BC_F64_SUB:
        case TA_BC_F64_MUL:
        case TA_BC_F64_DIV:
        case TA_BC_I64_EQ:
        case TA_BC_I64_NE:
        case TA_BC_I64_OR:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            b = ta_bc_remap_register(layout, raw->second, &overflow);
            break;
        case TA_BC_F64_CMP:
        case TA_BC_I32_ARITH:
        case TA_BC_I32_CMP:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            b = ta_bc_remap_register(layout, raw->second, &overflow);
            c = (uint8_t)raw->third; /* WASM sub-opcode */
            break;
        case TA_BC_F64_NEG:
        case TA_BC_I32_EQZ:
        case TA_BC_I64_EXTEND_I32_U:
        case TA_BC_I32_WRAP_I64:
        case TA_BC_F64_CONVERT_I32_S:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_JMP:
        case TA_BC_JMP_FAR:
            c = (uint8_t)raw->third;
            if (c != 0) {
                dst = ta_bc_remap_register(layout, raw->destination, &overflow);
                a = ta_bc_remap_register(layout, raw->first, &overflow);
            }
            break;
        case TA_BC_JMP_FALSE:
        case TA_BC_JMP_TRUE:
        case TA_BC_JMP_FALSE_FAR:
        case TA_BC_JMP_TRUE_FAR:
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_JMP_I64_CMP:
        case TA_BC_JMP_F64_CMP:
        case TA_BC_JMP_I32_CMP:
        case TA_BC_JMP_I64_CMP_FAR:
        case TA_BC_JMP_F64_CMP_FAR:
        case TA_BC_JMP_I32_CMP_FAR:
            dst = (uint8_t)raw->destination; /* invert flag */
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            b = ta_bc_remap_register(layout, raw->second, &overflow);
            c = (uint8_t)raw->third; /* WASM sub-opcode */
            break;
        case TA_BC_RETURN:
            a = (uint8_t)raw->first; /* has_result flag */
            if (a != 0) dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            break;
        case TA_BC_RETURN_MULTI:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = (uint8_t)raw->first; /* result count */
            if ((uint32_t)dst + raw->first > layout->constants || (uint32_t)dst + raw->first > TA_BC_MAX_FRAME)
                overflow = true;
            break;
        case TA_BC_CALL_GUEST_MULTI:
            dst = (uint8_t)raw->destination; /* result count */
            a = (uint8_t)(raw->first & 0xffu); /* bc_args offset */
            b = (uint8_t)(raw->first >> 8);
            c = (uint8_t)raw->third; /* argument count */
            break;
        case TA_BC_THROW:
            b = (uint8_t)raw->second; /* has_value flag */
            if (b != 0) a = ta_bc_remap_register(layout, raw->first, &overflow);
            break;
        case TA_BC_TRAP:
            break;
        case TA_BC_SHAPE_WRITE:
        case TA_BC_SHAPE_LITERAL:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = (uint8_t)raw->second; /* arg count */
            b = (uint8_t)(raw->first & 0xffu); /* bc_args offset */
            c = (uint8_t)(raw->first >> 8);
            break;
        case TA_BC_DISPATCH_CALL:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = (uint8_t)raw->first; /* supplied; the pad is the dispatch's arity less it */
            b = (uint8_t)(raw->third & 0xffu); /* bc_args offset */
            c = (uint8_t)(raw->third >> 8);
            break;
        case TA_BC_SCALAR:
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            if (raw->auxiliary == 2u) b = ta_bc_remap_register(layout, raw->second, &overflow);
            c = (uint8_t)raw->third; /* WASM opcode */
            break;
        case TA_BC_CALL_INTRINSIC:
        case TA_BC_CALL_GUEST:
        case TA_BC_CALL_INDIRECT: {
            uint32_t argc = raw->third & 0x7fu;
            bool has_result = (raw->third & 0x80u) != 0;
            if (has_result) dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            if (argc > 2u) {
                a = (uint8_t)(raw->first & 0xffu); /* bc_args offset */
                b = (uint8_t)(raw->first >> 8);
            } else {
                if (argc >= 1u) a = ta_bc_remap_register(layout, raw->first, &overflow);
                if (argc >= 2u) b = ta_bc_remap_register(layout, raw->second, &overflow);
            }
            c = (uint8_t)raw->third;
            break;
        }
        default:
            /* Specialized hot intrinsics (<= 3 register operands). */
            dst = ta_bc_remap_register(layout, raw->destination, &overflow);
            a = ta_bc_remap_register(layout, raw->first, &overflow);
            b = ta_bc_remap_register(layout, raw->second, &overflow);
            c = ta_bc_remap_register(layout, raw->third, &overflow);
            break;
    }
    *out = (ta_bc_op){
        .opcode = raw->opcode,
        .cost = raw->cost,
        .dst = dst,
        .a = a,
        .b = b,
        .c = c,
        .aux = (uint16_t)raw->auxiliary,
    };
    if (raw->opcode == TA_BC_WIDE_GET || raw->opcode == TA_BC_WIDE_SET)
        out->aux = (uint16_t)(TA_BC_MAX_FRAME + raw->auxiliary - layout->registers);
    return !overflow;
}

/* Checks a multi call's combined operand list against the final layout: destinations are writable
 * window slots before the constants, arguments may also read constants. */
static bool ta_bc_multi_args_valid(const ta_bc_emitter *emitter, const ta_bc_raw_op *raw, const ta_bc_layout *layout)
{
    if (raw->opcode != TA_BC_CALL_GUEST_MULTI) return true;
    uint32_t offset = raw->first, count = raw->destination, argc = raw->third;
    if (offset > emitter->arg_count || count + argc > emitter->arg_count - offset) return false;
    uint32_t arg_limit = layout->constants + emitter->constant_count;
    if (arg_limit > TA_BC_MAX_FRAME) arg_limit = TA_BC_MAX_FRAME;
    bool overflow = false;
    for (uint32_t r = 0; r < count + argc; ++r) {
        uint8_t reg = ta_bc_remap_register(layout, emitter->args[offset + r], &overflow);
        if (overflow) return false;
        if (r < count ? reg >= layout->constants : reg >= arg_limit) return false;
    }
    return true;
}

static void ta_bc_write_u16_le(ta_writer *writer, uint16_t value)
{
    ta_write_byte(writer, (uint8_t)(value & 0xffu));
    ta_write_byte(writer, (uint8_t)(value >> 8));
}

static void ta_bc_write_u64_le(ta_writer *writer, uint64_t value)
{
    for (uint32_t shift = 0; shift < 64u; shift += 8u)
        ta_write_byte(writer, (uint8_t)((value >> shift) & 0xffu));
}

/* What the last walk left: its root's value register, and the function's result type. */
typedef struct {
    uint16_t value;
    uint8_t type;
} ta_bc_result;

/* Register bytecode whose walk or payload did not fit the compile workspace is a LIMIT naming the
 * workspace, so a caller compiles again in a larger one (d-no-arbitrary-limits); a caller without a
 * place still sees LIMIT and names the workspace when the compile ends. */
static void ta_bc_workspace_limit(ta_body *body)
{
    if (body == NULL || body->place == NULL) return;
    ta_fail(body->place->compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
        "bytecode emission exceeds compilation workspace", body->place->source_index, body->place->offset, {0}});
}

/* Writes the function's payload and its call and position sites from what the emitter's walks
 * emitted, at the bottom of the scratch arena; false, with the bottom as it was, if the function
 * declined. */
static bool ta_bc_write_payload(const ta_bc_emitter *walked, ta_bc_result result)
{
    ta_bc_emitter emitter = *walked;
    ta_program *program = emitter.body->program;
    ta_function *function = emitter.body->function;
    size_t mark = program->scratch->used;
    /* Sites linked before a later allocation fails go with the arena tail the failure gives back. */
    ta_call_site *calls_mark = program->calls;
    ta_bc_position_site *positions_mark = program->bc_positions;
    uint16_t result_reg = result.value;
    uint32_t total_locals = function->parameter_count + function->local_count;
    if (total_locals > TA_BC_MAX_WIDE_FRAME - TA_BC_MAX_FRAME + emitter.local_count) return false;
    if (!emitter.declined) {
        bool has_end_jump = false;
        for (uint32_t index = 0; index < emitter.op_count; ++index) {
            uint8_t op = emitter.ops[index].opcode;
            if ((ta_bc_is_jump(op) || op == TA_BC_FAR_TARGET) && emitter.ops[index].auxiliary == emitter.op_count) {
                has_end_jump = true;
                break;
            }
        }
        bool need_return = has_end_jump || !ta_bc_flow_ended(&emitter);
        bool dead_tail = emitter.op_count != 0 && !emitter.ops[emitter.op_count - 1u].reachable;
        if (function->result_shape != NULL && (need_return || dead_tail)) {
            emitter.declined = true;
        } else if (need_return) {
            bool has_result = result.type != TA_VOID;
            if (has_result && result_reg == TA_BC_NO_REG) {
                if (has_end_jump) {
                    /* Unreachable synthetic landing pad after branches to function end: return 0. */
                    ta_bc_emit_op(&emitter, (ta_bc_raw_op){
                        .opcode = TA_BC_RETURN, .cost = 1u, .destination = 0, .first = 1u,
                    });
                } else {
                    emitter.declined = true;
                }
            } else {
                ta_bc_emit_op(&emitter, (ta_bc_raw_op){
                    .opcode = TA_BC_RETURN, .cost = 1u,
                    .destination = has_result ? result_reg : 0,
                    .first = has_result ? 1u : 0u,
                });
            }
        } else if (dead_tail) {
            /* A trapping operand can leave dead stores or calls after the terminator. Flow
             * remains ended, but the portable payload must also end in a terminal instruction. */
            ta_bc_emit_op(&emitter, (ta_bc_raw_op){.opcode = TA_BC_TRAP, .cost = 1u});
        }
    }

    /* The registers: the locals, the temporaries, then the constants. A function with wide slots
     * ends the window with its constants and has its wide slots after it, all of them roots (the
     * loader reads the shape from a root count past the window). */
    uint32_t registers = emitter.local_slots;
    /* A generic entry's frame keeps the lanes up to the highest its code reads: a call fills no more
     * than those (ta_prepared_function.dropped_lanes). Its type stays the program's width. */
    uint32_t lanes = program->arity, reach = 0;
    if (emitter.body->generic_source && function->parameter_count == lanes + 4u && total_locals == registers) {
        ta_bc_layout scan = {.lanes = lanes, .reach = &reach};
        bool ignored = false;
        for (uint32_t index = 0; index < emitter.op_count; ++index) {
            ta_bc_op unused;
            (void)ta_bc_remap_op(&emitter.ops[index], &scan, &unused);
        }
        for (uint32_t index = 0; index < emitter.arg_count; ++index) ta_bc_remap_register(&scan, emitter.args[index], &ignored);
        for (uint32_t index = 0; index < emitter.handler_count; ++index)
            ta_bc_remap_register(&scan, emitter.handlers[index].destination, &ignored);
    } else reach = lanes;
    uint32_t dropped = lanes > reach ? lanes - reach : 0;
    registers -= dropped;
    uint32_t root_count = registers + (emitter.max_temp - TA_BC_TEMP_BASE);
    uint32_t frame_width = root_count + emitter.constant_count;
    ta_bc_layout layout = {registers, root_count, registers, .kept = reach, .dropped = dropped};
    if (total_locals > registers + dropped) {
        layout.constants = TA_BC_MAX_FRAME - emitter.constant_count;
        root_count = TA_BC_MAX_FRAME + (total_locals - registers);
    }
    if (emitter.declined || emitter.op_count == 0 || frame_width > TA_BC_MAX_FRAME) {
        program->scratch->used = mark;
        return false;
    }

    /* Serialize the function's portable payload (header + constants + 8-byte ops + args) into
     * program->scratch, keeping exact op_offset values for call fixups in ta_bc_link. */
    size_t max_bytes = 40u + (size_t)emitter.constant_count * 8u + (size_t)emitter.pool_count * 8u +
                       (size_t)emitter.op_count * 8u + (size_t)emitter.arg_count + (size_t)emitter.handler_count * 17u;
    uint8_t *payload = ta_allocate(program->scratch, max_bytes, 1);
    if (payload == NULL) {
        ta_bc_workspace_limit(emitter.body);
        program->scratch->used = mark;
        return false;
    }
    ta_buffer buffer = {payload, max_bytes, 0};
    ta_writer writer = {&buffer, false};
    ta_write_unsigned(&writer, root_count);
    ta_write_unsigned(&writer, emitter.constant_count);
    ta_write_unsigned(&writer, emitter.op_count);
    ta_write_unsigned(&writer, emitter.arg_count);
    ta_write_unsigned(&writer, emitter.handler_count);
    ta_write_unsigned(&writer, emitter.pool_count);
    /* The slots a suspended frame keeps; a function with wide slots keeps them all. */
    ta_write_unsigned(&writer, total_locals > registers + dropped ? root_count : registers + emitter.suspended_temps);
    ta_write_unsigned(&writer, dropped);
    for (uint32_t index = 0; index < emitter.constant_count; ++index)
        ta_bc_write_u64_le(&writer, emitter.constants[index]);
    for (uint32_t index = 0; index < emitter.pool_count; ++index)
        ta_bc_write_u64_le(&writer, emitter.pool[index]);
    size_t ops_offset = buffer.length;
    bool arg_overflow = false;
    for (uint32_t index = 0; index < emitter.op_count; ++index) {
        ta_bc_op packed = {0};
        if (!ta_bc_remap_op(&emitter.ops[index], &layout, &packed) ||
            !ta_bc_multi_args_valid(&emitter, &emitter.ops[index], &layout))
            arg_overflow = true;
        if (packed.opcode == TA_BC_FAR_TARGET) {
            /* A far jump's target is the jump's; a table's its own. */
            uint8_t owner = emitter.ops[index - 1u].opcode;
            uint32_t target = owner >= TA_BC_JMP_FAR && owner <= TA_BC_JMP_I32_CMP_FAR ?
                emitter.ops[index - 1u].auxiliary : emitter.ops[index].auxiliary;
            packed.aux = (uint16_t)target;
            packed.b = (uint8_t)(target >> 16);
            packed.c = (uint8_t)(target >> 24);
        }
        ta_write_byte(&writer, packed.opcode);
        ta_write_byte(&writer, packed.cost);
        ta_write_byte(&writer, packed.dst);
        ta_write_byte(&writer, packed.a);
        ta_write_byte(&writer, packed.b);
        ta_write_byte(&writer, packed.c);
        ta_bc_write_u16_le(&writer, packed.aux);
    }
    for (uint32_t index = 0; index < emitter.arg_count; ++index) {
        uint8_t reg = ta_bc_remap_register(&layout, emitter.args[index], &arg_overflow);
        ta_write_byte(&writer, reg);
    }
    for (uint32_t index = 0; index < emitter.handler_count; ++index) {
        const ta_bc_raw_handler *handler = &emitter.handlers[index];
        if (!handler->resolved) arg_overflow = true;
        ta_write_unsigned(&writer, handler->start);
        ta_write_unsigned(&writer, handler->end);
        ta_write_unsigned(&writer, handler->target);
        ta_write_byte(&writer, ta_bc_remap_register(&layout, handler->destination, &arg_overflow));
        ta_write_byte(&writer, (uint8_t)handler->tag);
    }
    if (writer.failed || arg_overflow) {
        program->scratch->used = mark;
        return false;
    }

    size_t payload_length = buffer.length;
    uint32_t owner_index = (uint32_t)(function - program->functions);

    /* Attach intrinsic and direct-call fixups and register-PC source positions onto program lists. */
    for (uint32_t index = 0; index < emitter.op_count; ++index) {
        if (!emitter.ops[index].intrinsic) continue;
        ta_call_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_call_site));
        if (site == NULL) {
            ta_bc_workspace_limit(emitter.body);
            program->scratch->used = mark;
            program->calls = calls_mark;
            return false;
        }
        *site = (ta_call_site){
            .previous = program->calls,
            .owner = owner_index,
            .op_offset = (uint32_t)(ops_offset + (size_t)index * 8u + 6u),
            .function = emitter.ops[index].auxiliary,
            .resolved = UINT32_MAX,
            .intrinsic = true,
        };
        program->calls = site;
    }
    for (uint32_t index = 0; index < emitter.call_count; ++index) {
        ta_call_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_call_site));
        if (site == NULL) {
            ta_bc_workspace_limit(emitter.body);
            program->scratch->used = mark;
            program->calls = calls_mark;
            return false;
        }
        *site = (ta_call_site){
            .previous = program->calls,
            .owner = owner_index,
            .op_offset = (uint32_t)(ops_offset + (size_t)emitter.calls[index].op_index * 8u + 6u),
            .function = emitter.calls[index].function,
            .resolved = UINT32_MAX,
        };
        program->calls = site;
    }
    for (uint32_t index = 0; index < emitter.site_count; ++index) {
        ta_bc_position_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_bc_position_site));
        if (site == NULL) {
            ta_bc_workspace_limit(emitter.body);
            program->scratch->used = mark;
            program->calls = calls_mark;
            program->bc_positions = positions_mark;
            return false;
        }
        *site = (ta_bc_position_site){
            .previous = program->bc_positions,
            .owner = owner_index,
            .rpc = emitter.sites[index].op_index,
            .source = emitter.sites[index].source,
            .offset = emitter.sites[index].offset,
        };
        program->bc_positions = site;
    }

    function->bc_code = (ta_bytes){payload, payload_length};
    return true;
}

/* A function written as several trees in turn (a module's start, between the code written around
 * its modules' top levels): what the walks have emitted so far, which each walk appends to, in
 * arrays from the arena ta_bc_series_open was given, until ta_bc_series_close writes the payload. */
struct ta_bc_series {
    ta_bc_emitter emitter;
    ta_arena *arena;
    uint32_t handler_capacity;
    ta_bc_result result;
};

/* An array of count items of size bytes that needs room for wanted items. */
typedef struct {
    void *data;
    size_t size;
    uint32_t count, capacity, wanted;
} ta_bc_array;

/* The array's items, copied to a larger array from the arena when it has less room than wanted
 * (its capacity then grows); NULL when the arena is spent. */
static void *ta_bc_reserve(ta_arena *arena, ta_bc_array *array)
{
    if (array->capacity >= array->wanted) return array->data;
    uint32_t capacity = array->capacity * 2u > array->wanted ? array->capacity * 2u : array->wanted;
    uint8_t *data = ta_allocate(arena, (size_t)capacity * array->size, 8);
    if (data == NULL) return NULL;
    const uint8_t *from = array->data;
    for (size_t index = 0; index < (size_t)array->count * array->size; ++index) data[index] = from[index];
    array->capacity = capacity;
    return data;
}

/* Gives the series' emitter room for one more tree of node_count nodes; false when the arena is
 * spent. */
static bool ta_bc_series_reserve(ta_bc_series *series, uint32_t node_count)
{
    ta_bc_emitter *emitter = &series->emitter;
    /* A tree that may take the function past what a jump's aux addresses, and every tree after it,
     * has far jumps: a tree's jumps stay inside it, so the near jumps before it keep their targets. */
    if (emitter->op_count + node_count * 2u + 8u > TA_BC_MAX_OPS) emitter->far = true;
    uint32_t ops = emitter->op_count + node_count * (emitter->far ? 3u : 2u) + 8u, args = emitter->arg_count + node_count + 8u;
    ta_bc_array arrays[] = {
        {emitter->ops, sizeof *emitter->ops, emitter->op_count, emitter->op_capacity, ops < ta_bc_op_limit(emitter) ? ops : ta_bc_op_limit(emitter)},
        {emitter->args, sizeof *emitter->args, emitter->arg_count, emitter->arg_capacity, args < TA_BC_MAX_ARGS ? args : TA_BC_MAX_ARGS},
        {emitter->calls, sizeof *emitter->calls, emitter->call_count, emitter->call_capacity, emitter->call_count + node_count / 2u + 8u},
        {emitter->sites, sizeof *emitter->sites, emitter->site_count, emitter->site_capacity, emitter->site_count + node_count + 8u},
        {emitter->handlers, sizeof *emitter->handlers, emitter->handler_count, series->handler_capacity, emitter->handler_count + node_count + 8u},
        {emitter->pool, sizeof *emitter->pool, emitter->pool_count, emitter->pool_capacity, emitter->pool_count + node_count + 8u},
    };
    void *grown[sizeof arrays / sizeof arrays[0]];
    for (uint32_t index = 0; index < sizeof arrays / sizeof arrays[0]; ++index)
        if ((grown[index] = ta_bc_reserve(series->arena, &arrays[index])) == NULL) return false;
    emitter->ops = grown[0];
    emitter->op_capacity = arrays[0].capacity;
    emitter->args = grown[1];
    emitter->arg_capacity = arrays[1].capacity;
    emitter->calls = grown[2];
    emitter->call_capacity = arrays[2].capacity;
    emitter->sites = grown[3];
    emitter->site_capacity = arrays[3].capacity;
    emitter->handlers = grown[4];
    series->handler_capacity = arrays[4].capacity;
    bool regrown = emitter->pool_slots == NULL || emitter->pool_capacity != arrays[5].capacity;
    emitter->pool = grown[5];
    emitter->pool_capacity = arrays[5].capacity;
    if (regrown) {
        uint32_t slot_count = ta_bc_pool_slots(emitter->pool_capacity);
        uint32_t *slots = ta_allocate(series->arena, (size_t)slot_count * sizeof *slots, _Alignof(uint32_t));
        if (slots == NULL) return false;
        ta_bc_pool_index(emitter, slots, slot_count);
    }
    return true;
}

bool ta_bc_series_open(ta_body *body, ta_arena *arena)
{
    body->bc_series = NULL;
    ta_bc_series *series = ta_allocate(arena, sizeof *series, _Alignof(ta_bc_series));
    uint64_t *constants = ta_allocate(arena, TA_BC_MAX_FRAME * sizeof *constants, _Alignof(uint64_t));
    if (series == NULL || constants == NULL) return false;
    *series = (ta_bc_series){
        .emitter = {.body = body, .arena = body->program->scratch, .constants = constants,
            .temp_top = TA_BC_TEMP_BASE, .max_temp = TA_BC_TEMP_BASE, .temp_reserve = TA_BC_TEMP_RESERVE},
        .arena = arena,
        .result = {TA_BC_NO_REG, TA_VOID},
    };
    body->bc_series = series;
    return true;
}

bool ta_bc_series_close(ta_body *body)
{
    ta_bc_series *series = body->bc_series;
    body->bc_series = NULL;
    if (series == NULL || series->emitter.declined) return false;
    return ta_bc_write_payload(&series->emitter, series->result);
}

/* Emits Backend A register bytecode directly from an optimized, representation-checked ta_ir tree.
 * Returns true if fn->bc_code was populated, or the tree was appended to the body's series; false
 * if emission failed (a series then writes nothing). The walk's working memory comes
 * from the top of the scratch arena and goes back there. */
bool ta_ir_emit_bc(ta_ir *ir, ta_body *body, uint32_t root)
{
    ta_bc_series *series = body->bc_series;
    if (ir == NULL || ir->failed || root == 0 || root >= ir->count) {
        if (series) series->emitter.declined = true;
        return false;
    }
    ta_program *program = body->program;
    ta_function *function = body->function;
    if (function == NULL) return false;
    uint32_t total_locals = function->parameter_count + function->local_count;
    if (total_locals > TA_BC_MAX_WIDE_FRAME - TA_BC_MAX_FRAME + TA_BC_WIDE_LOCALS || (series && series->emitter.declined)) {
        if (series) series->emitter.declined = true;
        return false;
    }
    /* A named initializer adds arity - 1 padding operands and its zero supplied count
     * during selection, not to the IR. Reserve as for those former physical nodes,
     * including pooled constants and operand lists, in both single trees and series. */
    uint64_t expanded = ir->count + (uint64_t)ir->named_initializers * program->arity;
    if (expanded > (UINT32_MAX - 8u) / 3u) {
        if (series) series->emitter.declined = true;
        return false;
    }
    uint32_t selected_count = (uint32_t)expanded;
    if (series && !ta_bc_series_reserve(series, selected_count)) {
        ta_bc_workspace_limit(body);
        series->emitter.declined = true;
        return false;
    }

    uint32_t limit = selected_count + 8u;
    /* A function that may have more instructions than a jump's aux addresses has far jumps, each
     * with the instruction its target is in. */
    bool far = selected_count * 2u + 8u > TA_BC_MAX_OPS;
    uint32_t op_capacity = selected_count * (far ? 3u : 2u) + 8u;
    if (op_capacity > TA_BC_MAX_FAR_OPS) op_capacity = TA_BC_MAX_FAR_OPS;
    uint32_t arg_capacity = limit < TA_BC_MAX_ARGS ? limit : TA_BC_MAX_ARGS;
    uint32_t call_capacity = ir->count / 2u + 8u;
    uint32_t site_capacity = limit;
    /* The walk's own stacks first; a series keeps the rest in its arrays. */
    size_t sizes[] = {
        limit * sizeof(ta_bc_frame), limit * sizeof(ta_bc_label), limit * sizeof(ta_bc_patch), limit * sizeof(uint16_t),
        op_capacity * sizeof(ta_bc_raw_op), arg_capacity * sizeof(uint16_t), TA_BC_MAX_FRAME * sizeof(uint64_t),
        call_capacity * sizeof(ta_bc_pending_call), site_capacity * sizeof(ta_bc_pending_site),
        limit * sizeof(ta_bc_raw_handler), limit * sizeof(uint64_t), ta_bc_pool_slots(limit) * sizeof(uint32_t),
        total_locals * sizeof(uint16_t),
        sizeof(ta_frame_live) + total_locals,
    };
    enum { TA_BC_BUFFERS = sizeof sizes / sizeof sizes[0], TA_BC_WALK_BUFFERS = 4 };
    uint32_t buffer_count = series ? TA_BC_WALK_BUFFERS : TA_BC_BUFFERS;
    size_t total = 0;
    for (uint32_t index = 0; index < buffer_count; ++index) total += (sizes[index] + 7u) & ~(size_t)7u;
    size_t top = program->scratch->capacity;
    uint8_t *block = ta_take_top(program->scratch, total);
    if (block == NULL) {
        /* Register code is what runs the function: a workspace too small for its walk is a limit a
         * larger one meets, never a function left without it. */
        ta_bc_workspace_limit(body);
        if (series) series->emitter.declined = true;
        return false;
    }
    void *buffers[TA_BC_BUFFERS];
    for (uint32_t index = 0; index < buffer_count; ++index) {
        buffers[index] = block;
        block += (sizes[index] + 7u) & ~(size_t)7u;
    }
    ta_bc_emitter emitter = series ? series->emitter : (ta_bc_emitter){
        .body = body,
        .arena = program->scratch,
        .ops = buffers[4],
        .op_capacity = op_capacity,
        .args = buffers[5],
        .arg_capacity = arg_capacity,
        .constants = buffers[6],
        .calls = buffers[7],
        .call_capacity = call_capacity,
        .sites = buffers[8],
        .site_capacity = site_capacity,
        .handlers = buffers[9],
        .pool = buffers[10],
        .pool_capacity = limit,
        .pool_slots = buffers[11],
        .pool_mask = ta_bc_pool_slots(limit) - 1,
        .max_temp = TA_BC_TEMP_BASE,
        .temp_reserve = TA_BC_TEMP_RESERVE,
        .far = far,
    };
    emitter.ir = ir;
    emitter.limit = limit;
    emitter.stack = buffers[0];
    emitter.labels = buffers[1];
    emitter.label_count = 0;
    emitter.patches = buffers[2];
    emitter.patch_count = 0;
    emitter.eval_registers = buffers[3];
    emitter.eval_count = 0;
    emitter.local_count = total_locals < TA_BC_WIDE_LOCALS ? total_locals : TA_BC_WIDE_LOCALS;
    if (series) {
        /* The earlier trees' constants took registers expecting at most TA_BC_SERIES_GROWTH more
         * locals: the locals past what they and the temporaries leave are wide slots. The window
         * never narrows, since the earlier trees' code holds its locals in registers. */
        uint32_t temporaries = emitter.max_temp - TA_BC_TEMP_BASE;
        uint32_t taken = (temporaries > emitter.temp_reserve ? temporaries : emitter.temp_reserve) + emitter.constant_count;
        uint32_t room = taken < TA_BC_MAX_FRAME ? TA_BC_MAX_FRAME - taken : 0;
        if (emitter.local_count > room) emitter.local_count = room;
        if (emitter.local_count < series->emitter.local_count) emitter.local_count = series->emitter.local_count;
    }
    emitter.local_slots = emitter.local_count;
    emitter.total_locals = total_locals;
    uint16_t *slots = NULL;
    uint8_t compact_types[TA_FRAME_LOCAL_INTERVALS] = {0};
    uint32_t slot_last[TA_BC_WIDE_LOCALS] = {0};
    bool compact_frame = false;
    if (!series) {
        slots = buffers[12];
        for (uint32_t local = 0; local < total_locals; ++local) slots[local] = (uint16_t)local;
        emitter.coalesced = slots;
        if (ir->function == function && ir->arena != NULL && total_locals <= TA_FRAME_LOCAL_INTERVALS &&
            total_locals > function->parameter_count) {
            ta_frame_live *live = buffers[13];
            ta_zero(live, sizeof *live + total_locals);
            live->count = total_locals;
            ta_continuation_plan plan = {0};
            ta_ir_continuation_outputs outputs = {.plan = &plan, .live = live,
                .positions = ta_take_top(program->scratch, ir->count * sizeof(uint32_t))};
            size_t used = ir->arena->used;
            bool available = ta_ir_continuations(ir, root, &outputs) && live->intervals != NULL;
            if (available) {
                if (total_locals > function->parameter_count + 1u) {
                    bool compact = total_locals <= emitter.local_count;
                    compact_frame = compact;
                    ta_bc_liveness liveness = {
                        .ir = ir,
                        .intervals = live->intervals,
                        .slots = slots,
                        .types = compact_types,
                        .parameters = function->parameter_count,
                        .first_slot = emitter.body->generic_source ? function->parameter_count : 0u,
                        .locals = emitter.local_count,
                        .root = root,
                        .function = function,
                        .register_locals = &emitter.local_slots,
                        .compact = compact,
                    };
                    ta_bc_coalesce_locals(&liveness);
                }
                ta_bc_slot_liveness(&emitter, &outputs, slot_last);
            }
            ir->arena->used = used;
        }
    }
    emitter.temp_top = TA_BC_TEMP_BASE;
    if (!series) ta_bc_pool_index(&emitter, emitter.pool_slots, emitter.pool_mask + 1);
    ta_bc_emitter fresh = emitter;
    uint32_t min_locals = series ? series->emitter.local_count : function->parameter_count;
    if (min_locals < function->parameter_count) min_locals = function->parameter_count;
    size_t mark = program->scratch->used;
    uint16_t value = ta_bc_walk(&emitter, root);
    if (compact_frame && !emitter.declined &&
        emitter.local_slots + (emitter.max_temp - TA_BC_TEMP_BASE) + emitter.constant_count > TA_BC_MAX_FRAME) {
        /* The compact frame overflows with its temporaries and constants: retry from the original
         * frame layout so the spill loop below can move locals into wide slots. */
        for (uint32_t local = 0; local < total_locals; ++local) slots[local] = (uint16_t)local;
        fresh.local_slots = fresh.local_count;
        compact_frame = false;
        if (min_locals + (emitter.max_temp - TA_BC_TEMP_BASE) + fresh.constant_count >= TA_BC_MAX_FRAME)
            emitter.declined = true;
    }
    /* A function whose temporaries outgrew what its locals and constants left them is walked again,
     * spilling excess locals past min_locals into wide slots and pooling constants that no longer
     * fit; each pass can add a few temporaries for wide-slot accesses or pooled constants. */
    for (uint32_t walk = 0; !emitter.declined && walk < 4u; ++walk) {
        uint32_t temporaries = emitter.max_temp - TA_BC_TEMP_BASE;
        if (emitter.local_slots + temporaries + emitter.constant_count <= TA_BC_MAX_FRAME) break;
        if (min_locals + temporaries + fresh.constant_count >= TA_BC_MAX_FRAME) break;
        program->scratch->used = mark;
        uint32_t needed = temporaries + 8u * (walk + 1u);
        if (needed > fresh.temp_reserve) fresh.temp_reserve = needed;
        uint32_t reserve = fresh.temp_reserve + fresh.constant_count;
        uint32_t max_locals = TA_BC_MAX_FRAME > reserve ? TA_BC_MAX_FRAME - reserve : 0;
        if (max_locals < min_locals) max_locals = min_locals;
        if (fresh.local_count > max_locals) fresh.local_count = max_locals;
        fresh.local_slots = fresh.local_count;
        emitter = fresh;
        ta_bc_pool_index(&emitter, emitter.pool_slots, emitter.pool_mask + 1); /* The walk before filled it. */
        emitter.positions = NULL; /* Spilling changes the slot map. */
        value = ta_bc_walk(&emitter, root);
    }
    if (!series && compact_frame && !emitter.declined) {
        uint32_t compact_count = emitter.local_slots - function->parameter_count;
        function->local_count = compact_count;
        for (uint32_t index = 0; index < compact_count; ++index)
            function->local_types[index] = compact_types[function->parameter_count + index];
    }
    bool emitted;
    if (series) {
        uint32_t temporaries = emitter.max_temp - TA_BC_TEMP_BASE;
        if (emitter.local_slots + temporaries + emitter.constant_count > TA_BC_MAX_FRAME) emitter.declined = true;
        series->emitter = emitter;
        series->result = (ta_bc_result){value, ir->result};
        emitted = !emitter.declined;
    } else {
        emitted = ta_bc_write_payload(&emitter, (ta_bc_result){value, ir->result});
    }
    program->scratch->capacity = top;
    return emitted;
}

/* The lanes a payload's generic entry drops: the eighth number of its header (ta_bc_write_payload). */
static uint32_t ta_bc_payload_dropped(ta_bytes payload)
{
    size_t at = 0;
    for (uint32_t field = 0; field < 7u; ++field)
        while (at < payload.length && (payload.data[at++] & 0x80u)) {}
    uint32_t value = 0;
    for (uint32_t shift = 0; at < payload.length && shift < 32u; shift += 7u) {
        uint8_t byte = payload.data[at++];
        value |= (uint32_t)(byte & 0x7fu) << shift;
        if (!(byte & 0x80u)) break;
    }
    return value;
}

/* Patches register call aux fields once program->intrinsic_count and program->dispatch settle.
 * An unresolved target or one outside the operand's range fails linking. */
bool ta_bc_link(ta_program *program)
{
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        if (call->owner >= program->function_count) continue;
        ta_function *owner = &program->functions[call->owner];
        if (owner->bc_code.data == NULL || call->op_offset + 2u > owner->bc_code.length) continue;
        if (call->intrinsic) {
            if (call->function >= program->intrinsic_count) return false;
            ta_patch_call(program, call, call->function);
            continue;
        }
        uint32_t target = call->function;
        if (target == TA_CALL_DISPATCH) {
            if (!program->table_count && !program->regex_objects) {
                /* No guest call targets: the call goes to the native frame import;
                 * a plain call of it is an intrinsic call. */
                target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
                uint8_t *opcode = (uint8_t *)owner->bc_code.data + call->op_offset - 6u;
                if (*opcode == TA_BC_CALL_GUEST) *opcode = TA_BC_CALL_INTRINSIC;
            } else if (!program->dispatch) {
                return false;
            } else {
                target = program->dispatch + program->intrinsic_count;
            }
        } else if (target == UINT32_MAX) {
            target = program->construct + program->intrinsic_count;
        } else if (target < program->function_count && (program->functions[target].bc_code.length == 0 ||
                                                         ta_bc_payload_dropped(program->functions[target].bc_code) == 0)) {
            target += program->intrinsic_count;
        } else {
            return false;
        }
        if (target > UINT16_MAX) return false;
        ta_patch_call(program, call, target);
    }
    return true;
}
