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
enum { TA_MODULE_VALUES = 256 }; /* As TA_TREE_VALUES (lower-tree.c). */

/* ---- A classic Script's top level (ECMA-262 16.1.7, GlobalDeclarationInstantiation). Its
 * top-level bindings live in the realm: a var or a function is a property of the global object, a
 * let, const or class a binding of the script environment, each read and written through the
 * intrinsics script_environment, global_put and initialize_lexical by its name, never a frame local. */

/* Whether the source is one of the request's scripts. */
static bool ta_tree_script_source(const ta_tree_lowering *lowering)
{
    const ta_tinyscript_compile_request *request = lowering->compilation->request;
    for (uint32_t i = 0; i < request->script_count; ++i)
        if (request->scripts[i].source == lowering->place->source_index) return true;
    return false;
}

/* Whether the resolve pass's binding is a script's top-level binding: a global of the realm. */
bool ta_tree_script_binding(const ta_tree_lowering *lowering, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE || !ta_tree_script_source(lowering)) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE || entry->kind == TA_BIND_IMPORT) return false;
    ta_binding session;
    return !ta_session_binding(lowering->place, entry->name, &session);
}

bool ta_tree_session_var(const ta_tree_lowering *lowering, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE || !ta_tree_script_source(lowering)) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE || entry->kind != TA_BIND_VAR) return false;
    ta_binding session;
    return ta_session_binding(lowering->place, entry->name, &session);
}

/* The binding's name as an interned string's constant; 0 when it cannot be interned. */
static uint32_t ta_tree_script_key(ta_tree_lowering *lowering, uint32_t binding)
{
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = lowering->resolved->bindings[binding].name}}, &key)) return 0;
    return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_BOOLEAN});
}

/* script_environment(key, mode): a read, or a declaration's check or creation (TA_ENV_*). */
static uint32_t ta_tree_script_environment(ta_tree_lowering *lowering, uint32_t binding, uint32_t mode)
{
    ta_ir *ir = &lowering->ir;
    uint32_t key = ta_tree_script_key(lowering, binding);
    if (key == 0) return 0;
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SCRIPT_ENVIRONMENT,
        .type = TA_DYNAMIC, .arguments = {(uint32_t[]){key, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)mode,
        .type = TA_BOOLEAN})}, 2}});
}

/* A write of value to the script's binding: global_put (an assignment, a var or a function), or
 * initialize_lexical (a let, const or class's declaration). */
static uint32_t ta_tree_script_write(ta_tree_lowering *lowering, const ta_tree_module_store *store)
{
    ta_ir *ir = &lowering->ir;
    if (store->value == 0) return 0;
    uint8_t type = ir->nodes[store->value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return 0;
    uint8_t kind = lowering->resolved->bindings[store->binding].kind;
    bool lexical = store->initialize && (kind == TA_BIND_LET || kind == TA_BIND_CONST || kind == TA_BIND_CLASS);
    uint32_t key = ta_tree_script_key(lowering, store->binding);
    if (key == 0) return 0;
    uint32_t value = type == TA_DYNAMIC ? store->value : ta_ir_box(ir, store->value, store->site);
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = lexical ? TA_INTRINSIC_INITIALIZE_LEXICAL :
        TA_INTRINSIC_GLOBAL_PUT, .type = TA_VOID, .site = store->site, .arguments = {(uint32_t[]){value, key}, 2}});
}


/* The module binding of the resolve pass's binding, or NULL. */
static const ta_module_binding *ta_tree_module_own(const ta_tree_lowering *lowering, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE) return NULL;
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    /* A function declaration has a binding only when rebound (d-module-function-binding). */
    if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE || entry->kind == TA_BIND_IMPORT) return NULL;
    return ta_own_binding(lowering->program, lowering->place->source_index, entry->name);
}

/* A module binding a direct eval's code reaches (d-eval-module-bindings): SESSION_READ's and
 * SESSION_WRITE's operand naming it, and whether it is writable. Its global holds a value as the
 * code reads it: a dynamic one, or a const's number (a literal's bits are its value). False for any
 * other binding: an import, a module's function, a typed one (a const's other literals, an annotated
 * one), or one whose globals the operand cannot name. */
bool ta_tree_eval_module(const ta_tree_lowering *lowering, uint32_t binding, ta_tree_eval_binding *found)
{
    const ta_module_binding *module = ta_tree_module_own(lowering, binding);
    if (module == NULL || module->index > TA_SESSION_GLOBAL || module->flag > TA_SESSION_FLAG >> TA_SESSION_FLAG_SHIFT ||
        !(module->type == TA_DYNAMIC || (module->type == TA_NUMBER && !module->writable)))
        return false;
    *found = (ta_tree_eval_binding){TA_SESSION_MODULE | module->index | module->flag << TA_SESSION_FLAG_SHIFT, module->writable};
    return true;
}

bool ta_tree_module_binding(const ta_tree_lowering *lowering, uint32_t binding)
{
    return ta_tree_module_own(lowering, binding) != NULL || ta_tree_script_binding(lowering, binding);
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
    if (module == NULL) return ta_tree_script_binding(lowering, binding) ?
        (ta_tree_name){TA_TREE_NAME_MODULE, TA_DYNAMIC, binding, 0} : (ta_tree_name){0};
    return (ta_tree_name){TA_TREE_NAME_MODULE, module->type, binding, 0};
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
    if (module == NULL)
        return ta_tree_script_binding(lowering, name->index) ? ta_tree_script_environment(lowering, name->index, TA_ENV_READ) : 0;
    ta_ir *ir = &lowering->ir;
    uint32_t read = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = module->index, .type = module->type});
    if (!module->writable) ta_ir_fix_global(ir, module->index);
    if (module->flag) read = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = module->type, .body = {(uint32_t[]){
        ta_tree_module_check(ir, module, 0), read}, 2}});
    /* A const that holds an array literal's array: read as the array (boxed again, the word read). */
    if (module->holds != TA_ARRAY) return read;
    return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_WRAP_I64, .type = TA_ARRAY, .operand = read});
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
    if (module == NULL) return ta_tree_script_binding(lowering, store->binding) ? ta_tree_script_write(lowering, store) : 0;
    return ta_tree_module_set(lowering, &(ta_tree_global_store){module, store->value, store->site, store->initialize});
}

ta_tree_name ta_tree_global_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding != TA_RESOLVE_NONE) return (ta_tree_name){0};
    ta_bytes text = ta_tree_text(lowering, node);
    ta_binding session;
    /* An escaped identifier's text is not its name; a session variable is the chart's. */
    for (size_t i = 0; i < text.length; ++i) if (text.data[i] == (uint8_t)'\\') return (ta_tree_name){0};
    if (text.length == 0 || ta_session_binding(lowering->place, text, &session) ||
        ta_named_function(lowering->program, lowering->place->source_index, text) != UINT32_MAX ||
        ta_module_name(lowering->program, lowering->place->source_index, text)) return (ta_tree_name){0};
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = text}}, &key))
        return (ta_tree_name){0};
    return (ta_tree_name){TA_TREE_NAME_GLOBAL, TA_DYNAMIC, key, ta_tree_site(lowering, node)};
}

static uint32_t ta_tree_definition_value(ta_tree_lowering *lowering, uint32_t definition, uint32_t site);

/* A namespace's function exports are read from their table slots: their addresses are taken. */
static bool ta_tree_namespace_addresses(ta_program *program, const ta_namespace_plan *plan)
{
    for (uint32_t i = 0; i < plan->count; ++i) {
        ta_resolution resolved = ta_resolve_export(program, plan->target, plan->names[i]);
        if (resolved.kind == TA_RESOLVED_VALUE && !resolved.binding && !ta_address_definition(program, resolved.function))
            return false;
    }
    return true;
}

/* Whether only CommonJS wrappers (commonjs.c), the edges into require cycles, import the deferred
 * module: no module's own text imports it, and no import.defer() can reach it. */
static bool ta_tree_commonjs_deferred(const ta_tree_lowering *lowering, uint32_t deferred)
{
    const ta_program *program = lowering->program;
    const ta_compilation *compilation = lowering->compilation;
    bool imported = false;
    for (uint32_t importer = 0; importer < compilation->source_count; ++importer) {
        const ta_dependency *dep = program->plans[importer].dependency;
        while (dep && dep->source != deferred) dep = dep->next;
        if (!dep) continue;
        const ta_source_shift *shift = compilation->shifts;
        while (shift && shift->source != importer) shift = shift->next;
        if (!shift) return false;
        imported = true;
    }
    for (const ta_dynamic_import *entry = program->dynamic_imports; entry && imported; entry = entry->next)
        if (!entry->deferred && ((entry->namespace == TA_IMPORT_COMPUTED && entry->type == 1) ||
                                 (program->namespace_module[deferred] && entry->namespace == program->namespace_module[deferred] - 1)))
            return false;
    return imported;
}

/* __deferred__() of a "<name>#deferred" module (ta_deferred_module): deferredNamespace(the evaluator
 * of name's namespace module, a namespace object of name, whose keys it reads before evaluation,
 * name's ready function, which says whether a read may evaluate it now, undefined for none, or
 * false when only CommonJS require cycles' wrappers import it). */
static uint32_t ta_tree_deferred_new(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_program *program = lowering->program;
    const ta_compilation *compilation = lowering->compilation;
    ta_bytes name = compilation->sources[lowering->place->source_index].name, suffix = ta_text("#deferred");
    if (!program->import_helper || name.length <= suffix.length ||
        !ta_equal((ta_bytes){name.data + name.length - suffix.length, suffix.length}, suffix) ||
        !ta_equal(ta_tree_text(lowering, node), ta_text("__deferred__()"))) return 0;
    name.length -= suffix.length;
    uint32_t target = 0;
    while (target < compilation->source_count && !ta_equal(compilation->sources[target].name, name)) ++target;
    if (target == compilation->source_count || !program->namespace_module[target]) return 0;
    uint32_t module = program->namespace_module[target] - 1;
    const ta_namespace_plan *plan = program->namespaces;
    while (plan && plan->module != module) plan = plan->next;
    uint32_t helper = ta_find_function(program, program->import_helper - 1, ta_text("deferredNamespace"));
    if (!plan || !program->plans[module].evaluator || helper == UINT32_MAX || !ta_tree_namespace_addresses(program, plan)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, node);
    uint32_t index = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)plan->index, .type = TA_BOOLEAN});
    uint32_t ready = program->plans[target].ready;
    /* A namespace module whose evaluator awaits has a synchronous one, which the read calls. */
    uint32_t evaluator = program->plans[module].synchronous ? program->plans[module].synchronous : program->plans[module].evaluator;
    uint32_t arguments[3] = {ta_tree_definition_value(lowering, evaluator - 1, site),
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NAMESPACE_NEW, .type = TA_DYNAMIC,
            .site = site, .arguments = {&index, 1}}),
        ready ? ta_tree_definition_value(lowering, ready - 1, site) :
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC,
                .i64 = ta_tree_commonjs_deferred(lowering, lowering->place->source_index) ? ta_tag_prefix(TA_BOOLEAN) : ta_tag_prefix(TA_VOID)})};
    if (!arguments[0] || !arguments[2]) return 0;
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper,
        .type = program->functions[helper].result_type, .site = site, .arguments = {arguments, 3}});
}

uint32_t ta_tree_namespace_new(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_program *program = lowering->program;
    uint32_t source = lowering->place->source_index;
    uint32_t deferred = ta_tree_deferred_new(lowering, node);
    if (deferred != 0) return deferred;
    if (!program->namespace_target || !program->namespace_target[source] ||
        !ta_equal(ta_tree_text(lowering, node), ta_text("__namespace__()"))) return 0;
    const ta_namespace_plan *plan = program->namespaces;
    while (plan && plan->module != source) plan = plan->next;
    if (plan == NULL) return 0;
    if (!ta_tree_namespace_addresses(program, plan)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t index = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)plan->index, .type = TA_BOOLEAN});
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NAMESPACE_NEW, .type = TA_DYNAMIC,
        .site = ta_tree_site(lowering, node), .arguments = {&index, 1}});
}

/* script_environment(key, mode) of an interned name. */
static uint32_t ta_tree_global_environment(ta_tree_lowering *lowering, uint32_t key, uint32_t mode)
{
    ta_ir *ir = &lowering->ir;
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SCRIPT_ENVIRONMENT,
        .type = TA_DYNAMIC, .arguments = {(uint32_t[]){
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_BOOLEAN}),
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)mode, .type = TA_BOOLEAN})}, 2}});
}

uint32_t ta_tree_global_value(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    return ta_tree_global_environment(lowering, name->index, TA_ENV_READ);
}

uint32_t ta_tree_global_present(ta_tree_lowering *lowering, const ta_tree_name *name)
{
    return ta_tree_global_environment(lowering, name->index, TA_ENV_PRESENT);
}

/* A frame local of the given type after the others, or UINT32_MAX when the frame is full. */
static uint32_t ta_tree_global_local(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return UINT32_MAX;
    uint32_t slot = function->parameter_count + function->local_count;
    if (!ta_append_local_type(lowering->program->scratch, function, type)) return UINT32_MAX;
    return slot;
}

uint32_t ta_tree_global_write(ta_tree_lowering *lowering, const ta_tree_global_put *put)
{
    ta_ir *ir = &lowering->ir;
    const ta_tree_name *name = put->name;
    uint32_t value = put->value;
    if (value == 0) return 0;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return 0;
    if (type != TA_DYNAMIC) value = ta_ir_box(ir, value, 0);
    /* The message script_environment READ gives a name the realm lacks. */
    uint32_t message;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = ta_text("Identifier is not defined")}}, &message)) return 0;
    lowering->program->exception_tag = true;
    uint32_t before = put->present ? put->present - 1 : ta_tree_global_local(lowering, TA_DYNAMIC);
    uint32_t held = ta_tree_global_local(lowering, TA_DYNAMIC);
    if (before == UINT32_MAX || held == UINT32_MAX) return 0;
    uint32_t statements[4], count = 0;
    if (!put->present)
        statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = before, .variable = TA_DYNAMIC,
            .value = ta_tree_global_present(lowering, name)});
    statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = held, .variable = TA_DYNAMIC, .value = value});
    uint32_t had = ta_tree_truth(lowering, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = before, .type = TA_DYNAMIC}), 0);
    uint32_t has = ta_tree_truth(lowering, ta_tree_global_present(lowering, name), 0);
    uint32_t both = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_AND, .type = TA_BOOLEAN, .left = had, .right = has});
    statements[count++] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = both}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_throw_error(ir,
            (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message,
            .site = name->site})}, 1}})});
    statements[count++] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_PUT, .type = TA_VOID,
        .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = held, .type = TA_DYNAMIC}),
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)name->index, .type = TA_BOOLEAN})}, 2}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, count}});
}

/* this at the top level: a script's is the global object (ECMA-262 9.1.1.4.11, GetThisBinding of
 * the global environment), a module's undefined (9.1.1.5.4). In a function it is the function's. */
uint32_t ta_tree_this_value(ta_tree_lowering *lowering, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    if (lowering->function != TA_RESOLVE_NONE) {
        uint32_t value = ta_tree_class_this(lowering); /* A function's (lower-tree-class.c). */
        if (value == 0 || !ta_tree_sloppy_this(lowering)) return value;
        /* A Function body without "use strict" binds this as a non-strict function does (10.2.1.2
         * OrdinaryCallBindThis, d-function-this): undefined or null is the global this, a primitive boxed. */
        uint32_t kept = ta_tree_take_temporary(lowering, TA_DYNAMIC);
        if (kept == UINT32_MAX) return 0;
        uint8_t type = ir->nodes[value].type;
        bool scalar = type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC || type == TA_NULL;
        if (!scalar && (value = ta_ir_box(ir, value, site)) == 0) return 0;
        uint32_t keep = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept, .variable = TA_DYNAMIC, .value = value});
        uint32_t global = ta_ir_box(ir, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
            .type = TA_RECORD, .site = site}), site);
        uint32_t boxed = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_BOX, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC}),
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_BOX_TO_OBJECT, .type = TA_BOOLEAN})}, 2}});
        uint32_t chosen = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .site = site,
            .condition = ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = kept, .site = site}),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&global, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&boxed, 1}})});
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){keep, chosen}, 2}});
    }
    if (!ta_tree_script_source(lowering))
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site});
}

bool ta_tree_this(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t value = ta_tree_this_value(lowering, ta_tree_site(lowering, &frame->node));
    return value != 0 && ta_tree_push(lowering, value);
}

/* What a top-level node is to the module steps. */
typedef enum { TA_MODULE_SKIP, TA_MODULE_LOWER, TA_MODULE_DEFAULT, TA_MODULE_EXPORT, TA_MODULE_REFUSE } ta_module_role;

static ta_module_role ta_module_role_of(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    /* A namespace of types only is erased, as an interface is. */
    if (ta_type_namespace(syntax, node)) return TA_MODULE_SKIP;
    switch (ta_symbol(syntax, (const tinyparse_tree_cursor *)node)) {
    /* Not steps: imports, the program's own definitions, erased declarations, layout. */
    case TA_GRAMMAR_import_statement: case TA_GRAMMAR_function_declaration: case TA_GRAMMAR_function_signature:
    case TA_GRAMMAR_interface_declaration: case TA_GRAMMAR_type_alias_declaration: case TA_GRAMMAR_ambient_declaration:
    case TA_GRAMMAR_hash_bang: case TA_GRAMMAR_line_comment: case TA_GRAMMAR_block_comment: case TA_GRAMMAR_Space:
    case TA_GRAMMAR_kw_export: case TA_GRAMMAR_kw_default: case TA_GRAMMAR_kw_from: case TA_GRAMMAR_kw_type:
    case TA_GRAMMAR_export_clause: case TA_GRAMMAR_TOKEN_ASTERISK: case TA_GRAMMAR_string: case TA_GRAMMAR_semi:
    case TA_GRAMMAR_kw_as: case TA_GRAMMAR_identifier: case TA_GRAMMAR_import_name: /* export * as name */
    case TA_GRAMMAR_import_attributes: /* export ... from "m" with { ... }: the module scan reads them. */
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
    bool script; /* A classic Script's top level, not a module's. */
} ta_module_walk;

/* The script's declared names, each once: names[] holds its first binding, modes[] what it
 * declares, count of them; slots is a hash set over names[] by the name's bytes, mask + 1 entries
 * of TA_RESOLVE_NONE or an index in names[]. */
typedef struct { uint32_t *names; uint8_t *modes; uint32_t *slots; uint32_t mask; uint32_t count; } ta_script_names;
/* The script's tree and its top scope. */
typedef struct { const tinyparse_tree_cursor_storage *program; uint32_t top; } ta_script_scope;

static uint32_t ta_script_name_slot(const ta_script_names *set, const ta_resolved_source *resolved, ta_bytes name)
{
    uint32_t hash = 2166136261u;
    for (size_t at = 0; at < name.length; ++at) hash = (hash ^ name.data[at]) * 16777619u;
    uint32_t slot = (hash ^ (hash >> 15)) & set->mask;
    while (set->slots[slot] != TA_RESOLVE_NONE && !ta_equal(resolved->bindings[set->names[set->slots[slot]]].name, name))
        slot = (slot + 1) & set->mask;
    return slot;
}

/* The declarations of the top scope into set, in the order its bindings list them. False with the
 * refusal made. */
static bool ta_script_name_list(ta_tree_lowering *lowering, ta_script_scope scope, ta_script_names *set)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const tinyparse_tree_cursor_storage *program = scope.program;
    for (uint32_t binding = resolved->scopes[scope.top].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        uint8_t mode = entry->kind == TA_BIND_VAR ? TA_ENV_CHECK_VAR : entry->kind == TA_BIND_FUNCTION ? TA_ENV_CHECK_FUNCTION :
            entry->kind == TA_BIND_CONST ? TA_ENV_CHECK_CONST : entry->kind == TA_BIND_LET || entry->kind == TA_BIND_CLASS ?
            TA_ENV_CHECK_LET : 0;
        if (mode == 0) continue;
        ta_binding session;
        if (ta_session_binding(lowering->place, entry->name, &session)) {
            if (mode != TA_ENV_CHECK_VAR) return ta_tree_unsupported(lowering, program, "declaration of a session variable");
            continue; /* var declares nothing: the session's slot is the binding. */
        }
        uint32_t slot = ta_script_name_slot(set, resolved, entry->name), same = set->slots[slot];
        if (same != TA_RESOLVE_NONE) {
            if (mode >= TA_ENV_CHECK_LET || set->modes[same] >= TA_ENV_CHECK_LET)
                return ta_tree_early_error(lowering, program, "duplicate script lexical declaration");
            if (mode == TA_ENV_CHECK_FUNCTION) set->modes[same] = mode;
            continue;
        }
        set->slots[slot] = set->count;
        set->names[set->count] = binding;
        set->modes[set->count++] = mode;
    }
    return true;
}

/* The script's declarations, before any of its statements run (16.1.7): every top-level name
 * checked, then created, a var's and a function's declared on the global object, then each
 * function declaration's closure stored. Two declarations of a name where either is lexical are an
 * early error. One statement in the walk's root. */
static bool ta_tree_script_declarations(ta_module_walk *walk, const tinyparse_tree_cursor_storage *program)
{
    ta_tree_lowering *lowering = walk->lowering;
    ta_ir *ir = &lowering->ir;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t top = 0, count = 0;
    while (top < resolved->scope_count && resolved->scopes[top].kind != TA_SCOPE_MODULE) ++top;
    if (top == resolved->scope_count) return true;
    /* A name per binding at most, in the compilation's arena: a script may declare thousands. */
    uint32_t *names = ta_allocate(&lowering->compilation->arena, (size_t)resolved->binding_count * sizeof *names + 1, 4);
    uint8_t *modes = ta_allocate(&lowering->compilation->arena, (size_t)resolved->binding_count + 1, 1);
    if (names == NULL || modes == NULL) return lowering->ir.exhausted = true, false;
    /* The set's slots, at least twice as many as the bindings, from the arena's top for the list. */
    ta_arena *arena = &lowering->compilation->arena;
    size_t restore = arena->capacity;
    uint32_t slot_count = 16;
    while (slot_count < resolved->binding_count * 2u && slot_count < (UINT32_C(1) << 31)) slot_count *= 2;
    ta_script_names set = {names, modes, ta_take_top(arena, (size_t)slot_count * sizeof(uint32_t)), slot_count - 1, 0};
    if (set.slots == NULL) return lowering->ir.exhausted = true, false;
    for (uint32_t i = 0; i < slot_count; ++i) set.slots[i] = TA_RESOLVE_NONE;
    bool listed = ta_script_name_list(lowering, (ta_script_scope){program, top}, &set);
    if (arena->capacity == restore - (size_t)slot_count * sizeof(uint32_t)) arena->capacity = restore;
    if (!listed) return false;
    count = set.count;
    uint32_t list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    for (uint32_t pass = 0; pass < 2; ++pass)
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t mode = pass == 0 ? modes[i] : modes[i] + (TA_ENV_CREATE_VAR - TA_ENV_CHECK_VAR);
            uint32_t operation = ta_tree_script_environment(lowering, names[i], mode);
            if (operation == 0) return false;
            ta_ir_attach(ir, list, ta_ir_drop(ir, (ta_ir_drop_fields){.value = operation}));
            if (pass == 1 && modes[i] <= TA_ENV_CHECK_FUNCTION) {
                uint32_t key = ta_tree_script_key(lowering, names[i]);
                if (key == 0) return false;
                ta_ir_attach(ir, list, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_DECLARE,
                    .type = TA_VOID, .arguments = {&key, 1}}));
            }
        }
    /* The function declarations' closures, in the order they are declared (16.1.7 step 17); a
     * declare entry makes them too (tinyscript.h: its functions made), its statements left out. */
    tinyparse_tree_cursor_storage child = *program;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_function_declaration) continue;
        tinyparse_tree_cursor_storage name = child;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
        uint32_t binding = ta_tree_declared(lowering, &name);
        if (binding == TA_RESOLVE_NONE) return false;
        uint32_t store = ta_tree_script_write(lowering, &(ta_tree_module_store){binding, ta_tree_make_closure(lowering, &child),
            ta_tree_site(lowering, &child), false});
        if (store == 0) return false;
        ta_ir_attach(ir, list, store);
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    ta_ir_attach(ir, walk->root, list);
    return !ir->failed;
}

/* An early error of what the top level may not hold, at node, the first node it does not cover:
 * super, new.target or yield outside every function (ECMA-262 16.1.1, 16.2.1.1; 15.5.1 for yield),
 * import.meta in a script (16.1.1). NULL when it is none. */
static const char *ta_module_misplaced(const ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    const ta_tree_lowering *lowering = walk->lowering;
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
    const ta_resolved_source *resolved = lowering->resolved;
    for (uint32_t function = 0; function < resolved->function_count; ++function)
        if (resolved->functions[function].start <= start && start < resolved->functions[function].end &&
            (symbol == TA_GRAMMAR_yield_expression || resolved->functions[function].form != TA_FORM_ARROW)) return NULL;
    for (uint32_t owner = 0; owner < resolved->class_count; ++owner)
        if (resolved->classes[owner].start <= start && start < resolved->classes[owner].end) return NULL;
    if (symbol == TA_GRAMMAR_kw_super) return "super outside a method";
    if (symbol == TA_GRAMMAR_yield_expression) return "yield outside a generator";
    if (symbol != TA_GRAMMAR_meta_property) return NULL;
    ta_bytes text = ta_tree_text(lowering, node);
    if (text.length && text.data[0] == (uint8_t)'n') return "new.target outside a function";
    return walk->script ? "import.meta outside a module" : NULL;
}

/* The first new.target, super or yield of the statement that no function or class around it allows
 * (ta_module_misplaced), found node by node: functions and classes are not entered, an arrow is, since
 * it allows none of them. The node goes to *found; NULL for none. */
static const char *ta_module_misplaced_within(const ta_module_walk *walk, tinyparse_tree_cursor_storage *found)
{
    const ta_syntax *syntax = walk->lowering->syntax;
    tinyparse_tree_cursor_storage storage = *found;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_meta_property || symbol == TA_GRAMMAR_kw_super || symbol == TA_GRAMMAR_yield_expression) {
            const char *message = ta_module_misplaced(walk, &storage);
            if (message) { *found = storage; return message; }
        }
        bool closed = symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_class_declaration ||
            symbol == TA_GRAMMAR_class_expression || symbol == TA_GRAMMAR_abstract_class_declaration;
        if (!closed && tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
        for (;;) {
            if (depth == 0) return NULL;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* Lowers the node and adds the statement it leaves to the steps. */
static bool ta_module_statement(ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    tinyparse_tree_cursor_storage misplaced_at = *node;
    const char *early = ta_module_misplaced_within(walk, &misplaced_at);
    if (early) return ta_tree_early_error(lowering, &misplaced_at, early);
    /* A top-level with: its own case's early error (strict code), before coverage enters it. */
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) == TA_GRAMMAR_with_statement)
        return ta_tree_early_error(lowering, node, "Strict mode code may not include a with statement");
    tinyparse_tree_cursor_storage uncovered = *node;
    if (!ta_tree_covers(lowering->resolved, lowering->cases) && !ta_tree_covered(lowering->syntax, lowering->cases, &uncovered)) {
        const char *misplaced = ta_module_misplaced(walk, &uncovered);
        if (misplaced) return ta_tree_early_error(lowering, &uncovered, misplaced);
        lowering->refused = uncovered;
        lowering->has_refused = true;
        return false;
    }
    uint32_t height = lowering->value_count, taken = lowering->taken_count;
    if (!ta_tree_lower(lowering, node)) return false;
    for (uint32_t i = height; i < lowering->value_count; ++i) ta_ir_attach(&lowering->ir, walk->root, lowering->values[i]);
    lowering->value_count = height;
    /* A module statement's temporaries, as a statement's in a block (ta_tree_close): the next
     * statement may take them, so a module of many calls does not run out of locals. A using
     * declaration's are held to the module's end. */
    if (!ta_tree_keeps_resources(lowering, node)) ta_tree_give_back(lowering, taken);
    return true;
}

/* export default's expression: its value is the binding "default"'s (ta_default_export). */
static bool ta_module_default(ta_module_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    const ta_place *reader = lowering->place;
    const ta_module_binding *module = ta_own_binding(lowering->program, reader->source_index, ta_text("default"));
    /* A named function or class is a declaration, not the binding's value. */
    if (module == NULL || module->begin !=
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node)) return ta_module_statement(walk, node);
    tinyparse_tree_cursor_storage uncovered = *node;
    if (!ta_tree_covers(lowering->resolved, lowering->cases) && !ta_tree_covered(lowering->syntax, lowering->cases, &uncovered)) {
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
        if (walk->script && (deflt || symbol == TA_GRAMMAR_kw_from))
            return ta_tree_unsupported(lowering, &child, "export default or export from in a module a ShadowRealm loads");
        /* export default name and export default "text": the name or the string is the default's value,
         * not a skipped name of an export clause or a module specifier. */
        ta_module_role role = deflt && (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_string) ? TA_MODULE_LOWER :
            ta_module_role_of(lowering->syntax, &child);
        if (role == TA_MODULE_SKIP) continue;
        if (role != TA_MODULE_LOWER) return ta_tree_unsupported(lowering, &child, "export = is CommonJS's, not a module's");
        if (!(deflt ? ta_module_default(walk, &child) : ta_module_statement(walk, &child))) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* A module a ShadowRealm's importValue loads binds every name in its program's block scope (resolve.c);
 * the binding there named name, or TA_RESOLVE_NONE. */
static uint32_t ta_instance_binding(const ta_tree_lowering *lowering, ta_bytes name)
{
    const ta_resolved_source *resolved = lowering->resolved;
    for (uint32_t scope = 0; scope < resolved->scope_count; ++scope) {
        if (resolved->scopes[scope].kind != TA_SCOPE_BLOCK || resolved->scopes[scope].symbol != TA_GRAMMAR_program) continue;
        for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next)
            if (ta_equal(resolved->bindings[binding].name, name)) return binding;
    }
    return TA_RESOLVE_NONE;
}

/* What an export statement exports from: its declaration's or its clause's node into *part, and its
 * symbol; 0 for neither. */
static ta_grammar_symbol ta_instance_part(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *statement,
    tinyparse_tree_cursor_storage *part)
{
    *part = *statement;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)part;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_class_declaration ||
            symbol == TA_GRAMMAR_lexical_declaration || symbol == TA_GRAMMAR_variable_declaration ||
            symbol == TA_GRAMMAR_export_clause) return symbol;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return 0;
}

/* The instance's function declarations, exported or not, made before its steps run, in order. */
static bool ta_instance_functions(ta_module_walk *walk, const tinyparse_tree_cursor_storage *program)
{
    ta_tree_lowering *lowering = walk->lowering;
    /* Its vars first, undefined, as a function's are at its entry: a function may capture one. */
    const ta_resolved_source *resolved = lowering->resolved;
    for (uint32_t scope = 0; scope < resolved->scope_count; ++scope) {
        if (resolved->scopes[scope].kind != TA_SCOPE_BLOCK || resolved->scopes[scope].symbol != TA_GRAMMAR_program) continue;
        for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE; binding = resolved->bindings[binding].next) {
            if (resolved->bindings[binding].kind != TA_BIND_VAR) continue;
            /* A var declared again names the same variable, which it does not set (ta_tree_hoist). */
            uint32_t again;
            if (!ta_tree_redeclare(lowering, binding, &again)) return ta_tree_early_error(lowering, program, "a var declared beside a lexical name");
            if (again != UINT32_MAX) continue;
            uint32_t undefined = ta_ir_i64_const(&lowering->ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
            uint32_t made = ta_tree_initialize_binding(lowering, binding, undefined);
            if (made == 0) return false;
            ta_ir_attach(&lowering->ir, walk->root, made);
        }
    }
    tinyparse_tree_cursor_storage child = *program;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        tinyparse_tree_cursor_storage function = child;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_export_statement) symbol = ta_instance_part(lowering, &child, &function);
        if (symbol != TA_GRAMMAR_function_declaration) continue;
        tinyparse_tree_cursor_storage name = function;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
        uint32_t made = ta_tree_initialize(lowering, &name, ta_tree_make_closure(lowering, &function));
        if (made == 0) return false;
        ta_ir_attach(&lowering->ir, walk->root, made);
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return !lowering->ir.failed;
}

/* The exports record under construction: the record so far, and where it is made. */
typedef struct { uint32_t record, site; } ta_instance_exports;

/* An export: the local name it reads and the name it is exported as. */
typedef struct { const tinyparse_tree_cursor_storage *local, *exported; } ta_instance_name;

/* exports[exported] = the local binding's value; false refuses. */
static bool ta_instance_export(ta_tree_lowering *lowering, ta_instance_exports *exports, ta_instance_name names)
{
    ta_ir *ir = &lowering->ir;
    const tinyparse_tree_cursor_storage *local = names.local, *exported = names.exported;
    ta_bytes text = ta_tree_text(lowering, local), as = ta_tree_text(lowering, exported);
    if (!text.length || !as.length || text.data[0] == '"' || text.data[0] == '\'' || as.data[0] == '"' || as.data[0] == '\'')
        return ta_tree_unsupported(lowering, local, "a string name exported by a module a ShadowRealm loads");
    uint32_t binding = ta_instance_binding(lowering, text);
    if (binding == TA_RESOLVE_NONE) return ta_tree_early_error(lowering, local, "an export of a name the module does not declare");
    ta_tree_name name = ta_tree_binding_name(lowering, binding);
    uint32_t value = ta_tree_name_read(lowering, &name);
    uint32_t key = ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_WORD, .text = as}, exports->site);
    if (value == 0 || key == 0) return false;
    if (ir->nodes[value].type != TA_DYNAMIC) value = ta_ir_box(ir, value, exports->site);
    exports->record = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_DEFINE,
        .type = TA_RECORD, .site = exports->site, .arguments = {(uint32_t[]){exports->record, key, value}, 3}});
    return exports->record != 0 && !ir->failed;
}

/* The names an export statement's declaration or clause exports, each into the record. */
static bool ta_instance_statement(ta_tree_lowering *lowering, ta_instance_exports *exports, const tinyparse_tree_cursor_storage *statement)
{
    tinyparse_tree_cursor_storage part;
    ta_grammar_symbol kind = ta_instance_part(lowering, statement, &part);
    if (kind == 0) return ta_tree_unsupported(lowering, statement, "this export in a module a ShadowRealm loads");
    if (kind == TA_GRAMMAR_function_declaration || kind == TA_GRAMMAR_class_declaration) {
        tinyparse_tree_cursor_storage name = part;
        return ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name) && ta_instance_export(lowering, exports, (ta_instance_name){&name, &name});
    }
    /* The declarators of a declaration, or the specifiers of a clause. */
    tinyparse_tree_cursor_storage item = part;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&item;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_variable_declarator && symbol != TA_GRAMMAR_export_specifier) continue;
        tinyparse_tree_cursor_storage name = item, alias = item;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return false;
        ta_bytes text = ta_tree_text(lowering, &name);
        if (symbol == TA_GRAMMAR_variable_declarator && (!text.length || text.data[0] == '{' || text.data[0] == '['))
            return ta_tree_unsupported(lowering, &name, "a pattern exported by a module a ShadowRealm loads");
        if (symbol == TA_GRAMMAR_variable_declarator || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_alias, &alias)) alias = name;
        if (!ta_instance_export(lowering, exports, (ta_instance_name){&name, &alias})) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* The module's exports, as a record of each exported name's value once its steps have run: what
 * importValue reads its export from. */
static uint32_t ta_instance_exports_of(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *program)
{
    ta_instance_exports exports = {0, ta_tree_site(lowering, program)};
    exports.record = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_LITERAL,
        .type = TA_RECORD, .site = exports.site});
    tinyparse_tree_cursor_storage child = *program;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (exports.record == 0) return 0;
    if (tinyparse_tree_cursor_goto_first_child(cursor)) do {
        if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_export_statement &&
            !ta_instance_statement(lowering, &exports, &child)) return 0;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return ta_ir_box(&lowering->ir, exports.record, exports.site);
}

/* The top level's IR: a script's declarations first, then each step in order; 0 refuses. */
static uint32_t ta_module_walk_steps(ta_module_walk *walk_at, const tinyparse_tree_cursor_storage *program);

static uint32_t ta_module_build(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *program, bool script)
{
    ta_ir *ir = &lowering->ir;
    ta_module_walk walk = {lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID}), script};
    ir->result = TA_VOID;
    /* ShadowRealm's evaluate: its let, const and class are the entry's block's (resolve.c), their
     * captured ones cells before its functions are made, which may capture them. */
    bool instance = lowering->compilation->wrapped.module_instance;
    if (script && (lowering->compilation->wrapped.evaluation || instance) && !ta_tree_block_cells(lowering, program, walk.root)) return 0;
    if (instance ? !ta_instance_functions(&walk, program) : script && !ta_tree_script_declarations(&walk, program)) return 0;
    if (script && lowering->body->function->declarations_only) return walk.root;
    /* A module's using and await using declarations: the steps run in a scope that disposes of their
     * resources at the end, however the steps end (lower-tree-statement.c); a Script holds none. */
    bool awaits = false;
    uint32_t count = ta_tree_using_count_of(lowering, program, &awaits);
    ta_tree_frame top = {0};
    uint32_t outer = walk.root;
    if (count != 0) {
        if (script) return (void)ta_tree_early_error(lowering, program, "a using declaration at a script's top level"), 0;
        const ta_function *steps = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
        if (awaits && !(lowering->body->generator != 0 && steps->async))
            return (void)ta_tree_early_error(lowering, program, "await using outside an async function"), 0;
        uint32_t height = lowering->value_count;
        if (!ta_tree_using_open(lowering, &top, count)) return 0;
        for (uint32_t i = height; i < lowering->value_count; ++i) ta_ir_attach(ir, outer, lowering->values[i]);
        lowering->value_count = height;
        lowering->top_using = &top;
        walk.root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    }
    /* A Script whose entry gives its completion value: a local of its own, undefined until a statement
     * gives a value, which the entry returns (as eval code's, lower-tree.c). */
    bool completes = script && lowering->body->function->result_type == TA_DYNAMIC;
    if (completes) {
        ta_function *function = lowering->body->function;
        if (function->parameter_count + function->local_count >= TA_MAX_LOCALS ||
            !ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return ta_tree_frame_full(lowering), 0;
        lowering->completes = true;
        lowering->completion = function->parameter_count + function->local_count - 1;
        ir->result = TA_DYNAMIC;
    }
    uint32_t steps = ta_module_walk_steps(&walk, program);
    lowering->top_using = NULL;
    if (completes && steps != 0) {
        uint32_t undefined = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        /* A module importValue loads gives its exports, not a completion value. */
        uint32_t value = instance ? ta_instance_exports_of(lowering, program) :
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->completion, .type = TA_DYNAMIC});
        if (value == 0) return 0;
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER});
        ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->completion, .variable = TA_DYNAMIC,
            .value = undefined}));
        ta_ir_attach(ir, root, steps);
        ta_ir_attach(ir, root, ta_ir_return(ir, (ta_ir_return_fields){.value = value}));
        ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
        return root;
    }
    if (steps == 0 || count == 0) return steps;
    uint32_t closed = ta_tree_using_close(lowering, &(ta_tree_using_scope){&top, steps, awaits});
    if (closed == 0) return 0;
    ta_ir_attach(ir, outer, closed);
    return outer;
}

/* Whether a module statement is export default of a function expression, not parenthesized: an
 * anonymous function declaration, which is hoisted. */
static bool ta_module_hoisted_default(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_export_statement) return false;
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool deflt = false;
    for (bool more = tinyparse_tree_cursor_goto_first_child(cursor); more; more = tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_default) deflt = true;
        else if (deflt && !ta_trivia_symbol(symbol)) return symbol == TA_GRAMMAR_function_expression;
    }
    return false;
}

/* The module's or script's statements, in order, into the walk's root; 0 refuses. */
static uint32_t ta_module_walk_steps(ta_module_walk *walk_at, const tinyparse_tree_cursor_storage *program)
{
    ta_module_walk walk = *walk_at;
    ta_tree_lowering *lowering = walk.lowering;
    bool script = walk.script;
    tinyparse_tree_cursor_storage child = *program;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return walk.root;
    /* export default function () {} is a hoistable declaration (16.2.3.7): its function is the
     * default's value before the module's first statement runs. */
    for (bool more = !script; more; more = tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (ta_module_hoisted_default(lowering, &child) && !ta_module_export(&walk, &child)) {
            if (!lowering->has_refused) lowering->refused = child, lowering->has_refused = true;
            return 0;
        }
    child = *program;
    (void)tinyparse_tree_cursor_goto_first_child(cursor);
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (!script && ta_module_hoisted_default(lowering, &child)) continue;
        /* A Script's StatementList holds no ImportDeclaration or ExportDeclaration (16.1); a module
         * importValue loads may export, but imports nothing yet. */
        bool instance = lowering->compilation->wrapped.module_instance;
        if (instance && symbol == TA_GRAMMAR_import_statement) {
            ta_tree_unsupported(lowering, &child, "an import in a module a ShadowRealm loads");
            return 0;
        }
        if (script && !instance && (symbol == TA_GRAMMAR_import_statement || symbol == TA_GRAMMAR_export_statement)) {
            ta_tree_early_error(lowering, &child, "import and export declarations belong to modules");
            return 0;
        }
        ta_module_role role = ta_module_role_of(lowering->syntax, &child);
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

/* One lowering into the body, its stacks and IR from the arena's top (ta_tree_attempt's shape). A
 * script is a function of its own, which ends; a module's steps are written into the start between
 * what ta_compile_initializers writes around them. */
static bool ta_module_attempt(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *program, bool script)
{
    ta_body *body = lowering->body;
    ta_arena *arena = body->program->scratch;
    ta_reserve_literals(body->program, tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)program) -
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)program));
    size_t top = arena->capacity;
    /* Not cleared, as ta_tree_attempt's: each entry is written before it is read. */
    uint8_t *stacks = ta_take_top(arena, TA_TREE_FRAME_BYTES + TA_TREE_TABLE_BYTES + TA_MODULE_VALUES * sizeof(uint32_t));
    if (stacks == NULL) return lowering->ir.exhausted = true, lowering->outcome = TA_TREE_OUTCOME_LIMIT, false;
    size_t bottom = arena->capacity;
    ta_tree_frames(lowering, stacks);
    ta_tree_tables(lowering, stacks + TA_TREE_FRAME_BYTES);
    lowering->values = (uint32_t *)(stacks + TA_TREE_FRAME_BYTES + TA_TREE_TABLE_BYTES);
    /* The slots the modules lowered before this one took: their top levels ran to their end
     * before this one starts, and what outlives them is in globals and cells, not slots. */
    for (uint32_t i = 0; i < body->module_spare_count; ++i)
        for (uint32_t slot = body->module_spare[i].first; slot < body->module_spare[i].end; ++slot)
            if (!ta_tree_keep_slot(lowering, &lowering->spare, slot)) return arena->capacity = top, false;
    ta_ir_begin(&lowering->ir, arena);
    const ta_place *saved = body->place;
    body->place = lowering->place;
    uint32_t root = ta_module_build(lowering, program, script);
    bool written = root != 0 && ta_ir_optimize(&lowering->ir, &root) &&
        ta_ir_represent(&lowering->ir) && ta_ir_rewrite(&lowering->ir, &root);
    /* A script's top level is a function of its own (ta_ir_emit_code); a module's is a tree of the
     * start's series, whose WebAssembly stays until its register code is linked (emit.c). */
    if (script) {
        body->function->bc_only = false;
        written = written && ta_ir_emit_code(&lowering->ir, body, root);
        if (written) ta_write_byte(&body->writer, TA_OP_END);
    } else {
        written = written && ta_ir_emit(&lowering->ir, body, root);
    }
    written = ta_body_written(body) && written && lowering->compilation->status == TA_TINYSCRIPT_OK;
    bool registers = lowering->program->target == TA_TINYSCRIPT_TARGET_DEFAULT ||
        lowering->program->target == TA_TINYSCRIPT_TARGET_BYTECODE;
    if (written && !script && body->bc_series && !ta_ir_emit_bc(&lowering->ir, body, root) && registers) {
        if (lowering->compilation->status == TA_TINYSCRIPT_OK)
            ta_fail(lowering->compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"function exceeds the register bytecode frame limit",
                    lowering->place->source_index, lowering->place->offset, {0}});
        written = false;
    }
    written = written && lowering->compilation->status == TA_TINYSCRIPT_OK; /* A workspace too small for its register code. */
    body->place = saved;
    ta_ir_end(&lowering->ir);
    if (arena->capacity == bottom || arena->capacity == lowering->grown_low) arena->capacity = top;
    return written;
}

/* Where a top level is lowered to: the body, and whether it is a script's. */
typedef struct {
    ta_place *reader;
    ta_body *body;
    bool script;
} ta_module_target;

static bool ta_module_lower(const ta_tree_unit *unit, const ta_module_target *target)
{
    ta_place *reader = target->reader;
    ta_body *body = target->body;
    const ta_source_facts *facts = reader->source;
    uint32_t source = reader->source_index;
    if (facts->tree_facts == NULL || !ta_tree_hold(unit, source))
        return reader->compilation->status != TA_TINYSCRIPT_OK ? false : ta_error(reader, "internal lowering error: syntax tree unavailable");
    ta_tree_source *held = ta_tree_held(unit);
    ta_tree_bug error = {reader, &held->syntax, NULL, body->function};
    tinyparse_tree_cursor_storage program;
    tinyparse_tree_cursor_init(&program, held->syntax.tree);
    const ta_tree_case *cases[TA_GRAMMAR_SYMBOL_COUNT];
    ta_tree_case_table(cases);
    ta_compilation *compilation = unit->compilation;
    ta_emission_mark mark = ta_mark_emission(body);
    ta_tree_widening widening = {0};
    ta_tree_lowering lowering;
    const ta_place entered = *reader;
    uint32_t first = body->function->parameter_count + body->function->local_count;
    bool tried_dynamic = false;
    for (;;) {
        *reader = entered;
        lowering = (ta_tree_lowering){.compilation = compilation, .program = body->program, .body = body, .place = reader,
            .syntax = &held->syntax, .resolved = &facts->tree_facts->resolved, .function = TA_RESOLVE_NONE,
            .text = {compilation->sources[source].text.data, compilation->sources[source].text.length}, .cases = cases,
            .value_capacity = TA_MODULE_VALUES, .widening = &widening};
        widening.asked = false;
        if (ta_module_attempt(&lowering, &program, target->script)) {
            uint32_t end = body->function->parameter_count + body->function->local_count, last = body->module_spare_count;
            if (first == end) return true;
            if (last && body->module_spare[last - 1].end == first) body->module_spare[last - 1].end = end;
            else {
                if (last == TA_MODULE_SPARE_RANGES) --last;
                body->module_spare[last].first = first;
                body->module_spare[last].end = end;
                body->module_spare_count = last + 1;
            }
            return true;
        }
        if (compilation->status != TA_TINYSCRIPT_OK && compilation->status != TA_TINYSCRIPT_UNSUPPORTED) return false;
        ta_restore_emission(body, &mark);
        ta_tree_outcome outcome = ta_tree_classify_failure(&lowering);
        if (outcome == TA_TREE_OUTCOME_LIMIT) {
            if (lowering.ir.exhausted) return ta_tree_exhausted(reader, &lowering, &program);
            if (body->program->output_full) { /* The code ran out of room: a LIMIT, which compiler.c names, as for a function. */
                compilation->status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            if (lowering.early) {
                compilation->status = TA_TINYSCRIPT_OK;
                reader->offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&lowering.refused);
                return ta_tree_report(reader, &lowering);
            }
            return ta_tree_bug_at(&error, lowering.has_refused ? &lowering.refused : &program);
        }
        if (outcome == TA_TREE_OUTCOME_EARLY || outcome == TA_TREE_OUTCOME_UNSUPPORTED) {
            compilation->status = TA_TINYSCRIPT_OK;
            reader->offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&lowering.refused);
            return ta_tree_report(reader, &lowering);
        }
        compilation->status = TA_TINYSCRIPT_OK;
        *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
        if (outcome == TA_TREE_OUTCOME_WIDEN) continue;
        if (!tried_dynamic) {
            tried_dynamic = true;
            widening.all = true;
            widening.result = true;
            widening.generic_math = true;
            continue;
        }
        break;
    }
    return ta_tree_bug_at(&error, lowering.has_refused ? &lowering.refused : &program);
}

bool ta_tree_module(const ta_tree_unit *unit, ta_place *reader, ta_body *body)
{
    return ta_module_lower(unit, &(ta_module_target){reader, body, false});
}

bool ta_tree_script(const ta_tree_unit *unit, ta_place *reader, ta_body *body)
{
    /* A Script compiled at run time for its completion value returns it (ta_module_build). */
    bool completes = reader->compilation->wrapped.script_completes && !body->function->declarations_only;
    body->function->result_type = completes ? TA_DYNAMIC : TA_VOID;
    return ta_module_lower(unit, &(ta_module_target){reader, body, true});
}

/* ---- import()'s bodies (ta_plan_dynamic_imports). */

/* The link error of a module in the graph an evaluator evaluates (the module, and what it imports that
 * the start leaves, and the module a deferred module defers, which is linked though not evaluated),
 * or NULL. A module of the graph that does not load (an import naming no module) is its error before
 * any link error, as loading the graph precedes linking it (16.2.1.5.1): *load is then true. */
static const char *ta_tree_graph_link_error(const ta_program *program, uint32_t module, bool *load)
{
    if (load) *load = false;
    uint32_t sources = program->source_capacity;
    bool *seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    uint32_t *work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *work, _Alignof(uint32_t));
    if (!seen || !work) return NULL;
    ta_zero(seen, sources);
    uint32_t pending = 0;
    work[pending++] = module;
    seen[module] = true;
    const char *failure = NULL;
    while (pending) {
        const ta_module_plan *plan = &program->plans[work[--pending]];
        if (plan->has_early && plan->unloaded != TA_TINYSCRIPT_OK) {
            if (load) *load = true;
            return plan->early.message;
        }
        if (plan->link_error && !failure) failure = plan->link_error;
        if (plan->deferred && !seen[plan->deferred - 1]) { seen[plan->deferred - 1] = true; work[pending++] = plan->deferred - 1; }
        for (const ta_dependency *d = plan->dependency; d; d = d->next)
            if (!seen[d->source] && program->plans[d->source].evaluated) { seen[d->source] = true; work[pending++] = d->source; }
    }
    return failure;
}

/* An evaluator's error, thrown: a TypeError for a module the request lacks, a SyntaxError for a
 * graph that does not link. */
typedef struct {
    uint32_t kind;
    const char *message;
} ta_evaluator_error;

static uint32_t ta_evaluator_throw(ta_emitter at, ta_ir *ir, ta_evaluator_error error)
{
    uint32_t offset;
    if (!ta_intern_string(at, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text(error.message)}}, &offset)) return 0;
    at.body->program->exception_tag = true;
    return ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = (int32_t)error.kind, .message = (int32_t)offset});
}

/* A flag global set to true. */
static uint32_t ta_tree_flag_set(ta_ir *ir, uint32_t global)
{
    return ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = global - 1, .variable = TA_BOOLEAN,
        .value = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN})});
}

static uint32_t ta_tree_flag_get(ta_ir *ir, uint32_t global)
{
    return ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = global - 1, .type = TA_BOOLEAN});
}

/* A deferred module's ready function (TA_EVALUATOR_READY): whether a read of its deferred namespace
 * may evaluate it now (EnsureDeferredNamespaceEvaluation): it is evaluated, or no module it reaches,
 * itself included, is evaluating or has a top-level await and is not evaluated
 * (ReadyForSyncExecution). Each module's two flags (ta_plan_dynamic_imports) tell its state. */
static uint32_t ta_tree_ready(ta_ir *ir, const ta_program *program, ta_place module)
{
    uint32_t sources = module.compilation->source_count, target = module.source_index;
    bool *seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    uint32_t *work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *work, _Alignof(uint32_t));
    if (!seen || !work) return 0;
    ta_zero(seen, sources);
    uint32_t yes = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN}), 0);
    uint32_t done = ta_ir_return(ir, (ta_ir_return_fields){.value = yes});
    uint32_t steps = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
    ta_ir_attach(ir, steps, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_tree_flag_get(ir, program->plans[target].finished),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&done, 1}})}));
    uint32_t pending = 0;
    work[pending++] = target;
    seen[target] = true;
    while (pending) {
        const ta_module_plan *plan = &program->plans[work[--pending]];
        uint32_t unfinished = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN,
            .operand = ta_tree_flag_get(ir, plan->finished)});
        uint32_t busy = plan->awaits ? unfinished : ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_AND,
            .type = TA_BOOLEAN, .left = ta_tree_flag_get(ir, plan->entered), .right = unfinished});
        uint32_t no = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_box(ir,
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN}), 0)});
        ta_ir_attach(ir, steps, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = busy,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&no, 1}})}));
        for (const ta_dependency *dep = plan->dependency; dep; dep = dep->next)
            if (!seen[dep->source]) { seen[dep->source] = true; work[pending++] = dep->source; }
    }
    ta_ir_attach(ir, steps, ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN}), 0));
    return ir->failed ? 0 : steps;
}

/* An evaluator's result: an async one's settles its promise (body->generator set). */
static uint32_t ta_tree_evaluated(ta_ir *ir, const ta_body *body, uint32_t value)
{
    if (body->generator == 0) return value;
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = body->generator - 1, .type = TA_BOOLEAN}), value};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_RETURN,
        .type = TA_DYNAMIC, .arguments = {arguments, 2}});
}

uint32_t ta_tree_evaluator_value(ta_ir *ir, ta_program *program, uint32_t definition)
{
    if (!ta_address_definition(program, definition)) return 0;
    int32_t slot = (int32_t)(TA_FIRST_GUEST_SLOT + definition);
    uint32_t value = !program->linked ? ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_FUNCTION}) :
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
            .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_BOOLEAN}),
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})}, 2}});
    return ta_ir_box(ir, value, 0);
}

/* An evaluator: unless its flag says the module is evaluated, it marks it so (before its
 * dependencies, which closes a cycle as InnerModuleEvaluation does), runs the evaluators of the
 * dependencies the start leaves, then the module's steps. Then it returns the namespace object when
 * the module is a namespace module, else undefined. The refusal traps. Each part is a tree of its
 * own, so the evaluator has register code as every function has. */
bool ta_tree_evaluator(const ta_tree_unit *unit, ta_place *reader, ta_body *body)
{
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    ta_program *program = body->program;
    ta_emitter at = {reader, body};
    if (!ta_bc_series_open(body, &unit->compilation->arena)) return false;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_DYNAMIC);
    uint32_t root;
    const char *failure = NULL;
    bool load = false;
    if (source->evaluator == TA_EVALUATOR_MISSING) {
        root = ta_evaluator_throw(at, ir, (ta_evaluator_error){TA_ERROR_TYPEERROR, "import() names a module that does not exist"});
    } else if (source->evaluator == TA_EVALUATOR_REFUSAL) {
        root = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
    } else if (source->evaluator == TA_EVALUATOR_READY) {
        if ((root = ta_tree_ready(ir, program, (ta_place){reader->compilation, NULL, source->source, 0})) == 0) return false;
    } else if ((failure = ta_tree_graph_link_error(program, source->source, &load)) != NULL) {
        /* Its graph does not link: the import() rejects before anything is evaluated. A namespace
         * module's descriptor still names its function exports' slots. */
        for (const ta_namespace_plan *named = program->namespaces; named; named = named->next)
            if (named->module == source->source && !ta_tree_namespace_addresses(program, named)) return false;
        root = ta_evaluator_throw(at, ir, (ta_evaluator_error){load ? TA_ERROR_TYPEERROR : TA_ERROR_SYNTAXERROR, failure});
    } else {
        uint32_t module = source->source;
        const ta_module_plan *plan = &program->plans[module];
        /* A namespace module's evaluator returns its namespace object, a deferred module's
         * ("<name>#deferred") its deferred namespace object. */
        ta_bytes name = reader->compilation->sources[module].name, deferred = ta_text("#deferred");
        bool returns = program->namespace_target[module] || (name.length > deferred.length &&
            ta_equal((ta_bytes){name.data + name.length - deferred.length, deferred.length}, deferred));
        const ta_module_binding *namespace = returns ? ta_own_binding(program, module, ta_text("namespace")) : NULL;
        /* An async evaluator (ta_async_evaluators) runs in its generic entry, as an async function's body
         * does: its start, then the steps, which may await, and its result settles its promise. */
        bool async = source->async;
        if (async && !body->generic_source) {
            if (!ta_start_write(&tree, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}))) return false;
            ta_write_byte(&body->writer, TA_OP_END);
            (void)ta_bc_series_close(body);
            return ta_body_written(body);
        }
        if (async) {
            ta_function *fn = body->function;
            uint32_t self = ta_frame_local(program->scratch, fn, TA_BOOLEAN);
            if (self == UINT32_MAX || ta_frame_local(program->scratch, fn, TA_DYNAMIC) != self + 1 ||
                ta_frame_local(program->scratch, fn, TA_BOOLEAN) != self + 2) return false;
            body->generator = self + 1;
            uint32_t argument = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
            uint32_t started = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ASYNC_START,
                .type = TA_BOOLEAN, .arguments = {&argument, 1}});
            if (!ta_start_write(&tree, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = self, .variable = TA_BOOLEAN, .value = started})))
                return false;
            ir = ta_start_begin(&tree, body, TA_DYNAMIC);
        }
        uint32_t self = (uint32_t)(source - program->functions) + 1;
        bool synchronous = plan->synchronous == self;
        if (plan->steps == self) {
            /* The steps' function (ta_deferred_evaluators): the steps alone, which both evaluators call. */
            ta_place place = {reader->compilation, program->sources[module], module, 0};
            ta_ir_end(ir);
            if (plan->first && !ta_module_lower(unit, &(ta_module_target){&place, body, false})) return false;
            ir = ta_start_begin(&tree, body, TA_DYNAMIC);
            namespace = NULL;
        } else if (plan->evaluated) {
            /* Evaluated already: it returns at once; else it marks itself, then runs its dependencies. */
            uint32_t value = !namespace ?
                ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}) :
                ta_ir_box(ir, ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = namespace->index, .type = namespace->type}), 0);
            uint32_t returned = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_tree_evaluated(ir, body, value)});
            uint32_t steps[2];
            uint32_t count = 0;
            steps[count++] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
                .condition = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = plan->evaluated - 1, .type = TA_BOOLEAN}),
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&returned, 1}})});
            steps[count++] = ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = plan->evaluated - 1, .variable = TA_BOOLEAN,
                .value = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN})});
            uint32_t block = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, count}});
            if (plan->entered) ta_ir_attach(ir, block, ta_tree_flag_set(ir, plan->entered));
            /* Each dependency in order: an async one's evaluation is started (asyncEvaluate, once for
             * every importer), a synchronous one's run; then each started one is awaited. */
            uint32_t first_started = UINT32_MAX, started_count = 0;
            for (const ta_dependency *d = plan->dependency; d; d = d->next) {
                if (!program->plans[d->source].evaluated) continue;
                uint32_t evaluator = program->plans[d->source].evaluator;
                const ta_module_plan *dependency = &program->plans[d->source];
                if (synchronous) {
                    /* A synchronous evaluator's: one that awaits is settled before a deferred
                     * namespace's read may evaluate this, and one awaiting it has a synchronous one. */
                    if (dependency->awaits || dependency->eager) continue;
                    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                        .definition = (dependency->synchronous ? dependency->synchronous : evaluator) - 1, .type = TA_DYNAMIC});
                    ta_ir_attach(ir, block, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
                    continue;
                }
                /* In an import cycle the start evaluates, an edge back to a module entered before this
                 * one is not waited for: the cycle's own order runs it (InnerModuleEvaluation). */
                if (plan->eager && dependency->eager && dependency->cycle == plan->cycle && dependency->order >= plan->order) continue;
                /* A dependency in a cycle this module is outside of is done once its whole cycle is:
                 * the module the cycle was entered at too ([[CycleRoot]]). */
                uint32_t awaited[2] = {evaluator, 0};
                if (dependency->eager && dependency->cycle != d->source + 1 && dependency->cycle != plan->cycle)
                    awaited[1] = program->plans[dependency->cycle - 1].evaluator;
                for (uint32_t which = 0; which < 2 && async && program->functions[evaluator - 1].async; ++which) {
                    if (awaited[which] == 0) continue;
                    /* One in an import cycle of async evaluators this module is outside of: the
                     * cycle's root's promise (ta_async_cycles). */
                    uint32_t cycle = which == 0 && dependency->async_cycle && dependency->async_cycle != plan->async_cycle ?
                        program->plans[dependency->async_cycle - 1].evaluator : 0;
                    uint32_t helper = program->evaluate_helper ? ta_find_function(program, program->evaluate_helper - 1,
                        cycle ? ta_text("cycleEvaluate") : ta_text("asyncEvaluate")) : UINT32_MAX;
                    uint32_t local = ta_frame_local(program->scratch, body->function, TA_DYNAMIC);
                    uint32_t arguments[2] = {ta_tree_evaluator_value(ir, program, awaited[which] - 1),
                        cycle ? ta_tree_evaluator_value(ir, program, cycle - 1) : 1};
                    if (helper == UINT32_MAX || local == UINT32_MAX || arguments[0] == 0 || arguments[1] == 0 ||
                        (first_started != UINT32_MAX && local != first_started + started_count)) return false;
                    if (first_started == UINT32_MAX) first_started = local;
                    ++started_count;
                    ta_ir_attach(ir, block, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = local, .variable = TA_DYNAMIC,
                        .value = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper, .type = TA_DYNAMIC,
                            .arguments = {arguments, cycle ? 2u : 1u}})}));
                }
                if (async && program->functions[evaluator - 1].async) continue;
                /* An eager one (ta_plan_async_start) the start has settled before this can run. */
                if (program->plans[d->source].eager) continue;
                uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = evaluator - 1, .type = TA_DYNAMIC});
                ta_ir_attach(ir, block, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
            }
            for (uint32_t i = 0; i < started_count; ++i)
                ta_ir_attach(ir, block, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_awaited(ir, body,
                    ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = first_started + i, .type = TA_DYNAMIC}))}));
            if (!ta_start_write(&tree, block)) return false;
            ta_place place = {reader->compilation, program->sources[module], module, 0};
            if (plan->steps) {
                ir = ta_start_begin(&tree, body, TA_VOID);
                uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = plan->steps - 1, .type = TA_DYNAMIC});
                if (!ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}))) return false;
            } else if (plan->first && !ta_module_lower(unit, &(ta_module_target){&place, body, false})) return false;
            if (plan->finished) {
                ir = ta_start_begin(&tree, body, TA_VOID);
                if (!ta_start_write(&tree, ta_tree_flag_set(ir, plan->finished))) return false;
            }
            ir = ta_start_begin(&tree, body, TA_DYNAMIC);
        }
        root = ta_tree_evaluated(ir, body, !namespace ?
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}) :
            ta_ir_box(ir, ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = namespace->index, .type = namespace->type}), 0));
    }
    if (!ta_start_write(&tree, root)) return false;
    ta_write_byte(&body->writer, TA_OP_END);
    (void)ta_bc_series_close(body);
    return ta_body_written(body);
}

/* A definition as a value: its one closure (ta_tree_function_value's). */
static uint32_t ta_tree_definition_value(ta_tree_lowering *lowering, uint32_t definition, uint32_t site)
{
    ta_program *program = lowering->program;
    if (!ta_address_definition(program, definition)) return 0;
    ta_ir *ir = &lowering->ir;
    int32_t slot = (int32_t)(TA_FIRST_GUEST_SLOT + definition);
    uint32_t value = !program->linked ? ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_FUNCTION}) :
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
            .site = site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_BOOLEAN}),
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})}, 2}});
    return ta_ir_box(ir, value, site);
}

/* The import() a node is, as the inventory recorded it; NULL for none. */
static const ta_dynamic_import *ta_tree_dynamic_import(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_program *program = lowering->program;
    uint32_t source = lowering->place->source_index;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    const ta_dynamic_import *entry = program->dynamic_imports;
    while (entry && (entry->source != source || entry->offset != start)) entry = entry->next;
    if (!entry || !program->import_helper || !program->import_refusal) return NULL;
    if (entry->namespace >= TA_IMPORT_SOURCE) return program->import_missing ? entry : NULL;
    return program->plans[entry->namespace].evaluator ? entry : NULL;
}

/* import(expression, options) of a computed specifier: computedImport(the specifier, this module's
 * name, the names of the modules it can name and their namespace modules' evaluators (for import.defer(),
 * their deferred modules', whose evaluators return deferred namespace objects) in two arrays, the
 * refusal, the options, the missing module's evaluator), which resolves the specifier when it
 * runs (the helper's text, imports.c). The arrays are made at each call: import() is rare. */
typedef struct { uint32_t specifier, options, site; bool defer; } ta_tree_computed_call;

/* The evaluator of a computed import()'s choice for target: its namespace module's, or for
 * import.defer() its deferred module's (ta_computed_import_targets); 0 for none. */
static uint32_t ta_tree_computed_evaluator(const ta_program *program, const ta_tree_computed_call *call, uint32_t module)
{
    if (!call->defer) return program->plans[module].evaluator;
    uint32_t target = program->namespace_target[module];
    for (uint32_t deferred = 0; deferred < program->source_capacity; ++deferred)
        if (program->plans[deferred].deferred == target) return program->plans[deferred].evaluator;
    return 0;
}

/* A computed import()'s operands besides the specifier, the referrer and the options: the two arrays,
 * how many of their modules link (the rest reject with a link error), the refusal and the missing
 * module's evaluator; every field 0 when one fails. */
typedef struct { uint32_t names, evaluators, linked, refuse, missing; } ta_tree_import_tables;

static ta_tree_import_tables ta_tree_import_tables_of(ta_tree_lowering *lowering, const ta_tree_computed_call *call)
{
    ta_program *program = lowering->program;
    ta_compilation *compilation = lowering->compilation;
    ta_ir *ir = &lowering->ir;
    uint32_t site = call->site;
    ta_tree_import_tables none = {0};
    uint32_t tables[2] = {
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY, .site = site}),
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY, .site = site})};
    /* The modules whose graphs link first, then those whose import() rejects with a link error,
     * which evaluates nothing (as a literal import() of one passes missing): linked counts the first. */
    uint32_t linked = 0;
    for (uint32_t step = 0; step < 2 * compilation->source_count; ++step) {
        uint32_t pass = step / compilation->source_count, module = step % compilation->source_count;
        uint32_t target = program->namespace_target[module];
        if (!target || !program->plans[module].evaluator || (ta_tree_graph_link_error(program, module, NULL) != NULL) != (pass == 1)) continue;
        ta_bytes name = compilation->sources[target - 1].name;
        if ((name.length >= 11 && ta_equal((ta_bytes){name.data, 11}, ta_text("tinyscript:"))) ||
            (name.length >= 5 && ta_equal((ta_bytes){name.data + name.length - 5, 5}, ta_text(".json")))) continue;
        uint32_t evaluator = ta_tree_computed_evaluator(program, call, module);
        if (evaluator == 0) continue;
        linked += pass == 0;
        uint32_t items[2] = {ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_WORD, .text = name}, site),
            ta_tree_definition_value(lowering, evaluator - 1, site)};
        for (uint32_t i = 0; i < 2; ++i) {
            if (items[i] == 0) return none;
            tables[i] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND,
                .type = TA_ARRAY, .site = site, .arguments = {(uint32_t[]){tables[i], items[i]}, 2}});
        }
    }
    ta_tree_import_tables made = {ta_ir_box(ir, tables[0], site), ta_ir_box(ir, tables[1], site),
        ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = linked}), site),
        ta_tree_definition_value(lowering, program->import_refusal - 1, site),
        ta_tree_definition_value(lowering, program->import_missing - 1, site)};
    return made.refuse == 0 || made.missing == 0 ? none : made;
}

/* The referrer of an import() in the source being lowered: its name. */
static uint32_t ta_tree_import_referrer(ta_tree_lowering *lowering, uint32_t site)
{
    return ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_WORD,
        .text = lowering->compilation->sources[lowering->place->source_index].name}, site);
}

static bool ta_tree_computed_import(ta_tree_lowering *lowering, ta_tree_computed_call call)
{
    ta_program *program = lowering->program;
    ta_ir *ir = &lowering->ir;
    uint32_t specifier = call.specifier, site = call.site;
    uint32_t helper = ta_find_function(program, program->import_helper - 1, ta_text("computedImport"));
    if (helper == UINT32_MAX) return false;
    ta_tree_import_tables tables = ta_tree_import_tables_of(lowering, &call);
    uint32_t arguments[8] = {ir->nodes[specifier].type == TA_DYNAMIC ? specifier : ta_ir_box(ir, specifier, site),
        ta_tree_import_referrer(lowering, site), tables.names, tables.evaluators, tables.linked, tables.refuse, call.options,
        tables.missing};
    for (uint32_t i = 0; i < 8; ++i) if (arguments[i] == 0) return false;
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper,
        .type = program->functions[helper].result_type, .site = site, .arguments = {arguments, 8}}));
}

uint32_t ta_tree_eval_importer(ta_tree_lowering *lowering, uint32_t site)
{
    ta_program *program = lowering->program;
    ta_ir *ir = &lowering->ir;
    uint32_t helper = ta_find_function(program, program->import_helper - 1, ta_text("evalImporter"));
    if (helper == UINT32_MAX) return 0;
    ta_tree_import_tables tables = ta_tree_import_tables_of(lowering, &(ta_tree_computed_call){.site = site});
    uint32_t arguments[6] = {ta_tree_import_referrer(lowering, site), tables.names, tables.evaluators, tables.linked,
        tables.refuse, tables.missing};
    for (uint32_t i = 0; i < 6; ++i) if (arguments[i] == 0) return 0;
    uint32_t made = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper,
        .type = program->functions[helper].result_type, .site = site, .arguments = {arguments, 6}});
    return ir->nodes[made].type == TA_DYNAMIC ? made : ta_ir_box(ir, made, site);
}

/* Whether import() at the node is a direct eval's code's (ta_read_dynamic_import reads none): it calls
 * the importer its caller passed (ta_tree_eval_import). */
static bool ta_tree_eval_code_import(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage phase = *node;
    return lowering->program->linked && lowering->compilation->wrapped.direct &&
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_phase, &phase);
}

/* import(specifier, options) in a direct eval's code: $tinyscript$import(specifier, options), the
 * importer of the script or module that made the eval (ta_tree_eval_importer), which resolves the
 * specifier against that source's name, as GetActiveScriptOrModule answers for eval code (ECMA-262
 * 19.2.1.1 PerformEval: the eval's context takes its caller's ScriptOrModule). Code whose caller passed
 * none (a module's top level, where eval is refused) cannot import. */
static bool ta_tree_eval_import(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_ir_children values)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node), arity = lowering->program->arity;
    uint32_t importer = ta_tree_read(lowering, &frame->node);
    if (importer == 0) return ta_tree_unsupported(lowering, &frame->node, "import() in eval code whose caller passed no importer");
    if (arity < values.count || arity + 3 > TA_MAX_OPERANDS) return ta_tree_unsupported(lowering, &frame->node, "import() in a program whose calls take fewer arguments");
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    arguments[0] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    arguments[1] = ir->nodes[importer].type == TA_DYNAMIC ? importer : ta_ir_box(ir, importer, site);
    for (uint32_t index = 0; index < arity; ++index) {
        uint32_t value = index < values.count ? values.nodes[index] :
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        arguments[2 + index] = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
    }
    arguments[2 + arity] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)values.count, .type = TA_BOOLEAN});
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
        .type = TA_DYNAMIC, .site = site, .arguments = {arguments, arity + 3}}));
}

/* import(specifier, options): its arguments evaluated in order, as ImportCall's are. */
static bool ta_tree_import_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (!ta_tree_dynamic_import(lowering, &frame->node) && !ta_tree_eval_code_import(lowering, &frame->node))
        return ta_tree_unsupported(lowering, &frame->node, "import() outside the inventory");
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_arguments;
    return true;
}

/* Then dynamicImport(the namespace module's evaluator, the refusal, the options, the type the
 * compilation resolved: 1 for json, 2 for text, 0 for none, and true for a missing module or 2 for an
 * async evaluator), a promise of the module's namespace object (the helper's text, imports.c). */
static bool ta_tree_import_call(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_program *program = lowering->program;
    const ta_dynamic_import *entry = ta_tree_dynamic_import(lowering, &frame->node);
    uint32_t helper = entry ? ta_find_function(program, program->import_helper - 1, ta_text("dynamicImport")) : UINT32_MAX;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (!entry && ta_tree_eval_code_import(lowering, &frame->node) && values.count >= 1 && values.count <= 2)
        return ta_tree_eval_import(lowering, frame, values);
    if (helper == UINT32_MAX || values.count < 1 || values.count > 2) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t options = values.count == 2 ? values.nodes[1] :
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (ir->nodes[options].type != TA_DYNAMIC) options = ta_ir_box(ir, options, site);
    if (entry->namespace == TA_IMPORT_COMPUTED) return ta_tree_computed_import(lowering, (ta_tree_computed_call){values.nodes[0], options, site, entry->type == 1});
    if (entry->namespace == TA_IMPORT_SOURCE && entry->type == 2) {
        uint32_t host = 0;
        while (host < lowering->compilation->source_count &&
               !ta_equal(lowering->compilation->sources[host].name, ta_text("tinyscript:module-source.ts"))) ++host;
        uint32_t made = host < lowering->compilation->source_count ? ta_find_function(program, host, ta_text("hostSource")) : UINT32_MAX;
        if (made == UINT32_MAX) return false;
        return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = made, .type = program->functions[made].result_type, .site = site}));
    }
    if (entry->namespace == TA_IMPORT_SOURCE) {
        uint32_t source_import = ta_find_function(program, program->import_helper - 1, ta_text("sourceImport"));
        uint32_t specifier = values.nodes[0];
        uint32_t arguments[2] = {ir->nodes[specifier].type == TA_DYNAMIC ? specifier : ta_ir_box(ir, specifier, site),
            ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = entry->type, .type = TA_BOOLEAN}), site)};
        return source_import != UINT32_MAX && ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = source_import, .type = program->functions[source_import].result_type, .site = site, .arguments = {arguments, 2}}));
    }
    /* A module the program lacks, or a graph that does not link: its rejection evaluated nothing. */
    bool missing = entry->namespace == TA_IMPORT_MISSING || ta_tree_graph_link_error(program, entry->namespace, NULL) != NULL;
    uint32_t evaluator = entry->namespace == TA_IMPORT_MISSING ? program->import_missing : program->plans[entry->namespace].evaluator;
    uint32_t ready = entry->namespace == TA_IMPORT_MISSING || missing ? 0 : program->plans[entry->namespace].ready;
    uint32_t arguments[6] = {
        ta_tree_definition_value(lowering, evaluator - 1, site),
        ta_tree_definition_value(lowering, program->import_refusal - 1, site),
        options,
        ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = entry->type}), site),
        !missing && program->functions[evaluator - 1].async ?
            ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 2}), site) :
            ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = missing, .type = TA_BOOLEAN}), site),
        ready ? ta_tree_definition_value(lowering, ready - 1, site) :
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})};
    if (!arguments[0] || !arguments[1] || !arguments[5]) return false;
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper,
        .type = program->functions[helper].result_type, .site = site, .arguments = {arguments, 6}}));
}

static const ta_tree_case ta_tree_module_rows[] = {
    {TA_GRAMMAR_import_expression, TA_TREE_WALKED, ta_tree_import_enter, ta_tree_import_call},
    {TA_GRAMMAR_kw_import, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_source, TA_TREE_WALKED, NULL, NULL}, /* import.source(): the phase, read by the inventory. */
    {TA_GRAMMAR_kw_defer, TA_TREE_WALKED, NULL, NULL}, /* import.defer(): the phase, read by the inventory. */
    {TA_GRAMMAR_kw_meta, TA_TREE_OPAQUE, NULL, NULL}, /* import.meta: read by its meta_property (ta_tree_import_meta). */
};
const ta_tree_cases ta_tree_module_cases = {ta_tree_module_rows, sizeof ta_tree_module_rows / sizeof ta_tree_module_rows[0]};

/* A string value of text, interned. */
static uint32_t ta_tree_meta_string(ta_tree_lowering *lowering, ta_bytes text)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body},
            (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = text}}, &offset)) return 0;
    ta_ir *ir = &lowering->ir;
    return ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}), 0);
}

/* import.meta.url (HostGetImportMetaProperties): the module's source name as a file URL whose path
 * is the name from the sources' root, each byte outside RFC 3986's unreserved set, "/" and
 * ":@" percent-encoded; a name that is a URL already (scheme://) as it is. Made at compile time,
 * so a module that never reads import.meta pays nothing. */
static uint32_t ta_tree_meta_url(ta_tree_lowering *lowering)
{
    ta_bytes name = lowering->compilation->sources[lowering->place->source_index].name;
    bool url = false;
    for (size_t i = 0; i + 2 < name.length && !url; ++i) {
        uint8_t c = name.data[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))
            url = c == ':' && i > 0 && name.data[i + 1] == '/' && name.data[i + 2] == '/';
        if (!url && c == ':') break;
    }
    if (url) return ta_tree_meta_string(lowering, name);
    size_t skip = 0;
    while (skip < name.length && name.data[skip] == '/') ++skip;
    uint8_t *text = ta_allocate(lowering->program->scratch, 8 + 3 * (name.length - skip), 1);
    if (text == NULL) return 0;
    static const char digits[] = "0123456789ABCDEF";
    size_t length = 8;
    ta_copy(text, "file:///", 8);
    for (size_t i = skip; i < name.length; ++i) {
        uint8_t c = name.data[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~' || c == '/' || c == ':' || c == '@';
        if (plain) { text[length++] = c; continue; }
        text[length++] = '%';
        text[length++] = (uint8_t)digits[c >> 4];
        text[length++] = (uint8_t)digits[c & 15];
    }
    return ta_tree_meta_string(lowering, (ta_bytes){text, length});
}

uint32_t ta_tree_import_meta(ta_tree_lowering *lowering, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    const ta_module_binding *binding = ta_own_binding(lowering->program, lowering->place->source_index, ta_import_meta_name);
    if (binding == NULL) return 0;
    uint32_t undefined = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    uint32_t made = ta_tree_native(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_CREATE, 1, site, (uint32_t[]){
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC})}});
    if (made == 0) return 0;
    uint32_t kept = ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = binding->index, .variable = TA_DYNAMIC, .site = site,
        .value = made});
    uint32_t key = ta_tree_meta_string(lowering, ta_text("url")), url = ta_tree_meta_url(lowering);
    if (key == 0 || url == 0) return 0;
    uint32_t written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
        ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = TA_DYNAMIC}), key, url}, 3}})});
    uint32_t unmade = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = TA_DYNAMIC}), .right = undefined});
    uint32_t first = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = unmade,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){kept, written}, 2}})});
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site, .body = {(uint32_t[]){first,
        ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = TA_DYNAMIC})}, 2}});
}
