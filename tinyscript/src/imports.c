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

typedef struct { ta_program *program; ta_bytes folder, relative; } ta_source_path;

static uint32_t ta_resolve_source(ta_reader *reader, ta_source_path source)
{
    ta_compilation *compilation = reader->compilation;
    ta_bytes folder = source.folder, relative = source.relative;
    const ta_tinyscript_compile_request *request = compilation->request;
    if (request->resolve == NULL || !ta_relative_path(relative) ||
        (folder.length != 0 && !ta_relative_path((ta_bytes){folder.data, folder.length - 1}))) return UINT32_MAX;
    ta_token token = ta_peek(reader);
    uint8_t *path = NULL;
    if (ta_reserve_sources(compilation, source.program, compilation->source_count + 1) && folder.length <= SIZE_MAX - relative.length)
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

/* These sources have unique addresses. Only their wrappers can emit the host and compiler
 * intrinsics. A user module may freely bind the same spellings. */
const uint8_t ta_host_source[] =
    "export function request(method:unknown,args:unknown):unknown{return exchange(method,args);}";
const uint8_t ta_compiler_source[] =
    "export function compile(parameters:unknown,body:unknown):unknown{return compileSource(parameters,body);}";

static uint32_t ta_import_source(ta_reader *reader, ta_program *program)
{
    ta_token path = ta_peek(reader);
    static const struct { const char *specifier, *name; const uint8_t *text; size_t length; } builtins[] = {
        {"tinyscript:host", "tinyscript:host.ts", ta_host_source, sizeof ta_host_source - 1},
        {"tinyscript:compiler", "tinyscript:compiler.ts", ta_compiler_source, sizeof ta_compiler_source - 1},
    };
    for (unsigned k = 0; k < sizeof builtins / sizeof builtins[0]; ++k) {
        if (path.kind != TA_LITERAL_STRING || path.text.length < 2 ||
            !ta_equal((ta_bytes){path.text.data + 1, path.text.length - 2}, ta_text(builtins[k].specifier))) continue;
        ta_compilation *comp = reader->compilation;
        ++reader->position;
        for (uint32_t i = 0; i < comp->source_count; ++i)
            if (comp->sources[i].text.data == builtins[k].text) return i;
        if (!ta_reserve_sources(comp, program, comp->source_count + 1)) return UINT32_MAX;
        uint32_t source = comp->source_count++;
        comp->sources[source] = (ta_tinyscript_source){ta_text(builtins[k].name), {builtins[k].text, builtins[k].length}};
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
    uint32_t resolved = ta_resolve_source(reader, (ta_source_path){program, {caller.data, parent}, relative});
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

/* An export or import name: an IdentifierName, reserved words included,
 * or a string literal without escapes. */
static bool ta_export_name(ta_reader *reader, ta_bytes *name)
{
    ta_token token = ta_peek(reader);
    if (token.kind == TA_WORD && token.text.length) {
        ++reader->position;
        *name = token.text;
        return true;
    }
    if (token.kind == TA_LITERAL_STRING && token.text.length >= 2) {
        ta_bytes inner = {token.text.data + 1, token.text.length - 2};
        for (size_t i = 0; i < inner.length; ++i)
            if (inner.data[i] == '\\' || inner.data[i] == '"') return ta_error(reader, "unsupported escaped module export name");
        ++reader->position;
        *name = inner;
        return true;
    }
    return ta_error(reader, "expected an export name");
}

/* `type` before a specifier makes it a type-only one: `type A`, `type A as
 * B`, `type as as B`; but `type`, `type as B` and `type, ...` name a value
 * called type. */
static bool ta_type_specifier(const ta_reader *reader)
{
    const ta_token *tokens = reader->source->tokens;
    uint32_t at = reader->position;
    if (at + 1 >= reader->source->count || !ta_is(tokens[at], "type")) return false;
    ta_token next = tokens[at + 1];
    if (ta_is(next, ",") || ta_is(next, "}")) return false;
    if (!ta_is(next, "as")) return true;
    return at + 2 < reader->source->count && ta_is(tokens[at + 2], "as");
}

/* A contextual keyword (from, as) is written without escapes. */
static bool ta_keyword(ta_reader *reader, const char *spelling)
{
    ta_token token = ta_peek(reader);
    if (!ta_is(token, spelling)) return false;
    if (token.source_end - token.offset != token.text.length) return ta_early_error(reader, "escaped contextual keyword");
    ++reader->position;
    return true;
}

/* The next code point of an attribute key's text, its escapes decoded. */
static uint32_t ta_key_code_point(ta_bytes text, size_t *at)
{
    uint8_t byte = text.data[(*at)++];
    if (byte != '\\' || *at >= text.length) return byte;
    uint8_t escape = text.data[(*at)++];
    if (escape != 'u') return escape;
    bool braced = *at < text.length && text.data[*at] == '{';
    if (braced) ++*at;
    uint32_t value = 0;
    for (unsigned digits = 0; *at < text.length && (braced || digits < 4); ++digits) {
        uint8_t digit = text.data[*at];
        if (braced && digit == '}') { ++*at; break; }
        uint32_t nibble = digit <= '9' ? (uint32_t)(digit - '0') : (uint32_t)((digit | 0x20) - 'a' + 10);
        value = value * 16 + nibble;
        ++*at;
    }
    /* Past ASCII an escape never equals a raw UTF-8 byte. */
    return value < 0x80 ? value : value | UINT32_C(0x80000000);
}

/* Two attribute keys name one key when their values agree, whether written
 * as identifiers or strings, escaped or not. Non-ASCII text compares by its
 * bytes and an escape past ASCII by its value, so the two never meet. */
static bool ta_same_key(ta_bytes left, ta_bytes right)
{
    size_t i = 0, j = 0;
    while (i < left.length && j < right.length) {
        if (ta_key_code_point(left, &i) != ta_key_code_point(right, &j)) return false;
    }
    return i == left.length && j == right.length;
}

static ta_bytes ta_key_text(const ta_reader *reader, ta_token token)
{
    ta_bytes text = reader->compilation->sources[reader->source_index].text;
    text = (ta_bytes){text.data + token.offset, token.source_end - token.offset};
    if (token.kind == TA_LITERAL_STRING && text.length >= 2) text = (ta_bytes){text.data + 1, text.length - 2};
    return text;
}

/* Import attributes, with { type: "json" }, are checked and skipped: each
 * key once (ECMA-262 16.2.2.1, WithClause). */
static bool ta_attributes(ta_reader *reader)
{
    if (!ta_take(reader, "with") && !ta_take(reader, "assert")) return true;
    if (!ta_expect(reader, "{")) return false;
    uint32_t first = reader->position;
    while (!ta_take(reader, "}")) {
        ta_token key = ta_peek(reader);
        if (key.kind != TA_WORD && key.kind != TA_LITERAL_STRING) return ta_error(reader, "expected an attribute key");
        for (uint32_t at = first; at < reader->position; ++at) {
            ta_token earlier = reader->source->tokens[at];
            bool is_key = at == first || ta_is(reader->source->tokens[at - 1], ",");
            if (is_key && ta_same_key(ta_key_text(reader, earlier), ta_key_text(reader, key)))
                return ta_early_error(reader, "duplicate import attribute key");
        }
        ++reader->position;
        if (!ta_expect(reader, ":")) return false;
        if (ta_peek(reader).kind != TA_LITERAL_STRING) return ta_error(reader, "an import attribute value is a string");
        ++reader->position;
        if (!ta_take(reader, ",") && !ta_is(ta_peek(reader), "}")) return ta_error(reader, "unclosed import attributes");
    }
    return true;
}

static bool ta_add_dependency(ta_reader *reader, ta_program *program, uint32_t source)
{
    ta_include_module(program, source);
    ta_module_plan *plan = &program->plans[reader->source_index];
    ta_dependency *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_dependency));
    if (!edge) return ta_error(reader, "module dependencies exceed workspace");
    *edge = (ta_dependency){.source = source};
    if (plan->last_dependency) plan->last_dependency->next = edge;
    else plan->dependency = edge;
    plan->last_dependency = edge;
    return true;
}

/* The generated module whose binding "namespace" is the namespace object of
 * source: made the first time a namespace is asked for, its text written
 * once every module is read (ta_namespace_text). */
static uint32_t ta_namespace_module(ta_reader *reader, ta_program *program, uint32_t source)
{
    if (program->namespace_module[source]) return program->namespace_module[source] - 1;
    ta_compilation *compilation = reader->compilation;
    ta_bytes name = compilation->sources[source].name;
    static const char suffix[] = "#namespace";
    uint8_t *text = ta_reserve_sources(compilation, program, compilation->source_count + 1) ?
        ta_allocate(&compilation->arena, name.length + sizeof suffix - 1, 1) : NULL;
    if (!text) {
        ta_error(reader, "too many modules");
        return UINT32_MAX;
    }
    ta_copy(text, name.data, name.length);
    ta_copy(text + name.length, suffix, sizeof suffix - 1);
    uint32_t module = compilation->source_count++;
    compilation->sources[module] = (ta_tinyscript_source){{text, name.length + sizeof suffix - 1}, {0}};
    program->namespace_module[source] = module + 1;
    program->namespace_target[module] = source + 1;
    return module;
}

static ta_bytes ta_namespace_binding(void)
{
    return ta_text("namespace");
}

/* An imported binding is a strict-mode BindingIdentifier: never eval or
 * arguments. */
static bool ta_import_binding(ta_reader *reader, ta_bytes *name)
{
    if (ta_is(ta_peek(reader), "eval") || ta_is(ta_peek(reader), "arguments"))
        return ta_early_error(reader, "eval and arguments cannot be imported bindings");
    return ta_identifier(reader, name);
}

bool ta_imports(ta_reader *reader, ta_program *program)
{
    uint32_t start = program->import_count;
    bool type_only = false, bindings = false;
    uint32_t namespace_import = UINT32_MAX;
    ta_token next = reader->position + 1 < reader->source->count ? reader->source->tokens[reader->position + 1] : (ta_token){0};
    if (ta_is(ta_peek(reader), "type") && !ta_is(next, "from") && !ta_is(next, ",")) {
        type_only = true;
        ++reader->position;
    }
    if (ta_peek(reader).kind != TA_LITERAL_STRING) {
        if (!ta_is(ta_peek(reader), "{") && !ta_is(ta_peek(reader), "*")) {
            if (!ta_reserve_imports(program, program->import_count + 1)) return ta_error(reader, "imports exceed compilation workspace");
            ta_import *item = &program->imports[program->import_count++];
            *item = (ta_import){.source = reader->source_index, .original = ta_text("default")};
            if (!ta_import_binding(reader, &item->name)) return false;
            bindings = true;
            if (!ta_take(reader, ",")) goto from;
        }
        if (ta_take(reader, "*")) {
            if (!ta_reserve_imports(program, program->import_count + 1)) return ta_error(reader, "imports exceed compilation workspace");
            ta_import *item = &program->imports[program->import_count++];
            *item = (ta_import){.source = reader->source_index, .original = ta_namespace_binding()};
            if (!ta_expect(reader, "as") || !ta_import_binding(reader, &item->name)) return false;
            bindings = true;
            namespace_import = program->import_count - 1;
            goto from;
        }
        if (!ta_expect(reader, "{")) return false;
        while (!ta_take(reader, "}")) {
            bool type = ta_type_specifier(reader);
            if (type) ++reader->position;
            ta_import item = {.source = reader->source_index};
            ta_reader local = *reader;
            if (!ta_export_name(reader, &item.original)) return false;
            if (ta_take(reader, "as")) {
                if (!ta_import_binding(reader, &item.name)) return false;
            } else if (!ta_import_binding(&local, &item.name)) return false;
            if (!type) {
                if (!ta_reserve_imports(program, program->import_count + 1)) return ta_error(reader, "imports exceed compilation workspace");
                program->imports[program->import_count++] = item;
            }
            bindings = true;
            if (!ta_take(reader, ",")) {
                if (!ta_expect(reader, "}")) return false;
                break;
            }
        }
from:
        if (!ta_keyword(reader, "from")) return reader->compilation->status == TA_TINYSCRIPT_OK && ta_expect(reader, "from");
    }
    /* An import of types only is erased with its module, as TypeScript
     * erases it: import type, and braces whose every specifier is a type. */
    if (type_only || (bindings && program->import_count == start)) {
        program->import_count = start;
        if (ta_peek(reader).kind != TA_LITERAL_STRING) return ta_error(reader, "expected a module specifier");
        ++reader->position;
        return ta_attributes(reader) && ta_end_statement(reader);
    }
    uint32_t source = ta_import_source(reader, program);
    if (source == UINT32_MAX) return ta_error(reader, "import must name a supplied relative JS or TS file");
    if (!ta_attributes(reader) || !ta_add_dependency(reader, program, source)) return false;
    uint32_t namespace = source;
    if (namespace_import != UINT32_MAX) {
        namespace = ta_namespace_module(reader, program, source);
        if (namespace == UINT32_MAX || !ta_add_dependency(reader, program, namespace)) return false;
    }
    for (uint32_t index = start; index < program->import_count; ++index)
        program->imports[index].target = index == namespace_import ? namespace : source;
    return ta_end_statement(reader);
}

bool ta_add_export(ta_reader *reader, ta_program *program, ta_export_entry entry)
{
    ta_export_entry *copy = ta_allocate(program->scratch, sizeof *copy, _Alignof(ta_export_entry));
    if (!copy) return ta_error(reader, "module exports exceed workspace");
    *copy = entry;
    copy->next = NULL;
    copy->source = reader->source_index;
    if (program->last_export) program->last_export->next = copy;
    else program->exports = copy;
    program->last_export = copy;
    return true;
}

/* The name a TypeScript declaration after export declares as a type:
 * export interface N, export type N = ..., export declare ... N. */
bool ta_exported_type(ta_reader *reader, ta_program *program)
{
    ta_token head = ta_peek(reader);
    ta_bytes name = {0};
    if (head.kind == TA_OVERLOAD) {
        /* declare [abstract] const|let|var|function|class|enum|namespace|module N */
        size_t at = 0, words = 0;
        while (at < head.text.length && words < 4) {
            while (at < head.text.length && (head.text.data[at] == ' ' || head.text.data[at] == '\t' ||
                                             head.text.data[at] == '\n' || head.text.data[at] == '\r')) ++at;
            size_t begin = at;
            while (at < head.text.length) {
                uint8_t byte = head.text.data[at];
                if (!((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
                      byte == '_' || byte == '$' || byte >= 0x80)) break;
                ++at;
            }
            if (at == begin) break;
            name = (ta_bytes){head.text.data + begin, at - begin};
            ++words;
            if (!ta_equal(name, ta_text("declare")) && !ta_equal(name, ta_text("abstract")) &&
                !ta_equal(name, ta_text("const")) && !ta_equal(name, ta_text("let")) && !ta_equal(name, ta_text("var")) &&
                !ta_equal(name, ta_text("function")) && !ta_equal(name, ta_text("class")) && !ta_equal(name, ta_text("enum")) &&
                !ta_equal(name, ta_text("namespace")) && !ta_equal(name, ta_text("module"))) break;
            name = (ta_bytes){0};
        }
    } else if (reader->position + 1 < reader->source->count) {
        ta_token word = reader->source->tokens[reader->position + 1];
        if (word.kind == TA_WORD) name = word.text;
    }
    if (!name.length) return true;
    return ta_add_export(reader, program, (ta_export_entry){.target = UINT32_MAX, .name = name, .local = name, .type = true});
}

/* An export statement that declares nothing: export {...} [from], export *
 * [as N] from, and their type-only forms, which are erased. Sets handled. */
bool ta_exports(ta_reader *reader, ta_program *program, bool *handled)
{
    *handled = false;
    bool type_only = false;
    ta_token head = ta_peek(reader);
    if (ta_is(head, "type") && head.type_fact != TA_TS_DECLARATION && reader->position + 1 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 1];
        if (!ta_is(next, "{") && !ta_is(next, "*")) return true;
        type_only = true;
        ++reader->position;
    } else if (!ta_is(head, "{") && !ta_is(head, "*")) return true;
    *handled = true;
    ta_export_entry entries[TA_MAX_LOCALS];
    uint32_t locals[TA_MAX_LOCALS];
    uint32_t count = 0;
    bool star = false, namespace_export = false;
    ta_bytes namespace_name = {0};
    if (ta_take(reader, "*")) {
        star = true;
        if (ta_take(reader, "as")) {
            namespace_export = true;
            if (!ta_export_name(reader, &namespace_name)) return false;
        }
    } else {
        if (!ta_expect(reader, "{")) return false;
        while (!ta_take(reader, "}")) {
            bool type = ta_type_specifier(reader);
            if (type) ++reader->position;
            ta_export_entry entry = {.target = UINT32_MAX, .type = type || type_only};
            if (count == TA_MAX_LOCALS) return ta_error(reader, "too many names in one export");
            locals[count] = reader->position;
            if (!ta_export_name(reader, &entry.local)) return false;
            entry.name = entry.local;
            if (ta_take(reader, "as") && !ta_export_name(reader, &entry.name)) return false;
            entries[count++] = entry;
            if (!ta_take(reader, ",")) {
                if (!ta_expect(reader, "}")) return false;
                break;
            }
        }
    }
    uint32_t source = UINT32_MAX;
    bool from = ta_keyword(reader, "from");
    if (reader->compilation->status != TA_TINYSCRIPT_OK) return false;
    if (from) {
        if (type_only) {
            if (ta_peek(reader).kind != TA_LITERAL_STRING) return ta_error(reader, "expected a module specifier");
            ++reader->position;
        } else {
            source = ta_import_source(reader, program);
            if (source == UINT32_MAX) return ta_error(reader, "export must name a supplied relative JS or TS file");
            if (!ta_add_dependency(reader, program, source)) return false;
        }
        if (!ta_attributes(reader)) return false;
    } else if (star) return ta_early_error(reader, "export * requires from");
    if (type_only && star) return ta_end_statement(reader);
    if (namespace_export) {
        uint32_t module = ta_namespace_module(reader, program, source);
        if (module == UINT32_MAX || !ta_add_dependency(reader, program, module) ||
            !ta_add_export(reader, program, (ta_export_entry){.target = module, .name = namespace_name,
                                                               .local = ta_namespace_binding()})) return false;
    } else if (star) {
        if (!ta_add_export(reader, program, (ta_export_entry){.target = source})) return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        entries[i].target = source;
        ta_reader local = *reader;
        local.position = locals[i];
        if (source == UINT32_MAX && !entries[i].type && !ta_identifier(&local, &(ta_bytes){0})) return false;
        if (!ta_add_export(reader, program, entries[i])) return false;
    }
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
        if (item->source == source && ta_equal(item->name, name)) return ta_resolve_import(p, item).binding;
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
/* A module declarator whose target is a pattern: a binding per name, and
 * one step that evaluates the initializer and binds them. */
static bool ta_module_pattern(ta_reader *r, ta_program *p, const ta_module_binding *kind)
{
    uint32_t begin = r->position, end_offset = ta_peek(r).declarator_end;
    uint32_t close = ta_pattern_close(r->source, begin);
    for (uint32_t i = begin + 1; i < close; ++i) {
        ta_token name = r->source->tokens[i];
        if (!name.identifier || (!name.lexical && !name.function_var)) continue;
        r->position = i;
        if (ta_equal(name.text, ta_text("eval")) || ta_equal(name.text, ta_text("arguments")))
            return ta_early_error(r, "eval and arguments cannot be bound in strict code");
        const ta_module_binding *previous = ta_own_binding(p, r->source_index, name.text);
        if (previous && kind->hoisted && previous->hoisted) continue;
        if (previous || ta_find_function(p, r->source_index, name.text) != UINT32_MAX)
            return ta_early_error(r, "duplicate module binding");
        ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
        if (!b) return ta_error(r, "module bindings exceed workspace");
        *b = *kind;
        b->name = name.text;
        b->index = p->binding_count++;
        b->type = TA_DYNAMIC;
        b->bits = ta_tag_prefix(TA_VOID);
        if (p->last_binding) p->last_binding->next = b;
        else p->bindings = b;
        p->last_binding = b;
    }
    r->position = close + 1;
    (void)ta_annotation(r, 0, NULL);
    if (!ta_expect(r, "=")) return false;
    while (r->position < r->source->count && ta_peek(r).offset < end_offset) ++r->position;
    p->evaluate_modules = true;
    if (!ta_add_module_step(r, p, NULL, begin, r->position)) return false;
    p->plans[r->source_index].last->pattern = true;
    return true;
}

bool ta_module_declaration(ta_reader *r, ta_program *p, bool writable, bool exported, bool hoisted)
{
    do {
        if (ta_pattern_head(ta_peek(r))) {
            ta_module_binding kind = {.writable = writable, .exported = exported, .source = r->source_index, .hoisted = hoisted};
            if (!ta_module_pattern(r, p, &kind)) return false;
            continue;
        }
        ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
        if (!b) return ta_error(r, "module bindings exceed workspace");
        *b = (ta_module_binding){.writable = writable, .exported = exported, .source = r->source_index,
            .index = p->binding_count, .hoisted = hoisted};
        uint32_t end_offset = ta_peek(r).declarator_end;
        if (!ta_identifier(r, &b->name)) return false;
        if (ta_equal(b->name, ta_text("eval")) || ta_equal(b->name, ta_text("arguments")))
            return ta_early_error(r, "eval and arguments cannot be bound in strict code");
        /* A var may repeat a var, including one a nested statement hoisted:
         * the step assigns the one binding. */
        const ta_module_binding *previous = ta_own_binding(p, b->source, b->name);
        bool repeated = previous && hoisted && previous->hoisted;
        if (repeated) b->index = previous->index;
        else if (previous || ta_find_function(p, b->source, b->name) != UINT32_MAX)
            return ta_early_error(r, "duplicate module binding");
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
/* A private name outside every class body is an early error (AllPrivateNamesValid,
 * 16.1.1 and 16.2.1.1), in a Script as in a module: the tokens from first to
 * the reader's position. */
bool ta_private_names_valid(const ta_reader *r, uint32_t first)
{
    ta_reader at = *r;
    for (uint32_t i = first; i < r->position; ++i) {
        ta_token name = r->source->tokens[i];
        if (name.class_end && ta_is(name, "class")) {
            at.position = i;
            i = ta_token_at_byte(&at, name.class_end) - 1;
        } else if (name.kind != TA_LITERAL_STRING && name.text.length > 1 && name.text.data[0] == '#') {
            at.position = i;
            return ta_early_error(&at, "private name outside a class body");
        }
    }
    return true;
}

bool ta_hoist_module_vars(ta_reader *r, ta_program *p, uint32_t first)
{
    const ta_token *tokens = r->source->tokens;
    ta_reader at = *r;
    if (!ta_private_names_valid(r, first)) return false;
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
        if (!name.function_var || ta_pattern_head(name)) continue;
        at.position = i;
        if (name.kind != TA_WORD || !name.identifier) return ta_error(&at, "unsupported var binding");
        if (ta_equal(name.text, ta_text("eval")) || ta_equal(name.text, ta_text("arguments")))
            return ta_early_error(&at, "eval and arguments cannot be bound in strict code");
        const ta_module_binding *previous = ta_own_binding(p, r->source_index, name.text);
        if (previous) {
            if (!previous->hoisted) return ta_early_error(&at, "duplicate module binding");
            continue;
        }
        if (ta_find_function(p, r->source_index, name.text) != UINT32_MAX) return ta_early_error(&at, "duplicate module binding");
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

/* Whether source declares a TypeScript type named name at its top level. */
static bool ta_declares_type(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (const ta_ts_declaration *decl = program->sources[source]->type_names; decl; decl = decl->next)
        if (!decl->scope_end && ta_equal(decl->name, name)) return true;
    return false;
}

typedef struct { uint32_t source; ta_bytes name; } ta_export_request;
enum { TA_RESOLUTION_STEPS = 64 };

/* What name means as a binding of source: its own binding or function, an
 * import followed on (*next), or a type. */
static ta_resolution ta_resolve_local(const ta_program *program, uint32_t source, ta_bytes name, ta_export_request *next)
{
    const ta_module_binding *binding = ta_own_binding(program, source, name);
    if (binding) return (ta_resolution){binding, UINT32_MAX, TA_RESOLVED_VALUE};
    uint32_t function = ta_find_function(program, source, name);
    if (function != UINT32_MAX) return (ta_resolution){NULL, function, TA_RESOLVED_VALUE};
    for (uint32_t i = 0; i < program->import_count; ++i) {
        const ta_import *item = &program->imports[i];
        if (item->source == source && ta_equal(item->name, name)) {
            *next = (ta_export_request){item->target, item->original};
            return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_NONE};
        }
    }
    if (ta_declares_type(program, source, name)) return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_TYPE};
    return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_NONE};
}

/* ResolveExport (ECMA-262 16.2.1.6.3) over the compile-time module graph,
 * with an explicit work list: a name a module exports itself wins over its
 * export * lists; names two export * lists give different bindings for are
 * ambiguous; default never comes through export *. A type is found only
 * where no value is. */
ta_resolution ta_resolve_export(const ta_program *program, uint32_t source, ta_bytes name)
{
    ta_export_request work[TA_RESOLUTION_STEPS], seen[TA_RESOLUTION_STEPS];
    uint32_t pending = 1, visited = 0;
    work[0] = (ta_export_request){source, name};
    ta_resolution found = {NULL, UINT32_MAX, TA_RESOLVED_NONE};
    bool type = false;
    while (pending) {
        ta_export_request request = work[--pending];
        bool repeated = false;
        for (uint32_t i = 0; i < visited; ++i)
            if (seen[i].source == request.source && ta_equal(seen[i].name, request.name)) repeated = true;
        if (repeated) continue;
        if (visited == TA_RESOLUTION_STEPS) return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_AMBIGUOUS};
        seen[visited++] = request;
        ta_resolution here = {NULL, UINT32_MAX, TA_RESOLVED_NONE};
        ta_export_request next = {UINT32_MAX, {0}};
        bool direct = false;
        /* A namespace module's binding exists once its text is read. */
        if (program->namespace_target[request.source] && ta_equal(request.name, ta_namespace_binding())) {
            here = (ta_resolution){ta_own_binding(program, request.source, request.name), UINT32_MAX, TA_RESOLVED_VALUE};
            direct = true;
        }
        for (const ta_module_binding *b = program->bindings; b && !direct; b = b->next)
            if (b->source == request.source && b->exported && ta_equal(b->name, request.name)) {
                here = (ta_resolution){b, UINT32_MAX, TA_RESOLVED_VALUE};
                direct = true;
            }
        uint32_t function = direct ? UINT32_MAX : ta_find_function(program, request.source, request.name);
        if (function != UINT32_MAX && program->functions[function].exported) {
            here = (ta_resolution){NULL, function, TA_RESOLVED_VALUE};
            direct = true;
        }
        for (const ta_export_entry *e = program->exports; e && !direct; e = e->next) {
            if (e->source != request.source || !e->name.length || !ta_equal(e->name, request.name)) continue;
            if (e->type) here.kind = TA_RESOLVED_TYPE;
            else if (e->target == UINT32_MAX) here = ta_resolve_local(program, request.source, e->local, &next);
            else next = (ta_export_request){e->target, e->local};
            direct = here.kind == TA_RESOLVED_VALUE || next.source != UINT32_MAX;
        }
        if (next.source != UINT32_MAX) {
            work[pending++] = next;
            continue;
        }
        if (here.kind == TA_RESOLVED_TYPE) type = true;
        if (here.kind == TA_RESOLVED_VALUE) {
            if (found.kind == TA_RESOLVED_VALUE && (found.binding != here.binding || found.function != here.function))
                return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_AMBIGUOUS};
            found = here;
            continue;
        }
        if (direct || ta_equal(request.name, ta_text("default"))) continue;
        for (const ta_export_entry *e = program->exports; e; e = e->next) {
            if (e->source != request.source || e->name.length || e->target == UINT32_MAX) continue;
            if (pending == TA_RESOLUTION_STEPS) return (ta_resolution){NULL, UINT32_MAX, TA_RESOLVED_AMBIGUOUS};
            work[pending++] = (ta_export_request){e->target, request.name};
        }
    }
    if (found.kind == TA_RESOLVED_NONE && type) found.kind = TA_RESOLVED_TYPE;
    return found;
}

ta_resolution ta_resolve_import(const ta_program *program, const ta_import *item)
{
    if (item->resolved.kind != TA_RESOLVED_NONE) return item->resolved;
    return ta_resolve_export(program, item->target, item->original);
}

/* After the inventory: resolve every import once, check every local export
 * names a binding, and export under their own names the declarations an
 * export list names, so the entry's functions stay its WASM exports. */
/* A module exports each name once (ECMA-262 16.2.1.1, ExportedNames). Types
 * merge with values in TypeScript, so only value exports count. */
static bool ta_exported_twice(const ta_program *program, const ta_export_entry *entry)
{
    for (const ta_export_entry *e = entry->next; e; e = e->next)
        if (e->source == entry->source && !e->type && ta_equal(e->name, entry->name)) return true;
    for (const ta_module_binding *b = program->bindings; b; b = b->next)
        if (b->source == entry->source && b->exported && ta_equal(b->name, entry->name)) return true;
    uint32_t function = ta_find_function(program, entry->source, entry->name);
    return function != UINT32_MAX && program->functions[function].exported;
}

bool ta_link_exports(ta_reader *reader, ta_program *program)
{
    for (const ta_export_entry *e = program->exports; e; e = e->next) {
        if (e->type || !e->name.length) continue;
        ta_reader at = {reader->compilation, program->sources[e->source], e->source, 0};
        if (ta_exported_twice(program, e)) return ta_early_error(&at, "duplicate export name");
        if (e->target == UINT32_MAX) continue;
        /* An indirect export must resolve, as an import of it would. */
        ta_resolution resolved = ta_resolve_export(program, e->source, e->name);
        if (resolved.kind == TA_RESOLVED_AMBIGUOUS) return ta_error(&at, "export names an ambiguous export");
        if (resolved.kind == TA_RESOLVED_NONE) return ta_error(&at, "export does not name an exported binding");
    }
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import *item = &program->imports[index];
        ta_reader at = {reader->compilation, program->sources[item->source], item->source, 0};
        item->resolved = ta_resolve_export(program, item->target, item->original);
        if (item->resolved.kind == TA_RESOLVED_AMBIGUOUS) return ta_error(&at, "import names an ambiguous export");
        if (item->resolved.kind == TA_RESOLVED_NONE) return ta_error(&at, "import does not name an exported binding");
    }
    for (ta_export_entry *e = program->exports; e; e = e->next) {
        if (e->type || e->target != UINT32_MAX) continue;
        ta_reader at = {reader->compilation, program->sources[e->source], e->source, 0};
        ta_export_request next = {UINT32_MAX, {0}};
        ta_resolution local = ta_resolve_local(program, e->source, e->local, &next);
        if (local.kind == TA_RESOLVED_NONE && next.source == UINT32_MAX) return ta_error(&at, "export does not name a binding");
        if (!ta_equal(e->name, e->local)) continue;
        if (local.function != UINT32_MAX) program->functions[local.function].exported = true;
        else if (local.binding) ((ta_module_binding *)local.binding)->exported = true;
    }
    return true;
}

typedef struct {
    ta_bytes *names;
    uint32_t count, capacity;
    bool *visited; /* Per source: the export * walk's marks and its work list. */
    uint32_t *work;
} ta_name_list;

static void ta_add_name(ta_name_list *list, ta_bytes name)
{
    for (uint32_t i = 0; list->names && i < list->count; ++i)
        if (ta_equal(list->names[i], name)) return;
    if (list->names && list->count < list->capacity) list->names[list->count] = name;
    ++list->count;
}

/* Every name module exports, its export * lists followed (without default),
 * each once; with no storage, only counted (an upper bound). */
static void ta_export_names(const ta_program *program, uint32_t module, ta_name_list *list)
{
    bool *visited = list->visited;
    uint32_t *work = list->work, pending = 1;
    for (uint32_t i = 0; i < program->source_capacity; ++i) visited[i] = false;
    work[0] = module;
    visited[module] = true;
    while (pending) {
        uint32_t source = work[--pending];
        bool root = source == module;
        for (const ta_module_binding *b = program->bindings; b; b = b->next)
            if (b->source == source && b->exported && (root || !ta_equal(b->name, ta_text("default")))) ta_add_name(list, b->name);
        for (uint32_t i = 0; i < program->function_count; ++i) {
            const ta_function *fn = &program->functions[i];
            if (!fn->script && fn->source == source && fn->exported) ta_add_name(list, fn->name);
        }
        for (const ta_export_entry *e = program->exports; e; e = e->next) {
            if (e->source != source || e->type) continue;
            if (e->name.length && (root || !ta_equal(e->name, ta_text("default")))) ta_add_name(list, e->name);
            else if (!e->name.length && !visited[e->target]) {
                visited[e->target] = true;
                work[pending++] = e->target;
            }
        }
    }
}

static bool ta_name_before(ta_bytes left, ta_bytes right)
{
    size_t common = left.length < right.length ? left.length : right.length;
    for (size_t i = 0; i < common; ++i)
        if (left.data[i] != right.data[i]) return left.data[i] < right.data[i];
    return left.length < right.length;
}

static size_t ta_decimal_width(uint32_t number)
{
    size_t width = 1;
    while (number >= 10) {
        number /= 10;
        ++width;
    }
    return width;
}

static void ta_put(ta_buffer *text, ta_bytes bytes)
{
    if (text->data && bytes.length <= text->capacity - text->length) ta_copy(text->data + text->length, bytes.data, bytes.length);
    text->length += bytes.length;
}

static void ta_put_number(ta_buffer *text, uint32_t number)
{
    uint8_t digits[10];
    size_t width = ta_decimal_width(number);
    for (size_t i = width; i-- > 0; number /= 10) digits[i] = (uint8_t)('0' + number % 10);
    ta_put(text, (ta_bytes){digits, width});
}

/* The text of the namespace module of a module (ECMA-262 10.4.6): its exports, sorted, imported so
 * the module is evaluated first, and the namespace object, whose exports the plan holds and the
 * image's tinyscript.namespace describes (d-namespace-object). */
static void ta_write_namespace(ta_buffer *text, const ta_name_list *names, ta_bytes specifier)
{
    ta_put(text, ta_text("import {"));
    for (uint32_t i = 0; i < names->count; ++i) {
        ta_put(text, ta_text(i ? ", \"" : "\""));
        ta_put(text, names->names[i]);
        ta_put(text, ta_text("\" as a"));
        ta_put_number(text, i);
    }
    ta_put(text, ta_text("} from \""));
    ta_put(text, specifier);
    ta_put(text, ta_text("\";\nexport const namespace = __namespace__();\n"));
}

const ta_namespace_plan *ta_namespace_plan_of(const ta_program *program, uint32_t module)
{
    for (const ta_namespace_plan *plan = program->namespaces; plan; plan = plan->next)
        if (plan->module == module) return plan;
    return NULL;
}

bool ta_namespace_text(ta_compilation *compilation, ta_program *program, uint32_t module)
{
    uint32_t target = program->namespace_target[module] - 1;
    ta_reader at = {compilation, program->sources[target], target, 0};
    ta_name_list names = {
        .visited = ta_allocate(program->scratch, program->source_capacity * sizeof(bool), _Alignof(bool)),
        .work = ta_allocate(program->scratch, program->source_capacity * sizeof(uint32_t), _Alignof(uint32_t)),
    };
    if (!names.visited || !names.work) return ta_error(&at, "module namespace exceeds workspace");
    ta_export_names(program, target, &names);
    names.capacity = names.count;
    names.names = ta_allocate(program->scratch, (size_t)names.capacity * sizeof *names.names + 1, _Alignof(ta_bytes));
    if (!names.names) return ta_error(&at, "module namespace exceeds workspace");
    names.count = 0;
    ta_export_names(program, target, &names);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < names.count; ++i) {
        ta_bytes name = names.names[i];
        if (ta_resolve_export(program, target, name).kind != TA_RESOLVED_VALUE) continue;
        uint32_t j = kept++;
        while (j && ta_name_before(name, names.names[j - 1])) {
            names.names[j] = names.names[j - 1];
            --j;
        }
        names.names[j] = name;
    }
    names.count = kept;
    ta_bytes path = compilation->sources[target].name;
    size_t base = path.length;
    while (base && path.data[base - 1] != '/') --base;
    uint8_t relative[256];
    ta_bytes specifier = ta_text(compilation->sources[target].text.data == ta_compiler_source ?
        "tinyscript:compiler" : "tinyscript:host");
    if (compilation->sources[target].text.data != ta_host_source &&
        compilation->sources[target].text.data != ta_compiler_source) {
        if (path.length - base > sizeof relative - 2) return ta_error(&at, "module name too long for its namespace");
        relative[0] = '.';
        relative[1] = '/';
        ta_copy(relative + 2, path.data + base, path.length - base);
        specifier = (ta_bytes){relative, path.length - base + 2};
    }
    ta_buffer text = {0};
    ta_write_namespace(&text, &names, specifier);
    text.capacity = text.length;
    text.data = ta_allocate(&compilation->arena, text.capacity, 1);
    if (!text.data) return ta_error(&at, "module namespace exceeds workspace");
    text.length = 0;
    ta_write_namespace(&text, &names, specifier);
    compilation->sources[module].text = (ta_bytes){text.data, text.length};
    ta_namespace_plan *plan = ta_allocate(program->scratch, sizeof *plan, _Alignof(ta_namespace_plan));
    if (!plan) return ta_error(&at, "module namespace exceeds workspace");
    *plan = (ta_namespace_plan){.module = module, .target = target, .index = program->namespace_count++,
        .count = names.count, .names = names.names};
    if (program->last_namespace) program->last_namespace->next = plan;
    else program->namespaces = plan;
    program->last_namespace = plan;
    return true;
}
