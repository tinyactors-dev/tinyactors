#include "compiler-internal.h"
#include "lower-tree.h"

/* The block comes from the arena's top, below every earlier one: restoring
 * an emission lowers the arena's used bytes, never its top, so a table
 * grown inside a speculative emission keeps its block. The old block stays
 * until the compilation ends; doubling bounds what the copies leave. */
void *ta_take_top(ta_arena *arena, size_t bytes)
{
    size_t room = arena->capacity - arena->used;
    if (bytes > room) return NULL;
    size_t padding = (size_t)((uintptr_t)(arena->data + arena->capacity - bytes) & 7u);
    if (padding > room - bytes) return NULL;
    arena->capacity -= bytes + padding;
    return arena->data + arena->capacity;
}

void *ta_grow_table(ta_arena *arena, ta_bytes old, size_t bytes)
{
    if (bytes < old.length) return NULL;
    uint8_t *block = ta_take_top(arena, bytes);
    if (block == NULL) return NULL;
    if (old.length) ta_copy(block, old.data, old.length);
    ta_zero(block + old.length, bytes - old.length);
    return block;
}

typedef struct { const void *table; size_t entry; uint32_t used, count; } ta_table_growth;

/* One table of entry-sized entries, grown from used to count entries. */
static void *ta_grow_entries(ta_arena *arena, ta_table_growth growth)
{
    if (growth.count > SIZE_MAX / growth.entry) return NULL;
    return ta_grow_table(arena, (ta_bytes){growth.table, (size_t)growth.used * growth.entry},
                         (size_t)growth.count * growth.entry);
}

static uint32_t ta_doubled(uint32_t capacity, uint32_t count)
{
    uint32_t grown = capacity < 8 ? 8 : capacity;
    while (grown < count && grown <= UINT32_MAX / 2) grown *= 2;
    return grown < count ? count : grown;
}

bool ta_reserve_functions(ta_program *program, uint32_t count)
{
    if (count <= program->function_capacity) return true;
    uint32_t used = program->function_capacity, capacity = ta_doubled(used, count);
    ta_arena *arena = program->scratch;
    ta_function *functions = ta_grow_entries(arena, (ta_table_growth){program->functions, sizeof *functions, used, capacity});
    if (!functions) return false;
    program->functions = functions;
    program->function_capacity = capacity;
    return true;
}

bool ta_reserve_imports(ta_program *program, uint32_t count)
{
    if (count <= program->import_capacity) return true;
    uint32_t capacity = ta_doubled(program->import_capacity, count);
    ta_import *imports = ta_grow_entries(program->scratch,
        (ta_table_growth){program->imports, sizeof *imports, program->import_capacity, capacity});
    if (!imports) return false;
    program->imports = imports;
    program->import_capacity = capacity;
    return true;
}

bool ta_reserve_closures(ta_program *program, uint32_t count)
{
    if (count <= program->closure_capacity) return true;
    uint32_t capacity = ta_doubled(program->closure_capacity, count);
    ta_lexical **closures = ta_grow_entries(program->scratch,
        (ta_table_growth){program->closures, sizeof *closures, program->closure_capacity, capacity});
    if (!closures) return false;
    program->closures = closures;
    program->closure_capacity = capacity;
    return true;
}

/* Room for count sources: the request's, the host module, namespace
 * modules, resolved imports, and the visitors' slot past the last. */
bool ta_reserve_sources(ta_compilation *compilation, ta_program *program, uint32_t count)
{
    if (count <= program->source_capacity) return true;
    ta_arena *arena = &compilation->arena;
    uint32_t used = program->source_capacity, capacity = ta_doubled(used, count);
    ta_source_facts *facts = ta_grow_table(arena, (ta_bytes){0}, (size_t)(capacity - used) * sizeof *facts);
    ta_tinyscript_source *sources = ta_grow_entries(arena, (ta_table_growth){compilation->sources, sizeof *sources, used, capacity});
    ta_source_facts **scanned = ta_grow_entries(arena, (ta_table_growth){program->sources, sizeof *scanned, used, capacity});
    ta_module_plan *plans = ta_grow_entries(arena, (ta_table_growth){program->plans, sizeof *plans, used, capacity});
    uint32_t *modules = ta_grow_entries(arena, (ta_table_growth){program->modules, sizeof *modules, used, capacity});
    bool *wanted = ta_grow_entries(arena, (ta_table_growth){program->wanted, sizeof *wanted, used, capacity});
    uint32_t *namespace_module = ta_grow_entries(arena, (ta_table_growth){program->namespace_module, sizeof(uint32_t), used, capacity});
    uint32_t *namespace_target = ta_grow_entries(arena, (ta_table_growth){program->namespace_target, sizeof(uint32_t), used, capacity});
    if (!facts || !sources || !scanned || !plans || !modules || !wanted || !namespace_module || !namespace_target) return false;
    for (uint32_t index = used; index < capacity; ++index) scanned[index] = &facts[index - used];
    compilation->sources = sources;
    program->sources = scanned;
    program->plans = plans;
    program->modules = modules;
    program->wanted = wanted;
    program->namespace_module = namespace_module;
    program->namespace_target = namespace_target;
    program->source_capacity = capacity;
    return true;
}

/* Once the closures are known: a mark per definition and closure for
 * taking its address, and the table slots its generic entry may take. */
static bool ta_size_definitions(ta_program *program)
{
    uint32_t definitions = program->definitions + program->closure_count;
    program->addressed = ta_allocate(program->scratch, (size_t)definitions + 1, _Alignof(bool));
    program->table_functions = ta_allocate(program->scratch,
        ((size_t)definitions + TA_FIRST_GUEST_SLOT) * sizeof(uint32_t), _Alignof(uint32_t));
    if (!program->addressed || !program->table_functions) return false;
    ta_zero(program->addressed, (size_t)definitions + 1);
    ta_zero(program->table_functions, ((size_t)definitions + TA_FIRST_GUEST_SLOT) * sizeof(uint32_t));
    return ta_reserve_functions(program, program->function_count);
}

typedef struct { uint32_t index; uint32_t position; } ta_pending_body;

/* The resolve pass's tables of a definition's source, and its function's index there (TA_RESOLVE_NONE
 * for a script's entry or a function no tree holds). */
static uint32_t ta_definition_function(const ta_program *program, const ta_function *function, const ta_resolved_source **resolved)
{
    const ta_source_facts *facts = program->sources[function->source];
    *resolved = NULL;
    if (function->script || facts->tree_facts == NULL) return TA_RESOLVE_NONE;
    *resolved = &facts->tree_facts->resolved;
    return function->resolved - 1;
}

static bool ta_name_byte(uint8_t byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        byte == '_' || byte == '$' || byte >= 0x80;
}

static bool ta_space_byte(uint8_t byte)
{
    return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}

/* A reference in a function's text: the source's text, the function, and the reference's extent. */
typedef struct {
    ta_bytes text;
    const ta_program *program;
    const ta_function *function;
} ta_parameter_site;

/* Whether the parameter whose reference spans [start, end) is passed on as it is: called (b(...)), or
 * a whole argument of a call or a construction (new Int32Array(b), new Map(b), o.m(b), g(b)) whose
 * callee is not a function of the program, whose own parameters say what it takes. Read from the
 * text: the argument's neighbours, and the callee before the parenthesis that opens its list. */
static bool ta_passed_on(const ta_parameter_site *site, size_t start, size_t end)
{
    ta_bytes text = site->text;
    size_t after = end;
    while (after < text.length && ta_space_byte(text.data[after])) ++after;
    if (after < text.length && text.data[after] == '(') return true;
    if (after + 2 < text.length && text.data[after] == '?' && text.data[after + 1] == '.' && text.data[after + 2] == '(') return true;
    if (after >= text.length || (text.data[after] != ')' && text.data[after] != ',')) return false;
    size_t before = start;
    while (before > 0 && ta_space_byte(text.data[before - 1])) --before;
    if (before == 0 || (text.data[before - 1] != '(' && text.data[before - 1] != ',')) return false;
    /* The parenthesis that opens the list: brackets the arguments before it open and close are skipped. */
    uint32_t depth = 0;
    size_t open = before;
    while (open > site->function->body) {
        uint8_t byte = text.data[--open];
        if (byte == ')' || byte == ']' || byte == '}') ++depth;
        else if ((byte == '(' || byte == '[' || byte == '{') && depth-- == 0) break;
    }
    if (open <= site->function->body || text.data[open] != '(') return false;
    size_t callee_end = open;
    while (callee_end > 0 && ta_space_byte(text.data[callee_end - 1])) --callee_end;
    if (callee_end == 0) return false;
    uint8_t last = text.data[callee_end - 1];
    if (last == ')' || last == ']') return true; /* f()(b), a[i](b): a callee the program computes. */
    if (!ta_name_byte(last)) return false; /* (b), a parenthesized expression. */
    size_t callee_start = callee_end;
    while (callee_start > 0 && ta_name_byte(text.data[callee_start - 1])) --callee_start;
    ta_bytes callee = {text.data + callee_start, callee_end - callee_start};
    static const char *const keywords[] = {"if", "while", "for", "switch", "return", "typeof", "void", "delete",
        "await", "yield", "in", "of", "instanceof", "case", "do", "else", "throw", "catch", "with", "function"};
    for (size_t k = 0; k < sizeof keywords / sizeof *keywords; ++k)
        if (ta_equal(callee, ta_text(keywords[k]))) return false;
    size_t mark = callee_start;
    while (mark > 0 && ta_space_byte(text.data[mark - 1])) --mark;
    bool member = mark > 0 && text.data[mark - 1] == '.';
    /* Math's functions and Number convert their argument to a number, as the parameter's type does. */
    if (!member && ta_equal(callee, ta_text("Number"))) return false;
    if (member && mark >= 5 && ta_equal((ta_bytes){text.data + mark - 5, 4}, ta_text("Math")) &&
        (mark == 5 || !ta_name_byte(text.data[mark - 6]))) return false;
    bool construct = mark >= 3 && ta_equal((ta_bytes){text.data + mark - 3, 3}, ta_text("new")) &&
        (mark == 3 || !ta_name_byte(text.data[mark - 4]));
    return member || construct || ta_named_function(site->program, site->function->source, callee) == UINT32_MAX;
}

/* A property access accepts an arbitrary receiver. Inferring a numeric export ABI from a parameter
 * the function's own code reads a member of (p.x, p[i]) would reject records at the host boundary
 * just because Number also has prototype methods: such a parameter is dynamic. So is one the code
 * passes on to what takes any value (ta_passed_on). */
static void ta_widen_parameters(const ta_compilation *compilation, const ta_program *program, ta_function *function)
{
    const ta_resolved_source *resolved;
    uint32_t own = ta_definition_function(program, function, &resolved);
    if (own == TA_RESOLVE_NONE || !function->inferred_parameters) return;
    ta_bytes text = compilation->sources[function->source].text;
    for (uint32_t r = 0; r < resolved->reference_count; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->function != own || reference->start < function->body) continue;
        for (uint32_t j = 0; j < function->parameter_count; ++j) {
            ta_bytes name = function->parameters[j];
            size_t after = (size_t)reference->start + name.length;
            if (!(function->inferred_parameters & (1u << j)) || after > text.length ||
                !ta_equal((ta_bytes){text.data + reference->start, name.length}, name)) continue;
            while (after < text.length && (text.data[after] == ' ' || text.data[after] == '\t' ||
                                           text.data[after] == '\n' || text.data[after] == '\r')) ++after;
            bool start_ok = reference->start == 0 || !ta_name_byte(text.data[reference->start - 1]);
            bool end_ok = (size_t)reference->start + name.length >= text.length || !ta_name_byte(text.data[reference->start + name.length]);
            if (!start_ok || !end_ok) continue;
            if ((after < text.length && (text.data[after] == '.' || text.data[after] == '[')) ||
                (function->exported && ta_passed_on(&(ta_parameter_site){text, program, function}, reference->start, (size_t)reference->start + name.length)))
                function->parameter_types[j] = TA_DYNAMIC;
        }
    }
}

/* The next function a body calls by name that must be compiled before it: one whose result or
 * parameters are inferred, or whose annotated scalar result can still widen to a tagged value when
 * its body returns one. position walks the source's calls. */
typedef struct { const bool *active; uint32_t *position; } ta_callee_search;

static uint32_t ta_next_callee(const ta_program *program, const ta_function *function, ta_callee_search search)
{
    const ta_resolved_source *resolved;
    uint32_t own = ta_definition_function(program, function, &resolved);
    if (own == TA_RESOLVE_NONE) return UINT32_MAX;
    while (*search.position < resolved->call_count) {
        const ta_resolved_call *call = &resolved->calls[(*search.position)++];
        if (call->function != own || call->start < function->body || call->tagged || call->optional ||
            call->reference >= resolved->reference_count) continue;
        uint32_t binding = resolved->references[call->reference].binding;
        if (binding == TA_RESOLVE_NONE) continue;
        uint32_t target = resolved->bindings[binding].lifted ?
            ta_definition_of(program, function->source, resolved->bindings[binding].lifted) :
            ta_named_function(program, function->source, resolved->bindings[binding].name);
        const ta_function *callee = target == UINT32_MAX ? NULL : &program->functions[target];
        if (callee && (callee->infer_result || callee->inferred_parameters ||
                       (callee->result_type != TA_DYNAMIC && callee->result_type != TA_VOID)) &&
            callee->code.data == NULL && !search.active[target]) return target;
    }
    return UINT32_MAX;
}

/* Infer unannotated results before compiling callers. The work list keeps
 * module traversal off the C stack. A call back into an active body retains
 * its assumed representation and is checked when that body finishes. */
static bool ta_compile_functions(ta_compilation *compilation, ta_program *program, const ta_tree_unit *unit)
{
    uint32_t count = program->function_count;
    ta_pending_body *pending = ta_allocate(&compilation->arena, (size_t)count * sizeof *pending + 1, _Alignof(ta_pending_body));
    bool *active = ta_allocate(&compilation->arena, (size_t)count + 1, _Alignof(bool));
    if (!pending || !active) return false;
    ta_zero(active, count);
    for (uint32_t root = 0; root < program->function_count; ++root) {
        if (program->functions[root].code.data != NULL || root + 1 == program->start_function ||
            root + 1 == program->module_body) continue;
        pending[0] = (ta_pending_body){root, 0};
        active[root] = true;
        uint32_t depth = 1;
        while (depth != 0) {
            ta_pending_body *entry = &pending[depth - 1];
            ta_function *function = &program->functions[entry->index];
            uint32_t dependency = ta_next_callee(program, function, (ta_callee_search){active, &entry->position});
            if (dependency != UINT32_MAX) {
                active[dependency] = true;
                pending[depth++] = (ta_pending_body){dependency, 0};
                continue;
            }
            ta_widen_parameters(compilation, program, function);
            ta_place reader = {compilation, program->sources[function->source], function->source, function->body};
            ta_body body = {.function = function, .owner = entry->index, .program = program, .library = program->builtins, .writer = {&program->code, false}};
            size_t start = program->code.length;
            if (function->generator && function->result_type == TA_VOID) {
                /* A host generator's return at a yield completes with the value a RETURN resume sends, of any type. */
                function->result_type = TA_DYNAMIC;
                function->infer_result = false;
            }
            /* Every function lowers from its tree; one it cannot lower fails the compilation. */
            if (!ta_tree_function(unit, &reader, &body)) return false;
            function->code = (ta_bytes){program->code.data + start, program->code.length - start};
            active[entry->index] = false;
            --depth;
        }
    }
    return true;
}


/* promise_operation's codes the start uses (promise.c): the body's settlement, the driver's run mode. */
enum { TA_PROMISE_SETTLED = 10, TA_PROMISE_RUN_JOBS = 16 };

ta_ir *ta_start_begin(ta_start_tree *tree, ta_body *body, uint8_t result)
{
    tree->body = body;
    ta_ir_begin(&tree->ir, body->program->scratch);
    tree->ir.result = result;
    return &tree->ir;
}

bool ta_start_write(ta_start_tree *tree, uint32_t root)
{
    ta_ir *ir = &tree->ir;
    bool written = root != 0 && !ir->failed && ta_ir_represent(ir) && ta_ir_emit(ir, tree->body, root);
    /* The tree joins the body's series of register code; one not written declines the series, and
     * a declined series writes none when it closes (ta_bc_series_close). */
    bool coded = ta_ir_emit_bc(ir, tree->body, written ? root : 0);
    ta_ir_end(ir);
    return ta_body_written(tree->body) && written &&
           (coded || tree->body->bc_series != NULL || tree->body->function->bc_code.length == 0);
}

static uint32_t ta_start_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

static uint32_t ta_start_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

/* promise_operation(code, the two values), as the start calls it. */
static uint32_t ta_start_promise(ta_ir *ir, unsigned operation, const uint32_t values[2])
{
    uint32_t code = ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = operation}), 0);
    uint32_t arguments[3] = {code, values[0], values[1]};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROMISE_OPERATION,
        .type = TA_DYNAMIC, .arguments = {arguments, 3}});
}

/* The rebound module functions' bindings, set before any module runs, as InitializeEnvironment
 * makes function declarations (16.2.1.6.4): an importer in a cycle may call one early. */
static bool ta_start_bindings(ta_body *body)
{
    ta_program *p = body->program;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    bool any = false;
    for (const ta_module_binding *b = p->bindings; b; b = b->next) {
        if (!b->function || !ta_address_definition(p, b->function - 1)) {
            if (b->function) {
                ta_ir_end(ir);
                return false;
            }
            continue;
        }
        int32_t slot = (int32_t)(TA_FIRST_GUEST_SLOT + b->function - 1);
        uint32_t value = !p->linked ? ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_FUNCTION}) :
            ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
                .arguments = {(uint32_t[]){ta_start_word(ir, slot), ta_start_word(ir, 0)}, 2}});
        ta_ir_attach(ir, root, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = b->index, .variable = TA_DYNAMIC,
            .value = ta_ir_box(ir, value, 0)}));
        any = true;
    }
    if (!any) {
        ta_ir_end(ir);
        return true;
    }
    return ta_start_write(&tree, root);
}

/* One await of undefined, its value dropped: what a module's importers wait for after a module
 * with a top-level await (ta_tree_await's tree). */
uint32_t ta_start_awaited(ta_ir *ir, const ta_body *body, uint32_t awaited)
{
    uint32_t self = body->generator - 1, value = self + 1;
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = self, .type = TA_BOOLEAN}), awaited};
    uint32_t yielded = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
        .type = TA_DYNAMIC, .arguments = {arguments, 2}});
    body->program->exception_tag = true;
    uint32_t thrown = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC});
    uint32_t throw = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {&thrown, 1}});
    uint32_t resume = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_RESUME_KIND, .type = TA_BOOLEAN});
    uint32_t is_throw = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = resume, .right = ta_start_word(ir, TA_TINYSCRIPT_THROW)});
    uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value, .variable = TA_DYNAMIC, .value = yielded}),
                         ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = is_throw,
                             .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&throw, 1}})}),
                         ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}});
}

static bool ta_start_await(ta_body *body)
{
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    return ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_awaited(ir, body, ta_start_undefined(ir))}));
}

/* The module's evaluation ends with the jobs it queued run (9.5, HostEnqueuePromiseJob: the
 * queue empties once no code runs), before the export the host called: the driver's run mode. */
static uint32_t ta_start_run_jobs(ta_ir *ir)
{
    return ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_promise(ir, TA_PROMISE_RUN_JOBS, (uint32_t[]){ta_start_undefined(ir), ta_start_undefined(ir)})});
}

/* A module's flag set to true, when it has the flag (ta_module_plan's entered and finished). */
static bool ta_start_flag(ta_body *body, uint32_t global)
{
    if (!global) return true;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    return ta_start_write(&tree, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = global - 1, .variable = TA_BOOLEAN,
        .value = ta_start_word(ir, 1)}));
}

/* asyncEvaluate(the evaluator), its promise dropped, or awaited (the root's, which the start's body
 * settles on). */
static bool ta_start_evaluate(ta_body *body, uint32_t evaluator, bool awaited)
{
    ta_program *p = body->program;
    uint32_t helper = p->evaluate_helper ? ta_find_function(p, p->evaluate_helper - 1, ta_text("asyncEvaluate")) : UINT32_MAX;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    uint32_t argument = ta_tree_evaluator_value(ir, p, evaluator - 1);
    if (helper == UINT32_MAX || argument == 0) return false;
    uint32_t promise = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper, .type = TA_DYNAMIC,
        .arguments = {&argument, 1}});
    if (awaited) promise = ta_start_awaited(ir, body, promise);
    return ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = promise}));
}

/* Evaluate dependencies in source import order. Visiting an active module
 * closes a cycle without executing its declarations twice. All expressions
 * share a single start frame, irrespective of how many modules are linked.
 * Each piece is a tree written as WebAssembly and appended to the function's bytecode. */
static bool ta_compile_initializers(ta_compilation *compilation, ta_program *p, const ta_tree_unit *unit)
{
    if (!p->start_function) return true;
    ta_function *fn = &p->functions[ta_module_steps(p) - 1];
    ta_body body = {.function = fn, .owner = ta_module_steps(p) - 1, .program = p, .library = p->builtins, .writer = {&p->code, false}};
    size_t start = p->code.length;
    if (!ta_bc_series_open(&body, &compilation->arena)) return false;
    if (p->module_body) {
        /* An async function's start (27.7.5.1), whose callee operand async_start drops. */
        uint32_t self = ta_frame_local(p->scratch, fn, TA_BOOLEAN);
        if (ta_frame_local(p->scratch, fn, TA_DYNAMIC) != self + 1 || ta_frame_local(p->scratch, fn, TA_BOOLEAN) != self + 2) return false;
        body.generator = self + 1;
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
        uint32_t argument = ta_start_undefined(ir);
        uint32_t started = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ASYNC_START,
            .type = TA_BOOLEAN, .arguments = {&argument, 1}});
        if (!ta_start_write(&tree, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = self, .variable = TA_BOOLEAN, .value = started})))
            return false;
    }
    if (!ta_start_bindings(&body)) return false;
    uint32_t root = compilation->request->entry_source, sources = compilation->source_count;
    struct ta_visit { uint32_t source; const ta_dependency *next; };
    bool *visited = ta_allocate(&compilation->arena, sources, _Alignof(bool));
    struct ta_visit *stack = ta_allocate(&compilation->arena, (size_t)sources * sizeof *stack, _Alignof(struct ta_visit));
    if (!visited || !stack) return false;
    ta_zero(visited, sources);
    stack[0] = (struct ta_visit){root, p->plans[root].dependency};
    visited[root] = true;
    /* A module in an import defer's graph is evaluating from here until its steps end. */
    if (!ta_start_flag(&body, p->plans[root].entered)) return false;
    uint32_t depth = 1;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) {
                visited[target] = true;
                stack[depth++] = (struct ta_visit){target, p->plans[target].dependency};
                if (!ta_start_flag(&body, p->plans[target].entered)) return false;
            }
            continue;
        }
        /* The module's statements and its bindings' initializers, lowered from its tree. */
        ta_place r = {compilation, p->sources[top->source], top->source, 0};
        const ta_module_plan *plan = &p->plans[top->source];
        if (plan->eager) {
            /* A module with a top-level await, or one waiting for such a module (ta_plan_async_start):
             * its evaluation is started, and runs on while the start goes on to its siblings; what
             * imports it awaits it in its own evaluator. */
            if (!ta_start_evaluate(&body, plan->evaluator, false)) return false;
        } else if (plan->evaluated && plan->evaluator) {
            /* One an import defer may evaluate first (ta_plan_dynamic_imports): its evaluator, once. */
            ta_start_tree tree;
            ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
            uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = plan->evaluator - 1, .type = TA_DYNAMIC});
            if (!ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}))) return false;
        } else if ((plan->first && !ta_tree_module(unit, &r, &body)) || !ta_start_flag(&body, plan->finished)) return false;
        /* Its importers run from the reaction job its fulfilled evaluation queues
         * (AsyncModuleExecutionFulfilled, 16.2.1.5.3.4), after the jobs it queued: one await. */
        if (p->plans[top->source].awaits && !plan->eager && depth > 1 && !ta_start_await(&body)) return false;
        --depth;
    }
    if (p->plans[root].eager && !ta_start_evaluate(&body, p->plans[root].evaluator, true)) return false;
    if (p->module_body) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_DYNAMIC);
        uint32_t generator = body.generator;
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = generator - 1, .type = TA_BOOLEAN}),
                                 ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = generator, .type = TA_DYNAMIC})};
        uint32_t steps[2] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = generator, .variable = TA_DYNAMIC, .value = ta_start_undefined(ir)}),
                             ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_RETURN,
                                 .type = TA_DYNAMIC, .arguments = {arguments, 2}})};
        if (!ta_start_write(&tree, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 2}}))) return false;
        ta_write_byte(&body.writer, TA_OP_END);
        fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
        (void)ta_bc_series_close(&body);
        fn = &p->functions[p->start_function - 1];
        body = (ta_body){.function = fn, .owner = p->start_function - 1, .program = p, .library = p->builtins, .writer = {&p->code, body.writer.failed}};
        start = p->code.length;
        /* The start calls the body, runs the jobs, then settles on the body's promise (d-tla-settle). */
        p->exception_tag = true;
        ir = ta_start_begin(&tree, &body, TA_VOID);
        uint32_t settled = ta_start_undefined(ir);
        if (p->uses_promise) {
            uint32_t then[2] = {ta_start_run_jobs(ir), settled};
            settled = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {then, 2}});
        }
        uint32_t evaluated = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = p->module_body - 1, .type = TA_DYNAMIC});
        uint32_t settle = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_promise(ir, TA_PROMISE_SETTLED, (uint32_t[]){evaluated, settled})});
        if (!ta_bc_series_open(&body, &compilation->arena) || !ta_start_write(&tree, settle)) return false;
    } else if (p->uses_promise) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
        if (!ta_start_write(&tree, ta_start_run_jobs(ir))) return false;
    }
    ta_write_byte(&body.writer, TA_OP_END);
    fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
    (void)ta_bc_series_close(&body);
    return ta_body_written(&body);
}

static bool ta_valid_layout_name(ta_bytes name)
{
    return name.length && name.length <= UINT32_MAX && name.data && ta_valid_utf8(name);
}

static bool ta_valid_layouts(const ta_tinyscript_compile_request *request)
{
    if (request->layout_count && !request->layouts) return false;
    for (uint32_t i = 0; i < request->layout_count; ++i) {
        const ta_tinyscript_record_layout *layout = &request->layouts[i];
        if (layout->source >= request->source_count || !ta_valid_layout_name(layout->binding) ||
            (layout->function_name.length && !ta_valid_layout_name(layout->function_name)) ||
            !layout->fields || !layout->field_count || layout->field_count > INT32_MAX) return false;
        for (uint32_t j = 0; j < layout->field_count; ++j) {
            if (!ta_valid_layout_name(layout->fields[j])) return false;
            for (uint32_t k = 0; k < j; ++k)
                if (ta_equal(layout->fields[j], layout->fields[k])) return false;
        }
        for (uint32_t j = 0; j < i; ++j) {
            const ta_tinyscript_record_layout *other = &request->layouts[j];
            if (other->source == layout->source && ta_equal(other->binding, layout->binding) &&
                ta_equal(other->function_name, layout->function_name)) return false;
        }
    }
    return true;
}

/* Session variables are identifier names, distinct; the realm checks slots against its count. */
static bool ta_valid_session_variables(const ta_tinyscript_compile_request *request)
{
    if (request->session_variable_count && !request->session_variables) return false;
    for (uint32_t i = 0; i < request->session_variable_count; ++i) {
        ta_bytes name = request->session_variables[i].name;
        if (!ta_valid_layout_name(name)) return false;
        for (size_t k = 0; k < name.length; ++k) {
            uint8_t unit = name.data[k];
            bool letter = (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z') || unit == '_' || unit == '$';
            if (!letter && !(k && unit >= '0' && unit <= '9') && unit < 0x80) return false;
        }
        for (uint32_t j = 0; j < i; ++j)
            if (ta_equal(name, request->session_variables[j].name)) return false;
    }
    return true;
}

/* The unsigned LEB128 at code[*at], moved past; a signed one is skipped the same way. */
static uint32_t ta_code_unsigned(ta_bytes code, size_t *at)
{
    uint32_t value = 0;
    for (unsigned shift = 0; *at < code.length; shift += 7) {
        uint8_t byte = code.data[(*at)++];
        if (shift < 32) value |= (uint32_t)(byte & 127) << shift;
        if (!(byte & 128)) break;
    }
    return value;
}

/* Where the instruction at code[at] ends, read as the runtime decodes it (ta_decode_instruction):
 * a position entry names an instruction by its ordinal in the prepared function. */
static size_t ta_instruction_end(ta_bytes code, size_t at)
{
    uint8_t opcode = code.data[at++];
    switch (ta_instructions[opcode].operand) {
        case TA_INDEX: case TA_SIGNED: case TA_SIGNED64: ta_code_unsigned(code, &at); break;
        case TA_INDIRECT: case TA_MEMORY:
            ta_code_unsigned(code, &at);
            ta_code_unsigned(code, &at);
            break;
        case TA_SINGLE: at += 4; break;
        case TA_DOUBLE: at += 8; break;
        case TA_BLOCK: at += 1; break;
        case TA_LABELS: {
            uint32_t count = ta_code_unsigned(code, &at);
            for (uint64_t label = 0; label <= count && at < code.length; ++label) ta_code_unsigned(code, &at);
            break;
        }
        case TA_HANDLERS: {
            at += 1;
            uint32_t count = ta_code_unsigned(code, &at);
            for (uint32_t handler = 0; handler < count && at < code.length; ++handler) {
                uint8_t kind = code.data[at++];
                if (kind < 2) ta_code_unsigned(code, &at); /* catch and catch_ref name a tag */
                ta_code_unsigned(code, &at);
            }
            break;
        }
        default: break;
    }
    return at;
}

/* Lines and byte columns in the sources: each source's line starts, found once when a site first
 * names it, then searched. Functions are not in source order, so reading forward from the last site
 * would read a source again for each function that goes back in it. */
typedef struct { const uint32_t *starts; size_t count; } ta_line_starts;

typedef struct {
    const ta_tinyscript_source *sources;
    ta_arena *scratch;
    ta_line_starts *lines; /* per source; starts is NULL until a site names it */
    uint32_t line, column;
} ta_source_cursor;

static bool ta_locate(ta_source_cursor *cursor, uint32_t source, uint32_t offset)
{
    ta_bytes text = cursor->sources[source].text;
    ta_line_starts *lines = &cursor->lines[source];
    if (lines->starts == NULL) {
        size_t count = 1;
        for (size_t at = 0; at < text.length; ++at) count += text.data[at] == '\n';
        uint32_t *line_starts = ta_allocate(cursor->scratch, count * sizeof *line_starts, _Alignof(uint32_t));
        if (line_starts == NULL) return false;
        size_t line = 0;
        line_starts[line++] = 0;
        for (size_t at = 0; at < text.length; ++at)
            if (text.data[at] == '\n') line_starts[line++] = (uint32_t)at + 1;
        *lines = (ta_line_starts){line_starts, count};
    }
    const uint32_t *line_starts = lines->starts;
    if (offset > text.length) offset = (uint32_t)text.length;
    size_t low = 0, high = lines->count; /* the last line start at or before offset */
    while (high - low > 1) {
        size_t middle = low + (high - low) / 2;
        if (line_starts[middle] <= offset) low = middle;
        else high = middle;
    }
    cursor->line = (uint32_t)low + 1;
    cursor->column = offset - line_starts[low] + 1;
    return true;
}

/* tinyscript.positions: each function's position sites, by instruction ordinal, with their line and
 * column. The sites are in code order; a site that does not start an instruction says nothing. */
static bool ta_collect_positions(const ta_compilation *compilation, ta_program *program)
{
    uint32_t count = 0;
    for (const ta_position_site *site = program->positions; site != NULL; site = site->previous) ++count;
    if (count == 0) return true;
    size_t names = 5;
    for (uint32_t source = 0; source < compilation->source_count; ++source)
        names += 5 + compilation->sources[source].name.length;
    const ta_position_site **sites = ta_allocate(program->scratch, count * sizeof *sites, _Alignof(ta_position_site *));
    uint8_t *entry_bytes = ta_allocate(program->scratch, (size_t)count * 25, 1);
    uint8_t *section_bytes = ta_allocate(program->scratch, names + 5 + (size_t)count * 25, 1);
    if (sites == NULL || entry_bytes == NULL || section_bytes == NULL) return false;
    uint32_t index = count;
    for (const ta_position_site *site = program->positions; site != NULL; site = site->previous) sites[--index] = site;
    ta_buffer entry_buffer = {entry_bytes, (size_t)count * 25, 0};
    ta_writer entries = {&entry_buffer, false};
    ta_line_starts *lines = ta_allocate(program->scratch, compilation->source_count * sizeof *lines, _Alignof(ta_line_starts));
    if (lines == NULL) return false;
    for (uint32_t source = 0; source < compilation->source_count; ++source) lines[source] = (ta_line_starts){0};
    ta_source_cursor cursor = {compilation->sources, program->scratch, lines, 0, 0};
    uint32_t entry_count = 0, written_function = 0;
    for (uint32_t function = 0; function < program->function_count; ++function) {
        ta_bytes code = program->functions[function].code;
        if (code.data == NULL || code.length == 0) continue;
        uint32_t next = 0, end = count;
        while (next < end) {
            uint32_t middle = next + (end - next) / 2;
            if (sites[middle]->at < code.data) next = middle + 1;
            else end = middle;
        }
        bool first = true;
        uint32_t ordinal = 0, written_ordinal = 0, line = 0, column = 0, source = 0;
        for (size_t at = 0; at < code.length && next < count && sites[next]->at < code.data + code.length; ++ordinal) {
            while (next < count && sites[next]->at < code.data + at) ++next;
            if (next < count && sites[next]->at == code.data + at) {
                while (next + 1 < count && sites[next + 1]->at == code.data + at) ++next;
                const ta_position_site *site = sites[next++];
                if (!ta_locate(&cursor, site->source, site->offset)) return false;
                /* A wrapped source's first line starts after its wrapper's prefix. */
                uint32_t at_column = cursor.column;
                if (cursor.line == 1) {
                    uint32_t shift = ta_source_shift_of(compilation, site->source);
                    at_column = at_column > shift ? at_column - shift : 1;
                }
                if (first || site->source != source || cursor.line != line || at_column != column) {
                    uint32_t wasm = program->intrinsic_count + function;
                    ta_write_unsigned(&entries, wasm - written_function);
                    ta_write_unsigned(&entries, first ? ordinal : ordinal - written_ordinal);
                    ta_write_unsigned(&entries, site->source);
                    ta_write_unsigned(&entries, cursor.line);
                    ta_write_unsigned(&entries, at_column);
                    written_function = wasm;
                    written_ordinal = ordinal;
                    source = site->source;
                    line = cursor.line;
                    column = at_column;
                    first = false;
                    ++entry_count;
                }
            }
            at = ta_instruction_end(code, at);
        }
    }
    ta_buffer section_buffer = {section_bytes, names + 5 + (size_t)count * 25, 0};
    ta_writer section = {&section_buffer, false};
    ta_write_unsigned(&section, compilation->source_count);
    for (uint32_t source = 0; source < compilation->source_count; ++source) {
        ta_write_unsigned(&section, (uint32_t)compilation->sources[source].name.length);
        ta_write(&section, compilation->sources[source].name);
    }
    ta_write_unsigned(&section, entry_count);
    ta_write(&section, (ta_bytes){entry_buffer.data, entry_buffer.length});
    if (entries.failed || section.failed) return false;
    program->position_section = (ta_bytes){section_buffer.data, section_buffer.length};
    return true;
}

/* tinyscript.bc-positions: same delta format as tinyscript.positions, keyed by register PC. */
static bool ta_collect_bc_positions(const ta_compilation *compilation, ta_program *program)
{
    uint32_t count = 0;
    for (const ta_bc_position_site *site = program->bc_positions; site != NULL; site = site->previous)
        if (site->owner < program->function_count && program->functions[site->owner].bc_code.length != 0)
            ++count;
    if (count == 0) return true;
    size_t names = 5;
    for (uint32_t source = 0; source < compilation->source_count; ++source)
        names += 5 + compilation->sources[source].name.length;
    const ta_bc_position_site **sites = ta_allocate(program->scratch, count * sizeof *sites, _Alignof(ta_bc_position_site *));
    uint8_t *entry_bytes = ta_allocate(program->scratch, (size_t)count * 25, 1);
    uint8_t *section_bytes = ta_allocate(program->scratch, names + 5 + (size_t)count * 25, 1);
    if (sites == NULL || entry_bytes == NULL || section_bytes == NULL) return false;
    uint32_t index = count;
    for (const ta_bc_position_site *site = program->bc_positions; site != NULL; site = site->previous)
        if (site->owner < program->function_count && program->functions[site->owner].bc_code.length != 0)
            sites[--index] = site;
    ta_buffer entry_buffer = {entry_bytes, (size_t)count * 25, 0};
    ta_writer entries = {&entry_buffer, false};
    ta_line_starts *lines = ta_allocate(program->scratch, compilation->source_count * sizeof *lines, _Alignof(ta_line_starts));
    if (lines == NULL) return false;
    for (uint32_t source = 0; source < compilation->source_count; ++source) lines[source] = (ta_line_starts){0};
    ta_source_cursor cursor = {compilation->sources, program->scratch, lines, 0, 0};
    uint32_t entry_count = 0, written_function = 0;
    for (uint32_t function = 0; function < program->function_count; ++function) {
        if (program->functions[function].bc_code.length == 0) continue;
        bool first = true;
        uint32_t written_ordinal = 0, line = 0, column = 0, source = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const ta_bc_position_site *site = sites[i];
            if (site->owner != function) continue;
            if (!ta_locate(&cursor, site->source, site->offset)) return false;
            uint32_t at_column = cursor.column;
            if (cursor.line == 1) {
                uint32_t shift = ta_source_shift_of(compilation, site->source);
                at_column = at_column > shift ? at_column - shift : 1;
            }
            if (first || site->source != source || cursor.line != line || at_column != column) {
                uint32_t wasm = program->intrinsic_count + function;
                ta_write_unsigned(&entries, wasm - written_function);
                ta_write_unsigned(&entries, first ? site->rpc : site->rpc - written_ordinal);
                ta_write_unsigned(&entries, site->source);
                ta_write_unsigned(&entries, cursor.line);
                ta_write_unsigned(&entries, at_column);
                written_function = wasm;
                written_ordinal = site->rpc;
                source = site->source;
                line = cursor.line;
                column = at_column;
                first = false;
                ++entry_count;
            }
        }
    }
    if (entries.failed || entry_count == 0) return !entries.failed;
    ta_buffer section_buffer = {section_bytes, names + 5 + entry_buffer.length, 0};
    ta_writer section = {&section_buffer, false};
    ta_write_unsigned(&section, compilation->source_count);
    for (uint32_t source = 0; source < compilation->source_count; ++source) {
        ta_write_unsigned(&section, (uint32_t)compilation->sources[source].name.length);
        ta_write(&section, compilation->sources[source].name);
    }
    ta_write_unsigned(&section, entry_count);
    ta_write(&section, (ta_bytes){entry_buffer.data, entry_buffer.length});
    if (section.failed) return false;
    program->bc_position_section = (ta_bytes){section_buffer.data, section_buffer.length};
    return true;
}

/* A request the API refuses before compiling anything: INVALID, with what is wrong with it. */
static ta_tinyscript_status ta_invalid_request(ta_tinyscript_compile_result *result, const char *message)
{
    if (result != NULL) result->diagnostic = (ta_tinyscript_diagnostic){message, 0, 0, {0}};
    return TA_TINYSCRIPT_INVALID;
}

/* The LIMIT a host meets with a larger image buffer, not a larger workspace. */
static const char ta_image_full[] = "the image exceeds its output buffer";

static ta_tinyscript_status ta_compile_lowered(const ta_compile_call *compile, ta_program **made, ta_compilation *compilation);

static ta_tinyscript_status ta_compile_parsed(const ta_compile_call *compile, ta_program **made, ta_tree_trees *trees)
{
    const ta_tinyscript_compile_request *request = compile->request;
    ta_tinyscript_compile_result *result = compile->result;
    if (request == NULL || result == NULL || request->source_count == 0 ||
        request->entry_source >= request->source_count ||
        request->sources == NULL || request->workspace.data == NULL || result->image.data == NULL)
        return ta_invalid_request(result, "a compile request without sources, an entry among them, a workspace or an image buffer");
    if (request->script_count > request->source_count || (request->script_count && !request->scripts) || !ta_valid_layouts(request) ||
        !ta_valid_session_variables(request) || request->target > TA_TINYSCRIPT_TARGET_WASM)
        return ta_invalid_request(result, "a compile request whose scripts, layouts, target or session variables are not valid");
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        if (unit.source >= request->source_count || !unit.export_name.data || !unit.export_name.length ||
            unit.export_name.length > UINT32_MAX || !ta_valid_utf8(unit.export_name) ||
            ta_equal(unit.export_name, ta_text("tinyscript.exception")) ||
            ta_equal(unit.export_name, ta_text("memory")))
            return ta_invalid_request(result, "a script whose source or export name is not valid");
        if (unit.declare_name.length &&
            (!unit.declare_name.data || unit.declare_name.length > UINT32_MAX || !ta_valid_utf8(unit.declare_name) ||
             ta_equal(unit.declare_name, ta_text("tinyscript.exception")) ||
             ta_equal(unit.declare_name, ta_text("memory")) || ta_equal(unit.declare_name, unit.export_name)))
            return ta_invalid_request(result, "a script whose declaration entry's name is not valid");
    }
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        .request = request, .trees = trees, .source_count = request->source_count, .diagnostic = &result->diagnostic,
        .arena = {.data = request->workspace.data, .capacity = request->workspace.capacity},
        .wrapped = compile->wrapped, .lookup = compile->lookup,
    };
    ta_tinyscript_status status = ta_compile_lowered(compile, made, &compilation);
    ta_program *program = *made;
    /* An early error in a module only an import() reaches rejects that import() when it runs, which is
     * not built: the program is refused, not reported invalid. Asked here, while the arena the
     * program's scratch names, a local of this call, is alive. */
    ta_tinyscript_diagnostic *diagnostic = &result->diagnostic;
    if (status == TA_TINYSCRIPT_INVALID && program && program->dynamic_imports && diagnostic->source < program->source_capacity &&
        !ta_statically_reached(program, request, diagnostic->source)) {
        diagnostic->message = "an import()ed module with an early error rejects its import(), which is not supported";
        status = TA_TINYSCRIPT_UNSUPPORTED;
    }
    if (program) program->scratch = NULL;
    return status;
}

/* The compile of a valid request into `compilation`, whose arena the program takes its scratch
 * from: the program is the caller's in *made even when the compile fails. */
static ta_tinyscript_status ta_compile_lowered(const ta_compile_call *compile, ta_program **made, ta_compilation *compilation)
{
    ta_tinyscript_compiler *compiler = compile->compiler;
    const ta_tinyscript_compile_request *request = compile->request;
    ta_tinyscript_compile_result *result = compile->result;
    ta_program *program = ta_allocate(&compilation->arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    *made = program;
    program->scratch = &compilation->arena;
    program->literal_base = compile->literal_base;
    program->linked = compile->linked;
    program->builtins = compile->builtins;
    program->exception_tag = compile->linked;
    program->target = request->target;
    /* The host module, namespace modules and resolved imports join the
     * request's sources as the table grows. */
    if (!ta_reserve_sources(compilation, program, request->source_count + 1)) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t index = 0; index < request->source_count; ++index) {
        ta_tinyscript_source source = request->sources[index];
        if (source.name.length == 0 || source.name.data == NULL || source.name.length > UINT32_MAX ||
            (source.text.length != 0 && source.text.data == NULL) || source.text.length > UINT32_MAX)
            return ta_invalid_request(result, "a source of the request without a name, or with text it does not point to");
        compilation->sources[index] = source;
    }
    for (uint32_t index = 0; index < request->source_count; ++index)
        if (!ta_commonjs_supplied(compilation, program, index))
            return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    /* The compile's own scanner takes what its parses need from the workspace while the scan runs
     * (nothing gives the workspace back below it then), and nothing more once lowering, which gives
     * back what it took, starts. */
    bool own_scanner = compiler == NULL;
    if (own_scanner) compiler = ta_scanner_open(&compilation->arena, 0);
    if (!compiler)
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"parser workspace exhausted", request->entry_source, 0, {0}});
    if (!compiler || !ta_inventory(compilation, program, compiler))
        return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    if (own_scanner) ta_scanner_stop_growing(compiler);
    size_t available = compilation->arena.capacity - compilation->arena.used;
    size_t capacity = available / 4;
    if (capacity > result->image.capacity) capacity = result->image.capacity;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    program->code = (ta_buffer){ta_allocate(&compilation->arena, capacity, 1), capacity, 0};
    program->data = (ta_buffer){ta_allocate(&compilation->arena, capacity, 1), capacity, 0};
    program->arity = compilation->supplied_arguments < TA_SOURCE_PARAMETERS ?
        compilation->supplied_arguments : TA_SOURCE_PARAMETERS;
    if (!program->arity) program->arity = 1;
    if (program->arity < program->scan_arity) program->arity = program->scan_arity;
    if (program->calls_number && program->names_conversion) program->dynamic_visitors = true;
    /* The built-ins' bytecode calls guest callbacks with up to four arguments (a replacer's match, one
     * capture, position and string; flatMap's value, index and array), within the program's width. */
    if ((program->dynamic_visitors || program->extended_visitors) && program->arity < 4) program->arity = 4;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].parameter_count > program->arity) program->arity = program->functions[i].parameter_count;
    if (program->arity < compile->arity) program->arity = compile->arity;
    if (!program->data.data) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < compilation->source_count; ++i) { /* A Script's this can be the global object. */
        const ta_source_facts *source = program->sources[i];
        program->families |= source->families;
        if (source->this_value && (program->script_entries || ta_script_source(program, i))) program->families = TA_FAMILY_ALL;
    }
    bool names_proxy = false;
    for (uint32_t i = 0; i < compilation->source_count; ++i) names_proxy = names_proxy || program->sources[i]->names_proxy;
    if (names_proxy && program->arity < 4) program->arity = 4; /* A trap's frame takes up to four arguments. */
    if ((program->dynamic_visitors || program->extended_visitors) && program->arity < 4) program->arity = 4;
    if (!ta_collect_regexes(compilation, program)) return compilation->status ? compilation->status : TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_namespaces(compilation, program)) return compilation->status ? compilation->status : TA_TINYSCRIPT_LIMIT;
    for (ta_module_binding *b = program->bindings; b; b = b->next) {
        if (program->evaluate_modules || b->literal.kind != TA_LITERAL_STRING) continue;
        ta_place at = {compilation, program->sources[b->source], b->source, 0};
        ta_body literals = {.program = program};
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){&at, &literals}, (ta_string_request){.literal = b->literal}, &offset)) return compilation->status;
        b->bits |= offset;
    }
    const ta_tree_unit unit = {compilation, compiler};
    bool lowered = ta_inventory_closures(compilation, program) && ta_size_definitions(program) &&
        ta_compile_functions(compilation, program, &unit) && ta_compile_initializers(compilation, program, &unit) &&
        ta_build_dispatch(compilation, &unit, program);
    if (!lowered || (program->dispatch && (!ta_build_descriptor_driver(program) || !ta_build_own_value_driver(program) ||
            !ta_build_iterable_driver(program) || !ta_build_coercion_driver(compilation, program))))
        return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    /* A call names its target in a two-byte LEB operand, intrinsics first:
     * the image format's limit. */
    if (program->function_count + program->intrinsic_count >= (1u << 14)) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
            "functions and intrinsics exceed the image's 16384 call targets", request->entry_source, 0, {0}});
        return TA_TINYSCRIPT_LIMIT;
    }
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        uint32_t target = call->function;
        if (target == TA_CALL_DISPATCH && !program->table_count && !program->regex_objects) {
            /* With no guest call targets or protocol overrides the dispatcher
             * only forwards the same argument lanes into this import. */
            target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
        } else {
            if (target == TA_CALL_DISPATCH) target = program->dispatch;
            else if (target == UINT32_MAX) target = program->construct;
            target += program->intrinsic_count;
        }
        call->operand[0] = (uint8_t)((target & 127) | 128);
        call->operand[1] = (uint8_t)(target >> 7);
    }
    if (!ta_bc_link(program)) {
        ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){
            "a function's register code calls what the image does not define", request->entry_source, 0, {0}});
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
    if (!ta_collect_positions(compilation, program)) return TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_bc_positions(compilation, program)) return TA_TINYSCRIPT_LIMIT;
    ta_image image = {
        .bindings = program->bindings, .binding_count = program->binding_count,
        .flag_count = program->flag_count, .start_function = program->start_function, .module_body = program->module_body,
        .functions = program->functions, .count = program->function_count, .entry_source = request->entry_source,
        .data = {program->data.data, program->data.length}, .debug = request->debug != 0,
        .sources = compilation->sources, .source_count = compilation->source_count, .read = program->wanted,
        .exception_tag = program->exception_tag, .input_memory = program->input_memory, .export_memory = program->export_memory || program->input_memory,
        .own_value_driver = program->own_value_driver ? program->own_value_driver + program->intrinsic_count : 0,
        .iterable_driver = program->iterable_driver ? program->iterable_driver + program->intrinsic_count : 0,
        .coercions = program->coercions,
        .definition_driver = program->definition_driver ? program->definition_driver + program->intrinsic_count : 0,
        .dispatch = program->dispatch ? program->dispatch + program->intrinsic_count + 1u : 0,
        .table_functions = program->table_functions, .table_count = program->table_count, .call_arity = program->arity + 3,
        .imports = program->intrinsics, .import_count = program->intrinsic_count, .layouts = program->layouts,
        .families = program->families, .regexps = program->regexps, .namespaces = program->namespace_section,
        .positions = program->position_section, .bc_positions = program->bc_position_section,
        .literal_base = program->literal_base, .target = program->target,
        .session_variables = request->session_variables, .session_variable_count = request->session_variable_count,
    };
    if (image.input_memory && image.data.length > TA_INPUT_ADDRESS) return TA_TINYSCRIPT_LIMIT;
    /* A matcher compiled to loads (a regular expression's table) reads fixed addresses of its own
     * memory, which a module sharing the runtime's memory does not own. */
    if (image.input_memory && image.target == TA_TINYSCRIPT_TARGET_WASM) {
        ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){
            "a regular expression matched by a table needs the image's own memory, which a --target wasm module does not have",
            request->entry_source, 0, {0}});
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
    for (uint32_t index = 0; index < image.count; ++index) {
        const ta_function *function = &image.functions[index];
        if (function->bc_code.length != 0 || !ta_runs_on_registers(&image, function)) continue;
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
            "a generator, an async function or a module with a top-level await exceeds the register bytecode frame limit, and a --target wasm module runs it on register code only",
            function->source, 0, {0}});
        return TA_TINYSCRIPT_LIMIT;
    }
    ta_emit_outcome emitted = ta_emit(&image, &result->image, &compilation->arena);
    if (emitted == TA_EMITTED) return TA_TINYSCRIPT_OK;
    result->image.length = 0;
    if (emitted == TA_EMIT_IMAGE_FULL)
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){ta_image_full, request->entry_source, 0, {0}});
    return TA_TINYSCRIPT_LIMIT;
}

/* A compile, with the trees its scans and its lowering keep parsed (lower-tree.h) freed once it ends. */
static ta_tinyscript_status ta_compile_program(const ta_compile_call *compile, ta_program **made)
{
    ta_tree_trees trees = {0};
    ta_tinyscript_status status = ta_compile_parsed(compile, made, &trees);
    ta_tree_release(&trees);
    return status;
}

static ta_tinyscript_status ta_compile_module(const ta_compile_call *compile)
{
    ta_program *program = NULL;
    ta_tinyscript_status status = ta_compile_program(compile, &program);
    ta_tinyscript_diagnostic *diagnostic = &compile->result->diagnostic;
    /* A limit names what ran out (d-no-arbitrary-limits): the image's buffer when a write into the
     * code or data found them full and that buffer bounded them, else the compilation's workspace. */
    if (status == TA_TINYSCRIPT_LIMIT && diagnostic->message == NULL) {
        bool image = program != NULL && program->output_full && program->code.capacity == compile->result->image.capacity;
        *diagnostic = (ta_tinyscript_diagnostic){image ? ta_image_full : "compilation workspace exhausted",
            compile->request->entry_source, 0, {0}};
    }
    return status;
}

ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result)
{
    return ta_compile_module(&(ta_compile_call){.compiler = request ? request->compiler : NULL, .request = request,
        .result = result});
}

ta_tinyscript_status ta_compile_resolved(const ta_compile_call *compile)
{
    return ta_compile_module(compile);
}

/* The runtime's one way into the compiler (tools/wasm-runtime/no-compiler.c replaces it). */
ta_tinyscript_status ta_compile_linked(const ta_compile_call *compile)
{
    if (compile->cached == NULL) return ta_compile_module(compile);
    if (*compile->cached == NULL && ta_tinyscript_compiler_init(compile->cached_space, compile->cached) != TA_TINYSCRIPT_OK) {
        *compile->cached = NULL;
        return TA_TINYSCRIPT_LIMIT;
    }
    ta_compile_call call = *compile;
    call.compiler = *compile->cached;
    return ta_compile_module(&call);
}

bool ta_address_definition(ta_program *program, uint32_t definition)
{
    /* Functions the compiler links after the source's (library bodies) have no address. */
    if (definition > program->definitions + program->closure_count) return false;
    program->addressed[definition] = true;
    return true;
}
