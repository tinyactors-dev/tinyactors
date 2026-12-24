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
 * The ordinary selector also retains this proof for activation classification;
 * continuation emission itself keeps its explicit control-flow states. */
static bool ta_ir_tail_call(const ta_ir *ir, const ta_body *body, uint32_t at)
{
    const ta_ir_node *call = &ir->nodes[at];
    if (body->function == NULL || ir->program == NULL ||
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
     * dispatcher/compact adapter tree, never an arbitrary emitted module piece. */
    if (ir->function == body->function) return true;
    const ta_program *program = body->program;
    if (program->dispatch != 0 && program->dispatch < program->function_count &&
        body->function == &program->functions[program->dispatch])
        return true;
    for (uint32_t count = 0; count < TA_COMPACT_ARITIES; ++count)
        if (program->compact_dispatch[count] != 0 && program->compact_dispatch[count] < program->function_count &&
            body->function == &program->functions[program->compact_dispatch[count]]) return true;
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
            ta_intrinsic_call(body, intrinsic);
            return true;
        }
        case TA_IR_STEP_CALL_DEFINITION: {
            uint32_t count = ta_ir_compact_count(ir, node), target = node->index;
            if (count != UINT32_MAX) target = TA_CALL_DISPATCH + 1u + count;
            if (!ta_definition_call(body, target, site.tail)) return ir->exhausted = true, false;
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

typedef struct {
    uint32_t cursor, outer;
    uint8_t step;
    const uint8_t *operation;
    const uint8_t *selected_start;
    const ta_root_value *base;
    bool outer_loop;
    bool unreachable, landing, tail;
} ta_ir_wasm_frame;

typedef struct {
    ta_ir *ir;
    ta_body *body;
    ta_root_selection selection;
    ta_ir_wasm_frame *frames;
    ta_root_loop *loop;
    uint32_t block;
} ta_root_selector;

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
    if (node->kind == TA_IR_CALL_INTRINSIC || node->kind == TA_IR_CALL_DEFINITION || node->kind == TA_IR_CALL_INDIRECT) {
        ta_root_call *call = ta_root_allocate(selector, sizeof *call);
        if (call != NULL) {
            *call = (ta_root_call){.previous = selector->selection.calls,
                .pending = reachable && !frame->tail ? selector->selection.values : NULL, .at = frame->operation,
                .resolved = node->kind == TA_IR_CALL_DEFINITION ? &selector->body->program->calls->resolved : NULL,
                .ordinal = selector->selection.call_count++,
                .runtime = node->kind != TA_IR_CALL_DEFINITION, .reachable = reachable};
            selector->selection.calls = call;
        }
        if (frame->tail) ta_root_record(selector, (ta_root_site){.at = frame->operation, .kind = TA_ROOT_LEAVE});
    }
    if ((node->kind == TA_IR_LOCAL_GET || node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) &&
        node->index >= TA_MAX_LOCALS) {
        selector->ir->failed = true;
        return;
    }
    if (node->kind == TA_IR_LOCAL_GET)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .index = (uint16_t)node->index,
            .kind = TA_ROOT_READ_LOCAL, .lane = ta_ir_wasm(node->type), .loop = selector->loop});
    if ((node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) && reachable)
        ta_root_record(selector, (ta_root_site){.at = after, .index = (uint16_t)node->index,
            .kind = TA_ROOT_WRITE_LOCAL, .lane = ta_ir_wasm(node->variable)});
    if (node->kind == TA_IR_GLOBAL_GET || node->kind == TA_IR_GLOBAL_SET)
        ta_root_record(selector, (ta_root_site){.at = frame->operation,
            .access.global = {.index = node->index, .length = (uint32_t)(after - frame->operation)},
            .kind = node->kind == TA_IR_GLOBAL_GET ? TA_ROOT_READ_GLOBAL : TA_ROOT_WRITE_GLOBAL,
            .lane = ta_ir_wasm(node->kind == TA_IR_GLOBAL_GET ? node->type : node->variable)});
    if (node->kind == TA_IR_RETURN)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .kind = TA_ROOT_LEAVE});
    if (node->kind == TA_IR_BR || node->kind == TA_IR_BR_IF || node->kind == TA_IR_BR_TABLE ||
        node->kind == TA_IR_RETURN || node->kind == TA_IR_THROW || node->kind == TA_IR_UNREACHABLE)
        ta_root_boundary(selector);
    if (node->type == TA_IR_NEVER) {
        selector->selection.values = selector->block == 0 ? NULL : selector->frames[selector->block].base;
        selector->selection.unreachable = true;
    } else ta_root_push(selector, node->type);
}

/* Representation keeps boxed operands in i64, but a box of a primitive still
 * cannot invoke guest conversion hooks. Retain that proof before discarding
 * the machine tree; neither the linker nor the runtime decodes instructions. */
static bool ta_ir_primitive(const ta_ir *ir, uint32_t at)
{
    const ta_ir_node *node = &ir->nodes[at];
    while ((node->kind == TA_IR_SEQUENCE || node->kind == TA_IR_LOCAL_TEE) && node->last)
        node = &ir->nodes[node->last];
    uint8_t type = node->type;
    if (node->kind == TA_IR_I64_CONST) type = ta_tag_kind(node->bits);
    else if (node->kind == TA_IR_CALL_INTRINSIC) {
        /* These return a primitive on every normal completion, even when the
         * result's machine lane is i64. Their own operands may still require
         * guest conversion: this proves only a consumer's coercion edge. */
        switch (node->index) {
            case TA_INTRINSIC_VALUE_NUMBER: case TA_INTRINSIC_VALUE_ADD:
            case TA_INTRINSIC_VALUE_ARITHMETIC: case TA_INTRINSIC_VALUE_BIT_NOT:
            case TA_INTRINSIC_VALUE_NEGATE: case TA_INTRINSIC_VALUE_UPDATE: return true;
            default: break;
        }
    } else if (node->kind == TA_IR_BINARY && node->opcode == TA_IR_OP_I64_OR) {
        const ta_ir_node *first = &ir->nodes[node->first], *last = &ir->nodes[node->last];
        const ta_ir_node *tag = first->kind == TA_IR_I64_CONST ? first : last;
        const ta_ir_node *value = tag == first ? last : first;
        if (tag->kind == TA_IR_I64_CONST && (uint32_t)tag->bits == 0 &&
            value->kind == TA_IR_UNARY && value->opcode == TA_IR_OP_I64_EXTEND_I32_U)
            type = ta_tag_kind(tag->bits);
    }
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_F32 || type == TA_STRING ||
        type == TA_BIGINT || type == TA_SYMBOL || type == TA_NULL || type == TA_VOID;
}

/* Follow only a value's representation, never a local or a tee that exposes
 * it. The tag must be the expected one, not merely an arbitrary boxed handle.
 * A sequence's earlier operations finish before its final allocation. */
static const ta_ir_node *ta_ir_data_handle(const ta_ir *ir, uint32_t at, uint8_t type)
{
    const ta_ir_node *node = &ir->nodes[at];
    for (;;) {
        if (node->kind == TA_IR_SEQUENCE && node->last) node = &ir->nodes[node->last];
        else if (node->kind == TA_IR_BINARY && node->opcode == TA_IR_OP_I64_OR) {
            const ta_ir_node *first = &ir->nodes[node->first], *last = &ir->nodes[node->last];
            const ta_ir_node *tag = first->kind == TA_IR_I64_CONST ? first : last;
            const ta_ir_node *value = tag == first ? last : first;
            if (tag->kind != TA_IR_I64_CONST || tag->bits != ta_tag_prefix(type) ||
                value->kind != TA_IR_UNARY || value->opcode != TA_IR_OP_I64_EXTEND_I32_U) return node;
            node = &ir->nodes[value->first];
        } else return node;
    }
}

/* shape_read's slot is a prediction, not a proof: its fallback can run a
 * getter or proxy trap. Prove instead that the receiver is the fresh result
 * of shape_literal/N and the constant string names one of its own data slots.
 * Allocation follows all field evaluations; no alias exists before the read.
 * Do not follow stores, globals, parameters, prototype/descriptor operations
 * or shape hints. A missing own field can reach a hostile prototype.
 * Calls evaluating either operand retain their own independent call edges. */
static bool ta_ir_data_read(const ta_ir *ir, const ta_ir_node *node)
{
    if (ir->program == NULL || ir->program->linked || !node->first) return false;
    uint32_t key = ir->nodes[node->first].next;
    if (!key) return false;
    const ta_ir_node *name = ta_ir_data_handle(ir, key, TA_STRING);
    if (!((name->kind == TA_IR_I32_CONST && name->type == TA_STRING) ||
        (name->kind == TA_IR_I64_CONST && ta_tag_kind(name->bits) == TA_STRING))) return false;
    const ta_ir_node *receiver = ta_ir_data_handle(ir, node->first, TA_RECORD);
    if (receiver->kind != TA_IR_CALL_INTRINSIC || receiver->index < TA_ALL_INTRINSICS ||
        receiver->index >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS || !receiver->first) return false;
    const ta_ir_node *descriptor = &ir->nodes[receiver->first];
    if (descriptor->kind != TA_IR_I32_CONST) return false;
    const ta_image_layout *layout = ir->program->layouts;
    while (layout && layout->index != (uint32_t)descriptor->bits) layout = layout->previous;
    if (layout == NULL || layout->count != receiver->index - TA_ALL_INTRINSICS + 1u) return false;
    ta_bytes data = {ir->program->data.data, ir->program->data.length}, wanted;
    if (!ta_literal_utf16_at(data, (uint32_t)name->bits, &wanted)) return false;
    for (uint32_t slot = 0; slot < layout->count; ++slot) {
        ta_bytes field;
        if (ta_literal_utf16_at(data, layout->names[slot], &field) && ta_equal(field, wanted)) return true;
    }
    return false;
}

static bool ta_ir_nonreentrant(const ta_ir *ir, const ta_ir_node *node)
{
    if (node->kind != TA_IR_CALL_INTRINSIC) return false;
    uint32_t mask;
    switch (node->index) {
        case TA_INTRINSIC_VALUE_READ_FIELD: case TA_INTRINSIC_OBJECT_READ_FIELD:
        case TA_INTRINSIC_PROPERTY_READ: case TA_INTRINSIC_SHAPE_READ:
            return ta_ir_data_read(ir, node);
        case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_BIGINT: case TA_INTRINSIC_VALUE_TO_STRING:
        case TA_INTRINSIC_VALUE_ADD: case TA_INTRINSIC_VALUE_ARITHMETIC:
        case TA_INTRINSIC_VALUE_RELATIONAL: case TA_INTRINSIC_VALUE_LOOSE_EQUAL:
        case TA_INTRINSIC_VALUE_BIT_NOT: case TA_INTRINSIC_VALUE_NEGATE:
        case TA_INTRINSIC_VALUE_UPDATE: case TA_INTRINSIC_PROPERTY_NAME:
            mask = ta_intrinsics[node->index].coerce_mask;
            if (!mask) return false;
            break;
        /* Defining an own data property of a literal does not call an
         * inherited accessor. Only ToPropertyKey can enter guest code. */
        case TA_INTRINSIC_OBJECT_DEFINE: case TA_INTRINSIC_OBJECT_DEFINE_NAMED: mask = 2; break;
        default: return false;
    }
    for (uint32_t child = node->first; child && mask; child = ir->nodes[child].next, mask >>= 1)
        if ((mask & 1u) && !ta_ir_primitive(ir, child)) return false;
    return mask == 0;
}

/* Closed source code can pass unknown values between its functions without
 * creating a conversion hook. This is a capability proof, not a spelling
 * prescan: inspect decoded keys and selected operations, including slow arms.
 * No external values, dynamic code, descriptor/prototype operations or proxies
 * are admitted. Ordinary data properties and numeric array writes are allowed,
 * but neither conversion methods nor a route to the native constructors or
 * legacy accessor installers can be read/installed through computed names.
 * Unrecognized operations revoke the proof. Generated protocol drivers do not
 * create capabilities: their callers must already possess the relevant values.
 * Revocation is monotone, so a discarded speculative emission is conservative. */
static bool ta_wasm_closed_name(const ta_program *program, uint32_t reference, bool write)
{
    ta_bytes units;
    if (!ta_literal_utf16_at((ta_bytes){program->data.data, program->data.length}, reference, &units)) return false;
    static const char *const escape[] = {"constructor", "prototype", "__proto__", "__defineGetter__", "__defineSetter__"};
    static const char *const conversion[] = {"valueOf", "toString", "toLocaleString", "join"};
    for (uint32_t index = 0; index < sizeof escape / sizeof escape[0]; ++index)
        if (ta_equals_ascii(units, ta_text(escape[index]))) return false;
    if (write)
        for (uint32_t index = 0; index < sizeof conversion / sizeof conversion[0]; ++index)
            if (ta_equals_ascii(units, ta_text(conversion[index]))) return false;
    return true;
}

/* Reuse lowering's interned-name index. Missing entries, including a full
 * literal table, cost the optimization, never the conservative call edge. */
static bool ta_wasm_interned(const ta_program *program, ta_bytes units)
{
    if (!program->literal_capacity) return false;
    uint32_t hash = 2166136261u, mask = program->literal_capacity - 1u;
    for (size_t index = 0; index < units.length; ++index) hash = (hash ^ units.data[index]) * 16777619u;
    for (uint32_t probe = 0; probe <= mask; ++probe) {
        const ta_literal_slot *slot = &program->literals[(hash + probe) & mask];
        if (!slot->offset) return false;
        ta_bytes found;
        if (slot->offset != UINT32_MAX && slot->hash == hash &&
            ta_literal_utf16_at((ta_bytes){program->data.data, program->data.length}, slot->offset - 1u, &found) &&
            ta_equal(found, units)) return true;
    }
    return false;
}

static const ta_ir_node *ta_ir_unboxed(const ta_ir *ir, uint32_t at)
{
    const ta_ir_node *node = &ir->nodes[at];
    for (;;) {
        if (node->kind == TA_IR_SEQUENCE && node->last) node = &ir->nodes[node->last];
        else if (node->kind == TA_IR_BINARY && node->opcode == TA_IR_OP_I64_OR) {
            const ta_ir_node *first = &ir->nodes[node->first], *last = &ir->nodes[node->last];
            const ta_ir_node *tag = first->kind == TA_IR_I64_CONST ? first : last;
            const ta_ir_node *value = tag == first ? last : first;
            if (tag->kind != TA_IR_I64_CONST || (uint32_t)tag->bits != 0 ||
                value->kind != TA_IR_UNARY || value->opcode != TA_IR_OP_I64_EXTEND_I32_U) return node;
            node = &ir->nodes[value->first];
        } else return node;
    }
}

static bool ta_ir_closed_key(const ta_ir *ir, uint32_t at, bool write)
{
    const ta_ir_node *key = ta_ir_unboxed(ir, at);
    if (key->type == TA_NUMBER || key->type == TA_F32 ||
        (key->kind == TA_IR_CALL_INTRINSIC && key->index == TA_INTRINSIC_VALUE_NUMBER)) return true;
    if (key->kind == TA_IR_I64_CONST && ta_tag_kind(key->bits) == TA_NUMBER) return true;
    if (key->kind != TA_IR_I32_CONST &&
        !(key->kind == TA_IR_I64_CONST && ta_tag_kind(key->bits) == TA_STRING)) return false;
    return ta_wasm_closed_name(ir->program, (uint32_t)key->bits, write);
}

static bool ta_ir_closed_constructor(const ta_ir *ir, const ta_ir_node *node)
{
    if (node->kind != TA_IR_CALL_DEFINITION || node->index != UINT32_MAX || !node->first) return false;
    const ta_ir_node *callee = ta_ir_unboxed(ir, node->first);
    if (callee->kind == TA_IR_LOCAL_TEE) callee = ta_ir_unboxed(ir, callee->first);
    if (callee->kind != TA_IR_CALL_INTRINSIC || callee->index != TA_INTRINSIC_READ_INTRINSIC_BINDING) return false;
    const ta_ir_node *native = &ir->nodes[callee->first];
    return native->kind == TA_IR_I32_CONST &&
        (native->bits == TA_NATIVE_GLOBAL_NUMBER || native->bits == TA_NATIVE_GLOBAL_ERROR);
}

static bool ta_ir_closed_operation(const ta_ir *ir, const ta_ir_node *node)
{
    if ((node->kind == TA_IR_I64_CONST && ta_tag_kind(node->bits) == TA_NATIVE) ||
        (node->kind == TA_IR_I32_CONST && node->type == TA_NATIVE))
        return (uint32_t)node->bits == TA_NATIVE_GLOBAL_NUMBER || (uint32_t)node->bits == TA_NATIVE_GLOBAL_ERROR;
    if (node->kind != TA_IR_CALL_INTRINSIC) return true;
    /* These keys are already recorded by lowering in program->layouts. The
     * final proof checks every one, including shorthand valueOf properties. */
    if (node->index >= TA_ALL_INTRINSICS && node->index < TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return true;
    uint32_t key = node->first ? ir->nodes[node->first].next : 0;
    switch (node->index) {
        case TA_INTRINSIC_READ_INTRINSIC_BINDING: {
            const ta_ir_node *native = &ir->nodes[node->first];
            return native->kind == TA_IR_I32_CONST &&
                (native->bits == TA_NATIVE_GLOBAL_NUMBER || native->bits == TA_NATIVE_GLOBAL_ERROR);
        }
        case TA_INTRINSIC_VALUE_READ_FIELD: case TA_INTRINSIC_OBJECT_READ_FIELD: case TA_INTRINSIC_SHAPE_READ:
        case TA_INTRINSIC_PROPERTY_READ:
            return key && ta_ir_closed_key(ir, key, false);
        case TA_INTRINSIC_PROPERTY_WRITE: case TA_INTRINSIC_OBJECT_DEFINE: case TA_INTRINSIC_OBJECT_DEFINE_NAMED:
            return key && ta_ir_closed_key(ir, key, true);
        case TA_INTRINSIC_OBJECT_FROM_FIELD:
            return node->first && ta_ir_closed_key(ir, node->first, true);
        /* These operations cannot manufacture a callable, an accessor, a
         * proxy or an arbitrary named property. Dynamic calls still get their
         * ordinary unknown-target edge; only the source of their callee is
         * constrained here. Numeric array stores cannot replace join/toString. */
        case TA_INTRINSIC_VALUE_NUMBER: case TA_INTRINSIC_VALUE_TRUTH: case TA_INTRINSIC_VALUE_EQUAL:
        case TA_INTRINSIC_VALUE_TYPEOF: case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_BIGINT: case TA_INTRINSIC_VALUE_TO_STRING: case TA_INTRINSIC_VALUE_ADD:
        case TA_INTRINSIC_VALUE_ARITHMETIC: case TA_INTRINSIC_VALUE_UPDATE: case TA_INTRINSIC_VALUE_RELATIONAL:
        case TA_INTRINSIC_VALUE_LOOSE_EQUAL: case TA_INTRINSIC_VALUE_BIT_NOT: case TA_INTRINSIC_VALUE_NEGATE:
        case TA_INTRINSIC_NUMBER_REMAINDER: case TA_INTRINSIC_NUMBER_POWER: case TA_INTRINSIC_NUMBER_INT32:
        case TA_INTRINSIC_ARRAY_NEW: case TA_INTRINSIC_ARRAY_APPEND: case TA_INTRINSIC_ARRAY_HOLE:
        case TA_INTRINSIC_ARRAY_LENGTH: case TA_INTRINSIC_ARRAY_READ: case TA_INTRINSIC_ARRAY_WRITE:
        case TA_INTRINSIC_ARRAY_HAS: case TA_INTRINSIC_ARRAY_SET_LENGTH: case TA_INTRINSIC_ARRAY_POP:
        case TA_INTRINSIC_ARRAY_IS_ARRAY: case TA_INTRINSIC_ARRAY_LOOKUP_METHOD:
        case TA_INTRINSIC_OBJECT_LITERAL: case TA_INTRINSIC_OBJECT_ROOT:
        case TA_INTRINSIC_CELL_NEW: case TA_INTRINSIC_CELL_READ: case TA_INTRINSIC_CELL_WRITE:
        case TA_INTRINSIC_CELL_INIT: case TA_INTRINSIC_CLOSURE_NEW: case TA_INTRINSIC_CLOSURE_CAPTURE:
        case TA_INTRINSIC_CLOSURE_CELL: case TA_INTRINSIC_FUNCTION_SLOT: case TA_INTRINSIC_DISPATCH_SLOT:
        case TA_INTRINSIC_CALL_UNARY: case TA_INTRINSIC_CALL_NATIVE: case TA_INTRINSIC_CALL_NATIVE_PAIR:
        case TA_INTRINSIC_CALL_NATIVE_FRAME: case TA_INTRINSIC_CONSTRUCTOR_ORIGINAL:
        case TA_INTRINSIC_CONSTRUCT_BOUND_FRAME: case TA_INTRINSIC_CONSTRUCT_WITH_TARGET:
        case TA_INTRINSIC_CONSTRUCT_RESULT: case TA_INTRINSIC_ERROR_NEW: case TA_INTRINSIC_MODULE_INITIALIZED:
            return true;
        default: return false;
    }
}

static void ta_ir_closed_source(const ta_ir *ir, ta_body *body)
{
    if (!body->program->closed_coercions || body->place == NULL) return;
    for (uint32_t at = 1; at < ir->count; ++at) {
        if (!ta_ir_closed_operation(ir, &ir->nodes[at])) {
            body->program->closed_coercions = false;
            return;
        }
        const ta_ir_node *node = &ir->nodes[at];
        if (node->kind != TA_IR_CALL_INTRINSIC || !body->program->closed_native_calls) continue;
        if (node->index == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) body->program->closed_native_calls = false;
        if (node->index != TA_INTRINSIC_VALUE_READ_FIELD && node->index != TA_INTRINSIC_OBJECT_READ_FIELD &&
            node->index != TA_INTRINSIC_PROPERTY_READ && node->index != TA_INTRINSIC_SHAPE_READ) continue;
        const ta_ir_node *key = ta_ir_unboxed(ir, ir->nodes[node->first].next);
        if (key->kind != TA_IR_I32_CONST && key->kind != TA_IR_I64_CONST) continue;
        ta_bytes units;
        if (!ta_literal_utf16_at((ta_bytes){body->program->data.data, body->program->data.length},
                (uint32_t)key->bits, &units)) continue;
        if (!ta_wasm_interned(body->program, units)) body->program->closed_native_calls = false;
    }
}

/* A table identity used only as an immediate dispatch callee is not a
 * callback capability. Anything stored, returned, captured, passed as an
 * argument, or otherwise unclassified stays exposed. Closure allocation is
 * deliberately conservative, including closures immediately called. Retain
 * these facts with the selected piece so failed speculative emission cannot
 * publish an incomplete module-wide inventory. */
static uint32_t ta_ir_callback_slot(const ta_ir *ir, uint32_t at)
{
    const ta_ir_node *node = &ir->nodes[at];
    if (node->kind == TA_IR_CALL_INTRINSIC && node->index == TA_INTRINSIC_CLOSURE_NEW) {
        if (!node->first) return UINT32_MAX;
        const ta_ir_node *slot = &ir->nodes[node->first];
        return slot->kind == TA_IR_I32_CONST ? (uint32_t)slot->bits : UINT32_MAX;
    }
    uint32_t slot;
    if (node->kind == TA_IR_BINARY && node->opcode == TA_IR_OP_I64_OR) {
        const ta_ir_node *first = &ir->nodes[node->first], *last = &ir->nodes[node->last];
        const ta_ir_node *tag = first->kind == TA_IR_I64_CONST ? first : last;
        const ta_ir_node *value = tag == first ? last : first;
        if (tag->kind != TA_IR_I64_CONST || tag->bits != ta_tag_prefix(TA_FUNCTION) ||
            value->kind != TA_IR_UNARY || value->opcode != TA_IR_OP_I64_EXTEND_I32_U) return 0;
        const ta_ir_node *payload = &ir->nodes[value->first];
        /* Typed function values already originate at inventoried producers.
         * An untyped word acquires its callable capability at this box instead;
         * an unknown raw payload cannot leave a closed inventory behind. */
        if (payload->type == TA_FUNCTION) return 0;
        if (payload->kind != TA_IR_I32_CONST) return UINT32_MAX;
        slot = (uint32_t)payload->bits;
    } else {
        if (!((node->kind == TA_IR_I32_CONST && node->type == TA_FUNCTION) ||
            (node->kind == TA_IR_I64_CONST && ta_tag_kind(node->bits) == TA_FUNCTION))) return 0;
        slot = (uint32_t)node->bits;
    }
    if (slot < TA_FIRST_GUEST_SLOT) return 0; /* Includes the boxing tag's zero payload. */
    for (uint32_t child = at, parent = node->parent; parent; child = parent, parent = ir->nodes[parent].parent) {
        const ta_ir_node *use = &ir->nodes[parent];
        if (use->kind == TA_IR_CALL_DEFINITION && use->index == TA_CALL_DISPATCH &&
            use->first && ir->nodes[use->first].next == child && use->callable_slot == slot) return 0;
        if (use->kind == TA_IR_SEQUENCE && use->last == child) continue;
        if (use->kind == TA_IR_UNARY && use->opcode == TA_IR_OP_I64_EXTEND_I32_U) continue;
        if (use->kind == TA_IR_BINARY && use->opcode == TA_IR_OP_I64_OR && ta_ir_unboxed(ir, parent) == node) continue;
        break;
    }
    return slot;
}

bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    ta_ir_closed_source(ir, body);
    ta_ir_undefined_plan(ir, body->program, root);
    if (body->function != NULL && body->function->code.data == NULL)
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
    uint32_t at = root;
    frames[root] = (ta_ir_wasm_frame){.cursor = ir->nodes[root].first};
    ta_root_selector selector = {.ir = ir, .body = body, .frames = frames};
    if (body->roots != NULL) selector.selection = *body->roots;
    ta_root_boundary(&selector);
    bool emitted = false;
    while (!body->writer.failed && !ir->failed) {
        const ta_ir_node *node = &ir->nodes[at];
        ta_ir_wasm_frame *frame = &frames[at];
        if (frame->step == ta_ir_wasm_kinds[node->kind].step_count) {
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
        uint8_t action = ta_ir_steps[ta_ir_wasm_kinds[node->kind].first_step + frame->step].action;
        if (action == TA_IR_STEP_CHILD || action == TA_IR_STEP_CHILDREN) {
            /* A child step takes one child, or none when an optional one is absent; children
             * takes each in turn and ends when none is left. */
            uint32_t child = frame->cursor;
            if (action == TA_IR_STEP_CHILD || child == 0) ++frame->step;
            if (child == 0) continue;
            frame->cursor = ir->nodes[child].next;
            frames[child] = (ta_ir_wasm_frame){.cursor = ir->nodes[child].first};
            at = child;
            continue;
        }
        if (frame->selected_start == NULL) frame->selected_start = body->writer.output->data + body->writer.output->length;
        if (action == TA_IR_STEP_CALL_DEFINITION || action == TA_IR_STEP_CALL_INTRINSIC ||
            (action == TA_IR_STEP_OPCODE && node->kind == TA_IR_CALL_INDIRECT))
            frame->tail = node->kind != TA_IR_CALL_INTRINSIC && ta_ir_tail_call(ir, body, at);
        ta_continuation_selection *selection = selected != NULL ? selected[at] : NULL;
        if (selection != NULL && (action == TA_IR_STEP_CALL_DEFINITION || action == TA_IR_STEP_CALL_INTRINSIC))
            selection->prefix = (uint32_t)(body->writer.output->data + body->writer.output->length - frame->selected_start);
        ta_ir_wasm_site site = {at, frame->step, frame->tail};
        if (body->function != NULL) ta_root_select_step(&selector, site);
        if (!ta_ir_write_step(ir, body, site)) {
            ir->failed = true;
            break;
        }
        if (selection != NULL) {
            selection->tail = frame->tail || (node->kind == TA_IR_CALL_INTRINSIC && ta_ir_tail_call(ir, body, at));
            selection->nonreentrant = ta_ir_nonreentrant(ir, node);
            selection->closed_native_construct = ta_ir_closed_constructor(ir, node);
            if (node->kind == TA_IR_CALL_DEFINITION) selection->guest_slot = node->callable_slot;
            else selection->callback_slot = ta_ir_callback_slot(ir, at);
            if (action == TA_IR_STEP_CALL_DEFINITION) selection->resolved = &body->program->calls->resolved;
            if (action == TA_IR_STEP_CALL_INTRINSIC) {
                uint32_t intrinsic = node->index;
                if (intrinsic == TA_INTRINSIC_CALL_NATIVE_FRAME) {
                    uint32_t count = 0;
                    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) ++count;
                    if (count >= 3 && count - 3 < TA_COMPACT_ARITIES && count - 3 < body->program->arity)
                        intrinsic = TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + count - 3;
                }
                selection->target = body->program->intrinsic_slots[intrinsic] - 1u;
            }
        }
        if (action == TA_IR_STEP_OPCODE || action == TA_IR_STEP_CALL_INTRINSIC ||
            action == TA_IR_STEP_CALL_DEFINITION) ++body->wasm_ordinal;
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

bool ta_ir_select_continuation(ta_ir *ir, ta_body *body, ta_continuation_piece *piece)
{
    if (ir->failed || body->function == NULL || body->writer.failed) return false;
    ta_ir_closed_source(ir, body);
    uint32_t count = piece->plan.count;
    if (ta_wasm_undefined_pending(body->program)) {
        uint32_t uses = 0;
        for (uint32_t at = 0; at < count; ++at) {
            uint32_t node = piece->plan.steps[at].node;
            if (node == 0 || node >= ir->count) continue;
            uint32_t added = ta_ir_undefined_uses(ir, node, body->program);
            if (added >= TA_WASM_UNDEFINED_USES - uses) {
                ta_wasm_undefined_reserve(body->program);
                break;
            }
            uses += added;
        }
    }
    if ((uint64_t)count * sizeof *piece->selected > SIZE_MAX) return ir->failed = ir->exhausted = true, false;
    piece->selected = count == 0 ? NULL :
        ta_allocate(body->program->scratch, (size_t)count * sizeof *piece->selected, _Alignof(ta_continuation_selection));
    if (count != 0 && piece->selected == NULL) return ir->failed = ir->exhausted = true, false;
    ta_buffer *output = body->writer.output;
    if (body->function->code.data == NULL) body->function->code.data = output->data + output->length;
    for (uint32_t at = 0; at < count; ++at) {
        const ta_continuation_step *operation = &piece->plan.steps[at];
        piece->selected[at] = (ta_continuation_selection){.target = UINT32_MAX};
        switch (operation->kind) {
            case TA_IR_IF: case TA_IR_BR: case TA_IR_BR_IF: case TA_IR_BR_TABLE: case TA_IR_RETURN:
                continue; /* Machine edges and returns are lowered by the continuation emitter. */
            case TA_IR_NONE: case TA_IR_SEQUENCE: case TA_IR_BLOCK: case TA_IR_LOOP:
            case TA_IR_THEN: case TA_IR_ELSE: case TA_IR_TRY_TABLE: case TA_IR_CASE:
                return ir->failed = true, false;
            default: break;
        }
        if (operation->node == 0 || operation->node >= ir->count) return ir->failed = true, false;
        const ta_ir_node *node = &ir->nodes[operation->node];
        if (operation->kind != node->kind) return ir->failed = true, false;
        piece->selected[at].nonreentrant = ta_ir_nonreentrant(ir, node);
        piece->selected[at].closed_native_construct = ta_ir_closed_constructor(ir, node);
        if (node->kind == TA_IR_CALL_DEFINITION) piece->selected[at].guest_slot = node->callable_slot;
        else piece->selected[at].callback_slot = ta_ir_callback_slot(ir, operation->node);
        size_t start = output->length;
        /* Some recipes (indirect calls and unreachable) have no explicit mark action. Their
         * selected leaf is still a source site when the machine node carries one. */
        if (node->site != 0 && node->kind != TA_IR_CALL_DEFINITION && !ta_mark_token(body, node->site - 1u))
            return ir->failed = ir->exhausted = true, false;
        uint8_t first_step = ta_ir_wasm_kinds[node->kind].first_step;
        uint8_t step_count = ta_ir_wasm_kinds[node->kind].step_count;
        for (uint8_t step = 0; step < step_count; ++step) {
            uint8_t action = ta_ir_steps[first_step + step].action;
            if (action == TA_IR_STEP_CHILD || action == TA_IR_STEP_CHILDREN) continue;
            /* No structural recipe is a selectable operation. This also catches a planner
             * accidentally handing selection a block, loop, case, try or arm. */
            if (action == TA_IR_STEP_OPEN || action == TA_IR_STEP_CLOSE ||
                action == TA_IR_STEP_DEPTH || action == TA_IR_STEP_BLOCK_TYPE)
                return ir->failed = true, false;
            if (action == TA_IR_STEP_CALL_DEFINITION || action == TA_IR_STEP_CALL_INTRINSIC)
                piece->selected[at].prefix = (uint32_t)(output->length - start);
            if (!ta_ir_write_step(ir, body, (ta_ir_wasm_site){.node = operation->node, .step = step}))
                return ir->failed = true, false;
            if (action == TA_IR_STEP_CALL_DEFINITION)
                piece->selected[at].resolved = &body->program->calls->resolved;
            if (action == TA_IR_STEP_CALL_INTRINSIC) {
                uint32_t intrinsic = node->index;
                if (intrinsic == TA_INTRINSIC_CALL_NATIVE_FRAME && operation->pops >= 3 &&
                    operation->pops - 3 < TA_COMPACT_ARITIES && operation->pops - 3 < body->program->arity)
                    intrinsic = TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + operation->pops - 3;
                piece->selected[at].target = body->program->intrinsic_slots[intrinsic] - 1u;
            }
        }
        if (body->writer.failed) return ir->failed = true, false;
        if (output->length == start) return ir->failed = true, false;
        piece->selected[at].code = (ta_bytes){output->data + start, output->length - start};
        ++body->wasm_ordinal; /* One selected leaf, not its plan index or encoded opcodes. */
    }
    piece->callback_inventory = true;
    return true;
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

/* These operations manipulate internal slots, not guest properties. All other
 * non-preserving imports conservatively have edges to addressed guest entries. */
bool ta_intrinsic_reenters(uint32_t intrinsic)
{
    if (intrinsic >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return true;
    if (intrinsic >= TA_ALL_INTRINSICS) return false;
    if (ta_intrinsics[intrinsic].coerce_mask) return true;
    /* Preserving intrinsic bindings does not exclude getters, prototype
     * overrides or iterator resumes. These fast imports have guest slow paths. */
    switch (intrinsic) {
        case TA_INTRINSIC_ARRAY_READ: case TA_INTRINSIC_ARRAY_WRITE: case TA_INTRINSIC_ARRAY_HAS:
        case TA_INTRINSIC_ITER_MAKE: case TA_INTRINSIC_ITER_STEP:
        case TA_INTRINSIC_OBJECT_READ_FIELD: case TA_INTRINSIC_SHAPE_READ:
        case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_BIGINT: case TA_INTRINSIC_VALUE_TO_STRING:
        case TA_INTRINSIC_OBJECT_DEFINE:
        case TA_INTRINSIC_MAP_SET: case TA_INTRINSIC_MAP_GET: case TA_INTRINSIC_MAP_HAS:
        case TA_INTRINSIC_MAP_DELETE: case TA_INTRINSIC_MAP_CLEAR:
        case TA_INTRINSIC_SET_ADD_VALUE: case TA_INTRINSIC_SET_HAS_VALUE:
        case TA_INTRINSIC_SET_DELETE_VALUE: case TA_INTRINSIC_SET_CLEAR:
            return true;
        default: break;
    }
    if (ta_intrinsics[intrinsic].preserves_intrinsics) return false;
    switch (intrinsic) {
        case TA_INTRINSIC_DISPATCH_SLOT: case TA_INTRINSIC_FUNCTION_SLOT:
        case TA_INTRINSIC_CELL_NEW: case TA_INTRINSIC_CELL_READ: case TA_INTRINSIC_CELL_WRITE:
        case TA_INTRINSIC_CELL_INIT: case TA_INTRINSIC_CLOSURE_NEW: case TA_INTRINSIC_CLOSURE_CAPTURE:
        case TA_INTRINSIC_CLOSURE_CELL: case TA_INTRINSIC_RESUME_KIND: case TA_INTRINSIC_CALL_OVERFLOW:
        /* Literal construction writes internal slots, not observable [[Set]].
         * In particular ARRAY_APPEND is not Array.prototype.push: it cannot
         * invoke an inherited setter or a replacement method. */
        case TA_INTRINSIC_ARRAY_APPEND: case TA_INTRINSIC_ARRAY_POP:
        case TA_INTRINSIC_ARRAY_SET_LENGTH: case TA_INTRINSIC_ARRAY_IS_ARRAY:
        case TA_INTRINSIC_OBJECT_LITERAL: case TA_INTRINSIC_OBJECT_ROOT:
        case TA_INTRINSIC_OBJECT_FROM_FIELD:
            return false;
        default: return true;
    }
}

typedef struct { uint32_t target, next, owner, dispatch; bool tail; } ta_recursion_edge;
typedef struct { uint32_t first, cursor, index, low, component; bool stacked; } ta_recursion_node;

typedef struct {
    ta_recursion_node *nodes;
    const ta_recursion_edge *edges;
    const uint32_t *reverse;
    uint32_t *stack;
} ta_recursion_paths;

/* Raw tail chains with a pending non-tail call into saved code cannot reuse
 * an engine-tail marker. Compute this both before closing scheduler entries
 * and afterwards, when those new saved entries stop the raw tail chains. */
static void ta_wasm_pending_paths(const ta_program *program, ta_recursion_paths paths)
{
    const ta_function *module_body = program->module_body ? &program->functions[program->module_body - 1] : NULL;
    uint32_t queued = 0;
    for (uint32_t owner = 0; owner <= program->function_count; ++owner) paths.nodes[owner].low = 0;
    for (uint32_t owner = 0; owner < program->function_count; ++owner) {
        if (ta_function_suspends(&program->functions[owner], module_body)) continue;
        for (uint32_t edge = paths.nodes[owner].first; edge; edge = paths.edges[edge].next) {
            if (paths.edges[edge].tail || !paths.nodes[paths.edges[edge].target].index) continue;
            paths.nodes[owner].low = 1;
            paths.stack[queued++] = owner;
            break;
        }
    }
    for (uint32_t cursor = 0; cursor < queued; ++cursor)
        for (uint32_t edge = paths.nodes[paths.stack[cursor]].cursor; edge; edge = paths.reverse[edge]) {
            uint32_t owner = paths.edges[edge].owner;
            if (!paths.edges[edge].tail || paths.nodes[owner].low ||
                (owner < program->function_count && ta_function_suspends(&program->functions[owner], module_body))) continue;
            paths.nodes[owner].low = 1;
            paths.stack[queued++] = owner;
        }
}

static bool ta_wasm_closed_import(const ta_program *program, uint32_t intrinsic)
{
    if (!program->closed_coercions) return false;
    switch (intrinsic) {
        case TA_INTRINSIC_VALUE_TO_NUMBER: case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_BIGINT: case TA_INTRINSIC_VALUE_TO_STRING:
        case TA_INTRINSIC_VALUE_ADD: case TA_INTRINSIC_VALUE_ARITHMETIC:
        case TA_INTRINSIC_VALUE_RELATIONAL: case TA_INTRINSIC_VALUE_LOOSE_EQUAL:
        case TA_INTRINSIC_VALUE_BIT_NOT: case TA_INTRINSIC_VALUE_NEGATE:
        case TA_INTRINSIC_VALUE_UPDATE: case TA_INTRINSIC_PROPERTY_NAME:
        case TA_INTRINSIC_ARRAY_READ: case TA_INTRINSIC_ARRAY_WRITE: case TA_INTRINSIC_ARRAY_HAS:
        case TA_INTRINSIC_ARRAY_LENGTH: case TA_INTRINSIC_VALUE_READ_FIELD:
        case TA_INTRINSIC_OBJECT_READ_FIELD: case TA_INTRINSIC_SHAPE_READ:
        case TA_INTRINSIC_PROPERTY_READ: case TA_INTRINSIC_PROPERTY_WRITE:
        case TA_INTRINSIC_OBJECT_DEFINE: case TA_INTRINSIC_OBJECT_DEFINE_NAMED:
        case TA_INTRINSIC_CONSTRUCT_WITH_TARGET: case TA_INTRINSIC_CONSTRUCT_RECEIVER:
        case TA_INTRINSIC_READ_INTRINSIC_BINDING: case TA_INTRINSIC_CONSTRUCT_RESULT:
            return true;
        case TA_INTRINSIC_CALL_NATIVE: case TA_INTRINSIC_CALL_NATIVE_PAIR: case TA_INTRINSIC_CALL_UNARY:
        case TA_INTRINSIC_CALL_NATIVE_FRAME: case TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME:
        case TA_INTRINSIC_CONSTRUCT_BOUND_FRAME:
            return program->closed_native_calls;
        default: return false;
    }
}

/* A shared unknown-target vertex keeps dynamic edges linear in calls + table
 * entries. Iterative Tarjan finds cycles without a compiler-stack depth limit.
 * A tail-only component stays ordinary WASM, including its dispatch adapters. */
static ta_wasm_link_outcome ta_wasm_recursive_activations(ta_program *program)
{
    /* An exported argument can contain methods installed by another module or
     * a previous host invocation. Layouts also carry implicit literal writes,
     * which selection must check even when no object_define call survives. */
    for (uint32_t owner = 0; owner < program->function_count; ++owner)
        if (program->functions[owner].exported && program->functions[owner].parameter_count)
            program->closed_coercions = false;
    for (const ta_image_layout *layout = program->layouts; layout != NULL; layout = layout->previous)
        for (uint32_t field = 0; field < layout->count; ++field)
            if (!ta_wasm_closed_name(program, layout->names[field], true)) program->closed_coercions = false;
    /* A method can explicitly invoke callbacks or bind guest constructors.
     * Query the existing literal-name index once per native, not a full native
     * scan at each property read. Unrelated matching literals are conservative.
     * In particular call/apply/bind retain the general native callback edges. */
    for (uint32_t native = 1; program->closed_coercions && program->closed_native_calls && native < TA_NATIVE_COUNT; ++native) {
        const ta_native_method *method = ta_native_method_at(native);
        if (method != NULL && method->length && ta_wasm_interned(program, (ta_bytes){method->units, method->length}))
            program->closed_native_calls = false;
    }
    ta_arena *arena = program->scratch;
    size_t mark = arena->used, capacity = program->table_count;
    for (const ta_frame_live *live = program->frame_liveness; live != NULL; live = live->previous)
        for (const ta_continuation_piece *piece = live->pieces; piece != NULL; piece = piece->previous) {
            if (piece->plan.count > UINT32_MAX - capacity) return TA_WASM_LINK_GRAPH_LIMIT;
            capacity += piece->plan.count;
            for (uint32_t index = 0; index < piece->plan.count; ++index)
                if (piece->plan.steps[index].kind == TA_IR_CALL_DEFINITION && piece->selected[index].guest_slot) {
                    if (capacity == UINT32_MAX) return TA_WASM_LINK_GRAPH_LIMIT;
                    ++capacity; /* The physical adapter's known-target reachability edge. */
                }
        }
    if (capacity >= SIZE_MAX / sizeof(ta_recursion_edge)) return TA_WASM_LINK_GRAPH_LIMIT;
    uint32_t count = program->function_count + 1, unknown = program->function_count, used = 0;
    ta_recursion_edge *edges = ta_allocate(arena, (capacity + 1) * sizeof *edges, _Alignof(ta_recursion_edge));
    ta_recursion_node *nodes = ta_allocate(arena, (size_t)count * sizeof *nodes, _Alignof(ta_recursion_node));
    uint32_t *path = ta_allocate(arena, (size_t)count * sizeof *path, _Alignof(uint32_t));
    uint32_t *stack = ta_allocate(arena, (size_t)count * sizeof *stack, _Alignof(uint32_t));
    uint32_t *reverse = ta_allocate(arena, (capacity + 1) * sizeof *reverse, _Alignof(uint32_t));
    bool *callbacks = ta_allocate(arena, program->table_count, _Alignof(bool));
    if (!edges || !nodes || !path || !stack || !reverse || (program->table_count && !callbacks)) {
        arena->used = mark;
        return TA_WASM_LINK_FULL;
    }
    ta_zero(nodes, (size_t)count * sizeof *nodes);
    ta_zero(callbacks, program->table_count);
    /* Foreign/runtime modules and caller-supplied exported arguments do not
     * have a closed inventory of guest capabilities. Missing prepared bodies
     * or reference facts likewise retain the original all-table fallback. */
    bool callback_inventory = !program->linked && !program->builtins;
    /* Namespace descriptors manufacture function values without a selected
     * constant. Include their actual definition slots, not just host exports. */
    for (const ta_namespace_plan *plan = program->namespaces; plan != NULL; plan = plan->next) {
        if (plan->count && plan->exports == NULL) { callback_inventory = false; continue; }
        for (uint32_t index = 0; index < plan->count; ++index) {
            uint32_t definition = plan->exports[index].function;
            if (definition == UINT32_MAX) continue;
            if (definition >= program->definitions || definition >= program->table_count ||
                program->table_count - definition <= TA_FIRST_GUEST_SLOT) callback_inventory = false;
            else callbacks[TA_FIRST_GUEST_SLOT + definition] = true;
        }
    }
    for (uint32_t owner = 0; owner < program->function_count; ++owner) {
        const ta_function *function = &program->functions[owner];
        if (function->exported && function->parameter_count) callback_inventory = false;
        const ta_frame_live *live = program->frame_liveness;
        while (live != NULL && (live->code.data != function->code.data || live->code.length != function->code.length))
            live = live->previous;
        if (live == NULL) {
            if (function->code.length) callback_inventory = false;
            continue; /* Exported synchronous host generators keep their old path. */
        }
        if (live->pieces == NULL) callback_inventory = false;
        for (const ta_continuation_piece *piece = live->pieces; piece != NULL; piece = piece->previous) {
            if (!piece->callback_inventory) callback_inventory = false;
            for (uint32_t index = 0; index < piece->plan.count; ++index) {
                const ta_continuation_step *step = &piece->plan.steps[index];
                const ta_continuation_selection *selection = &piece->selected[index];
                uint32_t slot = step->kind == TA_IR_CALL_DEFINITION ? 0u : selection->callback_slot;
                if (slot == UINT32_MAX || (slot && slot >= program->table_count)) callback_inventory = false;
                else if (slot) callbacks[slot] = true;
                if (selection->nonreentrant) continue;
                if (program->closed_coercions && selection->closed_native_construct) continue;
                uint32_t target, intrinsic = UINT32_MAX, dispatch = UINT32_MAX;
                if (step->kind == TA_IR_CALL_DEFINITION) {
                    if (selection->resolved == NULL) { arena->used = mark; return TA_WASM_LINK_INVALID; }
                    if (selection->guest_slot >= TA_FIRST_GUEST_SLOT && selection->guest_slot < program->table_count &&
                        program->table_functions[selection->guest_slot] && *selection->resolved >= program->intrinsic_count) {
                        target = program->table_functions[selection->guest_slot] - 1u;
                        dispatch = *selection->resolved - program->intrinsic_count;
                    } else {
                        target = *selection->resolved;
                        if (target < program->intrinsic_count) {
                            intrinsic = program->intrinsics[target];
                            if (!ta_intrinsic_reenters(intrinsic)) continue;
                            if (ta_wasm_closed_import(program, intrinsic)) continue;
                            target = unknown;
                        } else target -= program->intrinsic_count;
                    }
                } else if (step->kind == TA_IR_CALL_INDIRECT) target = unknown;
                else if (step->kind == TA_IR_CALL_INTRINSIC && ta_intrinsic_reenters(step->index)) {
                    intrinsic = step->index;
                    if (ta_wasm_closed_import(program, intrinsic)) continue;
                    target = unknown;
                } else continue;
                if (target >= count || used == capacity) { arena->used = mark; return TA_WASM_LINK_INVALID; }
                /* Runtime imports can resume guest callbacks on their slow path;
                 * they need a saved owner even when their result is returned. */
                bool tail = selection->tail && step->kind != TA_IR_CALL_INTRINSIC &&
                    !(step->kind == TA_IR_CALL_DEFINITION && *selection->resolved < program->intrinsic_count);
                edges[++used] = (ta_recursion_edge){.target = target, .next = nodes[owner].first,
                    .owner = owner, .dispatch = dispatch, .tail = tail};
                nodes[owner].first = used;
            }
        }
    }
    /* Native entry slots can call a guest only through an actual guest entry.
     * Including them as callback targets would manufacture native/import cycles
     * even in a program with no guest callable at all. */
    for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < program->table_count; ++slot) {
        uint32_t function = program->table_functions[slot];
        if (!function) continue;
        if (function > program->function_count || used == capacity) { arena->used = mark; return TA_WASM_LINK_INVALID; }
        uint32_t definition = slot - TA_FIRST_GUEST_SLOT;
        bool exported = definition < program->definitions && program->functions[definition].exported;
        if (callback_inventory && !callbacks[slot] && !exported) continue;
        edges[++used] = (ta_recursion_edge){.target = function - 1, .next = nodes[unknown].first,
            .owner = unknown, .dispatch = UINT32_MAX, .tail = true};
        nodes[unknown].first = used;
    }
    uint32_t serial = 0, stacked = 0;
    for (uint32_t root = 0; root < count; ++root) {
        if (nodes[root].index) continue;
        uint32_t depth = 1;
        path[0] = root;
        nodes[root].index = nodes[root].low = ++serial;
        nodes[root].cursor = nodes[root].first;
        nodes[root].stacked = true;
        stack[stacked++] = root;
        while (depth) {
            uint32_t owner = path[depth - 1];
            ta_recursion_node *node = &nodes[owner];
            if (node->cursor) {
                uint32_t target = edges[node->cursor].target;
                node->cursor = edges[node->cursor].next;
                if (!nodes[target].index) {
                    nodes[target].index = nodes[target].low = ++serial;
                    nodes[target].cursor = nodes[target].first;
                    nodes[target].stacked = true;
                    stack[stacked++] = target;
                    path[depth++] = target;
                } else if (nodes[target].stacked && nodes[target].index < node->low) node->low = nodes[target].index;
                continue;
            }
            --depth;
            if (depth && node->low < nodes[path[depth - 1]].low) nodes[path[depth - 1]].low = node->low;
            if (node->low != node->index) continue;
            uint32_t member;
            do {
                member = stack[--stacked];
                nodes[member].stacked = false;
                nodes[member].component = node->index;
            } while (member != owner);
        }
    }
    for (uint32_t owner = 0; owner < count; ++owner)
        for (uint32_t edge = nodes[owner].first; edge; edge = edges[edge].next)
            if (!edges[edge].tail && nodes[owner].component == nodes[edges[edge].target].component)
                nodes[owner].stacked = true;
    for (uint32_t owner = 0; owner < program->function_count; ++owner)
        program->functions[owner].recursive_activation = nodes[owner].stacked;
    /* Cycle classification uses the proven callee, but scheduler reachability
     * must retain the physical dispatch adapter. A saved non-tail caller needs
     * that adapter saved too, or entering its guest target nests a raw settle.
     * A private target has no unknown-callback edge: retain its actual adapter
     * handoff explicitly. These edges are added only after cycle classification
     * and cannot create saved bodies in a tail-only module. */
    uint32_t classified = used;
    for (uint32_t edge = 1; edge <= classified; ++edge) {
        uint32_t adapter = edges[edge].dispatch;
        if (adapter == UINT32_MAX) continue;
        if (adapter >= program->function_count || used == capacity) { arena->used = mark; return TA_WASM_LINK_INVALID; }
        edges[++used] = (ta_recursion_edge){.target = edges[edge].target, .next = nodes[adapter].first,
            .owner = adapter, .dispatch = UINT32_MAX, .tail = true};
        nodes[adapter].first = used;
        edges[edge].target = adapter;
    }
    /* A tail-only bridge need not retain an activation: the explicit engine
     * handoff survives any number of raw tail transfers. First find every path
     * into saved code. Addressed entries can also be scheduler-started callback
     * targets; direct acyclic callers still run as ordinary WASM. */
    const ta_function *module_body = program->module_body ? &program->functions[program->module_body - 1] : NULL;
    uint32_t queued = 0;
    for (uint32_t owner = 0; owner < count; ++owner) {
        nodes[owner].cursor = nodes[owner].index = 0;
        nodes[owner].low = 0;
        nodes[owner].stacked = false;
        if (owner < program->function_count && ta_function_suspends(&program->functions[owner], module_body)) {
            nodes[owner].index = 1;
            stack[queued++] = owner;
        }
    }
    for (uint32_t edge = 1; edge <= used; ++edge) {
        uint32_t target = edges[edge].target;
        reverse[edge] = nodes[target].cursor;
        nodes[target].cursor = edge;
    }
    for (uint32_t cursor = 0; cursor < queued; ++cursor)
        for (uint32_t edge = nodes[stack[cursor]].cursor; edge; edge = reverse[edge]) {
            uint32_t owner = edges[edge].owner;
            if (nodes[owner].index) continue;
            nodes[owner].index = 1;
            stack[queued++] = owner;
        }
    for (uint32_t slot = 0; slot < program->table_count; ++slot) {
        uint32_t function = program->table_functions[slot];
        if (function && nodes[function - 1].index) program->functions[function - 1].recursive_activation = true;
    }
    /* Accessors and the property drivers enter through prepared functions, not
     * table slots. Their engine tail chains need the same reusable scheduler
     * record as an addressed callback; otherwise every getter nests a settle. */
    const uint32_t runtime_entries[] = {program->dispatch ? program->dispatch + 1u : 0,
        program->definition_driver, program->own_value_driver, program->iterable_driver};
    for (uint32_t index = 0; index < sizeof runtime_entries / sizeof runtime_entries[0]; ++index) {
        uint32_t function = runtime_entries[index];
        if (function && nodes[function - 1].index) program->functions[function - 1].recursive_activation = true;
    }
    /* The import's unknown edge already describes its guest callbacks. An
     * extra edge to its coercion adapter would falsely make the adapter's final
     * primitive-only invocation recursive. Retain adapters as runtime entries
     * only when they can actually reach a saved guest body. */
    for (uint32_t intrinsic = 0; intrinsic < TA_ALL_INTRINSICS; ++intrinsic) {
        uint32_t function = program->coercions[intrinsic];
        if (function && nodes[function - 1].index) program->functions[function - 1].recursive_activation = true;
    }
    /* The runtime starts built-in exports directly as well. User exports keep
     * their ordinary acyclic engine path; they are not internal driver entries. */
    if (program->builtins)
        for (uint32_t owner = 0; owner < program->function_count; ++owner)
            if (program->functions[owner].exported && nodes[owner].index)
                program->functions[owner].recursive_activation = true;
    ta_recursion_paths paths = {nodes, edges, reverse, stack};
    ta_wasm_pending_paths(program, paths);
    /* Saved callers schedule both non-tail callees and raw tail callees with
     * pending non-tail paths. Those actual scheduler entries need a reusable
     * record, including when a different branch tail-calls saved code. Pure
     * tail bridges still transfer on the engine under the owner's marker. */
    queued = 0;
    for (uint32_t owner = 0; owner < program->function_count; ++owner)
        if (ta_function_suspends(&program->functions[owner], module_body)) stack[queued++] = owner;
    for (uint32_t cursor = 0; cursor < queued; ++cursor) {
        uint32_t owner = stack[cursor];
        for (uint32_t edge = nodes[owner].first; edge; edge = edges[edge].next) {
            uint32_t target = edges[edge].target;
            if (target >= program->function_count || !nodes[target].index ||
                (edges[edge].tail && !nodes[target].low) ||
                ta_function_suspends(&program->functions[target], module_body)) continue;
            program->functions[target].recursive_activation = true;
            stack[queued++] = target;
        }
    }
    ta_wasm_pending_paths(program, paths);
    for (uint32_t owner = 0; owner < program->function_count; ++owner) {
        program->functions[owner].suspending_path = nodes[owner].index != 0;
        program->functions[owner].pending_suspending_path = nodes[owner].low != 0;
    }
    arena->used = mark;
    return TA_WASM_LINKED;
}

/* Imports precede definitions in WebAssembly; only this target patches call byte operands. */
ta_wasm_link_outcome ta_wasm_link(ta_program *program)
{
    if (!ta_build_compact_dispatch(program)) return TA_WASM_LINK_FULL;
    if ((uint64_t)program->function_count + program->intrinsic_count >= (1u << 14)) return TA_WASM_LINK_TARGET_LIMIT;
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        uint32_t target = call->function;
        if (target > TA_CALL_DISPATCH && target <= TA_CALL_DISPATCH + TA_COMPACT_ARITIES) {
            target = program->compact_dispatch[target - TA_CALL_DISPATCH - 1u] + program->intrinsic_count;
        } else if (target == TA_CALL_DISPATCH && !program->table_count && !program->regex_objects) {
            target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
        } else {
            if (target == TA_CALL_DISPATCH) target = program->dispatch;
            else if (target == UINT32_MAX) target = program->construct;
            target += program->intrinsic_count;
        }
        call->resolved = target;
        call->operand[0] = (uint8_t)((target & 127) | 128);
        call->operand[1] = (uint8_t)(target >> 7);
    }
    return ta_wasm_recursive_activations(program);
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
void ta_intrinsic_call(ta_body *body, uint32_t intrinsic)
{
    ta_program *program = body->program;
    if (intrinsic < TA_ALL_INTRINSICS && body->original_intrinsics && !ta_intrinsics[intrinsic].preserves_intrinsics) body->effectful = true;
    if (program->intrinsic_slots[intrinsic] == 0) {
        program->intrinsics[program->intrinsic_count++] = (uint16_t)intrinsic;
        program->intrinsic_slots[intrinsic] = (uint16_t)program->intrinsic_count;
    }
    ta_index_instruction(&body->writer, TA_OP_CALL, program->intrinsic_slots[intrinsic] - 1u);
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
        .function = function, .resolved = UINT32_MAX};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
    return true;
}
