/* The expressions the lowering from the tree covers (lower-tree.h): literals, names, the arithmetic,
 * relational and equality operators, and direct calls of top-level functions. What a case does not
 * know how to lower it refuses, and the function goes to the token compiler. */
#include "lower-tree.h"
#include "number.h"

/* A literal's token: the scanner's, at the node's first byte. */
static bool ta_tree_literal(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_token *token)
{
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (site == 0) return false;
    *token = lowering->reader->source->tokens[site - 1];
    return token->offset == tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
}

static bool ta_tree_number(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_token token;
    double value;
    if (!ta_tree_literal(lowering, frame, &token) || token.kind != TA_LITERAL_NUMBER || ta_bigint_token(token) ||
        !ta_parse_number(token.text, TA_NUMBER_SOURCE, &value)) return false;
    return ta_tree_push(lowering, ta_ir_f64_const(&lowering->ir, (ta_ir_f64_const_fields){.f64 = value}));
}

static bool ta_tree_string(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_token token;
    uint32_t offset;
    if (!ta_tree_literal(lowering, frame, &token) || token.kind != TA_LITERAL_STRING ||
        !ta_intern_string(lowering->reader, lowering->body, token, &offset, NULL)) return false;
    return ta_tree_push(lowering, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}));
}

/* A name read: a local of the function. The callee of a call is its call's (ta_tree_call). */
static bool ta_tree_identifier(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (lowering->frame_count > 1 && lowering->frames[lowering->frame_count - 2].symbol == TA_GRAMMAR_member_or_call) return true;
    ta_tree_name name = ta_tree_resolve(lowering, &frame->node);
    if (name.kind != TA_TREE_NAME_LOCAL) return false;
    return ta_tree_push(lowering, ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = name.index, .type = name.type}));
}

/* The value types the generic operators take as they are. */
static bool ta_tree_operand(uint8_t type)
{
    return type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC;
}

/* A binary operator: its operator's symbol kept on entering, the operation chosen by the operands'
 * types on leaving, as the token compiler chooses it (lower-operator.c). */
static bool ta_tree_binary_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage operator = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) return false;
    frame->state[0] = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    return true;
}

typedef struct {
    uint16_t symbol;
    uint8_t opcode; /* The number instruction; the generic intrinsic takes it as its operation. */
    uint8_t intrinsic; /* With operands that are not both numbers. */
    bool negated; /* The intrinsic's answer inverted. */
} ta_tree_operator;

static const ta_tree_operator ta_tree_operators[] = {
    {TA_GRAMMAR_TOKEN_PLUS, TA_OP_F64_ADD, TA_INTRINSIC_VALUE_ADD, false},
    {TA_GRAMMAR_TOKEN_MINUS, TA_OP_F64_SUB, TA_INTRINSIC_VALUE_ARITHMETIC, false},
    {TA_GRAMMAR_TOKEN_ASTERISK, TA_OP_F64_MUL, TA_INTRINSIC_VALUE_ARITHMETIC, false},
    {TA_GRAMMAR_TOKEN_SLASH, TA_OP_F64_DIV, TA_INTRINSIC_VALUE_ARITHMETIC, false},
    {TA_GRAMMAR_TOKEN_LESS, TA_OP_F64_LT, TA_INTRINSIC_VALUE_RELATIONAL, false},
    {TA_GRAMMAR_TOKEN_GREATER, TA_OP_F64_GT, TA_INTRINSIC_VALUE_RELATIONAL, false},
    {TA_GRAMMAR_TOKEN_LESS_EQUALS, TA_OP_F64_LE, TA_INTRINSIC_VALUE_RELATIONAL, false},
    {TA_GRAMMAR_TOKEN_GREATER_EQUALS, TA_OP_F64_GE, TA_INTRINSIC_VALUE_RELATIONAL, false},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS_EQUALS, TA_OP_F64_EQ, TA_INTRINSIC_VALUE_EQUAL, false},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS_EQUALS, TA_OP_F64_NE, TA_INTRINSIC_VALUE_EQUAL, true},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS, TA_OP_F64_EQ, TA_INTRINSIC_VALUE_LOOSE_EQUAL, false},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS, TA_OP_F64_NE, TA_INTRINSIC_VALUE_LOOSE_EQUAL, true},
};

static bool ta_tree_binary_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    const ta_tree_operator *operator = NULL;
    for (size_t row = 0; row < sizeof ta_tree_operators / sizeof ta_tree_operators[0]; ++row)
        if (ta_tree_operators[row].symbol == frame->state[0]) operator = &ta_tree_operators[row];
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (operator == NULL || values.count != 2) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t left = values.nodes[0], right = values.nodes[1];
    uint8_t left_type = ir->nodes[left].type, right_type = ir->nodes[right].type;
    if (!ta_tree_operand(left_type) || !ta_tree_operand(right_type)) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    bool test = operator->intrinsic != TA_INTRINSIC_VALUE_ADD && operator->intrinsic != TA_INTRINSIC_VALUE_ARITHMETIC;
    if (left_type == TA_NUMBER && right_type == TA_NUMBER)
        return ta_tree_push(lowering, ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = operator->opcode,
            .type = test ? TA_BOOLEAN : TA_NUMBER, .left = left, .right = right}));
    if (operator->opcode == TA_OP_F64_ADD && left_type == TA_STRING && right_type == TA_STRING)
        return ta_tree_push(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CONCAT,
            .type = TA_STRING, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}));
    uint32_t arguments[3] = {ta_ir_box(ir, left, site), ta_ir_box(ir, right, site), 0};
    uint32_t count = 2;
    if (operator->intrinsic == TA_INTRINSIC_VALUE_ARITHMETIC || operator->intrinsic == TA_INTRINSIC_VALUE_RELATIONAL) {
        uint8_t code = ta_signatures[ta_intrinsics[operator->intrinsic].type].arguments[2];
        arguments[count++] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = operator->opcode, .type = code});
    }
    uint32_t call = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = operator->intrinsic,
        .type = test ? TA_BOOLEAN : TA_DYNAMIC, .site = site, .arguments = {arguments, count}});
    if (operator->negated)
        call = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = call});
    return ta_tree_push(lowering, call);
}

/* A direct call of a top-level function: f(arguments), with one call and nothing else after the
 * name. Its arguments are walked; the callee is settled on entering. */
static bool ta_tree_call_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = frame->node, tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return false;
    /* Exactly one tail after the head, and it is a call. */
    uint32_t tails = 0;
    tail = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail) continue;
        ++tails;
        tinyparse_tree_cursor_storage first = tail;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
            ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (tails != 1) return false;
    ta_tree_name name = ta_tree_resolve(lowering, &head);
    if (name.kind != TA_TREE_NAME_FUNCTION) return false;
    const ta_function *callee = &lowering->program->functions[name.index];
    if (callee == lowering->body->function || (callee->infer_result && callee->code.data == NULL) ||
        !ta_plain_parameters(callee)) return false;
    frame->state[0] = name.index;
    return true;
}

static bool ta_tree_call_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    const ta_function *callee = &lowering->program->functions[frame->state[0]];
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != callee->parameter_count) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t arguments[TA_MAX_LOCALS];
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        uint8_t type = ir->nodes[value].type, want = callee->parameter_types[index];
        if (type == want) arguments[index] = value;
        else if (want == TA_DYNAMIC && ta_tree_operand(type)) arguments[index] = ta_ir_box(ir, value, site);
        else return false;
    }
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = frame->state[0],
        .type = callee->result_type, .site = site, .arguments = {arguments, values.count}}));
}

/* The call's tail walks its arguments only. */
static bool ta_tree_call_tail(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_arguments;
    return true;
}

static const ta_tree_case ta_tree_expression_rows[] = {
    {TA_GRAMMAR_number, TA_TREE_OPAQUE, NULL, ta_tree_number},
    {TA_GRAMMAR_string, TA_TREE_OPAQUE, NULL, ta_tree_string},
    {TA_GRAMMAR_identifier, TA_TREE_WALKED, NULL, ta_tree_identifier},
    {TA_GRAMMAR_parenthesized_expression, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_additive_expression, TA_TREE_WALKED, ta_tree_binary_enter, ta_tree_binary_leave},
    {TA_GRAMMAR_multiplicative_expression, TA_TREE_WALKED, ta_tree_binary_enter, ta_tree_binary_leave},
    {TA_GRAMMAR_relational_expression, TA_TREE_WALKED, ta_tree_binary_enter, ta_tree_binary_leave},
    {TA_GRAMMAR_equality_expression, TA_TREE_WALKED, ta_tree_binary_enter, ta_tree_binary_leave},
    {TA_GRAMMAR_member_or_call, TA_TREE_WALKED, ta_tree_call_enter, ta_tree_call_leave},
    {TA_GRAMMAR_call_tail, TA_TREE_WALKED, ta_tree_call_tail, NULL},
    {TA_GRAMMAR_arguments, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PLUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_SLASH, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_expression_cases = {ta_tree_expression_rows,
                                                sizeof ta_tree_expression_rows / sizeof ta_tree_expression_rows[0]};
