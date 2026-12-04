/* Lowering of logical assignment (ECMA-262 13.15.2): a ??= b, a ||= b and
 * a &&= b read their target once and evaluate b, and write it, only when
 * the read value is nullish, falsy or truthy. */
#include "compiler-internal.h"

bool ta_logical_opcode(uint8_t opcode)
{
    return opcode == TA_ASSIGN_NULLISH || opcode == TA_ASSIGN_OR || opcode == TA_ASSIGN_AND;
}

/* The target's value, tagged, is on the operand stack; leaves the i32 that
 * says whether the assignment takes place. */
bool ta_logical_test(ta_reader *reader, ta_body *body, uint8_t opcode)
{
    if (opcode != TA_ASSIGN_NULLISH) {
        if (!ta_truth(reader, body, TA_DYNAMIC)) return false;
        if (opcode == TA_ASSIGN_OR) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        return true;
    }
    uint32_t saved;
    return ta_nullish_condition(reader, body, &saved);
}

/* The receiver and key of a property target are on the operand stack,
 * tagged. They and the value read stay in locals of their own: the
 * right-hand side may run any code, other assignments included. */
bool ta_logical_write_start(ta_reader *reader, ta_body *body, ta_operator *write)
{
    uint32_t receiver = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t key = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t value = ta_frame_local(body->function, TA_DYNAMIC);
    if (receiver == UINT32_MAX || key == UINT32_MAX || value == UINT32_MAX)
        return ta_error(reader, "logical assignment exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, key);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, value);
    if (!ta_logical_test(reader, body, write->opcode)) return false;
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    write->saved_slot = receiver;
    write->commas = key;
    write->code_start = value;
    return true;
}

/* The right-hand side's value, tagged, is on the operand stack. */
void ta_logical_write_end(ta_body *body, const ta_operator *write)
{
    uint32_t value = (uint32_t)write->code_start;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, write->saved_slot);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, write->commas);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(body, write->function);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
}
