#include "compiler-internal.h"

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
static bool ta_compile_program(ta_compilation *compilation, ta_program *program)
{
    uint32_t count = program->function_count;
    ta_pending_body *pending = ta_allocate(&compilation->arena, (size_t)count * sizeof *pending + 1, _Alignof(ta_pending_body));
    bool *active = ta_allocate(&compilation->arena, (size_t)count + 1, _Alignof(bool));
    if (!pending || !active) return false;
    ta_zero(active, count);
    for (uint32_t root = 0; root < program->function_count; ++root) {
        if (program->functions[root].code.data != NULL || root + 1 == program->start_function) continue;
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
            ta_emission_mark start_body = ta_mark_emission(&body);
            bool private_disabled = false;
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
            if (assumed != 0 && assumed != function->result_type)
                return ta_error(&reader, "recursive returns require a consistent representation");
            ta_version_intrinsic_kernel(&reader, &body, start);
            function->code = (ta_bytes){program->code.data + start, program->code.length - start};
            ta_prepare_worker(compilation, program, entry->index);
            active[entry->index] = false;
            --depth;
        }
    }
    return true;
}

/* Evaluate dependencies in source import order. Visiting an active module
 * closes a cycle without executing its declarations twice. All expressions
 * share a single start frame, irrespective of how many modules are linked. */
static bool ta_compile_initializers(ta_compilation *compilation, ta_program *p)
{
    if (!p->start_function) return true;
    ta_function *fn = &p->functions[p->start_function - 1];
    ta_body body = {.function = fn, .owner = p->start_function - 1, .program = p, .writer = {&p->code, false}};
    size_t start = p->code.length;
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
        --depth;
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

static ta_tinyscript_status ta_compile_module(ta_tinyscript_compiler *compiler,
                                              const ta_tinyscript_compile_request *request,
                                              ta_tinyscript_compile_result *result)
{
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
    }
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        .request = request, .source_count = request->source_count, .diagnostic = &result->diagnostic,
        .arena = {.data = request->workspace.data, .capacity = request->workspace.capacity},
    };
    ta_program *program = ta_allocate(&compilation.arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    program->scratch = &compilation.arena;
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
    for (uint32_t i = 0; i < compilation.source_count; ++i) {
        const ta_tokens *source = program->sources[i];
        for (uint32_t j = 0; j + 2 < source->count; ++j) {
            if (!program->arity && ta_is(source->tokens[j], "instanceof")) program->arity = 1;
            ta_token token = source->tokens[j];
            if (ta_is(token, "[") || ta_is(token, "Reflect") || ta_is(token, "Object")) program->dynamic_visitors = true;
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
    if (program->dynamic_visitors && program->arity < 4) program->arity = 4;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].parameter_count > program->arity) program->arity = program->functions[i].parameter_count;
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
        !ta_compile_program(&compilation, program) ||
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
        .array_visitor = program->array_visitor, .wide_visitor = program->array_visitor && program->extended_visitors,
        .table_functions = program->table_functions, .table_count = program->table_count, .call_arity = program->arity + 3,
        .imports = program->intrinsics, .import_count = program->intrinsic_count, .layouts = program->layouts,
        .regexps = program->regexps, .namespaces = program->namespace_section,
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
    return ta_compile_module(NULL, request, result);
}

ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result)
{
    if (compiler == NULL) return TA_TINYSCRIPT_INVALID;
    return ta_compile_module(compiler, request, result);
}
