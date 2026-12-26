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
#include "hints.h"

/* A frame local no binding names. UINT32_MAX when the frame is full. */
static uint32_t ta_class_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    return ta_tree_take_temporary(lowering, type);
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

/* A number as a tagged value: a decorators helper's kind or placement. */
static uint32_t ta_class_tagged_number(ta_ir *ir, double number)
{
    return ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = number}), 0);
}

/* A call of the decorators helper's function name (imports.c, ta_decorator_helper) on tagged
 * arguments, as a statement when its result is dropped; 0 when the program has no helper. */
typedef struct {
    const char *name;
    ta_ir_children arguments;
    bool statement;
} ta_class_helper_call;

static uint32_t ta_class_decorators_call(ta_tree_lowering *lowering, const ta_class_helper_call *call)
{
    const ta_program *program = lowering->program;
    if (!program->decorator_helper) return 0;
    uint32_t helper = ta_find_function(program, program->decorator_helper - 1, ta_text(call->name));
    if (helper == UINT32_MAX) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t value = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper,
        .type = program->functions[helper].result_type, .arguments = call->arguments});
    if (value == 0 || !call->statement || ir->nodes[value].type == TA_VOID) return value;
    return ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
}

/* The class's decorator record, read from its local. */
static uint32_t ta_class_record(ta_tree_lowering *lowering)
{
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = lowering->decorations - 1, .type = TA_DYNAMIC});
}

/* A decorator's value, its expression after the @ evaluated (decorators proposal,
 * DecoratorEvaluation), tagged; 0 refuses. */
static uint32_t ta_class_decorator_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *decorator)
{
    tinyparse_tree_cursor_storage child = *decorator;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0; /* The @. */
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return 0;
    } while (ta_trivia_symbol(ta_symbol(lowering->syntax, cursor)));
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, &child) || lowering->value_count != height + 1) return 0;
    uint32_t value = lowering->values[--lowering->value_count];
    return lowering->ir.nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(&lowering->ir, value, ta_tree_site(lowering, &child));
}

/* Whether an element or a class has a decorator of its own. */
static bool ta_class_decorated(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_decorator) return true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return false;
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

/* The constructor's parent, its function object's [[GetPrototypeOf]]: in an arrow or a direct eval's
 * code, the constructor's through the cell they captured. */
static uint32_t ta_class_parent(ta_tree_lowering *lowering, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->program->arity + 1, .type = TA_DYNAMIC});
    if (lowering->callee_cell != 0) {
        uint32_t handle = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->callee_cell - 1, .type = TA_BOOLEAN});
        callee = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
            .arguments = {&handle, 1}});
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SUPER_CONSTRUCTOR,
        .type = TA_DYNAMIC, .site = site, .arguments = {&callee, 1}});
}

static uint32_t ta_class_construct_parent(ta_tree_lowering *lowering, const ta_class_super_arguments *given)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    if (arity + 3 > TA_MAX_OPERANDS || given->count > arity) return 0;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    /* In an arrow, its constructor's new.target and function object, through the cells it captured. */
    arguments[0] = ta_tree_new_target(lowering);
    if (arguments[0] == 0 || (given->values == NULL && lowering->callee_cell != 0)) return 0;
    arguments[1] = ta_class_parent(lowering, given->site);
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

/* The value of the field_definition that starts at offset: a field's initializer. */
static bool ta_class_initializer_at(const ta_syntax *syntax, uint32_t offset, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_init(node, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    for (;;) {
        if (tinyparse_tree_cursor_start_byte(cursor) == offset && ta_field(syntax, cursor) == TA_GRAMMAR_FIELD_value) {
            tinyparse_tree_cursor_storage parent = *node;
            if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) &&
                ta_class_symbol_is(syntax, &parent, TA_GRAMMAR_field_definition)) return true;
        }
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (tinyparse_tree_cursor_end_byte(cursor) <= offset)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        if (tinyparse_tree_cursor_start_byte(cursor) > offset) return false;
    }
}

uint8_t ta_tree_class_member(const ta_tree_class_unit *unit, tinyparse_tree_cursor_storage *node)
{
    const ta_lexical *lexical = unit->lexical;
    if (lexical == NULL || lexical->arrow) return TA_TREE_MEMBER_NONE;
    const ta_function *source = &lexical->source;
    /* An auto-accessor's getter or setter: the field itself, whose body the compiler makes. */
    if (lexical->auto_accessor)
        return ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_field_definition}, node) ?
            TA_TREE_MEMBER_AUTO_ACCESSOR : TA_TREE_MEMBER_NONE;
    /* A field's initializer or a static block: a function of its own (15.7.10, 15.7.11), its node
     * found from the start of its value or of its block's brace. An anonymous class as a field's
     * value takes the key as its name: the initializer's parameter (ta_class_value names it). */
    if (lexical->initializer) {
        if (!lexical->static_block) return ta_class_initializer_at(unit->syntax, source->text_start, node) ?
            TA_TREE_MEMBER_INITIALIZER : TA_TREE_MEMBER_NONE;
        if (!ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_statement_block}, node) ||
            !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)node) ||
            !ta_class_symbol_is(unit->syntax, node, TA_GRAMMAR_class_static_block)) return TA_TREE_MEMBER_NONE;
        return TA_TREE_MEMBER_BLOCK;
    }
    if (source->callable_kind >= TA_JS_CLASS) {
        tinyparse_tree_cursor_storage class_node;
        if (!ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_class_declaration}, &class_node) &&
            !ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_abstract_class_declaration}, &class_node) &&
            !ta_class_descend(unit->syntax, (ta_class_place){source->text_start, TA_GRAMMAR_class_expression}, &class_node))
            return TA_TREE_MEMBER_NONE;
        if (source->body == 0) { /* A default constructor: the class itself. */
            *node = class_node;
            return TA_TREE_MEMBER_DEFAULT;
        }
    } else if (!lexical->method) return TA_TREE_MEMBER_NONE;
    if (source->body == 0 || !ta_class_method_at(unit->syntax, source->body, node)) return TA_TREE_MEMBER_NONE;
    return source->callable_kind >= TA_JS_CLASS ? TA_TREE_MEMBER_CONSTRUCTOR : TA_TREE_MEMBER_METHOD;
}

/* Whether a field's initializer is an anonymous function, whose name the field's key becomes
 * (15.7.10, ClassFieldDefinitionEvaluation through NamedEvaluation): its value, past parentheses,
 * is a function expression or an arrow with no name of its own. */
static bool ta_class_names_value(const ta_tree_lowering *lowering, const ta_class_field *field)
{
    if (!field->initializer || field->kind == TA_FIELD_BLOCK) return false;
    const ta_program *program = lowering->program;
    if (program->closures[field->initializer - 1]->named_class) return false; /* Named before its statics. */
    const ta_function *initializer = &program->closures[field->initializer - 1]->source;
    tinyparse_tree_cursor_storage value;
    if (!ta_class_initializer_at(lowering->syntax, initializer->text_start, &value)) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&value;
    while (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_parenthesized_expression) {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
               ta_trivia_symbol(ta_symbol(lowering->syntax, cursor)))
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    if (symbol == TA_GRAMMAR_arrow_function) return true;
    tinyparse_tree_cursor_storage name = value;
    return symbol == TA_GRAMMAR_function_expression && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name);
}

/* A placement's fields defined on a receiver (InitializeInstanceElements, 7.3.34, and the static
 * ones, 15.7.14 step 31): each key and initializer read from the class's list, the initializer
 * called with the receiver as this, its value defined as an own property (field_define); a
 * static block's value dropped. The list and the receiver are locals. */
typedef struct {
    const ta_class_field *fields;
    bool instance;
    uint32_t receiver; /* A local, tagged. */
    uint32_t list; /* A local, the list's handle. */
} ta_class_placement;

static uint32_t ta_class_list_read(ta_ir *ir, const ta_class_placement *placement, uint32_t index)
{
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = placement->list, .type = TA_ARRAY}),
                             ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)index})};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_READ, .type = TA_DYNAMIC,
        .arguments = {arguments, 2}});
}

static bool ta_class_define_fields(ta_tree_lowering *lowering, const ta_class_placement *placement, uint32_t sequence)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    if (arity + 3 > TA_MAX_OPERANDS) return false;
    for (const ta_class_field *field = placement->fields; field != NULL; field = field->next) {
        if ((field->kind == TA_FIELD_INSTANCE) != placement->instance) continue;
        /* A decorated class's placement runs its extra initializers first, its entry's key the
         * class's decorator record. */
        if (field->decorated == TA_FIELD_EXTRA) {
            uint32_t arguments[3] = {ta_class_list_read(ir, placement, 2 * field->index),
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = placement->receiver, .type = TA_DYNAMIC}),
                ta_class_tagged_number(ir, placement->instance ? 0 : 1)};
            uint32_t extra = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsExtra", {arguments, 3}, true});
            if (extra == 0) return false;
            ta_ir_attach(ir, sequence, extra);
            continue;
        }
        uint32_t value = ta_class_undefined(ir);
        if (field->initializer) {
            uint32_t arguments[3];
            arguments[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = placement->receiver, .type = TA_DYNAMIC});
            arguments[1] = ta_class_list_read(ir, placement, 2 * field->index + 1);
            /* An anonymous class's initializer takes the key, its name (binding.c, field.key). */
            bool named = lowering->program->closures[field->initializer - 1]->named_class;
            if (named) arguments[2] = ta_class_list_read(ir, placement, 2 * field->index);
            value = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
                .frame = named ? TA_IR_CALL_NAMED_INITIALIZER : TA_IR_CALL_ARGUMENTS,
                .arguments = {arguments, named ? 3 : 2}});
        }
        if (field->kind == TA_FIELD_BLOCK) {
            ta_ir_attach(ir, sequence, ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}));
            continue;
        }
        /* A decorated field's value through its decorators' initializers, its element record the
         * entry after its own. */
        if (field->decorated == TA_FIELD_DECORATED) {
            uint32_t arguments[3] = {ta_class_list_read(ir, placement, 2 * field->index + 2),
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = placement->receiver, .type = TA_DYNAMIC}), value};
            value = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsValue", {arguments, 3}, false});
            if (value == 0) return false;
        }
        /* No initializer means JavaScript undefined, not a failed initialization. For an explicit
         * initializer check the final (possibly decorated) value before defining the field. */
        if (field->initializer) {
            tinyparse_tree_cursor_storage declaration;
            uint32_t start = lowering->program->closures[field->initializer - 1]->source.text_start;
            if (!ta_class_initializer_at(lowering->syntax, start, &declaration) ||
                !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declaration)) return false;
            ta_hint_field contract = ta_hint_field_annotation(&(ta_hint_node_query){.syntax = lowering->syntax,
                .resolved = lowering->resolved, .text = lowering->text, .node = &declaration});
            if (contract.value_type != 0) {
                value = ta_tree_check_field(lowering, value,
                    (ta_tree_field_contract){.slot = contract.slot, .value_type = contract.value_type, .optional = contract.optional});
                if (value == 0) return false;
                value = ta_ir_box(ir, value, ta_tree_site(lowering, &declaration));
            }
        }
        uint32_t arguments[4] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = placement->receiver, .type = TA_DYNAMIC}),
            ta_class_list_read(ir, placement, 2 * field->index), value, ta_class_word(ir, ta_class_names_value(lowering, field))};
        ta_ir_attach(ir, sequence, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_FIELD_DEFINE,
            .type = TA_VOID, .arguments = {arguments, 4}}));
    }
    return !ir->failed;
}

const ta_lexical *ta_tree_this_function(const ta_tree_lowering *lowering)
{
    const ta_program *program = lowering->program;
    const ta_lexical *lexical = lowering->body->lexical;
    /* An arrow's owner is the definition of the body it is made in: a closure's, after the functions. */
    while (lexical != NULL && lexical->arrow) {
        if (lexical->owner < program->definitions || lexical->owner - program->definitions >= program->closure_count) return NULL;
        lexical = program->closures[lexical->owner - program->definitions];
    }
    return lexical;
}

/* A constructor's parameter properties (TypeScript: constructor(public total: number)) as tsc's
 * emit for native class fields runs them, checked under Node: each defined undefined ahead of the
 * class's instance fields (its field declaration), then assigned its value, this.total = total,
 * once a base constructor's parameters are bound, or once super() and the fields are done in a
 * derived one. The statements go into sequence; with sequence 0 they are only counted. */
typedef struct {
    uint32_t receiver; /* A local, tagged. */
    uint32_t sequence;
    bool assign; /* The assignments; else the definitions. */
    uint32_t count; /* Out: the parameter properties. */
} ta_class_properties;

/* The formal_parameters of the class constructor the lowering's this is of; false for none. */
static bool ta_class_constructor_parameters(ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *parameters)
{
    const ta_lexical *lexical = ta_tree_this_function(lowering);
    if (lexical == NULL || lexical->source.callable_kind < TA_JS_CLASS || lexical->source.body == 0) return false;
    return ta_class_method_at(lowering->syntax, lexical->source.body, parameters) &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameters, parameters);
}

/* The name a formal parameter's property modifier makes a property of; false when it has none. A
 * modifier on a pattern is an early error hints.c reports first. */
static bool ta_class_property_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *parameter,
                                   tinyparse_tree_cursor_storage *name)
{
    if (!ta_class_symbol_is(lowering->syntax, parameter, TA_GRAMMAR_formal_parameter)) return false;
    tinyparse_tree_cursor_storage child = *parameter;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool modifier = false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_accessibility_modifier || symbol == TA_GRAMMAR_kw_readonly || symbol == TA_GRAMMAR_kw_override)
            modifier = true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    *name = *parameter;
    if (!modifier || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_pattern, name)) return false;
    if (ta_class_symbol_is(lowering->syntax, name, TA_GRAMMAR_binding_target) &&
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)name)) return false;
    return ta_class_symbol_is(lowering->syntax, name, TA_GRAMMAR_identifier);
}

/* The value of the parameter that declares name, read where the lowering is: the constructor's own
 * local, or an arrow's capture of it; 0 when the arrow does not capture it. */
static uint32_t ta_class_parameter_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *name)
{
    uint32_t binding = ta_tree_declared(lowering, name);
    if (binding == TA_RESOLVE_NONE) return 0;
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        const ta_tree_local *local = &lowering->locals[i];
        if (local->binding != binding) continue;
        return ta_tree_name_read(lowering, &(ta_tree_name){local->cell ? TA_TREE_NAME_CELL : TA_TREE_NAME_LOCAL, local->type,
            local->slot, 0});
    }
    return 0;
}

static bool ta_class_parameter_properties(ta_tree_lowering *lowering, ta_class_properties *properties)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage parameter;
    properties->count = 0;
    if (!ta_class_constructor_parameters(lowering, &parameter)) return true;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parameter;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        tinyparse_tree_cursor_storage name;
        if (!ta_class_property_name(lowering, &parameter, &name)) continue;
        ++properties->count;
        if (properties->sequence == 0) continue;
        uint32_t key = ta_tree_name_string(lowering, &name);
        if (key == 0) return false;
        uint32_t receiver = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = properties->receiver, .type = TA_DYNAMIC});
        if (!properties->assign) {
            uint32_t arguments[4] = {receiver, ta_ir_box(ir, key, 0), ta_class_undefined(ir), ta_class_word(ir, 0)};
            ta_ir_attach(ir, properties->sequence, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_FIELD_DEFINE, .type = TA_VOID, .arguments = {arguments, 4}}));
            continue;
        }
        uint32_t value = ta_class_parameter_value(lowering, &name);
        if (value == 0)
            return ta_tree_unsupported(lowering, &parameter, "a parameter property assigned by super() in an arrow that does not name it");
        uint32_t arguments[3] = {receiver, ta_ir_box(ir, key, 0), ta_ir_box(ir, value, 0)};
        ta_ir_attach(ir, properties->sequence, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir,
            (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .arguments = {arguments, 3}})}));
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return !ir->failed;
}

bool ta_tree_has_parameter_properties(ta_tree_lowering *lowering)
{
    ta_class_properties properties = {.sequence = 0};
    return ta_class_parameter_properties(lowering, &properties) && properties.count != 0;
}

uint32_t ta_tree_parameter_properties(ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    if (body->generic_source == NULL || body->generic_source->callable_kind != TA_JS_CLASS) return 0;
    ta_ir *ir = &lowering->ir;
    ta_class_properties properties = {.receiver = 0, .sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}),
        .assign = true};
    if (!ta_class_parameter_properties(lowering, &properties)) {
        ir->failed = true;
        return 0;
    }
    return properties.count != 0 ? properties.sequence : 0;
}

uint32_t ta_tree_instance_fields_cell(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    if (lowering->instance_fields_cell != 0)
        return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->instance_fields_cell - 1, .type = TA_BOOLEAN});
    const ta_lexical *lexical = lowering->body->lexical;
    if (lexical == NULL || lexical->arrow || lexical->fields == NULL) return 0;
    uint32_t capture = 0;
    while (capture < lexical->capture_count && !ta_equal(lexical->captures[capture].name, ta_text("class.fields"))) ++capture;
    if (capture == lexical->capture_count) return 0;
    uint32_t cell[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->program->arity + 1, .type = TA_DYNAMIC}),
                        ta_class_word(ir, (int32_t)capture)};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
        .type = TA_BOOLEAN, .arguments = {cell, 2}});
}

/* A constructor's instance fields defined on the object in the local receiver, the list read from
 * the cell captured as class.fields (an arrow's super() reads its constructor's); 0 when the class
 * has none, ~0u when the IR ran out. */
static uint32_t ta_class_instance_fields(ta_tree_lowering *lowering, uint32_t receiver)
{
    const ta_lexical *lexical = ta_tree_this_function(lowering);
    if (lexical == NULL) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    /* The parameter properties' definitions come first, as their field declarations do in tsc's emit. */
    ta_class_properties properties = {.receiver = receiver, .sequence = sequence};
    if (!ta_class_parameter_properties(lowering, &properties)) return UINT32_MAX;
    uint32_t handle = lexical->fields != NULL ? ta_tree_instance_fields_cell(lowering) : 0;
    if (handle == 0) return properties.count != 0 ? sequence : 0;
    uint32_t list = ta_class_temporary(lowering, TA_ARRAY);
    if (list == UINT32_MAX) return UINT32_MAX;
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
        .arguments = {&handle, 1}});
    ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list, .variable = TA_ARRAY,
        .value = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_ARRAY, .operand = read})}));
    if (!ta_class_define_fields(lowering, &(ta_class_placement){lexical->fields, true, receiver, list}, sequence)) return UINT32_MAX;
    return sequence;
}

/* What a derived constructor does once it has its this, in the local receiver: its fields. The
 * value is the receiver's. 0 when the IR ran out. */
static uint32_t ta_class_initialized(ta_tree_lowering *lowering, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    const ta_lexical *lexical = ta_tree_this_function(lowering);
    ta_class_properties counted = {0};
    if (lexical == NULL || !ta_class_parameter_properties(lowering, &counted)) return lexical == NULL ? value : 0;
    if (lexical->fields == NULL && counted.count == 0) return value;
    uint32_t receiver = ta_class_temporary(lowering, TA_DYNAMIC);
    if (receiver == UINT32_MAX) return 0;
    uint32_t fields = ta_class_instance_fields(lowering, receiver);
    if (fields == UINT32_MAX) return 0;
    /* Then the parameter properties' values, after the fields (tsc's emit: right after super()). */
    ta_class_properties assigned = {.receiver = receiver, .sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}),
        .assign = true};
    if (!ta_class_parameter_properties(lowering, &assigned)) return 0;
    if (fields == 0 && assigned.count == 0) return value;
    uint32_t statements[4] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = receiver, .variable = TA_DYNAMIC, .value = value}),
        fields != 0 ? fields : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}), assigned.sequence,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = receiver, .type = TA_DYNAMIC})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 4}});
}

uint32_t ta_tree_class_prologue(ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    if (body->generic_source == NULL || body->generic_source->callable_kind < TA_JS_CLASS) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t message;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("Class constructor requires new")}}, &message)) {
        ir->failed = true;
        return 0;
    }
    lowering->program->exception_tag = true;
    uint32_t new_target = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = body->program->arity + 2, .type = TA_DYNAMIC});
    uint32_t missing = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = new_target,
        .right = ta_class_undefined(ir)});
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)message});
    uint32_t check = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = missing,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})});
    if (body->generic_source->callable_kind != TA_JS_DERIVED) {
        /* A base constructor's fields, on the object it was given, before its body (10.2.1.3 step 6.b). */
        uint32_t fields = ta_class_instance_fields(lowering, 0);
        if (fields == UINT32_MAX) {
            ir->failed = true;
            return 0;
        }
        if (fields == 0) return check;
        uint32_t statements[2] = {check, fields};
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 2}});
    }
    if (body->lexical == NULL || body->lexical->implicit_derived) return check;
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
        ta_class_initialized(lowering, ta_class_construct_parent(lowering, &(ta_class_super_arguments){NULL, 0, 0})) :
        ta_class_undefined(ir);
    if (value == 0) return 0;
    ta_ir_attach(ir, root, ta_ir_return(ir, (ta_ir_return_fields){.value = value}));
    ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
    return ir->failed ? 0 : root;
}

/* An auto-accessor's getter (return this.#storage) or setter (this.#storage = value), the name read
 * from the one cell its closure captured. Only its generic entry is ever called, by [[Get]] or
 * [[Set]]; its direct definition traps. A receiver without the storage throws as #x's read does. */
uint32_t ta_tree_auto_accessor(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *field)
{
    ta_ir *ir = &lowering->ir;
    const ta_body *body = lowering->body;
    ir->result = body->function->result_type;
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER});
    if (body->generic_source == NULL || ir->result != TA_DYNAMIC) {
        ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
        return ir->failed ? 0 : root;
    }
    uint32_t site = ta_tree_site(lowering, field);
    uint32_t cell[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->program->arity + 1, .type = TA_DYNAMIC}),
                        ta_class_word(ir, 0)};
    uint32_t handle = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
        .type = TA_BOOLEAN, .arguments = {cell, 2}});
    bool setter = body->lexical->auto_accessor == TA_METHOD_SET;
    uint32_t arguments[3] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = 0, .type = TA_DYNAMIC}),
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
            .arguments = {&handle, 1}}),
        setter ? ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = 1, .type = TA_DYNAMIC}) : 0};
    uint32_t value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = setter ? TA_INTRINSIC_PROPERTY_WRITE : TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC, .site = site,
        .arguments = {arguments, setter ? 3u : 2u}});
    if (setter) {
        ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}));
        value = ta_class_undefined(ir);
    }
    ta_ir_attach(ir, root, ta_ir_return(ir, (ta_ir_return_fields){.value = value}));
    ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
    return ir->failed ? 0 : root;
}

/* this (ECMA-262 9.4.4, ResolveThisBinding): a generic entry's receiver; undefined in a direct
 * definition, a module's strict function called without one. An arrow's is its parent's, read
 * through the cell its closure captured (ta_tree_capture, lower-tree-function.c). */
uint32_t ta_tree_class_this(ta_tree_lowering *lowering)
{
    const ta_body *body = lowering->body;
    bool arrow = body->lexical != NULL && body->lexical->arrow;
    if (arrow && lowering->this_cell == 0) return 0;
    ta_ir *ir = &lowering->ir;
    if (body->generic_source == NULL && !arrow) return ta_class_undefined(ir);
    if (lowering->this_cell == 0) return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = 0, .type = TA_DYNAMIC});
    /* A derived constructor's, or an arrow's: its cell, a ReferenceError before super() (9.1.1.3.4,
     * GetThisBinding). */
    uint32_t kept = ta_class_temporary(lowering, TA_DYNAMIC), message;
    if (kept == UINT32_MAX || !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = ta_text("Must call super constructor before accessing this")}}, &message)) return 0;
    uint32_t handle = ta_class_this_cell(lowering);
    uint32_t read = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept, .variable = TA_DYNAMIC,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
            .arguments = {&handle, 1}})});
    uint32_t missing = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = read,
        .right = ta_class_tdz(ir)});
    lowering->program->exception_tag = true;
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message});
    uint32_t statements[2] = {ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = missing,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})}),
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 2}});
}

/* Whether node is trivia or one of an argument list's punctuators. */
static bool ta_class_punctuation(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)node);
    return symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
        symbol == TA_GRAMMAR_TOKEN_COMMA || symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
        symbol == TA_GRAMMAR_block_comment;
}

/* The arguments of a call, lowered and boxed into values; false refuses (too many, or a spread
 * where spreads is NULL). A spread's value is the value it spreads, and *spreads says one was. */
typedef struct {
    uint32_t *values;
    uint32_t count, capacity, site;
    bool *spreads;
} ta_class_argument_list;

static bool ta_class_arguments(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *arguments, ta_class_argument_list *list)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage argument = *arguments;
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&argument)) do {
        if (ta_class_punctuation(lowering->syntax, &argument)) continue;
        bool spread = ta_class_symbol_is(lowering->syntax, &argument, TA_GRAMMAR_spread_element);
        if ((spread && list->spreads == NULL) || list->count == list->capacity) return ta_class_refuse(lowering, &argument);
        tinyparse_tree_cursor_storage operand = argument;
        if (spread) { /* ...value: the value, after the punctuator. */
            *list->spreads = true;
            tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&operand;
            if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
            while (ta_class_punctuation(lowering->syntax, &operand) ||
                   ta_class_symbol_is(lowering->syntax, &operand, TA_GRAMMAR_TOKEN_DOT_DOT_DOT))
                if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        }
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &operand) || lowering->value_count != height + 1) return false;
        uint32_t value = lowering->values[--lowering->value_count];
        list->values[list->count++] = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, list->site);
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&argument));
    return true;
}

/* super(arguments) (13.3.7.1): the parent constructed, then this bound to it (BIND_SUPER throws a
 * ReferenceError when it was already); its value is this. */
/* Whether the super() call whose arguments are at node is a statement of its constructor's own
 * body, super(...); alone, where tsc's emit assigns the parameter properties after it. */
static bool ta_class_root_super(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *arguments, const ta_lexical *constructor)
{
    if (lowering->body->lexical != constructor) return false; /* In an arrow. */
    tinyparse_tree_cursor_storage node = *arguments;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node;
    const ta_grammar_symbol path[] = {TA_GRAMMAR_call_tail, TA_GRAMMAR_member_or_call, TA_GRAMMAR_expression_statement,
        TA_GRAMMAR_statement_block, TA_GRAMMAR_method_definition};
    uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
    for (size_t step = 0; step < sizeof path / sizeof path[0]; ++step) {
        if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(lowering->syntax, cursor) != path[step]) return false;
        /* The call is the whole expression: super(...), with no tail after it. */
        if (path[step] == TA_GRAMMAR_member_or_call && tinyparse_tree_cursor_end_byte(cursor) != end) return false;
    }
    return true;
}

static uint32_t ta_class_super_call(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *arguments, uint32_t site)
{
    /* An early error outside a derived class's constructor and its arrows (15.7.1, 15.4.1, 15.2.1). */
    const ta_lexical *constructor = ta_tree_this_function(lowering);
    /* A direct eval's code in a derived constructor: its caller passed super() its frame. */
    bool eval_code = constructor != NULL && constructor->eval_frame &&
        lowering->compilation->wrapped.frame_records[TA_EVAL_FRAME_SUPER_CALLEE] != 0;
    if (!eval_code && (constructor == NULL || constructor->initializer || constructor->static_block ||
        constructor->source.callable_kind != TA_JS_DERIVED))
        return (void)ta_tree_early_error(lowering, arguments, "super() is only valid in a derived class constructor"), 0;
    if (eval_code && lowering->compilation->wrapped.frame_records[TA_EVAL_FRAME_CLASS_FIELDS] != 0)
        return (void)ta_tree_unsupported(lowering, arguments, ta_linked_refusals[0]), 0;
    /* tsc's emit assigns parameter properties after a super(...); statement of the body itself, and
     * tsc refuses any other super() in such a class (a super call must be a root-level statement). */
    ta_class_properties counted = {0};
    if (!ta_class_parameter_properties(lowering, &counted)) return 0;
    if (counted.count != 0 && !ta_class_root_super(lowering, arguments, constructor))
        return (void)ta_tree_early_error(lowering, arguments,
            "with parameter properties, super() must be a statement of the constructor's body"), 0;
    if (lowering->this_cell == 0) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t values[TA_MAX_OPERANDS];
    bool spreads = false;
    ta_class_argument_list list = {values, 0, TA_MAX_OPERANDS, site, &spreads};
    if (!ta_class_arguments(lowering, arguments, &list)) return 0;
    uint32_t constructed;
    /* A list too when they spread or are more than the frame holds (d-call-overflow): new.target and
     * the parent, read before the arguments are (13.3.7.1 steps 1-3). */
    if (spreads || list.count > lowering->program->arity) {
        uint32_t new_target = ta_tree_new_target(lowering);
        if (new_target == 0) return 0;
        constructed = ta_tree_spread_dispatch(lowering, &(ta_tree_spread_call){arguments, {values, list.count}, {
            new_target, ta_class_parent(lowering, site)}, UINT32_MAX, site});
    } else constructed = ta_class_construct_parent(lowering, &(ta_class_super_arguments){values, list.count, site});
    if (constructed == 0) return 0;
    uint32_t bound[2] = {ta_class_this_cell(lowering), constructed};
    return ta_class_initialized(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIND_SUPER,
        .type = TA_DYNAMIC, .site = site, .arguments = {bound, 2}}));
}

/* super.name and super[key] (13.3.7.1, MakeSuperPropertyReference, then GetValue): the key read
 * from the home object's prototype with this as the receiver, as Reflect.get(prototype, key,
 * this) does. The home is the method's last closure cell. this is kept in a local for a call. */
typedef struct {
    const tinyparse_tree_cursor_storage *tail; /* The member's call_tail. */
    uint32_t this_local;
    uint32_t site;
    bool optional; /* A method called with ?.(): only when the property is neither undefined nor null. */
} ta_class_super_member;

uint32_t ta_tree_home_cell(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    const ta_lexical *lexical = lowering->body->lexical;
    if (lowering->home_cell != 0)
        return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->home_cell - 1, .type = TA_BOOLEAN});
    uint32_t arity = lowering->program->arity;
    if (lexical == NULL || !lexical->home || lexical->arrow || lowering->body->generic_source == NULL) return 0;
    uint32_t cell[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 1, .type = TA_DYNAMIC}),
                        ta_class_word(ir, (int32_t)lexical->capture_count)};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
        .type = TA_BOOLEAN, .arguments = {cell, 2}});
}

static uint32_t ta_class_super_setup(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail, ta_tree_super_place *place);

static uint32_t ta_class_super_property(ta_tree_lowering *lowering, const ta_class_super_member *member)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage key = *member->tail;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &key) &&
        ta_class_symbol_is(lowering->syntax, &key, TA_GRAMMAR_private_property_identifier))
        return (void)ta_tree_early_error(lowering, &key, "super has no private names, super.#x"), 0;
    /* this, the key, the base, then the key converted (ta_class_super_setup); this kept for a call. */
    ta_tree_super_place place = {.site = member->site, .read = true};
    uint32_t setup = ta_class_super_setup(lowering, member->tail, &place);
    uint32_t read = setup != 0 ? ta_tree_super_get(lowering, &place) : 0;
    if (read == 0) return 0;
    uint32_t kept = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = member->this_local, .variable = TA_DYNAMIC,
        .value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = place.this_local, .type = TA_DYNAMIC})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){setup, kept, read}, 3}});
}

/* A Reflect method called through the dispatch driver with count arguments; 0 when the image's
 * frame is narrower. */
typedef struct {
    uint32_t method, count, site;
    const uint32_t *values;
} ta_class_reflect_call;

static uint32_t ta_class_reflect(ta_tree_lowering *lowering, const ta_class_reflect_call *call)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity, arguments[TA_MAX_OPERANDS + 3];
    if (arity < call->count || arity + 3 > TA_MAX_OPERANDS) return 0;
    arguments[0] = ta_class_undefined(ir);
    arguments[1] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | call->method, .type = TA_DYNAMIC});
    for (uint32_t index = 0; index < call->count; ++index)
        arguments[2 + index] = call->values[index];
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = call->site, .arguments = {arguments, call->count + 2}});
}

static uint32_t ta_class_dynamic_local(ta_ir *ir, uint32_t local)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local, .type = TA_DYNAMIC});
}

uint32_t ta_tree_super_place_setup(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, ta_tree_super_place *place)
{
    tinyparse_tree_cursor_storage tail = *chain, only = {0};
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    uint32_t tails = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        if (!ta_class_symbol_is(lowering->syntax, &tail, TA_GRAMMAR_call_tail)) continue;
        only = tail;
        ++tails;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (tails != 1) return 0;
    place->site = ta_tree_site(lowering, chain);
    return ta_class_super_setup(lowering, &only, place);
}

static uint32_t ta_class_super_setup(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail, ta_tree_super_place *place)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage only = *tail, key;
    uint32_t site = place->site;
    if (lowering->body->generic_source == NULL) return 0;
    place->this_local = ta_class_temporary(lowering, TA_DYNAMIC);
    place->base_local = ta_class_temporary(lowering, TA_DYNAMIC);
    place->key_local = ta_class_temporary(lowering, TA_DYNAMIC);
    if (place->this_local == UINT32_MAX || place->base_local == UINT32_MAX || place->key_local == UINT32_MAX) return 0;
    /* this first (a ReferenceError before super() in a derived constructor), then the key. */
    uint32_t this_value = ta_tree_class_this(lowering), name = 0;
    if (this_value == 0) return 0;
    bool computed = false;
    key = only;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &key)) {
        if (!ta_class_symbol_is(lowering->syntax, &key, TA_GRAMMAR_identifier_name)) return 0;
        name = ta_tree_name_string(lowering, &key);
    } else if ((key = only, ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &key))) {
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &key) || lowering->value_count != height + 1) return 0;
        name = lowering->values[--lowering->value_count];
        computed = true;
    }
    if (name == 0 || (name = ta_ir_box(ir, name, site)) == 0) return 0;
    uint32_t handle = ta_tree_home_cell(lowering);
    if (handle == 0) return 0;
    uint32_t home = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
        .arguments = {&handle, 1}});
    /* The base (GetSuperBase) is read before the key is converted (ToPropertyKey), once for a read and a
     * write; a write alone converts it when it writes, after its value (Reflect.set). */
    uint32_t statements[4] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = place->this_local, .variable = TA_DYNAMIC, .value = this_value}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = place->key_local, .variable = TA_DYNAMIC, .value = name}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = place->base_local, .variable = TA_DYNAMIC,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_PROTOTYPE,
                .type = TA_DYNAMIC, .site = site, .arguments = {&home, 1}})}), 0};
    uint32_t count = 3;
    if (computed && place->read)
        statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = place->key_local, .variable = TA_DYNAMIC,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_NAME,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_class_dynamic_local(ir, place->key_local)}, 1}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, count}});
}

uint32_t ta_tree_super_get(ta_tree_lowering *lowering, const ta_tree_super_place *place)
{
    ta_ir *ir = &lowering->ir;
    uint32_t values[3] = {ta_class_dynamic_local(ir, place->base_local), ta_class_dynamic_local(ir, place->key_local),
        ta_class_dynamic_local(ir, place->this_local)};
    return ta_class_reflect(lowering, &(ta_class_reflect_call){TA_NATIVE_STATIC_REFLECT_GET, 3, place->site, values});
}

uint32_t ta_tree_super_set(ta_tree_lowering *lowering, const ta_tree_super_place *place, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    uint32_t message;
    uint32_t values[4] = {ta_class_dynamic_local(ir, place->base_local), ta_class_dynamic_local(ir, place->key_local), value,
        ta_class_dynamic_local(ir, place->this_local)};
    uint32_t done = ta_class_reflect(lowering, &(ta_class_reflect_call){TA_NATIVE_STATIC_REFLECT_SET, 4, place->site, values});
    if (done == 0 || !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal =
        (ta_literal){.kind = TA_WORD, .text = ta_text("Cannot assign to a super property")}}, &message)) return 0;
    /* A [[Set]] that returns false throws in strict code (PutValue). */
    lowering->program->exception_tag = true;
    uint32_t refused = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = done,
        .right = ta_ir_box(ir, ta_class_word(ir, 0), place->site)});
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)message,
        .site = place->site});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = place->site, .condition = refused,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}})});
}

/* super.name(arguments) (13.3.6.1): the property's value called with this as its receiver; with ?.()
 * (13.3.9), its arguments evaluated and the call made only when the value is not undefined or null,
 * undefined otherwise. Arguments that spread, or more than the frame holds, go in a list
 * (ta_tree_spread_dispatch), as super(...)'s do. */
static uint32_t ta_class_super_method(ta_tree_lowering *lowering, const ta_class_super_member *member,
                                      const tinyparse_tree_cursor_storage *arguments)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity;
    uint32_t function = ta_class_super_property(lowering, member);
    if (function == 0) return 0;
    uint32_t values[TA_MAX_OPERANDS + 3];
    bool spreads = false;
    ta_class_argument_list list = {values + 2, 0, TA_MAX_OPERANDS, member->site, &spreads};
    if (!ta_class_arguments(lowering, arguments, &list)) return 0;
    /* The receiver is read after the property, which sets its local: the sequence first. */
    uint32_t callee = ta_class_temporary(lowering, TA_DYNAMIC);
    if (callee == UINT32_MAX) return 0;
    uint32_t setup = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee, .variable = TA_DYNAMIC, .value = function});
    uint32_t receiver = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = member->this_local, .type = TA_DYNAMIC});
    uint32_t target = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC});
    uint32_t call;
    if (spreads || list.count > arity) {
        call = ta_tree_spread_dispatch(lowering, &(ta_tree_spread_call){arguments, {values + 2, list.count}, {receiver, target},
            TA_CALL_DISPATCH, member->site});
        if (call == 0) return 0;
    } else {
        values[0] = receiver;
        values[1] = target;
        call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
            .site = member->site, .arguments = {values, list.count + 2}});
    }
    uint32_t statements[2] = {setup, call};
    if (member->optional) {
        uint32_t read[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC}),
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC})};
        uint32_t nullish = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_OR, .type = TA_BOOLEAN,
            .left = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = read[0],
                .right = ta_class_undefined(ir)}),
            .right = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = read[1],
                .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC})})});
        uint32_t absent = ta_class_undefined(ir);
        statements[1] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .site = member->site, .condition = nullish,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&absent, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&call, 1}})});
    }
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 2}});
}

uint32_t ta_tree_super_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, uint32_t *receiver)
{
    tinyparse_tree_cursor_storage tail = *chain, only = {0}, arguments;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    uint32_t tails = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        if (!ta_class_symbol_is(lowering->syntax, &tail, TA_GRAMMAR_call_tail)) continue;
        only = tail;
        ++tails;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    arguments = only;
    if (tails != 1 || ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return 0;
    uint32_t this_local = ta_class_temporary(lowering, TA_DYNAMIC);
    if (this_local == UINT32_MAX) return 0;
    *receiver = this_local;
    return ta_class_super_property(lowering, &(ta_class_super_member){&only, this_local, ta_tree_site(lowering, chain), false});
}

/* How a tail after super.x opens: with ?. (1), with a tag's template (2), otherwise 0. */
static unsigned ta_class_tail_opening(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage first = *tail;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&first;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    while (ta_trivia_symbol(ta_symbol(lowering->syntax, cursor)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return 0;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    return symbol == TA_GRAMMAR_TOKEN_QUESTION_DOT ? 1u : symbol == TA_GRAMMAR_template_string ? 2u : 0u;
}

uint32_t ta_tree_super_chain(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, ta_tree_super_rest *rest)
{
    rest->receiver = UINT32_MAX;
    tinyparse_tree_cursor_storage tail = *chain;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    uint32_t tails = 0, site = ta_tree_site(lowering, chain);
    tinyparse_tree_cursor_storage first, second;
    do {
        if (!ta_class_symbol_is(lowering->syntax, &tail, TA_GRAMMAR_call_tail)) continue;
        if (tails == 0) first = tail;
        if (tails == 1) second = tail;
        ++tails;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (tails == 0) return 0;
    tinyparse_tree_cursor_storage arguments = first, *last = &first;
    uint32_t value = 0;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments))
        value = ta_class_super_call(lowering, &arguments, site);
    else {
        uint32_t this_local = ta_class_temporary(lowering, TA_DYNAMIC);
        if (this_local == UINT32_MAX) return 0;
        ta_class_super_member member = {&first, this_local, site, false};
        unsigned opening = tails >= 2 ? ta_class_tail_opening(lowering, &second) : 0;
        arguments = second;
        bool call = tails >= 2 && ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments);
        /* super.x`t`, and super.x?.() with tails after it: the property read here, this kept for
         * the chain's call of it, whose ?. short-circuits the tails after it as any chain's does. */
        bool kept = opening == 2 || (call && opening == 1 && tails > 2);
        member.optional = call && opening == 1;
        if (call && !kept) {
            value = ta_class_super_method(lowering, &member, &arguments);
            last = &second;
        } else value = ta_class_super_property(lowering, &member);
        if (kept) rest->receiver = this_local;
    }
    rest->end = tails > (last == &first ? 1u : 2u) ? tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)last) : 0;
    return value;
}

bool ta_tree_class_returns(ta_tree_lowering *lowering)
{
    /* An arrow's or a direct eval's code's this cell is its function's, which checks its own returns. */
    const ta_lexical *lexical = lowering->body->lexical;
    if (lowering->this_cell == 0 || (lexical != NULL && (lexical->arrow || lexical->eval_frame))) return true;
    ta_ir *ir = &lowering->ir;
    /* Every return of the body, made before the root as well as the one after its last statement
     * (the IR is the constructor's alone; index 0 is no node). */
    uint32_t count = ir->count;
    for (uint32_t index = 1; index < count && !ir->failed; ++index) {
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
    if (operands->left == 0 || operands->right == 0 || arity + 3 > TA_MAX_OPERANDS) return 0;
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
    uint32_t none = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = found,
        .right = ta_class_undefined(ir)});
    uint32_t ordinary_arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC}),
                                      ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC})};
    uint32_t ordinary = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ORDINARY_INSTANCE,
        .type = TA_BOOLEAN, .site = site, .arguments = {ordinary_arguments, 2}});
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    arguments[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC});
    arguments[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = method, .type = TA_DYNAMIC});
    arguments[2] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC});
    if (arity == 0) return 0;
    uint32_t called = ta_tree_truth(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .site = site, .arguments = {arguments, 3}}), site);
    if (called == 0) return 0;
    uint32_t choice = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .site = site, .condition = none,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&ordinary, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&called, 1}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){setup[0], setup[1], choice}, 3}});
}

/* The closure the binding pass made at the node's first token in this body (0 for none). */
static uint32_t ta_class_closure_id(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
        ta_tree_token_start(lowering->syntax, node), lowering->body->owner});
}

/* The plan of the class at node: its fields and its constructor's closure. */
static const ta_class_plan *ta_class_plan_of(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_class_at(lowering->program, lowering->place->source_index,
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
}

/* A private name's value (its symbol, TA_INTRINSIC_PRIVATE_NAME's) where #x is read: o.#x, #x in o,
 * or a key that names a pair's other accessor. A name no class around it declares is an early error
 * (15.7.1, AllPrivateIdentifiersValid). 0 refuses. */
uint32_t ta_tree_private_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding == TA_RESOLVE_NONE)
        return ta_tree_early_error(lowering, node, "A private name must be declared by a class around it"), 0;
    /* A class's own private names are in scope in its body, not its heritage (15.7.14 steps 6 to 8). */
    const ta_resolved_scope *scope = &resolved->scopes[resolved->bindings[resolved->references[reference].binding].scope];
    uint32_t owner = scope->kind == TA_SCOPE_CLASS ? ta_resolve_find((ta_resolve_table){resolved->classes, resolved->class_count,
        sizeof *resolved->classes}, scope->start) : TA_RESOLVE_NONE;
    if (owner != TA_RESOLVE_NONE && resolved->references[reference].start < resolved->classes[owner].body)
        return ta_tree_early_error(lowering, node, "A private name must be declared by a class around it"), 0;
    ta_tree_name name = ta_tree_resolve(lowering, node);
    if (name.kind != TA_TREE_NAME_LOCAL && name.kind != TA_TREE_NAME_CELL) return 0;
    uint32_t value = ta_tree_name_read(lowering, &name);
    if (value == 0) return 0;
    return lowering->ir.nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(&lowering->ir, value, ta_tree_site(lowering, node));
}

static uint32_t ta_class_private_symbol(ta_tree_lowering *lowering, const uint32_t *arguments);

/* Whether a class's private binding is read anywhere in its scope (or may be by a direct eval).
 * An unreferenced private field needs no local slot: ta_class_private_key creates its symbol when
 * registering the field. */
static bool ta_class_private_used(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->captured || (lowering->function != TA_RESOLVE_NONE && resolved->functions[lowering->function].sees_eval)) return true;
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    uint32_t low = 0, high = resolved->reference_count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        if (resolved->references[mid].start < scope->start) low = mid + 1;
        else high = mid;
    }
    for (uint32_t r = low; r < resolved->reference_count && resolved->references[r].start < scope->end; ++r)
        if (resolved->references[r].binding == binding) return true;
    return false;
}

/* A private key where its class evaluates: the name it declares, read from its binding's local, or
 * the name a pair's first accessor declared. 0 refuses. */
static uint32_t ta_class_private_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t binding = ta_tree_declared(lowering, node);
    if (binding == TA_RESOLVE_NONE) return ta_tree_private_name(lowering, node);
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        const ta_tree_local *local = &lowering->locals[i];
        if (local->binding != binding) continue;
        ta_tree_name name = {local->cell ? TA_TREE_NAME_CELL : TA_TREE_NAME_LOCAL, local->type, local->slot, 0};
        return ta_tree_name_read(lowering, &name);
    }
    uint32_t site_of = ta_tree_site(lowering, node), description = ta_tree_name_string(lowering, node);
    if (description == 0) return 0;
    uint32_t arguments[3] = {ta_ir_box(&lowering->ir, description, site_of), ta_class_undefined(&lowering->ir),
        ta_class_word(&lowering->ir, TA_PRIVATE_FIELD)};
    return ta_class_private_symbol(lowering, arguments);
}

/* A method's key as a tagged property key (7.1.19, ToPropertyKey): a name or a string as its
 * string, a number as its number, a computed key's value converted. 0 refuses. */
static uint32_t ta_class_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, key);
    tinyparse_tree_cursor_storage child = *key;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    /* A TypeScript field named by a contextual modifier (static = 1) has no property_key around its name. */
    bool bare = ta_class_symbol_is(lowering->syntax, key, TA_GRAMMAR_identifier_name);
    if (!bare && !ta_tree_first_token_child(lowering->syntax, cursor)) return 0;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    uint32_t value = 0;
    if (symbol == TA_GRAMMAR_private_property_identifier) return ta_class_private_key(lowering, &child);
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

/* A decorated element's key (decorators proposal, ClassElementEvaluation): its decorators
 * evaluated in order, then its key, each recorded on a new element record of the class's
 * (decoratorsElement, decoratorsAdd, decoratorsDescribe) as the class so far is kept. The key is
 * left in a local, and the record in *record when it is wanted. A private element's decorators
 * are not supported yet. 0 refuses. */
typedef enum { TA_DECORATED_METHOD, TA_DECORATED_GETTER, TA_DECORATED_SETTER, TA_DECORATED_ACCESSOR, TA_DECORATED_FIELD } ta_decorated_kind;

typedef struct {
    const tinyparse_tree_cursor_storage *element, *key;
    ta_class_evaluation *evaluation;
    ta_decorated_kind kind;
    bool is_static;
} ta_class_decoration;

static uint32_t ta_class_decorated_key(ta_tree_lowering *lowering, const ta_class_decoration *decoration, uint32_t *record)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage leaf = *decoration->key;
    if (lowering->decorations == 0 || (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&leaf) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&leaf) == TA_GRAMMAR_private_property_identifier)) return 0;
    uint32_t class_value = ta_class_temporary(lowering, TA_FUNCTION), element = ta_class_temporary(lowering, TA_DYNAMIC);
    uint32_t key = ta_class_temporary(lowering, TA_DYNAMIC);
    if (class_value == UINT32_MAX || element == UINT32_MAX || key == UINT32_MAX) return 0;
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_FUNCTION});
    ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = class_value, .variable = TA_FUNCTION,
        .value = decoration->evaluation->value}));
    uint32_t begun = ta_class_record(lowering);
    uint32_t made = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsElement", {&begun, 1}, false});
    if (made == 0) return 0;
    ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = element, .variable = TA_DYNAMIC, .value = made}));
    tinyparse_tree_cursor_storage child = *decoration->element;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_decorator) continue;
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = element, .type = TA_DYNAMIC}),
            ta_class_decorator_value(lowering, &child)};
        uint32_t added = arguments[1] == 0 ? 0 : ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsAdd", {arguments, 2}, true});
        if (added == 0) return 0;
        ta_ir_attach(ir, sequence, added);
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    uint32_t name = ta_class_key(lowering, decoration->key);
    if (name == 0) return 0;
    ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = key, .variable = TA_DYNAMIC, .value = name}));
    uint32_t described[4] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = element, .type = TA_DYNAMIC}),
        ta_class_tagged_number(ir, decoration->kind), ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key, .type = TA_DYNAMIC}),
        ta_class_tagged_number(ir, decoration->is_static ? 1 : 0)};
    uint32_t describe = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsDescribe", {described, 4}, true});
    if (describe == 0) return 0;
    ta_ir_attach(ir, sequence, describe);
    ta_ir_attach(ir, sequence, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = class_value, .type = TA_FUNCTION}));
    decoration->evaluation->value = sequence;
    if (record != NULL) *record = element;
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key, .type = TA_DYNAMIC});
}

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
    if (ta_class_symbol_is(lowering->syntax, key, TA_GRAMMAR_identifier_name)) return ta_tree_name_is(lowering, key, name);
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
        if (!ta_class_symbol_is(lowering->syntax, &child, TA_GRAMMAR_formal_parameter) || ta_tree_this_parameter(lowering, &child)) continue;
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
    if (lowering->program->closures[id - 1]->source.callable_kind >= TA_JS_CLASS) return true; /* The class's own closure. */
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
    if (!ta_class_early(lowering, method, &(ta_class_element){key, parameters, flags})) return false;
    ta_decorated_kind kind = flags & TA_METHOD_GET ? TA_DECORATED_GETTER : flags & TA_METHOD_SET ? TA_DECORATED_SETTER : TA_DECORATED_METHOD;
    uint32_t name = ta_class_decorated(lowering, method) ? ta_class_decorated_key(lowering, &(ta_class_decoration){method, &key,
        evaluation, kind, (flags & TA_METHOD_STATIC) != 0}, NULL) : ta_class_key(lowering, &key);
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
    const ta_class_plan *plan = ta_class_plan_of(lowering, class_node);
    if (plan == NULL) return 0;
    if (plan->default_constructor) return ta_tree_member_closure(lowering, &(ta_tree_member_site){NULL, plan->default_constructor});
    uint32_t id = plan->constructor;
    if (id == 0) return 0;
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

/* The class at node evaluated (15.7.14): the statements that make it, its value (the class's
 * constructor, tagged) left in a local, and what runs once its name is bound: the static fields
 * and blocks. The name of a named class expression is its own binding, a cell its methods
 * capture, initialized once every method is installed. false refuses. */
enum { TA_CLASS_INITIAL_STATEMENTS = 16 };

typedef struct {
    ta_tree_lowering *lowering;
    const tinyparse_tree_cursor_storage *node;
    uint32_t *statements; /* The self cell, the field lists, the value kept. */
    uint32_t count, capacity;
    uint32_t inline_statements[TA_CLASS_INITIAL_STATEMENTS];
    uint32_t kept; /* The local the value is in. */
    /* The local the class's bindings and its value take: kept, or a decorated class's result of
     * its class decorators (decoratorsFinish), whose static fields are still the original's. */
    uint32_t bound;
    uint32_t statics; /* A statement, or 0. */
    uint32_t done; /* A decorated class's extra initializers, after its static fields; or 0. */
} ta_class_site;

static bool ta_class_add(ta_class_site *site, uint32_t statement)
{
    if (statement == 0) return false;
    if (site->count == site->capacity) {
        uint32_t *grown = ta_tree_grow_table(site->lowering,
            (ta_tree_growth){site->statements, site->count, &site->capacity, sizeof *grown});
        if (grown == NULL) return false;
        site->statements = grown;
    }
    site->statements[site->count++] = statement;
    return true;
}

/* A class's field lists (15.7.14 steps 25 to 29, ClassFieldDefinition records): one per placement
 * that has a field, each pair a key and an initializer (or none). The instance list is in a cell
 * the constructor captures, the static one in a local. */
typedef struct {
    const ta_class_field *fields;
    uint32_t instance, statics; /* The lists' locals, or UINT32_MAX. */
    uint32_t cell; /* The instance list's cell's local. */
    uint32_t brands[2]; /* Each placement's brand's local (instance, static), or UINT32_MAX. */
} ta_class_lists;

static bool ta_class_make_lists(ta_tree_lowering *lowering, ta_class_site *site, ta_class_lists *lists)
{
    ta_ir *ir = &lowering->ir;
    bool placements[2] = {false, false};
    for (const ta_class_field *field = lists->fields; field != NULL; field = field->next) {
        placements[field->kind != TA_FIELD_INSTANCE] = true;
    }
    for (uint32_t placement = 0; placement < 2; ++placement) {
        if (!placements[placement]) continue;
        uint32_t list = ta_class_temporary(lowering, TA_ARRAY);
        if (list == UINT32_MAX || !ta_class_add(site, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list, .variable = TA_ARRAY,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY})})))
            return false;
        if (placement == 1) {
            lists->statics = list;
            continue;
        }
        lists->instance = list;
        lists->cell = ta_class_temporary(lowering, TA_BOOLEAN);
        if (lists->cell == UINT32_MAX) return false;
        uint32_t boxed = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}), 0);
        if (!ta_class_add(site, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lists->cell, .variable = TA_BOOLEAN,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
                .arguments = {&boxed, 1}})}))) return false;
    }
    return true;
}

/* A field or a static block registered on the class's list (field_register): its key, evaluated
 * now (undefined for a block), and its initializer's closure, or 0 for none. */
typedef struct {
    const tinyparse_tree_cursor_storage *element;
    const ta_class_field *field;
    const ta_class_lists *lists;
} ta_class_registration;

/* What an initializer may not hold (15.7.1): arguments, past arrows but not other functions
 * (ContainsArguments); or, in a static block, a return of its own, outside every function. */
typedef struct {
    ta_grammar_symbol symbol; /* TA_GRAMMAR_identifier (named arguments) or TA_GRAMMAR_return_statement */
    bool into_arrows;
    const char *message;
} ta_class_forbidden;

/* Whether the subtree at node holds what is forbidden, reported as an early error; a nested field
 * or static block is checked as its own. A walk with the cursor, no recursion. */
static bool ta_class_holds(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const ta_class_forbidden *forbidden)
{
    tinyparse_tree_cursor_storage walk = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&walk;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        /* A label (a labeled statement's, a break's or a continue's) is no IdentifierReference. */
        if (symbol == forbidden->symbol &&
            (symbol != TA_GRAMMAR_identifier || (ta_tree_name_is(lowering, &walk, ta_text("arguments")) &&
                                                  ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_label)))
            return ta_tree_early_error(lowering, &walk, forbidden->message), true;
        bool function = symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || (symbol == TA_GRAMMAR_arrow_function && !forbidden->into_arrows);
        bool own = depth > 0 && (symbol == TA_GRAMMAR_field_definition || symbol == TA_GRAMMAR_class_static_block);
        if (!function && !own && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        while (depth > 0 && !tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
            --depth;
        }
        if (depth == 0) return false;
    }
}

/* A field's early errors (15.7.1): its key not constructor, nor a static one's prototype; no
 * arguments in its initializer or block, and no return in a block. false reports. */
static bool ta_class_field_early(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key, const ta_class_registration *registration)
{
    const ta_class_field *field = registration->field;
    if (field->kind != TA_FIELD_BLOCK) {
        if (ta_class_key_is(lowering, key, ta_text("constructor")))
            return ta_tree_early_error(lowering, key, "constructor is a reserved class field name"), false;
        if (field->kind == TA_FIELD_STATIC && ta_class_key_is(lowering, key, ta_text("prototype")))
            return ta_tree_early_error(lowering, key, "prototype is a reserved class field name"), false;
    }
    if (!field->initializer) return true;
    /* The value, or the block: a computed key is the class's scope's, not the initializer's. */
    tinyparse_tree_cursor_storage value = *registration->element;
    if (field->kind != TA_FIELD_BLOCK && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return true;
    const tinyparse_tree_cursor_storage *element = &value;
    if (ta_class_holds(lowering, element, &(ta_class_forbidden){TA_GRAMMAR_identifier, true, "arguments is forbidden in a class field or static block"}))
        return false;
    return field->kind != TA_FIELD_BLOCK ||
        !ta_class_holds(lowering, element, &(ta_class_forbidden){TA_GRAMMAR_return_statement, false, "return outside a function: a static block cannot return"});
}

/* An auto-accessor (accessor x = v, decorators proposal: ClassFieldDefinitionEvaluation with
 * accessor): a new private name for its storage, and a getter and a setter under its key that read
 * and write it, installed where the element is, each capturing the name in one cell. The field's
 * entry then defines the storage, its key the name returned, as a private field's would. */
typedef struct {
    const ta_class_registration *registration;
    const tinyparse_tree_cursor_storage *key;
    ta_class_evaluation *evaluation;
} ta_class_install;

static uint32_t ta_class_private_symbol(ta_tree_lowering *lowering, const uint32_t *arguments)
{
    return ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PRIVATE_NAME,
        .type = TA_DYNAMIC, .arguments = {arguments, 3}});
}

static uint32_t ta_class_auto_accessor(ta_tree_lowering *lowering, const ta_class_install *install, uint32_t name)
{
    ta_ir *ir = &lowering->ir;
    const ta_class_field *field = install->registration->field;
    uint32_t site = ta_tree_site(lowering, install->registration->element);
    uint32_t class_value = ta_class_temporary(lowering, TA_FUNCTION), key = ta_class_temporary(lowering, TA_DYNAMIC);
    uint32_t storage = ta_class_temporary(lowering, TA_DYNAMIC), cell = ta_class_temporary(lowering, TA_BOOLEAN);
    if (class_value == UINT32_MAX || key == UINT32_MAX || storage == UINT32_MAX || cell == UINT32_MAX) return 0;
    /* The storage's description: the key's text when it is a name, as engines show it. */
    tinyparse_tree_cursor_storage leaf = *install->key;
    uint32_t description = ta_class_undefined(ir);
    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&leaf) &&
        (ta_class_symbol_is(lowering->syntax, &leaf, TA_GRAMMAR_identifier_name) ||
         ta_class_symbol_is(lowering->syntax, &leaf, TA_GRAMMAR_private_property_identifier))) {
        description = ta_tree_name_string(lowering, &leaf);
        if (description == 0) return 0;
        description = ta_ir_box(ir, description, site);
    }
    uint32_t private_arguments[3] = {description, ta_class_undefined(ir), ta_class_word(ir, TA_PRIVATE_FIELD)};
    uint32_t made = ta_class_private_symbol(lowering, private_arguments);
    uint32_t storage_value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = storage, .type = TA_DYNAMIC});
    uint32_t statements[5] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = class_value, .variable = TA_FUNCTION, .value = install->evaluation->value}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = key, .variable = TA_DYNAMIC, .value = name}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = storage, .variable = TA_DYNAMIC, .value = made}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cell, .variable = TA_BOOLEAN,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
                .arguments = {&storage_value, 1}})})};
    uint32_t value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = class_value, .type = TA_FUNCTION});
    int32_t placement = field->kind != TA_FIELD_INSTANCE ? TA_METHOD_STATIC : 0;
    lowering->accessor_storage = cell + 1;
    for (uint32_t which = 0; which < 2; ++which) {
        uint32_t closure = ta_tree_member_closure(lowering, &(ta_tree_member_site){NULL, which ? field->setter : field->getter});
        if (closure == 0) return lowering->accessor_storage = 0, 0;
        uint32_t arguments[4] = {value, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key, .type = TA_DYNAMIC}), closure,
            ta_class_word(ir, placement | (which ? TA_METHOD_SET : TA_METHOD_GET))};
        value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLASS_METHOD,
            .type = TA_FUNCTION, .site = site, .arguments = {arguments, 4}});
    }
    lowering->accessor_storage = 0;
    statements[4] = value;
    install->evaluation->value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_FUNCTION, .body = {statements, 5}});
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = storage, .type = TA_DYNAMIC});
}

static bool ta_class_register(ta_tree_lowering *lowering, const ta_class_registration *registration, ta_class_evaluation *evaluation)
{
    ta_ir *ir = &lowering->ir;
    const ta_class_field *field = registration->field;
    bool is_static = field->kind != TA_FIELD_INSTANCE;
    uint32_t list = is_static ? registration->lists->statics : registration->lists->instance;
    if (list == UINT32_MAX) return false;
    uint32_t name = ta_class_undefined(ir);
    tinyparse_tree_cursor_storage key = *registration->element, value = *registration->element;
    uint32_t record = UINT32_MAX;
    if (field->kind != TA_FIELD_BLOCK) {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &key)) return false;
        name = field->decorated == TA_FIELD_DECORATED ? ta_class_decorated_key(lowering, &(ta_class_decoration){registration->element,
            &key, evaluation, field->getter ? TA_DECORATED_ACCESSOR : TA_DECORATED_FIELD, is_static}, &record) :
            ta_class_key(lowering, &key);
        if (name == 0) return false;
    }
    if (!ta_class_field_early(lowering, &key, registration)) return false;
    if (field->getter) {
        name = ta_class_auto_accessor(lowering, &(ta_class_install){registration, &key, evaluation}, name);
        if (name == 0) return false;
    }
    uint32_t initializer = ta_class_word(ir, 0);
    if (field->initializer) {
        if (field->kind != TA_FIELD_BLOCK && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return false;
        initializer = ta_tree_member_closure(lowering, &(ta_tree_member_site){&value, field->initializer});
        if (initializer == 0) return false;
    }
    uint32_t arguments[5] = {evaluation->value, name, initializer,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}), ta_class_word(ir, is_static)};
    evaluation->value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_FIELD_REGISTER,
        .type = TA_FUNCTION, .site = ta_tree_site(lowering, registration->element), .arguments = {arguments, 5}});
    if (field->decorated != TA_FIELD_DECORATED) return true;
    /* A decorated field's element record: the entry after its own, which its definition reads. */
    if (record == UINT32_MAX) return false;
    uint32_t entry[5] = {evaluation->value, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = record, .type = TA_DYNAMIC}),
        ta_class_word(ir, 0), ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}), ta_class_word(ir, is_static)};
    evaluation->value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_FIELD_REGISTER,
        .type = TA_FUNCTION, .arguments = {entry, 5}});
    return true;
}

/* A brand registered first on its placement's list (its class's methods' brand, 15.7.14 step 33's
 * PrivateMethods added before any field): no initializer, its key the brand. A decorated class's
 * entry for its extra initializers comes after it, its key the class's decorator record. */
static bool ta_class_register_brand(ta_tree_lowering *lowering, const ta_class_registration *registration,
                                    ta_class_evaluation *evaluation)
{
    ta_ir *ir = &lowering->ir;
    bool is_static = registration->field->kind != TA_FIELD_INSTANCE;
    uint32_t list = is_static ? registration->lists->statics : registration->lists->instance;
    uint32_t brand = registration->lists->brands[is_static];
    bool extra = registration->field->decorated == TA_FIELD_EXTRA;
    if (list == UINT32_MAX || (extra ? lowering->decorations == 0 : brand == UINT32_MAX)) return false;
    uint32_t key = extra ? ta_class_record(lowering) : ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = brand, .type = TA_DYNAMIC});
    uint32_t arguments[5] = {evaluation->value, key, ta_class_word(ir, 0), ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}), ta_class_word(ir, is_static)};
    evaluation->value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_FIELD_REGISTER,
        .type = TA_FUNCTION, .site = ta_tree_site(lowering, registration->element), .arguments = {arguments, 5}});
    return true;
}

/* An element's private key, when it declares one: the private_property_identifier, its kind
 * (TA_PRIVATE_FIELD, _METHOD, _ACCESSOR) and its placement. */
typedef struct {
    tinyparse_tree_cursor_storage key;
    int32_t kind;
    bool is_static;
} ta_class_private;

static bool ta_class_private_element(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *member,
                                     ta_class_private *found)
{
    const ta_syntax *syntax = lowering->syntax;
    bool field = ta_class_symbol_is(syntax, member, TA_GRAMMAR_field_definition);
    if (!field && !ta_class_symbol_is(syntax, member, TA_GRAMMAR_method_definition)) return false;
    *found = (ta_class_private){.kind = TA_PRIVATE_FIELD};
    bool keyed = false, automatic = false;
    tinyparse_tree_cursor_storage child = *member;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_static) found->is_static = true;
        else if (symbol == TA_GRAMMAR_kw_accessor) automatic = true;
        else if (symbol == TA_GRAMMAR_property_key) {
            found->key = child;
            keyed = true;
        } else if (symbol == TA_GRAMMAR_method_head) {
            if (found->kind == TA_PRIVATE_FIELD) found->kind = TA_PRIVATE_METHOD;
            tinyparse_tree_cursor_storage part = child;
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) return false;
            do {
                ta_grammar_symbol kind = ta_symbol(syntax, (tinyparse_tree_cursor *)&part);
                if (kind == TA_GRAMMAR_kw_get || kind == TA_GRAMMAR_kw_set) found->kind = TA_PRIVATE_ACCESSOR;
                else if (kind == TA_GRAMMAR_property_key) {
                    found->key = part;
                    keyed = true;
                }
            } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&part));
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    /* An auto-accessor's name is an accessor's: its getter and setter, over storage of its own. */
    if (field) found->kind = automatic ? TA_PRIVATE_ACCESSOR : TA_PRIVATE_FIELD;
    return keyed && tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&found->key) &&
        ta_class_symbol_is(syntax, &found->key, TA_GRAMMAR_private_property_identifier);
}

/* The class's private names (15.7.14 step 6, a new Private Name for each one its body declares) and
 * its brands, made before its heritage and its elements, as one statement: each brand in a
 * temporary, each name its binding's value (a cell when a method uses it). A method's or an
 * accessor's name holds its placement's brand, whose home TA_INTRINSIC_CLASS_METHOD sets. */
static bool ta_class_private_names(ta_tree_lowering *lowering, ta_class_site *site, ta_class_lists *lists)
{
    ta_ir *ir = &lowering->ir;
    uint32_t names = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    bool any = false;
    for (const ta_class_field *field = lists->fields; field != NULL && field->brand; field = field->next) {
        uint32_t brand = ta_class_temporary(lowering, TA_DYNAMIC);
        if (brand == UINT32_MAX) return false;
        uint32_t arguments[3] = {ta_class_undefined(ir), ta_class_undefined(ir), ta_class_word(ir, TA_PRIVATE_BRAND)};
        ta_ir_attach(ir, names, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = brand, .variable = TA_DYNAMIC,
            .value = ta_class_private_symbol(lowering, arguments)}));
        lists->brands[field->kind != TA_FIELD_INSTANCE] = brand;
        any = true;
    }
    tinyparse_tree_cursor_storage member = *site->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &member)) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&member;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        ta_class_private element;
        if (!ta_class_private_element(lowering, &member, &element)) continue;
        uint32_t binding = ta_tree_declared(lowering, &element.key);
        if (binding == TA_RESOLVE_NONE) continue; /* A pair's second accessor. */
        if (element.kind == TA_PRIVATE_FIELD && !ta_class_private_used(lowering, binding)) continue;
        uint32_t site_of = ta_tree_site(lowering, &element.key);
        uint32_t description = ta_tree_name_string(lowering, &element.key), brand = ta_class_undefined(ir);
        if (description == 0) return false;
        if (element.kind != TA_PRIVATE_FIELD) {
            uint32_t local = lists->brands[element.is_static];
            if (local == UINT32_MAX) return false;
            brand = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local, .type = TA_DYNAMIC});
        }
        uint32_t arguments[3] = {ta_ir_box(ir, description, site_of), brand, ta_class_word(ir, element.kind)};
        uint32_t statement = ta_tree_initialize_binding(lowering, binding, ta_class_private_symbol(lowering, arguments));
        if (statement == 0) return false;
        ta_ir_attach(ir, names, statement);
        any = true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return !any || ta_class_add(site, names);
}

/* Whether a heritage extends anything: TypeScript's class A implements I has an implements clause
 * alone, which is erased, and no parent. */
static bool ta_class_extends(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *heritage)
{
    tinyparse_tree_cursor_storage child = *heritage;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &child)) return true;
    child = *heritage;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return false;
    do {
        if (ta_class_symbol_is(lowering->syntax, &child, TA_GRAMMAR_extends_clause)) return true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
    return false;
}

/* The expression a heritage extends: JavaScript's value, or TypeScript's single extends clause,
 * whose type arguments and implements clause are erased. */
static bool ta_class_heritage_value(const ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *heritage)
{
    tinyparse_tree_cursor_storage value = *heritage;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) {
        *heritage = value;
        return true;
    }
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)heritage;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_extends_clause)
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    uint32_t singles = 0;
    tinyparse_tree_cursor_storage child = *heritage;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&child) != TA_GRAMMAR_extends_clause_single) continue;
        if (singles++ == 0) value = child;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
    if (singles != 1 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return false;
    *heritage = value;
    return true;
}

/* Whether the heritage's expression is a LeftHandSideExpression (15.7.1, ClassHeritage): not an
 * arrow, an assignment, a yield, or an expression with an operator. */
static bool ta_class_left_hand_side(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *value)
{
    static const ta_grammar_symbol operators[] = {
        TA_GRAMMAR_arrow_function, TA_GRAMMAR_assignment_expression, TA_GRAMMAR_yield_expression,
        TA_GRAMMAR_ternary_expression, TA_GRAMMAR_nullish_expression, TA_GRAMMAR_logical_or_expression,
        TA_GRAMMAR_logical_and_expression, TA_GRAMMAR_bitwise_or_expression, TA_GRAMMAR_bitwise_xor_expression,
        TA_GRAMMAR_bitwise_and_expression, TA_GRAMMAR_equality_expression, TA_GRAMMAR_relational_expression,
        TA_GRAMMAR_shift_expression, TA_GRAMMAR_additive_expression, TA_GRAMMAR_multiplicative_expression,
        TA_GRAMMAR_exponent_expression, TA_GRAMMAR_unary_expression, TA_GRAMMAR_prefixed_unary_expression,
        TA_GRAMMAR_update_expression, TA_GRAMMAR_postfix_expression,
    };
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)value);
    for (size_t i = 0; i < sizeof operators / sizeof operators[0]; ++i)
        if (symbol == operators[i]) return false;
    return true;
}

/* A decorated class's record (decoratorsBegin) and its class decorators, evaluated before anything
 * else of the class (decorators proposal, DecoratorListEvaluation): an export statement's around
 * it, then its own, each recorded (decoratorsClass). While the class evaluates,
 * lowering->decorations names the record's local; it stays 0 for a class without decorators. */
static bool ta_class_decorations(ta_tree_lowering *lowering, ta_class_site *site, const ta_class_plan *plan)
{
    lowering->decorations = 0;
    bool elements = false;
    for (const ta_class_field *field = plan->fields; field != NULL; field = field->next)
        elements = elements || field->decorated == TA_FIELD_EXTRA;
    tinyparse_tree_cursor_storage holders[2] = {*site->node, *site->node};
    bool exported = tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&holders[0]) &&
        ta_class_symbol_is(lowering->syntax, &holders[0], TA_GRAMMAR_export_statement) && ta_class_decorated(lowering, &holders[0]);
    if (!elements && !exported && !ta_class_decorated(lowering, site->node)) return true;
    ta_ir *ir = &lowering->ir;
    uint32_t record = ta_class_temporary(lowering, TA_DYNAMIC);
    if (record == UINT32_MAX) return false;
    uint32_t begun = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsBegin", {NULL, 0}, false});
    if (begun == 0) return false;
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, sequence, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = record, .variable = TA_DYNAMIC, .value = begun}));
    lowering->decorations = record + 1;
    for (uint32_t holder = exported ? 0 : 1; holder < 2; ++holder) {
        tinyparse_tree_cursor_storage child = holders[holder];
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        do {
            if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_decorator) continue;
            uint32_t arguments[2] = {ta_class_record(lowering), ta_class_decorator_value(lowering, &child)};
            uint32_t added = arguments[1] == 0 ? 0 :
                ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsClass", {arguments, 2}, true});
            if (added == 0) return false;
            ta_ir_attach(ir, sequence, added);
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    }
    return ta_class_add(site, sequence);
}

static bool ta_class_evaluate(ta_tree_lowering *lowering, ta_class_site *site);

/* The class evaluated, the decorator record of a class around it kept for the rest of that one. */
static bool ta_class_value(ta_tree_lowering *lowering, ta_class_site *site)
{
    uint32_t outer = lowering->decorations;
    bool evaluated = ta_class_evaluate(lowering, site);
    lowering->decorations = outer;
    return evaluated;
}

static bool ta_class_evaluate(ta_tree_lowering *lowering, ta_class_site *site)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage body = *site->node, heritage = {0};
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&body;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_class_heritage && ta_class_extends(lowering, &body)) heritage = body;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    const ta_class_plan *plan = ta_class_plan_of(lowering, site->node);
    if (plan == NULL) return false;
    if (!ta_class_decorations(lowering, site, plan)) return false;
    body = *site->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_body, &body)) return false;
    /* A named class expression's own name: uninitialized while the class evaluates (15.7.14, step 3). */
    tinyparse_tree_cursor_storage name = *site->node;
    if (ta_class_symbol_is(lowering->syntax, site->node, TA_GRAMMAR_class_expression) &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) {
        uint32_t binding = ta_tree_declared(lowering, &name);
        if (binding != TA_RESOLVE_NONE && lowering->resolved->bindings[binding].captured) {
            uint32_t statement = 0;
            if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
            if (statement != 0 && !ta_class_add(site, statement)) return false;
        }
    }
    uint32_t head = ta_tree_site(lowering, site->node);
    ta_class_lists lists = {plan->fields, UINT32_MAX, UINT32_MAX, UINT32_MAX,
        {UINT32_MAX, UINT32_MAX}};
    if (!ta_class_make_lists(lowering, site, &lists)) return ta_class_refuse(lowering, site->node);
    if (!ta_class_private_names(lowering, site, &lists)) return false;
    /* The heritage, evaluated before the constructor is made (15.7.14, steps 8 and 14); the
     * prototypes linked to its (TA_INTRINSIC_CLASS_EXTENDS throws when it is no constructor). */
    uint32_t parent = 0;
    if (ta_class_symbol_is(lowering->syntax, &heritage, TA_GRAMMAR_class_heritage)) {
        if (!ta_class_heritage_value(lowering, &heritage)) return ta_class_refuse(lowering, &heritage);
        if (!ta_class_left_hand_side(lowering->syntax, &heritage))
            return ta_tree_early_error(lowering, &heritage, "a class heritage is a left-hand-side expression");
        uint32_t height = lowering->value_count;
        if (!ta_tree_lower(lowering, &heritage) || lowering->value_count != height + 1) return false;
        parent = lowering->values[--lowering->value_count];
        parent = ir->nodes[parent].type == TA_DYNAMIC ? parent : ta_ir_box(ir, parent, ta_tree_site(lowering, &heritage));
    }
    /* The constructor captures the instance list's cell (ta_tree_member_closure reads it here). */
    uint32_t outer = lowering->fields_cell;
    lowering->fields_cell = lists.cell == UINT32_MAX ? 0 : lists.cell + 1;
    ta_class_evaluation evaluation = {ta_class_constructor(lowering, site->node, &body)};
    lowering->fields_cell = outer;
    if (evaluation.value == 0) return false;
    /* An anonymous class as a field's value is named by the field's key before its elements are
     * defined (15.7.10 through NamedEvaluation, 15.7.14 step 27's SetFunctionName): the key is
     * the initializer's parameter. */
    const ta_lexical *initializer = lowering->body->lexical;
    if (initializer != NULL && initializer->initializer && initializer->named_class == tinyparse_tree_cursor_start_byte(
            (const tinyparse_tree_cursor *)site->node) + 1) {
        uint32_t named[2] = {evaluation.value, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = 1, .type = TA_DYNAMIC})};
        evaluation.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_FUNCTION_NAME,
            .type = TA_FUNCTION, .site = head, .arguments = {named, 2}});
    }
    if (parent != 0) {
        uint32_t linked[2] = {parent, evaluation.value};
        evaluation.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLASS_EXTENDS,
            .type = TA_FUNCTION, .site = head, .arguments = {linked, 2}});
    }
    /* The elements in order: methods installed, fields and static blocks registered (the fields
     * list holds them in the same order). Keep the class handle in one local so a class with
     * thousands of elements builds a flat sequence instead of a deeply nested IR call tree. */
    uint32_t current = ta_class_temporary(lowering, TA_FUNCTION);
    if (current == UINT32_MAX) return false;
    uint32_t members = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, members, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = current, .variable = TA_FUNCTION, .value = evaluation.value}));
    const ta_class_field *field = lists.fields;
    for (; field != NULL && (field->brand || field->decorated == TA_FIELD_EXTRA); field = field->next) {
        evaluation.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = current, .type = TA_FUNCTION});
        if (!ta_class_register_brand(lowering, &(ta_class_registration){site->node, field, &lists}, &evaluation)) return false;
        ta_ir_attach(ir, members, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = current, .variable = TA_FUNCTION, .value = evaluation.value}));
    }
    tinyparse_tree_cursor_storage member = body;
    cursor = (tinyparse_tree_cursor *)&member;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_method_definition) {
            evaluation.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = current, .type = TA_FUNCTION});
            if (!ta_class_method(lowering, &member, &evaluation)) return ta_class_refuse(lowering, &member);
            ta_ir_attach(ir, members, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = current, .variable = TA_FUNCTION, .value = evaluation.value}));
        } else if (symbol == TA_GRAMMAR_field_definition || symbol == TA_GRAMMAR_class_static_block) {
            evaluation.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = current, .type = TA_FUNCTION});
            if (field == NULL || (field->kind == TA_FIELD_BLOCK) != (symbol == TA_GRAMMAR_class_static_block) ||
                !ta_class_register(lowering, &(ta_class_registration){&member, field, &lists}, &evaluation))
                return ta_class_refuse(lowering, &member);
            ta_ir_attach(ir, members, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = current, .variable = TA_FUNCTION, .value = evaluation.value}));
            field = field->next;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (!ta_class_add(site, members)) return false;
    evaluation.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = current, .type = TA_FUNCTION});
    /* The class as a value: tagged, as every operator takes it, and kept. */
    site->kept = ta_class_temporary(lowering, TA_DYNAMIC);
    if (site->kept == UINT32_MAX || !ta_class_add(site, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = site->kept,
        .variable = TA_DYNAMIC, .value = ta_ir_box(ir, evaluation.value, head)}))) return false;
    site->bound = site->kept;
    if (lowering->decorations != 0) {
        /* The elements' decorators and the class's applied (decoratorsFinish); its bindings take
         * the result, and its extra initializers run after its static fields. */
        site->bound = ta_class_temporary(lowering, TA_DYNAMIC);
        if (site->bound == UINT32_MAX) return false;
        uint32_t arguments[2] = {ta_class_record(lowering), ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = site->kept, .type = TA_DYNAMIC})};
        uint32_t finished = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsFinish", {arguments, 2}, false});
        if (finished == 0 || !ta_class_add(site, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = site->bound,
            .variable = TA_DYNAMIC, .value = finished}))) return false;
        uint32_t done[2] = {ta_class_record(lowering), ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = site->bound, .type = TA_DYNAMIC})};
        site->done = ta_class_decorators_call(lowering, &(ta_class_helper_call){"decoratorsDone", {done, 2}, true});
        if (site->done == 0) return false;
    }
    if (lists.statics != UINT32_MAX) {
        site->statics = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        if (!ta_class_define_fields(lowering, &(ta_class_placement){lists.fields, false, site->kept, lists.statics}, site->statics))
            return false;
    }
    return !ir->failed;
}

static uint32_t ta_class_kept(ta_tree_lowering *lowering, const ta_class_site *site)
{
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = site->bound, .type = TA_DYNAMIC});
}

/* class C { ... } as a statement: C initialized with the class, then its static elements
 * (15.7.15 and 15.7.14 step 31). */
static bool ta_class_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage name = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
    uint32_t binding = ta_tree_declared(lowering, &name);
    if (binding == TA_RESOLVE_NONE) return false;
    ta_class_site site = {.lowering = lowering, .node = &frame->node,
        .statements = site.inline_statements, .capacity = TA_CLASS_INITIAL_STATEMENTS};
    /* A module's class is a module binding (lower-tree-module.c), a global its declaration
     * initializes; a captured name elsewhere gets its cell first: the methods capture it,
     * uninitialized until here. */
    bool module = ta_tree_module_binding(lowering, binding);
    if (!module && lowering->resolved->bindings[binding].captured) {
        uint32_t statement = 0;
        if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
        if (statement != 0 && !ta_class_add(&site, statement)) return false;
    }
    /* The name inside the class (resolve binds it a byte into the name): what the methods,
     * fields and static blocks see, whatever the outer binding is later assigned. A cell when
     * they capture it, in its dead zone while the heritage and the keys are evaluated, and
     * initialized before the static elements run (15.7.14 steps 5 and 27). */
    uint32_t inner = binding + 1;
    const ta_resolved_source *resolved = lowering->resolved;
    bool captured = inner < resolved->binding_count && resolved->bindings[inner].kind == TA_BIND_SELF &&
        resolved->bindings[inner].start == resolved->bindings[binding].start + 1;
    if (captured && !resolved->bindings[inner].captured) { /* Read by the heritage or a key only: in its dead zone. */
        bool read = false;
        for (uint32_t reference = 0; reference < resolved->reference_count && !read; ++reference)
            read = resolved->references[reference].binding == inner;
        captured = read;
    }
    if (captured) {
        uint32_t statement = 0;
        if (!ta_tree_cell_declare(lowering, inner, &statement)) return false;
        if (statement != 0 && !ta_class_add(&site, statement)) return false;
    }
    if (!ta_class_value(lowering, &site)) return false;
    uint32_t kept = ta_class_kept(lowering, &site);
    if (captured && !ta_class_add(&site, ta_tree_initialize_binding(lowering, inner, kept))) return false;
    kept = ta_class_kept(lowering, &site);
    uint32_t initialize = module ? ta_tree_module_write(lowering, &(ta_tree_module_store){binding, kept, ta_tree_site(lowering, &name), true}) :
        ta_tree_initialize(lowering, &name, kept);
    if (!ta_class_add(&site, initialize)) return false;
    if (site.statics != 0 && !ta_class_add(&site, site.statics)) return false;
    if (site.done != 0 && !ta_class_add(&site, site.done)) return false;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {site.statements, site.count}}));
}

/* A class as a value (15.7.16). */
static bool ta_class_expression(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_class_site site = {.lowering = lowering, .node = &frame->node,
        .statements = site.inline_statements, .capacity = TA_CLASS_INITIAL_STATEMENTS};
    if (!ta_class_value(lowering, &site)) return false;
    tinyparse_tree_cursor_storage name = frame->node;
    bool named = ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name);
    uint32_t binding = named ? ta_tree_declared(lowering, &name) : TA_RESOLVE_NONE;
    if (binding != TA_RESOLVE_NONE && lowering->resolved->bindings[binding].captured &&
        !ta_class_add(&site, ta_tree_initialize(lowering, &name, ta_class_kept(lowering, &site)))) return false;
    if (site.statics != 0 && !ta_class_add(&site, site.statics)) return false;
    if (site.done != 0 && !ta_class_add(&site, site.done)) return false;
    if (!ta_class_add(&site, ta_class_kept(lowering, &site))) return false;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {site.statements, site.count}}));
}

/* #x as an operand: only as in's left side (15.7.1, the grammar's PrivateIdentifier in
 * RelationalExpression): the relational's first operand, a in #x in o being (a in #x) in o. */
static bool ta_class_private_operand(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* The operator after it, past spaces and comments (relational_expression's children). */
    tinyparse_tree_cursor_storage next = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&next;
    bool found = false;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment) continue;
        found = symbol == TA_GRAMMAR_kw_in;
        break;
    }
    if (!found || ta_field(lowering->syntax, (const tinyparse_tree_cursor *)&frame->node) != TA_GRAMMAR_FIELD_left)
        return ta_tree_early_error(lowering, &frame->node, "A private name is read only as o.#x or tested as #x in o");
    uint32_t name = ta_tree_private_name(lowering, &frame->node);
    return name != 0 && ta_tree_push(lowering, name);
}

static const ta_tree_case ta_tree_class_rows[] = {
    {TA_GRAMMAR_kw_instanceof, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_declaration, TA_TREE_OPAQUE, ta_class_declaration, NULL},
    /* TypeScript's abstract class runs as a class: abstract is erased. */
    {TA_GRAMMAR_abstract_class_declaration, TA_TREE_OPAQUE, ta_class_declaration, NULL},
    {TA_GRAMMAR_class_expression, TA_TREE_OPAQUE, ta_class_expression, NULL},
    /* Where a class is the root of its default constructor, or a method the root of its own unit,
     * coverage walks these; the class's evaluation reads them itself. */
    {TA_GRAMMAR_kw_class, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_abstract, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_body, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_method_definition, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_method_head, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_field_definition, TA_TREE_OPAQUE, NULL, NULL},
    /* TypeScript members that define nothing at run time: a declare or abstract field, an index
     * signature, a method with no body (an overload or an abstract method). The class's evaluation
     * passes over them. */
    {TA_GRAMMAR_ambient_field_definition, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_index_signature_member, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_class_method_signature, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_class_static_block, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_static, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_accessor, TA_TREE_WALKED, NULL, NULL},
    /* A decorator: its expression, which the class's evaluation lowers (ta_class_decorator_value). */
    {TA_GRAMMAR_decorator, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_class_heritage, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_extends, TA_TREE_WALKED, NULL, NULL},
    /* TypeScript's heritage: the class's evaluation reads the extended value (ta_class_heritage_value);
     * the type arguments and the implements clause are erased. */
    {TA_GRAMMAR_extends_clause, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_extends_clause_single, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_implements_clause, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_super, TA_TREE_WALKED, NULL, NULL}, /* Read by its chain (ta_tree_super_chain). */
    /* #x in o's left side; o.#x is read by its tail, a key by the class's evaluation. */
    {TA_GRAMMAR_private_property_identifier, TA_TREE_WALKED, ta_class_private_operand, NULL},
};
const ta_tree_cases ta_tree_class_cases = {ta_tree_class_rows, sizeof ta_tree_class_rows / sizeof ta_tree_class_rows[0]};
