/* Classes lowered from the tree (lower-tree.h): a class's evaluation where it is declared or used as
 * a value, its constructor and methods as units of their own, this, and instanceof.
 *
 * A class evaluates (ECMA-262 15.7.14, ClassDefinitionEvaluation) to its constructor's closure, on
 * which each method is installed in order (TA_INTRINSIC_CLASS_METHOD: on the prototype, or on the
 * constructor when static; an accessor as a getter or a setter), each key evaluated as it is
 * reached. A named class expression's own name is a cell its methods capture, uninitialized until
 * every method is installed. The constructor is the class's explicit constructor method, or a
 * default one (15.7.14, step 14) whose body is the class node itself. Its generic entry throws a
 * TypeError when called without new (10.2.1, step 2). */
#include "lower-tree.h"

/* A frame local no binding names. UINT32_MAX when the frame is full. */
static uint32_t ta_class_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return UINT32_MAX;
    function->local_types[function->local_count] = type;
    return function->parameter_count + function->local_count++;
}

/* Refuses at node, a part of the class the class's own case read: the first refusal stands. */
static bool ta_class_refuse(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (!lowering->has_refused) {
        lowering->refused = *node;
        lowering->has_refused = true;
    }
    return false;
}

static uint32_t ta_class_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

static uint32_t ta_class_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

/* An uninitialized binding's mark (ta_tree_cell_new's). */
static uint32_t ta_class_tdz(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(0), .type = TA_DYNAMIC});
}

/* The derived constructor's this cell, as a handle. */
static uint32_t ta_class_this_cell(ta_tree_lowering *lowering)
{
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = lowering->this_cell - 1, .type = TA_BOOLEAN});
}

/* The parent's constructed object for new.target (13.3.7.1 steps 1 to 6 and 10.2.1.3 step 7): the
 * construct driver called with the callee's [[GetPrototypeOf]] (TA_INTRINSIC_SUPER_CONSTRUCTOR),
 * new.target and the arguments, the last of them the count. */
typedef struct {
    const uint32_t *values; /* The arguments, tagged; NULL forwards the entry's own. */
    uint32_t count;
    uint32_t site;
} ta_class_super_arguments;

static uint32_t ta_class_construct_parent(ta_tree_lowering *lowering, const ta_class_super_arguments *given)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    if (arity + 3 > TA_MAX_LOCALS || given->count > arity) return 0;
    uint32_t arguments[TA_MAX_LOCALS + 3];
    arguments[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 2, .type = TA_DYNAMIC});
    uint32_t callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 1, .type = TA_DYNAMIC});
    arguments[1] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SUPER_CONSTRUCTOR,
        .type = TA_DYNAMIC, .site = given->site, .arguments = {&callee, 1}});
    for (uint32_t index = 0; index < arity; ++index)
        arguments[2 + index] = given->values == NULL ?
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index + 1, .type = TA_DYNAMIC}) :
            index < given->count ? given->values[index] : ta_class_undefined(ir);
    arguments[2 + arity] = given->values == NULL ?
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 3, .type = TA_BOOLEAN}) : ta_class_word(ir, (int32_t)given->count);
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = UINT32_MAX, .type = TA_DYNAMIC,
        .site = given->site, .arguments = {arguments, arity + 3}});
}

static bool ta_class_symbol_is(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node, ta_grammar_symbol symbol)
{
    return ta_symbol(syntax, (const tinyparse_tree_cursor *)node) == symbol;
}

/* Where a descent goes: the node of symbol that starts at offset. */
typedef struct {
    uint32_t offset;
    ta_grammar_symbol symbol;
} ta_class_place;

/* Moves node from the root down to the node at place; false when none is there. */
static bool ta_class_descend(const ta_syntax *syntax, ta_class_place place, tinyparse_tree_cursor_storage *node)
{
    uint32_t offset = place.offset;
    ta_grammar_symbol symbol = place.symbol;
    tinyparse_tree_cursor_init(node, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    for (;;) {
        if (tinyparse_tree_cursor_start_byte(cursor) == offset && ta_symbol(syntax, cursor) == symbol) return true;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (tinyparse_tree_cursor_end_byte(cursor) <= offset)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        if (tinyparse_tree_cursor_start_byte(cursor) > offset) return false;
    }
}

/* The method_definition whose body starts at offset, a member of a class body or of an object literal. */
static bool ta_class_method_at(const ta_syntax *syntax, uint32_t offset, tinyparse_tree_cursor_storage *node)
{
    if (!ta_class_descend(syntax, (ta_class_place){offset, TA_GRAMMAR_statement_block}, node)) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    if (ta_field(syntax, cursor) != TA_GRAMMAR_FIELD_body || !tinyparse_tree_cursor_goto_parent(cursor) ||
        ta_symbol(syntax, cursor) != TA_GRAMMAR_method_definition) return false;
    tinyparse_tree_cursor_storage parent = *node;
    return tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) &&
        (ta_class_symbol_is(syntax, &parent, TA_GRAMMAR_class_body) || ta_class_symbol_is(syntax, &parent, TA_GRAMMAR_object_member));
}

uint8_t ta_tree_class_member(const ta_tree_class_unit *unit, tinyparse_tree_cursor_storage *node)
{
    const ta_lexical *lexical = unit->lexical;
    if (lexical == NULL || lexical->arrow || lexical->fields || lexical->initializer ||
        lexical->static_block)
        return TA_TREE_MEMBER_NONE;
    const ta_function *source = &lexical->source;
    const ta_tokens *tokens = unit->reader->source;
    if (source->callable_kind >= TA_JS_CLASS) {
        tinyparse_tree_cursor_storage class_node;
        if (!ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_class_declaration}, &class_node) &&
            !ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_class_expression}, &class_node))
            return TA_TREE_MEMBER_NONE;
        ta_reader at = *unit->reader;
        at.position = 0;
        if (tokens->tokens[ta_token_at_byte(&at, source->text_start)].default_constructor) {
            *node = class_node;
            return TA_TREE_MEMBER_DEFAULT;
        }
    } else if (!lexical->method) return TA_TREE_MEMBER_NONE;
    if (source->body == 0 || source->body > tokens->count) return TA_TREE_MEMBER_NONE;
    if (!ta_class_method_at(unit->syntax, tokens->tokens[source->body - 1].offset, node)) return TA_TREE_MEMBER_NONE;
    return source->callable_kind >= TA_JS_CLASS ? TA_TREE_MEMBER_CONSTRUCTOR : TA_TREE_MEMBER_METHOD;
}

uint32_t ta_tree_class_prologue(ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    if (body->generic_source == NULL || body->generic_source->callable_kind < TA_JS_CLASS) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t message;
    if (!ta_intern_string(lowering->reader, lowering->body, (ta_token){.kind = TA_WORD, .text = ta_text("Class constructor requires new")},
                          &message, NULL)) {
        ir->failed = true;
        return 0;
    }
    lowering->program->exception_tag = true;
    uint32_t new_target = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = body->program->arity + 2, .type = TA_DYNAMIC});
    uint32_t missing = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN, .left = new_target,
        .right = ta_class_undefined(ir)});
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)message});
    uint32_t check = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = missing,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})});
    if (body->generic_source->callable_kind != TA_JS_DERIVED || body->lexical == NULL || body->lexical->implicit_derived) return check;
    /* A derived constructor's this is uninitialized until super() binds it (9.1.1.3, BindThisValue):
     * a cell its this reads, its returns check and super() fills. */
    uint32_t cell = ta_class_temporary(lowering, TA_BOOLEAN);
    if (cell == UINT32_MAX) {
        ir->failed = true;
        return 0;
    }
    lowering->this_cell = cell + 1;
    uint32_t mark = ta_class_tdz(ir);
    uint32_t statements[2] = {check, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cell, .variable = TA_BOOLEAN,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
            .arguments = {&mark, 1}})})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 2}});
}

uint32_t ta_tree_default_constructor(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    ta_function *function = lowering->body->function;
    if (function->result_type != TA_DYNAMIC) return 0;
    ir->result = TA_DYNAMIC;
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER});
    uint32_t check = ta_tree_class_prologue(lowering);
    if (check != 0) ta_ir_attach(ir, root, check);
    /* A derived class's default constructor passes its arguments on (15.7.14, step 14.a). */
    const ta_lexical *lexical = lowering->body->lexical;
    uint32_t value = lexical != NULL && lexical->implicit_derived ?
        ta_class_construct_parent(lowering, &(ta_class_super_arguments){NULL, 0, 0}) : ta_class_undefined(ir);
    if (value == 0) return 0;
    ta_ir_attach(ir, root, ta_ir_return(ir, (ta_ir_return_fields){.value = value}));
    ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
    return ir->failed ? 0 : root;
}

/* this (ECMA-262 9.4.4, ResolveThisBinding): a generic entry's receiver; undefined in a direct
 * definition, a module's strict function called without one. An arrow's is its parent's. */
uint32_t ta_tree_class_this(ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    if (body->lexical != NULL && body->lexical->arrow) return 0;
    ta_ir *ir = &lowering->ir;
    if (body->generic_source == NULL) return ta_class_undefined(ir);
    if (lowering->this_cell == 0) return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = 0, .type = TA_DYNAMIC});
    /* A derived constructor's: its cell, a ReferenceError before super() (9.1.1.3.4, GetThisBinding). */
    uint32_t kept = ta_class_temporary(lowering, TA_DYNAMIC), message;
    if (kept == UINT32_MAX || !ta_intern_string(lowering->reader, lowering->body, (ta_token){.kind = TA_WORD,
        .text = ta_text("Must call super constructor before accessing this")}, &message, NULL)) return 0;
    uint32_t handle = ta_class_this_cell(lowering);
    uint32_t read = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept, .variable = TA_DYNAMIC,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
            .arguments = {&handle, 1}})});
    uint32_t missing = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN, .left = read,
        .right = ta_class_tdz(ir)});
    lowering->program->exception_tag = true;
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message});
    uint32_t statements[2] = {ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = missing,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})}),
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 2}});
}

static bool ta_class_this(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    uint32_t value = ta_tree_class_this(lowering);
    return value != 0 && ta_tree_push(lowering, value);
}

/* Whether node is trivia or one of an argument list's punctuators. */
static bool ta_class_punctuation(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)node);
    return symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
        symbol == TA_GRAMMAR_TOKEN_COMMA || symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
        symbol == TA_GRAMMAR_block_comment;
}

/* The arguments of a call, lowered and boxed into values; false refuses (a spread, too many). */
typedef struct {
    uint32_t *values;
    uint32_t count, capacity, site;
} ta_class_argument_list;

static bool ta_class_arguments(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *arguments, ta_class_argument_list *list)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage argument = *arguments;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&argument)) do {
        if (ta_class_punctuation(lowering->syntax, &argument)) continue;
        if (ta_class_symbol_is(lowering->syntax, &argument, TA_GRAMMAR_spread_element) || list->count == list->capacity)
            return ta_class_refuse(lowering, &argument);
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &argument) || lowering->value_count != height + 1) return false;
        uint32_t value = lowering->values[--lowering->value_count];
        list->values[list->count++] = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, list->site);
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&argument));
    return true;
}

/* super(arguments) (13.3.7.1): the parent constructed, then this bound to it (BIND_SUPER throws a
 * ReferenceError when it was already); its value is this. */
static uint32_t ta_class_super_call(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *arguments, uint32_t site)
{
    if (lowering->this_cell == 0) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t values[TA_MAX_LOCALS];
    ta_class_argument_list list = {values, 0, TA_MAX_LOCALS, site};
    if (!ta_class_arguments(lowering, arguments, &list)) return 0;
    uint32_t constructed = ta_class_construct_parent(lowering, &(ta_class_super_arguments){values, list.count, site});
    if (constructed == 0) return 0;
    uint32_t bound[2] = {ta_class_this_cell(lowering), constructed};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIND_SUPER, .type = TA_DYNAMIC,
        .site = site, .arguments = {bound, 2}});
}

/* super.name and super[key] (13.3.7.1, MakeSuperPropertyReference, then GetValue): the key read
 * from the home object's prototype with this as the receiver, as Reflect.get(prototype, key,
 * this) does. The home is the method's last closure cell. this is kept in a local for a call. */
typedef struct {
    const tinyparse_tree_cursor_storage *tail; /* The member's call_tail. */
    uint32_t this_local;
    uint32_t site;
} ta_class_super_member;

static uint32_t ta_class_super_property(ta_tree_lowering *lowering, const ta_class_super_member *member)
{
    ta_ir *ir = &lowering->ir;
    const ta_lexical *lexical = lowering->body->lexical;
    uint32_t arity = lowering->program->arity, site = member->site;
    if (lexical == NULL || !lexical->home || lowering->body->generic_source == NULL || arity < 3 || arity + 3 > TA_MAX_LOCALS) return 0;
    uint32_t this_value = ta_tree_class_this(lowering);
    if (this_value == 0) return 0;
    uint32_t kept = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = member->this_local, .variable = TA_DYNAMIC, .value = this_value});
    tinyparse_tree_cursor_storage key = *member->tail;
    uint32_t name = 0;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &key)) {
        if (!ta_class_symbol_is(lowering->syntax, &key, TA_GRAMMAR_identifier_name)) return 0;
        name = ta_tree_name_string(lowering, &key);
    } else if ((key = *member->tail, ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &key))) {
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &key) || lowering->value_count != height + 1) return 0;
        name = lowering->values[--lowering->value_count];
    }
    if (name == 0) return 0;
    if (ir->nodes[name].type != TA_DYNAMIC) name = ta_ir_box(ir, name, site);
    uint32_t cell[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 1, .type = TA_DYNAMIC}),
                        ta_class_word(ir, (int32_t)lexical->capture_count)};
    uint32_t handle = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
        .type = TA_BOOLEAN, .arguments = {cell, 2}});
    uint32_t home = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
        .arguments = {&handle, 1}});
    uint32_t arguments[TA_MAX_LOCALS + 3];
    arguments[0] = ta_class_undefined(ir);
    arguments[1] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_STATIC_REFLECT_GET,
        .type = TA_DYNAMIC});
    arguments[2] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_PROTOTYPE,
        .type = TA_DYNAMIC, .site = site, .arguments = {&home, 1}});
    arguments[3] = name;
    arguments[4] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = member->this_local, .type = TA_DYNAMIC});
    for (uint32_t index = 3; index < arity; ++index) arguments[2 + index] = ta_class_undefined(ir);
    arguments[2 + arity] = ta_class_word(ir, 3);
    uint32_t read = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = site, .arguments = {arguments, arity + 3}});
    uint32_t statements[2] = {kept, read};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 2}});
}

/* super.name(arguments) (13.3.6.1): the property's value called with this as its receiver. */
static uint32_t ta_class_super_method(ta_tree_lowering *lowering, const ta_class_super_member *member,
                                      const tinyparse_tree_cursor_storage *arguments)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    uint32_t function = ta_class_super_property(lowering, member);
    if (function == 0) return 0;
    uint32_t values[TA_MAX_LOCALS + 3];
    ta_class_argument_list list = {values + 2, 0, arity, member->site};
    if (!ta_class_arguments(lowering, arguments, &list)) return 0;
    values[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = member->this_local, .type = TA_DYNAMIC});
    values[1] = function;
    /* The receiver is read after the property, which sets its local: the sequence first. */
    uint32_t callee = ta_class_temporary(lowering, TA_DYNAMIC);
    if (callee == UINT32_MAX) return 0;
    uint32_t setup = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee, .variable = TA_DYNAMIC, .value = function});
    values[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC});
    for (uint32_t index = list.count; index < arity; ++index) values[2 + index] = ta_class_undefined(ir);
    values[2 + arity] = ta_class_word(ir, (int32_t)list.count);
    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = member->site, .arguments = {values, arity + 3}});
    uint32_t statements[2] = {setup, call};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 2}});
}

bool ta_tree_super_chain(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    frame->visit = TA_TREE_NONE;
    tinyparse_tree_cursor_storage tail = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t tails = 0, site = ta_tree_site(lowering, &frame->node);
    tinyparse_tree_cursor_storage first, second;
    do {
        if (!ta_class_symbol_is(lowering->syntax, &tail, TA_GRAMMAR_call_tail)) continue;
        if (tails == 0) first = tail;
        if (tails == 1) second = tail;
        ++tails;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    tinyparse_tree_cursor_storage arguments = first;
    uint32_t value = 0;
    if (tails == 1 && ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments))
        value = ta_class_super_call(lowering, &arguments, site);
    else if (tails >= 1 && tails <= 2 && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) {
        uint32_t this_local = ta_class_temporary(lowering, TA_DYNAMIC);
        if (this_local == UINT32_MAX) return false;
        ta_class_super_member member = {&first, this_local, site};
        arguments = second;
        if (tails == 1) value = ta_class_super_property(lowering, &member);
        else if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) value = ta_class_super_method(lowering, &member, &arguments);
    }
    if (value == 0) return ta_class_refuse(lowering, &frame->node);
    return ta_tree_push(lowering, value);
}

bool ta_tree_class_returns(ta_tree_lowering *lowering, uint32_t root)
{
    if (lowering->this_cell == 0) return true;
    ta_ir *ir = &lowering->ir;
    uint32_t count = ir->count;
    for (uint32_t index = root; index < count && !ir->failed; ++index) {
        if (ir->nodes[index].kind != TA_IR_RETURN) continue;
        uint32_t value = ir->nodes[index].first;
        if (value != 0) {
            ir->nodes[value].parent = 0;
            ir->nodes[value].next = 0;
            ir->nodes[index].first = ir->nodes[index].last = 0;
        } else value = ta_class_undefined(ir);
        uint32_t arguments[2] = {value, ta_class_this_cell(lowering)};
        ta_ir_attach(ir, index, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_DERIVED_RESULT,
            .type = TA_DYNAMIC, .site = ir->nodes[index].site, .arguments = {arguments, 2}}));
    }
    return !ir->failed;
}

uint32_t ta_tree_instanceof(ta_tree_lowering *lowering, const ta_tree_operands *operands)
{
    /* InstanceofOperator (13.10.2): the target's @@hasInstance called with the value, its result
     * ToBoolean; without one, OrdinaryHasInstance (TA_INTRINSIC_INSTANCE_METHOD checks the target is
     * an object, TA_INTRINSIC_ORDINARY_INSTANCE that it is callable). */
    ta_ir *ir = &lowering->ir;
    uint32_t site = operands->site, arity = lowering->program->arity;
    if (operands->left == 0 || operands->right == 0 || arity + 3 > TA_MAX_LOCALS) return 0;
    uint32_t value = ta_class_temporary(lowering, TA_DYNAMIC), target = ta_class_temporary(lowering, TA_DYNAMIC);
    uint32_t method = ta_class_temporary(lowering, TA_DYNAMIC);
    if (method == UINT32_MAX) return 0;
    uint32_t left = operands->left, right = operands->right;
    if (ir->nodes[left].type != TA_DYNAMIC) left = ta_ir_box(ir, left, site);
    if (ir->nodes[right].type != TA_DYNAMIC) right = ta_ir_box(ir, right, site);
    uint32_t setup[2] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value, .variable = TA_DYNAMIC, .value = left}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = target, .variable = TA_DYNAMIC, .value = right})};
    uint32_t read_target = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC});
    uint32_t found = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = method, .variable = TA_DYNAMIC,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_INSTANCE_METHOD,
            .type = TA_DYNAMIC, .site = site, .arguments = {&read_target, 1}})});
    uint32_t none = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN, .left = found,
        .right = ta_class_undefined(ir)});
    uint32_t ordinary_arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC}),
                                      ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC})};
    uint32_t ordinary = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ORDINARY_INSTANCE,
        .type = TA_BOOLEAN, .site = site, .arguments = {ordinary_arguments, 2}});
    uint32_t arguments[TA_MAX_LOCALS + 3];
    arguments[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC});
    arguments[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = method, .type = TA_DYNAMIC});
    for (uint32_t index = 0; index < arity; ++index)
        arguments[2 + index] = index == 0 ? ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC}) :
            ta_class_undefined(ir);
    arguments[2 + arity] = ta_class_word(ir, 1);
    if (arity == 0) return 0;
    uint32_t called = ta_tree_truth(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .site = site, .arguments = {arguments, arity + 3}}), site);
    if (called == 0) return 0;
    uint32_t choice = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .site = site, .condition = none,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&ordinary, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&called, 1}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){setup[0], setup[1], choice}, 3}});
}

/* The closure id the scanner put on the node's first token. */
static uint32_t ta_class_closure_id(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t site = ta_tree_site(lowering, node);
    return site == 0 ? 0 : lowering->reader->source->tokens[site - 1].closure;
}

/* A method's key as a tagged property key (7.1.19, ToPropertyKey): a name or a string as its
 * string, a number as its number, a computed key's value converted. 0 refuses. */
static uint32_t ta_class_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, key);
    tinyparse_tree_cursor_storage child = *key;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    uint32_t value = 0;
    if (symbol == TA_GRAMMAR_identifier_name) value = ta_tree_name_string(lowering, &child);
    else if (symbol == TA_GRAMMAR_string || symbol == TA_GRAMMAR_number) {
        if (!ta_tree_lower(lowering, &child) || lowering->value_count == 0) return 0;
        value = lowering->values[--lowering->value_count];
    } else if (symbol == TA_GRAMMAR_computed_property_name) {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_expression, &child) || !ta_tree_lower(lowering, &child) ||
            lowering->value_count == 0) return 0;
        value = lowering->values[--lowering->value_count];
        if (ir->nodes[value].type != TA_DYNAMIC) value = ta_ir_box(ir, value, site);
        return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_NAME, .type = TA_DYNAMIC,
            .site = site, .arguments = {&value, 1}});
    }
    if (value == 0) return 0;
    return ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
}

/* One element of the class body installed on the class value: a method, or nothing for the
 * constructor and a semicolon. false refuses at the element. */
typedef struct {
    uint32_t value; /* The class so far: TA_INTRINSIC_CLASS_METHOD's result. */
} ta_class_evaluation;

/* A method element, for its early errors: the key, the parameters and the flags gathered. */
typedef struct {
    tinyparse_tree_cursor_storage key;        /* property_key */
    tinyparse_tree_cursor_storage parameters; /* formal_parameters */
    uint32_t flags;                           /* TA_METHOD_STATIC, _GET, _SET */
} ta_class_element;

/* Whether a property key is the name or string name: a string's text between its quotes, so an
 * escaped spelling is not seen (unverified against escapes). */
static bool ta_class_key_is(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key, ta_bytes name)
{
    tinyparse_tree_cursor_storage first = *key;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return false;
    if (ta_class_symbol_is(lowering->syntax, &first, TA_GRAMMAR_identifier_name)) return ta_tree_name_is(lowering, &first, name);
    if (!ta_class_symbol_is(lowering->syntax, &first, TA_GRAMMAR_string)) return false;
    ta_bytes text = ta_tree_text(lowering, &first);
    return text.length == name.length + 2 && ta_equal((ta_bytes){text.data + 1, name.length}, name);
}

/* The early errors of a method element (ECMA-262 15.4.1, 15.7.1): a getter takes no parameter,
 * a setter exactly one that is not a rest; a prototype method named constructor is no accessor,
 * and no static method is named prototype. false reports the error. */
static bool ta_class_early(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *method, const ta_class_element *element)
{
    uint32_t count = 0;
    bool rest = false;
    tinyparse_tree_cursor_storage child = element->parameters;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) do {
        if (!ta_class_symbol_is(lowering->syntax, &child, TA_GRAMMAR_formal_parameter)) continue;
        ta_bytes text = ta_tree_text(lowering, &child);
        rest = rest || (text.length >= 3 && ta_equal((ta_bytes){text.data, 3}, ta_text("...")));
        ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
    if ((element->flags & TA_METHOD_GET) && count != 0)
        return ta_tree_early_error(lowering, &element->parameters, "A getter takes no parameters"), false;
    if ((element->flags & TA_METHOD_SET) && (count != 1 || rest))
        return ta_tree_early_error(lowering, &element->parameters, "A setter takes exactly one parameter"), false;
    bool accessor = (element->flags & (TA_METHOD_GET | TA_METHOD_SET)) != 0;
    if (!(element->flags & TA_METHOD_STATIC) && accessor && ta_class_key_is(lowering, &element->key, ta_text("constructor")))
        return ta_tree_early_error(lowering, method, "constructor is a reserved class accessor name"), false;
    if ((element->flags & TA_METHOD_STATIC) && ta_class_key_is(lowering, &element->key, ta_text("prototype")))
        return ta_tree_early_error(lowering, method, accessor ? "prototype is a reserved class accessor name" :
            "prototype is a reserved static method name"), false;
    return true;
}

static bool ta_class_method(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *method, ta_class_evaluation *evaluation)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage parameters = *method;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameters, &parameters)) return false;
    uint32_t id = ta_class_closure_id(lowering, &parameters);
    if (id == 0) return false;
    uint8_t form = lowering->reader->source->tokens[ta_tree_site(lowering, &parameters) - 1].form;
    if (form == TA_FORM_CLASS_CTOR || form == TA_FORM_DERIVED_CTOR) return true; /* The class's own closure. */
    uint32_t flags = 0;
    tinyparse_tree_cursor_storage child = *method;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    tinyparse_tree_cursor_storage key;
    bool keyed = false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_static) flags |= TA_METHOD_STATIC;
        if (symbol != TA_GRAMMAR_method_head) continue;
        tinyparse_tree_cursor_storage head = child;
        tinyparse_tree_cursor *part = (tinyparse_tree_cursor *)&head;
        if (!tinyparse_tree_cursor_goto_first_child(part)) return false;
        do {
            ta_grammar_symbol kind = ta_symbol(lowering->syntax, part);
            if (kind == TA_GRAMMAR_kw_get) flags |= TA_METHOD_GET;
            else if (kind == TA_GRAMMAR_kw_set) flags |= TA_METHOD_SET;
            else if (kind == TA_GRAMMAR_property_key) {
                key = head;
                keyed = true;
            }
        } while (tinyparse_tree_cursor_goto_next_sibling(part));
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (!keyed) return false;
    tinyparse_tree_cursor_storage first = key;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
        ta_class_symbol_is(lowering->syntax, &first, TA_GRAMMAR_private_property_identifier))
        return ta_class_refuse(lowering, &first);
    if (!ta_class_early(lowering, method, &(ta_class_element){key, parameters, flags})) return false;
    uint32_t name = ta_class_key(lowering, &key);
    uint32_t closure = ta_tree_member_closure(lowering, &(ta_tree_member_site){method, id});
    if (name == 0 || closure == 0) return false;
    uint32_t arguments[4] = {evaluation->value, name, closure, ta_class_word(ir, (int32_t)flags)};
    evaluation->value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLASS_METHOD,
        .type = TA_FUNCTION, .site = ta_tree_site(lowering, method), .arguments = {arguments, 4}});
    return true;
}

/* The class's constructor closure: its explicit constructor's, with that method's captures, or
 * the default one's, which captures nothing. */
static uint32_t ta_class_constructor(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *class_node,
                                     const tinyparse_tree_cursor_storage *body)
{
    const ta_token *tokens = lowering->reader->source->tokens;
    uint32_t site = ta_tree_site(lowering, class_node);
    if (site == 0) return 0;
    const ta_token *head = &tokens[site - 1];
    if (head->default_constructor) return ta_tree_member_closure(lowering, &(ta_tree_member_site){NULL, head->default_constructor});
    if (!head->constructor_token) return 0;
    uint32_t id = tokens[head->constructor_token].closure;
    tinyparse_tree_cursor_storage member = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&member;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_method_definition) continue;
        tinyparse_tree_cursor_storage parameters = member;
        if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameters, &parameters) && ta_class_closure_id(lowering, &parameters) == id)
            return ta_tree_member_closure(lowering, &(ta_tree_member_site){&member, id});
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return 0;
}

/* The class at node evaluated (15.7.14): its value, the class's constructor, tagged. The name
 * of a named class expression is its own binding, a cell its methods capture, initialized once
 * every method is installed. 0 refuses. */
typedef struct {
    const tinyparse_tree_cursor_storage *node;
    uint32_t *statements; /* What runs before the value's own evaluation: the self cell. */
    uint32_t *count;
} ta_class_site;

static uint32_t ta_class_value(ta_tree_lowering *lowering, const ta_class_site *site)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage body = *site->node, heritage = {0};
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&body;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_decorator) { ta_class_refuse(lowering, &body); return 0; }
        if (symbol == TA_GRAMMAR_class_heritage) heritage = body;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    body = *site->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &body)) return 0;
    /* A named class expression's own name: uninitialized while the class evaluates (15.7.14, step 3). */
    tinyparse_tree_cursor_storage name = *site->node;
    if (ta_class_symbol_is(lowering->syntax, site->node, TA_GRAMMAR_class_expression) &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) {
        uint32_t binding = ta_tree_declared(lowering, &name);
        if (binding != TA_RESOLVE_NONE && lowering->resolved->bindings[binding].captured) {
            uint32_t statement = 0;
            if (!ta_tree_cell_declare(lowering, binding, &statement)) return 0;
            if (statement != 0) site->statements[(*site->count)++] = statement;
        }
    }
    /* The heritage, evaluated before the constructor is made (15.7.14, steps 8 and 14); the
     * prototypes linked to its (TA_INTRINSIC_CLASS_EXTENDS throws when it is no constructor). */
    uint32_t parent = 0;
    if (ta_class_symbol_is(lowering->syntax, &heritage, TA_GRAMMAR_class_heritage)) {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &heritage)) return 0;
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &heritage) || lowering->value_count != height + 1) return 0;
        parent = lowering->values[--lowering->value_count];
        parent = ir->nodes[parent].type == TA_DYNAMIC ? parent : ta_ir_box(ir, parent, ta_tree_site(lowering, &heritage));
    }
    ta_class_evaluation evaluation = {ta_class_constructor(lowering, site->node, &body)};
    if (evaluation.value == 0) return 0;
    if (parent != 0) {
        uint32_t linked[2] = {parent, evaluation.value};
        evaluation.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLASS_EXTENDS,
            .type = TA_FUNCTION, .site = ta_tree_site(lowering, site->node), .arguments = {linked, 2}});
    }
    tinyparse_tree_cursor_storage member = body;
    cursor = (tinyparse_tree_cursor *)&member;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_method_definition) {
            if (!ta_class_method(lowering, &member, &evaluation)) { ta_class_refuse(lowering, &member); return 0; }
        } else if (symbol == TA_GRAMMAR_field_definition || symbol == TA_GRAMMAR_class_static_block ||
                   symbol == TA_GRAMMAR_decorator) { ta_class_refuse(lowering, &member); return 0; }
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    /* The class as a value: tagged, as every operator takes it. */
    return ir->failed ? 0 : ta_ir_box(ir, evaluation.value, ta_tree_site(lowering, site->node));
}

/* class C { ... } as a statement: C initialized with the class (15.7.15). */
static bool ta_class_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage name = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
    uint32_t binding = ta_tree_declared(lowering, &name);
    if (binding == TA_RESOLVE_NONE) return false;
    uint32_t statements[3], count = 0;
    /* A captured name gets its cell first: the methods capture it, uninitialized until here. */
    if (lowering->resolved->bindings[binding].captured) {
        uint32_t statement = 0;
        if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
        if (statement != 0) statements[count++] = statement;
    }
    uint32_t value = ta_class_value(lowering, &(ta_class_site){&frame->node, statements, &count});
    if (value == 0) return false;
    uint32_t initialized = ta_tree_initialize(lowering, &name, value);
    if (initialized == 0) return false;
    statements[count++] = initialized;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, count}}));
}

/* A class as a value (15.7.16). */
static bool ta_class_expression(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    uint32_t statements[4], count = 0;
    uint32_t value = ta_class_value(lowering, &(ta_class_site){&frame->node, statements, &count});
    if (value == 0) return false;
    tinyparse_tree_cursor_storage name = frame->node;
    bool named = ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name);
    uint32_t binding = named ? ta_tree_declared(lowering, &name) : TA_RESOLVE_NONE;
    if (binding == TA_RESOLVE_NONE || !lowering->resolved->bindings[binding].captured) return ta_tree_push(lowering, value);
    uint32_t kept = ta_class_temporary(lowering, TA_DYNAMIC);
    if (kept == UINT32_MAX) return false;
    statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept, .variable = TA_DYNAMIC, .value = value});
    uint32_t initialized = ta_tree_initialize(lowering, &name, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept,
        .type = TA_DYNAMIC}));
    if (initialized == 0) return false;
    statements[count++] = initialized;
    statements[count++] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, count}}));
}

static const ta_tree_case ta_tree_class_rows[] = {
    {TA_GRAMMAR_kw_this, TA_TREE_WALKED, ta_class_this, NULL},
    {TA_GRAMMAR_kw_instanceof, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_declaration, TA_TREE_OPAQUE, ta_class_declaration, NULL},
    {TA_GRAMMAR_class_expression, TA_TREE_OPAQUE, ta_class_expression, NULL},
    /* Where a class is the root of its default constructor, or a method the root of its own unit,
     * coverage walks these; the class's evaluation reads them itself. */
    {TA_GRAMMAR_kw_class, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_body, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_method_definition, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_method_head, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_static, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_heritage, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_extends, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_super, TA_TREE_WALKED, NULL, NULL}, /* Read by its chain (ta_tree_super_chain). */
};
const ta_tree_cases ta_tree_class_cases = {ta_tree_class_rows, sizeof ta_tree_class_rows / sizeof ta_tree_class_rows[0]};
