/* Scope and binding analysis: the program's inventory, lexical scopes, classes and closures,
 * captures and frame bindings. */
#include "compiler-internal.h"

/* async function, with no line break after async (15.8): an async function's head. */
static bool ta_async_function(const ta_reader *reader)
{
    if (!ta_is(ta_peek(reader), "async") || reader->position + 1 >= reader->source->count ||
        !ta_is(reader->source->tokens[reader->position + 1], "function")) return false;
    ta_reader next = *reader;
    ++next.position;
    return !ta_line_break(&next);
}

/* export default: a function or class declaration exported as default, or
 * the binding "default" of an expression, which names an anonymous
 * function or class "default" (ECMA-262 16.2.3.7). The expression's span
 * ends where the export statement does. */
/* The program an export default adds to, and the byte its statement ends at (0: the source's end). */
typedef struct { ta_program *program; uint32_t statement_end; } ta_export_site;

static bool ta_default_export(ta_reader *reader, ta_export_site site, bool *declaration)
{
    ta_program *program = site.program;
    uint32_t statement_end = site.statement_end;
    const ta_token *tokens = reader->source->tokens;
    ta_token head = ta_peek(reader);
    *declaration = head.form == TA_FORM_DECLARATION || (head.class_declaration && ta_is(head, "class"));
    if (*declaration) return true;
    uint32_t keyword = reader->position - 1;
    ta_token *first = &reader->source->tokens[reader->position];
    if (!first->inferred_name && ((first->form && first->function_start == first->offset) ||
                                  (first->class_end && ta_is(*first, "class"))))
        first->inferred_name = keyword + 1;
    uint32_t end = statement_end ? ta_token_at_byte(reader, statement_end) : reader->source->count;
    if (end > reader->position && ta_is(tokens[end - 1], ";")) --end;
    if (end <= reader->position) return ta_error(reader, "missing export default expression");
    /* An anonymous function or class here is a declaration, not the head of
     * an expression: `export default function () {}()` is a SyntaxError. */
    uint32_t declared = first->form && first->function_start == first->offset ? first->function_end :
                        first->class_end && ta_is(*first, "class") ? first->class_end : 0;
    if (declared && ta_token_at_byte(reader, declared) < end) {
        reader->position = ta_token_at_byte(reader, declared);
        return ta_error(reader, "unexpected token after an export default declaration");
    }
    ta_module_binding *b = ta_allocate(program->scratch, sizeof *b, _Alignof(ta_module_binding));
    if (!b) return ta_error(reader, "module bindings exceed workspace");
    *b = (ta_module_binding){.name = ta_text("default"), .exported = true, .source = reader->source_index,
        .index = program->binding_count, .type = TA_DYNAMIC, .begin = reader->position, .end = end};
    if (ta_own_binding(program, b->source, b->name)) return ta_early_error(reader, "duplicate export default");
    if (program->last_binding) program->last_binding->next = b;
    else program->bindings = b;
    program->last_binding = b;
    ++program->binding_count;
    program->evaluate_modules = true;
    if (!ta_add_module_step(reader, program, (ta_module_step){.binding = b, .begin = b->begin, .end = b->end})) return false;
    reader->position = end;
    return ta_end_statement(reader);
}

/* The scanner that reads a module, and the module's source index. */
typedef struct { ta_tinyscript_compiler *scanner; uint32_t index; } ta_module_scan;

static bool ta_inventory_module(ta_compilation *compilation, ta_program *program, ta_module_scan scan)
{
    ta_tinyscript_compiler *scanner = scan.scanner;
    uint32_t index = scan.index;
    if (!ta_scan(scanner, (ta_scan_request){compilation, program->sources[index], index})) return false;
    ta_reader reader = {compilation, program->sources[index], index, 0};
    while (reader.position < reader.source->count) {
        if (ta_take(&reader, ";")) continue;
        if (ta_take(&reader, "debugger")) {
            if (!ta_end_statement(&reader)) return false;
            continue;
        }
        if (ta_peek(&reader).kind == TA_OVERLOAD) { ++reader.position; continue; }
        if (ta_take(&reader, "import")) {
            if (!ta_imports(&reader, program)) return false;
            continue;
        }
        uint32_t statement_end = ta_peek(&reader).statement_end;
        bool exported = ta_take(&reader, "export");
        bool default_export = false;
        if (exported) {
            bool handled;
            if (!ta_exports(&reader, program, &handled)) return false;
            if (handled) continue;
            if (ta_peek(&reader).kind == TA_OVERLOAD || ta_peek(&reader).type_fact == TA_TS_DECLARATION) {
                if (!ta_exported_type(&reader, program)) return false;
            } else if (ta_take(&reader, "default")) {
                if (ta_is(ta_peek(&reader), "interface") && ta_peek(&reader).type_fact == TA_TS_DECLARATION) {
                    reader.position = ta_token_at_byte(&reader, ta_peek(&reader).type_end);
                    continue;
                }
                bool declaration;
                if (!ta_default_export(&reader, (ta_export_site){program, statement_end}, &declaration)) return false;
                if (!declaration) continue;
                exported = false;
                default_export = true;
            }
        }
        if (ta_peek(&reader).kind == TA_OVERLOAD) { ++reader.position; continue; }
        if (ta_peek(&reader).type_fact == TA_TS_DECLARATION) {
            reader.position = ta_token_at_byte(&reader, ta_peek(&reader).type_end);
            continue;
        }
        if (ta_peek(&reader).class_declaration) {
            uint32_t begin = reader.position++;
            ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
            if (!binding) return ta_error(&reader, "class binding exceeds workspace");
            *binding = (ta_module_binding){.writable = true, .exported = exported, .source = index,
                .index = program->binding_count++, .type = TA_DYNAMIC, .begin = begin};
            if (!ta_identifier(&reader, &binding->name)) return false;
            if (ta_own_binding(program, index, binding->name) || ta_find_function(program, index, binding->name) != UINT32_MAX)
                return ta_early_error(&reader, "duplicate module class");
            binding->end = ta_token_at_byte(&reader, reader.source->tokens[begin].class_end);
            if (program->last_binding) program->last_binding->next = binding;
            else program->bindings = binding;
            program->last_binding = binding;
            program->evaluate_modules = true;
            if (!ta_add_module_step(&reader, program, (ta_module_step){.binding = binding, .begin = begin, .end = binding->end})) return false;
            if (default_export && !ta_add_export(&reader, program, (ta_export_entry){.target = UINT32_MAX,
                    .name = ta_text("default"), .local = binding->name})) return false;
            reader.position = binding->end;
            continue;
        }
        if (ta_is(ta_peek(&reader), "let") || ta_is(ta_peek(&reader), "var") || ta_is(ta_peek(&reader), "const")) {
            bool hoisted = ta_is(ta_peek(&reader), "var");
            bool writable = !ta_take(&reader, "const");
            if (writable) ++reader.position;
            if (!ta_module_declaration(&reader, program, (ta_declaration_flags){writable, exported, hoisted})) return false;
            continue;
        }
        uint32_t end_offset = ta_peek(&reader).statement_end;
        bool async = ta_async_function(&reader);
        if (!exported && !default_export && (end_offset || (!async && !ta_is(ta_peek(&reader), "function")))) {
            uint32_t first = reader.position;
            if (end_offset) {
                do { ++reader.position; } while (reader.position < reader.source->count && ta_peek(&reader).offset < end_offset);
            } else if (!ta_statement_extent(&reader) || !ta_hoist_module_vars(&reader, program, first)) return false;
            program->evaluate_modules = true;
            if (!ta_add_module_step(&reader, program, (ta_module_step){.begin = first, .end = reader.position})) return false;
            continue;
        }
        uint32_t head = reader.position;
        reader.position += async;
        if (!ta_expect(&reader, "function")) return false;
        if (!ta_reserve_functions(program, program->function_count + 1)) return ta_error(&reader, "functions exceed compilation workspace");
        ta_function *function = &program->functions[program->function_count];
        function->source = index;
        function->text_start = reader.source->tokens[head].offset;
        function->exported = exported;
        function->generator = ta_take(&reader, "*");
        if (async && function->generator && exported) return ta_error(&reader, "an exported async generator has no host form");
        function->async_generator = async && function->generator;
        function->async = async;
        function->generator |= async;
        if (!ta_signature(&reader, function)) return false;
        function->text_end = reader.source->tokens[function->end].source_end;
        if (ta_equal(function->name, ta_text("console")) ||
            ta_own_binding(program, index, function->name) || ta_find_function(program, index, function->name) != UINT32_MAX)
            return ta_error(&reader, "duplicate function");
        if (default_export && !ta_add_export(&reader, program, (ta_export_entry){.target = UINT32_MAX,
                .name = ta_text("default"), .local = function->name})) return false;
        ++program->function_count;
    }
    return true;
}

/* A program that names Promise or async reads its own module of the promise driver, the guest library body
 * the promise natives start (d-library-bodies): a module, so its closures are inventoried as any.
 * It is read as JavaScript, whose parse takes about half the parser workspace TypeScript's does:
 * the generated text's TypeScript first line is replaced by this one, whose initializers keep the
 * parameters dynamic, as the any of the TypeScript line did. */
static const char ta_promise_header[] = "function promiseJob(list = undefined, callback = undefined, option = undefined) {";
static const char ta_async_generator_header[] = "function asyncGeneratorJob(list = undefined, callback = undefined, option = undefined) {";

/* One driver's library body: its lowered text, the header that replaces its first line, and its
 * source's names. */
typedef struct {
    ta_tinyscript_compiler *scanner;
    unsigned lowered;
    const char *header, *typescript_name, *javascript_name;
} ta_library_link;

static bool ta_link_library(ta_compilation *compilation, ta_program *program, const ta_library_link *link)
{
    if (!ta_reserve_sources(compilation, program, compilation->source_count + 1)) return false;
    uint32_t index = compilation->source_count++;
    ta_bytes generated = ta_text(ta_lowered_visitors[link->lowered].source), header = ta_text(link->header);
    size_t line = 0;
    while (line < generated.length && generated.data[line] != '\n') ++line;
    size_t length = header.length + generated.length - line;
    uint8_t *text = ta_allocate(&compilation->arena, length, 1);
    if (!text) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"compilation workspace exhausted", 0, 0});
        return false;
    }
    ta_copy(text, header.data, header.length);
    length = header.length;
    for (size_t at = line; at < generated.length; ++at) {
        /* Without its indentation: a shorter text lets the parser's pool reuse the chunks it freed. */
        if (generated.data[at] == ' ' && text[length - 1] == '\n') continue;
        text[length++] = generated.data[at];
    }
    ta_bytes entry = compilation->sources[0].name;
    bool typescript = entry.length >= 3 && ta_equal((ta_bytes){entry.data + entry.length - 3, 3}, ta_text(".ts"));
    compilation->sources[index] = (ta_tinyscript_source){ta_text(typescript ? link->typescript_name : link->javascript_name), {text, length}};
    ta_include_module(program, index);
    return ta_inventory_module(compilation, program, (ta_module_scan){link->scanner, index});
}

/* The async generator driver, a sibling library body, is linked when a source has an async
 * generator: async function* or an async * method. */
static bool ta_async_generator_source(const ta_tokens *source)
{
    for (uint32_t j = 0; j + 1 < source->count; ++j)
        if (ta_is(source->tokens[j], "async") && (ta_is(source->tokens[j + 1], "*") ||
            (j + 2 < source->count && ta_is(source->tokens[j + 1], "function") && ta_is(source->tokens[j + 2], "*"))))
            return true;
    return false;
}

static bool ta_link_promise(ta_compilation *compilation, ta_program *program, ta_tinyscript_compiler *scanner)
{
    bool generators = false;
    program->promise_cause = (ta_tinyscript_diagnostic){.source = compilation->request->entry_source};
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        if (!program->wanted[index]) continue;
        const ta_tokens *source = program->sources[index];
        for (uint32_t j = 0; j < source->count && !program->uses_promise; ++j)
            if ((source->tokens[j].identifier && ta_is(source->tokens[j], "Promise")) || ta_is(source->tokens[j], "async")) {
                program->uses_promise = true;
                program->promise_cause = (ta_tinyscript_diagnostic){.source = index, .offset = source->tokens[j].offset};
            }
        generators = generators || (program->uses_promise && ta_async_generator_source(source));
    }
    if (!program->uses_promise) return true;
    if (!ta_link_library(compilation, program, &(ta_library_link){scanner, TA_LOWERED_PROMISEJOB, ta_promise_header,
            "tinyscript:promise.ts", "tinyscript:promise.js"})) return false;
    program->promise_source = compilation->source_count;
    if (!generators) return true;
    if (!ta_link_library(compilation, program, &(ta_library_link){scanner, TA_LOWERED_ASYNCGENERATORJOB, ta_async_generator_header,
            "tinyscript:async-generator.ts", "tinyscript:async-generator.js"})) return false;
    program->async_generator_source = compilation->source_count;
    return true;
}

/* Whether a module's top level awaits (16.2.1.5.3, [[HasTLA]]), kept on its plan, and whether any
 * module's does: an await outside every nested function. A key, a member or a method spelled await
 * (an IdentifierName) is no AwaitExpression. */
static bool ta_top_level_await(ta_compilation *compilation, ta_program *program)
{
    bool any = false;
    for (uint32_t i = 0; i < program->module_count; ++i) {
        uint32_t index = program->modules[i];
        ta_reader reader = {compilation, program->sources[index], index, 0};
        const ta_token *tokens = reader.source->tokens;
        ta_module_plan *plan = &program->plans[index];
        for (const ta_module_step *step = plan->first; step && !plan->awaits; step = step->next)
            for (uint32_t j = step->begin; j < step->end && !plan->awaits; ++j) {
                if (!tokens[j].property_name && ta_is(tokens[j], "await")) plan->awaits = true;
                else if (tokens[j].form) j = ta_token_at_byte(&reader, tokens[j].function_end) - 1;
            }
        any = any || plan->awaits;
    }
    return any;
}

bool ta_inventory(ta_compilation *compilation, ta_program *program,
                         ta_tinyscript_compiler *scanner)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    bool entry_script = false;
    program->script_entries = request->script_count != 0;
    for (uint32_t i = 0; i < request->script_count; ++i)
        if (request->scripts[i].source == request->entry_source) entry_script = true;
    if (!entry_script) ta_include_module(program, request->entry_source);
    /* Namespace modules are written once every other module is read. */
    for (uint32_t offset = 0; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (!program->namespace_target[index] && !ta_inventory_module(compilation, program, (ta_module_scan){scanner, index})) return false;
    }
    for (uint32_t offset = 0; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (program->namespace_target[index] && !ta_namespace_text(compilation, program, index)) return false;
    }
    for (uint32_t offset = 0; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (program->namespace_target[index] && !ta_inventory_module(compilation, program, (ta_module_scan){scanner, index})) return false;
    }
    ta_reader linking = {compilation, program->sources[request->entry_source], request->entry_source, 0};
    if (!ta_link_exports(&linking, program)) return false;
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import item = program->imports[index];
        ta_reader reader = {compilation, program->sources[item.source], item.source, 0};
        if (ta_own_binding(program, item.source, item.name) || ta_find_function(program, item.source, item.name) != UINT32_MAX)
            return ta_early_error(&reader, "import shadows a module binding");
        for (uint32_t previous = 0; previous < index; ++previous)
            if (program->imports[previous].source == item.source &&
                ta_equal(program->imports[previous].name, item.name))
                return ta_early_error(&reader, "duplicate import");
    }
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        ta_reader at = {compilation, program->sources[unit.source], unit.source, 0};
        if (program->wanted[unit.source]) return ta_error(&at, "source is both a module and a script");
        for (uint32_t j = 0; j < program->function_count; ++j) {
            const ta_function *fn = &program->functions[j];
            if (fn->exported && (fn->script || fn->source == request->entry_source) &&
                (ta_equal(fn->name, unit.export_name) || (unit.declare_name.length && ta_equal(fn->name, unit.declare_name))))
                return ta_error(&at, "duplicate script export");
        }
        if (!ta_reserve_functions(program, program->function_count + 2)) return ta_error(&at, "script entries exceed compilation workspace");
        program->wanted[unit.source] = true;
        if (!ta_scan(scanner, (ta_scan_request){compilation, program->sources[unit.source], unit.source})) return false;
        program->functions[program->function_count++] = (ta_function){.source = unit.source, .exported = true,
            .script = true, .name = unit.export_name, .end = at.source->count, .result_type = TA_VOID};
        /* Its declarations alone, for a realm that gets its values back (ta_tinyscript_write_globals). */
        if (unit.declare_name.length)
            program->functions[program->function_count++] = (ta_function){.source = unit.source, .exported = true,
                .script = true, .declarations_only = true, .name = unit.declare_name, .end = at.source->count,
                .result_type = TA_VOID};
    }
    /* A top-level await makes the module steps an async body's, which the start calls (d-tla-settle). */
    bool awaits = program->evaluate_modules && ta_top_level_await(compilation, program);
    program->uses_promise = program->uses_promise || awaits;
    if (!ta_link_promise(compilation, program, scanner)) return false;
    if (!ta_template_sites(compilation, program)) return false;
    if (program->evaluate_modules) {
        if (!ta_reserve_functions(program, program->function_count + 1 + awaits)) return false;
        ta_function *start = &program->functions[program->function_count++];
        start->name = ta_text("#module.start");
        start->result_type = TA_VOID;
        program->start_function = program->function_count;
        if (awaits) {
            program->functions[program->function_count++] = (ta_function){.name = ta_text("#module.body"),
                .result_type = TA_DYNAMIC, .async = true, .generator = true, .callable_kind = TA_JS_CALLABLE};
            program->module_body = program->function_count;
        }
        for (ta_module_binding *b = program->bindings; b; b = b->next) {
            if (b->hoisted) b->type = TA_DYNAMIC; /* A cycle can observe undefined before the initializer. */
            else b->flag = program->binding_count + ++program->flag_count;
        }
    }
    return true;
}

/* Keep the span supplied by tinyparse, including the exact end of a concise
 * arrow body. Nested definitions get table entries and never enter module scope. */
static bool ta_read_lexical(ta_reader *reader, ta_lexical *fn)
{
    ta_token head = ta_peek(reader);
    fn->source.inferred_name = head.inferred_name;
    fn->source.text_start = head.function_start;
    fn->source.text_end = head.function_end;
    if (head.form == TA_FORM_CLASS_CTOR || head.form == TA_FORM_DERIVED_CTOR) {
        ta_reader prefix = *reader;
        prefix.position = 0;
        fn->source.text_end = reader->source->tokens[ta_token_at_byte(&prefix, head.function_start)].class_end;
    }
    fn->arrow = head.form == TA_FORM_ARROW;
    fn->method = head.form == TA_FORM_METHOD || head.form == TA_FORM_CLASS_CTOR || head.form == TA_FORM_DERIVED_CTOR;
    fn->source.callable_kind = head.form == TA_FORM_DERIVED_CTOR ? TA_JS_DERIVED : head.form == TA_FORM_CLASS_CTOR ? TA_JS_CLASS : fn->arrow || head.form == TA_FORM_METHOD ? TA_JS_CALLABLE : TA_JS_CONSTRUCTOR;
    fn->declaration = head.form == TA_FORM_DECLARATION;
    if (head.form == TA_FORM_METHOD) { /* static, then * before the key: a generator method (15.5). */
        ta_reader prefix = *reader;
        prefix.position = 0;
        uint32_t first = ta_token_at_byte(&prefix, head.function_start);
        if (ta_is(reader->source->tokens[first], "static") && !ta_is(reader->source->tokens[first + 1], "(")) ++first;
        /* async *, an async generator method (15.6) */
        fn->source.generator = ta_is(reader->source->tokens[first], "*") ||
            (ta_is(reader->source->tokens[first], "async") && ta_is(reader->source->tokens[first + 1], "*"));
        fn->source.async = ta_is(reader->source->tokens[first], "async") && !ta_is(reader->source->tokens[first + 1], "(");
    }
    if (ta_is(head, "async") && !ta_is(reader->source->tokens[reader->position + 1], "=>")) {
        ++reader->position; /* async function, or an async arrow (15.8, 15.9) */
        fn->source.async = true;
    }
    if (!fn->arrow && head.form != TA_FORM_METHOD && head.form != TA_FORM_CLASS_CTOR && head.form != TA_FORM_DERIVED_CTOR && !ta_expect(reader, "function")) return false;
    if (!fn->arrow && head.form != TA_FORM_METHOD && head.form != TA_FORM_CLASS_CTOR && head.form != TA_FORM_DERIVED_CTOR)
        fn->source.generator = ta_take(reader, "*");
    fn->source.async_generator = fn->source.async && fn->source.generator;
    fn->source.generator |= fn->source.async;
    if (!fn->arrow && ta_peek(reader).type_fact != TA_TS_PARAMETERS &&
        !ta_is(ta_peek(reader), "(") && !ta_identifier(reader, &fn->source.name)) return false;
    ta_skip_type_span(reader, TA_TS_PARAMETERS);
    bool grouped = ta_take(reader, "(");
    while (!grouped || !ta_take(reader, ")")) {
        uint32_t i = fn->source.parameter_count;
        if (i == TA_SOURCE_PARAMETERS) return ta_error(reader, "unsupported callback parameter list");
        if (!(grouped ? ta_parameter_target(reader, &fn->source, i) : ta_identifier(reader, &fn->source.parameters[i]))) return false;
        for (uint32_t j = 0; j < i && fn->source.parameters[i].length; ++j)
            if (ta_equal(fn->source.parameters[i], fn->source.parameters[j])) return ta_early_error(reader, "duplicate parameter");
        /* TypeScript's optional parameter (b?: T): its ? erases, as in ta_signature; a closure's
         * parameters are dynamic already. */
        if (grouped) (void)ta_take(reader, "?");
        if (!ta_parameter_type(reader, &(ta_parameter_annotation){&fn->source, i, TA_DYNAMIC, NULL})) return false;
        if (grouped && !ta_parameter_initializer(reader, &fn->source, i)) return false;
        ++fn->source.parameter_count;
        if (!grouped || !ta_take(reader, ",")) {
            if (grouped && !ta_expect(reader, ")")) return false;
            break;
        }
    }
    if (!ta_annotation(reader, TA_DYNAMIC, NULL) || (fn->arrow && !ta_expect(reader, "=>"))) return false;
    fn->expression = !ta_take(reader, "{");
    if (!fn->arrow && fn->expression) return ta_error(reader, "expected function body");
    fn->source.body = reader->position;
    fn->source.source = reader->source_index;
    fn->source.result_type = TA_DYNAMIC;
    uint32_t lo = reader->position, hi = reader->source->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (reader->source->tokens[mid].offset < head.function_end) lo = mid + 1;
        else hi = mid;
    }
    fn->after = lo;
    if (lo < reader->position || (!fn->expression && (lo == 0 || !ta_is(reader->source->tokens[lo - 1], "}"))))
        return ta_error(reader, "invalid function span");
    fn->source.end = fn->expression ? lo : lo - 1;
    return true;
}

bool ta_class_named_key(ta_token token, const char *name)
{
    if (token.kind != TA_LITERAL_STRING) return ta_is(token, name);
    uint8_t bytes[32];
    ta_buffer units = {bytes, sizeof bytes, 0};
    if (!ta_string_decode(token.text, &units)) return false;
    return ta_equals_ascii((ta_bytes){bytes, units.length}, ta_text(name));
}

bool ta_private_element(const ta_reader *reader, uint32_t element, ta_private_declaration *out)
{
    const ta_token *tokens = reader->source->tokens;
    ta_token head = tokens[element];
    uint32_t after = ta_token_at_byte(reader, head.class_element_end);
    *out = (ta_private_declaration){0};
    if (head.class_element_kind == TA_FIELD_BLOCK) return false;
    if (head.class_element_kind) {
        out->key = ta_token_at_byte(reader, head.field_property);
        out->is_static = head.class_element_kind == TA_FIELD_STATIC;
        out->kind = TA_PRIVATE_FIELD;
        return out->key < after && ta_private_identifier(tokens[out->key]);
    }
    /* A method: static, then get or set, or async and *, before its key; each is the key itself
     * when the method's parameters follow it. */
    uint32_t j = element;
    if (ta_is(tokens[j], "static") && j + 1 < after && !ta_is(tokens[j + 1], "(")) { out->is_static = true; ++j; }
    if ((ta_is(tokens[j], "get") || ta_is(tokens[j], "set")) && j + 1 < after && !ta_is(tokens[j + 1], "(")) {
        out->accessor = ta_is(tokens[j], "get") ? TA_METHOD_GET : TA_METHOD_SET;
        ++j;
    }
    if (ta_is(tokens[j], "async") && j + 1 < after && !ta_is(tokens[j + 1], "(")) ++j;
    if (ta_is(tokens[j], "*")) ++j;
    out->key = j;
    out->kind = out->accessor ? TA_PRIVATE_ACCESSOR : TA_PRIVATE_METHOD;
    return j < after && ta_private_identifier(tokens[j]);
}

/* Room for one more closure. A token names its closure in 16 bits. */
static bool ta_reserve_closure(ta_program *program)
{
    return program->closure_count < UINT16_MAX && ta_reserve_closures(program, program->closure_count + 1);
}

/* A field expression runs with the newly constructed receiver. Enter it as
 * a guest closure, just like a method, while scanning computed names in the
 * surrounding class scope. The token before its body owns the nested span. */
/* A class field: the closure that owns it, its element's head token, the token after it, and its record. */
typedef struct { uint32_t owner; ta_token *head; uint32_t after; ta_class_field *field; } ta_field_site;

static bool ta_inventory_field(ta_reader *r, ta_program *p, const ta_field_site *site)
{
    uint32_t owner = site->owner, after = site->after;
    ta_token *head = site->head;
    ta_class_field *field = site->field;
    field->kind = head->class_element_kind;
    field->after = after;
    if (!head->field_value) return true;
    uint32_t start = ta_token_at_byte(r, head->field_value);
    bool block = field->kind == TA_FIELD_BLOCK;
    ta_token *tokens = r->source->tokens;
    uint32_t begin = block ? start + 1 : start;
    uint32_t end = block || ta_is(tokens[after - 1], ";") ? after - 1 : after;
    if (!begin || end < begin || !ta_reserve_closure(p))
        return ta_error(r, "class initializer exceeds workspace");
    ta_lexical *fn = ta_allocate(p->scratch, sizeof *fn, _Alignof(ta_lexical));
    if (!fn) return false;
    *fn = (ta_lexical){.owner = owner, .after = after, .expression = !block, .method = true, .initializer = true, .static_block = block,
        .source = {.source = r->source_index, .body = begin, .end = end, .result_type = TA_DYNAMIC,
                   .callable_kind = TA_JS_CALLABLE, .text_start = tokens[start].offset, .text_end = head->class_element_end}};
    uint32_t first = begin, last = end;
    while (first < last && ta_is(tokens[first], "(") && ta_is(tokens[last - 1], ")")) { ++first; --last; }
    if (!block && first < last && tokens[first].class_end && tokens[first].inferred_name == UINT32_MAX &&
        !tokens[first + 1].identifier && ta_token_at_byte(r, tokens[first].class_end) == last) {
        /* SetFunctionName precedes the anonymous class's own static blocks.
         * Supply its evaluated field key as a compiler-private parameter. */
        fn->named_class = tokens[first].offset + 1;
        fn->source.parameter_count = 1;
        fn->source.parameters[0] = ta_text("field.key");
        fn->source.parameter_types[0] = TA_DYNAMIC;
        if (!p->arity) p->arity = 1;
    }
    uint32_t capacity = end - begin;
    if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
    if (capacity && !(fn->captures = ta_allocate(p->scratch, capacity * sizeof(ta_capture), _Alignof(ta_capture)))) return false;
    p->closures[p->closure_count++] = fn;
    field->initializer = p->closure_count;
    tokens[begin - 1].closure = (uint16_t)p->closure_count;
    return true;
}

/* A class's private names (ECMA-262 15.7.1): each declared once, but for one getter and one
 * setter of the same placement, and none named #constructor. A class with private methods or
 * accessors has a brand per placement (instance, static): the first entry of that placement's
 * field table, which each object the class constructs (or the class itself) gets before any
 * field (InitializeInstanceElements adds methods first). */
static bool ta_inventory_private(ta_reader *r, ta_program *p, ta_token *head)
{
    const ta_token *tokens = r->source->tokens;
    uint32_t body = ta_token_at_byte(r, head->class_body), end = ta_token_at_byte(r, head->class_end);
    bool brands[2] = {false, false};
    for (uint32_t i = body + 1; i + 1 < end;) {
        if (ta_is(tokens[i], ";")) { ++i; continue; }
        ta_private_declaration declared;
        if (ta_private_element(r, i, &declared)) {
            ta_reader at = *r;
            at.position = declared.key;
            ta_bytes name = tokens[declared.key].text;
            if (ta_equal(name, ta_text("#constructor"))) return ta_early_error(&at, "a private name cannot be #constructor");
            if (declared.kind != TA_PRIVATE_FIELD) brands[declared.is_static] = true;
            for (uint32_t k = body + 1; k < i;) {
                if (ta_is(tokens[k], ";")) { ++k; continue; }
                ta_private_declaration earlier;
                if (ta_private_element(r, k, &earlier) && ta_equal(tokens[earlier.key].text, name) &&
                    !(declared.accessor && earlier.accessor && declared.accessor != earlier.accessor &&
                      declared.is_static == earlier.is_static))
                    return ta_early_error(&at, "duplicate private name");
                k = ta_token_at_byte(r, tokens[k].class_element_end);
            }
        }
        i = ta_token_at_byte(r, tokens[i].class_element_end);
    }
    for (unsigned placement = 2; placement-- > 0;) {
        if (!brands[placement]) continue;
        for (ta_class_field *f = head->fields; f; f = f->next)
            if ((f->kind != TA_FIELD_INSTANCE) == (placement == 1)) ++f->index;
        ta_class_field *brand = ta_allocate(p->scratch, sizeof *brand, _Alignof(ta_class_field));
        if (!brand) return ta_error(r, "class brand exceeds workspace");
        *brand = (ta_class_field){.next = head->fields, .kind = placement ? TA_FIELD_STATIC : TA_FIELD_INSTANCE, .brand = true};
        head->fields = brand;
    }
    return true;
}

/* Record the actual constructor before lowering any class elements. The
 * grammar gives every member its own span, even around nested computed keys. */
static bool ta_inventory_class(ta_reader *r, ta_program *p, uint32_t owner)
{
    uint32_t start = r->position, end = ta_token_at_byte(r, ta_peek(r).class_end);
    ta_token *tokens = r->source->tokens, *head = &tokens[start];
    uint32_t name = tokens[start + 1].identifier ? start + 2 : head->inferred_name;
    uint32_t body = ta_token_at_byte(r, head->class_body);
    bool derived = ta_is(tokens[start + 1 + (tokens[start + 1].identifier ? 1u : 0u)], "extends");
    ta_class_field **next = &head->fields;
    uint32_t field_index[2] = {0, 0};
    for (uint32_t i = body + 1; i + 1 < end;) {
        if (ta_is(tokens[i], ";")) { ++i; continue; }
        if (!tokens[i].class_element_end) return ta_error(r, "unsupported class element");
        uint32_t after = ta_token_at_byte(r, tokens[i].class_element_end);
        if (after <= i) return ta_error(r, "invalid class element span");
        if (tokens[i].class_element_kind) {
            ta_class_field *field = ta_allocate(p->scratch, sizeof *field, _Alignof(ta_class_field));
            if (!field) return false;
            *field = (ta_class_field){.index = field_index[tokens[i].class_element_kind != TA_FIELD_INSTANCE]++};
            *next = field;
            next = &field->next;
            tokens[i].fields = field;
            if (!ta_inventory_field(r, p, &(ta_field_site){owner, &tokens[i], after, field})) return false;
            i = after;
            continue;
        }
        bool ctor = ta_class_named_key(tokens[i], "constructor");
        if (ta_is(tokens[i], "static") && ta_class_named_key(tokens[i + 1], "prototype"))
            return ta_early_error(r, "static class method cannot be named prototype");
        if (ctor && tokens[i + 1].form == TA_FORM_METHOD) {
            if (head->constructor_token) return ta_early_error(r, "duplicate class constructor");
            head->constructor_token = i + 1;
            tokens[i + 1].form = derived ? TA_FORM_DERIVED_CTOR : TA_FORM_CLASS_CTOR;
            tokens[i + 1].inferred_name = name;
            tokens[i + 1].function_start = head->offset;
        }
        /* The static modifier belongs to the class element; the underlying
         * MethodDefinition starts at its property name. */
        if (ta_is(tokens[i], "static") && i + 1 < after && !ta_is(tokens[i + 1], "(")) {
            for (uint32_t j = i + 1; j < after; ++j) {
                if (tokens[j].form == TA_FORM_METHOD && tokens[j].function_end == tokens[i].class_element_end) {
                    tokens[j].function_start = tokens[i + 1].offset;
                    break;
                }
            }
        }
        i = after;
    }
    if (!ta_inventory_private(r, p, head)) return false;
    if (head->constructor_token) tokens[head->constructor_token].fields = head->fields;
    else {
        if (!ta_reserve_closure(p)) return ta_error(r, "too many nested functions");
        ta_lexical *fn = ta_allocate(p->scratch, sizeof *fn, _Alignof(ta_lexical));
        if (!fn) return ta_error(r, "default constructor exceeds workspace");
        *fn = (ta_lexical){.owner = owner, .after = end, .fields = head->fields, .implicit_derived = derived, .source = {.source = r->source_index,
            .body = end - 1, .end = end - 1, .text_start = head->offset, .text_end = head->class_end, .result_type = TA_DYNAMIC,
            .callable_kind = derived ? TA_JS_DERIVED : TA_JS_CLASS, .inferred_name = name}};
        if (head->fields) {
            fn->captures = ta_allocate(p->scratch, sizeof(ta_capture), _Alignof(ta_capture));
            if (!fn->captures) return false;
        }
        p->closures[p->closure_count++] = fn;
        head->default_constructor = (uint16_t)p->closure_count;
    }
    return true;
}

/* A function and the closure that owns what it holds. */
typedef struct { uint32_t owner; const ta_function *function; } ta_owned_function;

static bool ta_inventory_nested(ta_compilation *compilation, ta_program *program, ta_owned_function owned)
{
    uint32_t owner = owned.owner;
    const ta_function *fn = owned.function;
    ta_tokens *source = program->sources[fn->source];
    /* Its parameters' initializers hold closures too, owned by the function: they run in its frame. */
    for (uint32_t i = fn->parameter_forms ? fn->parameter_head : fn->body; i < fn->end;) {
        ta_token *head = &source->tokens[i++];
        ta_reader reader = {compilation, source, fn->source, i - 1};
        if (head->class_end && !ta_inventory_class(&reader, program, owner)) return false;
        if (!head->form) {
            if (head->closure) i = program->closures[head->closure - 1]->after;
            continue;
        }
        if (!ta_reserve_closure(program))
            return ta_error(&reader, "too many nested functions");
        ta_lexical *nested = ta_allocate(program->scratch, sizeof *nested, _Alignof(ta_lexical));
        if (!nested) return false;
        *nested = (ta_lexical){.owner = owner, .fields = head->fields};
        if (!ta_read_lexical(&reader, nested) || nested->after < i || nested->after > fn->end) return false;
        uint32_t capacity = nested->source.end - nested->source.body + (nested->arrow ? 4u : nested->fields ? 1u : 0u);
        if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
        if (capacity) {
            nested->captures = ta_allocate(program->scratch, capacity * sizeof(ta_capture), _Alignof(ta_capture));
            if (!nested->captures) return false;
        }
        if (nested->source.parameter_count > program->arity) program->arity = nested->source.parameter_count;
        program->closures[program->closure_count++] = nested;
        head->closure = (uint16_t)program->closure_count;
        i = nested->after;
    }
    return true;
}

bool ta_inventory_closures(ta_compilation *compilation, ta_program *program)
{
    program->definitions = program->function_count;
    for (uint32_t owner = 0; owner < program->definitions + program->closure_count; ++owner) {
        const ta_function *fn = owner < program->definitions ? &program->functions[owner] :
            &program->closures[owner - program->definitions]->source;
        if (owner + 1 == ta_module_steps(program)) {
            for (uint32_t i = 0; i < program->module_count; ++i) {
                uint32_t index = program->modules[i];
                for (const ta_module_step *step = program->plans[index].first; step; step = step->next) {
                    ta_function fragment = {.source = index, .body = step->begin, .end = step->end};
                    if (!ta_inventory_nested(compilation, program, (ta_owned_function){owner, &fragment})) return false;
                }
            }
        } else if (!ta_inventory_nested(compilation, program, (ta_owned_function){owner, fn})) return false;
    }
    for (uint32_t i = 0; i < program->closure_count; ++i) {
        ta_lexical *fn = program->closures[i];
        fn->home = fn->method && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_PROPERTY);
        if (fn->home && program->arity < 4) program->arity = 4;
    }
    return true;
}

/* A script's top-level functions are bindings of the global environment, which any code may
 * replace (ECMA-262 16.1.7): a script reads them there, never as a definition of its own. */
bool ta_script_source(const ta_program *program, uint32_t source)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (program->functions[index].script && program->functions[index].source == source) return true;
    return false;
}

uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name)
{
    if (program->script_entries && ta_script_source(program, source)) return UINT32_MAX;
    uint32_t index = ta_find_function(program, source, name);
    if (index != UINT32_MAX) return index;
    for (uint32_t item = 0; item < program->import_count; ++item) {
        ta_import imported = program->imports[item];
        if (imported.source == source && ta_equal(imported.name, name)) {
            ta_resolution resolved = ta_resolve_import(program, &imported);
            return resolved.binding ? UINT32_MAX : resolved.function;
        }
    }
    return UINT32_MAX;
}

bool ta_is_new_target(const ta_token *tokens, uint32_t i, uint32_t end)
{
    return i + 2 < end && ta_is(tokens[i], "new") && ta_is(tokens[i + 1], ".") && ta_is(tokens[i + 2], "target");
}

/* Arrows share their enclosing function's new.target. Ordinary children have
 * their own binding. Skip their entire token spans, including nested arrows. */
bool ta_uses_frame_binding(const ta_program *program, const ta_function *source, unsigned kinds)
{
    const ta_token *tokens = program->sources[source->source]->tokens;
    for (uint32_t i = source->body; i < source->end; ++i) {
        if (tokens[i].closure) {
            const ta_lexical *child = program->closures[tokens[i].closure - 1];
            if (!child->arrow) { i = child->after - 1; continue; }
        }
        if ((kinds & TA_FRAME_TARGET) && ta_is_new_target(tokens, i, source->end)) return true;
        if (ta_is(tokens[i], "super") && i + 1 < source->end) {
            unsigned use = ta_is(tokens[i + 1], "(") ? TA_FRAME_SUPER_CALL : TA_FRAME_SUPER_PROPERTY;
            if (kinds & use) return true;
        }
    }
    return false;
}


/* A session variable of the request (d-session-variables): its realm slot, between the module's
 * scope and the global environment. */
ta_binding *ta_session_binding(const ta_reader *r, ta_bytes name, ta_binding *location)
{
    const ta_tinyscript_compile_request *request = r->compilation->request;
    for (uint32_t i = 0; i < request->session_variable_count; ++i) {
        const ta_tinyscript_session_variable *variable = &request->session_variables[i];
        if (!ta_equal(variable->name, name)) continue;
        *location = (ta_binding){.name = name, .slot = variable->slot, .type = TA_DYNAMIC,
            .writable = !variable->read_only, .declaration = UINT32_MAX, .session = true};
        return location;
    }
    return NULL;
}


bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name)
{
    if (ta_equal(name, ta_text("class.fields"))) {
        if (fn->arrow) return ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL);
        for (const ta_class_field *f = fn->fields; f; f = f->next) if (f->kind == TA_FIELD_INSTANCE) return true;
        return false;
    }
    if (ta_equal(name, ta_text("new.target"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_TARGET | TA_FRAME_SUPER_CALL);
    if (ta_equal(name, ta_text("super.callee"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL);
    if (ta_equal(name, ta_text("super.home"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_PROPERTY);
    if (fn->arrow && ta_equal(name, ta_text("this")) &&
        ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL | TA_FRAME_SUPER_PROPERTY)) return true;
    if (!fn->arrow && ta_equal(name, ta_text("this"))) return false;
    if (!fn->declaration && fn->source.name.length && ta_equal(fn->source.name, name)) return false;
    for (uint32_t i = 0; i < fn->source.parameter_count; ++i)
        if (ta_equal(fn->source.parameters[i], name)) return false;
    const ta_tokens *source = program->sources[fn->source.source];
    const ta_token *tokens = source->tokens;
    for (uint32_t i = 0; fn->source.parameter_forms && i < fn->source.parameter_count; ++i) {
        uint32_t pattern = fn->source.parameter_forms[i].pattern;
        if (pattern && ta_pattern_binds(source, pattern - 1, name)) return false;
    }
    for (uint32_t i = fn->source.body; i < fn->source.end; ++i) {
        if (tokens[i].closure) { i = program->closures[tokens[i].closure - 1]->after - 1; continue; }
        if (tokens[i].function_var && ta_equal(tokens[i].text, name)) return false;
    }
    /* Initializers and patterns' defaults are read in the function's scope too. */
    uint32_t first = fn->source.parameter_forms ? fn->source.parameter_head : fn->source.body;
    for (uint32_t i = first; i < fn->source.end; ++i)
        if (tokens[i].kind == TA_WORD && ta_equal(tokens[i].text, name) &&
            (i == first || !ta_is(tokens[i - 1], ".") || name.data[0] == '#')) return true;
    return false;
}

