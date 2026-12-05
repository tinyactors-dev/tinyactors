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

/* Internal operator marker. WASM has no floating-point remainder instruction. */
enum { TA_INSTANCEOF = 0xf9, TA_ABSTRACT_EQ = 0xfc, TA_ABSTRACT_NE = 0xfd, TA_IN_ARRAY = 0xfe };

bool ta_binary(ta_token token, ta_operator *operator)
{
    static const struct { const char *text; uint8_t opcode; uint8_t precedence; } choices[] = {
        {"**", TA_NUMERIC_POWER, 11}, {"*", TA_OP_F64_MUL, 10}, {"/", TA_OP_F64_DIV, 10}, {"%", TA_NUMERIC_REMAINDER, 10},
        {"+", TA_OP_F64_ADD, 9}, {"-", TA_OP_F64_SUB, 9},
        {"<", TA_OP_F64_LT, 7}, {"<=", TA_OP_F64_LE, 7},
        {">", TA_OP_F64_GT, 7}, {">=", TA_OP_F64_GE, 7},
        {"in", TA_IN_ARRAY, 7}, {"instanceof", TA_INSTANCEOF, 7}, {"==", TA_ABSTRACT_EQ, 6}, {"!=", TA_ABSTRACT_NE, 6}, {"===", TA_OP_F64_EQ, 6}, {"!==", TA_OP_F64_NE, 6},
        {"&", TA_OP_I32_AND, 5}, {"^", TA_OP_I32_XOR, 4}, {"|", TA_OP_I32_OR, 3},
        {"<<", TA_OP_I32_SHL, 8}, {">>", TA_OP_I32_SHR_S, 8}, {">>>", TA_OP_I32_SHR_U, 8},
    };
    if (ta_is(token, "??")) {
        *operator = (ta_operator){.kind = TA_NULLISH, .precedence = 1};
        return true;
    }
    if (ta_is(token, "&&") || ta_is(token, "||")) {
        bool both = ta_is(token, "&&");
        *operator = (ta_operator){.kind = TA_SHORT_CIRCUIT, .opcode = both ? 0 : 1,
                                  .precedence = both ? 2 : 1};
        return true;
    }
    for (size_t index = 0; index < sizeof choices / sizeof choices[0]; ++index) {
        if (!ta_is(token, choices[index].text)) continue;
        *operator = (ta_operator){.kind = TA_BINARY, .opcode = choices[index].opcode,
                                  .precedence = choices[index].precedence};
        return true;
    }
    return false;
}

uint8_t ta_bigint_operation_code(ta_body *body, uint8_t opcode)
{
    ta_writer *writer = &body->writer;
    switch (opcode) {
        case TA_OP_F64_ADD: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_ADD); return TA_BIGINT;
        case TA_OP_F64_SUB: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_SUBTRACT); return TA_BIGINT;
        case TA_OP_F64_MUL: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_MULTIPLY); return TA_BIGINT;
        case TA_OP_F64_DIV: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_DIVIDE); return TA_BIGINT;
        case TA_NUMERIC_REMAINDER: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_REMAINDER); return TA_BIGINT;
        case TA_NUMERIC_POWER: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_POWER); return TA_BIGINT;
        case TA_OP_F64_NEG: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_NEGATE); return TA_BIGINT;
        default: break;
    }
    static const uint8_t comparison[] = {
        TA_OP_I32_EQ, TA_OP_I32_NE, TA_OP_I32_LT_S, TA_OP_I32_GT_S, TA_OP_I32_LE_S, TA_OP_I32_GE_S,
    };
    if (opcode < TA_OP_F64_EQ || opcode > TA_OP_F64_GE) return 0;
    ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_COMPARE);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, 0);
    ta_write_byte(writer, comparison[opcode - TA_OP_F64_EQ]);
    return TA_BOOLEAN;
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

/* Move a just-emitted conversion back to its operand, along with any
 * relocations in the code that follows. All existing calls precede end. */
bool ta_insert_conversion(ta_body *body, size_t position, size_t end)
{
    ta_buffer *code = body->writer.output;
    if (body->writer.failed) return false;
    size_t width = code->length - end;
    uint8_t conversion[16]; /* extend_u, const, signed LEB64, or */
    if (width > sizeof conversion || position > end) return false;
    ta_copy(conversion, code->data + end, width);
    for (size_t i = end; i > position; --i) code->data[i - 1 + width] = code->data[i - 1];
    ta_copy(code->data + position, conversion, width);
    for (ta_call_site *call = body->program->calls; call != NULL && call->operand >= code->data + position;
         call = call->previous) call->operand += width;
    /* The conversion's own sites go (it throws nothing a position helps with); the rest move. */
    ta_position_site **site = &body->program->positions;
    while (*site != NULL && (*site)->at >= code->data + end) *site = (*site)->previous;
    for (ta_position_site *moved = *site; moved != NULL && moved->at >= code->data + position; moved = moved->previous)
        moved->at += width;
    return true;
}

bool ta_box_prior_arm(ta_body *body, size_t position, uint8_t type)
{
    if (type == TA_DYNAMIC) return true;
    size_t end = body->writer.output->length;
    ta_box_value(body, type);
    return ta_insert_conversion(body, position, end);
}

bool ta_bitwise_operator(uint8_t opcode)
{
    return opcode >= TA_OP_I32_AND && opcode <= TA_OP_I32_SHR_U;
}

uint8_t ta_emit_bits(ta_body *body, uint8_t opcode, uint8_t left, uint8_t right, size_t right_start)
{
    bool unary = opcode == TA_BITWISE_NOT;
    if (left == TA_NUMBER && (unary || right == TA_NUMBER)) {
        size_t end = body->writer.output->length;
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
        if (!unary && !ta_insert_conversion(body, right_start, end)) return 0;
        if (unary) ta_integer(&body->writer, UINT32_MAX);
        else ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
        ta_write_byte(&body->writer, unary ? TA_OP_I32_XOR : opcode);
        ta_write_byte(&body->writer, opcode == TA_OP_I32_SHR_U ? TA_OP_F64_CONVERT_I32_U : TA_OP_F64_CONVERT_I32_S);
        return TA_NUMBER;
    }
    if (unary) {
        ta_box_value(body, left);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_BIT_NOT);
    } else {
        if (!ta_box_prior_arm(body, right_start, left)) return 0;
        ta_box_value(body, right);
        ta_integer(&body->writer, opcode);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
    }
    if (left == TA_BIGINT || (!unary && right == TA_BIGINT)) {
        ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        return TA_BIGINT;
    }
    if (left == TA_DYNAMIC || (!unary && right == TA_DYNAMIC)) return TA_DYNAMIC;
    ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
    return TA_NUMBER;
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

static void ta_logical_left(ta_body *body, const ta_operator *operator)
{
    uint8_t type = operator->value_type;
    if (type == TA_VOID) return;
    if (type == TA_BOOLEAN || type == TA_NULL) {
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, type == TA_NULL || operator->opcode == 0 ? 0 : 1);
    } else ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, operator->saved_slot);
}

uint32_t ta_scratch_slot(ta_body *body, uint8_t type)
{
    uint32_t *saved = &body->temporary_slots[type == TA_DYNAMIC ? 3 : type == TA_STRING ? 2 : type == TA_NUMBER ? 0 : 1];
    if (*saved == 0) {
        ta_function *function = body->function;
        uint32_t next = function->parameter_count + function->local_count;
        if (next >= TA_MAX_LOCALS) return UINT32_MAX;
        function->local_types[function->local_count++] = type;
        *saved = next + 1;
    }
    return *saved - 1;
}

bool ta_start_logical(ta_reader *reader, ta_body *body, ta_operator *operator)
{
    uint8_t type = operator->value_type;
    if (type == TA_SYMBOL || type == TA_BIGINT || type == TA_NUMBER || type == TA_STRING || ta_object_type(type) || type == TA_DYNAMIC) {
        operator->saved_slot = ta_scratch_slot(body, type);
        if (operator->saved_slot == UINT32_MAX) return ta_error(reader, "expression exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, operator->saved_slot);
    }
    if (!ta_truth(reader, body, type)) return false;
    ++body->labels;
    ta_write_byte(&body->writer, TA_OP_IF);
    operator->code_start = body->writer.output->length;
    ta_write_byte(&body->writer, ta_wasm_type(type));
    if (operator->opcode != 0) {
        ta_logical_left(body, operator);
        operator->branch_end = body->writer.output->length;
        ta_write_byte(&body->writer, TA_OP_ELSE);
    }
    return true;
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
        .undo_count = program->undo_count,
    };
    return mark;
}

/* Keep the tagged value in a reusable local while testing both nullish
 * tags. A taken arm restores it before any guest expressions can run. */
bool ta_nullish_condition(ta_reader *reader, ta_body *body, uint32_t *saved)
{
    *saved = ta_scratch_slot(body, TA_DYNAMIC);
    if (*saved == UINT32_MAX) return ta_error(reader, "nullish check exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, *saved);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, *saved);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NULL));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_I32_OR);
    return true;
}

bool ta_start_nullish(ta_reader *reader, ta_body *body, ta_operator *operator)
{
    if (operator->value_type == TA_DYNAMIC) {
        operator->code_start = body->writer.output->length;
        if (!ta_nullish_condition(reader, body, &operator->saved_slot)) return false;
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_write_byte(&body->writer, TA_I64);
        operator->branch_end = body->writer.output->length;
        ++body->labels;
        return true;
    }
    if (operator->value_type == TA_VOID) return true;
    if (operator->value_type == TA_NULL) {
        ta_write_byte(&body->writer, TA_OP_DROP);
        return true;
    }
    ta_program *program = body->program;
    size_t used = program->scratch->used;
    ta_emission_mark *mark = ta_allocate(program->scratch, sizeof *mark, _Alignof(ta_emission_mark));
    if (mark == NULL) return ta_error(reader, "fallback exceeds compilation workspace");
    *mark = ta_mark_emission(body);
    mark->arena_used = used;
    operator->fallback = mark;
    return true;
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
    while (program->undo_count > mark->undo_count) {
        ta_emission_undo undone = program->undo[--program->undo_count];
        if (undone.assumed) program->assumed_results[undone.index] = 0;
        else program->addressed[undone.index] = false;
    }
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

/* The hook is ordinary guest code: reentry, exceptions, and suspension
 * occur in a real WASM frame. Evaluate both operands and read the hook once. */
static bool ta_emit_instanceof(ta_reader *reader, ta_body *body)
{
    if (!ta_argument_locals(reader, body, 3)) return false;
    const uint16_t *slots = body->argument_slots;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_call_intrinsic(body, TA_INTRINSIC_INSTANCE_METHOD);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, slots[2]);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_BOOLEAN);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_call_intrinsic(body, TA_INTRINSIC_ORDINARY_INSTANCE);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    for (uint32_t i = 1; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, 1);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_write_byte(&body->writer, TA_OP_END);
    return !body->writer.failed;
}

/* Use the original Reflect method identity. Guest getters/setters therefore
 * use ordinary suspendable guest frames and receive the actual this value. */
bool ta_super_reflect(ta_reader *r, ta_body *body, bool write, bool keep_reference)
{
    uint32_t count = write ? 4u : 3u;
    if (!ta_argument_locals(r, body, count)) return false;
    const uint16_t *slots = body->argument_slots;
    for (uint32_t i = count; i; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    if (keep_reference) for (uint32_t i = 0; i < 3; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[i]);
    if (write) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_box_value(body, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NATIVE) | (write ? TA_NATIVE_STATIC_REFLECT_SET : TA_NATIVE_STATIC_REFLECT_GET));
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    if (write) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    for (uint32_t i = count; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, count);
    ta_call_definition(body, TA_CALL_DISPATCH);
    if (write) {
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        ta_empty_block(&body->writer, TA_OP_IF);
        if (!ta_throw_error(r, body, TA_ERROR_TYPEERROR, ta_text("Cannot assign super property"))) return false;
        ta_write_byte(&body->writer, TA_OP_END);
    }
    return true;
}

/* Both operands are tagged, in source order. The result remains tagged for
 * the assignment expression and for the write that consumes it. */
void ta_compound_value(ta_body *body, uint8_t opcode)
{
    if (opcode == TA_OP_F64_ADD) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ADD);
    else {
        ta_integer(&body->writer, opcode);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
    }
}

/* yield value (27.5.3.7): generator_yield suspends the frame and resumes with what next, return
 * or throw sent. A throw throws it where the yield is; a return completes the body through its
 * finally blocks, as a return statement does. */
/* A host generator's yield parks the invocation with the operand, and the host resumes it with a
 * number (ta_tinyscript_resume). Its return or throw ends the invocation at once (realm.c), unless
 * the yield is guarded: then it resumes here, and the return or throw runs the finally blocks and
 * catch clauses around it. */
static bool ta_host_yield(ta_reader *reader, ta_body *body, ta_expression *expression, bool guarded)
{
    ta_writer *w = &body->writer;
    bool tagged = expression->types[expression->depth - 1] != TA_NUMBER;
    if (tagged) ta_box_value(body, expression->types[expression->depth - 1]);
    --expression->depth;
    if (!guarded) {
        ta_call_intrinsic(body, tagged ? TA_INTRINSIC_YIELD_VALUE : TA_INTRINSIC_YIELD_NUMBER);
        expression->types[expression->depth++] = TA_NUMBER;
        return true;
    }
    if (!body->host_value) {
        uint32_t slot = ta_frame_local(body->function, TA_NUMBER);
        if (slot == UINT32_MAX) return ta_error(reader, "generator frame exceeds local limit");
        body->host_value = slot + 1;
    }
    /* The block (lower-expression.c) carries a NEXT's number out; the rest is abrupt. */
    ta_call_intrinsic(body, tagged ? TA_INTRINSIC_YIELD_GUARDED_VALUE : TA_INTRINSIC_YIELD_GUARDED);
    ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_index_instruction(w, TA_OP_BR_IF, 0);
    ta_index_instruction(w, TA_OP_LOCAL_SET, body->host_value - 1);
    ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
    ta_integer(w, TA_TINYSCRIPT_THROW);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, body->host_value - 1);
    ta_box_value(body, TA_NUMBER);
    body->program->exception_tag = true;
    ta_index_instruction(w, TA_OP_THROW, 0);
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, body->host_value - 1);
    if (!ta_return_value(reader, body, TA_NUMBER)) return false;
    ta_write_byte(w, TA_OP_END);
    --body->labels;
    expression->types[expression->depth++] = TA_NUMBER;
    return true;
}

/* What a yield gives its caller: the value (a generator's yield, an async body's await), or, in an
 * async generator, the value in an array its driver tells apart from an await's result object: [value]
 * for a yield (27.6.3.8), which the driver awaits, settles next's promise with and resumes the body
 * with the next request's kind and value (a return's value awaited first); [iterable, true] for a
 * yield* (15.5.5), whose iterator the driver runs the requests on until it is done. */
typedef enum { TA_YIELD_VALUE, TA_YIELD_AWAIT, TA_YIELD_DELEGATE } ta_yield_kind;
typedef struct { ta_expression *expression; ta_yield_kind kind; } ta_yield_site;

static bool ta_yield(ta_reader *reader, ta_body *body, const ta_yield_site *site)
{
    ta_writer *w = &body->writer;
    ta_expression *expression = site->expression;
    ta_box_value(body, expression->types[--expression->depth]);
    uint32_t self = body->generator - 1, value = self + 1, kind = self + 2;
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    ta_index_instruction(w, TA_OP_LOCAL_GET, self);
    if (site->kind != TA_YIELD_AWAIT && ta_async_generator_body(body)) {
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
        ta_index_instruction(w, TA_OP_LOCAL_GET, value);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        if (site->kind == TA_YIELD_DELEGATE) {
            ta_write_byte(w, TA_OP_I32_CONST);
            ta_write_signed(w, 1);
            ta_box_value(body, TA_BOOLEAN);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        }
        ta_box_value(body, TA_ARRAY);
        ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_DELEGATE);
    } else {
        ta_index_instruction(w, TA_OP_LOCAL_GET, value);
        ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_YIELD);
    }
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, kind);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, kind);
    ta_integer(w, TA_TINYSCRIPT_THROW);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    body->program->exception_tag = true;
    ta_index_instruction(w, TA_OP_THROW, 0);
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    if (!ta_ordinary_return(reader, body, TA_DYNAMIC)) return false;
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    expression->types[expression->depth++] = TA_DYNAMIC;
    return true;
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

/* yield* (15.5.5): GetIterator of the operand, then each resumption forwarded to the inner
 * iterator's next, throw or return as it came; a result that is not done goes to next's caller
 * as it is (generator_delegate), a done one ends the expression with its value, or, for return,
 * the generator. A missing throw closes the inner iterator and throws a TypeError; a missing
 * return returns the value at once. */
static bool ta_yield_star(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_writer *w = &body->writer;
    ta_box_value(body, expression->types[--expression->depth]);
    uint32_t self = body->generator - 1, received = self + 1, kind = self + 2;
    uint32_t iterator = ta_frame_local(body->function, TA_DYNAMIC), next = ta_frame_local(body->function, TA_DYNAMIC),
             method = ta_frame_local(body->function, TA_DYNAMIC);
    if (iterator == UINT32_MAX || next == UINT32_MAX || method == UINT32_MAX) return ta_error(reader, "yield* exceeds local limit");
    ta_index_instruction(w, TA_OP_LOCAL_SET, iterator);
    ta_read_protocol_property(body, iterator, ta_tag_prefix(TA_SYMBOL) | (uint32_t)TA_WELL_KNOWN_ITERATOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_dispatch_no_arguments(body, iterator, method);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, iterator);
    ta_read_protocol_property(body, iterator, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, next);
    ta_dynamic_constant(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_SET, received);
    ta_integer(w, TA_TINYSCRIPT_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, kind);
    ta_open_label(body, TA_OP_BLOCK);
    ta_open_label(body, TA_OP_LOOP);
    ta_index_instruction(w, TA_OP_LOCAL_GET, next);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_index_instruction(w, TA_OP_LOCAL_GET, kind);
    ta_integer(w, TA_TINYSCRIPT_NEXT);
    ta_write_byte(w, TA_OP_I32_NE);
    ta_open_label(body, TA_OP_IF); /* throw or return: read the inner iterator's method of that name */
    ta_index_instruction(w, TA_OP_LOCAL_GET, kind);
    ta_integer(w, TA_TINYSCRIPT_THROW);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, iterator);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text("throw")})) return false;
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, iterator);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text("return")})) return false;
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    ta_dynamic_constant(w, TA_VOID);
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    ta_dynamic_constant(w, TA_NULL);
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_open_label(body, TA_OP_IF); /* no such method */
    ta_index_instruction(w, TA_OP_LOCAL_GET, kind);
    ta_integer(w, TA_TINYSCRIPT_THROW);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    if (!ta_close_iterator(reader, body, (ta_iterator_slots){iterator, method, false}) ||
        !ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("The iterator yield* delegates to has no throw method"))) return false;
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, received);
    if (!ta_ordinary_return(reader, body, TA_DYNAMIC)) return false;
    ta_close_label(body);
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, iterator);
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    ta_index_instruction(w, TA_OP_LOCAL_GET, received);
    for (unsigned i = 1; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(w, 1);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_read_protocol_property(body, method, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_DONE);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_open_label(body, TA_OP_IF); /* done: the expression's value, or the generator's return */
    ta_read_protocol_property(body, method, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_VALUE);
    ta_index_instruction(w, TA_OP_LOCAL_SET, received);
    ta_index_instruction(w, TA_OP_LOCAL_GET, kind);
    ta_integer(w, TA_TINYSCRIPT_RETURN);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, received);
    if (!ta_ordinary_return(reader, body, TA_DYNAMIC)) return false;
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_BR, 2); /* if, loop, block */
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, self);
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_DELEGATE);
    ta_index_instruction(w, TA_OP_LOCAL_SET, received);
    ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
    ta_index_instruction(w, TA_OP_LOCAL_SET, kind);
    ta_index_instruction(w, TA_OP_BR, 0);
    ta_close_label(body);
    ta_close_label(body);
    ta_index_instruction(w, TA_OP_LOCAL_GET, received);
    expression->types[expression->depth++] = TA_DYNAMIC;
    return true;
}

bool ta_reduce(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_operator operator = expression->operators[--expression->count];
    if (operator.kind == TA_DELETE_EXPRESSION) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "expected delete operand");
        if (!operator.function) { /* GetValue completed on a non-reference. */
            if (expression->types[operator.base] != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            ta_integer(&body->writer, 1);
        }
        expression->types[operator.base] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_UPDATE_EXPRESSION) {
        /* The member reference has applied the update (ta_member_update); any other operand is no reference. */
        if (!operator.function || expression->depth != operator.base + 1)
            return ta_early_error(reader, "invalid update expression operand");
        expression->types[operator.base] = TA_DYNAMIC;
        return true;
    }
    if (operator.kind == TA_ARRAY_WRITE) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "expected array assignment value");
        if (operator.function == TA_INTRINSIC_ARRAY_SET_LENGTH) {
            if (expression->types[operator.base] != TA_NUMBER) return ta_error(reader, "expected numeric array length");
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_SET_LENGTH);
            return true;
        }
        if (ta_logical_opcode(operator.opcode)) {
            ta_logical_write_end(body, &operator, expression->types[operator.base]);
            expression->types[operator.base] = TA_DYNAMIC;
            return true;
        }
        ta_box_value(body, expression->types[operator.base]);
        expression->types[operator.base] = TA_DYNAMIC;
        if (operator.opcode) ta_compound_value(body, operator.opcode);
        if (operator.has_object) {
            if (!ta_super_reflect(reader, body, true, false)) return false;
        } else ta_call_intrinsic(body, operator.function);
        expression->types[operator.base] = TA_DYNAMIC;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_INSTANCEOF) {
        if (expression->depth < 2) return ta_error(reader, "missing instanceof operand");
        uint8_t right = expression->types[--expression->depth];
        if (!ta_box_prior_arm(body, operator.code_start, expression->types[expression->depth - 1]))
            return ta_error(reader, "instanceof exceeds compiler workspace");
        ta_box_value(body, right);
        if (!ta_emit_instanceof(reader, body)) return false;
        expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_IN_ARRAY) {
        if (expression->depth < 2) return ta_error(reader, "missing property key or receiver");
        uint8_t receiver = expression->types[expression->depth - 1];
        uint8_t key = expression->types[expression->depth - 2];
        if (receiver == TA_ARRAY && key == TA_NUMBER) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_HAS);
        else {
            if (!ta_box_prior_arm(body, operator.code_start, key)) return ta_error(reader, "property test exceeds workspace");
            ta_box_value(body, receiver);
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_HAS);
        }
        --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_NULLISH) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "missing nullish fallback");
        if (body->writer.failed) return ta_error(reader, "expression exceeds compilation workspace");
        if (operator.value_type == TA_DYNAMIC) {
            /* A literal fallback has no effects to guard. Encode the tagged
             * constant directly and select between the two value words. */
            ta_buffer *code = body->writer.output;
            if (expression->types[operator.base] == TA_NUMBER && code->length - operator.branch_end == 9 &&
                code->data[operator.branch_end] == TA_OP_F64_CONST) {
                uint64_t bits = 0;
                for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)code->data[operator.branch_end + 1 + i] << (8 * i);
                double number = (ta_binary64){.bits = bits}.number;
                if (number != number) bits = (ta_binary64){.number = ta_binary64_nan()}.bits;
                code->length = operator.code_start;
                ta_write_byte(&body->writer, TA_OP_I64_CONST);
                ta_write_signed64(&body->writer, bits);
                ta_call_intrinsic(body, TA_INTRINSIC_VALUE_DEFAULT);
                --body->labels;
                expression->types[operator.base] = TA_DYNAMIC;
                return true;
            }
            ta_box_value(body, expression->types[operator.base]);
            ta_write_byte(&body->writer, TA_OP_ELSE);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, operator.saved_slot);
            ta_write_byte(&body->writer, TA_OP_END);
            --body->labels;
            expression->types[operator.base] = TA_DYNAMIC;
        } else if (operator.fallback != NULL) {
            ta_restore_emission(body, operator.fallback);
            expression->types[operator.base] = operator.value_type;
        }
        return true;
    }
    if (operator.kind == TA_ALTERNATE) {
        if (expression->depth != operator.base + 1 || body->writer.failed) return ta_error(reader, "invalid conditional");
        uint8_t right = expression->types[operator.base];
        if (right != operator.value_type) {
            if (!ta_box_prior_arm(body, operator.branch_end, operator.value_type)) return ta_error(reader, "conditional exceeds workspace");
            body->writer.output->data[operator.code_start] = TA_I64;
            ta_box_value(body, right);
            expression->types[operator.base] = TA_DYNAMIC;
        }
        ta_write_byte(&body->writer, TA_OP_END);
        --body->labels;
        return true;
    }
    if (operator.kind == TA_SHORT_CIRCUIT) {
        if (expression->depth < 2 || body->writer.failed) return ta_error(reader, "missing logical operand");
        uint8_t right = expression->types[--expression->depth];
        bool widen = right != operator.value_type;
        if (widen) {
            if (operator.opcode != 0 && !ta_box_prior_arm(body, operator.branch_end, operator.value_type))
                return ta_error(reader, "logical expression exceeds workspace");
            body->writer.output->data[operator.code_start] = TA_I64;
            ta_box_value(body, right);
            expression->types[expression->depth - 1] = TA_DYNAMIC;
        }
        if (operator.opcode == 0) {
            ta_write_byte(&body->writer, TA_OP_ELSE);
            ta_logical_left(body, &operator);
            if (widen) ta_box_value(body, operator.value_type);
        }
        ta_write_byte(&body->writer, TA_OP_END);
        --body->labels;
        return true;
    }
    uint32_t operands = operator.kind == TA_BINARY ? 2 : 1;
    uint8_t input = TA_NUMBER;
    if (expression->depth < operands) return ta_error(reader, "missing operand");
    if ((operator.kind == TA_BINARY && ta_bitwise_operator(operator.opcode)) ||
        (operator.kind == TA_UNARY && operator.opcode == TA_BITWISE_NOT)) {
        uint8_t *left = &expression->types[expression->depth - operands];
        uint8_t result = ta_emit_bits(body, operator.opcode, *left, expression->types[expression->depth - 1], operator.code_start);
        if (!result) return ta_error(reader, "bitwise expression exceeds workspace");
        *left = result;
        expression->depth -= operands - 1;
        return true;
    }
    if (operator.kind == TA_TYPEOF) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (*top == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TYPEOF);
        else {
            unsigned name = ta_type_name(*top);
            if (name == TA_NAME_COUNT) return ta_error(reader, "unsupported typeof operand");
            if (*top != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            ta_emit_type_name(&body->writer, name);
        }
        *top = TA_STRING;
        return true;
    }
    if (operator.kind == TA_VOID_EXPRESSION || operator.kind == TA_NUMERIC_PLUS) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (operator.kind == TA_VOID_EXPRESSION) {
            if (*top != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            *top = TA_VOID;
        } else {
            if (*top == TA_ARRAY || *top == TA_RECORD || *top == TA_SYMBOL || *top == TA_BIGINT) { ta_box_value(body, *top); *top = TA_DYNAMIC; }
            if (*top == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
            if (*top == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
            if (*top == TA_BOOLEAN || *top == TA_NULL) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
            if (*top == TA_VOID || ta_object_type(*top)) {
                if (ta_object_type(*top)) ta_write_byte(&body->writer, TA_OP_DROP);
                ta_write_byte(&body->writer, TA_OP_F64_CONST);
                ta_write_double(&body->writer, ta_binary64_nan());
            }
            *top = TA_NUMBER;
        }
        return true;
    }
    if (operator.kind == TA_UNARY && operator.opcode == TA_OP_I32_EQZ) {
        if (!ta_truth(reader, body, expression->types[expression->depth - 1])) return false;
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_OP_F64_ADD) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left == TA_STRING && right == TA_STRING) {
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
            --expression->depth;
            return true;
        }
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "addition exceeds workspace");
            ta_box_value(body, right);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ADD);
            uint8_t result = TA_DYNAMIC;
            if (left == TA_STRING || right == TA_STRING || (ta_object_type(left) && left != TA_RECORD) || (ta_object_type(right) && right != TA_RECORD)) {
                ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
                result = TA_STRING;
            } else if (left != TA_DYNAMIC && right != TA_DYNAMIC && left != TA_RECORD && right != TA_RECORD) {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                result = TA_NUMBER;
            }
            --expression->depth;
            expression->types[expression->depth - 1] = result;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_ABSTRACT_EQ || operator.opcode == TA_ABSTRACT_NE)) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || left == TA_DYNAMIC) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_LOOSE_EQUAL);
            if (operator.opcode == TA_ABSTRACT_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
        /* Equal known types use the same operation as strict equality. */
        operator.opcode = operator.opcode == TA_ABSTRACT_EQ ? TA_OP_F64_EQ : TA_OP_F64_NE;
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_OP_F64_EQ || operator.opcode == TA_OP_F64_NE)) {
        uint8_t left = expression->types[expression->depth - 2];
        uint8_t right = expression->types[expression->depth - 1];
        /* Non-number tags occupy NaN encodings. WASM numeric equality
         * therefore implements strict equality directly when either side
         * is known to be a Number, including NaN and signed zero. */
        if ((left == TA_DYNAMIC && right == TA_NUMBER) || (left == TA_NUMBER && right == TA_DYNAMIC)) {
            size_t end = body->writer.output->length;
            ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
            if (left == TA_DYNAMIC && !ta_insert_conversion(body, operator.code_start, end))
                return ta_error(reader, "comparison exceeds workspace");
            ta_write_byte(&body->writer, operator.opcode);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
        if (left == TA_DYNAMIC || right == TA_DYNAMIC) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            /* A known identity or singleton can only match its exact packed
             * value. Strings and BigInts can have equal contents at two handles. */
            uint8_t known = left == TA_DYNAMIC ? right : left;
            if (known == TA_VOID || known == TA_NULL || known == TA_BOOLEAN || known == TA_SYMBOL || ta_object_type(known))
                ta_write_byte(&body->writer, TA_OP_I64_EQ);
            else ta_call_intrinsic(body, TA_INTRINSIC_VALUE_EQUAL);
            if (operator.opcode == TA_OP_F64_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
        if (left == TA_STRING && right == TA_STRING) {
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_EQUAL);
            if (operator.opcode == TA_OP_F64_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
        if (left != right || left == TA_SYMBOL || left == TA_BOOLEAN || left == TA_NULL || ta_object_type(left) || left == TA_VOID) {
            bool equal = operator.opcode == TA_OP_F64_EQ;
            if (left != right || left == TA_VOID) {
                if (right != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
                if (left != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
                ta_write_byte(&body->writer, TA_OP_I32_CONST);
                ta_write_signed(&body->writer, (left == right) == equal);
            } else {
                ta_write_byte(&body->writer, equal ? TA_OP_I32_EQ : TA_OP_I32_NE);
            }
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && operator.opcode >= TA_OP_F64_LT && operator.opcode <= TA_OP_F64_GE) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            ta_integer(&body->writer, operator.opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_RELATIONAL);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_NUMERIC_REMAINDER || operator.opcode == TA_NUMERIC_POWER ||
        (operator.opcode >= TA_OP_F64_SUB && operator.opcode <= TA_OP_F64_DIV))) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "arithmetic exceeds workspace");
            ta_box_value(body, right);
            ta_integer(&body->writer, operator.opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
            uint8_t result = TA_DYNAMIC;
            if (left != TA_DYNAMIC && right != TA_DYNAMIC && left != TA_RECORD && right != TA_RECORD) {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                result = TA_NUMBER;
            }
            expression->types[expression->depth - 2] = result;
            --expression->depth;
            return true;
        }
    }
    if (operator.kind == TA_UNARY && operator.opcode == TA_OP_F64_NEG) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (*top != TA_NUMBER && *top != TA_BIGINT) {
            ta_box_value(body, *top);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NEGATE);
            if (*top == TA_DYNAMIC || *top == TA_RECORD) *top = TA_DYNAMIC;
            else {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                *top = TA_NUMBER;
            }
            return true;
        }
    }
    if ((operator.kind == TA_UNARY || operator.kind == TA_BINARY) &&
        expression->types[expression->depth - 1] == TA_BIGINT) {
        uint32_t first = expression->depth - operands;
        if (expression->types[first] != TA_BIGINT)
            return ta_error(reader, "mixed BigInt and Number operands are outside the current profile");
        uint8_t result = ta_bigint_operation_code(body, operator.opcode);
        if (result == 0) return ta_error(reader, "BigInt operator is not implemented");
        expression->depth = first;
        expression->types[expression->depth++] = result;
        return true;
    }
    if (operator.kind == TA_YIELD_EXPRESSION)
        return !body->generator ? ta_host_yield(reader, body, expression, operator.opcode) :
            operator.has_object && !ta_async_generator_body(body) ? ta_yield_star(reader, body, expression) :
            ta_yield(reader, body, &(ta_yield_site){expression, operator.has_object ? TA_YIELD_DELEGATE :
                operator.function == 1 ? TA_YIELD_AWAIT : TA_YIELD_VALUE});
    for (uint32_t index = 0; index < operands; ++index)
        if (expression->types[--expression->depth] != input)
            return ta_error(reader, "operand types are outside the scalar profile");
    bool comparison = operator.opcode >= TA_OP_F64_EQ && operator.opcode <= TA_OP_F64_GE;
    expression->types[expression->depth++] = comparison ? TA_BOOLEAN : TA_NUMBER;
    if (operator.opcode == TA_NUMERIC_REMAINDER) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_REMAINDER);
    else if (operator.opcode == TA_NUMERIC_POWER) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_POWER);
    else ta_write_byte(&body->writer, operator.opcode);
    return true;
}

bool ta_flush(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    while (expression->count != 0 &&
           expression->operators[expression->count - 1].kind >= TA_UNARY)
        if (!ta_reduce(reader, body, expression)) return false;
    return true;
}

void ta_number_constant(ta_writer *writer, double value)
{
    ta_write_byte(writer, TA_OP_F64_CONST);
    ta_write_double(writer, value);
}

bool ta_number_member(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (!ta_expect(reader, ".")) return false;
    ta_token name = ta_peek(reader);
    ++reader->position;
    if (ta_is(name, "prototype")) {
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_PROTOTYPE);
        expression->types[expression->depth++] = TA_RECORD;
        expression->wants_operand = false;
        return true;
    }
    for (uint32_t i = 0; i < sizeof ta_number_predicates / sizeof ta_number_predicates[0]; ++i) {
        if (!ta_is(name, ta_number_predicates[i])) continue;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_NUMBER_CALL, .base = expression->depth, .function = i};
        return true;
    }
    for (uint32_t i = 0; i < sizeof ta_number_constants / sizeof ta_number_constants[0]; ++i) {
        if (!ta_is(name, ta_number_constants[i].name)) continue;
        ta_number_constant(&body->writer, (ta_binary64){.bits = ta_number_constants[i].bits}.number);
        expression->types[expression->depth++] = TA_NUMBER;
        expression->wants_operand = false;
        return true;
    }
    return ta_error(reader, "unsupported Number member");
}

void ta_emit_box_object(ta_body *body, uint8_t input, uint8_t mode)
{
    if (!input && mode == TA_BOX_NEW_NUMBER) {
        ta_number_constant(&body->writer, 0);
        input = TA_NUMBER;
    }
    if (!input && mode == TA_BOX_NEW_STRING) {
        ta_integer(&body->writer, (uint32_t)INT32_MIN);
        input = TA_STRING;
    }
    ta_box_value(body, input ? input : TA_VOID);
    ta_integer(&body->writer, mode);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_BOX);
}

bool ta_object_conversion(ta_reader *reader, ta_body *body, ta_expression *expr, uint8_t mode)
{
    if (ta_take(reader, "(")) {
        expr->operators[expr->count++] = (ta_operator){.kind = TA_CONVERSION_CALL, .base = expr->depth,
            .function = TA_DYNAMIC, .opcode = mode};
    } else {
        ta_emit_box_object(body, 0, mode);
        expr->types[expr->depth++] = TA_DYNAMIC;
        expr->wants_operand = false;
    }
    return true;
}

bool ta_pending_construct(const ta_expression *expr)
{
    return expr->count && expr->operators[expr->count - 1].kind == TA_NEW_TARGET;
}
