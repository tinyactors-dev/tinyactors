/* Code the compiler writes outside the IR: instructions and constants, intrinsic and definition calls,
 * throw sites, emission marks, labels, generic entries and frames, and parameter facts. */
#include "compiler-internal.h"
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

/* The instruction emitted next is a throw site, at byte offset of the body's source. A site at the
 * same byte as the one before says nothing new and is not kept. */
void ta_mark_token(ta_body *body, uint32_t offset)
{
    const ta_place *place = body->place;
    if (place == NULL || body->library || body->writer.failed) return;
    ta_program *program = body->program;
    ta_buffer *output = body->writer.output;
    const ta_position_site *last = program->positions;
    /* The first site at an instruction stands: a call's callee, marked before its operands. */
    if (last != NULL && ((last->source == place->source_index && last->offset == offset) ||
                         last->at == output->data + output->length)) return;
    ta_position_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_position_site));
    if (site == NULL) {
        body->writer.failed = true;
        return;
    }
    *site = (ta_position_site){program->positions, output->data + output->length, place->source_index, offset};
    program->positions = site;
}

/* The call of an intrinsic, its import slot given at its first use; no throw-site mark. */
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

void ta_call_intrinsic(ta_body *body, uint32_t intrinsic)
{
    ta_intrinsic_call(body, intrinsic);
}

/* WASM numbers imports before definitions. Reserve two LEB bytes for a
 * direct call so discovering a later import never moves instruction spans.
 * No throw-site mark. */
void ta_definition_call(ta_body *body, uint32_t function)
{
    /* The kernel proof checks the surviving call list after inlining. */
    ta_call_site *call = ta_allocate(body->program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) {
        body->writer.failed = true;
        return;
    }
    ta_write_byte(&body->writer, TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    *call = (ta_call_site){body->program->calls, output->data + output->length, function};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
}

void ta_call_definition(ta_body *body, uint32_t function)
{
    ta_definition_call(body, function);
}

void ta_load(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, 0); /* alignment hint */
    ta_write_byte(writer, 0); /* static offset */
}

void ta_box_value(ta_body *body, uint8_t type)
{
    if (type == TA_DYNAMIC) return;
    if (type == TA_NUMBER) {
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMBER);
        return;
    }
    ta_writer *writer = &body->writer;
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(type));
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_OR);
}

ta_emission_mark ta_mark_emission(const ta_body *body)
{
    const ta_program *program = body->program;
    ta_emission_mark mark = {
        .arena_used = program->scratch->used, .code_length = program->code.length, .data_length = program->data.length,
        .calls = program->calls, .positions = program->positions, .intrinsic_count = program->intrinsic_count, .layouts = program->layouts,
        .argument_slot_count = body->argument_slot_count,
        .live_temporary_count = body->live_temporary_count,
        .local_count = body->function->local_count,
        .temporary_slots = {body->temporary_slots[0], body->temporary_slots[1], body->temporary_slots[2], body->temporary_slots[3]},
        .input_memory = program->input_memory, .export_memory = program->export_memory,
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
        for (size_t i = 0; i < 256; ++i)
            if (program->literal_offsets[i] > mark->data_length) program->literal_offsets[i] = 0;
        program->data.length = mark->data_length;
    }
    program->calls = mark->calls;
    program->positions = mark->positions;
    program->input_memory = mark->input_memory;
    program->export_memory = mark->export_memory;
ta_release_temporaries(body, mark->live_temporary_count);
for (uint32_t slot = body->function->parameter_count + mark->local_count;
     slot < body->function->parameter_count + body->function->local_count; ++slot) body->free_locals[slot] = false;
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

void ta_emit_type_name(ta_writer *writer, unsigned name)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, TA_NAME_REFERENCE + (int32_t)name);
}

/* Await (27.7.5.3) of the boxed value on the stack, for a statement of an async body (for await):
 * the generator's yield, resumed with the fulfilled value or thrown into with the reason; the
 * driver never resumes an await with return. */
void ta_await_value(ta_body *body)
{
    ta_writer *w = &body->writer;
    uint32_t self = body->generator - 1, value = self + 1;
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    ta_index_instruction(w, TA_OP_LOCAL_GET, self);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_YIELD);
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
    ta_integer(w, TA_TINYSCRIPT_THROW);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    body->program->exception_tag = true;
    ta_index_instruction(w, TA_OP_THROW, 0);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
}

void ta_number_constant(ta_writer *writer, double value)
{
    ta_write_byte(writer, TA_OP_F64_CONST);
    ta_write_double(writer, value);
}


bool ta_bitwise_operator(uint8_t opcode)
{
    return opcode >= TA_OP_I32_AND && opcode <= TA_OP_I32_SHR_U;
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


bool ta_throw_error(ta_emitter at, uint32_t kind, ta_bytes message)
{
    ta_body *body = at.body;
    ta_integer(&body->writer, kind);
    if (!ta_emit_string(at, (ta_literal){.kind = TA_WORD, .text = message})) return false;
    ta_box_value(body, TA_STRING);
    ta_box_value(body, TA_VOID);
    ta_call_intrinsic(body, TA_INTRINSIC_ERROR_NEW);
    ta_box_value(body, TA_RECORD);
    body->program->exception_tag = true;
    ta_index_instruction(&body->writer, TA_OP_THROW, 0);
    return true;
}

/* Generic entries share a WASM signature. Arguments live in the WASM frame,
 * so selecting a callback at runtime requires no heap argument array. */
ta_function *ta_generic_entry(ta_program *program, uint32_t parameters)
{
    if (!ta_reserve_functions(program, program->function_count + 1)) return NULL;
    ta_function *fn = &program->functions[program->function_count++];
    fn->parameter_count = parameters;
    for (uint32_t i = 0; i + 1 < parameters; ++i) fn->parameter_types[i] = TA_DYNAMIC;
    fn->parameter_types[parameters - 1] = TA_BOOLEAN; /* WASM i32 argc */
    fn->result_type = TA_DYNAMIC;
    return fn;
}

/* Preserve observable source facts after compiling the generic frame, whose
 * WASM signature includes the receiver, callee and actual argument count. */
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

void ta_release_temporaries(ta_body *body, uint32_t count)
{
    uint32_t top = body->function->parameter_count + body->function->local_count;
    while (body->live_temporary_count > count) {
        uint16_t slot = body->live_temporaries[--body->live_temporary_count];
        if (slot < top) body->free_locals[slot] = true;
    }
}


/* A generator's body completes with the value on the stack (27.5.3.2): generator_return gives the
 * caller of next { value, done: true }, or gives the embedder's body the value to return. */
void ta_generator_completion(ta_body *body)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->generator);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->generator - 1);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->generator);
    ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_RETURN);
}

void ta_empty_block(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, TA_VOID);
}

void ta_open_label(ta_body *body, uint8_t opcode)
{
    ta_empty_block(&body->writer, opcode);
    ++body->labels;
}

void ta_close_label(ta_body *body)
{
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
}


void ta_dynamic_constant(ta_writer *writer, uint8_t kind)
{
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(kind));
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
