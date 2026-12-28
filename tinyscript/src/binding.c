/* Scope and binding analysis: the program's inventory read from each source's tree, its classes and
 * closures with their owners, and the facts the lowering asks of them. */
#include "compiler-internal.h"
#include "hints.h"
#include "lower-tree.h"

/* A closure's owner while the inventory runs: a definition's index, the module steps' body (known
 * once every source is read) or a closure's index, made final by ta_inventory_closures. */
static const uint32_t TA_OWNER_MODULE = UINT32_MAX - 1;
static const uint32_t TA_OWNER_CLOSURE = UINT32_C(0x80000000);
/* The deepest nesting of functions and classes the inventory follows. */

/* What a source's read needs: the compilation, the program, the source, the owners its top-level code
 * has (a module's steps, or a script's entries: one, or two with its declare entry), and the byte an
 * export default's value starts at, one past (0: none), which names an anonymous function or class
 * "default" (ECMA-262 16.2.3.7). */
typedef struct {
    ta_compilation *compilation;
    ta_program *program;
    uint32_t index;
    uint32_t owners[2];
    uint32_t owner_count;
    uint32_t default_value;
    bool module; /* A module's source, not a Script's. */
} ta_source_scan;

static ta_syntax_node ta_root(const ta_source_tree *tree)
{
    ta_syntax_node root = {tree->syntax, {0}};
    tinyparse_tree_cursor_init(&root.storage, tree->syntax->tree);
    return root;
}

/* Whether text is the spelling: compared as it is read, without measuring the spelling first, for
 * the leaves of a source are each asked for dozens of words (ta_read_leaves). */
static bool ta_text_is(ta_bytes text, const char *spelling)
{
    for (size_t at = 0; at < text.length; ++at)
        if ((uint8_t)spelling[at] != text.data[at] || spelling[at] == 0) return false;
    return spelling[text.length] == 0;
}

static bool ta_reserve_closure(ta_program *program)
{
    return program->closure_count < UINT16_MAX && ta_reserve_closures(program, program->closure_count + 1);
}

/* ---- The module's statements ---- */

/* A module function declaration's kind: exported, or the default export's declaration. */
typedef struct { bool exported, default_export; } ta_module_export;

static bool ta_module_function(const ta_module_reader *reader, const ta_syntax_node *node, ta_module_export kind)
{
    ta_program *program = reader->program;
    ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(node));
    if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
    bool async = false, generator = false;
    ta_syntax_node part = *node;
    for (bool more = ta_node_first(&part); more; more = ta_node_next(&part)) {
        ta_grammar_symbol symbol = ta_node_symbol(&part);
        if (symbol == TA_GRAMMAR_kw_async) async = true;
        else if (symbol == TA_GRAMMAR_TOKEN_ASTERISK) generator = true;
        else if (symbol == TA_GRAMMAR_formal_parameters) break;
    }
    ta_function *function = &program->functions[program->function_count];
    *function = (ta_function){.source = reader->tree->source, .text_start = ta_node_start(node), .exported = kind.exported,
        .generator = generator};
    /* The entry module's exports are the embedder's to call; an async generator has no host form there.
     * Another module's is a value its importers take, as any function. */
    if (async && generator && kind.exported && reader->tree->source == reader->compilation->request->entry_source)
        return ta_error(&place, "an exported async generator has no host form");
    function->async_generator = async && generator;
    function->async = async;
    function->generator = generator || async;
    const ta_resolved_source *resolved = &reader->tree->facts->tree_facts->resolved;
    uint32_t resolved_function = ta_resolve_function_of(resolved, ta_node_start(node), ta_node_end(node));
    if (!ta_signature(&(ta_signature_request){.compilation = reader->compilation, .tree = reader->tree, .node = node,
        .owner = program->function_count, .function = resolved_function}, function)) return false;
    function->text_end = ta_node_end(node);
    uint32_t source = reader->tree->source;
    if (ta_equal(function->name, ta_text("console"))) return ta_error(&place, "a module function named console is not supported");
    /* A module's function declarations are lexical (16.2.1.1): one name declared twice is an early error. */
    if (ta_own_binding(program, source, function->name) || ta_find_function(program, source, function->name) != UINT32_MAX)
        return ta_early_error(&place, "duplicate declaration");
    if (kind.default_export && !ta_add_export(reader, (ta_export_entry){.target = UINT32_MAX,
            .name = ta_text("default"), .local = function->name})) return false;
    /* A function whose name the module writes is held by a module binding of that name, which its
     * reads, calls and exports use (d-module-function-binding). */
    for (uint32_t i = 0; i < resolved->binding_count; ++i) {
        const ta_resolved_binding *named = &resolved->bindings[i];
        if (named->kind != TA_BIND_FUNCTION || !named->assigned || resolved->scopes[named->scope].kind != TA_SCOPE_MODULE ||
            !ta_equal(named->name, function->name)) continue;
        ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
        if (!binding) return ta_limit(&place, "module bindings exceed workspace");
        *binding = (ta_module_binding){.name = function->name, .source = source, .index = program->binding_count,
            .function = program->function_count + 1, .type = TA_DYNAMIC, .bits = ta_tag_prefix(TA_VOID),
            .writable = true, .exported = function->exported, .hoisted = true};
        ta_append_binding(program, binding);
        ++program->binding_count;
        program->evaluate_modules = true;
        function->rebound = true;
        function->exported = false;
        break;
    }
    ++program->function_count;
    return true;
}

/* Whether the arrow or anonymous function expression is the value of a const or let declarator of
 * binding, and an arrow's code names neither this, super, new.target nor arguments, which are its
 * function's. */
static bool ta_lifted_value(const ta_module_reader *reader, const ta_syntax_node *value, const ta_resolved_binding *binding)
{
    ta_syntax_node declarator = *value, name, declaration;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declarator.storage) ||
        ta_node_symbol(&declarator) != TA_GRAMMAR_variable_declarator) return false;
    name = declarator;
    declaration = declarator;
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name) || ta_node_start(&name) != binding->start ||
        !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declaration.storage) ||
        ta_node_symbol(&declaration) != TA_GRAMMAR_lexical_declaration || !ta_node_first(&declaration) ||
        ta_node_symbol(&declaration) != (binding->kind == TA_BIND_CONST ? TA_GRAMMAR_kw_const : TA_GRAMMAR_kw_let))
        return false;
    name = *value;
    if (ta_node_symbol(value) == TA_GRAMMAR_function_expression) return !ta_node_field(&name, TA_GRAMMAR_FIELD_name);
    ta_node_walk walk;
    ta_walk_begin(&walk, value);
    while (ta_walk_next(&walk, false)) {
        ta_grammar_symbol symbol = ta_node_symbol(&walk.node);
        if (symbol == TA_GRAMMAR_kw_this || symbol == TA_GRAMMAR_kw_super || symbol == TA_GRAMMAR_meta_property ||
            symbol == TA_GRAMMAR_kw_async ||
            (symbol == TA_GRAMMAR_identifier && ta_text_is(ta_node_text(reader->tree, &walk.node), "arguments"))) return false;
    }
    return true;
}

/* The nested function declarations, and the arrows and anonymous function expressions of a const or
 * of a let never written, a call by name reaches as definitions of the
 * program (ta_resolve_lift): each summarized as a module's function is, but rebound, so no name
 * finds it; the lowering finds it by its start (ta_callable_definition). Its closure stays for every
 * other use. */
static bool ta_module_lifted(const ta_module_reader *reader)
{
    const struct ta_tree_facts *facts = reader->tree->facts->tree_facts;
    if (facts == NULL) return true;
    const ta_resolved_source *resolved = &facts->resolved;
    ta_program *program = reader->program;
    for (uint32_t index = 0; index < resolved->binding_count; ++index) {
        const ta_resolved_binding *binding = &resolved->bindings[index];
        uint32_t lifted = binding->lifted;
        ta_syntax_node node;
        if (lifted == 0) continue;
        bool value = binding->kind != TA_BIND_FUNCTION;
        if (value ? !(ta_node_at(reader->tree->syntax, (ta_node_sought){lifted - 1, TA_GRAMMAR_arrow_function, NULL}, &node) ||
                      ta_node_at(reader->tree->syntax, (ta_node_sought){lifted - 1, TA_GRAMMAR_function_expression, NULL}, &node)) ||
                        !ta_lifted_value(reader, &node, binding)
                  : !ta_node_at(reader->tree->syntax, (ta_node_sought){lifted - 1, TA_GRAMMAR_function_declaration, NULL}, &node))
            continue;
        ta_place place = ta_tree_place(reader->compilation, reader->tree, lifted - 1);
        if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
        bool async = false, generator = false;
        ta_syntax_node part = node;
        for (bool more = ta_node_first(&part); more; more = ta_node_next(&part)) {
            ta_grammar_symbol symbol = ta_node_symbol(&part);
            if (symbol == TA_GRAMMAR_kw_async) async = true;
            else if (symbol == TA_GRAMMAR_TOKEN_ASTERISK) generator = true;
            else if (symbol == TA_GRAMMAR_formal_parameters) break;
        }
        /* A generator's or an async function's call makes its object in its general entry: no gain. */
        if (async || generator) continue;
        ta_function *function = &program->functions[program->function_count];
        *function = (ta_function){.source = reader->tree->source, .text_start = lifted - 1, .rebound = true,
            .name = value ? binding->name : (ta_bytes){0}};
        uint32_t resolved_function = resolved->flow.binding_function != NULL ? resolved->flow.binding_function[index] : TA_RESOLVE_NONE;
        if (resolved_function == TA_RESOLVE_NONE)
            resolved_function = ta_resolve_function_of(resolved, ta_node_start(&node), ta_node_end(&node));
        if (!ta_signature(&(ta_signature_request){.compilation = reader->compilation, .tree = reader->tree, .node = &node,
            .owner = program->function_count, .function = resolved_function}, function)) return false;
        function->text_end = ta_node_end(&node);
        ++program->function_count;
    }
    return true;
}

static bool ta_module_class(const ta_module_reader *reader, const ta_syntax_node *node, ta_module_export kind)
{
    ta_program *program = reader->program;
    uint32_t source = reader->tree->source;
    ta_syntax_node name = *node;
    ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(node));
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return ta_error(&place, "expected identifier");
    ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
    if (!binding) return ta_limit(&place, "class binding exceeds workspace");
    *binding = (ta_module_binding){.name = ta_node_text(reader->tree, &name), .writable = true, .exported = kind.exported,
        .source = source, .index = program->binding_count++, .type = TA_DYNAMIC, .begin = ta_node_start(node),
        .end = ta_node_end(node)};
    place.offset = ta_node_start(&name);
    if (ta_own_binding(program, source, binding->name) || ta_find_function(program, source, binding->name) != UINT32_MAX)
        return ta_early_error(&place, "duplicate module class");
    ta_append_binding(program, binding);
    program->evaluate_modules = true;
    if (!ta_add_module_step(reader, (ta_module_step){.binding = binding, .begin = binding->begin, .end = binding->end})) return false;
    return !kind.default_export || ta_add_export(reader, (ta_export_entry){.target = UINT32_MAX,
        .name = ta_text("default"), .local = binding->name});
}

/* A TypeScript enum at the top level: a var-like binding its declarations share, set when the first
 * runs (lower-tree-enum.c); each declaration is a step. A const enum binds nothing and is no step. */
static bool ta_module_enum(const ta_module_reader *reader, const ta_syntax_node *node, ta_module_export kind)
{
    ta_program *program = reader->program;
    uint32_t source = reader->tree->source;
    ta_syntax_node name = *node, first = *node;
    ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(node));
    /* An exported const enum is a type to its importers, whose member reads fold (lower-tree-enum.c). */
    if (ta_node_first(&first) && ta_node_symbol(&first) == TA_GRAMMAR_kw_const) return !kind.exported || ta_exported_type(reader, node);
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return ta_error(&place, "expected identifier");
    ta_bytes text = ta_node_text(reader->tree, &name);
    ta_module_binding *binding = (ta_module_binding *)ta_own_binding(program, source, text);
    if (binding == NULL) {
        if (ta_find_function(program, source, text) != UINT32_MAX) {
            place.offset = ta_node_start(&name);
            return ta_early_error(&place, "duplicate module enum");
        }
        binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
        if (!binding) return ta_limit(&place, "enum binding exceeds workspace");
        *binding = (ta_module_binding){.name = text, .writable = true, .hoisted = true, .exported = kind.exported, .source = source,
            .index = program->binding_count++, .type = TA_DYNAMIC, .begin = ta_node_start(node), .end = ta_node_end(node)};
        ta_append_binding(program, binding);
    } else if (kind.exported) binding->exported = true;
    program->evaluate_modules = true;
    return ta_add_module_step(reader, (ta_module_step){.binding = binding, .begin = ta_node_start(node), .end = ta_node_end(node)});
}

/* export default's expression: the binding "default", whose value it is (ECMA-262 16.2.3.7). */
/* Whether a node is trivia: a space or a comment between tokens. */
static bool ta_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment;
}

/* The expression inside parentheses, through every pair, when each holds one expression and no
 * comma: named evaluation looks through them (ECMA-262 8.4.5, ParenthesizedExpression). The
 * expression_sequence between them is a node of its own when a comment leads it. */
static ta_syntax_node ta_unparenthesized(const ta_syntax_node *node)
{
    ta_syntax_node inner = *node;
    while (ta_node_symbol(&inner) == TA_GRAMMAR_parenthesized_expression || ta_node_symbol(&inner) == TA_GRAMMAR_expression_sequence) {
        ta_syntax_node child = inner, found = inner;
        uint32_t count = 0;
        for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
            ta_grammar_symbol symbol = ta_node_symbol(&child);
            if (symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS || ta_trivia(symbol))
                continue;
            found = child;
            ++count;
        }
        if (count != 1) break;
        inner = found;
    }
    return inner;
}

static bool ta_default_value(const ta_module_reader *reader, const ta_syntax_node *value, ta_source_scan *scan)
{
    ta_program *program = reader->program;
    uint32_t source = reader->tree->source;
    ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(value));
    ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
    if (!binding) return ta_limit(&place, "module bindings exceed workspace");
    *binding = (ta_module_binding){.name = ta_text("default"), .exported = true, .source = source,
        .index = program->binding_count, .type = TA_DYNAMIC, .begin = ta_node_start(value), .end = ta_node_end(value)};
    if (ta_own_binding(program, source, binding->name)) return ta_early_error(&place, "duplicate export default");
    ta_append_binding(program, binding);
    ++program->binding_count;
    program->evaluate_modules = true;
    /* The anonymous function or class it names "default", inside parentheses too. */
    ta_syntax_node named = ta_unparenthesized(value);
    scan->default_value = ta_node_start(&named) + 1;
    return ta_add_module_step(reader, (ta_module_step){.binding = binding, .begin = binding->begin, .end = binding->end});
}

static bool ta_erased_declaration(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_function_signature || symbol == TA_GRAMMAR_ambient_declaration ||
        symbol == TA_GRAMMAR_type_alias_declaration || symbol == TA_GRAMMAR_interface_declaration;
}

static bool ta_class_declaration(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_abstract_class_declaration;
}

static bool ta_variable_statement(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_lexical_declaration || symbol == TA_GRAMMAR_variable_declaration;
}

static bool ta_module_variables(const ta_module_reader *reader, const ta_syntax_node *node, bool exported)
{
    bool hoisted = ta_node_symbol(node) == TA_GRAMMAR_variable_declaration;
    ta_syntax_node first = *node;
    bool leading = ta_node_first(&first);
    /* using and await using bind constants; the module steps dispose of their resources at the end
     * (lower-tree-module.c). */
    bool constant = leading && (ta_node_symbol(&first) == TA_GRAMMAR_kw_const || ta_node_symbol(&first) == TA_GRAMMAR_kw_using ||
                                ta_node_symbol(&first) == TA_GRAMMAR_kw_await);
    return ta_module_declaration(reader, node, (ta_declaration_flags){!constant, exported, hoisted});
}

/* Why a module statement, or an export statement's part, at symbol is refused: TypeScript's forms that
 * erasable TypeScript leaves out, and the rest. */
static const char *ta_module_refusal(ta_grammar_symbol symbol)
{
    switch (symbol) {
    case TA_GRAMMAR_TOKEN_EQUALS: return "export =, CommonJS's export, which erasable TypeScript leaves out";
    case TA_GRAMMAR_kw_as: return "export as namespace, which only a declaration file holds";
    case TA_GRAMMAR_internal_module: case TA_GRAMMAR_module_declaration:
        return "a namespace with values, which erasable TypeScript leaves out (a namespace of types only is erased)";
    case TA_GRAMMAR_import_alias: return "import =, which erasable TypeScript leaves out";
    default: return "unexpected token in supported syntax";
    }
}

static bool ta_export_statement(const ta_module_reader *reader, const ta_syntax_node *statement, ta_source_scan *scan)
{
    bool handled;
    if (!ta_exports(reader, statement, &handled)) return false;
    if (handled) return true;
    bool default_export = false;
    ta_syntax_node child = *statement;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_export) continue;
        if (symbol == TA_GRAMMAR_kw_default) { default_export = true; continue; }
        if (ta_erased_declaration(symbol) || ta_type_namespace(child.syntax, &child.storage)) {
            if (default_export && symbol == TA_GRAMMAR_interface_declaration) return true;
            return ta_exported_type(reader, &child);
        }
        ta_module_export kind = {!default_export, default_export};
        if (symbol == TA_GRAMMAR_function_declaration) return ta_module_function(reader, &child, kind);
        if (ta_class_declaration(symbol)) return ta_module_class(reader, &child, kind);
        if (symbol == TA_GRAMMAR_enum_declaration && !default_export) return ta_module_enum(reader, &child, kind);
        /* export default takes a function, a class or an expression, never var, let or const (16.2.3). */
        if (default_export && ta_variable_statement(symbol)) {
            ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(&child));
            return ta_early_error(&place, "export default of a variable declaration");
        }
        if (default_export) return ta_default_value(reader, &child, scan);
        if (ta_variable_statement(symbol)) return ta_module_variables(reader, &child, true);
        break;
    }
    /* child is the part no case took. */
    ta_place place = ta_tree_place(reader->compilation, reader->tree, ta_node_start(statement));
    return ta_error(&place, default_export ? "missing export default expression" : ta_module_refusal(ta_node_symbol(&child)));
}

static bool ta_module_statements(const ta_source_tree *tree, ta_source_scan *scan)
{
    ta_program *program = scan->program;
    ta_syntax_node statement = ta_root(tree);
    for (bool more = ta_node_first(&statement); more; more = ta_node_next(&statement)) {
        ta_grammar_symbol symbol = ta_node_symbol(&statement);
        ta_module_reader reader = {scan->compilation, tree, program, ta_node_start(&statement)};
        if (symbol == TA_GRAMMAR_empty_statement || symbol == TA_GRAMMAR_debugger_statement ||
            symbol == TA_GRAMMAR_html_comment_statement || ta_erased_declaration(symbol) ||
            ta_type_namespace(statement.syntax, &statement.storage)) continue;
        bool good;
        if (symbol == TA_GRAMMAR_import_statement) good = ta_imports(&reader, &statement);
        else if (symbol == TA_GRAMMAR_export_statement) good = ta_export_statement(&reader, &statement, scan);
        else if (ta_class_declaration(symbol)) good = ta_module_class(&reader, &statement, (ta_module_export){0});
        else if (symbol == TA_GRAMMAR_enum_declaration) good = ta_module_enum(&reader, &statement, (ta_module_export){0});
        else if (ta_variable_statement(symbol)) good = ta_module_variables(&reader, &statement, false);
        else if (symbol == TA_GRAMMAR_function_declaration) good = ta_module_function(&reader, &statement, (ta_module_export){0});
        else if (symbol == TA_GRAMMAR_internal_module || symbol == TA_GRAMMAR_module_declaration || symbol == TA_GRAMMAR_import_alias) {
            ta_place place = ta_tree_place(scan->compilation, tree, ta_node_start(&statement));
            good = ta_error(&place, ta_module_refusal(symbol));
        } else {
            program->evaluate_modules = true;
            good = ta_hoist_module_vars(&reader, &statement) && ta_add_module_step(&reader,
                (ta_module_step){.begin = ta_node_start(&statement), .end = ta_node_end(&statement)});
        }
        if (!good) return false;
    }
    /* Code compiled at run time may be sloppy, where a plain call's this is the global object. */
    return !scan->module || ta_module_lifted(&(ta_module_reader){scan->compilation, tree, program, 0});
}

/* ---- The source's leaves: what the program names ---- */

/* A leaf of the tree, trivia and empty tokens aside: its bytes and its symbol. */
typedef struct { uint32_t start, end; uint16_t symbol; } ta_leaf;
typedef struct { const ta_source_tree *tree; const ta_leaf *leaves; uint32_t count; } ta_leaf_list;

static ta_bytes ta_leaf_text(const ta_leaf_list *list, uint32_t at)
{
    if (at >= list->count) return (ta_bytes){0};
    return (ta_bytes){list->tree->text.data + list->leaves[at].start, list->leaves[at].end - list->leaves[at].start};
}

static bool ta_leaf_is(const ta_leaf_list *list, uint32_t at, const char *spelling)
{
    return at < list->count && ta_text_is(ta_leaf_text(list, at), spelling);
}

static bool ta_opens(const ta_leaf_list *list, uint32_t at)
{
    return ta_leaf_is(list, at, "(") || ta_leaf_is(list, at, "[") || ta_leaf_is(list, at, "{");
}

static bool ta_closes(const ta_leaf_list *list, uint32_t at)
{
    return ta_leaf_is(list, at, ")") || ta_leaf_is(list, at, "]") || ta_leaf_is(list, at, "}");
}

/* The second argument of a JSON call, read from the leaves after its parenthesis. A reviver, or a
 * replacer that is not null, undefined or an array literal, calls the guest body directly; any other
 * JSON.stringify calls it when the native serializer returns null (d-json-guest). JSON.parse without
 * a reviver links nothing (d-library-bodies). Whether the call passes the callback's arguments. */
static bool ta_json_route(const ta_leaf_list *list, uint32_t position, bool stringify)
{
    uint32_t at = position, start = 0, depth = 0;
    for (; at < list->count; ++at) {
        if (ta_opens(list, at)) ++depth;
        else if (ta_closes(list, at)) {
            if (!depth) break;
            --depth;
        } else if (!depth && ta_leaf_is(list, at, ",")) {
            if (start) break;
            start = at + 1;
        }
    }
    if (!start || start >= at) return stringify;
    if (at - start == 1 && (ta_leaf_is(list, start, "null") || ta_leaf_is(list, start, "undefined"))) return stringify;
    return true;
}

static bool ta_visitor_name(ta_bytes name, unsigned *numeric)
{
    for (unsigned k = 0; k < TA_ARRAY_VISITORS; ++k)
        if (ta_text_is(name, ta_array_visitors[k].name)) {
            if (numeric) *numeric = ta_array_visitors[k].numeric ? 1u : 0u;
            return true;
        }
    return false;
}

/* A member whose bytecode (builtins/array.ts, arrWide) calls back with up to four arguments: a
 * program that names one passes that many (a replacer's match, position and string). */
static void ta_note_wide_name(ta_program *program, ta_bytes name)
{
    if (name.length >= 32 || !(TA_WIDE_VISITOR_LENGTHS >> name.length & 1u)) return;
    for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES && !program->extended_visitors; ++k)
        /* The first byte first: measuring every spelling cost more than the scan's other work. */
        if (ta_wide_visitor_names[k][0] == name.data[0] && ta_equal(name, ta_text(ta_wide_visitor_names[k])))
            program->extended_visitors = true;
}

/* The prescan of the visitors and the frame: what calls back from a built-in's bytecode, and how many
 * arguments the program's calls may pass (its arity). */
static void ta_note_visitors(ta_program *program, const ta_leaf_list *list)
{
    for (uint32_t j = 0; j + 2 < list->count; ++j) {
        ta_bytes text = ta_leaf_text(list, j);
        bool asks = false;
        if (ta_text_is(text, "Number") && ta_leaf_is(list, j + 1, "(")) program->calls_number = true;
        /* A using declaration's disposal may construct SuppressedError(error, suppressed). */
        if (ta_text_is(text, "using") && program->scan_arity < 2) program->scan_arity = 2;
        if (ta_text_is(text, "valueOf") || ta_text_is(text, "toString")) program->names_conversion = true;
        if (j > 0 && ta_leaf_is(list, j - 1, ".")) ta_note_wide_name(program, text);
        if (ta_text_is(text, "JSON") && ta_leaf_is(list, j + 1, ".") && j + 3 < list->count &&
            (ta_leaf_is(list, j + 2, "parse") || ta_leaf_is(list, j + 2, "stringify")) && ta_leaf_is(list, j + 3, "(") &&
            program->scan_arity < 3 && ta_json_route(list, j + 4, ta_leaf_is(list, j + 2, "stringify")))
            program->scan_arity = 3;
        bool stop = false;
        if (ta_text_is(text, ".")) {
            ta_bytes field = ta_leaf_text(list, j + 1);
            unsigned numeric = 0;
            /* An array's callback method runs in C while the callback runs fast, else in bytecode
             * (builtins/array.ts): naming one links nothing, but widens the program's calls. */
            bool visitor = ta_visitor_name(field, &numeric);
            if (visitor && program->linked) asks = true;
            if (ta_text_is(field, "apply") || ta_text_is(field, "bind")) program->scan_arity = TA_SPREAD_WIDTH;
            if (j && ta_leaf_is(list, j - 1, "Math") && (ta_text_is(field, "max") || ta_text_is(field, "min") ||
                                                          ta_text_is(field, "hypot"))) asks = true;
            /* Array.prototype.indexOf and lastIndexOf on an array-like convert its length in bytecode. */
            if (j && ta_leaf_is(list, j - 1, "prototype") && (ta_text_is(field, "indexOf") || ta_text_is(field, "lastIndexOf")))
                asks = true;
            if (ta_leaf_is(list, j + 2, "(")) {
                if (j && ta_leaf_is(list, j - 1, "Reflect") && (ta_text_is(field, "apply") || ta_text_is(field, "construct"))) {
                    program->scan_arity = TA_SPREAD_WIDTH;
                    stop = true;
                } else if (visitor) {
                    unsigned supplied = numeric ? 4u : 3u;
                    if (program->scan_arity < supplied) program->scan_arity = supplied;
                }
            }
        }
        if (asks) program->dynamic_visitors = true;
        if (stop) break;
    }
}

/* The intrinsic families a leaf can reach (d-intrinsic-families), conservatively: a family's every
 * name sets its bit, and a way to reach a global by a name the text does not hold sets every bit (the
 * global object as a value or by a computed key; eval, Function, a constructor property, a dynamic
 * import, tinyscript:compiler or ShadowRealm, which compile at run time). A Script's this is the global object, so
 * this as a value is noted for the program to decide. A run-time reach past these refuses. */
static void ta_note_families(const ta_leaf_list *list, uint32_t j, ta_source_facts *facts)
{
    static const char *const typed[] = {"ArrayBuffer", "SharedArrayBuffer", "Atomics", "DataView", "Int8Array", "Uint8Array",
        "Uint8ClampedArray", "Int16Array", "Uint16Array", "Int32Array", "Uint32Array", "Float16Array", "Float32Array",
        "Float64Array", "BigInt64Array", "BigUint64Array", "TextEncoder", "TextDecoder"};
    ta_bytes text = ta_leaf_text(list, j);
    if (list->leaves[j].symbol == TA_GRAMMAR_string && text.length >= 2) text = (ta_bytes){text.data + 1, text.length - 2};
    if (text.length < 3) return; /* Punctuation and short names: every name below is longer. */
    bool member = ta_leaf_is(list, j + 1, ".") || ta_leaf_is(list, j + 1, "?.");
    for (size_t i = 0; i < sizeof typed / sizeof typed[0]; ++i)
        if (ta_text_is(text, typed[i])) facts->families |= TA_FAMILY_TYPED;
    if (ta_text_is(text, "Proxy")) {
        facts->families |= TA_FAMILY_PROXY;
        facts->names_proxy = true;
    }
    if (ta_text_is(text, "Date")) facts->families |= TA_FAMILY_DATE;
    /* A DOMException is thrown by atob and btoa, and made from a host's error reply (tinyscript:host);
     * a v2 host reply can also carry a CBOR byte string, which imports as a Uint8Array. */
    static const char *const web[] = {"DOMException", "atob", "btoa", "structuredClone", "AbortController", "AbortSignal",
        "AbortError", "TimeoutError", "Headers", "EventTarget", "Event", "MessageChannel", "MessagePort", "MessageEvent"};
    for (size_t i = 0; i < sizeof web / sizeof web[0]; ++i)
        if (ta_text_is(text, web[i])) facts->families |= TA_FAMILY_WEB;
    if (ta_text_is(text, "tinyscript:host")) facts->families |= TA_FAMILY_WEB | TA_FAMILY_TYPED;
    /* URL and URLSearchParams: their prototype's native setters make a write look for a setter on the
     * chain (ta_has_native_setters), which only a program that names them pays. */
    if (ta_text_is(text, "URL") || ta_text_is(text, "URLSearchParams")) facts->families |= TA_FAMILY_URL;
    /* Request and Response parse URLs (fetch.c), take a URLSearchParams or a BufferSource body and
     * read a body as bytes (arrayBuffer, bytes) through TextEncoder and TextDecoder. */
    if (ta_text_is(text, "Request") || ta_text_is(text, "Response")) facts->families |= TA_FAMILY_URL | TA_FAMILY_WEB | TA_FAMILY_TYPED;
    static const char *const collections[] = {"Map", "Set", "WeakMap", "WeakSet", "WeakRef", "DisposableStack", "AsyncDisposableStack"};
    for (size_t i = 0; i < sizeof collections / sizeof collections[0]; ++i)
        if (ta_text_is(text, collections[i])) facts->families |= TA_FAMILY_COLLECTIONS;
    if (ta_text_is(text, "Temporal")) facts->families |= TA_FAMILY_TEMPORAL;
    static const char *const intl[] = {"Intl", "toLocaleString", "toLocaleDateString", "toLocaleTimeString",
        "toLocaleLowerCase", "toLocaleUpperCase", "localeCompare"};
    for (size_t i = 0; i < sizeof intl / sizeof intl[0]; ++i)
        if (ta_text_is(text, intl[i])) facts->families |= TA_FAMILY_INTL;
    if (ta_text_is(text, "this") && !member) facts->this_value = true;
    bool method = ta_leaf_is(list, j + 1, "(") && !(j && (ta_leaf_is(list, j - 1, ".") || ta_leaf_is(list, j - 1, "?.")));
    if (ta_text_is(text, "eval") || ta_text_is(text, "Function") || ta_text_is(text, "tinyscript:compiler") || ta_text_is(text, "ShadowRealm") ||
        (ta_text_is(text, "globalThis") && !member) || (ta_text_is(text, "constructor") && !method) ||
        (ta_text_is(text, "import") && ta_leaf_is(list, j + 1, "(")))
        facts->families = TA_FAMILY_ALL;
}

/* The regular expression literals and the strings passed straight to search(), in order, and the names
 * that make a program's patterns objects. */
static bool ta_note_patterns(ta_compilation *compilation, const ta_leaf_list *list, ta_source_facts *facts)
{
    ta_literal_site **next = &facts->literals;
    for (uint32_t j = 0; j < list->count; ++j) {
        ta_bytes text = ta_leaf_text(list, j);
        if (ta_text_is(text, "search") || ta_text_is(text, "'search'") || ta_text_is(text, "\"search\"")) facts->names_search = true;
        if (ta_text_is(text, "RegExp")) facts->names_regexp = true;
        ta_note_families(list, j, facts);
        bool regex = list->leaves[j].symbol == TA_GRAMMAR_regex;
        bool searched = list->leaves[j].symbol == TA_GRAMMAR_string && j >= 2 && ta_leaf_is(list, j - 1, "(") &&
            ta_leaf_is(list, j - 2, "search");
        if (!regex && !searched) continue;
        ta_literal_site *site = ta_allocate(&compilation->arena, sizeof *site, _Alignof(ta_literal_site));
        if (!site) {
            ta_place place = ta_tree_place(compilation, list->tree, list->leaves[j].start);
            return ta_limit(&place, "regular expressions exceed workspace");
        }
        *site = (ta_literal_site){.literal = {text, regex ? TA_LITERAL_REGEX : TA_LITERAL_STRING}, .offset = list->leaves[j].start};
        /* name in a literal's .test(name[0]) */
        if (regex && ta_leaf_is(list, j + 1, ".") && ta_leaf_is(list, j + 2, "test") && ta_leaf_is(list, j + 3, "(") &&
            ta_leaf_is(list, j + 5, "[") && ta_leaf_is(list, j + 6, "0") && ta_leaf_is(list, j + 7, "]") &&
            ta_leaf_is(list, j + 8, ")"))
            site->input = ta_leaf_text(list, j + 4);
        *next = site;
        next = &site->next;
    }
    return true;
}

/* Whether the source names Promise, async or requestAsync (the promise driver's cause). */
static void ta_note_async(const ta_leaf_list *list, ta_source_facts *facts)
{
    for (uint32_t j = 0; j < list->count; ++j) {
        bool async = ta_leaf_is(list, j, "async");
        if (!facts->promise && (async || (list->leaves[j].symbol == TA_GRAMMAR_identifier && ta_leaf_is(list, j, "Promise"))))
            facts->promise = list->leaves[j].start + 1;
        /* Atomics.waitAsync's promise is settled by a host reply, as requestAsync's is. */
        if (!facts->promise && ta_leaf_is(list, j, "waitAsync")) facts->promise = list->leaves[j].start + 1;
        if (!facts->request_async && list->leaves[j].symbol == TA_GRAMMAR_identifier && ta_leaf_is(list, j, "requestAsync"))
            facts->request_async = list->leaves[j].start + 1;
    }
}

static bool ta_leaf_node(const ta_syntax_node *node)
{
    ta_grammar_symbol symbol = ta_node_symbol(node);
    if (ta_trivia_symbol(symbol) || ta_node_end(node) == ta_node_start(node)) return false;
    ta_syntax_node child = *node;
    return symbol == TA_GRAMMAR_string || symbol == TA_GRAMMAR_regex ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child.storage);
}

static bool ta_line_terminator_before(ta_bytes text, size_t at)
{
    uint8_t byte = at > 0 ? text.data[at - 1] : 0;
    /* LF, CR, and U+2028 and U+2029 (E2 80 A8, E2 80 A9). */
    return byte == '\n' || byte == '\r' ||
        ((byte == 0xa8 || byte == 0xa9) && at >= 3 && text.data[at - 2] == 0x80 && text.data[at - 3] == 0xe2);
}

/* Whether an HTML-like close comment (-->) starting at at begins its line, as Annex B's
 * SingleLineHTMLCloseComment and a MultiLineComment's HTMLCloseComment need (B.1.1): before it on
 * its line only white space and comments, back to a line terminator or a comment that holds one. */
static bool ta_close_comment_starts_line(ta_bytes text, size_t at)
{
    while (at > 0) {
        uint8_t byte = text.data[at - 1];
        if (ta_line_terminator_before(text, at)) return true;
        if (byte == ' ' || byte == '\t' || byte == '\v' || byte == '\f') {
            --at;
            continue;
        }
        if (byte != '/' || at < 2 || text.data[at - 2] != '*') return false;
        at -= 2;
        bool line = false;
        while (at >= 2 && !(text.data[at - 2] == '/' && text.data[at - 1] == '*')) {
            line = line || ta_line_terminator_before(text, at);
            --at;
        }
        if (line) return true;
        at = at >= 2 ? at - 2 : 0;
    }
    return true;
}

/* The leaves' room: bound entries at the arena's top, for one source's reading. */
typedef struct { ta_leaf *leaves; uint32_t bound; } ta_leaf_room;

static bool ta_read_leaf_list(const ta_source_tree *tree, ta_source_scan *scan, ta_leaf_room room)
{
    ta_compilation *compilation = scan->compilation;
    ta_syntax_node root = ta_root(tree);
    ta_node_walk walk;
    ta_leaf *leaves = room.leaves;
    uint32_t count = 0, bound = room.bound;
    ta_walk_begin(&walk, &root);
    /* HTML-like comments (<!-- and a line's -->) are Annex B's, for Script code only (B.1.1): in a
     * module they are a SyntaxError. */
    for (bool skip = false; ta_walk_next(&walk, skip);) {
        ta_grammar_symbol symbol = ta_node_symbol(&walk.node);
        if (scan->module && (symbol == TA_GRAMMAR_html_comment || symbol == TA_GRAMMAR_html_comment_statement)) {
            ta_place place = ta_tree_place(compilation, tree, ta_node_start(&walk.node));
            return ta_early_error(&place, "an HTML-like comment in a module");
        }
        if (symbol == TA_GRAMMAR_html_comment) {
            uint32_t start = ta_node_start(&walk.node);
            if (ta_node_end(&walk.node) - start >= 3 && tree->text.data[start] == '-' &&
                !ta_close_comment_starts_line(tree->text, start)) {
                ta_place place = ta_tree_place(compilation, tree, start);
                return ta_early_error(&place, "an HTML-like comment --> that does not begin its line");
            }
        }
        skip = ta_leaf_node(&walk.node);
        if (!skip) continue;
        if (count == bound) { /* Never: every leaf is a node the bound counts, or in an erased one's bytes. */
            ta_place place = ta_tree_place(compilation, tree, ta_node_start(&walk.node));
            return ta_error(&place, "more leaves than the resolve pass counted");
        }
        leaves[count++] = (ta_leaf){ta_node_start(&walk.node), ta_node_end(&walk.node), (uint16_t)symbol};
    }
    ta_leaf_list list = {tree, leaves, count};
    /* A legacy octal (07) or a leading-zero decimal (08) is sloppy code's; all code here is strict,
     * where either is an early error (ECMA-262 12.9.3.1). */
    for (uint32_t i = 0; i < count; ++i) {
        ta_bytes text = ta_leaf_text(&list, i);
        size_t escape = leaves[i].symbol == TA_GRAMMAR_string ? 0 : text.length;
        while (escape < text.length && text.data[escape] != '\\') ++escape;
        if (escape < text.length) {
            /* An escape strict code refuses (\1, \08, \8: 12.9.4.1) or a malformed \x or \u is an
             * early error. Each source byte decodes to at most one UTF-16 unit. */
            ta_buffer units = {ta_allocate(&compilation->arena, 2 * text.length, 2), 2 * text.length, 0};
            if (units.data == NULL) return false;
            bool valid = ta_string_decode(text, &units);
            ta_arena_trim(&compilation->arena, units.data + units.capacity, units.capacity);
            if (valid) continue;
            ta_place place = ta_tree_place(compilation, tree, leaves[i].start);
            return ta_early_error(&place, "a string literal with an escape strict code does not allow");
        }
        if (leaves[i].symbol != TA_GRAMMAR_number) continue;
        /* The source character after a numeric literal is no IdentifierStart nor digit (12.9.3): 3in x. */
        ta_bytes next = ta_leaf_text(&list, i + 1);
        if (next.length != 0 && leaves[i + 1].start == leaves[i].end) {
            uint8_t first = next.data[0];
            if ((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || (first >= '0' && first <= '9') ||
                first == '$' || first == '_' || first == '\\' || first >= 0x80) {
                ta_place place = ta_tree_place(compilation, tree, leaves[i + 1].start);
                return ta_early_error(&place, "an identifier or a digit right after a numeric literal");
            }
        }
        if (text.length < 2 || text.data[0] != '0' || text.data[1] < '0' || text.data[1] > '9') continue;
        ta_place place = ta_tree_place(compilation, tree, leaves[i].start);
        return ta_early_error(&place, "a number with a leading zero (07, 08) in strict code");
    }
    ta_note_visitors(scan->program, &list);
    ta_note_async(&list, tree->facts);
    return ta_note_patterns(compilation, &list, tree->facts);
}

/* The source's leaves are read from the arena's top, and given back after: nothing keeps them. */
static bool ta_read_leaves(const ta_source_tree *tree, ta_source_scan *scan)
{
    ta_arena *arena = &scan->compilation->arena;
    uint32_t bound = tree->facts->tree_facts->resolved.leaf_bound;
    size_t top = arena->capacity;
    ta_leaf *leaves = ta_take_top(arena, (size_t)bound * sizeof *leaves + 1);
    if (!leaves) {
        ta_place place = ta_tree_place(scan->compilation, tree, 0);
        return ta_limit(&place, "source exceeds compilation workspace");
    }
    size_t taken = arena->capacity;
    bool read = ta_read_leaf_list(tree, scan, (ta_leaf_room){leaves, bound});
    /* Given back unless a table grew at the top meanwhile (ta_grow_table); then it stays below it. */
    if (arena->capacity == taken) arena->capacity = top;
    return read;
}

/* ---- Functions and classes ---- */

/* A function the walk is inside: the resolve pass's index, where it ends, and what it is to the
 * inventory (an owner code, its closure, and whether it is an arrow or a method whose key comes
 * before its own code). */
typedef struct {
    uint32_t function, end, owner, parameters;
    ta_lexical *closure;
    ta_function *definition;
    bool arrow;
} ta_scope_entry;

typedef struct {
    ta_class_plan *plan;
    uint32_t end;
} ta_class_entry;

typedef struct {
    ta_source_scan *scan;
    const ta_source_tree *tree;
    const ta_resolved_source *resolved;
    uint32_t owner; /* The top-level code's. */
    uint32_t *closure_of; /* Per resolve function: one plus the closure a class made for it, 0 for none. */
    /* The functions and classes the walk is inside, innermost last: grown in the arena as deep as
     * the source nests (ta_walk_room), so a shallow source costs a few entries. */
    ta_scope_entry *scopes;
    uint32_t depth, scope_capacity;
    ta_class_entry *classes;
    uint32_t class_depth, class_capacity;
    bool first; /* The source's first walk: its facts as well as its closures. */
} ta_closure_walk;

static ta_place ta_walk_place(const ta_closure_walk *walk, uint32_t offset)
{
    return ta_tree_place(walk->scan->compilation, walk->tree, offset);
}

/* Room for one more entry on the walk's function stack (or, with classes, its class stack), doubled in
 * the arena when full; false, with a LIMIT at place, when the workspace has no room. */
typedef struct { ta_closure_walk *walk; const ta_place *place; bool classes; } ta_walk_room_request;

static bool ta_walk_room(ta_walk_room_request request)
{
    ta_closure_walk *walk = request.walk;
    uint32_t depth = request.classes ? walk->class_depth : walk->depth;
    uint32_t *capacity = request.classes ? &walk->class_capacity : &walk->scope_capacity;
    if (depth < *capacity) return true;
    size_t entry = request.classes ? sizeof(ta_class_entry) : sizeof(ta_scope_entry);
    uint32_t grown = *capacity ? *capacity * 2 : 16;
    void *old = request.classes ? (void *)walk->classes : (void *)walk->scopes;
    void *table = grown > *capacity ? ta_grow_table(walk->scan->program->scratch, (ta_bytes){old, depth * entry}, grown * entry) : NULL;
    if (table == NULL) return ta_limit(request.place, request.classes ? "classes nest deeper than the compilation workspace allows" :
        "functions nest deeper than the compilation workspace allows");
    if (request.classes) walk->classes = table;
    else walk->scopes = table;
    *capacity = grown;
    return true;
}


/* The innermost function whose own code holds offset: a method's key is its parent's. */
static uint32_t ta_innermost(const ta_closure_walk *walk, uint32_t offset)
{
    uint32_t at = walk->depth;
    while (at > 0 && walk->scopes[at - 1].parameters > offset) --at;
    return at;
}

static uint32_t ta_owner_at(const ta_closure_walk *walk, uint32_t offset)
{
    uint32_t at = ta_innermost(walk, offset);
    return at ? walk->scopes[at - 1].owner : walk->owner;
}

/* The references between two bytes: an upper bound on a closure's captures. */
static uint32_t ta_references_within(const ta_resolved_source *resolved, uint32_t start, uint32_t end)
{
    return ta_tree_first_reference(resolved, end) - ta_tree_first_reference(resolved, start);
}

/* A closure's record, with room for its captures. */
static bool ta_add_closure(ta_closure_walk *walk, ta_lexical *fn, uint32_t *id)
{
    ta_program *program = walk->scan->program;
    ta_place place = ta_walk_place(walk, fn->source.text_start);
    if (!ta_reserve_closure(program)) return ta_error(&place, "too many nested functions");
    ta_lexical *added = ta_allocate(program->scratch, sizeof *added, _Alignof(ta_lexical));
    if (!added) return ta_limit(&place, "functions exceed compilation workspace");
    *added = *fn;
    /* A direct eval's code may take its caller's frame names (eval_frame), as an arrow does: a capture each. */
    const ta_wrapped_function *wrapped = &walk->scan->compilation->wrapped;
    bool eval_code = wrapped->direct && walk->tree->source == 0 && fn->source.text_start == wrapped->function_start;
    uint32_t capacity = ta_references_within(walk->resolved, fn->source.text_start, fn->source.text_end) +
        (fn->arrow ? 7u : fn->fields || fn->auto_accessor ? 1u : eval_code ? (uint32_t)TA_EVAL_FRAME_NAMES : 0u);
    /* A function around a direct eval captures every name in scope (ta_tree_capture). */
    const ta_resolved_source *resolved = walk->resolved;
    uint32_t function = ta_lexical_function(resolved, fn);
    if (function != TA_RESOLVE_NONE && resolved->functions[function].sees_eval) capacity = TA_MAX_LOCALS;
    if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
    added->capture_capacity = capacity;
    if (capacity && !(added->captures = ta_allocate(program->scratch, capacity * sizeof(ta_capture), _Alignof(ta_capture))))
        return ta_limit(&place, "functions exceed compilation workspace");
    added->eval_frame = eval_code;
    program->closures[program->closure_count++] = added;
    *id = program->closure_count;
    return true;
}

/* The name a function or class gets where it is defined (named evaluation): the resolve pass's key,
 * as a word, a string or a number; none for a computed key. */
static ta_literal ta_inferred(const ta_closure_walk *walk, const ta_syntax_node *node, ta_resolved_function function)
{
    if (!function.has_inferred_name || function.computed_name) {
        if (walk->scan->default_value == ta_node_start(node) + 1) return (ta_literal){ta_text("default"), TA_WORD};
        return (ta_literal){0};
    }
    ta_syntax_node key;
    const ta_grammar_symbol symbols[] = {TA_GRAMMAR_string, TA_GRAMMAR_number, TA_GRAMMAR_identifier_name,
        TA_GRAMMAR_identifier, TA_GRAMMAR_private_property_identifier};
    const uint8_t kinds[] = {TA_LITERAL_STRING, TA_LITERAL_NUMBER, TA_WORD, TA_WORD, TA_WORD};
    for (size_t k = 0; k < sizeof symbols / sizeof symbols[0]; ++k)
        if (ta_node_at(walk->tree->syntax, (ta_node_sought){function.inferred_name, symbols[k], node}, &key))
            return (ta_literal){ta_node_text(walk->tree, &key), kinds[k]};
    return (ta_literal){0};
}

/* A class's name: its own, or the one it gets where it is defined. */
static ta_literal ta_class_name(const ta_closure_walk *walk, const ta_syntax_node *node)
{
    ta_syntax_node name = *node;
    if (ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return (ta_literal){ta_node_text(walk->tree, &name), TA_WORD};
    const ta_resolved_source *resolved = walk->resolved;
    uint32_t index = ta_resolve_find((ta_resolve_table){resolved->classes, resolved->class_count, sizeof *resolved->classes},
        ta_node_start(node));
    if (index == TA_RESOLVE_NONE) return (ta_literal){0};
    ta_resolved_class found = resolved->classes[index];
    return ta_inferred(walk, node, (ta_resolved_function){.has_inferred_name = found.has_inferred_name,
        .computed_name = found.computed_name, .inferred_name = found.inferred_name});
}

/* Whether a key's text (a name or a string literal) is name. */
static bool ta_class_named_key(ta_literal key, const char *name)
{
    if (key.kind != TA_LITERAL_STRING) return ta_text_is(key.text, name);
    uint8_t bytes[32];
    ta_buffer units = {bytes, sizeof bytes, 0};
    if (!ta_string_decode(key.text, &units)) return false;
    return ta_equals_ascii((ta_bytes){bytes, units.length}, ta_text(name));
}

/* A class element read from its node: static, a getter's or setter's accessor, whether its head is
 * its key alone, and its key. */
typedef struct {
    bool is_static, plain, auto_accessor, decorated;
    uint8_t accessor;
    ta_syntax_node key;
    bool keyed;
} ta_element_head;

static ta_element_head ta_element(const ta_syntax_node *element)
{
    ta_element_head head = {.plain = true};
    ta_syntax_node child = *element;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_static) head.is_static = true;
        else if (symbol == TA_GRAMMAR_kw_accessor) head.auto_accessor = true;
        else if (symbol == TA_GRAMMAR_decorator) head.decorated = true;
        /* A TypeScript field named by a contextual modifier (static = 1) has an identifier_name key. */
        else if ((symbol == TA_GRAMMAR_property_key || symbol == TA_GRAMMAR_identifier_name) &&
                 ta_node_symbol(element) == TA_GRAMMAR_field_definition) {
            head.key = child;
            head.keyed = true;
        } else if (symbol == TA_GRAMMAR_method_head) {
            ta_syntax_node part = child;
            for (bool inner = ta_node_first(&part); inner; inner = ta_node_next(&part)) {
                ta_grammar_symbol kind = ta_node_symbol(&part);
                if (kind == TA_GRAMMAR_property_key) {
                    head.key = part;
                    head.keyed = true;
                } else {
                    head.plain = false;
                    if (kind == TA_GRAMMAR_kw_get) head.accessor = TA_METHOD_GET;
                    else if (kind == TA_GRAMMAR_kw_set) head.accessor = TA_METHOD_SET;
                }
            }
        }
    }
    return head;
}

static ta_literal ta_key_literal(const ta_closure_walk *walk, const ta_element_head *head)
{
    if (!head->keyed) return (ta_literal){0};
    ta_syntax_node leaf = head->key;
    if (!ta_node_first(&leaf)) return (ta_literal){0};
    ta_grammar_symbol symbol = ta_node_symbol(&leaf);
    if (symbol == TA_GRAMMAR_computed_property_name) return (ta_literal){0}; /* No text: its key is a value. */
    uint8_t kind = symbol == TA_GRAMMAR_string ? TA_LITERAL_STRING : symbol == TA_GRAMMAR_number ? TA_LITERAL_NUMBER : TA_WORD;
    return (ta_literal){ta_node_text(walk->tree, &leaf), kind};
}

/* A class element's private name (ECMA-262 15.7.3, PrivateBoundIdentifiers). */
typedef struct { ta_bytes name; uint32_t at; bool is_static; uint8_t kind, accessor; } ta_private_element;

/* A class's private names (ECMA-262 15.7.1): each declared once, but for one getter and one setter of
 * the same placement, and none named #constructor. A class with private methods or accessors has a
 * brand per placement (instance, static): the first entry of that placement's field table, which each
 * object the class constructs (or the class itself) gets before any field (InitializeInstanceElements
 * adds methods first). */
static bool ta_class_private(ta_closure_walk *walk, const ta_syntax_node *body, ta_class_plan *plan)
{
    ta_program *program = walk->scan->program;
    uint32_t count = 0;
    ta_syntax_node element = *body;
    for (bool more = ta_node_first(&element); more; more = ta_node_next(&element)) ++count;
    ta_private_element *names = ta_allocate(program->scratch, (size_t)count * sizeof *names + 1, _Alignof(ta_private_element));
    ta_place place = ta_walk_place(walk, ta_node_start(body));
    if (!names) return ta_limit(&place, "class exceeds workspace");
    bool brands[2] = {false, false};
    uint32_t named = 0;
    element = *body;
    for (bool more = ta_node_first(&element); more; more = ta_node_next(&element)) {
        ta_grammar_symbol symbol = ta_node_symbol(&element);
        if (symbol != TA_GRAMMAR_method_definition && symbol != TA_GRAMMAR_field_definition) continue;
        ta_element_head head = ta_element(&element);
        ta_syntax_node leaf = head.key;
        if (!head.keyed || !ta_node_first(&leaf) || ta_node_symbol(&leaf) != TA_GRAMMAR_private_property_identifier) continue;
        ta_private_element declared = {ta_node_text(walk->tree, &leaf), ta_node_start(&leaf), head.is_static,
            head.auto_accessor ? TA_PRIVATE_ACCESSOR : symbol == TA_GRAMMAR_field_definition ? TA_PRIVATE_FIELD :
            head.accessor ? TA_PRIVATE_ACCESSOR : TA_PRIVATE_METHOD, head.accessor};
        place.offset = declared.at;
        if (ta_text_is(declared.name, "#constructor")) return ta_early_error(&place, "a private name cannot be #constructor");
        if (declared.kind != TA_PRIVATE_FIELD) brands[declared.is_static] = true;
        for (uint32_t k = 0; k < named; ++k)
            if (ta_equal(names[k].name, declared.name) && !(declared.accessor && names[k].accessor &&
                declared.accessor != names[k].accessor && declared.is_static == names[k].is_static))
                return ta_early_error(&place, "duplicate private name");
        names[named++] = declared;
    }
    for (unsigned placement = 2; placement-- > 0;) {
        if (!brands[placement]) continue;
        for (ta_class_field *f = plan->fields; f; f = f->next)
            if ((f->kind != TA_FIELD_INSTANCE) == (placement == 1)) ++f->index;
        ta_class_field *brand = ta_allocate(program->scratch, sizeof *brand, _Alignof(ta_class_field));
        if (!brand) return ta_limit(&place, "class brand exceeds workspace");
        *brand = (ta_class_field){.next = plan->fields, .kind = placement ? TA_FIELD_STATIC : TA_FIELD_INSTANCE, .brand = true};
        plan->fields = brand;
    }
    return true;
}

/* A field's initializer or a static block: a closure of its own, which runs with the newly constructed
 * receiver (15.7.10, 15.7.11). An anonymous class as a field's value with a computed key takes the
 * key as its name before its own static blocks run: the closure's compiler-private parameter. */
static bool ta_class_initializer(ta_closure_walk *walk, const ta_syntax_node *element, ta_class_field *field)
{
    ta_syntax_node value = *element;
    bool block = field->kind == TA_FIELD_BLOCK;
    if (!ta_node_field(&value, block ? TA_GRAMMAR_FIELD_body : TA_GRAMMAR_FIELD_value)) return true;
    uint32_t start = ta_node_start(&value);
    ta_lexical fn = {.owner = ta_owner_at(walk, ta_node_start(element)), .after = ta_node_end(element), .expression = !block,
        .method = true, .initializer = true, .static_block = block,
        .source = {.source = walk->tree->source, .body = start, .end = ta_node_end(&value), .result_type = TA_DYNAMIC,
                   .callable_kind = TA_JS_CALLABLE, .text_start = start, .text_end = ta_node_end(element)}};
    ta_syntax_node inner = value;
    while (ta_node_symbol(&inner) == TA_GRAMMAR_parenthesized_expression) {
        ta_syntax_node content = inner;
        if (!ta_node_first(&content)) break;
        while (ta_node_symbol(&content) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!ta_node_next(&content)) break;
        inner = content;
    }
    if (!block && ta_node_symbol(&inner) == TA_GRAMMAR_class_expression) {
        ta_syntax_node own = inner;
        const ta_resolved_source *resolved = walk->resolved;
        uint32_t index = ta_resolve_find((ta_resolve_table){resolved->classes, resolved->class_count, sizeof *resolved->classes},
            ta_node_start(&inner));
        if (!ta_node_field(&own, TA_GRAMMAR_FIELD_name) && index != TA_RESOLVE_NONE && resolved->classes[index].has_inferred_name &&
            resolved->classes[index].computed_name) {
            fn.named_class = ta_node_start(&inner) + 1;
            fn.source.parameter_count = 1;
            fn.source.parameters[0] = ta_text("field.key");
            fn.source.parameter_types[0] = TA_DYNAMIC;
        }
    }
    uint32_t id;
    if (!ta_add_closure(walk, &fn, &id)) return false;
    field->initializer = id;
    const ta_resolved_source *resolved = walk->resolved;
    uint32_t function = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count, sizeof *resolved->functions},
        block ? ta_node_start(element) : start);
    if (function != TA_RESOLVE_NONE) walk->closure_of[function] = id;
    return true;
}

/* An auto-accessor's getter and setter (accessor x = v, decorators proposal): closures whose bodies
 * the compiler makes, reading and writing the hidden private field its entry holds. Their text is
 * the field's, so a diagnostic points at it; each captures the storage's name, nothing else. */
static bool ta_auto_accessor(ta_closure_walk *walk, const ta_syntax_node *element, ta_class_field *field)
{
    for (uint8_t which = TA_METHOD_GET; which <= TA_METHOD_SET; which = (uint8_t)(which << 1)) {
        ta_lexical fn = {.owner = ta_owner_at(walk, ta_node_start(element)), .after = ta_node_end(element), .method = true,
            .auto_accessor = which, .source = {.source = walk->tree->source, .result_type = TA_DYNAMIC,
            .callable_kind = TA_JS_CALLABLE, .text_start = ta_node_start(element), .text_end = ta_node_end(element)}};
        if (which == TA_METHOD_SET) {
            fn.source.parameter_count = 1;
            fn.source.parameters[0] = ta_text("value");
            fn.source.parameter_types[0] = TA_DYNAMIC;
        }
        uint32_t id;
        if (!ta_add_closure(walk, &fn, &id)) return false;
        *(which == TA_METHOD_GET ? &field->getter : &field->setter) = id;
    }
    return true;
}

/* Whether a class heritage extends anything: TypeScript's class A implements I has an implements
 * clause alone, erased, and the class is no derived class. */
static bool ta_heritage_extends(const ta_syntax_node *heritage)
{
    ta_syntax_node child = *heritage;
    if (ta_node_field(&child, TA_GRAMMAR_FIELD_value)) return true;
    child = *heritage;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child))
        if (ta_node_symbol(&child) == TA_GRAMMAR_extends_clause) return true;
    return false;
}

/* A class's plan: its fields in their order with their initializers' closures, its private names,
 * and its default constructor when it has no explicit one. */
static bool ta_open_class(ta_closure_walk *walk, const ta_syntax_node *node)
{
    ta_program *program = walk->scan->program;
    ta_place place = ta_walk_place(walk, ta_node_start(node));
    if (!ta_walk_room((ta_walk_room_request){walk, &place, true})) return false;
    ta_class_plan *plan = ta_allocate(program->scratch, sizeof *plan, _Alignof(ta_class_plan));
    if (!plan) return ta_limit(&place, "class exceeds workspace");
    *plan = (ta_class_plan){.next = program->classes, .source = walk->tree->source, .start = ta_node_start(node)};
    program->classes = plan;
    walk->classes[walk->class_depth++] = (ta_class_entry){plan, ta_node_end(node)};
    ta_syntax_node body = *node;
    if (!ta_node_field(&body, TA_GRAMMAR_FIELD_body)) return ta_error(&place, "unsupported class element");
    ta_class_field **next = &plan->fields;
    uint32_t field_index[2] = {0, 0};
    bool derived = false, constructor = false;
    ta_syntax_node part = *node;
    for (bool more = ta_node_first(&part); more; more = ta_node_next(&part))
        if (ta_node_symbol(&part) == TA_GRAMMAR_class_heritage && ta_heritage_extends(&part)) derived = true;
    ta_syntax_node element = body;
    /* A class with a decorated element runs each placement's extra initializers (addInitializer)
     * before its fields: an entry of each list of its own. */
    bool decorated = false;
    for (bool more = ta_node_first(&element); more; more = ta_node_next(&element))
        decorated = decorated || ((ta_node_symbol(&element) == TA_GRAMMAR_method_definition ||
            ta_node_symbol(&element) == TA_GRAMMAR_field_definition) && ta_element(&element).decorated);
    for (uint8_t kind = TA_FIELD_INSTANCE; decorated && kind <= TA_FIELD_STATIC; ++kind) {
        ta_class_field *extra = ta_allocate(program->scratch, sizeof *extra, _Alignof(ta_class_field));
        if (!extra) return ta_limit(&place, "class exceeds workspace");
        *extra = (ta_class_field){.index = field_index[kind != TA_FIELD_INSTANCE]++, .kind = kind, .decorated = TA_FIELD_EXTRA,
            .after = ta_node_start(&body)};
        *next = extra;
        next = &extra->next;
    }
    element = body;
    for (bool more = ta_node_first(&element); more; more = ta_node_next(&element)) {
        ta_grammar_symbol symbol = ta_node_symbol(&element);
        if (symbol == TA_GRAMMAR_method_definition) {
            ta_element_head head = ta_element(&element);
            ta_literal key = ta_key_literal(walk, &head);
            place.offset = ta_node_start(&element);
            if (head.is_static && head.plain && ta_class_named_key(key, "prototype"))
                return ta_early_error(&place, "static class method cannot be named prototype");
            /* A special method named constructor (15.7.1): a generator or an async method; an accessor
             * is reported where it is lowered. */
            if (!head.is_static && !head.plain && !head.accessor && ta_class_named_key(key, "constructor"))
                return ta_early_error(&place, "a class constructor cannot be a generator or async");
            if (!head.is_static && head.plain && ta_class_named_key(key, "constructor")) {
                if (constructor) return ta_early_error(&place, "duplicate class constructor");
                constructor = true;
            }
            continue;
        }
        if (symbol != TA_GRAMMAR_field_definition && symbol != TA_GRAMMAR_class_static_block) continue;
        place.offset = ta_node_start(&element);
        ta_class_field *field = ta_allocate(program->scratch, sizeof *field, _Alignof(ta_class_field));
        if (!field) return ta_limit(&place, "class exceeds workspace");
        uint8_t kind = symbol == TA_GRAMMAR_class_static_block ? TA_FIELD_BLOCK :
            ta_element(&element).is_static ? TA_FIELD_STATIC : TA_FIELD_INSTANCE;
        *field = (ta_class_field){.index = field_index[kind != TA_FIELD_INSTANCE]++, .kind = kind, .after = ta_node_end(&element)};
        /* A decorated field's element record is the entry after its own. */
        if (kind != TA_FIELD_BLOCK && ta_element(&element).decorated) {
            field->decorated = TA_FIELD_DECORATED;
            ++field_index[kind != TA_FIELD_INSTANCE];
        }
        *next = field;
        next = &field->next;
        if (!ta_class_initializer(walk, &element, field)) return false;
        if (symbol == TA_GRAMMAR_field_definition && ta_element(&element).auto_accessor &&
            !ta_auto_accessor(walk, &element, field)) return false;
    }
    if (!ta_class_private(walk, &body, plan)) return false;
    if (constructor) return true;
    ta_lexical fn = {.owner = ta_owner_at(walk, ta_node_start(node)), .after = ta_node_end(node), .fields = plan->fields,
        .implicit_derived = derived, .source = {.source = walk->tree->source, .text_start = ta_node_start(node),
        .text_end = ta_node_end(node), .result_type = TA_DYNAMIC, .callable_kind = derived ? TA_JS_DERIVED : TA_JS_CLASS,
        .inferred_name = ta_class_name(walk, node)}};
    return ta_add_closure(walk, &fn, &plan->default_constructor);
}

/* The class whose body holds a method that is its direct element. */
static ta_class_plan *ta_element_class(const ta_closure_walk *walk, const ta_syntax_node *method)
{
    ta_syntax_node parent = *method;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) ||
        ta_node_symbol(&parent) != TA_GRAMMAR_class_body || walk->class_depth == 0) return NULL;
    return walk->classes[walk->class_depth - 1].plan;
}

/* Whether the function's node has a child spelled so before its parameters (async, *), in a method's
 * head too. */
static bool ta_function_has(const ta_syntax_node *node, ta_grammar_symbol wanted)
{
    ta_syntax_node child = *node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == wanted) return true;
        if (symbol == TA_GRAMMAR_formal_parameters) return false;
        if (symbol == TA_GRAMMAR_method_head) {
            ta_syntax_node part = child;
            for (bool inner = ta_node_first(&part); inner; inner = ta_node_next(&part))
                if (ta_node_symbol(&part) == wanted) return true;
        }
    }
    return false;
}

/* A function the walk enters: a definition of the program's, a closure a class made for it, or a
 * closure of its own, read from its node. */
static bool ta_enter_function(ta_closure_walk *walk, const ta_syntax_node *node, uint32_t function)
{
    ta_source_scan *scan = walk->scan;
    ta_program *program = scan->program;
    const ta_resolved_function found = walk->resolved->functions[function];
    ta_place place = ta_walk_place(walk, found.start);
    if (!ta_walk_room((ta_walk_room_request){walk, &place, false})) return false;
    ta_scope_entry entry = {.function = function, .end = found.end,
        .parameters = found.form == TA_FORM_METHOD ? found.parameters : 0};
    if (walk->closure_of[function]) {
        entry.closure = program->closures[walk->closure_of[function] - 1];
        entry.owner = TA_OWNER_CLOSURE | (walk->closure_of[function] - 1);
        walk->scopes[walk->depth++] = entry;
        /* A field's value that is itself a function is one node: its initializer, entered above, makes
         * the function's closure. */
        if (found.form == TA_FORM_NONE) return true;
        if (!ta_walk_room((ta_walk_room_request){walk, &place, false})) return false;
        entry = (ta_scope_entry){.function = function, .end = found.end};
    }
    if (found.parent == TA_RESOLVE_NONE && found.form == TA_FORM_DECLARATION && walk->owner == TA_OWNER_MODULE) {
        for (uint32_t index = 0; index < program->function_count; ++index) {
            ta_function *definition = &program->functions[index];
            if (definition->source != walk->tree->source || definition->text_start != found.start || definition->script) continue;
            entry.definition = definition;
            entry.owner = index;
            walk->scopes[walk->depth++] = entry;
            return true;
        }
    }
    ta_lexical fn = {.owner = ta_owner_at(walk, found.start), .site = found.start + 1, .arrow = found.form == TA_FORM_ARROW,
        .method = found.form == TA_FORM_METHOD, .declaration = found.form == TA_FORM_DECLARATION};
    fn.source.callable_kind = fn.arrow || fn.method ? TA_JS_CALLABLE : TA_JS_CONSTRUCTOR;
    fn.source.text_start = found.start;
    fn.source.text_end = found.end;
    fn.source.inferred_name = ta_inferred(walk, node, found);
    fn.source.async = ta_function_has(node, TA_GRAMMAR_kw_async);
    fn.source.generator = !fn.arrow && ta_function_has(node, TA_GRAMMAR_TOKEN_ASTERISK);
    fn.source.async_generator = fn.source.async && fn.source.generator;
    fn.source.generator |= fn.source.async;
    ta_class_plan *plan = NULL;
    if (fn.method) {
        fn.site = found.parameters + 1;
        /* Its source text is the MethodDefinition's (15.4): from its first token, after the comments
         * before it and a class element's static. */
        ta_syntax_node part = *node;
        for (bool more = ta_node_first(&part); more; more = ta_node_next(&part)) {
            ta_grammar_symbol symbol = ta_node_symbol(&part);
            if (symbol == TA_GRAMMAR_kw_static || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment ||
                symbol == TA_GRAMMAR_Space) continue;
            /* The head holds the comments after static: its first token. */
            if (symbol == TA_GRAMMAR_method_head && ta_node_first(&part)) {
                do symbol = ta_node_symbol(&part);
                while ((symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment || symbol == TA_GRAMMAR_Space) &&
                       ta_node_next(&part));
            }
            fn.source.text_start = ta_node_start(&part);
            break;
        }
        ta_element_head head = ta_element(node);
        plan = !head.is_static && head.plain && ta_class_named_key(ta_key_literal(walk, &head), "constructor") ?
            ta_element_class(walk, node) : NULL;
        if (plan) {
            const ta_class_entry *owner_class = &walk->classes[walk->class_depth - 1];
            bool derived = false;
            ta_syntax_node class_node;
            if (ta_node_at(walk->tree->syntax, (ta_node_sought){plan->start, TA_GRAMMAR_class_declaration, node}, &class_node) ||
                ta_node_at(walk->tree->syntax, (ta_node_sought){plan->start, TA_GRAMMAR_class_expression, node}, &class_node) ||
                ta_node_at(walk->tree->syntax, (ta_node_sought){plan->start, TA_GRAMMAR_abstract_class_declaration, node}, &class_node)) {
                ta_syntax_node heritage = class_node;
                for (bool more = ta_node_first(&heritage); more; more = ta_node_next(&heritage))
                    if (ta_node_symbol(&heritage) == TA_GRAMMAR_class_heritage && ta_heritage_extends(&heritage)) derived = true;
                fn.source.inferred_name = ta_class_name(walk, &class_node);
            }
            fn.source.callable_kind = derived ? TA_JS_DERIVED : TA_JS_CLASS;
            fn.source.text_start = plan->start;
            fn.source.text_end = owner_class->end;
            fn.fields = plan->fields;
        }
    } else if (found.form != TA_FORM_ARROW) {
        ta_syntax_node name = *node;
        if (ta_node_field(&name, TA_GRAMMAR_FIELD_name)) fn.source.name = ta_node_text(walk->tree, &name);
    }
    if (!ta_closure_signature(&(ta_signature_request){.compilation = scan->compilation, .tree = walk->tree, .node = node,
        .owner = program->closure_count + 1, .function = TA_RESOLVE_NONE, .closure = true}, &fn)) return false;
    uint32_t id;
    if (!ta_add_closure(walk, &fn, &id)) return false;
    if (plan) plan->constructor = id;
    entry.closure = program->closures[id - 1];
    entry.owner = TA_OWNER_CLOSURE | (id - 1);
    entry.arrow = fn.arrow;
    /* A function lifted to a definition (ta_module_lifted) as well: what its code names is both's. */
    if (fn.declaration || found.form == TA_FORM_FUNCTION)
        for (uint32_t index = 0; index < program->function_count; ++index)
            if (program->functions[index].rebound && program->functions[index].source == walk->tree->source &&
                program->functions[index].text_start == found.start) entry.definition = &program->functions[index];
    walk->scopes[walk->depth++] = entry;
    return true;
}

/* A use of the frame (new.target, super, this) or of arguments in the function at the top of the
 * walk: an arrow's are its parent's, up to the first function that is not an arrow. */
static void ta_frame_use(ta_closure_walk *walk, uint32_t offset, unsigned use)
{
    for (uint32_t at = ta_innermost(walk, offset); at > 0; --at) {
        ta_scope_entry *entry = &walk->scopes[at - 1];
        if (entry->closure) entry->closure->frame_uses |= (uint8_t)use;
        if (!entry->arrow) return;
    }
}

static void ta_names_this(ta_closure_walk *walk, uint32_t offset)
{
    uint32_t at = ta_innermost(walk, offset);
    for (; at > 0 && walk->scopes[at - 1].arrow; --at) walk->scopes[at - 1].closure->names_this = true;
    /* A direct eval's code reads its caller's this, through a cell when its caller passes one. */
    if (at > 0 && walk->scopes[at - 1].closure && walk->scopes[at - 1].closure->eval_frame)
        walk->scopes[at - 1].closure->names_this = true;
}

/* A function that names arguments makes its arguments object (10.2.11 step 22): its own code or its
 * arrows' names it; an arrow that does reads it through a cell it captures. A module's code, a script's, a
 * field's initializer and a static block make none. */
static void ta_names_arguments(ta_closure_walk *walk, uint32_t offset)
{
    const ta_wrapped_function *wrapped = &walk->scan->compilation->wrapped;
    for (uint32_t at = ta_innermost(walk, offset); at > 0; --at) {
        ta_scope_entry *entry = &walk->scopes[at - 1];
        /* Eval code is global code: arguments there, or in its arrows, is a global name (19.2.1.1);
         * a direct eval's is its caller's arguments object, reached as an arrow reaches its
         * function's (eval_frame); a field initializer's caller has none, and its capture is an
         * early error (ta_tree_capture). */
        if (wrapped->eval && walk->tree->source == 0 && entry->closure && !entry->arrow &&
            entry->closure->source.text_start == wrapped->function_start) {
            if (wrapped->direct && (wrapped->frame_records[TA_EVAL_FRAME_ARGUMENTS] || wrapped->frame_records[TA_EVAL_FRAME_INITIALIZER]))
                entry->closure->arrow_arguments = true;
            return;
        }
        if (entry->arrow) {
            entry->closure->arrow_arguments = true;
            continue;
        }
        if (entry->definition) entry->definition->names_arguments = true;
        if (entry->closure && !entry->closure->initializer && !entry->closure->static_block)
            entry->closure->source.names_arguments = true;
        return;
    }
}

/* The function around offset that is not an arrow, whose frame a direct eval there reaches: its
 * closure, or NULL for a definition or none; found reports whether it makes an arguments object (not
 * a field's initializer or a static block). */
static const ta_lexical *ta_eval_function(const ta_closure_walk *walk, uint32_t offset, bool *found)
{
    *found = false;
    for (uint32_t at = ta_innermost(walk, offset); at > 0; --at) {
        const ta_scope_entry *entry = &walk->scopes[at - 1];
        if (entry->arrow) continue;
        *found = entry->definition || (entry->closure && !entry->closure->initializer && !entry->closure->static_block);
        return entry->closure;
    }
    return NULL;
}

/* The arguments a call supplies: a spread supplies any number, the frame is the widest. */
static void ta_supplied(ta_compilation *compilation, const ta_syntax_node *arguments)
{
    uint32_t count = 0;
    ta_syntax_node child = *arguments;
    for (bool more = ta_node_first(&child); more && count < TA_SOURCE_PARAMETERS; more = ta_node_next(&child)) {
        ta_grammar_symbol kind = ta_node_symbol(&child);
        if (kind == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || kind == TA_GRAMMAR_TOKEN_COMMA ||
            kind == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS) continue;
        count = kind == TA_GRAMMAR_spread_element ? TA_SPREAD_WIDTH : count + 1;
    }
    if (count > compilation->supplied_arguments) compilation->supplied_arguments = count;
}


/* The names of hidden module bindings, which no identifier spells: a tagged template's site's
 * (ta_template_site) and a module's import.meta object's (ta_import_meta). */
const ta_bytes ta_template_site_name = {(const uint8_t *)"#template", 9};
const ta_bytes ta_import_meta_name = {(const uint8_t *)"#import.meta", 12};

/* A hidden module binding of the source, named name, for the node: it starts undefined, and the
 * lowering finds it by its source, its name and the node's start. */
static bool ta_hidden_binding(ta_closure_walk *walk, ta_bytes name, const ta_syntax_node *node)
{
    ta_program *program = walk->scan->program;
    ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
    if (!binding) {
        ta_place place = ta_walk_place(walk, ta_node_start(node));
        return ta_limit(&place, "hidden module bindings exceed workspace");
    }
    *binding = (ta_module_binding){.name = name, .writable = true, .hoisted = true, .source = walk->tree->source,
        .index = program->binding_count++, .type = TA_DYNAMIC, .bits = ta_tag_prefix(TA_VOID), .begin = ta_node_start(node),
        .end = ta_node_end(node)};
    ta_append_binding(program, binding);
    return true;
}

/* Whether a chain calls eval by its bare name first, eval(...) or (eval)(...), as a direct eval does
 * (ta_tree_direct_eval): its head the name, through parentheses, and its first tail the arguments. */
static bool ta_eval_called(const ta_source_tree *tree, const ta_syntax_node *chain)
{
    ta_syntax_node head = *chain;
    if (!ta_node_field(&head, TA_GRAMMAR_FIELD_head)) return false;
    ta_syntax_node name = ta_unparenthesized(&head), tail = head;
    if (ta_node_symbol(&name) != TA_GRAMMAR_identifier || !ta_text_is(ta_node_text(tree, &name), "eval")) return false;
    do {
        if (!ta_node_next(&tail)) return false;
    } while (ta_trivia_symbol(ta_node_symbol(&tail)));
    ta_syntax_node first = tail;
    return ta_node_symbol(&tail) == TA_GRAMMAR_call_tail && ta_node_first(&first) &&
        ta_node_symbol(&first) == TA_GRAMMAR_arguments;
}

/* A tagged template (13.2.8.3, GetTemplateObject): its site's template object is made once and kept
 * in a hidden binding of its own; the call supplies the object and each substitution, and making the
 * object calls Object.defineProperty with three. */
static bool ta_template_site(ta_closure_walk *walk, const ta_syntax_node *node)
{
    ta_program *program = walk->scan->program;
    ta_compilation *compilation = walk->scan->compilation;
    uint32_t count = 1;
    ta_syntax_node child = *node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child))
        if (ta_node_symbol(&child) == TA_GRAMMAR_template_substitution) ++count;
    if (count > TA_SOURCE_PARAMETERS) count = TA_SOURCE_PARAMETERS;
    if (count > compilation->supplied_arguments) compilation->supplied_arguments = count;
    if (program->scan_arity < 3) program->scan_arity = 3;
    if (program->linked) return true;
    return ta_hidden_binding(walk, ta_template_site_name, node);
}

/* A module's import.meta (13.3.12.1): one object per module, made at its first evaluation and kept
 * in a hidden binding, the source's first import.meta its node; Object.create(null) makes it. */
static bool ta_import_meta(ta_closure_walk *walk, const ta_syntax_node *node)
{
    ta_program *program = walk->scan->program;
    if (walk->owner != TA_OWNER_MODULE || ta_own_binding(program, walk->tree->source, ta_import_meta_name)) return true;
    if (program->scan_arity < 2) program->scan_arity = 2;
    return ta_hidden_binding(walk, ta_import_meta_name, node);
}

/* The lexical type scope a declaration belongs to: its nearest statement block or switch body, or
 * the whole source for a program declaration. */
static void ta_declared_type_scope(const ta_syntax_node *declaration, uint32_t *begin, uint32_t *end)
{
    ta_syntax_node scope = *declaration;
    *begin = 0;
    *end = 0;
    while (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&scope.storage)) {
        ta_grammar_symbol symbol = ta_node_symbol(&scope);
        if (symbol == TA_GRAMMAR_program) return;
        if (symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_switch_body) {
            *begin = ta_node_start(&scope);
            *end = ta_node_end(&scope);
            return;
        }
    }
}

static bool ta_declared_type(ta_closure_walk *walk, const ta_syntax_node *node)
{
    ta_syntax_node name = *node;
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return true;
    ta_compilation *compilation = walk->scan->compilation;
    ta_ts_declaration *declared = ta_allocate(&compilation->arena, sizeof *declared, _Alignof(ta_ts_declaration));
    ta_place place = ta_walk_place(walk, ta_node_start(node));
    if (!declared) return ta_limit(&place, "type names exceed workspace");
    ta_ts_summary made = {0};
    ta_ts_summary *summary = NULL;
    if (!ta_hint_type_summary(&(ta_hint_summary_request){walk->tree, &node->storage, &compilation->arena}, &made))
        return ta_limit(&place, "type summaries exceed workspace");
    if (made.kind != TA_TS_SUMMARY_NONE) {
        ta_ts_summary *stored = ta_allocate(&compilation->arena, sizeof *stored, _Alignof(ta_ts_summary));
        if (!stored) return ta_limit(&place, "type summaries exceed workspace");
        *stored = made;
        summary = stored;
    }
    uint32_t scope_begin = 0, scope_end = 0;
    ta_declared_type_scope(node, &scope_begin, &scope_end);
    *declared = (ta_ts_declaration){.next = walk->tree->facts->type_names, .name = ta_node_text(walk->tree, &name),
        .scope_begin = scope_begin, .scope_end = scope_end, .source = walk->tree->source, .summary = summary,
        .kind = TA_TYPE_NAME_DECLARATION};
    walk->tree->facts->type_names = declared;
    return true;
}

/* What a node tells the walk: a function or a class it enters, or a use of the frame. */
static bool ta_visit(ta_closure_walk *walk, const ta_syntax_node *node, uint32_t *next_function)
{
    uint32_t start = ta_node_start(node);
    ta_grammar_symbol symbol = ta_node_symbol(node);
    const ta_resolved_source *resolved = walk->resolved;
    while (walk->depth > 0 && walk->scopes[walk->depth - 1].end <= start) --walk->depth;
    while (walk->class_depth > 0 && walk->classes[walk->class_depth - 1].end <= start) --walk->class_depth;
    /* The resolve pass's functions in document order: one the walk passed without its node is left.
     * A field's initializer starts where its value does, a function there too: both are entered. */
    while (*next_function < resolved->function_count && resolved->functions[*next_function].start < start) ++*next_function;
    while (*next_function < resolved->function_count && resolved->functions[*next_function].start == start &&
           resolved->functions[*next_function].symbol == symbol)
        if (!ta_enter_function(walk, node, (*next_function)++)) return false;
    /* new import(x) and new import(x).y: an ImportCall is a CallExpression, never the MemberExpression
     * new takes (ECMA-262 13.3), so either is a SyntaxError. */
    if (symbol == TA_GRAMMAR_new_expression) {
        ta_syntax_node constructor = *node;
        if (ta_node_field(&constructor, TA_GRAMMAR_FIELD_constructor)) {
            ta_syntax_node head = constructor;
            if (ta_node_symbol(&constructor) == TA_GRAMMAR_member_or_call && !ta_node_field(&head, TA_GRAMMAR_FIELD_head))
                head = constructor;
            if (ta_node_symbol(&head) == TA_GRAMMAR_import_expression) {
                ta_place place = ta_walk_place(walk, ta_node_start(&head));
                return ta_early_error(&place, "new cannot take an import() call");
            }
        }
    }
    if (symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression ||
        symbol == TA_GRAMMAR_abstract_class_declaration) {
        if (!ta_open_class(walk, node)) return false;
    }
    if (symbol == TA_GRAMMAR_meta_property) {
        ta_syntax_node first = *node;
        if (ta_node_first(&first) && ta_node_symbol(&first) == TA_GRAMMAR_kw_new) ta_frame_use(walk, start, TA_FRAME_TARGET);
        else if (walk->first && ta_node_symbol(&first) == TA_GRAMMAR_kw_import && !ta_import_meta(walk, node)) return false;
    } else if (symbol == TA_GRAMMAR_kw_super) {
        ta_syntax_node tail = *node, first;
        unsigned use = TA_FRAME_SUPER_PROPERTY;
        if (ta_node_next(&tail) && (first = tail, ta_node_first(&first)) && ta_node_symbol(&first) == TA_GRAMMAR_arguments)
            use = TA_FRAME_SUPER_CALL;
        ta_frame_use(walk, start, use);
    } else if (symbol == TA_GRAMMAR_kw_this ||
               (symbol == TA_GRAMMAR_identifier && ta_text_is(ta_node_text(walk->tree, node), "eval"))) {
        /* A direct eval's code may read this, and its function's arguments: an arrow around eval keeps
         * them as an arrow naming them does. */
        ta_names_this(walk, start);
        bool found = false;
        const ta_lexical *function = symbol == TA_GRAMMAR_identifier ? ta_eval_function(walk, start, &found) : NULL;
        /* What a direct eval there may name of its frame: arguments and new.target where the function
         * makes them, and super where it has it (a method's home, a field initializer's and a static
         * block's too, a derived constructor's super()). */
        unsigned uses = found ? TA_FRAME_TARGET : 0;
        if (found) ta_names_arguments(walk, start);
        if (function && function->method) uses |= TA_FRAME_SUPER_PROPERTY;
        if (found && function && function->source.callable_kind == TA_JS_DERIVED) uses |= TA_FRAME_SUPER_CALL;
        /* Eval code's own direct eval: the super its caller passed it (eval("eval('super()')")). */
        if (symbol == TA_GRAMMAR_identifier && function && function->eval_frame) {
            const uint32_t *records = walk->scan->compilation->wrapped.frame_records;
            if (records[TA_EVAL_FRAME_SUPER_HOME] != 0) uses |= TA_FRAME_SUPER_PROPERTY;
            if (records[TA_EVAL_FRAME_SUPER_CALLEE] != 0) uses |= TA_FRAME_SUPER_CALL;
        }
        if (symbol == TA_GRAMMAR_identifier && uses != 0) ta_frame_use(walk, start, uses);
    } else if (symbol == TA_GRAMMAR_identifier && ta_text_is(ta_node_text(walk->tree, node), "arguments") &&
               ta_field(node->syntax, (const tinyparse_tree_cursor *)&node->storage) != TA_GRAMMAR_FIELD_label) {
        ta_names_arguments(walk, start);
    }
    if (!walk->first) return true;
    if (symbol == TA_GRAMMAR_arguments) ta_supplied(walk->scan->compilation, node);
    else if (symbol == TA_GRAMMAR_template_string &&
             ta_field(node->syntax, (const tinyparse_tree_cursor *)&node->storage) == TA_GRAMMAR_FIELD_template) {
        if (!ta_template_site(walk, node)) return false;
    }
    else if (symbol == TA_GRAMMAR_import_expression) {
        /* import() settles through a promise: the source links the promise driver. */
        if (!walk->tree->facts->promise) walk->tree->facts->promise = start + 1;
        return ta_read_dynamic_import(&(ta_module_reader){walk->scan->compilation, walk->tree, walk->scan->program, start}, node);
    }
    else if (symbol == TA_GRAMMAR_member_or_call && ta_eval_called(walk->tree, node))
        return ta_read_direct_eval(&(ta_module_reader){walk->scan->compilation, walk->tree, walk->scan->program, start}, node);
    else if (symbol == TA_GRAMMAR_decorator)
        return ta_decorator_helper(&(ta_module_reader){walk->scan->compilation, walk->tree, walk->scan->program, start});
    else if (symbol == TA_GRAMMAR_kw_await && ta_innermost(walk, start) == 0 && walk->owner == TA_OWNER_MODULE)
        walk->scan->program->plans[walk->tree->source].awaits = true;
    else if (symbol == TA_GRAMMAR_type_alias_declaration || symbol == TA_GRAMMAR_interface_declaration)
        return ta_declared_type(walk, node);
    return true;
}

/* The closure walk of the source for the scan's owner at that index: the first one notes the facts. */
static bool ta_walk_closures(const ta_source_tree *tree, ta_source_scan *scan, uint32_t owner_index)
{
    ta_program *program = scan->program;
    uint32_t owner = scan->owners[owner_index];
    bool first = owner_index == 0;
    const ta_resolved_source *resolved = &tree->facts->tree_facts->resolved;
    ta_closure_walk *walk = ta_allocate(program->scratch, sizeof *walk, _Alignof(ta_closure_walk));
    uint32_t *closure_of = ta_allocate(program->scratch, (size_t)resolved->function_count * sizeof(uint32_t) + 1, _Alignof(uint32_t));
    if (!walk || !closure_of) {
        ta_place place = ta_tree_place(scan->compilation, tree, 0);
        return ta_limit(&place, "functions exceed compilation workspace");
    }
    ta_zero(closure_of, (size_t)resolved->function_count * sizeof(uint32_t));
    /* Field by field: the walk's tables are large, and a compound literal could be built on the stack. */
    ta_zero(walk, sizeof *walk);
    walk->scan = scan;
    walk->tree = tree;
    walk->resolved = resolved;
    walk->owner = owner;
    walk->closure_of = closure_of;
    walk->first = first;
    ta_syntax_node root = ta_root(tree);
    ta_node_walk nodes;
    uint32_t next_function = 0;
    ta_walk_begin(&nodes, &root);
    while (ta_walk_next(&nodes, false))
        if (!ta_trivia_symbol(ta_node_symbol(&nodes.node)) && !ta_visit(walk, &nodes.node, &next_function)) return false;
    return true;
}

/* Reads a source while its tree is alive: a module's statements, then for every source its closures,
 * its classes and what it names. */
static bool ta_read_source(const ta_source_tree *tree, ta_source_scan *scan)
{
    ta_program *program = scan->program;
    tree->facts->closure_first = program->closure_count;
    for (uint32_t k = 0; k < scan->owner_count; ++k)
        if (!ta_walk_closures(tree, scan, k)) return false;
    tree->facts->closure_last = program->closure_count;
    return ta_read_leaves(tree, scan);
}

static bool ta_read_module(const ta_source_tree *tree, void *context)
{
    ta_source_scan *scan = context;
    /* Code compiled at run time (eval, Function: its source 0) is no module, though it is read as one. */
    const ta_wrapped_function *wrapped = &scan->compilation->wrapped;
    scan->module = !(scan->index == 0 && (wrapped->eval || wrapped->body_close != 0));
    return ta_module_statements(tree, scan) && ta_read_source(tree, scan);
}

static bool ta_read_script(const ta_source_tree *tree, void *context)
{
    return ta_read_source(tree, context);
}

/* A module to inventory: the compilation and program it is read into, the scanner that parses it,
 * and its source's index. */
typedef struct {
    ta_compilation *compilation;
    ta_program *program;
    ta_tinyscript_compiler *scanner;
    uint32_t index;
} ta_module_inventory;

static bool ta_inventory_module(const ta_module_inventory *module)
{
    ta_source_scan scan = {module->compilation, module->program, module->index, {TA_OWNER_MODULE, 0}, 1, 0, false};
    return ta_scan(module->scanner, (ta_scan_request){module->compilation, module->program->sources[module->index], module->index,
        ta_read_module, &scan});
}

/* ---- Library bodies ---- */

/* Detects whether a program reaches Promise, async or requestAsync so module start drains jobs. */
static bool ta_link_promise(ta_compilation *compilation, ta_program *program, ta_tinyscript_compiler *scanner)
{
    (void)scanner;
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        if (!program->wanted[index]) continue;
        const ta_source_facts *source = program->sources[index];
        uint32_t cause = source->promise ? source->promise :
            compilation->sources[index].text.data != ta_host_source ? source->request_async : 0;
        if (cause) {
            program->uses_promise = true;
            break;
        }
    }
    return true;
}

/* The modules from the base's index on (index is a position in program->modules): each read, then
 * the namespace modules' texts written, once every other module is read, and those read. */
/* A module read, or, when it has an early error, the error kept on its plan (early) and the reading
 * gone on: once every module is read, it is the program's SyntaxError if the start links the module,
 * else the rejection of the import()s that reach it (ta_settle_early_errors). */
static bool ta_inventory_kept(const ta_module_inventory *module)
{
    if (ta_inventory_module(module)) return true;
    ta_compilation *compilation = module->compilation;
    ta_module_plan *plan = &module->program->plans[module->index];
    bool unloaded = plan->unloaded != TA_TINYSCRIPT_OK && compilation->status == plan->unloaded;
    if ((compilation->status != TA_TINYSCRIPT_INVALID && !unloaded) || !module->program->dynamic_imports) return false;
    plan->early = *compilation->diagnostic;
    plan->has_early = true;
    compilation->status = TA_TINYSCRIPT_OK;
    *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
    return true;
}

static bool ta_settle_early_errors(ta_compilation *compilation, ta_program *program)
{
    for (uint32_t offset = 0; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        ta_module_plan *plan = &program->plans[index];
        if (!plan->has_early) continue;
        if (ta_statically_reached(program, compilation->request, index)) {
            ta_fail(compilation, plan->unloaded != TA_TINYSCRIPT_OK ? plan->unloaded : TA_TINYSCRIPT_INVALID, plan->early);
            return false;
        }
        if (!plan->link_error) plan->link_error = plan->early.message;
    }
    return true;
}

static bool ta_inventory_modules(const ta_module_inventory *base)
{
    ta_program *program = base->program;
    for (uint32_t offset = base->index; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (!program->namespace_target[index] && !ta_inventory_kept(&(ta_module_inventory){base->compilation, program, base->scanner, index}))
            return false;
        /* Once the last is read, what a computed import() can name beyond it is read too. */
        if (offset + 1 == program->module_count) ta_computed_import_candidates(base->compilation, program);
    }
    if (!ta_computed_import_targets(base->compilation, program)) return false;
    for (uint32_t offset = base->index; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (program->namespace_target[index] && !ta_namespace_text(base->compilation, program, index)) return false;
    }
    for (uint32_t offset = base->index; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (program->namespace_target[index] && !ta_inventory_kept(&(ta_module_inventory){base->compilation, program, base->scanner, index}))
            return false;
    }
    return true;
}

/* With a top-level await the start runs its modules over several jobs, and a job an import()
 * queues may run between two of them: its module must be one the start leaves to the import()'s
 * evaluator, or one evaluated before the module whose code makes the import() begins, which the
 * start, evaluating its modules in order (ta_compile_initializers), has finished by then. Any other
 * import() is refused, a computed one too, since it may name any module. */
static bool ta_settled_imports(ta_compilation *compilation, ta_program *program, const bool *started)
{
    uint32_t sources = compilation->source_count, root = compilation->request->entry_source;
    uint32_t *order = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *order, _Alignof(uint32_t));
    uint32_t *order_work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *order_work, _Alignof(uint32_t));
    bool *visited = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    struct ta_visit { uint32_t source; const ta_dependency *next; } *stack =
        ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *stack, _Alignof(struct ta_visit));
    ta_place place = {compilation, program->sources[root], root, 0};
    if (!order || !order_work || !visited || !stack) return ta_limit(&place, "imports exceed compilation workspace");
    ta_zero(visited, sources);
    /* Each module's place in the start's order, as ta_compile_initializers visits them. */
    uint32_t depth = 1, finished = 0;
    stack[0] = (struct ta_visit){root, program->plans[root].dependency};
    visited[root] = true;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) { visited[target] = true; stack[depth++] = (struct ta_visit){target, program->plans[target].dependency}; }
            continue;
        }
        order[top->source] = finished++;
        --depth;
    }
    for (const ta_dynamic_import *entry = program->dynamic_imports; entry; entry = entry->next) {
        if (entry->namespace == TA_IMPORT_MISSING || entry->namespace == TA_IMPORT_SOURCE || entry->deferred) continue;
        place = (ta_place){compilation, program->sources[entry->source], entry->source, entry->offset};
        if (entry->namespace == TA_IMPORT_COMPUTED)
            return ta_error(&place, "an import() of a computed specifier in a program with top-level await is not supported");
        /* The module and what it imports: each the start evaluates must be finished by then. */
        ta_zero(visited, sources);
        uint32_t pending = 0;
        order_work[pending++] = entry->namespace;
        visited[entry->namespace] = true;
        while (pending) {
            uint32_t module = order_work[--pending];
            /* An eager one's evaluation is one promise, which the import() shares (ta_plan_async_start). */
            if (started[module] && !program->plans[module].eager && (!started[entry->source] || order[module] >= order[entry->source]))
                return ta_error(&place, "import() of a module the top-level await's start may not have evaluated yet is not supported");
            for (const ta_dependency *d = program->plans[module].dependency; d; d = d->next)
                if (!visited[d->source]) { visited[d->source] = true; order_work[pending++] = d->source; }
        }
    }
    return true;
}

/* Whether an evaluator calls the dependency's: a module it evaluates, not one the start does. */
static bool ta_evaluator_edge(const ta_program *program, uint32_t source)
{
    return program->plans[source].evaluator && program->plans[source].evaluated;
}

/* A deferred namespace is read synchronously, once the modules with a top-level await its graph
 * reaches are evaluated (import defer and import.defer() evaluate them first, and the namespace's
 * ready function refuses a read before then): each module of that graph whose evaluator is async
 * only because of them gets a synchronous evaluator too, which skips them, and its steps move to a
 * function of their own, which both evaluators call and which makes its closures. */
static bool ta_deferred_evaluators(ta_compilation *compilation, ta_program *program)
{
    uint32_t sources = compilation->source_count, *work = NULL;
    bool *seen = NULL;
    for (uint32_t s = 0; s < sources; ++s) {
        uint32_t deferred = program->plans[s].deferred;
        uint32_t namespace = deferred && program->namespace_module ? program->namespace_module[deferred - 1] : 0;
        if (!namespace || !ta_evaluator_edge(program, namespace - 1)) continue;
        ta_place place = {compilation, program->sources[deferred - 1], deferred - 1, 0};
        if (!work && (!(work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *work, _Alignof(uint32_t))) ||
            !(seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool)))))
            return ta_limit(&place, "imports exceed compilation workspace");
        ta_zero(seen, sources);
        uint32_t pending = 0;
        work[pending++] = namespace - 1;
        seen[namespace - 1] = true;
        while (pending) {
            uint32_t source = work[--pending];
            ta_module_plan *plan = &program->plans[source];
            if (plan->awaits || plan->eager || !program->functions[plan->evaluator - 1].async) continue;
            if (plan->synchronous) continue;
            if (!ta_reserve_functions(program, program->function_count + 2)) return ta_limit(&place, "functions exceed compilation workspace");
            uint32_t end = (uint32_t)compilation->sources[source].text.length;
            for (uint32_t i = 0; i < 2; ++i)
                program->functions[program->function_count++] = (ta_function){.source = source, .name = ta_text("import"),
                    .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_MODULE, .callable_kind = TA_JS_CALLABLE,
                    .end = end, .text_end = end};
            plan->synchronous = program->function_count - 1;
            plan->steps = program->function_count;
            for (const ta_dependency *d = plan->dependency; d; d = d->next)
                if (ta_evaluator_edge(program, d->source) && !seen[d->source]) { seen[d->source] = true; work[pending++] = d->source; }
        }
    }
    return true;
}

/* A module an async evaluator evaluates, which the start does not. */
static bool ta_async_node(const ta_program *program, uint32_t source)
{
    const ta_module_plan *plan = &program->plans[source];
    return ta_evaluator_edge(program, source) && !plan->eager && program->functions[plan->evaluator - 1].async;
}

/* The import cycles among async evaluators (Tarjan's strongly connected components over their
 * edges): each member's async_cycle names one member, whose evaluator's function object records the
 * member the cycle is entered at, its [[CycleRoot]] (asyncEvaluate). An edge inside the cycle back
 * to a module still evaluating finds it marked and is not waited for; an importer outside the cycle
 * waits for its root, whose evaluation ends the cycle's (InnerModuleEvaluation). */
static bool ta_async_cycles(ta_compilation *compilation, ta_program *program)
{
    uint32_t sources = compilation->source_count;
    struct ta_visit { uint32_t source; const ta_dependency *next; } *stack =
        ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *stack, _Alignof(struct ta_visit));
    uint32_t *index = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *index, _Alignof(uint32_t));
    uint32_t *low = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *low, _Alignof(uint32_t));
    uint32_t *path = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *path, _Alignof(uint32_t));
    uint8_t *state = ta_allocate(program->scratch, (size_t)sources + 1, 1); /* 1 on the path, 2 done. */
    ta_place place = {compilation, program->sources[compilation->request->entry_source], compilation->request->entry_source, 0};
    if (!stack || !index || !low || !path || !state) return ta_limit(&place, "imports exceed compilation workspace");
    ta_zero(state, sources);
    uint32_t counter = 0;
    for (uint32_t s = 0; s < sources; ++s) {
        if (state[s] || !ta_async_node(program, s)) continue;
        uint32_t depth = 1, height = 0;
        stack[0] = (struct ta_visit){s, program->plans[s].dependency};
        state[s] = 1;
        index[s] = low[s] = counter++;
        path[height++] = s;
        while (depth) {
            struct ta_visit *top = &stack[depth - 1];
            if (top->next) {
                uint32_t target = top->next->source;
                top->next = top->next->next;
                if (!ta_async_node(program, target)) continue;
                if (state[target] == 0) {
                    state[target] = 1;
                    index[target] = low[target] = counter++;
                    path[height++] = target;
                    stack[depth++] = (struct ta_visit){target, program->plans[target].dependency};
                } else if (state[target] == 1 && index[target] < low[top->source]) low[top->source] = index[target];
                continue;
            }
            uint32_t source = top->source;
            if (low[source] == index[source]) {
                bool cycle = path[height - 1] != source;
                uint32_t member;
                do {
                    member = path[--height];
                    state[member] = 2;
                    if (cycle) program->plans[member].async_cycle = source + 1;
                } while (member != source);
            }
            if (--depth && low[source] < low[stack[depth - 1].source]) low[stack[depth - 1].source] = low[source];
        }
    }
    return true;
}

/* An evaluator whose graph reaches a module with a top-level await is an async function: its
 * module's steps await, and so does its call of each such dependency's evaluator, through the
 * import helper's asyncEvaluate, which evaluates once and hands every caller the same promise. */
static bool ta_async_evaluators(ta_compilation *compilation, ta_program *program)
{
    uint32_t sources = compilation->source_count;
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t s = 0; s < sources; ++s) {
            const ta_module_plan *plan = &program->plans[s];
            if (!ta_evaluator_edge(program, s) || program->functions[plan->evaluator - 1].async) continue;
            bool awaits = plan->awaits;
            /* An eager one (ta_plan_async_start) has settled before anything but the start can call this. */
            for (const ta_dependency *d = plan->dependency; d && !awaits; d = d->next)
                awaits = ta_evaluator_edge(program, d->source) && !program->plans[d->source].eager &&
                    program->functions[program->plans[d->source].evaluator - 1].async;
            if (!awaits) continue;
            ta_function *fn = &program->functions[plan->evaluator - 1];
            fn->async = fn->generator = changed = true;
        }
    }
    if (!ta_deferred_evaluators(compilation, program)) return false;
    return ta_async_cycles(compilation, program);
}

/* What import() needs once every module is read: the modules the start evaluates (those the entry
 * reaches by its imports), and for each import()ed namespace module and each module only it reaches,
 * an evaluator, a function that evaluates the module once (its flag global), its dependencies first;
 * and the refusal an import() after a failed evaluation calls. */
static bool ta_plan_dynamic_imports(ta_compilation *compilation, ta_program *program)
{
    if (!program->dynamic_imports) return true;
    const ta_dynamic_import *first = program->dynamic_imports;
    ta_place place = {compilation, program->sources[first->source], first->source, first->offset};
    uint32_t sources = compilation->source_count;
    bool *started = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    uint32_t *work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *work, _Alignof(uint32_t));
    if (!started || !work) return ta_limit(&place, "imports exceed compilation workspace");
    ta_zero(started, sources);
    /* What the start evaluates: the entry and what its imports reach. */
    uint32_t pending = 0;
    work[pending++] = compilation->request->entry_source;
    started[compilation->request->entry_source] = true;
    while (pending) {
        uint32_t source = work[--pending];
        for (const ta_dependency *d = program->plans[source].dependency; d; d = d->next)
            if (!started[d->source]) { started[d->source] = true; work[pending++] = d->source; }
    }
    if (program->module_body && !ta_settled_imports(compilation, program, started)) return false;
    /* A module the start evaluates that an import defer names, and what it imports, gets an evaluator
     * and a flag too: a read of its deferred namespace before the start reaches it evaluates it then
     * (EnsureDeferredNamespaceEvaluation), and the start calls the evaluator in its place. */
    for (uint32_t d = 0; d < sources; ++d) {
        uint32_t deferred = program->plans[d].deferred;
        if (!deferred || !started[deferred - 1]) continue;
        /* The namespace module the deferred namespace's evaluator is, when the start evaluates it too. */
        uint32_t namespace = program->namespace_module ? program->namespace_module[deferred - 1] : 0;
        pending = 0;
        work[pending++] = namespace && started[namespace - 1] ? namespace - 1 : deferred - 1;
        while (pending) {
            uint32_t source = work[--pending];
            ta_module_plan *plan = &program->plans[source];
            /* A module with a top-level await the start evaluates itself, in the defer's place. */
            if (plan->evaluated || !started[source] || plan->awaits) continue;
            if (!plan->evaluator) {
                if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
                uint32_t end = (uint32_t)compilation->sources[source].text.length;
                program->functions[program->function_count++] = (ta_function){.source = source, .name = ta_text("import"),
                    .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_MODULE, .callable_kind = TA_JS_CALLABLE,
                    .end = end, .text_end = end};
                plan->evaluator = program->function_count;
            }
            plan->evaluated = program->binding_count + ++program->flag_count;
            for (const ta_dependency *dep = plan->dependency; dep; dep = dep->next)
                if (started[dep->source] && !program->plans[dep->source].evaluated) work[pending++] = dep->source;
        }
    }
    /* Each module an import defer's module reaches, itself included, gets two flags, its evaluation
     * begun and done, and the deferred module a function that reads them: a read of its namespace
     * while one of them is evaluating throws (EnsureDeferredNamespaceEvaluation, ReadyForSyncExecution). */
    bool *seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    if (!seen) return ta_limit(&place, "imports exceed compilation workspace");
    for (uint32_t d = 0; d < sources; ++d) {
        uint32_t deferred = program->plans[d].deferred;
        if (!deferred || program->plans[deferred - 1].ready) continue;
        /* A CommonJS wrapper's defer closes a require cycle, whose module Node runs while the cycle
         * is running (commonjs.c): only an import defer of the program's own text is checked. */
        bool written = false;
        for (uint32_t importer = 0; importer < sources && !written; ++importer) {
            const ta_dependency *dep = program->plans[importer].dependency;
            while (dep && dep->source != d) dep = dep->next;
            const ta_source_shift *shift = compilation->shifts;
            while (dep && shift && shift->source != importer) shift = shift->next;
            written = dep && !shift;
        }
        if (!written) continue;
        ta_zero(seen, sources);
        pending = 0;
        work[pending++] = deferred - 1;
        seen[deferred - 1] = true;
        while (pending) {
            ta_module_plan *plan = &program->plans[work[--pending]];
            if (!plan->entered) {
                plan->entered = program->binding_count + ++program->flag_count;
                plan->finished = program->binding_count + ++program->flag_count;
            }
            for (const ta_dependency *dep = plan->dependency; dep; dep = dep->next)
                if (!seen[dep->source]) { seen[dep->source] = true; work[pending++] = dep->source; }
        }
        if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
        program->functions[program->function_count++] = (ta_function){.source = deferred - 1, .name = ta_text("ready"),
            .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_READY, .callable_kind = TA_JS_CALLABLE};
        program->plans[deferred - 1].ready = program->function_count;
    }
    /* What each import() reaches beyond it gets an evaluator, and a flag; a namespace module always
     * gets one, since it is what the import() calls. */
    /* A computed import() can name any module's namespace module (ta_computed_import_targets): those
     * come after the literal ones, from the first import()'s place. */
    const ta_dynamic_import *entry = program->dynamic_imports;
    for (uint32_t next_namespace = 0;;) {
        uint32_t target = UINT32_MAX;
        ta_place at = place;
        while (entry && target == UINT32_MAX) {
            if (entry->namespace < TA_IMPORT_SOURCE) {
                target = entry->namespace;
                at = (ta_place){compilation, program->sources[entry->source], entry->source, entry->offset};
            }
            entry = entry->next;
        }
        bool computed = target == UINT32_MAX;
        /* A computed import.defer() can name any module's deferred module too. */
        while (target == UINT32_MAX && program->computed_imports && next_namespace < sources) {
            uint32_t module = next_namespace++;
            if (program->namespace_target[module] || (program->computed_defers && program->plans[module].deferred)) target = module;
        }
        if (target == UINT32_MAX) break;
        uint32_t planned = program->function_count, flags = program->flag_count;
        pending = 0;
        work[pending++] = target;
        while (pending) {
            uint32_t source = work[--pending];
            ta_module_plan *plan = &program->plans[source];
            if (plan->evaluator || (started[source] && source != target)) continue;
            if (plan->awaits && computed) {
                /* Only a computed import() could name it: what this walk planned is undone, and the
                 * import() rejects as for a module the program lacks (ta_tree_computed_import). */
                for (uint32_t s = 0; s < sources; ++s)
                    if (program->plans[s].evaluator > planned) program->plans[s].evaluator = program->plans[s].evaluated = 0;
                program->function_count = planned;
                program->flag_count = flags;
                break;
            }
            if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&at, "functions exceed compilation workspace");
            uint32_t end = (uint32_t)compilation->sources[source].text.length;
            program->functions[program->function_count++] = (ta_function){.source = source, .name = ta_text("import"),
                .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_MODULE, .callable_kind = TA_JS_CALLABLE,
                .end = end, .text_end = end};
            plan->evaluator = program->function_count;
            if (!started[source]) plan->evaluated = program->binding_count + ++program->flag_count;
            for (const ta_dependency *d = plan->dependency; d; d = d->next)
                if (!started[d->source] && !program->plans[d->source].evaluator) work[pending++] = d->source;
        }
    }
    /* Each literal import()'s module gets a ready function too, over its graph's flags: once an
     * evaluation has thrown, an import() whose graph holds a module begun and never finished refuses
     * (the helper's dynamicImport), since that module is left half evaluated; any other evaluates. */
    for (const ta_dynamic_import *e = program->dynamic_imports; e; e = e->next) {
        if (e->namespace >= TA_IMPORT_SOURCE || !program->plans[e->namespace].evaluator || program->plans[e->namespace].ready) continue;
        ta_zero(seen, sources);
        pending = 0;
        work[pending++] = e->namespace;
        seen[e->namespace] = true;
        while (pending) {
            ta_module_plan *plan = &program->plans[work[--pending]];
            if (!plan->entered) {
                plan->entered = program->binding_count + ++program->flag_count;
                plan->finished = program->binding_count + ++program->flag_count;
            }
            for (const ta_dependency *dep = plan->dependency; dep; dep = dep->next)
                if (!seen[dep->source]) { seen[dep->source] = true; work[pending++] = dep->source; }
        }
        if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
        program->functions[program->function_count++] = (ta_function){.source = e->namespace, .name = ta_text("ready"),
            .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_READY, .callable_kind = TA_JS_CALLABLE};
        program->plans[e->namespace].ready = program->function_count;
    }
    if (!ta_async_evaluators(compilation, program)) return false;
    uint32_t helper = program->import_helper - 1;
    if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
    program->functions[program->function_count++] = (ta_function){.source = helper, .name = ta_text("refuse"),
        .result_type = TA_VOID, .evaluator = TA_EVALUATOR_REFUSAL, .callable_kind = TA_JS_CALLABLE};
    program->import_refusal = program->function_count;
    if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
    program->functions[program->function_count++] = (ta_function){.source = helper, .name = ta_text("import"),
        .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_MISSING, .callable_kind = TA_JS_CALLABLE};
    program->import_missing = program->function_count;
    return true;
}

/* Each module's place in the start's order (post-order, as ta_compile_initializers visits them) and
 * its import cycle's (Tarjan's strongly connected components over the same walk): the module the
 * walk entered the cycle at, which finishes last. */
static bool ta_start_cycles(ta_compilation *compilation, ta_program *program, bool *visited)
{
    uint32_t sources = compilation->source_count, root = compilation->request->entry_source;
    struct ta_visit { uint32_t source; const ta_dependency *next; } *stack =
        ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *stack, _Alignof(struct ta_visit));
    uint32_t *index = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *index, _Alignof(uint32_t));
    uint32_t *low = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *low, _Alignof(uint32_t));
    uint32_t *path = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *path, _Alignof(uint32_t));
    bool *on_path = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    ta_place place = {compilation, program->sources[root], root, 0};
    if (!stack || !index || !low || !path || !on_path) return ta_limit(&place, "imports exceed compilation workspace");
    ta_zero(visited, sources);
    ta_zero(on_path, sources);
    uint32_t depth = 1, finished = 0, counter = 0, height = 0;
    stack[0] = (struct ta_visit){root, program->plans[root].dependency};
    visited[root] = on_path[root] = true;
    index[root] = low[root] = counter++;
    path[height++] = root;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) {
                visited[target] = on_path[target] = true;
                index[target] = low[target] = counter++;
                path[height++] = target;
                stack[depth++] = (struct ta_visit){target, program->plans[target].dependency};
            } else if (on_path[target] && index[target] < low[top->source]) low[top->source] = index[target];
            continue;
        }
        uint32_t source = top->source;
        program->plans[source].order = ++finished;
        if (low[source] == index[source]) {
            uint32_t member;
            do {
                member = path[--height];
                on_path[member] = false;
                program->plans[member].cycle = source + 1;
            } while (member != source);
        }
        if (--depth && low[source] < low[stack[depth - 1].source]) low[stack[depth - 1].source] = low[source];
    }
    return true;
}

/* A program with a top-level await: each module the start evaluates that awaits at its top level, or
 * imports one that does, is evaluated by an async evaluator the start starts in its place (eager),
 * through the evaluate helper, so a sibling that waits for none of them runs while it is suspended
 * (16.2.1.5.3, InnerModuleEvaluation and ExecuteAsyncModule); the module's evaluator awaits its async
 * dependencies before its own steps, and the start's body settles on the entry's. */
static bool ta_plan_async_start(ta_compilation *compilation, ta_program *program)
{
    uint32_t sources = compilation->source_count, root = compilation->request->entry_source;
    bool *started = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
    uint32_t *work = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *work, _Alignof(uint32_t));
    ta_place place = {compilation, program->sources[root], root, 0};
    if (!started || !work) return ta_limit(&place, "imports exceed compilation workspace");
    ta_zero(started, sources);
    uint32_t pending = 0;
    work[pending++] = root;
    started[root] = true;
    while (pending) {
        uint32_t source = work[--pending];
        for (const ta_dependency *d = program->plans[source].dependency; d; d = d->next)
            if (!started[d->source]) { started[d->source] = true; work[pending++] = d->source; }
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (uint32_t s = 0; s < sources; ++s) {
            ta_module_plan *plan = &program->plans[s];
            if (!started[s] || plan->eager) continue;
            bool awaits = plan->awaits;
            for (const ta_dependency *d = plan->dependency; d && !awaits; d = d->next) awaits = program->plans[d->source].eager;
            if (awaits) plan->eager = changed = true;
        }
    }
    if (!ta_start_cycles(compilation, program, started)) return false;
    for (uint32_t s = 0; s < sources; ++s) {
        ta_module_plan *plan = &program->plans[s];
        if (!plan->eager) continue;
        if (!ta_reserve_functions(program, program->function_count + 1)) return ta_limit(&place, "functions exceed compilation workspace");
        uint32_t end = (uint32_t)compilation->sources[s].text.length;
        program->functions[program->function_count++] = (ta_function){.source = s, .name = ta_text("import"),
            .result_type = TA_DYNAMIC, .evaluator = TA_EVALUATOR_MODULE, .callable_kind = TA_JS_CALLABLE,
            .async = true, .generator = true, .end = end, .text_end = end};
        plan->evaluator = program->function_count;
        plan->evaluated = program->binding_count + ++program->flag_count;
    }
    return true;
}

/* An import defer's module is evaluated when its namespace is first read, synchronously, so the
 * modules with a top-level await its graph reaches are evaluated with its importer, in the defer's
 * place (GatherAsynchronousTransitiveDependencies): each, found depth first, not looking past one
 * with a top-level await, becomes a dependency of every module importing the "<name>#deferred"
 * module, just before that import; the deferred namespace itself is there from the start. A module
 * deferring itself does not depend on itself. */
static bool ta_defer_async_dependencies(ta_compilation *compilation, ta_program *program)
{
    uint32_t sources = compilation->source_count;
    bool *seen = NULL;
    uint32_t *found = NULL;
    struct ta_visit { uint32_t source; const ta_dependency *next; } *stack = NULL;
    for (uint32_t d = 0; d < sources; ++d) {
        if (!program->plans[d].deferred) continue;
        ta_place place = {compilation, program->sources[d], d, 0};
        if (seen == NULL) {
            seen = ta_allocate(program->scratch, (size_t)sources + 1, _Alignof(bool));
            found = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *found, _Alignof(uint32_t));
            stack = ta_allocate(program->scratch, ((size_t)sources + 1) * sizeof *stack, _Alignof(struct ta_visit));
            if (!seen || !found || !stack) return ta_limit(&place, "imports exceed compilation workspace");
        }
        ta_zero(seen, sources);
        uint32_t target = program->plans[d].deferred - 1, depth = 0, count = 0;
        seen[target] = true;
        if (program->plans[target].awaits) found[count++] = target;
        else stack[depth++] = (struct ta_visit){target, program->plans[target].dependency};
        while (depth) {
            struct ta_visit *top = &stack[depth - 1];
            if (!top->next) { --depth; continue; }
            uint32_t next = top->next->source;
            top->next = top->next->next;
            if (seen[next]) continue;
            seen[next] = true;
            if (program->plans[next].awaits) found[count++] = next;
            else stack[depth++] = (struct ta_visit){next, program->plans[next].dependency};
        }
        /* An import.defer() of it waits for them as an importer would: they are the deferred
         * module's dependencies, so the promise its evaluator makes settles after theirs. */
        const ta_dynamic_import *entry = program->dynamic_imports;
        while (entry && entry->namespace != d) entry = entry->next;
        for (uint32_t i = 0; entry && i < count; ++i) {
            ta_dependency *added = ta_allocate(program->scratch, sizeof *added, _Alignof(ta_dependency));
            if (!added) return ta_limit(&place, "imports exceed compilation workspace");
            *added = (ta_dependency){.next = program->plans[d].dependency, .source = found[count - 1 - i]};
            program->plans[d].dependency = added;
        }
        for (uint32_t importer = 0; count && importer < sources; ++importer) {
            ta_module_plan *plan = &program->plans[importer];
            for (ta_dependency *previous = NULL, *edge = plan->dependency; edge; previous = edge, edge = edge->next) {
                if (edge->source != d) continue;
                for (uint32_t i = count; i-- > 0;) {
                    if (found[i] == importer) continue;
                    ta_dependency *added = ta_allocate(program->scratch, sizeof *added, _Alignof(ta_dependency));
                    if (!added) return ta_limit(&place, "imports exceed compilation workspace");
                    *added = (ta_dependency){.next = edge, .source = found[i]};
                    if (previous) previous->next = added;
                    else plan->dependency = added;
                    edge = added;
                }
                break;
            }
        }
    }
    return true;
}

bool ta_inventory(ta_compilation *compilation, ta_program *program, ta_tinyscript_compiler *scanner)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    bool entry_script = false;
    program->script_entries = request->script_count != 0;
    for (uint32_t i = 0; i < request->script_count; ++i)
        if (request->scripts[i].source == request->entry_source) entry_script = true;
    if (!entry_script) ta_include_module(program, request->entry_source);
    if (!ta_inventory_modules(&(ta_module_inventory){compilation, program, scanner, 0})) return false;
    uint32_t scripts_from = program->module_count;
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        ta_place at = {compilation, program->sources[unit.source], unit.source, 0};
        if (program->wanted[unit.source]) return ta_error(&at, "source is both a module and a script");
        for (uint32_t j = 0; j < program->function_count; ++j) {
            const ta_function *fn = &program->functions[j];
            if (fn->exported && (fn->script || fn->source == request->entry_source) &&
                (ta_equal(fn->name, unit.export_name) || (unit.declare_name.length && ta_equal(fn->name, unit.declare_name))))
                return ta_error(&at, "duplicate script export");
        }
        if (!ta_reserve_functions(program, program->function_count + 2)) return ta_limit(&at, "script entries exceed compilation workspace");
        program->wanted[unit.source] = true;
        uint32_t entry = program->function_count;
        ta_source_scan scan = {compilation, program, unit.source, {entry, entry + 1}, unit.declare_name.length ? 2u : 1u, 0, false};
        if (!ta_scan(scanner, (ta_scan_request){compilation, program->sources[unit.source], unit.source, ta_read_script, &scan}))
            return false;
        uint32_t end = (uint32_t)compilation->sources[unit.source].text.length;
        program->functions[program->function_count++] = (ta_function){.source = unit.source, .exported = true,
            .script = true, .name = unit.export_name, .end = end, .text_end = end, .result_type = TA_VOID};
        /* Its declarations alone, for a realm that gets its values back (ta_tinyscript_write_globals). */
        if (unit.declare_name.length)
            program->functions[program->function_count++] = (ta_function){.source = unit.source, .exported = true,
                .script = true, .declarations_only = true, .name = unit.declare_name, .end = end, .text_end = end,
                .result_type = TA_VOID};
    }
    /* The modules a script's import() names, read after the scripts. */
    if (!ta_inventory_modules(&(ta_module_inventory){compilation, program, scanner, scripts_from})) return false;
    /* A program with a top-level await evaluates its modules with the evaluate helper (ta_plan_async_start). */
    bool top_level_await = false;
    for (uint32_t i = 0; i < program->module_count; ++i) top_level_await |= program->plans[program->modules[i]].awaits;
    uint32_t helper_from = program->module_count;
    if (top_level_await && (!ta_evaluate_helper(compilation, program) ||
        !ta_inventory_modules(&(ta_module_inventory){compilation, program, scanner, helper_from}))) return false;
    if (!ta_settle_early_errors(compilation, program)) return false;
    ta_place linking = {compilation, program->sources[request->entry_source], request->entry_source, 0};
    if (!ta_link_exports(&linking, program)) return false;
    if (!ta_link_type_summaries(program)) return ta_limit(&linking, "type summaries exceed workspace");
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import item = program->imports[index];
        ta_place place = {compilation, program->sources[item.source], item.source, item.offset};
        if (ta_own_binding(program, item.source, item.name) || ta_find_function(program, item.source, item.name) != UINT32_MAX)
            return ta_early_error(&place, "import shadows a module binding");
        for (uint32_t previous = 0; previous < index; ++previous)
            if (program->imports[previous].source == item.source &&
                ta_equal(program->imports[previous].name, item.name))
                return ta_early_error(&place, "duplicate import");
    }
    if (!ta_defer_async_dependencies(compilation, program)) return false;
    /* A top-level await makes the module steps an async body's, which the start calls (d-tla-settle). */
    bool awaits = false;
    for (uint32_t i = 0; i < program->module_count; ++i)
        awaits = awaits || (program->plans[program->modules[i]].awaits && ta_statically_reached(program, request, program->modules[i]));
    awaits = awaits && program->evaluate_modules;
    program->uses_promise = program->uses_promise || awaits;
    if (!ta_link_promise(compilation, program, scanner)) return false;
    if (program->evaluate_modules) {
        if (!ta_reserve_functions(program, program->function_count + 1 + awaits)) return false;
        ta_function *start = &program->functions[program->function_count++];
        *start = (ta_function){.name = ta_text("#module.start"), .result_type = TA_VOID};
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
        if (awaits && program->evaluate_helper && !ta_plan_async_start(compilation, program)) return false;
        if (!ta_plan_dynamic_imports(compilation, program)) return false;
    }
    return true;
}

/* Attach each closure to its resolved function node, keeping the owner that makes it; a function
 * node with closures of several owners gets one entry per owner. Program definitions get an entry
 * with closure 0 so callers can find their code owner too. */
static bool ta_bind_function_closures(ta_compilation *compilation, ta_program *program)
{
    uint32_t source_count = compilation->source_count;
    for (uint32_t index = 0; index < program->definitions; ++index) {
        const ta_function *definition = &program->functions[index];
        if (definition->script || index + 1 == program->start_function || index + 1 == program->module_body ||
            definition->source >= source_count) continue;
        ta_source_facts *facts = program->sources[definition->source];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        ta_resolved_source *resolved = &facts->tree_facts->resolved;
        uint32_t function = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
            sizeof *resolved->functions}, definition->text_start);
        if (function == TA_RESOLVE_NONE || function >= resolved->function_count ||
            resolved->functions[function].start != definition->text_start ||
            resolved->functions[function].form != TA_FORM_DECLARATION ||
            resolved->functions[function].parent != TA_RESOLVE_NONE) continue;
        if (resolved->functions[function].definition == TA_RESOLVE_NONE)
            resolved->functions[function].definition = index;
    }
    for (uint32_t source = 0; source < source_count; ++source) {
        ta_source_facts *facts = program->sources[source];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t function = 0; function < resolved->function_count; ++function) {
            resolved->functions[function].closure_first = TA_RESOLVE_NONE;
            resolved->functions[function].closure_count = 0;
        }
        uint32_t total = 0;
        for (uint32_t function = 0; function < resolved->function_count; ++function) {
            if (resolved->functions[function].definition != TA_RESOLVE_NONE) {
                resolved->functions[function].closure_count = 1;
                ++total;
            }
        }
        for (uint32_t i = facts->closure_first; i < facts->closure_last && i < program->closure_count; ++i) {
            uint32_t function = ta_lexical_function(resolved, program->closures[i]);
            if (function == TA_RESOLVE_NONE || function >= resolved->function_count) continue;
            ++resolved->functions[function].closure_count;
            ++total;
        }
        if (total == 0) continue;
        ta_resolved_closure *links = ta_allocate(&compilation->arena, (size_t)total * sizeof *links,
            _Alignof(ta_resolved_closure));
        if (links == NULL) {
            ta_place place = {compilation, program->sources[source], source, 0};
            return ta_limit(&place, "function closures exceed workspace");
        }
        resolved->function_closures = links;
        resolved->function_closure_count = total;
        uint32_t at = 0;
        for (uint32_t function = 0; function < resolved->function_count; ++function) {
            ta_resolved_function *entry = &resolved->functions[function];
            if (entry->closure_count != 0) entry->closure_first = at;
            at += entry->closure_count;
            entry->closure_count = 0;
        }
        for (uint32_t function = 0; function < resolved->function_count; ++function) {
            ta_resolved_function *entry = &resolved->functions[function];
            if (entry->definition == TA_RESOLVE_NONE) continue;
            links[entry->closure_first + entry->closure_count++] = (ta_resolved_closure){
                .owner = entry->definition, .closure = 0};
        }
        for (uint32_t i = facts->closure_first; i < facts->closure_last && i < program->closure_count; ++i) {
            const ta_lexical *closure = program->closures[i];
            uint32_t function = ta_lexical_function(resolved, closure);
            if (function == TA_RESOLVE_NONE || function >= resolved->function_count) continue;
            ta_resolved_function *entry = &resolved->functions[function];
            links[entry->closure_first + entry->closure_count++] = (ta_resolved_closure){
                .owner = closure->owner, .closure = i + 1};
        }
    }
    return true;
}

/* Every closure's owner made final, and what the program's frame must hold for them. */
bool ta_inventory_closures(ta_compilation *compilation, ta_program *program)
{
    program->definitions = program->function_count;
    /* A module's top-level closures are made by what evaluates it: an import()'s evaluator (its steps'
     * function when it has one, ta_deferred_evaluators), else the start. */
    for (uint32_t source = 0; source < compilation->source_count; ++source) {
        const ta_module_plan *plan = &program->plans[source];
        const ta_source_facts *facts = program->sources[source];
        if (!plan->evaluated || !facts) continue;
        for (uint32_t i = facts->closure_first; i < facts->closure_last && i < program->closure_count; ++i)
            if (program->closures[i]->owner == TA_OWNER_MODULE) program->closures[i]->owner = (plan->steps ? plan->steps : plan->evaluator) - 1;
    }
    for (uint32_t i = 0; i < program->closure_count; ++i) {
        ta_lexical *fn = program->closures[i];
        if (fn->owner == TA_OWNER_MODULE) fn->owner = ta_module_steps(program) - 1;
        else if (fn->owner & TA_OWNER_CLOSURE) fn->owner = program->definitions + (fn->owner & ~TA_OWNER_CLOSURE);
        fn->home = fn->method && (fn->frame_uses & TA_FRAME_SUPER_PROPERTY);
        if (fn->home && program->arity < 4) program->arity = 4;
        if (fn->source.parameter_count > program->arity) program->arity = fn->source.parameter_count;
    }
    if (!ta_bind_function_closures(compilation, program)) return false;
    for (uint32_t source = 0; source < compilation->source_count && !program->linked && !program->builtins; ++source) {
        const ta_source_facts *facts = program->sources[source];
        if (facts != NULL && facts->tree_facts != NULL) ta_stable_closures(program, facts);
    }
    return true;
}

/* The first binding of the resolved source to start after offset (the table is in document
 * order), or TA_RESOLVE_NONE. */
static uint32_t ta_binding_after(const ta_resolved_source *resolved, uint32_t offset)
{
    uint32_t low = 0, high = resolved->binding_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (resolved->bindings[middle].start <= offset) low = middle + 1;
        else high = middle;
    }
    return low < resolved->binding_count ? low : TA_RESOLVE_NONE;
}

void ta_stable_closures(const ta_program *program, const ta_source_facts *facts)
{
    ta_resolved_source *resolved = &facts->tree_facts->resolved;
    for (uint32_t binding = 0; binding < resolved->binding_count; ++binding) resolved->bindings[binding].closure = 0;
    for (uint32_t i = facts->closure_first; i < facts->closure_last && i < program->closure_count; ++i) {
        const ta_lexical *fn = program->closures[i];
        if (fn->site == 0) continue;
        /* A declaration's name is the first binding after its start. */
        uint32_t binding = ta_binding_after(resolved, fn->site - 1);
        uint32_t function = binding == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : ta_resolve_stable_callee(resolved, binding);
        if (function == TA_RESOLVE_NONE || resolved->functions[function].start != fn->site - 1) continue;
        /* Two closures of one declaration (two owners) would be two entries: none is the binding's. */
        bool plain = fn->declaration && !fn->source.generator && !fn->source.async &&
            fn->source.callable_kind == TA_JS_CONSTRUCTOR && fn->source.text_start == fn->site - 1;
        resolved->bindings[binding].closure = resolved->bindings[binding].closure == 0 && plain ? i + 1 : UINT32_MAX;
    }
    for (uint32_t binding = 0; binding < resolved->binding_count; ++binding)
        if (resolved->bindings[binding].closure == UINT32_MAX) resolved->bindings[binding].closure = 0;
}

uint32_t ta_closure_made_at(const ta_program *program, const ta_closure_site *site)
{
    if (site->source >= program->source_capacity) return 0;
    const ta_source_facts *facts = program->sources[site->source];
    for (uint32_t i = facts->closure_first; i < facts->closure_last && i < program->closure_count; ++i) {
        const ta_lexical *fn = program->closures[i];
        if (fn->site == site->offset + 1 && (site->owner == UINT32_MAX || fn->owner == site->owner)) return i + 1;
    }
    return 0;
}

const ta_class_plan *ta_class_at(const ta_program *program, uint32_t source, uint32_t offset)
{
    for (const ta_class_plan *plan = program->classes; plan; plan = plan->next)
        if (plan->source == source && plan->start == offset) return plan;
    return NULL;
}

/* A script's top-level functions are bindings of the global environment, which any code may
 * replace (ECMA-262 16.1.7): a script reads them there, never as a definition of its own. */
bool ta_script_source(const ta_program *program, uint32_t source)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (program->functions[index].script && program->functions[index].source == source) return true;
    return false;
}

const ta_import *ta_import_named(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (uint32_t item = 0; item < program->import_count; ++item) {
        const ta_import *imported = &program->imports[item];
        if (imported->source == source && ta_equal(imported->name, name)) return imported;
    }
    return NULL;
}

uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name)
{
    if (program->script_entries && ta_script_source(program, source)) return UINT32_MAX;
    uint32_t index = ta_find_function(program, source, name);
    if (index != UINT32_MAX) return index;
    const ta_import *imported = ta_import_named(program, source, name);
    if (imported != NULL) {
        ta_resolution resolved = ta_resolve_import(program, imported);
        return resolved.binding ? UINT32_MAX : resolved.function;
    }
    return UINT32_MAX;
}

uint32_t ta_lifted_definition(const ta_program *program, uint32_t source, const ta_resolved_binding *binding)
{
    if (binding->lifted == 0) return UINT32_MAX;
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (program->functions[index].rebound && program->functions[index].specialization == NULL &&
            program->functions[index].source == source &&
            program->functions[index].text_start == binding->lifted - 1) return index;
    return UINT32_MAX;
}

/* The module-scope resolved binding of module's name in its source, or NULL. */
static const ta_resolved_binding *ta_module_binding_resolved(const ta_program *program, const ta_module_binding *module)
{
    if (module->source >= program->source_capacity) return NULL;
    const ta_source_facts *facts = program->sources[module->source];
    if (facts == NULL || facts->tree_facts == NULL) return NULL;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    for (uint32_t index = 0; index < resolved->binding_count; ++index) {
        const ta_resolved_binding *entry = &resolved->bindings[index];
        if (resolved->scopes[entry->scope].kind == TA_SCOPE_MODULE && ta_equal(entry->name, module->name))
            return entry;
    }
    return NULL;
}

uint32_t ta_export_definition(const ta_program *program, ta_resolution resolved)
{
    if (program == NULL) return UINT32_MAX;
    /* Each step moves to another binding or import; more steps than the program has bindings,
     * imports and functions is a cycle. */
    uint32_t budget = program->binding_count + program->import_count + program->function_count + 1;
    for (uint32_t steps = 0; steps < budget; ++steps) {
        if (resolved.kind != TA_RESOLVED_VALUE) return UINT32_MAX;
        if (resolved.function != UINT32_MAX) {
            if (resolved.function >= program->function_count) return UINT32_MAX;
            const ta_function *function = &program->functions[resolved.function];
            if (function->script || function->rebound || function->closure_entry || function->specialization != NULL) return UINT32_MAX;
            return resolved.function;
        }
        if (resolved.binding == NULL) return UINT32_MAX;
        const ta_module_binding *module = resolved.binding;
        const ta_resolved_binding *entry = ta_module_binding_resolved(program, module);
        if (entry == NULL) return UINT32_MAX;
        const ta_resolved_source *source = &program->sources[module->source]->tree_facts->resolved;
        uint32_t binding = (uint32_t)(entry - source->bindings);
        uint32_t target = ta_resolve_alias_target(source, binding);
        if (target == TA_RESOLVE_NONE) return UINT32_MAX;
        entry = &source->bindings[target];
        if (entry->assigned) return UINT32_MAX;
        if (entry->kind == TA_BIND_FUNCTION) {
            if (entry->redeclared || entry->pattern || entry->for_head) return UINT32_MAX;
            return ta_find_function(program, module->source, entry->name);
        }
        if (entry->lifted != 0) return ta_lifted_definition(program, module->source, entry);
        if (entry->kind != TA_BIND_IMPORT) return UINT32_MAX;
        const ta_import *imported = ta_import_named(program, module->source, entry->name);
        if (imported == NULL) return UINT32_MAX;
        resolved = ta_resolve_import(program, imported);
    }
    return UINT32_MAX;
}

/* A session variable of the request (d-session-variables): its realm slot, between the module's
 * scope and the global environment; or a module binding of a direct eval's caller
 * (d-eval-module-bindings): its operand. */
ta_binding *ta_session_binding(const ta_place *place, ta_bytes name, ta_binding *location)
{
    const ta_compilation *compilation = place->compilation;
    const ta_tinyscript_compile_request *request = compilation->request;
    /* The library's own code (the visitors, in the slot past the sources, and the tinyscript: drivers)
     * reads the realm's globals: an embedder's session variable never changes a built-in. */
    if (place->source_index >= compilation->source_count) return NULL;
    ta_bytes source = compilation->sources[place->source_index].name;
    if (source.length >= 11 && ta_equal((ta_bytes){source.data, 11}, ta_text("tinyscript:"))) return NULL;
    const ta_wrapped_function *wrapped = &compilation->wrapped;
    for (uint32_t i = 0; i < wrapped->module_binding_count; ++i) {
        const ta_eval_module_binding *module = &wrapped->module_bindings[i];
        if (!ta_equal(module->name, name)) continue;
        *location = (ta_binding){.name = name, .slot = module->operand, .type = TA_DYNAMIC,
            .writable = !module->read_only, .declaration = UINT32_MAX, .session = true};
        return location;
    }
    for (uint32_t i = 0; i < request->session_variable_count; ++i) {
        const ta_tinyscript_session_variable *variable = &request->session_variables[i];
        if (!ta_equal(variable->name, name)) continue;
        *location = (ta_binding){.name = name, .slot = variable->slot, .type = TA_DYNAMIC,
            .writable = !variable->read_only, .declaration = UINT32_MAX, .session = true};
        return location;
    }
    return NULL;
}

/* Whether a closure's frame holds one of the names an arrow shares with its parent, or a class's
 * fields: class.fields, new.target, super.callee, super.home, this. */
uint32_t ta_lexical_function(const ta_resolved_source *resolved, const ta_lexical *fn)
{
    /* A class's constructor has its class's source text (15.7.15): it is the function its
     * parameters begin in (site), whose key is plain, so no function starts between them. */
    if (fn->method && fn->site != 0 && (fn->source.callable_kind == TA_JS_CLASS || fn->source.callable_kind == TA_JS_DERIVED))
        return ta_resolve_function_before(resolved, fn->site - 1);
    return ta_resolve_function_of(resolved, fn->source.text_start, fn->source.text_end);
}

bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name)
{
    (void)program;
    unsigned uses = fn->frame_uses;
    if (ta_text_is(name, "class.fields")) {
        if (fn->arrow || fn->eval_frame) return (uses & TA_FRAME_SUPER_CALL) != 0;
        for (const ta_class_field *f = fn->fields; f; f = f->next) if (f->kind == TA_FIELD_INSTANCE) return true;
        return false;
    }
    /* A direct eval's code uses its caller's frame as an arrow uses its function's. */
    if (!fn->arrow && !fn->eval_frame) return false;
    if (ta_text_is(name, "new.target")) return (uses & (TA_FRAME_TARGET | TA_FRAME_SUPER_CALL)) != 0;
    if (ta_text_is(name, "super.callee")) return (uses & TA_FRAME_SUPER_CALL) != 0;
    if (ta_text_is(name, "super.home")) return (uses & TA_FRAME_SUPER_PROPERTY) != 0;
    if (ta_text_is(name, "this")) return (uses & (TA_FRAME_SUPER_CALL | TA_FRAME_SUPER_PROPERTY)) != 0 || fn->names_this;
    if (ta_text_is(name, "arguments")) return fn->arrow_arguments;
    return false;
}
