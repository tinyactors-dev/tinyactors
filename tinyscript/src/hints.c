/* Type hints and signatures read from the syntax tree: TypeScript annotations give a function's
 * parameters and result their representations; a function's node gives its parameters, their forms,
 * its body and its end. */
#include "compiler-internal.h"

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

/* A named type: a declared name, Record or a shape utility is dynamic; a collection its kind. */
static uint8_t ta_named_type(ta_type_reading *reading, const ta_syntax_node *head, const ta_syntax_node *arguments)
{
    static const struct { const char *name; uint8_t kind; } collections[] = {
        {"Array", TA_ARRAY}, {"ReadonlyArray", TA_ARRAY}, {"Set", TA_SET}, {"WeakRef", TA_WEAK_REF},
        {"WeakMap", TA_WEAK_MAP}, {"WeakSet", TA_WEAK_SET}, {"Map", TA_MAP},
    };
    ta_bytes name = ta_node_text(reading->tree, head);
    if (ta_type_name_lookup(reading->tree->facts, name, ta_node_start(head)) || ta_equal(name, ta_text("Record")) ||
        ta_shape_utility(name) || (arguments == NULL && ta_equal(name, ta_text("Function")))) return TA_DYNAMIC;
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
    if (arguments && dimensions == 1 && !element_refused && element == TA_STRING) {
        *arguments = true;
        return TA_VOID;
    }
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
        uint8_t type_of = ta_type_member(reading, &primary, members == 0 ? arguments : NULL);
        if (members != 0 && arguments != NULL && *arguments) {
            --reading->depth;
            reading->refused = true; /* main's string[] in a union or an intersection */
            return TA_DYNAMIC;
        }
        if (intersection) {
            for (bool again = true; again; again = ta_node_next(&next)) {
                ta_syntax_node extra = next;
                if (ta_unwrap_readonly(&extra)) (void)ta_type_member(reading, &extra, NULL);
            }
            if (arguments != NULL && *arguments) {
                --reading->depth;
                reading->refused = true;
                return TA_DYNAMIC;
            }
            type_of = TA_DYNAMIC;
        }
        result = members++ == 0 ? type_of : result == type_of ? result : TA_DYNAMIC;
    }
    --reading->depth;
    return result ? result : TA_DYNAMIC;
}

uint8_t ta_annotation(ta_compilation *compilation, const ta_annotation_request *request)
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
    bool main; /* main's single string[] parameter is its arguments. */
    bool plain_arguments; /* main(args) with no annotation. */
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
    if (index >= TA_SOURCE_PARAMETERS) return ta_error(&place, "too many parameters");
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
        if (!forms) return ta_error(&place, "parameter forms exceed workspace");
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
    if (!formal.has_annotation && reading->fallback == TA_NUMBER) function->inferred_parameters |= 1u << index;
    uint8_t type = reading->fallback;
    if (formal.has_annotation)
        type = ta_annotation(compilation, &(ta_annotation_request){request->tree, &formal.annotation,
            reading->main && index == 0 ? &arguments : NULL});
    if (arguments) {
        ta_syntax_node next = *parameter;
        if (index != 0 || (ta_node_next(&next) && ta_node_symbol(&next) != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS))
            return ta_error(&place, "only main takes a single string[] parameter");
        function->arguments_main = true;
        return true;
    }
    if (formal.has_annotation && type == TA_VOID) return ta_error(&place, "void is not a parameter type");
    if (formal.has_initializer) {
        if (formal.rest) return ta_early_error(&place, "a rest parameter has no initializer");
        ta_parameter_form *forms = ta_parameter_forms(compilation, function);
        if (!forms) return ta_error(&place, "parameter forms exceed workspace");
        forms[index].initializer = ta_node_start(&formal.initializer) + 1;
    }
    if (formal.optional || formal.rest || formal.pattern || formal.has_initializer) {
        /* Such a parameter reads undefined, an array or any value: it is dynamic. */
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
        if (reading->function->arguments_main) break;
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
    ta_parameter_reading reading = {request, function, TA_NUMBER, ta_equal(function->name, ta_text("main")), false};
    if (!ta_read_parameters(&reading, node)) return false;
    if (function->parameter_count == 1 && function->exported && reading.main && reading.plain_arguments) {
        function->arguments_main = true;
        function->parameter_count = 0;
    }
    ta_syntax_node result = *node;
    function->result_type = ta_node_field(&result, TA_GRAMMAR_FIELD_return_type) ?
        ta_annotation(compilation, &(ta_annotation_request){request->tree, &result, NULL}) : 0;
    function->infer_result = function->result_type == 0 && !function->generator;
    if (!ta_function_body(node, &body)) return ta_error(&place, "expected function body");
    function->body = ta_node_start(&body);
    function->end = ta_node_end(node);
    /* An arrow's expression body is the value it returns. */
    bool returns = (arrow && ta_node_symbol(&body) != TA_GRAMMAR_statement_block) || ta_returns_value(&body);
    if (function->result_type == 0)
        function->result_type = !returns ? TA_VOID : function->generator ? TA_DYNAMIC : TA_NUMBER;
    return true;
}

bool ta_closure_signature(const ta_signature_request *request, ta_lexical *fn)
{
    const ta_syntax_node *node = request->node;
    ta_parameter_reading reading = {request, &fn->source, TA_DYNAMIC, false, false};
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
