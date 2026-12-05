/* The expressions the lowering from the tree covers (lower-tree.h): literals, names, the binary
 * operators, assignment and update of the function's locals, and direct calls of top-level functions.
 * What a case does not know how to lower it refuses, and the function goes to the token compiler. */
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

/* The value types a call's argument takes as they are, boxed where the callee wants a dynamic one. */
static bool ta_tree_operand(uint8_t type)
{
    return type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC;
}

/* A call of an intrinsic of a known result type; its arguments are converted by the representation
 * pass to what the signature takes. */
static uint32_t ta_tree_intrinsic(ta_ir *ir, const ta_ir_call_intrinsic_fields *fields)
{
    return ta_ir_call_intrinsic(ir, *fields);
}

/* An i32 operand of an intrinsic: a constant of the signature's own type code. */
static uint32_t ta_tree_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

/* What an operation is given: its opcode (the operator tables'), its operands and its throw site. */
typedef struct {
    uint8_t opcode;
    uint32_t left, right, site;
} ta_tree_operation_input;

/* The types an operation takes, boxed where they are not its own; the rest (BigInt, handles the
 * token compiler converts by kind) are refused. */
static bool ta_tree_scalar(uint8_t type)
{
    return type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC || type == TA_NULL;
}

static uint32_t ta_tree_negated(ta_ir *ir, uint32_t test, bool negate)
{
    return negate ? ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = test}) : test;
}

/* A binary operation by its operands' types, as the token compiler chooses it (ta_reduce,
 * lower-operator.c); 0 when it does not lower it. */
static uint32_t ta_tree_operation(ta_tree_lowering *lowering, const ta_tree_operation_input *input)
{
    ta_ir *ir = &lowering->ir;
    uint32_t left = input->left, right = input->right, site = input->site;
    if (left == 0 || right == 0) return 0;
    uint8_t opcode = input->opcode, lt = ir->nodes[left].type, rt = ir->nodes[right].type;
    if (!ta_tree_scalar(lt) || !ta_tree_scalar(rt)) return 0;
    bool numbers = lt == TA_NUMBER && rt == TA_NUMBER, dynamic = lt == TA_DYNAMIC || rt == TA_DYNAMIC;
    if (ta_bitwise_operator(opcode)) {
        if (numbers) {
            uint32_t word = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){left}, 1}}),
                .right = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){right}, 1}})});
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = opcode == TA_OP_I32_SHR_U ? TA_OP_F64_CONVERT_I32_U : TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
        }
        uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
        return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    }
    switch (opcode) {
    case TA_OP_F64_ADD:
        if (numbers) break;
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CONCAT, .type = TA_STRING,
                .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
        {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ADD,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
            if (lt == TA_STRING || rt == TA_STRING) return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_WRAP_I64, .type = TA_STRING, .operand = value});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV: case TA_NUMERIC_REMAINDER: case TA_NUMERIC_POWER:
        if (numbers) {
            if (opcode == TA_NUMERIC_REMAINDER || opcode == TA_NUMERIC_POWER)
                return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = opcode == TA_NUMERIC_POWER ?
                    TA_INTRINSIC_NUMBER_POWER : TA_INTRINSIC_NUMBER_REMAINDER, .type = TA_NUMBER, .site = site,
                    .arguments = {(uint32_t[]){left, right}, 2}});
            break;
        } else {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_OP_F64_LT: case TA_OP_F64_GT: case TA_OP_F64_LE: case TA_OP_F64_GE:
        if (numbers) break;
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_RELATIONAL, .type = TA_BOOLEAN,
            .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
    case TA_ABSTRACT_EQ: case TA_ABSTRACT_NE:
        if (lt != rt || lt == TA_DYNAMIC)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_LOOSE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), opcode == TA_ABSTRACT_NE);
        opcode = opcode == TA_ABSTRACT_EQ ? TA_OP_F64_EQ : TA_OP_F64_NE;
        /* fall through: equal known types compare as strict equality does. */
    case TA_OP_F64_EQ: case TA_OP_F64_NE: {
        bool negate = opcode == TA_OP_F64_NE;
        if (numbers) break;
        if ((lt == TA_DYNAMIC && rt == TA_NUMBER) || (lt == TA_NUMBER && rt == TA_DYNAMIC)) {
            /* Non-number tags are NaN encodings: numeric equality is strict equality here. */
            if (lt == TA_DYNAMIC) left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = left});
            else right = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = right});
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN, .left = left, .right = right});
        }
        if (dynamic) {
            uint8_t known = lt == TA_DYNAMIC ? rt : lt;
            if (known == TA_VOID || known == TA_NULL || known == TA_BOOLEAN)
                return ta_tree_negated(ir, ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN,
                    .left = ta_ir_box(ir, left, 0), .right = ta_ir_box(ir, right, 0)}), negate);
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        }
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        if (lt == rt && lt == TA_BOOLEAN)
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = negate ? TA_OP_I32_NE : TA_OP_I32_EQ, .type = TA_BOOLEAN,
                .left = left, .right = right});
        /* Two different known types, or two singletons: the answer is known; both still run. */
        uint32_t answer = ta_tree_word(ir, (lt == rt) != negate);
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = left}), ta_ir_drop(ir, (ta_ir_drop_fields){.value = right}), answer}, 3}});
    }
    default:
        return 0;
    }
    bool comparison = opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE;
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = comparison ? TA_BOOLEAN : TA_NUMBER, .left = left, .right = right});
}

/* A module's binding read: its global, after the check that it is initialized when it has one. */
static uint32_t ta_tree_module_read(ta_ir *ir, const ta_module_binding *binding, uint32_t site)
{
    uint32_t read = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = binding->type});
    if (!binding->flag) return read;
    uint32_t flag = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->flag - 1, .type = TA_BOOLEAN});
    uint32_t check = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_MODULE_INITIALIZED,
        .type = TA_VOID, .site = site, .arguments = {(uint32_t[]){flag}, 1}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = binding->type, .body = {(uint32_t[]){check, read}, 2}});
}

/* A global the source does not declare, read as the token compiler reads it (ta_global_read,
 * lower-expression.c): a built-in the realm starts with, the script environment, or the global object's
 * property, a ReferenceError when it has none. A planned global is the token compiler's. */
static uint32_t ta_tree_global_read(ta_tree_lowering *lowering, ta_bytes name, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    /* A session variable (a chart's datamodel) is the token compiler's. */
    ta_binding session;
    if (ta_session_binding(lowering->reader, name, &session)) return 0;
    for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_native_methods[ta_initial_globals[i]].name)))
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)ta_initial_globals[i])}, 1}});
    for (size_t i = 0; i < sizeof ta_planned_globals / sizeof ta_planned_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_planned_globals[i]))) return 0;
    uint32_t key;
    if (!ta_intern_string(lowering->reader, lowering->body, (ta_token){.kind = TA_WORD, .text = name}, &key, NULL)) return 0;
    if (lowering->program->script_entries || ta_equal(name, ta_text("Number")) || ta_equal(name, ta_text("BigInt")) ||
        ta_equal(name, ta_text("String")) || ta_equal(name, ta_text("Object")))
        return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SCRIPT_ENVIRONMENT,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)key), ta_tree_word(ir, TA_ENV_READ)}, 2}});
    /* The ReferenceError's message: the name and " is not defined", interned. */
    static const char suffix[] = " is not defined";
    uint8_t text[128];
    if (name.length + sizeof suffix - 1 > sizeof text) return 0;
    ta_copy(text, name.data, name.length);
    ta_copy(text + name.length, suffix, sizeof suffix - 1);
    uint32_t message;
    if (!ta_intern_string(lowering->reader, lowering->body, (ta_token){.kind = TA_WORD,
        .text = {text, name.length + sizeof suffix - 1}}, &message, NULL)) return 0;
    lowering->program->exception_tag = true;
    uint32_t object = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
        .type = TA_RECORD, .site = site});
    uint32_t has = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
        object}, 2}});
    uint32_t missing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = has}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_throw_error(ir,
            (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message, .site = site})}, 1}})});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_READ_FIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site}), ta_tree_word(ir, (int32_t)key)}, 2}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){missing, read}, 2}});
}

/* What the identifier at node reads: a local, a module's binding or a global; 0 for what the token
 * compiler reads (a function as a value, a captured binding, a name in its temporal dead zone). */
static uint32_t ta_tree_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_name name = ta_tree_resolve(lowering, node);
    if (name.kind == TA_TREE_NAME_LOCAL) return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = name.index, .type = name.type});
    if (name.kind != TA_TREE_NAME_NONE) return 0;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    if (reference == TA_RESOLVE_NONE) return 0;
    uint32_t site = ta_tree_site(lowering, node);
    ta_bytes text = ta_tree_text(lowering, node);
    uint32_t binding = resolved->references[reference].binding;
    if (binding != TA_RESOLVE_NONE) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE || entry->kind == TA_BIND_FUNCTION) return 0;
        const ta_module_binding *module = ta_module_name(lowering->program, lowering->reader->source_index, entry->name);
        return module ? ta_tree_module_read(ir, module, site) : 0;
    }
    /* Escaped identifiers are the token compiler's: the text is not the name. */
    for (size_t i = 0; i < text.length; ++i) if (text.data[i] == '\\') return 0;
    if (ta_equal(text, ta_text("undefined")))
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (ta_equal(text, ta_text("NaN"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ta_binary64_nan()});
    if (ta_equal(text, ta_text("Infinity"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0 / 0.0});
    if (ta_callable(lowering->program, lowering->reader->source_index, text) != UINT32_MAX ||
        ta_module_name(lowering->program, lowering->reader->source_index, text)) return 0;
    return ta_tree_global_read(lowering, text, site);
}

/* A name read. The callee of a call is its call's (ta_tree_call). */
static bool ta_tree_identifier(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (lowering->frame_count > 1 && lowering->frames[lowering->frame_count - 2].symbol == TA_GRAMMAR_member_or_call) return true;
    return ta_tree_push(lowering, ta_tree_read(lowering, &frame->node));
}

/* A binary operator's node: its operands left to right, folded at each operator child in order (the
 * grammar keeps a chain of one precedence flat: a + b - c is one node). */
static bool ta_tree_binary(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 2) return false;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t result = values.nodes[0], next = 1;
    do {
        if (ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_operator) continue;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        size_t row = 0, rows = sizeof ta_binary_operators / sizeof ta_binary_operators[0];
        while (row < rows && ta_binary_operators[row].symbol != symbol) ++row;
        if (row == rows || next == values.count) return false;
        result = ta_tree_operation(lowering, &(ta_tree_operation_input){ta_binary_operators[row].opcode, result,
            values.nodes[next++], ta_tree_site(lowering, &child)});
        if (result == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return next == values.count && ta_tree_push(lowering, result);
}

/* A local an assignment or an update writes: the name at node, a writable binding of the function
 * held in a frame local (a const, a name in its temporal dead zone, a cell or a global is refused). */
static bool ta_tree_writable(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_tree_name *name)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier) return false;
    *name = ta_tree_resolve(lowering, node);
    if (name->kind != TA_TREE_NAME_LOCAL) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding == TA_RESOLVE_NONE) return false;
    uint8_t kind = resolved->bindings[resolved->references[reference].binding].kind;
    return kind != TA_BIND_CONST && kind != TA_BIND_IMPORT && kind != TA_BIND_SELF;
}

/* Whether the value of the node being left is dropped: an expression statement's whole expression. */
static bool ta_tree_discarded(const ta_tree_lowering *lowering)
{
    return lowering->frame_count > 1 && lowering->frames[lowering->frame_count - 2].symbol == TA_GRAMMAR_expression_statement;
}

/* A write of value to the local: its value kept, or dropped when the expression's is. A value of
 * another type than the local's is refused unless the local is dynamic (the pass boxes it). */
static bool ta_tree_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    if (type != name->type && !(name->type == TA_DYNAMIC && ta_tree_scalar(type))) return false;
    if (ta_tree_discarded(lowering))
        return ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = name->index, .variable = name->type, .value = value}));
    return ta_tree_push(lowering, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = name->index, .variable = name->type, .value = value}));
}

/* A frame local of the function no binding names: a temporary of the lowering. */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return UINT32_MAX;
    function->local_types[function->local_count] = type;
    return function->parameter_count + function->local_count++;
}

/* An assignment: the target settled on entering (its row of ta_assignment_operators in state[0]),
 * the right side walked, the write made on leaving. */
static bool ta_tree_assignment_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage left = frame->node, operator = frame->node;
    ta_tree_name name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_writable(lowering, &left, &name) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    size_t row = 0, rows = sizeof ta_assignment_operators / sizeof ta_assignment_operators[0];
    while (row < rows && ta_assignment_operators[row].symbol != symbol) ++row;
    if (row == rows || ta_logical_opcode(ta_assignment_operators[row].opcode)) return false;
    frame->state[0] = (uint32_t)row;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_right;
    return true;
}

static bool ta_tree_assignment_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage left = frame->node;
    ta_tree_name name;
    if (values.count != 1 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_writable(lowering, &left, &name))
        return false;
    uint8_t opcode = ta_assignment_operators[frame->state[0]].opcode;
    uint32_t value = values.nodes[0];
    if (opcode != 0) {
        uint32_t read = ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = name.index, .type = name.type});
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, ta_tree_site(lowering, &frame->node)});
    }
    return ta_tree_write(lowering, &name, value);
}

/* ++ and -- of a local of number or dynamic type: prefix or postfix by the operator's place. */
static bool ta_tree_update(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage argument = frame->node, child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    ta_tree_name name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument) || !ta_tree_writable(lowering, &argument, &name) ||
        (name.type != TA_NUMBER && name.type != TA_DYNAMIC) || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    frame->visit = TA_TREE_NONE;
    bool prefix = ta_field(lowering->syntax, cursor) == TA_GRAMMAR_FIELD_operator;
    child = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &child)) return false;
    bool increment = ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_PLUS_PLUS;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    bool discarded = ta_tree_discarded(lowering);
    uint32_t old = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = name.index, .type = name.type}), saved = 0;
    if (!prefix && !discarded) {
        saved = ta_tree_temporary(lowering, name.type);
        if (saved == UINT32_MAX) return false;
        /* x++ gives ToNumeric(x), signed zero and BigInt kept. */
        if (name.type == TA_DYNAMIC)
            old = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
                .site = site, .arguments = {(uint32_t[]){old, ta_tree_word(ir, 0)}, 2}});
        old = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = saved, .variable = name.type, .value = old});
    }
    uint32_t value = name.type == TA_NUMBER ?
        ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = increment ? TA_OP_F64_ADD : TA_OP_F64_SUB, .type = TA_NUMBER,
            .left = old, .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})}) :
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){old, ta_tree_word(ir, increment ? 1 : -1)}, 2}});
    if (prefix || discarded) return ta_tree_write(lowering, &name, value);
    uint32_t write = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = name.index, .variable = name.type, .value = value});
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = name.type});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = name.type, .body = {(uint32_t[]){write, result}, 2}}));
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
    {TA_GRAMMAR_additive_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_multiplicative_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_exponent_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_shift_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_relational_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_equality_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_and_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_xor_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_or_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_assignment_expression, TA_TREE_WALKED, ta_tree_assignment_enter, ta_tree_assignment_leave},
    {TA_GRAMMAR_update_expression, TA_TREE_WALKED, ta_tree_update, NULL},
    {TA_GRAMMAR_member_or_call, TA_TREE_WALKED, ta_tree_call_enter, ta_tree_call_leave},
    {TA_GRAMMAR_call_tail, TA_TREE_WALKED, ta_tree_call_tail, NULL},
    {TA_GRAMMAR_arguments, TA_TREE_WALKED, NULL, NULL},
    /* The operators: their nodes' cases read them. */
    {TA_GRAMMAR_TOKEN_PLUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_ASTERISK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_Div, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PERCENT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_LESS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_CARET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PLUS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_ASTERISK_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_SLASH_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PERCENT_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_LESS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_CARET_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PLUS_PLUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS_MINUS, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_expression_cases = {ta_tree_expression_rows,
                                                sizeof ta_tree_expression_rows / sizeof ta_tree_expression_rows[0]};
