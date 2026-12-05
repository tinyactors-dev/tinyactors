/* The statements the lowering from the tree covers (lower-tree.h): blocks, expression statements,
 * returns and let and const declarations of single names. */
#include "lower-tree.h"

/* A block: its statements in order, as one statement. */
static bool ta_tree_block(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children statements = ta_tree_values(lowering, frame);
    return ta_tree_push(lowering, ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = statements}));
}

/* An expression for its effect: its value dropped. */
static bool ta_tree_expression_statement(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != 1) return false;
    uint32_t value = values.nodes[0];
    if (lowering->ir.nodes[value].type == TA_VOID) return ta_tree_push(lowering, value);
    return ta_tree_push(lowering, ta_ir_drop(&lowering->ir, (ta_ir_drop_fields){.value = value}));
}

/* The function's result so far: the returns' common type, tagged where two differ (d-summaries). */
static bool ta_tree_return(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    uint32_t value = values.count ? values.nodes[0] :
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return false;
    const ta_function *function = lowering->body->function;
    if (!function->infer_result) {
        if (type != function->result_type && function->result_type != TA_DYNAMIC) return false;
    } else if (lowering->returns == 0) {
        lowering->returns = type;
    } else if (lowering->returns != type) {
        lowering->returns = TA_DYNAMIC;
    }
    return ta_tree_push(lowering, ta_ir_return(ir, (ta_ir_return_fields){.site = ta_tree_site(lowering, &frame->node), .value = value}));
}

/* let and const: each declarator a statement of its own, the declaration their sequence. */
static bool ta_tree_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_block(lowering, frame);
}

/* A name bound to its initializer's value, in a new local of the value's type; undefined without
 * one. The name is the pattern family's binding target; only a single name is lowered here. */
static bool ta_tree_declarator_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage name = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name) ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&name) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) != TA_GRAMMAR_identifier) return false;
    tinyparse_tree_cursor_storage type = frame->node;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_type, &type)) return false;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_value;
    return true;
}

static bool ta_tree_declarator_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    if (values.count == 0) {
        /* const without an initializer is an early error, which the token compiler reports. */
        tinyparse_tree_cursor_storage kind = lowering->frames[lowering->frame_count - 2].node;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_kind, &kind) ||
            ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&kind) != TA_GRAMMAR_kw_let) return false;
    }
    uint32_t value = values.count ? values.nodes[0] :
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID || type == TA_IR_NEVER || type == TA_NULL) return false;
    tinyparse_tree_cursor_storage name = frame->node;
    ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name);
    tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&name);
    uint32_t slot = ta_tree_declare(lowering, &name, type);
    if (slot == UINT32_MAX) return false;
    return ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = type, .value = value}));
}

static const ta_tree_case ta_tree_statement_rows[] = {
    {TA_GRAMMAR_statement_block, TA_TREE_WALKED, NULL, ta_tree_block},
    {TA_GRAMMAR_expression_statement, TA_TREE_WALKED, NULL, ta_tree_expression_statement},
    {TA_GRAMMAR_return_statement, TA_TREE_WALKED, NULL, ta_tree_return},
    {TA_GRAMMAR_lexical_declaration, TA_TREE_WALKED, NULL, ta_tree_declaration},
    {TA_GRAMMAR_variable_declarator, TA_TREE_WALKED, ta_tree_declarator_enter, ta_tree_declarator_leave},
    {TA_GRAMMAR_semi, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_return, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_let, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_const, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_statement_cases = {ta_tree_statement_rows,
                                               sizeof ta_tree_statement_rows / sizeof ta_tree_statement_rows[0]};
