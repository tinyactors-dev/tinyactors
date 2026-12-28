/* The resolve pass: scopes, bindings, references, functions, classes and calls of one source's tree,
 * into the side tables of resolve.h. Three walks of the tree, each a loop over a cursor with an
 * explicit stack of frames (no C recursion): one counts what the tables can hold and the tree's
 * depth, one declares (scopes, bindings and their shapes, functions, classes, class elements, type
 * declarations), one resolves (each reference finds its binding, a binding referred to from another
 * function is captured, calls, the members of a chain whose head has a shape). The
 * second walk opens the same scopes and functions in the same order as the first, so each is found
 * by counting. */
#include "resolve.h"
#include "hints.h"
#include "instructions.inc"

/* A binding context: what an identifier under a binding target declares. */
enum { TA_CONTEXT_NONE = 0 };
enum { TA_LOOP_INIT, TA_LOOP_TEST, TA_LOOP_UPDATE, TA_LOOP_BODY };

typedef struct {
    uint32_t scope;     /* The scope this node opens, or TA_RESOLVE_NONE. */
    uint32_t function;  /* The function this node opens, or TA_RESOLVE_NONE. */
    uint8_t context;    /* 1 + ta_binding_kind under a binding target, or TA_CONTEXT_NONE. */
    uint8_t declaration;/* 1 + the kind its enclosing declaration declares, for its declarators. */
    bool for_head;      /* Under a for-in/of head's binding. */
    bool unconditional; /* Function body through a direct declaration or classic for initializer. */
    bool pattern;       /* Inside a destructuring pattern. */
    bool write;         /* Under an assignment/update target, including patterns and parentheses. */
    uint8_t loop_part;  /* The part of a classic for currently being resolved. */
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
    uint32_t callback_capacity; /* Entries callback_arguments has room for. */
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
    uint32_t initializer;
    ta_discriminant narrowed;
    uint32_t depth;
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
    uint32_t initializer = 0;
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
        if (member == TA_GRAMMAR_object_member && ta_resolve_same_name(name, search->wanted))
            initializer = ta_symbol(syntax, cursor) == TA_GRAMMAR_identifier ? tinyparse_tree_cursor_start_byte(cursor) + 1 : 0;
        ta_shape_field_found(search, name, value);
    } while (tinyparse_tree_cursor_goto_next_sibling(object));
    /* A partial listing predicts slots but cannot prove even an earlier field's identity. */
    search->initializer = initializer;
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
        } else {
            if (asked.ordinal != ordinal) alike = false;
            /* Equal physical ordinals do not make the arms' value types or nested layouts equal.
             * The syntax hint query preserves their alternatives independently of this slot. */
            if (asked.value.start != value.start || asked.value.symbol != value.symbol) value = (ta_node_key){0};
        }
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

/* A binding's initializer and shape, from its declaration: a variable's object literal (falling back to its
 * annotation) or annotation, a parameter's host layout (falling back to its annotation) or
 * annotation. The identifier under the cursor's binding target declares it. */
static uint32_t ta_declaration_facts(ta_resolve_walk *walk, const ta_node_view *view, ta_resolved_binding *binding)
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
        uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
        binding->initializer_end = end;
        if (!ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_value)) return shape;
        if (binding->kind == TA_BIND_VAR && walk->frames[walk->depth - 2].unconditional) binding->definite_end = end;
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_object)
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
        if (!steps && entry.kind == TA_SHAPE_LITERAL) question->initializer = search.initializer;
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

/* The members of a chain whose head is the name just referred to: each `.name` step whose receiver
 * has a shape that lists the name, up to the first that does not or the first call or index. The
 * head's own step is asked with the narrowing around it. */
static void ta_note_members(ta_resolve_walk *walk, const ta_node_view *view, uint32_t binding)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_source *out = walk->out;
    if (view->parent != TA_GRAMMAR_member_or_call || view->field != TA_GRAMMAR_FIELD_head) return;
    uint32_t shape = binding != TA_RESOLVE_NONE ? out->bindings[binding].shape : ta_realm_shape(walk, ta_node_text(walk, view));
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
        if (member.ordinal == TA_RESOLVE_NONE) return;
        if (question.initializer && out->step_count && out->steps[out->step_count - 1].start == tinyparse_tree_cursor_start_byte(tail))
            out->steps[out->step_count - 1].initializer = question.initializer;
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

/* Record only the binding's written scalar annotation, never an inferred type or a shape's
 * fallback. A pattern's enclosing annotation describes its input, not each name it binds. */
static void ta_binding_scalar(const ta_resolve_walk *walk, const ta_node_view *view, ta_resolved_binding *binding)
{
    if (view->parent != TA_GRAMMAR_binding_target) return;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || !tinyparse_tree_cursor_goto_parent(cursor)) return;
    ta_grammar_symbol declaration = ta_symbol(syntax, cursor);
    if (declaration != TA_GRAMMAR_variable_declarator && declaration != TA_GRAMMAR_formal_parameter) return;
    ta_hint_field contract = ta_hint_annotation_scalar(&(ta_hint_node_query){.syntax = syntax,
        .resolved = walk->out, .text = walk->text, .node = &storage});
    ta_hint_field element = ta_hint_annotation_element(&(ta_hint_node_query){.syntax = syntax,
        .resolved = walk->out, .text = walk->text, .node = &storage});
    binding->scalar_contract = contract.value_type;
    binding->scalar_optional = contract.value_type != 0 && contract.optional;
    binding->element_contract = element.value_type;
    binding->element_optional = element.value_type != 0 && element.optional;
    if (binding->scalar_contract == 0) return;
    if (declaration == TA_GRAMMAR_variable_declarator) {
        binding->scalar_initializer = ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_value);
        return;
    }
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return;
    do {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_TOKEN_QUESTION) binding->scalar_optional = true;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
}

static bool ta_redeclares(const ta_resolved_source *out, uint32_t binding, bool module_instance);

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
        .canonical = index, .scope = scope, .next = out->scopes[scope].first_binding, .kind = kind, .for_head = frame->for_head,
        .pattern = view->parent == TA_GRAMMAR_pattern_property || frame->pattern, .enumeration = enumeration,
        .by_value = kind == TA_BIND_LET && !frame->for_head && out->scopes[scope].symbol == TA_GRAMMAR_for_statement,
        .alias = TA_RESOLVE_NONE, .first_use = TA_RESOLVE_NONE};
    if (!out->bindings[index].pattern) out->bindings[index].shape = ta_declaration_facts(walk, view, &out->bindings[index]);
    out->scopes[scope].first_binding = index;
    uint32_t bucket = ta_name_bucket(walk, out->bindings[index].name, scope);
    for (uint32_t other = walk->buckets[bucket]; other != TA_RESOLVE_NONE; other = walk->chain[other]) {
        if (out->bindings[other].scope != scope ||
            !ta_resolve_same_name(out->bindings[other].name, out->bindings[index].name)) continue;
        out->bindings[other].redeclared = out->bindings[index].redeclared = true;
        /* The bucket already found the preceding declaration by decoded name. Preserve its
         * storage identity, without conflating a function expression's private name. */
        bool module_instance = walk->request->compilation->wrapped.module_instance;
        if (ta_redeclares(out, index, module_instance) && ta_redeclares(out, other, module_instance))
            out->bindings[index].canonical = out->bindings[other].canonical;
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
    /* A loop's initializer runs even on zero trips. Its body may never run. */
    if (symbol == TA_GRAMMAR_statement_block) frame->unconditional = ta_function_symbol(view->parent);
    else if (parent && parent->unconditional)
        frame->unconditional = (view->parent == TA_GRAMMAR_statement_block &&
            (symbol == TA_GRAMMAR_variable_declaration || symbol == TA_GRAMMAR_for_statement)) ||
            symbol == TA_GRAMMAR_for_classic || symbol == TA_GRAMMAR_variable_declaration_noterm ||
            symbol == TA_GRAMMAR_variable_declarator;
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
                .parent = walk->function, .scope = out->scope_count, .definition = TA_RESOLVE_NONE,
                .closure_first = TA_RESOLVE_NONE};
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
bool ta_erased_node(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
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
static void ta_note_argument(ta_resolve_walk *walk, uint32_t start, ta_resolved_reference *reference)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_source *out = walk->out;
    tinyparse_tree_cursor_storage arguments = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_arguments) return;
    tinyparse_tree_cursor_storage tail = arguments;
    cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail) return;
    tinyparse_tree_cursor_storage chain = tail;
    cursor = (tinyparse_tree_cursor *)&chain;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call) return;
    tinyparse_tree_cursor_storage head = chain;
    if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&head, TA_GRAMMAR_FIELD_head) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return;
    uint32_t call = ta_resolve_find((ta_resolve_table){out->calls, out->call_count, sizeof *out->calls},
        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&head));
    if (call == TA_RESOLVE_NONE) return;
    const ta_resolved_call *edge = &out->calls[call];
    uint32_t expected = edge->first != edge->end ? edge->end - edge->first : 0;
    tinyparse_tree_cursor_storage scan = chain;
    tinyparse_tree_cursor *sc = (tinyparse_tree_cursor *)&scan;
    uint32_t tail_ordinal = 0;
    bool matched = false;
    if (tinyparse_tree_cursor_goto_first_child(sc)) {
        do {
            if (ta_symbol(syntax, sc) != TA_GRAMMAR_call_tail) continue;
            if (tinyparse_tree_cursor_start_byte(sc) == tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&tail)) {
                matched = true;
                break;
            }
            ++tail_ordinal;
        } while (tinyparse_tree_cursor_goto_next_sibling(sc));
    }
    if (!matched || tail_ordinal != expected) return;
    tinyparse_tree_cursor_storage child = arguments;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return;
    uint32_t ordinal = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(syntax, (tinyparse_tree_cursor *)&child);
        if (ta_resolve_trivia(symbol) || symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
            symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_COMMA) continue;
        if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&child) == start) {
            reference->call = call;
            reference->argument = (uint8_t)(ordinal > UINT8_MAX ? UINT8_MAX : ordinal);
            return;
        }
        ++ordinal;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
}

static uint32_t ta_note_reference(ta_resolve_walk *walk, const ta_node_view *view, uint32_t binding)
{
    ta_resolved_source *out = walk->out;
    uint32_t index = out->reference_count++;
    out->references[index] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function,
        .call = TA_RESOLVE_NONE};
    ta_note_argument(walk, view->start, &out->references[index]);
    if (binding != TA_RESOLVE_NONE) {
        ta_resolved_binding *entry = &out->bindings[binding];
        bool capture = out->scopes[entry->scope].function != walk->function;
        bool write = walk->frames[walk->depth].write;
        if (capture) entry->captured = true;
        if (write) entry->assigned = true;
        if (entry->by_value) {
            /* The loop frame stays active even inside nested functions. Only the
             * update may write, and only the body may create a capturing closure. */
            uint32_t depth = walk->depth;
            while (depth && walk->frames[depth].scope != entry->scope) --depth;
            uint8_t part = walk->frames[depth].loop_part;
            if (part == TA_LOOP_INIT || (write && part != TA_LOOP_UPDATE) || (capture && part != TA_LOOP_BODY))
                entry->by_value = false;
        }
    }
    return index;
}

/* The declared parameter count of a function or arrow expression, skipping TypeScript's `this`
 * parameter as the signature reader does. */
static uint8_t ta_resolve_callback_parameters(const ta_syntax *syntax, tinyparse_tree_cursor_storage function)
{
    tinyparse_tree_cursor_storage parameters = function;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parameters;
    if (!ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_parameters)) return 0;
    ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
    if (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_formal_parameter || symbol == TA_GRAMMAR_rest_parameter)
        return 1;
    if (symbol != TA_GRAMMAR_formal_parameters) return 0;
    uint32_t count = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        symbol = ta_symbol(syntax, cursor);
        if (symbol != TA_GRAMMAR_formal_parameter && symbol != TA_GRAMMAR_rest_parameter) continue;
        if (symbol == TA_GRAMMAR_formal_parameter) {
            tinyparse_tree_cursor_storage pattern = parameters;
            tinyparse_tree_cursor *inner = (tinyparse_tree_cursor *)&pattern;
            if (ta_goto_field(syntax, inner, TA_GRAMMAR_FIELD_pattern) &&
                ta_symbol(syntax, inner) == TA_GRAMMAR_kw_this) continue;
        }
        if (count < UINT8_MAX) ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return (uint8_t)count;
}

/* Record the plain member path once, before choosing how to call its value. */
static void ta_note_call(ta_resolve_walk *walk, const ta_node_view *view, uint32_t reference)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_call call = {.start = view->start, .function = walk->function, .reference = reference,
        .definition = TA_RESOLVE_NONE, .callback_first = TA_RESOLVE_NONE};
    uint32_t binding = walk->out->references[reference].binding;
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
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_arguments && binding != TA_RESOLVE_NONE)
            walk->out->bindings[binding].forwarded = true;
        if (ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call || role != TA_GRAMMAR_FIELD_head) return;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return;
        while (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
        if (binding != TA_RESOLVE_NONE) walk->out->bindings[binding].receiver = true;
        call.first = call.end = walk->out->step_count;
        while (walk->out->references[reference].binding != TA_RESOLVE_NONE) {
            tinyparse_tree_cursor_storage property = storage, opening = storage;
            if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property)) break;
            tinyparse_tree_cursor *key = (tinyparse_tree_cursor *)&property;
            if (ta_symbol(syntax, key) != TA_GRAMMAR_identifier_name ||
                walk->text.data[ta_leading_start(syntax, (tinyparse_tree_cursor *)&opening)] != '.') return;
            ta_bytes name = ta_cursor_text(walk, key);
            for (size_t i = 0; i < name.length; ++i) if (name.data[i] == '\\') return;
            walk->out->steps[call.end++] = (ta_resolved_step){tinyparse_tree_cursor_start_byte(cursor),
                tinyparse_tree_cursor_start_byte(key), (uint32_t)name.length, UINT32_MAX, 0};
            do {
                if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
            } while (ta_resolve_trivia(ta_symbol(syntax, cursor)));
            if (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail) return;
        }
        tinyparse_tree_cursor_storage tail = storage;
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_template)) call.tagged = true;
        else if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_arguments)) return;
        tinyparse_tree_cursor_storage count = tail;
        uint32_t callback_first = walk->out->callback_argument_count;
        uint32_t callback_count = 0;
        if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&count)) {
            do {
                ta_grammar_symbol symbol = ta_symbol(syntax, (tinyparse_tree_cursor *)&count);
                if (ta_resolve_trivia(symbol) || symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
                    symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_COMMA) continue;
                if (symbol == TA_GRAMMAR_spread_element) {
                    call.spread = true;
                    ++call.argument_count;
                    continue;
                }
                uint32_t ordinal = call.argument_count++;
                if (!call.tagged && ordinal < TA_SOURCE_PARAMETERS &&
                    (symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_function_expression) &&
                    walk->out->callback_argument_count < walk->callback_capacity) {
                    uint32_t at = walk->out->callback_argument_count++;
                    walk->out->callback_arguments[at] = (ta_resolved_callback_argument){
                        .formal = ordinal, .formal_binding = TA_RESOLVE_NONE, .source = walk->request->source,
                        .start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&count),
                        .end = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&count),
                        .function = TA_RESOLVE_NONE, .closure = 0, .capture_first = TA_RESOLVE_NONE,
                        .parameters = ta_resolve_callback_parameters(syntax, count),
                        .kind = symbol == TA_GRAMMAR_arrow_function ? TA_RESOLVED_CALLBACK_ARROW :
                            TA_RESOLVED_CALLBACK_FUNCTION};
                    ++callback_count;
                }
            } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&count));
        }
        if (call.spread || call.argument_count > TA_SOURCE_PARAMETERS) {
            walk->out->callback_argument_count = callback_first;
            callback_count = 0;
        }
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            while (ta_resolve_trivia(ta_symbol(syntax, cursor)))
                if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
            call.optional = ta_symbol(syntax, cursor) == TA_GRAMMAR_TOKEN_QUESTION_DOT;
        }
        if (call.optional || call.tagged) {
            walk->out->callback_argument_count = callback_first;
            callback_count = 0;
        }
        if (callback_count != 0) {
            call.callback_first = callback_first;
            call.callback_count = (uint8_t)callback_count;
        }
        if (call.first != call.end && (call.optional || call.tagged)) return;
        walk->out->step_count = call.end;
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

/* Marks the const or let binding a simple declarator declares as aliasing the referenced binding when the identifier
 * at view is its whole initializer expression (through parentheses). ta_resolve_lift keeps the
 * edge only when the binding is never written and no eval can see it. A module's binding is its
 * own (importers only read it), so a module-scope alias is kept too; a Script's top-level let is
 * the realm's, which another script may write, so it is not. */
static void ta_note_alias(ta_resolve_walk *walk, const ta_node_view *view, uint32_t reference)
{
    uint32_t target = walk->out->references[reference].binding;
    if (target == TA_RESOLVE_NONE || view->symbol != TA_GRAMMAR_identifier) return;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_grammar_field role = view->field;
    for (;;) {
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_parenthesized_expression || symbol == TA_GRAMMAR_expression_sequence) {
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
            continue;
        }
        if (symbol != TA_GRAMMAR_variable_declarator || role != TA_GRAMMAR_FIELD_value) return;
        break;
    }
    tinyparse_tree_cursor_storage name = storage;
    if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&name, TA_GRAMMAR_FIELD_name)) return;
    uint32_t start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&name);
    uint32_t binding = ta_resolve_find((ta_resolve_table){walk->out->bindings, walk->out->binding_count,
        sizeof *walk->out->bindings}, start);
    if (binding == TA_RESOLVE_NONE || binding == target) return;
    ta_resolved_binding *entry = &walk->out->bindings[binding];
    if ((entry->kind != TA_BIND_CONST && entry->kind != TA_BIND_LET) || entry->pattern || entry->for_head ||
        entry->enumeration || (walk->out->scopes[entry->scope].kind == TA_SCOPE_MODULE && !walk->module)) return;
    entry->alias = reference;
}

/* A tagged template in eval / new Function (linked.c) caches its template object in the per-call
 * $tinyscript$templates array declared in main(), capturing it into any nested function. */
static void ta_visit_template_site(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    uint32_t binding = ta_lookup(walk, ta_text("$tinyscript$templates"), view->start);
    if (binding == TA_RESOLVE_NONE) return;
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function, .call = TA_RESOLVE_NONE};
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
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function, .call = TA_RESOLVE_NONE};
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
    out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function, .call = TA_RESOLVE_NONE};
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
    /* All declarations are now known, including aliases written after this binding. Populate
     * contracts through the same primitive alias lookup that field hints use, not inference. */
    if (declared != TA_CONTEXT_NONE) {
        uint32_t binding = ta_resolve_find((ta_resolve_table){out->bindings, out->binding_count, sizeof *out->bindings}, view->start);
        if (binding != TA_RESOLVE_NONE) ta_binding_scalar(walk, view, &out->bindings[binding]);
    }
    /* A later declaration of an enum refers to the first's binding; a const enum's name to nothing. */
    if (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_enum_declaration) {
        if (declared == TA_CONTEXT_NONE) return;
        uint32_t first = ta_lookup(walk, ta_node_text(walk, view), view->start);
        if (first != TA_RESOLVE_NONE && out->bindings[first].start != view->start)
            out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = first, .function = walk->function, .call = TA_RESOLVE_NONE};
        return;
    }
    /* A var a catch clause's parameter shadows (Annex B.3.4, catch (e) { var e = 1; }): the
     * declaration names the function's variable, but its initializer and a for-in's or for-of's
     * turns write the parameter, which the identifier refers to as well. */
    if (declared == 1 + TA_BIND_VAR) {
        uint32_t caught = ta_lookup(walk, ta_node_text(walk, view), view->start);
        if (caught != TA_RESOLVE_NONE && out->bindings[caught].kind == TA_BIND_CATCH && !out->bindings[caught].pattern)
            out->references[out->reference_count++] = (ta_resolved_reference){.start = view->start, .binding = caught, .function = walk->function, .call = TA_RESOLVE_NONE};
        return;
    }
    if (declared != TA_CONTEXT_NONE || view->symbol != TA_GRAMMAR_identifier || ta_label(view)) return;
    uint32_t binding = ta_lookup(walk, ta_node_text(walk, view), view->start);
    uint32_t index = ta_note_reference(walk, view, binding);
    ta_note_alias(walk, view, index);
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
    if (walk->phase == TA_WALK_DECLARE && (view.symbol == TA_GRAMMAR_kw_this || view.symbol == TA_GRAMMAR_kw_super)) {
        /* Computed method names run in the enclosing receiver context, as do arrows. */
        for (uint32_t depth = walk->depth; depth-- > 0;) {
            const ta_resolve_frame *frame = &walk->frames[depth];
            if (frame->function == TA_RESOLVE_NONE) continue;
            ta_resolved_function *function = &walk->out->functions[frame->function];
            if (function->form == TA_FORM_ARROW) continue;
            if (function->form == TA_FORM_METHOD && walk->frames[depth + 1].symbol == TA_GRAMMAR_method_head) continue;
            function->reads_receiver = true;
            break;
        }
    }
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
    if (walk->depth && frame->symbol == TA_GRAMMAR_for_classic)
        walk->frames[walk->depth - 1].loop_part = TA_LOOP_BODY;
    if (walk->depth >= 2 && walk->frames[walk->depth - 1].symbol == TA_GRAMMAR_for_classic) {
        ta_resolve_frame *loop = &walk->frames[walk->depth - 2];
        /* A lexical declaration includes the first semicolon. */
        if (frame->symbol == TA_GRAMMAR_lexical_declaration_noterm) loop->loop_part = TA_LOOP_TEST;
        else if (frame->symbol == TA_GRAMMAR_TOKEN_SEMICOLON && loop->loop_part == TA_LOOP_TEST)
            loop->loop_part = TA_LOOP_UPDATE;
    }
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

/* Whether the node under node is a module import binding: the nodes ta_declares and ta_import_name
 * bind as TA_BIND_IMPORT. */
static bool ta_import_binding_node(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage probe = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&probe;
    ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
    if (symbol != TA_GRAMMAR_identifier && symbol != TA_GRAMMAR_identifier_name) return false;
    ta_grammar_field field = ta_field(syntax, cursor);
    if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    ta_grammar_symbol parent = ta_symbol(syntax, cursor);
    if (symbol == TA_GRAMMAR_identifier)
        return parent == TA_GRAMMAR_import_clause || parent == TA_GRAMMAR_import_default_name ||
            parent == TA_GRAMMAR_import_statement;
    if (parent == TA_GRAMMAR_namespace_import) return true;
    if (parent == TA_GRAMMAR_import_specifier) return field == TA_GRAMMAR_FIELD_alias;
    if (parent != TA_GRAMMAR_import_name || ta_field(syntax, cursor) != TA_GRAMMAR_FIELD_name) return false;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_import_specifier) return false;
    return !ta_goto_field(syntax, cursor, TA_GRAMMAR_FIELD_alias);
}

/* The counts the tables need: identifier-like nodes (a binding, a reference and a call each at
 * most), the scopes, functions, classes and class elements the nodes may open, and the tree's depth. */
typedef struct { uint32_t names, scopes, functions, classes, elements, types, depth, calls, steps, imports, callbacks; } ta_resolve_counts;

static ta_resolve_counts ta_count(const ta_syntax *syntax, ta_resolved_source *out)
{
    ta_resolve_counts counts = {0};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (ta_import_binding_node(syntax, &storage)) ++counts.imports;
        if (symbol < TA_GRAMMAR_SYMBOL_COUNT) out->symbols[symbol / 64] |= (uint64_t)1 << (symbol % 64);
        else out->missing = true; /* No case lowers it: the coverage check refuses it. */
        if (tinyparse_tree_cursor_flags(cursor) & TINYPARSE_NODE_MISSING) out->missing = true;
        /* A node, or an erased one's bytes, each of which holds at most one leaf. */
        bool erased = ta_erased_node(syntax, &storage);
        ++out->node_count;
        counts.calls += symbol == TA_GRAMMAR_member_or_call || symbol == TA_GRAMMAR_new_expression;
        counts.callbacks += symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_function_expression;
        counts.steps += symbol == TA_GRAMMAR_identifier_name;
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

/* Whether a binding belongs to a legal redeclaration group: a function's parameter, var and
 * function declaration of one name are one variable (ECMA-262 10.2.11
 * FunctionDeclarationInstantiation), and a module instance's vars are one variable (16.2.1.1). */
static bool ta_redeclares(const ta_resolved_source *out, uint32_t binding, bool module_instance)
{
    const ta_resolved_binding *entry = &out->bindings[binding];
    const ta_resolved_scope *scope = &out->scopes[entry->scope];
    if (scope->kind == TA_SCOPE_FUNCTION)
        return entry->kind == TA_BIND_PARAMETER || entry->kind == TA_BIND_VAR || entry->kind == TA_BIND_FUNCTION;
    return module_instance && scope->kind == TA_SCOPE_BLOCK && scope->symbol == TA_GRAMMAR_program &&
        entry->kind == TA_BIND_VAR;
}

/* A legal redeclaration's captures reach every declaration of the variable, so the lowering gives
 * them one cell. */
static void ta_share_captures(ta_resolved_source *out)
{
    for (uint32_t binding = 0; binding < out->binding_count; ++binding) {
        const ta_resolved_binding *entry = &out->bindings[binding];
        if (entry->captured && entry->canonical != binding && out->scopes[entry->scope].kind == TA_SCOPE_FUNCTION)
            out->bindings[entry->canonical].captured = true;
    }
    for (uint32_t binding = 0; binding < out->binding_count; ++binding) {
        ta_resolved_binding *entry = &out->bindings[binding];
        if (entry->canonical == binding || out->scopes[entry->scope].kind != TA_SCOPE_FUNCTION) continue;
        entry->captured = out->bindings[entry->canonical].captured;
        entry->name = out->bindings[entry->canonical].name;
    }
}

typedef struct {
    const ta_resolved_source *resolved;
    uint32_t caller_function, start, end;
} ta_resolve_callback_region;

typedef struct {
    uint32_t bindings[TA_SOURCE_PARAMETERS];
    uint8_t count;
} ta_resolve_capture_list;

/* The outer bindings a callback body captures, in reference order, deduplicated, as
 * ta_callback_collect_captures reads them. */
static bool ta_resolve_callback_captures(const ta_resolve_callback_region *region, ta_resolve_capture_list *out)
{
    const ta_resolved_source *resolved = region->resolved;
    out->count = 0;
    for (uint32_t index = ta_tree_first_reference(resolved, region->start);
         index < resolved->reference_count && resolved->references[index].start < region->end; ++index) {
        const ta_resolved_reference *reference = &resolved->references[index];
        uint32_t binding = reference->binding;
        if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
        if (scope->kind == TA_SCOPE_MODULE) continue;
        bool inside = scope->start >= region->start && scope->start < region->end &&
            (scope->function != region->caller_function ||
             (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].start >= region->start));
        if (inside) continue;
        if (!entry->captured) return false;
        bool seen = false;
        for (uint32_t at = 0; at < out->count && !seen; ++at) seen = out->bindings[at] == binding;
        if (seen) continue;
        if (out->count == TA_SOURCE_PARAMETERS) return false;
        out->bindings[out->count++] = binding;
    }
    return true;
}

static uint32_t ta_resolve_callback_function(const ta_resolved_source *resolved,
                                             const ta_resolved_callback_argument *entry)
{
    uint32_t index = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
        sizeof *resolved->functions}, entry->start);
    if (index == TA_RESOLVE_NONE) return TA_RESOLVE_NONE;
    for (uint32_t at = index; at < resolved->function_count && resolved->functions[at].start == entry->start; ++at) {
        const ta_resolved_function *function = &resolved->functions[at];
        bool arrow = entry->kind == TA_RESOLVED_CALLBACK_ARROW;
        if (function->end == entry->end &&
            function->symbol == (arrow ? TA_GRAMMAR_arrow_function : TA_GRAMMAR_function_expression)) return at;
    }
    return TA_RESOLVE_NONE;
}

/* Complete each inline callback argument's resolved function and capture range once the source's
 * references and bindings are final. */
static bool ta_resolve_callbacks(ta_compilation *compilation, ta_resolved_source *out)
{
    uint32_t total = 0;
    for (uint32_t call = 0; call < out->call_count; ++call) {
        const ta_resolved_call *edge = &out->calls[call];
        if (edge->callback_count == 0) continue;
        for (uint32_t at = 0; at < edge->callback_count; ++at) {
            ta_resolved_callback_argument *entry = &out->callback_arguments[edge->callback_first + at];
            entry->function = ta_resolve_callback_function(out, entry);
            entry->capture_count = 0;
            entry->capture_first = TA_RESOLVE_NONE;
            if (entry->function == TA_RESOLVE_NONE) continue;
            ta_resolve_callback_region region = {out, edge->function, entry->start, entry->end};
            ta_resolve_capture_list captures = {0};
            if (!ta_resolve_callback_captures(&region, &captures)) {
                entry->function = TA_RESOLVE_NONE;
                continue;
            }
            entry->capture_count = captures.count;
            total += captures.count;
        }
    }
    out->callback_captures = NULL;
    out->callback_capture_count = 0;
    if (total == 0) return true;
    out->callback_captures = ta_table(compilation, total, sizeof *out->callback_captures);
    if (out->callback_captures == NULL) return false;
    uint32_t written = 0;
    for (uint32_t call = 0; call < out->call_count; ++call) {
        const ta_resolved_call *edge = &out->calls[call];
        if (edge->callback_count == 0) continue;
        for (uint32_t at = 0; at < edge->callback_count; ++at) {
            ta_resolved_callback_argument *entry = &out->callback_arguments[edge->callback_first + at];
            entry->capture_first = written;
            if (entry->function == TA_RESOLVE_NONE || entry->capture_count == 0) continue;
            ta_resolve_callback_region region = {out, edge->function, entry->start, entry->end};
            ta_resolve_capture_list captures = {0};
            if (!ta_resolve_callback_captures(&region, &captures) || captures.count != entry->capture_count) {
                entry->function = TA_RESOLVE_NONE;
                entry->capture_count = 0;
                continue;
            }
            for (uint32_t captured = 0; captured < entry->capture_count; ++captured)
                out->callback_captures[written++] = (ta_resolved_capture){
                    .binding = captures.bindings[captured], .source = entry->source};
        }
    }
    out->callback_capture_count = written;
    return true;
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
    out->calls = ta_table(compilation, counts.calls, sizeof *out->calls);
    out->callback_arguments = counts.callbacks ? ta_table(compilation, counts.callbacks, sizeof *out->callback_arguments) : NULL;
    out->steps = ta_table(compilation, counts.steps, sizeof *out->steps);
    /* A shape for each binding and member at most, and one per host layout (ta_add_shape refuses past it). */
    walk.shape_capacity = counts.names + compilation->request->layout_count + 1;
    out->shapes = ta_table(compilation, walk.shape_capacity, sizeof *out->shapes);
    out->members = ta_table(compilation, counts.names, sizeof *out->members);
    out->member_capacity = counts.names;
    out->import_bindings = counts.imports ? ta_table(compilation, counts.imports, sizeof *out->import_bindings) : NULL;
    walk.types = ta_table(compilation, counts.types, sizeof *walk.types);
    /* The frames and the name index last, above the tables, so they are given back when the walks end. */
    size_t frame_bytes = (size_t)walk.frame_capacity * sizeof *walk.frames + 1;
    walk.frames = ta_table(compilation, walk.frame_capacity, sizeof *walk.frames);
    /* Twice as many buckets as names, at least 16, a power of two. */
    uint32_t buckets = 16;
    while (buckets < counts.names && buckets < (UINT32_C(1) << 30)) buckets *= 2;
    walk.bucket_mask = buckets * 2 - 1;
    walk.callback_capacity = counts.callbacks;
    size_t index_bytes = ((size_t)buckets * 2 + counts.names) * sizeof(uint32_t) + 1;
    walk.buckets = ta_table(compilation, buckets * 2 + counts.names, sizeof(uint32_t));
    walk.chain = walk.buckets ? walk.buckets + (size_t)buckets * 2 : NULL;
    if (walk.buckets) for (uint32_t i = 0; i < buckets * 2; ++i) walk.buckets[i] = TA_RESOLVE_NONE;
    if (!walk.frames || !walk.buckets || !out->scopes || !out->functions || !out->classes || !out->elements || !out->bindings ||
        !out->references || !out->calls || !out->steps || !out->shapes || !out->members || !walk.types ||
        (counts.imports && !out->import_bindings) || (counts.callbacks && !out->callback_arguments)) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"resolve tables exceed workspace", request->source, 0, {0}});
        return false;
    }
    walk.phase = TA_WALK_DECLARE;
    bool good = ta_walk(&walk);
    if (good) {
        uint32_t imports = 0;
        for (uint32_t binding = 0; binding < out->binding_count; ++binding) {
            const ta_resolved_binding *entry = &out->bindings[binding];
            if (entry->kind == TA_BIND_IMPORT && out->scopes[entry->scope].kind == TA_SCOPE_MODULE &&
                imports < counts.imports) out->import_bindings[imports++] = binding;
        }
        out->import_count = imports;
    }
    walk.phase = TA_WALK_RESOLVE;
    good = good && ta_walk(&walk);
    if (good) ta_share_captures(out);
    ta_arena_trim(&compilation->arena, (const uint8_t *)walk.buckets + index_bytes, index_bytes);
    ta_arena_trim(&compilation->arena, (const uint8_t *)walk.frames + frame_bytes, frame_bytes);
    if (good && !ta_resolve_callbacks(compilation, out)) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"resolve tables exceed workspace", request->source, 0, {0}});
        good = false;
    }
    return good;
}

static uint32_t ta_resolve_lower_bound(ta_resolve_table table, uint32_t start)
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
    return low;
}

uint32_t ta_tree_first_reference(const ta_resolved_source *resolved, uint32_t start)
{
    return ta_resolve_lower_bound((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
}

uint32_t ta_resolve_find(ta_resolve_table table, uint32_t start)
{
    uint32_t low = ta_resolve_lower_bound(table, start);
    if (low == table.count) return TA_RESOLVE_NONE;
    const uint8_t *bytes = table.entries;
    return *(const uint32_t *)(const void *)(bytes + (size_t)low * table.size) == start ? low : TA_RESOLVE_NONE;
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

/* The function a binding names for good, or TA_RESOLVE_NONE: a function declaration's name, never
 * written, in a function's body or the module; or a const, or a let never written, whose value is
 * an arrow or an anonymous function expression it names (the first function after the name; the
 * lowering checks that it is the declarator's value). Neither is redeclared, a pattern's or a
 * for head's. Lifting, stable captured callees and the relations' known callers all start here. */
static uint32_t ta_resolve_named_function(const ta_resolved_source *resolved, uint32_t binding)
{
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    if (entry->redeclared || entry->pattern || entry->for_head) return TA_RESOLVE_NONE;
    if (entry->kind == TA_BIND_FUNCTION)
        return !entry->assigned && (scope->kind == TA_SCOPE_FUNCTION || scope->kind == TA_SCOPE_MODULE) ?
            ta_resolve_declaration_of(resolved, entry) : TA_RESOLVE_NONE;
    if ((entry->kind != TA_BIND_CONST && (entry->kind != TA_BIND_LET || entry->assigned)) || scope->kind == TA_SCOPE_CLASS)
        return TA_RESOLVE_NONE;
    uint32_t before = ta_resolve_function_before(resolved, entry->start);
    uint32_t function = before == TA_RESOLVE_NONE ? 0 : before + 1;
    const ta_resolved_function *value = function < resolved->function_count ? &resolved->functions[function] : NULL;
    if (value == NULL || (value->form != TA_FORM_ARROW && value->form != TA_FORM_FUNCTION) || !value->has_inferred_name ||
        value->computed_name || value->inferred_name != entry->start) return TA_RESOLVE_NONE;
    return function;
}

uint32_t ta_resolve_stable_callee(const ta_resolved_source *resolved, uint32_t binding)
{
    if (binding >= resolved->binding_count) return TA_RESOLVE_NONE;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->kind != TA_BIND_FUNCTION) return TA_RESOLVE_NONE;
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    if (scope->kind != TA_SCOPE_FUNCTION || scope->function == TA_RESOLVE_NONE || scope->sees_eval) return TA_RESOLVE_NONE;
    const ta_resolved_function *enclosing = &resolved->functions[scope->function];
    if (enclosing->form == TA_FORM_NONE || enclosing->sees_eval || enclosing->scope != entry->scope) return TA_RESOLVE_NONE;
    uint32_t function = ta_resolve_named_function(resolved, binding);
    if (function == TA_RESOLVE_NONE || resolved->functions[function].sees_eval ||
        resolved->functions[function].parent != scope->function) return TA_RESOLVE_NONE;
    return function;
}

void ta_resolve_value_captures(ta_resolved_source *resolved)
{
    for (uint32_t binding = 0; binding < resolved->binding_count; ++binding) {
        ta_resolved_binding *entry = &resolved->bindings[binding];
        if (!entry->by_value) continue;
        const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
        entry->by_value = entry->captured && !entry->pattern && !entry->redeclared && !scope->sees_eval &&
            (scope->function == TA_RESOLVE_NONE || !resolved->functions[scope->function].sees_eval);
    }
}

void ta_resolve_lift(ta_resolved_source *resolved)
{
    /* A reference to a binding of an enclosing function (or of a block of the module) reaches out
     * of every function from its own up to that binding's. */
    for (uint32_t at = 0; at < resolved->reference_count; ++at) {
        ta_resolved_reference *reference = &resolved->references[at];
        if (reference->binding == TA_RESOLVE_NONE) continue;
        ta_resolved_binding *entry = &resolved->bindings[reference->binding];
        reference->after_initializer = entry->initializer_end != 0 && reference->start > entry->initializer_end;
        if (reference->start != entry->start && reference->start < entry->first_use) entry->first_use = reference->start;
        const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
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
        /* An eval in the scope's function, or in a function inside it, may write the name. */
        bool eval = scope->sees_eval ||
            (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].sees_eval);
        if (eval || binding->redeclared || binding->captured || binding->first_use < binding->definite_end)
            binding->definite_end = 0;
        if (binding->alias != TA_RESOLVE_NONE &&
            ((binding->kind != TA_BIND_CONST && binding->kind != TA_BIND_LET) || binding->assigned || binding->redeclared ||
             binding->pattern || binding->for_head || binding->enumeration || eval))
            binding->alias = TA_RESOLVE_NONE;
        /* A module's function declarations are its functions already; binding.c checks that a
         * const's or a let's function is the declarator's value (an arrow naming no this or arguments). */
        if (binding->kind == TA_BIND_FUNCTION && scope->kind != TA_SCOPE_FUNCTION) continue;
        uint32_t function = ta_resolve_named_function(resolved, index);
        if (function == TA_RESOLVE_NONE) continue;
        const ta_resolved_function *entry = &resolved->functions[function];
        if (!entry->reaches_out && !entry->nests && !eval) binding->lifted = entry->start + 1;
    }
}

uint32_t ta_resolve_alias_target(const ta_resolved_source *resolved, uint32_t binding)
{
    for (uint32_t steps = 0; binding < resolved->binding_count && resolved->bindings[binding].alias != TA_RESOLVE_NONE; ++steps) {
        if (steps >= resolved->binding_count) return TA_RESOLVE_NONE;
        binding = resolved->references[resolved->bindings[binding].alias].binding;
    }
    return binding < resolved->binding_count ? binding : TA_RESOLVE_NONE;
}

uint32_t ta_resolve_canonical_binding(const ta_resolved_source *resolved, uint32_t binding)
{
    if (resolved == NULL || binding >= resolved->binding_count) return TA_RESOLVE_NONE;
    uint32_t canonical = resolved->bindings[binding].canonical;
    return canonical < resolved->binding_count ? canonical : binding;
}

/* ---- Relations across calls (docs/compiler.md, "Relations across calls") ----
 * What each binding, function result and literal field may hold, as sites (ta_relation_value),
 * joined over the whole source: a declarator's or an assignment's value into its binding, a return
 * into its function's result, a literal's field values into its site, a write of a member into the
 * fields of its receiver's sites, a this.name = v of a constructor into the site of what new makes
 * of it, and a call's arguments into its callee's parameters when the callee's callers are all
 * known. A walk of the tree computes each expression's value from its children's in document
 * order; a local no other function sees is followed through its function in that order (a write
 * replaces what it holds, a part that may not run joins what it held before back, a loop or a
 * catch starts with what writes inside it wrote), any other binding holds the join of its writes.
 * A for-of over array literals carries their elements to the loop's binding or destructuring
 * pattern; custom iteration, for-await, for-in and anything else bind anything.
 * Walks repeat until no fact changes; after the first, a walk enters only the functions that read
 * a fact that changed since they were last walked (or that hold one that did), so the later walks
 * cost what changed. Facts only grow (a site added, other, or top past TA_RELATION_WIDTH sites),
 * so the join ends; a recursive function's nested records end too, a literal being one site however
 * deep it nests. The work is bounded by the facts' lattice height and the source's size; past the
 * bound the source's facts become anything, so no prediction rests on an unfinished walk. Each walk
 * of a member notes the slot its receiver's sites agree on, in place of an earlier walk's; once no
 * fact changes, those are the members' entries. Nothing here is a contract: a predicted slot is
 * checked where it is used, and a getter, a Proxy, a deleted or an added field only miss the
 * prediction. */
typedef enum { TA_RELATE_LIST, TA_RELATE_FLOW, TA_RELATE_PREDICT } ta_relate_phase;

/* A node's value, left on the walk's stack for its parent. */
typedef struct {
    ta_relation_value value;
    uint32_t start;
    uint16_t symbol, field;
    bool expression; /* An expression's value, not punctuation, a keyword or trivia. */
} ta_relate_entry;

/* How a member is used: read, written (an assignment's target, an update's operand), or neither
 * that can be told (delete, a pattern, parentheses), which gets no prediction. */
typedef enum { TA_RELATE_READ, TA_RELATE_WRITE, TA_RELATE_OTHER } ta_relate_use;

typedef struct {
    uint32_t binding, start;
    ta_relation_value value;
} ta_relate_write_site;

/* One target node of a for-in or for-of head's pattern, with the value it destructures. */
typedef struct {
    tinyparse_tree_cursor_storage node;
    ta_relation_value value;
} ta_relate_pattern_frame;

/* A stretch of the source, from start up to end. */
typedef struct {
    uint32_t start, end;
} ta_relate_span;

/* A member of a receiver's sites, by name (empty for an index). */
typedef struct {
    const ta_relation_value *receiver;
    ta_bytes name;
} ta_relate_member;

/* A write of a value to a binding, which replaces what a followed local holds or only adds to it. */
typedef struct {
    uint32_t binding;
    const ta_relation_value *value;
    bool replaces;
} ta_relate_binding_write;

/* Two fields of a node, whose child expressions join. */
typedef struct {
    ta_grammar_field one, other;
} ta_relate_field_pair;

typedef struct {
    uint32_t base, start, function, site;
    uint32_t tail; /* A call_tail's place among the source's, in document order, or TA_RESOLVE_NONE. */
    /* A part that may not run (ta_relate_may_skip): what the followed locals written inside it
     * held on entering it, saved[save_base, + save_count), joined back on leaving it; weak when
     * there was no room to save them, so writes inside only add. A function's: the weak parts
     * around it, which its own locals do not see. */
    uint32_t save_base, save_count, outer_weak;
    bool weak, skippable, erased;
    /* Passed through on the way to a function a changed fact reaches, inside one none reaches:
     * the walk only enters the nodes that hold such a function, and does nothing at them. */
    bool transit;
    bool ends; /* A part that may not run, which a return or a throw always leaves: what it wrote does not flow on. */
    uint16_t symbol, field;
    /* A member_or_call's value so far, and the receiver and name of its last step (an empty name
     * for an index), when the last step was a member; whether its head is this. */
    ta_relation_value chain, receiver;
    ta_bytes name;
    bool member, head_this;
    /* An assignment's member target, from its left side. */
    ta_relation_value target;
    ta_bytes target_name;
    bool target_member;
} ta_relate_frame;

/* A function that read a fact, and the next reader of the same fact (one-based, 0 ends). */
typedef struct {
    uint32_t function, next;
} ta_relate_reader;

typedef struct {
    const ta_resolve_request *request;
    ta_resolved_source *out;
    ta_resolved_relations *relations;
    ta_relation_link *link;
    ta_resolve_walk names; /* Its request and text: what ta_object_fields and ta_shape_key read. */
    ta_bytes text;
    tinyparse_tree_cursor_storage storage;
    ta_relate_frame *frames;
    ta_relate_entry *entries;
    ta_relate_pattern_frame *pattern_stack;
    uint32_t pattern_capacity;
    /* Per call_tail, where it starts (the list walk's), and the member entry the last walk of it
     * predicted (start 0 for none): once no fact changes, the predictions of the facts. */
    uint32_t *tail_start;
    ta_resolved_member *predicted;
    uint32_t tails_seen, tail_capacity;
    ta_bytes *field_names;
    ta_relation_value *field_values;
    /* Locals followed in document order (ta_relate_bindings): per binding, what calls pass a
     * parameter, what it holds at the walk's point, whether it is followed; per function (the
     * module's last), its followed bindings from local_first[f], local_count[f] in locals. */
    ta_relation_value *entry, *current;
    bool *flowing;
    uint32_t *locals, *local_first, *local_count;
    /* Each write of a followed local by name, by binding (from write_first[b], write_count[b]) in
     * document order: where it is, and what it wrote in the last walk, for the loops around it. */
    ta_relate_write_site *writes;
    const ta_relate_write_site *noted; /* The same writes, all in document order. */
    uint32_t *write_first, *write_count;
    uint32_t write_total, write_capacity;
    ta_relate_write_site *saved; /* The parts' saved locals (start unused). */
    uint32_t saved_count, saved_capacity, weak_depth;
    uint32_t depth, frame_capacity, entry_count, entry_capacity, predicted_count;
    uint32_t sites_seen, object_sites, constructions_seen, fields_seen, field_capacity, parameters_seen, parameter_capacity;
    /* Which functions read each fact, so that a flow walk after the first enters only the
     * functions a changed fact reaches (ta_relate_stale). Facts are numbered: the bindings, then
     * the functions' results, then the sites' field values. Per fact the first of its readers in
     * readers (one-based, 0 for none) and the function that noted a read last (one-based); per function
     * whether a fact it read changed since it was last walked. Past the readers' capacity, every
     * walk enters every function (every). */
    ta_relate_reader *readers;
    uint32_t *reader_first, *last_reader;
    uint32_t reader_count, reader_capacity, pass;
    bool *dirty;
    bool every, skip_children, exhausted;
    ta_relate_phase phase;
    bool changed;
    uint64_t work, work_limit;
} ta_relate_walk;

static const ta_relation_value ta_relation_unknown = {.other = true};

/* Joins value into *into; true when *into grew. */
static bool ta_relation_join(ta_relation_value *into, const ta_relation_value *value)
{
    if (into->top) return false;
    if (value->top) {
        *into = (ta_relation_value){.top = true, .other = true};
        return true;
    }
    bool changed = value->other && !into->other;
    into->other = into->other || value->other;
    for (uint32_t i = 0; i < value->count; ++i) {
        uint32_t site = value->sites[i], at = 0;
        while (at < into->count && into->sites[at] < site) ++at;
        if (at < into->count && into->sites[at] == site) continue;
        if (into->count == TA_RELATION_WIDTH) {
            *into = (ta_relation_value){.top = true, .other = true};
            return true;
        }
        for (uint32_t j = into->count; j > at; --j) into->sites[j] = into->sites[j - 1];
        into->sites[at] = site;
        ++into->count;
        changed = true;
    }
    return changed;
}

/* A walk may grow a fact at most TA_RELATION_WIDTH + 2 times (one site at a time, other, top);
 * the extra functions * functions term covers the passes a reverse-ordered function chain needs,
 * each pass visiting the tree's function declarations. */
uint64_t ta_relation_work_limit(ta_relation_work_counts counts)
{
    uint64_t units = counts.nodes + counts.bindings + counts.functions + counts.fields + 1;
    units += counts.functions * counts.functions;
    uint64_t height = TA_RELATION_WIDTH + 2;
    return units > UINT64_MAX / height ? UINT64_MAX : units * height;
}

/* Queues a source whose facts may have grown from a linked call or its result. */
void ta_relation_enqueue(ta_relation_link *link, uint32_t source)
{
    if (link == NULL || !link->propagate || link->exhausted || source >= link->source_count) return;
    if (link->predict != NULL) link->predict[source] = true;
    if (link->queued == NULL || link->queue_next == NULL || link->queued[source]) return;
    link->queued[source] = true;
    link->queue_next[source] = UINT32_MAX;
    if (link->queue_tail == UINT32_MAX) link->queue_head = source;
    else link->queue_next[link->queue_tail] = source;
    link->queue_tail = source;
}

/* Makes every fact of a source anything: no member prediction then rests on an unfinished walk. */
void ta_relate_unknown_all(ta_resolved_source *resolved)
{
    ta_resolved_relations *relations = &resolved->relations;
    if (relations->bindings == NULL) return;
    ta_relation_value anything = {.top = true, .other = true};
    for (uint32_t i = 0; i < resolved->binding_count; ++i) relations->bindings[i] = anything;
    for (uint32_t i = 0; i < resolved->function_count; ++i) relations->results[i] = anything;
    for (uint32_t i = 0; i < relations->field_count; ++i) relations->field_values[i] = anything;
}

/* The numbers of a function's result and of a site's field among the facts. */
static uint32_t ta_relate_result_fact(const ta_relate_walk *walk, uint32_t function)
{
    return walk->out->binding_count + function;
}

static uint32_t ta_relate_field_fact(const ta_relate_walk *walk, const ta_relation_site *site, uint32_t slot)
{
    return walk->out->binding_count + walk->out->function_count + (uint32_t)(site->fields - walk->field_values) + slot;
}

static ta_relation_value *ta_relate_fact_value(const ta_relate_walk *walk, uint32_t fact)
{
    uint32_t bindings = walk->out->binding_count, results = bindings + walk->out->function_count;
    if (fact < bindings) return &walk->relations->bindings[fact];
    return fact < results ? &walk->relations->results[fact - bindings] : &walk->field_values[fact - results];
}

/* The function the walk is in (the node it enters or leaves), or TA_RESOLVE_NONE at the top. */
static uint32_t ta_relate_walking(const ta_relate_walk *walk)
{
    return walk->frames[walk->depth].function;
}

/* The reader a function stands for among the dirty flags: itself, or for the code at the top, one
 * past the last function. */
static uint32_t ta_relate_reader_of(const ta_relate_walk *walk, uint32_t function)
{
    return function == TA_RESOLVE_NONE ? walk->out->function_count : function;
}

/* A read of a fact by the function the walk is in: a change of the fact makes it walk again. */
static const ta_relation_value *ta_relate_read(ta_relate_walk *walk, uint32_t fact)
{
    uint32_t function = ta_relate_reader_of(walk, ta_relate_walking(walk));
    if (walk->phase == TA_RELATE_FLOW && !walk->every && walk->last_reader[fact] != function + 1) {
        walk->last_reader[fact] = function + 1;
        if (walk->reader_count == walk->reader_capacity) walk->every = true;
        else {
            walk->readers[walk->reader_count] = (ta_relate_reader){.function = function, .next = walk->reader_first[fact]};
            walk->reader_first[fact] = ++walk->reader_count;
        }
    }
    return ta_relate_fact_value(walk, fact);
}

/* A function whose input grew walks again, and so does the whole tree. */
static void ta_relate_touch(ta_relate_walk *walk, uint32_t function)
{
    walk->changed = true;
    walk->dirty[ta_relate_reader_of(walk, function)] = true;
}

/* Joins into a fact the walks keep: a change makes another walk of the functions that read it. */
static void ta_relate_fact(ta_relate_walk *walk, uint32_t fact, const ta_relation_value *value)
{
    if (!ta_relation_join(ta_relate_fact_value(walk, fact), value)) return;
    walk->changed = true;
    if (walk->link != NULL && walk->link->propagate && walk->phase == TA_RELATE_FLOW) {
        uint32_t bindings = walk->out->binding_count;
        if (fact >= bindings && fact < bindings + walk->out->function_count) walk->link->result_grew = true;
    }
    for (uint32_t link = walk->reader_first[fact]; link != 0; link = walk->readers[link - 1].next)
        walk->dirty[walk->readers[link - 1].function] = true;
}

/* Whether a function, or one inside it, read a fact that changed since it was last walked: the
 * functions inside it follow it in document order, up to its end. */
static bool ta_relate_stale(const ta_relate_walk *walk, uint32_t function)
{
    const ta_resolved_source *out = walk->out;
    if (walk->dirty[function]) return true;
    for (uint32_t inner = function + 1; inner < out->function_count && out->functions[inner].start < out->functions[function].end; ++inner)
        if (walk->dirty[inner]) return true;
    return false;
}

/* Whether a function that starts between start and end read a fact that changed. */
static bool ta_relate_dirty_within(const ta_relate_walk *walk, uint32_t start, uint32_t end)
{
    const ta_resolved_source *out = walk->out;
    uint32_t low = 0, high = out->function_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (out->functions[middle].start < start) low = middle + 1;
        else high = middle;
    }
    for (uint32_t function = low; function < out->function_count && out->functions[function].start < end; ++function)
        if (walk->dirty[function]) return true;
    return false;
}

/* The walk does not enter the node under the cursor: the sites inside it are passed over too. */
static void ta_relate_pass_over(ta_relate_walk *walk, uint32_t end)
{
    uint32_t low = walk->sites_seen, high = walk->object_sites;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (walk->relations->sites[middle].start < end) low = middle + 1;
        else high = middle;
    }
    walk->sites_seen = low;
    low = walk->tails_seen;
    high = walk->tail_capacity;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (walk->tail_start[middle] < end) low = middle + 1;
        else high = middle;
    }
    walk->tails_seen = low;
    walk->skip_children = true;
}

static ta_relation_value ta_relation_site_value(uint32_t site)
{
    return (ta_relation_value){.count = 1, .sites = {site}};
}

/* Whether the flow knows all of a function's callers, as the relations ask: new passes its
 * arguments as a call does, so a constructed function's parameters still take what calls pass. */
static bool ta_relate_callers_known(const ta_resolved_flow *flow, uint32_t function)
{
    return (flow->escape[function] & ~TA_ESCAPE_CONSTRUCTED) == 0;
}

static tinyparse_tree_cursor *ta_relate_cursor(ta_relate_walk *walk)
{
    return (tinyparse_tree_cursor *)&walk->storage;
}

/* The binding a node at start declares, or TA_RESOLVE_NONE. */
static uint32_t ta_relate_declared(const ta_relate_walk *walk, uint32_t start)
{
    const ta_resolved_source *out = walk->out;
    return ta_resolve_find((ta_resolve_table){out->bindings, out->binding_count, sizeof *out->bindings}, start);
}

/* The binding an identifier at start refers to, or TA_RESOLVE_NONE. */
static uint32_t ta_relate_referred(const ta_relate_walk *walk, uint32_t start)
{
    const ta_resolved_source *out = walk->out;
    uint32_t reference = ta_resolve_find((ta_resolve_table){out->references, out->reference_count, sizeof *out->references}, start);
    return reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : out->references[reference].binding;
}

/* The function the node under the cursor opens, or TA_RESOLVE_NONE. */
static uint32_t ta_relate_function_at(const ta_relate_walk *walk, uint32_t start, ta_grammar_symbol symbol)
{
    const ta_resolved_source *out = walk->out;
    uint32_t function = ta_resolve_find((ta_resolve_table){out->functions, out->function_count, sizeof *out->functions}, start);
    return function != TA_RESOLVE_NONE && out->functions[function].symbol == symbol ? function : TA_RESOLVE_NONE;
}

static bool ta_relate_function_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
           symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_method_definition;
}

/* A literal's field names in slot order, as resolve lists a literal's shape. */
static uint32_t ta_relate_list_fields(const ta_relate_walk *walk, const tinyparse_tree_cursor_storage *object, ta_field_search *search)
{
    *search = (ta_field_search){.ordinal = TA_RESOLVE_NONE};
    tinyparse_tree_cursor_storage storage = *object;
    (void)ta_object_fields(&walk->names, search, (tinyparse_tree_cursor *)&storage);
    return search->count;
}

/* The slot of a name in a site, or TA_RESOLVE_NONE. */
static uint32_t ta_relate_slot(const ta_relation_site *site, ta_bytes name)
{
    for (uint32_t slot = 0; slot < site->field_count; ++slot)
        if (ta_resolve_same_name(site->names[slot], name)) return slot;
    return TA_RESOLVE_NONE;
}

/* Whether a node's subtree reads this, outside the functions inside it that have their own. */
static bool ta_relate_mentions_this(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage storage = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_this || symbol == TA_GRAMMAR_kw_super) return true;
        bool own = depth > 0 && (symbol == TA_GRAMMAR_function_expression || symbol == TA_GRAMMAR_function_declaration ||
            symbol == TA_GRAMMAR_method_definition || symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression);
        if (!own && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        for (;;) {
            if (depth == 0) return false;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            (void)tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* The name of a `this.name` target, or an empty name. */
static ta_bytes ta_relate_this_member(const ta_relate_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    ta_bytes name = {0};
    if (ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call || !tinyparse_tree_cursor_goto_first_child(cursor)) return name;
    uint32_t parts = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (ta_trivia(symbol)) continue;
        if (parts++ == 0) {
            if (symbol != TA_GRAMMAR_kw_this) return (ta_bytes){0};
            continue;
        }
        tinyparse_tree_cursor_storage property = storage, first = storage;
        if (parts > 2 || symbol != TA_GRAMMAR_call_tail ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
            !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT) return (ta_bytes){0};
        uint32_t start = tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&property);
        name = (ta_bytes){walk->text.data + start, tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&property) - start};
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return parts == 2 ? name : (ta_bytes){0};
}

/* One expression of a constructor's statement: a chain of `this.name = ` writes, listed as they
 * run (the innermost first), whose value reads no this; false where the listing stops. */
static bool ta_relate_construction_writes(const ta_relate_walk *walk, const tinyparse_tree_cursor_storage *expression, ta_field_search *search)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_bytes chain[TA_LITERAL_FIELDS];
    uint32_t count = 0;
    tinyparse_tree_cursor_storage node = *expression;
    while (ta_symbol(syntax, (tinyparse_tree_cursor *)&node) == TA_GRAMMAR_assignment_expression) {
        tinyparse_tree_cursor_storage left = node, operator = node, right = node;
        if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&left, TA_GRAMMAR_FIELD_left) ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&operator, TA_GRAMMAR_FIELD_operator) ||
            ta_symbol(syntax, (tinyparse_tree_cursor *)&operator) != TA_GRAMMAR_TOKEN_EQUALS ||
            !ta_goto_field(syntax, (tinyparse_tree_cursor *)&right, TA_GRAMMAR_FIELD_right)) break;
        ta_bytes name = ta_relate_this_member(walk, &left);
        if (name.length == 0 || count == TA_LITERAL_FIELDS) break;
        chain[count++] = name;
        node = right;
    }
    if (ta_relate_mentions_this(syntax, &node)) return false;
    while (count > 0) ta_shape_field_found(search, chain[--count], (ta_node_key){0});
    return true;
}

/* The fields new makes of a function, in the order they are written: the this.name = v chains of
 * its body's statements, up to the first statement that reads this otherwise. */
static uint32_t ta_relate_construction_fields(const ta_relate_walk *walk, const tinyparse_tree_cursor_storage *function, ta_field_search *search)
{
    const ta_syntax *syntax = walk->request->syntax;
    *search = (ta_field_search){.ordinal = TA_RESOLVE_NONE};
    tinyparse_tree_cursor_storage body = *function;
    tinyparse_tree_cursor *statement = (tinyparse_tree_cursor *)&body;
    if (!ta_goto_field(syntax, statement, TA_GRAMMAR_FIELD_body) || ta_symbol(syntax, statement) != TA_GRAMMAR_statement_block ||
        !tinyparse_tree_cursor_goto_first_child(statement)) return 0;
    do {
        if (!ta_relate_mentions_this(syntax, &body)) continue;
        if (ta_symbol(syntax, statement) != TA_GRAMMAR_expression_statement) break;
        tinyparse_tree_cursor_storage expression = body;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&expression;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) break;
        bool listed = true;
        do {
            ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
            if (ta_trivia(symbol) || symbol == TA_GRAMMAR_semi || symbol == TA_GRAMMAR_TOKEN_COMMA) continue;
            if (symbol == TA_GRAMMAR_expression_sequence) {
                tinyparse_tree_cursor_storage item = expression;
                tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&item;
                if (!tinyparse_tree_cursor_goto_first_child(each)) continue;
                do {
                    ta_grammar_symbol kind = ta_symbol(syntax, each);
                    if (ta_trivia(kind) || kind == TA_GRAMMAR_TOKEN_COMMA) continue;
                    listed = listed && ta_relate_construction_writes(walk, &item, search);
                } while (listed && tinyparse_tree_cursor_goto_next_sibling(each));
                continue;
            }
            listed = listed && ta_relate_construction_writes(walk, &expression, search);
        } while (listed && tinyparse_tree_cursor_goto_next_sibling(cursor));
        if (!listed) break;
    } while (tinyparse_tree_cursor_goto_next_sibling(statement));
    return search->count;
}

/* The counts the tables need: sites, their fields, call tails, the tree's depth, and the most
 * entries the stack holds (the children of each node on a path from the root, at most). */
typedef struct { uint32_t sites, constructions, fields, tails, depth, entries, patterns; } ta_relate_counts;

static ta_relate_counts ta_relate_count(const ta_relate_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_relate_counts counts = {.entries = 1};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0, path = 1;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        bool erased = ta_erased_node(syntax, &storage);
        if (!erased && symbol == TA_GRAMMAR_object) {
            ta_field_search search;
            ++counts.sites;
            counts.fields += ta_relate_list_fields(walk, &storage, &search);
        } else if (!erased && symbol == TA_GRAMMAR_array) {
            ++counts.sites;
            ++counts.fields;
        } else if (!erased && (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression)) {
            ta_field_search search;
            uint32_t fields = ta_relate_construction_fields(walk, &storage, &search);
            counts.constructions += fields != 0;
            counts.fields += fields;
        } else if (!erased && (symbol == TA_GRAMMAR_array_pattern || symbol == TA_GRAMMAR_object_pattern ||
            symbol == TA_GRAMMAR_binding_target || symbol == TA_GRAMMAR_pattern_element ||
            symbol == TA_GRAMMAR_pattern_property || symbol == TA_GRAMMAR_rest_pattern)) ++counts.patterns;
        else if (symbol == TA_GRAMMAR_call_tail) ++counts.tails;
        path += erased ? 0 : tinyparse_tree_cursor_child_count(cursor);
        if (path > counts.entries) counts.entries = path;
        if (depth + 1 > counts.depth) counts.depth = depth + 1;
        if (!erased && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        for (;;) {
            path -= ta_erased_node(syntax, &storage) ? 0 : tinyparse_tree_cursor_child_count(cursor);
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return counts;
            --depth;
        }
    }
}

/* The list walk's work at a function: its simple parameters' bindings in order (a pattern's
 * position none, nothing after a rest), and whether it is async or a generator or a method (whose
 * result is anything). */
static void ta_relate_list_function(ta_relate_walk *walk, uint32_t function, ta_grammar_symbol symbol)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_relations *relations = walk->relations;
    relations->parameter_first[function] = walk->parameters_seen;
    tinyparse_tree_cursor_storage storage = walk->storage;
    tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&storage;
    if (symbol == TA_GRAMMAR_method_definition) relations->results[function] = ta_relation_unknown;
    if (!tinyparse_tree_cursor_goto_first_child(child)) return;
    do {
        ta_grammar_symbol kind = ta_symbol(syntax, child);
        ta_grammar_field field = ta_field(syntax, child);
        if (kind == TA_GRAMMAR_kw_async || kind == TA_GRAMMAR_TOKEN_ASTERISK) relations->results[function] = ta_relation_unknown;
        if (field != TA_GRAMMAR_FIELD_parameters) continue;
        if (kind == TA_GRAMMAR_identifier) {
            if (walk->parameters_seen < walk->parameter_capacity)
                relations->parameters[walk->parameters_seen++] = ta_relate_declared(walk, tinyparse_tree_cursor_start_byte(child));
            continue;
        }
        tinyparse_tree_cursor_storage list = storage;
        tinyparse_tree_cursor *parameter = (tinyparse_tree_cursor *)&list;
        if (kind != TA_GRAMMAR_formal_parameters || !tinyparse_tree_cursor_goto_first_child(parameter)) continue;
        do {
            if (ta_symbol(syntax, parameter) != TA_GRAMMAR_formal_parameter) continue;
            tinyparse_tree_cursor_storage first = list;
            tinyparse_tree_cursor *target = (tinyparse_tree_cursor *)&first;
            if (!tinyparse_tree_cursor_goto_first_child(target)) break;
            while (ta_trivia(ta_symbol(syntax, target)) && tinyparse_tree_cursor_goto_next_sibling(target)) {}
            if (ta_symbol(syntax, target) == TA_GRAMMAR_binding_target && !ta_only_child(syntax, target)) break;
            ta_grammar_symbol bound = ta_symbol(syntax, target);
            if (bound == TA_GRAMMAR_rest_pattern || walk->parameters_seen == walk->parameter_capacity) break;
            relations->parameters[walk->parameters_seen++] = bound == TA_GRAMMAR_identifier ?
                ta_relate_declared(walk, tinyparse_tree_cursor_start_byte(target)) : TA_RESOLVE_NONE;
        } while (tinyparse_tree_cursor_goto_next_sibling(parameter));
    } while (tinyparse_tree_cursor_goto_next_sibling(child));
    relations->parameter_count[function] = walk->parameters_seen - relations->parameter_first[function];
}

/* Notes a write by name at the walk's node (a binding, TA_RESOLVE_NONE for none). */
static void ta_relate_note_write(ta_relate_walk *walk, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE || walk->write_total == walk->write_capacity) return;
    walk->writes[walk->write_total++] = (ta_relate_write_site){.binding = binding, .start = walk->frames[walk->depth].start};
}

/* Notes the writes of a target: a name, or each name of what an assignment pattern is written as. */
static void ta_relate_note_target(ta_relate_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *target;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    if (ta_symbol(syntax, cursor) == TA_GRAMMAR_member_or_call) return;
    uint32_t depth = 0;
    for (;;) {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_identifier) ta_relate_note_write(walk, ta_relate_referred(walk, tinyparse_tree_cursor_start_byte(cursor)));
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        for (;;) {
            if (depth == 0) return;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            (void)tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* The list walk's work on entering a node: sites and their names, functions' parameters, writes
 * by name. */
static void ta_relate_list(ta_relate_walk *walk, ta_relate_frame *frame)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_relations *relations = walk->relations;
    ta_grammar_symbol symbol = (ta_grammar_symbol)frame->symbol;
    tinyparse_tree_cursor_storage target = walk->storage;
    switch (symbol) {
    case TA_GRAMMAR_assignment_expression: case TA_GRAMMAR_for_in_of:
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&target, TA_GRAMMAR_FIELD_left)) ta_relate_note_target(walk, &target);
        return;
    case TA_GRAMMAR_update_expression:
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&target, TA_GRAMMAR_FIELD_argument)) ta_relate_note_target(walk, &target);
        return;
    default:
        break;
    }
    if (frame->site != TA_RESOLVE_NONE) {
        ta_field_search search;
        uint32_t count = symbol == TA_GRAMMAR_object ? ta_relate_list_fields(walk, &walk->storage, &search) : 0;
        uint32_t values = symbol == TA_GRAMMAR_object ? count : 1;
        if (walk->fields_seen + values > walk->field_capacity) values = count = 0;
        ta_bytes *names = walk->field_names + walk->fields_seen;
        for (uint32_t slot = 0; slot < count; ++slot) names[slot] = search.names[slot];
        relations->sites[frame->site] = (ta_relation_site){.start = frame->start, .symbol = frame->symbol,
            .field_count = (uint8_t)count, .names = names, .fields = values ? walk->field_values + walk->fields_seen : NULL};
        walk->fields_seen += values;
        return;
    }
    if (ta_relate_function_symbol(symbol)) {
        bool opens = frame->function != TA_RESOLVE_NONE && frame->function != (walk->depth ? walk->frames[walk->depth - 1].function : TA_RESOLVE_NONE);
        if (opens) ta_relate_list_function(walk, frame->function, symbol);
        ta_field_search search;
        uint32_t count = opens && (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression) ?
            ta_relate_construction_fields(walk, &walk->storage, &search) : 0;
        uint32_t site = walk->object_sites + walk->constructions_seen;
        if (count != 0 && site < relations->site_count && walk->fields_seen + count <= walk->field_capacity) {
            ta_bytes *names = walk->field_names + walk->fields_seen;
            for (uint32_t slot = 0; slot < count; ++slot) names[slot] = search.names[slot];
            relations->sites[site] = (ta_relation_site){.start = frame->start, .symbol = TA_GRAMMAR_object,
                .field_count = (uint8_t)count, .names = names, .fields = walk->field_values + walk->fields_seen};
            walk->fields_seen += count;
            ++walk->constructions_seen;
            relations->construction[frame->function] = site;
        }
        return;
    }
    if (symbol == TA_GRAMMAR_variable_declarator) {
        tinyparse_tree_cursor_storage value = walk->storage;
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&target, TA_GRAMMAR_FIELD_name) &&
            ta_goto_field(syntax, (tinyparse_tree_cursor *)&value, TA_GRAMMAR_FIELD_value) && ta_only_child(syntax, (tinyparse_tree_cursor *)&target) &&
            ta_symbol(syntax, (tinyparse_tree_cursor *)&target) == TA_GRAMMAR_identifier)
            ta_relate_note_write(walk, ta_relate_declared(walk, tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&target)));
    }
}

/* The followed locals of a function (TA_RESOLVE_NONE: the module's), as a range of walk->locals. */
static const uint32_t *ta_relate_locals(const ta_relate_walk *walk, uint32_t function, uint32_t *count)
{
    uint32_t index = function == TA_RESOLVE_NONE ? walk->out->function_count : function;
    *count = walk->local_count[index];
    return walk->locals + walk->local_first[index];
}

/* A function's followed locals at its entry: a parameter holds what its calls pass, any other
 * local nothing yet (undefined). */
static void ta_relate_open_locals(ta_relate_walk *walk, uint32_t function)
{
    uint32_t count;
    const uint32_t *locals = ta_relate_locals(walk, function, &count);
    for (uint32_t i = 0; i < count; ++i)
        walk->current[locals[i]] = walk->out->bindings[locals[i]].kind == TA_BIND_PARAMETER ? walk->entry[locals[i]] : (ta_relation_value){0};
}

/* At a loop's start (or a catch's), a followed local of its function may also hold what a write
 * between start and end wrote, in the last walk: what a later iteration (or a throw) starts with. */
static void ta_relate_widen_locals(ta_relate_walk *walk, uint32_t function, const ta_relate_span *span)
{
    uint32_t count;
    const uint32_t *locals = ta_relate_locals(walk, function, &count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t binding = locals[i];
        const ta_relate_write_site *writes = walk->writes + walk->write_first[binding];
        for (uint32_t w = 0; w < walk->write_count[binding]; ++w)
            if (writes[w].start >= span->start && writes[w].start < span->end) (void)ta_relation_join(&walk->current[binding], &writes[w].value);
    }
}

/* Whether a write of a binding lies in a span. */
static bool ta_relate_written_in(const ta_relate_walk *walk, uint32_t binding, const ta_relate_span *span)
{
    const ta_relate_write_site *writes = walk->writes + walk->write_first[binding];
    for (uint32_t w = 0; w < walk->write_count[binding]; ++w)
        if (writes[w].start >= span->start && writes[w].start < span->end) return true;
    return false;
}

/* Entering a part that may not run: saves what the followed locals written inside it hold. */
static void ta_relate_save_locals(ta_relate_walk *walk, ta_relate_frame *frame, uint32_t end)
{
    uint32_t count;
    frame->save_base = walk->saved_count;
    /* Most parts write no local by name at all: the writes in document order tell at once. */
    uint32_t low = 0, high = walk->write_total;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (walk->noted[middle].start < frame->start) low = middle + 1;
        else high = middle;
    }
    if (low == walk->write_total || walk->noted[low].start >= end) return;
    const uint32_t *locals = ta_relate_locals(walk, frame->function, &count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!ta_relate_written_in(walk, locals[i], &(ta_relate_span){.start = frame->start, .end = end})) continue;
        if (walk->saved_count == walk->saved_capacity) {
            walk->saved_count = frame->save_base;
            frame->weak = true;
            ++walk->weak_depth;
            return;
        }
        walk->saved[walk->saved_count++] = (ta_relate_write_site){.binding = locals[i], .value = walk->current[locals[i]]};
    }
    frame->save_count = walk->saved_count - frame->save_base;
}

/* Leaving a part that may not run: each local it wrote holds what it held before it as well. */
static void ta_relate_merge_locals(ta_relate_walk *walk, ta_relate_frame *frame)
{
    for (uint32_t i = 0; i < frame->save_count; ++i) {
        const ta_relate_write_site *saved = &walk->saved[frame->save_base + i];
        if (frame->ends) walk->current[saved->binding] = saved->value;
        else (void)ta_relation_join(&walk->current[saved->binding], &saved->value);
    }
    walk->saved_count = frame->save_base;
    if (frame->weak) --walk->weak_depth;
}

/* Whether a node may not run when its parent does, or may run after another: a branch, a loop's
 * part, a switch's body or case, a try statement's blocks, a label's statement, the right side of
 * a logical operator. */
static bool ta_relate_may_skip(const ta_relate_frame *parent, const ta_relate_frame *frame)
{
    switch (parent->symbol) {
    case TA_GRAMMAR_switch_body:
        return true;
    case TA_GRAMMAR_if_statement:
        return frame->field == TA_GRAMMAR_FIELD_consequence || frame->symbol == TA_GRAMMAR_else_clause;
    case TA_GRAMMAR_ternary_expression:
        return frame->field == TA_GRAMMAR_FIELD_consequence || frame->field == TA_GRAMMAR_FIELD_alternative;
    case TA_GRAMMAR_logical_or_expression: case TA_GRAMMAR_logical_and_expression: case TA_GRAMMAR_nullish_expression:
        return frame->field == TA_GRAMMAR_FIELD_right;
    case TA_GRAMMAR_while_statement: case TA_GRAMMAR_do_statement: case TA_GRAMMAR_for_statement:
    case TA_GRAMMAR_switch_statement: case TA_GRAMMAR_try_statement: case TA_GRAMMAR_labeled_statement:
        return true;
    default:
        return false;
    }
}

static void ta_relate_enter(ta_relate_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor *cursor = ta_relate_cursor(walk);
    ta_relate_frame *frame = &walk->frames[walk->depth];
    ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
    bool erased = ta_erased_node(syntax, &walk->storage);
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
    *frame = (ta_relate_frame){.base = walk->entry_count, .start = start, .symbol = (uint16_t)symbol,
        .field = (uint16_t)ta_field(syntax, cursor), .site = TA_RESOLVE_NONE, .save_base = walk->saved_count,
        .function = walk->depth ? walk->frames[walk->depth - 1].function : TA_RESOLVE_NONE, .tail = TA_RESOLVE_NONE, .erased = erased};
    /* Counted as ta_relate_count counts them. */
    if (symbol == TA_GRAMMAR_call_tail && walk->tails_seen < walk->tail_capacity) {
        frame->tail = walk->tails_seen++;
        if (walk->phase == TA_RELATE_LIST) walk->tail_start[frame->tail] = start;
    }
    if (erased) return;
    if (symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_array) {
        if (walk->sites_seen < walk->object_sites) frame->site = walk->sites_seen++;
    } else if (ta_relate_function_symbol(symbol)) {
        uint32_t function = ta_relate_function_at(walk, start, symbol);
        if (function != TA_RESOLVE_NONE) frame->function = function;
    }
    if (walk->phase == TA_RELATE_LIST) {
        ta_relate_list(walk, frame);
        return;
    }
    const ta_relate_frame *parent = walk->depth ? &walk->frames[walk->depth - 1] : NULL;
    /* After the first flow walk, a function no changed fact reaches would add nothing: the walk
     * passes over it and the sites inside it, or through it to the functions inside it that one
     * reaches. The code at the top is a reader of its own. */
    bool partial = walk->phase == TA_RELATE_FLOW && walk->pass > 0 && !walk->every;
    bool opens = parent == NULL || (ta_relate_function_symbol(symbol) && frame->function != parent->function);
    if (ta_relate_function_symbol(symbol)) {
        frame->outer_weak = walk->weak_depth;
        walk->weak_depth = 0;
    }
    if (opens) {
        uint32_t reader = ta_relate_reader_of(walk, frame->function);
        if (partial && parent != NULL && !ta_relate_stale(walk, frame->function)) {
            ta_relate_pass_over(walk, tinyparse_tree_cursor_end_byte(cursor));
            return;
        }
        if (partial && !walk->dirty[reader]) {
            frame->transit = true;
            return;
        }
        if (walk->phase == TA_RELATE_FLOW) walk->dirty[reader] = false;
        ta_relate_open_locals(walk, frame->function);
        return;
    }
    if (parent->transit) {
        uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
        frame->transit = true;
        if (!ta_relate_dirty_within(walk, start, end)) ta_relate_pass_over(walk, end);
        return;
    }
    if (ta_relate_function_symbol(symbol)) return;
    if (ta_relate_may_skip(parent, frame)) {
        frame->skippable = true;
        ta_relate_save_locals(walk, frame, tinyparse_tree_cursor_end_byte(cursor));
    }
    /* A loop's body runs again after it writes, and a catch or finally block may start anywhere
     * in its try statement: what its locals hold there includes what those writes wrote. */
    if (symbol == TA_GRAMMAR_while_statement || symbol == TA_GRAMMAR_do_statement || symbol == TA_GRAMMAR_for_statement)
        ta_relate_widen_locals(walk, frame->function, &(ta_relate_span){.start = start, .end = tinyparse_tree_cursor_end_byte(cursor)});
    if ((symbol == TA_GRAMMAR_catch_clause || symbol == TA_GRAMMAR_finally_clause) && parent->symbol == TA_GRAMMAR_try_statement) {
        uint32_t try_end = start;
        tinyparse_tree_cursor_storage holder = walk->storage;
        if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&holder)) try_end = tinyparse_tree_cursor_end_byte((tinyparse_tree_cursor *)&holder);
        ta_relate_widen_locals(walk, frame->function, &(ta_relate_span){.start = parent->start, .end = try_end});
    }
}

/* The first child entry of a field, or NULL. */
static const ta_relate_entry *ta_relate_child(const ta_relate_walk *walk, const ta_relate_frame *frame, ta_grammar_field field)
{
    for (uint32_t at = frame->base; at < walk->entry_count; ++at)
        if (walk->entries[at].field == field) return &walk->entries[at];
    return NULL;
}

/* The join of the child expressions of either of two fields. */
static ta_relation_value ta_relate_children(const ta_relate_walk *walk, const ta_relate_frame *frame, const ta_relate_field_pair *fields)
{
    ta_relation_value value = {0};
    for (uint32_t at = frame->base; at < walk->entry_count; ++at)
        if (walk->entries[at].expression && (walk->entries[at].field == fields->one || walk->entries[at].field == fields->other))
            (void)ta_relation_join(&value, &walk->entries[at].value);
    return value;
}

/* The value of the last expression among the children, or nothing. */
static ta_relation_value ta_relate_last(const ta_relate_walk *walk, const ta_relate_frame *frame)
{
    for (uint32_t at = walk->entry_count; at > frame->base; --at)
        if (walk->entries[at - 1].expression) return walk->entries[at - 1].value;
    return (ta_relation_value){0};
}

/* What a field of a value's sites may hold; anything when a site is not an object literal. */
static ta_relation_value ta_relate_field(ta_relate_walk *walk, const ta_relation_value *receiver, ta_bytes name)
{
    if (receiver->top) return ta_relation_unknown;
    ta_relation_value value = {.other = receiver->other};
    for (uint32_t i = 0; i < receiver->count; ++i) {
        const ta_relation_site *site = (receiver->sites[i] & TA_RELATION_FUNCTION) ? NULL : &walk->relations->sites[receiver->sites[i]];
        uint32_t slot = site != NULL && site->symbol == TA_GRAMMAR_object ? ta_relate_slot(site, name) : TA_RESOLVE_NONE;
        if (slot != TA_RESOLVE_NONE) (void)ta_relation_join(&value, ta_relate_read(walk, ta_relate_field_fact(walk, site, slot)));
        else value.other = true; /* A prototype's, a function's or an added field. */
    }
    return value;
}

/* What the elements of a value's sites may hold; anything when a site is not an array literal. */
static ta_relation_value ta_relate_elements(ta_relate_walk *walk, const ta_relation_value *receiver)
{
    if (receiver->top) return ta_relation_unknown;
    ta_relation_value value = {.other = receiver->other};
    for (uint32_t i = 0; i < receiver->count; ++i) {
        const ta_relation_site *site = (receiver->sites[i] & TA_RELATION_FUNCTION) ? NULL : &walk->relations->sites[receiver->sites[i]];
        if (site != NULL && site->symbol == TA_GRAMMAR_array && site->fields != NULL)
            (void)ta_relation_join(&value, ta_relate_read(walk, ta_relate_field_fact(walk, site, 0)));
        else value.other = true;
    }
    return value;
}

/* Whether every site of a value is an array literal. */
static bool ta_relate_arrays(const ta_relate_walk *walk, const ta_relation_value *receiver)
{
    if (receiver->top || receiver->count == 0) return false;
    for (uint32_t i = 0; i < receiver->count; ++i)
        if ((receiver->sites[i] & TA_RELATION_FUNCTION) || walk->relations->sites[receiver->sites[i]].symbol != TA_GRAMMAR_array ||
            walk->relations->sites[receiver->sites[i]].fields == NULL) return false;
    return true;
}

/* Unknown code may get value: whatever it stores in an array literal among value's sites, or in an
 * array literal a field or an element of those sites holds, the elements of that literal may hold.
 * Deeper nesting, and a value past TA_RELATION_WIDTH sites (top), are not followed: facts are
 * predictions, which a guarded read or write checks. */
static void ta_relate_escape(ta_relate_walk *walk, const ta_relation_value *value)
{
    const ta_relation_site *sites = walk->relations->sites;
    for (uint32_t i = 0; !value->top && i < value->count; ++i) {
        if (value->sites[i] & TA_RELATION_FUNCTION) continue;
        const ta_relation_site *site = &sites[value->sites[i]];
        if (site->fields == NULL) continue;
        bool array = site->symbol == TA_GRAMMAR_array;
        for (uint32_t slot = 0; slot < (array ? 1u : site->field_count); ++slot) {
            ta_relation_value held = *ta_relate_read(walk, ta_relate_field_fact(walk, site, slot));
            for (uint32_t j = 0; !held.top && j < held.count; ++j) {
                const ta_relation_site *inner = (held.sites[j] & TA_RELATION_FUNCTION) ? NULL : &sites[held.sites[j]];
                if (inner != NULL && inner->symbol == TA_GRAMMAR_array && inner->fields != NULL)
                    ta_relate_fact(walk, ta_relate_field_fact(walk, inner, 0), &ta_relation_unknown);
            }
        }
        if (array) ta_relate_fact(walk, ta_relate_field_fact(walk, site, 0), &ta_relation_unknown);
    }
}

/* A write of value into a member of a receiver's sites: an object literal's field it lists, or
 * an array literal's elements (an index, its name empty). Where no fact keeps it (a receiver not
 * followed, a field a literal does not list, a function's), code the walk does not follow may read
 * it: it escapes. */
static void ta_relate_write(ta_relate_walk *walk, const ta_relate_member *member, const ta_relation_value *value)
{
    const ta_relation_value *receiver = member->receiver;
    ta_bytes name = member->name;
    bool kept = !receiver->top && !receiver->other;
    for (uint32_t i = 0; !receiver->top && i < receiver->count; ++i) {
        ta_relation_site *site = (receiver->sites[i] & TA_RELATION_FUNCTION) ? NULL : &walk->relations->sites[receiver->sites[i]];
        uint32_t slot = site == NULL || site->fields == NULL ? TA_RESOLVE_NONE : site->symbol == TA_GRAMMAR_array ? (name.length == 0 ? 0 : TA_RESOLVE_NONE) :
            name.length ? ta_relate_slot(site, name) : TA_RESOLVE_NONE;
        if (slot != TA_RESOLVE_NONE) ta_relate_fact(walk, ta_relate_field_fact(walk, site, slot), value);
        else kept = false;
    }
    if (!kept) ta_relate_escape(walk, value);
}

/* What a call of callee may return: the join of its functions' results; anything when a site is
 * not a function. */
static ta_relation_value ta_relate_result(ta_relate_walk *walk, const ta_relation_value *callee)
{
    if (callee->top) return ta_relation_unknown;
    ta_relation_value value = {.other = callee->other};
    for (uint32_t i = 0; i < callee->count; ++i) {
        if (callee->sites[i] & TA_RELATION_FUNCTION)
            (void)ta_relation_join(&value, ta_relate_read(walk, ta_relate_result_fact(walk, callee->sites[i] & ~TA_RELATION_FUNCTION)));
        else value.other = true;
    }
    return value;
}

/* The predicted slot of a member of a receiver, or TA_RESOLVE_NONE: the slot every object literal
 * among its sites that lists the name agrees on. A write is predicted only when every site lists
 * it, so it never makes a field a literal lacks. */
static uint32_t ta_relate_predict_slot(const ta_relate_walk *walk, const ta_relate_member *member, ta_relate_use use)
{
    const ta_relation_value *receiver = member->receiver;
    ta_bytes name = member->name;
    /* A write is predicted only when nothing unknown may reach it either. */
    if (receiver->top || receiver->count == 0 || use == TA_RELATE_OTHER || (use == TA_RELATE_WRITE && receiver->other)) return TA_RESOLVE_NONE;
    uint32_t ordinal = TA_RESOLVE_NONE;
    for (uint32_t i = 0; i < receiver->count; ++i) {
        /* A read predicts from the object literals; a function or an array literal only misses. */
        const ta_relation_site *site = (receiver->sites[i] & TA_RELATION_FUNCTION) ? NULL : &walk->relations->sites[receiver->sites[i]];
        if (site == NULL || site->symbol != TA_GRAMMAR_object) {
            if (use == TA_RELATE_WRITE) return TA_RESOLVE_NONE;
            continue;
        }
        uint32_t slot = ta_relate_slot(site, name);
        if (slot == TA_RESOLVE_NONE) {
            if (use == TA_RELATE_WRITE) return TA_RESOLVE_NONE;
            continue;
        }
        if (ordinal != TA_RESOLVE_NONE && ordinal != slot) return TA_RESOLVE_NONE;
        ordinal = slot;
    }
    return ordinal < TA_LITERAL_FIELDS ? ordinal : TA_RESOLVE_NONE;
}

/* How the member_or_call of a frame is used by its parent, when its last step is the member. */
static ta_relate_use ta_relate_member_use(const ta_relate_walk *walk, uint32_t chain_depth)
{
    if (chain_depth == 0) return TA_RELATE_READ;
    const ta_relate_frame *chain = &walk->frames[chain_depth], *parent = &walk->frames[chain_depth - 1];
    switch (parent->symbol) {
    case TA_GRAMMAR_assignment_expression:
        return chain->field == TA_GRAMMAR_FIELD_left ? TA_RELATE_WRITE : TA_RELATE_READ;
    case TA_GRAMMAR_update_expression:
        return TA_RELATE_WRITE;
    case TA_GRAMMAR_prefixed_unary_expression: {
        ta_bytes text = {walk->text.data + parent->start, walk->text.length - parent->start};
        return text.length >= 6 && ta_equal((ta_bytes){text.data, 6}, ta_text("delete")) ? TA_RELATE_OTHER : TA_RELATE_READ;
    }
    case TA_GRAMMAR_for_in_of:
        return chain->field == TA_GRAMMAR_FIELD_left ? TA_RELATE_OTHER : TA_RELATE_READ;
    case TA_GRAMMAR_parenthesized_expression: case TA_GRAMMAR_array: case TA_GRAMMAR_array_element:
    case TA_GRAMMAR_spread_element: case TA_GRAMMAR_pair: case TA_GRAMMAR_object_member: case TA_GRAMMAR_object:
    case TA_GRAMMAR_rest_pattern: case TA_GRAMMAR_pattern_element: case TA_GRAMMAR_pattern_property:
    case TA_GRAMMAR_array_pattern: case TA_GRAMMAR_object_pattern: {
        /* Inside what an assignment pattern is written as: a target when the outermost of them is
         * an assignment's or a for-in or for-of head's left side, a read otherwise. */
        uint32_t depth = chain_depth - 1;
        while (depth > 0) {
            switch (walk->frames[depth - 1].symbol) {
            case TA_GRAMMAR_parenthesized_expression: case TA_GRAMMAR_array: case TA_GRAMMAR_array_element:
            case TA_GRAMMAR_spread_element: case TA_GRAMMAR_pair: case TA_GRAMMAR_object_member: case TA_GRAMMAR_object:
            case TA_GRAMMAR_rest_pattern: case TA_GRAMMAR_pattern_element: case TA_GRAMMAR_pattern_property:
            case TA_GRAMMAR_array_pattern: case TA_GRAMMAR_object_pattern:
                --depth;
                continue;
            default:
                break;
            }
            break;
        }
        if (depth == 0) return TA_RELATE_READ;
        ta_grammar_symbol holder = (ta_grammar_symbol)walk->frames[depth - 1].symbol;
        return (holder == TA_GRAMMAR_assignment_expression || holder == TA_GRAMMAR_for_in_of) &&
            walk->frames[depth].field == TA_GRAMMAR_FIELD_left ? TA_RELATE_OTHER : TA_RELATE_READ;
    }
    default:
        return TA_RELATE_READ;
    }
}

/* Records what this walk predicts for a call_tail's member (ordinal TA_RESOLVE_NONE for nothing),
 * in place of what an earlier walk did; a member that has an entry already gets none. */
static void ta_relate_note_member(ta_relate_walk *walk, uint32_t start, uint32_t ordinal)
{
    const ta_resolved_source *out = walk->out;
    uint32_t tail = walk->frames[walk->depth].tail;
    if (tail == TA_RESOLVE_NONE) return;
    bool predicted = ordinal != TA_RESOLVE_NONE &&
        ta_resolve_find((ta_resolve_table){out->members, out->member_count, sizeof *out->members}, start) == TA_RESOLVE_NONE;
    walk->predicted[tail] = predicted ? (ta_resolved_member){.start = start, .ordinal = ordinal} : (ta_resolved_member){0};
}

/* What a call of one of Array.prototype's natives does with an array literal it is called on
 * (ta_relate_array_method), by the native: what the call gives, what it may store in the literal's
 * elements, and what guest code it calls with (a callback, an element's toString, an iterator's
 * reader) gets. A derived result (slice, map, ...) is made by the receiver's species, which may
 * return the receiver itself or anything (a.constructor = {[Symbol.species]: () => a} makes
 * a.map(f) === a): it is the receiver's sites and anything, never a fresh array, and what the
 * method writes into it, the receiver's elements may hold. Holes and an empty array give undefined,
 * which adds no site. Any other method of an array literal may store anything in it. */
typedef enum {
    TA_RELATE_GIVES_OTHER,    /* Something that is not the literal or its elements. */
    TA_RELATE_GIVES_ELEMENT,  /* One of its elements, or undefined. */
    TA_RELATE_GIVES_DERIVED,  /* An array the species made: the receiver's sites, and anything. */
    TA_RELATE_GIVES_RECEIVER, /* The receiver itself. */
} ta_relate_gives;
typedef enum {
    TA_RELATE_STORES_NOTHING,   /* Its own elements again, or holes. */
    TA_RELATE_STORES_ARGUMENTS, /* Every argument (push, unshift). */
    TA_RELATE_STORES_FIRST,     /* The first argument (fill). */
    TA_RELATE_STORES_AFTER_ONE, /* The arguments after the first (with). */
    TA_RELATE_STORES_AFTER_TWO, /* The arguments after the second (splice, toSpliced). */
    TA_RELATE_STORES_SPREAD,    /* Each argument, or an array argument's elements (concat). */
    TA_RELATE_STORES_RESULTS,   /* What the callback returns (map). */
    TA_RELATE_STORES_ANYTHING,  /* Elements of elements (flat, flatMap). */
} ta_relate_stores;
enum { TA_RELATE_SHOWS_ELEMENTS = 1, TA_RELATE_SHOWS_ARRAY = 2 }; /* What the guest code it calls gets. */
static const struct {
    uint16_t native;
    uint8_t gives, stores, shows;
} ta_relate_array_methods[] = {
    {TA_NATIVE_ARRAY_APPEND, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_ARGUMENTS, 0},
    {TA_NATIVE_PROTO_ARRAY_UNSHIFT, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_ARGUMENTS, 0},
    {TA_NATIVE_ARRAY_POP, TA_RELATE_GIVES_ELEMENT, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_SHIFT, TA_RELATE_GIVES_ELEMENT, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_ARRAY_AT, TA_RELATE_GIVES_ELEMENT, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_FIND, TA_RELATE_GIVES_ELEMENT, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_FINDLAST, TA_RELATE_GIVES_ELEMENT, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_SLICE, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_SPLICE, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_AFTER_TWO, 0},
    {TA_NATIVE_PROTO_ARRAY_TOSPLICED, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_AFTER_TWO, 0},
    {TA_NATIVE_ARRAY_WITH, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_AFTER_ONE, 0},
    {TA_NATIVE_ARRAY_TO_REVERSED, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_TOSORTED, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_PROTO_ARRAY_CONCAT, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_SPREAD, 0},
    {TA_NATIVE_PROTO_ARRAY_FILTER, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_MAP, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_RESULTS, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_FLAT, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_ANYTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_FLATMAP, TA_RELATE_GIVES_DERIVED, TA_RELATE_STORES_ANYTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_SORT, TA_RELATE_GIVES_RECEIVER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_PROTO_ARRAY_REVERSE, TA_RELATE_GIVES_RECEIVER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_COPYWITHIN, TA_RELATE_GIVES_RECEIVER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_FILL, TA_RELATE_GIVES_RECEIVER, TA_RELATE_STORES_FIRST, 0},
    {TA_NATIVE_PROTO_ARRAY_FOREACH, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_SOME, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_EVERY, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_FINDINDEX, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_FINDLASTINDEX, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_REDUCE, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_PROTO_ARRAY_REDUCERIGHT, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY},
    {TA_NATIVE_ARRAY_KEYS, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_ARRAY_VALUES, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_ARRAY_ENTRIES, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_ARRAY_INDEX_OF, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_ARRAY_LAST_INDEX_OF, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_ARRAY_INCLUDES, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, 0},
    {TA_NATIVE_PROTO_ARRAY_JOIN, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_PROTO_ARRAY_TOSTRING, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
    {TA_NATIVE_PROTO_ARRAY_TOLOCALESTRING, TA_RELATE_GIVES_OTHER, TA_RELATE_STORES_NOTHING, TA_RELATE_SHOWS_ELEMENTS},
};

/* The row of ta_relate_array_methods for a member call of a chain whose receiver is array literals
 * (ta_relate_arrays): the Array.prototype native the member's name is, + 1; 0 for any other. */
static uint32_t ta_relate_array_method(const ta_relate_walk *walk, const ta_relate_frame *chain)
{
    if (!chain->member || chain->name.length == 0 || !ta_relate_arrays(walk, &chain->receiver)) return 0;
    for (uint32_t row = 0; row < sizeof ta_relate_array_methods / sizeof ta_relate_array_methods[0]; ++row)
        if (ta_equal(chain->name, ta_text(ta_native_method_at(ta_relate_array_methods[row].native)->name))) return row + 1;
    return 0;
}

/* A call_tail just left (the cursor on it): one step of the member_or_call of the frame below. */
static void ta_relate_step(ta_relate_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_relate_frame *chain = &walk->frames[walk->depth - 1];
    tinyparse_tree_cursor_storage tail = walk->storage, property = walk->storage, first = walk->storage, next = walk->storage;
    if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&property, TA_GRAMMAR_FIELD_property)) {
        bool optional = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
            ta_symbol(syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_TOKEN_QUESTION_DOT;
        tinyparse_tree_cursor *name_node = (tinyparse_tree_cursor *)&property;
        if (ta_symbol(syntax, name_node) != TA_GRAMMAR_identifier_name) {
            chain->chain = ta_relation_unknown;
            chain->member = false;
            return;
        }
        uint32_t start = tinyparse_tree_cursor_start_byte(name_node);
        ta_bytes name = {walk->text.data + start, tinyparse_tree_cursor_end_byte(name_node) - start};
        ta_relation_value receiver = chain->chain;
        if (!optional) {
            /* The last step is the chain's use; an earlier one is read. */
            bool last = true;
            tinyparse_tree_cursor *sibling = (tinyparse_tree_cursor *)&next;
            while (last && tinyparse_tree_cursor_goto_next_sibling(sibling))
                if (!ta_trivia(ta_symbol(syntax, sibling))) last = false;
            ta_relate_use use = last ? ta_relate_member_use(walk, walk->depth - 1) : TA_RELATE_READ;
            /* this.name = v in a constructor makes the field: it is no write of an existing slot. */
            if (use == TA_RELATE_WRITE && chain->head_this) use = TA_RELATE_OTHER;
            ta_relate_note_member(walk, start, ta_relate_predict_slot(walk, &(ta_relate_member){.receiver = &receiver, .name = name}, use));
        }
        chain->chain = optional ? ta_relation_unknown : ta_relate_field(walk, &receiver, name);
        chain->receiver = receiver;
        chain->name = name;
        chain->member = !optional;
        return;
    }
    if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_index)) {
        ta_relation_value receiver = chain->chain;
        chain->chain = ta_relate_elements(walk, &receiver);
        chain->receiver = receiver;
        chain->name = (ta_bytes){0};
        chain->member = true;
        return;
    }
    tail = walk->storage;
    if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_arguments)) {
        /* An array literal's method: what its native gives (ta_relate_array_methods). */
        uint32_t row = ta_relate_array_method(walk, chain);
        if (row != 0) {
            switch (ta_relate_array_methods[row - 1].gives) {
            case TA_RELATE_GIVES_ELEMENT: chain->chain = ta_relate_elements(walk, &chain->receiver); break;
            case TA_RELATE_GIVES_DERIVED: chain->chain = chain->receiver; chain->chain.other = true; break;
            case TA_RELATE_GIVES_RECEIVER: chain->chain = chain->receiver; break;
            default: chain->chain = ta_relation_unknown; break;
            }
        } else if (chain->member && chain->name.length != 0 && ta_relate_arrays(walk, &chain->receiver)) chain->chain = ta_relation_unknown;
        else chain->chain = ta_relate_result(walk, &chain->chain);
        chain->member = false;
        return;
    }
    chain->chain = ta_relation_unknown;
    chain->member = false;
}

/* A write of value to a binding: its fact grows; a followed local holds the value from here on,
 * or, where the write may not run or only adds (replaces false), what it held as well. */
static void ta_relate_assign(ta_relate_walk *walk, const ta_relate_binding_write *write)
{
    uint32_t binding = write->binding;
    const ta_relation_value *value = write->value;
    bool replaces = write->replaces;
    ta_relate_fact(walk, binding, value);
    /* An export, a script's global or a binding an eval sees: code the walk does not follow reads it. */
    const ta_resolved_scope *scope = &walk->out->scopes[walk->out->bindings[binding].scope];
    if ((walk->out->flow.binding_escape[binding] & TA_ESCAPE_EXPORTED) || scope->sees_eval || (scope->function != TA_RESOLVE_NONE && walk->out->functions[scope->function].sees_eval) ||
        (scope->kind == TA_SCOPE_MODULE && !ta_source_module(walk->request->compilation, walk->request->source)))
        ta_relate_escape(walk, value);
    if (!walk->flowing[binding]) return;
    ta_relate_write_site *writes = walk->writes + walk->write_first[binding];
    /* What a write wrote reaches the loops around it in the next walk of its function. */
    for (uint32_t w = 0; w < walk->write_count[binding]; ++w)
        if (writes[w].start == walk->frames[walk->depth].start && ta_relation_join(&writes[w].value, value))
            ta_relate_touch(walk, ta_relate_walking(walk));
    if (replaces && walk->weak_depth == 0) walk->current[binding] = *value;
    else (void)ta_relation_join(&walk->current[binding], value);
}

/* What calls pass a parameter: what it holds at its function's entry, and part of its fact. */
static void ta_relate_pass(ta_relate_walk *walk, uint32_t binding, const ta_relation_value *value)
{
    ta_relate_fact(walk, binding, value);
    /* What its function's walk starts with. */
    if (ta_relation_join(&walk->entry[binding], value))
        ta_relate_touch(walk, walk->out->scopes[walk->out->bindings[binding].scope].function);
}

/* One side of a cross-source relation value: the source and its relations, with the linked
 * program the mirror map belongs to. */
typedef struct {
    ta_compilation *compilation;
    ta_relation_link *link;
    ta_relate_walk *walk;
    uint32_t source;
    ta_resolved_relations *relations;
} ta_relation_side;

typedef struct {
    const ta_relation_side *from, *to;
    uint32_t site;
} ta_relation_mirror_site_request;

typedef struct {
    const ta_relation_side *from, *to;
    const ta_relation_value *value;
    ta_relation_value *out;
} ta_relation_translate_request;

typedef struct {
    ta_compilation *compilation;
    ta_resolved_relations *relations;
    uint32_t sites, fields;
} ta_relation_reserve_request;

static const uint32_t ta_relation_hash_seeds[] = {
    UINT32_C(0x9e3779b1), UINT32_C(0x85ebca6b), UINT32_C(0xc2b2ae35)
};

static uint32_t ta_relation_mirror_hash(uint32_t target, uint32_t source, uint32_t site)
{
    uint32_t hash = target * ta_relation_hash_seeds[0];
    hash ^= source * ta_relation_hash_seeds[1];
    hash ^= site * ta_relation_hash_seeds[2];
    hash ^= hash >> 16;
    return hash;
}

static ta_relation_mirror *ta_relation_mirror_find(ta_relation_link *link, const ta_relation_mirror *key)
{
    if (link->mirrors.capacity == 0) return NULL;
    uint32_t mask = link->mirrors.capacity - 1;
    uint32_t at = ta_relation_mirror_hash(key->target, key->source, key->site) & mask;
    for (;;) {
        ta_relation_mirror *entry = &link->mirrors.entries[at];
        if (!entry->used) return NULL;
        if (entry->target == key->target && entry->source == key->source && entry->site == key->site) return entry;
        at = (at + 1) & mask;
    }
}

static bool ta_relation_mirror_insert(ta_relation_link *link, const ta_relation_mirror *mirror)
{
    if (link->mirrors.capacity == 0 || link->mirrors.count + 1 > link->mirrors.capacity / 2) {
        if (link->mirrors.capacity > UINT32_MAX / 2) return false;
        uint32_t capacity = link->mirrors.capacity ? link->mirrors.capacity * 2 : 64;
        ta_relation_mirror *entries = ta_table(link->compilation, capacity, sizeof *entries);
        if (entries == NULL) return false;
        ta_zero(entries, (size_t)capacity * sizeof *entries);
        uint32_t mask = capacity - 1;
        for (uint32_t i = 0; i < link->mirrors.capacity; ++i) {
            const ta_relation_mirror *old = &link->mirrors.entries[i];
            if (!old->used) continue;
            uint32_t at = ta_relation_mirror_hash(old->target, old->source, old->site) & mask;
            while (entries[at].used) at = (at + 1) & mask;
            entries[at] = *old;
        }
        link->mirrors.entries = entries;
        link->mirrors.capacity = capacity;
    }
    uint32_t mask = link->mirrors.capacity - 1;
    uint32_t at = ta_relation_mirror_hash(mirror->target, mirror->source, mirror->site) & mask;
    while (link->mirrors.entries[at].used) at = (at + 1) & mask;
    link->mirrors.entries[at] = *mirror;
    link->mirrors.entries[at].used = true;
    link->mirrors.count++;
    return true;
}

/* Makes room in a source's relation sites and field values for mirrored sites from another source,
 * moving any existing site.fields pointers with the field values table. */
static bool ta_relation_reserve(const ta_relation_reserve_request *request)
{
    ta_compilation *compilation = request->compilation;
    ta_resolved_relations *relations = request->relations;
    if (request->sites > UINT32_MAX - relations->site_count || request->fields > UINT32_MAX - relations->field_count)
        return false;
    if (relations->site_count + request->sites > relations->site_capacity) {
        uint32_t needed = relations->site_count + request->sites;
        uint32_t capacity = relations->site_capacity ? relations->site_capacity : 8;
        while (capacity < needed) capacity = capacity > UINT32_MAX / 2 ? needed : capacity * 2;
        ta_relation_site *grown = ta_table(compilation, capacity, sizeof *grown);
        if (grown == NULL) return false;
        if (relations->sites != NULL && relations->site_count != 0)
            ta_copy(grown, relations->sites, (size_t)relations->site_count * sizeof *grown);
        relations->sites = grown;
        relations->site_capacity = capacity;
    }
    if (relations->field_count + request->fields > relations->field_capacity) {
        uint32_t needed = relations->field_count + request->fields;
        uint32_t capacity = relations->field_capacity ? relations->field_capacity : 8;
        while (capacity < needed) capacity = capacity > UINT32_MAX / 2 ? needed : capacity * 2;
        ta_relation_value *grown = ta_table(compilation, capacity, sizeof *grown);
        if (grown == NULL) return false;
        ta_relation_value *old = relations->field_values;
        if (old != NULL && relations->field_count != 0)
            ta_copy(grown, old, (size_t)relations->field_count * sizeof *grown);
        for (uint32_t i = 0; i < relations->site_count; ++i) {
            ta_relation_site *site = &relations->sites[i];
            if (site->fields == NULL || old == NULL) continue;
            size_t offset = (size_t)(site->fields - old);
            site->fields = grown + offset;
        }
        relations->field_values = grown;
        relations->field_capacity = capacity;
    }
    return true;
}

/* The field value slots a site has: an array literal's one element, an object literal's fields. */
static uint32_t ta_relation_site_slots(const ta_relation_site *site)
{
    if (site->symbol == TA_GRAMMAR_array) return site->fields != NULL ? 1 : 0;
    return site->field_count;
}

static bool ta_relation_pending_push(ta_relation_link *link, uint32_t from, uint32_t to)
{
    if (link->mirrors.pending_count == link->mirrors.pending_capacity) {
        if (link->mirrors.pending_capacity > UINT32_MAX / 2) return false;
        uint32_t capacity = link->mirrors.pending_capacity ? link->mirrors.pending_capacity * 2 : 32;
        ta_relation_pending *grown = ta_table(link->compilation, capacity, sizeof *grown);
        if (grown == NULL) return false;
        if (link->mirrors.pending != NULL && link->mirrors.pending_count != 0)
            ta_copy(grown, link->mirrors.pending, (size_t)link->mirrors.pending_count * sizeof *grown);
        link->mirrors.pending = grown;
        link->mirrors.pending_capacity = capacity;
    }
    link->mirrors.pending[link->mirrors.pending_count++] = (ta_relation_pending){.from = from, .to = to};
    return true;
}

/* Copies a site of one source into another's relations, registering its local index before its
 * fields are translated so a cycle ends. An existing mirror is queued again in a new translation
 * so fields that grew in the source reach it too; each site drains once per translation. */
static bool ta_relation_mirror_add(const ta_relation_mirror_site_request *request, uint32_t *local)
{
    const ta_relation_side *from = request->from, *to = request->to;
    ta_relation_link *link = from->link;
    ta_relation_mirror key = {.target = to->source, .source = from->source, .site = request->site};
    ta_relation_mirror *existing = ta_relation_mirror_find(link, &key);
    if (existing != NULL) {
        *local = existing->local;
        if (existing->generation != link->generation) {
            existing->generation = link->generation;
            if (!ta_relation_pending_push(link, request->site, existing->local)) return false;
        }
        return true;
    }
    const ta_relation_site *source = &from->relations->sites[request->site];
    uint32_t slots = ta_relation_site_slots(source);
    if (!ta_relation_reserve(&(ta_relation_reserve_request){link->compilation, to->relations, 1, slots})) return false;
    uint32_t target = to->relations->site_count++;
    ta_relation_site *site = &to->relations->sites[target];
    *site = *source;
    site->fields = NULL;
    if (slots != 0) {
        uint32_t start = to->relations->field_count;
        to->relations->field_count += slots;
        ta_zero(to->relations->field_values + start, (size_t)slots * sizeof *to->relations->field_values);
        site->fields = to->relations->field_values + start;
    }
    if (!ta_relation_mirror_insert(link, &(ta_relation_mirror){.target = to->source, .source = from->source,
            .site = request->site, .local = target, .generation = link->generation, .used = true})) return false;
    if (!ta_relation_pending_push(link, request->site, target)) return false;
    *local = target;
    return true;
}

/* Translates a value's sites into the target source's site indices, adding mirrored sites to the
 * pending stack. A foreign function site cannot be represented in another source's function
 * indices, so it becomes unknown. */
static bool ta_relation_translate_value(const ta_relation_translate_request *request)
{
    const ta_relation_side *from = request->from, *to = request->to;
    const ta_relation_value *value = request->value;
    ta_relation_value *out = request->out;
    if (from->source == to->source) {
        *out = *value;
        return true;
    }
    if (value->top) {
        *out = (ta_relation_value){.top = true, .other = true};
        return true;
    }
    *out = (ta_relation_value){.other = value->other};
    for (uint32_t i = 0; i < value->count; ++i) {
        uint32_t site = value->sites[i];
        if (site & TA_RELATION_FUNCTION) {
            out->other = true;
            continue;
        }
        uint32_t local = 0;
        if (!ta_relation_mirror_add(&(ta_relation_mirror_site_request){.from = from, .to = to, .site = site}, &local))
            return false;
        ta_relation_value one = {.count = 1, .sites = {local}};
        (void)ta_relation_join(out, &one);
    }
    return true;
}

/* Fills the field values of every site mirrored during one translation, including sites added
 * while draining. Reading a source field notes the current function as its reader, so a later
 * growth of that field walks the function again and translates the new value. */
static bool ta_relation_mirror_drain(const ta_relation_side *from, const ta_relation_side *to)
{
    ta_relation_link *link = from->link;
    while (link->mirrors.pending_count != 0) {
        ta_relation_pending pending = link->mirrors.pending[--link->mirrors.pending_count];
        const ta_relation_site *source = &from->relations->sites[pending.from];
        uint32_t slots = ta_relation_site_slots(source);
        if (source->fields == NULL) continue;
        for (uint32_t slot = 0; slot < slots; ++slot) {
            if (from->walk != NULL && from->walk->phase == TA_RELATE_FLOW) {
                uint32_t fact = from->walk->out->binding_count + from->walk->out->function_count +
                    (uint32_t)(source->fields - from->relations->field_values) + slot;
                (void)ta_relate_read(from->walk, fact);
            }
            ta_relation_value translated;
            if (!ta_relation_translate_value(&(ta_relation_translate_request){.from = from, .to = to,
                    .value = source->fields + slot, .out = &translated})) return false;
            ta_relation_site *target = &to->relations->sites[pending.to];
            if (target->fields != NULL && ta_relation_join(&target->fields[slot], &translated))
                ta_relation_enqueue(link, to->source);
        }
    }
    return true;
}

static bool ta_relation_translate(const ta_relation_translate_request *request)
{
    ta_relation_link *link = request->from->link;
    link->mirrors.pending_count = 0;
    if (++link->generation == 0) {
        for (uint32_t i = 0; i < link->mirrors.capacity; ++i)
            if (link->mirrors.entries[i].used) link->mirrors.entries[i].generation = 0;
        link->generation = 1;
    }
    if (!ta_relation_translate_value(request)) return false;
    if (request->from->source == request->to->source) return true;
    return ta_relation_mirror_drain(request->from, request->to);
}

static bool ta_relation_closed_function(const ta_relation_link *link, uint32_t source, uint32_t function)
{
    if (link == NULL || source >= link->source_count || function >= link->source_function_count[source])
        return false;
    return link->closed_resolved[link->source_offset[source] + function];
}

static bool ta_relation_closed_definition(const ta_relation_link *link, uint32_t definition)
{
    return link != NULL && definition < link->definition_count && link->closed[definition];
}

/* The program definition a call at call_start resolves to for good, or UINT32_MAX: a bare call by
 * name through the linked bindings, or a member call whose last step the linker resolved. */
static uint32_t ta_relation_linked_target(const ta_relate_walk *walk, uint32_t call_start)
{
    if (walk->link == NULL || call_start == UINT32_MAX) return UINT32_MAX;
    const ta_resolved_source *resolved = walk->out;
    uint32_t call = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count, sizeof *resolved->calls}, call_start);
    if (call == TA_RESOLVE_NONE) return UINT32_MAX;
    const ta_resolved_call *edge = &resolved->calls[call];
    if (edge->tagged || edge->direct_eval) return UINT32_MAX;
    if (edge->first == edge->end) {
        uint32_t binding = resolved->flow.call_target ? resolved->flow.call_target[call] : TA_RESOLVE_NONE;
        uint32_t source = walk->request->source;
        if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count || source >= walk->link->source_count ||
            walk->link->targets[source] == NULL)
            return UINT32_MAX;
        return walk->link->targets[source][binding];
    }
    if (edge->end > edge->first && edge->end <= resolved->step_count) return resolved->steps[edge->end - 1].definition;
    return UINT32_MAX;
}

/* Passes the arguments of a call to a closed linked target's parameters: the same source's through
 * ta_relate_pass, another source's translated into its relations and queued when its facts grew.
 * True when every argument reached a plain parameter. */
static bool ta_relate_pass_linked(ta_relate_walk *walk, const ta_relate_frame *frame, uint32_t target)
{
    ta_relation_link *link = walk->link;
    uint32_t target_source = link->definition_source[target];
    uint32_t target_function = link->definition_function[target];
    if (target_source >= link->source_count) return false;
    ta_resolved_source *target_resolved = link->sources[target_source];
    if (target_resolved == NULL || target_function >= target_resolved->function_count) return false;
    ta_resolved_relations *target_relations = &target_resolved->relations;
    if (target_relations->bindings == NULL || target_relations->parameters == NULL ||
        target_relations->parameter_first == NULL || target_relations->parameter_count == NULL) return false;
    uint32_t source = walk->request->source;
    bool same = target_source == source;
    bool followed = true;
    uint32_t position = 0;
    bool spread = false;
    for (uint32_t at = frame->base; at < walk->entry_count; ++at) {
        const ta_relate_entry *entry = &walk->entries[at];
        if (!entry->expression) continue;
        spread = spread || entry->symbol == TA_GRAMMAR_spread_element;
        bool fits = !spread && position < target_relations->parameter_count[target_function] &&
            target_relations->parameters[target_relations->parameter_first[target_function] + position] != TA_RESOLVE_NONE;
        followed = followed && fits;
        for (uint32_t p = position; p < target_relations->parameter_count[target_function] && (p == position || spread); ++p) {
            uint32_t binding = target_relations->parameters[target_relations->parameter_first[target_function] + p];
            if (binding == TA_RESOLVE_NONE || !link->propagate) continue;
            const ta_relation_value *value = spread ? &ta_relation_unknown : &entry->value;
            if (same) {
                ta_relate_pass(walk, binding, value);
                continue;
            }
            ta_relation_side from = {.compilation = walk->request->compilation, .link = link,
                .walk = walk, .source = source, .relations = walk->relations};
            ta_relation_side to = {.compilation = walk->request->compilation, .link = link,
                .source = target_source, .relations = target_relations};
            ta_relation_value translated;
            if (!ta_relation_translate(&(ta_relation_translate_request){.from = &from, .to = &to,
                    .value = value, .out = &translated})) {
                followed = false;
                continue;
            }
            if (ta_relation_join(&target_relations->bindings[binding], &translated))
                ta_relation_enqueue(link, target_source);
        }
        ++position;
    }
    return followed;
}

/* The arguments of a frame passed to each function of callee whose callers are all known, and to
 * the linked target of the call when another module defines it and every caller is known. */
typedef struct {
    const ta_relate_frame *frame;
    const ta_relation_value *callee;
    uint32_t call_start;
} ta_relate_pass_request;

static void ta_relate_pass_arguments(ta_relate_walk *walk, const ta_relate_pass_request *request)
{
    ta_resolved_relations *relations = walk->relations;
    const ta_relate_frame *frame = request->frame;
    const ta_relation_value *callee = request->callee;
    /* Whether every function the call reaches binds each argument to a parameter the walk follows. */
    bool followed = !callee->top && !callee->other;
    for (uint32_t i = 0; !callee->top && i < callee->count; ++i) {
        uint32_t function = callee->sites[i] & ~TA_RELATION_FUNCTION;
        bool known = walk->link != NULL ? ta_relation_closed_function(walk->link, walk->request->source, function) :
            ta_relate_callers_known(&walk->out->flow, function);
        if (!(callee->sites[i] & TA_RELATION_FUNCTION) || !known) {
            followed = false;
            continue;
        }
        uint32_t position = 0;
        bool spread = false;
        for (uint32_t at = frame->base; at < walk->entry_count; ++at) {
            const ta_relate_entry *entry = &walk->entries[at];
            if (!entry->expression) continue;
            spread = spread || entry->symbol == TA_GRAMMAR_spread_element;
            followed = followed && !spread && position < relations->parameter_count[function] &&
                relations->parameters[relations->parameter_first[function] + position] != TA_RESOLVE_NONE;
            for (uint32_t p = position; p < relations->parameter_count[function] && (p == position || spread); ++p) {
                uint32_t binding = relations->parameters[relations->parameter_first[function] + p];
                if (binding != TA_RESOLVE_NONE) ta_relate_pass(walk, binding, spread ? &ta_relation_unknown : &entry->value);
            }
            ++position;
        }
    }
    if (walk->link != NULL) {
        uint32_t target = ta_relation_linked_target(walk, request->call_start);
        if (target != UINT32_MAX && ta_relation_closed_definition(walk->link, target) &&
            ta_relate_pass_linked(walk, frame, target))
            followed = true;
    }
    for (uint32_t at = frame->base; !followed && at < walk->entry_count; ++at)
        if (walk->entries[at].expression) ta_relate_escape(walk, &walk->entries[at].value);
}

/* The arguments of a member call on array literals (ta_relate_arrays): what the native the member
 * names stores joins into the literals' elements, and what the guest code it calls gets escapes;
 * any other method (a patched or an own one) may store anything, and gets the arguments too. A
 * receiver that may also be something else may run a method of its own on the arguments. */
static void ta_relate_array_arguments(ta_relate_walk *walk, const ta_relate_frame *frame, const ta_relate_frame *chain)
{
    uint32_t row = ta_relate_array_method(walk, chain);
    const ta_relation_value *receiver = &chain->receiver;
    uint8_t stores = row ? ta_relate_array_methods[row - 1].stores : TA_RELATE_STORES_ANYTHING;
    uint8_t shows = row ? ta_relate_array_methods[row - 1].shows : TA_RELATE_SHOWS_ELEMENTS | TA_RELATE_SHOWS_ARRAY;
    ta_relate_member elements = {.receiver = receiver};
    if (stores == TA_RELATE_STORES_ANYTHING) ta_relate_write(walk, &elements, &ta_relation_unknown);
    if (shows & TA_RELATE_SHOWS_ELEMENTS) {
        ta_relation_value held = ta_relate_elements(walk, receiver);
        ta_relate_escape(walk, &held);
    }
    if (shows & TA_RELATE_SHOWS_ARRAY) ta_relate_escape(walk, receiver);
    uint32_t position = 0;
    for (uint32_t at = frame->base; at < walk->entry_count; ++at) {
        const ta_relate_entry *entry = &walk->entries[at];
        if (!entry->expression) continue;
        bool spread = entry->symbol == TA_GRAMMAR_spread_element;
        const ta_relation_value *value = spread ? &ta_relation_unknown : &entry->value;
        bool stored = stores == TA_RELATE_STORES_ARGUMENTS || stores == TA_RELATE_STORES_SPREAD ||
            (stores == TA_RELATE_STORES_FIRST && position == 0) || (stores == TA_RELATE_STORES_AFTER_ONE && position >= 1) ||
            (stores == TA_RELATE_STORES_AFTER_TWO && position >= 2) || (spread && stores != TA_RELATE_STORES_NOTHING);
        if (stored) ta_relate_write(walk, &elements, value);
        if (stores == TA_RELATE_STORES_SPREAD) {
            ta_relation_value spread_elements = ta_relate_elements(walk, value);
            ta_relate_write(walk, &elements, &spread_elements);
        }
        if (stores == TA_RELATE_STORES_RESULTS && position == 0) {
            ta_relation_value results = ta_relate_result(walk, value);
            ta_relate_write(walk, &elements, &results);
        }
        /* A callback's thisArg, an argument a method of the receiver's own gets. */
        if ((shows & TA_RELATE_SHOWS_ARRAY) || receiver->other) ta_relate_escape(walk, value);
        ++position;
    }
}

/* Arguments just left: what each passes joins into the parameter it binds, of each function the
 * call may reach whose callers are all known; an argument that reaches code the walk does not follow
 * escapes (ta_relate_escape). A member call on array literals is ta_relate_array_arguments's. A
 * spread passes anything from its position on. */
static void ta_relate_arguments(ta_relate_walk *walk, const ta_relate_frame *frame)
{
    if (walk->depth >= 1 && walk->frames[walk->depth - 1].symbol == TA_GRAMMAR_new_expression) {
        const ta_relate_frame *construction = &walk->frames[walk->depth - 1];
        for (uint32_t at = construction->base; at < frame->base; ++at)
            if (walk->entries[at].field == TA_GRAMMAR_FIELD_constructor)
                ta_relate_pass_arguments(walk, &(ta_relate_pass_request){.frame = frame, .callee = &walk->entries[at].value,
                    .call_start = UINT32_MAX});
        return;
    }
    if (walk->depth < 2 || walk->frames[walk->depth - 1].symbol != TA_GRAMMAR_call_tail ||
        walk->frames[walk->depth - 2].symbol != TA_GRAMMAR_member_or_call) return;
    const ta_relate_frame *chain = &walk->frames[walk->depth - 2];
    if (chain->member && chain->name.length != 0 && ta_relate_arrays(walk, &chain->receiver)) {
        ta_relate_array_arguments(walk, frame, chain);
        return;
    }
    /* A method's this is no fact the walk follows. */
    if (chain->member) ta_relate_escape(walk, &chain->receiver);
    ta_relate_pass_arguments(walk, &(ta_relate_pass_request){.frame = frame, .callee = &chain->chain,
        .call_start = chain->start});
}

/* Every binding a target refers to by name (an assignment pattern's) may hold anything. */
static void ta_relate_pattern_writes(ta_relate_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage storage = *target;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_identifier) {
            uint32_t binding = ta_relate_referred(walk, tinyparse_tree_cursor_start_byte(cursor));
            if (binding != TA_RESOLVE_NONE) ta_relate_assign(walk, &(ta_relate_binding_write){.binding = binding, .value = &ta_relation_unknown, .replaces = false});
        }
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        for (;;) {
            if (depth == 0) return;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            (void)tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

/* A for-in or for-of head's target pattern, being given the value it destructures. */
typedef struct {
    ta_relate_walk *walk;
    uint32_t count;
    bool declaring;
} ta_relate_pattern_context;

/* What a pattern target names, given the value it destructures: a declaration in the head or a
 * write to an existing binding; an unresolved name or a member target lets the value escape. */
static void ta_relate_pattern_bind(ta_relate_pattern_context *context, uint32_t start, const ta_relation_value *value)
{
    ta_relate_walk *walk = context->walk;
    uint32_t binding = context->declaring ? ta_relate_declared(walk, start) : ta_relate_referred(walk, start);
    if (binding == TA_RESOLVE_NONE) {
        ta_relate_escape(walk, value);
        return;
    }
    ta_relate_assign(walk, &(ta_relate_binding_write){.binding = binding, .value = value, .replaces = false});
}

/* A default may replace the destructured value, so the binding may also hold anything. */
static ta_relation_value ta_relate_defaulted(const ta_relation_value *value, bool defaulted)
{
    ta_relation_value joined = *value;
    if (defaulted) (void)ta_relation_join(&joined, &ta_relation_unknown);
    return joined;
}

/* Queues a pattern node with its value; a name or a member target is settled at once. */
static void ta_relate_pattern_push(ta_relate_pattern_context *context, const tinyparse_tree_cursor_storage *node,
                                   const ta_relation_value *value)
{
    const ta_syntax *syntax = context->walk->request->syntax;
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)node);
    if (symbol == TA_GRAMMAR_identifier) {
        ta_relate_pattern_bind(context, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), value);
        return;
    }
    if (symbol == TA_GRAMMAR_member_or_call) {
        ta_relate_escape(context->walk, value);
        return;
    }
    if (context->count == context->walk->pattern_capacity) return;
    context->walk->pattern_stack[context->count++] = (ta_relate_pattern_frame){.node = *node, .value = *value};
}

/* One queued pattern node: distributes its value to the names it binds. */
static void ta_relate_pattern_node(ta_relate_pattern_context *context, const ta_relate_pattern_frame *frame)
{
    ta_relate_walk *walk = context->walk;
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage node = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node;
    ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
    ta_relation_value value = frame->value;
    switch (symbol) {
    case TA_GRAMMAR_binding_target:
    case TA_GRAMMAR_parenthesized_expression: {
        tinyparse_tree_cursor_storage child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(each)) return;
        do {
            if (ta_trivia(ta_symbol(syntax, each)) || ta_erased_node(syntax, &child)) continue;
            ta_relate_pattern_push(context, &child, &value);
            return;
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        return;
    }
    case TA_GRAMMAR_array_pattern: {
        /* An array pattern drives the iteration protocol: only an array literal's elements are followed. */
        ta_relation_value elements = ta_relate_elements(walk, &value);
        tinyparse_tree_cursor_storage child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(each)) return;
        do {
            if (ta_trivia(ta_symbol(syntax, each)) || ta_erased_node(syntax, &child)) continue;
            ta_grammar_symbol part = ta_symbol(syntax, each);
            if (part == TA_GRAMMAR_pattern_element) ta_relate_pattern_push(context, &child, &elements);
            else if (part == TA_GRAMMAR_rest_pattern) ta_relate_pattern_push(context, &child, &ta_relation_unknown);
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        return;
    }
    case TA_GRAMMAR_object_pattern: {
        tinyparse_tree_cursor_storage child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(each)) return;
        do {
            if (ta_trivia(ta_symbol(syntax, each)) || ta_erased_node(syntax, &child)) continue;
            ta_grammar_symbol part = ta_symbol(syntax, each);
            if (part == TA_GRAMMAR_pattern_property) ta_relate_pattern_push(context, &child, &value);
            else if (part == TA_GRAMMAR_rest_pattern) ta_relate_pattern_push(context, &child, &ta_relation_unknown);
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        return;
    }
    case TA_GRAMMAR_pattern_element: {
        tinyparse_tree_cursor_storage target = {0}, child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        bool found = false, defaulted = false;
        if (tinyparse_tree_cursor_goto_first_child(each)) do {
            ta_grammar_symbol part = ta_symbol(syntax, each);
            if (ta_trivia(part) || ta_erased_node(syntax, &child) || part == TA_GRAMMAR_TOKEN_EQUALS) continue;
            if (!found) {
                target = child;
                found = true;
            } else if (ta_field(syntax, each) == TA_GRAMMAR_FIELD_value) defaulted = true;
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        if (!found) return;
        ta_relation_value destructured = ta_relate_defaulted(&value, defaulted);
        ta_relate_pattern_push(context, &target, &destructured);
        return;
    }
    case TA_GRAMMAR_rest_pattern: {
        tinyparse_tree_cursor_storage child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        if (!tinyparse_tree_cursor_goto_first_child(each)) return;
        do {
            ta_grammar_symbol part = ta_symbol(syntax, each);
            if (ta_trivia(part) || ta_erased_node(syntax, &child) || part == TA_GRAMMAR_TOKEN_DOT_DOT_DOT) continue;
            ta_relate_pattern_push(context, &child, &ta_relation_unknown);
            return;
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        return;
    }
    case TA_GRAMMAR_pattern_property: {
        tinyparse_tree_cursor_storage child = frame->node;
        tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
        tinyparse_tree_cursor_storage key = {0}, target = {0}, shorthand = {0}, rest = {0};
        bool has_key = false, has_target = false, has_shorthand = false, has_rest = false, defaulted = false;
        if (tinyparse_tree_cursor_goto_first_child(each)) do {
            ta_grammar_symbol part = ta_symbol(syntax, each);
            if (ta_trivia(part) || ta_erased_node(syntax, &child)) continue;
            ta_grammar_field role = ta_field(syntax, each);
            if (part == TA_GRAMMAR_rest_pattern) {
                rest = child;
                has_rest = true;
            } else if (part == TA_GRAMMAR_identifier && role == TA_GRAMMAR_FIELD_shorthand) {
                shorthand = child;
                has_shorthand = true;
            } else if (role == TA_GRAMMAR_FIELD_key) {
                key = child;
                has_key = true;
            } else if (role == TA_GRAMMAR_FIELD_value) {
                if (has_shorthand || has_target) defaulted = true;
                else {
                    target = child;
                    has_target = true;
                }
            }
        } while (tinyparse_tree_cursor_goto_next_sibling(each));
        if (has_rest) {
            ta_relate_pattern_push(context, &rest, &ta_relation_unknown);
            return;
        }
        ta_relation_value destructured = ta_relation_unknown;
        ta_bytes name = {0};
        bool known = false;
        if (has_shorthand) {
            tinyparse_tree_cursor_storage key_copy = shorthand;
            known = ta_shape_key(&walk->names, (tinyparse_tree_cursor *)&key_copy, &name);
            target = shorthand;
            has_target = true;
        } else if (has_key) {
            tinyparse_tree_cursor_storage key_copy = key;
            known = ta_shape_key(&walk->names, (tinyparse_tree_cursor *)&key_copy, &name);
        }
        if (known) destructured = ta_relate_field(walk, &value, name);
        if (defaulted) (void)ta_relation_join(&destructured, &ta_relation_unknown);
        if (has_target) ta_relate_pattern_push(context, &target, &destructured);
        return;
    }
    default:
        return;
    }
}

/* Gives a for-in or for-of head's target the value it binds each turn: a name, an existing
 * binding, or each name of a destructuring pattern. */
typedef struct {
    ta_relate_walk *walk;
    const tinyparse_tree_cursor_storage *node;
    const ta_relation_value *value;
    bool declaring;
} ta_relate_pattern_request;

static void ta_relate_pattern_assign(const ta_relate_pattern_request *request)
{
    ta_relate_pattern_context context = {.walk = request->walk, .declaring = request->declaring};
    ta_relate_pattern_push(&context, request->node, request->value);
    while (context.count != 0) {
        ta_relate_pattern_frame frame = request->walk->pattern_stack[--context.count];
        ta_relate_pattern_node(&context, &frame);
    }
}

/* Whether a for_in_of is a for-await: its for statement has the await keyword before its head. */
static bool ta_relate_for_awaits(const ta_relate_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_storage parent = walk->storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&parent;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_symbol(syntax, cursor) != TA_GRAMMAR_for_statement) return false;
    tinyparse_tree_cursor_storage child = parent;
    tinyparse_tree_cursor *each = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(each)) return false;
    do {
        if (ta_symbol(syntax, each) == TA_GRAMMAR_kw_await) return true;
    } while (tinyparse_tree_cursor_goto_next_sibling(each));
    return false;
}

/* An assignment just left: its value, and what it writes into a binding or a member. */
static ta_relation_value ta_relate_assignment(ta_relate_walk *walk, const ta_relate_frame *frame)
{
    const ta_relate_entry *left = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_left),
        *right = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_right),
        *operator = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_operator);
    if (left == NULL || right == NULL || operator == NULL) return ta_relation_unknown;
    ta_grammar_symbol symbol = (ta_grammar_symbol)operator->symbol;
    bool plain = symbol == TA_GRAMMAR_TOKEN_EQUALS;
    bool logical = symbol == TA_GRAMMAR_TOKEN_BAR_BAR_EQUALS || symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS ||
        symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS;
    ta_relation_value value = plain ? right->value : ta_relation_unknown;
    if (logical) {
        value = left->value;
        (void)ta_relation_join(&value, &right->value);
    }
    if (left->symbol == TA_GRAMMAR_identifier) {
        uint32_t binding = ta_relate_referred(walk, left->start);
        if (binding != TA_RESOLVE_NONE) ta_relate_assign(walk, &(ta_relate_binding_write){.binding = binding, .value = &value, .replaces = plain});
    } else if (frame->target_member) {
        ta_relate_write(walk, &(ta_relate_member){.receiver = &frame->target, .name = frame->target_name}, &value);
    } else if (left->symbol != TA_GRAMMAR_member_or_call) {
        tinyparse_tree_cursor_storage target = walk->storage;
        if (ta_goto_field(walk->request->syntax, (tinyparse_tree_cursor *)&target, TA_GRAMMAR_FIELD_left))
            ta_relate_pattern_writes(walk, &target);
    }
    return value;
}

/* The flow walk's work on leaving a node: its value from its children's, and the facts it adds. */
static ta_relation_value ta_relate_value(ta_relate_walk *walk, const ta_relate_frame *frame, bool *expression)
{
    const ta_syntax *syntax = walk->request->syntax;
    ta_resolved_relations *relations = walk->relations;
    tinyparse_tree_cursor *cursor = ta_relate_cursor(walk);
    *expression = true;
    switch (frame->symbol) {
    case TA_GRAMMAR_identifier: {
        uint32_t binding = ta_relate_referred(walk, frame->start);
        if (binding == TA_RESOLVE_NONE) return ta_relation_unknown;
        return walk->flowing[binding] ? walk->current[binding] : *ta_relate_read(walk, binding);
    }
    case TA_GRAMMAR_kw_this: {
        /* In a function new makes objects of, what new makes. */
        uint32_t function = frame->function;
        return function != TA_RESOLVE_NONE && (walk->out->flow.escape[function] & TA_ESCAPE_CONSTRUCTED) &&
            relations->construction[function] != TA_RESOLVE_NONE ?
            ta_relation_site_value(relations->construction[function]) : ta_relation_unknown;
    }
    case TA_GRAMMAR_new_expression: {
        const ta_relate_entry *constructor = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_constructor);
        if (constructor == NULL || constructor->value.top || constructor->value.count == 0) return ta_relation_unknown;
        ta_relation_value value = {.other = constructor->value.other};
        for (uint32_t i = 0; i < constructor->value.count; ++i) {
            uint32_t site = constructor->value.sites[i], function = site & ~TA_RELATION_FUNCTION;
            const ta_relation_value *result = (site & TA_RELATION_FUNCTION) ? ta_relate_read(walk, ta_relate_result_fact(walk, function)) : NULL;
            /* A constructor that returns a value may return another object. */
            if (result == NULL || result->top || result->count != 0 || result->other || relations->construction[function] == TA_RESOLVE_NONE) return ta_relation_unknown;
            ta_relation_value made = ta_relation_site_value(relations->construction[function]);
            (void)ta_relation_join(&value, &made);
        }
        return value;
    }
    case TA_GRAMMAR_kw_null: case TA_GRAMMAR_kw_undefined:
        return (ta_relation_value){0}; /* Read after a test, as a missing record: it adds no site. */
    case TA_GRAMMAR_number: case TA_GRAMMAR_string: case TA_GRAMMAR_regex: case TA_GRAMMAR_kw_true: case TA_GRAMMAR_kw_false:
    case TA_GRAMMAR_kw_super: case TA_GRAMMAR_template_string:
        return ta_relation_unknown;
    case TA_GRAMMAR_parenthesized_expression: case TA_GRAMMAR_expression_sequence:
        return ta_relate_last(walk, frame);
    case TA_GRAMMAR_ternary_expression:
        return ta_relate_children(walk, frame, &(ta_relate_field_pair){.one = TA_GRAMMAR_FIELD_consequence, .other = TA_GRAMMAR_FIELD_alternative});
    case TA_GRAMMAR_logical_or_expression: case TA_GRAMMAR_logical_and_expression: case TA_GRAMMAR_nullish_expression:
        return ta_relate_children(walk, frame, &(ta_relate_field_pair){.one = TA_GRAMMAR_FIELD_left, .other = TA_GRAMMAR_FIELD_right});
    case TA_GRAMMAR_assignment_expression:
        return ta_relate_assignment(walk, frame);
    case TA_GRAMMAR_update_expression: {
        const ta_relate_entry *argument = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_argument);
        uint32_t binding = argument && argument->symbol == TA_GRAMMAR_identifier ? ta_relate_referred(walk, argument->start) : TA_RESOLVE_NONE;
        if (binding != TA_RESOLVE_NONE) ta_relate_assign(walk, &(ta_relate_binding_write){.binding = binding, .value = &ta_relation_unknown, .replaces = false});
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_for_in_of: {
        const ta_relate_entry *right = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_right),
            *operator = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_operator);
        bool in = operator != NULL && operator->symbol == TA_GRAMMAR_kw_in;
        ta_relation_value value = ta_relation_unknown;
        if (right != NULL && !in) {
            /* for-of binds each element of an array literal (or of a value whose sites are all
             * arrays and nothing else); custom iteration, for-await and anything else binds
             * anything, and its elements still escape. */
            if (operator != NULL && operator->symbol == TA_GRAMMAR_kw_of && !ta_relate_for_awaits(walk) &&
                !right->value.other && ta_relate_arrays(walk, &right->value)) {
                value = ta_relate_elements(walk, &right->value);
            } else {
                ta_relation_value held = ta_relate_elements(walk, &right->value);
                ta_relate_escape(walk, &held);
            }
        }
        tinyparse_tree_cursor_storage target = walk->storage;
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&target, TA_GRAMMAR_FIELD_left)) {
            /* A declaration's left is a binding_target; an assignment's is a name, a pattern or a member. */
            bool declaration = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_kind) != NULL ||
                ta_symbol(syntax, (tinyparse_tree_cursor *)&target) == TA_GRAMMAR_binding_target;
            ta_relate_pattern_assign(&(ta_relate_pattern_request){.walk = walk, .node = &target, .value = &value,
                .declaring = declaration});
        }
        *expression = false;
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_variable_declarator: {
        const ta_relate_entry *name = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_name),
            *value = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_value);
        uint32_t binding = name && value && name->symbol == TA_GRAMMAR_identifier ? ta_relate_declared(walk, name->start) : TA_RESOLVE_NONE;
        if (binding != TA_RESOLVE_NONE) ta_relate_assign(walk, &(ta_relate_binding_write){.binding = binding, .value = &value->value, .replaces = true});
        *expression = false;
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_formal_parameter: {
        const ta_relate_entry *value = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_value);
        for (uint32_t at = frame->base; value != NULL && at < walk->entry_count; ++at) {
            if (walk->entries[at].symbol != TA_GRAMMAR_identifier) continue;
            uint32_t binding = ta_relate_declared(walk, walk->entries[at].start);
            if (binding != TA_RESOLVE_NONE) ta_relate_pass(walk, binding, &value->value);
            break;
        }
        *expression = false;
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_return_statement: case TA_GRAMMAR_throw_statement: {
        ta_relation_value value = {0};
        for (uint32_t at = frame->base; at < walk->entry_count; ++at)
            if (walk->entries[at].expression) (void)ta_relation_join(&value, &walk->entries[at].value);
        if (frame->symbol == TA_GRAMMAR_return_statement && frame->function != TA_RESOLVE_NONE)
            ta_relate_fact(walk, ta_relate_result_fact(walk, frame->function), &value);
        /* What a catch binds, or a caller the walk does not know gets, escapes. */
        if (frame->symbol == TA_GRAMMAR_throw_statement || frame->function == TA_RESOLVE_NONE || !ta_relate_callers_known(&walk->out->flow, frame->function))
            ta_relate_escape(walk, &value);
        /* The innermost part of the function that may not run never reaches its end from here. */
        for (uint32_t depth = walk->depth; depth > 0 && !ta_relate_function_symbol((ta_grammar_symbol)walk->frames[depth - 1].symbol); --depth)
            if (walk->frames[depth - 1].skippable) {
                walk->frames[depth - 1].ends = true;
                break;
            }
        *expression = false;
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_arrow_body: {
        const ta_relate_entry *body = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_body);
        return body && body->symbol != TA_GRAMMAR_statement_block ? body->value : (ta_relation_value){0};
    }
    case TA_GRAMMAR_function_declaration: case TA_GRAMMAR_function_expression: case TA_GRAMMAR_arrow_function:
    case TA_GRAMMAR_method_definition: {
        if (frame->function == TA_RESOLVE_NONE || (walk->depth > 0 && walk->frames[walk->depth - 1].function == frame->function))
            return ta_relation_unknown;
        if (frame->symbol == TA_GRAMMAR_arrow_function) {
            for (uint32_t at = frame->base; at < walk->entry_count; ++at) {
                if (walk->entries[at].symbol != TA_GRAMMAR_arrow_body) continue;
                ta_relate_fact(walk, ta_relate_result_fact(walk, frame->function), &walk->entries[at].value);
                if (!ta_relate_callers_known(&walk->out->flow, frame->function)) ta_relate_escape(walk, &walk->entries[at].value);
            }
        }
        return ta_relation_site_value(TA_RELATION_FUNCTION | frame->function);
    }
    case TA_GRAMMAR_pair: {
        const ta_relate_entry *value = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_value);
        return value ? value->value : ta_relation_unknown;
    }
    case TA_GRAMMAR_object_member: {
        /* A field's value joins into the slot its name has in the literal's site. */
        const ta_relate_frame *object = walk->depth ? &walk->frames[walk->depth - 1] : NULL;
        const ta_relate_entry *shorthand = ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_shorthand);
        ta_relation_value value = ta_relation_unknown;
        ta_bytes name = {0};
        tinyparse_tree_cursor_storage storage = walk->storage;
        tinyparse_tree_cursor *child = (tinyparse_tree_cursor *)&storage;
        if (shorthand != NULL && ta_relate_child(walk, frame, TA_GRAMMAR_FIELD_value) == NULL) {
            value = shorthand->value;
            if (ta_goto_field(syntax, child, TA_GRAMMAR_FIELD_shorthand)) (void)ta_shape_key(&walk->names, child, &name);
        } else if (ta_only_child(syntax, child) && ta_symbol(syntax, child) == TA_GRAMMAR_pair) {
            for (uint32_t at = frame->base; at < walk->entry_count; ++at)
                if (walk->entries[at].symbol == TA_GRAMMAR_pair) value = walk->entries[at].value;
            if (!ta_goto_field(syntax, child, TA_GRAMMAR_FIELD_key) || !ta_shape_key(&walk->names, child, &name)) name = (ta_bytes){0};
        }
        if (object != NULL && object->site != TA_RESOLVE_NONE && name.length != 0) {
            ta_relation_site *site = &relations->sites[object->site];
            uint32_t slot = site->symbol == TA_GRAMMAR_object ? ta_relate_slot(site, name) : TA_RESOLVE_NONE;
            if (slot != TA_RESOLVE_NONE) ta_relate_fact(walk, ta_relate_field_fact(walk, site, slot), &value);
        }
        return value;
    }
    case TA_GRAMMAR_object:
        return frame->site == TA_RESOLVE_NONE ? ta_relation_unknown : ta_relation_site_value(frame->site);
    case TA_GRAMMAR_array: {
        if (frame->site == TA_RESOLVE_NONE || relations->sites[frame->site].fields == NULL) return ta_relation_unknown;
        for (uint32_t at = frame->base; at < walk->entry_count; ++at) {
            const ta_relate_entry *entry = &walk->entries[at];
            if (entry->expression)
                ta_relate_fact(walk, ta_relate_field_fact(walk, &relations->sites[frame->site], 0),
                    entry->symbol == TA_GRAMMAR_spread_element ? &ta_relation_unknown : &entry->value);
        }
        return ta_relation_site_value(frame->site);
    }
    case TA_GRAMMAR_array_element:
        return ta_relate_last(walk, frame);
    case TA_GRAMMAR_spread_element: case TA_GRAMMAR_yield_expression: case TA_GRAMMAR_await: {
        /* What a spread copies lands where no fact keeps it; a yield's or an await's operand goes to code the walk does not follow. */
        ta_relation_value operand = ta_relate_last(walk, frame);
        ta_relate_escape(walk, &operand);
        return ta_relation_unknown;
    }
    case TA_GRAMMAR_member_or_call:
        return frame->chain;
    case TA_GRAMMAR_arguments:
        ta_relate_arguments(walk, frame);
        *expression = false;
        return ta_relation_unknown;
    default:
        break;
    }
    /* Punctuation, keywords, trivia and names that are not references carry nothing. */
    if (tinyparse_tree_cursor_child_count(cursor) == 0 || frame->symbol == TA_GRAMMAR_semi || frame->erased) {
        *expression = false;
        return (ta_relation_value){0};
    }
    return ta_relation_unknown;
}

/* Leaves a node: its children's entries give way to its own; a member_or_call takes the step. */
static bool ta_relate_leave(ta_relate_walk *walk)
{
    if (walk->phase == TA_RELATE_LIST) return true;
    ta_relate_frame *frame = &walk->frames[walk->depth];
    const ta_relate_frame *above = walk->depth ? &walk->frames[walk->depth - 1] : NULL;
    if (frame->transit || (above != NULL && above->transit)) {
        /* A node passed through, or a function walked inside one: nothing flows to the node above. */
        if (!frame->transit) {
            bool expression;
            (void)ta_relate_value(walk, frame, &expression);
        }
        walk->entry_count = frame->base;
        if (walk->entry_count == walk->entry_capacity) return false;
        walk->entries[walk->entry_count++] = (ta_relate_entry){.start = frame->start, .symbol = frame->symbol, .field = frame->field};
        if (ta_relate_function_symbol((ta_grammar_symbol)frame->symbol)) walk->weak_depth = frame->outer_weak;
        return true;
    }
    bool expression;
    ta_relation_value value = ta_relate_value(walk, frame, &expression);
    /* A binding target that is a name stands for the name. */
    uint32_t start = frame->start;
    uint16_t symbol = frame->symbol;
    if (symbol == TA_GRAMMAR_binding_target) {
        for (uint32_t at = frame->base; at < walk->entry_count; ++at)
            if (walk->entries[at].symbol == TA_GRAMMAR_identifier) {
                start = walk->entries[at].start;
                symbol = TA_GRAMMAR_identifier;
            }
    }
    walk->entry_count = frame->base;
    if (walk->entry_count == walk->entry_capacity) return false;
    walk->entries[walk->entry_count++] = (ta_relate_entry){.value = value, .start = start, .symbol = symbol,
        .field = frame->field, .expression = expression};
    if (walk->depth == 0) {
        ta_relate_merge_locals(walk, frame);
        return true;
    }
    ta_relate_frame *parent = &walk->frames[walk->depth - 1];
    if (parent->symbol == TA_GRAMMAR_member_or_call) {
        if (frame->field == TA_GRAMMAR_FIELD_head) {
            parent->chain = value;
            parent->member = false;
            parent->head_this = frame->symbol == TA_GRAMMAR_kw_this;
        } else if (frame->symbol == TA_GRAMMAR_call_tail) ta_relate_step(walk);
    }
    /* A member target's receiver and name, for the assignment above it. */
    if (frame->symbol == TA_GRAMMAR_member_or_call && parent->symbol == TA_GRAMMAR_assignment_expression &&
        frame->field == TA_GRAMMAR_FIELD_left && frame->member) {
        parent->target = frame->receiver;
        parent->target_name = frame->name;
        parent->target_member = true;
    }
    if (ta_relate_function_symbol((ta_grammar_symbol)frame->symbol)) walk->weak_depth = frame->outer_weak;
    else ta_relate_merge_locals(walk, frame);
    return true;
}

/* Enters a node, charging a flow walk's work budget; false when the budget ran out. */
static bool ta_relate_enter_node(ta_relate_walk *walk)
{
    if (walk->phase == TA_RELATE_FLOW) {
        uint64_t *work = walk->link != NULL ? &walk->link->work : &walk->work;
        if (*work >= walk->work_limit) {
            walk->exhausted = true;
            return false;
        }
        ++*work;
    }
    ta_relate_enter(walk);
    return true;
}

static bool ta_relate_walk_tree(ta_relate_walk *walk)
{
    const ta_syntax *syntax = walk->request->syntax;
    tinyparse_tree_cursor_init(&walk->storage, syntax->tree);
    tinyparse_tree_cursor *cursor = ta_relate_cursor(walk);
    walk->depth = walk->entry_count = walk->sites_seen = walk->fields_seen = walk->parameters_seen = walk->tails_seen = 0;
    walk->saved_count = walk->weak_depth = 0;
    walk->skip_children = false;
    if (!ta_relate_enter_node(walk)) return true;
    for (;;) {
        bool skip = walk->skip_children;
        walk->skip_children = false;
        if (!skip && !walk->frames[walk->depth].erased && walk->depth + 1 < walk->frame_capacity &&
            tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++walk->depth;
            if (!ta_relate_enter_node(walk)) return true;
            continue;
        }
        for (;;) {
            if (!ta_relate_leave(walk)) return false;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
                if (!ta_relate_enter_node(walk)) return true;
                break;
            }
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return true;
            --walk->depth;
        }
    }
}

/* The locals followed in document order: a parameter, or a var or let written after its
 * declaration, that no other function refers to and no eval can see. Each starts with what its
 * binding holds at entry. */
static void ta_relate_flow_locals(ta_relate_walk *walk)
{
    ta_resolved_source *out = walk->out;
    ta_resolved_relations *relations = walk->relations;
    uint32_t functions = out->function_count + 1;
    for (uint32_t function = 0; function < functions; ++function) walk->local_count[function] = 0;
    for (uint32_t index = 0; index < out->binding_count; ++index) {
        const ta_resolved_binding *binding = &out->bindings[index];
        const ta_resolved_scope *scope = &out->scopes[binding->scope];
        bool eval = scope->sees_eval || (scope->function != TA_RESOLVE_NONE && out->functions[scope->function].sees_eval);
        walk->entry[index] = relations->bindings[index];
        walk->flowing[index] = !binding->captured && !binding->redeclared && !binding->pattern && !binding->for_head && !eval &&
            (binding->kind == TA_BIND_PARAMETER || ((binding->kind == TA_BIND_VAR || binding->kind == TA_BIND_LET) && binding->assigned));
        if (walk->flowing[index]) ++walk->local_count[scope->function == TA_RESOLVE_NONE ? out->function_count : scope->function];
    }
    uint32_t first = 0;
    for (uint32_t function = 0; function < functions; ++function) {
        walk->local_first[function] = first;
        first += walk->local_count[function];
        walk->local_count[function] = 0;
    }
    for (uint32_t index = 0; index < out->binding_count; ++index) {
        if (!walk->flowing[index]) continue;
        uint32_t function = out->scopes[out->bindings[index].scope].function;
        if (function == TA_RESOLVE_NONE) function = out->function_count;
        walk->locals[walk->local_first[function] + walk->local_count[function]++] = index;
    }
}

/* Bindings start with what they hold (ta_resolved_flow.origin): their function, nothing yet, or
 * anything (an open binding, an import, a parameter of a function whose callers are not all known). */
static void ta_relate_bindings(ta_relate_walk *walk)
{
    ta_resolved_source *out = walk->out;
    ta_resolved_relations *relations = walk->relations;
    const ta_resolved_flow *flow = &out->flow;
    for (uint32_t index = 0; index < out->binding_count; ++index) {
        ta_relation_value *fact = &relations->bindings[index];
        uint8_t origin = flow->origin[index];
        bool open = origin == TA_ORIGIN_OPEN || origin == TA_ORIGIN_IMPORT;
        /* A for-in or for-of head's declaration holds what the loop writes, not anything from
         * outside, unless eval or a redeclaration sees it. */
        if (open && out->bindings[index].for_head && !out->bindings[index].redeclared &&
            !(flow->binding_escape[index] & TA_ESCAPE_EVAL)) open = false;
        *fact = origin == TA_ORIGIN_FUNCTION ? ta_relation_site_value(TA_RELATION_FUNCTION | flow->binding_function[index]) :
            open ? ta_relation_unknown : (ta_relation_value){0};
    }
    /* A parameter takes what calls pass only from known callers; any other may hold anything. */
    for (uint32_t function = 0; function < out->function_count; ++function) {
        for (uint32_t p = 0; p < relations->parameter_count[function]; ++p) {
            uint32_t binding = relations->parameters[relations->parameter_first[function] + p];
            if (binding != TA_RESOLVE_NONE && !ta_relate_callers_known(flow, function)) relations->bindings[binding] = ta_relation_unknown;
        }
    }
    /* A parameter bound by a pattern elsewhere in a list, or after a rest, was not listed: anything. */
    for (uint32_t index = 0; index < out->binding_count; ++index) {
        if (out->bindings[index].kind != TA_BIND_PARAMETER) continue;
        uint32_t function = ta_resolve_function_before(out, out->bindings[index].start);
        bool listed = false;
        for (uint32_t p = 0; function != TA_RESOLVE_NONE && p < relations->parameter_count[function]; ++p)
            listed = listed || relations->parameters[relations->parameter_first[function] + p] == index;
        if (!listed) relations->bindings[index] = ta_relation_unknown;
    }
    ta_relate_flow_locals(walk);
}

/* One source's relation walk after the initial pass: flow passes with the linked call targets, or
 * a prediction pass over the facts they reached. Reuses the source's sites, field values, write
 * positions and tail starts; its temporary tables come from the program's scratch arena. */
bool ta_relate_refresh(const ta_relation_refresh_request *request)
{
    ta_compilation *compilation = request->compilation;
    ta_resolved_source *out = request->out;
    ta_resolved_relations *relations = &out->relations;
    if (relations->sites == NULL || out->flow.binding_function == NULL) return true;
    if (request->syntax == NULL) return false;
    ta_resolve_request resolve = {.compilation = compilation, .syntax = request->syntax, .source = request->source};
    ta_relate_walk walk = {.request = &resolve, .out = out, .relations = relations, .link = request->link,
        .text = compilation->sources[request->source].text};
    walk.names.request = &resolve;
    walk.names.text = walk.text;
    uint32_t bindings = out->binding_count;
    uint32_t functions = out->function_count + 1;
    uint32_t tails = relations->tail_capacity;
    uint32_t write_capacity = relations->write_capacity;
    size_t facts = (size_t)bindings + out->function_count + relations->field_count;
    walk.work_limit = request->link != NULL ? request->link->work_limit :
        ta_relation_work_limit((ta_relation_work_counts){out->node_count, bindings, out->function_count, relations->field_count});
    walk.object_sites = relations->object_sites;
    walk.field_values = relations->field_values;
    walk.field_capacity = relations->field_count;
    walk.tail_start = relations->tail_start;
    walk.tail_capacity = tails;
    walk.frame_capacity = relations->frame_capacity;
    walk.entry_capacity = relations->entry_capacity;
    walk.pattern_capacity = relations->pattern_capacity;
    walk.parameter_capacity = out->binding_count;
    walk.reader_capacity = 4 * (out->reference_count + tails) + 64;
    size_t work_bytes = (size_t)relations->frame_capacity * sizeof *walk.frames +
        (size_t)relations->entry_capacity * sizeof *walk.entries +
        (size_t)relations->pattern_capacity * sizeof *walk.pattern_stack +
        (size_t)tails * sizeof *walk.predicted + 2 * (size_t)bindings * sizeof(ta_relation_value) +
        (3 * (size_t)bindings + 2 * (size_t)functions) * sizeof(uint32_t) +
        3 * (size_t)write_capacity * sizeof(ta_relate_write_site) +
        (size_t)walk.reader_capacity * sizeof(ta_relate_reader) + 2 * facts * sizeof(uint32_t) +
        (size_t)bindings + (size_t)functions + 64;
    if (work_bytes > request->link->work_capacity) {
        uint8_t *grown = ta_allocate(&request->link->compilation->arena, work_bytes, 8);
        if (grown == NULL) return false;
        request->link->work_memory = grown;
        request->link->work_capacity = work_bytes;
    }
    uint8_t *work = request->link->work_memory;
    ta_zero(work, work_bytes);
    uint8_t *at = work;
    walk.frames = (ta_relate_frame *)(void *)at;
    at += (size_t)relations->frame_capacity * sizeof *walk.frames;
    walk.entries = (ta_relate_entry *)(void *)at;
    at += (size_t)relations->entry_capacity * sizeof *walk.entries;
    walk.pattern_stack = (ta_relate_pattern_frame *)(void *)at;
    at += (size_t)relations->pattern_capacity * sizeof *walk.pattern_stack;
    walk.predicted = (ta_resolved_member *)(void *)at;
    at += (size_t)tails * sizeof *walk.predicted;
    walk.entry = (ta_relation_value *)(void *)at;
    walk.current = walk.entry + bindings;
    at += 2 * (size_t)bindings * sizeof(ta_relation_value);
    walk.locals = (uint32_t *)(void *)at;
    walk.local_first = walk.locals + bindings;
    walk.local_count = walk.local_first + functions;
    walk.write_first = walk.local_count + functions;
    walk.write_count = walk.write_first + bindings;
    at += (3 * (size_t)bindings + 2 * (size_t)functions) * sizeof(uint32_t);
    walk.writes = (ta_relate_write_site *)(void *)at;
    walk.write_capacity = write_capacity;
    ta_relate_write_site *noted = walk.writes + write_capacity;
    walk.saved = noted + write_capacity;
    walk.saved_capacity = write_capacity;
    walk.noted = noted;
    at += 3 * (size_t)write_capacity * sizeof(ta_relate_write_site);
    walk.readers = (ta_relate_reader *)(void *)at;
    at += (size_t)walk.reader_capacity * sizeof(ta_relate_reader);
    walk.reader_first = (uint32_t *)(void *)at;
    walk.last_reader = walk.reader_first + facts;
    at += 2 * facts * sizeof(uint32_t);
    walk.flowing = (bool *)at;
    walk.dirty = walk.flowing + bindings;
    walk.write_total = relations->write_total;
    for (uint32_t i = 0; i < walk.write_total; ++i) {
        noted[i].binding = relations->writes[i].binding;
        noted[i].start = relations->writes[i].start;
    }
    for (uint32_t i = 0; i < walk.write_total; ++i) ++walk.write_count[noted[i].binding];
    for (uint32_t index = 0, first = 0; index < bindings; ++index) {
        walk.write_first[index] = first;
        first += walk.write_count[index];
        walk.write_count[index] = 0;
    }
    for (uint32_t i = 0; i < walk.write_total; ++i) {
        uint32_t binding = noted[i].binding;
        walk.writes[walk.write_first[binding] + walk.write_count[binding]++] = noted[i];
    }
    ta_relate_flow_locals(&walk);
    bool good;
    if (request->predict) {
        out->member_count = relations->member_base;
        walk.phase = TA_RELATE_PREDICT;
        good = ta_relate_walk_tree(&walk);
        if (good) {
            walk.predicted_count = 0;
            for (uint32_t tail = 0; tail < walk.tail_capacity; ++tail)
                if (walk.predicted[tail].start != 0 && (walk.predicted_count == 0 ||
                        walk.predicted[walk.predicted_count - 1].start < walk.predicted[tail].start))
                    walk.predicted[walk.predicted_count++] = walk.predicted[tail];
            if (out->member_count + walk.predicted_count <= out->member_capacity) {
                uint32_t old = out->member_count, added = walk.predicted_count, to = old + added;
                while (added > 0) {
                    if (old > 0 && out->members[old - 1].start > walk.predicted[added - 1].start)
                        out->members[--to] = out->members[--old];
                    else out->members[--to] = walk.predicted[--added];
                }
                out->member_count += walk.predicted_count;
            }
        }
    } else {
        walk.phase = TA_RELATE_FLOW;
        good = true;
        for (uint32_t pass = 0; good && !walk.exhausted; ++pass) {
            walk.pass = pass;
            walk.changed = false;
            good = ta_relate_walk_tree(&walk);
            if (!walk.changed) break;
        }
        if (walk.exhausted) {
            ta_relate_unknown_all(out);
            if (request->link != NULL) request->link->exhausted = true;
        }
    }
    return good;
}

/* Marks every module binding named name exported. */
static void ta_flow_export_name(ta_resolved_source *out, ta_bytes name)
{
    for (uint32_t binding = 0; binding < out->binding_count; ++binding)
        if (out->scopes[out->bindings[binding].scope].kind == TA_SCOPE_MODULE && ta_resolve_same_name(out->bindings[binding].name, name))
            out->bindings[binding].exported = true;
}

/* Marks the bindings a top-level export statement exports: a function declaration's name, each
 * declarator's name, and each local value specifier. A forwarder names another module's binding. */
static void ta_flow_exports(const ta_resolve_request *request, ta_resolved_source *out)
{
    const ta_syntax *syntax = request->syntax;
    ta_bytes text = request->compilation->sources[request->source].text;
    ta_resolve_table bindings = {out->bindings, out->binding_count, sizeof *out->bindings};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *statement = (tinyparse_tree_cursor *)&storage;
    if (!tinyparse_tree_cursor_goto_first_child(statement)) return;
    do {
        if (ta_symbol(syntax, statement) != TA_GRAMMAR_export_statement) continue;
        tinyparse_tree_cursor_storage part_storage = storage;
        tinyparse_tree_cursor *part = (tinyparse_tree_cursor *)&part_storage;
        if (ta_goto_field(syntax, part, TA_GRAMMAR_FIELD_source)) continue;
        part_storage = storage;
        if (!tinyparse_tree_cursor_goto_first_child(part)) continue;
        do {
            ta_grammar_symbol symbol = ta_symbol(syntax, part);
            if (symbol == TA_GRAMMAR_kw_type) break;
            tinyparse_tree_cursor_storage name_storage = part_storage;
            tinyparse_tree_cursor *name = (tinyparse_tree_cursor *)&name_storage;
            if (symbol == TA_GRAMMAR_function_declaration) {
                uint32_t binding = ta_goto_field(syntax, name, TA_GRAMMAR_FIELD_name) ?
                    ta_resolve_find(bindings, tinyparse_tree_cursor_start_byte(name)) : TA_RESOLVE_NONE;
                if (binding != TA_RESOLVE_NONE) out->bindings[binding].exported = true;
                continue;
            }
            bool declaration = symbol == TA_GRAMMAR_lexical_declaration || symbol == TA_GRAMMAR_variable_declaration;
            if (!declaration && symbol != TA_GRAMMAR_export_clause) continue;
            if (!tinyparse_tree_cursor_goto_first_child(name)) continue;
            do {
                tinyparse_tree_cursor_storage field_storage = name_storage;
                tinyparse_tree_cursor *field = (tinyparse_tree_cursor *)&field_storage;
                ta_grammar_symbol child = ta_symbol(syntax, name);
                if (child != (declaration ? TA_GRAMMAR_variable_declarator : TA_GRAMMAR_export_specifier) ||
                    !ta_goto_field(syntax, field, TA_GRAMMAR_FIELD_name)) continue;
                uint32_t start = tinyparse_tree_cursor_start_byte(field);
                if (!declaration) {
                    tinyparse_tree_cursor_storage first = name_storage;
                    if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) &&
                        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_kw_type) continue;
                    ta_flow_export_name(out, (ta_bytes){text.data + start, tinyparse_tree_cursor_end_byte(field) - start});
                    continue;
                }
                uint32_t binding = ta_resolve_find(bindings, start);
                if (binding != TA_RESOLVE_NONE) out->bindings[binding].exported = true;
            } while (tinyparse_tree_cursor_goto_next_sibling(name));
        } while (tinyparse_tree_cursor_goto_next_sibling(part));
    } while (tinyparse_tree_cursor_goto_next_sibling(statement));
}

/* The function expression whose own name binding is, or TA_RESOLVE_NONE (a class's own name). */
static uint32_t ta_flow_self_function(const ta_resolved_source *out, uint32_t binding)
{
    uint32_t start = out->bindings[binding].start;
    uint32_t function = ta_resolve_function_before(out, start);
    if (function == TA_RESOLVE_NONE) return TA_RESOLVE_NONE;
    const ta_resolved_function *entry = &out->functions[function];
    return entry->symbol == TA_GRAMMAR_function_expression && entry->start < start && start < entry->parameters ? function : TA_RESOLVE_NONE;
}

/* The source's flow (ta_resolved_flow): what each binding names and holds, what each call by name
 * calls, and why a function's callers may not all be in the source. A function's callers are all
 * known when one binding names it for good (ta_resolve_named_function) and every reference to that
 * binding is a call or a new by name; the binding is not exported, not a Script's global, not where
 * a direct eval can see it; a nested declaration is a stable captured callee (its closure the same
 * for every call from inside its function); and a function expression's own name is not referred to. */
static void ta_resolve_flow(const ta_resolve_request *request, ta_resolved_source *out)
{
    ta_compilation *compilation = request->compilation;
    ta_resolved_flow *flow = &out->flow;
    *flow = (ta_resolved_flow){
        .binding_function = ta_table(compilation, out->binding_count, sizeof *flow->binding_function),
        .origin = ta_table(compilation, out->binding_count, sizeof *flow->origin),
        .binding_escape = ta_table(compilation, out->binding_count, sizeof *flow->binding_escape),
        .escape = ta_table(compilation, out->function_count, sizeof *flow->escape),
        .call_target = ta_table(compilation, out->call_count, sizeof *flow->call_target)};
    /* Whether each reference is the callee of a call or a new by name: the walk's own, given back. */
    bool *callee = ta_table(compilation, out->reference_count, sizeof *callee);
    if (!flow->binding_function || !flow->origin || !flow->binding_escape || !flow->escape || !flow->call_target || !callee) {
        if (callee) ta_arena_trim(&compilation->arena, callee + out->reference_count + 1, (size_t)out->reference_count + 1);
        *flow = (ta_resolved_flow){0};
        return;
    }
    ta_zero(flow->binding_escape, (size_t)out->binding_count * sizeof *flow->binding_escape);
    ta_zero(callee, (size_t)out->reference_count);
    /* Copying into a stable alias does not itself expose the function. Charge the alias's
     * calls and other uses to the original binding, including escapes through another alias. */
    for (uint32_t b = 0; b < out->binding_count; ++b) {
        if (out->bindings[b].exported) flow->binding_escape[b] |= TA_ESCAPE_EXPORTED;
        if (out->bindings[b].alias == TA_RESOLVE_NONE) continue;
        callee[out->bindings[b].alias] = true;
        if (flow->binding_escape[b] & TA_ESCAPE_EXPORTED) {
            uint32_t target = ta_resolve_alias_target(out, b);
            if (target != TA_RESOLVE_NONE) flow->binding_escape[target] |= TA_ESCAPE_VALUE_USE;
        }
    }
    for (uint32_t index = 0; index < out->call_count; ++index) {
        const ta_resolved_call *call = &out->calls[index];
        if (call->direct_eval) out->direct_eval = true;
        if (call->end == call->first + 1 && out->steps[call->first].initializer) {
            uint32_t receiver = out->references[call->reference].binding;
            if (receiver != TA_RESOLVE_NONE && out->bindings[receiver].kind == TA_BIND_CONST &&
                out->scopes[out->bindings[receiver].scope].kind == TA_SCOPE_MODULE) {
                flow->binding_escape[receiver] |= TA_ESCAPE_RECEIVER;
                callee[call->reference] = true;
            }
        }
        uint32_t binding = call->first != call->end || call->tagged || call->direct_eval || call->reference >= out->reference_count ? TA_RESOLVE_NONE :
            out->references[call->reference].binding;
        binding = ta_resolve_alias_target(out, binding);
        flow->call_target[index] = binding;
        if (binding == TA_RESOLVE_NONE) continue;
        out->bindings[binding].called = true;
        callee[call->reference] = true;
        if (call->construct) flow->binding_escape[binding] |= TA_ESCAPE_CONSTRUCTED;
    }
    for (uint32_t index = 0; index < out->reference_count; ++index) {
        if (callee[index]) continue;
        uint32_t binding = ta_resolve_alias_target(out, out->references[index].binding);
        if (binding != TA_RESOLVE_NONE) flow->binding_escape[binding] |= TA_ESCAPE_VALUE_USE;
    }
    ta_arena_trim(&compilation->arena, callee + out->reference_count + 1, (size_t)out->reference_count + 1);
    bool module = ta_source_module(compilation, request->source);
    for (uint32_t function = 0; function < out->function_count; ++function) flow->escape[function] = TA_ESCAPE_VALUE_USE;
    for (uint32_t index = 0; index < out->binding_count; ++index) {
        const ta_resolved_binding *binding = &out->bindings[index];
        const ta_resolved_scope *scope = &out->scopes[binding->scope];
        uint32_t function = ta_resolve_named_function(out, index);
        bool eval = scope->sees_eval || (scope->function != TA_RESOLVE_NONE && out->functions[scope->function].sees_eval);
        uint16_t *escape = &flow->binding_escape[index];
        if (binding->assigned || binding->redeclared) *escape |= TA_ESCAPE_ASSIGNED;
        if (eval || (out->direct_eval && (*escape & TA_ESCAPE_RECEIVER))) *escape |= TA_ESCAPE_EVAL;
        if (scope->kind == TA_SCOPE_MODULE && !module) *escape |= TA_ESCAPE_SCRIPT_GLOBAL;
        flow->binding_function[index] = function;
        flow->origin[index] = function != TA_RESOLVE_NONE ? TA_ORIGIN_FUNCTION :
            eval || binding->redeclared || binding->pattern || binding->for_head ? TA_ORIGIN_OPEN :
            binding->kind == TA_BIND_PARAMETER ? TA_ORIGIN_PARAMETER : binding->kind == TA_BIND_IMPORT ? TA_ORIGIN_IMPORT :
            binding->kind == TA_BIND_VAR || binding->kind == TA_BIND_LET || binding->kind == TA_BIND_CONST ? TA_ORIGIN_LOCAL :
            TA_ORIGIN_OPEN;
        if (function != TA_RESOLVE_NONE) {
            if (binding->kind == TA_BIND_FUNCTION && scope->kind == TA_SCOPE_FUNCTION && ta_resolve_stable_callee(out, index) != function)
                *escape |= TA_ESCAPE_UNSTABLE_CAPTURE;
            flow->escape[function] = *escape;
        } else if (binding->kind == TA_BIND_FUNCTION) {
            uint32_t declaration = ta_resolve_declaration_of(out, binding);
            if (declaration != TA_RESOLVE_NONE) flow->escape[declaration] |= TA_ESCAPE_ASSIGNED;
        }
    }
    for (uint32_t index = 0; index < out->reference_count; ++index) {
        uint32_t binding = out->references[index].binding;
        uint32_t function = binding != TA_RESOLVE_NONE && out->bindings[binding].kind == TA_BIND_SELF ?
            ta_flow_self_function(out, binding) : TA_RESOLVE_NONE;
        if (function != TA_RESOLVE_NONE) flow->escape[function] |= TA_ESCAPE_SELF_NAMED;
    }
}

bool ta_resolve_relate(const ta_resolve_request *request, ta_resolved_source *out)
{
    ta_compilation *compilation = request->compilation;
    ta_flow_exports(request, out);
    /* Discovery scans a source for its specifiers only: nothing it scans is lowered. */
    if (compilation->lookup != NULL && compilation->lookup->recording) return true;
    ta_resolve_flow(request, out);
    /* Code compiled at run time stays cheap to compile: it gets no relations; nor does a source
     * whose flow did not fit. */
    if (request->source == 0 && (compilation->wrapped.eval || compilation->wrapped.body_close != 0)) return true;
    if (out->flow.binding_function == NULL) return true;
    ta_relate_walk walk = {.request = request, .out = out, .relations = &out->relations, .text = compilation->sources[request->source].text};
    walk.names.request = request;
    walk.names.text = walk.text;
    ta_relate_counts counts = ta_relate_count(&walk);
    ta_resolved_relations *relations = &out->relations;
    *relations = (ta_resolved_relations){.site_count = counts.sites + counts.constructions,
        .site_capacity = counts.sites + counts.constructions, .field_count = counts.fields,
        .field_capacity = counts.fields, .object_sites = counts.sites, .tail_capacity = counts.tails,
        .frame_capacity = counts.depth, .entry_capacity = counts.entries, .pattern_capacity = counts.patterns + 1,
        .write_capacity = out->reference_count + out->binding_count};
    walk.object_sites = counts.sites;
    relations->sites = ta_table(compilation, relations->site_count, sizeof *relations->sites);
    relations->construction = ta_table(compilation, out->function_count, sizeof *relations->construction);
    relations->bindings = ta_table(compilation, out->binding_count, sizeof *relations->bindings);
    relations->parameters = ta_table(compilation, out->binding_count, sizeof *relations->parameters);
    relations->results = ta_table(compilation, out->function_count, sizeof *relations->results);
    relations->parameter_first = ta_table(compilation, out->function_count, sizeof *relations->parameter_first);
    relations->parameter_count = ta_table(compilation, out->function_count, sizeof *relations->parameter_count);
    relations->tail_start = ta_table(compilation, counts.tails, sizeof *relations->tail_start);
    relations->writes = ta_table(compilation, out->reference_count + out->binding_count, sizeof *relations->writes);
    walk.field_names = ta_table(compilation, counts.fields, sizeof *walk.field_names);
    walk.field_values = ta_table(compilation, counts.fields, sizeof *walk.field_values);
    relations->field_values = walk.field_values;
    walk.field_capacity = counts.fields;
    walk.parameter_capacity = out->binding_count;
    walk.tail_start = relations->tail_start;
    walk.tail_capacity = counts.tails;
    /* The walks' own tables last, given back when they end. */
    size_t bindings = out->binding_count, functions = (size_t)out->function_count + 1;
    size_t facts = bindings + out->function_count + counts.fields;
    /* A read notes its function once in a row per fact: about a reference's or a call tail's
     * worth each, a few times over across the walks. */
    walk.reader_capacity = 4 * (out->reference_count + counts.tails) + 64;
    size_t work_bytes = (size_t)counts.depth * sizeof *walk.frames + (size_t)counts.entries * sizeof *walk.entries +
        ((size_t)counts.patterns + 1) * sizeof *walk.pattern_stack +
        (size_t)counts.tails * sizeof *walk.predicted + 2 * bindings * sizeof(ta_relation_value) +
        (3 * bindings + 2 * functions) * sizeof(uint32_t) + 3 * ((size_t)out->reference_count + bindings) * sizeof(ta_relate_write_site) +
        (size_t)walk.reader_capacity * sizeof(ta_relate_reader) + 2 * facts * sizeof(uint32_t) +
        bindings + 2 * functions + 64;
    uint8_t *work = ta_allocate(&compilation->arena, work_bytes, 8);
    if (!relations->sites || !relations->bindings || !relations->parameters || !relations->results ||
        !relations->parameter_first || !relations->parameter_count || !relations->tail_start || !relations->writes ||
        !walk.field_names || !relations->construction || !walk.field_values || !work) {
        /* Relations only predict slots: a workspace too small for them compiles without them. */
        if (work) ta_arena_trim(&compilation->arena, work + work_bytes, work_bytes);
        *relations = (ta_resolved_relations){0};
        return true;
    }
    ta_zero(work, work_bytes);
    ta_zero(relations->results, (size_t)out->function_count * sizeof *relations->results);
    ta_zero(relations->parameter_count, (size_t)out->function_count * sizeof *relations->parameter_count);
    ta_zero(walk.field_values, (size_t)counts.fields * sizeof *walk.field_values);
    for (uint32_t function = 0; function < out->function_count; ++function) relations->construction[function] = TA_RESOLVE_NONE;
    uint8_t *at = work;
    walk.frames = (ta_relate_frame *)(void *)at;
    at += (size_t)counts.depth * sizeof *walk.frames;
    walk.frame_capacity = counts.depth;
    walk.entries = (ta_relate_entry *)(void *)at;
    at += (size_t)counts.entries * sizeof *walk.entries;
    walk.entry_capacity = counts.entries;
    walk.pattern_stack = (ta_relate_pattern_frame *)(void *)at;
    at += ((size_t)counts.patterns + 1) * sizeof *walk.pattern_stack;
    walk.pattern_capacity = counts.patterns + 1;
    walk.predicted = (ta_resolved_member *)(void *)at;
    at += (size_t)counts.tails * sizeof *walk.predicted;
    walk.entry = (ta_relation_value *)(void *)at;
    walk.current = walk.entry + bindings;
    at += 2 * bindings * sizeof(ta_relation_value);
    walk.locals = (uint32_t *)(void *)at;
    walk.local_first = walk.locals + bindings;
    walk.local_count = walk.local_first + functions;
    walk.write_first = walk.local_count + functions;
    walk.write_count = walk.write_first + bindings;
    at += (3 * bindings + 2 * functions) * sizeof(uint32_t);
    walk.writes = (ta_relate_write_site *)(void *)at;
    walk.write_capacity = out->reference_count + out->binding_count;
    ta_relate_write_site *noted = walk.writes + walk.write_capacity;
    walk.saved = noted + walk.write_capacity;
    walk.saved_capacity = walk.write_capacity;
    at += 3 * (size_t)walk.write_capacity * sizeof(ta_relate_write_site);
    walk.readers = (ta_relate_reader *)(void *)at;
    at += (size_t)walk.reader_capacity * sizeof(ta_relate_reader);
    walk.reader_first = (uint32_t *)(void *)at;
    walk.last_reader = walk.reader_first + facts;
    at += 2 * facts * sizeof(uint32_t);
    walk.flowing = (bool *)at;
    walk.dirty = walk.flowing + bindings;
    walk.phase = TA_RELATE_LIST;
    bool good = ta_relate_walk_tree(&walk);
    /* The writes noted in document order, grouped by binding. */
    relations->write_total = walk.write_total;
    for (uint32_t index = 0; index < walk.write_total; ++index) {
        noted[index] = walk.writes[index];
        relations->writes[index] = (ta_relation_write){.binding = noted[index].binding, .start = noted[index].start};
    }
    for (uint32_t index = 0; index < walk.write_total; ++index) ++walk.write_count[noted[index].binding];
    for (uint32_t index = 0, first = 0; index < out->binding_count; ++index) {
        walk.write_first[index] = first;
        first += walk.write_count[index];
        walk.write_count[index] = 0;
    }
    for (uint32_t index = 0; index < walk.write_total; ++index) {
        uint32_t binding = noted[index].binding;
        walk.writes[walk.write_first[binding] + walk.write_count[binding]++] = noted[index];
    }
    walk.noted = noted;
    if (good) ta_relate_bindings(&walk);
    walk.work_limit = ta_relation_work_limit((ta_relation_work_counts){out->node_count, bindings,
        out->function_count, counts.fields});
    walk.phase = TA_RELATE_FLOW;
    for (uint32_t pass = 0; good && !walk.exhausted; ++pass) {
        walk.pass = pass;
        walk.changed = false;
        good = ta_relate_walk_tree(&walk);
        if (!walk.changed) break;
    }
    /* Each call_tail holds what the last walk of it predicted: once a walk changes nothing, what
     * the facts predict. When the work budget ran out, the facts become anything and a last walk
     * predicts nothing from them. */
    if (good && walk.exhausted) {
        ta_relate_unknown_all(out);
        walk.exhausted = false;
        walk.phase = TA_RELATE_PREDICT;
        good = ta_relate_walk_tree(&walk);
    } else if (good && walk.changed) {
        walk.phase = TA_RELATE_PREDICT;
        good = ta_relate_walk_tree(&walk);
    }
    /* Call tails come in document order, and so do their members' names; the members table stays sorted. */
    for (uint32_t tail = 0; tail < walk.tail_capacity; ++tail)
        if (walk.predicted[tail].start != 0 && (walk.predicted_count == 0 || walk.predicted[walk.predicted_count - 1].start < walk.predicted[tail].start))
            walk.predicted[walk.predicted_count++] = walk.predicted[tail];
    /* The predictions join the members table, in document order, merged from the end. */
    relations->member_base = out->member_count;
    if (good && out->member_count + walk.predicted_count <= out->member_capacity) {
        uint32_t old = out->member_count, added = walk.predicted_count, to = old + added;
        while (added > 0) {
            if (old > 0 && out->members[old - 1].start > walk.predicted[added - 1].start) out->members[--to] = out->members[--old];
            else out->members[--to] = walk.predicted[--added];
        }
        out->member_count += walk.predicted_count;
    }
    ta_arena_trim(&compilation->arena, work + work_bytes, work_bytes);
    return true;
}

