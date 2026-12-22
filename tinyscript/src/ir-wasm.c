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
} ta_ir_wasm_site;

static bool ta_ir_write_step(ta_ir *ir, ta_body *body, ta_ir_wasm_site site)
{
    const ta_ir_node *node = &ir->nodes[site.node];
    const ta_ir_step *step = &ta_ir_steps[ta_ir_wasm_kinds[node->kind].first_step + site.step];
    ta_writer *writer = &body->writer;
    bool operand = step->action >= TA_IR_STEP_UNSIGNED && step->action <= TA_IR_STEP_DEPTH;
    uint64_t value = operand ? ta_ir_operand_value(node, step->argument) : 0;
    switch (step->action) {
        case TA_IR_STEP_OPCODE: ta_write_byte(writer, step->from_node ? ta_ir_runtime_operation(node->opcode) : step->argument); return true;
        case TA_IR_STEP_BLOCK_TYPE: ta_write_byte(writer, ta_ir_wasm(node->type)); return true;
        case TA_IR_STEP_UNSIGNED: ta_write_unsigned(writer, (uint32_t)value); return true;
        case TA_IR_STEP_SIGNED: ta_write_signed(writer, (int32_t)(uint32_t)value); return true;
        case TA_IR_STEP_SIGNED64: ta_write_signed64(writer, value); return true;
        case TA_IR_STEP_DOUBLE: ta_write_double(writer, ((ta_binary64){.bits = value}).number); return true;
        case TA_IR_STEP_BYTE: ta_write_byte(writer, step->argument); return true;
        case TA_IR_STEP_CALL_INTRINSIC: ta_intrinsic_call(body, node->index); return true;
        case TA_IR_STEP_CALL_DEFINITION:
            if (!ta_definition_call(body, node->index)) return ir->exhausted = true, false;
            return true;
        case TA_IR_STEP_MARK:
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

bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    if (body->function != NULL && body->function->code.data == NULL)
        body->function->code.data = body->writer.output->data + body->writer.output->length;
    typedef struct { uint32_t cursor; uint8_t step; } ta_ir_wasm_frame;
    size_t saved = ir->arena->capacity;
    ta_ir_wasm_frame *frames = ta_take_top(ir->arena, (size_t)ir->count * sizeof *frames);
    if (frames == NULL) return ir->failed = ir->exhausted = true, false;
    uint32_t at = root;
    frames[root] = (ta_ir_wasm_frame){.cursor = ir->nodes[root].first};
    bool emitted = false;
    while (!body->writer.failed) {
        const ta_ir_node *node = &ir->nodes[at];
        ta_ir_wasm_frame *frame = &frames[at];
        if (frame->step == ta_ir_wasm_kinds[node->kind].step_count) {
            if (at == root) {
                emitted = true;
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
        if (!ta_ir_write_step(ir, body, (ta_ir_wasm_site){at, frame->step})) {
            ir->failed = true;
            break;
        }
        ++frame->step;
    }
    ir->arena->capacity = saved;
    return emitted;
}

bool ta_ir_select_continuation(ta_ir *ir, ta_body *body, ta_continuation_piece *piece)
{
    if (ir->failed || body->function == NULL || body->writer.failed) return false;
    uint32_t count = piece->plan.count;
    if ((uint64_t)count * sizeof *piece->selected > SIZE_MAX) return ir->failed = ir->exhausted = true, false;
    piece->selected = count == 0 ? NULL :
        ta_allocate(body->program->scratch, (size_t)count * sizeof *piece->selected, _Alignof(ta_bytes));
    if (count != 0 && piece->selected == NULL) return ir->failed = ir->exhausted = true, false;
    ta_buffer *output = body->writer.output;
    if (body->function->code.data == NULL) body->function->code.data = output->data + output->length;
    for (uint32_t at = 0; at < count; ++at) {
        const ta_continuation_step *operation = &piece->plan.steps[at];
        piece->selected[at] = (ta_bytes){0};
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
        size_t start = output->length;
        /* Some recipes (indirect calls and unreachable) have no explicit mark action. Their
         * selected leaf is still a source site when the machine node carries one. */
        if (node->site != 0 && !ta_mark_token(body, node->site - 1u))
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
            if (!ta_ir_write_step(ir, body, (ta_ir_wasm_site){operation->node, step}))
                return ir->failed = true, false;
        }
        if (body->writer.failed) return ir->failed = true, false;
        if (output->length == start) return ir->failed = true, false;
        piece->selected[at] = (ta_bytes){output->data + start, output->length - start};
    }
    return true;
}

bool ta_wasm_body_finish(ta_body *body)
{
    ta_write_byte(&body->writer, TA_OP_END);
    body->function->code.length = body->writer.output->length -
        (size_t)(body->function->code.data - body->writer.output->data);
    return ta_body_written(body);
}

/* Imports precede definitions in WebAssembly; only this target patches call byte operands. */
bool ta_wasm_link(ta_program *program)
{
    if (program->function_count + program->intrinsic_count >= (1u << 14)) return false;
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        uint32_t target = call->function;
        if (target == TA_CALL_DISPATCH && !program->table_count && !program->regex_objects) {
            target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
        } else {
            if (target == TA_CALL_DISPATCH) target = program->dispatch;
            else if (target == UINT32_MAX) target = program->construct;
            target += program->intrinsic_count;
        }
        call->operand[0] = (uint8_t)((target & 127) | 128);
        call->operand[1] = (uint8_t)(target >> 7);
    }
    return true;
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
    *site = (ta_position_site){program->positions, output->data + output->length, place->source_index, offset};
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
bool ta_definition_call(ta_body *body, uint32_t function)
{
    /* The kernel proof checks the surviving call list after inlining. */
    ta_call_site *call = ta_allocate(body->program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) return false;
    ta_write_byte(&body->writer, TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    *call = (ta_call_site){body->program->calls, output->data + output->length, function};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
    return true;
}

/* The unsigned LEB128 at code[*at], moved past; a signed one is skipped the same way. */
static uint32_t ta_code_unsigned(ta_bytes code, size_t *at)
{
    uint32_t value = 0;
    for (unsigned shift = 0; *at < code.length; shift += 7) {
        uint8_t byte = code.data[(*at)++];
        if (shift < 32) value |= (uint32_t)(byte & 127) << shift;
        if (!(byte & 128)) break;
    }
    return value;
}

/* Source positions name instruction ordinals, not byte offsets. */
size_t ta_wasm_instruction_end(ta_bytes code, size_t at)
{
    uint8_t opcode = code.data[at++];
    switch (ta_instructions[opcode].operand) {
        case TA_INDEX: case TA_SIGNED: case TA_SIGNED64: ta_code_unsigned(code, &at); break;
        case TA_INDIRECT: case TA_MEMORY:
            ta_code_unsigned(code, &at);
            ta_code_unsigned(code, &at);
            break;
        case TA_SINGLE: at += 4; break;
        case TA_DOUBLE: at += 8; break;
        case TA_BLOCK: at += 1; break;
        case TA_LABELS: {
            uint32_t count = ta_code_unsigned(code, &at);
            for (uint64_t label = 0; label <= count && at < code.length; ++label) ta_code_unsigned(code, &at);
            break;
        }
        case TA_HANDLERS: {
            at += 1;
            uint32_t count = ta_code_unsigned(code, &at);
            for (uint32_t handler = 0; handler < count && at < code.length; ++handler) {
                uint8_t kind = code.data[at++];
                if (kind < 2) ta_code_unsigned(code, &at); /* catch and catch_ref name a tag */
                ta_code_unsigned(code, &at);
            }
            break;
        }
        default: break;
    }
    return at;
}
