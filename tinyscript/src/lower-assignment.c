/* Lowering of logical assignment (ECMA-262 13.15.2): a ??= b, a ||= b and
 * a &&= b read their target once and evaluate b, and write it, only when
 * the read value is nullish, falsy or truthy.
 *
 * It builds IR (d-typed-ir) while it still reads tokens: the target's
 * receiver and key, and the value a statement tests, are stack nodes the
 * token compiler left, and the right-hand side is a pause node, the token
 * compiler's code in the tree's place (d-ir-token-bridge). src/ir.c writes
 * the tree; the representation pass boxes the right-hand side. */
#include "ir.h"

/* A property target's tree, from ta_logical_write_start to ta_logical_write_end. */
struct ta_logical_write {
    ta_ir ir;
    uint32_t root, pause, store, write;
};

/* What a tree of this file is built with: the throw site of its calls, and the local a nullish
 * test keeps the value in. */
typedef struct {
    ta_ir *ir;
    uint32_t site, slot;
} ta_logical_builder;

bool ta_logical_opcode(uint8_t opcode)
{
    return opcode == TA_ASSIGN_NULLISH || opcode == TA_ASSIGN_OR || opcode == TA_ASSIGN_AND;
}

/* The token the reader last took, one-based, as ta_call_intrinsic marks it; 0 for none. */
static uint32_t ta_logical_site(const ta_body *body)
{
    return body->reader != NULL ? body->reader->position : 0;
}

/* The local a nullish test keeps the value in, taken after the target's own. */
static bool ta_logical_scratch(ta_reader *reader, ta_body *body, ta_logical_builder *builder)
{
    builder->slot = ta_scratch_slot(body, TA_DYNAMIC);
    return builder->slot != UINT32_MAX || ta_error(reader, "nullish check exceeds local limit");
}

/* Whether the assignment takes place, of the tagged value: nullish for ??=, falsy for ||=,
 * truthy for &&=. */
static uint32_t ta_logical_condition(const ta_logical_builder *builder, uint32_t value, uint8_t opcode)
{
    ta_ir *ir = builder->ir;
    if (opcode != TA_ASSIGN_NULLISH) {
        uint32_t truth = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TRUTH,
            .type = TA_BOOLEAN, .site = builder->site, .arguments = {(uint32_t[]){value}, 1}});
        if (opcode == TA_ASSIGN_AND) return truth;
        return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = truth});
    }
    uint32_t kept = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = builder->slot, .variable = TA_DYNAMIC, .value = value});
    uint32_t undefined = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN, .left = kept,
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})});
    uint32_t null = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = builder->slot, .type = TA_DYNAMIC}),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC})});
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_OR, .type = TA_BOOLEAN, .left = undefined, .right = null});
}

/* The target's value, tagged, is on the operand stack; leaves the i32 that
 * says whether the assignment takes place. */
bool ta_logical_test(ta_reader *reader, ta_body *body, uint8_t opcode)
{
    ta_ir ir;
    ta_ir_begin(&ir, body->program->scratch);
    ta_logical_builder builder = {&ir, ta_logical_site(body), 0};
    if (opcode == TA_ASSIGN_NULLISH && !ta_logical_scratch(reader, body, &builder)) return false;
    uint32_t value = ta_ir_stack(&ir, (ta_ir_stack_fields){.type = TA_DYNAMIC});
    uint32_t root = ta_logical_condition(&builder, value, opcode);
    bool written = ta_ir_represent(&ir) && ta_ir_emit(&ir, body, root);
    bool spent = ir.failed;
    ta_ir_end(&ir);
    if (spent) return ta_error(reader, "logical assignment exceeds compiler workspace");
    return written;
}

/* The receiver and key of a property target are on the operand stack,
 * tagged. They and the value read stay in locals of their own: the
 * right-hand side may run any code, other assignments included. The tree is
 * written up to the right-hand side, which the token compiler writes next. */
bool ta_logical_write_start(ta_reader *reader, ta_body *body, ta_operator *write)
{
    uint32_t receiver = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t key = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t value = ta_frame_local(body->function, TA_DYNAMIC);
    if (receiver == UINT32_MAX || key == UINT32_MAX || value == UINT32_MAX)
        return ta_error(reader, "logical assignment exceeds local limit");
    ta_logical_write *state = ta_allocate(body->program->scratch, sizeof *state, _Alignof(ta_logical_write));
    if (state == NULL) return ta_error(reader, "logical assignment exceeds compiler workspace");
    ta_ir *ir = &state->ir;
    ta_ir_begin(ir, body->program->scratch);
    ta_logical_builder builder = {ir, ta_logical_site(body), 0};
    if (write->opcode == TA_ASSIGN_NULLISH && !ta_logical_scratch(reader, body, &builder)) {
        ta_ir_end(ir);
        return false;
    }
    uint32_t keep_key = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = key, .variable = TA_DYNAMIC,
        .value = ta_ir_stack(ir, (ta_ir_stack_fields){.type = TA_DYNAMIC})});
    uint32_t kept_receiver = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = receiver, .variable = TA_DYNAMIC,
        .value = ta_ir_stack(ir, (ta_ir_stack_fields){.type = TA_DYNAMIC})});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
        .type = TA_DYNAMIC, .site = builder.site, .arguments = {(uint32_t[]){kept_receiver,
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key, .type = TA_DYNAMIC})}, 2}});
    uint32_t condition = ta_logical_condition(&builder,
        ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = value, .variable = TA_DYNAMIC, .value = read}), write->opcode);
    /* The right-hand side's type is known at its end; until then it is taken as tagged. */
    state->pause = ta_ir_pause(ir, (ta_ir_pause_fields){.type = TA_DYNAMIC});
    state->store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value, .variable = TA_DYNAMIC, .value = state->pause});
    uint32_t arguments[] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = receiver, .type = TA_DYNAMIC}),
                            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key, .type = TA_DYNAMIC}),
                            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC})};
    state->write = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = write->function, .type = TA_DYNAMIC,
        .arguments = {arguments, 3}});
    uint32_t written = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){state->store, state->write}, 2}});
    uint32_t kept = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC})}, 1}});
    uint32_t choice = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = condition, .consequent = written,
        .alternative = kept});
    state->root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){keep_key, choice}, 2}});
    bool paused = ta_ir_represent(ir) && ta_ir_emit(ir, body, state->root) && ir->paused == state->pause;
    if (!paused) {
        bool spent = ir->failed;
        ta_ir_end(ir);
        return spent ? ta_error(reader, "logical assignment exceeds compiler workspace") : false;
    }
    ++body->labels;
    write->logical = state;
    return true;
}

/* The right-hand side's value, of the given type, is on the operand stack: the pass boxes it, and
 * the tree is written from the pause on. */
void ta_logical_write_end(ta_body *body, const ta_operator *write, uint8_t type)
{
    ta_logical_write *state = write->logical;
    ta_ir *ir = &state->ir;
    uint32_t site = ta_logical_site(body);
    ir->nodes[state->pause].type = type;
    ir->nodes[state->write].site = site;
    bool written = ta_ir_represent(ir);
    /* A boxing call throws at the right-hand side's end, where ta_box_value marked it. */
    for (uint32_t at = ir->nodes[state->pause].parent; written && at != state->store; at = ir->nodes[at].parent)
        if (ir->nodes[at].kind == TA_IR_CALL_INTRINSIC) ir->nodes[at].site = site;
    written = written && ta_ir_emit(ir, body, state->root) && ir->paused == 0;
    --body->labels;
    ta_ir_end(ir);
    if (!written) body->writer.failed = true;
}
