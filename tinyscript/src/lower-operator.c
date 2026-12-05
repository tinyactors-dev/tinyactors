/* Lowering of operators: binary and logical operators, conversions and boxing, emission marks,
 * operator reduction. */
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

/* The instruction emitted next is a throw site, which runs at the given token of the reader's
 * source. A site at the same token as the one before says nothing new and is not kept. */
void ta_mark_token(ta_body *body, uint32_t token)
{
    const ta_reader *reader = body->reader;
    if (reader == NULL || token >= reader->source->count || body->library || body->writer.failed) return;
    ta_program *program = body->program;
    uint32_t offset = reader->source->tokens[token].offset;
    ta_buffer *output = body->writer.output;
    const ta_position_site *last = program->positions;
    /* The first site at an instruction stands: a call's callee, marked before its operands. */
    if (last != NULL && ((last->source == reader->source_index && last->offset == offset) ||
                         last->at == output->data + output->length)) return;
    ta_position_site *site = ta_allocate(program->scratch, sizeof *site, _Alignof(ta_position_site));
    if (site == NULL) {
        body->writer.failed = true;
        return;
    }
    *site = (ta_position_site){program->positions, output->data + output->length, reader->source_index, offset};
    program->positions = site;
}

/* A throw site at the token the reader last took. */
static void ta_mark_position(ta_body *body)
{
    if (body->reader != NULL && body->reader->position != 0) ta_mark_token(body, body->reader->position - 1);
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
    ta_mark_position(body);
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
    ta_mark_position(body);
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

bool ta_truth(ta_reader *reader, ta_body *body, uint8_t input)
{
    switch (input) {
        case TA_DYNAMIC: ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH); return true;
        case TA_FUNCTION: case TA_NATIVE: case TA_RECORD: case TA_NULL: case TA_BOOLEAN: case TA_SYMBOL: case TA_WEAK_REF: case TA_WEAK_SET: case TA_WEAK_MAP: case TA_SET: case TA_MAP: case TA_ARRAY: case TA_ITERATOR: return true; /* Collection handles are nonzero. */
        case TA_STRING:
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
            return true;
        case TA_VOID:
            ta_write_byte(&body->writer, TA_OP_I32_CONST);
            ta_write_signed(&body->writer, 0);
            return true;
        case TA_BIGINT:
            ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_NONZERO);
            return true;
        case TA_NUMBER:
            /* abs(x) > 0 handles NaN and both signed zeros with one evaluation. */
            ta_write_byte(&body->writer, TA_OP_F64_ABS);
            ta_write_byte(&body->writer, TA_OP_F64_CONST);
            ta_write_double(&body->writer, 0);
            ta_write_byte(&body->writer, TA_OP_F64_GT);
            return true;
        default: return ta_error(reader, "unsupported condition type");
    }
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

