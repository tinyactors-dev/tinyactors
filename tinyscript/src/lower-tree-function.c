/* The functions the lowering from the tree covers (lower-tree.h).
 *
 * Every function is lowered from its tree: a top-level declaration as a definition of the
 * program, whose summary (parameters, their types, the result) the scan made, and a nested one (a
 * function expression, an arrow, or a declaration inside a function) as a unit of its own, whose
 * body ta_build_dispatch's generic entry lowers. The parent only makes the nested function's
 * closure, so coverage does not enter the nested body. Type annotations are the summary's, so the
 * walk does not enter them. A top-level function read as a value is its definition's table slot.
 *
 * A binding a nested function refers to (the resolve pass's captured) lives in a cell, which the
 * closure captures: its frame local holds the cell, and every read and write goes through it. The
 * function's own captured bindings get their cells before its body runs (the prologue: a parameter
 * holding its argument, a var undefined, a let, const or class uninitialized until its declaration
 * runs); a block's get theirs where they are declared. The prologue also binds the parameters that
 * have a default, a pattern or a rest, and makes the hoisted function declarations. */
#include "lower-tree.h"

/* A new frame local for the binding, a tagged value or a cell's handle. UINT32_MAX when the frame
 * is full. */
static uint32_t ta_tree_add_local(ta_tree_lowering *lowering, uint32_t binding, bool cell)
{
    uint8_t type = cell ? TA_BOOLEAN : TA_DYNAMIC;
    if (lowering->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
    /* A slot a scope or a statement gave back, of the type (a class's private names' cells, once
     * the class ended), before a new one. */
    uint32_t slot = ta_tree_slot(lowering, type);
    if (slot == UINT32_MAX) return slot;
    if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = slot, .type = TA_DYNAMIC, .cell = cell})) return UINT32_MAX;
    return slot;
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

bool ta_tree_cell_declare(ta_tree_lowering *lowering, uint32_t binding, uint32_t *statement)
{
    *statement = 0;
    if (ta_tree_local_of(lowering, binding) != NULL) return true;
    uint32_t slot = ta_tree_add_local(lowering, binding, true);
    if (slot == UINT32_MAX) return false;
    *statement = ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN,
        .value = ta_tree_cell_new(lowering, 0)});
    return true;
}

uint32_t ta_tree_name_read(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    ta_ir *ir = &lowering->ir;
    if (name->kind == TA_TREE_NAME_LOCAL && lowering->arguments_lazy && name->index == lowering->arguments - 1)
        return ta_tree_arguments_value(lowering);
    if (name->kind == TA_TREE_NAME_LOCAL)
        return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = name->index, .type = name->type});
    if (name->kind == TA_TREE_NAME_MODULE) return ta_tree_module_value(lowering, name);
    if (name->kind == TA_TREE_NAME_SESSION) return ta_tree_session_read(lowering, name);
    if (name->kind == TA_TREE_NAME_GLOBAL) return ta_tree_global_value(lowering, name);
    if (name->kind != TA_TREE_NAME_CELL) return 0;
    uint32_t handle = ta_tree_cell_handle(lowering, name->index);
    uint32_t value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
        .arguments = {&handle, 1}});
    /* A cell whose every value meets its binding's contract (ta_tree_binding_name): each read checks
     * the value it reads, never one kept from before. */
    return name->type == TA_NUMBER || name->type == TA_BOOLEAN ? ta_tree_assert_scalar(lowering, value, name->type) : value;
}

uint32_t ta_tree_name_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value)
{
    if (value == 0) return 0;
    if (name->kind == TA_TREE_NAME_CELL)
        return ta_tree_cell_store(lowering, &(ta_tree_store){name->index, value, TA_INTRINSIC_CELL_WRITE});
    if (name->kind == TA_TREE_NAME_MODULE)
        return ta_tree_module_write(lowering, &(ta_tree_module_store){name->index, value, 0, false});
    if (name->kind == TA_TREE_NAME_SESSION) return ta_tree_session_write(lowering, name, value);
    if (name->kind == TA_TREE_NAME_GLOBAL) return ta_tree_global_write(lowering, &(ta_tree_global_put){name, value, 0});
    if (name->kind != TA_TREE_NAME_LOCAL) return 0;
    uint8_t type = lowering->ir.nodes[value].type;
    if (type != name->type && name->type != TA_DYNAMIC) return 0;
    return ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = name->index, .variable = name->type, .value = value});
}

uint32_t ta_tree_initialize(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t value)
{
    return ta_tree_initialize_binding(lowering, ta_tree_declared(lowering, node), value);
}

/* A captured const, or a captured let nothing assigns, keeps its value in a plain local too, typed
 * as the value is, and this function's reads after its initialization take that local instead of
 * the cell: nothing writes the cell again. Code after a declaration in its scope runs after it,
 * but in a switch, whose clauses may be entered past it; so not there, and not where a direct eval
 * may assign a let. Returns the value to store in the cell, teed into the local. */
static uint32_t ta_tree_shadow(ta_tree_lowering *lowering, ta_tree_local *local, uint32_t value)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (local == NULL || value == 0 || local->binding >= resolved->binding_count) return value;
    const ta_resolved_binding *entry = &resolved->bindings[local->binding];
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    uint8_t type = lowering->ir.nodes[value].type;
    if ((entry->kind != TA_BIND_CONST && (entry->kind != TA_BIND_LET || entry->assigned)) ||
        scope->symbol == TA_GRAMMAR_switch_body || scope->function != lowering->function ||
        (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].sees_eval) || scope->sees_eval ||
        type == TA_VOID || type == TA_IR_NEVER) return value;
    ta_function *function = lowering->body->function;
    if (local->shadow == 0 || local->shadow_type != type) {
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot + 1 >= TA_MAX_LOCALS || !ta_append_local_type(lowering->program->scratch, function, type)) return value;
        local->shadow = slot + 1;
        local->shadow_type = type;
    }
    return ta_ir_local_tee(&lowering->ir, (ta_ir_local_tee_fields){.local = local->shadow - 1, .variable = type, .value = value});
}

uint32_t ta_tree_initialize_binding(ta_tree_lowering *lowering, uint32_t binding, uint32_t value)
{
    if (value == 0 || binding == TA_RESOLVE_NONE) return 0;
    const ta_resolved_binding *entry = &lowering->resolved->bindings[binding];
    ta_tree_local *local = ta_tree_local_of(lowering, binding);
    /* A captured var declared again writes the variable declared first, whose local it shares. */
    uint32_t again = UINT32_MAX;
    if (local == NULL && entry->captured && lowering->resolved->scopes[entry->scope].function == lowering->function) {
        if (!ta_tree_redeclare(lowering, binding, &again)) return 0;
        if (again != UINT32_MAX) local = ta_tree_local_of(lowering, binding);
    }
    if (local != NULL && local->cell) {
        /* Its cell was made by the prologue: a var's is written, a lexical one's leaves its dead zone.
         * A function's that a parameter or a var of its name made first holds a value: written too. */
        bool shared = false;
        for (const ta_tree_local *earlier = lowering->locals; earlier != local && !shared; ++earlier)
            shared = earlier->cell && earlier->slot == local->slot;
        return ta_tree_cell_store(lowering, &(ta_tree_store){local->slot, ta_tree_shadow(lowering, local, value),
                                  entry->kind == TA_BIND_VAR || shared ? TA_INTRINSIC_CELL_WRITE : TA_INTRINSIC_CELL_INIT});
    }
    if (local != NULL) return ta_tree_name_write(lowering, &(ta_tree_name){TA_TREE_NAME_LOCAL, local->type, local->slot, 0}, value);
    if (entry->captured) {
        if (lowering->resolved->scopes[entry->scope].function != lowering->function) return 0;
        uint32_t slot = ta_tree_add_local(lowering, binding, true);
        if (slot == UINT32_MAX) return 0;
        value = ta_tree_shadow(lowering, ta_tree_local_of(lowering, binding), value);
        return ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN,
            .value = ta_tree_cell_new(lowering, value)});
    }
    /* The local may be wider than the value: a widened binding, a name declared again. */
    if (ta_tree_declare_binding(lowering, binding, lowering->ir.nodes[value].type) == UINT32_MAX) return 0;
    local = ta_tree_local_of(lowering, binding);
    return ta_tree_name_write(lowering, &(ta_tree_name){TA_TREE_NAME_LOCAL, local->type, local->slot, 0}, value);
}

/* new.target (13.3.12, 9.4.5 GetNewTarget): a generic entry's new.target lane, which a class
 * constructor's construction fills with the class new named (its subclass's through super()), and
 * a call leaves undefined; undefined in a class field's initializer or a static block, and in a body
 * called by its name, which is never constructed. An arrow's is its parent's, through the cell its
 * closure captured (ta_tree_capture). 0: an arrow without one. */
uint32_t ta_tree_new_target(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    if (lowering->new_target_cell != 0) {
        uint32_t handle = ta_tree_cell_handle(lowering, lowering->new_target_cell - 1);
        return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
            .arguments = {&handle, 1}});
    }
    const ta_body *body = lowering->body;
    const ta_lexical *lexical = body->lexical;
    if (lexical != NULL && lexical->arrow) return 0;
    if (body->generic_source == NULL || (lexical != NULL && (lexical->initializer || lexical->static_block)))
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = body->program->arity + 2, .type = TA_DYNAMIC});
}

/* The closure made from its nested function at node, with the cells of this function's bindings it
 * refers to: their names are the captures its body binds (ta_compile_body's prologue). 0 refuses:
 * a binding it refers to that has no cell yet (declared after it in a block). */
typedef struct {
    ta_lexical *fn;
    const tinyparse_tree_cursor_storage *node;
    uint32_t closure; /* closure_new's node. */
} ta_tree_closure_site;

/* A closure's cell for the local: its own, or a new one holding the value of a parameter captured by
 * value. */
static uint32_t ta_tree_capture_cell(ta_tree_lowering *lowering, const ta_tree_local *local)
{
    if (local->cell) return ta_tree_cell_handle(lowering, local->slot);
    return ta_tree_cell_new(lowering, ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = local->slot, .type = local->type}));
}

uint32_t ta_tree_capture_cell_for(ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (binding >= resolved->binding_count) return 0;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    const ta_tree_local *local = ta_tree_local_of(lowering, binding);
    if (local == NULL && entry->canonical != binding) local = ta_tree_local_of(lowering, entry->canonical);
    if (local == NULL || !(local->cell || local->by_value)) return 0;
    return ta_tree_capture_cell(lowering, local);
}

static uint32_t ta_tree_capture(ta_tree_lowering *lowering, const ta_tree_closure_site *site)
{
    ta_lexical *fn = site->fn;
    const tinyparse_tree_cursor_storage *node = site->node;
    uint32_t closure = site->closure;
    const ta_resolved_source *resolved = lowering->resolved;
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor), end = tinyparse_tree_cursor_end_byte(cursor);
    uint32_t capacity = fn->capture_capacity;
    uint32_t count = 0;
    ta_ir *ir = &lowering->ir;
    for (uint32_t r = ta_tree_first_reference(resolved, tinyparse_tree_cursor_start_byte(cursor));
         r < resolved->reference_count && resolved->references[r].start < end; ++r) {
        uint32_t binding = resolved->references[r].binding;
        if (binding == TA_RESOLVE_NONE) continue;
        /* The function's own bindings, and those of the functions around it, which it captured
         * itself (the prologue gave them cells); a module's and the nested function's own are not. */
        const ta_resolved_scope *scope = &resolved->scopes[resolved->bindings[binding].scope];
        /* A scope inside the node is the nested function's own, or a function's within it; a
         * field's value that is a function shares its function entry with the initializer. */
        if (scope->kind == TA_SCOPE_MODULE || (scope->start >= tinyparse_tree_cursor_start_byte(cursor) && scope->start < end &&
            (scope->function != lowering->function || (scope->function != TA_RESOLVE_NONE &&
             resolved->functions[scope->function].start >= tinyparse_tree_cursor_start_byte(cursor))))) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        bool seen = false;
        for (uint32_t i = 0; i < count && !seen; ++i) seen = ta_equal(fn->captures[i].name, entry->name);
        if (seen) continue;
        const ta_tree_local *local = ta_tree_local_of(lowering, binding);
        if (!local && entry->canonical != binding) local = ta_tree_local_of(lowering, entry->canonical);
        if (local == NULL || !(local->cell || local->by_value) || count == capacity || fn->captures == NULL) return 0;
        fn->captures[count++] = (ta_capture){.name = entry->name, .binding = binding};
        uint32_t arguments[2] = {closure, ta_tree_capture_cell(lowering, local)};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {arguments, 2}});
    }
    /* A function around a direct eval captures every name in scope where it is made, not only those it
     * names (ta_tree_eval_zones): the eval's code may name any of them. The function is found by its
     * source text, as its captures were counted (binding.c): a method's node starts before it. */
    uint32_t function = ta_lexical_function(resolved, fn);
    for (uint32_t i = lowering->local_count; function != TA_RESOLVE_NONE && resolved->functions[function].sees_eval && i > 0; --i) {
        const ta_tree_local *local = &lowering->locals[i - 1];
        if (local->binding == TA_RESOLVE_NONE || !local->cell) continue;
        const ta_resolved_binding *entry = &resolved->bindings[local->binding];
        const ta_resolved_scope *home = &resolved->scopes[entry->scope];
        /* Only bindings in scope where the closure is made: a block's cell stays in the locals
         * after the block ends, where it would otherwise shadow a live outer name of the same
         * spelling for eval. */
        if (home->kind == TA_SCOPE_MODULE || start < home->start || start >= home->end) continue;
        bool seen = false;
        for (uint32_t j = 0; j < count && !seen; ++j) seen = ta_resolve_same_name(fn->captures[j].name, entry->name);
        if (seen) continue;
        if (count == capacity || fn->captures == NULL) return 0;
        fn->captures[count++] = (ta_capture){.name = entry->name, .binding = local->binding};
        uint32_t arguments[2] = {closure, ta_tree_cell_handle(lowering, local->slot)};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {arguments, 2}});
    }
    /* An arrow's this, new.target and arguments are its parent's (10.2.1.2 OrdinaryCallBindThis,
     * 9.4.5 GetNewTarget, 10.2.11 step 15: lexical), shared through cells captured last under those
     * names: the parent's own when it keeps one (a derived constructor's this, whose dead zone the
     * arrow then sees; an arrow's), else a new cell holding the parent's value, which nothing
     * rebinds (strict code cannot assign arguments). */
    /* An arrow that calls super() also shares its constructor's function object (super.callee, for
     * its parent's [[GetPrototypeOf]]) and the cell of its instance fields' list (class.fields), when
     * the class has fields. */
    for (uint32_t which = 0; (fn->arrow || fn->eval_frame) && which < TA_EVAL_FRAME_NAMES; ++which) {
        if (!ta_lexical_uses(lowering->program, fn, ta_text(ta_eval_frame_names[which]))) continue;
        uint32_t kept = which == 0 ? lowering->this_cell : which == 1 ? lowering->new_target_cell :
            which == 2 ? lowering->arguments_cell : which == 3 ? lowering->home_cell :
            which == 4 ? lowering->callee_cell : lowering->instance_fields_cell;
        uint32_t cell = 0;
        /* A direct eval's code: a cell holding its records index, which ta_direct_eval_link swaps for
         * the caller's cell; a name its caller did not pass is not captured (an early error where read). */
        const ta_wrapped_function *wrapped = &lowering->compilation->wrapped;
        uint32_t record = wrapped->frame_records[which];
        if (fn->eval_frame && !fn->arrow) {
            /* super's home or super() where the caller has none: the early errors of an arrow's. */
            if (record == 0 && which == TA_EVAL_FRAME_SUPER_HOME)
                return (void)ta_tree_early_error(lowering, site->node, "super outside a method"), 0;
            if (record == 0 && which == TA_EVAL_FRAME_SUPER_CALLEE)
                return (void)ta_tree_early_error(lowering, site->node, "super() is only valid in a derived class constructor"), 0;
            /* arguments, its arrows' too, where the caller is a field's initializer (19.2.1.1 PerformEval). */
            if (record == 0 && which == TA_EVAL_FRAME_ARGUMENTS && wrapped->frame_records[TA_EVAL_FRAME_INITIALIZER] != 0)
                return (void)ta_tree_early_error(lowering, site->node, "arguments in eval code of a class field initializer"), 0;
            if (record == 0) continue;
            cell = ta_tree_cell_new(lowering, ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)(record - 1)}), 0));
        } else if (kept != 0) cell = ta_tree_cell_handle(lowering, kept - 1);
        else if (which == 5) {
            cell = ta_tree_instance_fields_cell(lowering);
            if (cell == 0) continue; /* The class has no instance fields. */
        } else if (which == 3) {
            /* super's home: the method's own cell, which installing the method fills later. Outside
             * every method (a function's, the top level's) super is an early error (15.3.1, 16.1.1). */
            const ta_lexical *method = ta_tree_this_function(lowering);
            if (method == NULL || !method->method)
                return (void)ta_tree_early_error(lowering, site->node, "super outside a method"), 0;
            cell = ta_tree_home_cell(lowering);
            if (cell == 0) return 0;
        } else if (which == 4) {
            const ta_lexical *constructor = ta_tree_this_function(lowering);
            if (constructor == NULL || constructor->initializer || constructor->static_block ||
                constructor->source.callable_kind != TA_JS_DERIVED)
                return (void)ta_tree_early_error(lowering, site->node, "super() is only valid in a derived class constructor"), 0;
            const ta_lexical *lexical = lowering->body->lexical;
            if (lowering->body->generic_source == NULL || (lexical != NULL && lexical->arrow)) return 0;
            cell = ta_tree_cell_new(lowering, ta_ir_local_get(ir, (ta_ir_local_get_fields){
                .local = lowering->program->arity + 1, .type = TA_DYNAMIC}));
        } else {
            uint32_t value = which == 0 ? ta_tree_this_value(lowering, ta_tree_site(lowering, site->node)) : which == 1 ? ta_tree_new_target(lowering) :
                lowering->arguments ? ta_tree_arguments_value(lowering) : 0;
            if (value == 0) return 0;
            cell = ta_tree_cell_new(lowering, value);
        }
        if (count == capacity || fn->captures == NULL) return 0;
        fn->captures[count++] = (ta_capture){.name = ta_text(ta_eval_frame_names[which]), .binding = TA_RESOLVE_NONE};
        uint32_t arguments[2] = {closure, cell};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {arguments, 2}});
    }
    fn->capture_count = count;
    return closure;
}

/* The nested function whose closure the node makes: the binding pass's, made at the node's start
 * in this body. */
static ta_lexical *ta_tree_nested(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t *id)
{
    uint32_t owner = lowering->body->owner;
    const ta_specialization_variant *spec = lowering->body->function->specialization;
    uint32_t source_owner = spec != NULL && spec->closure == 0 ? spec->source : owner;
    uint32_t closure = ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), owner});
    if (closure == 0 && source_owner != owner)
        closure = ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
            tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), source_owner});
    /* A node whose first child is a comment: made at its first token. */
    if (closure == 0)
        closure = ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
            ta_tree_token_start(lowering->syntax, node), owner});
    if (closure == 0 && source_owner != owner)
        closure = ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
            ta_tree_token_start(lowering->syntax, node), source_owner});
    if (closure == 0) return NULL;
    ta_lexical *fn = lowering->program->closures[closure - 1];
    if (fn->source.callable_kind >= TA_JS_CLASS) return NULL;
    *id = closure;
    return fn;
}

/* The closure of a nested function, the closure_new of its definition with its captures. */
static uint32_t ta_tree_closure_new(ta_tree_lowering *lowering, const ta_tree_member_site *site);

/* The closure of the nested function at node: a new function object over the definition the
 * program compiles for its body. An arrow shares its parent's this, new.target, arguments and
 * super's home, and for super() its constructor and instance fields (ta_tree_capture). 0 refuses. */
uint32_t ta_tree_make_closure(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t id = 0;
    ta_lexical *fn = ta_tree_nested(lowering, node, &id);
    if (fn == NULL || fn->home || fn->method || fn->fields) return 0;
    return ta_tree_closure_new(lowering, &(ta_tree_member_site){node, id});
}

uint32_t ta_tree_member_closure(ta_tree_lowering *lowering, const ta_tree_member_site *site)
{
    ta_program *program = lowering->program;
    if (site->id == 0 || site->id > program->closure_count) return 0;
    const ta_lexical *fn = program->closures[site->id - 1];
    if (fn->owner != lowering->body->owner) return 0;
    return ta_tree_closure_new(lowering, site);
}

static uint32_t ta_tree_closure_new(ta_tree_lowering *lowering, const ta_tree_member_site *site)
{
    ta_program *program = lowering->program;
    ta_lexical *fn = program->closures[site->id - 1];
    uint32_t definition = program->definitions + site->id - 1;
    if (!ta_address_definition(lowering->body, definition)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t count = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN});
    uint32_t arguments[2] = {
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(TA_FIRST_GUEST_SLOT + definition), .type = TA_BOOLEAN}), count};
    uint32_t closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW,
        .type = TA_FUNCTION, .arguments = {arguments, 2}});
    if (site->node == NULL) fn->capture_count = 0;
    else closure = ta_tree_capture(lowering, &(ta_tree_closure_site){fn, site->node, closure});
    /* A class constructor's instance fields: the list of their keys and initializers, a cell its
     * class made (lowering->fields_cell), captured after the others under the name class.fields. */
    if (closure != 0 && fn->fields != NULL && lowering->fields_cell != 0) {
        if (fn->captures == NULL) return 0;
        fn->captures[fn->capture_count++] = (ta_capture){.name = ta_text("class.fields"), .binding = TA_RESOLVE_NONE};
        uint32_t cell[2] = {closure, ta_tree_cell_handle(lowering, lowering->fields_cell - 1)};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {cell, 2}});
    }
    /* An auto-accessor's getter or setter: its storage's private name, the one cell it reads. */
    if (closure != 0 && fn->auto_accessor && lowering->accessor_storage != 0) {
        if (fn->captures == NULL) return 0;
        fn->captures[fn->capture_count++] = (ta_capture){.name = ta_text("accessor.storage"), .binding = TA_RESOLVE_NONE};
        uint32_t cell[2] = {closure, ta_tree_cell_handle(lowering, lowering->accessor_storage - 1)};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {cell, 2}});
    }
    /* A method that reads super has one cell more, last: its home object, which installing the
     * method fills (ta_install_home). */
    if (closure != 0 && fn->home) {
        uint32_t unbound = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_unbound_home(), .type = TA_DYNAMIC});
        uint32_t cell[2] = {closure, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW,
            .type = TA_BOOLEAN, .arguments = {&unbound, 1}})};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {cell, 2}});
    }
    /* closure_new takes the number of cells the closure holds, known once they are counted. */
    if (closure != 0) ir->nodes[count].bits = fn->capture_count + (fn->home ? 1u : 0u);
    return closure;
}

/* A function expression or an arrow: its closure. A known callback argument is not made into a
 * closure: its capture cells are evaluated where the expression stands and the call passes them. */
static bool ta_tree_closure(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    const ta_callback_specialization *specialization = ta_callback_expression_for(lowering, start);
    if (specialization != NULL) {
        uint32_t value = ta_tree_callback_expression(lowering, specialization);
        return value != 0 && ta_tree_push(lowering, value);
    }
    return ta_tree_push(lowering, ta_tree_make_closure(lowering, &frame->node));
}

/* A function declaration nested in the function's body: its closure was made by the prologue,
 * hoisted, so here it is nothing; one in an inner block is made as that block is entered. */
static bool ta_tree_nested_declaration(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    /* Made where its block begins: the function's body by the prologue, any other block by
     * ta_tree_block_functions. */
    if (lowering->frame_count < 2) return false;
    uint16_t parent = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).symbol;
    return parent == TA_GRAMMAR_statement_block || parent == TA_GRAMMAR_switch_case || parent == TA_GRAMMAR_switch_default;
}

/* The scope of kind that opens at node, or TA_RESOLVE_NONE: a block's (none for a function's body,
 * a catch clause's: the clause's catch scope holds them). */
static uint32_t ta_tree_scope_at(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint8_t kind)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t scope = ta_resolve_find((ta_resolve_table){resolved->scopes, resolved->scope_count, sizeof *resolved->scopes}, start);
    for (; scope != TA_RESOLVE_NONE && scope < resolved->scope_count && resolved->scopes[scope].start == start; ++scope)
        if (resolved->scopes[scope].kind == kind && resolved->scopes[scope].function == lowering->function) return scope;
    return TA_RESOLVE_NONE;
}

static uint32_t ta_tree_block_scope(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_tree_scope_at(lowering, node, TA_SCOPE_BLOCK);
}

/* A block's captured let, const, class and function bindings each get a cell holding the dead
 * zone's mark as the block is entered (14.2.2, BlockDeclarationInstantiation: the bindings exist,
 * uninitialized, before any statement of the block runs), so a closure made before a declaration
 * captures the cell the declaration later initializes. Entered again (a loop's body), the block
 * makes new cells: each entry's bindings are new. */
static bool ta_tree_scope_cells(ta_tree_lowering *lowering, uint32_t scope, uint32_t into)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (scope == TA_RESOLVE_NONE) return true;
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (!entry->captured || (entry->kind != TA_BIND_LET && entry->kind != TA_BIND_CONST &&
            entry->kind != TA_BIND_CLASS && entry->kind != TA_BIND_FUNCTION)) continue;
        if (entry->by_value) {
            if (ta_tree_local_of(lowering, binding) == NULL) {
                if (ta_tree_add_local(lowering, binding, false) == UINT32_MAX) return false;
                ta_tree_local_of(lowering, binding)->by_value = true;
            }
            continue;
        }
        uint32_t statement = 0;
        if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
        if (statement == 0) continue;
        if (into != 0) ta_ir_attach(&lowering->ir, into, statement);
        else if (!ta_tree_push(lowering, statement)) return false;
    }
    return !lowering->ir.failed;
}

bool ta_tree_block_cells(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t into)
{
    return ta_tree_scope_cells(lowering, ta_tree_block_scope(lowering, node), into);
}

uint32_t ta_tree_local_cell(ta_tree_lowering *lowering, uint32_t slot)
{
    return ta_tree_cell_handle(lowering, slot);
}

bool ta_tree_this_parameter(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_this_parameter(&(ta_syntax_node){lowering->syntax, *node});
}

/* The function declarations among node's children, each made, in the order they are declared:
 * attached to into, or with into 0 pushed as statements. */
static bool ta_tree_declared_functions(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t into)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_function_declaration) continue;
        tinyparse_tree_cursor_storage name = child;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
        uint32_t made = ta_tree_initialize(lowering, &name, ta_tree_make_closure(lowering, &child));
        if (made == 0) return false;
        if (into != 0) ta_ir_attach(&lowering->ir, into, made);
        else if (!ta_tree_push(lowering, made)) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return !lowering->ir.failed;
}

/* BlockDeclarationInstantiation (ECMA-262 14.2.3): a block's functions made as it is entered. */
bool ta_tree_block_functions(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    /* A catch clause's body: its declarations are in the clause's catch scope, after the parameter. */
    const ta_tree_frame *clause = lowering->frame_count >= 2 ? ta_tree_frame_at(lowering, lowering->frame_count - 2) : NULL;
    uint32_t scope = clause != NULL && clause->symbol == TA_GRAMMAR_catch_clause ?
        ta_tree_scope_at(lowering, &clause->node, TA_SCOPE_CATCH) : ta_tree_block_scope(lowering, &frame->node);
    return ta_tree_scope_cells(lowering, scope, 0) && ta_tree_declared_functions(lowering, &frame->node, 0);
}

/* A switch's case block (14.12.4): the functions of all its clauses, made into into before any
 * clause runs. */
bool ta_tree_clause_functions(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t into)
{
    tinyparse_tree_cursor_storage clause = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&clause;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if ((symbol == TA_GRAMMAR_switch_case || symbol == TA_GRAMMAR_switch_default) &&
            !ta_tree_declared_functions(lowering, &clause, into)) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* Appends statement to the prologue's sequence, made at the first. */
static void ta_tree_prologue_add(ta_tree_lowering *lowering, uint32_t *prologue, uint32_t statement)
{
    ta_ir *ir = &lowering->ir;
    if (statement == 0) ir->failed = true;
    if (*prologue == 0) *prologue = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, *prologue, statement);
}

/* Whether the parameter at index has a default, a pattern or is the rest: the prologue binds it
 * (ta_tree_bind), and ta_tree_build gives it no local of its slot. */
bool ta_tree_parameter_form(const ta_function *source, uint32_t index)
{
    return (source->parameter_forms && (source->parameter_forms[index].initializer || source->parameter_forms[index].pattern)) ||
        source->rest_parameter == index + 1;
}

/* A rest parameter's array (ECMA-262 10.2.11, step 25: CreateListFromArrayLike of the arguments
 * past it): a generic entry's lanes from index on that the call supplied; a direct entry has none. */
static uint32_t ta_tree_rest_array(ta_tree_lowering *lowering, uint32_t index, uint32_t *prologue)
{
    ta_ir *ir = &lowering->ir;
    ta_function *function = lowering->body->function;
    uint32_t list = function->parameter_count + function->local_count;
    if (list >= TA_MAX_LOCALS) return 0;
    if (!ta_append_local_type(lowering->program->scratch, function, TA_ARRAY)) return 0;
    ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list, .variable = TA_ARRAY,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY})}));
    uint32_t arity = lowering->body->program->arity;
    for (uint32_t lane = index; lowering->body->generic_source && lane < arity; ++lane) {
        uint32_t appended[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}),
                                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lane + 1, .type = TA_DYNAMIC})};
        uint32_t append = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_BOOLEAN, .arguments = {appended, 2}})});
        uint32_t supplied = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
            .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 3, .type = TA_BOOLEAN}),
            .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)lane, .type = TA_BOOLEAN})});
        ta_tree_prologue_add(lowering, prologue, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = supplied,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&append, 1}})}));
    }
    if (lowering->overflow) {
        /* The arguments past the width, which every lane above was supplied before (ta_tree_overflow_take). */
        uint32_t past = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
            .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 3, .type = TA_BOOLEAN}),
            .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)arity, .type = TA_BOOLEAN})});
        uint32_t appended[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}),
                                ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->overflow - 1, .type = TA_ARRAY}), 0)};
        uint32_t append = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_ARRAY_CONCAT_ITEM, .type = TA_BOOLEAN, .arguments = {appended, 2}})});
        ta_tree_prologue_add(lowering, prologue, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = past,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&append, 1}})}));
    }
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY});
}

/* The directive an expression statement's text is, (ECMA-262 11.2.1): one string literal and an
 * optional semicolon; an empty view when it is not one. The raw text between the quotes. */
static ta_bytes ta_tree_directive(ta_bytes text)
{
    if (text.length < 2 || (text.data[0] != '"' && text.data[0] != '\'')) return (ta_bytes){0};
    uint8_t quote = text.data[0];
    uint32_t at = 1;
    while (at < text.length && text.data[at] != quote) at += text.data[at] == '\\' ? 2 : 1;
    if (at >= text.length) return (ta_bytes){0};
    for (uint32_t rest = at + 1; rest < text.length; ++rest) {
        uint8_t c = text.data[rest];
        if (c != ';' && c != ' ' && c != '\t' && c != '\n' && c != '\r') return (ta_bytes){0};
    }
    return (ta_bytes){text.data + 1, at - 1};
}

/* Whether the body's directive prologue holds "use strict": an early error beside non-simple
 * parameters (ECMA-262 15.2.1). */
static bool ta_tree_strict_body(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body)
{
    tinyparse_tree_cursor_storage child = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_statement_block || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (ta_trivia_symbol(symbol)) continue;
        if (symbol != TA_GRAMMAR_expression_statement) return false;
        ta_bytes directive = ta_tree_directive(ta_tree_text(lowering, &child));
        if (directive.data == NULL) return false;
        if (ta_equal(directive, ta_text("use strict"))) return true;
    }
    return false;
}

/* A parameter read in its dead zone (10.2.11 step 26, IteratorBindingInitialization in order): read
 * directly by a default, it throws when that default runs (lower-tree-expression.c, ta_tree_read);
 * read by a closure, through its cell, which the list initializes when it reaches the parameter
 * (ta_tree_prologue). False when the workspace has no room for it (a LIMIT). */
static bool ta_tree_dead_read(ta_tree_lowering *lowering, uint32_t reference)
{
    const ta_resolved_reference *entry = &lowering->resolved->references[reference];
    /* A closure's read: the parameter's cell is uninitialized until the list reaches it. */
    if (entry->function != lowering->function) return true;
    return ta_tree_keep_slot(lowering, &lowering->dead_reads, entry->start);
}

/* Whether no closure in a default of the formal parameter (under the cursor) reads a name its own
 * element declares, (a = () => a), ({a = a}), ([[a] = a]): that name is in its dead zone while the
 * default runs; a direct read is noted to throw (ta_tree_dead_read). */
static bool ta_tree_own_default(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *parameter)
{
    const ta_resolved_source *resolved = lowering->resolved;
    tinyparse_tree_cursor_storage at = *parameter;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_formal_parameter || symbol == TA_GRAMMAR_pattern_element || symbol == TA_GRAMMAR_pattern_property) {
            tinyparse_tree_cursor_storage value = at;
            if (ta_goto_field(lowering->syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_value) &&
                ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&value) != TA_GRAMMAR_pattern_element) {
                uint32_t target = tinyparse_tree_cursor_start_byte(cursor);
                uint32_t start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&value);
                uint32_t end = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&value);
                for (uint32_t i = ta_tree_first_reference(resolved, start); i < resolved->reference_count && resolved->references[i].start < end; ++i) {
                    uint32_t binding = resolved->references[i].binding;
                    if (binding != TA_RESOLVE_NONE && resolved->bindings[binding].start >= target &&
                        resolved->bindings[binding].start < start && !ta_tree_dead_read(lowering, i)) return false;
                }
            }
        }
        if (tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
        for (;;) {
            if (depth == 0) return true;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* Whether the formal parameters (under the cursor) read their parameters where ECMA-262 10.2.11
 * lets them: a parameter read in its own or a later parameter is in its dead zone; directly, it
 * throws; from a closure, it reads the parameter's cell, initialized when the list reaches it. The
 * body's declarations are not in the list's scope (resolve's ta_lookup). */
static bool ta_tree_parameter_scope(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *list)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t scope = resolved->functions[lowering->function].scope;
    tinyparse_tree_cursor_storage parameter = *list;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parameter;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor), end = tinyparse_tree_cursor_end_byte(cursor);
        for (uint32_t i = ta_tree_first_reference(resolved, start); i < resolved->reference_count && resolved->references[i].start < end; ++i) {
            uint32_t binding = resolved->references[i].binding;
            /* Resolve finds no body declaration from here (ta_lookup): a parameter, or the function's own name. */
            if (binding == TA_RESOLVE_NONE || resolved->bindings[binding].scope != scope ||
                resolved->bindings[binding].kind != TA_BIND_PARAMETER) continue;
            if (resolved->bindings[binding].start > resolved->references[i].start && !ta_tree_dead_read(lowering, i))
                return false;
        }
        if (!ta_tree_own_default(lowering, &parameter)) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* The parameters with a default, a pattern or a rest (ECMA-262 10.2.11, step 26: IteratorBindingInitialization
 * of the formals), each bound from its slot in order; a closure among them is made there, and
 * captures the parameters' cells, which the prologue made before. */
/* The function's formal_parameters node, from its body. False when it has none (an arrow's one name). */
static bool ta_tree_formal_parameters(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body,
                                      tinyparse_tree_cursor_storage *parameters)
{
    *parameters = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)parameters;
    /* From the body's parent: a concise body may be a function itself, (o) => () => o. */
    if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_function_declaration &&
           ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_function_expression &&
           ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_arrow_function &&
           ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_method_definition)
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    return ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameters, parameters) &&
        ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_formal_parameters;
}

/* Where the parameters' dead zone begins (10.2.11 step 26: they are bound in order once one has a
 * default, a pattern or is the rest): the start of the first such formal parameter, UINT32_MAX for
 * none. A parameter from there on that a closure captures gets its cell uninitialized, and is
 * initialized when the list reaches it. */
static uint32_t ta_tree_parameter_zone(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body)
{
    const ta_body *body_of = lowering->body;
    const ta_function *source = body_of->generic_source ? body_of->generic_source : body_of->function;
    tinyparse_tree_cursor_storage parameters;
    if (!ta_tree_formal_parameters(lowering, body, &parameters)) return UINT32_MAX;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parameters;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return UINT32_MAX;
    uint32_t index = 0;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_formal_parameter || ta_tree_this_parameter(lowering, &parameters)) continue;
        if (index < source->parameter_count && ta_tree_parameter_form(source, index)) return tinyparse_tree_cursor_start_byte(cursor);
        ++index;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return UINT32_MAX;
}

static bool ta_tree_parameters(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t *prologue)
{
    const ta_body *body_of = lowering->body;
    const ta_function *source = body_of->generic_source ? body_of->generic_source : body_of->function;
    uint32_t base = body_of->generic_source ? 1 : 0;
    bool forms = false;
    for (uint32_t i = 0; i < source->parameter_count; ++i) forms = forms || ta_tree_parameter_form(source, i);
    if (!forms) return true;
    if (ta_tree_strict_body(lowering, body))
        return ta_tree_early_error(lowering, body, "\"use strict\" in a function with non-simple parameters");
    tinyparse_tree_cursor_storage parameters;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parameters;
    if (!ta_tree_formal_parameters(lowering, body, &parameters)) return false;
    if (!ta_tree_parameter_scope(lowering, &parameters)) return false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t index = 0;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_formal_parameter || ta_tree_this_parameter(lowering, &parameters)) continue;
        if (index >= source->parameter_count) return false;
        if (ta_tree_parameter_form(source, index)) {
            uint32_t slot = index + base;
            if (!base && body_of->function->parameter_types[index] != TA_DYNAMIC) return false;
            uint32_t value = source->rest_parameter == index + 1 ? ta_tree_rest_array(lowering, index, prologue) :
                ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC});
            if (value == 0 || !ta_tree_bind(lowering, &(ta_tree_bind_request){.target = parameters, .value = value,
                .kind = TA_TREE_BIND_PARAMETER})) return false;
            ta_tree_prologue_add(lowering, prologue, lowering->values[--lowering->value_count]);
        } else {
            /* In a non-simple list the checks stay in parameter order, among the defaults. */
            tinyparse_tree_cursor_storage name = parameters;
            if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_pattern, &name)) {
                name = parameters;
                if (!ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&name)) return false;
            }
            if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_binding_target &&
                !ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&name)) return false;
            uint32_t binding = ta_tree_declared(lowering, &name);
            const ta_tree_local *local = ta_tree_local_of(lowering, binding);
            /* The parameter's slot holds its own type (a generic entry's, tagged values): boxed for the cell. */
            uint8_t type = base ? TA_DYNAMIC : body_of->function->parameter_types[index];
            if (binding != TA_RESOLVE_NONE && lowering->resolved->bindings[binding].scalar_contract != 0 && type == TA_DYNAMIC) {
                ta_ir *ir = &lowering->ir;
                uint32_t checked = ta_tree_assert_binding(lowering, binding,
                    ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index + base, .type = type}));
                if (checked == 0) return false;
                ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = index + base,
                    .variable = type, .value = ta_ir_box(ir, checked, ta_tree_site(lowering, &name))}));
            }
            /* A captured simple parameter after the first non-simple one leaves its dead zone. */
            if (local != NULL && local->cell && tinyparse_tree_cursor_start_byte(cursor) >= lowering->parameter_zone)
                ta_tree_prologue_add(lowering, prologue, ta_tree_cell_store(lowering, &(ta_tree_store){local->slot,
                    ta_ir_box(&lowering->ir, ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = index + base,
                        .type = type}), 0), TA_INTRINSIC_CELL_INIT}));
        }
        ++index;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return index == source->parameter_count;
}

/* A body's var or function of a parameter's name, beside non-simple parameters, is a second binding
 * that starts with the parameter's value (10.2.11 step 28.f.i.4): a closure the parameter list made
 * keeps the parameter's cell, and the body's code, which refers to the name by the same binding,
 * reads and writes a new cell holding its value from here on. */
static bool ta_tree_parameter_environment(ta_tree_lowering *lowering, uint32_t *prologue)
{
    if (lowering->parameter_zone == UINT32_MAX) return true;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t scope = resolved->functions[lowering->function].scope;
    for (uint32_t parameter = resolved->scopes[scope].first_binding; parameter != TA_RESOLVE_NONE;
         parameter = resolved->bindings[parameter].next) {
        if (resolved->bindings[parameter].kind != TA_BIND_PARAMETER || !resolved->bindings[parameter].captured) continue;
        bool redeclared = false;
        for (uint32_t other = resolved->scopes[scope].first_binding; other != TA_RESOLVE_NONE && !redeclared;
             other = resolved->bindings[other].next) {
            if (!ta_equal(resolved->bindings[other].name, resolved->bindings[parameter].name)) continue;
            /* A function's hoisting then writes the new cell (10.2.11 step 36, the varEnv's binding). */
            redeclared = resolved->bindings[other].kind == TA_BIND_VAR || resolved->bindings[other].kind == TA_BIND_FUNCTION;
        }
        ta_tree_local *local = NULL;
        for (uint32_t i = 0; i < lowering->local_count; ++i)
            if (lowering->locals[i].binding == parameter) local = &lowering->locals[i];
        if (!redeclared || local == NULL || !local->cell) continue;
        ta_function *function = lowering->body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot >= TA_MAX_LOCALS) return false;
        if (!ta_append_local_type(lowering->program->scratch, function, TA_BOOLEAN)) return false;
        uint32_t handle = ta_tree_cell_handle(lowering, local->slot);
        uint32_t value = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_READ,
            .type = TA_DYNAMIC, .arguments = {&handle, 1}});
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot,
            .variable = TA_BOOLEAN, .value = ta_tree_cell_new(lowering, value)}));
        local->slot = slot;
    }
    return !lowering->ir.failed;
}

/* A frame local of the given type, after the locals so far; UINT32_MAX when the frame is full. */
static uint32_t ta_tree_frame_slot(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
    uint32_t slot = function->parameter_count + function->local_count;
    if (!ta_append_local_type(lowering->program->scratch, function, type)) return ta_tree_frame_full(lowering);
    return slot;
}

static uint32_t ta_tree_intrinsic(ta_tree_lowering *lowering, const ta_ir_call_intrinsic_fields *call)
{
    return ta_ir_call_intrinsic(&lowering->ir, *call);
}

/* A generic entry that reads its arguments or has a rest parameter takes the arguments past its
 * width first in its prologue, when its count is past it (d-call-overflow): the array its dispatch
 * left, before any of its code can make another call. */
static bool ta_tree_overflow_take(ta_tree_lowering *lowering, uint32_t *prologue)
{
    lowering->overflow = 0;
    const ta_function *source = lowering->body->generic_source;
    if (!source || (!source->names_arguments && !source->rest_parameter)) return true;
    uint32_t slot = ta_tree_frame_slot(lowering, TA_ARRAY);
    if (slot == UINT32_MAX) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->body->program->arity;
    uint32_t past = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
        .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = arity + 3, .type = TA_BOOLEAN}),
        .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)arity, .type = TA_BOOLEAN})});
    uint32_t take = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_ARRAY,
        .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CALL_OVERFLOW, .type = TA_ARRAY})});
    ta_tree_prologue_add(lowering, prologue, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = past,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&take, 1}})}));
    lowering->overflow = slot + 1;
    return !ir->failed;
}

/* A function that names arguments makes its arguments object in its prologue, before its
 * parameters are bound (10.2.11 step 22; CreateUnmappedArgumentsObject, 10.4.4.6): the lanes the
 * call supplied, in an array the object is made from. Only a generic entry has the lanes. */
/* Whether a generic entry may make its arguments object when it is first read, not in its prologue:
 * a function, not a generator or an async one, whose simple parameters nothing assigns or
 * redeclares, and that no direct eval sees, so its lanes still hold what the call supplied. */
static bool ta_tree_arguments_lazy(const ta_tree_lowering *lowering, const ta_function *source)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (source->generator || source->async || source->rest_parameter || lowering->function == TA_RESOLVE_NONE) return false;
    const ta_resolved_function *function = &resolved->functions[lowering->function];
    if (function->sees_eval || resolved->scopes[function->scope].sees_eval) return false;
    for (uint32_t i = 0; i < source->parameter_count; ++i)
        if (ta_tree_parameter_form(source, i)) return false;
    for (uint32_t binding = resolved->scopes[function->scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->kind != TA_BIND_PARAMETER) continue;
        if (entry->assigned) return false;
        for (uint32_t other = resolved->scopes[function->scope].first_binding; other != TA_RESOLVE_NONE; other = resolved->bindings[other].next)
            if (other != binding && ta_equal(resolved->bindings[other].name, entry->name)) return false;
    }
    return true;
}

uint32_t ta_tree_arguments_value(ta_tree_lowering *lowering)
{
    ta_ir *ir = &lowering->ir;
    uint32_t slot = lowering->arguments - 1;
    uint32_t read = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC});
    if (!lowering->arguments_lazy) return read;
    uint32_t made = 0, list = ta_tree_rest_array(lowering, 0, &made);
    if (list == 0) return 0;
    ta_tree_prologue_add(lowering, &made, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC,
        .value = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARGUMENTS_FROM_ARRAY,
            .type = TA_DYNAMIC, .arguments = {&list, 1}})}));
    uint32_t absent = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC}),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})});
    uint32_t make = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = absent,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&made, 1}})});
    lowering->arguments_read = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){make, read}, 2}});
    return ir->failed ? 0 : lowering->arguments_read;
}

static bool ta_tree_arguments_object(ta_tree_lowering *lowering, uint32_t *prologue)
{
    ta_body *body = lowering->body;
    lowering->arguments = 0;
    lowering->arguments_lazy = false;
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    if (!source->names_arguments) return true;
    ta_ir *ir = &lowering->ir;
    if (body->generic_source && ta_tree_arguments_lazy(lowering, source)) {
        uint32_t slot = ta_tree_frame_slot(lowering, TA_DYNAMIC);
        if (slot == UINT32_MAX) return false;
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC,
            .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})}));
        lowering->arguments = slot + 1;
        lowering->arguments_lazy = true;
        return !ir->failed;
    }
    uint32_t list = 0;
    if (!body->generic_source) {
        /* A host generator: the embedder passes exactly its parameters (an invocation of another
         * count is refused), so its arguments are their values as passed, before any default; a rest
         * parameter's array is empty (ta_tree_rest_array), so they are the ones before it. */
        uint32_t count = source->rest_parameter ? source->rest_parameter - 1u : source->parameter_count;
        ta_ir_children none = {0};
        list = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY,
            .arguments = none});
        for (uint32_t index = 0; index < count; ++index) {
            uint32_t value = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index,
                .type = body->function->parameter_types[index]}), 0);
            list = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND,
                .type = TA_ARRAY, .arguments = {(uint32_t[]){list, value}, 2}});
        }
    } else list = ta_tree_rest_array(lowering, 0, prologue);
    uint32_t slot = ta_tree_frame_slot(lowering, TA_DYNAMIC);
    if (list == 0 || slot == UINT32_MAX) return false;
    ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC,
        .value = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARGUMENTS_FROM_ARRAY,
            .type = TA_DYNAMIC, .arguments = {&list, 1}})}));
    lowering->arguments = slot + 1;
    return !ir->failed;
}


/* A guest's call of a generator (its generic entry) returns the generator object at
 * generator_start (27.5.3.1), after its parameters are bound; next resumes the body after it. The
 * frame keeps three locals in a row: the generator's handle, a value and a resume kind
 * (body->generator is the handle's slot, one-based). */
static bool ta_tree_generator_start(ta_tree_lowering *lowering, uint32_t *prologue)
{
    ta_body *body = lowering->body;
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    body->generator = 0;
    if (!source->generator || !body->generic_source) return true;
    uint32_t self = ta_tree_frame_slot(lowering, TA_BOOLEAN);
    if (self == UINT32_MAX || ta_tree_frame_slot(lowering, TA_DYNAMIC) != self + 1 ||
        ta_tree_frame_slot(lowering, TA_BOOLEAN) != self + 2) return false;
    body->generator = self + 1;
    ta_ir *ir = &lowering->ir;
    uint32_t callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = body->program->arity + 1, .type = TA_DYNAMIC});
    /* An async function's start (27.7.5.1) makes the generator record and returns the promise to
     * its caller; the driver runs the rest of the body. */
    uint32_t start = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){
        .intrinsic = source->async && !source->async_generator ? TA_INTRINSIC_ASYNC_START : TA_INTRINSIC_GENERATOR_START,
        .type = TA_BOOLEAN, .arguments = {&callee, 1}});
    ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = self, .variable = TA_BOOLEAN,
        .value = start}));
    return !ir->failed;
}

uint32_t ta_tree_generator_result(ta_tree_lowering *lowering, uint32_t value)
{
    uint32_t generator = lowering->body->generator;
    if (generator == 0 || value == 0) return value;
    ta_ir *ir = &lowering->ir;
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = generator - 1, .type = TA_BOOLEAN}),
                             ta_ir_box(ir, value, 0)};
    return ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_RETURN,
        .type = TA_DYNAMIC, .arguments = {arguments, 2}});
}

/* Whether a captured binding can be captured by value: a simple parameter (before parameter_zone)
 * that nothing assigns by name, in a function no direct eval sees, with no other binding of its
 * name in the function's scope (a var of it shares its slot). Its value then never changes, so a
 * cell made when a closure captures it holds what a cell made at entry would. */
static bool ta_tree_constant_capture(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->kind != TA_BIND_PARAMETER || entry->assigned || entry->pattern || entry->start >= lowering->parameter_zone ||
        lowering->function == TA_RESOLVE_NONE || resolved->functions[lowering->function].sees_eval) return false;
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    if (scope->function != lowering->function || scope->sees_eval) return false;
    for (uint32_t other = scope->first_binding; other != TA_RESOLVE_NONE; other = resolved->bindings[other].next)
        if (other != binding && ta_equal(resolved->bindings[other].name, entry->name)) return false;
    return true;
}

bool ta_tree_prologue(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t *prologue)
{
    ta_ir *ir = &lowering->ir;
    const ta_resolved_source *resolved = lowering->resolved;
    *prologue = 0;
    ta_body *body_of = lowering->body;
    uint32_t callee = body_of->program->arity + 1; /* A generic entry's own function object. */
    /* A class constructor called without new throws before anything else (lower-tree-class.c). */
    uint32_t check = ta_tree_class_prologue(lowering);
    if (check != 0) ta_tree_prologue_add(lowering, prologue, check);
    if (!ta_tree_overflow_take(lowering, prologue)) return false;
    /* A nested function's captures: the cells its closure holds, in its closure's order, each
     * bound to the declaration recorded when the closure was built. A callback entry variant
     * receives its captures as hidden cell-handle parameters after its declared parameters. */
    const ta_lexical *lexical = body_of->lexical;
    const ta_callback_specialization *callback_entry = body_of->function->specialization != NULL ?
        body_of->function->specialization->callback_entry : NULL;
    if (callback_entry != NULL) {
        if ((uint32_t)callback_entry->callback_parameters + callback_entry->capture_count > body_of->function->parameter_count)
            return false;
        for (uint32_t i = 0; i < callback_entry->capture_count; ++i)
            if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = callback_entry->captures[i].binding,
                .slot = (uint32_t)callback_entry->callback_parameters + i, .type = TA_DYNAMIC, .cell = true})) return false;
    }
    for (uint32_t i = 0; callback_entry == NULL && lexical && i < lexical->capture_count; ++i) {
        ta_bytes name = lexical->captures[i].name;
        uint32_t binding = lexical->captures[i].binding;
        uint32_t *frame_cell = binding != TA_RESOLVE_NONE || (!lexical->arrow && !lexical->eval_frame) ? NULL :
            ta_equal(name, ta_text("this")) ? &lowering->this_cell :
            ta_equal(name, ta_text("new.target")) ? &lowering->new_target_cell :
            ta_equal(name, ta_text("arguments")) ? &lowering->arguments_cell :
            ta_equal(name, ta_text("super.home")) ? &lowering->home_cell :
            ta_equal(name, ta_text("super.callee")) ? &lowering->callee_cell :
            ta_equal(name, ta_text("class.fields")) ? &lowering->instance_fields_cell : NULL;
        if (binding == TA_RESOLVE_NONE && !frame_cell) continue;
        /* An arrow's this or new.target: the cell ta_tree_class_this (lower-tree-class.c) or
         * ta_tree_new_target reads. */
        uint32_t slot = frame_cell ? ta_tree_frame_slot(lowering, TA_BOOLEAN) : ta_tree_add_local(lowering, binding, true);
        if (slot == UINT32_MAX) return false;
        if (frame_cell) *frame_cell = slot + 1;
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC}),
                                 ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)i, .type = TA_BOOLEAN})};
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN,
            .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CELL,
                .type = TA_BOOLEAN, .arguments = {arguments, 2}})}));
    }
    /* A function expression's own name is its function object (ECMA-262 15.2.5). A class that is a field's
     * value opens its initializer with the class's scope (resolve.c): its name is the class's. */
    uint32_t scope = resolved->functions[lowering->function].scope;
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        if (resolved->bindings[binding].kind != TA_BIND_SELF || resolved->scopes[scope].kind == TA_SCOPE_CLASS) continue;
        if (!body_of->generic_source || !ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = callee, .type = TA_DYNAMIC})) return false;
    }
    /* A captured parameter or name moves into a cell holding its value, read through it from here on;
     * a parameter in the parameters' dead zone, into an uninitialized cell (ta_tree_parameters). */
    lowering->parameter_zone = ta_tree_parameter_zone(lowering, body);
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        ta_tree_local *local = &lowering->locals[i];
        if (local->cell || !resolved->bindings[local->binding].captured) continue;
        if (ta_tree_constant_capture(lowering, local->binding)) {
            local->by_value = true;
            continue;
        }
        ta_function *function = lowering->body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot >= TA_MAX_LOCALS) return false;
        if (!ta_append_local_type(lowering->program->scratch, function, TA_BOOLEAN)) return false;
        bool dead = resolved->bindings[local->binding].kind == TA_BIND_PARAMETER &&
            resolved->bindings[local->binding].start >= lowering->parameter_zone;
        uint32_t argument = dead ? 0 : ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local->slot, .type = local->type});
        ta_tree_prologue_add(lowering, prologue, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot,
            .variable = TA_BOOLEAN, .value = ta_tree_cell_new(lowering, argument)}));
        *local = (ta_tree_local){.binding = local->binding, .slot = slot, .type = TA_DYNAMIC, .cell = true};
    }
    /* The captured names a default, a pattern or the rest binds: an uninitialized cell each, which a
     * closure in an earlier default may capture; binding them initializes it. */
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->kind != TA_BIND_PARAMETER || !entry->captured || entry->start < lowering->parameter_zone) continue;
        uint32_t statement = 0;
        if (!ta_tree_cell_declare(lowering, binding, &statement)) return false;
        if (statement != 0) ta_tree_prologue_add(lowering, prologue, statement);
    }
    /* An async function binds its parameters once started, so an abrupt initializer rejects its
     * promise (27.7.5.1, EvaluateAsyncFunctionBody); a generator, async or not, binds them before
     * it starts (27.6.3.2's FunctionDeclarationInstantiation comes first). */
    const ta_function *started = body_of->generic_source ? body_of->generic_source : body_of->function;
    bool start_first = started->async && !started->async_generator;
    if (start_first && !ta_tree_generator_start(lowering, prologue)) return false;
    if (!ta_tree_arguments_object(lowering, prologue)) return false;
    if (!ta_tree_parameters(lowering, body, prologue)) return false;
    if (!ta_tree_parameter_environment(lowering, prologue)) return false;
    /* A base constructor's parameter properties, once its parameters are bound (lower-tree-class.c). */
    uint32_t properties = ta_tree_parameter_properties(lowering);
    if (ir->failed) return false;
    if (properties != 0) ta_tree_prologue_add(lowering, prologue, properties);
    if (!start_first && !ta_tree_generator_start(lowering, prologue)) return false;
    /* The function scope's other captured bindings: a cell each before anything can capture it. */
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (!entry->captured || entry->kind == TA_BIND_PARAMETER || entry->kind == TA_BIND_SELF) continue;
        /* A name a pattern declares too (const { f } = o): binding it writes the cell (ta_tree_initialize). */
        if (entry->kind != TA_BIND_VAR && entry->kind != TA_BIND_LET && entry->kind != TA_BIND_CONST &&
            entry->kind != TA_BIND_CLASS && entry->kind != TA_BIND_FUNCTION) return false;
        uint32_t again;
        if (!ta_tree_redeclare(lowering, binding, &again)) return false;
        if (again != UINT32_MAX) continue;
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

/* A yield of a host generator inside a try block or a catch clause: the host may resume it with a
 * return or a throw, which runs the finally blocks and catch clauses around it. */
static bool ta_tree_guarded(const ta_tree_lowering *lowering)
{
    for (uint32_t frame = 0; frame + 1 < lowering->frame_count; ++frame)
        if ((*ta_tree_frame_at(lowering, frame)).symbol == TA_GRAMMAR_try_statement &&
            (*ta_tree_frame_at(lowering, frame + 1)).symbol != TA_GRAMMAR_finally_clause) return true;
    return false;
}

static uint32_t ta_tree_resume_kind(ta_tree_lowering *lowering)
{
    return ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_RESUME_KIND, .type = TA_BOOLEAN});
}

/* What a resume other than next does where the yield is (27.5.3.7): a throw throws its value; a
 * return returns it, through the finally blocks around (ta_tree_returning). value reads the
 * value each time. */
static uint32_t ta_tree_resumed(ta_tree_lowering *lowering, const ta_ir_local_get_fields *value, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    /* A host generator's return resume carries any value the host sends: a result typed narrower is
     * lowered again with a dynamic one, as a return of a tagged value is. */
    const ta_function *function = lowering->body->function;
    if (lowering->body->generator == 0 && !ta_tree_result_contract(lowering) &&
        function->result_type != TA_DYNAMIC && function->result_type != TA_VOID)
        return ta_tree_widen_result(lowering), 0;
    uint32_t thrown = ta_ir_box(ir, ta_ir_local_get(ir, *value), site);
    lowering->program->exception_tag = true;
    uint32_t is_throw = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_resume_kind(lowering), .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_TINYSCRIPT_THROW, .type = TA_BOOLEAN})});
    uint32_t throw = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .site = site, .values = {&thrown, 1}});
    uint32_t returned = ta_tree_returning(lowering, ta_ir_local_get(ir, *value), site);
    if (returned == 0) return 0;
    uint32_t inner = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = is_throw,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&throw, 1}})});
    uint32_t arm[2] = {inner, returned};
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_resume_kind(lowering),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {arm, 2}})});
}

uint32_t ta_tree_await(ta_tree_lowering *lowering, uint32_t operand, uint32_t site)
{
    ta_body *body = lowering->body;
    if (body->generator == 0 || operand == 0) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t self = body->generator - 1;
    ta_ir_local_get_fields value = {.local = self + 1, .type = TA_DYNAMIC};
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = self, .type = TA_BOOLEAN}), ta_ir_box(ir, operand, site)};
    uint32_t yielded = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {arguments, 2}});
    /* The driver resumes an await with next (fulfilled) or throw (rejected), never with return. */
    lowering->program->exception_tag = true;
    uint32_t thrown = ta_ir_local_get(ir, value);
    uint32_t throw = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .site = site, .values = {&thrown, 1}});
    uint32_t is_throw = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_resume_kind(lowering), .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_TINYSCRIPT_THROW, .type = TA_BOOLEAN})});
    uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value.local, .variable = TA_DYNAMIC, .value = yielded}),
                         ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = is_throw,
                             .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&throw, 1}})}),
                         ta_ir_local_get(ir, value)};
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}});
}

/* yield* delegates (15.5.5): frame->state[0] is 1 when the yield has its star. */
static bool ta_tree_yield_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* yield is a YieldExpression only in a generator's own body; anywhere else in strict code it
     * is a reserved word (13.1.1): a function that is not a generator, an arrow, a field or a static
     * block in one, the top level. */
    const ta_function *source = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
    const ta_lexical *lexical = lowering->body->lexical;
    if (lowering->function == TA_RESOLVE_NONE || !source->generator || (source->async && !source->async_generator) ||
        (lexical != NULL && (lexical->arrow || lexical->initializer || lexical->static_block)))
        return ta_tree_early_error(lowering, &frame->node, "yield is a reserved word outside a generator");
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    frame->state[0] = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_ASTERISK) frame->state[0] = 1;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* The locals of a yield*: the inner iterator, its next method, the method a resume calls, the
 * value sent to it, its result and how the outer generator resumed. */
typedef struct {
    uint32_t iterator, next, method, received, inner, kind, site;
} ta_tree_delegation;

static uint32_t ta_tree_slot_get(ta_ir *ir, uint32_t slot, uint8_t type)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = type});
}

static uint32_t ta_tree_slot_set(ta_ir *ir, uint32_t slot, uint32_t value)
{
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = ir->nodes[value].type, .value = value});
}

static uint32_t ta_tree_require_object(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    return ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REQUIRE_OBJECT,
        .type = TA_DYNAMIC, .site = site, .arguments = {&value, 1}});
}

/* The inner iterator's method named by text, read into the delegation's method local. */
static uint32_t ta_tree_delegate_method(ta_tree_lowering *lowering, const ta_tree_delegation *delegation, const char *name)
{
    ta_ir *ir = &lowering->ir;
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body},
            (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text(name)}}, &offset))
        return 0;
    uint32_t arguments[2] = {ta_tree_slot_get(ir, delegation->iterator, TA_DYNAMIC),
        ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}), delegation->site)};
    return ta_tree_slot_set(ir, delegation->method, ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC, .site = delegation->site, .arguments = {arguments, 2}}));
}

/* inner = method.call(iterator, received) */
static uint32_t ta_tree_delegate_call(ta_tree_lowering *lowering, const ta_tree_delegation *delegation, uint32_t method)
{
    ta_ir *ir = &lowering->ir;
    return ta_tree_slot_set(ir, delegation->inner, ta_ir_dispatch_one(ir, (ta_ir_dispatch_one_parameters){ .receiver = delegation->iterator, .method = method, .argument = delegation->received, .type = TA_DYNAMIC, .site = delegation->site }));
}

static uint32_t ta_tree_delegate_if(ta_ir *ir, uint32_t condition, ta_ir_children consequent)
{
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = consequent})});
}

static uint32_t ta_tree_delegate_kind(ta_ir *ir, const ta_tree_delegation *delegation, int32_t kind)
{
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_slot_get(ir, delegation->kind, TA_BOOLEAN),
        .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = kind, .type = TA_BOOLEAN})});
}

/* A resume of the outer generator by throw or return calls the inner iterator's method of that
 * name. Without one, a throw closes the iterator and throws a TypeError (15.5.5 7.b.iii), and a
 * return returns the value sent (7.c.iii). */
static uint32_t ta_tree_delegate_abrupt(ta_tree_lowering *lowering, const ta_tree_delegation *delegation, bool thrown)
{
    ta_ir *ir = &lowering->ir;
    uint32_t read = ta_tree_delegate_method(lowering, delegation, thrown ? "throw" : "return");
    uint32_t missing = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = delegation->method, .site = delegation->site});
    uint32_t absent;
    if (thrown) {
        uint32_t close = ta_tree_delegate_method(lowering, delegation, "return");
        uint32_t has = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
            .operand = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = delegation->method, .site = delegation->site})});
        uint32_t closed = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_require_object(lowering,
            ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){ .receiver = delegation->iterator, .method = delegation->method, .site = delegation->site }), delegation->site)});
        /* RequireObjectCoercible's TypeError for the missing method: undefined is no object. */
        uint32_t undefined = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        uint32_t failed = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_require_object(lowering, undefined, delegation->site)});
        absent = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){close,
            ta_tree_delegate_if(ir, has, (ta_ir_children){&closed, 1}), failed}, 3}});
    } else
        absent = ta_tree_returning(lowering, ta_tree_slot_get(ir, delegation->received, TA_DYNAMIC), delegation->site);
    if (read == 0 || absent == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){read,
        ta_tree_delegate_if(ir, missing, (ta_ir_children){&absent, 1}),
        ta_tree_delegate_call(lowering, delegation, delegation->method)}, 3}});
}

/* yield* operand (15.5.5): the inner iterator's results go to the outer next's caller as they are
 * (generator_delegate), or their values to the host, and each resume is sent on to it, until a
 * result is done; its value is the yield*'s, or the generator's on a return. */
static uint32_t ta_tree_delegate(ta_tree_lowering *lowering, uint32_t operand, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_delegation delegation = {.site = site};
    uint32_t *slots[5] = {&delegation.iterator, &delegation.next, &delegation.method, &delegation.received, &delegation.inner};
    for (uint32_t index = 0; index < 5; ++index)
        if ((*slots[index] = ta_tree_take_temporary(lowering, TA_DYNAMIC)) == UINT32_MAX) return 0;
    if ((delegation.kind = ta_tree_take_temporary(lowering, TA_BOOLEAN)) == UINT32_MAX) return 0;
    /* GetIterator(operand, sync) (7.4.3): its @@iterator called, the result an object, its next read. */
    uint32_t opening[] = {
        ta_tree_slot_set(ir, delegation.iterator, ta_ir_box(ir, operand, site)),
        ta_tree_slot_set(ir, delegation.method, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){
            .receiver = delegation.iterator, .kind = TA_SYMBOL, .key = TA_WELL_KNOWN_ITERATOR, .site = site})),
        ta_tree_slot_set(ir, delegation.iterator, ta_tree_require_object(lowering, ta_ir_dispatch_none(ir,
            (ta_ir_dispatch_none_parameters){ .receiver = delegation.iterator, .method = delegation.method, .site = site }), site)),
        ta_tree_slot_set(ir, delegation.next, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){
            .receiver = delegation.iterator, .kind = TA_STRING, .key = TA_FIELD_NEXT, .site = site})),
        ta_tree_slot_set(ir, delegation.received, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID),
            .type = TA_DYNAMIC})),
        ta_tree_slot_set(ir, delegation.kind, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_TINYSCRIPT_NEXT,
            .type = TA_BOOLEAN})),
    };
    uint32_t exit = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID, .site = site});
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID, .site = site});
    uint32_t thrown = ta_tree_delegate_abrupt(lowering, &delegation, true);
    uint32_t returned = ta_tree_delegate_abrupt(lowering, &delegation, false);
    if (thrown == 0 || returned == 0) return 0;
    uint32_t sent = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_delegate_kind(ir, &delegation, TA_TINYSCRIPT_THROW),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&thrown, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
            .condition = ta_tree_delegate_kind(ir, &delegation, TA_TINYSCRIPT_RETURN),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&returned, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){
                ta_tree_delegate_call(lowering, &delegation, delegation.next)}, 1}})})}, 1}})});
    /* A done result ends the yield*: its value is the yield*'s, or returns on a return (7.c.viii). */
    uint32_t returning = ta_tree_returning(lowering, ta_tree_slot_get(ir, delegation.received, TA_DYNAMIC), site);
    if (returning == 0) return 0;
    uint32_t done = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TRUTH,
        .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){
            .receiver = delegation.inner, .kind = TA_STRING, .key = TA_FIELD_DONE, .site = site})}, 1}});
    uint32_t finished[] = {
        ta_tree_slot_set(ir, delegation.received, ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){
            .receiver = delegation.inner, .kind = TA_STRING, .key = TA_FIELD_VALUE, .site = site})),
        ta_tree_delegate_if(ir, ta_tree_delegate_kind(ir, &delegation, TA_TINYSCRIPT_RETURN), (ta_ir_children){&returning, 1}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = exit, .site = site})};
    /* A guest's generator object gives next's caller the inner result as it is; a host generator
     * yields its value to the host through a guarded yield, which comes back here on the host's
     * return or throw too, so they reach the inner iterator. */
    uint32_t handed;
    if (lowering->body->generator != 0) {
        uint32_t delegated[2] = {ta_tree_slot_get(ir, lowering->body->generator - 1, TA_BOOLEAN),
                                 ta_tree_slot_get(ir, delegation.inner, TA_DYNAMIC)};
        handed = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_GENERATOR_DELEGATE, .type = TA_DYNAMIC, .site = site, .arguments = {delegated, 2}});
    } else {
        uint32_t value = ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){
            .receiver = delegation.inner, .kind = TA_STRING, .key = TA_FIELD_VALUE, .site = site});
        handed = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_YIELD_GUARDED_VALUE,
            .type = TA_DYNAMIC, .site = site, .arguments = {&value, 1}});
    }
    uint32_t steps[] = {
        sent,
        ta_tree_slot_set(ir, delegation.inner, ta_tree_require_object(lowering, ta_tree_slot_get(ir, delegation.inner, TA_DYNAMIC), site)),
        ta_tree_delegate_if(ir, done, (ta_ir_children){finished, 3}),
        ta_tree_slot_set(ir, delegation.received, handed),
        ta_tree_slot_set(ir, delegation.kind, ta_tree_resume_kind(lowering)),
        ta_ir_br(ir, (ta_ir_br_fields){.label = loop, .site = site})};
    for (uint32_t index = 0; index < 6; ++index) ta_ir_attach(ir, loop, steps[index]);
    ta_ir_attach(ir, exit, loop);
    uint32_t sequence[8];
    for (uint32_t index = 0; index < 6; ++index) sequence[index] = opening[index];
    sequence[6] = exit;
    sequence[7] = ta_tree_slot_get(ir, delegation.received, TA_DYNAMIC);
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site, .body = {sequence, 8}});
}

/* yield value. In a generator's generic entry (a guest's generator object), generator_yield
 * suspends the frame and gives next's caller the value; it resumes with what next, return or
 * throw sent (27.5.3.7). In the body the embedder calls (a host generator), the yield parks the
 * invocation, and the host resumes it with any value; its return or throw ends the invocation,
 * unless the yield is guarded by a try: then they act where the yield is. */
static bool ta_tree_yield(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_body *body = lowering->body;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count > 1) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t operand = values.count ? values.nodes[0] :
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (operand == 0) return false;
    const ta_function *yielding = body->generic_source ? body->generic_source : body->function;
    if (body->generator && yielding->async_generator) {
        /* An async generator's yield (27.6.3.8) gives its driver [value], or [value, true] for
         * yield*, told apart from an await's operand: the driver awaits the value (or delegates to
         * the operand's async iterator), settles the request's promise and resumes the body with
         * the next request, a return's value awaited first. */
        ta_ir_children none = {0};
        uint32_t list = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW,
            .type = TA_ARRAY, .site = site, .arguments = none});
        list = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY,
            .site = site, .arguments = {(uint32_t[]){list, ta_ir_box(ir, operand, site)}, 2}});
        if (frame->state[0])
            list = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY,
                .site = site, .arguments = {(uint32_t[]){list, ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1,
                    .type = TA_BOOLEAN}), site)}, 2}});
        uint32_t self = body->generator - 1;
        ta_ir_local_get_fields value = {.local = self + 1, .type = TA_DYNAMIC};
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = self, .type = TA_BOOLEAN}), ta_ir_box(ir, list, site)};
        uint32_t yielded = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_DELEGATE,
            .type = TA_DYNAMIC, .site = site, .arguments = {arguments, 2}});
        uint32_t resumed = ta_tree_resumed(lowering, &value, site);
        if (resumed == 0) return false;
        uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value.local, .variable = TA_DYNAMIC, .value = yielded}),
                             resumed, ta_ir_local_get(ir, value)};
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}}));
    }
    if (body->generator && frame->state[0]) {
        uint32_t delegated = ta_tree_delegate(lowering, operand, site);
        return delegated != 0 && ta_tree_push(lowering, delegated);
    }
    if (frame->state[0]) { /* yield* in a host generator. */
        const ta_function *host = body->generic_source ? body->generic_source : body->function;
        if (!host->generator || host->async || body->generic_source) return false;
        uint32_t delegated = ta_tree_delegate(lowering, operand, site);
        return delegated != 0 && ta_tree_push(lowering, delegated);
    }
    if (body->generator) {
        uint32_t self = body->generator - 1;
        ta_ir_local_get_fields value = {.local = self + 1, .type = TA_DYNAMIC};
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = self, .type = TA_BOOLEAN}), ta_ir_box(ir, operand, site)};
        uint32_t yielded = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
            .type = TA_DYNAMIC, .site = site, .arguments = {arguments, 2}});
        uint32_t resumed = ta_tree_resumed(lowering, &value, site);
        if (resumed == 0) return false;
        uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value.local, .variable = TA_DYNAMIC, .value = yielded}),
                             resumed, ta_ir_local_get(ir, value)};
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}}));
    }
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    if (!source->generator || source->async || body->generic_source) return false;
    bool tagged = ir->nodes[operand].type != TA_NUMBER;
    if (tagged) operand = ta_ir_box(ir, operand, site);
    if (!ta_tree_guarded(lowering))
        return ta_tree_push(lowering, ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){
            .intrinsic = tagged ? TA_INTRINSIC_YIELD_VALUE : TA_INTRINSIC_YIELD_NUMBER, .type = TA_DYNAMIC, .site = site,
            .arguments = {&operand, 1}}));
    uint32_t slot = ta_tree_frame_slot(lowering, TA_DYNAMIC);
    if (slot == UINT32_MAX) return false;
    ta_ir_local_get_fields value = {.local = slot, .type = TA_DYNAMIC};
    uint32_t yielded = ta_tree_intrinsic(lowering, &(ta_ir_call_intrinsic_fields){
        .intrinsic = tagged ? TA_INTRINSIC_YIELD_GUARDED_VALUE : TA_INTRINSIC_YIELD_GUARDED, .type = TA_DYNAMIC, .site = site,
        .arguments = {&operand, 1}});
    uint32_t resumed = ta_tree_resumed(lowering, &value, site);
    if (resumed == 0) return false;
    uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = yielded}),
                         resumed, ta_ir_local_get(ir, value)};
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}}));
}

/* The own body of a function that names arguments, which a call by its name runs (the embedder's,
 * or a direct call): a call of its generic entry through the dispatch driver, whose lanes the
 * arguments object is made from (ta_tree_arguments_object). */
uint32_t ta_tree_dispatch_entry(ta_tree_lowering *lowering)
{
    ta_program *program = lowering->program;
    ta_body *body = lowering->body;
    const ta_function *function = body->function;
    uint32_t arity = program->arity;
    if (function->parameter_count > arity || arity + 3 > TA_MAX_OPERANDS ||
        !ta_address_definition(body, body->owner)) return 0;
    body->function->wrapper = true;
    ta_ir *ir = &lowering->ir;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    arguments[0] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    arguments[1] = ta_ir_box(ir, ta_tree_definition_function(lowering, body->owner, 0), 0);
    for (uint32_t index = 0; index < function->parameter_count; ++index)
        arguments[2 + index] = ta_ir_box(ir,
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index, .type = function->parameter_types[index]}), 0);
    uint32_t result = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .arguments = {arguments, function->parameter_count + 2}});
    if ((function->result_contract || function->result_optional) && !function->async) {
        result = ta_tree_assert_result(lowering, result);
        if (result == 0) return 0;
    }
    uint32_t returned = ta_ir_return(ir, (ta_ir_return_fields){.value = result});
    ir->result = function->result_type;
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {&returned, 1}});
}

/* new.target as an expression, and import.meta (ta_tree_import_meta). */
static bool ta_tree_meta_property(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_kw_import) {
        /* Code compiled at run time is a function body or eval code, never a module's (20.2.1.1.1,
         * 19.2.1.1): import.meta there is an early error. */
        if (lowering->compilation->wrapped.body_close)
            return ta_tree_early_error(lowering, &frame->node, "import.meta outside a module");
        frame->visit = TA_TREE_NONE;
        return ta_tree_push(lowering, ta_tree_import_meta(lowering, ta_tree_site(lowering, &frame->node)));
    }
    if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_kw_new) return false;
    /* Eval code is global code: new.target there, or in an arrow of it, is an early error (19.2.1.1),
     * unless the code is a direct eval's in a function, whose new.target it reads (ta_tree_new_target). */
    if (ta_tree_eval_code(lowering, true) &&
        !(lowering->compilation->wrapped.direct && lowering->compilation->wrapped.frame_records[TA_EVAL_FRAME_NEW_TARGET]))
        return ta_tree_early_error(lowering, &frame->node, "new.target outside a function");
    uint32_t value = ta_tree_new_target(lowering);
    /* 0 only for an arrow outside every function, whose new.target the resolve pass refuses first. */
    if (value == 0) return ta_tree_early_error(lowering, &frame->node, "new.target outside a function");
    frame->visit = TA_TREE_NONE;
    return ta_tree_push(lowering, value);
}

static const ta_tree_case ta_tree_function_rows[] = {
    {TA_GRAMMAR_function_declaration, TA_TREE_OPAQUE, ta_tree_nested_declaration, NULL},
    {TA_GRAMMAR_formal_parameters, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_formal_parameter, TA_TREE_WALKED, NULL, NULL},
    /* A parameter property's modifiers: the constructor assigns the property (lower-tree-class.c). */
    {TA_GRAMMAR_accessibility_modifier, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_readonly, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_override, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_kw_function, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_async, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_type_arguments, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_return_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
    /* TypeScript's type parameters (f<T>(x: T)) erase. */
    {TA_GRAMMAR_type_parameters, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_function_expression, TA_TREE_OPAQUE, ta_tree_closure, NULL},
    {TA_GRAMMAR_arrow_function, TA_TREE_OPAQUE, ta_tree_closure, NULL},
    {TA_GRAMMAR_arrow_body, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_yield_expression, TA_TREE_WALKED, ta_tree_yield_enter, ta_tree_yield},
    {TA_GRAMMAR_kw_yield, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_meta_property, TA_TREE_WALKED, ta_tree_meta_property, NULL},
    {TA_GRAMMAR_kw_target, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_function_cases = {ta_tree_function_rows, sizeof ta_tree_function_rows / sizeof ta_tree_function_rows[0]};

uint32_t ta_tree_definition_function(ta_tree_lowering *lowering, uint32_t definition, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    int32_t slot = (int32_t)(TA_FIRST_GUEST_SLOT + definition);
    if (!lowering->program->linked)
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_FUNCTION});
    uint32_t arguments[2] = {ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_BOOLEAN}), ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
        .site = site, .arguments = {arguments, 2}});
}

static bool ta_tree_next_sibling_token(const ta_syntax *syntax, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    do if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    while (ta_trivia_symbol(ta_symbol(syntax, cursor)));
    return true;
}

static bool ta_tree_dot_name(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail, const char *method)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)tail) != TA_GRAMMAR_call_tail) return false;
    tinyparse_tree_cursor_storage part = *tail;
    if (!ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&part) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) != TA_GRAMMAR_TOKEN_DOT) return false;
    if (!ta_tree_next_sibling_token(lowering->syntax, &part) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) != TA_GRAMMAR_identifier_name ||
        !ta_equal(ta_tree_text(lowering, &part), ta_text(method))) return false;
    return !ta_tree_next_sibling_token(lowering->syntax, &part);
}

static bool ta_tree_sole_argument(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *tail, tinyparse_tree_cursor_storage *argument)
{
    if (ta_symbol(syntax, (const tinyparse_tree_cursor *)tail) != TA_GRAMMAR_call_tail) return false;
    tinyparse_tree_cursor_storage args = *tail;
    if (!ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&args) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&args) != TA_GRAMMAR_arguments ||
        ta_tree_next_sibling_token(syntax, &args)) return false;
    tinyparse_tree_cursor_storage part = *tail;
    if (!ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&part) ||
        !ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&part) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&part) != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS) return false;
    if (!ta_tree_next_sibling_token(syntax, &part)) return false;
    *argument = part;
    return ta_tree_next_sibling_token(syntax, &part) &&
        ta_symbol(syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
        !ta_tree_next_sibling_token(syntax, &part);
}

/* console.log(args.join(separator)) in the main the embedder calls with its command line (main(args:
 * string[])): args is no value of the program but the host's arguments, which log_arguments
 * writes joined by the separator, a string literal kept in the image's data. 0 for another call. */
uint32_t ta_tree_arguments_log(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_body *body = lowering->body;
    if (!body->function->arguments_main || body->generic_source) return 0;
    const ta_syntax *syntax = lowering->syntax;
    tinyparse_tree_cursor_storage parent = *node;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&parent) != TA_GRAMMAR_expression_statement) return 0;
    tinyparse_tree_cursor_storage head = *node, tail1, tail2, inner;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        !ta_equal(ta_tree_text(lowering, &head), ta_text("console")) ||
        ta_tree_resolve(lowering, &head).kind != TA_TREE_NAME_NONE) return 0;
    tail1 = head;
    if (!ta_tree_next_sibling_token(syntax, &tail1) || !ta_tree_dot_name(lowering, &tail1, "log")) return 0;
    tail2 = tail1;
    if (!ta_tree_next_sibling_token(syntax, &tail2) || !ta_tree_sole_argument(syntax, &tail2, &inner) ||
        ta_tree_next_sibling_token(syntax, &tail2)) return 0;
    if (ta_symbol(syntax, (tinyparse_tree_cursor *)&inner) != TA_GRAMMAR_member_or_call) return 0;
    tinyparse_tree_cursor_storage arg_head = inner, inner_tail1, inner_tail2, sep;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &arg_head) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&arg_head) != TA_GRAMMAR_identifier ||
        !ta_equal(ta_tree_text(lowering, &arg_head), body->function->parameters[0]) ||
        ta_tree_resolve(lowering, &arg_head).kind != TA_TREE_NAME_NONE) return 0;
    inner_tail1 = arg_head;
    if (!ta_tree_next_sibling_token(syntax, &inner_tail1) || !ta_tree_dot_name(lowering, &inner_tail1, "join")) return 0;
    inner_tail2 = inner_tail1;
    if (!ta_tree_next_sibling_token(syntax, &inner_tail2) || !ta_tree_sole_argument(syntax, &inner_tail2, &sep) ||
        ta_tree_next_sibling_token(syntax, &inner_tail2) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&sep) != TA_GRAMMAR_string) return 0;
    ta_bytes literal = ta_tree_text(lowering, &sep);
    /* The separator's UTF-8 in the data (the scratch arena holds its UTF-16 units meanwhile). */
    ta_program *program = lowering->program;
    ta_arena *scratch = program->scratch;
    size_t used = scratch->used, offset = program->data.length;
    ta_buffer units = {ta_allocate(scratch, literal.length * 2, 1), literal.length * 2, 0};
    bool stored = units.data != NULL && ta_string_decode(literal, &units) &&
        ta_string_utf8((ta_bytes){units.data, units.length}, &program->data);
    scratch->used = used;
    if (!stored) return 0;
    program->export_memory = true;
    ta_ir *ir = &lowering->ir;
    uint32_t arguments[2] = {ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_BOOLEAN}),
                             ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(program->data.length - offset), .type = TA_BOOLEAN})};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_LOG_ARGUMENTS, .type = TA_VOID,
        .site = ta_tree_site(lowering, node), .arguments = {arguments, 2}});
}
