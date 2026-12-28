/* Selected-target pipeline, emission transactions, generic entries and frame facts. */
#include "ir.h"

/* Linking and compaction both use the operand width reserved by instruction selection. */
void ta_patch_call(ta_program *program, ta_call_site *call, uint32_t target)
{
    call->resolved = target;
    if (program->target == TA_TINYSCRIPT_TARGET_WASM) {
        /* Linking limits targets to 14 bits. Compaction can only shrink them. */
        if (call->width == 1) call->operand[0] = (uint8_t)target;
        else {
            call->operand[0] = (uint8_t)((target & 127u) | 128u);
            call->operand[1] = (uint8_t)(target >> 7);
        }
    } else {
        uint8_t *slot = (uint8_t *)program->functions[call->owner].bc_code.data + call->op_offset;
        slot[0] = (uint8_t)(target & 0xffu);
        slot[1] = (uint8_t)(target >> 8);
    }
}

static bool ta_body_registers(const ta_body *body)
{
    return body->program->target == TA_TINYSCRIPT_TARGET_DEFAULT ||
        body->program->target == TA_TINYSCRIPT_TARGET_BYTECODE;
}

bool ta_body_series_begin(ta_body *body, ta_arena *arena)
{
    return !ta_body_registers(body) || ta_bc_series_open(body, arena);
}

/* Called after preparation, before instruction selection, while the whole machine tree exists.
 * Module pieces and generated adapters have no ir->function and keep the conservative layout. */
static ta_frame_live *ta_wasm_frame_reserve(ta_ir *ir, ta_body *body)
{
    ta_function *function = body->function;
    if (ir->function != function || function == NULL || function->code.data != NULL) return NULL;
    uint32_t count = function->parameter_count + function->local_count;
    if (count > TA_MAX_LOCALS) return NULL;
    ta_arena *arena = body->program->scratch;
    size_t mark = arena->used;
    ta_frame_live *live = ta_allocate(arena, sizeof *live + count, _Alignof(ta_frame_live));
    if (live != NULL) {
        ta_zero(live, sizeof *live + count);
        live->count = count;
        return live;
    }
    arena->used = mark;
    return NULL;
}

static bool ta_wasm_body_suspends(const ta_body *body)
{
    const ta_program *program = body->program;
    const ta_function *module_body = program->module_body ? &program->functions[program->module_body - 1u] : NULL;
    return body->function != NULL && ta_function_suspends(body->function, module_body);
}

static bool ta_wasm_continuation(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    ta_emission_mark mark = ta_mark_emission(body);
    ta_frame_live *live = ta_wasm_frame_reserve(ir, body);
    ta_continuation_piece *piece = ta_allocate(body->program->scratch, sizeof *piece, _Alignof(ta_continuation_piece));
    if (piece == NULL) ir->failed = ir->exhausted = true;
    if (piece != NULL) {
        *piece = (ta_continuation_piece){.previous = body->pieces};
        ta_ir_continuation_outputs outputs = {.plan = &piece->plan, .live = live};
        if (!ta_ir_continuations(ir, root, &outputs)) {
            /* Preparation has already verified the tree. A mandatory plan without workspace
             * refuses compilation as a limit, never a fallback to encoded control flow. */
            ir->exhausted = true;
        } else {
            uint32_t count = piece->plan.count;
            piece->selected = count == 0 ? NULL : ta_allocate(body->program->scratch,
                (size_t)count * sizeof *piece->selected, _Alignof(ta_continuation_selection));
            if (count != 0 && piece->selected == NULL) {
                ir->failed = ir->exhausted = true;
                ta_restore_emission(body, &mark);
                return false;
            }
            for (uint32_t index = 0; index < count; ++index)
                piece->selected[index] = (ta_continuation_selection){0};
            body->pieces = piece;
            if (!ta_ir_emit(ir, body, root)) {
                ta_restore_emission(body, &mark);
                return false;
            }
            live = outputs.live;
            body->frame_live = live;
            if (live != NULL) {
                live->previous = body->program->frame_liveness;
                live->pieces = piece;
                live->code.data = body->function->code.data;
                live->code.length = body->writer.output->length -
                    (size_t)(live->code.data - body->writer.output->data) + 1;
            }
            return true;
        }
    }
    ir->failed = true;
    if (body->writer.failed) body->program->output_full = true;
    ta_restore_emission(body, &mark);
    return false;
}

bool ta_ir_emit_code(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (!ta_body_registers(body)) {
        bool emitted = ta_wasm_body_suspends(body) ? ta_wasm_continuation(ir, body, root) : ta_ir_emit(ir, body, root);
        if (!emitted) return false;
    } else if (!ta_ir_emit_bc(ir, body, root)) {
        if (body->place && body->place->compilation->status == TA_TINYSCRIPT_OK)
            ta_fail(body->place->compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"function exceeds the register bytecode frame limit",
                    body->place->source_index, body->place->offset, {0}});
        return false;
    }
    /* Each successful piece contributes its prepared symbolic facts to this physical owner.
     * A later retry restores the owner's bits with the rest of the emission mark. */
    body->function->code_needs |= ir->code_needs;
    return true;
}

bool ta_body_finish(ta_body *body)
{
    if (body->bc_series != NULL && !ta_bc_series_close(body)) return false;
    if (!ta_body_registers(body)) {
        if (!ta_wasm_body_suspends(body)) return ta_wasm_body_finish(body);
        if (body->pieces == NULL) return false;
        ta_emission_mark mark = ta_mark_emission(body);
        if (!ta_wasm_body_finish(body)) {
            ta_restore_emission(body, &mark);
            return false;
        }
        const ta_frame_live *pending = body->frame_live;
        uint32_t count = UINT32_MAX;
        if (pending != NULL && body->pieces->previous == NULL &&
            pending->code.data == body->function->code.data && pending->code.length == body->function->code.length &&
            pending->count == body->function->parameter_count + body->function->local_count)
            count = pending->count;
        const ta_frame_live *live = pending;
        /* A mark can retain pending: publish it without mutation, so restoring that mark keeps
         * the same facts. Changed facts or an intervening completed body require a fresh record. */
        if (count == UINT32_MAX || pending->previous != body->program->frame_liveness || pending->pieces != body->pieces) {
            size_t bytes = count == UINT32_MAX ? 0 : count;
            ta_frame_live *fresh = ta_allocate(body->program->scratch, sizeof *fresh + bytes, _Alignof(ta_frame_live));
            if (fresh == NULL) {
                ta_restore_emission(body, &mark);
                if (body->place != NULL && body->place->compilation != NULL)
                    ta_fail(body->place->compilation, TA_TINYSCRIPT_LIMIT,
                        (ta_tinyscript_diagnostic){"continuation workspace exhausted",
                            body->place->source_index, body->place->offset, {0}});
                return false;
            }
            *fresh = (ta_frame_live){.previous = body->program->frame_liveness,
                .code = body->function->code, .pieces = body->pieces, .count = count};
            if (bytes != 0) {
                ta_copy(fresh->locals, pending->locals, bytes);
                fresh->intervals = pending->intervals;
            }
            live = fresh;
        }
        body->program->frame_liveness = live;
        body->frame_live = NULL;
        body->pieces = NULL;
        return true;
    }
    return ta_body_written(body);
}

bool ta_function_written(const ta_function *function)
{
    return function->code.data != NULL || function->bc_code.data != NULL;
}

bool ta_body_written(ta_body *body)
{
    if (body->writer.failed) body->program->output_full = true;
    return !body->writer.failed;
}

ta_emission_mark ta_mark_emission(const ta_body *body)
{
    const ta_program *program = body->program;
    ta_emission_mark mark = {
        .arena_used = program->scratch->used, .code_length = program->code.length, .data_length = program->data.length,
        .calls = program->calls, .positions = program->positions,
        .bc_positions = program->bc_positions,
        .value_uses = program->value_uses, .value_uses_full = program->value_uses_full,
        .code = body->function->code, .bc_code = body->function->bc_code,
        .frame_live = body->frame_live, .pieces = body->pieces, .frame_liveness = program->frame_liveness,
        .wasm_ordinal = body->wasm_ordinal,
        .roots = body->roots, .root_bodies = program->root_bodies,
        .wasm_undefined_global = program->wasm_undefined_global,
        .intrinsic_count = program->intrinsic_count, .code_needs = body->function->code_needs, .layouts = program->layouts,
        .argument_slot_count = body->argument_slot_count,
        .local_count = body->function->local_count,
        .temporary_slots = {body->temporary_slots[0], body->temporary_slots[1], body->temporary_slots[2], body->temporary_slots[3]},
        .input_memory = program->input_memory, .export_memory = program->export_memory,
        .effectful = body->effectful,
    };
    return mark;
}

void ta_restore_emission(ta_body *body, const ta_emission_mark *mark)
{
    ta_program *program = body->program;
    while (program->intrinsic_count > mark->intrinsic_count) {
        uint16_t intrinsic = program->intrinsics[--program->intrinsic_count];
        program->intrinsic_slots[intrinsic] = 0;
    }
    program->code.length = mark->code_length;
    if (program->data.length != mark->data_length) {
        ta_drop_literals_after(program, mark->data_length);
        program->data.length = mark->data_length;
    }
    program->calls = mark->calls;
    program->positions = mark->positions;
    program->bc_positions = mark->bc_positions;
    program->value_uses = mark->value_uses;
    program->value_uses_full = mark->value_uses_full;
    body->function->code_needs = mark->code_needs;
    body->function->code = mark->code;
    body->function->bc_code = mark->bc_code;
    body->frame_live = mark->frame_live;
    body->pieces = mark->pieces;
    body->wasm_ordinal = mark->wasm_ordinal;
    program->frame_liveness = mark->frame_liveness;
    body->roots = mark->roots;
    program->root_bodies = mark->root_bodies;
    program->wasm_undefined_global = mark->wasm_undefined_global;
    program->input_memory = mark->input_memory;
    program->export_memory = mark->export_memory;
    if (!ta_body_registers(body) && ta_wasm_body_suspends(body)) body->effectful = mark->effectful;
    body->function->local_count = mark->local_count;
    /* A block of local types taken after the mark goes with the arena's part the mark gives back. */
    if ((uintptr_t)body->function->more_local_types >= (uintptr_t)(program->scratch->data + mark->arena_used))
        body->function->more_local_types = NULL;
    ta_copy(body->temporary_slots, mark->temporary_slots, sizeof body->temporary_slots);
    body->argument_slot_count = mark->argument_slot_count;
    while (program->layouts != mark->layouts) {
        const ta_image_layout *retired = program->layouts;
        program->layout_buckets[retired->hash % 64] = retired->bucket_next;
        program->layouts = retired->previous;
    }
    program->scratch->used = mark->arena_used;
}


bool ta_bitwise_operator(uint8_t opcode)
{
    return opcode >= TA_IR_OP_I32_AND && opcode <= TA_IR_OP_I32_SHR_U;
}


bool ta_logical_opcode(uint8_t opcode)
{
    return opcode == TA_ASSIGN_NULLISH || opcode == TA_ASSIGN_OR || opcode == TA_ASSIGN_AND;
}

/* One-based: the function that runs the statements of every module's top level, the start or, with
 * a top-level await, the async body the start calls (d-tla-settle); 0 without modules. */
uint32_t ta_module_steps(const ta_program *program)
{
    return program->module_body ? program->module_body : program->start_function;
}

/* Generic entries share a call signature. Arguments live in the call frame,
 * so selecting a callback at runtime requires no heap argument array. */
ta_function *ta_generic_entry(ta_program *program, uint32_t parameters)
{
    if (!ta_reserve_functions(program, program->function_count + 1)) return NULL;
    ta_function *fn = &program->functions[program->function_count++];
    fn->parameter_count = parameters;
    for (uint32_t i = 0; i + 1 < parameters; ++i) fn->parameter_types[i] = TA_DYNAMIC;
    fn->parameter_types[parameters - 1] = TA_BOOLEAN; /* Unboxed argument count. */
    fn->result_type = TA_DYNAMIC;
    return fn;
}

/* Preserve observable source facts after compiling the generic frame, whose
 * signature includes the receiver, callee and actual argument count. */
bool ta_describe_callable(ta_emitter at, const ta_function *source, ta_function *entry)
{
    entry->callable_kind = source->async_generator ? TA_JS_ASYNC_GENERATOR : source->async ? TA_JS_ASYNC : source->generator ? TA_JS_GENERATOR : source->callable_kind ? source->callable_kind : TA_JS_CONSTRUCTOR;
    entry->source_arity = (uint8_t)ta_parameter_length(source);
    entry->argument_reach = source->names_arguments || source->rest_parameter || source->parameter_count > TA_SOURCE_PARAMETERS ? 0 :
        (uint8_t)(source->parameter_count + 1);
    entry->text_start = source->text_start;
    entry->text_end = source->text_end;
    ta_literal name = {.kind = TA_WORD, .text = source->name};
    if (!name.text.length && source->inferred_name.text.length) name = source->inferred_name;
    return ta_intern_string(at, (ta_string_request){.literal = name}, &entry->name_offset);
}

bool ta_append_local_type(ta_arena *arena, ta_function *fn, uint8_t type)
{
    uint32_t index = fn->local_count;
    if (fn->parameter_count + index >= TA_MAX_LOCALS) return fn->frame_full = true, false;
    if (index < TA_INLINE_LOCAL_TYPES) {
        fn->local_types[index] = type;
    } else {
        if (fn->more_local_types == NULL)
            fn->more_local_types = ta_allocate(arena, TA_MAX_LOCALS - TA_INLINE_LOCAL_TYPES, 1);
        if (fn->more_local_types == NULL) return false;
        fn->more_local_types[index - TA_INLINE_LOCAL_TYPES] = type;
    }
    ++fn->local_count;
    return true;
}

uint8_t ta_local_type(const ta_function *fn, uint32_t index)
{
    return index < TA_INLINE_LOCAL_TYPES ? fn->local_types[index] : fn->more_local_types[index - TA_INLINE_LOCAL_TYPES];
}

uint32_t ta_frame_local(ta_arena *arena, ta_function *fn, uint8_t type)
{
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (!ta_append_local_type(arena, fn, type)) return UINT32_MAX;
    return slot;
}


/* Whether every parameter is a plain name, so a call may pass them directly. */
bool ta_plain_parameters(const ta_function *function)
{
    return !function->parameter_forms && !function->rest_parameter && !function->names_arguments;
}

/* The function's length: the parameters before the first initializer or rest. */
uint32_t ta_parameter_length(const ta_function *function)
{
    for (uint32_t i = 0; i < function->parameter_count; ++i)
        if (function->rest_parameter == i + 1 || (function->parameter_forms && function->parameter_forms[i].initializer)) return i;
    return function->parameter_count;
}
