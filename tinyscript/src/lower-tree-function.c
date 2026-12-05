/* The functions the lowering from the tree covers (lower-tree.h).
 *
 * A function lowered from its tree is a top-level function declaration with plain parameters, whose
 * summary (parameters, their types, the result) the token compiler's scan made; ta_tree_build lowers
 * its body. Type annotations are the summary's, so the walk does not enter them.
 *
 * A function nested in it (a function expression, an arrow, a generator or async function) is a
 * unit of its own: its body is compiled as a definition of the program (ta_build_dispatch's generic
 * entry), so the parent only makes its closure, and coverage does not enter the nested body. A
 * function holding a nested one thus moves to the tree as soon as its own symbols are covered,
 * whatever the nested body holds, and each nested body moves on its own.
 *
 * A binding a nested function refers to (the resolve pass's captured) lives in a cell, which the
 * closure captures: its frame local holds the cell, and every read and write goes through it. The
 * function's own captured bindings get their cells before its body runs (the prologue: a parameter
 * holding its argument, a var undefined, a let, const or class uninitialized until its declaration
 * runs); a block's get theirs where they are declared. */
#include "lower-tree.h"

/* A new frame local for the binding, a tagged value or a cell's handle. UINT32_MAX when the frame
 * is full. */
static uint32_t ta_tree_add_local(ta_tree_lowering *lowering, uint32_t binding, bool cell)
{
    ta_function *function = lowering->body->function;
    uint32_t slot = function->parameter_count + function->local_count;
    if (lowering->local_count >= TA_MAX_LOCALS || slot >= TA_MAX_LOCALS) return UINT32_MAX;
    function->local_types[function->local_count++] = cell ? TA_BOOLEAN : TA_DYNAMIC;
    lowering->locals[lowering->local_count++] = (ta_tree_local){binding, slot, TA_DYNAMIC, cell};
    return slot;
}

/* Whether another binding of its scope has its name: an early error the token compiler reports
 * (ta_tree_declare refuses it too). */
static bool ta_tree_duplicate(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    for (uint32_t other = resolved->scopes[entry->scope].first_binding; other != TA_RESOLVE_NONE; other = resolved->bindings[other].next)
        if (other != binding && ta_equal(resolved->bindings[other].name, entry->name)) return true;
    return false;
}

/* The local that holds the binding, or NULL before it is declared. */
static ta_tree_local *ta_tree_local_of(ta_tree_lowering *lowering, uint32_t binding)
{
    for (uint32_t i = 0; i < lowering->local_count; ++i)
        if (lowering->locals[i].binding == binding) return &lowering->locals[i];
    return NULL;
}

static uint32_t ta_tree_cell_handle(ta_tree_lowering *lowering, uint32_t slot)
{
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = slot, .type = TA_BOOLEAN});
}

/* A new cell holding value (tagged), or uninitialized with value 0: the temporal dead zone's mark. */
static uint32_t ta_tree_cell_new(ta_tree_lowering *lowering, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    if (value == 0) value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(0), .type = TA_DYNAMIC});
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
        .arguments = {&value, 1}});
}

/* A cell's write (TA_INTRINSIC_CELL_WRITE) or first write (TA_INTRINSIC_CELL_INIT), as a statement. */
typedef struct {
    uint32_t slot, value, intrinsic;
} ta_tree_store;

static uint32_t ta_tree_cell_store(ta_tree_lowering *lowering, const ta_tree_store *store)
{
    uint32_t arguments[2] = {ta_tree_cell_handle(lowering, store->slot), store->value};
    return ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = store->intrinsic, .type = TA_VOID,
        .arguments = {arguments, 2}});
}

uint32_t ta_tree_name_read(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    ta_ir *ir = &lowering->ir;
    if (name->kind == TA_TREE_NAME_LOCAL)
        return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = name->index, .type = name->type});
    if (name->kind != TA_TREE_NAME_CELL) return 0;
    uint32_t handle = ta_tree_cell_handle(lowering, name->index);
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
        .arguments = {&handle, 1}});
}

uint32_t ta_tree_name_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value)
{
    if (value == 0) return 0;
    if (name->kind == TA_TREE_NAME_CELL)
        return ta_tree_cell_store(lowering, &(ta_tree_store){name->index, value, TA_INTRINSIC_CELL_WRITE});
    if (name->kind != TA_TREE_NAME_LOCAL) return 0;
    uint8_t type = lowering->ir.nodes[value].type;
    if (type != name->type && name->type != TA_DYNAMIC) return 0;
    return ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = name->index, .variable = name->type, .value = value});
}

uint32_t ta_tree_initialize(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t value)
{
    if (value == 0) return 0;
    uint32_t binding = ta_tree_declared(lowering, node);
    if (binding == TA_RESOLVE_NONE) return 0;
    const ta_resolved_binding *entry = &lowering->resolved->bindings[binding];
    ta_tree_local *local = ta_tree_local_of(lowering, binding);
    if (local != NULL && local->cell)
        /* Its cell was made by the prologue: a var's is written, a lexical one's leaves its dead zone. */
        return ta_tree_cell_store(lowering, &(ta_tree_store){local->slot, value,
                                  entry->kind == TA_BIND_VAR ? TA_INTRINSIC_CELL_WRITE : TA_INTRINSIC_CELL_INIT});
    if (local != NULL) return ta_tree_name_write(lowering, &(ta_tree_name){TA_TREE_NAME_LOCAL, local->type, local->slot}, value);
    if (entry->captured) {
        if (lowering->resolved->scopes[entry->scope].function != lowering->function || ta_tree_duplicate(lowering, binding)) return 0;
        uint32_t slot = ta_tree_add_local(lowering, binding, true);
        if (slot == UINT32_MAX) return 0;
        return ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN,
            .value = ta_tree_cell_new(lowering, value)});
    }
    uint8_t type = lowering->ir.nodes[value].type;
    uint32_t slot = ta_tree_declare(lowering, node, type);
    if (slot == UINT32_MAX) return 0;
    return ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot, .variable = type, .value = value});
}

/* The first reference at or after start. */
static uint32_t ta_tree_first_reference(const ta_resolved_source *resolved, uint32_t start)
{
    uint32_t low = 0, high = resolved->reference_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (resolved->references[middle].start < start) low = middle + 1;
        else high = middle;
    }
    return low;
}

/* The closure made from its nested function at node, with the cells of this function's bindings it
 * refers to: their names are the captures its body binds (ta_compile_body's prologue). 0 refuses:
 * a binding it refers to that has no cell yet (declared after it in a block). */
typedef struct {
    ta_lexical *fn;
    const tinyparse_tree_cursor_storage *node;
    uint32_t closure; /* closure_new's node. */
} ta_tree_closure_site;

static uint32_t ta_tree_capture(ta_tree_lowering *lowering, const ta_tree_closure_site *site)
{
    ta_lexical *fn = site->fn;
    const tinyparse_tree_cursor_storage *node = site->node;
    uint32_t closure = site->closure;
    const ta_resolved_source *resolved = lowering->resolved;
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
    uint32_t capacity = fn->source.end - fn->source.body + (fn->arrow ? 4u : fn->fields ? 1u : 0u);
    if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
    uint32_t count = 0;
    ta_ir *ir = &lowering->ir;
    for (uint32_t r = ta_tree_first_reference(resolved, tinyparse_tree_cursor_start_byte(cursor));
         r < resolved->reference_count && resolved->references[r].start < end; ++r) {
        uint32_t binding = resolved->references[r].binding;
        if (binding == TA_RESOLVE_NONE || resolved->scopes[resolved->bindings[binding].scope].function != lowering->function)
            continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        bool seen = false;
        for (uint32_t i = 0; i < count && !seen; ++i) seen = ta_equal(fn->captures[i].name, entry->name);
        if (seen) continue;
        const ta_tree_local *local = ta_tree_local_of(lowering, binding);
        if (local == NULL || !local->cell || count == capacity || fn->captures == NULL) return 0;
        fn->captures[count++] = (ta_capture){.name = entry->name, .writable = entry->kind != TA_BIND_CONST};
        uint32_t arguments[2] = {closure, ta_tree_cell_handle(lowering, local->slot)};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {arguments, 2}});
    }
    fn->capture_count = count;
    return closure;
}

/* The nested function whose closure the node makes: the scanner's, at the node's first token. */
static ta_lexical *ta_tree_nested(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t *id)
{
    uint32_t site = ta_tree_site(lowering, node);
    if (site == 0) return NULL;
    ta_token token = lowering->reader->source->tokens[site - 1];
    if (!token.closure || token.class_end || token.offset != tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node))
        return NULL;
    ta_lexical *fn = lowering->program->closures[token.closure - 1];
    if (fn->owner != lowering->body->owner) return NULL;
    *id = token.closure;
    return fn;
}

/* The closure of the nested function at node: a new function object over the definition the
 * program compiles for its body. An arrow shares its parent's this, new.target and super, which
 * the tree's parents do not hold yet: such an arrow is refused, as a method (its home object is its
 * literal's). 0 refuses. */
static uint32_t ta_tree_make_closure(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t id = 0;
    ta_lexical *fn = ta_tree_nested(lowering, node, &id);
    if (fn == NULL || fn->home || fn->method || fn->fields) return 0;
    ta_program *program = lowering->program;
    static const char *const frame_names[] = {"this", "new.target", "super.callee", "super.home", "class.fields"};
    for (size_t i = 0; i < sizeof frame_names / sizeof frame_names[0]; ++i)
        if (ta_lexical_uses(program, fn, ta_text(frame_names[i]))) return 0;
    uint32_t definition = program->definitions + id - 1;
    if (!ta_address_definition(program, definition)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t count = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN});
    uint32_t arguments[2] = {
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(TA_FIRST_GUEST_SLOT + definition), .type = TA_BOOLEAN}), count};
    uint32_t closure = ta_tree_capture(lowering, &(ta_tree_closure_site){fn, node, ta_ir_call_intrinsic(ir,
        (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION, .arguments = {arguments, 2}})});
    /* closure_new takes the number of cells the closure holds, known once they are counted. */
    if (closure != 0) ir->nodes[count].bits = fn->capture_count;
    return closure;
}

/* A function expression or an arrow: its closure. */
static bool ta_tree_closure(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_push(lowering, ta_tree_make_closure(lowering, &frame->node));
}

/* A function declaration nested in the function's body: its closure was made by the prologue,
 * hoisted, so here it is nothing. One in an inner block (hoisted to that block) is refused. */
static bool ta_tree_nested_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    return lowering->frame_count == 2;
}

/* The binding of an enclosing function named name that this function's body refers to, or
 * TA_RESOLVE_NONE: a capture its body does not use. */
static uint32_t ta_tree_outer_binding(const ta_tree_lowering *lowering, ta_bytes name)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_function *function = &resolved->functions[lowering->function];
    for (uint32_t r = ta_tree_first_reference(resolved, function->start); r < resolved->reference_count &&
         resolved->references[r].start < function->end; ++r) {
        uint32_t binding = resolved->references[r].binding;
        if (binding == TA_RESOLVE_NONE || !ta_equal(resolved->bindings[binding].name, name)) continue;
        uint32_t start = resolved->scopes[resolved->bindings[binding].scope].start;
        if (start < function->start || start >= function->end) return binding;
    }
    return TA_RESOLVE_NONE;
}

/* Appends statement to the prologue's sequence, made at the first. */
static void ta_tree_prologue_add(ta_tree_lowering *lowering, uint32_t *prologue, uint32_t statement)
{
    ta_ir *ir = &lowering->ir;
    if (statement == 0) ir->failed = true;
    if (*prologue == 0) *prologue = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, *prologue, statement);
}

bool ta_tree_prologue(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t *prologue)
{
    ta_ir *ir = &lowering->ir;
    const ta_resolved_source *resolved = lowering->resolved;
    *prologue = 0;
    ta_body *body_of = lowering->body;
    uint32_t callee = body_of->program->arity + 1; /* A generic entry's own function object. */
    /* A nested function's captures: the cells its closure holds, in its closure's order, each
     * bound to the enclosing function's binding its body refers to by that name. */
    const ta_lexical *lexical = body_of->lexical;
    for (uint32_t i = 0; lexical && i < lexical->capture_count; ++i) {
        uint32_t binding = ta_tree_outer_binding(lowering, lexical->captures[i].name);
        if (binding == TA_RESOLVE_NONE) continue;
        uint32_t slot = ta_tree_add_local(lowering, binding, true);
        if (slot == UINT32_MAX) return false;
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC}),
                                 ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)i, .type = TA_BOOLEAN})};
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
                .type = TA_BOOLEAN, .arguments = {arguments, 2}})}));
    }
    /* A function expression's own name is its function object (ECMA-262 15.2.5). */
    uint32_t scope = resolved->functions[lowering->function].scope;
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        if (resolved->bindings[binding].kind != TA_BIND_SELF) continue;
        if (!body_of->generic_source || lowering->local_count >= TA_MAX_LOCALS) return false;
        lowering->locals[lowering->local_count++] = (ta_tree_local){binding, callee, TA_DYNAMIC, false};
    }
    /* A captured parameter or name moves into a cell holding its value, read through it from here on. */
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        ta_tree_local *local = &lowering->locals[i];
        if (local->cell || !resolved->bindings[local->binding].captured) continue;
        ta_function *function = lowering->body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot >= TA_MAX_LOCALS) return false;
        function->local_types[function->local_count++] = TA_BOOLEAN;
        uint32_t argument = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local->slot, .type = local->type});
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot,
            .variable = TA_BOOLEAN, .value = ta_tree_cell_new(lowering, argument)}));
        *local = (ta_tree_local){local->binding, slot, TA_DYNAMIC, true};
    }
    /* The function scope's other captured bindings: a cell each before anything can capture it. */
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (!entry->captured || entry->kind == TA_BIND_PARAMETER || entry->kind == TA_BIND_SELF) continue;
        if (entry->pattern || (entry->kind != TA_BIND_VAR && entry->kind != TA_BIND_LET && entry->kind != TA_BIND_CONST &&
            entry->kind != TA_BIND_CLASS && entry->kind != TA_BIND_FUNCTION) || ta_tree_duplicate(lowering, binding)) return false;
        uint32_t slot = ta_tree_add_local(lowering, binding, true);
        if (slot == UINT32_MAX) return false;
        uint32_t value = entry->kind == TA_BIND_VAR ?
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}) : 0;
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot,
            .variable = TA_BOOLEAN, .value = ta_tree_cell_new(lowering, value)}));
    }
    tinyparse_tree_cursor_storage child = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return !ir->failed;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_function_declaration) continue;
        /* Hoisted (ECMA-262 10.2.11, FunctionDeclarationInstantiation step 36): each made before
         * the body runs, in the order they are declared, after every cell it may capture. */
        tinyparse_tree_cursor_storage name = child;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
        ta_tree_prologue_add(lowering, prologue, ta_tree_initialize(lowering, &name, ta_tree_make_closure(lowering, &child)));
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return !ir->failed;
}

static const ta_tree_case ta_tree_function_rows[] = {
    {TA_GRAMMAR_function_declaration, TA_TREE_OPAQUE, ta_tree_nested_declaration, NULL},
    {TA_GRAMMAR_formal_parameters, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_formal_parameter, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_function, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_return_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_function_expression, TA_TREE_OPAQUE, ta_tree_closure, NULL},
    {TA_GRAMMAR_arrow_function, TA_TREE_OPAQUE, ta_tree_closure, NULL},
    {TA_GRAMMAR_arrow_body, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_GREATER, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_function_cases = {ta_tree_function_rows, sizeof ta_tree_function_rows / sizeof ta_tree_function_rows[0]};
