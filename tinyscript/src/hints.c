/* Type hints and signatures read from the syntax tree: TypeScript annotations give a function's
 * parameters and result their representations; a function's node gives its parameters, their forms,
 * its body and its end. */
#include "compiler-internal.h"
#include "hints.h"

/* An annotation being read: the tree, recursion depth and whether an unreadable part was met. */
enum { TA_TYPE_READING_DEPTH = 16 };

typedef struct {
    const ta_source_tree *tree;
    uint8_t depth;
    bool refused;
} ta_type_reading;

static uint8_t ta_read_type(ta_type_reading *reading, const ta_syntax_node *type, bool *arguments);

static bool ta_type_word(const ta_type_reading *reading, const ta_syntax_node *node, const char *word)
{
    return ta_equal(ta_node_text(reading->tree, node), ta_text(word));
}

static bool ta_shape_utility(ta_bytes name)
{
    return ta_equal(name, ta_text("Partial")) || ta_equal(name, ta_text("Required")) || ta_equal(name, ta_text("Readonly"));
}

/* A generic collection's kind once its type arguments are read: any valid element/entry types of the
 * expected arity give the collection's own runtime representation (element types are erased). */
static uint8_t ta_generic_collection(ta_type_reading *reading, const ta_syntax_node *arguments, uint8_t kind)
{
    unsigned wanted = kind == TA_MAP || kind == TA_WEAK_MAP ? 2u : 1u, count = 0;
    ta_syntax_node argument = *arguments;
    for (bool more = ta_node_first(&argument); more; more = ta_node_next(&argument)) {
        ta_grammar_symbol symbol = ta_node_symbol(&argument);
        if (symbol == TA_GRAMMAR_TOKEN_LESS || symbol == TA_GRAMMAR_TOKEN_GREATER || symbol == TA_GRAMMAR_TOKEN_COMMA) continue;
        if (symbol != TA_GRAMMAR_type || ++count > wanted) {
            reading->refused = true;
            return TA_DYNAMIC;
        }
    }
    if (count != wanted) {
        reading->refused = true;
        return TA_DYNAMIC;
    }
    return kind;
}

/* Looks up a unique top-level non-generic `type Name = Value;` declaration and returns its value node. */
static bool ta_top_type_alias(const ta_source_tree *tree, ta_bytes name, ta_syntax_node *out)
{
    ta_syntax_node root = {.syntax = tree->syntax};
    tinyparse_tree_cursor_reset((tinyparse_tree_cursor *)&root.storage, tree->syntax->tree);
    if (!ta_node_first(&root)) return false;
    uint32_t matches = 0;
    ta_syntax_node found = root;
    do {
        ta_syntax_node statement = root;
        if (ta_node_symbol(&statement) == TA_GRAMMAR_export_statement && !ta_node_first(&statement)) continue;
        if (ta_node_symbol(&statement) == TA_GRAMMAR_declaration && !ta_node_first(&statement)) continue;
        ta_grammar_symbol symbol = ta_node_symbol(&statement);
        if (symbol != TA_GRAMMAR_type_alias_declaration && symbol != TA_GRAMMAR_interface_declaration &&
            symbol != TA_GRAMMAR_class_declaration)
            continue;
        ta_syntax_node decl_name = statement;
        if (!ta_node_field(&decl_name, TA_GRAMMAR_FIELD_name)) continue;
        if (!ta_equal(ta_node_text(tree, &decl_name), name)) continue;
        if (symbol != TA_GRAMMAR_type_alias_declaration) return false;
        ta_syntax_node params = statement;
        if (ta_node_field(&params, TA_GRAMMAR_FIELD_type_parameters)) return false;
        found = statement;
        if (++matches > 1) return false;
    } while (ta_node_next(&root));
    if (matches != 1) return false;
    return ta_node_field(&found, TA_GRAMMAR_FIELD_value) && (*out = found, true);
}

/* A named type: a declared name (resolving non-generic top-level type aliases), Record or a shape
 * utility is dynamic; a collection its kind. */
static uint8_t ta_named_type(ta_type_reading *reading, const ta_syntax_node *head, const ta_syntax_node *arguments)
{
    static const struct { const char *name; uint8_t kind; } collections[] = {
        {"Array", TA_ARRAY}, {"ReadonlyArray", TA_ARRAY}, {"Set", TA_SET}, {"WeakRef", TA_WEAK_REF},
        {"WeakMap", TA_WEAK_MAP}, {"WeakSet", TA_WEAK_SET}, {"Map", TA_MAP},
    };
    ta_bytes name = ta_node_text(reading->tree, head);
    const ta_ts_declaration *declared = ta_type_name_lookup(reading->tree->facts, name, ta_node_start(head));
    if (arguments == NULL && (declared == NULL || declared->scope_end == 0)) {
        ta_syntax_node alias_value;
        if (ta_top_type_alias(reading->tree, name, &alias_value)) {
            bool saved = reading->refused;
            uint8_t kind = ta_read_type(reading, &alias_value, NULL);
            if (reading->refused && !saved) {
                reading->refused = false;
                return TA_DYNAMIC;
            }
            return kind;
        }
    }
    if (declared != NULL || ta_equal(name, ta_text("Record")) || ta_shape_utility(name) ||
        (arguments == NULL && ta_equal(name, ta_text("Function"))))
        return TA_DYNAMIC;
    /* An enum's name: its members' representation, when they share one (d-typescript-enums). */
    uint8_t enumeration = arguments == NULL ? ta_enum_annotation(reading->tree->facts, name, ta_node_start(head)) : 0;
    if (enumeration != 0) return enumeration;
    for (size_t at = 0; at < sizeof collections / sizeof collections[0]; ++at) {
        if (!ta_equal(name, ta_text(collections[at].name))) continue;
        return arguments == NULL ? collections[at].kind : ta_generic_collection(reading, arguments, collections[at].kind);
    }
    reading->refused = true;
    return TA_DYNAMIC;
}

/* A primary type's head: a predefined or literal type, a named or generic type, an object type,
 * a tuple type, or a parenthesized type. */
static uint8_t ta_type_head(ta_type_reading *reading, const ta_syntax_node *primary)
{
    static const struct { const char *name; uint8_t kind; } words[] = {
        {"unknown", TA_DYNAMIC}, {"any", TA_DYNAMIC}, {"object", TA_DYNAMIC}, {"undefined", TA_VOID}, {"void", TA_VOID},
        {"number", TA_NUMBER}, {"bigint", TA_BIGINT}, {"boolean", TA_BOOLEAN}, {"null", TA_NULL}, {"symbol", TA_SYMBOL},
        {"string", TA_STRING},
    };
    ta_syntax_node head = *primary;
    if (!ta_node_first(&head) || ta_node_symbol(&head) != TA_GRAMMAR_primary_type_head || !ta_node_first(&head)) {
        reading->refused = true;
        return TA_DYNAMIC;
    }
    ta_grammar_symbol symbol = ta_node_symbol(&head);
    if (symbol == TA_GRAMMAR_object_type) return TA_DYNAMIC;
    if (symbol == TA_GRAMMAR_tuple_type) return TA_ARRAY;
    if (symbol == TA_GRAMMAR_parenthesized_type) {
        ta_syntax_node inner = head;
        for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
            if (ta_node_symbol(&inner) == TA_GRAMMAR_type) return ta_read_type(reading, &inner, NULL);
        reading->refused = true;
        return TA_DYNAMIC;
    }
    if (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_literal_type) {
        for (size_t at = 0; at < sizeof words / sizeof words[0]; ++at)
            if (ta_type_word(reading, &head, words[at].name)) return words[at].kind;
    }
    /* std.typescript reads bigint (and undefined) as a type name: the predefined type, unless a
     * declaration of the source names it. */
    if (symbol == TA_GRAMMAR_type_identifier &&
        !ta_type_name_lookup(reading->tree->facts, ta_node_text(reading->tree, &head), ta_node_start(&head)))
        for (size_t at = 0; at < sizeof words / sizeof words[0]; ++at)
            if (ta_type_word(reading, &head, words[at].name)) return words[at].kind;
    if (symbol == TA_GRAMMAR_type_identifier) return ta_named_type(reading, &head, NULL);
    if (symbol == TA_GRAMMAR_generic_type) {
        ta_syntax_node name = head, arguments = head;
        if (ta_node_field(&name, TA_GRAMMAR_FIELD_name) && ta_node_field(&arguments, TA_GRAMMAR_FIELD_type_arguments))
            return ta_named_type(reading, &name, &arguments);
    }
    reading->refused = true;
    return TA_DYNAMIC;
}

/* A primary type and its array suffixes: T, T[], T[][]. An indexed access T[K] has a type between
 * brackets and is not an array. */
static uint8_t ta_type_member(ta_type_reading *reading, const ta_syntax_node *primary, bool *arguments)
{
    bool saved_refused = reading->refused;
    uint8_t element = ta_type_head(reading, primary);
    bool element_refused = reading->refused && !saved_refused;
    uint32_t dimensions = 0;
    bool bad_suffix = false;
    ta_syntax_node suffix = *primary;
    if (ta_node_first(&suffix)) {
        while (ta_node_next(&suffix)) {
            ta_grammar_symbol symbol = ta_node_symbol(&suffix);
            if (symbol == TA_GRAMMAR_TOKEN_LEFT_BRACKET) ++dimensions;
            else if (symbol != TA_GRAMMAR_TOKEN_RIGHT_BRACKET) bad_suffix = true;
        }
    }
    if (bad_suffix) {
        reading->refused = true;
        return TA_DYNAMIC;
    }
    if (!dimensions) return element;
    /* Any T[] / T[][] is an Array at runtime even when T is an interface, alias or forward name. */
    if (!saved_refused) reading->refused = false;
    if (arguments && dimensions == 1 && !element_refused && element == TA_STRING) *arguments = true;
    return TA_ARRAY;
}

/* Unwraps a readonly type operator (`readonly T[]`, `readonly [A, B]`) to its primary_type operand. */
static bool ta_unwrap_readonly(ta_syntax_node *node)
{
    if (ta_node_symbol(node) != TA_GRAMMAR_readonly_type) return ta_node_symbol(node) == TA_GRAMMAR_primary_type;
    ta_syntax_node child = *node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        if (ta_node_symbol(&child) == TA_GRAMMAR_primary_type) {
            *node = child;
            return true;
        }
    }
    return false;
}

/* A type: a union of intersections of primary types. An intersection, or a union of two
 * representations, is dynamic. */
static uint8_t ta_read_type(ta_type_reading *reading, const ta_syntax_node *type, bool *arguments)
{
    if (reading->depth >= TA_TYPE_READING_DEPTH) {
        reading->refused = true;
        return TA_DYNAMIC;
    }
    ++reading->depth;
    ta_syntax_node node = *type;
    while (ta_node_symbol(&node) == TA_GRAMMAR_type || ta_node_symbol(&node) == TA_GRAMMAR_conditional_or_type) {
        ta_syntax_node only = node, after;
        if (!ta_node_first(&only)) break;
        after = only;
        if (ta_node_next(&after)) break;
        node = only;
    }
    if (ta_node_symbol(&node) != TA_GRAMMAR_union_type) {
        --reading->depth;
        reading->refused = true;
        return TA_DYNAMIC;
    }
    uint8_t result = 0;
    unsigned members = 0;
    ta_syntax_node member = node;
    for (bool more = ta_node_first(&member); more; more = ta_node_next(&member)) {
        if (ta_node_symbol(&member) == TA_GRAMMAR_TOKEN_BAR) continue;
        if (ta_node_symbol(&member) != TA_GRAMMAR_intersection_type) {
            --reading->depth;
            reading->refused = true;
            return TA_DYNAMIC;
        }
        ta_syntax_node operand = member;
        if (!ta_node_first(&operand)) {
            --reading->depth;
            reading->refused = true;
            return TA_DYNAMIC;
        }
        if (ta_node_symbol(&operand) == TA_GRAMMAR_TOKEN_AMPERSAND && !ta_node_next(&operand)) {
            --reading->depth;
            reading->refused = true;
            return TA_DYNAMIC;
        }
        ta_syntax_node primary = operand;
        if (!ta_unwrap_readonly(&primary)) {
            --reading->depth;
            reading->refused = true;
            return TA_DYNAMIC;
        }
        ta_syntax_node next = operand;
        bool intersection = ta_node_next(&next);
        uint8_t type_of = ta_type_member(reading, &primary, members == 0 && !intersection ? arguments : NULL);
        if (members != 0 && arguments != NULL) *arguments = false;
        if (intersection) {
            for (bool again = true; again; again = ta_node_next(&next)) {
                ta_syntax_node extra = next;
                if (ta_unwrap_readonly(&extra)) (void)ta_type_member(reading, &extra, NULL);
            }
            if (arguments != NULL) *arguments = false;
            type_of = TA_DYNAMIC;
        }
        result = members++ == 0 ? type_of : result == type_of ? result : TA_DYNAMIC;
    }
    --reading->depth;
    return result ? result : TA_DYNAMIC;
}

static uint8_t ta_annotation(ta_compilation *compilation, const ta_annotation_request *request)
{
    (void)compilation;
    if (request->arguments) *request->arguments = false;
    ta_syntax_node type = *request->annotation;
    if (!ta_node_field(&type, TA_GRAMMAR_FIELD_type)) return TA_DYNAMIC;
    ta_type_reading reading = {request->tree, 0, false};
    uint8_t result = ta_read_type(&reading, &type, request->arguments);
    if (!reading.refused) return result;
    if (request->arguments) *request->arguments = false;
    return TA_DYNAMIC;
}

/* The function's parameter forms, made on first need. */
static ta_parameter_form *ta_parameter_forms(ta_compilation *compilation, ta_function *function)
{
    if (!function->parameter_forms) {
        size_t bytes = TA_SOURCE_PARAMETERS * sizeof *function->parameter_forms;
        function->parameter_forms = ta_allocate(&compilation->arena, bytes, _Alignof(ta_parameter_form));
        if (!function->parameter_forms) return NULL;
        ta_zero(function->parameter_forms, bytes);
    }
    return function->parameter_forms;
}

/* One formal parameter read: its target (a name or a pattern), whether it is optional, its
 * annotation and its initializer. */
typedef struct {
    ta_syntax_node target, annotation, initializer;
    bool rest, optional, has_annotation, has_initializer, pattern;
} ta_formal;

static void ta_read_formal(const ta_source_tree *tree, const ta_syntax_node *parameter, ta_formal *formal)
{
    *formal = (ta_formal){0};
    ta_syntax_node node = *parameter;
    if (ta_node_symbol(&node) == TA_GRAMMAR_formal_parameter) {
        ta_syntax_node rest = node;
        if (ta_node_first(&rest) && (ta_node_symbol(&rest) == TA_GRAMMAR_rest_parameter || ta_node_symbol(&rest) == TA_GRAMMAR_rest_pattern)) {
            node = rest;
            formal->rest = true;
        }
    }
    if (ta_node_symbol(&node) == TA_GRAMMAR_identifier) {
        formal->target = node;
        return;
    }
    ta_syntax_node child = node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        ta_grammar_field field = ta_field(child.syntax, (const tinyparse_tree_cursor *)&child.storage);
        /* The initializer first: it may be a name itself, (a = b). */
        if (field == TA_GRAMMAR_FIELD_value) {
            formal->initializer = child;
            formal->has_initializer = true;
        } else if (symbol == TA_GRAMMAR_binding_target || symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_object_pattern ||
            symbol == TA_GRAMMAR_array_pattern) {
            if (formal->target.syntax == NULL) formal->target = child;
        } else if (symbol == TA_GRAMMAR_TOKEN_QUESTION) formal->optional = true;
        else if (symbol == TA_GRAMMAR_type_annotation) {
            formal->annotation = child;
            formal->has_annotation = true;
        }
    }
    (void)tree;
    if (formal->target.syntax != NULL && ta_node_symbol(&formal->target) == TA_GRAMMAR_binding_target) {
        ta_syntax_node inner = formal->target;
        if (ta_node_first(&inner)) formal->target = inner;
    }
    formal->pattern = formal->target.syntax != NULL && ta_node_symbol(&formal->target) != TA_GRAMMAR_identifier;
}

/* The parameters of a function's node (its formal_parameters, or an arrow's one name): each
 * parameter's name or pattern, its type (fallback when unannotated), its initializer. */
typedef struct {
    const ta_signature_request *request;
    ta_function *function;
    uint8_t fallback;
    bool main; /* main's single string[]/args parameter may use arguments_main fast paths. */
    bool plain_arguments; /* main(args) with no annotation. */
    bool first_string_array; /* Parameter 0 is annotated as string[] or readonly string[]. */
    bool first_optional; /* Parameter 0 has ?. */
} ta_parameter_reading;

/* Whether a formal parameter carries a TypeScript parameter property's modifier: public, private,
 * protected, readonly or override. */
static bool ta_parameter_property(const ta_syntax_node *parameter)
{
    if (ta_node_symbol(parameter) != TA_GRAMMAR_formal_parameter) return false;
    ta_syntax_node child = *parameter;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_accessibility_modifier || symbol == TA_GRAMMAR_kw_readonly || symbol == TA_GRAMMAR_kw_override)
            return true;
    }
    return false;
}

/* Whether a formal parameter is one of a class's constructor (not a static method's, a getter's or
 * an object literal's method named constructor). */
static bool ta_in_constructor(const ta_source_tree *tree, const ta_syntax_node *parameter)
{
    ta_syntax_node method = *parameter;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&method.storage;
    if (!tinyparse_tree_cursor_goto_parent(cursor) || ta_node_symbol(&method) != TA_GRAMMAR_formal_parameters ||
        !tinyparse_tree_cursor_goto_parent(cursor) || ta_node_symbol(&method) != TA_GRAMMAR_method_definition) return false;
    ta_syntax_node owner = method;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&owner.storage) || ta_node_symbol(&owner) != TA_GRAMMAR_class_body)
        return false;
    ta_syntax_node child = method;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        if (ta_node_symbol(&child) == TA_GRAMMAR_kw_static) return false;
        if (ta_node_symbol(&child) != TA_GRAMMAR_method_head) continue;
        ta_syntax_node key = child;
        if (!ta_node_first(&key) || ta_node_symbol(&key) != TA_GRAMMAR_property_key) return false;
        ta_bytes text = ta_node_text(tree, &key);
        return ta_equal(text, ta_text("constructor")) || ta_equal(text, ta_text("\"constructor\"")) ||
            ta_equal(text, ta_text("'constructor'"));
    }
    return false;
}

static bool ta_read_parameter(ta_parameter_reading *reading, const ta_syntax_node *parameter)
{
    const ta_signature_request *request = reading->request;
    ta_function *function = reading->function;
    ta_compilation *compilation = request->compilation;
    uint32_t index = function->parameter_count;
    ta_place place = ta_tree_place(compilation, request->tree, ta_node_start(parameter));
    /* A hard limit of the calling convention (TA_SOURCE_PARAMETERS lanes), which more room does not lift. */
    if (index >= TA_SOURCE_PARAMETERS) return ta_limit(&place, "a function takes at most 27 parameters");
    if (function->rest_parameter) return ta_early_error(&place, "a rest parameter must be last");
    if (ta_parameter_property(parameter)) {
        ta_syntax_node rest = *parameter;
        for (bool more = ta_node_first(&rest); more; more = ta_node_next(&rest))
            if (ta_node_symbol(&rest) == TA_GRAMMAR_rest_parameter)
                return ta_early_error(&place, "A parameter property cannot be declared using a rest parameter");
    }
    ta_formal formal;
    ta_read_formal(request->tree, parameter, &formal);
    if (formal.target.syntax == NULL) return ta_error(&place, "unsupported parameter");
    /* A TypeScript parameter property (constructor(public total: number)) is a name of a class's
     * constructor (lower-tree-class.c assigns it); tsc refuses the other forms. */
    if (ta_parameter_property(parameter)) {
        if (!ta_in_constructor(request->tree, parameter))
            return ta_early_error(&place, "A parameter property is only allowed in a constructor implementation");
        if (formal.pattern) return ta_early_error(&place, "A parameter property may not be declared using a binding pattern");
    }
    if (formal.rest) function->rest_parameter = (uint8_t)(index + 1);
    if (formal.pattern) {
        ta_parameter_form *forms = ta_parameter_forms(compilation, function);
        if (!forms) return ta_limit(&place, "parameter forms exceed workspace");
        forms[index].pattern = ta_node_start(&formal.target) + 1;
        function->parameters[index] = (ta_bytes){0};
    } else {
        function->parameters[index] = ta_node_text(request->tree, &formal.target);
        place.offset = ta_node_start(&formal.target);
        if (ta_reserved_binding(function->parameters[index])) return ta_early_error(&place, "reserved word in binding");
        /* An async function's parameters reserve await in a script too (15.8.1). */
        if (function->async && ta_equal(function->parameters[index], ta_text("await")))
            return ta_early_error(&place, "await is reserved in async functions and class static blocks");
    }
    for (uint32_t previous = 0; previous < index && function->parameters[index].length; ++previous)
        if (ta_equal(function->parameters[previous], function->parameters[index])) return ta_early_error(&place, "duplicate parameter");
    bool arguments = false;
    if (reading->main && index == 0 && !formal.has_annotation && ta_equal(function->parameters[index], ta_text("args")))
        reading->plain_arguments = true;
    if (index == 0 && formal.optional) reading->first_optional = true;
    if (!formal.has_annotation && reading->fallback == TA_NUMBER) function->inferred_parameters |= 1u << index;
    uint8_t type = reading->fallback;
    if (formal.has_annotation)
        type = ta_annotation(compilation, &(ta_annotation_request){request->tree, &formal.annotation,
            reading->main && index == 0 ? &arguments : NULL});
    if (index == 0 && arguments) reading->first_string_array = true;
    if (formal.has_initializer) {
        if (formal.rest) return ta_early_error(&place, "a rest parameter has no initializer");
        ta_parameter_form *forms = ta_parameter_forms(compilation, function);
        if (!forms) return ta_limit(&place, "parameter forms exceed workspace");
        forms[index].initializer = ta_node_start(&formal.initializer) + 1;
    }
    if (formal.optional || formal.rest || formal.pattern || formal.has_initializer || type == TA_VOID) {
        /* Such a parameter reads undefined, an array or any value: it is dynamic. One typed void
         * holds what its caller passes, undefined as TypeScript has it. */
        type = TA_DYNAMIC;
        function->inferred_parameters &= ~(1u << index);
    }
    function->parameter_types[index] = type;
    ++function->parameter_count;
    return true;
}

bool ta_this_parameter(const ta_syntax_node *parameter)
{
    ta_syntax_node pattern = *parameter;
    return ta_node_symbol(parameter) == TA_GRAMMAR_formal_parameter && ta_node_field(&pattern, TA_GRAMMAR_FIELD_pattern) &&
        ta_node_symbol(&pattern) == TA_GRAMMAR_kw_this;
}

static bool ta_read_parameters(ta_parameter_reading *reading, const ta_syntax_node *node)
{
    ta_syntax_node parameters = *node;
    if (!ta_node_field(&parameters, TA_GRAMMAR_FIELD_parameters)) return true;
    if (ta_node_symbol(&parameters) == TA_GRAMMAR_identifier) return ta_read_parameter(reading, &parameters);
    ta_syntax_node parameter = parameters;
    bool first = true;
    for (bool more = ta_node_first(&parameter); more; more = ta_node_next(&parameter)) {
        ta_grammar_symbol symbol = ta_node_symbol(&parameter);
        if (symbol != TA_GRAMMAR_formal_parameter && symbol != TA_GRAMMAR_rest_parameter) continue;
        /* TypeScript's this parameter (f(this: Node, x)) types the receiver: erased, as an annotation is.
         * Only a function's first may be one, and never an arrow's (tsc's TS2680, TS2730). */
        if (ta_this_parameter(&parameter)) {
            ta_place place = ta_tree_place(reading->request->compilation, reading->request->tree, ta_node_start(&parameter));
            if (!first) return ta_early_error(&place, "A 'this' parameter must be the first parameter");
            if (ta_node_symbol(node) == TA_GRAMMAR_arrow_function) return ta_early_error(&place, "An arrow function cannot have a 'this' parameter");
            first = false;
            continue;
        }
        first = false;
        if (!ta_read_parameter(reading, &parameter)) return false;
    }
    return reading->request->compilation->status == TA_TINYSCRIPT_OK;
}

/* The body of a function's node: a statement block, or a concise arrow body. */
static bool ta_function_body(const ta_syntax_node *node, ta_syntax_node *body)
{
    *body = *node;
    if (ta_node_field(body, TA_GRAMMAR_FIELD_body))
        return ta_node_symbol(body) != TA_GRAMMAR_arrow_body || ta_node_field(body, TA_GRAMMAR_FIELD_body);
    /* An arrow's body is an arrow_body child with no field of its own. */
    for (bool more = ta_node_first(body); more; more = ta_node_next(body))
        if (ta_node_symbol(body) == TA_GRAMMAR_arrow_body) return ta_node_field(body, TA_GRAMMAR_FIELD_body);
    return false;
}

/* Whether a return with a value appears in the body (nested functions' included, as the token
 * scan read them). */
static bool ta_returns_value(const ta_syntax_node *body)
{
    ta_syntax_node at = *body;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at.storage;
    uint32_t depth = 0;
    for (;;) {
        if (ta_node_symbol(&at) == TA_GRAMMAR_return_statement) {
            ta_syntax_node value = at;
            if (ta_node_first(&value) && ta_node_next(&value) && ta_node_symbol(&value) != TA_GRAMMAR_semi) return true;
        }
        if (tinyparse_tree_cursor_goto_first_child(cursor)) { ++depth; continue; }
        for (;;) {
            if (depth == 0) return false;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
    }
}

static bool ta_node_parent(ta_syntax_node *node)
{
    return tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&node->storage);
}

static bool ta_arguments_tail_dot(const ta_source_tree *tree, const ta_syntax_node *tail, const char *method)
{
    if (ta_node_symbol(tail) != TA_GRAMMAR_call_tail) return false;
    ta_syntax_node part = *tail;
    if (!ta_node_first(&part) || ta_node_symbol(&part) != TA_GRAMMAR_TOKEN_DOT) return false;
    if (!ta_node_next(&part) || ta_node_symbol(&part) != TA_GRAMMAR_identifier_name || !ta_equal(ta_node_text(tree, &part), ta_text(method)))
        return false;
    return !ta_node_next(&part);
}

static bool ta_arguments_sole_arg(const ta_syntax_node *tail, ta_syntax_node *argument)
{
    if (ta_node_symbol(tail) != TA_GRAMMAR_call_tail) return false;
    ta_syntax_node args = *tail;
    if (!ta_node_first(&args) || ta_node_symbol(&args) != TA_GRAMMAR_arguments || ta_node_next(&args)) return false;
    ta_syntax_node part = *tail;
    if (!ta_node_first(&part) || !ta_node_first(&part) || ta_node_symbol(&part) != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS) return false;
    if (!ta_node_next(&part)) return false;
    *argument = part;
    return ta_node_next(&part) && ta_node_symbol(&part) == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS && !ta_node_next(&part);
}

/* Whether identifier is ARG in `console.log(ARG.join("sep"))` as an expression statement. */
static bool ta_arguments_log_use(const ta_signature_request *request, const ta_resolved_source *resolved, const ta_syntax_node *identifier)
{
    const ta_source_tree *tree = request->tree;
    if (ta_field(tree->syntax, (const tinyparse_tree_cursor *)&identifier->storage) != TA_GRAMMAR_FIELD_head) return false;
    ta_syntax_node inner = *identifier, tail1 = *identifier, tail2, sep;
    if (!ta_node_parent(&inner) || ta_node_symbol(&inner) != TA_GRAMMAR_member_or_call) return false;
    if (!ta_node_next(&tail1) || !ta_arguments_tail_dot(tree, &tail1, "join")) return false;
    tail2 = tail1;
    if (!ta_node_next(&tail2) || !ta_arguments_sole_arg(&tail2, &sep) || ta_node_symbol(&sep) != TA_GRAMMAR_string) return false;
    if (ta_node_next(&tail2)) return false;
    ta_syntax_node outer_args = inner, outer_tail2, outer, statement;
    if (!ta_node_parent(&outer_args) || ta_node_symbol(&outer_args) != TA_GRAMMAR_arguments) return false;
    outer_tail2 = outer_args;
    if (!ta_node_parent(&outer_tail2) || ta_node_symbol(&outer_tail2) != TA_GRAMMAR_call_tail) return false;
    outer = outer_tail2;
    if (!ta_node_parent(&outer) || ta_node_symbol(&outer) != TA_GRAMMAR_member_or_call) return false;
    statement = outer;
    if (!ta_node_parent(&statement) || ta_node_symbol(&statement) != TA_GRAMMAR_expression_statement) return false;
    ta_syntax_node head = outer;
    if (!ta_node_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_symbol(&head) != TA_GRAMMAR_identifier ||
        !ta_equal(ta_node_text(tree, &head), ta_text("console"))) return false;
    uint32_t console_ref = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count, sizeof *resolved->references},
        ta_node_start(&head));
    if (console_ref != TA_RESOLVE_NONE && resolved->references[console_ref].start == ta_node_start(&head) &&
        resolved->references[console_ref].binding != TA_RESOLVE_NONE) return false;
    ta_syntax_node outer_tail1 = head, check_tail2, sole;
    if (!ta_node_next(&outer_tail1) || !ta_arguments_tail_dot(tree, &outer_tail1, "log")) return false;
    check_tail2 = outer_tail1;
    if (!ta_node_next(&check_tail2) || !ta_arguments_sole_arg(&check_tail2, &sole) ||
        ta_node_start(&sole) != ta_node_start(&inner)) return false;
    return !ta_node_next(&check_tail2);
}

/* Whether identifier is ARG in `/re/.test(ARG[0])` where /re/ compiles to a DFA. */
static bool ta_arguments_regex_use(const ta_signature_request *request, const ta_syntax_node *identifier)
{
    const ta_source_tree *tree = request->tree;
    if (ta_field(tree->syntax, (const tinyparse_tree_cursor *)&identifier->storage) != TA_GRAMMAR_FIELD_head) return false;
    ta_syntax_node inner = *identifier, tail = *identifier, part;
    if (!ta_node_parent(&inner) || ta_node_symbol(&inner) != TA_GRAMMAR_member_or_call) return false;
    if (!ta_node_next(&tail) || ta_node_symbol(&tail) != TA_GRAMMAR_call_tail) return false;
    part = tail;
    if (ta_node_next(&tail)) return false;
    if (!ta_node_first(&part) || ta_node_symbol(&part) != TA_GRAMMAR_TOKEN_LEFT_BRACKET ||
        !ta_node_next(&part) || ta_node_symbol(&part) != TA_GRAMMAR_number || !ta_equal(ta_node_text(tree, &part), ta_text("0")) ||
        !ta_node_next(&part) || ta_node_symbol(&part) != TA_GRAMMAR_TOKEN_RIGHT_BRACKET || ta_node_next(&part))
        return false;
    ta_syntax_node outer_args = inner, outer_tail2, outer;
    if (!ta_node_parent(&outer_args) || ta_node_symbol(&outer_args) != TA_GRAMMAR_arguments) return false;
    outer_tail2 = outer_args;
    if (!ta_node_parent(&outer_tail2) || ta_node_symbol(&outer_tail2) != TA_GRAMMAR_call_tail) return false;
    outer = outer_tail2;
    if (!ta_node_parent(&outer) || ta_node_symbol(&outer) != TA_GRAMMAR_member_or_call) return false;
    ta_syntax_node head = outer;
    if (!ta_node_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_symbol(&head) != TA_GRAMMAR_regex) return false;
    ta_syntax_node outer_tail1 = head, check_tail2, sole;
    if (!ta_node_next(&outer_tail1) || !ta_arguments_tail_dot(tree, &outer_tail1, "test")) return false;
    check_tail2 = outer_tail1;
    if (!ta_node_next(&check_tail2) || !ta_arguments_sole_arg(&check_tail2, &sole) ||
        ta_node_start(&sole) != ta_node_start(&inner) || ta_node_next(&check_tail2))
        return false;
    return ta_regex_dfa_fits(&request->compilation->arena, ta_node_text(tree, &head));
}

/* Whether every use of main's parameter[0] in its body is one of the two arguments_main fast paths
 * (`console.log(ARG.join("sep"))` or `/re/.test(ARG[0])` with a DFA regex), with at least one use. */
static bool ta_arguments_main_fast(const ta_signature_request *request, const ta_function *function, const ta_syntax_node *body)
{
    if (!request->tree->facts || !request->tree->facts->tree_facts) return false;
    const ta_resolved_source *resolved = ta_tree_resolved(request->tree->facts->tree_facts);
    if (!resolved) return false;
    for (uint32_t i = 0; i < resolved->binding_count; ++i) {
        const ta_resolved_binding *named = &resolved->bindings[i];
        if (named->kind == TA_BIND_FUNCTION && named->assigned && resolved->scopes[named->scope].kind == TA_SCOPE_MODULE &&
            ta_equal(named->name, function->name))
            return false;
    }
    uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count, sizeof *resolved->functions},
        function->text_start);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].start != function->text_start) return false;
    uint32_t scope = resolved->functions[own].scope, param_binding = TA_RESOLVE_NONE;
    for (uint32_t b = resolved->scopes[scope].first_binding; b != TA_RESOLVE_NONE; b = resolved->bindings[b].next) {
        const ta_resolved_binding *entry = &resolved->bindings[b];
        if (!ta_equal(entry->name, function->parameters[0])) continue;
        if (entry->kind != TA_BIND_PARAMETER || param_binding != TA_RESOLVE_NONE || entry->captured || entry->assigned) return false;
        param_binding = b;
    }
    if (param_binding == TA_RESOLVE_NONE) return false;
    uint32_t uses = 0;
    for (uint32_t r = 0; r < resolved->reference_count; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->binding != param_binding) continue;
        if (reference->function != own) return false;
        ta_syntax_node identifier;
        if (!ta_node_at(request->tree->syntax, (ta_node_sought){reference->start, TA_GRAMMAR_identifier, body}, &identifier))
            return false;
        if (!ta_arguments_log_use(request, resolved, &identifier) && !ta_arguments_regex_use(request, &identifier))
            return false;
        ++uses;
    }
    return uses > 0;
}

bool ta_signature(const ta_signature_request *request, ta_function *function)
{
    ta_compilation *compilation = request->compilation;
    const ta_syntax_node *node = request->node;
    ta_syntax_node name = *node, body;
    ta_place place = ta_tree_place(compilation, request->tree, ta_node_start(node));
    /* An arrow or an anonymous function expression has no name of its own: the caller gives it the
     * one it gets where it is bound. */
    bool arrow = ta_node_symbol(node) == TA_GRAMMAR_arrow_function;
    bool named = ta_node_field(&name, TA_GRAMMAR_FIELD_name);
    if (!arrow && !(ta_node_symbol(node) == TA_GRAMMAR_function_expression && !named)) {
        if (!named) return ta_error(&place, "expected identifier");
        function->name = ta_node_text(request->tree, &name);
        place.offset = ta_node_start(&name);
        if (ta_reserved_binding(function->name)) return ta_early_error(&place, "reserved word in binding");
    }
    ta_parameter_reading reading = {request, function, TA_NUMBER, ta_equal(function->name, ta_text("main")), false, false, false};
    if (!ta_read_parameters(&reading, node)) return false;
    ta_syntax_node result = *node;
    function->result_type = ta_node_field(&result, TA_GRAMMAR_FIELD_return_type) ?
        ta_annotation(compilation, &(ta_annotation_request){request->tree, &result, NULL}) : 0;
    function->infer_result = function->result_type == 0 && !function->generator;
    if (!ta_function_body(node, &body)) return ta_error(&place, "expected function body");
    function->body = ta_node_start(&body);
    function->end = ta_node_end(node);
    /* An exported top-level main(args) of the entry module uses the zero-allocation arguments_main
     * fast paths only when every use of its parameter matches them; otherwise it keeps its real
     * parameter and receives a JS string[] array from the host. */
    bool entry_main = function->exported && !function->rebound && !function->async && !function->generator &&
        request->tree->source == compilation->request->entry_source && reading.main &&
        function->parameter_count == 1 && !function->rest_parameter && !reading.first_optional &&
        (function->parameter_forms == NULL || (function->parameter_forms[0].pattern == 0 && function->parameter_forms[0].initializer == 0));
    if (entry_main && (reading.first_string_array || reading.plain_arguments) &&
        ta_arguments_main_fast(request, function, &body)) {
        function->arguments_main = true;
        function->parameter_count = 0;
        function->inferred_parameters = 0;
    } else if (entry_main && reading.plain_arguments) {
        function->parameter_types[0] = TA_DYNAMIC;
        function->inferred_parameters &= ~1u;
    }
    /* An arrow's expression body is the value it returns. */
    bool returns = (arrow && ta_node_symbol(&body) != TA_GRAMMAR_statement_block) || ta_returns_value(&body);
    if (function->result_type == 0)
        function->result_type = !returns ? TA_VOID : function->generator ? TA_DYNAMIC : TA_NUMBER;
    return true;
}

bool ta_closure_signature(const ta_signature_request *request, ta_lexical *fn)
{
    const ta_syntax_node *node = request->node;
    ta_parameter_reading reading = {.request = request, .function = &fn->source, .fallback = TA_DYNAMIC};
    if (!ta_read_parameters(&reading, node)) return false;
    ta_syntax_node body;
    ta_place place = ta_tree_place(request->compilation, request->tree, ta_node_start(node));
    if (!ta_function_body(node, &body)) return ta_error(&place, "expected function body");
    fn->expression = ta_node_symbol(&body) != TA_GRAMMAR_statement_block;
    if (!fn->arrow && fn->expression) return ta_error(&place, "expected function body");
    fn->source.body = ta_node_start(&body);
    fn->source.end = ta_node_end(node);
    fn->source.source = request->tree->source;
    fn->source.result_type = TA_DYNAMIC;
    fn->after = ta_node_end(node);
    return true;
}

/* Shape propagation across call, local, array-index, for-of, and assertion boundaries. */
enum {
    TA_HINT_MAX_DEPTH = 12,
    TA_HINT_SHAPE_STEPS = 64,
    TA_HINT_UNION_DEPTH = 2,
    TA_HINT_NONE = 0,
    TA_HINT_NODE = 1,
    TA_HINT_HOST = 2,
};

typedef struct {
    ta_syntax_node node;
    const ta_tinyscript_record_layout *host;
    uint8_t kind;
    uint8_t peeled; /* Array dimensions already peeled from a primary_type's [] suffixes. */
} ta_hint_shape;

typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    ta_bytes text;
    uint8_t depth;
} ta_hint_context;

typedef struct {
    ta_bytes wanted;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t count;
    uint32_t ordinal;
    ta_syntax_node value;
    bool has_value;
    bool want_method;
    uint8_t union_depth;
} ta_hint_search;

typedef struct {
    ta_syntax_node nodes[TA_LITERAL_FIELDS];
    uint32_t depth;
} ta_hint_stack;

typedef struct {
    const ta_hint_context *context;
    ta_hint_search *search;
    ta_hint_stack *stack;
} ta_hint_listing;

static ta_bytes ta_hint_text(const ta_hint_context *context, const ta_syntax_node *node)
{
    uint32_t start = ta_node_start(node), end = ta_node_end(node);
    return (ta_bytes){context->text.data + start, end - start};
}

static bool ta_hint_cursor_first(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_trivia_symbol(ta_symbol(syntax, cursor)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    return true;
}

static bool ta_hint_cursor_next(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    while (tinyparse_tree_cursor_goto_next_sibling(cursor))
        if (!ta_trivia_symbol(ta_symbol(syntax, cursor))) return true;
    return false;
}

static bool ta_hint_only_child(ta_syntax_node *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node->storage;
    if (!ta_hint_cursor_first(node->syntax, cursor)) return false;
    tinyparse_tree_cursor_storage after = node->storage;
    return !ta_hint_cursor_next(node->syntax, (tinyparse_tree_cursor *)&after);
}

static bool ta_hint_cursor_field(ta_syntax_node *node, ta_grammar_field field)
{
    ta_syntax_node child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        if (ta_field(child.syntax, cursor) == field) {
            *node = child;
            return true;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return false;
}

static bool ta_hint_shape_key(const ta_hint_context *context, const ta_syntax_node *node, ta_bytes *name)
{
    ta_syntax_node child = *node;
    ta_grammar_symbol symbol = ta_node_symbol(&child);
    if (symbol == TA_GRAMMAR_property_key) {
        if (!ta_hint_only_child(&child)) return false;
        symbol = ta_node_symbol(&child);
    }
    ta_bytes text = ta_hint_text(context, &child);
    if (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_identifier_name) {
        *name = text;
        return text.length != 0;
    }
    if (symbol == TA_GRAMMAR_string && text.length >= 2) {
        ta_bytes inner = {text.data + 1, text.length - 2};
        for (size_t offset = 0; offset < inner.length; ++offset)
            if (inner.data[offset] == '\\') return false;
        if (inner.length != 0 && inner.data[0] >= '0' && inner.data[0] <= '9') {
            bool all_digits = true;
            for (size_t offset = 0; offset < inner.length; ++offset)
                if (inner.data[offset] < '0' || inner.data[offset] > '9') all_digits = false;
            if (all_digits) return false;
        }
        *name = inner;
        return true;
    }
    return false;
}

static bool ta_hint_push(ta_hint_stack *stack, const ta_syntax_node *node)
{
    if (stack->depth >= TA_LITERAL_FIELDS) return false;
    stack->nodes[stack->depth++] = *node;
    return true;
}

static bool ta_hint_push_children(const ta_hint_listing *listing, const ta_syntax_node *parent, ta_grammar_symbol want)
{
    ta_syntax_node items[TA_LITERAL_FIELDS];
    uint32_t count = 0;
    ta_syntax_node child = *parent;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
    if (!ta_hint_cursor_first(child.syntax, cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (want == TA_GRAMMAR_NO_SYMBOL ? symbol == TA_GRAMMAR_primary_type || symbol == TA_GRAMMAR_readonly_type
                                         : symbol == want) {
            if (count >= TA_LITERAL_FIELDS) return false;
            items[count++] = child;
        }
    } while (ta_hint_cursor_next(child.syntax, cursor));
    while (count != 0)
        if (!ta_hint_push(listing->stack, &items[--count])) return false;
    return true;
}

static uint32_t ta_hint_type_arguments(const ta_syntax_node *generic, ta_syntax_node arguments[2])
{
    ta_syntax_node node = *generic;
    if (!ta_hint_cursor_field(&node, TA_GRAMMAR_FIELD_type_arguments)) return 0;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    uint32_t count = 0;
    if (!ta_hint_cursor_first(node.syntax, cursor)) return 0;
    do {
        if (ta_node_symbol(&node) != TA_GRAMMAR_type) continue;
        if (count == 2) return 3;
        arguments[count++] = node;
    } while (ta_hint_cursor_next(node.syntax, cursor));
    return count;
}

static void ta_hint_field_found(ta_hint_search *search, ta_bytes name, const ta_syntax_node *value)
{
    uint32_t ordinal = search->count;
    for (uint32_t index = 0; index < search->count; ++index) {
        if (ta_resolve_same_name(search->names[index], name)) {
            ordinal = index;
            break;
        }
    }
    if (ordinal == search->count) {
        if (search->count >= TA_LITERAL_FIELDS) return;
        search->names[search->count++] = name;
    }
    if (ta_resolve_same_name(name, search->wanted)) {
        search->ordinal = ordinal;
        search->has_value = value != NULL;
        if (value != NULL) search->value = *value;
    }
}

static bool ta_hint_find_type_decl(const ta_hint_context *context, ta_bytes name, ta_syntax_node *out)
{
    ta_syntax_node root = {.syntax = context->syntax};
    tinyparse_tree_cursor_reset((tinyparse_tree_cursor *)&root.storage, context->syntax->tree);
    if (!ta_hint_cursor_first(root.syntax, (tinyparse_tree_cursor *)&root.storage)) return false;
    uint32_t matches = 0;
    ta_syntax_node found = root;
    do {
        ta_syntax_node statement = root;
        if (ta_node_symbol(&statement) == TA_GRAMMAR_export_statement) {
            if (!ta_node_first(&statement)) continue;
        }
        ta_grammar_symbol symbol = ta_node_symbol(&statement);
        if (symbol == TA_GRAMMAR_declaration && !ta_node_first(&statement)) continue;
        symbol = ta_node_symbol(&statement);
        if (symbol != TA_GRAMMAR_interface_declaration && symbol != TA_GRAMMAR_type_alias_declaration &&
            symbol != TA_GRAMMAR_class_declaration)
            continue;
        ta_syntax_node decl_name = statement;
        if (!ta_hint_cursor_field(&decl_name, TA_GRAMMAR_FIELD_name)) continue;
        if (!ta_resolve_same_name(ta_hint_text(context, &decl_name), name)) continue;
        if (symbol == TA_GRAMMAR_class_declaration) return false;
        found = statement;
        if (++matches > 1) return false;
    } while (ta_hint_cursor_next(root.syntax, (tinyparse_tree_cursor *)&root.storage));
    if (matches != 1) return false;
    *out = found;
    return true;
}

static bool ta_hint_type_param_constraint(const ta_hint_context *context, const ta_syntax_node *at, ta_syntax_node *out)
{
    ta_bytes wanted = ta_hint_text(context, at);
    ta_syntax_node walk = *at;
    while (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&walk.storage)) {
        ta_syntax_node params = walk;
        if (!ta_hint_cursor_field(&params, TA_GRAMMAR_FIELD_type_parameters)) continue;
        if (!ta_node_first(&params)) continue;
        do {
            if (ta_node_symbol(&params) != TA_GRAMMAR_type_parameter) continue;
            ta_syntax_node param_name = params, constraint = params;
            if (!ta_hint_cursor_field(&param_name, TA_GRAMMAR_FIELD_name)) continue;
            if (!ta_resolve_same_name(ta_hint_text(context, &param_name), wanted)) continue;
            if (!ta_hint_cursor_field(&constraint, TA_GRAMMAR_FIELD_constraint)) return false;
            *out = constraint;
            return true;
        } while (ta_node_next(&params));
    }
    return false;
}

static bool ta_hint_push_type_name(const ta_hint_listing *listing, const ta_syntax_node *name_node)
{
    ta_bytes name = ta_hint_text(listing->context, name_node);
    ta_syntax_node decl = *name_node;
    if (!ta_hint_find_type_decl(listing->context, name, &decl)) {
        ta_syntax_node constraint = *name_node;
        return ta_hint_type_param_constraint(listing->context, name_node, &constraint) &&
               ta_hint_push(listing->stack, &constraint);
    }
    if (ta_node_symbol(&decl) == TA_GRAMMAR_type_alias_declaration) {
        ta_syntax_node value = decl;
        return ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value) && ta_hint_push(listing->stack, &value);
    }
    ta_syntax_node body = decl;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body) || !ta_hint_push(listing->stack, &body)) return false;
    ta_syntax_node child = decl;
    if (!ta_hint_cursor_first(child.syntax, (tinyparse_tree_cursor *)&child.storage)) return true;
    do {
        if (ta_node_symbol(&child) == TA_GRAMMAR_extends_type_clause)
            return ta_hint_push_children(listing, &child, TA_GRAMMAR_extends_type);
    } while (ta_hint_cursor_next(child.syntax, (tinyparse_tree_cursor *)&child.storage));
    return true;
}

static bool ta_hint_record_fields(const ta_hint_listing *listing, ta_syntax_node arguments[2])
{
    ta_syntax_node keys = arguments[0];
    if (!ta_hint_only_child(&keys) || ta_node_symbol(&keys) != TA_GRAMMAR_conditional_or_type ||
        !ta_hint_only_child(&keys) || ta_node_symbol(&keys) != TA_GRAMMAR_union_type)
        return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&keys.storage;
    if (!ta_hint_cursor_first(keys.syntax, cursor)) return false;
    do {
        if (ta_node_symbol(&keys) != TA_GRAMMAR_intersection_type) continue;
        ta_syntax_node key = keys;
        ta_bytes name;
        if (!ta_hint_only_child(&key) || ta_node_symbol(&key) != TA_GRAMMAR_primary_type ||
            !ta_hint_only_child(&key) || ta_node_symbol(&key) != TA_GRAMMAR_primary_type_head ||
            !ta_hint_only_child(&key) || ta_node_symbol(&key) != TA_GRAMMAR_literal_type ||
            !ta_hint_only_child(&key) || ta_node_symbol(&key) != TA_GRAMMAR_string ||
            !ta_hint_shape_key(listing->context, &key, &name))
            return false;
        ta_hint_field_found(listing->search, name, &arguments[1]);
    } while (ta_hint_cursor_next(keys.syntax, cursor));
    return true;
}

static bool ta_hint_object_fields(const ta_hint_listing *listing, const ta_syntax_node *object)
{
    ta_syntax_node item = *object;
    tinyparse_tree_cursor *item_cursor = (tinyparse_tree_cursor *)&item.storage;
    if (!ta_hint_cursor_first(item.syntax, item_cursor)) return true;
    do {
        ta_grammar_symbol member = ta_node_symbol(&item);
        if (member != TA_GRAMMAR_object_type_member && member != TA_GRAMMAR_object_member) continue;
        ta_syntax_node entry = item;
        if (!ta_hint_only_child(&entry)) return false;
        ta_grammar_symbol symbol = ta_node_symbol(&entry);
        ta_bytes name;
        if (symbol == TA_GRAMMAR_method_signature) {
            if (!listing->search->want_method) continue;
            ta_syntax_node key = entry;
            if (!ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_name) ||
                !ta_hint_shape_key(listing->context, &key, &name) ||
                !ta_resolve_same_name(name, listing->search->wanted))
                continue;
            ta_syntax_node child = entry;
            if (ta_hint_cursor_first(child.syntax, (tinyparse_tree_cursor *)&child.storage)) {
                do {
                    if (ta_node_symbol(&child) != TA_GRAMMAR_call_signature) continue;
                    ta_syntax_node ret = child;
                    if (ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_return_type) &&
                        ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_type)) {
                        listing->search->ordinal = 0;
                        listing->search->value = ret;
                        listing->search->has_value = true;
                        return false;
                    }
                } while (ta_hint_cursor_next(child.syntax, (tinyparse_tree_cursor *)&child.storage));
            }
            continue;
        }
        if (symbol == TA_GRAMMAR_index_signature ||
            (member == TA_GRAMMAR_object_type_member && symbol != TA_GRAMMAR_property_signature))
            continue;
        ta_syntax_node value = entry;
        bool has_value = false;
        if (member == TA_GRAMMAR_object_member &&
            ta_field(entry.syntax, (const tinyparse_tree_cursor *)&entry.storage) == TA_GRAMMAR_FIELD_shorthand) {
            if (!ta_hint_shape_key(listing->context, &entry, &name)) return false;
        } else if (symbol == TA_GRAMMAR_property_signature || symbol == TA_GRAMMAR_pair) {
            ta_syntax_node key = entry;
            if (!ta_hint_cursor_field(&key, symbol == TA_GRAMMAR_pair ? TA_GRAMMAR_FIELD_key : TA_GRAMMAR_FIELD_name) ||
                !ta_hint_shape_key(listing->context, &key, &name))
                return false;
            if (symbol == TA_GRAMMAR_pair && ta_equal(name, ta_text("__proto__"))) return false;
            if (symbol == TA_GRAMMAR_pair) {
                has_value = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value);
            } else {
                has_value = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type) &&
                            ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type);
            }
        } else {
            return false;
        }
        ta_hint_field_found(listing->search, name, has_value ? &value : NULL);
    } while (ta_hint_cursor_next(item.syntax, item_cursor));
    return true;
}

static void ta_hint_search_node(const ta_hint_context *context, const ta_syntax_node *node, ta_hint_search *search);

static bool ta_hint_is_nullish_type(const ta_hint_context *context, const ta_syntax_node *node)
{
    ta_syntax_node inner = *node;
    for (uint32_t step = 0; step < 8; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(&inner);
        if (symbol == TA_GRAMMAR_kw_null || symbol == TA_GRAMMAR_kw_undefined || symbol == TA_GRAMMAR_kw_void)
            return true;
        if (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_type_identifier) {
            ta_bytes text = ta_hint_text(context, &inner);
            return ta_equal(text, ta_text("null")) || ta_equal(text, ta_text("undefined")) || ta_equal(text, ta_text("void"));
        }
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type || symbol == TA_GRAMMAR_union_type ||
            symbol == TA_GRAMMAR_intersection_type || symbol == TA_GRAMMAR_primary_type ||
            symbol == TA_GRAMMAR_primary_type_head || symbol == TA_GRAMMAR_literal_type) {
            if (!ta_hint_only_child(&inner)) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) { found = true; break; }
            if (!found) return false;
            continue;
        }
        return false;
    }
    return false;
}

static bool ta_hint_union_fields(const ta_hint_listing *listing, const ta_syntax_node *union_type)
{
    ta_hint_search *search = listing->search;
    if (search->count != 0 || search->union_depth + 1 >= TA_HINT_UNION_DEPTH) return false;
    ta_syntax_node member = *union_type;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&member.storage;
    if (!ta_hint_cursor_first(member.syntax, cursor)) return false;
    uint32_t ordinal = TA_RESOLVE_NONE, non_nullish = 0;
    ta_syntax_node value = member;
    bool has_value = false, alike = true;
    do {
        if (ta_node_symbol(&member) != TA_GRAMMAR_intersection_type) continue;
        if (ta_hint_is_nullish_type(listing->context, &member)) continue;
        ta_hint_search asked = {
            .wanted = search->wanted,
            .ordinal = TA_RESOLVE_NONE,
            .want_method = search->want_method,
            .union_depth = (uint8_t)(search->union_depth + 1),
        };
        ta_hint_search_node(listing->context, &member, &asked);
        if (non_nullish++ == 0) {
            ordinal = asked.ordinal;
            value = asked.value;
            has_value = asked.has_value;
        } else if (asked.ordinal != ordinal) {
            alike = false;
        } else if (has_value) {
            has_value = false; /* Different arms may carry different nested shapes; stay conservative. */
        }
    } while (ta_hint_cursor_next(member.syntax, cursor));
    if (alike && non_nullish != 0 && ordinal != TA_RESOLVE_NONE) {
        search->ordinal = ordinal;
        search->has_value = has_value;
        if (has_value) search->value = value;
    }
    return false;
}

static bool ta_hint_shape_step(const ta_hint_listing *listing, const ta_syntax_node *node)
{
    ta_syntax_node inner = *node;
    switch (ta_node_symbol(node)) {
        case TA_GRAMMAR_union_type:
            if (!ta_hint_only_child(&inner)) return ta_hint_union_fields(listing, node);
            return ta_hint_push(listing->stack, &inner);
        case TA_GRAMMAR_type: case TA_GRAMMAR_conditional_or_type:
        case TA_GRAMMAR_primary_type: case TA_GRAMMAR_primary_type_head:
            return ta_hint_only_child(&inner) && ta_hint_push(listing->stack, &inner);
        case TA_GRAMMAR_readonly_type:
            return ta_hint_push_children(listing, node, TA_GRAMMAR_primary_type);
        case TA_GRAMMAR_parenthesized_type:
            return ta_hint_push_children(listing, node, TA_GRAMMAR_type);
        case TA_GRAMMAR_intersection_type:
            return ta_hint_push_children(listing, node, TA_GRAMMAR_NO_SYMBOL);
        case TA_GRAMMAR_object_type: case TA_GRAMMAR_object:
            return ta_hint_object_fields(listing, node);
        case TA_GRAMMAR_type_identifier: case TA_GRAMMAR_extends_type: {
            ta_syntax_node name = *node;
            if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name) &&
                !ta_hint_cursor_first(name.syntax, (tinyparse_tree_cursor *)&name.storage))
                return false;
            return ta_hint_push_type_name(listing, &name);
        }
        case TA_GRAMMAR_generic_type: {
            ta_syntax_node name = *node;
            if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return false;
            ta_bytes text = ta_hint_text(listing->context, &name);
            ta_syntax_node decl = name;
            if (ta_hint_find_type_decl(listing->context, text, &decl)) return ta_hint_push_type_name(listing, &name);
            ta_syntax_node arguments[2];
            uint32_t count = ta_hint_type_arguments(node, arguments);
            if (count == 2 && ta_equal(text, ta_text("Record"))) return ta_hint_record_fields(listing, arguments);
            if (count == 1 && ta_shape_utility(text)) return ta_hint_push(listing->stack, &arguments[0]);
            return false;
        }
        default:
            return false;
    }
}

static void ta_hint_search_node(const ta_hint_context *context, const ta_syntax_node *node, ta_hint_search *search)
{
    ta_hint_stack stack = {.nodes = {*node}, .depth = 1};
    const ta_hint_listing listing = {context, search, &stack};
    for (uint32_t budget = TA_HINT_SHAPE_STEPS; stack.depth != 0 && budget != 0; --budget) {
        ta_syntax_node top = stack.nodes[--stack.depth];
        if (!ta_hint_shape_step(&listing, &top)) return;
    }
}

static void ta_hint_lookup_member(const ta_hint_context *context, const ta_hint_shape *shape, ta_hint_search *search)
{
    if (shape->kind == TA_HINT_HOST && shape->host != NULL) {
        if (search->want_method) return;
        for (uint32_t index = 0; index < shape->host->field_count && index < TA_LITERAL_FIELDS; ++index) {
            ta_bytes field = {shape->host->fields[index].data, shape->host->fields[index].length};
            if (ta_resolve_same_name(field, search->wanted)) {
                search->ordinal = index;
                return;
            }
        }
        return;
    }
    if (shape->kind == TA_HINT_NODE && shape->peeled == 0) ta_hint_search_node(context, &shape->node, search);
}

static ta_hint_shape ta_hint_expression(ta_hint_context *context, const ta_syntax_node *node);
static ta_hint_shape ta_hint_chain(ta_hint_context *context, const ta_syntax_node *chain, uint32_t stop_start);

static bool ta_hint_unwrap_paren(ta_syntax_node *node)
{
    while (ta_node_symbol(node) == TA_GRAMMAR_parenthesized_expression ||
           ta_node_symbol(node) == TA_GRAMMAR_expression_sequence) {
        if (ta_node_symbol(node) == TA_GRAMMAR_expression_sequence) {
            if (!ta_hint_only_child(node)) return false;
            continue;
        }
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node->storage;
        if (!ta_hint_cursor_first(node->syntax, cursor)) return false;
        while (ta_node_symbol(node) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!ta_hint_cursor_next(node->syntax, cursor)) return false;
    }
    return true;
}

static bool ta_hint_parse_index(const ta_hint_context *context, const ta_syntax_node *node, uint32_t *out)
{
    ta_syntax_node inner = *node;
    if (!ta_hint_unwrap_paren(&inner)) return false;
    if (ta_node_symbol(&inner) != TA_GRAMMAR_number) return false;
    ta_bytes text = ta_hint_text(context, &inner);
    if (text.length == 0 || text.length > 6) return false;
    uint32_t value = 0;
    for (size_t offset = 0; offset < text.length; ++offset) {
        if (text.data[offset] < '0' || text.data[offset] > '9') return false;
        value = value * 10u + (uint32_t)(text.data[offset] - '0');
    }
    *out = value;
    return true;
}

static ta_hint_shape ta_hint_index_signature(const ta_hint_context *context, const ta_syntax_node *object_type)
{
    ta_syntax_node item = *object_type;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&item.storage;
    if (!ta_hint_cursor_first(item.syntax, cursor)) return (ta_hint_shape){0};
    do {
        if (ta_node_symbol(&item) != TA_GRAMMAR_object_type_member) continue;
        ta_syntax_node entry = item;
        if (!ta_hint_only_child(&entry) || ta_node_symbol(&entry) != TA_GRAMMAR_index_signature) continue;
        ta_syntax_node type = entry;
        if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) continue;
        if (ta_node_symbol(&type) == TA_GRAMMAR_type_annotation && !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
            continue;
        if (ta_node_symbol(&type) == TA_GRAMMAR_type) return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
    } while (ta_hint_cursor_next(item.syntax, cursor));
    (void)context;
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_tuple_element(ta_hint_context *context, const ta_syntax_node *tuple,
                                           const ta_syntax_node *index_node)
{
    uint32_t wanted = 0;
    if (index_node == NULL || !ta_hint_parse_index(context, index_node, &wanted)) return (ta_hint_shape){0};
    ta_syntax_node child = *tuple;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
    uint32_t position = 0;
    if (!ta_hint_cursor_first(child.syntax, cursor)) return (ta_hint_shape){0};
    do {
        if (ta_node_symbol(&child) != TA_GRAMMAR_tuple_member) continue;
        if (position++ != wanted) continue;
        ta_syntax_node type = child;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) {
            if (ta_node_symbol(&type) == TA_GRAMMAR_type_annotation &&
                !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
                return (ta_hint_shape){0};
            return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
        }
        if (ta_node_first(&type)) {
            if (ta_node_symbol(&type) == TA_GRAMMAR_optional_type && !ta_node_first(&type)) return (ta_hint_shape){0};
            if (ta_node_symbol(&type) == TA_GRAMMAR_type) return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
        }
        return (ta_hint_shape){0};
    } while (ta_hint_cursor_next(child.syntax, cursor));
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_element_type(ta_hint_context *context, const ta_hint_shape *shape,
                                          const ta_syntax_node *index_node)
{
    if (shape->kind != TA_HINT_NODE || context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_syntax_node node = shape->node;
    uint8_t peeled = shape->peeled;
    for (uint32_t step = 0; step < 16; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_primary_type_head) {
            if (!ta_hint_only_child(&node)) return (ta_hint_shape){0};
            continue;
        }
        if (symbol == TA_GRAMMAR_union_type) {
            ta_syntax_node sole = node;
            if (ta_hint_only_child(&sole)) {
                node = sole;
                continue;
            }
            /* Unwrap T[] | undefined | null -> T[]. */
            ta_syntax_node member = node, kept = node;
            uint32_t count = 0;
            if (!ta_hint_cursor_first(member.syntax, (tinyparse_tree_cursor *)&member.storage)) return (ta_hint_shape){0};
            do {
                if (ta_node_symbol(&member) != TA_GRAMMAR_intersection_type) continue;
                if (ta_hint_is_nullish_type(context, &member)) continue;
                kept = member;
                ++count;
            } while (ta_hint_cursor_next(member.syntax, (tinyparse_tree_cursor *)&member.storage));
            if (count != 1) return (ta_hint_shape){0};
            node = kept;
            continue;
        }
        if (symbol == TA_GRAMMAR_intersection_type) {
            if (!ta_hint_only_child(&node)) return (ta_hint_shape){0};
            continue;
        }
        if (symbol == TA_GRAMMAR_readonly_type) {
            if (!ta_unwrap_readonly(&node)) return (ta_hint_shape){0};
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node inner = node;
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner)) {
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) {
                    node = inner;
                    found = true;
                    break;
                }
            }
            if (!found) return (ta_hint_shape){0};
            continue;
        }
        if (symbol == TA_GRAMMAR_primary_type) {
            ta_syntax_node child = node, head = node;
            bool has_head = false;
            uint32_t dimensions = 0;
            tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
            if (!ta_hint_cursor_first(child.syntax, cursor)) return (ta_hint_shape){0};
            do {
                ta_grammar_symbol child_symbol = ta_node_symbol(&child);
                if (child_symbol == TA_GRAMMAR_primary_type_head) {
                    head = child;
                    has_head = true;
                } else if (child_symbol == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
                    if (!ta_hint_cursor_next(child.syntax, cursor) ||
                        ta_node_symbol(&child) != TA_GRAMMAR_TOKEN_RIGHT_BRACKET)
                        return (ta_hint_shape){0};
                    ++dimensions;
                }
            } while (ta_hint_cursor_next(child.syntax, cursor));
            if (!has_head) return (ta_hint_shape){0};
            if (dimensions > peeled) {
                if (dimensions - peeled > 1)
                    return (ta_hint_shape){.node = node, .kind = TA_HINT_NODE, .peeled = (uint8_t)(peeled + 1)};
                return (ta_hint_shape){.node = head, .kind = TA_HINT_NODE};
            }
            node = head;
            peeled = 0;
            continue;
        }
        if (symbol == TA_GRAMMAR_generic_type) {
            ta_syntax_node name = node;
            if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return (ta_hint_shape){0};
            ta_bytes text = ta_hint_text(context, &name);
            ta_syntax_node arguments[2];
            uint32_t count = ta_hint_type_arguments(&node, arguments);
            if (count == 1 && (ta_equal(text, ta_text("Array")) || ta_equal(text, ta_text("ReadonlyArray")) ||
                               ta_equal(text, ta_text("Set"))))
                return (ta_hint_shape){.node = arguments[0], .kind = TA_HINT_NODE};
            if (count == 2 && ta_equal(text, ta_text("Record")))
                return (ta_hint_shape){.node = arguments[1], .kind = TA_HINT_NODE};
            if (count == 1 && ta_shape_utility(text)) {
                node = arguments[0];
                continue;
            }
            return (ta_hint_shape){0};
        }
        if (symbol == TA_GRAMMAR_tuple_type) return ta_hint_tuple_element(context, &node, index_node);
        if (symbol == TA_GRAMMAR_object_type) return ta_hint_index_signature(context, &node);
        if (symbol == TA_GRAMMAR_type_identifier) {
            ta_syntax_node decl = node;
            if (ta_hint_find_type_decl(context, ta_hint_text(context, &node), &decl)) {
                if (ta_node_symbol(&decl) == TA_GRAMMAR_type_alias_declaration &&
                    ta_hint_cursor_field(&decl, TA_GRAMMAR_FIELD_value)) {
                    node = decl;
                    continue;
                }
                if (ta_node_symbol(&decl) == TA_GRAMMAR_interface_declaration &&
                    ta_hint_cursor_field(&decl, TA_GRAMMAR_FIELD_body))
                    return ta_hint_index_signature(context, &decl);
            }
            ta_syntax_node constraint = node;
            if (ta_hint_type_param_constraint(context, &node, &constraint)) {
                node = constraint;
                continue;
            }
            return (ta_hint_shape){0};
        }
        if (symbol == TA_GRAMMAR_array) {
            ta_syntax_node elem = node;
            tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&elem.storage;
            if (!ta_hint_cursor_first(elem.syntax, cursor)) return (ta_hint_shape){0};
            do {
                if (ta_node_symbol(&elem) != TA_GRAMMAR_array_element) continue;
                ta_syntax_node value = elem;
                if (!ta_node_first(&value) || ta_node_symbol(&value) == TA_GRAMMAR_spread_element) return (ta_hint_shape){0};
                ++context->depth;
                ta_hint_shape result = ta_hint_expression(context, &value);
                --context->depth;
                return result;
            } while (ta_hint_cursor_next(elem.syntax, cursor));
            return (ta_hint_shape){0};
        }
        return (ta_hint_shape){0};
    }
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_function_return(ta_hint_context *context, const ta_syntax_node *func)
{
    if (context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(func);
    ta_syntax_node ret = *func;
    if (symbol == TA_GRAMMAR_function_type) {
        if (ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_return_type) && ta_node_symbol(&ret) == TA_GRAMMAR_type)
            return (ta_hint_shape){.node = ret, .kind = TA_HINT_NODE};
        return (ta_hint_shape){0};
    }
    if (ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_return_type)) {
        if (ta_node_symbol(&ret) == TA_GRAMMAR_return_type_annotation &&
            ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_type) && ta_node_symbol(&ret) == TA_GRAMMAR_type)
            return (ta_hint_shape){.node = ret, .kind = TA_HINT_NODE};
    }
    ta_syntax_node body = *func;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body)) return (ta_hint_shape){0};
    if (ta_node_symbol(&body) == TA_GRAMMAR_arrow_body) {
        if (!ta_node_first(&body)) return (ta_hint_shape){0};
        if (ta_node_symbol(&body) != TA_GRAMMAR_statement_block) {
            ++context->depth;
            ta_hint_shape result = ta_hint_expression(context, &body);
            --context->depth;
            return result;
        }
    }
    if (ta_node_symbol(&body) == TA_GRAMMAR_statement_block) {
        ta_syntax_node stmt = body, found = body;
        uint32_t returns = 0;
        if (ta_node_first(&stmt)) {
            do {
                if (ta_node_symbol(&stmt) != TA_GRAMMAR_return_statement) continue;
                ta_syntax_node expr = stmt;
                if (!ta_hint_cursor_field(&expr, TA_GRAMMAR_FIELD_value)) return (ta_hint_shape){0};
                found = expr;
                if (++returns > 1) return (ta_hint_shape){0};
            } while (ta_node_next(&stmt));
        }
        if (returns == 1) {
            ++context->depth;
            ta_hint_shape result = ta_hint_expression(context, &found);
            --context->depth;
            return result;
        }
    }
    return (ta_hint_shape){0};
}

static bool ta_hint_binding_node(const ta_hint_context *context, uint32_t binding, ta_syntax_node *out)
{
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    return ta_node_at(context->syntax, (ta_node_sought){entry->start, TA_GRAMMAR_identifier, NULL}, out);
}

static ta_hint_shape ta_hint_resolved_shape(const ta_hint_context *context, uint32_t index)
{
    if (index == 0 || index > context->resolved->shape_count) return (ta_hint_shape){0};
    const ta_resolved_shape *entry = &context->resolved->shapes[index - 1];
    if (entry->kind == TA_SHAPE_CONSTRUCTOR) return (ta_hint_shape){0};
    if (entry->kind == TA_SHAPE_HOST) return (ta_hint_shape){.host = entry->host, .kind = TA_HINT_HOST};
    ta_syntax_node node;
    if (!ta_node_at(context->syntax, (ta_node_sought){entry->start, (ta_grammar_symbol)entry->symbol, NULL}, &node))
        return (ta_hint_shape){0};
    return (ta_hint_shape){.node = node, .kind = TA_HINT_NODE};
}

static ta_hint_shape ta_hint_binding_shape(ta_hint_context *context, uint32_t binding)
{
    if (binding >= context->resolved->binding_count || context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    if (entry->shape != 0) {
        ta_hint_shape resolved = ta_hint_resolved_shape(context, entry->shape);
        if (resolved.kind != TA_HINT_NONE) return resolved;
    }
    if (entry->kind == TA_BIND_CLASS) return (ta_hint_shape){0};
    ta_syntax_node ident;
    if (!ta_hint_binding_node(context, binding, &ident)) return (ta_hint_shape){0};
    ta_syntax_node parent = ident;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(&parent);
    if (symbol == TA_GRAMMAR_binding_target) {
        if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return (ta_hint_shape){0};
        symbol = ta_node_symbol(&parent);
    }
    if (symbol == TA_GRAMMAR_formal_parameter) {
        ta_syntax_node type = parent;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
            return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
        return (ta_hint_shape){0};
    }
    if (symbol == TA_GRAMMAR_variable_declarator) {
        ta_syntax_node type = parent;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
            return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
        ta_syntax_node value = parent;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) {
            ++context->depth;
            ta_hint_shape result = ta_hint_expression(context, &value);
            --context->depth;
            return result;
        }
        return (ta_hint_shape){0};
    }
    if (symbol == TA_GRAMMAR_for_in_of) {
        ta_syntax_node op = parent, right = parent;
        if (ta_hint_cursor_field(&op, TA_GRAMMAR_FIELD_operator) && ta_node_symbol(&op) == TA_GRAMMAR_kw_of &&
            ta_hint_cursor_field(&right, TA_GRAMMAR_FIELD_right)) {
            ++context->depth;
            ta_hint_shape iterable = ta_hint_expression(context, &right);
            ta_hint_shape elem = ta_hint_element_type(context, &iterable, NULL);
            --context->depth;
            return elem;
        }
    }
    return (ta_hint_shape){0};
}

static uint32_t ta_hint_ref_binding(const ta_hint_context *context, const ta_syntax_node *ident)
{
    uint32_t ref = ta_resolve_find(
        (ta_resolve_table){context->resolved->references, context->resolved->reference_count, sizeof(ta_resolved_reference)},
        ta_node_start(ident));
    if (ref == TA_RESOLVE_NONE) return TA_RESOLVE_NONE;
    return context->resolved->references[ref].binding;
}

static ta_hint_shape ta_hint_callee_return(ta_hint_context *context, const ta_syntax_node *head)
{
    if (ta_node_symbol(head) != TA_GRAMMAR_identifier) {
        ta_hint_shape shape = ta_hint_expression(context, head);
        if (shape.kind == TA_HINT_NODE) return ta_hint_function_return(context, &shape.node);
        return (ta_hint_shape){0};
    }
    uint32_t binding = ta_hint_ref_binding(context, head);
    if (binding == TA_RESOLVE_NONE) return (ta_hint_shape){0};
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    ta_syntax_node ident;
    if (!ta_hint_binding_node(context, binding, &ident)) return (ta_hint_shape){0};
    ta_syntax_node parent = ident;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(&parent);
    if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression)
        return ta_hint_function_return(context, &parent);
    if (symbol == TA_GRAMMAR_variable_declarator) {
        ta_syntax_node value = parent;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) {
            ta_grammar_symbol vsym = ta_node_symbol(&value);
            if (vsym == TA_GRAMMAR_arrow_function || vsym == TA_GRAMMAR_function_expression)
                return ta_hint_function_return(context, &value);
        }
        ta_syntax_node type = parent;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) {
            ta_hint_shape fshape = {.node = type, .kind = TA_HINT_NODE};
            /* Unwrap to function_type if present. */
            ta_syntax_node inner = fshape.node;
            while (ta_node_symbol(&inner) == TA_GRAMMAR_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_conditional_or_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_union_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_intersection_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_primary_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_primary_type_head) {
                if (!ta_hint_only_child(&inner)) break;
            }
            if (ta_node_symbol(&inner) == TA_GRAMMAR_function_type) return ta_hint_function_return(context, &inner);
        }
    }
    if (entry->kind == TA_BIND_PARAMETER) {
        ta_hint_shape pshape = ta_hint_binding_shape(context, binding);
        if (pshape.kind == TA_HINT_NODE) {
            ta_syntax_node inner = pshape.node;
            while (ta_node_symbol(&inner) == TA_GRAMMAR_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_conditional_or_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_union_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_intersection_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_primary_type ||
                   ta_node_symbol(&inner) == TA_GRAMMAR_primary_type_head) {
                if (!ta_hint_only_child(&inner)) break;
            }
            if (ta_node_symbol(&inner) == TA_GRAMMAR_function_type) return ta_hint_function_return(context, &inner);
        }
    }
    return (ta_hint_shape){0};
}

static bool ta_hint_tail_first_part(const ta_syntax_node *tail, ta_syntax_node *part)
{
    *part = *tail;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&part->storage;
    if (!ta_hint_cursor_first(part->syntax, cursor)) return false;
    if (ta_node_symbol(part) == TA_GRAMMAR_TOKEN_QUESTION_DOT && !ta_hint_cursor_next(part->syntax, cursor))
        return false;
    return true;
}

static bool ta_hint_is_call_tail(const ta_syntax_node *tail)
{
    ta_syntax_node part;
    return ta_hint_tail_first_part(tail, &part) && ta_node_symbol(&part) == TA_GRAMMAR_arguments;
}

static ta_hint_shape ta_hint_chain(ta_hint_context *context, const ta_syntax_node *chain, uint32_t stop_start)
{
    if (context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_syntax_node head = *chain;
    if (!ta_hint_cursor_field(&head, TA_GRAMMAR_FIELD_head)) return (ta_hint_shape){0};
    ta_syntax_node tail = *chain;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail.storage;
    if (!ta_hint_cursor_first(tail.syntax, cursor)) return (ta_hint_shape){0};
    while (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail)
        if (!ta_hint_cursor_next(tail.syntax, cursor)) return ta_hint_expression(context, &head);

    /* Skip leading type arguments or non-null assertions before checking if the first real tail is a call. */
    ta_syntax_node first_tail = tail;
    while (ta_node_start(&first_tail) < stop_start) {
        ta_syntax_node part;
        if (!ta_hint_tail_first_part(&first_tail, &part)) break;
        ta_grammar_symbol psym = ta_node_symbol(&part);
        if (psym != TA_GRAMMAR_non_null_bang && psym != TA_GRAMMAR_type_arguments_instantiation) break;
        if (!ta_hint_cursor_next(first_tail.syntax, (tinyparse_tree_cursor *)&first_tail.storage)) break;
        while (ta_node_symbol(&first_tail) != TA_GRAMMAR_call_tail)
            if (!ta_hint_cursor_next(first_tail.syntax, (tinyparse_tree_cursor *)&first_tail.storage)) goto eval_head;
    }

    ta_hint_shape shape = {0};
    if (ta_node_start(&first_tail) < stop_start && ta_hint_is_call_tail(&first_tail)) {
        ++context->depth;
        shape = ta_hint_callee_return(context, &head);
        --context->depth;
        tail = first_tail;
        if (!ta_hint_cursor_next(tail.syntax, cursor)) return shape;
    } else {
eval_head:
        ++context->depth;
        shape = ta_hint_expression(context, &head);
        --context->depth;
    }

    for (; ta_node_start(&tail) < stop_start;) {
        if (ta_node_symbol(&tail) == TA_GRAMMAR_call_tail) {
            if (shape.kind == TA_HINT_NONE) return shape;
            ta_syntax_node part;
            if (!ta_hint_tail_first_part(&tail, &part)) return (ta_hint_shape){0};
            ta_grammar_symbol psym = ta_node_symbol(&part);
            if (psym == TA_GRAMMAR_non_null_bang || psym == TA_GRAMMAR_type_arguments_instantiation) {
                /* Keep shape unchanged. */
            } else if (psym == TA_GRAMMAR_TOKEN_DOT || psym == TA_GRAMMAR_identifier_name) {
                ta_syntax_node prop = tail;
                if (!ta_hint_cursor_field(&prop, TA_GRAMMAR_FIELD_property)) return (ta_hint_shape){0};
                /* Check whether the next non-transparent tail before stop_start is a call (method call). */
                ta_syntax_node look = tail;
                bool is_method = false;
                while (ta_hint_cursor_next(look.syntax, (tinyparse_tree_cursor *)&look.storage)) {
                    if (ta_node_symbol(&look) != TA_GRAMMAR_call_tail) continue;
                    if (ta_node_start(&look) >= stop_start) break;
                    ta_syntax_node lp;
                    if (!ta_hint_tail_first_part(&look, &lp)) break;
                    ta_grammar_symbol lsym = ta_node_symbol(&lp);
                    if (lsym == TA_GRAMMAR_non_null_bang || lsym == TA_GRAMMAR_type_arguments_instantiation) continue;
                    is_method = lsym == TA_GRAMMAR_arguments;
                    break;
                }
                ta_hint_search search = {
                    .wanted = ta_hint_text(context, &prop),
                    .ordinal = TA_RESOLVE_NONE,
                    .want_method = is_method,
                };
                ta_hint_lookup_member(context, &shape, &search);
                if (!search.has_value) return (ta_hint_shape){0};
                if (is_method) {
                    shape = (ta_hint_shape){.node = search.value, .kind = TA_HINT_NODE};
                    tail = look;
                } else if (ta_node_symbol(&search.value) == TA_GRAMMAR_type ||
                           ta_node_symbol(&search.value) == TA_GRAMMAR_object ||
                           ta_node_symbol(&search.value) == TA_GRAMMAR_array) {
                    shape = (ta_hint_shape){.node = search.value, .kind = TA_HINT_NODE};
                } else {
                    ++context->depth;
                    shape = ta_hint_expression(context, &search.value);
                    --context->depth;
                }
            } else if (psym == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
                ta_syntax_node index_node = tail;
                const ta_syntax_node *index_ptr = ta_hint_cursor_field(&index_node, TA_GRAMMAR_FIELD_index)
                    ? &index_node : NULL;
                shape = ta_hint_element_type(context, &shape, index_ptr);
            } else if (psym == TA_GRAMMAR_arguments) {
                if (shape.kind != TA_HINT_NODE) return (ta_hint_shape){0};
                shape = ta_hint_function_return(context, &shape.node);
            } else {
                return (ta_hint_shape){0};
            }
        }
        if (!ta_hint_cursor_next(tail.syntax, cursor)) break;
    }
    return shape;
}

static ta_hint_shape ta_hint_expression(ta_hint_context *context, const ta_syntax_node *node)
{
    if (context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(node);
    if (symbol == TA_GRAMMAR_parenthesized_expression || symbol == TA_GRAMMAR_expression_sequence) {
        ta_syntax_node inner = *node;
        if (!ta_hint_unwrap_paren(&inner)) return (ta_hint_shape){0};
        ++context->depth;
        ta_hint_shape result = ta_hint_expression(context, &inner);
        --context->depth;
        return result;
    }
    if (symbol == TA_GRAMMAR_relational_expression) {
        ta_syntax_node child = *node, last = *node;
        bool has_assertion = false;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
        if (ta_hint_cursor_first(child.syntax, cursor)) {
            do {
                if (ta_node_symbol(&child) == TA_GRAMMAR_assertion_suffix) {
                    last = child;
                    has_assertion = true;
                }
            } while (ta_hint_cursor_next(child.syntax, cursor));
        }
        if (!has_assertion) return (ta_hint_shape){0};
        /* Only `satisfies T` and `as const` carry a shape; unchecked `as T` casts never select a layout. */
        ta_syntax_node first = last;
        bool is_satisfies = ta_hint_cursor_first(first.syntax, (tinyparse_tree_cursor *)&first.storage) &&
                            ta_node_symbol(&first) == TA_GRAMMAR_kw_satisfies;
        ta_syntax_node type = last;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) {
            if (is_satisfies && ta_node_symbol(&type) == TA_GRAMMAR_type)
                return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
            if (!is_satisfies && ta_node_symbol(&type) == TA_GRAMMAR_kw_const) {
                ta_syntax_node left = *node;
                if (ta_hint_cursor_field(&left, TA_GRAMMAR_FIELD_left)) {
                    ++context->depth;
                    ta_hint_shape result = ta_hint_expression(context, &left);
                    --context->depth;
                    return result;
                }
            }
        }
        return (ta_hint_shape){0};
    }
    if (symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_array)
        return (ta_hint_shape){.node = *node, .kind = TA_HINT_NODE};
    if (symbol == TA_GRAMMAR_identifier) {
        uint32_t binding = ta_hint_ref_binding(context, node);
        if (binding == TA_RESOLVE_NONE) return (ta_hint_shape){0};
        return ta_hint_binding_shape(context, binding);
    }
    if (symbol == TA_GRAMMAR_member_or_call) return ta_hint_chain(context, node, UINT32_MAX);
    return (ta_hint_shape){0};
}

static uint8_t ta_hint_primitive_type(const ta_hint_context *context, const ta_syntax_node *node)
{
    ta_syntax_node inner = *node;
    for (uint32_t step = 0; step < 32; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(&inner);
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type || symbol == TA_GRAMMAR_union_type ||
            symbol == TA_GRAMMAR_intersection_type || symbol == TA_GRAMMAR_primary_type ||
            symbol == TA_GRAMMAR_primary_type_head) {
            if (!ta_hint_only_child(&inner)) return 0;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) { found = true; break; }
            if (!found) return 0;
            continue;
        }
        if (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_type_identifier) {
            ta_bytes text = ta_hint_text(context, &inner);
            if (ta_equal(text, ta_text("number"))) return TA_NUMBER;
            if (ta_equal(text, ta_text("boolean"))) return TA_BOOLEAN;
            if (ta_equal(text, ta_text("string"))) return TA_STRING;
            ta_syntax_node decl;
            if (symbol == TA_GRAMMAR_type_identifier && ta_hint_find_type_decl(context, text, &decl) &&
                ta_node_symbol(&decl) == TA_GRAMMAR_type_alias_declaration) {
                ta_syntax_node type_params = decl;
                if (!ta_hint_cursor_field(&type_params, TA_GRAMMAR_FIELD_type_parameters) &&
                    ta_hint_cursor_field(&decl, TA_GRAMMAR_FIELD_value)) {
                    inner = decl;
                    continue;
                }
            }
            return 0;
        }
        return 0;
    }
    return 0;
}

uint8_t ta_hint_declarator_primitive(const ta_hint_node_query *query)
{
    if (query == NULL || query->syntax == NULL || query->resolved == NULL || query->node == NULL) return 0;
    ta_syntax_node type = {query->syntax, *query->node};
    if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) || !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
        return 0;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .text = query->text};
    uint8_t primitive = ta_hint_primitive_type(&context, &type);
    return primitive == TA_NUMBER || primitive == TA_BOOLEAN ? primitive : 0;
}

ta_hint_field ta_hint_member_field(const ta_hint_member_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX, .value_type = 0};
    if (query == NULL || query->resolved == NULL || query->property == NULL) return none;
    ta_syntax_node prop = {query->syntax, *query->property};
    uint32_t property_start = ta_node_start(&prop);
    uint32_t member = ta_resolve_find(
        (ta_resolve_table){query->resolved->members, query->resolved->member_count, sizeof(ta_resolved_member)},
        property_start);
    if (member != TA_RESOLVE_NONE) return (ta_hint_field){.slot = query->resolved->members[member].ordinal, .value_type = 0};
    if (query->chain == NULL || query->tail == NULL) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .text = query->text};
    ta_syntax_node chain = {query->syntax, *query->chain};
    ta_syntax_node tail = {query->syntax, *query->tail};
    ta_hint_shape receiver = ta_hint_chain(&context, &chain, ta_node_start(&tail));
    if (receiver.kind == TA_HINT_NONE) return none;
    ta_hint_search search = {.wanted = ta_hint_text(&context, &prop), .ordinal = TA_RESOLVE_NONE};
    ta_hint_lookup_member(&context, &receiver, &search);
    if (search.ordinal == TA_RESOLVE_NONE || search.ordinal >= TA_LITERAL_FIELDS) return none;
    uint8_t value_type = search.has_value ? ta_hint_primitive_type(&context, &search.value) : 0;
    return (ta_hint_field){.slot = search.ordinal, .value_type = value_type};
}
