/* The resolve pass: scopes, bindings, references, functions, classes and calls of one source's tree,
 * into the side tables of resolve.h. Three walks of the tree, each a loop over a cursor with an
 * explicit stack of frames (no C recursion): one counts what the tables can hold and the tree's
 * depth, one declares (scopes, bindings and their shapes, functions, classes, class elements, type
 * declarations), one resolves (each reference finds its binding, a binding referred to from another
 * function is captured, calls, the members of a chain whose head has a shape). The
 * second walk opens the same scopes and functions in the same order as the first, so each is found
 * by counting. */
#include "resolve.h"

/* A binding context: what an identifier under a binding target declares. */
enum { TA_CONTEXT_NONE = 0 };

typedef struct {
    uint32_t scope;     /* The scope this node opens, or TA_RESOLVE_NONE. */
    uint32_t function;  /* The function this node opens, or TA_RESOLVE_NONE. */
    uint8_t context;    /* 1 + ta_binding_kind under a binding target, or TA_CONTEXT_NONE. */
    uint8_t declaration;/* 1 + the kind its enclosing declaration declares, for its declarators. */
    bool for_head;      /* Under a for-in/of head's binding. */
    bool pattern;       /* Inside a destructuring pattern. */
    bool write;         /* Under an assignment/update target, including patterns and parentheses. */
    uint32_t catch_parameter; /* The catch scope whose parameter holds the node, a closure there
                               * too, or TA_RESOLVE_NONE: it sees the parameter, not the block's
                               * declarations, which share the scope (14.15.3). */
    uint16_t symbol;    /* The node's own: its children's parent (ta_view). */
} ta_resolve_frame;

typedef enum { TA_WALK_DECLARE, TA_WALK_RESOLVE } ta_walk_phase;

/* A node named by its start and symbol, as the tables name them. */
typedef struct { uint32_t start; uint16_t symbol; } ta_node_key;

/* A type alias or an interface, for the shapes a type name finds. */
typedef struct { ta_bytes name; ta_node_key node; } ta_type_declaration;

typedef struct {
    const ta_resolve_request *request;
    ta_resolved_source *out;
    ta_bytes text;
    tinyparse_tree_cursor_storage storage;
    ta_resolve_frame *frames;
    uint32_t depth, frame_capacity;
    uint32_t scope, function;          /* Current scope and function. */
    uint32_t scopes_seen, functions_seen; /* The resolve walk's counters. */
    ta_walk_phase phase;
    ta_type_declaration *types;        /* The declare walk's, for the resolve walk's shapes. */
    uint32_t type_count, shape_capacity;
    bool module; /* Module code, where await is reserved (16.2.1.1); a script's await is an identifier. */
    /* The bindings by scope and name (ta_name_bucket), so that a lookup reads only the bindings of
     * its name: each bucket's first binding, then each one's chain[] to the next, the latest first
     * as in a scope's list. Above the frames, given back with them. */
    uint32_t *buckets, *chain;
    uint32_t bucket_mask;
} ta_resolve_walk;

static tinyparse_tree_cursor *ta_walk_cursor(ta_resolve_walk *walk)
{
    return (tinyparse_tree_cursor *)&walk->storage;
}

/* The symbol and field of the node's parent, and the node's own field. */
typedef struct {
    ta_grammar_symbol symbol, parent;
    ta_grammar_field field;
    uint32_t start, end;
} ta_node_view;

static ta_node_view ta_view(ta_resolve_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor *cursor = ta_walk_cursor(walk);
    /* The parent's symbol is its frame's, entered before it (ta_enter_context). */
    return (ta_node_view){.symbol = ta_symbol(syntax, cursor), .field = ta_field(syntax, cursor),
        .parent = walk->depth ? (ta_grammar_symbol)walk->frames[walk->depth - 1].symbol : TA_GRAMMAR_NO_SYMBOL,
        .start = tinyparse_tree_cursor_start_byte(cursor), .end = tinyparse_tree_cursor_end_byte(cursor)};
}

static bool ta_function_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
           symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_method_definition;
}

static bool ta_class_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression ||
           symbol == TA_GRAMMAR_abstract_class_declaration;
}

/* TypeScript's types and erased declarations hold no reference the program runs. */
static bool ta_erased_symbol(ta_grammar_symbol symbol)
{
    switch (symbol) {
    case TA_GRAMMAR_type_annotation: case TA_GRAMMAR_return_type_annotation: case TA_GRAMMAR_type_alias_declaration:
    case TA_GRAMMAR_interface_declaration: case TA_GRAMMAR_type_arguments: case TA_GRAMMAR_type_parameters:
    case TA_GRAMMAR_ambient_declaration: case TA_GRAMMAR_function_signature:
    case TA_GRAMMAR_type_arguments_instantiation: case TA_GRAMMAR_assertion_suffix:
        return true;
    default:
        return false;
    }
}

/* A field initializer or a static block runs as a function of its own (the token compiler's
 * closures: ta_inventory_field). */
static bool ta_initializer_node(const ta_node_view *view)
{
    return view->field == TA_GRAMMAR_FIELD_value && view->parent == TA_GRAMMAR_field_definition;
}

/* What a node opens: a scope of a kind, a function, or nothing (kind TA_RESOLVE_NONE). */
typedef struct { uint32_t scope_kind; bool function; } ta_opening;

static ta_opening ta_opens(const ta_node_view *view)
{
    ta_grammar_symbol symbol = view->symbol;
    if (symbol == TA_GRAMMAR_program) return (ta_opening){TA_SCOPE_MODULE, false};
    /* A class as a field's value: the initializer's function, whose scope is the class's (its name and
     * private names), as a class elsewhere declares them. */
    if (ta_class_symbol(symbol) && ta_initializer_node(view)) return (ta_opening){TA_SCOPE_CLASS, true};
    if (ta_function_symbol(symbol) || symbol == TA_GRAMMAR_class_static_block || ta_initializer_node(view))
        return (ta_opening){TA_SCOPE_FUNCTION, true};
    if (ta_class_symbol(symbol)) return (ta_opening){TA_SCOPE_CLASS, false};
    if (symbol == TA_GRAMMAR_catch_clause) return (ta_opening){TA_SCOPE_CATCH, false};
    if (symbol == TA_GRAMMAR_for_statement || symbol == TA_GRAMMAR_switch_body) return (ta_opening){TA_SCOPE_BLOCK, false};
    /* A function's, a catch clause's or a static block's body is the scope its owner opened. */
    if (symbol == TA_GRAMMAR_statement_block && !ta_function_symbol(view->parent) &&
        view->parent != TA_GRAMMAR_catch_clause && view->parent != TA_GRAMMAR_class_static_block &&
        view->parent != TA_GRAMMAR_arrow_body)
        return (ta_opening){TA_SCOPE_BLOCK, false};
    return (ta_opening){TA_RESOLVE_NONE, false};
}

static ta_bytes ta_node_text(const ta_resolve_walk *walk, const ta_node_view *view)
{
    return (ta_bytes){walk->text.data + view->start, view->end - view->start};
}

/* Whether the scope is a ShadowRealm evaluation's own, inside the top level's (ta_open): a top-level
 * function declared there is the top level's, as a var is. */
static bool ta_evaluation_scope(const ta_resolved_scope *scope)
{
    return scope->kind == TA_SCOPE_BLOCK && scope->symbol == TA_GRAMMAR_program;
}

/* The scope a var or a function's own declaration belongs to: the nearest function's or the module's. */
static uint32_t ta_variable_scope(const ta_resolve_walk *walk, uint32_t scope)
{
    const ta_resolved_scope *scopes = walk->out->scopes;
    bool instance = walk->request->compilation->wrapped.module_instance;
    while (scopes[scope].kind != TA_SCOPE_FUNCTION && scopes[scope].kind != TA_SCOPE_MODULE &&
           !(instance && ta_evaluation_scope(&scopes[scope])) && scopes[scope].parent != TA_RESOLVE_NONE)
        scope = scopes[scope].parent;
    return scope;
}

/* Whether the identifier under the cursor names a const enum: its declaration starts with const. */
static bool ta_const_enum_name(const ta_resolve_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment)
            return symbol == TA_GRAMMAR_kw_const;
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
}

/* What the identifier under the cursor declares: 1 + a ta_binding_kind, or TA_CONTEXT_NONE for a
 * reference. Its scope goes to *scope. Both walks ask, so they agree on which identifiers refer. */
static uint8_t ta_declares(ta_resolve_walk *walk, const ta_node_view *view, uint32_t *scope)
{
    const ta_resolve_frame *frame = &walk->frames[walk->depth];
    *scope = walk->scope;
    /* A using declarator's name is an identifier, not a binding target. */
    if (view->parent == TA_GRAMMAR_binding_target ||
        (view->field == TA_GRAMMAR_FIELD_shorthand && view->parent == TA_GRAMMAR_pattern_property) ||
        (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_variable_declarator)) {
        if (frame->context == TA_CONTEXT_NONE) return TA_CONTEXT_NONE;
        if (frame->context == 1 + TA_BIND_VAR) *scope = ta_variable_scope(walk, walk->scope);
        return frame->context;
    }
    if (view->parent == TA_GRAMMAR_arrow_function && view->field == TA_GRAMMAR_FIELD_parameters)
        return 1 + TA_BIND_PARAMETER;
    if (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_function_declaration) {
        *scope = walk->out->scopes[walk->scope].parent;
        if (ta_evaluation_scope(&walk->out->scopes[*scope]) && !walk->request->compilation->wrapped.module_instance)
            *scope = walk->out->scopes[*scope].parent;
        return 1 + TA_BIND_FUNCTION;
    }
    if (view->field == TA_GRAMMAR_FIELD_name &&
        (view->parent == TA_GRAMMAR_class_declaration || view->parent == TA_GRAMMAR_abstract_class_declaration)) {
        *scope = walk->out->scopes[walk->scope].parent;
        return 1 + TA_BIND_CLASS;
    }
    if (view->field == TA_GRAMMAR_FIELD_name &&
        (view->parent == TA_GRAMMAR_function_expression || view->parent == TA_GRAMMAR_class_expression))
        return 1 + TA_BIND_SELF;
    /* A default import: an identifier of the clause (JavaScript) or of import_default_name (TypeScript);
     * an import source's binding, the statement's own identifier. */
    if (view->parent == TA_GRAMMAR_import_clause || view->parent == TA_GRAMMAR_import_default_name ||
        view->parent == TA_GRAMMAR_import_statement) return 1 + TA_BIND_IMPORT;
    /* A TypeScript enum's name, as tsc's emit binds it: a var in a function's body or at the top
     * level, a let in a block (lower-tree-enum.c); a const enum's binds nothing. */
    if (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_enum_declaration) {
        if (ta_const_enum_name(walk)) return TA_CONTEXT_NONE;
        uint8_t kind = walk->out->scopes[walk->scope].kind;
        return kind == TA_SCOPE_FUNCTION || kind == TA_SCOPE_MODULE ? 1 + TA_BIND_VAR : 1 + TA_BIND_LET;
    }
    return TA_CONTEXT_NONE;
}

/* An import's local names are identifier_name nodes: a namespace import's, and an import
 * specifier's alias, or its name when it has none. */
static bool ta_import_name(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (view->symbol != TA_GRAMMAR_identifier_name) return false;
    if (view->parent == TA_GRAMMAR_namespace_import) return true;
    if (view->parent == TA_GRAMMAR_import_specifier) return view->field == TA_GRAMMAR_FIELD_alias;
    if (view->parent != TA_GRAMMAR_import_name) return false;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_field(syntax, cursor) != TA_GRAMMAR_FIELD_name ||
        !tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_import_specifier) return false;
    return !ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_alias);
}

static bool ta_label(const ta_node_view *view)
{
    return view->field == TA_GRAMMAR_FIELD_label &&
           (view->parent == TA_GRAMMAR_labeled_statement || view->parent == TA_GRAMMAR_break_statement ||
            view->parent == TA_GRAMMAR_continue_statement);
}

/* A name a node of the key gets from where it is assigned (ECMA-262's NamedEvaluation), as the token
 * scanner finds it (src/source.c, ta_inferred_name): the key's node, when it is one name or string. */
typedef struct { uint32_t start; bool found, computed; } ta_inferred;

static bool ta_identifier_head(uint8_t head)
{
    return (head >= 'a' && head <= 'z') || (head >= 'A' && head <= 'Z') || head == '_' || head == '$' || head >= 0x80;
}

static bool ta_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment ||
           symbol == TA_GRAMMAR_html_comment || symbol == TA_GRAMMAR_hash_bang;
}

/* Where a node's first token starts: a node's own start can be a comment before it. */
static uint32_t ta_leading_start(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    while (tinyparse_tree_cursor_goto_first_child(cursor)) {
        while (ta_trivia(ta_symbol(syntax, cursor)))
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return tinyparse_tree_cursor_end_byte(cursor);
    }
    return tinyparse_tree_cursor_start_byte(cursor);
}

/* Where a node's last token ends: a node's own end can be a comment after it. */
static uint32_t ta_trailing_end(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    for (;;) {
        tinyparse_tree_cursor_storage last = *(tinyparse_tree_cursor_storage *)cursor;
        bool found = false;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return tinyparse_tree_cursor_end_byte(cursor);
        do {
            if (!ta_trivia(ta_symbol(syntax, cursor))) {
                last = *(tinyparse_tree_cursor_storage *)cursor;
                found = true;
            }
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        *(tinyparse_tree_cursor_storage *)cursor = last;
        if (!found) return tinyparse_tree_cursor_end_byte(cursor);
    }
}

static ta_inferred ta_key_name(const ta_resolve_walk *walk, tinyparse_tree_cursor *key, bool keyed)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage tail = *(tinyparse_tree_cursor_storage *)key;
    uint32_t end = ta_trailing_end(syntax, (tinyparse_tree_cursor *)&tail);
    uint32_t begin = ta_leading_start(syntax, key);
    ta_grammar_symbol leaf = ta_symbol(syntax, key);
    uint32_t leaf_start = tinyparse_tree_cursor_start_byte(key), leaf_end = tinyparse_tree_cursor_end_byte(key);
    if (leaf_start != begin || leaf_start >= walk->text.length) return (ta_inferred){0};
    if (keyed && (leaf == TA_GRAMMAR_number || (leaf_end == leaf_start + 1 && walk->text.data[leaf_start] == '[')))
        return (ta_inferred){.computed = true, .found = true};
    if (leaf_end != end) return (ta_inferred){0};
    if (leaf == TA_GRAMMAR_string || leaf == TA_GRAMMAR_identifier || leaf == TA_GRAMMAR_identifier_name ||
        leaf == TA_GRAMMAR_private_property_identifier || ta_identifier_head(walk->text.data[leaf_start]))
        return (ta_inferred){.start = leaf_start, .found = true};
    return (ta_inferred){0};
}

static ta_inferred ta_inferred_name(const ta_resolve_walk *walk, ta_grammar_symbol symbol)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (symbol == TA_GRAMMAR_method_definition) {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return (ta_inferred){0};
        do {
            if (ta_symbol(syntax, cursor) == TA_GRAMMAR_method_head)
                return ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_name) ? ta_key_name(walk, cursor, true) : (ta_inferred){0};
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        return (ta_inferred){0};
    }
    if (symbol == TA_GRAMMAR_function_declaration) return (ta_inferred){0};
    ta_grammar_field key = TA_GRAMMAR_NO_FIELD;
    for (;;) {
        ta_grammar_field role = ta_field(syntax, cursor);
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return (ta_inferred){0};
        ta_grammar_symbol owner = ta_symbol(syntax, cursor);
        if (owner == TA_GRAMMAR_parenthesized_expression) continue;
        /* The node the parser keeps around an expression a comment precedes, = /\* c *\/ () => 0: an
         * assignment with no operator, which names nothing itself. */
        tinyparse_tree_cursor_storage operator = storage;
        if (owner == TA_GRAMMAR_assignment_expression && !ta_goto_field(syntax, (tinyparse_tree_cursor *)&operator, TA_GRAMMAR_FIELD_operator))
            continue;
        if (role != TA_GRAMMAR_FIELD_value && !(owner == TA_GRAMMAR_assignment_expression && role == TA_GRAMMAR_FIELD_right))
            return (ta_inferred){0};
        if (owner == TA_GRAMMAR_variable_declarator) key = TA_GRAMMAR_FIELD_name;
        else if (owner == TA_GRAMMAR_pair) key = TA_GRAMMAR_FIELD_key;
        else if (owner == TA_GRAMMAR_field_definition) key = TA_GRAMMAR_FIELD_property;
        else if (owner == TA_GRAMMAR_assignment_expression) key = TA_GRAMMAR_FIELD_left;
        else if (owner == TA_GRAMMAR_pattern_property || owner == TA_GRAMMAR_object_member) key = TA_GRAMMAR_FIELD_shorthand;
        else if (owner != TA_GRAMMAR_pattern_element && owner != TA_GRAMMAR_formal_parameter) return (ta_inferred){0};
        break;
    }
    if (key != TA_GRAMMAR_NO_FIELD ? !ta_goto_field(syntax, cursor, key) : !tinyparse_tree_cursor_goto_first_child(cursor))
        return (ta_inferred){0};
    ta_inferred name = ta_key_name(walk, cursor, key == TA_GRAMMAR_FIELD_key || key == TA_GRAMMAR_FIELD_property);
    /* __proto__: value sets the prototype and names nothing (13.2.5.5: no NamedEvaluation for it). */
    if (key == TA_GRAMMAR_FIELD_key && name.found && !name.computed) {
        ta_bytes text = {walk->text.data + name.start, tinyparse_tree_cursor_end_byte(cursor) - name.start};
        if (text.length >= 2 && (text.data[0] == '"' || text.data[0] == '\'')) text = (ta_bytes){text.data + 1, text.length - 2};
        if (ta_equal(text, ta_text("__proto__"))) return (ta_inferred){0};
    }
    return name;
}

static uint32_t ta_field_end(const ta_resolve_walk *walk, ta_grammar_field field)
{
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    return ta_goto_field(walk->request->syntax, cursor, field) ? tinyparse_tree_cursor_end_byte(cursor) : 0;
}

static uint32_t ta_field_start(const ta_resolve_walk *walk, ta_grammar_field field)
{
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    return ta_goto_field(walk->request->syntax, cursor, field) ? ta_leading_start(walk->request->syntax, cursor) : 0;
}

/* A class element: a method, a field or a static block that is a direct child of a class body. */
static bool ta_declare_element(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    tinyparse_tree_cursor_storage first = walk->storage;
    ta_resolved_element element = {.start = ta_leading_start(walk->request->syntax, (tinyparse_tree_cursor *)&first),
        .end = view->end};
    if (view->symbol == TA_GRAMMAR_class_static_block) {
        element.kind = TA_FIELD_BLOCK;
        element.value = ta_field_start(walk, TA_GRAMMAR_FIELD_body);
    } else if (view->symbol == TA_GRAMMAR_field_definition) {
        element.kind = TA_FIELD_INSTANCE;
        element.property = ta_field_start(walk, TA_GRAMMAR_FIELD_property);
        element.value = ta_field_start(walk, TA_GRAMMAR_FIELD_value);
        tinyparse_tree_cursor_storage storage = walk->storage;
        tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&storage;
        if (tinyparse_tree_cursor_goto_first_child(child)) do {
            if (tinyparse_tree_cursor_start_byte(child) >= element.property) break;
            if (ta_symbol(walk->request->syntax, child) == TA_GRAMMAR_kw_static) element.kind = TA_FIELD_STATIC;
        } while (tinyparse_tree_cursor_goto_next_sibling(child));
    }
    out->elements[out->element_count++] = element;
    return true;
}

/* ---- Shapes (docs/compiler.md, "Object shapes") ----
 * A binding's shape names its source node; the resolve walk asks a shape for the field a member
 * reads, by walking the source with an explicit stack of TA_LITERAL_FIELDS nodes and a budget of
 * TA_SHAPE_STEPS nodes, so a cyclic or diamond-shaped type ends. The fields a walk lists before it
 * stops (a node that is not a shape, a computed key, a spread) keep their ordinals. */
enum { TA_SHAPE_STEPS = 1024 };

/* The node a key names, found from the node storage holds on entry (a node near it, such as the
 * walk's): up to an ancestor that starts before the key's start (or the root), whose subtree holds
 * every node that starts there, then down through the child that holds its start. */
static bool ta_node_at(const ta_syntax *syntax, ta_node_key key, tinyparse_tree_cursor_storage *storage)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)storage;
    while ((tinyparse_tree_cursor_start_byte(cursor) >= key.start || tinyparse_tree_cursor_end_byte(cursor) <= key.start) &&
           tinyparse_tree_cursor_goto_parent(cursor)) {}
    for (;;) {
        if (tinyparse_tree_cursor_start_byte(cursor) == key.start && ta_symbol(syntax, cursor) == key.symbol) return true;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (tinyparse_tree_cursor_end_byte(cursor) <= key.start &&
               !(tinyparse_tree_cursor_start_byte(cursor) == key.start && ta_symbol(syntax, cursor) == key.symbol))
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        if (tinyparse_tree_cursor_start_byte(cursor) > key.start) return false;
    }
}

static ta_node_key ta_key_of(const ta_syntax *syntax, const tinyparse_tree_cursor *cursor)
{
    return (ta_node_key){tinyparse_tree_cursor_start_byte(cursor), (uint16_t)ta_symbol(syntax, cursor)};
}

static ta_bytes ta_cursor_text(const ta_resolve_walk *walk, const tinyparse_tree_cursor *cursor)
{
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
    return (ta_bytes){walk->text.data + start, tinyparse_tree_cursor_end_byte(cursor) - start};
}

/* Moves to the node's only child that is not trivia; false when it has none or more. */
static bool ta_only_child(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    tinyparse_tree_cursor_storage storage = *(tinyparse_tree_cursor_storage *)cursor;
    tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&storage;
    bool found = false;
    if (!tinyparse_tree_cursor_goto_first_child(child)) return false;
    do {
        if (ta_trivia(ta_symbol(syntax, child))) continue;
        if (found) return false;
        found = true;
        *(tinyparse_tree_cursor_storage *)cursor = storage;
    } while (tinyparse_tree_cursor_goto_next_sibling(child));
    return found;
}

static ta_shape_kind ta_shape_node_kind(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_object ? TA_SHAPE_LITERAL : TA_SHAPE_TYPE;
}

/* A field name a shape lists: an identifier name, or a string without escapes. A numeric name
 * (an array index orders before named keys), a computed key or an escaped string is not one. */
static bool ta_shape_key(const ta_resolve_walk *walk, tinyparse_tree_cursor *key, ta_bytes *name)
{
    const ta_syntax *syntax = walk->request->syntax;
    if (ta_symbol(syntax, key) == TA_GRAMMAR_property_key && !ta_only_child(syntax, key)) return false;
    ta_grammar_symbol symbol = ta_symbol(syntax, key);
    ta_bytes text = ta_cursor_text(walk, key);
    if (symbol == TA_GRAMMAR_string && text.length >= 2) text = (ta_bytes){text.data + 1, text.length - 2};
    else if (symbol != TA_GRAMMAR_identifier_name && symbol != TA_GRAMMAR_identifier) return false;
    for (size_t at = 0; symbol == TA_GRAMMAR_string && at < text.length; ++at)
        if (text.data[at] == '\\') return false;
    if (text.length == 0 || (text.data[0] >= '0' && text.data[0] <= '9')) return false;
    *name = text;
    return true;
}

/* A narrowing of a union by a discriminant field: `x.kind === "a"` or `case "a":` of `switch (x.kind)`
 * (field kind, literal "a" with its quotes); an empty field for none. */
typedef struct {
    ta_bytes field, literal;
} ta_discriminant;

/* The deepest union a shape's listing looks into (a union in a union's member is one deeper). */
enum { TA_UNION_DEPTH = 2 };

/* One question to a shape: the ordinal of a name, and the node of its value's shape; a union's
 * members are asked with the narrowing, at depth below TA_UNION_DEPTH. */
typedef struct {
    ta_bytes wanted;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t count, ordinal;
    ta_node_key value;
    ta_discriminant narrowed;
    uint32_t depth;
    bool literal_data; /* ta_shape_member found the original literal's data field, not a fallback. */
} ta_field_search;

static void ta_shape_field_found(ta_field_search *search, ta_bytes name, ta_node_key value)
{
    uint32_t slot = 0;
    while (slot < search->count && !ta_resolve_same_name(search->names[slot], name)) ++slot;
    if (slot == TA_LITERAL_FIELDS) return;
    if (slot == search->count) search->names[search->count++] = name;
    if (!ta_resolve_same_name(name, search->wanted)) return;
    if (search->ordinal == TA_RESOLVE_NONE) search->ordinal = slot;
    search->value = value; /* A later declaration (a derived interface) refines the value's type. */
}

/* The walk's stack: the nodes still to list, the next on top. */
typedef struct {
    tinyparse_tree_cursor_storage nodes[TA_LITERAL_FIELDS];
    uint32_t depth;
} ta_shape_stack;

/* One listing of a shape's source: the walk, the question and the stack. */
typedef struct {
    const ta_resolve_walk *walk;
    ta_field_search *search;
    ta_shape_stack *stack;
} ta_shape_listing;

static bool ta_shape_push(ta_shape_stack *stack, const tinyparse_tree_cursor *cursor)
{
    if (stack->depth == TA_LITERAL_FIELDS) return false;
    stack->nodes[stack->depth++] = *(const tinyparse_tree_cursor_storage *)cursor;
    return true;
}

/* Pushes the children of a node that have a symbol, last first, so the first is listed first. */
static bool ta_shape_push_children(const ta_shape_listing *listing, tinyparse_tree_cursor *cursor, ta_grammar_symbol symbol)
{
    const ta_syntax *syntax = listing->walk->request->syntax;
    ta_shape_stack *stack = listing->stack;
    if (!tinyparse_tree_cursor_goto_last_child(cursor)) return true;
    do {
        if (ta_symbol(syntax, cursor) == symbol && !ta_shape_push(stack, cursor)) return false;
    } while (tinyparse_tree_cursor_goto_previous_sibling(cursor));
    return true;
}

/* A type parameter's constraint, from the type name outward through the declarations that hold it. */
static bool ta_type_parameter(const ta_resolve_walk *walk, tinyparse_tree_cursor *cursor, ta_bytes name)
{
    const ta_syntax *syntax = walk->request->syntax;
    while (tinyparse_tree_cursor_goto_parent(cursor)) {
        tinyparse_tree_cursor_storage storage = *(tinyparse_tree_cursor_storage *)cursor;
        tinyparse_tree_cursor *parameter = (tinyparse_tree_cursor *)&storage;
        if (!ta_goto_field(syntax, parameter, TA_GRAMMAR_FIELD_type_parameters) ||
            !tinyparse_tree_cursor_goto_first_child(parameter)) continue;
        do {
            tinyparse_tree_cursor_storage at = storage;
            if (ta_symbol(syntax, parameter) != TA_GRAMMAR_type_parameter ||
                !ta_goto_field(syntax, (tinyparse_tree_cursor *)&at, TA_GRAMMAR_FIELD_name) ||
                !ta_resolve_same_name(ta_cursor_text(walk, (tinyparse_tree_cursor *)&at), name)) continue;
            at = storage;
            if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&at, TA_GRAMMAR_FIELD_constraint) ||
                !ta_goto_field(syntax, (tinyparse_tree_cursor *)&at, TA_GRAMMAR_FIELD_type)) return false;
            *(tinyparse_tree_cursor_storage *)cursor = at;
            return true;
        } while (tinyparse_tree_cursor_goto_next_sibling(parameter));
    }
    return false;
}

/* What a type name names: a type parameter's constraint, or the one alias or interface the source
 * declares under it (an interface's extends list and then its body). False for none or two. */
static bool ta_push_type_name(const ta_shape_listing *listing, const tinyparse_tree_cursor *at, ta_bytes name)
{
    const ta_resolve_walk *walk = listing->walk;
    ta_shape_stack *stack = listing->stack;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *(const tinyparse_tree_cursor_storage *)at;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (ta_type_parameter(walk, cursor, name)) return ta_shape_push(stack, cursor);
    const ta_type_declaration *found = NULL;
    for (uint32_t index = 0; index < walk->type_count; ++index) {
        if (!ta_resolve_same_name(walk->types[index].name, name)) continue;
        if (found) return false;
        found = &walk->types[index];
    }
    if (!found || !ta_node_at(syntax, found->node, &storage)) return false;
    if (found->node.symbol == TA_GRAMMAR_type_alias_declaration)
        return ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_value) && ta_shape_push(stack, cursor);
    tinyparse_tree_cursor_storage body = storage;
    if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&body, TA_GRAMMAR_FIELD_body) ||
        !ta_shape_push(stack, (tinyparse_tree_cursor *)&body)) return false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_extends_type_clause)
            return ta_shape_push_children(listing, cursor, TA_GRAMMAR_extends_type);
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* The type arguments of a generic type, at most two. */
static uint32_t ta_type_arguments(const ta_syntax *syntax, const tinyparse_tree_cursor *generic,
                                  tinyparse_tree_cursor_storage arguments[2])
{
    tinyparse_tree_cursor_storage storage = *(const tinyparse_tree_cursor_storage *)generic;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t count = 0;
    if (!ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_type_arguments) || !tinyparse_tree_cursor_goto_first_child(cursor))
        return 0;
    do {
        if (ta_symbol(syntax, cursor) != TA_GRAMMAR_type) continue;
        if (count == 2) return 3;
        arguments[count++] = storage;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return count;
}

/* Record's keys: a union of string literal types, each a field whose value is the second argument. */
static bool ta_record_fields(const ta_resolve_walk *walk, ta_field_search *search, tinyparse_tree_cursor_storage arguments[2])
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor *keys = (tinyparse_tree_cursor *)&arguments[0];
    ta_node_key value = ta_key_of(syntax, (tinyparse_tree_cursor *)&arguments[1]);
    if (!ta_only_child(syntax, keys) || ta_symbol(syntax, keys) != TA_GRAMMAR_conditional_or_type ||
        !ta_only_child(syntax, keys) || ta_symbol(syntax, keys) != TA_GRAMMAR_union_type ||
        !tinyparse_tree_cursor_goto_first_child(keys)) return false;
    do {
        if (ta_symbol(syntax, keys) != TA_GRAMMAR_intersection_type) continue;
        tinyparse_tree_cursor_storage storage = *(tinyparse_tree_cursor_storage *)keys;
        tinyparse_tree_cursor *key = (tinyparse_tree_cursor *)&storage;
        ta_bytes name;
        if (!ta_only_child(syntax, key) || ta_symbol(syntax, key) != TA_GRAMMAR_primary_type ||
            !ta_only_child(syntax, key) || ta_symbol(syntax, key) != TA_GRAMMAR_primary_type_head ||
            !ta_only_child(syntax, key) || ta_symbol(syntax, key) != TA_GRAMMAR_literal_type ||
            !ta_only_child(syntax, key) || ta_symbol(syntax, key) != TA_GRAMMAR_string || !ta_shape_key(walk, key, &name))
            return false;
        ta_shape_field_found(search, name, value);
    } while (tinyparse_tree_cursor_goto_next_sibling(keys));
    return true;
}

/* The fields of an object type or an object literal, in order; false where the listing stops. */
static bool ta_object_fields(const ta_resolve_walk *walk, ta_field_search *search, tinyparse_tree_cursor *object)
{
    const ta_syntax *syntax = walk->request->syntax;
    if (!tinyparse_tree_cursor_goto_first_child(object)) return true;
    do {
        ta_grammar_symbol member = ta_symbol(syntax, object);
        if (member != TA_GRAMMAR_object_type_member && member != TA_GRAMMAR_object_member) continue;
        tinyparse_tree_cursor_storage storage = *(tinyparse_tree_cursor_storage *)object;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
        if (!ta_only_child(syntax, cursor)) return false;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        ta_bytes name;
        ta_node_key value = {0};
        if (symbol == TA_GRAMMAR_method_signature || symbol == TA_GRAMMAR_index_signature ||
            (member == TA_GRAMMAR_object_type_member && symbol != TA_GRAMMAR_property_signature)) continue;
        if (member == TA_GRAMMAR_object_member && ta_field(syntax, cursor) == TA_GRAMMAR_FIELD_shorthand) {
            if (!ta_shape_key(walk, cursor, &name)) return false;
        } else if (symbol == TA_GRAMMAR_property_signature || symbol == TA_GRAMMAR_pair) {
            tinyparse_tree_cursor_storage key = storage;
            if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&key,
                               symbol == TA_GRAMMAR_pair ? TA_GRAMMAR_FIELD_key : TA_GRAMMAR_FIELD_name) ||
                !ta_shape_key(walk, (tinyparse_tree_cursor *)&key, &name)) return false;
            if (symbol == TA_GRAMMAR_pair && ta_equal(name, (ta_bytes){(const uint8_t *)"__proto__", 9})) return false;
            if (symbol == TA_GRAMMAR_pair ? ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_value) &&
                    ta_symbol(syntax, cursor) == TA_GRAMMAR_object
                : ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_type) && ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_type))
                value = ta_key_of(syntax, cursor);
        } else return false; /* A spread, a method or an accessor: the literal's later keys are not known. */
        ta_shape_field_found(search, name, value);
    } while (tinyparse_tree_cursor_goto_next_sibling(object));
    return true;
}

static void ta_shape_search(const ta_resolve_walk *walk, ta_node_key node, ta_field_search *search);

/* Whether a string's text, quotes and all, says what another's does: the same characters between
 * its quotes, whichever quotes. */
static bool ta_same_string(ta_bytes one, ta_bytes other)
{
    return one.length >= 2 && other.length >= 2 &&
        ta_equal((ta_bytes){one.data + 1, one.length - 2}, (ta_bytes){other.data + 1, other.length - 2});
}

/* Whether a union's member is the one a narrowing names: its discriminant field's type is the
 * narrowing's string literal. */
static bool ta_union_member_narrowed(const ta_resolve_walk *walk, ta_node_key member, const ta_field_search *search)
{
    ta_field_search discriminant = {.wanted = search->narrowed.field, .ordinal = TA_RESOLVE_NONE, .depth = search->depth + 1};
    ta_shape_search(walk, member, &discriminant);
    tinyparse_tree_cursor_storage value = walk->storage;
    return discriminant.ordinal != TA_RESOLVE_NONE && discriminant.value.symbol != TA_GRAMMAR_NO_SYMBOL &&
        ta_node_at(walk->request->syntax, discriminant.value, &value) &&
        ta_same_string(ta_cursor_text(walk, (tinyparse_tree_cursor *)&value), search->narrowed.literal);
}

/* A union's answer, which ends the listing: the member the narrowing names; without one, or when
 * no member is named, the ordinal every member gives alike. Fields listed before the union would
 * shift its members' ordinals: then none. */
static bool ta_union_fields(const ta_shape_listing *listing, const tinyparse_tree_cursor *union_type)
{
    const ta_resolve_walk *walk = listing->walk;
    ta_field_search *search = listing->search;
    const ta_syntax *syntax = walk->request->syntax;
    if (search->count != 0 || search->depth + 1 >= TA_UNION_DEPTH) return false;
    tinyparse_tree_cursor_storage storage = *(const tinyparse_tree_cursor_storage *)union_type;
    tinyparse_tree_cursor *member = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_first_child(member)) return false;
    uint32_t ordinal = TA_RESOLVE_NONE, members = 0;
    ta_node_key value = {0};
    bool alike = true;
    do {
        if (ta_symbol(syntax, member) != TA_GRAMMAR_intersection_type) continue;
        ta_node_key key = ta_key_of(syntax, member);
        ta_field_search asked = {.wanted = search->wanted, .ordinal = TA_RESOLVE_NONE, .narrowed = search->narrowed,
            .depth = search->depth + 1};
        ta_shape_search(walk, key, &asked);
        if (search->narrowed.field.length != 0 && asked.ordinal != TA_RESOLVE_NONE && ta_union_member_narrowed(walk, key, search)) {
            search->ordinal = asked.ordinal;
            search->value = asked.value;
            return false;
        }
        if (members++ == 0) {
            ordinal = asked.ordinal;
            value = asked.value;
        } else if (asked.ordinal != ordinal) alike = false;
    } while (tinyparse_tree_cursor_goto_next_sibling(member));
    if (alike && ordinal != TA_RESOLVE_NONE) {
        search->ordinal = ordinal;
        search->value = value;
    }
    return false;
}

/* Lists one node of a shape's source: its fields, or the nodes it stands for pushed on the stack.
 * False where the listing stops. */
static bool ta_shape_node(const ta_shape_listing *listing, tinyparse_tree_cursor *cursor)
{
    const ta_resolve_walk *walk = listing->walk;
    ta_field_search *search = listing->search;
    ta_shape_stack *stack = listing->stack;
    const ta_syntax *syntax = walk->request->syntax;
    switch (ta_symbol(syntax, cursor)) {
        case TA_GRAMMAR_union_type: {
            tinyparse_tree_cursor_storage members = *(tinyparse_tree_cursor_storage *)cursor;
            if (!ta_only_child(syntax, (tinyparse_tree_cursor *)&members)) return ta_union_fields(listing, cursor);
            return ta_shape_push(stack, (tinyparse_tree_cursor *)&members);
        }
        case TA_GRAMMAR_type: case TA_GRAMMAR_conditional_or_type:
        case TA_GRAMMAR_primary_type: case TA_GRAMMAR_primary_type_head:
            return ta_only_child(syntax, cursor) && ta_shape_push(stack, cursor);
        case TA_GRAMMAR_parenthesized_type:
            return ta_shape_push_children(listing, cursor, TA_GRAMMAR_type);
        case TA_GRAMMAR_intersection_type:
            return ta_shape_push_children(listing, cursor, TA_GRAMMAR_primary_type);
        case TA_GRAMMAR_object_type: case TA_GRAMMAR_object:
            return ta_object_fields(walk, search, cursor);
        case TA_GRAMMAR_type_identifier: case TA_GRAMMAR_extends_type: {
            tinyparse_tree_cursor_storage name = *(tinyparse_tree_cursor_storage *)cursor;
            if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&name, TA_GRAMMAR_FIELD_name) &&
                !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&name)) return false;
            return ta_push_type_name(listing, cursor, ta_cursor_text(walk, (tinyparse_tree_cursor *)&name));
        }
        case TA_GRAMMAR_generic_type: {
            tinyparse_tree_cursor_storage name = *(tinyparse_tree_cursor_storage *)cursor;
            if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&name, TA_GRAMMAR_FIELD_name)) return false;
            ta_bytes text = ta_cursor_text(walk, (tinyparse_tree_cursor *)&name);
            for (uint32_t index = 0; index < walk->type_count; ++index)
                if (ta_resolve_same_name(walk->types[index].name, text)) return ta_push_type_name(listing, cursor, text);
            tinyparse_tree_cursor_storage arguments[2];
            uint32_t count = ta_type_arguments(syntax, cursor, arguments);
            if (count == 2 && ta_equal(text, (ta_bytes){(const uint8_t *)"Record", 6}))
                return ta_record_fields(walk, search, arguments);
            if (count == 1 && (ta_equal(text, (ta_bytes){(const uint8_t *)"Partial", 7}) ||
                               ta_equal(text, (ta_bytes){(const uint8_t *)"Required", 8}) ||
                               ta_equal(text, (ta_bytes){(const uint8_t *)"Readonly", 8})))
                return ta_shape_push(stack, (tinyparse_tree_cursor *)&arguments[0]);
            return false;
        }
        default: return false;
    }
}

/* Asks a shape's source node for a name. */
static void ta_shape_search(const ta_resolve_walk *walk, ta_node_key node, ta_field_search *search)
{
    ta_shape_stack stack = {.nodes = {walk->storage}, .depth = 1};
    const ta_shape_listing listing = {walk, search, &stack};
    if (!ta_node_at(walk->request->syntax, node, &stack.nodes[0])) return;
    for (uint32_t budget = TA_SHAPE_STEPS; stack.depth != 0 && budget != 0; --budget) {
        tinyparse_tree_cursor_storage top = stack.nodes[--stack.depth];
        if (!ta_shape_node(&listing, (tinyparse_tree_cursor *)&top)) return;
    }
}

/* A new entry of the shapes table, one-based; 0 when the table is full (the read is not predicted). */
static uint32_t ta_add_shape(ta_resolve_walk *walk, ta_resolved_shape shape)
{
    ta_resolved_source *out = walk->out;
    if (out->shape_count == walk->shape_capacity) return 0;
    out->shapes[out->shape_count++] = shape;
    return out->shape_count;
}

static uint32_t ta_add_node_shape(ta_resolve_walk *walk, ta_node_key node, uint32_t fallback)
{
    return ta_add_shape(walk, (ta_resolved_shape){.start = node.start, .symbol = node.symbol,
        .kind = (uint8_t)ta_shape_node_kind(node.symbol), .fallback = fallback});
}

/* The host's layout for a binding: a parameter of the named top-level function, or a realm binding
 * when the function's name is empty. */
static const ta_tinyscript_record_layout *ta_host_layout(const ta_resolve_walk *walk, ta_bytes function_name, ta_bytes binding)
{
    const ta_tinyscript_compile_request *request = walk->request->compilation->request;
    for (uint32_t index = 0; index < request->layout_count; ++index) {
        const ta_tinyscript_record_layout *layout = &request->layouts[index];
        if (layout->source == walk->request->source && ta_equal((ta_bytes){layout->binding.data, layout->binding.length}, binding) &&
            ta_equal((ta_bytes){layout->function_name.data, layout->function_name.length}, function_name)) return layout;
    }
    return NULL;
}

/* A binding's shape, from its declaration: a variable's object literal (falling back to its
 * annotation) or annotation, a parameter's host layout (falling back to its annotation) or
 * annotation. The identifier under the cursor's binding target declares it. */
static uint32_t ta_binding_shape(ta_resolve_walk *walk, const ta_node_view *view)
{
    const ta_syntax *syntax = walk->request->syntax;
    if (view->parent != TA_GRAMMAR_binding_target) return 0;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || !tinyparse_tree_cursor_goto_parent(cursor)) return 0;
    ta_grammar_symbol declaration = ta_symbol(syntax, cursor);
    if (declaration != TA_GRAMMAR_variable_declarator && declaration != TA_GRAMMAR_formal_parameter) return 0;
    uint32_t shape = 0;
    tinyparse_tree_cursor_storage type = storage;
    if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&type, TA_GRAMMAR_FIELD_type) &&
        ta_goto_field(syntax, (tinyparse_tree_cursor *)&type, TA_GRAMMAR_FIELD_type))
        shape = ta_add_node_shape(walk, ta_key_of(syntax, (tinyparse_tree_cursor *)&type), 0);
    if (declaration == TA_GRAMMAR_variable_declarator) {
        if (ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_value) && ta_symbol(syntax, cursor) == TA_GRAMMAR_object)
            shape = ta_add_node_shape(walk, ta_key_of(syntax, cursor), shape);
        return shape;
    }
    /* A parameter of a top-level function declaration: the host's layout for it wins. */
    if (walk->function == TA_RESOLVE_NONE || walk->out->functions[walk->function].parent != TA_RESOLVE_NONE ||
        !tinyparse_tree_cursor_goto_parent(cursor) || !tinyparse_tree_cursor_goto_parent(cursor) ||
        ta_symbol(syntax, cursor) != TA_GRAMMAR_function_declaration ||
        !ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_name)) return shape;
    const ta_tinyscript_record_layout *host = ta_host_layout(walk, ta_cursor_text(walk, cursor), ta_node_text(walk, view));
    if (!host) return shape;
    uint32_t hosted = ta_add_shape(walk, (ta_resolved_shape){.kind = TA_SHAPE_HOST, .fallback = shape, .host = host});
    return hosted ? hosted : shape;
}

/* A realm binding's host shape, made once for the layout. */
static uint32_t ta_realm_shape(ta_resolve_walk *walk, ta_bytes name)
{
    const ta_tinyscript_record_layout *host = ta_host_layout(walk, (ta_bytes){0}, name);
    if (!host) return 0;
    for (uint32_t index = 0; index < walk->out->shape_count; ++index)
        if (walk->out->shapes[index].host == host && walk->out->shapes[index].fallback == 0) return index + 1;
    return ta_add_shape(walk, (ta_resolved_shape){.kind = TA_SHAPE_HOST, .host = host});
}

/* A shape's answer for a name: its ordinal (TA_RESOLVE_NONE when no shape on the chain lists it)
 * and the one-based shape of its value. A host layout gives the ordinal; the type behind it, the
 * value's shape. */
static ta_resolved_member ta_shape_member(ta_resolve_walk *walk, uint32_t shape, ta_field_search *question)
{
    ta_bytes name = question->wanted;
    ta_resolved_member member = {.ordinal = TA_RESOLVE_NONE};
    question->literal_data = false;
    for (uint32_t steps = 0; shape != 0 && steps < TA_LITERAL_FIELDS; ++steps) {
        const ta_resolved_shape entry = walk->out->shapes[shape - 1];
        shape = entry.fallback;
        if (entry.kind == TA_SHAPE_HOST) {
            for (uint32_t index = 0; index < entry.host->field_count && index < TA_LITERAL_FIELDS; ++index)
                if (member.ordinal == TA_RESOLVE_NONE &&
                    ta_equal((ta_bytes){entry.host->fields[index].data, entry.host->fields[index].length}, name))
                    member.ordinal = index;
            continue;
        }
        ta_field_search search = {.wanted = name, .ordinal = TA_RESOLVE_NONE, .narrowed = question->narrowed};
        ta_shape_search(walk, (ta_node_key){entry.start, entry.symbol}, &search);
        if (search.ordinal == TA_RESOLVE_NONE) continue;
        question->literal_data = steps == 0 && entry.kind == TA_SHAPE_LITERAL;
        if (member.ordinal == TA_RESOLVE_NONE) member.ordinal = search.ordinal;
        if (search.value.symbol != TA_GRAMMAR_NO_SYMBOL) member.nested = ta_add_node_shape(walk, search.value, 0);
        break;
    }
    return member;
}

/* Moves into parentheses, to the expression they hold; false when one holds none. */
static bool ta_unparenthesize(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    while (ta_symbol(syntax, cursor) == TA_GRAMMAR_parenthesized_expression) {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (ta_trivia(ta_symbol(syntax, cursor)) || ta_symbol(syntax, cursor) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
    return true;
}

/* The field of name an expression reads, `name.field` (in parentheses or not); empty for none. */
static ta_bytes ta_named_field(const ta_resolve_walk *walk, const tinyparse_tree_cursor *expression, ta_bytes name)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *(const tinyparse_tree_cursor_storage *)expression;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_bytes field = {0};
    if (!ta_unparenthesize(syntax, cursor)) return field;
    tinyparse_tree_cursor_storage head = storage;
    if (ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call || !ta_goto_field(syntax, (tinyparse_tree_cursor *)&head, TA_GRAMMAR_FIELD_head) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        !ta_resolve_same_name(ta_cursor_text(walk, (tinyparse_tree_cursor *)&head), name)) return field;
    tinyparse_tree_cursor *tail = (tinyparse_tree_cursor *)&head;
    while (tinyparse_tree_cursor_goto_next_sibling(tail)) {
        if (ta_trivia(ta_symbol(syntax, tail))) continue;
        tinyparse_tree_cursor_storage property = head, first = head;
        if (field.length != 0 || ta_symbol(syntax, tail) != TA_GRAMMAR_call_tail ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
            walk->text.data[ta_leading_start(syntax, (tinyparse_tree_cursor *)&first)] != '.') return (ta_bytes){0};
        field = ta_cursor_text(walk, (tinyparse_tree_cursor *)&property);
    }
    return field;
}

/* The narrowing a test makes of name: `name.field === "literal"` (or ==, either side); an empty
 * field for none. */
static ta_discriminant ta_narrowing_test(const ta_resolve_walk *walk, const tinyparse_tree_cursor *condition, ta_bytes name)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *(const tinyparse_tree_cursor_storage *)condition;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_discriminant narrowed = {0};
    if (!ta_unparenthesize(syntax, cursor)) return narrowed;
    tinyparse_tree_cursor_storage left = storage, right = storage, comparison = storage;
    if (ta_symbol(syntax, cursor) != TA_GRAMMAR_equality_expression ||
        !ta_goto_field(syntax, (tinyparse_tree_cursor *)&left, TA_GRAMMAR_FIELD_left) ||
        !ta_goto_field(syntax, (tinyparse_tree_cursor *)&right, TA_GRAMMAR_FIELD_right) ||
        !ta_goto_field(syntax, (tinyparse_tree_cursor *)&comparison, TA_GRAMMAR_FIELD_operator)) return narrowed;
    ta_bytes text = ta_cursor_text(walk, (tinyparse_tree_cursor *)&comparison);
    if (!ta_equal(text, ta_text("===")) && !ta_equal(text, ta_text("=="))) return narrowed;
    tinyparse_tree_cursor *member = (tinyparse_tree_cursor *)&left, *literal = (tinyparse_tree_cursor *)&right;
    if (ta_symbol(syntax, member) == TA_GRAMMAR_string) {
        member = (tinyparse_tree_cursor *)&right;
        literal = (tinyparse_tree_cursor *)&left;
    }
    if (ta_symbol(syntax, literal) != TA_GRAMMAR_string) return narrowed;
    narrowed.field = ta_named_field(walk, member, name);
    if (narrowed.field.length != 0) narrowed.literal = ta_cursor_text(walk, literal);
    return narrowed;
}

/* The innermost narrowing of name around the walk's node: the consequence of an if whose test
 * narrows it, or a case "literal": of a switch on name.field. Only a prediction: the read checks
 * the slot it is given. */
static ta_discriminant ta_narrowing(const ta_resolve_walk *walk, ta_bytes name)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_discriminant narrowed = {0};
    for (;;) {
        /* A cursor moved to its parent knows no field: the consequence is told by its start. */
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
        bool is_case = ta_symbol(syntax, cursor) == TA_GRAMMAR_switch_case;
        tinyparse_tree_cursor_storage at = storage;
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return narrowed;
        tinyparse_tree_cursor_storage consequence = storage;
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_if_statement &&
            ta_goto_field(syntax, (tinyparse_tree_cursor *)&consequence, TA_GRAMMAR_FIELD_consequence) &&
            tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&consequence) == start) {
            tinyparse_tree_cursor_storage condition = storage;
            if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&condition, TA_GRAMMAR_FIELD_condition) &&
                (narrowed = ta_narrowing_test(walk, (tinyparse_tree_cursor *)&condition, name)).field.length != 0) return narrowed;
        }
        tinyparse_tree_cursor_storage value = storage;
        if (is_case && ta_goto_field(syntax, (tinyparse_tree_cursor *)&at, TA_GRAMMAR_FIELD_value) &&
            ta_symbol(syntax, (tinyparse_tree_cursor *)&at) == TA_GRAMMAR_string &&
            tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&value) &&
            ta_symbol(syntax, (tinyparse_tree_cursor *)&value) == TA_GRAMMAR_switch_statement &&
            ta_goto_field(syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_value) &&
            (narrowed.field = ta_named_field(walk, (tinyparse_tree_cursor *)&value, name)).length != 0) {
            narrowed.literal = ta_cursor_text(walk, (tinyparse_tree_cursor *)&at);
            return narrowed;
        }
    }
}

/* Only a lone .name extraction initializing a variable can keep an object's contents private.
 * The member lookup must also find the field in the literal itself: a missing field may invoke
 * an inherited getter. Calls, aliases, writes, deletes and computed reads refuse the proof.
 * Check this reference's immediate chain during its resolve visit, never by rescanning a body. */
static bool ta_field_extraction(const ta_resolve_walk *walk, const ta_node_view *view)
{
    const ta_syntax *syntax = walk->request->syntax;
    if (view->parent != TA_GRAMMAR_member_or_call || view->field != TA_GRAMMAR_FIELD_head) return false;
    tinyparse_tree_cursor_storage chain = walk->storage, tail = walk->storage;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain)) return false;
    bool member = false;
    while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail)) {
        if (ta_trivia(ta_symbol(syntax, (tinyparse_tree_cursor *)&tail))) continue;
        tinyparse_tree_cursor_storage first = tail, property = tail;
        if (member || ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
            walk->text.data[ta_leading_start(syntax, (tinyparse_tree_cursor *)&first)] != '.') return false;
        member = true;
    }
    if (!member || ta_field(syntax, (tinyparse_tree_cursor *)&chain) != TA_GRAMMAR_FIELD_value ||
        !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain)) return false;
    return ta_symbol(syntax, (tinyparse_tree_cursor *)&chain) == TA_GRAMMAR_variable_declarator;
}

/* The members of a chain whose head is the name just referred to: each `.name` step whose receiver
 * has a shape that lists the name, up to the first that does not or the first call or index. The
 * head's own step is asked with the narrowing around it. */
static void ta_note_members(ta_resolve_walk *walk, const ta_node_view *view, uint32_t binding)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_source *out = walk->out;
    if (binding != TA_RESOLVE_NONE && !out->bindings[binding].field_contents_exposed && !ta_field_extraction(walk, view))
        out->bindings[binding].field_contents_exposed = true;
    if (view->parent != TA_GRAMMAR_member_or_call || view->field != TA_GRAMMAR_FIELD_head) return;
    uint32_t shape = binding != TA_RESOLVE_NONE ? out->bindings[binding].shape : ta_realm_shape(walk, ta_node_text(walk, view));
    if (binding != TA_RESOLVE_NONE && shape == 0) out->bindings[binding].field_contents_exposed = true;
    ta_discriminant narrowed = shape != 0 ? ta_narrowing(walk, ta_node_text(walk, view)) : (ta_discriminant){0};
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *tail = (tinyparse_tree_cursor *)&storage;
    while (shape != 0 && tinyparse_tree_cursor_goto_next_sibling(tail)) {
        if (ta_trivia(ta_symbol(syntax, tail))) continue;
        tinyparse_tree_cursor_storage property = storage;
        if (ta_symbol(syntax, tail) != TA_GRAMMAR_call_tail ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return;
        tinyparse_tree_cursor_storage first = storage;
        uint32_t dot = ta_leading_start(syntax, (tinyparse_tree_cursor *)&first);
        if (walk->text.data[dot] != '.') return; /* An optional step. */
        ta_field_search question = {.wanted = ta_cursor_text(walk, (tinyparse_tree_cursor *)&property), .narrowed = narrowed};
        narrowed = (ta_discriminant){0};
        ta_resolved_member member = ta_shape_member(walk, shape, &question);
        if (binding != TA_RESOLVE_NONE && !question.literal_data) out->bindings[binding].field_contents_exposed = true;
        if (member.ordinal == TA_RESOLVE_NONE) return;
        member.start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&property);
        out->members[out->member_count++] = member;
        shape = member.nested;
    }
}

typedef struct { uint8_t kind; uint32_t scope; } ta_declared;

/* The bucket of a name in a scope: a hash of the name's code points, escapes decoded as
 * ta_resolve_same_name decodes them, so names it finds the same share it. A name that does not
 * decode hashes its bytes: it is the same only as names equal to it byte for byte. */
static uint32_t ta_name_bucket(const ta_resolve_walk *walk, ta_bytes name, uint32_t scope)
{
    uint32_t hash = 2166136261u ^ scope;
    for (size_t at = 0; at < name.length;) {
        uint32_t point;
        if (!ta_identifier_point(name, &at, &point)) {
            hash = 2166136261u ^ scope;
            for (size_t byte = 0; byte < name.length; ++byte) hash = (hash ^ name.data[byte]) * 16777619u;
            break;
        }
        hash = (hash ^ point) * 16777619u;
    }
    return (hash ^ (hash >> 15)) & walk->bucket_mask;
}

static void ta_add_binding(ta_resolve_walk *walk, const ta_node_view *view, ta_declared declared)
{
    uint8_t kind = declared.kind;
    uint32_t scope = declared.scope;
    ta_resolved_source *out = walk->out;
    const ta_resolve_frame *frame = &walk->frames[walk->depth];
    /* Declarations of one enum in one scope merge: the first's binding is the enum's. */
    bool enumeration = view->parent == TA_GRAMMAR_enum_declaration;
    for (uint32_t other = out->scopes[scope].first_binding; enumeration && other != TA_RESOLVE_NONE; other = out->bindings[other].next)
        if (out->bindings[other].enumeration && ta_equal(out->bindings[other].name, ta_node_text(walk, view))) return;
    uint32_t index = out->binding_count++;
    out->bindings[index] = (ta_resolved_binding){.name = ta_node_text(walk, view), .start = view->start,
        .scope = scope, .next = out->scopes[scope].first_binding, .kind = kind, .for_head = frame->for_head,
        .pattern = view->parent == TA_GRAMMAR_pattern_property || frame->pattern, .enumeration = enumeration};
    if (!out->bindings[index].pattern) out->bindings[index].shape = ta_binding_shape(walk, view);
    out->scopes[scope].first_binding = index;
    uint32_t bucket = ta_name_bucket(walk, out->bindings[index].name, scope);
    for (uint32_t other = walk->buckets[bucket]; other != TA_RESOLVE_NONE; other = walk->chain[other]) {
        if (out->bindings[other].scope != scope ||
            !ta_resolve_same_name(out->bindings[other].name, out->bindings[index].name)) continue;
        out->bindings[other].redeclared = out->bindings[index].redeclared = true;
        break; /* Earlier declarations in this chain already share the flag. */
    }
    walk->chain[index] = walk->buckets[bucket];
    walk->buckets[bucket] = index;
}

static bool ta_resolve_trivia(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
        symbol == TA_GRAMMAR_block_comment || symbol == TA_GRAMMAR_html_comment;
}

/* A member/call target writes a property, not its head or computed keys. Erased TypeScript
 * non-null/instantiation tails alone still designate the head binding. */
static bool ta_write_through_chain(ta_resolve_walk *walk)
{
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    const ta_syntax *syntax = walk->request->syntax;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        if (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = storage;
        tinyparse_tree_cursor *token = (tinyparse_tree_cursor *)&first;
        if (!tinyparse_tree_cursor_goto_first_child(token)) return false;
        while (ta_resolve_trivia(ta_symbol(syntax, token)))
            if (!tinyparse_tree_cursor_goto_next_sibling(token)) return false;
        ta_grammar_symbol symbol = ta_symbol(syntax, token);
        if (symbol != TA_GRAMMAR_non_null_bang && symbol != TA_GRAMMAR_type_arguments_instantiation) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

/* The frame of a node just entered, from its parent's: the binding context it is under. */
static void ta_enter_context(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolve_frame *frame = &walk->frames[walk->depth];
    const ta_resolve_frame *parent = walk->depth ? &walk->frames[walk->depth - 1] : NULL;
    *frame = (ta_resolve_frame){.scope = TA_RESOLVE_NONE, .function = TA_RESOLVE_NONE};
    if (parent) {
        frame->context = parent->context;
        frame->for_head = parent->for_head;
        frame->pattern = parent->pattern;
        frame->write = parent->write;
    }
    ta_grammar_symbol symbol = view->symbol;
    if (ta_function_symbol(symbol) || ta_class_symbol(symbol) || symbol == TA_GRAMMAR_class_static_block ||
        ta_initializer_node(view)) {
        *frame = (ta_resolve_frame){.scope = TA_RESOLVE_NONE, .function = TA_RESOLVE_NONE};
    }
    frame->catch_parameter = parent ? parent->catch_parameter : TA_RESOLVE_NONE;
    frame->symbol = (uint16_t)symbol;
    /* Retain target context only through target structure. Keys, receivers and default RHSs are
     * reads; an assignment nested in any of them starts a fresh target context of its own. */
    if (view->parent == TA_GRAMMAR_assignment_expression)
        frame->write = view->field == TA_GRAMMAR_FIELD_left;
    if (view->parent == TA_GRAMMAR_for_in_of)
        frame->write = view->field == TA_GRAMMAR_FIELD_left;
    if (view->parent == TA_GRAMMAR_update_expression && view->field != TA_GRAMMAR_FIELD_argument) frame->write = false;
    if (symbol == TA_GRAMMAR_update_expression) {
        tinyparse_tree_cursor_storage operator = walk->storage;
        if (ta_goto_field(walk->request->syntax, (tinyparse_tree_cursor *)&operator, TA_GRAMMAR_FIELD_operator)) frame->write = true;
    }
    if (symbol == TA_GRAMMAR_property_key || symbol == TA_GRAMMAR_computed_property_name ||
        (symbol == TA_GRAMMAR_member_or_call && frame->write && !ta_write_through_chain(walk)) ||
        ((view->parent == TA_GRAMMAR_pattern_element || view->parent == TA_GRAMMAR_formal_parameter ||
          view->parent == TA_GRAMMAR_object_member) && view->field == TA_GRAMMAR_FIELD_value)) frame->write = false;
    if (view->parent == TA_GRAMMAR_pattern_property && view->field == TA_GRAMMAR_FIELD_value &&
        symbol != TA_GRAMMAR_pattern_element) frame->write = false;
    if (view->parent == TA_GRAMMAR_catch_clause && view->field == TA_GRAMMAR_FIELD_parameter) frame->catch_parameter = parent->scope;
    if (symbol == TA_GRAMMAR_variable_declaration || symbol == TA_GRAMMAR_variable_declaration_noterm)
        frame->declaration = 1 + TA_BIND_VAR;
    else if (symbol == TA_GRAMMAR_lexical_declaration || symbol == TA_GRAMMAR_lexical_declaration_noterm)
        frame->declaration = walk->text.data[view->start] == 'l' ? 1 + TA_BIND_LET : 1 + TA_BIND_CONST;
    else if (symbol == TA_GRAMMAR_for_in_of) {
        uint32_t kind = ta_field_start(walk, TA_GRAMMAR_FIELD_kind);
        tinyparse_tree_cursor_storage storage = walk->storage;
        frame->declaration = 0;
        if (ta_goto_field(walk->request->syntax, (tinyparse_tree_cursor *)&storage, TA_GRAMMAR_FIELD_kind))
            frame->declaration = walk->text.data[kind] == 'v' ? 1 + TA_BIND_VAR :
                walk->text.data[kind] == 'l' ? 1 + TA_BIND_LET : 1 + TA_BIND_CONST;
        else if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&storage) &&
                 ta_symbol(walk->request->syntax, (tinyparse_tree_cursor *)&storage) == TA_GRAMMAR_kw_await)
            frame->declaration = 1 + TA_BIND_CONST; /* await using, which the tree gives no kind field. */
    } else if (parent) frame->declaration = parent->declaration;
    if (view->parent == TA_GRAMMAR_variable_declarator) {
        frame->context = view->field == TA_GRAMMAR_FIELD_name ? parent->declaration : TA_CONTEXT_NONE;
        frame->pattern = false;
    } else if (view->parent == TA_GRAMMAR_for_in_of && view->field == TA_GRAMMAR_FIELD_left) {
        frame->context = parent->declaration;
        frame->for_head = true;
    } else if (symbol == TA_GRAMMAR_formal_parameters) {
        frame->context = 1 + TA_BIND_PARAMETER;
    } else if (view->parent == TA_GRAMMAR_catch_clause && view->field == TA_GRAMMAR_FIELD_parameter) {
        frame->context = 1 + TA_BIND_CATCH;
    } else if ((view->field == TA_GRAMMAR_FIELD_value &&
                (view->parent == TA_GRAMMAR_pattern_element || view->parent == TA_GRAMMAR_formal_parameter)) ||
               symbol == TA_GRAMMAR_computed_property_name) {
        frame->context = TA_CONTEXT_NONE; /* A default or a computed key is an expression. */
    }
    if (symbol == TA_GRAMMAR_array_pattern || symbol == TA_GRAMMAR_object_pattern) frame->pattern = true;
    if (view->parent == TA_GRAMMAR_for_in_of && view->field != TA_GRAMMAR_FIELD_left) frame->for_head = false;
}

/* A scope of kind the node opens, the walk's from here: the declare walk adds it, the resolve walk
 * steps past it in the same order. */
static void ta_open_scope(ta_resolve_walk *walk, const ta_node_view *view, uint32_t kind)
{
    ta_resolved_source *out = walk->out;
    uint32_t index;
    if (walk->phase == TA_WALK_DECLARE) {
        index = out->scope_count++;
        out->scopes[index] = (ta_resolved_scope){.start = view->start, .end = view->end, .symbol = (uint16_t)view->symbol,
            .kind = (uint8_t)kind, .parent = walk->scope, .function = walk->function, .first_binding = TA_RESOLVE_NONE};
    } else index = walk->scopes_seen++;
    walk->frames[walk->depth].scope = index;
    walk->scope = index;
}

static bool ta_open(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    ta_resolve_frame *frame = &walk->frames[walk->depth];
    ta_opening opening = ta_opens(view);
    /* An empty block, its braces alone, binds nothing: no scope, which lowering reads as none. */
    if (view->symbol == TA_GRAMMAR_statement_block && tinyparse_tree_cursor_child_count(ta_walk_cursor(walk)) == 2)
        opening.scope_kind = TA_RESOLVE_NONE;
    if (opening.function) {
        uint32_t index;
        if (walk->phase == TA_WALK_DECLARE) {
            index = out->function_count++;
            ta_resolved_function *fn = &out->functions[index];
            ta_inferred name = ta_function_symbol(view->symbol) ? ta_inferred_name(walk, view->symbol) : (ta_inferred){0};
            uint8_t form = view->symbol == TA_GRAMMAR_arrow_function ? TA_FORM_ARROW :
                view->symbol == TA_GRAMMAR_function_expression ? TA_FORM_FUNCTION :
                view->symbol == TA_GRAMMAR_function_declaration ? TA_FORM_DECLARATION :
                view->symbol == TA_GRAMMAR_method_definition ? TA_FORM_METHOD : TA_FORM_NONE;
            *fn = (ta_resolved_function){.start = view->start, .end = view->end, .symbol = (uint16_t)view->symbol,
                .form = form, .parameters = ta_field_start(walk, TA_GRAMMAR_FIELD_parameters),
                .parameters_end = ta_field_end(walk, TA_GRAMMAR_FIELD_parameters),
                .inferred_name = name.start, .computed_name = name.computed, .has_inferred_name = name.found,
                .initializer = view->parent == TA_GRAMMAR_variable_declarator && view->field == TA_GRAMMAR_FIELD_value,
                .parent = walk->function, .scope = out->scope_count};
        } else index = walk->functions_seen++;
        frame->function = index;
        walk->function = index;
    }
    if (opening.scope_kind != TA_RESOLVE_NONE) ta_open_scope(walk, view, opening.scope_kind);
    /* ShadowRealm's evaluate: the Script's let, const and class bind in a scope of the evaluation's
     * own inside the top level's (GetShadowRealmContext's lexEnv), its vars and functions at the top
     * level (ta_evaluation_scope). A module importValue loads binds all of its names there. */
    const ta_wrapped_function *wrapped = &walk->request->compilation->wrapped;
    if (opening.scope_kind == TA_SCOPE_MODULE && (wrapped->evaluation || wrapped->module_instance))
        ta_open_scope(walk, view, TA_SCOPE_BLOCK);
    if (walk->phase == TA_WALK_DECLARE && ta_class_symbol(view->symbol)) {
        ta_inferred name = ta_inferred_name(walk, view->symbol);
        out->classes[out->class_count++] = (ta_resolved_class){.start = view->start, .end = view->end,
            .body = ta_field_start(walk, TA_GRAMMAR_FIELD_body), .inferred_name = name.start,
            .computed_name = name.computed, .has_inferred_name = name.found,
            .declaration = view->symbol != TA_GRAMMAR_class_expression};
    }
    if (walk->phase == TA_WALK_DECLARE && view->parent == TA_GRAMMAR_class_body &&
        (view->symbol == TA_GRAMMAR_method_definition || view->symbol == TA_GRAMMAR_field_definition ||
         view->symbol == TA_GRAMMAR_class_static_block))
        return ta_declare_element(walk, view);
    return true;
}

/* What a type namespace holds: layout, and declarations of types only. */
static bool ta_type_namespace_leaf(ta_grammar_symbol symbol)
{
    switch (symbol) {
    case TA_GRAMMAR_Space: case TA_GRAMMAR_line_comment: case TA_GRAMMAR_block_comment:
    case TA_GRAMMAR_TOKEN_LEFT_BRACE: case TA_GRAMMAR_TOKEN_RIGHT_BRACE: case TA_GRAMMAR_TOKEN_SEMICOLON:
    case TA_GRAMMAR_semi: case TA_GRAMMAR_empty_statement: case TA_GRAMMAR_kw_namespace: case TA_GRAMMAR_kw_module:
    case TA_GRAMMAR_module_name: case TA_GRAMMAR_kw_export: case TA_GRAMMAR_type_alias_declaration:
    case TA_GRAMMAR_interface_declaration:
        return true;
    default:
        return false;
    }
}

bool ta_type_namespace(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage storage = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
    if (symbol != TA_GRAMMAR_internal_module && symbol != TA_GRAMMAR_module_declaration) return false;
    /* The namespace, its body, nested namespaces and export statements are entered; every other node
     * must declare a type. */
    for (uint32_t depth = 0;;) {
        symbol = ta_symbol(syntax, cursor);
        bool opens = symbol == TA_GRAMMAR_internal_module || symbol == TA_GRAMMAR_module_declaration ||
            symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_export_statement;
        if (!opens && !ta_type_namespace_leaf(symbol)) return false;
        if (opens && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        while (depth != 0 && !tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
        if (depth == 0) return true;
    }
}

/* A node the program does not run: an erased symbol's, or a type namespace. */
static bool ta_erased_node(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)node);
    return ta_erased_symbol(symbol) ||
        ((symbol == TA_GRAMMAR_internal_module || symbol == TA_GRAMMAR_module_declaration) && ta_type_namespace(syntax, node));
}

bool ta_resolve_same_name(ta_bytes left, ta_bytes right)
{
    if (ta_equal(left, right)) return true;
    /* Two names whose first bytes differ, neither an escape, differ in their first code point. */
    if (left.length != 0 && right.length != 0 && left.data[0] != right.data[0] && left.data[0] != '\\' && right.data[0] != '\\')
        return false;
    bool escaped = false;
    for (size_t at = 0; at < left.length && !escaped; ++at) escaped = left.data[at] == '\\';
    for (size_t at = 0; at < right.length && !escaped; ++at) escaped = right.data[at] == '\\';
    if (!escaped) return false;
    size_t left_at = 0;
    size_t right_at = 0;
    while (left_at < left.length && right_at < right.length) {
        uint32_t left_point;
        uint32_t right_point;
        if (!ta_identifier_point(left, &left_at, &left_point) ||
            !ta_identifier_point(right, &right_at, &right_point) || left_point != right_point)
            return false;
    }
    return left_at == left.length && right_at == right.length;
}

/* The binding a name at offset finds from the current scope outward, or TA_RESOLVE_NONE. In a
 * function's formal parameters only its parameters (and its own name) are in its scope: its body's
 * declarations are in environments the parameter list does not see (10.2.11 steps 27 and 28). */
static uint32_t ta_lookup(const ta_resolve_walk *walk, ta_bytes name, uint32_t at)
{
    const ta_resolved_source *out = walk->out;
    for (uint32_t scope = walk->scope; scope != TA_RESOLVE_NONE; scope = out->scopes[scope].parent) {
        const ta_resolved_scope *entry = &out->scopes[scope];
        bool in_parameters = entry->kind == TA_SCOPE_FUNCTION && entry->function != TA_RESOLVE_NONE &&
            out->functions[entry->function].scope == scope && out->functions[entry->function].parameters != 0 &&
            at >= out->functions[entry->function].parameters && at < out->functions[entry->function].parameters_end;
        bool in_catch = entry->kind == TA_SCOPE_CATCH && walk->frames[walk->depth].catch_parameter == scope;
        if (entry->first_binding == TA_RESOLVE_NONE) continue;
        for (uint32_t b = walk->buckets[ta_name_bucket(walk, name, scope)]; b != TA_RESOLVE_NONE; b = walk->chain[b])
            if (out->bindings[b].scope == scope && ta_resolve_same_name(out->bindings[b].name, name) &&
                (!in_parameters || out->bindings[b].kind == TA_BIND_PARAMETER || out->bindings[b].kind == TA_BIND_SELF) &&
                (!in_catch || out->bindings[b].kind == TA_BIND_CATCH)) return b;
    }
    return TA_RESOLVE_NONE;
}

/* All name references, including the keyword-spelled undefined, share capture and write facts. */
static uint32_t ta_note_reference(ta_resolve_walk *walk, const ta_node_view *view, uint32_t binding)
{
    ta_resolved_source *out = walk->out;
    uint32_t index = out->reference_count++;
    out->references[index] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function};
    if (binding != TA_RESOLVE_NONE) {
        if (out->scopes[out->bindings[binding].scope].function != walk->function) out->bindings[binding].captured = true;
        if (walk->frames[walk->depth].write) out->bindings[binding].assigned = true;
    }
    return index;
}

/* A call whose callee is the identifier just referred to: the head of a member_or_call whose first
 * tail is a call (through parentheses), or a new expression's constructor. */
static void ta_note_call(ta_resolve_walk *walk, const ta_node_view *view, uint32_t reference)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_call call = {.start = view->start, .function = walk->function, .reference = reference};
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (view->parent == TA_GRAMMAR_new_expression) {
        if (view->field != TA_GRAMMAR_FIELD_constructor) return;
        call.construct = true;
    } else {
        ta_grammar_field role = view->field;
        while (tinyparse_tree_cursor_goto_parent(cursor)) {
            ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
            if (symbol != TA_GRAMMAR_parenthesized_expression && symbol != TA_GRAMMAR_expression_sequence) break;
            /* Trivia can keep a single-expression sequence node in the tree. A comma loses the
             * reference, unlike parentheses, so only one non-trivia child is transparent. */
            if (symbol == TA_GRAMMAR_expression_sequence) {
                tinyparse_tree_cursor_storage children = storage;
                tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&children;
                uint32_t expressions = 0;
                if (!tinyparse_tree_cursor_goto_first_child(child)) return;
                do {
                    if (!ta_resolve_trivia(ta_symbol(syntax, child)) && ++expressions > 1) return;
                } while (tinyparse_tree_cursor_goto_next_sibling(child));
                if (expressions != 1) return;
            }
            role = ta_field(syntax, cursor);
        }
        if (ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call || role != TA_GRAMMAR_FIELD_head) return;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return;
        while (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
        tinyparse_tree_cursor_storage tail = storage;
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_template)) call.tagged = true;
        else if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_arguments)) return;
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            while (ta_resolve_trivia(ta_symbol(syntax, cursor)))
                if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
            call.optional = ta_symbol(syntax, cursor) == TA_GRAMMAR_TOKEN_QUESTION_DOT;
        }
    }
    call.direct_eval = !call.construct && !call.optional && !call.tagged &&
        walk->out->references[reference].binding == TA_RESOLVE_NONE &&
        ta_resolve_same_name(ta_node_text(walk, view), ta_text("eval"));
    walk->out->calls[walk->out->call_count++] = call;
}

static bool ta_identifier_node(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name ||
           symbol == TA_GRAMMAR_private_property_identifier;
}

/* A private name (15.7.1, PrivateEnvironment): declared by the key of a field, a method or an
 * accessor of a class body, in the class's scope, once for a getter and a setter of one name; any
 * other #x (the pair's second key too) is a reference, found in the classes around it. A binding like any other, so the
 * methods capture the names they use. */
static void ta_visit_private(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    ta_bytes name = ta_node_text(walk, view);
    /* A key: the property_key of a method's head or of a field. */
    bool key = false;
    tinyparse_tree_cursor_storage holder = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&holder;
    if (view->parent == TA_GRAMMAR_property_key && tinyparse_tree_cursor_goto_parent(cursor) &&
        tinyparse_tree_cursor_goto_parent(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(walk->request->syntax, cursor);
        key = symbol == TA_GRAMMAR_method_head || symbol == TA_GRAMMAR_field_definition;
    }
    if (walk->phase == TA_WALK_DECLARE) {
        if (!key) return;
        uint32_t scope = walk->scope;
        while (scope != TA_RESOLVE_NONE && out->scopes[scope].kind != TA_SCOPE_CLASS) scope = out->scopes[scope].parent;
        if (scope == TA_RESOLVE_NONE) return;
        for (uint32_t b = out->scopes[scope].first_binding; b != TA_RESOLVE_NONE; b = out->bindings[b].next)
            if (ta_equal(out->bindings[b].name, name)) return;
        ta_add_binding(walk, view, (ta_declared){TA_BIND_CONST, scope});
        return;
    }
    /* The declaring key; a second accessor's key refers to the name its pair declared. */
    uint32_t binding = ta_lookup(walk, name, view->start);
    if (key && binding != TA_RESOLVE_NONE && out->bindings[binding].start == view->start) return;
    (void)ta_note_reference(walk, view, binding);
}

/* undefined, which the grammar keeps as a keyword, refers to a binding of that name when one is in
 * scope (function f(undefined), let undefined): a reference like an identifier's. Otherwise it is
 * the global's constant and no reference. */
static void ta_visit_undefined(ta_resolve_walk *walk, const ta_node_view *view)
{
    uint32_t binding = ta_lookup(walk, ta_text("undefined"), view->start);
    if (binding == TA_RESOLVE_NONE) return;
    uint32_t reference = ta_note_reference(walk, view, binding);
    ta_note_call(walk, view, reference);
    ta_note_members(walk, view, binding);
}

/* A tagged template in eval / new Function (linked.c) caches its template object in the per-call
 * $tinyscript$templates array declared in main(), capturing it into any nested function. */
static void ta_visit_template_site(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    uint32_t binding = ta_lookup(walk, ta_text("$tinyscript$templates"), view->start);
    if (binding == TA_RESOLVE_NONE) return;
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function};
    if (out->scopes[out->bindings[binding].scope].function != walk->function) out->bindings[binding].captured = true;
}

/* import() in a direct eval's code calls the importer its caller passed, $tinyscript$import, which the
 * code's wrapper declares among the caller's names (linked.c), capturing it into any nested function. */
static void ta_visit_eval_import(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (!walk->request->compilation->wrapped.direct) return;
    ta_resolved_source *out = walk->out;
    uint32_t binding = ta_lookup(walk, ta_text("$tinyscript$import"), view->start);
    if (binding == TA_RESOLVE_NONE) return;
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function};
    if (out->scopes[out->bindings[binding].scope].function != walk->function) out->bindings[binding].captured = true;
}

static bool ta_await_as_call(const ta_syntax *syntax, tinyparse_tree_cursor_storage node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node;
    return ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_argument) &&
        ta_symbol(syntax, cursor) == TA_GRAMMAR_parenthesized_expression;
}

static void ta_visit_await_call(ta_resolve_walk *walk, const ta_node_view *view)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage parent = walk->storage;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent) || !ta_await_as_call(syntax, parent)) return;
    ta_resolved_source *out = walk->out;
    uint32_t binding = ta_lookup(walk, ta_text("await"), view->start);
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function};
    if (binding != TA_RESOLVE_NONE && out->scopes[out->bindings[binding].scope].function != walk->function)
        out->bindings[binding].captured = true;
}

/* The name of the function CreateDynamicFunction makes (20.2.1.1.1): its source text says
 * "function anonymous(", but the function is parsed as an anonymous FunctionExpression and only then
 * named, so the name binds nothing in its body and refers to nothing (linked.c's head). It is the one
 * function expression's name before the wrapper's parameters. */
static bool ta_dynamic_function_name(const ta_resolve_walk *walk, const ta_node_view *view)
{
    const ta_wrapped_function *wrapped = &walk->request->compilation->wrapped;
    return wrapped->sloppy_this && walk->request->source == 0 && view->field == TA_GRAMMAR_FIELD_name &&
        view->parent == TA_GRAMMAR_function_expression && view->start < wrapped->parameters_open;
}

static void ta_visit_identifier(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (view->symbol == TA_GRAMMAR_private_property_identifier) {
        ta_visit_private(walk, view);
        return;
    }
    if (ta_dynamic_function_name(walk, view)) return;
    ta_resolved_source *out = walk->out;
    uint32_t scope;
    uint8_t declared = TA_CONTEXT_NONE;
    if (view->symbol == TA_GRAMMAR_identifier) declared = ta_declares(walk, view, &scope);
    else if (ta_import_name(walk, view)) { declared = 1 + TA_BIND_IMPORT; scope = walk->scope; }
    if (walk->phase == TA_WALK_DECLARE) {
        /* Strict code binds neither eval nor arguments (13.1.1): a declaration, a parameter, a function's
         * or a class's name, an import, by their code points. */
        ta_bytes text = ta_node_text(walk, view);
        if (declared != TA_CONTEXT_NONE &&
            (ta_resolve_same_name(text, ta_text("eval")) || ta_resolve_same_name(text, ta_text("arguments")))) {
            ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
                "Unexpected eval or arguments in strict mode", walk->request->source, view->start, {0}});
            return;
        }
        if (declared != TA_CONTEXT_NONE) ta_add_binding(walk, view, (ta_declared){(uint8_t)(declared - 1), scope});
        /* A class declaration's name is bound twice (15.7.14 steps 3 and 5): in the scope around it,
         * and inside the class, immutable, as a class expression's own name. The inner binding
         * starts a byte into the name, so a declaration's start finds the outer one. */
        if (declared == 1 + TA_BIND_CLASS) {
            ta_add_binding(walk, view, (ta_declared){TA_BIND_SELF, walk->scope});
            ++walk->out->bindings[walk->out->binding_count - 1].start;
        }
        return;
    }
    /* A later declaration of an enum refers to the first's binding; a const enum's name to nothing. */
    if (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_enum_declaration) {
        if (declared == TA_CONTEXT_NONE) return;
        uint32_t first = ta_lookup(walk, ta_node_text(walk, view), view->start);
        if (first != TA_RESOLVE_NONE && out->bindings[first].start != view->start)
            out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = first, .function = walk->function};
        return;
    }
    /* A var a catch clause's parameter shadows (Annex B.3.4, catch (e) { var e = 1; }): the
     * declaration names the function's variable, but its initializer and a for-in's or for-of's
     * turns write the parameter, which the identifier refers to as well. */
    if (declared == 1 + TA_BIND_VAR) {
        uint32_t caught = ta_lookup(walk, ta_node_text(walk, view), view->start);
        if (caught != TA_RESOLVE_NONE && out->bindings[caught].kind == TA_BIND_CATCH && !out->bindings[caught].pattern)
            out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = caught, .function = walk->function};
        return;
    }
    if (declared != TA_CONTEXT_NONE || view->symbol != TA_GRAMMAR_identifier || ta_label(view)) return;
    uint32_t binding = ta_lookup(walk, ta_node_text(walk, view), view->start);
    uint32_t index = ta_note_reference(walk, view, binding);
    ta_note_call(walk, view, index);
    ta_note_members(walk, view, binding);
}

/* A type alias or an interface the declare walk keeps for the shapes its name finds. */
static void ta_declare_type(ta_resolve_walk *walk, const ta_node_view *view)
{
    tinyparse_tree_cursor_storage name = walk->storage;
    if (!ta_goto_field(walk->request->syntax, (tinyparse_tree_cursor *)&name, TA_GRAMMAR_FIELD_name)) return;
    walk->types[walk->type_count++] = (ta_type_declaration){ta_cursor_text(walk, (tinyparse_tree_cursor *)&name),
        {view->start, (uint16_t)view->symbol}};
}

/* Whether the function node under the cursor is async: a kw_async among its children before its
 * parameters, or among its method_head's (a method's async comes before its name there). */
static bool ta_async_function(const ta_syntax *syntax, tinyparse_tree_cursor_storage node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node;
    for (bool more = tinyparse_tree_cursor_goto_first_child(cursor); more; more = tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_async) return true;
        if (symbol == TA_GRAMMAR_formal_parameters || symbol == TA_GRAMMAR_statement_block) return false;
        if (symbol == TA_GRAMMAR_method_head) {
            tinyparse_tree_cursor_storage head = node;
            tinyparse_tree_cursor *part = (tinyparse_tree_cursor *)&head;
            for (bool inner = tinyparse_tree_cursor_goto_first_child(part); inner; inner = tinyparse_tree_cursor_goto_next_sibling(part))
                if (ta_symbol(syntax, part) == TA_GRAMMAR_kw_async) return true;
        }
    }
    return false;
}

/* Whether code at the cursor reserves await: an async function's parameters and body, or a class
 * static block's statements (15.7.1). A non-async arrow's parameters inherit it, its body does not:
 * ConciseBody is [~Await] (15.3), and the static block's early error does not cross function
 * boundaries (15.7.1, ContainsAwait); any other function ends the search. A class field's
 * initializer is evaluated as a method of its own (15.7.10): await is no keyword there. */
static bool ta_await_reserved_here(const ta_resolve_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    /* A function declaration's own name is bound around it: it is checked from outside the function. */
    bool declared_name = ta_field(syntax, cursor) == TA_GRAMMAR_FIELD_name;
    for (ta_grammar_symbol from = ta_symbol(syntax, cursor);;) {
        ta_grammar_field below = ta_field(syntax, cursor);
        if (!tinyparse_tree_cursor_goto_parent(cursor)) break;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_field_definition && below == TA_GRAMMAR_FIELD_value) return false;
        bool through_body = symbol == TA_GRAMMAR_arrow_function && from == TA_GRAMMAR_arrow_body;
        from = symbol;
        if (declared_name && symbol == TA_GRAMMAR_function_declaration) { declared_name = false; continue; }
        declared_name = false;
        if (symbol == TA_GRAMMAR_class_static_block) return true;
        bool function = symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_arrow_function;
        if (!function) continue;
        if (ta_async_function(syntax, storage)) return true;
        if (symbol != TA_GRAMMAR_arrow_function || through_body) return false;
    }
    return false;
}

/* Module code reserves await (13.1.1 and 16.2.1.1): no identifier of a module is spelled await,
 * bound or referred to. A classic script's await is an ordinary identifier outside async code and
 * class static blocks, where the grammar reads it as an await expression or it is an early error. */
static bool ta_module_await(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE) return false;
    if (view->symbol != TA_GRAMMAR_identifier && !(view->symbol == TA_GRAMMAR_identifier_name && ta_import_name(walk, view)))
        return false;
    /* By its code points: \u0061wait is await too (12.7.1), reserved where await is. */
    if (!ta_resolve_same_name(ta_node_text(walk, view), ta_text("await"))) return false;
    if (!walk->module && !ta_await_reserved_here(walk)) return false;
    ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID,
        (ta_tinyscript_diagnostic){walk->module ? "await is a reserved word in module code" : "await is reserved in async functions and class static blocks", walk->request->source, view->start, {0}});
    return true;
}

/* A rest parameter is the list's last, with no comma after it (15.1, FormalParameters: a
 * FunctionRestParameter ends the list; the grammar's trailing comma follows only a FormalParameter). */
static bool ta_rest_comma(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE || view->symbol != TA_GRAMMAR_formal_parameters) return false;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage child = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool rest = false;
    for (bool more = tinyparse_tree_cursor_goto_first_child(cursor); more; more = tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_TOKEN_COMMA && rest) {
            ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
                "a rest parameter must be last, with no comma after it", walk->request->source, tinyparse_tree_cursor_start_byte(cursor), {0}});
            return true;
        }
        if (symbol == TA_GRAMMAR_rest_parameter) rest = true;
        else if (symbol == TA_GRAMMAR_formal_parameter) {
            tinyparse_tree_cursor_storage inner = child;
            rest = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner) &&
                (ta_symbol(syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_rest_pattern ||
                 ta_symbol(syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_rest_parameter);
        }
    }
    return false;
}

/* super.x and super[x] (13.3.7) only where a home object is: a method's parameters and body, a
 * field's initializer or a static block, arrows inheriting theirs (15.2.1, 15.7.1 early errors: a
 * FunctionBody, FormalParameters or Script that Contains SuperProperty). A computed key belongs to
 * the code around its method or field. super(...) is the class lowering's (lower-tree-class.c). */
static bool ta_super_property(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE || view->symbol != TA_GRAMMAR_kw_super) return false;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    /* Its tail: a property or an index, not a call. */
    tinyparse_tree_cursor_storage tail = walk->storage;
    if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) return false;
    tinyparse_tree_cursor_storage first = tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_arguments) return false;
    for (;;) {
        ta_grammar_field from = ta_field(syntax, cursor);
        if (!tinyparse_tree_cursor_goto_parent(cursor)) break;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_class_static_block) return false;
        if (symbol == TA_GRAMMAR_method_definition &&
            (from == TA_GRAMMAR_FIELD_parameters || from == TA_GRAMMAR_FIELD_body)) return false;
        if (symbol == TA_GRAMMAR_field_definition && from == TA_GRAMMAR_FIELD_value) return false;
        if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression) break;
    }
    /* A direct eval's own code has its caller's super, when the caller passed one (lower-tree-function.c). */
    const ta_wrapped_function *wrapped = &walk->request->compilation->wrapped;
    if (wrapped->direct && tinyparse_tree_cursor_start_byte(cursor) == wrapped->function_start) return false;
    ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
        "'super' keyword unexpected here", walk->request->source, view->start, {0}});
    return true;
}

/* An await expression belongs to the nearest function, an arrow included, which must be async, or
 * to the module's top level; a class static block's statements are never async (15.7.1). A method's
 * computed key belongs to the code around the method. A field's initializer is left to its lowering. */
static bool ta_misplaced_await(ta_resolve_walk *walk, const ta_node_view *view)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (ta_grammar_symbol from = view->symbol;;) {
        ta_grammar_field field = ta_field(syntax, cursor);
        if (!tinyparse_tree_cursor_goto_parent(cursor)) break;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor), below = from;
        from = symbol;
        /* A field's initializer is no await context (15.7.1: an early error); its computed key is its class's. */
        if (symbol == TA_GRAMMAR_field_definition && field == TA_GRAMMAR_FIELD_value) {
            ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
                "await in a class field's initializer", walk->request->source, view->start, {0}});
            return true;
        }
        if (symbol == TA_GRAMMAR_field_definition) continue;
        if (symbol == TA_GRAMMAR_method_definition && below == TA_GRAMMAR_method_head) continue;
        bool function = symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_arrow_function;
        if (symbol != TA_GRAMMAR_class_static_block && !function) continue;
        if (function && ta_async_function(syntax, storage)) return false;
        if (function && ta_await_as_call(syntax, walk->storage)) return false;
        ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
            "await outside an async function", walk->request->source, view->start, {0}});
        return true;
    }
    return false;
}

/* A private name is no binding pattern's key and no for-in or for-of target: the grammar has
 * neither (14.3.3, 14.7.5), though this parser reads both. */
static bool ta_misplaced_private(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE || view->symbol != TA_GRAMMAR_private_property_identifier) return false;
    bool misplaced = view->parent == TA_GRAMMAR_for_in_of && view->field == TA_GRAMMAR_FIELD_left;
    if (view->parent == TA_GRAMMAR_property_key) {
        tinyparse_tree_cursor_storage storage = walk->storage;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
        misplaced = tinyparse_tree_cursor_goto_parent(cursor) && tinyparse_tree_cursor_goto_parent(cursor) &&
            ta_symbol(walk->request->syntax, cursor) == TA_GRAMMAR_pattern_property;
    }
    if (!misplaced) return false;
    ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
        "a private name as a destructuring key or a for-in or for-of target", walk->request->source, view->start, {0}});
    return true;
}

/* A yield or an await expression in a function's parameters (15.5.1, 15.6.1, 15.8.1, 15.9.1:
 * FormalParameters Contains YieldExpression or AwaitExpression): an early error. Contains does not
 * look into a function nested in them, an arrow's body included (an arrow's own parameters are its
 * formal parameters, met first). */
static bool ta_parameter_suspension(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE) return false;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    bool await = false;
    if (view->symbol == TA_GRAMMAR_prefixed_unary_expression) {
        tinyparse_tree_cursor_storage operator = walk->storage;
        await = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&operator) &&
            ta_symbol(syntax, (tinyparse_tree_cursor *)&operator) == TA_GRAMMAR_kw_await;
    }
    if (view->symbol != TA_GRAMMAR_yield_expression && !await) return false;
    while (tinyparse_tree_cursor_goto_parent(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_formal_parameters) {
            ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
                await ? "await in a function's parameters" : "yield in a function's parameters", walk->request->source, view->start, {0}});
            return true;
        }
        if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_arrow_function ||
            symbol == TA_GRAMMAR_class_static_block || symbol == TA_GRAMMAR_field_definition) break;
    }
    return await && ta_misplaced_await(walk, view);
}

/* for await (14.7.5): only of a for-of head, and only in an async function's body, an async arrow's,
 * or a module's top level (ForInOfStatement's [+Await] parameter); in a Script, eval code, a function
 * that is not async or a class static block, an early error. A misplaced await expression's check
 * decides inside functions. */
static bool ta_misplaced_for_await(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE || view->symbol != TA_GRAMMAR_kw_await || view->parent != TA_GRAMMAR_for_statement) return false;
    tinyparse_tree_cursor_storage head = walk->storage;
    while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&head) &&
           ta_symbol(walk->request->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_for_in_of &&
           ta_symbol(walk->request->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_for_classic) {}
    tinyparse_tree_cursor_storage operator = head;
    bool of = ta_symbol(walk->request->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_for_in_of &&
        ta_goto_field(walk->request->syntax, (tinyparse_tree_cursor *)&operator, TA_GRAMMAR_FIELD_operator) &&
        ta_symbol(walk->request->syntax, (tinyparse_tree_cursor *)&operator) == TA_GRAMMAR_kw_of;
    if (!of) {
        ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
            "for await takes only an of head", walk->request->source, view->start, {0}});
        return true;
    }
    if (ta_misplaced_await(walk, view)) return true;
    if (walk->module) return false;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    while (tinyparse_tree_cursor_goto_parent(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(walk->request->syntax, cursor);
        if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_arrow_function) return false;
    }
    ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
        "for await outside an async function", walk->request->source, view->start, {0}});
    return true;
}

/* An expression statement that begins with { (14.5: ExpressionStatement's lookahead excludes it). The
 * grammar tries a block first and reads { a(){} } as an object literal when the block fails. */
static bool ta_brace_statement(ta_resolve_walk *walk, const ta_node_view *view)
{
    if (walk->phase != TA_WALK_DECLARE || view->symbol != TA_GRAMMAR_expression_statement) return false;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    for (bool more = tinyparse_tree_cursor_goto_first_child(cursor); more;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (ta_trivia(symbol)) more = tinyparse_tree_cursor_goto_next_sibling(cursor);
        else if (symbol == TA_GRAMMAR_TOKEN_LEFT_BRACE) {
            ta_fail(walk->request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
                "an expression statement cannot begin with {", walk->request->source, view->start, {0}});
            return true;
        } else more = tinyparse_tree_cursor_goto_first_child(cursor);
    }
    return false;
}

/* A let, const or using declaration, a class or a function where a statement stands alone: the body
 * of a loop, a label or a with, an if's consequence or an else's alternative. */
static bool ta_lone_declaration(const ta_node_view *view)
{
    ta_grammar_symbol symbol = view->symbol, parent = view->parent;
    if (symbol != TA_GRAMMAR_lexical_declaration && symbol != TA_GRAMMAR_class_declaration &&
        symbol != TA_GRAMMAR_abstract_class_declaration && symbol != TA_GRAMMAR_function_declaration) return false;
    if (parent == TA_GRAMMAR_for_statement || parent == TA_GRAMMAR_while_statement || parent == TA_GRAMMAR_do_statement ||
        parent == TA_GRAMMAR_labeled_statement || parent == TA_GRAMMAR_with_statement) return view->field == TA_GRAMMAR_FIELD_body;
    if (parent == TA_GRAMMAR_if_statement) return view->field == TA_GRAMMAR_FIELD_consequence;
    return parent == TA_GRAMMAR_else_clause && view->field == TA_GRAMMAR_FIELD_alternative;
}

static bool ta_enter(ta_resolve_walk *walk)
{
    ta_node_view view = ta_view(walk);
    if (ta_module_await(walk, &view)) return false;
    if (ta_parameter_suspension(walk, &view)) return false;
    if (ta_misplaced_for_await(walk, &view)) return false;
    if (ta_misplaced_private(walk, &view)) return false;
    if (ta_super_property(walk, &view)) return false;
    if (ta_rest_comma(walk, &view)) return false;
    if (ta_brace_statement(walk, &view)) return false;
    ta_enter_context(walk, &view);
    if (!ta_open(walk, &view)) return false;
    if (ta_identifier_node(view.symbol)) {
        ta_visit_identifier(walk, &view);
        if (walk->request->compilation->status != TA_TINYSCRIPT_OK) return false;
    }
    else if (view.symbol == TA_GRAMMAR_kw_undefined && walk->phase != TA_WALK_DECLARE) ta_visit_undefined(walk, &view);
    else if (view.symbol == TA_GRAMMAR_kw_await && view.parent == TA_GRAMMAR_prefixed_unary_expression && walk->phase != TA_WALK_DECLARE)
        ta_visit_await_call(walk, &view);
    else if (view.symbol == TA_GRAMMAR_template_string && view.field == TA_GRAMMAR_FIELD_template && walk->phase != TA_WALK_DECLARE)
        ta_visit_template_site(walk, &view);
    else if (view.symbol == TA_GRAMMAR_import_expression && walk->phase != TA_WALK_DECLARE)
        ta_visit_eval_import(walk, &view);
    else if (walk->phase == TA_WALK_DECLARE &&
             (view.symbol == TA_GRAMMAR_type_alias_declaration || view.symbol == TA_GRAMMAR_interface_declaration))
        ta_declare_type(walk, &view);
    if (walk->phase == TA_WALK_DECLARE && walk->out->lone == 0 && ta_lone_declaration(&view)) walk->out->lone = view.start + 1;
    return true;
}

static void ta_leave(ta_resolve_walk *walk)
{
    const ta_resolve_frame *frame = &walk->frames[walk->depth];
    if (frame->scope != TA_RESOLVE_NONE) walk->scope = walk->out->scopes[frame->scope].parent;
    if (frame->function != TA_RESOLVE_NONE) walk->function = walk->out->functions[frame->function].parent;
}

static bool ta_descend(const ta_resolve_walk *walk)
{
    /* The node's symbol is its frame's, which entering it wrote (ta_enter_context). */
    ta_grammar_symbol symbol = (ta_grammar_symbol)walk->frames[walk->depth].symbol;
    if (symbol == TA_GRAMMAR_internal_module || symbol == TA_GRAMMAR_module_declaration)
        return !ta_type_namespace(walk->request->syntax, &walk->storage);
    return !ta_erased_symbol(symbol);
}

/* One walk in document order: ta_enter on the way down, ta_leave on the way up. */
static bool ta_walk(ta_resolve_walk *walk)
{
    tinyparse_tree_cursor_init(&walk->storage, walk->request->syntax->tree);
    tinyparse_tree_cursor *cursor = ta_walk_cursor(walk);
    walk->depth = 0;
    walk->scope = walk->function = TA_RESOLVE_NONE;
    walk->scopes_seen = walk->functions_seen = 0;
    if (!ta_enter(walk)) return false;
    for (;;) {
        if (ta_descend(walk) && walk->depth + 1 < walk->frame_capacity && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++walk->depth;
            if (!ta_enter(walk)) return false;
            continue;
        }
        for (;;) {
            ta_leave(walk);
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
                if (!ta_enter(walk)) return false;
                break;
            }
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return true;
            --walk->depth;
        }
    }
}

/* The counts the tables need: identifier-like nodes (a binding, a reference and a call each at
 * most), the scopes, functions, classes and class elements the nodes may open, and the tree's depth. */
typedef struct { uint32_t names, scopes, functions, classes, elements, types, depth; } ta_resolve_counts;

static ta_resolve_counts ta_count(const ta_syntax *syntax, ta_resolved_source *out)
{
    ta_resolve_counts counts = {0};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol < TA_GRAMMAR_SYMBOL_COUNT) out->symbols[symbol / 64] |= (uint64_t)1 << (symbol % 64);
        else out->missing = true; /* No case lowers it: the coverage check refuses it. */
        if (tinyparse_tree_cursor_flags(cursor) & TINYPARSE_NODE_MISSING) out->missing = true;
        /* A node, or an erased one's bytes, each of which holds at most one leaf. */
        bool erased = ta_erased_node(syntax, &storage);
        out->leaf_bound += erased ?
            1 + tinyparse_tree_cursor_end_byte(cursor) - tinyparse_tree_cursor_start_byte(cursor) : 1;
        if (ta_identifier_node(symbol) || symbol == TA_GRAMMAR_kw_undefined ||
            symbol == TA_GRAMMAR_template_string || symbol == TA_GRAMMAR_kw_await ||
            symbol == TA_GRAMMAR_import_expression) ++counts.names;
        else if (symbol == TA_GRAMMAR_type_alias_declaration || symbol == TA_GRAMMAR_interface_declaration) ++counts.types;
        else {
            /* What ta_opens and ta_open add for the node, at most: a field definition's value opens a
             * function and its scope besides the element, the program a ShadowRealm evaluation's
             * scope besides its own; an empty block opens none (ta_open). */
            bool function = ta_function_symbol(symbol) || symbol == TA_GRAMMAR_class_static_block ||
                symbol == TA_GRAMMAR_field_definition;
            bool element = symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_field_definition ||
                symbol == TA_GRAMMAR_class_static_block;
            counts.functions += function;
            counts.classes += ta_class_symbol(symbol);
            counts.elements += element;
            bool empty = symbol == TA_GRAMMAR_statement_block && tinyparse_tree_cursor_child_count(cursor) == 2;
            counts.scopes += symbol == TA_GRAMMAR_program ? 2u : function || ta_class_symbol(symbol) ||
                (symbol == TA_GRAMMAR_statement_block && !empty) || symbol == TA_GRAMMAR_for_statement ||
                symbol == TA_GRAMMAR_switch_body || symbol == TA_GRAMMAR_catch_clause;
        }
        if (symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_abstract_class_declaration)
            ++counts.names; /* Its name's inner binding. */
        if (depth + 1 > counts.depth) counts.depth = depth + 1;
        if (!erased && tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return counts;
            --depth;
        }
    }
}

static void *ta_table(ta_compilation *compilation, uint32_t count, size_t size)
{
    return ta_allocate(&compilation->arena, (size_t)count * size + 1, 8);
}

bool ta_source_module(const ta_compilation *compilation, uint32_t source)
{
    bool module = true;
    for (uint32_t i = 0; i < compilation->request->script_count; ++i)
        if (compilation->request->scripts[i].source == source) module = compilation->wrapped.module_instance;
    /* Code compiled at run time (eval, Function: its source 0) is a Script's, though it is read as a module. */
    if (source == 0 && (compilation->wrapped.eval || compilation->wrapped.body_close != 0)) module = false;
    return module;
}

/* A function's parameter, var and function declaration of one name are one variable (ECMA-262
 * 10.2.11 FunctionDeclarationInstantiation), whichever binding a reference found: when a closure
 * captures one of them, each is captured, so the lowering gives them one cell. */
static void ta_share_captures(ta_resolved_source *out)
{
    for (uint32_t binding = 0; binding < out->binding_count; ++binding) {
        const ta_resolved_binding *entry = &out->bindings[binding];
        bool var_scoped = entry->kind == TA_BIND_PARAMETER || entry->kind == TA_BIND_VAR || entry->kind == TA_BIND_FUNCTION;
        if (!entry->captured || !var_scoped || out->scopes[entry->scope].kind != TA_SCOPE_FUNCTION) continue;
        for (uint32_t other = out->scopes[entry->scope].first_binding; other != TA_RESOLVE_NONE; other = out->bindings[other].next) {
            uint8_t kind = out->bindings[other].kind;
            if ((kind == TA_BIND_PARAMETER || kind == TA_BIND_VAR || kind == TA_BIND_FUNCTION) &&
                ta_resolve_same_name(out->bindings[other].name, entry->name)) out->bindings[other].captured = true;
        }
    }
}

bool ta_resolve(const ta_resolve_request *request, ta_resolved_source *out)
{
    ta_compilation *compilation = request->compilation;
    *out = (ta_resolved_source){.source = request->source};
    ta_resolve_counts counts = ta_count(request->syntax, out);
    ta_resolve_walk walk = {.request = request, .out = out, .text = compilation->sources[request->source].text,
        .frame_capacity = counts.depth + 1};
    walk.module = ta_source_module(compilation, request->source);
    out->scopes = ta_table(compilation, counts.scopes, sizeof *out->scopes);
    out->functions = ta_table(compilation, counts.functions, sizeof *out->functions);
    out->classes = ta_table(compilation, counts.classes, sizeof *out->classes);
    out->elements = ta_table(compilation, counts.elements, sizeof *out->elements);
    out->bindings = ta_table(compilation, counts.names, sizeof *out->bindings);
    out->references = ta_table(compilation, counts.names, sizeof *out->references);
    out->calls = ta_table(compilation, counts.names, sizeof *out->calls);
    /* A shape for each binding and member at most, and one per host layout (ta_add_shape refuses past it). */
    walk.shape_capacity = counts.names + compilation->request->layout_count + 1;
    out->shapes = ta_table(compilation, walk.shape_capacity, sizeof *out->shapes);
    out->members = ta_table(compilation, counts.names, sizeof *out->members);
    walk.types = ta_table(compilation, counts.types, sizeof *walk.types);
    /* The frames and the name index last, above the tables, so they are given back when the walks end. */
    size_t frame_bytes = (size_t)walk.frame_capacity * sizeof *walk.frames + 1;
    walk.frames = ta_table(compilation, walk.frame_capacity, sizeof *walk.frames);
    /* Twice as many buckets as names, at least 16, a power of two. */
    uint32_t buckets = 16;
    while (buckets < counts.names && buckets < (UINT32_C(1) << 30)) buckets *= 2;
    walk.bucket_mask = buckets * 2 - 1;
    size_t index_bytes = ((size_t)buckets * 2 + counts.names) * sizeof(uint32_t) + 1;
    walk.buckets = ta_table(compilation, buckets * 2 + counts.names, sizeof(uint32_t));
    walk.chain = walk.buckets ? walk.buckets + (size_t)buckets * 2 : NULL;
    if (walk.buckets) for (uint32_t i = 0; i < buckets * 2; ++i) walk.buckets[i] = TA_RESOLVE_NONE;
    if (!walk.frames || !walk.buckets || !out->scopes || !out->functions || !out->classes || !out->elements || !out->bindings ||
        !out->references || !out->calls || !out->shapes || !out->members || !walk.types) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"resolve tables exceed workspace", request->source, 0, {0}});
        return false;
    }
    walk.phase = TA_WALK_DECLARE;
    bool good = ta_walk(&walk);
    walk.phase = TA_WALK_RESOLVE;
    good = good && ta_walk(&walk);
    if (good) ta_share_captures(out);
    ta_arena_trim(&compilation->arena, (const uint8_t *)walk.buckets + index_bytes, index_bytes);
    ta_arena_trim(&compilation->arena, (const uint8_t *)walk.frames + frame_bytes, frame_bytes);
    return good;
}

uint32_t ta_resolve_find(ta_resolve_table table, uint32_t start)
{
    const uint8_t *bytes = table.entries;
    size_t size = table.size;
    uint32_t count = table.count, low = 0, high = count;
    /* Each entry starts with its uint32_t start, read in place. */
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        if (*(const uint32_t *)(const void *)(bytes + (size_t)mid * size) < start) low = mid + 1;
        else high = mid;
    }
    if (low == count) return TA_RESOLVE_NONE;
    return *(const uint32_t *)(const void *)(bytes + (size_t)low * size) == start ? low : TA_RESOLVE_NONE;
}

uint32_t ta_resolve_function_of(const ta_resolved_source *resolved, uint32_t start, uint32_t end)
{
    uint32_t exact = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count, sizeof *resolved->functions}, start);
    if (exact != TA_RESOLVE_NONE) return exact;
    uint32_t low = 0, high = resolved->function_count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        if (resolved->functions[mid].start <= start) low = mid + 1;
        else high = mid;
    }
    /* Back from the last entry at or before start: a function before it ends before it; one around
     * it ends after it, and the search stops there. */
    for (uint32_t at = low; at > 0; --at) {
        const ta_resolved_function *function = &resolved->functions[at - 1];
        if (function->end == end) return at - 1;
        if (function->end > end) break;
    }
    return TA_RESOLVE_NONE;
}

/* Whether a binding is lexical where it is declared: let, const, class and a catch parameter, and
 * a function declared in a block (strict code; at a function's or the top level it is var-like). */
static bool ta_resolve_lexical(const ta_resolved_source *resolved, const ta_resolved_binding *binding)
{
    switch (binding->kind) {
    case TA_BIND_LET: case TA_BIND_CONST: case TA_BIND_CLASS: case TA_BIND_CATCH: return true;
    case TA_BIND_FUNCTION: {
        uint8_t kind = resolved->scopes[binding->scope].kind;
        return kind == TA_SCOPE_BLOCK || kind == TA_SCOPE_CATCH;
    }
    default: return false;
    }
}

/* Two declarations of one name in a scope where one is lexical (ECMA-262 14.2.1, 15.2.1, 16.1.1):
 * the later one's start, or TA_RESOLVE_NONE. Two function declarations in a block are one too (strict
 * code has no Annex B.3.2.4); a class's own name and an import are left to their own checks. */
static uint32_t ta_resolve_duplicate(const ta_resolved_source *resolved, uint32_t scope)
{
    if (resolved->scopes[scope].kind == TA_SCOPE_CLASS) return TA_RESOLVE_NONE;
    /* An evaluation's let, const or class and a top-level function of one name (16.1.1: the Script's
     * lexically and var-declared names); a var's is ta_resolve_var_conflict's. */
    if (ta_evaluation_scope(&resolved->scopes[scope])) {
        const ta_resolved_scope *top = &resolved->scopes[resolved->scopes[scope].parent];
        for (uint32_t one = resolved->scopes[scope].first_binding; one != TA_RESOLVE_NONE; one = resolved->bindings[one].next)
            for (uint32_t two = top->first_binding; two != TA_RESOLVE_NONE; two = resolved->bindings[two].next)
                if (resolved->bindings[two].kind == TA_BIND_FUNCTION &&
                    ta_resolve_same_name(resolved->bindings[one].name, resolved->bindings[two].name))
                    return resolved->bindings[one].start > resolved->bindings[two].start ?
                        resolved->bindings[one].start : resolved->bindings[two].start;
    }
    for (uint32_t one = resolved->scopes[scope].first_binding; one != TA_RESOLVE_NONE; one = resolved->bindings[one].next) {
        const ta_resolved_binding *first = &resolved->bindings[one];
        if (!ta_resolve_lexical(resolved, first)) continue;
        for (uint32_t two = resolved->scopes[scope].first_binding; two != TA_RESOLVE_NONE; two = resolved->bindings[two].next) {
            const ta_resolved_binding *second = &resolved->bindings[two];
            if (two == one || second->kind == TA_BIND_SELF || second->kind == TA_BIND_IMPORT ||
                !ta_resolve_same_name(first->name, second->name)) continue;
            return first->start > second->start ? first->start : second->start;
        }
    }
    return TA_RESOLVE_NONE;
}

/* A var whose name a scope between it and its function's (or the top level's) declares lexically
 * (14.2.1): its start, or TA_RESOLVE_NONE. A catch clause's parameter that is a name may be
 * redeclared by a var (Annex B.3.4). */
static uint32_t ta_resolve_var_conflict(const ta_resolved_source *resolved, uint32_t var)
{
    const ta_resolved_binding *binding = &resolved->bindings[var];
    /* The innermost scope around the var: scopes are in document order, an enclosing one first. */
    uint32_t low = 0, high = resolved->scope_count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        if (resolved->scopes[mid].start <= binding->start) low = mid + 1;
        else high = mid;
    }
    uint32_t scope = low == 0 ? TA_RESOLVE_NONE : low - 1;
    while (scope != TA_RESOLVE_NONE && binding->start >= resolved->scopes[scope].end) scope = resolved->scopes[scope].parent;
    for (; scope != TA_RESOLVE_NONE && scope != binding->scope; scope = resolved->scopes[scope].parent)
        for (uint32_t other = resolved->scopes[scope].first_binding; other != TA_RESOLVE_NONE; other = resolved->bindings[other].next) {
            const ta_resolved_binding *entry = &resolved->bindings[other];
            if (entry->kind == TA_BIND_SELF || (entry->kind == TA_BIND_CATCH && !entry->pattern)) continue;
            if (ta_resolve_same_name(entry->name, binding->name)) return binding->start;
        }
    return TA_RESOLVE_NONE;
}

/* Two parameters of one function with the same name, either inside a pattern ((x, [x]) => 1, ({y: x,
 * x}) => 1): the later one's start, or TA_RESOLVE_NONE. Strict code, arrows and lists that are not
 * simple refuse them (15.1.1, 15.3.1); the profile is strict. */
static uint32_t ta_resolve_duplicate_parameter(const ta_resolved_source *resolved, uint32_t scope)
{
    if (resolved->scopes[scope].kind != TA_SCOPE_FUNCTION) return TA_RESOLVE_NONE;
    for (uint32_t one = resolved->scopes[scope].first_binding; one != TA_RESOLVE_NONE; one = resolved->bindings[one].next) {
        const ta_resolved_binding *first = &resolved->bindings[one];
        if (first->kind != TA_BIND_PARAMETER) continue;
        for (uint32_t two = resolved->bindings[one].next; two != TA_RESOLVE_NONE; two = resolved->bindings[two].next)
            if (resolved->bindings[two].kind == TA_BIND_PARAMETER && ta_resolve_same_name(first->name, resolved->bindings[two].name))
                return first->start > resolved->bindings[two].start ? first->start : resolved->bindings[two].start;
    }
    return TA_RESOLVE_NONE;
}

uint32_t ta_resolve_redeclared(const ta_resolved_source *resolved, const char **message)
{
    for (uint32_t scope = 0; scope < resolved->scope_count; ++scope) {
        uint32_t start = ta_resolve_duplicate(resolved, scope);
        if (start != TA_RESOLVE_NONE) return *message = "a lexical name declared again in its scope", start;
        start = ta_resolve_duplicate_parameter(resolved, scope);
        if (start != TA_RESOLVE_NONE) return *message = "duplicate parameter", start;
    }
    for (uint32_t var = 0; var < resolved->binding_count; ++var) {
        if (resolved->bindings[var].kind != TA_BIND_VAR) continue;
        uint32_t start = ta_resolve_var_conflict(resolved, var);
        if (start != TA_RESOLVE_NONE) return *message = "a var redeclares a lexical name of an enclosing block", start;
    }
    return TA_RESOLVE_NONE;
}

uint32_t ta_resolve_function_before(const ta_resolved_source *resolved, uint32_t offset)
{
    uint32_t low = 0, high = resolved->function_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (resolved->functions[middle].start <= offset) low = middle + 1;
        else high = middle;
    }
    return low == 0 ? TA_RESOLVE_NONE : low - 1;
}

/* The declaration whose name binding is: the last function to start before the name, a declaration
 * whose parameters come after it. */
static uint32_t ta_resolve_declaration_of(const ta_resolved_source *resolved, const ta_resolved_binding *binding)
{
    uint32_t function = ta_resolve_function_before(resolved, binding->start);
    if (function == TA_RESOLVE_NONE) return TA_RESOLVE_NONE;
    const ta_resolved_function *entry = &resolved->functions[function];
    return entry->form == TA_FORM_DECLARATION && binding->start < entry->parameters ? function : TA_RESOLVE_NONE;
}

/* A stable lexical binding identifies code even when that code needs an environment, siblings or
 * itself. Unlike lifting, this never replaces the closure or its cell read. Only the exact resolved
 * declaration/initializer can supply the identity; all writes, duplicate bindings and eval refuse. */
static void ta_resolve_callables(ta_resolved_source *resolved)
{
    for (uint32_t index = 0; index < resolved->binding_count; ++index) {
        const ta_resolved_binding *binding = &resolved->bindings[index];
        const ta_resolved_scope *scope = &resolved->scopes[binding->scope];
        if (binding->assigned || binding->redeclared || binding->pattern || binding->for_head || scope->sees_eval ||
            scope->kind == TA_SCOPE_MODULE || scope->kind == TA_SCOPE_CLASS ||
            (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].sees_eval)) continue;
        uint32_t function = TA_RESOLVE_NONE;
        if (binding->kind == TA_BIND_FUNCTION) function = ta_resolve_declaration_of(resolved, binding);
        else if (binding->kind == TA_BIND_CONST || binding->kind == TA_BIND_LET) {
            uint32_t before = ta_resolve_function_before(resolved, binding->start);
            uint32_t candidate = before == TA_RESOLVE_NONE ? 0 : before + 1;
            if (candidate >= resolved->function_count) continue;
            const ta_resolved_function *value = &resolved->functions[candidate];
            if ((value->form == TA_FORM_ARROW || value->form == TA_FORM_FUNCTION) && value->initializer &&
                value->has_inferred_name && !value->computed_name && value->inferred_name == binding->start) function = candidate;
        }
        if (function != TA_RESOLVE_NONE) resolved->functions[function].callable_binding = index + 1;
    }
}

void ta_resolve_lift(ta_resolved_source *resolved)
{
    ta_resolve_callables(resolved);
    /* A reference to a binding of an enclosing function (or of a block of the module) reaches out
     * of every function from its own up to that binding's. */
    for (uint32_t at = 0; at < resolved->reference_count; ++at) {
        const ta_resolved_reference *reference = &resolved->references[at];
        if (reference->binding == TA_RESOLVE_NONE) continue;
        const ta_resolved_scope *scope = &resolved->scopes[resolved->bindings[reference->binding].scope];
        if (scope->kind == TA_SCOPE_MODULE) continue;
        for (uint32_t function = reference->function; function != scope->function && function != TA_RESOLVE_NONE;
             function = resolved->functions[function].parent)
            resolved->functions[function].reaches_out = true;
    }
    /* A lifted body is lowered as a module's function, whose closures and classes the inventory
     * gives to another owner: only a function with none inside is lifted. */
    for (uint32_t at = 0; at < resolved->function_count; ++at)
        if (resolved->functions[at].parent != TA_RESOLVE_NONE) resolved->functions[resolved->functions[at].parent].nests = true;
    for (uint32_t at = 0; at < resolved->class_count; ++at)
        for (uint32_t function = ta_resolve_function_before(resolved, resolved->classes[at].start);
             function != TA_RESOLVE_NONE; function = resolved->functions[function].parent)
            if (resolved->functions[function].end >= resolved->classes[at].end) resolved->functions[function].nests = true;
    for (uint32_t index = 0; index < resolved->binding_count; ++index) {
        ta_resolved_binding *binding = &resolved->bindings[index];
        const ta_resolved_scope *scope = &resolved->scopes[binding->scope];
        uint32_t function = TA_RESOLVE_NONE;
        if (binding->redeclared) continue;
        if (binding->kind == TA_BIND_FUNCTION && !binding->assigned && scope->kind == TA_SCOPE_FUNCTION) {
            function = ta_resolve_declaration_of(resolved, binding);
        } else if ((binding->kind == TA_BIND_CONST || (binding->kind == TA_BIND_LET && !binding->assigned)) &&
                   !binding->pattern && !binding->for_head && scope->kind != TA_SCOPE_CLASS) {
            /* const f = (...) => ... or function (...) { ... }, or a let never written: the first
             * function after the name, an arrow or an anonymous function expression named by it;
             * binding.c checks that it is the declarator's value (an arrow naming no this or
             * arguments). */
            uint32_t before = ta_resolve_function_before(resolved, binding->start);
            function = before == TA_RESOLVE_NONE ? 0 : before + 1;
            const ta_resolved_function *value = function < resolved->function_count ? &resolved->functions[function] : NULL;
            if (value == NULL || (value->form != TA_FORM_ARROW && value->form != TA_FORM_FUNCTION) || !value->has_inferred_name ||
                value->computed_name || value->inferred_name != binding->start) function = TA_RESOLVE_NONE;
        }
        if (function == TA_RESOLVE_NONE) continue;
        const ta_resolved_function *entry = &resolved->functions[function];
        /* An eval in the scope's function, or in a function inside it, may write the name. */
        bool eval = scope->sees_eval ||
            (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].sees_eval);
        if (!entry->reaches_out && !entry->nests && !eval) binding->lifted = entry->start + 1;
    }
}
