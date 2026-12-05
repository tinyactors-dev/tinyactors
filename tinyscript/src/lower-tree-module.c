/* A module's top level lowered from its tree (lower-tree.h): its statements and its bindings'
 * initializers, in source order, into the function that runs the module steps (the start, or the
 * async body a top-level await runs them in; ta_compile_initializers in compiler.c writes what
 * comes around them). One lowering per module: the program node's children are walked with the
 * case table, as a function's body is, and their IR emitted into the steps' function.
 *
 * A module binding (a top-level let, const, var or class, or the binding "default" of export
 * default) is a global (ta_module_binding): read with global.get after the check that it is
 * initialized when it has a flag, written with global.set. A declaration marks it initialized; an
 * assignment checks first. Its bindings are not frame locals: the resolve pass's module scope is
 * the steps' function's scope, so ta_pattern_bind_name and ta_tree_writable ask here first.
 *
 * What the top level holds that is not a step: imports, function declarations (each a definition
 * of the program), TypeScript's erased declarations, and the export forms that only name. */
#include "lower-tree.h"

/* The walk's stacks, as a function's (lower-tree.c). */
enum { TA_MODULE_FRAMES = 256, TA_MODULE_VALUES = 1024 };

/* The module binding of the resolve pass's binding, or NULL. */
static const ta_module_binding *ta_tree_module_own(const ta_tree_lowering *lowering, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE) return NULL;
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE || entry->kind == TA_BIND_FUNCTION ||
        entry->kind == TA_BIND_IMPORT) return NULL;
    return ta_own_binding(lowering->program, lowering->reader->source_index, entry->name);
}

bool ta_tree_module_binding(const ta_tree_lowering *lowering, uint32_t binding)
{
    return ta_tree_module_own(lowering, binding) != NULL;
}

ta_tree_name ta_tree_module_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    if (reference == TA_RESOLVE_NONE) return (ta_tree_name){0};
    uint32_t binding = resolved->references[reference].binding;
    const ta_module_binding *module = ta_tree_module_own(lowering, binding);
    if (module == NULL) return (ta_tree_name){0};
    return (ta_tree_name){TA_TREE_NAME_MODULE, module->type, binding};
}

/* The check that a binding with a flag is initialized (a ReferenceError in its dead zone). */
static uint32_t ta_tree_module_check(ta_ir *ir, const ta_module_binding *module, uint32_t site)
{
    uint32_t flag = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = module->flag - 1, .type = TA_BOOLEAN});
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_MODULE_INITIALIZED,
        .type = TA_VOID, .site = site, .arguments = {&flag, 1}});
}

uint32_t ta_tree_module_value(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    const ta_module_binding *module = ta_tree_module_own(lowering, name->index);
    if (module == NULL) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t read = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = module->index, .type = module->type});
    if (!module->flag) return read;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = module->type, .body = {(uint32_t[]){
        ta_tree_module_check(ir, module, 0), read}, 2}});
}

/* value written to the module binding: a statement; 0 when the global cannot hold it. */
typedef struct {
    const ta_module_binding *module;
    uint32_t value, site;
    bool initialize;
} ta_tree_global_store;

static uint32_t ta_tree_module_set(ta_tree_lowering *lowering, const ta_tree_global_store *store)
{
    ta_ir *ir = &lowering->ir;
    const ta_module_binding *module = store->module;
    if (store->value == 0) return 0;
    uint8_t type = ir->nodes[store->value].type;
    if (type == TA_VOID || type == TA_IR_NEVER || (module->type != TA_DYNAMIC && type != module->type)) return 0;
    uint32_t set = ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = module->index, .variable = module->type,
        .site = store->site, .value = store->value});
    if (!module->flag) return set;
    if (!store->initialize)
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
            ta_tree_module_check(ir, module, store->site), set}, 2}});
    uint32_t mark = ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = module->flag - 1, .variable = TA_BOOLEAN,
        .value = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){set, mark}, 2}});
}

uint32_t ta_tree_module_write(ta_tree_lowering *lowering, const ta_tree_module_store *store)
{
    const ta_module_binding *module = ta_tree_module_own(lowering, store->binding);
    if (module == NULL) return 0;
    return ta_tree_module_set(lowering, &(ta_tree_global_store){module, store->value, store->site, store->initialize});
}

/* What a top-level node is to the module steps. */
typedef enum { TA_MODULE_SKIP, TA_MODULE_LOWER, TA_MODULE_DEFAULT, TA_MODULE_EXPORT, TA_MODULE_REFUSE } ta_module_role;

static ta_module_role ta_module_role_of(ta_grammar_symbol symbol)
{
    switch (symbol) {
    /* Not steps: imports, the program's own definitions, erased declarations, layout. */
    case TA_GRAMMAR_import_statement: case TA_GRAMMAR_function_declaration: case TA_GRAMMAR_function_signature:
    case TA_GRAMMAR_interface_declaration: case TA_GRAMMAR_type_alias_declaration: case TA_GRAMMAR_ambient_declaration:
    case TA_GRAMMAR_hash_bang: case TA_GRAMMAR_line_comment: case TA_GRAMMAR_block_comment: case TA_GRAMMAR_Space:
    case TA_GRAMMAR_kw_export: case TA_GRAMMAR_kw_default: case TA_GRAMMAR_kw_from: case TA_GRAMMAR_kw_type:
    case TA_GRAMMAR_export_clause: case TA_GRAMMAR_TOKEN_ASTERISK: case TA_GRAMMAR_string: case TA_GRAMMAR_semi:
    case TA_GRAMMAR_kw_as: case TA_GRAMMAR_identifier:
        return TA_MODULE_SKIP;
    case TA_GRAMMAR_export_statement:
        return TA_MODULE_EXPORT;
    case TA_GRAMMAR_TOKEN_EQUALS: /* export = value: CommonJS's, which a module has not. */
        return TA_MODULE_REFUSE;
    default:
        return TA_MODULE_LOWER;
    }
}

/* One lowering of the module's top level at program into the body; false refuses. */
typedef struct {
    ta_tree_lowering *lowering;
    uint32_t root; /* The sequence the steps go into. */
} ta_module_walk;

/* Lowers the node and adds the statement it leaves to the steps. */
static bool ta_module_statement(ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    tinyparse_tree_cursor_storage uncovered = *node;
    if (!ta_tree_covered(lowering->syntax, lowering->cases, &uncovered)) {
        lowering->refused = uncovered;
        lowering->has_refused = true;
        return false;
    }
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, node)) return false;
    for (uint32_t i = height; i < lowering->value_count; ++i) ta_ir_attach(&lowering->ir, walk->root, lowering->values[i]);
    lowering->value_count = height;
    return true;
}

/* export default's expression: its value is the binding "default"'s (ta_default_export). */
static bool ta_module_default(ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    const ta_reader *reader = lowering->reader;
    const ta_module_binding *module = ta_own_binding(lowering->program, reader->source_index, ta_text("default"));
    /* A named function or class is a declaration, not the binding's value. */
    if (module == NULL || reader->source->tokens[module->begin].offset !=
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node)) return ta_module_statement(walk, node);
    tinyparse_tree_cursor_storage uncovered = *node;
    if (!ta_tree_covered(lowering->syntax, lowering->cases, &uncovered)) {
        lowering->refused = uncovered;
        lowering->has_refused = true;
        return false;
    }
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, node) || lowering->value_count != height + 1) return false;
    uint32_t value = lowering->values[--lowering->value_count];
    uint32_t site = ta_tree_site(lowering, node);
    if (lowering->ir.nodes[value].type != TA_DYNAMIC) value = ta_ir_box(&lowering->ir, value, site);
    uint32_t set = ta_tree_module_set(lowering, &(ta_tree_global_store){module, value, site, true});
    if (set == 0) return false;
    ta_ir_attach(&lowering->ir, walk->root, set);
    return true;
}

/* An export statement: its declaration lowered, export default's value stored, the rest named only. */
static bool ta_module_export(ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool deflt = false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_default) deflt = true;
        ta_module_role role = ta_module_role_of(symbol);
        if (role == TA_MODULE_SKIP) continue;
        if (role != TA_MODULE_LOWER) return ta_tree_unsupported(lowering, &child, "export = is CommonJS's, not a module's");
        if (!(deflt ? ta_module_default(walk, &child) : ta_module_statement(walk, &child))) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

static uint32_t ta_module_build(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *program)
{
    ta_ir *ir = &lowering->ir;
    ta_module_walk walk = {lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID})};
    ir->result = TA_VOID;
    tinyparse_tree_cursor_storage child = *program;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return walk.root;
    do {
        ta_module_role role = ta_module_role_of(ta_symbol(lowering->syntax, cursor));
        bool lowered = role == TA_MODULE_SKIP ? true : role == TA_MODULE_EXPORT ? ta_module_export(&walk, &child) :
            role == TA_MODULE_LOWER ? ta_module_statement(&walk, &child) : false;
        if (!lowered) {
            if (!lowering->has_refused) {
                lowering->refused = child;
                lowering->has_refused = true;
            }
            return 0;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return walk.root;
}

/* One lowering into the body, its stacks and IR from the arena's top (ta_tree_attempt's shape). */
static bool ta_module_attempt(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *program)
{
    ta_body *body = lowering->body;
    ta_arena *arena = body->program->scratch;
    size_t top = arena->capacity;
    uint8_t *stacks = ta_grow_table(arena, (ta_bytes){0}, TA_MODULE_FRAMES * sizeof(ta_tree_frame) + TA_MODULE_VALUES * sizeof(uint32_t));
    if (stacks == NULL) return false;
    size_t bottom = arena->capacity;
    lowering->frames = (ta_tree_frame *)stacks;
    lowering->values = (uint32_t *)(stacks + TA_MODULE_FRAMES * sizeof(ta_tree_frame));
    ta_ir_begin(&lowering->ir, arena);
    const ta_reader *saved = body->reader;
    body->reader = lowering->reader;
    uint32_t root = ta_module_build(lowering, program);
    bool written = root != 0 && ta_ir_represent(&lowering->ir) && ta_ir_emit(&lowering->ir, body, root);
    written = written && !body->writer.failed && lowering->compilation->status == TA_TINYSCRIPT_OK;
    body->reader = saved;
    ta_ir_end(&lowering->ir);
    if (arena->capacity == bottom) arena->capacity = top;
    return written;
}

bool ta_tree_module(const ta_tree_unit *unit, ta_reader *reader, ta_body *body)
{
    const ta_tokens *tokens = reader->source;
    uint32_t source = reader->source_index;
    if (tokens->tree_facts == NULL || !ta_tree_hold(unit, source))
        return reader->compilation->status != TA_TINYSCRIPT_OK ? false : ta_error(reader, "not lowered yet: a source the parser refuses");
    ta_tree_source *held = unit->held;
    ta_tree_unlowered error = {reader, &held->syntax, NULL};
    tinyparse_tree_cursor_storage program;
    tinyparse_tree_cursor_init(&program, held->syntax.tree);
    const ta_tree_case *cases[TA_GRAMMAR_SYMBOL_COUNT];
    ta_tree_case_table(cases);
    ta_compilation *compilation = unit->compilation;
    ta_emission_mark mark = ta_mark_emission(body);
    ta_tree_widening widening = {0};
    ta_tree_lowering lowering;
    const ta_reader entered = *reader;
    for (;;) {
        *reader = entered;
        lowering = (ta_tree_lowering){.compilation = compilation, .program = body->program, .body = body, .reader = reader,
            .syntax = &held->syntax, .resolved = &tokens->tree_facts->resolved, .function = TA_RESOLVE_NONE,
            .text = {compilation->sources[source].text.data, compilation->sources[source].text.length}, .cases = cases,
            .frame_capacity = TA_MODULE_FRAMES, .value_capacity = TA_MODULE_VALUES, .widening = &widening};
        widening.asked = false;
        if (ta_module_attempt(&lowering, &program)) return true;
        if (compilation->status != TA_TINYSCRIPT_OK && compilation->status != TA_TINYSCRIPT_UNSUPPORTED) return false;
        ta_restore_emission(body, &mark);
        if (lowering.early) {
            compilation->status = TA_TINYSCRIPT_OK;
            reader->position = 0;
            reader->position = ta_token_at_byte(reader, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&lowering.refused));
            return lowering.early_status == TA_TINYSCRIPT_INVALID ? ta_early_error(reader, lowering.early) : ta_error(reader, lowering.early);
        }
        compilation->status = TA_TINYSCRIPT_OK;
        *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
        if (!widening.asked) break;
    }
    return ta_tree_unlowered_at(&error, lowering.has_refused ? &lowering.refused : &program);
}
