/* Lowering of simple statements: output, assignment, completions and returns, labels and loop
 * exits. */
#include "compiler-internal.h"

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

