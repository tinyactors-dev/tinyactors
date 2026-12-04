/* Modules: source resolution, imports, the host module and module bindings. */
#include "compiler-internal.h"

static bool ta_relative_path(ta_bytes path)
{
    size_t start = 0;
    for (size_t index = 0; index <= path.length; ++index) {
        uint8_t byte = index == path.length ? '/' : path.data[index];
        if (byte == '/') {
            ta_bytes part = {path.data + start, index - start};
            if (part.length == 0 || ta_equal(part, ta_text(".")) || ta_equal(part, ta_text(".."))) return false;
            start = index + 1;
        } else if (byte < 32 || byte == '\\' || byte == ':') return false;
    }
    return true;
}

static uint32_t ta_resolve_source(ta_reader *reader, ta_bytes folder, ta_bytes relative)
{
    ta_compilation *compilation = reader->compilation;
    const ta_tinyscript_compile_request *request = compilation->request;
    if (request->resolve == NULL || !ta_relative_path(relative) ||
        (folder.length != 0 && !ta_relative_path((ta_bytes){folder.data, folder.length - 1}))) return UINT32_MAX;
    ta_token token = ta_peek(reader);
    uint8_t *path = NULL;
    if (compilation->source_count < TA_MAX_FUNCTIONS && folder.length <= SIZE_MAX - relative.length)
        path = ta_allocate(&compilation->arena, folder.length + relative.length, 1);
    if (path == NULL) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"module workspace exhausted", reader->source_index, token.offset});
        return UINT32_MAX;
    }
    ta_copy(path, folder.data, folder.length);
    ta_copy(path + folder.length, relative.data, relative.length);
    ta_bytes name = {path, folder.length + relative.length};
    ta_bytes text = {0};
    ta_tinyscript_status status = request->resolve(request->resolve_context, name, &text);
    if (status != TA_TINYSCRIPT_OK || (text.length != 0 && text.data == NULL) || text.length > UINT32_MAX) {
        ta_fail(compilation, status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_INVALID : status,
                (ta_tinyscript_diagnostic){"could not resolve imported source", reader->source_index, token.offset});
        return UINT32_MAX;
    }
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){name, text};
    return index;
}

/* This source has a unique address. Only its wrapper can emit the host
 * intrinsic. A user module may freely bind the same spellings. */
const uint8_t ta_host_source[] =
    "export function request(method:unknown,args:unknown):unknown{return exchange(method,args);}";

static uint32_t ta_import_source(ta_reader *reader)
{
    ta_token path = ta_peek(reader);
    if (path.kind == TA_LITERAL_STRING && path.text.length >= 2 &&
        ta_equal((ta_bytes){path.text.data + 1, path.text.length - 2}, ta_text("tinyscript:host"))) {
        ta_compilation *comp = reader->compilation;
        ++reader->position;
        for (uint32_t i = 0; i < comp->source_count; ++i)
            if (comp->sources[i].text.data == ta_host_source) return i;
        if (comp->source_count == TA_MAX_FUNCTIONS) return UINT32_MAX;
        uint32_t source = comp->source_count++;
        comp->sources[source] = (ta_tinyscript_source){ta_text("tinyscript:host.ts"),
            {ta_host_source, sizeof ta_host_source - 1}};
        return source;
    }
    if (path.kind != TA_LITERAL_STRING || path.text.length < 5 ||
        path.text.data[1] != '.' || path.text.data[2] != '/') return UINT32_MAX;
    ta_bytes relative = {path.text.data + 3, path.text.length - 4};
    const ta_compilation *compilation = reader->compilation;
    ta_bytes caller = compilation->sources[reader->source_index].name;
    size_t parent = caller.length;
    while (parent != 0 && caller.data[parent - 1] != '/')
        --parent;
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        ta_bytes name = compilation->sources[index].name;
        if (name.length >= parent && ta_equal((ta_bytes){name.data, parent}, (ta_bytes){caller.data, parent}) &&
            ta_equal((ta_bytes){name.data + parent, name.length - parent}, relative)) {
            ++reader->position;
            return index;
        }
    }
    uint32_t resolved = ta_resolve_source(reader, (ta_bytes){caller.data, parent}, relative);
    if (resolved != UINT32_MAX) ++reader->position;
    return resolved;
}

void ta_include_module(ta_program *program, uint32_t source)
{
    if (!program->wanted[source]) {
        program->wanted[source] = true;
        program->modules[program->module_count++] = source;
    }
}

bool ta_imports(ta_reader *reader, ta_program *program)
{
    uint32_t start = program->import_count;
    if (ta_peek(reader).kind != TA_LITERAL_STRING) {
        if (!ta_expect(reader, "{")) return false;
        while (!ta_take(reader, "}")) {
            if (program->import_count == TA_MAX_FUNCTIONS) return ta_error(reader, "too many imports");
            ta_import *item = &program->imports[program->import_count++];
            item->source = reader->source_index;
            if (!ta_identifier(reader, &item->original)) return false;
            item->name = item->original;
            if (ta_take(reader, "as") && !ta_identifier(reader, &item->name)) return false;
            if (!ta_take(reader, ",")) {
                if (!ta_expect(reader, "}")) return false;
                break;
            }
        }
        if (!ta_expect(reader, "from")) return false;
    }
    uint32_t source = ta_import_source(reader);
    if (source == UINT32_MAX) return ta_error(reader, "import must name a supplied relative JS or TS file");
    ta_include_module(program, source);
    ta_module_plan *plan = &program->plans[reader->source_index];
    ta_dependency *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_dependency));
    if (!edge) return ta_error(reader, "module dependencies exceed workspace");
    *edge = (ta_dependency){.source = source};
    if (plan->last_dependency) plan->last_dependency->next = edge;
    else plan->dependency = edge;
    plan->last_dependency = edge;
    for (uint32_t index = start; index < program->import_count; ++index)
        program->imports[index].target = source;
    return ta_end_statement(reader);
}

uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (!program->functions[index].script && program->functions[index].source == source && ta_equal(program->functions[index].name, name))
            return index;
    return UINT32_MAX;
}

bool ta_bigint_token(ta_token token)
{
    return token.kind == TA_LITERAL_NUMBER && token.text.length > 1 &&
        token.text.data[token.text.length - 1] == 'n';
}

const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name)
{
    for (const ta_module_binding *b = p->bindings; b; b = b->next)
        if (b->source == source && ta_equal(b->name, name)) return b;
    return NULL;
}

const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name)
{
    if (!p->bindings) return NULL;
    const ta_module_binding *b = ta_own_binding(p, source, name);
    if (b) return b;
    for (uint32_t i = 0; i < p->import_count; ++i) {
        const ta_import *item = &p->imports[i];
        if (item->source == source && ta_equal(item->name, name))
            return ta_own_binding(p, item->target, item->original);
    }
    return NULL;
}

bool ta_add_module_step(ta_reader *r, ta_program *p, const ta_module_binding *binding,
                               uint32_t begin, uint32_t end)
{
    ta_module_plan *plan = &p->plans[r->source_index];
    ta_module_step *step = ta_allocate(p->scratch, sizeof *step, _Alignof(ta_module_step));
    if (!step) return ta_error(r, "module initialization exceeds workspace");
    *step = (ta_module_step){.binding = binding, .begin = begin, .end = end};
    if (plan->last) plan->last->next = step;
    else plan->first = step;
    plan->last = step;
    return true;
}

/* Keep the grammar's expression span. A graph of primitive constants can
 * live entirely in the image. An observable initializer switches the graph
 * to ordered evaluation, with lexical bindings uninitialized on entry. */
bool ta_module_declaration(ta_reader *r, ta_program *p, bool writable, bool exported, bool hoisted)
{
    do {
        ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
        if (!b) return ta_error(r, "module bindings exceed workspace");
        *b = (ta_module_binding){.writable = writable, .exported = exported, .source = r->source_index,
            .index = p->binding_count, .hoisted = hoisted};
        uint32_t end_offset = ta_peek(r).declarator_end;
        if (!ta_identifier(r, &b->name)) return false;
        if (ta_equal(b->name, ta_text("eval")) || ta_equal(b->name, ta_text("arguments")))
            return ta_error(r, "eval and arguments cannot be bound in strict code");
        /* A var may repeat a var, including one a nested statement hoisted:
         * the step assigns the one binding. */
        const ta_module_binding *previous = ta_own_binding(p, b->source, b->name);
        bool repeated = previous && hoisted && previous->hoisted;
        if (repeated) b->index = previous->index;
        else if (previous || ta_find_function(p, b->source, b->name) != UINT32_MAX)
            return ta_error(r, "duplicate module binding");
        uint8_t annotation = ta_annotation(r, 0, NULL);
        uint8_t kind = TA_VOID;
        if (ta_take(r, "=")) {
            b->begin = r->position;
            while (r->position < r->source->count && ta_peek(r).offset < end_offset) ++r->position;
            b->end = r->position;
            if (b->end <= b->begin) return ta_error(r, "missing module initializer");
            ta_token first = r->source->tokens[b->begin];
            bool negative = b->end - b->begin == 2 && ta_is(first, "-");
            b->literal = negative ? r->source->tokens[b->begin + 1] : first;
            if ((negative || b->end - b->begin == 1) && b->literal.kind == TA_LITERAL_NUMBER && !ta_bigint_token(b->literal)) {
                double n;
                if (!ta_parse_number(b->literal.text, TA_NUMBER_SOURCE, &n)) return ta_error(r, "invalid module number");
                b->bits = (ta_binary64){.number = negative ? -n : n}.bits;
                kind = TA_NUMBER;
            } else if (b->end - b->begin == 1 && first.kind == TA_LITERAL_STRING) kind = TA_STRING;
            else if (b->end - b->begin == 1 && ta_is(first, "null")) kind = TA_NULL;
            else if (b->end - b->begin == 1 && (ta_is(first, "true") || ta_is(first, "false"))) {
                kind = TA_BOOLEAN;
                b->bits = ta_is(first, "true");
            } else { p->evaluate_modules = true; kind = TA_DYNAMIC; }
        } else if (!writable) return ta_error(r, "const requires a module initializer");
        if (annotation && annotation != TA_DYNAMIC && kind != TA_DYNAMIC && annotation != kind)
            return ta_error(r, "module initializer type mismatch");
        b->type = annotation ? annotation : (writable || kind == TA_VOID ? TA_DYNAMIC : kind);
        if (b->type == TA_VOID) b->type = TA_DYNAMIC;
        if (b->type == TA_DYNAMIC && kind != TA_NUMBER) b->bits |= ta_tag_prefix(kind);
        if (repeated) {
            b->type = TA_DYNAMIC;
            p->evaluate_modules = true;
            if (b->end && !ta_add_module_step(r, p, b, b->begin, b->end)) return false;
            continue;
        }
        if (p->last_binding) p->last_binding->next = b;
        else p->bindings = b;
        p->last_binding = b;
        ++p->binding_count;
        if ((!hoisted || b->end) && !ta_add_module_step(r, p, b, b->begin, b->end)) return false;
    } while (ta_take(r, ","));
    return ta_end_statement(r);
}

/* A var inside a top-level statement belongs to the module's scope, as
 * one in a function body belongs to the function. Nested functions and
 * classes keep their own. The statement's step assigns it when it runs. */
bool ta_hoist_module_vars(ta_reader *r, ta_program *p, uint32_t first)
{
    const ta_token *tokens = r->source->tokens;
    ta_reader at = *r;
    /* A private name outside every class body is an early error. */
    for (uint32_t i = first; i < r->position; ++i) {
        ta_token name = tokens[i];
        if (name.class_end && ta_is(name, "class")) {
            at.position = i;
            i = ta_token_at_byte(&at, name.class_end) - 1;
        } else if (name.kind != TA_LITERAL_STRING && name.text.length > 1 && name.text.data[0] == '#') {
            at.position = i;
            return ta_error(&at, "private name outside a class body");
        }
    }
    for (uint32_t i = first; i < r->position; ++i) {
        ta_token name = tokens[i];
        if (name.form) {
            at.position = i;
            i = ta_token_at_byte(&at, name.function_end) - 1;
            continue;
        }
        if (name.class_end && ta_is(name, "class")) {
            at.position = i;
            i = ta_token_at_byte(&at, name.class_end) - 1;
            continue;
        }
        if (!name.function_var) continue;
        at.position = i;
        if (name.kind != TA_WORD || !name.identifier) return ta_error(&at, "unsupported var binding");
        if (ta_equal(name.text, ta_text("eval")) || ta_equal(name.text, ta_text("arguments")))
            return ta_error(&at, "eval and arguments cannot be bound in strict code");
        const ta_module_binding *previous = ta_own_binding(p, r->source_index, name.text);
        if (previous) {
            if (!previous->hoisted) return ta_error(&at, "duplicate module binding");
            continue;
        }
        if (ta_find_function(p, r->source_index, name.text) != UINT32_MAX) return ta_error(&at, "duplicate module binding");
        ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
        if (!b) return ta_error(&at, "module bindings exceed workspace");
        *b = (ta_module_binding){.name = name.text, .writable = true, .hoisted = true, .source = r->source_index,
            .index = p->binding_count++, .type = TA_DYNAMIC, .bits = ta_tag_prefix(TA_VOID)};
        if (p->last_binding) p->last_binding->next = b;
        else p->bindings = b;
        p->last_binding = b;
    }
    return true;
}
