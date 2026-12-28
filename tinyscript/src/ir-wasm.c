/* WebAssembly instruction selection, label depths and byte encoding. */

#include "ir-wasm.h"

static uint8_t ta_ir_wasm(uint8_t type)
{
    return type == TA_IR_NEVER ? TA_VOID : ta_wasm_type(type);
}

static uint32_t ta_ir_ordinal(const ta_ir *ir, uint32_t parent, uint32_t child)
{
    uint32_t ordinal = 0;
    for (uint32_t at = ir->nodes[parent].first; at != 0 && at != child; at = ir->nodes[at].next) ++ordinal;
    return ordinal;
}

static uint32_t ta_ir_depth(const ta_ir *ir, uint32_t node, uint32_t target)
{
    uint32_t depth = 0;
    for (uint32_t from = node, at = ir->nodes[node].parent; at != 0; from = at, at = ir->nodes[at].parent) {
        const ta_ir_kind *kind = &ta_ir_kinds[ir->nodes[at].kind];
        bool inside = kind->opens && ta_ir_ordinal(ir, at, from) >= kind->opens_after;
        if (at == target) return inside ? depth : UINT32_MAX;
        if (inside) ++depth;
    }
    return UINT32_MAX;
}

static uint64_t ta_ir_operand_value(const ta_ir_node *node, uint8_t operand)
{
    switch (ta_ir_operands[operand].field) {
        case TA_IR_FIELD_INDEX: return node->index;
        case TA_IR_FIELD_TARGET: return node->target;
        case TA_IR_FIELD_OPCODE: return ta_ir_runtime_operation(node->opcode);
        case TA_IR_FIELD_VARIABLE: return node->variable;
        default: return node->bits;
    }
}

typedef struct {
    uint32_t node;
    uint8_t step;
    bool tail;
} ta_ir_wasm_site;

/* A naming key occupies a physical lane, and a spread window may carry overflow.
 * Only a known argument list can use an adapter with no padding. */
static bool ta_ir_compact(const ta_ir_node *node, uint32_t carried, uint32_t arity)
{
    return node->bits == TA_IR_CALL_ARGUMENTS && carried < TA_COMPACT_ARITIES && carried < arity;
}

/* Decide from live machine operations, never from emitted bytes. Eight replacements pay for
 * the immutable initializer and section/count LEB growth even with a five-byte global index.
 * Smaller pieces stay inline until another piece actually earns the module's shared constant. */
enum { TA_WASM_UNDEFINED_USES = 8 };

static uint32_t ta_ir_undefined_uses(const ta_ir *ir, uint32_t at, const ta_program *program)
{
    const ta_ir_node *node = &ir->nodes[at];
    if (node->kind == TA_IR_I64_CONST && node->bits == ta_tag_prefix(TA_VOID)) return 1;
    if (node->kind != TA_IR_CALL_DEFINITION || node->index != TA_CALL_DISPATCH || node->bits == TA_IR_CALL_FRAME)
        return 0;
    uint32_t count = 0;
    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
    if (count < 2 || count - 2 > program->arity || ta_ir_compact(node, count - 2, program->arity)) return 0;
    return program->arity - (count - 2);
}

static bool ta_wasm_undefined_pending(const ta_program *program)
{
    return program->target == TA_TINYSCRIPT_TARGET_WASM && program->wasm_undefined_global == 0 &&
        (uint64_t)program->binding_count + program->flag_count + 4u <= UINT32_MAX;
}

static void ta_wasm_undefined_reserve(ta_program *program)
{
    /* Inventory fixes bindings and flags before selection. Append after the shadow, globals and
     * resume addresses; it must never acquire a realm slot or enter their offset map. */
    program->wasm_undefined_global = program->binding_count + program->flag_count + 4u;
}

static void ta_ir_undefined_plan(const ta_ir *ir, ta_program *program, uint32_t root)
{
    if (!ta_wasm_undefined_pending(program)) return;
    uint32_t uses = 0, at = root;
    for (;;) {
        uint32_t added = ta_ir_undefined_uses(ir, at, program);
        if (added >= TA_WASM_UNDEFINED_USES - uses) {
            ta_wasm_undefined_reserve(program);
            return;
        }
        uses += added;
        if (ir->nodes[at].first != 0) { at = ir->nodes[at].first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        if (at == root) return;
        at = ir->nodes[at].next;
    }
}

static void ta_wasm_undefined(ta_body *body)
{
    if (body->program->wasm_undefined_global != 0)
        ta_index_instruction(&body->writer, TA_OP_GLOBAL_GET, body->program->wasm_undefined_global - 1u);
    else {
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    }
}

static uint32_t ta_ir_child_count(const ta_ir *ir, const ta_ir_node *node)
{
    uint32_t count = 0;
    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
    return count;
}

static uint32_t ta_unsigned_width(uint32_t value)
{
    uint32_t width = 1;
    while (value >= 128u) {
        value >>= 7;
        ++width;
    }
    return width;
}

static uint32_t ta_ir_multi_targets(const ta_ir *ir, const ta_ir_node *node, uint32_t *targets)
{
    uint32_t count = 0;
    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) {
        if (ir->nodes[child].kind != TA_IR_LOCAL_TARGET) continue;
        if (count == TA_LITERAL_FIELDS) return UINT32_MAX;
        targets[count++] = child;
    }
    return count;
}

/* CALL_MULTI has already emitted its call: store the result lanes in reverse order. */
static bool ta_ir_multi_stores(const ta_ir *ir, ta_body *body, const ta_ir_node *node)
{
    uint32_t targets[TA_LITERAL_FIELDS];
    uint32_t count = ta_ir_multi_targets(ir, node, targets);
    if (count == UINT32_MAX || count < 2) return false;
    if (ir->program != NULL && node->index < ir->program->function_count) {
        const ta_ir_result_shape *shape = ir->program->functions[node->index].result_shape;
        if (shape == NULL || shape->count != count) return false;
    }
    for (uint32_t index = count; index > 0; --index) {
        uint32_t local = ir->nodes[targets[index - 1]].index;
        if (local >= TA_MAX_LOCALS) return false;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, local);
        ++body->wasm_ordinal;
    }
    return true;
}

static uint32_t ta_ir_compact_count(const ta_ir *ir, const ta_ir_node *node)
{
    if (node->kind != TA_IR_CALL_DEFINITION || node->index != TA_CALL_DISPATCH ||
        node->bits != TA_IR_CALL_ARGUMENTS) return UINT32_MAX;
    uint32_t count = 0;
    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
    return count >= 2 && ta_ir_compact(node, count - 2, ir->program->arity) ? count - 2 : UINT32_MAX;
}

/* Prove the transfer from the prepared tree, not from a call's encoded successor.
 * A result may pass unchanged through sequence/branch arms to a return, but never
 * through a conversion, store, cleanup completion or another computation. Even an
 * explicit return must retain every enclosing handler: return_call discards them.
 * Continuation emission retains the same proof alongside its explicit states. */
static bool ta_ir_tail_call(const ta_ir *ir, const ta_body *body, uint32_t at)
{
    const ta_ir_node *call = &ir->nodes[at];
    if (body->function == NULL || body->function->result_shape != NULL || ir->program == NULL ||
        (call->kind != TA_IR_CALL_DEFINITION && call->kind != TA_IR_CALL_INDIRECT && call->kind != TA_IR_CALL_INTRINSIC) ||
        (call->kind == TA_IR_CALL_DEFINITION && call->index == UINT32_MAX) ||
        ta_ir_wasm(call->type) != ta_wasm_type(body->function->result_type)) return false;
    bool returned = false;
    for (uint32_t child = at, parent = call->parent; parent != 0;
         child = parent, parent = ir->nodes[parent].parent) {
        const ta_ir_node *node = &ir->nodes[parent];
        if (node->kind == TA_IR_TRY_TABLE) return false;
        if (returned) continue;
        switch (node->kind) {
            case TA_IR_RETURN: returned = true; break;
            case TA_IR_SEQUENCE: case TA_IR_BLOCK: case TA_IR_THEN: case TA_IR_ELSE:
                if (node->last != child) {
                    /* An annotated void return lowers as the call, then a bare
                     * return. There is no result conversion or cleanup between. */
                    uint32_t next = ir->nodes[child].next;
                    if (call->type != TA_VOID || next == 0 || next != node->last ||
                        ir->nodes[next].kind != TA_IR_RETURN || ir->nodes[next].first != 0) return false;
                    returned = true;
                }
                break;
            case TA_IR_IF:
                if (node->first == child) return false;
                break;
            default: return false;
        }
    }
    if (returned) return true;
    /* An implicit result is safe only for a whole source body or the final
     * dispatcher, compact or closure adapter tree, never an arbitrary emitted module piece. */
    if (ir->function == body->function) return true;
    const ta_program *program = body->program;
    if (program->dispatch != 0 && program->dispatch < program->function_count &&
        body->function == &program->functions[program->dispatch])
        return true;
    for (uint32_t count = 0; count < TA_COMPACT_ARITIES; ++count)
        if (program->compact_dispatch[count] != 0 && program->compact_dispatch[count] < program->function_count &&
            body->function == &program->functions[program->compact_dispatch[count]]) return true;
    for (uint32_t count = 0; count < TA_CLOSURE_ADAPTERS; ++count)
        if (program->closure_adapters[count] != 0 && program->closure_adapters[count] <= program->function_count &&
            body->function == &program->functions[program->closure_adapters[count] - 1u]) return true;
    return false;
}

static bool ta_ir_write_step(ta_ir *ir, ta_body *body, ta_ir_wasm_site site)
{
    const ta_ir_node *node = &ir->nodes[site.node];
    const ta_ir_step *step = &ta_ir_steps[ta_ir_wasm_kinds[node->kind].first_step + site.step];
    ta_writer *writer = &body->writer;
    bool operand = step->action >= TA_IR_STEP_UNSIGNED && step->action <= TA_IR_STEP_DEPTH;
    uint64_t value = operand ? ta_ir_operand_value(node, step->argument) : 0;
    /* The machine still sees a constant: same type, root fact and one instruction ordinal.
     * Only its selected opcode and immediate change; this is not a mutable-global read. */
    bool shared = body->program->wasm_undefined_global != 0 && node->kind == TA_IR_I64_CONST &&
        node->bits == ta_tag_prefix(TA_VOID);
    switch (step->action) {
        case TA_IR_STEP_OPCODE: {
            uint8_t opcode = shared ? TA_OP_GLOBAL_GET : step->from_node ? ta_ir_runtime_operation(node->opcode) : step->argument;
            if (opcode == TA_OP_CALL_INDIRECT && site.tail) opcode = TA_OP_RETURN_CALL_INDIRECT;
            ta_write_byte(writer, opcode);
            return true;
        }
        case TA_IR_STEP_BLOCK_TYPE: ta_write_byte(writer, ta_ir_wasm(node->type)); return true;
        case TA_IR_STEP_UNSIGNED: ta_write_unsigned(writer, (uint32_t)value); return true;
        case TA_IR_STEP_SIGNED: ta_write_signed(writer, (int32_t)(uint32_t)value); return true;
        case TA_IR_STEP_SIGNED64:
            if (shared) ta_write_unsigned(writer, body->program->wasm_undefined_global - 1u);
            else ta_write_signed64(writer, value);
            return true;
        case TA_IR_STEP_DOUBLE: ta_write_double(writer, ((ta_binary64){.bits = value}).number); return true;
        case TA_IR_STEP_BYTE: ta_write_byte(writer, step->argument); return true;
        case TA_IR_STEP_CALL_INTRINSIC: {
            uint32_t intrinsic = node->index;
            if (intrinsic == TA_INTRINSIC_CALL_NATIVE_FRAME) {
                uint32_t count = 0;
                for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
                if (count >= 3 && count - 3 < TA_COMPACT_ARITIES && count - 3 < body->program->arity)
                    intrinsic = TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + count - 3;
            }
            if (!ta_intrinsic_call(body, intrinsic)) return ir->exhausted = true, false;
            return true;
        }
        case TA_IR_STEP_CALL_DEFINITION: {
            uint32_t count = ta_ir_compact_count(ir, node), target = node->index;
            if (count != UINT32_MAX) target = TA_CALL_DISPATCH + 1u + count;
            if (ta_call_closure(target)) target = TA_CALL_ADAPTER + ta_ir_child_count(ir, node) - 2u;
            if (!ta_definition_call(body, target, site.tail)) return ir->exhausted = true, false;
            if (node->kind == TA_IR_CALL_MULTI && !ta_ir_multi_stores(ir, body, node)) return false;
            return true;
        }
        case TA_IR_STEP_MARK:
            /* Selection alone expands a known-count dispatch to the WASM driver's ABI.
             * These instructions belong to the selected call leaf, also in a suspension
             * plan: the leaf still has the semantic operands' net stack effect. Expansion
             * is independent of node->site. Each synthesized constant occupied an ordinary
             * instruction, or its own selected leaf before dispatch was compacted, so retain
             * those ordinal slots before marking the call itself. */
            if (node->kind == TA_IR_CALL_DEFINITION && node->index == TA_CALL_DISPATCH &&
                node->bits != TA_IR_CALL_FRAME) {
                uint32_t count = 0;
                for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
                if (count < 2 || count - 2 > body->program->arity) return false;
                bool named = node->bits == TA_IR_CALL_NAMED_INITIALIZER;
                if (named && count != 3) return false;
                /* A naming key occupies a physical lane but is never a supplied argument. */
                uint32_t carried = count - 2, supplied = named ? 0 : carried;
                uint32_t width = ta_ir_compact(node, carried, body->program->arity) ? carried : body->program->arity;
                for (uint32_t lane = carried; lane < width; ++lane) {
                    ta_wasm_undefined(body);
                    ++body->wasm_ordinal;
                }
                ta_integer(writer, supplied);
                ++body->wasm_ordinal;
            }
            /* A stable captured callee's call: its closure's table slot, the closure adapter's last
             * operand (TA_CALL_CLOSURE), an instruction of the call leaf as the dispatch's count is. */
            if (node->kind == TA_IR_CALL_DEFINITION && ta_call_closure(node->index)) {
                uint32_t count = ta_ir_child_count(ir, node);
                if (count < 2 || count - 2 >= TA_CLOSURE_ADAPTERS || count - 2 > body->program->arity ||
                    node->index - TA_CALL_CLOSURE >= body->program->closure_count) return false;
                ta_integer(writer, TA_FIRST_GUEST_SLOT + body->program->definitions + (node->index - TA_CALL_CLOSURE));
                ++body->wasm_ordinal;
            }
            if (node->site != 0 && !ta_mark_token(body, node->site - 1u)) return ir->exhausted = true, false;
            return true;
        case TA_IR_STEP_DEPTH: {
            uint32_t depth = ta_ir_depth(ir, site.node, (uint32_t)value);
            if (depth == UINT32_MAX) return false;
            ta_write_unsigned(writer, depth);
            return true;
        }
        default: return true; /* open and close write nothing */
    }
}

/* A typed conditional selects when its condition is a pure, non-trapping value and both arms are
 * simple pure leaves: select evaluates both arms, so an observable or trapping arm keeps its
 * branch. WASM takes the arms before the condition; purity makes that reordering unobservable,
 * and suspended bodies keep their planned branches. */
enum { TA_IR_SELECT_STEPS = 4 };

static bool ta_ir_select_lane(uint8_t type)
{
    uint8_t lane = ta_ir_wasm(type);
    return lane == TA_NUMBER || lane == TA_F32 || lane == TA_I64 || lane == TA_BOOLEAN;
}

static bool ta_ir_select_conditional(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *branch = &ir->nodes[node];
    if (branch->kind != TA_IR_IF || !ta_ir_select_lane(branch->type)) return false;
    uint32_t condition = branch->first;
    uint32_t consequent = condition != 0 ? ir->nodes[condition].next : 0;
    uint32_t alternative = consequent != 0 ? ir->nodes[consequent].next : 0;
    if (condition == 0 || consequent == 0 || alternative == 0 || ir->nodes[alternative].next != 0 ||
        ir->nodes[condition].type != TA_BOOLEAN || !ta_ir_is_pure_tree(ir, condition) ||
        ir->nodes[consequent].kind != TA_IR_THEN || ir->nodes[alternative].kind != TA_IR_ELSE) return false;
    uint32_t then_arm = ir->nodes[consequent].first;
    uint32_t else_arm = ir->nodes[alternative].first;
    if (then_arm == 0 || ir->nodes[then_arm].next != 0 || ir->nodes[consequent].last != then_arm ||
        else_arm == 0 || ir->nodes[else_arm].next != 0 || ir->nodes[alternative].last != else_arm) return false;
    return ta_ir_is_pure(ir, then_arm) && ta_ir_is_pure(ir, else_arm) &&
        ta_ir_wasm(ir->nodes[then_arm].type) == ta_ir_wasm(branch->type) &&
        ta_ir_wasm(ir->nodes[else_arm].type) == ta_ir_wasm(branch->type);
}

typedef struct {
    uint32_t cursor, outer;
    uint8_t step;
    const uint8_t *operation;
    const uint8_t *selected_start;
    const ta_root_value *base;
    bool outer_loop;
    bool unreachable, landing, tail, select;
} ta_ir_wasm_frame;

static ta_ir_wasm_frame ta_ir_wasm_frame_open(const ta_ir *ir, uint32_t node, bool allow_select)
{
    ta_ir_wasm_frame frame = {.cursor = ir->nodes[node].first};
    if (allow_select && ir->nodes[node].kind == TA_IR_IF && ta_ir_select_conditional(ir, node)) frame.select = true;
    return frame;
}

typedef struct {
    ta_ir *ir;
    ta_body *body;
    ta_root_selection selection;
    ta_ir_wasm_frame *frames;
    ta_root_loop *loop;
    const ta_frame_live *live; /* Locals live across a call or exceptional successor. */
    uint32_t block;
} ta_root_selector;

/* A local that no call or exceptional successor can observe live needs no shadow root.
 * Without a whole-body liveness proof, keep every site as before. */
static bool ta_root_local_live(const ta_root_selector *selector, uint32_t local)
{
    return selector->live == NULL || local >= selector->live->count || selector->live->locals[local] != 0;
}

static void *ta_root_allocate(ta_root_selector *selector, size_t size)
{
    void *item = ta_allocate(selector->body->program->scratch, size, _Alignof(uint64_t));
    if (item == NULL) selector->ir->failed = selector->ir->exhausted = true;
    return item;
}

static void ta_root_record(ta_root_selector *selector, ta_root_site site)
{
    ta_root_site *retained = ta_root_allocate(selector, sizeof *retained);
    if (retained == NULL) return;
    site.previous = selector->selection.sites;
    if (site.kind == TA_ROOT_READ_LOCAL || site.kind == TA_ROOT_WRITE_LOCAL) {
        site.access.local.region = selector->selection.region;
        site.access.local.calls = selector->selection.call_count;
    }
    *retained = site;
    selector->selection.sites = retained;
    ++selector->selection.site_count;
}

/* A write can dominate a later read only inside one straight-line selected region. Do not
 * carry that proof over a join, loop edge, catch landing or independently emitted piece. */
static void ta_root_boundary(ta_root_selector *selector)
{
    if (selector->selection.region == UINT32_MAX) selector->ir->failed = selector->ir->exhausted = true;
    else ++selector->selection.region;
}

static void ta_root_pop(ta_root_selector *selector)
{
    if (selector->selection.unreachable) return;
    const ta_root_value *value = selector->selection.values;
    const ta_root_value *base = selector->block == 0 ? NULL : selector->frames[selector->block].base;
    if (value == base) selector->ir->failed = true;
    else selector->selection.values = value->previous;
}

static void ta_root_push(ta_root_selector *selector, uint8_t type)
{
    if (selector->selection.unreachable || type == TA_VOID || type == TA_IR_NEVER) return;
    ta_root_value *value = ta_root_allocate(selector, sizeof *value);
    if (value == NULL) return;
    const ta_root_value *previous = selector->selection.values;
    ta_buffer *output = selector->body->writer.output;
    *value = (ta_root_value){.previous = previous, .after = output->data + output->length,
        .depth = previous == NULL ? 0 : previous->depth + 1, .lane = ta_ir_wasm(type),
        .ordinal = selector->selection.value_count++};
    selector->selection.values = value;
}

/* Structural events come straight from the selected recipe. No opcode or encoded operand is
 * read back: the machine node supplies the local, global, call and control facts. */
static void ta_root_select_step(ta_root_selector *selector, ta_ir_wasm_site site)
{
    const ta_ir_node *node = &selector->ir->nodes[site.node];
    const ta_ir_step *step = &ta_ir_steps[ta_ir_wasm_kinds[node->kind].first_step + site.step];
    ta_ir_wasm_frame *frame = &selector->frames[site.node];
    ta_buffer *output = selector->body->writer.output;
    const uint8_t *at = output->data + output->length;
    if (step->action == TA_IR_STEP_OPCODE || step->action == TA_IR_STEP_CALL_INTRINSIC ||
        step->action == TA_IR_STEP_CALL_DEFINITION) frame->operation = at;
    if (step->action == TA_IR_STEP_OPEN) {
        ta_root_boundary(selector);
        if (node->kind == TA_IR_IF) ta_root_pop(selector);
        frame->base = selector->selection.values;
        frame->outer = selector->block;
        frame->unreachable = selector->selection.unreachable;
        selector->block = site.node;
        if (node->kind == TA_IR_TRY_TABLE) selector->frames[node->target].landing = true;
        if (node->kind == TA_IR_LOOP && selector->loop == NULL) {
            selector->loop = ta_root_allocate(selector, sizeof *selector->loop);
            if (selector->loop != NULL) {
                *selector->loop = (ta_root_loop){.first_call = selector->selection.call_count};
                frame->outer_loop = true;
            }
        }
    }
    if (node->kind == TA_IR_ELSE && step->action == TA_IR_STEP_OPCODE) {
        ta_root_boundary(selector);
        ta_ir_wasm_frame *block = &selector->frames[selector->block];
        selector->selection.values = block->base;
        selector->selection.unreachable = block->unreachable;
    }
}

static void ta_root_select_end(ta_root_selector *selector, uint32_t at)
{
    const ta_ir_node *node = &selector->ir->nodes[at];
    ta_ir_wasm_frame *frame = &selector->frames[at];
    ta_buffer *output = selector->body->writer.output;
    const uint8_t *after = output->data + output->length;
    if (frame->select) {
        /* The arms and condition were selected before the instruction; one value replaces them. */
        ta_root_boundary(selector);
        ta_root_pop(selector); /* condition */
        ta_root_pop(selector); /* alternative */
        ta_root_pop(selector); /* consequent */
        ta_root_push(selector, node->type);
        return;
    }
    if (ta_ir_kinds[node->kind].opens) {
        ta_root_boundary(selector);
        selector->selection.values = frame->base;
        selector->selection.unreachable = frame->unreachable;
        selector->block = frame->outer;
        if (frame->landing) ta_root_record(selector, (ta_root_site){.at = after, .kind = TA_ROOT_LAND});
        if (frame->outer_loop) {
            selector->loop->last_call = selector->selection.call_count;
            selector->loop = NULL;
        }
        ta_root_push(selector, node->type);
        return;
    }
    switch (node->kind) {
        case TA_IR_SEQUENCE: case TA_IR_THEN: case TA_IR_ELSE: case TA_IR_CASE: return;
        default: break;
    }
    bool reachable = !selector->selection.unreachable;
    /* Dispatch padding is an encoding detail, not a machine child or a tracked root value.
     * Consume only the semantic operands that selection actually pushed. */
    for (uint32_t child = node->first; child != 0; child = selector->ir->nodes[child].next) {
        uint8_t type = selector->ir->nodes[child].type;
        if (type != TA_VOID && type != TA_IR_NEVER) ta_root_pop(selector);
    }
    bool definition_call = node->kind == TA_IR_CALL_DEFINITION || node->kind == TA_IR_CALL_MULTI;
    if (node->kind == TA_IR_CALL_INTRINSIC || definition_call || node->kind == TA_IR_CALL_INDIRECT) {
        ta_root_call *call = ta_root_allocate(selector, sizeof *call);
        if (call != NULL) {
            *call = (ta_root_call){.previous = selector->selection.calls,
                .pending = reachable && !frame->tail ? selector->selection.values : NULL, .at = frame->operation,
                .resolved = definition_call ? &selector->body->program->calls->resolved : NULL,
                .ordinal = selector->selection.call_count++,
                .runtime = !definition_call, .reachable = reachable};
            selector->selection.calls = call;
        }
        if (frame->tail) ta_root_record(selector, (ta_root_site){.at = frame->operation, .kind = TA_ROOT_LEAVE});
    }
    if (node->kind == TA_IR_CALL_MULTI) {
        uint32_t targets[TA_LITERAL_FIELDS];
        uint32_t count = ta_ir_multi_targets(selector->ir, node, targets);
        if (count == UINT32_MAX || count < 2 || frame->operation == NULL) {
            selector->ir->failed = true;
            return;
        }
        if (reachable) {
            const uint8_t *write_at = frame->operation + 3;
            for (uint32_t index = count; index > 0; --index) {
                const ta_ir_node *target = &selector->ir->nodes[targets[index - 1]];
                if (target->index >= TA_MAX_LOCALS) {
                    selector->ir->failed = true;
                    return;
                }
                write_at += 1 + ta_unsigned_width(target->index);
                if (ta_root_local_live(selector, target->index))
                    ta_root_record(selector, (ta_root_site){.at = write_at, .index = (uint16_t)target->index,
                        .kind = TA_ROOT_WRITE_LOCAL, .lane = ta_ir_wasm(target->variable)});
            }
        }
    }
    if ((node->kind == TA_IR_LOCAL_GET || node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) &&
        node->index >= TA_MAX_LOCALS) {
        selector->ir->failed = true;
        return;
    }
    if (node->kind == TA_IR_LOCAL_GET && ta_root_local_live(selector, node->index))
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .index = (uint16_t)node->index,
            .kind = TA_ROOT_READ_LOCAL, .lane = ta_ir_wasm(node->type), .loop = selector->loop});
    if ((node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) && reachable &&
        ta_root_local_live(selector, node->index))
        ta_root_record(selector, (ta_root_site){.at = after, .index = (uint16_t)node->index,
            .kind = TA_ROOT_WRITE_LOCAL, .lane = ta_ir_wasm(node->variable)});
    if (node->kind == TA_IR_GLOBAL_GET || node->kind == TA_IR_GLOBAL_SET)
        ta_root_record(selector, (ta_root_site){.at = frame->operation,
            .access.global = {.index = node->index, .length = (uint32_t)(after - frame->operation)},
            .kind = node->kind == TA_IR_GLOBAL_GET ? TA_ROOT_READ_GLOBAL : TA_ROOT_WRITE_GLOBAL,
            .lane = ta_ir_wasm(node->kind == TA_IR_GLOBAL_GET ? node->type : node->variable)});
    if (node->kind == TA_IR_RETURN || node->kind == TA_IR_RETURN_MULTI)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .kind = TA_ROOT_LEAVE});
    if (node->kind == TA_IR_BR || node->kind == TA_IR_BR_IF || node->kind == TA_IR_BR_TABLE ||
        node->kind == TA_IR_RETURN || node->kind == TA_IR_RETURN_MULTI || node->kind == TA_IR_THROW ||
        node->kind == TA_IR_UNREACHABLE)
        ta_root_boundary(selector);
    if (node->type == TA_IR_NEVER || frame->tail) {
        selector->selection.values = selector->block == 0 ? NULL : selector->frames[selector->block].base;
        selector->selection.unreachable = true;
    } else ta_root_push(selector, node->type);
}

bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    ta_ir_undefined_plan(ir, body->program, root);
    bool first = body->function != NULL && body->function->code.data == NULL;
    if (first)
        body->function->code.data = body->writer.output->data + body->writer.output->length;
    size_t saved = ir->arena->capacity;
    ta_ir_wasm_frame *frames = ta_take_top(ir->arena, (size_t)ir->count * sizeof *frames);
    if (frames == NULL) return ir->failed = ir->exhausted = true, false;
    ta_continuation_selection **selected = NULL;
    if (body->pieces != NULL) {
        selected = ta_take_top(ir->arena, (size_t)ir->count * sizeof *selected);
        if (selected == NULL) { ir->arena->capacity = saved; return ir->failed = ir->exhausted = true, false; }
        ta_zero(selected, (size_t)ir->count * sizeof *selected);
        const ta_continuation_piece *piece = body->pieces;
        for (uint32_t index = 0; index < piece->plan.count; ++index) {
            const ta_continuation_step *step = &piece->plan.steps[index];
            if (step->node < ir->count && step->kind == ir->nodes[step->node].kind)
                selected[step->node] = &piece->selected[index];
        }
    }
    /* A suspending body already carries its liveness from the continuation plan. Other whole
     * source bodies take the flow-only query after the required frame reservation, so optional
     * liveness scratch cannot crowd out the emission frame. Generated multi-piece bodies keep
     * the conservative selection. */
    const ta_frame_live *liveness = body->frame_live;
    if (first && body->pieces == NULL && ir->function == body->function) {
        uint32_t locals = body->function->parameter_count + body->function->local_count;
        if (locals != 0) {
            size_t reserved = ir->arena->capacity;
            ta_frame_live *computed = ta_take_top(ir->arena, sizeof *computed + locals);
            if (computed != NULL) {
                computed->count = locals;
                if (ta_ir_live_locals(ir, root, computed)) liveness = computed;
                else ir->arena->capacity = reserved;
            }
        }
    }
    uint32_t at = root;
    bool allow_select = body->pieces == NULL;
    frames[root] = ta_ir_wasm_frame_open(ir, root, allow_select);
    ta_root_selector selector = {.ir = ir, .body = body, .frames = frames, .live = liveness};
    if (body->roots != NULL) selector.selection = *body->roots;
    ta_root_boundary(&selector);
    bool emitted = false;
    while (!body->writer.failed && !ir->failed) {
        const ta_ir_node *node = &ir->nodes[at];
        ta_ir_wasm_frame *frame = &frames[at];
        uint8_t step_count = frame->select ? TA_IR_SELECT_STEPS : ta_ir_wasm_kinds[node->kind].step_count;
        if (frame->step == step_count) {
            if (selected != NULL && selected[at] != NULL && frame->selected_start != NULL) {
                selected[at]->code = (ta_bytes){frame->selected_start,
                    (size_t)(body->writer.output->data + body->writer.output->length - frame->selected_start)};
            }
            if (body->function != NULL) ta_root_select_end(&selector, at);
            if (at == root) {
                emitted = !ir->failed;
                break;
            }
            at = node->parent;
            continue;
        }
        if (frame->select) {
            /* WASM select takes the consequent, the alternative and the condition, in that
             * order. All three are pure, non-trapping values, so the arms' order is unobservable. */
            uint32_t condition = node->first;
            uint32_t consequent = ir->nodes[condition].next;
            uint32_t alternative = ir->nodes[consequent].next;
            if (frame->step == 0) {
                frame->step = 1;
                frames[consequent] = ta_ir_wasm_frame_open(ir, consequent, allow_select);
                at = consequent;
                continue;
            }
            if (frame->step == 1) {
                frame->step = 2;
                /* The else node's first step writes the else opcode that select replaces. */
                frames[alternative] = (ta_ir_wasm_frame){.cursor = ir->nodes[alternative].first, .step = 1};
                at = alternative;
                continue;
            }
            if (frame->step == 2) {
                frame->step = 3;
                frames[condition] = ta_ir_wasm_frame_open(ir, condition, allow_select);
                at = condition;
                continue;
            }
            ta_write_byte(&body->writer, TA_OP_SELECT);
            ++body->wasm_ordinal;
            ++frame->step;
            continue;
        }
        uint8_t action = ta_ir_steps[ta_ir_wasm_kinds[node->kind].first_step + frame->step].action;
        if (action == TA_IR_STEP_CHILD || action == TA_IR_STEP_CHILDREN) {
            /* A child step takes one child, or none when an optional one is absent; children
             * takes each in turn and ends when none is left. */
            uint32_t child = frame->cursor;
            if (action == TA_IR_STEP_CHILD || child == 0) ++frame->step;
            if (child == 0) continue;
            frame->cursor = ir->nodes[child].next;
            frames[child] = ta_ir_wasm_frame_open(ir, child, allow_select);
            at = child;
            continue;
        }
        if (frame->selected_start == NULL) frame->selected_start = body->writer.output->data + body->writer.output->length;
        if (action == TA_IR_STEP_CALL_DEFINITION || action == TA_IR_STEP_CALL_INTRINSIC ||
            (action == TA_IR_STEP_OPCODE && node->kind == TA_IR_CALL_INDIRECT))
            frame->tail = node->kind != TA_IR_CALL_INTRINSIC && ta_ir_tail_call(ir, body, at);
        ta_continuation_selection *selection = selected != NULL ? selected[at] : NULL;
        ta_ir_wasm_site site = {at, frame->step, frame->tail};
        if (body->function != NULL) ta_root_select_step(&selector, site);
        /* Selection marks a transfer in this frame unreachable. A block, loop, if or try_table
         * opens a WebAssembly frame that starts reachable, so the unreachable state saved at
         * its open is not a transfer in this frame. An unreachable instruction in an unreachable
         * frame is dead; a selected continuation leaf keeps its code. */
        bool unreachable = selector.selection.unreachable &&
            (selector.block == 0 || !selector.frames[selector.block].unreachable);
        bool redundant = node->kind == TA_IR_UNREACHABLE && action == TA_IR_STEP_OPCODE &&
            unreachable && selection == NULL;
        if (!redundant && !ta_ir_write_step(ir, body, site)) {
            ir->failed = true;
            break;
        }
        if (selection != NULL) selection->tail = frame->tail;
        if (!redundant && (action == TA_IR_STEP_OPCODE || action == TA_IR_STEP_CALL_INTRINSIC ||
            action == TA_IR_STEP_CALL_DEFINITION)) ++body->wasm_ordinal;
        ++frame->step;
    }
    if (emitted && body->function != NULL) {
        ta_root_selection *retained = ta_root_allocate(&selector, sizeof *retained);
        if (retained == NULL) emitted = false;
        else { *retained = selector.selection; body->roots = retained; }
    }
    ir->arena->capacity = saved;
    return emitted;
}

bool ta_wasm_body_finish(ta_body *body)
{
    ta_root_body *roots = NULL;
    uint32_t owner = 0;
    if (body->roots != NULL) {
        /* body->owner names the source definition, not a generic entry or generated adapter.
         * Retain the actual function-table slot, as bytecode's call and position fixups do.
         * Integer range/alignment checks also refuse unrelated test pointers without subtraction
         * between unrelated C arrays or a search through every function. */
        uintptr_t base = (uintptr_t)body->program->functions, address = (uintptr_t)body->function;
        if (body->program->functions == NULL || body->function == NULL || address < base) return false;
        uintptr_t offset = address - base;
        if (offset % sizeof *body->function != 0 || offset / sizeof *body->function >= body->program->function_count)
            return false;
        owner = (uint32_t)(offset / sizeof *body->function);
        roots = ta_allocate(body->program->scratch, sizeof *roots, _Alignof(ta_root_body));
        if (roots == NULL) {
            if (body->place != NULL && body->place->compilation != NULL)
                ta_fail(body->place->compilation, TA_TINYSCRIPT_LIMIT,
                    (ta_tinyscript_diagnostic){"root selection workspace exhausted",
                        body->place->source_index, body->place->offset, {0}});
            return false;
        }
    }
    ta_write_byte(&body->writer, TA_OP_END);
    ++body->wasm_ordinal;
    body->function->code.length = body->writer.output->length -
        (size_t)(body->function->code.data - body->writer.output->data);
    if (!body->writer.failed && roots != NULL) {
        *roots = (ta_root_body){.previous = body->program->root_bodies, .code = body->function->code,
            .selection = *body->roots, .pieces = body->pieces, .owner = owner};
        body->program->root_bodies = roots;
        body->roots = NULL;
    }
    return ta_body_written(body);
}

/* Imports precede definitions in WebAssembly; only this target patches call byte operands. */
ta_wasm_link_outcome ta_wasm_link(ta_program *program)
{
    if (!ta_build_compact_dispatch(program) || !ta_build_closure_adapters(program)) return TA_WASM_LINK_FULL;
    if ((uint64_t)program->function_count + program->intrinsic_count >= (1u << 14)) return TA_WASM_LINK_TARGET_LIMIT;
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        if (call->intrinsic) {
            if (call->function >= program->intrinsic_count) return TA_WASM_LINK_INVALID;
            ta_patch_call(program, call, call->function);
            continue;
        }
        uint32_t target = call->function;
        if (ta_call_adapter(target)) {
            uint32_t adapter = target - TA_CALL_ADAPTER < TA_CLOSURE_ADAPTERS ? program->closure_adapters[target - TA_CALL_ADAPTER] : 0;
            if (adapter == 0) return TA_WASM_LINK_INVALID;
            target = adapter - 1u + program->intrinsic_count;
        } else if (target > TA_CALL_DISPATCH && target <= TA_CALL_DISPATCH + TA_COMPACT_ARITIES) {
            target = program->compact_dispatch[target - TA_CALL_DISPATCH - 1u] + program->intrinsic_count;
        } else if (target == TA_CALL_DISPATCH && !program->table_count && !program->regex_objects) {
            target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
        } else {
            if (target == TA_CALL_DISPATCH) target = program->dispatch;
            else if (target == UINT32_MAX) target = program->construct;
            target += program->intrinsic_count;
        }
        if (target >= program->intrinsic_count + program->function_count) return TA_WASM_LINK_INVALID;
        ta_patch_call(program, call, target);
    }
    return TA_WASM_LINKED;
}

void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index)
{
    ta_write_byte(writer, opcode);
    ta_write_unsigned(writer, index);
}

void ta_integer(ta_writer *writer, uint32_t number)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)number);
}

/* The instruction emitted next is a throw site; the first site at the same byte stands. */
bool ta_mark_token(ta_body *body, uint32_t offset)
{
    const ta_place *place = body->place;
    if (place == NULL || body->library || body->writer.failed) return true;
    ta_program *program = body->program;
    ta_buffer *output = body->writer.output;
    const ta_position_site *last = program->positions;
    /* The first site at an instruction stands: a call's callee, marked before its operands. */
    if (last != NULL && ((last->source == place->source_index && last->offset == offset) ||
                         last->at == output->data + output->length)) return true;
    ta_position_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_position_site));
    if (site == NULL) return false;
    *site = (ta_position_site){.previous = program->positions, .at = output->data + output->length,
        .source = place->source_index, .offset = offset, .ordinal = body->wasm_ordinal};
    program->positions = site;
    return true;
}

/* An intrinsic's import slot is allocated at its first use; no throw-site mark. */
bool ta_intrinsic_call(ta_body *body, uint32_t intrinsic)
{
    ta_program *program = body->program;
    if (intrinsic < TA_ALL_INTRINSICS && body->original_intrinsics && !ta_intrinsics[intrinsic].preserves_intrinsics) body->effectful = true;
    if (program->intrinsic_slots[intrinsic] == 0) {
        program->intrinsics[program->intrinsic_count++] = (uint16_t)intrinsic;
        program->intrinsic_slots[intrinsic] = (uint16_t)program->intrinsic_count;
    }
    uint32_t slot = program->intrinsic_slots[intrinsic] - 1u;
    ta_call_site *call = ta_allocate(program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) return false;
    ta_write_byte(&body->writer, TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    size_t start = output->length;
    ta_write_unsigned(&body->writer, slot);
    if (body->writer.failed) return false;
    *call = (ta_call_site){.previous = program->calls, .operand = output->data + start, .function = slot, .resolved = UINT32_MAX,
        .owner = body->function ? (uint32_t)(body->function - program->functions) : UINT32_MAX,
        .width = (uint8_t)(output->length - start), .intrinsic = true};
    program->calls = call;
    return true;
}

/* Reserve two LEB bytes so discovering a later import never moves instruction spans. */
bool ta_definition_call(ta_body *body, uint32_t function, bool tail)
{
    /* The kernel proof checks the surviving call list after inlining. */
    ta_call_site *call = ta_allocate(body->program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) return false;
    ta_write_byte(&body->writer, tail ? TA_OP_RETURN_CALL : TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    *call = (ta_call_site){.previous = body->program->calls, .operand = output->data + output->length,
        .function = function, .resolved = UINT32_MAX,
        .owner = body->function ? (uint32_t)(body->function - body->program->functions) : UINT32_MAX};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
    return true;
}
