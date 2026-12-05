#include "compiler-internal.h"
#include "lower-tree.h"

/* The block comes from the arena's top, below every earlier one: restoring
 * an emission lowers the arena's used bytes, never its top, so a table
 * grown inside a speculative emission keeps its block. The old block stays
 * until the compilation ends; doubling bounds what the copies leave. */
void *ta_grow_table(ta_arena *arena, ta_bytes old, size_t bytes)
{
    size_t room = arena->capacity - arena->used;
    if (bytes < old.length || bytes > room) return NULL;
    size_t padding = (size_t)((uintptr_t)(arena->data + arena->capacity - bytes) & 7u);
    if (padding > room - bytes) return NULL;
    arena->capacity -= bytes + padding;
    uint8_t *block = arena->data + arena->capacity;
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
    uint8_t *assumed = ta_grow_entries(arena, (ta_table_growth){program->assumed_results, 1, used, capacity});
    ta_private_worker **workers = ta_grow_entries(arena, (ta_table_growth){program->workers, sizeof *workers, used, capacity});
    if (!functions || !assumed || !workers) return false;
    program->functions = functions;
    program->assumed_results = assumed;
    program->workers = workers;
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
    ta_tokens *tokens = ta_grow_table(arena, (ta_bytes){0}, (size_t)(capacity - used) * sizeof *tokens);
    ta_tinyscript_source *sources = ta_grow_entries(arena, (ta_table_growth){compilation->sources, sizeof *sources, used, capacity});
    ta_tokens **scanned = ta_grow_entries(arena, (ta_table_growth){program->sources, sizeof *scanned, used, capacity});
    ta_module_plan *plans = ta_grow_entries(arena, (ta_table_growth){program->plans, sizeof *plans, used, capacity});
    uint32_t *modules = ta_grow_entries(arena, (ta_table_growth){program->modules, sizeof *modules, used, capacity});
    bool *wanted = ta_grow_entries(arena, (ta_table_growth){program->wanted, sizeof *wanted, used, capacity});
    uint32_t *namespace_module = ta_grow_entries(arena, (ta_table_growth){program->namespace_module, sizeof(uint32_t), used, capacity});
    uint32_t *namespace_target = ta_grow_entries(arena, (ta_table_growth){program->namespace_target, sizeof(uint32_t), used, capacity});
    if (!tokens || !sources || !scanned || !plans || !modules || !wanted || !namespace_module || !namespace_target) return false;
    for (uint32_t index = used; index < capacity; ++index) scanned[index] = &tokens[index - used];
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

static bool ta_log_emission(ta_program *program, ta_emission_undo entry)
{
    if (program->undo_count == program->undo_capacity) {
        uint32_t capacity = ta_doubled(program->undo_capacity, program->undo_count + 1);
        ta_emission_undo *undo = ta_grow_entries(program->scratch,
            (ta_table_growth){program->undo, sizeof *undo, program->undo_capacity, capacity});
        if (!undo) return false;
        program->undo = undo;
        program->undo_capacity = capacity;
    }
    program->undo[program->undo_count++] = entry;
    return true;
}

bool ta_address_definition(ta_program *program, uint32_t definition)
{
    /* Functions the compiler links after the source's (library bodies) have no address. */
    if (definition > program->definitions + program->closure_count) return false;
    if (program->addressed[definition]) return true;
    program->addressed[definition] = true;
    return ta_log_emission(program, (ta_emission_undo){definition, false});
}

bool ta_assume_result(ta_program *program, uint32_t function, uint8_t type)
{
    if (program->assumed_results[function]) return true;
    program->assumed_results[function] = type;
    return ta_log_emission(program, (ta_emission_undo){function, true});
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
        pending[0] = (ta_pending_body){root, program->functions[root].body};
        active[root] = true;
        uint32_t depth = 1;
        while (depth != 0) {
            ta_pending_body *entry = &pending[depth - 1];
            ta_function *function = &program->functions[entry->index];
            const ta_tokens *source = program->sources[function->source];
            uint32_t dependency = UINT32_MAX;
            while (entry->position + 1 < function->end) {
                uint32_t at = entry->position++;
                ta_token token = source->tokens[at];
                if (token.closure) {
                    entry->position = program->closures[token.closure - 1]->after;
                    continue;
                }
                /* A property access accepts an arbitrary receiver. Inferring a
                 * numeric export ABI here would reject records at the host
                 * boundary just because Number also has prototype methods. */
                if (function->inferred_parameters && token.identifier &&
                    (ta_is(source->tokens[at + 1], ".") || ta_is(source->tokens[at + 1], "["))) {
                    for (uint32_t j = 0; j < function->parameter_count; ++j) {
                        if ((function->inferred_parameters & (1u << j)) && ta_equal(token.text, function->parameters[j]))
                            function->parameter_types[j] = TA_DYNAMIC;
                    }
                }
                if (token.kind != TA_WORD || !ta_is(source->tokens[at + 1], "(") ||
                    (at > function->body && ta_is(source->tokens[at - 1], "."))) continue;
                uint32_t target = ta_callable(program, function->source, token.text);
                const ta_function *callee = target == UINT32_MAX ? NULL : &program->functions[target];
                /* An annotated scalar result can still widen to a tagged
                 * value when the body returns one, so compile it before a
                 * caller commits to the annotation. */
                if (callee && (callee->infer_result || callee->inferred_parameters ||
                               (callee->result_type != TA_DYNAMIC && callee->result_type != TA_VOID)) &&
                    callee->code.data == NULL && !active[target]) {
                    dependency = target;
                    break;
                }
            }
            if (dependency != UINT32_MAX) {
                active[dependency] = true;
                pending[depth++] = (ta_pending_body){dependency, program->functions[dependency].body};
                continue;
            }
            ta_reader reader = {compilation, source, function->source, function->body};
            ta_body body = {.function = function, .owner = entry->index, .program = program, .writer = {&program->code, false}};
            size_t start = program->code.length;
            if (function->generator && function->result_type == TA_VOID) {
                /* A host generator's return at a yield completes with the number it resumed with. */
                function->result_type = TA_DYNAMIC;
                function->infer_result = false;
            }
            if (ta_tree_function(unit, &reader, &body)) {
                function->code = (ta_bytes){program->code.data + start, program->code.length - start};
                ta_prepare_worker(compilation, program, entry->index);
                active[entry->index] = false;
                --depth;
                continue;
            }
            ta_emission_mark start_body = ta_mark_emission(&body);
            bool private_disabled = false;
        compile_body:
            while (!ta_compile_body(&reader, &body)) {
                if (body.retry_private && !private_disabled) private_disabled = true;
                else if (body.widen_result) {
                    function->result_type = TA_DYNAMIC;
                    function->infer_result = false;
                } else if (function->inferred_parameters && !function->generator &&
                           compilation->status == TA_TINYSCRIPT_UNSUPPORTED) {
                    /* A JS callback may receive a record or array, even if its
                     * numeric entry was attempted first. Retry the unannotated
                     * formals with exact tagged values. An already emitted
                     * recursive caller has committed to the earlier signature. */
                    for (ta_call_site *site = start_body.calls; site; site = site->previous)
                        if (site->function == entry->index) return false;
                    for (uint32_t j = 0; j < function->parameter_count; ++j)
                        if (function->inferred_parameters & (1u << j)) function->parameter_types[j] = TA_DYNAMIC;
                    function->inferred_parameters = 0;
                } else return false;
                compilation->status = TA_TINYSCRIPT_OK;
                *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
                ta_restore_emission(&body, &start_body);
                reader.position = function->body;
                body = (ta_body){.function = function, .owner = entry->index, .program = program,
                    .private_disabled = private_disabled, .writer = {&program->code, false}};
            }
            uint8_t assumed = program->assumed_results[entry->index];
            if (assumed != 0 && assumed != function->result_type) {
                /* A recursive call took the result's representation before a
                 * return settled it. Compile the body again returning tagged
                 * values, which every return can give. An assumption that
                 * outlives the restore was made by a body already emitted
                 * (mutual recursion), which cannot change. */
                ta_restore_emission(&body, &start_body);
                if (program->assumed_results[entry->index] != 0 || !function->infer_result)
                    return ta_error(&reader, "recursive returns require a consistent representation");
                function->result_type = TA_DYNAMIC;
                function->infer_result = false;
                reader.position = function->body;
                body = (ta_body){.function = function, .owner = entry->index, .program = program,
                    .private_disabled = private_disabled, .writer = {&program->code, false}};
                goto compile_body;
            }
            ta_version_intrinsic_kernel(&reader, &body, start);
            function->code = (ta_bytes){program->code.data + start, program->code.length - start};
            ta_prepare_worker(compilation, program, entry->index);
            active[entry->index] = false;
            --depth;
        }
    }
    return true;
}

static bool ta_compile_program(ta_compilation *compilation, ta_program *program, ta_tinyscript_compiler *scanner)
{
    /* The tree of the source whose functions lower from it (lower-tree.h), one source at a time. */
    ta_tree_source held = {0};
    bool compiled = ta_compile_functions(compilation, program, &(ta_tree_unit){compilation, scanner, &held});
    ta_tree_release(&held);
    return compiled;
}

/* promise_operation's codes the start uses (promise.c): the body's settlement, the driver's run mode. */
enum { TA_PROMISE_SETTLED = 10, TA_PROMISE_RUN_JOBS = 16 };

static void ta_promise_code(ta_body *body, unsigned operation)
{
    ta_write_byte(&body->writer, TA_OP_F64_CONST);
    ta_write_double(&body->writer, operation);
    ta_box_value(body, TA_NUMBER);
}

/* Evaluate dependencies in source import order. Visiting an active module
 * closes a cycle without executing its declarations twice. All expressions
 * share a single start frame, irrespective of how many modules are linked. */
static bool ta_compile_initializers(ta_compilation *compilation, ta_program *p)
{
    if (!p->start_function) return true;
    ta_function *fn = &p->functions[ta_module_steps(p) - 1];
    ta_body body = {.function = fn, .owner = ta_module_steps(p) - 1, .program = p, .writer = {&p->code, false}};
    size_t start = p->code.length;
    if (p->module_body) {
        /* An async function's start (27.7.5.1), whose callee operand async_start drops. */
        uint32_t self = ta_frame_local(fn, TA_BOOLEAN);
        if (ta_frame_local(fn, TA_DYNAMIC) != self + 1 || ta_frame_local(fn, TA_BOOLEAN) != self + 2) return false;
        body.generator = self + 1;
        ta_box_value(&body, TA_VOID);
        ta_call_intrinsic(&body, TA_INTRINSIC_ASYNC_START);
        ta_index_instruction(&body.writer, TA_OP_LOCAL_SET, self);
    }
    uint32_t root = compilation->request->entry_source, sources = compilation->source_count;
    struct ta_visit { uint32_t source; const ta_dependency *next; };
    bool *visited = ta_allocate(&compilation->arena, sources, _Alignof(bool));
    struct ta_visit *stack = ta_allocate(&compilation->arena, (size_t)sources * sizeof *stack, _Alignof(struct ta_visit));
    if (!visited || !stack) return false;
    ta_zero(visited, sources);
    stack[0] = (struct ta_visit){root, p->plans[root].dependency};
    visited[root] = true;
    uint32_t depth = 1;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) {
                visited[target] = true;
                stack[depth++] = (struct ta_visit){target, p->plans[target].dependency};
            }
            continue;
        }
        for (const ta_module_step *step = p->plans[top->source].first; step; step = step->next) {
            ta_tokens span = *p->sources[top->source];
            span.count = step->end;
            ta_reader r = {compilation, &span, top->source, step->begin};
            const ta_module_binding *b = step->binding;
            if (!b) {
                if (step->pattern) {
                    if (!ta_declare_pattern(&r, &body, TA_PATTERN_MODULE) || r.position != span.count)
                        return ta_error(&r, "unsupported module pattern");
                    continue;
                }
                if (!ta_module_statement(&r, &body) || r.position != span.count)
                    return ta_error(&r, "unsupported module statement");
                continue;
            }
            uint8_t type = b->end ? ta_compile_expression(&r, &body) : TA_VOID;
            if (!type || r.position != span.count) return ta_error(&r, "unsupported module initializer expression");
            if (b->type == TA_DYNAMIC) ta_box_value(&body, type);
            else if (b->type != type) return ta_error(&r, "module initializer type mismatch");
            ta_index_instruction(&body.writer, TA_OP_GLOBAL_SET, b->index);
            if (b->flag) {
                ta_integer(&body.writer, 1);
                ta_index_instruction(&body.writer, TA_OP_GLOBAL_SET, b->flag - 1);
            }
        }
        if (p->plans[top->source].awaits && depth > 1) {
            /* Its importers run from the reaction job its fulfilled evaluation queues
             * (AsyncModuleExecutionFulfilled, 16.2.1.5.3.4), after the jobs it queued: one await. */
            ta_box_value(&body, TA_VOID);
            ta_await_value(&body);
            ta_write_byte(&body.writer, TA_OP_DROP);
        }
        --depth;
    }
    if (p->module_body) {
        ta_box_value(&body, TA_VOID);
        ta_generator_completion(&body);
        ta_write_byte(&body.writer, TA_OP_END);
        fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
        fn = &p->functions[p->start_function - 1];
        body = (ta_body){.function = fn, .owner = p->start_function - 1, .program = p, .writer = {&p->code, body.writer.failed}};
        start = p->code.length;
        /* The start calls the body, runs the jobs, then settles on the body's promise (d-tla-settle). */
        ta_promise_code(&body, TA_PROMISE_SETTLED);
        ta_call_definition(&body, p->module_body - 1);
        p->exception_tag = true;
    }
    if (p->uses_promise) {
        /* The module's evaluation ends with the jobs it queued run (9.5, HostEnqueuePromiseJob: the
         * queue empties once no code runs), before the export the host called: the driver's run mode. */
        ta_promise_code(&body, TA_PROMISE_RUN_JOBS);
        ta_dynamic_constant(&body.writer, TA_VOID);
        ta_dynamic_constant(&body.writer, TA_VOID);
        ta_call_intrinsic(&body, TA_INTRINSIC_PROMISE_OPERATION);
        ta_write_byte(&body.writer, TA_OP_DROP);
    }
    if (p->module_body) {
        ta_dynamic_constant(&body.writer, TA_VOID);
        ta_call_intrinsic(&body, TA_INTRINSIC_PROMISE_OPERATION);
        ta_write_byte(&body.writer, TA_OP_DROP);
    }
    ta_write_byte(&body.writer, TA_OP_END);
    fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
    return !body.writer.failed;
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

/* A line and byte column in a source, found by reading forward from the last one asked for. */
typedef struct {
    const ta_tinyscript_source *sources;
    uint32_t source, offset, line, column;
} ta_source_cursor;

static void ta_locate(ta_source_cursor *cursor, uint32_t source, uint32_t offset)
{
    if (cursor->line == 0 || source != cursor->source || offset < cursor->offset)
        *cursor = (ta_source_cursor){cursor->sources, source, 0, 1, 1};
    ta_bytes text = cursor->sources[source].text;
    for (; cursor->offset < offset && cursor->offset < text.length; ++cursor->offset) {
        if (text.data[cursor->offset] == '\n') {
            ++cursor->line;
            cursor->column = 1;
        } else ++cursor->column;
    }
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
    ta_source_cursor cursor = {.sources = compilation->sources};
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
                ta_locate(&cursor, site->source, site->offset);
                if (first || site->source != source || cursor.line != line || cursor.column != column) {
                    uint32_t wasm = program->intrinsic_count + function;
                    ta_write_unsigned(&entries, wasm - written_function);
                    ta_write_unsigned(&entries, first ? ordinal : ordinal - written_ordinal);
                    ta_write_unsigned(&entries, site->source);
                    ta_write_unsigned(&entries, cursor.line);
                    ta_write_unsigned(&entries, cursor.column);
                    written_function = wasm;
                    written_ordinal = ordinal;
                    source = site->source;
                    line = cursor.line;
                    column = cursor.column;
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

static ta_tinyscript_status ta_compile_module(const ta_compile_call *compile)
{
    ta_tinyscript_compiler *compiler = compile->compiler;
    const ta_tinyscript_compile_request *request = compile->request;
    ta_tinyscript_compile_result *result = compile->result;
    if (request == NULL || result == NULL || request->source_count == 0 ||
        request->entry_source >= request->source_count ||
        request->sources == NULL || request->workspace.data == NULL || result->image.data == NULL)
        return TA_TINYSCRIPT_INVALID;
    if (request->script_count > request->source_count || (request->script_count && !request->scripts) || !ta_valid_layouts(request) ||
        !ta_valid_session_variables(request))
        return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        if (unit.source >= request->source_count || !unit.export_name.data || !unit.export_name.length ||
            unit.export_name.length > UINT32_MAX || !ta_valid_utf8(unit.export_name) ||
            ta_equal(unit.export_name, ta_text("tinyscript.exception")) ||
            ta_equal(unit.export_name, ta_text("memory"))) return TA_TINYSCRIPT_INVALID;
        if (unit.declare_name.length &&
            (!unit.declare_name.data || unit.declare_name.length > UINT32_MAX || !ta_valid_utf8(unit.declare_name) ||
             ta_equal(unit.declare_name, ta_text("tinyscript.exception")) ||
             ta_equal(unit.declare_name, ta_text("memory")) || ta_equal(unit.declare_name, unit.export_name)))
            return TA_TINYSCRIPT_INVALID;
    }
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        .request = request, .source_count = request->source_count, .diagnostic = &result->diagnostic,
        .arena = {.data = request->workspace.data, .capacity = request->workspace.capacity},
        .wrapped = compile->wrapped,
    };
    ta_program *program = ta_allocate(&compilation.arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    program->scratch = &compilation.arena;
    program->literal_base = compile->literal_base;
    program->linked = compile->linked;
    program->exception_tag = compile->linked;
    /* The host module, namespace modules and resolved imports join the
     * request's sources as the table grows. */
    if (!ta_reserve_sources(&compilation, program, request->source_count + 1)) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t index = 0; index < request->source_count; ++index) {
        ta_tinyscript_source source = request->sources[index];
        if (source.name.length == 0 || source.name.data == NULL || source.name.length > UINT32_MAX ||
            (source.text.length != 0 && source.text.data == NULL) || source.text.length > UINT32_MAX)
            return TA_TINYSCRIPT_INVALID;
        compilation.sources[index] = source;
    }
    if (!compiler) compiler = ta_scanner_open(&compilation.arena, (compilation.arena.capacity - compilation.arena.used) / 2);
    if (!compiler || !ta_inventory(&compilation, program, compiler))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    size_t available = compilation.arena.capacity - compilation.arena.used;
    size_t capacity = available / 4;
    if (capacity > result->image.capacity) capacity = result->image.capacity;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    program->code = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    program->data = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    program->arity = compilation.supplied_arguments < TA_SOURCE_PARAMETERS ?
        compilation.supplied_arguments : TA_SOURCE_PARAMETERS;
    if (!program->arity) program->arity = 1;
    bool calls_number = false, names_conversion = false;
    for (uint32_t i = 0; i < compilation.source_count; ++i) {
        const ta_tokens *source = program->sources[i];
        for (uint32_t j = 0; j + 2 < source->count; ++j) {
            if (!program->arity && ta_is(source->tokens[j], "instanceof")) program->arity = 1;
            ta_token token = source->tokens[j];
            if (ta_is(token, "[") || ta_is(token, "Reflect") || ta_is(token, "Object")) program->dynamic_visitors = true;
            /* Number(x), Math.max, min and hypot convert an object argument on the wider visitor's guest frame; an object
             * Number(x) converts with guest code has a valueOf or a toString the program names. */
            if (ta_is(token, "Number") && ta_is(source->tokens[j + 1], "(")) calls_number = true;
            if (ta_is(token, "valueOf") || ta_is(token, "toString")) names_conversion = true;
            /* A JSON call that can reach its guest body passes the callback's arguments (d-json-guest). */
            if (ta_is(token, "JSON") && ta_is(source->tokens[j + 1], ".") && j + 3 < source->count &&
                (ta_is(source->tokens[j + 2], "parse") || ta_is(source->tokens[j + 2], "stringify")) &&
                ta_is(source->tokens[j + 3], "(") && program->arity < 3 &&
                ta_json_route(source, j + 4, ta_is(source->tokens[j + 2], "stringify")))
                program->arity = 3;
            if (!ta_is(token, ".")) continue;
            ta_token field = source->tokens[j + 1];
            for (unsigned k = 0; k < TA_ARRAY_VISITORS; ++k)
                if (ta_is(field, ta_array_visitors[k].name)) program->dynamic_visitors = true;
            if (ta_is(field, "apply") || ta_is(field, "bind")) program->arity = TA_SOURCE_PARAMETERS;
            if (j && ta_is(source->tokens[j - 1], "Math") && (ta_is(field, "max") || ta_is(field, "min") || ta_is(field, "hypot")))
                program->dynamic_visitors = true;
            /* Array.prototype.indexOf and lastIndexOf on an array-like convert its length on the wider visitor's guest frame. */
            if (j && ta_is(source->tokens[j - 1], "prototype") && (ta_is(field, "indexOf") || ta_is(field, "lastIndexOf")))
                program->dynamic_visitors = true;
            if (!ta_is(source->tokens[j + 2], "(")) continue;
            if (j && ta_is(source->tokens[j - 1], "Reflect") && (ta_is(field, "apply") || ta_is(field, "construct"))) {
                program->arity = TA_SOURCE_PARAMETERS;
                break;
            }
            for (unsigned k = 0; k < TA_ARRAY_VISITORS; ++k) {
                if (!ta_is(field, ta_array_visitors[k].name)) continue;
                unsigned supplied = ta_array_visitors[k].numeric ? 4u : 3u;
                if (program->arity < supplied) program->arity = supplied;
                break;
            }
        }
    }
    if (calls_number && names_conversion) program->dynamic_visitors = true;
    if (program->dynamic_visitors && program->arity < 4) program->arity = 4;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].parameter_count > program->arity) program->arity = program->functions[i].parameter_count;
    if (program->arity < compile->arity) program->arity = compile->arity;
    if (!program->data.data) return TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_regexes(&compilation, program)) return compilation.status ? compilation.status : TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_namespaces(&compilation, program)) return compilation.status ? compilation.status : TA_TINYSCRIPT_LIMIT;
    for (ta_module_binding *b = program->bindings; b; b = b->next) {
        if (program->evaluate_modules || b->literal.kind != TA_LITERAL_STRING) continue;
        ta_reader at = {&compilation, program->sources[b->source], b->source, 0};
        ta_body literals = {.program = program};
        uint32_t offset;
        if (!ta_intern_string(&at, &literals, b->literal, &offset, NULL)) return compilation.status;
        b->bits |= offset;
    }
    if (!ta_inventory_closures(&compilation, program) || !ta_mark_arguments(program) || !ta_size_definitions(program) ||
        !ta_compile_program(&compilation, program, compiler) ||
        !ta_compile_initializers(&compilation, program) || !ta_build_dispatch(&compilation, program) ||
        (program->dispatch && (!ta_build_descriptor_driver(program) || !ta_build_own_value_driver(program) || !ta_build_iterable_driver(program))) || !ta_reserve_sources(&compilation, program, compilation.source_count + 1) ||
        !ta_build_visitors(&compilation, program, compiler, compilation.source_count) ||
        (program->dispatch && !ta_build_coercion_driver(&compilation, program)))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    /* A call names its target in a two-byte LEB operand, intrinsics first:
     * the image format's limit. */
    if (program->function_count + program->intrinsic_count >= (1u << 14)) {
        ta_fail(&compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
            "functions and intrinsics exceed the image's 16384 call targets", request->entry_source, 0});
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
    if (!ta_collect_positions(&compilation, program)) return TA_TINYSCRIPT_LIMIT;
    ta_image image = {
        .bindings = program->bindings, .binding_count = program->binding_count,
        .flag_count = program->flag_count, .start_function = program->start_function,
        .functions = program->functions, .count = program->function_count, .entry_source = request->entry_source,
        .data = {program->data.data, program->data.length}, .debug = request->debug != 0,
        .sources = compilation.sources, .source_count = compilation.source_count,
        .exception_tag = program->exception_tag, .input_memory = program->input_memory, .export_memory = program->export_memory || program->input_memory,
        .own_value_driver = program->own_value_driver ? program->own_value_driver + program->intrinsic_count : 0,
        .iterable_driver = program->iterable_driver ? program->iterable_driver + program->intrinsic_count : 0,
        .coercions = program->coercions,
        .definition_driver = program->definition_driver ? program->definition_driver + program->intrinsic_count : 0,
        .dispatch = program->dispatch ? program->dispatch + program->intrinsic_count + 1u : 0,
        .array_visitor = program->array_visitor, .promise_driver = program->promise_driver, .async_generator_driver = program->async_generator_driver, .wide_visitor = program->array_visitor && program->extended_visitors,
        .table_functions = program->table_functions, .table_count = program->table_count, .call_arity = program->arity + 3,
        .imports = program->intrinsics, .import_count = program->intrinsic_count, .layouts = program->layouts,
        .regexps = program->regexps, .namespaces = program->namespace_section,
        .positions = program->position_section, .literal_base = program->literal_base,
        .session_variables = request->session_variables, .session_variable_count = request->session_variable_count,
    };
    if (image.input_memory && image.data.length > TA_INPUT_ADDRESS) return TA_TINYSCRIPT_LIMIT;
    if (!ta_emit(&image, &result->image, &compilation.arena)) {
        result->image.length = 0;
        return TA_TINYSCRIPT_LIMIT;
    }
    return TA_TINYSCRIPT_OK;
}


ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result)
{
    return ta_compile_module(&(ta_compile_call){.request = request, .result = result});
}

ta_tinyscript_status ta_compile_linked(const ta_compile_call *compile)
{
    return ta_compile_module(compile);
}

ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result)
{
    if (compiler == NULL) return TA_TINYSCRIPT_INVALID;
    return ta_compile_module(&(ta_compile_call){.compiler = compiler, .request = request, .result = result});
}
