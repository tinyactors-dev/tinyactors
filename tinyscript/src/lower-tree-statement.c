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
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
    uint32_t slot = function->parameter_count + function->local_count;
    if (!ta_append_local_type(lowering->program->scratch, function, type)) return ta_tree_frame_full(lowering);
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
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GT, .type = TA_BOOLEAN,
                .left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_ABS, .type = TA_NUMBER, .operand = value}),
                .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
        default: return 0;
    }
}

static uint32_t ta_tree_falsity(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    uint32_t truth = ta_tree_truth(lowering, value, site);
    return truth == 0 ? 0 : ta_ir_unary(&lowering->ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = truth});
}

/* Whether a node never completes: a return, a throw, a branch, or a statement made of them. */
static bool ta_tree_never(const ta_ir *ir, uint32_t node)
{
    return node != 0 && ir->nodes[node].type == TA_IR_NEVER;
}

/* A value a statement does not use: a write that keeps its value writes only, as local.set, and
 * anything else is dropped. */
static uint32_t ta_tree_discard(ta_ir *ir, uint32_t value)
{
    if (ir->nodes[value].kind != TA_IR_LOCAL_TEE) return ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
    ir->nodes[value].kind = TA_IR_LOCAL_SET;
    ir->nodes[value].type = TA_VOID;
    return value;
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
        if ((ir->nodes[node].kind == TA_IR_BR || ir->nodes[node].kind == TA_IR_BR_IF || ir->nodes[node].kind == TA_IR_CASE) &&
            ir->nodes[node].target == label) return;
    ir->nodes[label].type = TA_IR_NEVER;
}

/* ---- Automatic semicolon insertion: the grammar's semi matches nothing where a semicolon is
 * missing, so a statement without one is taken only where ECMA-262 12.10 inserts it: before a
 * line break, a closing brace or the end of the source. Elsewhere it is an early error (a SyntaxError). */

/* Whether the source between two bytes breaks the line. */
static bool ta_tree_break_between(const ta_tree_lowering *lowering, uint32_t start, uint32_t end)
{
    return ta_has_line_break(lowering->text, start, end);
}

/* A token of the source: a leaf of its tree that is not trivia and not empty. */
typedef struct { uint32_t start, end; } ta_tree_token;

static bool ta_tree_token_leaf(const ta_tree_lowering *lowering, const tinyparse_tree_cursor *cursor)
{
    return tinyparse_tree_cursor_end_byte(cursor) > tinyparse_tree_cursor_start_byte(cursor) &&
        !ta_trivia_symbol(ta_symbol(lowering->syntax, cursor));
}

/* The next node in a walk of the tree from the cursor that does not enter it: its next sibling, or
 * its parent's; false past the last. */
static bool ta_tree_walk_past(tinyparse_tree_cursor *cursor)
{
    while (!tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    return true;
}

/* The source's first token that starts at or after byte; false when none does. */
static bool ta_tree_token_from(const ta_tree_lowering *lowering, uint32_t byte, ta_tree_token *token)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, lowering->syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (;;) {
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor), end = tinyparse_tree_cursor_end_byte(cursor);
        bool skipped = end <= byte || end == start || ta_trivia_symbol(ta_symbol(lowering->syntax, cursor));
        if (!skipped && tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        if (!skipped && start >= byte) {
            *token = (ta_tree_token){start, end};
            return true;
        }
        if (!ta_tree_walk_past(cursor)) return false;
    }
}

/* The end of the node's last token: the node reaches over the whitespace after it. */
static uint32_t ta_tree_last_token_end(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage storage = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t last = tinyparse_tree_cursor_start_byte(cursor), depth = 0;
    for (;;) {
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        if (ta_tree_token_leaf(lowering, cursor) && tinyparse_tree_cursor_end_byte(cursor) > last)
            last = tinyparse_tree_cursor_end_byte(cursor);
        for (;;) {
            if (depth == 0) return last;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return last;
            --depth;
        }
    }
}

static bool ta_tree_token_is(const ta_tree_lowering *lowering, ta_tree_token token, char spelled)
{
    return token.end == token.start + 1 && token.end <= lowering->text.length && lowering->text.data[token.start] == (uint8_t)spelled;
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
    /* Where no semicolon was written, the tree's nodes reach over the whitespace to the next token,
     * so the statement's text ends with the last token before that one. */
    ta_tree_token next;
    uint32_t last = ta_tree_last_token_end(lowering, node);
    if (!ta_tree_token_from(lowering, last, &next) || ta_tree_token_is(lowering, next, '}')) return true;
    return ta_tree_break_between(lowering, last, next.start);
}

/* A statement that ends with a semi: an early error where no semicolon would be inserted. */
static bool ta_tree_semicolon(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_tree_terminated(lowering, &frame->node)) return true;
    return ta_tree_early_error(lowering, &frame->node, "missing semicolon");
}

/* An expression statement: one that begins with function or class (async function, function*,
 * class) is an early error ([lookahead not in { {, function, async function, class, let [ }], 14.5). */
static bool ta_tree_expression_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage first = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&first;
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
    while (tinyparse_tree_cursor_goto_first_child(cursor) && tinyparse_tree_cursor_start_byte(cursor) == start) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_function_expression || symbol == TA_GRAMMAR_class_expression)
            return ta_tree_early_error(lowering, &frame->node, "an expression statement may not begin with function or class");
    }
    return ta_tree_semicolon(lowering, frame);
}

/* A restricted production (ECMA-262 12.10.1): no line break between the keyword and what follows
 * it in the same statement (return's value, throw's value, break's and continue's label). */
static bool ta_tree_restricted(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (!ta_tree_terminated(lowering, &frame->node)) return ta_tree_early_error(lowering, &frame->node, "missing semicolon");
    /* The token after the keyword, when it is still the statement's (it starts before the node's end,
     * which reaches over the whitespace to the next statement's first token), must be on the
     * keyword's line. A tree that holds `return\n1` as one statement, where ECMA-262 inserts a
     * semicolon, is refused; under a grammar that splits it, the check passes. */
    const tinyparse_tree_cursor *node = (const tinyparse_tree_cursor *)&frame->node;
    ta_tree_token keyword, next;
    if (!ta_tree_token_from(lowering, tinyparse_tree_cursor_start_byte(node), &keyword) ||
        !ta_tree_token_from(lowering, keyword.end, &next)) return true;
    if (next.start >= tinyparse_tree_cursor_end_byte(node) || ta_tree_token_is(lowering, next, ';')) return true;
    if (!ta_tree_break_between(lowering, keyword.end, next.start)) return true;
    /* throw takes its value on its own line (ECMA-262 14.14); return and break do not, and their
     * value or label is a statement of its own, which the tree did not make: refused. */
    return frame->symbol == TA_GRAMMAR_throw_statement ? ta_tree_early_error(lowering, &frame->node, "line break after throw") : false;
}

static bool ta_tree_return_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    lowering->result_literal = false;
    lowering->result_field_count = 0;
    return ta_tree_restricted(lowering, frame);
}

/* ---- The frames a branch looks for. */

static bool ta_tree_loop(uint16_t symbol)
{
    return symbol == TA_GRAMMAR_while_statement || symbol == TA_GRAMMAR_do_statement || symbol == TA_GRAMMAR_for_statement;
}

/* A cleanup: a try with a finally whose try block or catch is being walked, a for-of whose body
 * is (IteratorClose), or a block with using declarations (DisposeResources). A branch out of it goes through its entry block: the entry (a try's state[0],
 * a for-of's state[2]) holds, in its unused index, the first of its locals, the completion's kind
 * and then a thrown value; the dispatch is the node made right after the entry. */
static uint32_t ta_tree_cleanup_entry(const ta_tree_lowering *lowering, uint32_t frame)
{
    const ta_tree_frame *at = &(*ta_tree_frame_at(lowering, frame));
    uint16_t above = frame + 1 < lowering->frame_count ? (*ta_tree_frame_at(lowering, frame + 1)).symbol : 0;
    if (at->symbol == TA_GRAMMAR_try_statement) return above == TA_GRAMMAR_finally_clause ? 0 : at->state[0];
    if (at->symbol == TA_GRAMMAR_for_statement) return above == TA_GRAMMAR_for_in_of ? 0 : at->state[2];
    if (at->symbol == TA_GRAMMAR_statement_block) return at->state[2];
    /* An open array pattern's marker (lower-tree-pattern.c): a return closes its iterator. */
    if (at->symbol == TA_GRAMMAR_array_pattern) return at->state[2];
    return 0;
}

static bool ta_tree_cleanup(const ta_tree_lowering *lowering, uint32_t frame)
{
    return ta_tree_cleanup_entry(lowering, frame) != 0;
}

uint32_t ta_tree_open_cleanup(ta_tree_lowering *lowering)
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

static bool ta_tree_for_head_of(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, tinyparse_tree_cursor_storage *head);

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
            uint32_t value = exit->value;
            if (!exit->label && value != 0 && (value = ta_tree_assert_result(lowering, value)) == 0) return 0;
            node = exit->label ? ta_ir_br(ir, (ta_ir_br_fields){.label = exit->label}) :
                ta_ir_return(ir, (ta_ir_return_fields){.site = exit->site, .value = ta_tree_generator_result(lowering, value)});
        } else {
            uint32_t entry = ta_tree_cleanup_entry(lowering, cleanup);
            uint32_t dispatch = entry + 1, code = TA_TREE_FIRST_EXIT;
            for (uint32_t at = ir->nodes[dispatch].first; at != 0; at = ir->nodes[at].next) ++code;
            uint32_t slot = ir->nodes[entry].index;
            /* It never completes: it branches to the cleanup, whose dispatch takes the exit. */
            node = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){
                ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, (int32_t)code)}),
                ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
            then = ta_ir_then(ir, (ta_ir_then_fields){0});
            uint32_t test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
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

/* A multi-result return's plain layout literal fields were produced directly by the literal
 * lowering (lower-tree-expression.c), in layout order; the planner has verified every return
 * arm uses the same keys and order and no return crosses a cleanup. */
static uint32_t ta_tree_return_multi(ta_tree_lowering *lowering, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    const ta_ir_result_shape *shape = lowering->body->function->result_shape;
    if (shape == NULL || shape->count < 2 || !lowering->result_literal ||
        lowering->result_field_count != shape->count) return 0;
    uint32_t fields[TA_LITERAL_FIELDS];
    for (uint32_t index = 0; index < shape->count; ++index) fields[index] = lowering->result_fields[index];
    lowering->result_literal = false;
    lowering->result_field_count = 0;
    return ta_ir_return_multi(ir, (ta_ir_return_multi_fields){.site = site, .values = {fields, shape->count}});
}

/* A multi-result function returning a call's result: the call's planned lanes are the return's
 * fields. When the call's result plan declined and the call returned an object, its fields are
 * read by the result layout's names into the lanes, preserving ordinary object semantics. */
static uint32_t ta_tree_return_call_multi(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    const ta_ir_result_shape *shape = lowering->body->function->result_shape;
    if (shape == NULL || shape->count < 2 || shape->count > TA_LITERAL_FIELDS) return 0;
    const ta_tree_multi_result *result = ta_tree_multi_result_at(lowering, value);
    if (result != NULL && result->consumer == TA_SPECIALIZATION_CONSUMER_RETURN &&
        result->count == shape->count) {
        uint32_t fields[TA_LITERAL_FIELDS];
        for (uint32_t index = 0; index < shape->count; ++index) {
            fields[index] = ta_tree_multi_result_lane(lowering, result, index);
            if (fields[index] == 0) return 0;
        }
        uint32_t returned = ta_ir_return_multi(ir, (ta_ir_return_multi_fields){
            .site = site, .values = {fields, shape->count}});
        if (returned == 0) return 0;
        uint32_t body[2] = {value, returned};
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {body, 2}});
    }
    const ta_specialization_variant *spec = lowering->body->function->specialization;
    if (spec == NULL || spec->result.count != shape->count || spec->result.layout == NULL ||
        spec->result.layout->count != shape->count) return 0;
    uint32_t slot = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (slot == UINT32_MAX) return 0;
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = value});
    if (set == 0) return 0;
    uint32_t fields[TA_LITERAL_FIELDS];
    for (uint32_t index = 0; index < shape->count; ++index) {
        uint32_t receiver = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC});
        uint32_t key = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
            .i32 = (int32_t)spec->result.layout->names[index], .type = TA_STRING});
        uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_VALUE_READ_FIELD, .type = TA_DYNAMIC, .site = site,
            .arguments = {(uint32_t[]){receiver, key}, 2}});
        if (receiver == 0 || key == 0 || read == 0) return 0;
        if (shape->types[index] != TA_DYNAMIC)
            read = ta_tree_callback_value(&(ta_callback_value_request){lowering, read, TA_DYNAMIC,
                shape->types[index], site});
        if (read == 0) return 0;
        fields[index] = read;
    }
    uint32_t returned = ta_ir_return_multi(ir, (ta_ir_return_multi_fields){
        .site = site, .values = {fields, shape->count}});
    if (returned == 0) return 0;
    uint32_t body[2] = {set, returned};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {body, 2}});
}

uint32_t ta_tree_returning(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint8_t contract = ta_tree_result_contract(lowering);
    if (lowering->body->function->result_shape != NULL) return 0;
    if (!ta_tree_crosses(lowering, UINT32_MAX)) {
        if (value != 0 && (value = ta_tree_assert_result(lowering, value)) == 0) return 0;
        return ta_ir_return(ir, (ta_ir_return_fields){.site = site, .value = ta_tree_generator_result(lowering, value)});
    }
    /* Keep the raw pending completion until every finally has had the chance to replace it. */
    uint8_t kept = contract ? TA_DYNAMIC : lowering->body->function->result_type;
    uint32_t keep = kept == TA_VOID ? UINT32_MAX : ta_tree_temporary(lowering, kept);
    if (keep == UINT32_MAX) return 0;
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = keep, .variable = kept, .value = value});
    uint32_t jump = ta_tree_jump(lowering, &(ta_tree_exit){.floor = UINT32_MAX, .value = ta_tree_get(ir, keep, kept), .site = site});
    return jump == 0 ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[jump].type, .body = {(uint32_t[]){set, jump}, 2}});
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
        uint16_t symbol = (*ta_tree_frame_at(lowering, at)).symbol;
        if (name.length) {
            if (symbol != TA_GRAMMAR_labeled_statement || !ta_equal(ta_tree_label(lowering, &(*ta_tree_frame_at(lowering, at)).node), name)) continue;
            if (!continues) {
                target = at;
                break;
            }
            uint32_t loop = at + 1;
            while (loop < lowering->frame_count && (*ta_tree_frame_at(lowering, loop)).symbol == TA_GRAMMAR_labeled_statement) ++loop;
            if (loop < lowering->frame_count && ta_tree_loop((*ta_tree_frame_at(lowering, loop)).symbol)) target = loop;
            break;
        }
        if (ta_tree_loop(symbol) || (!continues && symbol == TA_GRAMMAR_switch_statement)) {
            target = at;
            break;
        }
    }
    /* No such label or loop is an early error (ECMA-262 14.15.1, 14.16.1). */
    if (target == UINT32_MAX)
        return ta_tree_early_error(lowering, &frame->node, name.length ? (continues ? "continue to a label that names no loop" : "undefined label") : continues ? "continue outside a loop" : "break outside a loop or switch");
    uint32_t label = (*ta_tree_frame_at(lowering, target)).state[continues ? 1 : 0];
    /* A for-of's own break closes its iterator: it leaves through the for-of's cleanup too. A
     * classic for's break stays inside its using scope, which then ends normally. */
    tinyparse_tree_cursor_storage head;
    bool closes = ta_tree_cleanup(lowering, target) && ((*ta_tree_frame_at(lowering, target)).symbol != TA_GRAMMAR_for_statement ||
        (ta_tree_for_head_of(lowering, &ta_tree_frame_at(lowering, target)->node, &head) &&
            ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_for_in_of));
    uint32_t floor = !continues && closes ? target - 1 : target;
    frame->visit = TA_TREE_NONE;
    uint32_t jump = ta_tree_jump(lowering, &(ta_tree_exit){.floor = floor, .label = label});
    /* Out of a finally, eval code's completion value is the finally's own (undefined when it gave
     * none): the try's is UpdateEmpty of the finally's break or continue with undefined (14.15.3),
     * which no statement between it and its target replaces. It goes to the completion local of the
     * target's level, the one outside the outermost finally it leaves. */
    uint32_t outside = UINT32_MAX;
    for (uint32_t at = lowering->frame_count; lowering->completes && at-- > target + 1;)
        if ((*ta_tree_frame_at(lowering, at)).symbol == TA_GRAMMAR_finally_clause) outside = (*ta_tree_frame_at(lowering, at)).state[0];
    if (outside != UINT32_MAX && jump) {
        ta_ir *ir = &lowering->ir;
        uint32_t value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->completion, .type = TA_DYNAMIC});
        jump = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[jump].type, .body = {(uint32_t[]){
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = outside, .variable = TA_DYNAMIC, .value = value}), jump}, 2}});
    }
    return ta_tree_push(lowering, jump);
}

/* ---- Blocks, declarations and simple statements. */

/* The function's var bindings, declared at its start and set to undefined (a fresh local holds 0
 * bits), so a use before the declaration reads them. */
/* The function's direct reads of its let, const, class and using bindings that come before their
 * declarations in the source: in their dead zone whenever they run, since a block's statements run
 * in order and a loop inside it runs whole before or after the declaration (14.3.1). Each throws a
 * ReferenceError (the dead-read list); a captured binding's cell checks its own. */
static bool ta_tree_early_reads(ta_tree_lowering *lowering)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_function *function = &resolved->functions[lowering->function];
    for (uint32_t i = ta_tree_first_reference(resolved, function->start);
         i < resolved->reference_count && resolved->references[i].start < function->end; ++i) {
        const ta_resolved_reference *reference = &resolved->references[i];
        if (reference->function != lowering->function || reference->binding == TA_RESOLVE_NONE) continue;
        const ta_resolved_binding *entry = &resolved->bindings[reference->binding];
        if (entry->captured || reference->start >= entry->start ||
            (entry->kind != TA_BIND_LET && entry->kind != TA_BIND_CONST && entry->kind != TA_BIND_CLASS)) continue;
        bool listed = false;
        for (uint32_t j = 0; j < lowering->dead_reads.count; ++j) listed = listed || lowering->dead_reads.slots[j] == reference->start;
        if (!listed && !ta_tree_keep_slot(lowering, &lowering->dead_reads, reference->start)) return false;
    }
    return true;
}

static bool ta_tree_hoist(ta_tree_lowering *lowering)
{
    const ta_resolved_source *resolved = lowering->resolved;
    ta_ir *ir = &lowering->ir;
    if (!ta_tree_early_reads(lowering)) return false;
    uint32_t scope = resolved->functions[lowering->function].scope;
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        if (resolved->bindings[binding].kind != TA_BIND_VAR) continue;
        /* A captured var's cell is made by the prologue, holding undefined: that is its declaration. */
        if (resolved->bindings[binding].captured) continue;
        if (resolved->bindings[binding].definite_end) continue;
        /* A var declared again names the same variable, which it does not set (ECMA-262 14.3.2.1). */
        uint32_t again;
        if (!ta_tree_redeclare(lowering, binding, &again)) return false;
        if (again != UINT32_MAX) continue;
        uint32_t slot = ta_tree_declare_binding(lowering, binding, TA_DYNAMIC);
        if (slot == UINT32_MAX || !ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = ta_tree_undefined(ir)}))) return false;
    }
    return true;
}

static bool ta_tree_block_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* A function's body hoists its vars, and the prologue made its function declarations; a
     * module's top-level block has no vars of its own (they are module bindings). Any other block,
     * a script's top-level ones included, makes its function declarations as it is entered
     * (ta_tree_block_functions, lower-tree-function.c). */
    if (lowering->frame_count != 1 || lowering->function == TA_RESOLVE_NONE) return ta_tree_block_functions(lowering, frame);
    return ta_tree_hoist(lowering);
}

/* A block: its statements in order, as one statement. */
static bool ta_tree_block(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_push(lowering, ta_tree_statements(lowering, ta_tree_values(lowering, frame)));
}

/* A statement that does nothing: an empty one, debugger with no debugger attached. */
static bool ta_tree_empty(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (frame->symbol == TA_GRAMMAR_debugger_statement && !ta_tree_terminated(lowering, &frame->node)) return ta_tree_early_error(lowering, &frame->node, "missing semicolon");
    frame->visit = TA_TREE_NONE;
    return ta_tree_push(lowering, ta_tree_nothing(&lowering->ir));
}

/* TypeScript's namespace N { ... } and module N { ... }, and import A = ...: a namespace of types only
 * is erased; one with values, and an import alias or require, compile to objects and calls in tsc's
 * emit, which erasable TypeScript leaves out. */
static bool ta_tree_namespace(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_type_namespace(lowering->syntax, &frame->node)) return ta_tree_empty(lowering, frame);
    return ta_tree_unsupported(lowering, &frame->node, frame->symbol == TA_GRAMMAR_import_alias ?
        "import =, which erasable TypeScript leaves out" :
        "a namespace with values, which erasable TypeScript leaves out (a namespace of types only is erased)");
}

/* declare inside a block or a function: tsc's error (a modifier where none may appear). The module
 * walk skips one at the top level, exported or not. */
static bool ta_tree_nested_ambient(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_early_error(lowering, &frame->node, "declare cannot appear inside a block or a function");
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
        /* Eval code keeps the statement's value: its completion value (ta_tree_completion_write). */
        if (i + 1 == values.count && lowering->completes) {
            uint32_t write = ta_tree_completion_write(lowering, value);
            if (write == 0) return false;
            ta_ir_attach(ir, sequence, write);
            continue;
        }
        ta_ir_attach(ir, sequence, type == TA_VOID || type == TA_IR_NEVER ? value : ta_tree_discard(ir, value));
    }
    return ta_tree_push(lowering, sequence);
}

/* The function's result so far: the returns' common type, tagged where two differ (d-summaries).
 * A return through a finally keeps its value in a local until the finally has run. */
/* Whether a return is in the body of a try statement that has a catch clause. */
static bool ta_tree_return_caught(const ta_tree_lowering *lowering)
{
    for (uint32_t at = lowering->frame_count - 1; at-- > 0;) {
        if ((*ta_tree_frame_at(lowering, at)).symbol != TA_GRAMMAR_try_statement ||
            (*ta_tree_frame_at(lowering, at + 1)).symbol != TA_GRAMMAR_statement_block) continue;
        tinyparse_tree_cursor_storage child = (*ta_tree_frame_at(lowering, at)).node;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        do if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_catch_clause) return true;
        while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    }
    return false;
}

/* A return in a derived constructor's try that catches: a derived constructor checks what it
 * returns once its body has ended (10.2.2 [[Construct]] step 10), so no catch of its may catch the
 * TypeError. Every other return makes the check where it is (ta_tree_class_returns); this one keeps
 * its value and leaves the block the body runs in, through any finally on the way (ta_tree_jump),
 * to the body's one return after it (ta_tree_build). */
static bool ta_tree_derived_return(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t value = values.count ? values.nodes[0] : ta_tree_undefined(ir);
    if (value == 0) return false;
    if (ir->nodes[value].type == TA_IR_NEVER) return ta_tree_push(lowering, value);
    if (ir->nodes[value].type == TA_VOID)
        value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){value, ta_tree_undefined(ir)}, 2}});
    if (lowering->derived_exit == 0) {
        ta_function *function = lowering->body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (!ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return ta_tree_frame_full(lowering), false;
        lowering->derived_kept = slot + 1;
        lowering->derived_exit = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID, .site = site});
    }
    lowering->returns = TA_DYNAMIC;
    uint32_t keep = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->derived_kept - 1, .variable = TA_DYNAMIC,
        .value = ta_ir_box(ir, value, site)});
    uint32_t jump = ta_tree_jump(lowering, &(ta_tree_exit){.floor = UINT32_MAX, .label = lowering->derived_exit, .site = site});
    return jump != 0 && ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER,
        .body = {(uint32_t[]){keep, jump}, 2}}));
}

static bool ta_tree_return(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (lowering->this_cell != 0 && !(lowering->body->lexical != NULL && (lowering->body->lexical->arrow || lowering->body->lexical->eval_frame)) &&
        ta_tree_return_caught(lowering))
        return ta_tree_derived_return(lowering, frame);
    /* A Script or a Module holds no return (ECMA-262 16.1.1, 16.2.1.1: [~Return]). */
    if (lowering->function == TA_RESOLVE_NONE || ta_tree_eval_code(lowering, false))
        return ta_tree_early_error(lowering, &frame->node, "return outside a function");
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    uint32_t value = values.count ? values.nodes[0] : ta_tree_undefined(ir);
    if (value == 0) return false;
    /* An async generator's return with an expression awaits it before the generator completes
     * (15.6.2's ReturnStatement evaluation, step 3: Await in an async generator); a bare return does not. */
    const ta_function *returning = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
    if (values.count && returning->async_generator && lowering->body->generator &&
        ir->nodes[value].type != TA_IR_NEVER && ir->nodes[value].type != TA_VOID &&
        (value = ta_tree_await(lowering, value, ta_tree_site(lowering, &frame->node))) == 0) return false;
    uint8_t type = ir->nodes[value].type;
    /* return f() of a call that never completes (it throws): the call alone, nothing returned. */
    if (type == TA_IR_NEVER) {
        lowering->result_literal = false;
        lowering->result_field_count = 0;
        return ta_tree_push(lowering, value);
    }
    if (lowering->body->function->result_shape != NULL) {
        if (!values.count || ta_tree_crosses(lowering, UINT32_MAX)) return false;
        uint32_t multi_site = ta_tree_site(lowering, &frame->node);
        uint32_t returned = lowering->result_literal ? ta_tree_return_multi(lowering, multi_site) :
            ta_tree_return_call_multi(lowering, value, multi_site);
        return returned != 0 && ta_tree_push(lowering, returned);
    }
    /* A function annotated void: return; (and return f() of a call with no value) returns nothing; a
     * value lowers it again with a tagged result, which JavaScript returns whatever the annotation. */
    const ta_function *annotated = lowering->body->function;
    if (!annotated->infer_result && annotated->result_type == TA_VOID) {
        if (values.count && type != TA_VOID) return ta_tree_widen_result(lowering);
        uint32_t site = ta_tree_site(lowering, &frame->node);
        uint32_t exit = ta_tree_crosses(lowering, UINT32_MAX) ?
            ta_tree_jump(lowering, &(ta_tree_exit){.floor = UINT32_MAX, .site = site}) :
            ta_ir_return(ir, (ta_ir_return_fields){.site = site});
        if (exit == 0) return false;
        if (!values.count) return ta_tree_push(lowering, exit);
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[exit].type,
            .body = {(uint32_t[]){value, exit}, 2}}));
    }
    /* return f() of a call with no value: the call, then undefined. */
    if (type == TA_VOID) {
        value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){value, ta_tree_undefined(ir)}, 2}});
        type = TA_DYNAMIC;
    }
    if (ta_tree_result_contract(lowering) || returning->result_optional)
        return ta_tree_push(lowering, ta_tree_returning(lowering, value, ta_tree_site(lowering, &frame->node)));
    const ta_function *function = lowering->body->function;
    /* Non-scalar annotations remain representation hints, not contracts. */
    if (!function->infer_result && type == TA_DYNAMIC && function->result_type != TA_VOID && function->result_type != TA_DYNAMIC)
        return ta_tree_widen_result(lowering);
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
    if (!crosses) return ta_tree_push(lowering, ta_ir_return(ir, (ta_ir_return_fields){.site = site,
        .value = ta_tree_generator_result(lowering, value)}));
    uint32_t jump = ta_tree_jump(lowering, &(ta_tree_exit){.floor = UINT32_MAX, .value = ta_tree_get(ir, keep, type), .site = site});
    return jump != 0 && ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[jump].type,
        .body = {(uint32_t[]){value, jump}, 2}}));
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

/* A declarator: its name bound to its initializer's value, undefined without one, through the
 * patterns' ta_tree_bind; a type annotation and a definite-assignment ! are erased. */
static bool ta_tree_declarator_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_value;
    return true;
}

static bool ta_tree_using_declarator(ta_tree_lowering *lowering, ta_tree_frame *frame);
static uint32_t ta_tree_using_head_count(const ta_tree_lowering *lowering, const ta_tree_frame *frame, bool *awaits);
static uint32_t ta_tree_using_resets(ta_ir *ir, const ta_tree_frame *frame, uint32_t count);
static bool ta_tree_async_body(const ta_tree_lowering *lowering);
static uint32_t ta_tree_using_form(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
static bool ta_tree_async_body(const ta_tree_lowering *lowering);

typedef enum {
    TA_DEFINITE_NONE = 0,
    TA_DEFINITE_ASSIGNED = 1,
    TA_DEFINITE_DIVERGES = 2,
    TA_DEFINITE_BLOCKED = 3,
} ta_definite_outcome;

typedef struct {
    uint32_t binding;
    uint32_t start;
    uint32_t end;
} ta_binding_span;

static bool ta_tree_span_mentions(const ta_resolved_source *resolved, const ta_binding_span *span)
{
    for (uint32_t i = ta_tree_first_reference(resolved, span->start);
         i < resolved->reference_count && resolved->references[i].start < span->end; ++i)
        if (resolved->references[i].binding == span->binding) return true;
    return false;
}

static bool ta_tree_statement_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_TOKEN_LEFT_BRACE || symbol == TA_GRAMMAR_TOKEN_RIGHT_BRACE ||
           symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
           symbol == TA_GRAMMAR_block_comment || symbol == TA_GRAMMAR_semi ||
           symbol == TA_GRAMMAR_TOKEN_SEMICOLON || symbol == TA_GRAMMAR_kw_else;
}

static bool ta_tree_first_statement_child(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_tree_statement_trivia(ta_symbol(syntax, cursor)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    return true;
}

static bool ta_tree_next_statement_sibling(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    while (tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (!ta_tree_statement_trivia(ta_symbol(syntax, cursor))) return true;
    return false;
}

static bool ta_tree_is_widened(const ta_tree_lowering *lowering, uint32_t binding)
{
    for (uint32_t i = 0; i < lowering->widening->count; ++i)
        if (lowering->widening->bindings[i] == binding) return true;
    return false;
}

static uint32_t ta_tree_reference_binding(const ta_resolved_source *resolved, uint32_t start)
{
    uint32_t found = ta_resolve_find(
        (ta_resolve_table){resolved->references, resolved->reference_count, sizeof(ta_resolved_reference)}, start);
    return found == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[found].binding;
}

static bool ta_tree_assigns_binding(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *statement,
    uint32_t binding)
{
    tinyparse_tree_cursor_storage expression = *statement;
    if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&expression)) return false;
    tinyparse_tree_cursor_storage extra = expression;
    if (ta_tree_next_statement_sibling(lowering->syntax, (tinyparse_tree_cursor *)&extra)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&expression) == TA_GRAMMAR_expression) {
        if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&expression)) return false;
        extra = expression;
        if (ta_tree_next_statement_sibling(lowering->syntax, (tinyparse_tree_cursor *)&extra)) return false;
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&expression) != TA_GRAMMAR_assignment_expression)
        return false;
    tinyparse_tree_cursor_storage left = expression, operator = expression, right = expression;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_right, &right))
        return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator) != TA_GRAMMAR_TOKEN_EQUALS ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&left) != TA_GRAMMAR_identifier)
        return false;
    uint32_t target = ta_tree_reference_binding(lowering->resolved,
        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&left));
    if (target != binding) return false;
    return !ta_tree_span_mentions(lowering->resolved, &(ta_binding_span){
        binding,
        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&right),
        tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&right),
    });
}

enum { TA_DEFINITE_DEPTH = 16, TA_DEFINITE_STEP_BLOCK = 0, TA_DEFINITE_STEP_THEN = 1, TA_DEFINITE_STEP_ELSE = 2 };

typedef struct {
    tinyparse_tree_cursor_storage cursor;
    uint8_t step;
    uint8_t saved;
} ta_definite_frame;

static ta_definite_outcome ta_tree_definite_assign_check(const ta_tree_lowering *lowering,
    const tinyparse_tree_cursor_storage *root, uint32_t binding)
{
    ta_definite_frame stack[TA_DEFINITE_DEPTH];
    uint32_t depth = 0;
    tinyparse_tree_cursor_storage current = *root;
    bool has_current = true;
    ta_definite_outcome outcome = TA_DEFINITE_NONE;

    for (;;) {
        if (has_current) {
            uint32_t start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&current);
            uint32_t end = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&current);
            ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&current);
            if (!ta_tree_span_mentions(lowering->resolved, &(ta_binding_span){binding, start, end})) {
                outcome = symbol == TA_GRAMMAR_return_statement || symbol == TA_GRAMMAR_throw_statement
                    ? TA_DEFINITE_DIVERGES : TA_DEFINITE_NONE;
                has_current = false;
            } else if (symbol == TA_GRAMMAR_expression_statement) {
                outcome = ta_tree_assigns_binding(lowering, &current, binding) ? TA_DEFINITE_ASSIGNED : TA_DEFINITE_BLOCKED;
                has_current = false;
            } else if (symbol == TA_GRAMMAR_statement_block) {
                tinyparse_tree_cursor_storage child = current;
                if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&child)) {
                    outcome = TA_DEFINITE_NONE;
                    has_current = false;
                } else if (depth == TA_DEFINITE_DEPTH) {
                    return TA_DEFINITE_BLOCKED;
                } else {
                    stack[depth++] = (ta_definite_frame){.cursor = child, .step = TA_DEFINITE_STEP_BLOCK};
                    current = child;
                }
            } else if (symbol == TA_GRAMMAR_if_statement) {
                tinyparse_tree_cursor_storage condition = current, consequence = current, alternative = current;
                if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_condition, &condition) ||
                    !ta_tree_child(lowering, TA_GRAMMAR_FIELD_consequence, &consequence) ||
                    ta_tree_span_mentions(lowering->resolved, &(ta_binding_span){
                        binding,
                        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&condition),
                        tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&condition)})) {
                    outcome = TA_DEFINITE_BLOCKED;
                    has_current = false;
                } else if (depth == TA_DEFINITE_DEPTH) {
                    return TA_DEFINITE_BLOCKED;
                } else {
                    bool has_else = false;
                    tinyparse_tree_cursor_storage scan = current;
                    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&scan)) {
                        do {
                            if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&scan) == TA_GRAMMAR_else_clause) {
                                alternative = scan;
                                has_else = ta_tree_child(lowering, TA_GRAMMAR_FIELD_alternative, &alternative);
                                break;
                            }
                        } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&scan));
                    }
                    if (has_else) {
                        stack[depth++] = (ta_definite_frame){.cursor = alternative, .step = TA_DEFINITE_STEP_THEN};
                        current = consequence;
                    } else {
                        stack[depth++] = (ta_definite_frame){.step = TA_DEFINITE_STEP_ELSE, .saved = TA_DEFINITE_NONE};
                        current = consequence;
                    }
                }
            } else {
                outcome = TA_DEFINITE_BLOCKED;
                has_current = false;
            }
            continue;
        }
        if (depth == 0) return outcome;
        ta_definite_frame *top = &stack[depth - 1];
        if (top->step == TA_DEFINITE_STEP_BLOCK) {
            if (outcome != TA_DEFINITE_NONE) {
                --depth;
            } else if (ta_tree_next_statement_sibling(lowering->syntax, (tinyparse_tree_cursor *)&top->cursor)) {
                current = top->cursor;
                has_current = true;
            } else {
                --depth;
                outcome = TA_DEFINITE_NONE;
            }
        } else if (top->step == TA_DEFINITE_STEP_THEN) {
            if (outcome == TA_DEFINITE_BLOCKED) {
                --depth;
            } else {
                top->saved = (uint8_t)outcome;
                top->step = TA_DEFINITE_STEP_ELSE;
                current = top->cursor;
                has_current = true;
            }
        } else {
            uint8_t left = top->saved;
            --depth;
            if (left == TA_DEFINITE_BLOCKED || outcome == TA_DEFINITE_BLOCKED)
                outcome = TA_DEFINITE_BLOCKED;
            else if (left == TA_DEFINITE_DIVERGES && outcome == TA_DEFINITE_DIVERGES)
                outcome = TA_DEFINITE_DIVERGES;
            else if ((left == TA_DEFINITE_ASSIGNED || left == TA_DEFINITE_DIVERGES) &&
                     (outcome == TA_DEFINITE_ASSIGNED || outcome == TA_DEFINITE_DIVERGES))
                outcome = TA_DEFINITE_ASSIGNED;
            else
                outcome = TA_DEFINITE_NONE;
        }
    }
}

/* Unboxes an uninitialized `let x: number;` or `let ok: boolean;` when definitely assigned before
 * any read in its enclosing block, not captured, and not widened; 0 leaves it dynamic undefined. */
static uint32_t ta_tree_uninitialized_typed_let(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *target)
{
    if (lowering->function == TA_RESOLVE_NONE || lowering->frame_count < 3) return 0;
    const ta_resolved_source *resolved = lowering->resolved;
    if (resolved == NULL || resolved->functions[lowering->function].sees_eval) return 0;
    tinyparse_tree_cursor_storage name = *target;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_binding_target) {
        if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&name)) return 0;
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) != TA_GRAMMAR_identifier) return 0;
    uint32_t binding = ta_tree_declared(lowering, &name);
    if (binding == TA_RESOLVE_NONE || ta_tree_is_widened(lowering, binding) || ta_tree_module_binding(lowering, binding))
        return 0;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->kind != TA_BIND_LET || entry->captured) return 0;
    const ta_tree_frame *parent = ta_tree_frame_at(lowering, lowering->frame_count - 2);
    const ta_tree_frame *block = ta_tree_frame_at(lowering, lowering->frame_count - 3);
    if (block->symbol != TA_GRAMMAR_statement_block) return 0;
    uint8_t hint = entry->scalar_contract;
    if ((hint != TA_NUMBER && hint != TA_BOOLEAN) || entry->scalar_optional) return 0;

    uint32_t declaration_end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)&parent->node);
    if (entry->first_use == TA_RESOLVE_NONE || entry->first_use < declaration_end) return 0;

    tinyparse_tree_cursor_storage statement = block->node;
    if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&statement)) return 0;
    do {
        if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&statement) < declaration_end) continue;
        ta_definite_outcome outcome = ta_tree_definite_assign_check(lowering, &statement, binding);
        if (outcome == TA_DEFINITE_BLOCKED) return 0;
        if (outcome == TA_DEFINITE_ASSIGNED || outcome == TA_DEFINITE_DIVERGES) {
            if (hint == TA_NUMBER)
                return ta_ir_f64_const(&lowering->ir, (ta_ir_f64_const_fields){.f64 = 0.0});
            return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN});
        }
    } while (ta_tree_next_statement_sibling(lowering->syntax, (tinyparse_tree_cursor *)&statement));
    return 0;
}

static bool ta_tree_declarator_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    tinyparse_tree_cursor_storage kind = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).node;
    if (ta_tree_using_form(lowering, &kind) != 0) return ta_tree_using_declarator(lowering, frame);
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_kind, &kind)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&kind);
    /* A var without an initializer does nothing here: its local was declared at the function's
     * start (ta_tree_hoist). const without one is an early error (ECMA-262 14.3.1.1). */
    if (values.count == 0 && symbol == TA_GRAMMAR_kw_var) return ta_tree_push(lowering, ta_tree_nothing(&lowering->ir));
    if (values.count == 0 && symbol != TA_GRAMMAR_kw_let) return ta_tree_early_error(lowering, &frame->node, "missing initializer in const declaration");
    ta_tree_bind_request request = {.value = values.count ? values.nodes[0] : 0,
        .kind = symbol == TA_GRAMMAR_kw_let ? TA_TREE_BIND_LET : symbol == TA_GRAMMAR_kw_var ? TA_TREE_BIND_VAR : TA_TREE_BIND_CONST};
    request.target = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &request.target)) return false;
    uint32_t private_binding = TA_RESOLVE_NONE;
    if (values.count == 1) {
        tinyparse_tree_cursor_storage name = request.target;
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_binding_target) {
            if (!ta_tree_first_statement_child(lowering->syntax, (tinyparse_tree_cursor *)&name))
                return false;
        }
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_identifier) {
            uint32_t binding = ta_tree_declared(lowering, &name);
            uint32_t replacement = ta_tree_private_record_begin((ta_tree_private_record_request){lowering, binding,
                values.nodes[0]});
            if (replacement != 0) {
                request.value = replacement;
                private_binding = binding;
            }
        }
    }
    if (values.count == 0 && symbol == TA_GRAMMAR_kw_let)
        request.value = ta_tree_uninitialized_typed_let(lowering, &request.target);
    bool bound = ta_tree_bind(lowering, &request);
    if (bound && private_binding != TA_RESOLVE_NONE) ta_tree_private_record_attach(lowering, private_binding);
    return bound;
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

/* The let bindings of a classical for's head that a closure captures get a new cell per iteration,
 * holding the last one's value (ECMA-262 14.7.4.4, CreatePerIterationEnvironment): once after the
 * initialization and before each update, so each iteration's closures keep their own. Attached
 * to sequence; the locals are those the head declared, from first to end. */
typedef struct {
    uint32_t first, end;
} ta_tree_head_locals;

static void ta_tree_iteration_cells(ta_tree_lowering *lowering, ta_tree_head_locals locals, uint32_t sequence)
{
    ta_ir *ir = &lowering->ir;
    for (uint32_t at = locals.first; at < locals.end; ++at) {
        if (!lowering->locals[at].cell) continue;
        uint32_t slot = lowering->locals[at].slot;
        uint32_t handle = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_BOOLEAN});
        uint32_t value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ,
            .type = TA_DYNAMIC, .arguments = {&handle, 1}});
        uint32_t cell = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW,
            .type = TA_BOOLEAN, .arguments = {&value, 1}});
        ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN, .value = cell}));
    }
}

/* The classical for's head, lowered part by part: it leaves three values, the initialization, the
 * test (an i32 1 for none) and the update. */
/* A for statement's initializer is parsed without in (14.7.4, [~In]): for (a in b;;) is a for-in,
 * so an in in the initializer is an early error, except where a form restores it (parentheses,
 * arguments, an array or object literal, a template's substitution, a function's or class's body or
 * parameters, a computed key, a conditional's middle operand). *found is the initializer, then the
 * in; false for none. */
static bool ta_tree_initializer_in(const ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *found)
{
    const ta_syntax *syntax = lowering->syntax;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)found;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        ta_grammar_field field = depth ? ta_field(syntax, cursor) : 0;
        if (symbol == TA_GRAMMAR_kw_in) return true;
        bool restored = symbol == TA_GRAMMAR_parenthesized_expression || symbol == TA_GRAMMAR_arguments ||
            symbol == TA_GRAMMAR_array || symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_template_substitution ||
            symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_class_body || symbol == TA_GRAMMAR_formal_parameters ||
            field == TA_GRAMMAR_FIELD_consequence || field == TA_GRAMMAR_FIELD_index;
        if (!restored && tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
        for (;;) {
            if (depth == 0) return false;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
            --depth;
        }
    }
}

static bool ta_tree_for_head(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    frame->visit = TA_TREE_NONE;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    tinyparse_tree_cursor_storage initializer = frame->node;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&initializer) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&initializer) != TA_GRAMMAR_TOKEN_SEMICOLON &&
        ta_tree_initializer_in(lowering, &initializer))
        return ta_tree_early_error(lowering, &initializer, "in inside a for statement's initializer");
    uint32_t part = 0, starts[3] = {lowering->value_count, 0, 0};
    ta_tree_head_locals locals = {lowering->local_count, lowering->local_count};
    /* The head's captured bindings get their cells first, so a closure in an initializer captures
     * the cell its declaration initializes (for (let x = () => x; ;), 14.7.4.2 step 4). */
    const ta_tree_frame *loop = lowering->frame_count >= 2 ? ta_tree_frame_at(lowering, lowering->frame_count - 2) : NULL;
    if (loop != NULL && loop->symbol == TA_GRAMMAR_for_statement && !ta_tree_block_cells(lowering, &loop->node, 0)) return false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_TOKEN_SEMICOLON || symbol == TA_GRAMMAR_lexical_declaration_noterm ||
            symbol == TA_GRAMMAR_variable_declaration_noterm) {
            if (symbol != TA_GRAMMAR_TOKEN_SEMICOLON && !ta_tree_lower(lowering, &child)) return false;
            if (symbol == TA_GRAMMAR_lexical_declaration_noterm && ta_tree_text(lowering, &child).data[0] == 'l')
                locals.end = lowering->local_count; /* let, not const */
            if (part == 2) return false;
            starts[++part] = lowering->value_count;
            continue;
        }
        if (symbol == TA_GRAMMAR_TOKEN_COMMA || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
            symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment) continue;
        frame->state[0] = part;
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
        if (i == 2) ta_tree_iteration_cells(lowering, locals, sequence);
        for (uint32_t at = from; at < last; ++at) {
            uint32_t value = lowering->values[at];
            uint8_t type = ir->nodes[value].type;
            ta_ir_attach(ir, sequence, type == TA_VOID || type == TA_IR_NEVER ? value : ta_tree_discard(ir, value));
        }
        if (i == 0) ta_tree_iteration_cells(lowering, locals, sequence);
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

/* A labeled statement: a block a break to its label leaves. */
static bool ta_tree_labeled_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* A label inside a statement of the same label is an early error (14.13.1, ContainsDuplicateLabels). */
    ta_bytes name = ta_tree_label(lowering, &frame->node);
    for (uint32_t at = 0; at + 1 < lowering->frame_count; ++at)
        if ((*ta_tree_frame_at(lowering, at)).symbol == TA_GRAMMAR_labeled_statement &&
            ta_equal(ta_tree_label(lowering, &(*ta_tree_frame_at(lowering, at)).node), name))
            return ta_tree_early_error(lowering, &frame->node, "a label inside a statement of the same label");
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

/* A switch's case block (14.12.4): its captured lexical bindings get their cells before any case
 * runs, in the switch's outer block, then its clauses' functions. More than one default clause is an early error (14.12.1). */
static bool ta_tree_switch_body_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (lowering->frame_count < 2) return false;
    const ta_tree_frame *statement = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    if (statement->symbol != TA_GRAMMAR_switch_statement) return false;
    tinyparse_tree_cursor_storage clause = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&clause;
    bool defaulted = false;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_switch_default) continue;
        if (defaulted) return ta_tree_early_error(lowering, &clause, "more than one default clause in a switch");
        defaulted = true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return ta_tree_block_cells(lowering, &frame->node, statement->state[0]) &&
        ta_tree_clause_functions(lowering, &frame->node, statement->state[0]);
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
        return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_EQ, .type = TA_BOOLEAN, .left = left, .right = right});
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, left, site), ta_ir_box(ir, right, site)}, 2}});
}

/* A case's test as a key of a table: an integer constant of 32 bits, or such a constant negated. */
static bool ta_tree_case_key(const ta_ir *ir, uint32_t test, int32_t *key)
{
    bool negated = ir->nodes[test].kind == TA_IR_UNARY && ir->nodes[test].opcode == TA_IR_OP_F64_NEG;
    uint32_t constant = negated ? ir->nodes[test].first : test;
    if (constant == 0 || ir->nodes[constant].kind != TA_IR_F64_CONST) return false;
    double value = ((ta_binary64){.bits = ir->nodes[constant].bits}).number;
    if (negated) value = -value;
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return false;
    *key = (int32_t)value;
    return true;
}

/* A switch's cases, walked in order: each case's test (0 for the default) and its statements. */
typedef struct {
    tinyparse_tree_cursor_storage cursor;
    ta_ir_children values;
    uint32_t at, test, statements;
    bool started, failed;
} ta_tree_clauses;

static bool ta_tree_clauses_next(const ta_tree_lowering *lowering, ta_tree_clauses *cases)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&cases->cursor;
    for (;;) {
        bool moved = cases->started ? tinyparse_tree_cursor_goto_next_sibling(cursor) : tinyparse_tree_cursor_goto_first_child(cursor);
        cases->started = true;
        if (!moved) {
            cases->failed = cases->failed || cases->at != cases->values.count;
            return false;
        }
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_switch_case && symbol != TA_GRAMMAR_switch_default) continue;
        uint32_t tests = symbol == TA_GRAMMAR_switch_case ? 1 : 0;
        if (cases->at + tests >= cases->values.count) {
            cases->failed = true;
            return false;
        }
        cases->test = tests ? cases->values.nodes[cases->at] : 0;
        cases->statements = cases->values.nodes[cases->at + tests];
        cases->at += tests + 1;
        return true;
    }
}

/* A switch over numbers whose tests are all integer constants, at least three, over a range
 * smaller than twice its cases: a table, one br_table indexed by number_case_index, as the token
 * compiler chose. Its keys run from low, count of them; value is the discriminant and exit the
 * switch's end, where a case leaves until its block is known. */
typedef struct {
    int32_t low;
    uint32_t count, value, exit;
} ta_tree_table;

static bool ta_tree_switch_table(const ta_tree_lowering *lowering, ta_tree_clauses cases, ta_tree_table *table)
{
    uint8_t type = lowering->ir.nodes[cases.values.nodes[0]].type;
    if (type != TA_NUMBER && type != TA_DYNAMIC) return false;
    int32_t low = INT32_MAX, high = INT32_MIN, key;
    uint32_t tests = 0, count = 0;
    while (ta_tree_clauses_next(lowering, &cases)) {
        ++count;
        if (cases.test == 0) continue;
        if (!ta_tree_case_key(&lowering->ir, cases.test, &key)) return false;
        if (key < low) low = key;
        if (key > high) high = key;
        ++tests;
    }
    if (cases.failed || tests < 3 || (int64_t)high - low >= 2 * (int64_t)count) return false;
    *table = (ta_tree_table){.low = low, .count = (uint32_t)((int64_t)high - low + 1)};
    return true;
}

/* Literal strings are stored as UTF-16, exactly the units string_length counts, not source
 * bytes or Unicode scalar values. Anything other than a literal keeps the ordered tests. */
static bool ta_tree_case_length(const ta_tree_lowering *lowering, uint32_t test, int32_t *length)
{
    const ta_ir_node *node = &lowering->ir.nodes[test];
    if (node->kind != TA_IR_I32_CONST || node->type != TA_STRING) return false;
    const ta_program *program = lowering->program;
    uint32_t reference = (uint32_t)node->bits;
    ta_bytes units;
    if (reference < program->literal_base || !ta_literal_utf16_at(
        (ta_bytes){program->data.data, program->data.length}, reference - program->literal_base, &units) ||
        units.length / 2 > INT32_MAX) return false;
    *length = (int32_t)(units.length / 2);
    return true;
}

/* Large all-literal string switches: partition comparisons by length. A small switch or one
 * length gains nothing; a sparse range must not buy a huge branch table for a few comparisons. */
static bool ta_tree_switch_strings(const ta_tree_lowering *lowering, ta_tree_clauses cases, ta_tree_table *table)
{
    uint8_t type = lowering->ir.nodes[cases.values.nodes[0]].type;
    if (type != TA_STRING && type != TA_DYNAMIC) return false;
    int32_t low = INT32_MAX, high = 0, length;
    uint32_t tests = 0;
    while (ta_tree_clauses_next(lowering, &cases)) {
        if (cases.test == 0) continue;
        if (!ta_tree_case_length(lowering, cases.test, &length)) return false;
        if (length < low) low = length;
        if (length > high) high = length;
        ++tests;
    }
    if (cases.failed || tests < 8 || low == high || (int64_t)high - low >= 2 * (int64_t)tests) return false;
    *table = (ta_tree_table){.low = low, .count = (uint32_t)(high - low) + 1};
    return true;
}

/* Only used after the string tag guard, or for a statically typed string. No ToString. */
static uint32_t ta_tree_switch_string(ta_ir *ir, uint32_t slot, uint8_t type)
{
    uint32_t value = ta_tree_get(ir, slot, type);
    return type == TA_STRING ? value : ta_ir_unary(ir, (ta_ir_unary_fields){
        .opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_STRING, .operand = value});
}

/* The table's br_table: its index, then a case per key and the default's, each leaving to the
 * exit until a case's block is known. Its first key's case is the node after the br_table.
 * A string length is already an i32; numeric discriminants need number_case_index's checks. */
static uint32_t ta_tree_table_dispatch(ta_ir *ir, const ta_tree_table *table)
{
    uint32_t value = table->value, exit = table->exit;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_DYNAMIC) value = ta_ir_unbox_number(ir, (ta_ir_unbox_number_parameters){.value = value});
    uint32_t index = type == TA_BOOLEAN ? ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_SUB,
        .type = TA_BOOLEAN, .left = value, .right = ta_tree_integer(ir, table->low)}) :
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_CASE_INDEX,
        .type = TA_BOOLEAN, .arguments = {(uint32_t[]){value, ta_tree_integer(ir, table->low)}, 2}});
    uint32_t branch = ta_ir_br_table(ir, (ta_ir_br_table_fields){.count = table->count, .index = index});
    for (uint32_t i = 0; i <= table->count; ++i)
        if (ta_ir_case(ir, (ta_ir_case_fields){.label = exit}) != branch + 1 + i) return 0;
    for (uint32_t i = 0; i <= table->count; ++i) ta_ir_attach(ir, branch, branch + 1 + i);
    return branch;
}

static bool ta_tree_switch(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_clauses cases = {.cursor = frame->node, .values = ta_tree_values(lowering, frame), .at = 1};
    if (cases.values.count < 1 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &cases.cursor)) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t discriminant = cases.values.nodes[0];
    uint8_t type = ir->nodes[discriminant].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return false;
    uint32_t exit = frame->state[0], dispatch = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    ta_tree_table table;
    bool strings = ta_tree_switch_strings(lowering, cases, &table);
    uint32_t branch = 0, slot = UINT32_MAX;
    if (!strings && ta_tree_switch_table(lowering, cases, &table)) {
        /* The tests are constants, so the discriminant is read once, where the table branches. */
        table.value = discriminant;
        table.exit = exit;
        branch = ta_tree_table_dispatch(ir, &table);
        if (branch == 0) return false;
    } else {
        slot = ta_tree_temporary(lowering, type);
        if (slot == UINT32_MAX) return false;
        ta_ir_attach(ir, exit, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = type, .value = discriminant}));
        if (strings) {
            table.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_LENGTH,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){ta_tree_switch_string(ir, slot, type)}, 1}});
            table.exit = exit;
            branch = ta_tree_table_dispatch(ir, &table);
            if (branch == 0) return false;
        }
    }
    /* The cases, in order: each block before a case's statements wraps the cases before it, so a
     * branch to it starts them and they run on into the next. */
    uint32_t inner = dispatch, fallback = 0, statements = 0, ordinal = 0;
    while (ta_tree_clauses_next(lowering, &cases)) {
        uint32_t block = ordinal == 0 ? dispatch : ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID, .body = {(uint32_t[]){inner, statements}, 2}});
        int32_t key;
        if (cases.test == 0) fallback = block;
        else if (strings) {
            if (!ta_tree_case_length(lowering, cases.test, &key)) return false;
            uint32_t entry = branch + 1 + (uint32_t)(key - table.low);
            uint32_t bucket = ir->nodes[entry].target;
            if (bucket == exit) {
                bucket = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
                /* The bucket's comparisons immediately follow its label, like the table's cases. */
                if (ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}) != bucket + 1) return false;
                ir->nodes[entry].target = bucket;
            }
            ta_ir_attach(ir, bucket + 1, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = block,
                .condition = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_EQUAL,
                    .type = TA_BOOLEAN, .site = site,
                    .arguments = {(uint32_t[]){ta_tree_switch_string(ir, slot, type), cases.test}, 2}})}));
        } else if (branch == 0) ta_ir_attach(ir, dispatch, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = block,
            .condition = ta_tree_strict_equal(ir, (ta_tree_comparison){ta_tree_get(ir, slot, type), cases.test, site})}));
        else if (ta_tree_case_key(ir, cases.test, &key)) {
            /* An earlier case of the same key wins. */
            uint32_t entry = branch + 1 + (uint32_t)((int64_t)key - table.low);
            if (ir->nodes[entry].target == exit) ir->nodes[entry].target = block;
        }
        inner = block;
        statements = cases.statements;
        ++ordinal;
    }
    if (cases.failed) return false;
    uint32_t miss = fallback ? fallback : exit;
    if (branch != 0) {
        uint32_t selected = branch;
        if (strings) {
            /* Branch out of a length's block into only its comparisons. Every bucket misses to
             * default, never into another bucket. Exact tests retain source order, duplicates too. */
            for (uint32_t i = 0; i < table.count; ++i) {
                uint32_t bucket = ir->nodes[branch + 1 + i].target;
                if (bucket == exit) continue;
                ta_ir_attach(ir, bucket, selected);
                ta_ir_attach(ir, bucket + 1, ta_ir_br(ir, (ta_ir_br_fields){.label = miss}));
                selected = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID,
                    .body = {(uint32_t[]){bucket, bucket + 1}, 2}});
            }
            if (type == TA_DYNAMIC) {
                uint32_t tag = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_AND, .type = TA_DYNAMIC,
                    .left = ta_tree_get(ir, slot, type), .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                        .i64 = UINT64_C(0xffffffff00000000), .type = TA_DYNAMIC})});
                ta_ir_attach(ir, dispatch, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = miss,
                    .condition = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_NE, .type = TA_BOOLEAN,
                        .left = tag, .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                            .i64 = ta_tag_prefix(TA_STRING), .type = TA_DYNAMIC})})}));
            }
        }
        for (uint32_t i = 0; i <= table.count; ++i)
            if (ir->nodes[branch + 1 + i].target == exit) ir->nodes[branch + 1 + i].target = miss;
        ta_ir_attach(ir, dispatch, selected);
    } else ta_ir_attach(ir, dispatch, ta_ir_br(ir, (ta_ir_br_fields){.label = miss}));
    if (ordinal) {
        ta_ir_attach(ir, exit, inner);
        ta_ir_attach(ir, exit, statements);
    } else ta_ir_attach(ir, exit, dispatch);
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
    ta_tree_frame *owner = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_body;
    uint32_t caught = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (caught == UINT32_MAX) return false;
    owner->state[1] = caught + 1;
    /* The parameter, a name or a pattern, through the patterns' ta_tree_bind; a type is erased. */
    ta_tree_bind_request request = {.target = frame->node, .value = ta_tree_get(ir, caught, TA_DYNAMIC), .kind = TA_TREE_BIND_CATCH};
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameter, &request.target)) return true;
    return ta_tree_bind(lowering, &request);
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
    if (frame->state[0] == 0) {
        /* Neither the block nor the handler completes (each returns, throws or branches out): nor does
         * the statement, which a typed function's last statement may then be. */
        if (caught && ir->nodes[values.nodes[0]].type == TA_IR_NEVER && ir->nodes[values.nodes[1]].type == TA_IR_NEVER) {
            uint32_t never = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
            inner = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){inner, never}, 2}});
        }
        return ta_tree_push(lowering, inner);
    }
    uint32_t entry = frame->state[0], dispatch = entry + 1;
    uint32_t kind = ir->nodes[entry].index, thrown = kind + 1;
    uint32_t normal = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_NORMAL)}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
    ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = thrown, .variable = TA_DYNAMIC, .value = ta_tree_guard(ir, inner, normal)}));
    ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_THROWN)}));
    /* After the finally: a thrown value thrown again, then each exit that came through. */
    uint32_t rethrow = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {(uint32_t[]){ta_tree_get(ir, thrown, TA_DYNAMIC)}, 1}});
    uint32_t thrown_test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, kind, TA_BOOLEAN), .right = ta_tree_integer(ir, TA_TREE_THROWN)});
    uint32_t again = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = thrown_test,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&rethrow, 1}})});
    /* Neither the block nor the handler completes normally: the finally then runs, rethrows or takes
     * the exit that came through, and the statement never completes either. */
    bool never = ir->nodes[values.nodes[0]].type == TA_IR_NEVER && (!caught || ir->nodes[values.nodes[1]].type == TA_IR_NEVER);
    uint32_t tail = never ? ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}) : 0;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = never ? TA_IR_NEVER : TA_VOID,
        .body = {(uint32_t[]){entry, values.nodes[expected - 1], again, dispatch, tail}, never ? 5u : 4u}}));
}

/* finally: its block, walked alone. */
/* In eval code the finally's statements give a completion value of their own, which is the try's only
 * when a break or continue leaves the finally (14.15.3); state[0] keeps the completion local outside,
 * state[1] is the finally's, undefined (empty) as it starts. */
static bool ta_tree_finally_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_body;
    if (!lowering->completes) return true;
    uint32_t local = ta_tree_take_temporary(lowering, TA_DYNAMIC);
    if (local == UINT32_MAX) return false;
    frame->state[0] = lowering->completion;
    frame->state[1] = local;
    lowering->completion = local;
    return true;
}

static bool ta_tree_finally(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != 1) return false;
    uint32_t body = values.nodes[0];
    if (lowering->completes) {
        ta_ir *ir = &lowering->ir;
        uint32_t undefined = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        body = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[body].type, .body = {(uint32_t[]){
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = frame->state[1], .variable = TA_DYNAMIC, .value = undefined}), body}, 2}});
        lowering->completion = frame->state[0];
    }
    return ta_tree_push(lowering, body);
}

/* ---- for-of and for-in. The head's for_in_of lowers its right-hand side first, then leaves two
 * values: what runs once before the loop and the step that starts each turn (the next value bound
 * to the left side, or a branch out of the loop at the end). A for-of that may follow the iteration
 * protocol is a cleanup around its body: break, return and throw out of it close the iterator
 * (IteratorClose, ECMA-262 7.4.11), continue does not. Its locals follow the cleanup's kind and
 * thrown value; builtin holds the raw handle iter_make gave the compact path (positive built-in,
 * negative generator, 0 for the protocol), cursor holds the protocol state, and iterator holds
 * the protocol's iterator or the compact source's iterator materialized when closing. */
enum { TA_TREE_OF_SOURCE = 2, TA_TREE_OF_CURSOR, TA_TREE_OF_ITERATOR, TA_TREE_OF_METHOD, TA_TREE_OF_VALUE, TA_TREE_OF_INDEX, TA_TREE_OF_BUILTIN, TA_TREE_OF_LOCALS };

/* The promise driver's operation an async-from-sync step is (promise.c, TA_PROMISE_FROM_SYNC). */
static const double TA_TREE_PROMISE_FROM_SYNC = 11;

/* Whether a for statement's head is a for-in (false: a for-of or a classical for). */
static bool ta_tree_for_in(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head)
{
    tinyparse_tree_cursor_storage operator = *head;
    return ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator) == TA_GRAMMAR_kw_in;
}

/* Whether a for statement is a for await (14.7.5): its await keyword before the head. */
static bool ta_tree_for_awaits(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_kw_await) return true;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return false;
}

/* A for statement's head, the for_in_of or for_classic child; false for a for await outside an
 * async body (its await yields the body's generator). */
static bool ta_tree_for_head_of(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, tinyparse_tree_cursor_storage *head)
{
    *head = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)head;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_await && lowering->body->generator == 0) return false;
        if (symbol == TA_GRAMMAR_for_in_of || symbol == TA_GRAMMAR_for_classic) return true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return false;
}

static uint32_t ta_tree_constant(ta_ir *ir, int32_t value, uint8_t type)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = type});
}

/* A call of an intrinsic the loops use, typed by what it gives. */
static uint32_t ta_tree_call(ta_ir *ir, uint32_t intrinsic, ta_ir_children arguments)
{
    uint8_t type = TA_DYNAMIC;
    switch (intrinsic) {
        case TA_INTRINSIC_ITER_MAKE: case TA_INTRINSIC_ARRAY_ITERATOR_AT: type = TA_ITERATOR; break;
        case TA_INTRINSIC_OBJECT_NAMES: case TA_INTRINSIC_OBJECT_KEYS: type = TA_ARRAY; break;
        case TA_INTRINSIC_ARRAY_LENGTH: type = TA_NUMBER; break;
        case TA_INTRINSIC_OWN_ENUMERABLE: case TA_INTRINSIC_OBJECT_HAS_OWN: type = TA_BOOLEAN; break;
        default: break;
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = intrinsic, .type = type, .arguments = arguments});
}

static uint32_t ta_tree_set(ta_ir *ir, uint32_t slot, uint32_t value)
{
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = ir->nodes[value].type, .value = value});
}

/* What IteratorClose closes: the for-of's locals and whether it is a for await. */
typedef struct {
    uint32_t base;
    bool awaits;
} ta_tree_close_request;

/* The real iterator a sync for-of closes: a built-in iterator's raw handle boxed, or a generator's
 * source object; a protocol loop's iterator was opened at acquisition. */
static uint32_t ta_tree_close_iterator(ta_ir *ir, uint32_t base)
{
    uint32_t source = base + TA_TREE_OF_SOURCE, builtin = base + TA_TREE_OF_BUILTIN;
    uint32_t iterator = base + TA_TREE_OF_ITERATOR;
    uint32_t positive = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GE_S, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, builtin, TA_BOOLEAN), .right = ta_tree_integer(ir, 1)});
    uint32_t boxed = ta_tree_set(ir, iterator, ta_ir_box(ir, ta_tree_get(ir, builtin, TA_ITERATOR), 0));
    uint32_t generator = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_LE_S, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, builtin, TA_BOOLEAN), .right = ta_tree_integer(ir, -3)});
    uint32_t sourced = ta_tree_set(ir, iterator, ta_tree_get(ir, source, TA_DYNAMIC));
    uint32_t built = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = positive,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&boxed, 1}})});
    uint32_t generated = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = generator,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&sourced, 1}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){built, generated}, 2}});
}

/* IteratorClose for a completion that is not a throw: the iterator's return method, when it has
 * one, called with no arguments and its result required to be an object; a for await's
 * (AsyncIteratorClose, 7.4.13) awaits the result first. A for await over a sync iterator closes
 * its async-from-sync iterator (27.1.6.2.2): the sync return's result, an object, has its done and
 * value read and the value awaited (AsyncFromSyncIteratorContinuation, which does not close), and
 * the promise of that awaited; with no sync return, a promise of a done result is awaited. */
static uint32_t ta_tree_close(ta_tree_lowering *lowering, ta_tree_close_request request)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = request.base;
    bool awaits = request.awaits;
    uint32_t iterator = base + TA_TREE_OF_ITERATOR, method = base + TA_TREE_OF_METHOD, offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("return")}}, &offset)) return 0;
    uint32_t key = ta_ir_box(ir, ta_tree_constant(ir, (int32_t)offset, TA_STRING), 0);
    uint32_t read = ta_tree_call(ir, TA_INTRINSIC_PROPERTY_READ, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, iterator, TA_DYNAMIC), key}, 2});
    uint32_t returned = ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = iterator, .method = method });
    if (awaits) returned = ta_tree_await(lowering, returned, 0);
    uint32_t call = ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){&returned, 1});
    uint32_t dropped = ta_ir_drop(ir, (ta_ir_drop_fields){.value = call});
    uint32_t has = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
        .operand = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = method})});
    uint32_t closing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = has, .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&dropped, 1}})});
    if (awaits) {
        /* The loop's value slot is free once the loop is left. */
        uint32_t sync = base + TA_TREE_OF_LOCALS, value = base + TA_TREE_OF_VALUE;
        uint32_t sync_steps[] = {
            ta_tree_set(ir, value, ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){
                ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = iterator, .method = method })}, 1})),
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_box(ir, ta_tree_truth(lowering, ta_ir_protocol_read(ir,
                (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_DONE}), 0), 0)}),
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){
                ta_tree_await(lowering, ta_tree_call(ir, TA_INTRINSIC_PROMISE_OPERATION, (ta_ir_children){(uint32_t[]){
                    ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = TA_TREE_PROMISE_FROM_SYNC}), 0),
                    ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_VALUE}),
                    ta_ir_box(ir, ta_tree_constant(ir, 1, TA_BOOLEAN), 0)}, 3}), 0)}, 1})})};
        uint32_t no_return = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_await(lowering,
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}), 0)});
        uint32_t has_sync = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
            .operand = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = method})});
        uint32_t sync_closing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = has_sync,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {sync_steps, 3}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&no_return, 1}})});
        closing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_get(ir, sync, TA_BOOLEAN),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&sync_closing, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&closing, 1}})});
    }
    uint32_t steps[] = {ta_tree_set(ir, method, read), closing};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, 2}});
}

/* An i32 local compared with a constant. */
static uint32_t ta_tree_is(ta_ir *ir, uint32_t slot, int32_t value)
{
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, slot, TA_BOOLEAN), .right = ta_tree_integer(ir, value)});
}

static uint32_t ta_tree_when(ta_ir *ir, uint32_t condition, ta_ir_children body)
{
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = condition, .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = body})});
}

/* A for-in's or for-of's locals from base, its loop's break block and its right-hand side. */
typedef struct {
    uint32_t base, exit, right;
} ta_tree_loop_head;

/* A for-of's first value and its step: the compact built-in iterator of a string, an array, a
 * collection or a generator (TA_ITER_FOR_OF), the protocol's IteratorStep and IteratorValue, or
 * GetIterator (ECMA-262 7.4.3) at acquisition. exit is the loop's break block. `builtin` holds
 * the raw handle from iter_make for the compact path (positive built-in, negative generator, 0
 * for the protocol), so one ITER_STEP advances whichever path the source took; `cursor` holds
 * the nonclosing step/body state. `iterator` holds the real iterator for the protocol, opened
 * once at acquisition when builtin is 0; a compact source materializes it only when closing, so
 * the normal path keeps the handle unboxed. After facts converge, the optimizer may replace the
 * generic fallback with the array fast step when the source is proven an array and the selected
 * target benefits from it. The start keeps the ordinary setup until then. */
static bool ta_tree_of_parts(ta_tree_lowering *lowering, const ta_tree_loop_head *head)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = head->base, source = base + TA_TREE_OF_SOURCE, cursor = base + TA_TREE_OF_CURSOR;
    uint32_t iterator = base + TA_TREE_OF_ITERATOR, method = base + TA_TREE_OF_METHOD, value = base + TA_TREE_OF_VALUE;
    uint32_t builtin = base + TA_TREE_OF_BUILTIN;
    uint32_t open[] = {
        ta_tree_set(ir, method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = source, .kind = TA_SYMBOL, .key = TA_WELL_KNOWN_ITERATOR})),
        ta_tree_set(ir, iterator, ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){
            ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = source, .method = method })}, 1})),
        ta_tree_set(ir, method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = iterator, .kind = TA_STRING, .key = TA_FIELD_NEXT}))};
    uint32_t done = ta_tree_truth(lowering, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_DONE}), 0);
    uint32_t stepping = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR,
        .value = ta_tree_constant(ir, TA_TREE_OF_STEPPING, TA_ITERATOR)});
    uint32_t step_value = ta_tree_set(ir, value, ta_tree_call(ir, TA_INTRINSIC_ITER_STEP, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, builtin, TA_ITERATOR)}, 1}));
    /* An end is distinct from a yielded undefined. */
    uint32_t end = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = ta_tree_get(ir, value, TA_DYNAMIC),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(0), .type = TA_DYNAMIC})});
    uint32_t protocol_next = ta_tree_set(ir, value, ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){
        ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = iterator, .method = method })}, 1}));
    uint32_t protocol_exit = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = head->exit, .condition = done});
    uint32_t protocol_value = ta_tree_set(ir, value, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_VALUE}));
    uint32_t protocol_steps[] = {protocol_next, protocol_exit, protocol_value};
    uint32_t builtin_done = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR,
        .value = ta_tree_constant(ir, 0, TA_ITERATOR)});
    uint32_t builtin_exit[] = {builtin_done, ta_ir_br(ir, (ta_ir_br_fields){.label = head->exit})};
    uint32_t builtin_zero = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, builtin, TA_BOOLEAN), .right = ta_tree_integer(ir, 0)});
    uint32_t end_choose = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = builtin_zero,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {protocol_steps, 3}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {builtin_exit, 2}})});
    uint32_t end_branch = ta_tree_when(ir, end, (ta_ir_children){&end_choose, 1});
    uint32_t inside = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR,
        .value = ta_tree_constant(ir, TA_TREE_OF_INSIDE, TA_ITERATOR)});
    uint32_t fallback_steps[] = {stepping, step_value, end_branch, inside};
    uint32_t fallback = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {fallback_steps, 4}});
    uint32_t cursor_zero = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR,
        .value = ta_tree_constant(ir, 0, TA_ITERATOR)});
    uint32_t protocol_start[] = {cursor_zero, open[0], open[1], open[2]};
    uint32_t builtin_zero_start = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, builtin, TA_BOOLEAN), .right = ta_tree_integer(ir, 0)});
    uint32_t open_protocol = ta_tree_when(ir, builtin_zero_start, (ta_ir_children){protocol_start, 4});
    uint32_t start = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        ta_tree_set(ir, source, ta_ir_box(ir, head->right, 0)),
        ta_tree_set(ir, builtin, ta_tree_call(ir, TA_INTRINSIC_ITER_MAKE, (ta_ir_children){(uint32_t[]){
            ta_tree_get(ir, source, TA_DYNAMIC), ta_tree_integer(ir, TA_ITER_FOR_OF)}, 2})),
        open_protocol}, 3}});
    uint32_t step = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&fallback, 1}});
    return !ir->failed && ta_tree_push(lowering, start) && ta_tree_push(lowering, step);
}

/* A for await's first step and each step (14.7.5.6, 7.4.3 GetIterator(obj, async)): at the first,
 * the iterator from @@asyncIterator, or else from @@iterator, whose results the loop then takes as
 * CreateAsyncFromSyncIterator gives them (27.1.6): an async iterator's next result awaited; a sync
 * one's done and value read, and the promise the async-from-sync step makes of them
 * (AsyncFromSyncIteratorContinuation, the driver's from-sync mode) awaited. The sync flag and the
 * done read are the locals after the for-of's. */
static bool ta_tree_of_await_parts(ta_tree_lowering *lowering, const ta_tree_loop_head *head)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = head->base, source = base + TA_TREE_OF_SOURCE, cursor = base + TA_TREE_OF_CURSOR;
    uint32_t iterator = base + TA_TREE_OF_ITERATOR, method = base + TA_TREE_OF_METHOD, value = base + TA_TREE_OF_VALUE;
    uint32_t sync = base + TA_TREE_OF_LOCALS, done_read = sync + 1;
    uint32_t start = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        ta_tree_set(ir, source, ta_ir_box(ir, head->right, 0)),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR, .value = ta_tree_constant(ir, 0, TA_ITERATOR)})}, 2}});
    uint32_t from_sync = ta_tree_set(ir, method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = source, .kind = TA_SYMBOL,
        .key = TA_WELL_KNOWN_ITERATOR}));
    uint32_t open[] = {
        ta_tree_set(ir, method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = source, .kind = TA_SYMBOL,
            .key = TA_WELL_KNOWN_ASYNCITERATOR})),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = sync, .variable = TA_BOOLEAN, .value = ta_ir_nullish_local(ir,
            (ta_ir_nullish_local_parameters){.slot = method})}),
        ta_tree_when(ir, ta_tree_get(ir, sync, TA_BOOLEAN), (ta_ir_children){&from_sync, 1}),
        ta_tree_set(ir, iterator, ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){
            ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = source, .method = method })}, 1})),
        ta_tree_set(ir, method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = iterator, .kind = TA_STRING, .key = TA_FIELD_NEXT}))};
    uint32_t result = ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = iterator, .method = method });
    uint32_t awaited = ta_tree_set(ir, value, ta_tree_await(lowering, ta_tree_get(ir, value, TA_DYNAMIC), 0));
    /* A sync result: its done, then its value, into the promise the step makes, awaited. The step is
     * given true when done, else the sync iterator, which it closes when the value rejects. */
    uint32_t carried = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC,
        .condition = ta_tree_truth(lowering, ta_tree_get(ir, done_read, TA_DYNAMIC), 0),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_box(ir, ta_tree_constant(ir, 1, TA_BOOLEAN), 0)}, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){ta_tree_get(ir, iterator, TA_DYNAMIC)}, 1}})});
    uint32_t from_sync_steps[2] = {
        ta_tree_set(ir, done_read, ta_ir_box(ir, ta_tree_truth(lowering, ta_ir_protocol_read(ir,
            (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_DONE}), 0), 0)),
        ta_tree_set(ir, value, ta_tree_await(lowering, ta_tree_call(ir, TA_INTRINSIC_PROMISE_OPERATION, (ta_ir_children){(uint32_t[]){
            ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = TA_TREE_PROMISE_FROM_SYNC}), 0),
            ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_VALUE}),
            carried}, 3}), 0))};
    uint32_t not_sync = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = ta_tree_get(ir, sync, TA_BOOLEAN)});
    uint32_t done = ta_tree_truth(lowering, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_DONE}), 0);
    uint32_t steps[] = {
        ta_tree_when(ir, ta_tree_is(ir, cursor, 0), (ta_ir_children){open, 5}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR, .value = ta_tree_constant(ir, TA_TREE_OF_STEPPING, TA_ITERATOR)}),
        ta_tree_set(ir, value, result),
        ta_tree_when(ir, not_sync, (ta_ir_children){&awaited, 1}),
        ta_tree_set(ir, value, ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, value, TA_DYNAMIC)}, 1})),
        ta_tree_when(ir, ta_tree_get(ir, sync, TA_BOOLEAN), (ta_ir_children){from_sync_steps, 2}),
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = head->exit, .condition = done}),
        ta_tree_set(ir, value, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = value, .kind = TA_STRING, .key = TA_FIELD_VALUE})),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cursor, .variable = TA_ITERATOR, .value = ta_tree_constant(ir, TA_TREE_OF_INSIDE, TA_ITERATOR)})};
    uint32_t step = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, sizeof steps / sizeof steps[0]}});
    return !ir->failed && ta_tree_push(lowering, start) && ta_tree_push(lowering, step);
}

/* A for-in's locals: the value, the object whose names are being listed, its names, the next one's
 * index, the key, and the cursor that looks for an object between the two that shadows it. */
enum { TA_TREE_IN_RECEIVER, TA_TREE_IN_OBJECT, TA_TREE_IN_NAMES, TA_TREE_IN_INDEX, TA_TREE_IN_KEY, TA_TREE_IN_CURSOR, TA_TREE_IN_LOCALS };
static const uint8_t ta_tree_in_types[TA_TREE_IN_LOCALS] = {TA_DYNAMIC, TA_DYNAMIC, TA_ARRAY, TA_NUMBER, TA_DYNAMIC, TA_DYNAMIC};

static uint32_t ta_tree_tagged(ta_ir *ir, uint32_t slot, uint8_t kind)
{
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = ta_tree_get(ir, slot, TA_DYNAMIC),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(kind), .type = TA_DYNAMIC})});
}

/* for (x in e) (ECMA-262 14.7.5.9, as QuickJS-ng orders the keys): the string keys of e's own and
 * inherited enumerable properties, each object's names a snapshot taken when the loop reaches it
 * (a prototype's only its enumerable ones, so Object.prototype's hidden names cost no turns; the
 * receiver's all, so a proxy's getOwnPropertyDescriptor is asked once per key, at its turn),
 * integer keys ascending, then strings in insertion order, then up the prototype chain; e null or
 * undefined runs no turn. A key is visited when it is still an own enumerable property of the
 * object that listed it and no object between the receiver and that one has it as its own. */
static bool ta_tree_in_parts(ta_tree_lowering *lowering, const ta_tree_loop_head *head)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = head->base, receiver = base + TA_TREE_IN_RECEIVER, object = base + TA_TREE_IN_OBJECT;
    uint32_t names = base + TA_TREE_IN_NAMES, index = base + TA_TREE_IN_INDEX, key = base + TA_TREE_IN_KEY, cursor = base + TA_TREE_IN_CURSOR;
    uint32_t absent = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_OR, .type = TA_BOOLEAN,
        .left = ta_tree_tagged(ir, receiver, TA_VOID), .right = ta_tree_tagged(ir, receiver, TA_NULL)});
    uint32_t present[] = {ta_tree_set(ir, object, ta_tree_get(ir, receiver, TA_DYNAMIC)),
        ta_tree_set(ir, names, ta_tree_call(ir, TA_INTRINSIC_OBJECT_NAMES, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, receiver, TA_DYNAMIC)}, 1}))};
    uint32_t none = ta_tree_set(ir, object, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC}));
    uint32_t start = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        ta_tree_set(ir, receiver, ta_ir_box(ir, head->right, 0)),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = absent, .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&none, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {present, 2}})}),
        ta_tree_set(ir, index, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0}))}, 3}});
    uint32_t found = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t scan = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t shadow = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    /* The object's names are done: up the chain. */
    uint32_t up[] = {
        ta_tree_set(ir, object, ta_tree_call(ir, TA_INTRINSIC_OBJECT_PROTOTYPE, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, object, TA_DYNAMIC)}, 1})),
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = head->exit, .condition = ta_tree_tagged(ir, object, TA_NULL)}),
        ta_tree_set(ir, names, ta_tree_call(ir, TA_INTRINSIC_OBJECT_KEYS, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, object, TA_DYNAMIC)}, 1})),
        ta_tree_set(ir, index, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})),
        ta_ir_br(ir, (ta_ir_br_fields){.label = scan})};
    uint32_t listed = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GE, .type = TA_BOOLEAN, .left = ta_tree_get(ir, index, TA_NUMBER),
        .right = ta_tree_call(ir, TA_INTRINSIC_ARRAY_LENGTH, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, names, TA_ARRAY)}, 1})});
    uint32_t gone = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
        .operand = ta_tree_call(ir, TA_INTRINSIC_OWN_ENUMERABLE, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, object, TA_DYNAMIC), ta_tree_get(ir, key, TA_DYNAMIC)}, 2})});
    uint32_t same = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_get(ir, cursor, TA_DYNAMIC), .right = ta_tree_get(ir, object, TA_DYNAMIC)});
    ta_ir_attach(ir, shadow, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = found, .condition = same}));
    ta_ir_attach(ir, shadow, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = scan, .condition = ta_tree_call(ir, TA_INTRINSIC_OBJECT_HAS_OWN,
        (ta_ir_children){(uint32_t[]){ta_tree_get(ir, cursor, TA_DYNAMIC), ta_tree_get(ir, key, TA_DYNAMIC)}, 2})}));
    ta_ir_attach(ir, shadow, ta_tree_set(ir, cursor, ta_tree_call(ir, TA_INTRINSIC_OBJECT_PROTOTYPE, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, cursor, TA_DYNAMIC)}, 1})));
    ta_ir_attach(ir, shadow, ta_ir_br(ir, (ta_ir_br_fields){.label = shadow}));
    uint32_t scanning[] = {
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = head->exit, .condition = ta_tree_tagged(ir, object, TA_NULL)}),
        ta_tree_when(ir, listed, (ta_ir_children){up, 5}),
        ta_tree_set(ir, key, ta_tree_call(ir, TA_INTRINSIC_ARRAY_READ, (ta_ir_children){(uint32_t[]){ta_tree_get(ir, names, TA_ARRAY), ta_tree_get(ir, index, TA_NUMBER)}, 2})),
        ta_tree_set(ir, index, ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .type = TA_NUMBER,
            .left = ta_tree_get(ir, index, TA_NUMBER), .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})})),
        /* Deleted or no longer enumerable when its turn comes: skipped. */
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = scan, .condition = gone}),
        ta_tree_set(ir, cursor, ta_tree_get(ir, receiver, TA_DYNAMIC)),
        shadow};
    ta_ir_attach_all(ir, scan, (ta_ir_children){scanning, 7});
    ta_ir_attach(ir, found, scan);
    uint32_t step = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&found, 1}});
    return ta_tree_push(lowering, start) && ta_tree_push(lowering, step);
}

/* Whether a for-in's or for-of's left side, with no declaration, may be assigned to (ECMA-262
 * 13.15.1, 14.7.5.1): a name, a member (not a call, an optional chain or a tagged template), a
 * parenthesized one, or a pattern of them. False only for a form known to be invalid. */
static bool ta_tree_assignable(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_syntax *syntax = lowering->syntax;
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    switch (ta_symbol(syntax, (const tinyparse_tree_cursor *)node)) {
    case TA_GRAMMAR_identifier: case TA_GRAMMAR_array_pattern: case TA_GRAMMAR_object_pattern: case TA_GRAMMAR_binding_target:
        return true;
    case TA_GRAMMAR_member_or_call: {
        bool member = false;
        tinyparse_tree_cursor_storage head;
        if (ta_tree_bang_only(syntax, node, &head)) return ta_tree_assignable(lowering, &head); /* x! */
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
        do {
            if (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail) continue;
            tinyparse_tree_cursor_storage part = child;
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) continue;
            /* An optional step anywhere makes the chain no target. */
            if (ta_symbol(syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_TOKEN_QUESTION_DOT) return false;
            if (ta_symbol(syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_non_null_bang) continue; /* o.k! */
            tinyparse_tree_cursor_storage field = child;
            member = ta_goto_field(syntax, (tinyparse_tree_cursor *)&field, TA_GRAMMAR_FIELD_property) ||
                ta_symbol(syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_TOKEN_LEFT_BRACKET;
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        return member;
    }
    case TA_GRAMMAR_parenthesized_expression: {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
        while (ta_symbol(syntax, cursor) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return true;
        ta_grammar_symbol inner = ta_symbol(syntax, cursor);
        if (inner != TA_GRAMMAR_identifier && inner != TA_GRAMMAR_member_or_call && inner != TA_GRAMMAR_parenthesized_expression) return false;
        return ta_tree_assignable(lowering, &child);
    }
    case TA_GRAMMAR_array: case TA_GRAMMAR_object:
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
        do {
            ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
            if (symbol != TA_GRAMMAR_array_element && symbol != TA_GRAMMAR_object_member) continue;
            tinyparse_tree_cursor_storage target = child, value;
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&target)) continue;
            symbol = ta_symbol(syntax, (tinyparse_tree_cursor *)&target);
            if (symbol == TA_GRAMMAR_pair || symbol == TA_GRAMMAR_spread_element) {
                value = target;
                if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_value)) continue;
                target = value;
            }
            if (ta_symbol(syntax, (tinyparse_tree_cursor *)&target) == TA_GRAMMAR_assignment_expression) {
                value = target;
                if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_left)) continue;
                target = value;
            }
            if (!ta_tree_assignable(lowering, &target)) return false;
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        return true;
    case TA_GRAMMAR_kw_this: case TA_GRAMMAR_number: case TA_GRAMMAR_string: case TA_GRAMMAR_expression_sequence:
    case TA_GRAMMAR_meta_property: case TA_GRAMMAR_template_string:
        return false;
    default:
        return true;
    }
}

/* The step's binding of the value to the head's left side: a declaration's names, or targets
 * that exist (ta_tree_bind). An initializer (for (var x = 1 in o), Annex B.3.5) is refused. */
static bool ta_tree_head_bind(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head, uint32_t value)
{
    uint32_t using = ta_tree_using_form(lowering, head);
    /* for (using x of e) and for (await using x of e): x a constant, the first resource of the body,
     * a block or a statement in a block frame of its own (ta_tree_using_scope_enter). Neither is
     * allowed in a for-in (14.7.5.1). */
    if (using && ta_tree_for_in(lowering, head)) return ta_tree_early_error(lowering, head, "using in a for-in head");
    if (using) {
        tinyparse_tree_cursor_storage left = *head;
        if (using == 2 && !ta_tree_async_body(lowering)) return ta_tree_early_error(lowering, head, "await using outside an async function");
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left)) return false;
        return ta_tree_bind(lowering, &(ta_tree_bind_request){.target = left, .value = value, .kind = TA_TREE_BIND_CONST});
    }
    tinyparse_tree_cursor_storage kind = *head, left = *head;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left)) return false;
    bool declares = ta_tree_child(lowering, TA_GRAMMAR_FIELD_kind, &kind);
    if (!declares && !ta_tree_assignable(lowering, &left))
        return ta_tree_early_error(lowering, &left, "invalid assignment target in a for-in or for-of head");
    /* for (async of e) is not a for-of ([lookahead != async of], 14.7.5); for await (async of e) is. */
    if (!declares && !ta_tree_for_in(lowering, head) &&
        !ta_tree_for_awaits(lowering, &ta_tree_frame_at(lowering, lowering->frame_count - 2)->node) &&
        ta_equal(ta_tree_text(lowering, &left), ta_text("async")))
        return ta_tree_early_error(lowering, &left, "for (async of ...) is not a for-of");
    kind = *head;
    uint8_t binds = TA_TREE_BIND_ASSIGN;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_kind, &kind)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&kind);
        if (symbol == TA_GRAMMAR_kw_let) binds = TA_TREE_BIND_LET;
        else if (symbol == TA_GRAMMAR_kw_const) binds = TA_TREE_BIND_CONST;
        else if (symbol == TA_GRAMMAR_kw_var) binds = TA_TREE_BIND_VAR;
        else return false; /* using and await using */
    }
    return ta_tree_bind(lowering, &(ta_tree_bind_request){.target = left, .value = value, .kind = binds});
}

/* The reads, in a for-in's or for-of's expression, of the names its let, const or using head
 * declares: in their dead zone (14.7.5.6, TDZnames), each a ReferenceError when it runs. A closure
 * there that reads one captures a cell of its own, made uninitialized before the expression runs
 * and never initialized: those statements are attached to cells, and the locals from first on
 * hold the cells (ta_tree_in_of unmaps them after the expression, so each turn binds anew). */
typedef struct {
    uint32_t cells, first;
} ta_tree_head_cells;

static bool ta_tree_head_dead_zone(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head, ta_tree_head_cells *cells)
{
    tinyparse_tree_cursor_storage left = *head, right = *head;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_right, &right)) return true;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t from = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&left), to = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&left);
    uint32_t start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&right), end = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&right);
    uint32_t low = ta_tree_first_reference(resolved, start);
    for (uint32_t i = low; i < resolved->reference_count && resolved->references[i].start < end; ++i) {
        uint32_t binding = resolved->references[i].binding;
        if (binding == TA_RESOLVE_NONE) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (!entry->for_head || entry->kind == TA_BIND_VAR || entry->start < from || entry->start >= to) continue;
        if (resolved->references[i].function != lowering->function) {
            uint32_t statement;
            if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
            if (statement == 0) continue;
            if (cells->cells == 0) cells->cells = ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = TA_VOID});
            ta_ir_attach(&lowering->ir, cells->cells, statement);
            continue;
        }
        if (!ta_tree_keep_slot(lowering, &lowering->dead_reads, resolved->references[i].start)) return false;
    }
    return true;
}

/* for_in_of: the right-hand side, once, then the loop's start and its step, which ends with the
 * binding. The walk enters nothing else of the head. */
static bool ta_tree_in_of(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    const ta_tree_frame *owner = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    frame->visit = TA_TREE_NONE;
    tinyparse_tree_cursor_storage right = frame->node;
    uint32_t mark = lowering->value_count;
    /* A for-of's right side is one AssignmentExpression; a for-in's, an Expression (14.7.5). */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_right, &right) && !ta_tree_for_in(lowering, &frame->node) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&right) == TA_GRAMMAR_expression_sequence)
        return ta_tree_early_error(lowering, &right, "a comma expression after of");
    /* An initializer in the head (for (var x = y in z)) is Annex B's, for sloppy code only (B.3.5). */
    tinyparse_tree_cursor_storage init = frame->node;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_init, &init))
        return ta_tree_early_error(lowering, &init, "a for-in or for-of head may not have an initializer");
    right = frame->node;
    ta_tree_head_cells cells = {0, lowering->local_count};
    if (!ta_tree_head_dead_zone(lowering, &frame->node, &cells)) return false;
    uint32_t made = lowering->local_count;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_right, &right) || !ta_tree_lower(lowering, &right) ||
        lowering->value_count != mark + 1) return false;
    uint32_t value = lowering->values[--lowering->value_count];
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return false;
    if (cells.cells != 0) {
        value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = type, .body = {(uint32_t[]){cells.cells, value}, 2}});
        for (uint32_t i = cells.first; i < made; ++i) lowering->locals[i].binding = TA_RESOLVE_NONE;
    }
    uint32_t bound;
    ta_ir_deferred *deferred = NULL;
    if (ta_tree_for_in(lowering, &frame->node)) {
        bound = ta_tree_temporary(lowering, TA_DYNAMIC);
        for (uint32_t i = 1; i < TA_TREE_IN_LOCALS && bound != UINT32_MAX; ++i)
            if (ta_tree_temporary(lowering, ta_tree_in_types[i]) != bound + i) bound = UINT32_MAX;
        if (bound == UINT32_MAX || !ta_tree_in_parts(lowering, &(ta_tree_loop_head){.base = bound, .exit = owner->state[0], .right = value})) return false;
        bound += TA_TREE_IN_KEY;
    } else {
        uint32_t base = ir->nodes[owner->state[2]].index;
        ta_tree_loop_head loop = {.base = base, .exit = owner->state[0], .right = value};
        bool awaits = ta_tree_for_awaits(lowering, &owner->node);
        if (!(awaits ? ta_tree_of_await_parts(lowering, &loop) : ta_tree_of_parts(lowering, &loop)))
            return false;
        if (!awaits) {
            uint32_t start = lowering->values[lowering->value_count - 2];
            uint32_t step = lowering->values[lowering->value_count - 1];
            deferred = ta_allocate(lowering->program->scratch, sizeof *deferred, _Alignof(ta_ir_deferred));
            if (deferred == NULL) return ta_tree_frame_full(lowering);
            *deferred = (ta_ir_deferred){
                .next = ir->deferred, .entry = owner->state[2], .start = start, .step = step,
                .fallback = ir->nodes[step].first, .source_store = ir->nodes[start].first,
                .source_node = value,
                .source = base + TA_TREE_OF_SOURCE,
                .cursor = base + TA_TREE_OF_CURSOR, .iterator = base + TA_TREE_OF_ITERATOR,
                .method = base + TA_TREE_OF_METHOD, .value = base + TA_TREE_OF_VALUE,
                .index = base + TA_TREE_OF_INDEX, .builtin = base + TA_TREE_OF_BUILTIN,
                .exit = owner->state[0]};
            ir->deferred = deferred;
        }
        bound = base + TA_TREE_OF_VALUE;
    }
    /* The binding joins the step. */
    uint32_t step = lowering->values[lowering->value_count - 1];
    uint32_t element = ta_tree_get(ir, bound, TA_DYNAMIC);
    if (!ta_tree_for_in(lowering, &frame->node)) {
        /* An explicit collection element contract checks the yielded value once, before any
         * declaration, assignment or pattern binds it; an untyped iterable has none. */
        ta_tree_field_contract contract = ta_tree_element_contract(lowering, &right);
        if (contract.value_type != 0) {
            element = ta_tree_check_field(lowering, element, contract);
            if (element == 0) return false;
        }
    }
    if (!ta_tree_head_bind(lowering, &frame->node, element)) return false;
    ta_ir_attach(ir, step, lowering->values[--lowering->value_count]);
    if (deferred != NULL) deferred->binding = ir->nodes[step].first ? ir->nodes[ir->nodes[step].first].next : 0;
    return true;
}

static ta_ir_deferred *ta_tree_deferred_for(ta_ir *ir, uint32_t entry)
{
    for (ta_ir_deferred *deferred = ir->deferred; deferred != NULL; deferred = deferred->next)
        if (deferred->entry == entry) return deferred;
    return NULL;
}

/* After a for-of's loop: IteratorClose when the body was left (cursor -2) by break, return, throw
 * or an outer loop's exit; a throw discards the errors of closing, and is thrown again. */
static uint32_t ta_tree_of_end(ta_tree_lowering *lowering, uint32_t entry, bool awaits)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = ir->nodes[entry].index, kind = base, thrown = base + 1;
    ta_tree_close_request request = {.base = base, .awaits = awaits};
    uint32_t quiet = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t quiet_close = ta_tree_close(lowering, request);
    ta_ir_attach(ir, quiet, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_guard(ir, quiet_close,
        ta_ir_br(ir, (ta_ir_br_fields){.label = quiet}))}));
    uint32_t loud = ta_tree_close(lowering, request);
    ta_ir_deferred *deferred = ta_tree_deferred_for(ir, entry);
    if (deferred != NULL) {
        deferred->close_quiet = quiet_close;
        deferred->close_loud = loud;
    }
    uint32_t closing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_is(ir, kind, TA_TREE_THROWN),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&quiet, 1}}), .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&loud, 1}})});
    uint32_t rethrow = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {(uint32_t[]){ta_tree_get(ir, thrown, TA_DYNAMIC)}, 1}});
    uint32_t close_cond = ta_tree_is(ir, base + TA_TREE_OF_CURSOR, TA_TREE_OF_INSIDE);
    if (!awaits) {
        /* A generator's raw handle stays in builtin; after a step error cursor is still stepping, so
         * CLOSE_CHECK on the generator source clears its thrown state without closing it. */
        uint32_t is_gen = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_LE_S, .type = TA_BOOLEAN,
            .left = ta_tree_get(ir, base + TA_TREE_OF_BUILTIN, TA_BOOLEAN), .right = ta_tree_integer(ir, -3)});
        uint32_t not_done = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_NE, .type = TA_BOOLEAN,
            .left = ta_tree_get(ir, base + TA_TREE_OF_CURSOR, TA_BOOLEAN), .right = ta_tree_integer(ir, 0)});
        uint32_t gen_armed = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN,
            .left = is_gen, .right = not_done});
        uint32_t check = ta_tree_call(ir, TA_INTRINSIC_ITER_MAKE, (ta_ir_children){(uint32_t[]){
            ta_tree_get(ir, base + TA_TREE_OF_SOURCE, TA_DYNAMIC), ta_tree_integer(ir, TA_ITER_CLOSE_CHECK)}, 2});
        uint32_t gen_check = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .condition = gen_armed,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&check, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){ta_tree_integer(ir, 0)}, 1}})});
        close_cond = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .condition = close_cond,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_tree_integer(ir, 1)}, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&gen_check, 1}})});
    }
    uint32_t close_iterator = awaits ? 0 : ta_tree_close_iterator(ir, base);
    uint32_t close_steps = awaits ? closing : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID,
        .body = {(uint32_t[]){close_iterator, closing}, 2}});
    uint32_t close_if = ta_tree_when(ir, close_cond, (ta_ir_children){&close_steps, 1});
    uint32_t rethrow_if = ta_tree_when(ir, ta_tree_is(ir, kind, TA_TREE_THROWN), (ta_ir_children){&rethrow, 1});
    if (deferred != NULL) {
        deferred->close_check = close_if;
        deferred->close_iterator = close_iterator;
    }
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){close_if, rethrow_if}, 2}});
}

/* for: a loop's blocks; a for-of's cleanup and its locals besides. */
static bool ta_tree_for_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head;
    if (!ta_tree_for_head_of(lowering, &frame->node, &head) || !ta_tree_loop_enter(lowering, frame)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_for_classic) {
        bool awaits = false;
        uint32_t count = ta_tree_using_head_count(lowering, frame, &awaits);
        if (count == 0) return true;
        if (awaits && !ta_tree_async_body(lowering))
            return ta_tree_early_error(lowering, &frame->node, "await using outside an async function");
        return ta_tree_using_open(lowering, frame, count);
    }
    if (ta_tree_for_in(lowering, &head)) return true;
    static const uint8_t types[TA_TREE_OF_LOCALS - TA_TREE_OF_SOURCE] = {TA_DYNAMIC, TA_ITERATOR, TA_DYNAMIC, TA_DYNAMIC, TA_DYNAMIC, TA_NUMBER, TA_ITERATOR};
    uint32_t entry = ta_tree_open_cleanup(lowering);
    if (entry == 0) return false;
    uint32_t base = lowering->ir.nodes[entry].index;
    for (uint32_t i = 0; i < TA_TREE_OF_LOCALS - TA_TREE_OF_SOURCE; ++i)
        if (ta_tree_temporary(lowering, types[i]) != base + TA_TREE_OF_SOURCE + i) return false;
    /* A for await's flag (its iterator came from @@iterator) and a sync result's done. */
    if (ta_tree_for_awaits(lowering, &frame->node) && (ta_tree_temporary(lowering, TA_BOOLEAN) != base + TA_TREE_OF_LOCALS ||
        ta_tree_temporary(lowering, TA_DYNAMIC) != base + TA_TREE_OF_LOCALS + 1)) return false;
    frame->state[2] = entry;
    return true;
}

/* The classical for: its initialization, then the loop. A for-in or for-of: its start, then the
 * loop that runs its step before the body; a for-of's loop in its cleanup's guard. */
static bool ta_tree_for(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage head;
    if (!ta_tree_for_head_of(lowering, &frame->node, &head)) return false;
    bool classic = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_for_classic;
    if (values.count < (classic ? 3u : 2u)) return false;
    if (classic) {
        uint32_t loop = ta_tree_build_loop(lowering, frame, &(ta_tree_loop_parts){
            .test = values.nodes[1], .body = {values.nodes + 3, values.count - 3}, .steps = {values.nodes + 2, 1}});
        if (frame->state[2] == 0)
            return ta_tree_push(lowering, ta_tree_statements(lowering, (ta_ir_children){(uint32_t[]){values.nodes[0], loop}, 2}));
        /* A head that declares with using: the whole loop in its scope, its resources disposed of at the end. */
        bool awaits = false;
        uint32_t count = ta_tree_using_head_count(lowering, frame, &awaits);
        uint32_t inner = ta_tree_statements(lowering, (ta_ir_children){(uint32_t[]){
            ta_tree_using_resets(ir, frame, count), values.nodes[0], loop}, 3});
        uint32_t closed = ta_tree_using_close(lowering, &(ta_tree_using_scope){frame, inner, awaits});
        return closed != 0 && ta_tree_push(lowering, closed);
    }
    uint32_t entry = frame->state[2], exit = frame->state[0];
    uint32_t loop = ta_tree_build_loop(lowering, frame, &(ta_tree_loop_parts){
        .head = {values.nodes + 1, 1}, .body = {values.nodes + 2, values.count - 2}, .bare = entry != 0});
    ta_ir_deferred *deferred = ta_tree_deferred_for(ir, entry);
    if (deferred != NULL) {
        deferred->loop = loop;
        deferred->body = frame->state[1];
    }
    if (entry != 0) {
        uint32_t kind = ir->nodes[entry].index, thrown = kind + 1;
        uint32_t normal = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_NORMAL)}),
            ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
        ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = thrown, .variable = TA_DYNAMIC, .value = ta_tree_guard(ir, loop, normal)}));
        ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_THROWN)}));
        ta_ir_attach(ir, exit, entry);
        ta_ir_attach(ir, exit, ta_tree_of_end(lowering, entry, ta_tree_for_awaits(lowering, &frame->node)));
        ta_ir_attach(ir, exit, entry + 1);
        loop = exit;
    }
    return !ir->failed && ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){values.nodes[0], loop}, 2}}));
}

/* with (ECMA-262 14.11.1): an early error in strict code, and the profile is strict code only. */
static bool ta_tree_with(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_early_error(lowering, &frame->node, "Strict mode code may not include a with statement");
}

/* An import or export declaration below a module's top level (16.2.1, ModuleItem): an early error.
 * The module walk takes the top level's own (lower-tree-module.c); a case reaches only nested ones. */
static bool ta_tree_nested_module_item(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_early_error(lowering, &frame->node, "import and export declarations belong at a module's top level");
}

/* ---- using and await using (ECMA-262 14.3.1, explicit resource management). A block with using
 * declarations among its statements is a cleanup, as a try with a finally is, and so is a for
 * statement whose head declares with using (its resources disposed of once, when the loop ends: a
 * using binding is constant, with no copy per turn). state[2] is the cleanup's entry; its locals
 * follow the cleanup's own two (ta_tree_using_base): a scratch value, DisposeResources' needsAwait
 * and hasAwaited, then three per declarator: its resource's value, its dispose method (undefined
 * until the declaration runs, and for null or undefined) and its hint. A block's state[1] counts
 * the declarators lowered; a for statement's head declarator is numbered by its place. However the block is left, its resources are disposed of in reverse order (an
 * await using's result awaited); a disposal that throws replaces the completion with its error, or
 * with a SuppressedError of its error and the error being thrown. */
enum { TA_TREE_USING_SCRATCH, TA_TREE_USING_NEEDS, TA_TREE_USING_AWAITED, TA_TREE_USING_FIRST };

/* A resource's hint: a using's, an await using's whose method is Symbol.asyncDispose, one whose
 * method is Symbol.dispose (its result discarded, undefined awaited), one of null or undefined
 * (nothing to call, an await still owed). */
enum { TA_TREE_DISPOSE_SYNC, TA_TREE_DISPOSE_ASYNC, TA_TREE_DISPOSE_WRAPPED, TA_TREE_DISPOSE_NONE };

/* How a declaration or a for-of head declares: 0 not with using, 1 using, 2 await using (whose
 * kind the tree gives no field: its first child is await). */
static uint32_t ta_tree_using_form(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    bool waits = false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_using) return waits ? 2 : 1;
        if (symbol == TA_GRAMMAR_kw_await) waits = true;
        else if (symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment) return 0;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return 0;
}

static bool ta_tree_async_body(const ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    return body->generator != 0 && source->async;
}

/* The declarators of the block's using and await using declarations (*awaits set when one is an
 * await using); 0 for none. */
static uint32_t ta_tree_using_count(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *block, bool *awaits)
{
    tinyparse_tree_cursor_storage child = *block;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    uint32_t count = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_lexical_declaration && symbol != TA_GRAMMAR_lexical_declaration_noterm) continue;
        uint32_t form = ta_tree_using_form(lowering, &child);
        tinyparse_tree_cursor_storage part = child;
        if (form == 0 || !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) continue;
        if (form == 2) *awaits = true;
        do count += ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_variable_declarator;
        while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&part));
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return count;
}

/* The declarators of a classic for statement's head that declares with using or await using
 * (*awaits set for await using); 0 for none. */
static uint32_t ta_tree_using_head_count(const ta_tree_lowering *lowering, const ta_tree_frame *frame, bool *awaits)
{
    tinyparse_tree_cursor_storage head;
    if (!ta_tree_for_head_of(lowering, &frame->node, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_for_classic) return 0;
    return ta_tree_using_count(lowering, &head, awaits);
}

/* The form of the head of the for-of at loop when node is its body and the head declares with using
 * or await using (its value the body's first resource, disposed of at the end of each turn); else 0. */
static uint32_t ta_tree_body_using(const ta_tree_lowering *lowering, const ta_tree_frame *loop, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage head, body = loop->node;
    if (loop->symbol != TA_GRAMMAR_for_statement || loop->state[2] == 0 ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &body) ||
        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&body) != tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node) ||
        !ta_tree_for_head_of(lowering, &loop->node, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_for_in_of) return 0;
    return ta_tree_using_form(lowering, &head);
}

/* The head's form when the block at frame is such a body. */
static uint32_t ta_tree_using_head(const ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    return lowering->frame_count < 2 ? 0 : ta_tree_body_using(lowering, ta_tree_frame_at(lowering, lowering->frame_count - 2), &frame->node);
}

/* The first of a scope's locals: after its cleanup's kind and thrown value, the temporaries
 * taken in order (ta_tree_using_open checks it). */
static uint32_t ta_tree_using_base(const ta_ir *ir, const ta_tree_frame *frame)
{
    return ir->nodes[frame->state[2]].index + 2;
}

static uint32_t ta_tree_using_slot(const ta_ir *ir, const ta_tree_frame *frame, uint32_t index)
{
    return ta_tree_using_base(ir, frame) + TA_TREE_USING_FIRST + 3 * index;
}

/* A resource to add: its value (a tagged local), its index among the scope's, and whether an
 * await using declares it. */
typedef struct {
    uint32_t value, index;
    bool awaits;
} ta_tree_resource;

/* The next resource of the block at frame (AddDisposableResource): value (a tagged local) kept, and
 * when it is neither null nor undefined its dispose method, a TypeError unless it is an object
 * whose method is callable: Symbol.dispose for a using; for an await using Symbol.asyncDispose,
 * else Symbol.dispose. One statement, or 0. */
static uint32_t ta_tree_using_add(ta_tree_lowering *lowering, const ta_tree_frame *frame, const ta_tree_resource *value)
{
    ta_ir *ir = &lowering->ir;
    bool awaits = value->awaits;
    uint32_t kept = ta_tree_using_slot(ir, frame, value->index), method = kept + 1, hint = kept + 2;
    uint32_t scratch = ta_tree_using_base(ir, frame) + TA_TREE_USING_SCRATCH;
    uint32_t read = ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = kept, .kind = TA_SYMBOL,
        .key = awaits ? TA_WELL_KNOWN_ASYNCDISPOSE : TA_WELL_KNOWN_DISPOSE});
    uint32_t hinted = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = hint, .variable = TA_BOOLEAN,
        .value = ta_tree_integer(ir, awaits ? TA_TREE_DISPOSE_ASYNC : TA_TREE_DISPOSE_SYNC)});
    uint32_t fallback = 0;
    if (awaits) {
        uint32_t wrapped[] = {
            ta_tree_set(ir, scratch, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = kept, .kind = TA_SYMBOL,
                .key = TA_WELL_KNOWN_DISPOSE})),
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = hint, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_DISPOSE_WRAPPED)})};
        fallback = ta_tree_when(ir, ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = scratch}), (ta_ir_children){wrapped, 2});
    }
    uint32_t checks[] = {
        ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_call(ir, TA_INTRINSIC_REQUIRE_OBJECT,
            (ta_ir_children){(uint32_t[]){ta_tree_get(ir, kept, TA_DYNAMIC)}, 1})}),
        ta_tree_set(ir, scratch, read), hinted, awaits ? fallback : ta_tree_nothing(ir),
        ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_DISPATCH_SLOT, .type = TA_BOOLEAN,
            .arguments = {(uint32_t[]){ta_tree_get(ir, scratch, TA_DYNAMIC)}, 1}})}),
        ta_tree_set(ir, method, ta_tree_get(ir, scratch, TA_DYNAMIC))};
    uint32_t none = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = hint, .variable = TA_BOOLEAN,
        .value = ta_tree_integer(ir, awaits ? TA_TREE_DISPOSE_NONE : TA_TREE_DISPOSE_SYNC)});
    uint32_t present = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
        .condition = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = kept}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&none, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {checks, 6}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        ta_tree_set(ir, kept, value->value), present}, 2}});
}

/* The scope's count resources' methods undefined, at its start (a turn of a loop enters it again):
 * one statement. */
static uint32_t ta_tree_using_resets(ta_ir *ir, const ta_tree_frame *frame, uint32_t count)
{
    uint32_t resets = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    for (uint32_t i = 0; i < count; ++i)
        ta_ir_attach(ir, resets, ta_tree_set(ir, ta_tree_using_slot(ir, frame, i) + 1, ta_tree_undefined(ir)));
    return resets;
}

/* A block: a cleanup and its resources' locals when it has using declarations, and their resets
 * as its first statement. A for-of's body whose head declares with using adds the head's value
 * first. await using is refused outside an async function. A for statement makes its resets
 * itself (ta_tree_for), its frame's other state being its loop's. */
bool ta_tree_using_open(ta_tree_lowering *lowering, ta_tree_frame *frame, uint32_t count)
{
    ta_ir *ir = &lowering->ir;
    uint32_t entry = ta_tree_open_cleanup(lowering);
    if (entry == 0) return false;
    uint32_t base = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (base != ir->nodes[entry].index + 2 || ta_tree_temporary(lowering, TA_BOOLEAN) != base + 1 ||
        ta_tree_temporary(lowering, TA_BOOLEAN) != base + 2) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (ta_tree_temporary(lowering, TA_DYNAMIC) != base + TA_TREE_USING_FIRST + 3 * i ||
            ta_tree_temporary(lowering, TA_DYNAMIC) != base + TA_TREE_USING_FIRST + 3 * i + 1 ||
            ta_tree_temporary(lowering, TA_BOOLEAN) != base + TA_TREE_USING_FIRST + 3 * i + 2) return false;
    frame->state[2] = entry;
    if (frame->symbol == TA_GRAMMAR_for_statement) return true;
    frame->state[1] = 0;
    return ta_tree_push(lowering, ta_tree_using_resets(ir, frame, count));
}

bool ta_tree_using_body(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return lowering->frame_count != 0 && ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_statement_block &&
        ta_tree_body_using(lowering, ta_tree_frame_at(lowering, lowering->frame_count - 1), node) != 0;
}

static bool ta_tree_scope_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_block_enter(lowering, frame) && ta_tree_using_scope_enter(lowering, frame);
}

/* A block's using scope, or that of a for-of's body that is no block (ta_tree_using_body). */
bool ta_tree_using_scope_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t head = ta_tree_using_head(lowering, frame);
    bool awaits = head == 2;
    uint32_t count = ta_tree_using_count(lowering, &frame->node, &awaits) + (head ? 1u : 0u);
    if (count == 0) return true;
    if (awaits && !ta_tree_async_body(lowering))
        return ta_tree_early_error(lowering, &frame->node, "await using outside an async function");
    if (!ta_tree_using_open(lowering, frame, count)) return false;
    if (head == 0) return true;
    ta_ir *ir = &lowering->ir;
    const ta_tree_frame *loop = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    uint32_t value = ir->nodes[loop->state[2]].index + TA_TREE_OF_VALUE;
    return ta_tree_push(lowering, ta_tree_using_add(lowering, frame, &(ta_tree_resource){
        .value = ta_tree_get(ir, value, TA_DYNAMIC), .index = frame->state[1]++, .awaits = head == 2}));
}

uint32_t ta_tree_using_count_of(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, bool *awaits)
{
    return ta_tree_using_count(lowering, node, awaits);
}

/* The place of a for head's declarator among its declaration's. */
static uint32_t ta_tree_declarator_place(const ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage child = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node), place = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_variable_declarator) continue;
        if (tinyparse_tree_cursor_start_byte(cursor) == start) break;
        ++place;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return place;
}

/* using x = v and await using x = v: v the block's next resource, then x, a constant, bound to v.
 * Directly in a case or default clause, it is an early error (ECMA-262 14.3.1.1). */
static bool ta_tree_using_declarator(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t count = lowering->frame_count;
    ta_tree_frame *owner = count >= 3 ? ta_tree_frame_at(lowering, count - 3) : NULL;
    if (owner != NULL && (owner->symbol == TA_GRAMMAR_switch_case || owner->symbol == TA_GRAMMAR_switch_default))
        return ta_tree_early_error(lowering, &frame->node, "a using declaration directly in a case or default clause");
    /* Eval code is a Script, whose top level holds no using declaration (16.1.1); its body is the
     * wrapper function's, the lowering's outermost frame. */
    if (count == 3 && ta_tree_eval_code(lowering, false))
        return ta_tree_early_error(lowering, &frame->node, "a using declaration at eval code's top level");
    bool head = owner != NULL && owner->symbol == TA_GRAMMAR_for_classic;
    if (head) owner = ta_tree_frame_at(lowering, count - 4);
    /* A module's top level: its resources are held by the module steps' scope (lower-tree-module.c). */
    if (count == 2 && lowering->top_using != NULL) owner = lowering->top_using;
    else if (owner == NULL || owner->state[2] == 0 ||
        owner->symbol != (head ? TA_GRAMMAR_for_statement : TA_GRAMMAR_statement_block)) owner = NULL;
    if (owner == NULL) return ta_tree_unsupported(lowering, &frame->node, "a using declaration outside a block");
    if (values.count != 1) return false;
    bool awaits = ta_tree_using_form(lowering, &ta_tree_frame_at(lowering, count - 2)->node) == 2;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t index = head ? ta_tree_declarator_place(lowering, frame) : owner->state[1]++;
    uint32_t kept = ta_tree_using_slot(ir, owner, index);
    uint32_t added = ta_tree_using_add(lowering, owner, &(ta_tree_resource){.value = ta_ir_box(ir, values.nodes[0], site),
        .index = index, .awaits = awaits});
    tinyparse_tree_cursor_storage name = frame->node;
    if (added == 0 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name) ||
        !ta_tree_bind(lowering, &(ta_tree_bind_request){.target = name, .value = ta_tree_get(ir, kept, TA_DYNAMIC),
            .kind = TA_TREE_BIND_CONST})) return false;
    uint32_t bound = lowering->values[--lowering->value_count];
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){added, bound}, 2}}));
}

/* new SuppressedError(error, suppressed), through the constructor the realm starts with. */
static uint32_t ta_tree_suppressed(ta_tree_lowering *lowering, uint32_t error, uint32_t suppressed)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    if (arity < 2 || arity + 3 > TA_MAX_OPERANDS) return 0;
    uint32_t target = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (target == UINT32_MAX) return 0;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    arguments[0] = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = target, .variable = TA_DYNAMIC,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
            .type = TA_DYNAMIC, .arguments = {(uint32_t[]){ta_tree_integer(ir, TA_NATIVE_GLOBAL_SUPPRESSEDERROR)}, 1}})});
    arguments[1] = ta_tree_get(ir, target, TA_DYNAMIC);
    arguments[2] = ta_tree_get(ir, error, TA_DYNAMIC);
    arguments[3] = ta_tree_get(ir, suppressed, TA_DYNAMIC);
    for (uint32_t i = 2; i < arity; ++i) arguments[2 + i] = ta_tree_undefined(ir);
    arguments[2 + arity] = ta_tree_integer(ir, 2);
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = UINT32_MAX, .type = TA_DYNAMIC,
        .arguments = {arguments, arity + 3}});
}

static uint32_t ta_tree_flag(ta_ir *ir, uint32_t slot, int32_t value)
{
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, value)});
}

/* Await(undefined), its value dropped; hasAwaited set. */
static uint32_t ta_tree_await_nothing(ta_tree_lowering *lowering, uint32_t awaited)
{
    ta_ir *ir = &lowering->ir;
    uint32_t value = ta_tree_await(lowering, ta_tree_undefined(ir), 0);
    if (value == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        ta_tree_flag(ir, awaited, 1), ta_ir_drop(ir, (ta_ir_drop_fields){.value = value})}, 2}});
}

/* The block's resources disposed of, the last first (DisposeResources): each method called on its
 * value, an await using's result awaited (undefined after a Symbol.dispose); an error becomes the
 * thrown value, suppressing the one before it. With await using, needsAwait and hasAwaited give
 * the await a null resource owes, before the next using's disposal or at the end. */
static uint32_t ta_tree_dispose(ta_tree_lowering *lowering, const ta_tree_frame *frame, bool awaits)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = ta_tree_using_base(ir, frame), kind = ir->nodes[frame->state[2]].index, thrown = kind + 1;
    bool awaited_head = false;
    uint32_t count = frame->symbol == TA_GRAMMAR_for_statement ? ta_tree_using_head_count(lowering, frame, &awaited_head) : frame->state[1];
    uint32_t scratch = base + TA_TREE_USING_SCRATCH, needs = base + TA_TREE_USING_NEEDS, awaited = base + TA_TREE_USING_AWAITED;
    uint32_t list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (awaits) {
        ta_ir_attach(ir, list, ta_tree_flag(ir, needs, 0));
        ta_ir_attach(ir, list, ta_tree_flag(ir, awaited, 0));
    }
    for (uint32_t i = count; i-- > 0;) {
        uint32_t value = ta_tree_using_slot(ir, frame, i), method = value + 1, hint = value + 2;
        uint32_t result = ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = value, .method = method });
        uint32_t call;
        if (awaits) {
            uint32_t settled = ta_tree_await(lowering, ta_tree_get(ir, scratch, TA_DYNAMIC), 0);
            uint32_t nothing = ta_tree_await_nothing(lowering, awaited);
            if (settled == 0 || nothing == 0) return 0;
            uint32_t asynchronous[] = {ta_tree_flag(ir, awaited, 1), ta_ir_drop(ir, (ta_ir_drop_fields){.value = settled})};
            call = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
                ta_tree_set(ir, scratch, result),
                ta_tree_when(ir, ta_tree_is(ir, hint, TA_TREE_DISPOSE_ASYNC), (ta_ir_children){asynchronous, 2}),
                ta_tree_when(ir, ta_tree_is(ir, hint, TA_TREE_DISPOSE_WRAPPED), (ta_ir_children){&nothing, 1})}, 3}});
        } else call = ta_ir_drop(ir, (ta_ir_drop_fields){.value = result});
        uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
        uint32_t suppressed = ta_tree_suppressed(lowering, scratch, thrown);
        if (suppressed == 0) return 0;
        uint32_t replaced = ta_tree_set(ir, thrown, suppressed);
        uint32_t first[] = {ta_tree_set(ir, thrown, ta_tree_get(ir, scratch, TA_DYNAMIC)),
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_THROWN)})};
        ta_ir_attach(ir, done, ta_tree_set(ir, scratch, ta_tree_guard(ir, call, ta_ir_br(ir, (ta_ir_br_fields){.label = done}))));
        if (awaits) {
            /* A Symbol.dispose that threw: its wrapper's promise rejected, awaited all the same. */
            uint32_t error = ta_tree_temporary(lowering, TA_DYNAMIC);
            uint32_t nothing = ta_tree_await_nothing(lowering, awaited);
            if (error == UINT32_MAX || nothing == 0) return 0;
            uint32_t late[] = {ta_tree_set(ir, error, ta_tree_get(ir, scratch, TA_DYNAMIC)), nothing,
                ta_tree_set(ir, scratch, ta_tree_get(ir, error, TA_DYNAMIC))};
            ta_ir_attach(ir, done, ta_tree_when(ir, ta_tree_is(ir, hint, TA_TREE_DISPOSE_WRAPPED), (ta_ir_children){late, 3}));
        }
        ta_ir_attach(ir, done, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_is(ir, kind, TA_TREE_THROWN),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&replaced, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {first, 2}})}));
        uint32_t present = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
            .operand = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = method})});
        if (!awaits) {
            ta_ir_attach(ir, list, ta_tree_when(ir, present, (ta_ir_children){&done, 1}));
            continue;
        }
        /* A using's disposal after a null await using's: the await it owes first. */
        uint32_t owed = ta_tree_await_nothing(lowering, awaited);
        if (owed == 0) return 0;
        uint32_t paid[] = {owed, ta_tree_flag(ir, needs, 0)};
        uint32_t due = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN,
            .left = ta_tree_is(ir, hint, TA_TREE_DISPOSE_SYNC), .right = ta_ir_binary(ir, (ta_ir_binary_fields){
                .opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN, .left = ta_tree_get(ir, needs, TA_BOOLEAN), .right = ta_tree_get(ir, awaited, TA_BOOLEAN)})});
        uint32_t owes = ta_tree_flag(ir, needs, 1);
        ta_ir_attach(ir, list, ta_tree_when(ir, due, (ta_ir_children){paid, 2}));
        ta_ir_attach(ir, list, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = present,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&done, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){
                ta_tree_when(ir, ta_tree_is(ir, hint, TA_TREE_DISPOSE_NONE), (ta_ir_children){&owes, 1})}, 1}})}));
    }
    if (awaits) {
        uint32_t owed = ta_tree_await_nothing(lowering, awaited);
        if (owed == 0) return 0;
        uint32_t due = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
            .left = ta_tree_get(ir, needs, TA_BOOLEAN), .right = ta_tree_get(ir, awaited, TA_BOOLEAN)});
        ta_ir_attach(ir, list, ta_tree_when(ir, due, (ta_ir_children){&owed, 1}));
    }
    return list;
}

/* A block's statements; with using declarations, in the cleanup's guard, then the disposal, a
 * thrown value thrown again, and each exit that came through. */
uint32_t ta_tree_using_close(ta_tree_lowering *lowering, const ta_tree_using_scope *scope)
{
    ta_ir *ir = &lowering->ir;
    const ta_tree_frame *frame = scope->frame;
    uint32_t entry = frame->state[2], dispatch = entry + 1;
    uint32_t kind = ir->nodes[entry].index, thrown = kind + 1;
    uint32_t normal = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {(uint32_t[]){
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_NORMAL)}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = entry})}, 2}});
    ta_ir_attach(ir, entry, ta_tree_set(ir, thrown, ta_tree_guard(ir, scope->inner, normal)));
    ta_ir_attach(ir, entry, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kind, .variable = TA_BOOLEAN, .value = ta_tree_integer(ir, TA_TREE_THROWN)}));
    uint32_t disposal = ta_tree_dispose(lowering, frame, scope->awaits);
    if (disposal == 0) return 0;
    uint32_t rethrow = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {(uint32_t[]){ta_tree_get(ir, thrown, TA_DYNAMIC)}, 1}});
    uint32_t again = ta_tree_when(ir, ta_tree_is(ir, kind, TA_TREE_THROWN), (ta_ir_children){&rethrow, 1});
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
        entry, disposal, again, dispatch}, 4}});
}

/* A block's statements; with using declarations, in the cleanup's guard, then the disposal, a
 * thrown value thrown again, and each exit that came through. */
static bool ta_tree_scope(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (frame->state[2] == 0) return ta_tree_block(lowering, frame);
    bool awaits = false;
    uint32_t head = ta_tree_using_head(lowering, frame);
    (void)ta_tree_using_count(lowering, &frame->node, &awaits);
    return ta_tree_push(lowering, ta_tree_using_close(lowering, &(ta_tree_using_scope){frame,
        ta_tree_statements(lowering, ta_tree_values(lowering, frame)), awaits || head == 2}));
}

static const ta_tree_case ta_tree_statement_rows[] = {
    {TA_GRAMMAR_import_statement, TA_TREE_OPAQUE, ta_tree_nested_module_item, NULL},
    {TA_GRAMMAR_export_statement, TA_TREE_OPAQUE, ta_tree_nested_module_item, NULL},
    {TA_GRAMMAR_statement_block, TA_TREE_WALKED, ta_tree_scope_enter, ta_tree_scope},
    {TA_GRAMMAR_kw_using, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_expression_no_in, TA_TREE_WALKED, NULL, NULL}, /* A for-in head's initializer: an early error. */
    {TA_GRAMMAR_expression_statement, TA_TREE_WALKED, ta_tree_expression_enter, ta_tree_expression_statement},
    {TA_GRAMMAR_empty_statement, TA_TREE_WALKED, ta_tree_empty, NULL},
    {TA_GRAMMAR_html_comment_statement, TA_TREE_OPAQUE, ta_tree_empty, NULL}, /* A Script's --> line. */
    {TA_GRAMMAR_debugger_statement, TA_TREE_WALKED, ta_tree_empty, NULL},
    /* TypeScript's types are erased: type arguments outside a call (a call's are the expressions'), and a type
     * or an interface declared inside a function, and an overload signature there (function f(p: T): U;) of the
     * function declared after it. The hints read annotations from the tokens. */
    {TA_GRAMMAR_type_arguments, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_type_alias_declaration, TA_TREE_OPAQUE, ta_tree_empty, NULL},
    {TA_GRAMMAR_interface_declaration, TA_TREE_OPAQUE, ta_tree_empty, NULL},
    {TA_GRAMMAR_function_signature, TA_TREE_OPAQUE, ta_tree_empty, NULL},
    {TA_GRAMMAR_ambient_declaration, TA_TREE_OPAQUE, ta_tree_nested_ambient, NULL},
    {TA_GRAMMAR_internal_module, TA_TREE_OPAQUE, ta_tree_namespace, NULL},
    {TA_GRAMMAR_module_declaration, TA_TREE_OPAQUE, ta_tree_namespace, NULL},
    {TA_GRAMMAR_import_alias, TA_TREE_OPAQUE, ta_tree_namespace, NULL},
    {TA_GRAMMAR_with_statement, TA_TREE_OPAQUE, ta_tree_with, NULL},
    {TA_GRAMMAR_return_statement, TA_TREE_WALKED, ta_tree_return_enter, ta_tree_return},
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
    {TA_GRAMMAR_for_statement, TA_TREE_WALKED, ta_tree_for_enter, ta_tree_for},
    {TA_GRAMMAR_for_classic, TA_TREE_WALKED, ta_tree_for_head, NULL},
    {TA_GRAMMAR_for_in_of, TA_TREE_WALKED, ta_tree_in_of, NULL},
    {TA_GRAMMAR_break_statement, TA_TREE_WALKED, ta_tree_branch, NULL},
    {TA_GRAMMAR_continue_statement, TA_TREE_WALKED, ta_tree_branch, NULL},
    {TA_GRAMMAR_labeled_statement, TA_TREE_WALKED, ta_tree_labeled_enter, ta_tree_labeled},
    {TA_GRAMMAR_switch_statement, TA_TREE_WALKED, ta_tree_switch_enter, ta_tree_switch},
    {TA_GRAMMAR_switch_body, TA_TREE_WALKED, ta_tree_switch_body_enter, NULL},
    {TA_GRAMMAR_switch_case, TA_TREE_WALKED, NULL, ta_tree_switch_case},
    {TA_GRAMMAR_switch_default, TA_TREE_WALKED, NULL, ta_tree_switch_case},
    {TA_GRAMMAR_try_statement, TA_TREE_WALKED, ta_tree_try_enter, ta_tree_try},
    {TA_GRAMMAR_catch_clause, TA_TREE_WALKED, ta_tree_catch_enter, ta_tree_block},
    {TA_GRAMMAR_finally_clause, TA_TREE_WALKED, ta_tree_finally_enter, ta_tree_finally},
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
    {TA_GRAMMAR_kw_in, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_of, TA_TREE_WALKED, NULL, NULL},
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
