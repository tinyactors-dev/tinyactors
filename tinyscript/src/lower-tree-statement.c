/* The statements the lowering from the tree covers (lower-tree.h): blocks, expression statements,
 * declarations of single names (var hoisted to the function's start), if, the loops with labels,
 * break and continue, switch, try with catch and finally, throw and return.
 *
 * A statement leaves one IR node. A statement a branch leaves (a loop, a switch, a labeled
 * statement) builds its labels on entering, so the branches inside find them among the walk's
 * frames; the IR counts their depths. A try with a finally is a cleanup: a branch or return that
 * leaves through it records its completion in the try's kind local and branches to the finally,
 * whose dispatch then goes on to the exit, through the next cleanup out if there is one: any number
 * of exits through any number of finally blocks. */
#include "lower-tree.h"

/* The completion kinds a finally's dispatch tests; each exit through it takes the next number. */
enum { TA_TREE_NORMAL = 0, TA_TREE_THROWN = 1, TA_TREE_FIRST_EXIT = 2 };

/* A frame local no name binds. */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return UINT32_MAX;
    uint32_t slot = function->parameter_count + function->local_count;
    function->local_types[function->local_count++] = type;
    return slot;
}

static uint32_t ta_tree_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

static uint32_t ta_tree_nothing(ta_ir *ir)
{
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
}

static uint32_t ta_tree_get(ta_ir *ir, uint32_t slot, uint8_t type)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = type});
}

static uint32_t ta_tree_integer(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

uint32_t ta_tree_truth(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    if (value == 0 || ir->failed) return 0;
    switch (ir->nodes[value].type) {
        case TA_BOOLEAN: return value;
        case TA_DYNAMIC:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TRUTH,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){value}, 1}});
        case TA_FUNCTION: case TA_NATIVE: case TA_RECORD: case TA_NULL: case TA_SYMBOL: case TA_WEAK_REF: case TA_WEAK_SET:
        case TA_WEAK_MAP: case TA_SET: case TA_MAP: case TA_ARRAY: case TA_ITERATOR:
            return value; /* A handle is nonzero, null zero: the word itself is the condition. */
        case TA_STRING:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_LENGTH,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){value}, 1}});
        case TA_VOID:
            return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN,
                .body = {(uint32_t[]){value, ta_tree_integer(ir, 0)}, 2}});
        case TA_BIGINT:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIGINT_NONZERO,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){value}, 1}});
        case TA_NUMBER:
            /* abs(x) > 0 holds for NaN and both zeros with one evaluation. */
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_F64_GT, .type = TA_BOOLEAN,
                .left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_ABS, .type = TA_NUMBER, .operand = value}),
                .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
        default: return 0;
    }
}

static uint32_t ta_tree_falsity(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    uint32_t truth = ta_tree_truth(lowering, value, site);
    return truth == 0 ? 0 : ta_ir_unary(&lowering->ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = truth});
}

/* Whether a node never completes: a return, a throw, a branch, or a statement made of them. */
static bool ta_tree_never(const ta_ir *ir, uint32_t node)
{
    return node != 0 && ir->nodes[node].type == TA_IR_NEVER;
}

/* The children's values as one statement, which never completes when its last one does not. */
static uint32_t ta_tree_statements(ta_tree_lowering *lowering, ta_ir_children values)
{
    bool never = values.count && ta_tree_never(&lowering->ir, values.nodes[values.count - 1]);
    return ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = never ? TA_IR_NEVER : TA_VOID, .body = values});
}

/* A block, loop or switch made before its body never completes when its body does not and no
 * branch made since leaves it: then a function that ends with it needs no return after it. */
static void ta_tree_settle(ta_ir *ir, uint32_t label)
{
    if (label == 0 || ir->failed || !ta_tree_never(ir, ir->nodes[label].last)) return;
    for (uint32_t node = label + 1; node < ir->count; ++node)
        if ((ir->nodes[node].kind == TA_IR_BR || ir->nodes[node].kind == TA_IR_BR_IF) && ir->nodes[node].target == label) return;
    ir->nodes[label].type = TA_IR_NEVER;
}

/* ---- Automatic semicolon insertion: the grammar's semi matches nothing where a semicolon is
 * missing, so a statement without one is taken only where ECMA-262 12.10 inserts it: before a
 * line break, a closing brace or the end of the source. Elsewhere the token compiler reports it. */

/* Whether the source between two bytes breaks the line. */
static bool ta_tree_break_between(const ta_tree_lowering *lowering, uint32_t start, uint32_t end)
{
    return ta_has_line_break(lowering->text, start, end);
}

/* The first token at or after byte, as an index of the source's tokens. */
static uint32_t ta_tree_token(const ta_tree_lowering *lowering, uint32_t byte)
{
    ta_reader at = *lowering->reader;
    at.position = 0;
    return ta_token_at_byte(&at, byte);
}

static bool ta_tree_terminated(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (tinyparse_tree_cursor_goto_first_child(cursor))
        do {
            ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
            if ((symbol == TA_GRAMMAR_semi || symbol == TA_GRAMMAR_TOKEN_SEMICOLON) &&
                tinyparse_tree_cursor_end_byte(cursor) > tinyparse_tree_cursor_start_byte(cursor)) return true;
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    uint32_t end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)node);
    const ta_tokens *tokens = lowering->reader->source;
    uint32_t next = ta_tree_token(lowering, end);
    if (next >= tokens->count || ta_is(tokens->tokens[next], "}")) return true;
    return ta_tree_break_between(lowering, end, tokens->tokens[next].offset);
}

/* A statement that ends with a semi: refused where no semicolon would be inserted. */
static bool ta_tree_semicolon(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_terminated(lowering, &frame->node);
}

/* A restricted production (ECMA-262 12.10.1): no line break between the keyword and what follows
 * it in the same statement (return's value, throw's value, break's and continue's label). */
static bool ta_tree_restricted(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!ta_tree_terminated(lowering, &frame->node) || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t keyword = tinyparse_tree_cursor_end_byte(cursor);
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_semi || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment) continue;
        if (tinyparse_tree_cursor_end_byte(cursor) == tinyparse_tree_cursor_start_byte(cursor)) continue;
        return !ta_tree_break_between(lowering, keyword, tinyparse_tree_cursor_start_byte(cursor));
    }
    return true;
}

/* ---- The frames a branch looks for. */

static bool ta_tree_loop(uint16_t symbol)
{
    return symbol == TA_GRAMMAR_while_statement || symbol == TA_GRAMMAR_do_statement || symbol == TA_GRAMMAR_for_statement;
}

/* A cleanup: a try with a finally whose try block or catch is being walked, or a for-of whose body
 * is (IteratorClose). A branch out of it goes through its entry block: the entry (a try's state[0],
 * a for-of's state[2]) holds, in its unused index, the first of its locals, the completion's kind
 * and then a thrown value; the dispatch is the node made right after the entry. */
static uint32_t ta_tree_cleanup_entry(const ta_tree_lowering *lowering, uint32_t frame)
{
    const ta_tree_frame *at = &lowering->frames[frame];
    uint16_t above = frame + 1 < lowering->frame_count ? lowering->frames[frame + 1].symbol : 0;
    if (at->symbol == TA_GRAMMAR_try_statement) return above == TA_GRAMMAR_finally_clause ? 0 : at->state[0];
    if (at->symbol == TA_GRAMMAR_for_statement) return above == TA_GRAMMAR_for_in_of ? 0 : at->state[2];
    return 0;
}

static bool ta_tree_cleanup(const ta_tree_lowering *lowering, uint32_t frame)
{
    return ta_tree_cleanup_entry(lowering, frame) != 0;
}

/* A cleanup's entry block and dispatch, made together; the kind local's slot in the entry. */
static uint32_t ta_tree_open_cleanup(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    uint32_t kind = ta_tree_temporary(lowering, TA_BOOLEAN);
    if (kind == UINT32_MAX || ta_tree_temporary(lowering, TA_DYNAMIC) == UINT32_MAX) return 0;
    uint32_t entry = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t dispatch = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (entry == 0 || dispatch != entry + 1) return 0;
    ir->nodes[entry].index = kind;
    lowering->program->exception_tag = true;
    return entry;
}

/* The innermost cleanup below frame level and above frame floor (UINT32_MAX: the function). */
static uint32_t ta_tree_cleanup_between(const ta_tree_lowering *lowering, uint32_t level, uint32_t floor)
{
    for (uint32_t frame = level; frame-- > 0;) {
        if (floor != UINT32_MAX && frame <= floor) break;
        if (ta_tree_cleanup(lowering, frame)) return frame;
    }
    return UINT32_MAX;
}

/* Leaves the frames above floor: a branch to label, or with label 0 a return of value. Each
 * cleanup on the way gets an exit of its own in its dispatch, which goes on from there. */
typedef struct {
    uint32_t floor, label, value, site;
} ta_tree_exit;

static bool ta_tree_crosses(const ta_tree_lowering *lowering, uint32_t floor)
{
    return ta_tree_cleanup_between(lowering, lowering->frame_count, floor) != UINT32_MAX;
}

static uint32_t ta_tree_jump(ta_tree_lowering *lowering, const ta_tree_exit *exit)
{
    ta_ir *ir = &lowering->ir;
    uint32_t first = 0, arm = 0, level = lowering->frame_count;
    for (;;) {
        uint32_t cleanup = ta_tree_cleanup_between(lowering, level, exit->floor), node;
        uint32_t then = 0;
        if (cleanup == UINT32_MAX) {
            node = exit->label ? ta_ir_br(ir, (ta_ir_br_fields){.label = exit->label}) :
                ta_ir_return(ir, (ta_ir_return_fields){.site = exit->site, .value = exit->value});
        } else {
            uint32_t entry = ta_tree_cleanup_entry(lowering, cleanup);
            uint32_t dispatch = entry + 1, code = TA_TREE_FIRST_EXIT;
            for (uint32_t at = ir->nodes[dispatch].first; at != 0; at = ir->nodes[at].next) ++code;
            uint32_t slot = ir->nodes[entry].index;
            node = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
                ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, (int32_t)code)}),
                ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
            then = ta_ir_then(ir, (ta_ir_then_fields){0});
            uint32_t test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_EQ, .type = TA_BOOLEAN,
                .left = ta_tree_get(ir, slot, TA_BOOLEAN), .right = ta_tree_integer(ir, (int32_t)code)});
            ta_ir_attach(ir, dispatch, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = test, .consequent = then}));
        }
        if (arm) ta_ir_attach(ir, arm, node);
        else first = node;
        if (cleanup == UINT32_MAX || ir->failed) return ir->failed ? 0 : first;
        arm = then;
        level = cleanup;
    }
}

/* The label text of a statement's label field, or empty. */
static ta_bytes ta_tree_label(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage label = *node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_label, &label)) return (ta_bytes){0};
    return ta_tree_text(lowering, &label);
}

/* break and continue: the frame they leave, by label or the innermost that takes them. */
static bool ta_tree_branch(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    bool continues = frame->symbol == TA_GRAMMAR_continue_statement;
    if (!ta_tree_restricted(lowering, frame)) return false;
    ta_bytes name = ta_tree_label(lowering, &frame->node);
    uint32_t target = UINT32_MAX;
    for (uint32_t at = lowering->frame_count - 1; at-- > 0;) {
        uint16_t symbol = lowering->frames[at].symbol;
        if (name.length) {
            if (symbol != TA_GRAMMAR_labeled_statement || !ta_equal(ta_tree_label(lowering, &lowering->frames[at].node), name)) continue;
            if (!continues) {
                target = at;
                break;
            }
            uint32_t loop = at + 1;
            while (loop < lowering->frame_count && lowering->frames[loop].symbol == TA_GRAMMAR_labeled_statement) ++loop;
            if (loop < lowering->frame_count && ta_tree_loop(lowering->frames[loop].symbol)) target = loop;
            break;
        }
        if (ta_tree_loop(symbol) || (!continues && symbol == TA_GRAMMAR_switch_statement)) {
            target = at;
            break;
        }
    }
    /* No such label or loop is an early error, which the token compiler reports. */
    if (target == UINT32_MAX) return false;
    uint32_t label = lowering->frames[target].state[continues ? 1 : 0];
    /* A for-of's own break closes its iterator: it leaves through the for-of's cleanup too. */
    uint32_t floor = !continues && ta_tree_cleanup(lowering, target) ? target - 1 : target;
    frame->visit = TA_TREE_NONE;
    return ta_tree_push(lowering, ta_tree_jump(lowering, &(ta_tree_exit){.floor = floor, .label = label}));
}

/* ---- Blocks, declarations and simple statements. */

/* Whether a block between a var's declaration and its function's scope declares its name lexically,
 * an early error (ECMA-262 14.2.1) the token compiler reports. */
static bool ta_tree_var_conflicts(const ta_resolved_source *resolved, uint32_t binding)
{
    const ta_resolved_binding *var = &resolved->bindings[binding];
    uint32_t inner = TA_RESOLVE_NONE;
    for (uint32_t scope = 0; scope < resolved->scope_count; ++scope)
        if (resolved->scopes[scope].start <= var->start && var->start < resolved->scopes[scope].end) inner = scope;
    for (uint32_t scope = inner; scope != TA_RESOLVE_NONE && scope != var->scope; scope = resolved->scopes[scope].parent)
        for (uint32_t other = resolved->scopes[scope].first_binding; other != TA_RESOLVE_NONE; other = resolved->bindings[other].next)
            if (ta_equal(resolved->bindings[other].name, var->name)) return true;
    return false;
}

/* The function's var bindings, declared at its start and set to undefined (a fresh local holds 0
 * bits), so a use before the declaration reads them. */
static bool ta_tree_hoist(ta_tree_lowering *lowering)
{
    const ta_resolved_source *resolved = lowering->resolved;
    ta_ir *ir = &lowering->ir;
    uint32_t scope = resolved->functions[lowering->function].scope;
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        if (resolved->bindings[binding].kind != TA_BIND_VAR) continue;
        if (ta_tree_var_conflicts(resolved, binding)) return false;
        uint32_t slot = ta_tree_declare_binding(lowering, binding, TA_DYNAMIC);
        if (slot == UINT32_MAX || !ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = ta_tree_undefined(ir)}))) return false;
    }
    return true;
}

static bool ta_tree_block_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    return lowering->frame_count != 1 || ta_tree_hoist(lowering);
}

/* A block: its statements in order, as one statement. */
static bool ta_tree_block(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_push(lowering, ta_tree_statements(lowering, ta_tree_values(lowering, frame)));
}

/* A statement that does nothing: an empty one, debugger with no debugger attached. */
static bool ta_tree_empty(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (frame->symbol == TA_GRAMMAR_debugger_statement && !ta_tree_terminated(lowering, &frame->node)) return false;
    frame->visit = TA_TREE_NONE;
    return ta_tree_push(lowering, ta_tree_nothing(&lowering->ir));
}

/* An expression for its effect: its value dropped; a comma's values each in turn. */
static bool ta_tree_expression_statement(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count == 0) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    for (uint32_t i = 0; i < values.count; ++i) {
        uint32_t value = values.nodes[i];
        uint8_t type = ir->nodes[value].type;
        ta_ir_attach(ir, sequence, type == TA_VOID || type == TA_IR_NEVER ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}));
    }
    return ta_tree_push(lowering, sequence);
}

/* The function's result so far: the returns' common type, tagged where two differ (d-summaries).
 * A return through a finally keeps its value in a local until the finally has run. */
static bool ta_tree_return(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    uint32_t value = values.count ? values.nodes[0] : ta_tree_undefined(ir);
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return false;
    const ta_function *function = lowering->body->function;
    bool crosses = ta_tree_crosses(lowering, UINT32_MAX);
    uint32_t keep = UINT32_MAX;
    if (crosses) {
        uint8_t kept = function->infer_result ? TA_DYNAMIC : function->result_type;
        if (kept == TA_VOID || (keep = ta_tree_temporary(lowering, kept)) == UINT32_MAX) return false;
        value = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = keep, .variable = kept, .value = value});
        type = kept;
    }
    if (!function->infer_result) {
        if (type != function->result_type && function->result_type != TA_DYNAMIC) return false;
    } else if (lowering->returns == 0) {
        lowering->returns = type;
    } else if (lowering->returns != type) {
        lowering->returns = TA_DYNAMIC;
    }
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (!crosses) return ta_tree_push(lowering, ta_ir_return(ir, (ta_ir_return_fields){.site = site, .value = value}));
    uint32_t jump = ta_tree_jump(lowering, &(ta_tree_exit){.floor = UINT32_MAX, .value = ta_tree_get(ir, keep, type), .site = site});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){value, jump}, 2}}));
}

/* throw: the value, tagged, as the exception's (the program then has its exception tag). */
static bool ta_tree_throw(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != 1) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t value = ta_ir_box(ir, values.nodes[0], site);
    lowering->program->exception_tag = true;
    return ta_tree_push(lowering, ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .site = site, .values = {&value, 1}}));
}

/* let, const and var: each declarator a statement of its own, the declaration their sequence. */
static bool ta_tree_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_block(lowering, frame);
}

/* A name bound to its initializer's value, in a new local of the value's type; undefined without
 * one. The name is the pattern family's binding target; only a single name is lowered here. */
static bool ta_tree_declarator_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage type = frame->node;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_type, &type)) return false;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_value;
    return true;
}

static bool ta_tree_declarator_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    tinyparse_tree_cursor_storage kind = lowering->frames[lowering->frame_count - 2].node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_kind, &kind)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&kind);
    /* A var without an initializer does nothing here: its local was declared at the function's
     * start (ta_tree_hoist). const without one is an early error, which the token compiler reports. */
    if (values.count == 0 && symbol == TA_GRAMMAR_kw_var) return ta_tree_push(lowering, ta_tree_nothing(&lowering->ir));
    if (values.count == 0 && symbol != TA_GRAMMAR_kw_let) return false;
    ta_tree_bind_request request = {.value = values.count ? values.nodes[0] : 0,
        .kind = symbol == TA_GRAMMAR_kw_let ? TA_TREE_BIND_LET : symbol == TA_GRAMMAR_kw_var ? TA_TREE_BIND_VAR : TA_TREE_BIND_CONST};
    request.target = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &request.target)) return false;
    return ta_tree_bind(lowering, &request);
}

/* ---- if. */

/* else: its statement as the if's second arm. */
static bool ta_tree_else(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_push(lowering, ta_ir_else(&lowering->ir, (ta_ir_else_fields){.body = ta_tree_values(lowering, frame)}));
}

static bool ta_tree_if(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 2) return false;
    uint32_t alternative = ir->nodes[values.nodes[values.count - 1]].kind == TA_IR_ELSE ? values.nodes[--values.count] : 0;
    uint32_t condition = ta_tree_truth(lowering, values.nodes[0], ta_tree_site(lowering, &frame->node));
    bool never = alternative != 0 && ta_tree_never(ir, values.nodes[values.count - 1]) && ta_tree_never(ir, ir->nodes[alternative].last);
    uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {values.nodes + 1, values.count - 1}});
    return condition != 0 &&
        ta_tree_push(lowering, ta_ir_if(ir, (ta_ir_if_fields){.type = never ? TA_IR_NEVER : TA_VOID, .condition = condition,
                                                              .consequent = consequent, .alternative = alternative}));
}

/* ---- Loops and labels. A loop's frame holds its break block and its continue block. */

static bool ta_tree_loop_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    frame->state[0] = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    frame->state[1] = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    return frame->state[1] != 0;
}

/* The loop that runs the body in its continue block: test (0 for none) before it or after it,
 * then the steps, then again. */
typedef struct {
    ta_ir_children head, body, steps; /* head: a for-in's or for-of's step, before the body */
    uint32_t test;
    bool after, bare; /* bare: the loop without its break block, which the caller fills */
} ta_tree_loop_parts;

static uint32_t ta_tree_build_loop(ta_tree_lowering *lowering, const ta_tree_frame *frame, const ta_tree_loop_parts *parts)
{
    ta_ir *ir = &lowering->ir;
    uint32_t exit = frame->state[0], next = frame->state[1];
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t site = ta_tree_site(lowering, &frame->node);
    ta_ir_attach_all(ir, loop, parts->head);
    if (parts->test && !parts->after)
        ta_ir_attach(ir, loop, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = exit, .condition = ta_tree_falsity(lowering, parts->test, site)}));
    ta_ir_attach_all(ir, next, parts->body);
    ta_ir_attach(ir, loop, next);
    ta_ir_attach_all(ir, loop, parts->steps);
    if (parts->after)
        ta_ir_attach(ir, loop, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = loop, .condition = ta_tree_truth(lowering, parts->test, site)}));
    else ta_ir_attach(ir, loop, ta_ir_br(ir, (ta_ir_br_fields){.label = loop}));
    if (!parts->after && !ir->failed) ir->nodes[loop].type = TA_IR_NEVER; /* it ends with its branch back */
    if (parts->bare) return ir->failed ? 0 : loop;
    ta_ir_attach(ir, exit, loop);
    ta_tree_settle(ir, exit);
    return ir->failed ? 0 : exit;
}

static bool ta_tree_while(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 1) return false;
    return ta_tree_push(lowering, ta_tree_build_loop(lowering, frame, &(ta_tree_loop_parts){
        .test = values.nodes[0], .body = {values.nodes + 1, values.count - 1}}));
}

static bool ta_tree_do(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 1) return false;
    return ta_tree_push(lowering, ta_tree_build_loop(lowering, frame, &(ta_tree_loop_parts){
        .test = values.nodes[values.count - 1], .body = {values.nodes, values.count - 1}, .after = true}));
}

/* The classical for's head, lowered part by part: it leaves three values, the initialization, the
 * test (an i32 1 for none) and the update. */
static bool ta_tree_for_head(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    frame->visit = TA_TREE_NONE;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    uint32_t part = 0, starts[3] = {lowering->value_count, 0, 0};
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_TOKEN_SEMICOLON || symbol == TA_GRAMMAR_lexical_declaration_noterm ||
            symbol == TA_GRAMMAR_variable_declaration_noterm) {
            if (symbol != TA_GRAMMAR_TOKEN_SEMICOLON && !ta_tree_lower(lowering, &child)) return false;
            if (part == 2) return false;
            starts[++part] = lowering->value_count;
            continue;
        }
        if (symbol == TA_GRAMMAR_TOKEN_COMMA || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
            symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment) continue;
        if (!ta_tree_lower(lowering, &child)) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (part != 2) return false;
    uint32_t end = lowering->value_count;
    /* Each part's values as statements; the test's last one is its value. */
    uint32_t parts[3];
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t from = starts[i], to = i == 2 ? end : starts[i + 1];
        uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        uint32_t last = to;
        if (i == 1 && to > from) last = to - 1;
        for (uint32_t at = from; at < last; ++at) {
            uint32_t value = lowering->values[at];
            uint8_t type = ir->nodes[value].type;
            ta_ir_attach(ir, sequence, type == TA_VOID || type == TA_IR_NEVER ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}));
        }
        parts[i] = sequence;
        if (i == 1) {
            uint32_t test = last < to ? lowering->values[last] : ta_tree_integer(ir, 1);
            if (ir->nodes[sequence].first) {
                uint8_t type = ir->nodes[test].type;
                ir->nodes[sequence].type = type;
                ta_ir_attach(ir, sequence, test);
            } else parts[i] = test;
        }
    }
    lowering->value_count = starts[0];
    for (uint32_t i = 0; i < 3; ++i)
        if (!ta_tree_push(lowering, parts[i])) return false;
    return true;
}

static bool ta_tree_for(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage head = frame->node;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&head)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_for_classic) break;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&head));
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_for_classic || values.count < 3) return false;
    uint32_t loop = ta_tree_build_loop(lowering, frame, &(ta_tree_loop_parts){
        .test = values.nodes[1], .body = {values.nodes + 3, values.count - 3}, .steps = {values.nodes + 2, 1}});
    return ta_tree_push(lowering, ta_tree_statements(lowering, (ta_ir_children){(uint32_t[]){values.nodes[0], loop}, 2}));
}

/* A labeled statement: a block a break to its label leaves. */
static bool ta_tree_labeled_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    frame->state[0] = ta_ir_block(&lowering->ir, (ta_ir_block_fields){.type = TA_VOID});
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_body;
    return frame->state[0] != 0;
}

static bool ta_tree_labeled(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_attach_all(&lowering->ir, frame->state[0], ta_tree_values(lowering, frame));
    ta_tree_settle(&lowering->ir, frame->state[0]);
    return ta_tree_push(lowering, frame->state[0]);
}

/* ---- switch: the discriminant in a local, the tests in order in the innermost block, each a
 * branch to the end of its case's block, where the case's statements begin. */

static bool ta_tree_switch_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    frame->state[0] = ta_ir_block(&lowering->ir, (ta_ir_block_fields){.type = TA_VOID});
    return frame->state[0] != 0;
}

/* A case: its test and its statements; the default: its statements alone. */
static bool ta_tree_switch_case(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t tests = frame->symbol == TA_GRAMMAR_switch_case ? 1 : 0;
    if (values.count < tests) return false;
    uint32_t statements = ta_tree_statements(lowering, (ta_ir_children){values.nodes + tests, values.count - tests});
    if (tests) return ta_tree_push(lowering, values.nodes[0]) && ta_tree_push(lowering, statements);
    return ta_tree_push(lowering, statements);
}

/* left === right, of a case's test. */
typedef struct {
    uint32_t left, right, site;
} ta_tree_comparison;

static uint32_t ta_tree_strict_equal(ta_ir *ir, ta_tree_comparison comparison)
{
    uint32_t left = comparison.left, right = comparison.right, site = comparison.site;
    uint8_t left_type = ir->nodes[left].type, right_type = ir->nodes[right].type;
    /* A tagged word that is not a number is a NaN in the f64 lane, which equals nothing: a number
     * compares with a tagged value as its bits read as an f64. */
    if ((left_type == TA_NUMBER || left_type == TA_DYNAMIC) && (right_type == TA_NUMBER || right_type == TA_DYNAMIC) &&
        (left_type == TA_NUMBER || right_type == TA_NUMBER)) {
        if (left_type == TA_DYNAMIC) left = ta_ir_unbox_number(ir, (ta_ir_unbox_number_parameters){.value = left, .site = site});
        if (right_type == TA_DYNAMIC) right = ta_ir_unbox_number(ir, (ta_ir_unbox_number_parameters){.value = right, .site = site});
        return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_F64_EQ, .type = TA_BOOLEAN, .left = left, .right = right});
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, left, site), ta_ir_box(ir, right, site)}, 2}});
}

static bool ta_tree_switch(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 1) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t discriminant = values.nodes[0];
    uint8_t type = ir->nodes[discriminant].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return false;
    uint32_t slot = ta_tree_temporary(lowering, type);
    if (slot == UINT32_MAX) return false;
    uint32_t exit = frame->state[0];
    ta_ir_attach(ir, exit, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = type, .value = discriminant}));
    /* The cases, in order: their tests and their statements. */
    tinyparse_tree_cursor_storage cases = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &cases) ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&cases)) return false;
    uint32_t at = 1, dispatch = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID}), inner = dispatch, fallback = 0;
    uint32_t statements = 0, ordinal = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&cases);
        if (symbol != TA_GRAMMAR_switch_case && symbol != TA_GRAMMAR_switch_default) continue;
        uint32_t test = 0;
        if (symbol == TA_GRAMMAR_switch_case) {
            if (at >= values.count) return false;
            test = values.nodes[at++];
        }
        if (at >= values.count) return false;
        /* The block before this case's statements: a branch to it starts them. */
        uint32_t block = ordinal == 0 ? dispatch : ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID, .body = {(uint32_t[]){inner, statements}, 2}});
        if (test) ta_ir_attach(ir, dispatch, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = block,
            .condition = ta_tree_strict_equal(ir, (ta_tree_comparison){ta_tree_get(ir, slot, type), test, site})}));
        else fallback = block;
        inner = block;
        statements = values.nodes[at++];
        ++ordinal;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&cases));
    if (at != values.count) return false;
    ta_ir_attach(ir, dispatch, ta_ir_br(ir, (ta_ir_br_fields){.label = fallback ? fallback : exit}));
    if (ordinal) {
        ta_ir_attach(ir, exit, inner);
        ta_ir_attach(ir, exit, statements);
    }
    ta_tree_settle(ir, exit);
    return ta_tree_push(lowering, exit);
}

/* ---- try. A try with a finally keeps, on its frame, the finally's entry block, its dispatch and
 * its two locals: the completion's kind and a thrown value. */

static bool ta_tree_try_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    lowering->program->exception_tag = true;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool finally = false;
    if (tinyparse_tree_cursor_goto_first_child(cursor))
        do finally = finally || ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_finally_clause;
        while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (!finally) return true;
    frame->state[0] = ta_tree_open_cleanup(lowering);
    return frame->state[0] != 0;
}

/* catch: its parameter bound to the caught value, which its try's frame keeps in a local. */
static bool ta_tree_catch_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_frame *owner = &lowering->frames[lowering->frame_count - 2];
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_body;
    uint32_t caught = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (caught == UINT32_MAX) return false;
    owner->state[1] = caught + 1;
    tinyparse_tree_cursor_storage parameter = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameter, &parameter)) return true;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&parameter) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&parameter) != TA_GRAMMAR_identifier) return false;
    uint32_t slot = ta_tree_declare(lowering, &parameter, TA_DYNAMIC);
    return slot != UINT32_MAX && ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = ta_tree_get(ir, caught, TA_DYNAMIC)}));
}

/* The body in a try_table whose catch leaves a block with the thrown value; where the body
 * completes, then, a branch past what handles it. */
static uint32_t ta_tree_guard(ta_ir *ir, uint32_t body, uint32_t completes)
{
    uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    ta_ir_attach(ir, caught, ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID,
                                                                         .body = {&body, 1}}));
    ta_ir_attach(ir, caught, completes);
    return caught;
}

static bool ta_tree_try(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t caught = frame->state[1];
    uint32_t expected = 1u + (caught != 0 ? 1u : 0u) + (frame->state[0] != 0 ? 1u : 0u);
    if (values.count != expected || expected == 1) return false;
    uint32_t inner = values.nodes[0];
    if (caught) {
        uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
        uint32_t guard = ta_tree_guard(ir, inner, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
        ta_ir_attach(ir, done, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = caught - 1, .variable = TA_DYNAMIC, .value = guard}));
        ta_ir_attach(ir, done, values.nodes[1]);
        inner = done;
    }
    if (frame->state[0] == 0) return ta_tree_push(lowering, inner);
    uint32_t entry = frame->state[0], dispatch = entry + 1;
    uint32_t kind = ir->nodes[entry].index, thrown = kind + 1;
    uint32_t normal = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_NORMAL)}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
    ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = thrown, .variable = TA_DYNAMIC, .value = ta_tree_guard(ir, inner, normal)}));
    ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_THROWN)}));
    /* After the finally: a thrown value thrown again, then each exit that came through. */
    uint32_t rethrow = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {(uint32_t[]){ta_tree_get(ir, thrown, TA_DYNAMIC)}, 1}});
    uint32_t thrown_test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, kind, TA_BOOLEAN), .right = ta_tree_integer(ir, TA_TREE_THROWN)});
    uint32_t again = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = thrown_test,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&rethrow, 1}})});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        entry, values.nodes[expected - 1], again, dispatch}, 4}}));
}

/* finally: its block, walked alone. */
static bool ta_tree_finally_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_body;
    return true;
}

static const ta_tree_case ta_tree_statement_rows[] = {
    {TA_GRAMMAR_statement_block, TA_TREE_WALKED, ta_tree_block_enter, ta_tree_block},
    {TA_GRAMMAR_expression_statement, TA_TREE_WALKED, ta_tree_semicolon, ta_tree_expression_statement},
    {TA_GRAMMAR_empty_statement, TA_TREE_WALKED, ta_tree_empty, NULL},
    {TA_GRAMMAR_debugger_statement, TA_TREE_WALKED, ta_tree_empty, NULL},
    {TA_GRAMMAR_return_statement, TA_TREE_WALKED, ta_tree_restricted, ta_tree_return},
    {TA_GRAMMAR_throw_statement, TA_TREE_WALKED, ta_tree_restricted, ta_tree_throw},
    {TA_GRAMMAR_lexical_declaration, TA_TREE_WALKED, ta_tree_semicolon, ta_tree_declaration},
    {TA_GRAMMAR_lexical_declaration_noterm, TA_TREE_WALKED, NULL, ta_tree_declaration},
    {TA_GRAMMAR_variable_declaration, TA_TREE_WALKED, ta_tree_semicolon, ta_tree_declaration},
    {TA_GRAMMAR_variable_declaration_noterm, TA_TREE_WALKED, NULL, ta_tree_declaration},
    {TA_GRAMMAR_variable_declarator, TA_TREE_WALKED, ta_tree_declarator_enter, ta_tree_declarator_leave},
    {TA_GRAMMAR_if_statement, TA_TREE_WALKED, NULL, ta_tree_if},
    {TA_GRAMMAR_else_clause, TA_TREE_WALKED, NULL, ta_tree_else},
    {TA_GRAMMAR_while_statement, TA_TREE_WALKED, ta_tree_loop_enter, ta_tree_while},
    {TA_GRAMMAR_do_statement, TA_TREE_WALKED, ta_tree_loop_enter, ta_tree_do},
    {TA_GRAMMAR_for_statement, TA_TREE_WALKED, ta_tree_loop_enter, ta_tree_for},
    {TA_GRAMMAR_for_classic, TA_TREE_WALKED, ta_tree_for_head, NULL},
    {TA_GRAMMAR_break_statement, TA_TREE_WALKED, ta_tree_branch, NULL},
    {TA_GRAMMAR_continue_statement, TA_TREE_WALKED, ta_tree_branch, NULL},
    {TA_GRAMMAR_labeled_statement, TA_TREE_WALKED, ta_tree_labeled_enter, ta_tree_labeled},
    {TA_GRAMMAR_switch_statement, TA_TREE_WALKED, ta_tree_switch_enter, ta_tree_switch},
    {TA_GRAMMAR_switch_body, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_switch_case, TA_TREE_WALKED, NULL, ta_tree_switch_case},
    {TA_GRAMMAR_switch_default, TA_TREE_WALKED, NULL, ta_tree_switch_case},
    {TA_GRAMMAR_try_statement, TA_TREE_WALKED, ta_tree_try_enter, ta_tree_try},
    {TA_GRAMMAR_catch_clause, TA_TREE_WALKED, ta_tree_catch_enter, ta_tree_block},
    {TA_GRAMMAR_finally_clause, TA_TREE_WALKED, ta_tree_finally_enter, NULL},
    {TA_GRAMMAR_parenthesized_expression, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_semi, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_return, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_let, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_const, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_var, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_if, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_else, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_while, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_do, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_for, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_break, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_continue, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_switch, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_case, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_default, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_try, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_catch, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_finally, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_throw, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_debugger, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_COLON, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_statement_cases = {ta_tree_statement_rows,
                                               sizeof ta_tree_statement_rows / sizeof ta_tree_statement_rows[0]};
