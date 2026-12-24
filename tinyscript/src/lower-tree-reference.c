/* Names and member references for whatever writes to them (lower-tree.h): an assignment, a
 * destructuring pattern's target, an update. A name is compared and interned with its escapes
 * decoded (ECMA-262 12.7.1: \u escapes in an identifier name are its code points); a member target
 * is evaluated to its object and its key, the last property not read (13.15.2, 13.3.2.1). */
#include "lower-tree.h"

uint32_t ta_tree_callable_slot(const ta_tree_lowering *lowering, uint32_t value)
{
    /* Cell reads already retain semantic identity; do not rediscover their producers. */
    if (value != 0 && lowering->ir.nodes[value].kind == TA_IR_CALL_INTRINSIC && lowering->ir.nodes[value].callable_slot != 0)
        return lowering->ir.nodes[value].callable_slot;
    for (uint32_t index = lowering->callable_count; index-- > 0;)
        if (lowering->callables[index].node == value) return lowering->callables[index].slot;
    return 0;
}

uint32_t ta_tree_keep_callable(ta_tree_lowering *lowering, uint32_t value, uint32_t slot)
{
    if (value == 0 || slot == 0 || lowering->program->linked) return value;
    if (lowering->callable_count == lowering->callable_capacity) {
        ta_tree_callable *grown = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->callables,
            lowering->callable_count, &lowering->callable_capacity, sizeof *grown});
        if (grown == NULL) return 0;
        lowering->callables = grown;
    }
    lowering->callables[lowering->callable_count++] = (ta_tree_callable){value, slot};
    return value;
}

bool ta_tree_keep_callable_field(ta_tree_lowering *lowering, ta_tree_callable_field field)
{
    if (lowering->program->linked) return true;
    if (lowering->callable_field_count == lowering->callable_field_capacity) {
        ta_tree_callable_field *grown = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->callable_fields,
            lowering->callable_field_count, &lowering->callable_field_capacity, sizeof *grown});
        if (grown == NULL) return false;
        lowering->callable_fields = grown;
    }
    lowering->callable_fields[lowering->callable_field_count++] = field;
    return true;
}

/* Shapes alone are hints, not contents. Only an uncaptured function-local const whose every
 * reference extracts a field can transport its literal's contents. The resolver retains the
 * disqualifying-use bit during its existing reference visits. */
static bool ta_tree_field_binding_stable(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    return entry->kind == TA_BIND_CONST && !entry->assigned && !entry->captured && !entry->pattern && !entry->for_head &&
        !entry->field_contents_exposed && lowering->function != TA_RESOLVE_NONE &&
        scope->function == lowering->function && !scope->sees_eval && !resolved->functions[lowering->function].sees_eval;
}

uint32_t ta_tree_member_callable(ta_tree_lowering *lowering, const ta_tree_frame *chain,
                                 const tinyparse_tree_cursor_storage *tail)
{
    if (lowering->program->linked || lowering->callable_field_count == 0) return 0;
    tinyparse_tree_cursor_storage head = chain->node, part = chain->node, property = *tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) return 0;
    /* Only the first link reads this head, never a later .name on some other value. */
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_call_tail) break;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&part));
    if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&part) !=
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)tail)) return 0;
    while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_parenthesized_expression)
        if (!ta_tree_parenthesized_only(lowering, &head)) return 0;
    uint32_t object = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&head);
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_identifier) {
        const ta_resolved_source *resolved = lowering->resolved;
        uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
            sizeof *resolved->references}, object);
        if (reference == TA_RESOLVE_NONE || resolved->references[reference].start != object) return 0;
        uint32_t binding = resolved->references[reference].binding;
        if (binding == TA_RESOLVE_NONE || !ta_tree_field_binding_stable(lowering, binding)) return 0;
        uint32_t shape = resolved->bindings[binding].shape;
        if (shape == 0 || resolved->shapes[shape - 1].kind != TA_SHAPE_LITERAL) return 0;
        object = resolved->shapes[shape - 1].start;
    } else if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_object) return 0;
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal =
        (ta_literal){.kind = TA_WORD, .text = ta_tree_text(lowering, &property)}}, &key)) return 0;
    for (uint32_t index = lowering->callable_field_count; index-- > 0;) {
        const ta_tree_callable_field *field = &lowering->callable_fields[index];
        if (field->object == object && field->key == key) return field->slot;
    }
    return 0;
}

bool ta_tree_name_is(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_bytes name)
{
    return ta_resolve_same_name(ta_tree_text(lowering, node), name);
}

uint32_t ta_tree_name_string(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_literal token = {.kind = TA_WORD, .text = ta_tree_text(lowering, node)};
    uint32_t offset;
    if (token.text.length == 0 || !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = token}, &offset)) return 0;
    return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* The one value of an expression's subtree, or 0. */
static uint32_t ta_tree_reference_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, node) || lowering->value_count != height + 1) return 0;
    return lowering->values[--lowering->value_count];
}

/* A tail's key: a dot's name as a string constant, a private name's symbol, or an index's value; 0
 * for a call or an optional tail. */
static uint32_t ta_tree_tail_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage first = *tail, field = *tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return 0;
    ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
    if (opening == TA_GRAMMAR_TOKEN_DOT) {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &field)) return 0;
        ta_grammar_symbol property = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&field);
        if (property == TA_GRAMMAR_private_property_identifier) return ta_tree_private_name(lowering, &field); /* lower-tree-class.c */
        if (property != TA_GRAMMAR_identifier_name) return 0;
        return ta_tree_name_string(lowering, &field);
    }
    if (opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &field)) return 0;
    return ta_tree_reference_value(lowering, &field);
}

/* A target whose earlier tails are not all keys (a call, f().p): the expression walk lowers the chain
 * itself and leaves its last tail's object and key (ta_tree_chain_leave). */
static bool ta_tree_chain_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *target,
                                    ta_tree_reference *reference)
{
    uint32_t height = lowering->value_count, saved_end = lowering->reference_end, saved_frame = lowering->reference_frame;
    lowering->reference_end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)target);
    lowering->reference_frame = lowering->frame_count;
    bool lowered = ta_tree_lower(lowering, target);
    lowering->reference_end = saved_end;
    lowering->reference_frame = saved_frame;
    if (!lowered || lowering->value_count != height + 2) return false;
    lowering->value_count = height;
    *reference = (ta_tree_reference){.object = lowering->values[height], .key = lowering->values[height + 1]};
    return reference->object != 0 && reference->key != 0;
}

/* Whether a tail is a call (its first child the arguments, past type arguments). */
static bool ta_tree_call_tail_is(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage first = *tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_type_arguments &&
        !tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&first)) return false;
    return ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_arguments;
}

/* The slot the receiver's shape predicts for a tail's `.name` (the resolve pass's members table), or -1. */
static int32_t ta_tree_tail_slot(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage property = *tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return -1;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t member = ta_resolve_find((ta_resolve_table){resolved->members, resolved->member_count, sizeof *resolved->members},
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&property));
    return member == TA_RESOLVE_NONE ? -1 : (int32_t)resolved->members[member].ordinal;
}

/* Whether a tail is TypeScript's non-null assertion (x!), which erases: no key and no read. */
static bool ta_tree_bang_tail(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage first = *tail;
    return tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_non_null_bang;
}

bool ta_tree_bang_only(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node, tinyparse_tree_cursor_storage *head)
{
    if (ta_symbol(syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_member_or_call) return false;
    tinyparse_tree_cursor_storage tail = *node;
    bool tails = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    do {
        if (ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = tail;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_non_null_bang) return false;
        tails = true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    *head = *node;
    return tails && ta_goto_field(syntax, (tinyparse_tree_cursor *)head, TA_GRAMMAR_FIELD_head);
}

bool ta_tree_member_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *target,
                              ta_tree_reference *reference)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)target) != TA_GRAMMAR_member_or_call) return false;
    {
        tinyparse_tree_cursor_storage scan = *target;
        bool called = false, last_called = false;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&scan)) return false;
        do {
            if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&scan) != TA_GRAMMAR_call_tail) continue;
            last_called = ta_tree_call_tail_is(lowering, &scan);
            called = called || last_called;
        } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&scan));
        if (last_called) return false; /* f() = v: not a reference. */
        if (called) return ta_tree_chain_reference(lowering, target, reference);
    }
    tinyparse_tree_cursor_storage head = *target, tail = *target;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    uint32_t object = ta_tree_reference_value(lowering, &head), key = 0;
    int32_t slot = -1;
    if (object == 0 || !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    uint32_t site = ta_tree_site(lowering, target);
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail || ta_tree_bang_tail(lowering, &tail))
            continue; /* x!.y = v and o.k! = v: the assertion erases. */
        /* Every tail before the last is read: o.a.b reads o.a, then b is the key; o.a by its slot when
         * o's shape lists a. */
        if (key != 0 && slot >= 0) {
            uint32_t read[] = {object, key, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_BOOLEAN})};
            object = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
                .type = TA_DYNAMIC, .site = site, .arguments = {read, 3}});
        } else if (key != 0) {
            uint32_t read[] = {object, key};
            object = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
                .type = TA_DYNAMIC, .site = site, .arguments = {read, 2}});
        }
        key = ta_tree_tail_key(lowering, &tail);
        slot = key != 0 && lowering->ir.nodes[key].type == TA_STRING && lowering->ir.nodes[key].kind == TA_IR_I32_CONST ?
            ta_tree_tail_slot(lowering, &tail) : -1;
        if (key == 0 || object == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    if (key == 0) return false;
    *reference = (ta_tree_reference){.object = object, .key = key};
    return true;
}

ta_tree_name ta_tree_session_name(const ta_tree_lowering *lowering, ta_bytes text)
{
    ta_binding session;
    if (!ta_session_binding(lowering->place, text, &session)) return (ta_tree_name){0};
    return (ta_tree_name){TA_TREE_NAME_SESSION, TA_DYNAMIC, session.slot, 0};
}

uint32_t ta_tree_session_read(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    uint32_t slot = ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)name->index, .type = TA_BOOLEAN});
    return ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SESSION_READ,
        .type = TA_DYNAMIC, .arguments = {&slot, 1}});
}

/* Whether the session variable in slot is read-only (the request's read_only: a system variable; a
 * direct eval caller's module binding's). */
static bool ta_tree_session_read_only(const ta_tree_lowering *lowering, uint32_t slot)
{
    const ta_wrapped_function *wrapped = &lowering->compilation->wrapped;
    for (uint32_t i = 0; i < wrapped->module_binding_count; ++i)
        if (wrapped->module_bindings[i].operand == slot) return wrapped->module_bindings[i].read_only;
    const ta_tinyscript_compile_request *request = lowering->compilation->request;
    for (uint32_t i = 0; i < request->session_variable_count; ++i)
        if (request->session_variables[i].slot == slot) return request->session_variables[i].read_only != 0;
    return false;
}

uint32_t ta_tree_session_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER) return 0;
    if (type != TA_DYNAMIC) value = ta_ir_box(ir, value, 0);
    if (ta_tree_session_read_only(lowering, name->index)) {
        /* A write to a read-only session variable throws TypeError, its value evaluated first. */
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal =
            (ta_literal){.kind = TA_WORD, .text = ta_text("Assignment to a read-only binding")}}, &offset)) return 0;
        lowering->program->exception_tag = true;
        uint32_t dropped = ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
        uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR,
            .message = (int32_t)offset});
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){dropped, thrown}, 2}});
    }
    uint32_t slot = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)name->index, .type = TA_BOOLEAN});
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SESSION_WRITE,
        .type = TA_VOID, .arguments = {(uint32_t[]){value, slot}, 2}});
}
