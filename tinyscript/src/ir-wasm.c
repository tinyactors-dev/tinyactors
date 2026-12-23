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
        case TA_IR_STEP_CALL_INTRINSIC:
            ta_intrinsic_call(body, node->index);
            return true;
        case TA_IR_STEP_CALL_DEFINITION:
            if (!ta_definition_call(body, node->index)) return ir->exhausted = true, false;
            return true;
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
                for (uint32_t lane = carried; lane < body->program->arity; ++lane) {
                    ta_write_byte(writer, TA_OP_I64_CONST);
                    ta_write_signed64(writer, ta_tag_prefix(TA_VOID));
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
    const ta_root_value *base;
    bool outer_loop;
    bool unreachable, landing;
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
    *retained = site;
    selector->selection.sites = retained;
    ++selector->selection.site_count;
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
                .pending = reachable ? selector->selection.values : NULL, .at = frame->operation,
                .resolved = node->kind == TA_IR_CALL_DEFINITION ? &selector->body->program->calls->resolved : NULL,
                .ordinal = selector->selection.call_count++,
                .runtime = node->kind != TA_IR_CALL_DEFINITION, .reachable = reachable};
            selector->selection.calls = call;
        }
    }
    if (node->kind == TA_IR_LOCAL_GET)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .index = node->index,
            .kind = TA_ROOT_READ_LOCAL, .lane = ta_ir_wasm(node->type), .loop = selector->loop});
    if ((node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) && reachable)
        ta_root_record(selector, (ta_root_site){.at = after, .index = node->index,
            .kind = TA_ROOT_WRITE_LOCAL, .lane = ta_ir_wasm(node->variable)});
    if (node->kind == TA_IR_GLOBAL_GET || node->kind == TA_IR_GLOBAL_SET)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .length = (size_t)(after - frame->operation),
            .index = node->index, .kind = node->kind == TA_IR_GLOBAL_GET ? TA_ROOT_READ_GLOBAL : TA_ROOT_WRITE_GLOBAL,
            .lane = ta_ir_wasm(node->kind == TA_IR_GLOBAL_GET ? node->type : node->variable)});
    if (node->kind == TA_IR_RETURN)
        ta_root_record(selector, (ta_root_site){.at = frame->operation, .kind = TA_ROOT_LEAVE});
    if (node->type == TA_IR_NEVER) {
        selector->selection.values = selector->block == 0 ? NULL : selector->frames[selector->block].base;
        selector->selection.unreachable = true;
    } else ta_root_push(selector, node->type);
}

bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    if (body->function != NULL && body->function->code.data == NULL)
        body->function->code.data = body->writer.output->data + body->writer.output->length;
    size_t saved = ir->arena->capacity;
    ta_ir_wasm_frame *frames = ta_take_top(ir->arena, (size_t)ir->count * sizeof *frames);
    if (frames == NULL) return ir->failed = ir->exhausted = true, false;
    uint32_t at = root;
    frames[root] = (ta_ir_wasm_frame){.cursor = ir->nodes[root].first};
    ta_root_selector selector = {.ir = ir, .body = body, .frames = frames};
    if (body->roots != NULL) selector.selection = *body->roots;
    bool emitted = false;
    while (!body->writer.failed && !ir->failed) {
        const ta_ir_node *node = &ir->nodes[at];
        ta_ir_wasm_frame *frame = &frames[at];
        if (frame->step == ta_ir_wasm_kinds[node->kind].step_count) {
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
        ta_ir_wasm_site site = {at, frame->step};
        if (body->function != NULL) ta_root_select_step(&selector, site);
        if (!ta_ir_write_step(ir, body, site)) {
            ir->failed = true;
            break;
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
            if (!ta_ir_write_step(ir, body, (ta_ir_wasm_site){operation->node, step}))
                return ir->failed = true, false;
        }
        if (body->writer.failed) return ir->failed = true, false;
        if (output->length == start) return ir->failed = true, false;
        piece->selected[at] = (ta_bytes){output->data + start, output->length - start};
        ++body->wasm_ordinal; /* One selected leaf, not its plan index or encoded opcodes. */
    }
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
            .selection = *body->roots, .owner = owner};
        body->program->root_bodies = roots;
        body->roots = NULL;
    }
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
        call->resolved = target;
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
bool ta_definition_call(ta_body *body, uint32_t function)
{
    /* The kernel proof checks the surviving call list after inlining. */
    ta_call_site *call = ta_allocate(body->program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) return false;
    ta_write_byte(&body->writer, TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    *call = (ta_call_site){.previous = body->program->calls, .operand = output->data + output->length,
        .function = function, .resolved = UINT32_MAX};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
    return true;
}
