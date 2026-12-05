/* The resolve pass: scopes, bindings, references, functions, classes and calls of one source's tree,
 * into the side tables of resolve.h. Three walks of the tree, each a loop over a cursor with an
 * explicit stack of frames (no C recursion): one counts what the tables can hold and the tree's
 * depth, one declares (scopes, bindings, functions, classes, class elements), one resolves (each
 * reference finds its binding, a binding referred to from another function is captured, calls). The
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
} ta_resolve_frame;

typedef enum { TA_WALK_DECLARE, TA_WALK_RESOLVE } ta_walk_phase;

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
    ta_node_view view = {.symbol = ta_symbol(syntax, cursor), .field = ta_field(syntax, cursor),
        .parent = TA_GRAMMAR_NO_SYMBOL, .start = tinyparse_tree_cursor_start_byte(cursor),
        .end = tinyparse_tree_cursor_end_byte(cursor)};
    tinyparse_tree_cursor_storage parent = walk->storage;
    if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent))
        view.parent = ta_symbol(syntax, (tinyparse_tree_cursor *)&parent);
    return view;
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
    return symbol == TA_GRAMMAR_type_annotation || symbol == TA_GRAMMAR_return_type_annotation ||
           symbol == TA_GRAMMAR_type_alias_declaration || symbol == TA_GRAMMAR_interface_declaration ||
           symbol == TA_GRAMMAR_type_arguments || symbol == TA_GRAMMAR_type_parameters ||
           symbol == TA_GRAMMAR_ambient_declaration || symbol == TA_GRAMMAR_function_signature ||
           symbol == TA_GRAMMAR_type_arguments_instantiation || symbol == TA_GRAMMAR_assertion_suffix ||
           symbol == TA_GRAMMAR_type_assertion;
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

/* The scope a var or a function's own declaration belongs to: the nearest function's or the module's. */
static uint32_t ta_variable_scope(const ta_resolve_walk *walk, uint32_t scope)
{
    const ta_resolved_scope *scopes = walk->out->scopes;
    while (scopes[scope].kind != TA_SCOPE_FUNCTION && scopes[scope].kind != TA_SCOPE_MODULE &&
           scopes[scope].parent != TA_RESOLVE_NONE)
        scope = scopes[scope].parent;
    return scope;
}

/* What the identifier under the cursor declares: 1 + a ta_binding_kind, or TA_CONTEXT_NONE for a
 * reference. Its scope goes to *scope. Both walks ask, so they agree on which identifiers refer. */
static uint8_t ta_declares(ta_resolve_walk *walk, const ta_node_view *view, uint32_t *scope)
{
    const ta_resolve_frame *frame = &walk->frames[walk->depth];
    *scope = walk->scope;
    if (view->parent == TA_GRAMMAR_binding_target ||
        (view->field == TA_GRAMMAR_FIELD_shorthand && view->parent == TA_GRAMMAR_pattern_property)) {
        if (frame->context == TA_CONTEXT_NONE) return TA_CONTEXT_NONE;
        if (frame->context == 1 + TA_BIND_VAR) *scope = ta_variable_scope(walk, walk->scope);
        return frame->context;
    }
    if (view->parent == TA_GRAMMAR_arrow_function && view->field == TA_GRAMMAR_FIELD_parameters)
        return 1 + TA_BIND_PARAMETER;
    if (view->field == TA_GRAMMAR_FIELD_name && view->parent == TA_GRAMMAR_function_declaration) {
        *scope = walk->out->scopes[walk->scope].parent;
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
    if (view->parent == TA_GRAMMAR_import_clause) return 1 + TA_BIND_IMPORT;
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
        if (role != TA_GRAMMAR_FIELD_value && !(owner == TA_GRAMMAR_assignment_expression && role == TA_GRAMMAR_FIELD_right))
            return (ta_inferred){0};
        if (owner == TA_GRAMMAR_variable_declarator) key = TA_GRAMMAR_FIELD_name;
        else if (owner == TA_GRAMMAR_pair) key = TA_GRAMMAR_FIELD_key;
        else if (owner == TA_GRAMMAR_field_definition) key = TA_GRAMMAR_FIELD_property;
        else if (owner == TA_GRAMMAR_assignment_expression) key = TA_GRAMMAR_FIELD_left;
        else if (owner == TA_GRAMMAR_pattern_property) key = TA_GRAMMAR_FIELD_shorthand;
        else if (owner != TA_GRAMMAR_pattern_element && owner != TA_GRAMMAR_formal_parameter) return (ta_inferred){0};
        break;
    }
    if (key != TA_GRAMMAR_NO_FIELD ? !ta_goto_field(syntax, cursor, key) : !tinyparse_tree_cursor_goto_first_child(cursor))
        return (ta_inferred){0};
    return ta_key_name(walk, cursor, key == TA_GRAMMAR_FIELD_key || key == TA_GRAMMAR_FIELD_property);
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

typedef struct { uint8_t kind; uint32_t scope; } ta_declared;

static void ta_add_binding(ta_resolve_walk *walk, const ta_node_view *view, ta_declared declared)
{
    uint8_t kind = declared.kind;
    uint32_t scope = declared.scope;
    ta_resolved_source *out = walk->out;
    const ta_resolve_frame *frame = &walk->frames[walk->depth];
    uint32_t index = out->binding_count++;
    out->bindings[index] = (ta_resolved_binding){.name = ta_node_text(walk, view), .start = view->start,
        .scope = scope, .next = out->scopes[scope].first_binding, .kind = kind, .for_head = frame->for_head,
        .pattern = view->parent == TA_GRAMMAR_pattern_property || frame->pattern};
    out->scopes[scope].first_binding = index;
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
    }
    ta_grammar_symbol symbol = view->symbol;
    if (ta_function_symbol(symbol) || ta_class_symbol(symbol) || symbol == TA_GRAMMAR_class_static_block ||
        ta_initializer_node(view)) {
        *frame = (ta_resolve_frame){.scope = TA_RESOLVE_NONE, .function = TA_RESOLVE_NONE};
    }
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

static bool ta_open(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    ta_resolve_frame *frame = &walk->frames[walk->depth];
    ta_opening opening = ta_opens(view);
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
                .inferred_name = name.start, .computed_name = name.computed, .has_inferred_name = name.found,
                .parent = walk->function, .scope = out->scope_count};
        } else index = walk->functions_seen++;
        frame->function = index;
        walk->function = index;
    }
    if (opening.scope_kind != TA_RESOLVE_NONE) {
        uint32_t index;
        if (walk->phase == TA_WALK_DECLARE) {
            index = out->scope_count++;
            out->scopes[index] = (ta_resolved_scope){.start = view->start, .end = view->end, .symbol = (uint16_t)view->symbol,
                .kind = (uint8_t)opening.scope_kind, .parent = walk->scope, .function = walk->function,
                .first_binding = TA_RESOLVE_NONE};
        } else index = walk->scopes_seen++;
        frame->scope = index;
        walk->scope = index;
    }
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

bool ta_resolve_same_name(ta_bytes left, ta_bytes right)
{
    if (ta_equal(left, right)) return true;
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

/* The binding a name finds from the current scope outward, or TA_RESOLVE_NONE. */
static uint32_t ta_lookup(const ta_resolve_walk *walk, ta_bytes name)
{
    const ta_resolved_source *out = walk->out;
    for (uint32_t scope = walk->scope; scope != TA_RESOLVE_NONE; scope = out->scopes[scope].parent)
        for (uint32_t b = out->scopes[scope].first_binding; b != TA_RESOLVE_NONE; b = out->bindings[b].next)
            if (ta_resolve_same_name(out->bindings[b].name, name)) return b;
    return TA_RESOLVE_NONE;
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
        while (tinyparse_tree_cursor_goto_parent(cursor) && ta_symbol(syntax, cursor) == TA_GRAMMAR_parenthesized_expression)
            role = ta_field(syntax, cursor);
        if (ta_symbol(syntax, cursor) != TA_GRAMMAR_member_or_call || role != TA_GRAMMAR_FIELD_head) return;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return;
        while (ta_symbol(syntax, cursor) != TA_GRAMMAR_call_tail)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return;
        tinyparse_tree_cursor_storage tail = storage;
        if (ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_template)) call.tagged = true;
        else if (!ta_goto_field(syntax, (tinyparse_tree_cursor *)&tail, TA_GRAMMAR_FIELD_arguments)) return;
        if (tinyparse_tree_cursor_goto_first_child(cursor)) {
            uint32_t at = tinyparse_tree_cursor_start_byte(cursor);
            call.optional = at + 1 < walk->text.length && walk->text.data[at] == '?' && walk->text.data[at + 1] == '.';
        }
    }
    walk->out->calls[walk->out->call_count++] = call;
}

static bool ta_identifier_node(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name;
}

static void ta_visit_identifier(ta_resolve_walk *walk, const ta_node_view *view)
{
    ta_resolved_source *out = walk->out;
    uint32_t scope;
    uint8_t declared = TA_CONTEXT_NONE;
    if (view->symbol == TA_GRAMMAR_identifier) declared = ta_declares(walk, view, &scope);
    else if (ta_import_name(walk, view)) { declared = 1 + TA_BIND_IMPORT; scope = walk->scope; }
    if (walk->phase == TA_WALK_DECLARE) {
        if (declared != TA_CONTEXT_NONE) ta_add_binding(walk, view, (ta_declared){(uint8_t)(declared - 1), scope});
        return;
    }
    if (declared != TA_CONTEXT_NONE || view->symbol != TA_GRAMMAR_identifier || ta_label(view)) return;
    uint32_t binding = ta_lookup(walk, ta_node_text(walk, view));
    uint32_t index = out->reference_count++;
    out->references[index] = (ta_resolved_reference){.start = view->start, .binding = binding, .function = walk->function};
    if (binding != TA_RESOLVE_NONE && out->scopes[out->bindings[binding].scope].function != walk->function)
        out->bindings[binding].captured = true;
    ta_note_call(walk, view, index);
}

static bool ta_enter(ta_resolve_walk *walk)
{
    ta_node_view view = ta_view(walk);
    ta_enter_context(walk, &view);
    if (!ta_open(walk, &view)) return false;
    if (ta_identifier_node(view.symbol)) ta_visit_identifier(walk, &view);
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
    return !ta_erased_symbol(ta_symbol(walk->request->syntax, (const tinyparse_tree_cursor *)&walk->storage));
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
 * most), nodes that may open something, and the tree's depth. */
typedef struct { uint32_t names, owners, depth; } ta_resolve_counts;

static ta_resolve_counts ta_count(const ta_syntax *syntax)
{
    ta_resolve_counts counts = {0};
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (ta_identifier_node(symbol)) ++counts.names;
        else if (ta_function_symbol(symbol) || ta_class_symbol(symbol) || symbol == TA_GRAMMAR_program ||
                 symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_for_statement ||
                 symbol == TA_GRAMMAR_switch_body || symbol == TA_GRAMMAR_catch_clause ||
                 symbol == TA_GRAMMAR_class_static_block || symbol == TA_GRAMMAR_field_definition)
            counts.owners += 2; /* A field definition's value opens a function besides its element. */
        if (depth + 1 > counts.depth) counts.depth = depth + 1;
        if (!ta_erased_symbol(symbol) && tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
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

bool ta_resolve(const ta_resolve_request *request, ta_resolved_source *out)
{
    ta_compilation *compilation = request->compilation;
    ta_resolve_counts counts = ta_count(request->syntax);
    *out = (ta_resolved_source){.source = request->source};
    ta_resolve_walk walk = {.request = request, .out = out, .text = compilation->sources[request->source].text,
        .frame_capacity = counts.depth + 1};
    out->scopes = ta_table(compilation, counts.owners, sizeof *out->scopes);
    out->functions = ta_table(compilation, counts.owners, sizeof *out->functions);
    out->classes = ta_table(compilation, counts.owners, sizeof *out->classes);
    out->elements = ta_table(compilation, counts.owners, sizeof *out->elements);
    out->bindings = ta_table(compilation, counts.names, sizeof *out->bindings);
    out->references = ta_table(compilation, counts.names, sizeof *out->references);
    out->calls = ta_table(compilation, counts.names, sizeof *out->calls);
    /* The frames last, above the tables, so they are given back when the walks end. */
    size_t frame_bytes = (size_t)walk.frame_capacity * sizeof *walk.frames + 1;
    walk.frames = ta_table(compilation, walk.frame_capacity, sizeof *walk.frames);
    if (!walk.frames || !out->scopes || !out->functions || !out->classes || !out->elements || !out->bindings ||
        !out->references || !out->calls) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"resolve tables exceed workspace", request->source, 0});
        return false;
    }
    walk.phase = TA_WALK_DECLARE;
    bool good = ta_walk(&walk);
    walk.phase = TA_WALK_RESOLVE;
    good = good && ta_walk(&walk);
    ta_arena_trim(&compilation->arena, (const uint8_t *)walk.frames + frame_bytes, frame_bytes);
    return good;
}

uint32_t ta_resolve_find(ta_resolve_table table, uint32_t start)
{
    const uint8_t *bytes = table.entries;
    size_t size = table.size;
    uint32_t count = table.count, low = 0, high = count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        uint32_t at;
        ta_copy(&at, bytes + (size_t)mid * size, sizeof at);
        if (at < start) low = mid + 1;
        else high = mid;
    }
    if (low == count) return TA_RESOLVE_NONE;
    uint32_t at;
    ta_copy(&at, bytes + (size_t)low * size, sizeof at);
    return at == start ? low : TA_RESOLVE_NONE;
}
