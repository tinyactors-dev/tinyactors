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
    ta_bytes deferred; /* The imported type name the annotation's representation waits on. */
} ta_type_reading;

enum { TA_HINT_TYPE_BINDINGS = 8 };
typedef struct {
    const ta_syntax_node *generic; /* The generic type whose arguments bind the parameters. */
    uint32_t parameters_start; /* Start byte of the alias declaration's type_parameters. */
} ta_hint_type_binding;
typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    const ta_source_facts *facts;
    const ta_syntax_node *summary_owner;
    ta_hint_type_binding bindings[TA_HINT_TYPE_BINDINGS];
    ta_bytes text;
    uint8_t binding_count;
    uint8_t depth;
} ta_hint_context;

/* Shape propagation across call, local, array-index, for-of, and assertion boundaries. */
enum {
    TA_HINT_MAX_DEPTH = 12,
    TA_HINT_SHAPE_STEPS = 64,
    TA_HINT_UNION_DEPTH = 4,
    TA_HINT_NONE = 0,
    TA_HINT_NODE = 1,
    TA_HINT_HOST = 2,
    TA_HINT_STATIC = 3, /* A class declaration's constructor: node is the class, its members the static fields. */
    TA_HINT_SUMMARY = 4, /* A linked imported summary, e.g. an array's resolved element. */
};

typedef struct ta_hint_shape {
    ta_syntax_node node;
    const ta_tinyscript_record_layout *host;
    const ta_ts_summary *summary;
    uint8_t kind;
    uint8_t peeled; /* Array dimensions already peeled from a primary_type's [] suffixes. */
    bool prediction_only; /* Source values predict layouts, never downstream scalar contracts. */
    bool optional; /* An optional tuple element may yield undefined. */
    bool keyed; /* An element of a Record or an index signature, which a string key may also name. */
    uint8_t alternate_count;
    ta_syntax_node alternates[TA_HINT_UNION_DEPTH];
} ta_hint_shape;

typedef struct {
    ta_ts_field fields[TA_LITERAL_FIELDS];
    uint32_t count;
} ta_hint_fields;
typedef struct {
    const ta_hint_context *context;
    const ta_syntax_node *node;
    ta_arena *arena;
} ta_hint_summary_source;
typedef struct {
    ta_hint_context *context;
    ta_arena *arena;
    ta_ts_summary *summary;
} ta_hint_summary_target;
static bool ta_hint_summary_build(const ta_hint_summary_source *source, ta_ts_summary *summary, ta_hint_fields *built);
static bool ta_hint_summary_object(const ta_hint_context *context, const ta_syntax_node *object, ta_hint_fields *built);
static bool ta_hint_summary_inner(ta_syntax_node *node);
static bool ta_hint_summary_collection_node(const ta_hint_summary_target *target, ta_syntax_node node, bool *built);
static bool ta_hint_summary_element(const ta_hint_summary_target *target, ta_syntax_node node);
static uint32_t ta_hint_type_arguments(const ta_syntax_node *generic, ta_syntax_node arguments[2]);
static ta_bytes ta_hint_text(const ta_hint_context *context, const ta_syntax_node *node);
static bool ta_hint_cursor_field(ta_syntax_node *node, ta_grammar_field field);
static ta_hint_shape ta_hint_function_return(ta_hint_context *context, const ta_syntax_node *func);

/* A type name's nearest lexical binding: a type parameter or mapped binder shadows outer
 * declarations, and a unique alias, interface/class or enum names what it finds. */
typedef enum {
    TA_HINT_TYPE_NONE = 0,
    TA_HINT_TYPE_SHADOW,
    TA_HINT_TYPE_ALIAS,
    TA_HINT_TYPE_DECLARATION,
    TA_HINT_TYPE_ENUM,
    TA_HINT_TYPE_AMBIGUOUS
} ta_hint_type_kind;

typedef struct {
    ta_hint_type_kind kind;
    ta_syntax_node declaration; /* the binder, alias, interface/class or enum declaration */
    ta_syntax_node scope;       /* the scope that declared it */
} ta_hint_type_name;

static uint8_t ta_read_type(ta_type_reading *reading, const ta_syntax_node *type, bool *arguments);
static ta_hint_type_name ta_hint_lexical_type_name(const ta_hint_context *context, const ta_syntax_node *at);
static uint8_t ta_hint_type_parameter_ordinal(const ta_syntax_node *parameter);

static bool ta_type_word(const ta_type_reading *reading, const ta_syntax_node *node, const char *word)
{
    return ta_equal(ta_node_text(reading->tree, node), ta_text(word));
}

static bool ta_shape_utility(ta_bytes name)
{
    return ta_equal(name, ta_text("Partial")) || ta_equal(name, ta_text("Required")) || ta_equal(name, ta_text("Readonly"));
}

/* The built-in collection names TypeScript's standard library declares, the representation each
 * denotes, and the number of type arguments it takes. */
typedef struct { const char *name; uint8_t kind, arguments; } ta_hint_collection_entry;
static const ta_hint_collection_entry ta_hint_collections[] = {
    {"Array", TA_ARRAY, 1}, {"ReadonlyArray", TA_ARRAY, 1}, {"Set", TA_SET, 1},
    {"WeakRef", TA_WEAK_REF, 1}, {"WeakMap", TA_WEAK_MAP, 2}, {"WeakSet", TA_WEAK_SET, 1}, {"Map", TA_MAP, 2},
};

static const ta_hint_collection_entry *ta_hint_collection_named(ta_bytes name)
{
    for (size_t at = 0; at < sizeof ta_hint_collections / sizeof ta_hint_collections[0]; ++at)
        if (ta_equal(name, ta_text(ta_hint_collections[at].name))) return &ta_hint_collections[at];
    return NULL;
}

/* Whether an import binds this name in the source: the resolved source's module import bindings
 * when resolve has run, else the type-only imports its facts carry. */
static bool ta_hint_imported_name(const ta_hint_context *context, ta_bytes name)
{
    if (context->resolved != NULL) {
        const ta_resolved_source *resolved = context->resolved;
        for (uint32_t index = 0; index < resolved->import_count; ++index) {
            const ta_resolved_binding *binding = &resolved->bindings[resolved->import_bindings[index]];
            if (ta_resolve_same_name(binding->name, name)) return true;
        }
        return false;
    }
    if (context->facts == NULL) return false;
    for (const ta_ts_declaration *decl = context->facts->type_names; decl; decl = decl->next)
        if (decl->kind == TA_TYPE_NAME_IMPORT && ta_resolve_same_name(decl->name, name)) return true;
    return false;
}

/* The representation a linked summary gives: a collection its kind, anything else dynamic. */
static uint8_t ta_hint_summary_representation(const ta_ts_summary *summary)
{
    return summary != NULL && summary->kind == TA_TS_SUMMARY_COLLECTION ? summary->collection : TA_DYNAMIC;
}

static bool ta_hint_collection_kind(uint8_t kind)
{
    return kind == TA_ARRAY || kind == TA_SET || kind == TA_MAP || kind == TA_WEAK_REF ||
        kind == TA_WEAK_MAP || kind == TA_WEAK_SET;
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

/* An export can start with decorators, export and default before its declaration. */
static bool ta_hint_declaration(ta_syntax_node *statement)
{
    if (ta_node_symbol(statement) == TA_GRAMMAR_export_statement) {
        if (!ta_node_first(statement)) return false;
        while (ta_node_symbol(statement) != TA_GRAMMAR_declaration &&
               ta_node_symbol(statement) != TA_GRAMMAR_interface_declaration &&
               ta_node_symbol(statement) != TA_GRAMMAR_type_alias_declaration &&
               ta_node_symbol(statement) != TA_GRAMMAR_class_declaration)
            if (!ta_node_next(statement)) return false;
    }
    return ta_node_symbol(statement) != TA_GRAMMAR_declaration || ta_node_first(statement);
}

/* Walks the statements of a lexical type scope: the program, a statement block, or a switch body's
 * case clauses (whose statements share the switch block's scope). */
static bool ta_hint_scope_next(ta_node_walk *walk)
{
    bool skip = walk->started;
    if (!skip) (void)ta_walk_next(walk, false); /* The scope itself. */
    while (ta_walk_next(walk, skip)) {
        ta_grammar_symbol symbol = ta_node_symbol(&walk->node);
        skip = symbol != TA_GRAMMAR_switch_case && symbol != TA_GRAMMAR_switch_default;
        if (skip && !ta_trivia_symbol(symbol)) return true;
    }
    return false;
}

/* A named type: a declared name (resolving a lexical type alias, including a generic collection
 * alias), Record or a shape utility is dynamic; a collection its kind. A name no lexical
 * declaration owns waits for its imported summary: a collection then gets its kind, any other type
 * stays dynamic. */
static uint8_t ta_named_type(ta_type_reading *reading, const ta_syntax_node *head, const ta_syntax_node *arguments)
{
    ta_hint_context context = {.syntax = reading->tree->syntax, .facts = reading->tree->facts, .text = reading->tree->text};
    ta_hint_type_name found = ta_hint_lexical_type_name(&context, head);
    if (found.kind == TA_HINT_TYPE_SHADOW) return TA_DYNAMIC;
    if (found.kind == TA_HINT_TYPE_ALIAS) {
        ta_syntax_node declaration = found.declaration;
        ta_syntax_node params = declaration, alias_value = declaration;
        bool generic = ta_node_field(&params, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&params);
        if (generic == (arguments != NULL) && ta_node_field(&alias_value, TA_GRAMMAR_FIELD_value)) {
            bool saved = reading->refused;
            uint8_t kind = ta_read_type(reading, &alias_value, NULL);
            if (reading->refused && !saved) {
                reading->refused = false;
                return TA_DYNAMIC;
            }
            if (arguments != NULL && !ta_hint_collection_kind(kind)) return TA_DYNAMIC;
            return kind;
        }
    }
    if (found.kind != TA_HINT_TYPE_NONE) {
        if (found.kind == TA_HINT_TYPE_ENUM && arguments == NULL) {
            uint8_t enumeration = ta_enum_annotation(reading->tree->facts, ta_node_text(reading->tree, head),
                ta_node_start(head));
            return enumeration != 0 ? enumeration : TA_DYNAMIC;
        }
        return TA_DYNAMIC;
    }
    ta_bytes name = ta_node_text(reading->tree, head);
    if (ta_equal(name, ta_text("Record")) || ta_shape_utility(name) ||
        (arguments == NULL && ta_equal(name, ta_text("Function"))))
        return TA_DYNAMIC;
    const ta_hint_collection_entry *collection = ta_hint_collection_named(name);
    /* An imported declaration shadows a built-in collection name, even before its summary links. */
    bool shadowed = ta_hint_imported_name(&context, name);
    if (collection != NULL && !shadowed)
        return arguments == NULL ? collection->kind : ta_generic_collection(reading, arguments, collection->kind);
    if (arguments == NULL || shadowed) {
        const ta_ts_summary *summary = ta_imported_type_summary(reading->tree->facts, name);
        if (summary != NULL) return ta_hint_summary_representation(summary);
        if (reading->tree->facts != NULL) {
            /* The name may be a type imported by a statement scanned after this signature; its
             * linked summary decides whether the annotation is a collection. */
            reading->deferred = name;
            return TA_DYNAMIC;
        }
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
    ta_bytes outer_deferred = reading->deferred;
    reading->deferred = (ta_bytes){0};
    uint8_t element = ta_type_head(reading, primary);
    ta_bytes element_deferred = reading->deferred;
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
        reading->deferred = outer_deferred;
        return TA_DYNAMIC;
    }
    if (!dimensions) {
        reading->deferred = element == TA_DYNAMIC ? element_deferred : (ta_bytes){0};
        return element;
    }
    /* Any T[] / T[][] is an Array at runtime even when T is an interface, alias or forward name. */
    if (!saved_refused) reading->refused = false;
    if (arguments && dimensions == 1 && !element_refused && element == TA_STRING) *arguments = true;
    reading->deferred = outer_deferred;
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
    ta_bytes deferred = {0};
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
        ta_bytes saved_deferred = reading->deferred;
        reading->deferred = (ta_bytes){0};
        uint8_t type_of = ta_type_member(reading, &primary, members == 0 && !intersection ? arguments : NULL);
        ta_bytes arm_deferred = reading->deferred;
        reading->deferred = saved_deferred;
        if (members != 0 && arguments != NULL) *arguments = false;
        if (intersection) {
            for (bool again = true; again; again = ta_node_next(&next)) {
                ta_syntax_node extra = next;
                if (ta_unwrap_readonly(&extra)) (void)ta_type_member(reading, &extra, NULL);
            }
            if (arguments != NULL) *arguments = false;
            type_of = TA_DYNAMIC;
            arm_deferred = (ta_bytes){0};
        }
        if (members == 0 && !intersection && type_of == TA_DYNAMIC) deferred = arm_deferred;
        else if (members != 0) deferred = (ta_bytes){0};
        result = members++ == 0 ? type_of : result == type_of ? result : TA_DYNAMIC;
    }
    reading->deferred = result == TA_DYNAMIC ? deferred : (ta_bytes){0};
    --reading->depth;
    return result ? result : TA_DYNAMIC;
}

typedef struct {
    uint8_t kind;
    ta_bytes deferred;
} ta_annotation_result;

static ta_annotation_result ta_read_annotation(ta_compilation *compilation, const ta_annotation_request *request)
{
    (void)compilation;
    ta_annotation_result result = {TA_DYNAMIC, {0}};
    if (request->arguments) *request->arguments = false;
    ta_syntax_node type = *request->annotation;
    if (!ta_node_field(&type, TA_GRAMMAR_FIELD_type)) return result;
    ta_type_reading reading = {request->tree, 0, false, {0}};
    result.kind = ta_read_type(&reading, &type, request->arguments);
    if (!reading.refused) {
        if (result.kind == TA_DYNAMIC) result.deferred = reading.deferred;
        return result;
    }
    result.kind = TA_DYNAMIC;
    if (request->arguments) *request->arguments = false;
    return result;
}

uint8_t ta_annotation(ta_compilation *compilation, const ta_annotation_request *request)
{
    return ta_read_annotation(compilation, request).kind;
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

/* Records an annotation name to resolve after loaded type summaries link, against its owner
 * function or closure and parameter index (TA_TS_ANNOTATION_RESULT for its result). */
static bool ta_annotate_signature(const ta_signature_request *request, ta_bytes name, uint8_t parameter)
{
    ta_source_facts *facts = request->tree->facts;
    if (facts == NULL) return true;
    ta_ts_annotation *entry = ta_allocate(&request->compilation->arena, sizeof *entry, _Alignof(ta_ts_annotation));
    if (entry == NULL) return false;
    *entry = (ta_ts_annotation){.next = facts->annotations, .name = name, .owner = request->owner,
        .parameter = parameter, .closure = request->closure};
    facts->annotations = entry;
    return true;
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
    ta_annotation_result annotation = {TA_DYNAMIC, {0}};
    if (formal.has_annotation)
        annotation = ta_read_annotation(compilation, &(ta_annotation_request){request->tree, &formal.annotation,
            reading->main && index == 0 ? &arguments : NULL});
    uint8_t type = formal.has_annotation ? annotation.kind : reading->fallback;
    if (index == 0 && arguments) reading->first_string_array = true;
    bool waiting = annotation.deferred.length != 0;
    if (formal.has_annotation) {
        /* A required scalar lane is a contract its callers assert (ta_tree_guarded_call), so it is
         * the scalar the binding's contract reads (resolve.c), never another reading of the type. */
        ta_hint_field contract = ta_hint_annotation_scalar(&(ta_hint_node_query){.syntax = request->tree->syntax,
            .text = request->tree->text, .node = &parameter->storage});
        if (contract.value_type != 0 && !contract.optional) {
            type = contract.value_type;
            waiting = false;
        } else if (type == TA_NUMBER || type == TA_BOOLEAN || type == TA_STRING) {
            type = TA_DYNAMIC;
            waiting = false;
        }
    }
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
        waiting = false;
        function->inferred_parameters &= ~(1u << index);
    }
    if (waiting && type == TA_DYNAMIC && !ta_annotate_signature(request, annotation.deferred, (uint8_t)index))
        return ta_limit(&place, "parameter annotations exceed workspace");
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

/* A function's result contract, read as a parameter's or a field's is (ta_hint_annotation_scalar). */
static void ta_result_contract(const ta_signature_request *request, ta_function *function)
{
    ta_hint_field contract = ta_hint_annotation_scalar(&(ta_hint_node_query){.syntax = request->tree->syntax,
        .text = request->tree->text, .node = &request->node->storage});
    function->result_contract = contract.optional ? 0 : contract.value_type;
    function->result_optional = contract.optional ? contract.value_type : 0;
}

/* A collection summary for a return shape node, unwrapping non-generic local aliases before the
 * shared collection builder; generic applications are the builder's own. */
static bool ta_result_collection_summary(const ta_hint_summary_target *target, ta_syntax_node node, bool *built)
{
    for (uint32_t step = 0; step < TA_HINT_SHAPE_STEPS; ++step) {
        if (!ta_hint_summary_collection_node(target, node, built)) return false;
        if (*built) return true;
        ta_syntax_node inner = node;
        if (!ta_hint_summary_inner(&inner) || ta_node_symbol(&inner) != TA_GRAMMAR_type_identifier) return true;
        ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &inner);
        if (found.kind != TA_HINT_TYPE_ALIAS) return true;
        ta_syntax_node parameters = found.declaration, body = found.declaration;
        if ((ta_node_field(&parameters, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&parameters)) ||
            !ta_node_field(&body, TA_GRAMMAR_FIELD_value)) return true;
        node = body;
    }
    return true;
}

static bool ta_result_summary_same(const ta_ts_summary *left, const ta_ts_summary *right, uint32_t depth)
{
    if (left == right) return true;
    if (left == NULL || right == NULL || depth >= TA_HINT_MAX_DEPTH) return false;
    if (left->kind != right->kind || left->collection != right->collection || left->type != right->type ||
        left->optional != right->optional || left->wrapper != right->wrapper || left->parameter != right->parameter ||
        left->count != right->count || !ta_equal(left->alias, right->alias)) return false;
    if (left->argument_count != right->argument_count) return false;
    for (uint32_t index = 0; index < left->argument_count; ++index)
        if (!ta_result_summary_same(left->arguments[index], right->arguments[index], depth + 1)) return false;
    for (uint32_t index = 0; index < left->count; ++index) {
        const ta_ts_field *one = &left->fields[index], *two = &right->fields[index];
        if (!ta_equal(one->name, two->name) || one->type != two->type || one->parameter != two->parameter ||
            one->optional != two->optional || !ta_equal(one->alias, two->alias)) return false;
    }
    return ta_result_summary_same(left->element, right->element, depth + 1);
}

typedef struct {
    ta_ts_summary *summary; /* A built collection summary, or NULL when name is deferred. */
    ta_bytes name; /* The imported alias name whose summary waits for module linking. */
    ta_ts_summary *arguments[2];
    uint8_t argument_count;
} ta_result_shape;

static bool ta_result_imported_name(const ta_hint_context *context, ta_bytes name)
{
    if (context->facts != NULL)
        for (const ta_ts_declaration *decl = context->facts->type_names; decl; decl = decl->next)
            if (decl->kind == TA_TYPE_NAME_IMPORT && ta_resolve_same_name(decl->name, name)) return true;
    return ta_hint_imported_name(context, name);
}

static bool ta_result_argument_summary(const ta_hint_summary_target *outer, ta_syntax_node node,
                                       ta_ts_summary **summary)
{
    *summary = NULL;
    ta_ts_summary wrapper = {.kind = TA_TS_SUMMARY_COLLECTION, .collection = TA_ARRAY};
    ta_hint_summary_target target = {.context = outer->context, .arena = outer->arena, .summary = &wrapper};
    if (!ta_hint_summary_element(&target, node)) return false;
    if (wrapper.parameter != 0) {
        ta_ts_summary *parameter = ta_allocate(outer->arena, sizeof *parameter, _Alignof(ta_ts_summary));
        if (parameter == NULL) return false;
        *parameter = (ta_ts_summary){.kind = TA_TS_SUMMARY_PARAMETER, .parameter = wrapper.parameter};
        *summary = parameter;
        return true;
    }
    if (wrapper.element != NULL) {
        *summary = wrapper.element;
        return true;
    }
    if (wrapper.alias.length == 0) return true;
    ta_ts_summary *alias = ta_allocate(outer->arena, sizeof *alias, _Alignof(ta_ts_summary));
    if (alias == NULL) return false;
    *alias = (ta_ts_summary){.kind = TA_TS_SUMMARY_ALIAS, .alias = wrapper.alias};
    *summary = alias;
    return true;
}

/* Retains an imported alias application and its type arguments while the tree is alive; the
 * linked alias summary substitutes them once loaded-module summaries are linked. */
static bool ta_result_deferred(const ta_hint_summary_target *target, ta_syntax_node node, ta_result_shape *result)
{
    ta_syntax_node inner = node;
    if (!ta_hint_summary_inner(&inner)) return true;
    ta_grammar_symbol symbol = ta_node_symbol(&inner);
    if (symbol == TA_GRAMMAR_type_identifier) {
        ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &inner);
        if (found.kind != TA_HINT_TYPE_NONE && found.kind != TA_HINT_TYPE_ALIAS) return true;
        ta_bytes name = ta_hint_text(target->context, &inner);
        if (name.length == 0 || (found.kind == TA_HINT_TYPE_NONE && !ta_result_imported_name(target->context, name)))
            return true;
        result->name = name;
        return true;
    }
    if (symbol != TA_GRAMMAR_generic_type) return true;
    ta_syntax_node name_node = inner;
    if (!ta_hint_cursor_field(&name_node, TA_GRAMMAR_FIELD_name)) return true;
    ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &name_node);
    if (found.kind != TA_HINT_TYPE_NONE && found.kind != TA_HINT_TYPE_ALIAS) return true;
    ta_bytes name = ta_hint_text(target->context, &name_node);
    if (name.length == 0 || (found.kind == TA_HINT_TYPE_NONE && !ta_result_imported_name(target->context, name)))
        return true;
    ta_syntax_node arguments[2];
    uint32_t count = ta_hint_type_arguments(&inner, arguments);
    if (count == 0 || count > 2) return true;
    for (uint32_t index = 0; index < count; ++index) {
        if (!ta_result_argument_summary(target, arguments[index], &result->arguments[index])) return false;
        if (result->arguments[index] == NULL) return true;
    }
    result->name = name;
    result->argument_count = (uint8_t)count;
    return true;
}

typedef struct {
    const ta_hint_summary_target *target;
    uint32_t depth;
} ta_result_query;

static bool ta_result_type_summary(const ta_result_query *query, ta_syntax_node node, ta_ts_summary **out);

/* A returned record's scalar field contracts, stored in the compilation arena so imported
 * callers and call specialization read the same summary after the declaring tree is gone. */
static bool ta_result_summary_fields(const ta_hint_summary_target *target, ta_syntax_node object, ta_ts_summary **out)
{
    *out = NULL;
    ta_hint_fields built = {0};
    if (!ta_hint_summary_object(target->context, &object, &built)) return true;
    ta_ts_summary *summary = ta_allocate(target->arena, sizeof *summary, _Alignof(ta_ts_summary));
    if (summary == NULL) return false;
    *summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_FIELDS, .count = (uint8_t)built.count};
    if (built.count != 0) {
        summary->fields = ta_allocate(target->arena, (size_t)built.count * sizeof *summary->fields, _Alignof(ta_ts_field));
        if (summary->fields == NULL) return false;
        ta_copy(summary->fields, built.fields, (size_t)built.count * sizeof *summary->fields);
    }
    *out = summary;
    return true;
}

/* A local interface or type alias in a result position: a function type alias recurses into its
 * value; an object shape uses the shared summary builder; a wrapper alias keeps its APPLICATION
 * until linking; other aliases keep no result contract. */
static bool ta_result_declaration_summary(const ta_result_query *query, ta_syntax_node declaration, ta_ts_summary **out)
{
    *out = NULL;
    const ta_hint_summary_target *target = query->target;
    ta_grammar_symbol symbol = ta_node_symbol(&declaration);
    if (symbol == TA_GRAMMAR_type_alias_declaration) {
        ta_syntax_node value = declaration;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) {
            ta_result_query nested = {target, query->depth + 1};
            if (!ta_result_type_summary(&nested, value, out)) return false;
            if (*out != NULL) return true;
        }
    }
    if (symbol != TA_GRAMMAR_interface_declaration && symbol != TA_GRAMMAR_type_alias_declaration) return true;
    ta_hint_fields built = {0};
    ta_ts_summary made = {0};
    ta_hint_summary_source source = {target->context, &declaration, target->arena};
    if (!ta_hint_summary_build(&source, &made, &built)) return false;
    if (made.kind != TA_TS_SUMMARY_FIELDS && made.kind != TA_TS_SUMMARY_APPLICATION) return true;
    ta_ts_summary *summary = ta_allocate(target->arena, sizeof *summary, _Alignof(ta_ts_summary));
    if (summary == NULL) return false;
    *summary = made;
    summary->fields = NULL;
    if (made.kind == TA_TS_SUMMARY_FIELDS && built.count != 0) {
        summary->fields = ta_allocate(target->arena, (size_t)built.count * sizeof *summary->fields, _Alignof(ta_ts_field));
        if (summary->fields == NULL) return false;
        ta_copy(summary->fields, built.fields, (size_t)built.count * sizeof *summary->fields);
    }
    *out = summary;
    return true;
}

/* A record or function-type return summary: FIELDS for an object shape, FUNCTION for a function
 * type carrying its result contract, APPLICATION for a wrapper alias linked once modules load,
 * and ALIAS for an imported type name. Other return shapes keep no summary here (collections and
 * scalars keep their paths). */
static bool ta_result_type_summary(const ta_result_query *query, ta_syntax_node node, ta_ts_summary **out)
{
    *out = NULL;
    const ta_hint_summary_target *target = query->target;
    if (query->depth >= TA_HINT_MAX_DEPTH) return true;
    ta_syntax_node inner = node;
    if (!ta_hint_summary_inner(&inner)) return true;
    ta_grammar_symbol symbol = ta_node_symbol(&inner);
    if (symbol == TA_GRAMMAR_function_type) {
        ta_syntax_node returned_type = inner;
        if (!ta_hint_cursor_field(&returned_type, TA_GRAMMAR_FIELD_return_type) ||
            ta_node_symbol(&returned_type) != TA_GRAMMAR_type) return true;
        ta_ts_summary *returned = NULL;
        ta_result_query nested = {target, query->depth + 1};
        if (!ta_result_type_summary(&nested, returned_type, &returned)) return false;
        if (returned == NULL) return true;
        ta_ts_summary *summary = ta_allocate(target->arena, sizeof *summary, _Alignof(ta_ts_summary));
        if (summary == NULL) return false;
        *summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_FUNCTION, .element = returned};
        *out = summary;
        return true;
    }
    if (symbol == TA_GRAMMAR_object_type) return ta_result_summary_fields(target, inner, out);
    if (symbol == TA_GRAMMAR_type_identifier) {
        ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &inner);
        if (found.kind == TA_HINT_TYPE_ALIAS || found.kind == TA_HINT_TYPE_DECLARATION) {
            ta_result_query nested = {target, query->depth + 1};
            return ta_result_declaration_summary(&nested, found.declaration, out);
        }
        if (found.kind != TA_HINT_TYPE_NONE) return true;
        ta_bytes name = ta_hint_text(target->context, &inner);
        if (name.length == 0 || !ta_result_imported_name(target->context, name)) return true;
        ta_ts_summary *summary = ta_allocate(target->arena, sizeof *summary, _Alignof(ta_ts_summary));
        if (summary == NULL) return false;
        *summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_ALIAS, .alias = name};
        *out = summary;
        return true;
    }
    return true;
}

/* The summary of one return shape: a collection keeps the shared collection builder, while a
 * record or function type builds the shared FIELDS/FUNCTION/ALIAS summary. */
static bool ta_result_build_summary(const ta_hint_summary_target *target, ta_syntax_node node, ta_ts_summary **out)
{
    *out = NULL;
    ta_ts_summary made = {0};
    ta_hint_summary_target collection = {target->context, target->arena, &made};
    bool built = false;
    if (!ta_result_collection_summary(&collection, node, &built)) return false;
    if (built) {
        if (made.kind != TA_TS_SUMMARY_COLLECTION) return true;
        ta_ts_summary *stored = ta_allocate(target->arena, sizeof *stored, _Alignof(ta_ts_summary));
        if (stored == NULL) return false;
        *stored = made;
        *out = stored;
        return true;
    }
    ta_result_query query = {target, 0};
    return ta_result_type_summary(&query, node, out);
}

/* The retained summary of a function's return shape, read through the local return shape while
 * its tree is alive so importing sources can read it after the tree is gone. Every return arm
 * must build the same summary; a differing union keeps no contract. An imported alias application
 * is deferred until loaded-module summaries link. */
static bool ta_result_summary(const ta_signature_request *request, ta_result_shape *result)
{
    *result = (ta_result_shape){0};
    const ta_resolved_source *resolved = ta_tree_resolved(request->tree->facts ? request->tree->facts->tree_facts : NULL);
    if (resolved == NULL) return true;
    ta_hint_context context = {.syntax = request->tree->syntax, .resolved = resolved,
        .facts = request->tree->facts, .text = request->tree->text};
    ta_hint_shape shape = ta_hint_function_return(&context, request->node);
    if (shape.kind != TA_HINT_NODE || shape.prediction_only || shape.peeled != 0) return true;
    ta_hint_summary_target target = {.context = &context, .arena = &request->compilation->arena, .summary = NULL};
    ta_ts_summary *made = NULL;
    if (!ta_result_build_summary(&target, shape.node, &made)) return false;
    if (made == NULL) {
        if (shape.alternate_count != 0) return true;
        return ta_result_deferred(&target, shape.node, result);
    }
    if (made->kind != TA_TS_SUMMARY_COLLECTION && made->kind != TA_TS_SUMMARY_FIELDS &&
        made->kind != TA_TS_SUMMARY_FUNCTION && made->kind != TA_TS_SUMMARY_APPLICATION &&
        made->kind != TA_TS_SUMMARY_ALIAS) return true;
    for (uint32_t index = 0; index < shape.alternate_count; ++index) {
        ta_ts_summary *other = NULL;
        if (!ta_result_build_summary(&target, shape.alternates[index], &other)) return false;
        if (other == NULL || !ta_result_summary_same(made, other, 0)) return true;
    }
    result->summary = made;
    return true;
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
    ta_annotation_result result_annotation = {TA_DYNAMIC, {0}};
    bool annotated_result = ta_node_field(&result, TA_GRAMMAR_FIELD_return_type);
    if (annotated_result) {
        result_annotation = ta_read_annotation(compilation, &(ta_annotation_request){request->tree, &result, NULL});
        function->result_type = result_annotation.kind;
    } else function->result_type = 0;
    /* A contract decides the representation: its scalar, or a tagged value when undefined is allowed. */
    ta_result_contract(request, function);
    if (function->result_contract) function->result_type = function->result_contract;
    else if (function->result_optional) function->result_type = TA_DYNAMIC;
    if (result_annotation.deferred.length != 0 && function->result_type == TA_DYNAMIC &&
        function->result_contract == 0 && function->result_optional == 0 &&
        !ta_annotate_signature(request, result_annotation.deferred, TA_TS_ANNOTATION_RESULT))
        return ta_limit(&place, "result annotations exceed workspace");
    if (request->tree->facts != NULL) {
        ta_result_shape retained = {0};
        if (!ta_result_summary(request, &retained)) return ta_limit(&place, "result summaries exceed workspace");
        if (retained.summary != NULL || retained.name.length != 0) {
            ta_ts_annotation *entry = ta_allocate(&request->compilation->arena, sizeof *entry, _Alignof(ta_ts_annotation));
            if (entry == NULL) return ta_limit(&place, "result summaries exceed workspace");
            *entry = (ta_ts_annotation){.next = request->tree->facts->annotations, .owner = request->owner,
                .parameter = TA_TS_ANNOTATION_RESULT, .summary = retained.summary, .name = retained.name,
                .deferred_result = retained.name.length != 0, .argument_count = retained.argument_count};
            entry->arguments[0] = retained.arguments[0];
            entry->arguments[1] = retained.arguments[1];
            request->tree->facts->annotations = entry;
            struct ta_tree_facts *tree_facts = request->tree->facts->tree_facts;
            const ta_resolved_source *resolved = ta_tree_resolved(tree_facts);
            if (resolved != NULL && tree_facts != NULL && request->function != TA_RESOLVE_NONE &&
                request->function < resolved->function_count) {
                ta_ts_annotation **results = ta_tree_function_results(tree_facts, resolved->function_count,
                    &request->compilation->arena);
                if (results == NULL) return ta_limit(&place, "result summaries exceed workspace");
                results[request->function] = entry;
            }
        }
    }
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
    ta_result_contract(request, &fn->source);
    fn->after = ta_node_end(node);
    return true;
}

/* The key domains a type's index signature covers. Literal keys are finite named fields, not an
 * open index signature. */
typedef enum {
    TA_HINT_INDEX_NONE = 0,
    TA_HINT_INDEX_STRING = 1,
    TA_HINT_INDEX_NUMBER = 2,
} ta_hint_index_key;

typedef struct {
    const ta_hint_shape *shape;
    const ta_syntax_node *index_node;
    ta_hint_index_key wanted;
} ta_hint_element_query;

typedef struct {
    ta_hint_shape exact;
    ta_hint_shape fallback;
    bool overflow;
} ta_hint_index_result;

typedef struct {
    ta_bytes wanted;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t count;
    uint32_t ordinal;
    ta_syntax_node value;
    uint8_t value_type; /* A summary field's scalar type, when no syntax node exists here. */
    uint8_t optional_wrapper; /* Outermost Partial/Required over the searched type. */
    bool has_value;
    bool want_method;
    bool optional;
    bool uninitialized;
    bool prediction_only;
    bool known_members; /* A missing field is known absent, not an unreadable/open type. */
    uint8_t alternate_count;
    ta_syntax_node alternates[TA_HINT_UNION_DEPTH];
    uint8_t union_depth;
    ta_hint_index_key index_wanted;
    ta_hint_index_result *index;
} ta_hint_search;

static bool ta_hint_optional_value(const ta_hint_search *search, bool declared)
{
    if (search->optional_wrapper == TA_TS_WRAPPER_OPTIONAL) return true;
    if (search->optional_wrapper == TA_TS_WRAPPER_REQUIRED) return false;
    return declared;
}

static ta_hint_field ta_hint_scalar_contract(const ta_hint_context *context, const ta_syntax_node *type);
static ta_hint_index_key ta_hint_index_domains(const ta_hint_context *context, const ta_syntax_node *type);

typedef struct {
    ta_syntax_node nodes[TA_LITERAL_FIELDS];
    uint32_t depth;
} ta_hint_stack;

typedef struct {
    const ta_hint_context *context;
    ta_hint_search *search;
    ta_hint_stack *stack;
} ta_hint_listing;

static ta_hint_index_result ta_hint_index_body(const ta_hint_listing *listing, const ta_syntax_node *object);

static bool ta_hint_index_same_node(const ta_syntax_node *left, const ta_syntax_node *right)
{
    return left->syntax == right->syntax && ta_node_start(left) == ta_node_start(right) &&
        ta_node_end(left) == ta_node_end(right) && ta_node_symbol(left) == ta_node_symbol(right);
}

static bool ta_hint_index_has_node(const ta_hint_shape *shape, const ta_syntax_node *node)
{
    if (shape->kind != TA_HINT_NODE) return false;
    if (ta_hint_index_same_node(&shape->node, node)) return true;
    for (uint32_t index = 0; index < shape->alternate_count; ++index)
        if (ta_hint_index_same_node(&shape->alternates[index], node)) return true;
    return false;
}

static bool ta_hint_index_add_node(ta_hint_shape *shape, const ta_syntax_node *node)
{
    if (ta_hint_index_has_node(shape, node)) return true;
    if (shape->kind == TA_HINT_NONE) {
        shape->node = *node;
        shape->kind = TA_HINT_NODE;
        return true;
    }
    if (shape->alternate_count == TA_HINT_UNION_DEPTH) return false;
    shape->alternates[shape->alternate_count++] = *node;
    return true;
}

static bool ta_hint_index_add_shape(ta_hint_shape *shape, const ta_hint_shape *next)
{
    if (next->kind != TA_HINT_NODE) return true;
    if (shape->kind == TA_HINT_NONE) {
        *shape = *next;
        return true;
    }
    shape->optional = shape->optional || next->optional;
    shape->prediction_only = shape->prediction_only || next->prediction_only;
    shape->keyed = shape->keyed && next->keyed;
    if (!ta_hint_index_add_node(shape, &next->node)) return false;
    for (uint32_t index = 0; index < next->alternate_count; ++index)
        if (!ta_hint_index_add_node(shape, &next->alternates[index])) return false;
    return true;
}

static void ta_hint_index_merge(ta_hint_index_result *result, const ta_hint_index_result *arm)
{
    if (arm->overflow) result->overflow = true;
    if (!ta_hint_index_add_shape(&result->exact, &arm->exact)) result->overflow = true;
    if (!ta_hint_index_add_shape(&result->fallback, &arm->fallback)) result->overflow = true;
}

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

static bool ta_hint_type_argument_at(const ta_syntax_node *generic, uint32_t ordinal, ta_syntax_node *out)
{
    ta_syntax_node node = *generic;
    if (!ta_hint_cursor_field(&node, TA_GRAMMAR_FIELD_type_arguments)) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    if (!ta_hint_cursor_first(node.syntax, cursor)) return false;
    uint32_t index = 0;
    do {
        if (ta_node_symbol(&node) != TA_GRAMMAR_type) continue;
        if (index++ == ordinal) {
            *out = node;
            return true;
        }
    } while (ta_hint_cursor_next(node.syntax, cursor));
    return false;
}

static uint32_t ta_hint_type_parameters_start(const ta_syntax_node *declaration)
{
    ta_syntax_node parameters = *declaration;
    if (!ta_hint_cursor_field(&parameters, TA_GRAMMAR_FIELD_type_parameters) || !ta_node_first(&parameters)) return 0;
    return ta_node_start(&parameters);
}

static bool ta_hint_bind_type_parameters(ta_hint_context *context, const ta_syntax_node *declaration,
                                         const ta_syntax_node *generic)
{
    uint32_t parameters = ta_hint_type_parameters_start(declaration);
    if (parameters == 0 || context->binding_count >= TA_HINT_TYPE_BINDINGS) return false;
    context->bindings[context->binding_count++] = (ta_hint_type_binding){
        .generic = generic,
        .parameters_start = parameters,
    };
    return true;
}

static bool ta_hint_bound_type_argument(const ta_hint_context *context, const ta_syntax_node *parameter,
                                        ta_syntax_node *out)
{
    ta_syntax_node parent = *parameter;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) ||
        ta_node_symbol(&parent) != TA_GRAMMAR_type_parameters) return false;
    uint32_t parameters = ta_node_start(&parent);
    uint8_t ordinal = ta_hint_type_parameter_ordinal(parameter);
    if (ordinal == 0) return false;
    for (uint8_t index = context->binding_count; index != 0; --index) {
        const ta_hint_type_binding *binding = &context->bindings[index - 1];
        if (binding->parameters_start != parameters || binding->generic == NULL) continue;
        return ta_hint_type_argument_at(binding->generic, (uint32_t)ordinal - 1u, out);
    }
    return false;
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
        search->alternate_count = 0;
        if (value != NULL) search->value = *value;
    }
}

/* Union projections retain their value types even when their physical ordinals disagree. The
 * bounded list is a prediction budget: overflow discards the value prediction, never an arm. */
static bool ta_hint_append_values(ta_hint_search *search, const ta_hint_search *arm)
{
    if (!arm->has_value) return false;
    for (uint32_t index = 0; index <= arm->alternate_count; ++index) {
        ta_syntax_node value = index == 0 ? arm->value : arm->alternates[index - 1];
        if (!search->has_value) {
            search->value = value;
            search->has_value = true;
        } else {
            if (search->alternate_count == TA_HINT_UNION_DEPTH) return false;
            search->alternates[search->alternate_count++] = value;
        }
    }
    search->optional = search->optional || arm->optional;
    search->uninitialized = search->uninitialized || arm->uninitialized;
    search->prediction_only = search->prediction_only || arm->prediction_only;
    return true;
}

static bool ta_hint_find_type_decl(const ta_hint_context *context, const ta_syntax_node *at, ta_syntax_node *out)
{
    ta_hint_type_name found = ta_hint_lexical_type_name(context, at);
    if (found.kind != TA_HINT_TYPE_ALIAS && found.kind != TA_HINT_TYPE_DECLARATION) return false;
    *out = found.declaration;
    return true;
}

static bool ta_hint_type_param_constraint(const ta_hint_context *context, const ta_syntax_node *at, ta_syntax_node *out)
{
    ta_hint_type_name found = ta_hint_lexical_type_name(context, at);
    if (found.kind != TA_HINT_TYPE_SHADOW || ta_node_symbol(&found.declaration) != TA_GRAMMAR_type_parameter) return false;
    ta_syntax_node constraint = found.declaration;
    if (!ta_hint_cursor_field(&constraint, TA_GRAMMAR_FIELD_constraint) ||
        !ta_hint_cursor_field(&constraint, TA_GRAMMAR_FIELD_type)) return false;
    *out = constraint;
    return true;
}

static ta_hint_field ta_hint_type_argument_scalar(const ta_hint_context *context, const ta_syntax_node *generic, uint32_t ordinal)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    ta_syntax_node node = *generic;
    if (!ta_hint_cursor_field(&node, TA_GRAMMAR_FIELD_type_arguments)) return none;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    if (!ta_hint_cursor_first(node.syntax, cursor)) return none;
    uint32_t index = 0;
    do {
        if (ta_node_symbol(&node) != TA_GRAMMAR_type) continue;
        if (index++ == ordinal) return ta_hint_scalar_contract(context, &node);
    } while (ta_hint_cursor_next(node.syntax, cursor));
    return none;
}

/* A summary field list answers the same member query as an object type, without a syntax node. */
static bool ta_hint_summary_fields_bound(const ta_hint_listing *listing, const ta_ts_summary *summary, const ta_syntax_node *generic)
{
    if (summary == NULL || summary->kind != TA_TS_SUMMARY_FIELDS) return false;
    listing->search->known_members = true;
    listing->search->ordinal = TA_RESOLVE_NONE;
    listing->search->value_type = 0;
    listing->search->has_value = false;
    listing->search->prediction_only = false;
    for (uint32_t index = 0; index < summary->count; ++index) {
        const ta_ts_field *field = &summary->fields[index];
        if (!ta_resolve_same_name(field->name, listing->search->wanted)) continue;
        listing->search->ordinal = index;
        listing->search->value_type = field->type;
        bool optional = field->optional;
        if (field->parameter && generic) {
            ta_hint_field argument = ta_hint_type_argument_scalar(listing->context, generic, field->parameter - 1u);
            listing->search->value_type = argument.value_type;
            optional = optional || argument.optional;
        }
        listing->search->optional = ta_hint_optional_value(listing->search, optional);
        return true;
    }
    return true;
}

/* A type name no lexical declaration owns: a type-only import's summary, if one was linked. */
static const ta_ts_summary *ta_hint_imported_summary(const ta_hint_context *context, const ta_syntax_node *name_node)
{
    if (context->facts == NULL) return NULL;
    ta_hint_type_name found = ta_hint_lexical_type_name(context, name_node);
    if (found.kind != TA_HINT_TYPE_NONE) return NULL;
    return ta_imported_type_summary(context->facts, ta_hint_text(context, name_node));
}

static bool ta_hint_push_declaration(const ta_hint_listing *listing, const ta_syntax_node *decl)
{
    if (ta_node_symbol(decl) == TA_GRAMMAR_type_alias_declaration) {
        ta_syntax_node value = *decl;
        return ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value) && ta_hint_push(listing->stack, &value);
    }
    ta_syntax_node body = *decl;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body)) return false;
    if (listing->search->index) {
        ta_hint_index_result own = ta_hint_index_body(listing, &body);
        ta_hint_index_merge(listing->search->index, &own);
        if (own.exact.kind != TA_HINT_NONE || own.overflow) return true;
    } else if (!ta_hint_push(listing->stack, &body)) {
        return false;
    }
    ta_syntax_node child = *decl;
    if (!ta_hint_cursor_first(child.syntax, (tinyparse_tree_cursor *)&child.storage)) return true;
    do {
        if (ta_node_symbol(&child) == TA_GRAMMAR_extends_type_clause)
            return ta_hint_push_children(listing, &child, TA_GRAMMAR_extends_type);
    } while (ta_hint_cursor_next(child.syntax, (tinyparse_tree_cursor *)&child.storage));
    return true;
}

/* A simple local record type's stored summary, when complete for field queries: the interface or
 * object alias the lexical lookup selects, with every field a scalar contract and no unresolved
 * type parameter or nested shape. Anything else keeps the syntax path so nested, generic and
 * shadowed types retain their existing handling. */
static const ta_ts_summary *ta_hint_local_record_summary(const ta_hint_context *context, const ta_syntax_node *name_node,
                                                         const ta_syntax_node *declaration)
{
    if (context->facts == NULL || declaration == NULL) return NULL;
    ta_grammar_symbol symbol = ta_node_symbol(declaration);
    if (symbol != TA_GRAMMAR_interface_declaration && symbol != TA_GRAMMAR_type_alias_declaration) return NULL;
    ta_syntax_node declared_name = *declaration;
    if (!ta_hint_cursor_field(&declared_name, TA_GRAMMAR_FIELD_name)) return NULL;
    ta_bytes name = ta_hint_text(context, &declared_name);
    const ta_ts_declaration *entry = ta_type_name_lookup(context->facts, name, ta_node_start(name_node));
    /* The lookup must select this declaration's own name token, not an outer or shadowed name. */
    if (entry == NULL || entry->name.length != name.length || entry->name.data != name.data) return NULL;
    const ta_ts_summary *summary = entry->summary;
    if (summary == NULL || summary->kind != TA_TS_SUMMARY_FIELDS) return NULL;
    for (uint32_t index = 0; index < summary->count; ++index) {
        const ta_ts_field *field = &summary->fields[index];
        if (field->parameter != 0 || field->type == 0) return NULL;
    }
    return summary;
}

static bool ta_hint_push_type_name(const ta_hint_listing *listing, const ta_syntax_node *name_node)
{
    ta_syntax_node decl = *name_node;
    if (!ta_hint_find_type_decl(listing->context, name_node, &decl)) {
        ta_syntax_node constraint = *name_node;
        if (ta_hint_type_param_constraint(listing->context, name_node, &constraint))
            return ta_hint_push(listing->stack, &constraint);
        const ta_ts_summary *summary = ta_hint_imported_summary(listing->context, name_node);
        return summary != NULL && ta_hint_summary_fields_bound(listing, summary, NULL);
    }
    if (listing->search->index == NULL) {
        const ta_ts_summary *summary = ta_hint_local_record_summary(listing->context, name_node, &decl);
        if (summary != NULL && ta_hint_summary_fields_bound(listing, summary, NULL)) return true;
    }
    return ta_hint_push_declaration(listing, &decl);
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

/* A mapped clause without key remapping uses the same key and value types as Record<K,V>. */
static bool ta_hint_index_types(const ta_syntax_node *entry, ta_syntax_node arguments[2])
{
    arguments[0] = *entry;
    if (!ta_hint_cursor_field(&arguments[0], TA_GRAMMAR_FIELD_index_type)) {
        ta_syntax_node clause = *entry;
        for (bool more = ta_node_first(&clause); more; more = ta_node_next(&clause))
            if (ta_node_symbol(&clause) == TA_GRAMMAR_mapped_type_clause) break;
        if (ta_node_symbol(&clause) != TA_GRAMMAR_mapped_type_clause) return false;
        ta_syntax_node alias = clause;
        if (ta_hint_cursor_field(&alias, TA_GRAMMAR_FIELD_alias) || !ta_hint_cursor_field(&clause, TA_GRAMMAR_FIELD_type)) return false;
        arguments[0] = clause;
    }
    arguments[1] = *entry;
    if (!ta_hint_cursor_field(&arguments[1], TA_GRAMMAR_FIELD_type)) return false;
    if (ta_node_symbol(&arguments[1]) == TA_GRAMMAR_type_annotation &&
        !ta_hint_cursor_field(&arguments[1], TA_GRAMMAR_FIELD_type)) return false;
    return ta_node_symbol(&arguments[1]) == TA_GRAMMAR_type;
}

static ta_hint_index_result ta_hint_index_signature(const ta_hint_listing *listing, const ta_syntax_node arguments[2])
{
    ta_hint_index_result result = {0};
    ta_hint_index_key keys = ta_hint_index_domains(listing->context, &arguments[0]);
    ta_hint_index_key wanted = listing->search->index_wanted;
    ta_hint_shape shape = {.node = arguments[1], .kind = TA_HINT_NODE,
        .keyed = (keys & TA_HINT_INDEX_STRING) != 0};
    if ((keys & wanted) != 0) result.exact = shape;
    else if (wanted == TA_HINT_INDEX_NUMBER && (keys & TA_HINT_INDEX_STRING) != 0) result.fallback = shape;
    return result;
}

static ta_hint_index_result ta_hint_index_body(const ta_hint_listing *listing, const ta_syntax_node *object)
{
    ta_hint_index_result result = {0};
    ta_syntax_node item = *object;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&item.storage;
    if (!ta_hint_cursor_first(item.syntax, cursor)) return result;
    do {
        if (ta_node_symbol(&item) != TA_GRAMMAR_object_type_member) continue;
        ta_syntax_node entry = item;
        if (!ta_hint_only_child(&entry) || ta_node_symbol(&entry) != TA_GRAMMAR_index_signature) continue;
        ta_syntax_node arguments[2];
        if (!ta_hint_index_types(&entry, arguments)) continue;
        ta_hint_index_result arm = ta_hint_index_signature(listing, arguments);
        ta_hint_index_merge(&result, &arm);
    } while (ta_hint_cursor_next(item.syntax, cursor));
    return result;
}

static bool ta_hint_object_fields(const ta_hint_listing *listing, const ta_syntax_node *object)
{
    if (listing->search->index) {
        ta_hint_index_result index = ta_hint_index_body(listing, object);
        ta_hint_index_merge(listing->search->index, &index);
        return true;
    }
    ta_syntax_node item = *object;
    tinyparse_tree_cursor *item_cursor = (tinyparse_tree_cursor *)&item.storage;
    bool open = false, unknown_slots = false;
    if (!ta_hint_cursor_first(item.syntax, item_cursor)) {
        listing->search->known_members = true;
        return true;
    }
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
        if (symbol == TA_GRAMMAR_index_signature) {
            ta_syntax_node arguments[2];
            if (!ta_hint_index_types(&entry, arguments) || !ta_hint_record_fields(listing, arguments)) open = true;
            continue;
        }
        if (member == TA_GRAMMAR_object_type_member && symbol != TA_GRAMMAR_property_signature)
            continue;
        ta_syntax_node value = entry;
        bool has_value = false;
        if (member == TA_GRAMMAR_object_member &&
            ta_field(entry.syntax, (const tinyparse_tree_cursor *)&entry.storage) == TA_GRAMMAR_FIELD_shorthand) {
            if (!ta_hint_shape_key(listing->context, &entry, &name)) return false;
            has_value = true;
        } else if (symbol == TA_GRAMMAR_property_signature || symbol == TA_GRAMMAR_pair) {
            ta_syntax_node key = entry;
            if (!ta_hint_cursor_field(&key, symbol == TA_GRAMMAR_pair ? TA_GRAMMAR_FIELD_key : TA_GRAMMAR_FIELD_name)) return false;
            if (!ta_hint_shape_key(listing->context, &key, &name)) {
                if (ta_node_symbol(&key) == TA_GRAMMAR_property_key && !ta_hint_only_child(&key)) return false;
                ta_grammar_symbol key_symbol = ta_node_symbol(&key);
                ta_bytes text = ta_hint_text(listing->context, &key);
                bool numeric = key_symbol == TA_GRAMMAR_number;
                if (key_symbol == TA_GRAMMAR_string && text.length > 2) {
                    numeric = true;
                    for (size_t offset = 1; offset + 1 < text.length; ++offset)
                        if (text.data[offset] < '0' || text.data[offset] > '9') numeric = false;
                }
                if (!numeric) return false;
                /* Indexed properties do not establish the named fields' storage order. */
                unknown_slots = true;
                continue;
            }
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
        if (ta_resolve_same_name(name, listing->search->wanted))
            listing->search->prediction_only = member == TA_GRAMMAR_object_member;
        if (ta_resolve_same_name(name, listing->search->wanted) && symbol == TA_GRAMMAR_property_signature) {
            ta_syntax_node token = entry;
            bool marked = listing->search->optional;
            for (bool more = ta_node_first(&token); more; more = ta_node_next(&token))
                if (ta_node_symbol(&token) == TA_GRAMMAR_TOKEN_QUESTION ||
                    ta_node_symbol(&token) == TA_GRAMMAR_TOKEN_QUESTION_COLON) marked = true;
            listing->search->optional = ta_hint_optional_value(listing->search, marked);
        }
    } while (ta_hint_cursor_next(item.syntax, item_cursor));
    if (unknown_slots) listing->search->ordinal = TA_RESOLVE_NONE;
    listing->search->known_members = !open;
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
    ta_hint_search values = {0};
    bool has_value = true, alike = true, known_members = true;
    do {
        if (ta_node_symbol(&member) != TA_GRAMMAR_intersection_type) continue;
        if (ta_hint_is_nullish_type(listing->context, &member)) continue;
        ta_hint_search asked = {
            .wanted = search->wanted,
            .ordinal = TA_RESOLVE_NONE,
            .want_method = search->want_method,
            .optional_wrapper = search->optional_wrapper,
            .union_depth = (uint8_t)(search->union_depth + 1),
        };
        ta_hint_search_node(listing->context, &member, &asked);
        known_members = known_members && asked.known_members;
        /* Absence in another closed arm permits undefined, never an unchecked present tag.
         * A discriminant read does not narrow this contract on a later, mutable read. */
        if (!asked.has_value && asked.ordinal == TA_RESOLVE_NONE && asked.known_members)
            values.optional = true;
        else if (!ta_hint_append_values(&values, &asked)) has_value = false;
        if (non_nullish++ == 0) {
            ordinal = asked.ordinal;
        } else if (asked.ordinal != ordinal) {
            alike = false;
        }
    } while (ta_hint_cursor_next(member.syntax, cursor));
    if (non_nullish != 0) {
        search->ordinal = alike ? ordinal : TA_RESOLVE_NONE;
        search->has_value = has_value && values.has_value;
        search->optional = search->optional || values.optional;
        search->uninitialized = values.uninitialized;
        search->prediction_only = values.prediction_only;
        search->known_members = known_members;
        if (search->has_value) {
            search->value = values.value;
            search->alternate_count = values.alternate_count;
            for (uint32_t index = 0; index < values.alternate_count; ++index)
                search->alternates[index] = values.alternates[index];
        }
    }
    return false;
}

static bool ta_hint_has_token(const ta_syntax_node *node, ta_grammar_symbol wanted)
{
    ta_syntax_node child = *node;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child))
        if (ta_node_symbol(&child) == wanted) return true;
    return false;
}

static uint32_t ta_hint_ref_binding(const ta_hint_context *context, const ta_syntax_node *ident);
static bool ta_hint_binding_node(const ta_hint_context *context, uint32_t binding, ta_syntax_node *out);

static bool ta_hint_is_constructor(const ta_hint_context *context, const ta_syntax_node *member);

/* What ta_hint_reaches looks for: this and super, the class's own name when name is not empty,
 * and, when klass is set, not a plain use of one of klass's own fields. */
typedef struct {
    const ta_hint_context *context;
    const ta_syntax_node *klass;
    ta_bytes name;
} ta_hint_reach;

static bool ta_hint_parameter_property(const ta_syntax_node *parameter, ta_syntax_node *key)
{
    *key = *parameter;
    return ta_node_symbol(parameter) == TA_GRAMMAR_formal_parameter &&
        (ta_hint_has_token(parameter, TA_GRAMMAR_accessibility_modifier) ||
         ta_hint_has_token(parameter, TA_GRAMMAR_kw_readonly) || ta_hint_has_token(parameter, TA_GRAMMAR_kw_override)) &&
        ta_hint_cursor_field(key, TA_GRAMMAR_FIELD_pattern) &&
        (ta_node_symbol(key) != TA_GRAMMAR_binding_target || ta_node_first(key));
}

/* Whether klass declares wanted as an instance field (not an accessor) or a parameter property. */
static bool ta_hint_declares_field(const ta_hint_reach *reach, ta_bytes wanted)
{
    ta_syntax_node member = *reach->klass;
    if (!ta_hint_cursor_field(&member, TA_GRAMMAR_FIELD_body) || !ta_node_first(&member)) return false;
    do {
        ta_syntax_node key = member;
        if (ta_node_symbol(&member) == TA_GRAMMAR_field_definition && !ta_hint_has_token(&member, TA_GRAMMAR_kw_static) &&
            !ta_hint_has_token(&member, TA_GRAMMAR_kw_accessor) && ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_property) &&
            ta_resolve_same_name(ta_hint_text(reach->context, &key), wanted)) return true;
        ta_syntax_node parameter = member;
        if (!ta_hint_is_constructor(reach->context, &member) ||
            !ta_hint_cursor_field(&parameter, TA_GRAMMAR_FIELD_parameters) || !ta_node_first(&parameter)) continue;
        do {
            ta_syntax_node pattern = parameter;
            ta_bytes name;
            if (ta_hint_parameter_property(&parameter, &pattern) &&
                ta_hint_shape_key(reach->context, &pattern, &name) && ta_resolve_same_name(name, wanted)) return true;
        } while (ta_node_next(&parameter));
    } while (ta_node_next(&member));
    return false;
}

/* Whether this, at node, is this.name used as a value or a target, name one of reach->klass's
 * own fields: a data property of the object (fields are defined, never set), so no accessor and
 * no other code runs, and the read or write gives the object to nobody. Read before its
 * initializer, such a field is a TypeScript error (TS2729), and its read contract applies. */
static bool ta_hint_own_field_access(const ta_hint_reach *reach, const ta_syntax_node *node)
{
    if (reach->klass == NULL) return false;
    ta_syntax_node chain = *node, tail;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain.storage) ||
        ta_node_symbol(&chain) != TA_GRAMMAR_member_or_call) return false;
    tail = chain;
    if (!ta_hint_cursor_field(&tail, TA_GRAMMAR_FIELD_head) || ta_node_start(&tail) != ta_node_start(node)) return false;
    tail = chain;
    if (!ta_node_first(&tail)) return false;
    while (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail)
        if (!ta_node_next(&tail)) return false;
    ta_syntax_node part = tail, property = tail, next = tail, parent = chain;
    if (!ta_node_first(&part) || ta_node_symbol(&part) != TA_GRAMMAR_TOKEN_DOT ||
        !ta_hint_cursor_field(&property, TA_GRAMMAR_FIELD_property) ||
        ta_node_symbol(&property) != TA_GRAMMAR_identifier_name) return false;
    /* this.name(...) calls the field's value with the object as its this; delete this.name makes
     * a later write a [[Set]] that can meet an accessor. */
    while (ta_node_next(&next))
        if (ta_node_symbol(&next) == TA_GRAMMAR_call_tail) {
            ta_syntax_node first = next;
            if (!ta_node_first(&first) || (ta_node_symbol(&first) != TA_GRAMMAR_TOKEN_DOT &&
                                           ta_node_symbol(&first) != TA_GRAMMAR_TOKEN_LEFT_BRACKET)) return false;
            break;
        }
    if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) &&
        ta_hint_has_token(&parent, TA_GRAMMAR_kw_delete)) return false;
    return ta_hint_declares_field(reach, ta_hint_text(reach->context, &property));
}

/* Whether super, at node, is a super(...) call: the base's constructor, which the caller checks
 * on its own; this is not bound before it returns, so its arguments cannot reach the object. */
static bool ta_hint_super_call(const ta_syntax_node *node)
{
    ta_syntax_node chain = *node, tail;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain.storage) ||
        ta_node_symbol(&chain) != TA_GRAMMAR_member_or_call) return false;
    tail = chain;
    if (!ta_hint_cursor_field(&tail, TA_GRAMMAR_FIELD_head) || ta_node_start(&tail) != ta_node_start(node)) return false;
    tail = chain;
    if (!ta_node_first(&tail)) return false;
    while (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail)
        if (!ta_node_next(&tail)) return false;
    return ta_node_first(&tail) && ta_node_symbol(&tail) == TA_GRAMMAR_arguments;
}

/* A function or class inside the code ta_hint_reaches reads: its this runs later, or elsewhere. */
static bool ta_hint_function_boundary(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_function_expression ||
        symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_method_definition ||
        symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression;
}

/* Whether code in node can reach the object being built: it names this or super (an arrow made
 * there, which anything it is passed to may call, or a method called through them), or the
 * class's own name when name is not empty. A plain use of an own field outside any nested
 * function does not. Too large a node to read counts as reaching it. */
static bool ta_hint_reaches(const ta_hint_reach *reach, const ta_syntax_node *node)
{
    ta_syntax_node child = *node;
    uint32_t depth = 0, nested = 0;
    for (uint32_t budget = TA_HINT_SHAPE_STEPS * TA_LITERAL_FIELDS; budget != 0; --budget) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_super && !ta_hint_super_call(&child)) return true;
        if (symbol == TA_GRAMMAR_kw_this && (nested != 0 || !ta_hint_own_field_access(reach, &child))) return true;
        if (reach->name.length != 0 && symbol == TA_GRAMMAR_identifier &&
            ta_resolve_same_name(ta_hint_text(reach->context, &child), reach->name)) return true;
        if (ta_node_first(&child)) {
            /* The node itself is a nested function too, unless it is the constructor read. */
            if ((depth != 0 || symbol != TA_GRAMMAR_method_definition) && ta_hint_function_boundary(symbol)) ++nested;
            ++depth;
            continue;
        }
        while (depth != 0 && !ta_node_next(&child)) {
            if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&child.storage)) return true;
            --depth;
            if (depth != 0 && ta_hint_function_boundary(ta_node_symbol(&child))) --nested;
        }
        if (depth == 0) return false;
    }
    return true;
}

/* The class a class_body or a member of one belongs to. */
static bool ta_hint_owning_class(const ta_syntax_node *node, ta_syntax_node *out)
{
    *out = *node;
    for (uint32_t step = 0; step < 6; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(out);
        if (symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression) return true;
        if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&out->storage)) return false;
    }
    return false;
}

/* A class's extends clause: false when it has none. *base is the class declaration it names when
 * that is one identifier bound to a class declaration and never assigned; else base stays empty. */
static bool ta_hint_class_extends(const ta_hint_context *context, const ta_syntax_node *klass, ta_syntax_node *base)
{
    base->syntax = NULL;
    ta_syntax_node heritage = *klass;
    bool found = false;
    for (bool more = ta_node_first(&heritage); more; more = ta_node_next(&heritage))
        if (ta_node_symbol(&heritage) == TA_GRAMMAR_class_heritage) {
            found = true;
            break;
        }
    if (!found) return false;
    ta_syntax_node clause = heritage;
    if (!ta_node_first(&clause) || ta_node_symbol(&clause) != TA_GRAMMAR_extends_clause) return false;
    ta_syntax_node single = clause;
    uint32_t count = 0;
    for (bool more = ta_node_first(&single); more; more = ta_node_next(&single))
        if (ta_node_symbol(&single) == TA_GRAMMAR_extends_clause_single) {
            if (++count > 1) return true;
            heritage = single;
        }
    ta_syntax_node name = heritage;
    if (count != 1 || !ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_value)) return true;
    if (ta_node_symbol(&name) == TA_GRAMMAR_member_or_call) {
        ta_syntax_node part = name;
        for (bool more = ta_node_first(&part); more; more = ta_node_next(&part))
            if (ta_node_symbol(&part) == TA_GRAMMAR_call_tail) return true;
        if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_head)) return true;
    }
    if (ta_node_symbol(&name) != TA_GRAMMAR_identifier) return true;
    uint32_t binding = ta_hint_ref_binding(context, &name);
    if (binding == TA_RESOLVE_NONE) return true;
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    ta_syntax_node declaration;
    if (entry->kind != TA_BIND_CLASS || entry->assigned || entry->redeclared ||
        !ta_hint_binding_node(context, binding, &declaration) ||
        !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declaration.storage) ||
        ta_node_symbol(&declaration) != TA_GRAMMAR_class_declaration) return true;
    *base = declaration;
    return true;
}

/* Whether a member of a class body is its constructor. */
static bool ta_hint_is_constructor(const ta_hint_context *context, const ta_syntax_node *member)
{
    if (ta_node_symbol(member) != TA_GRAMMAR_method_definition) return false;
    ta_syntax_node child = *member;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        if (ta_node_symbol(&child) == TA_GRAMMAR_kw_static) return false;
        if (ta_node_symbol(&child) != TA_GRAMMAR_method_head) continue;
        ta_syntax_node key = child;
        if (!ta_node_first(&key) || ta_node_symbol(&key) != TA_GRAMMAR_property_key) return false;
        ta_bytes text = ta_hint_text(context, &key);
        return ta_equal(text, ta_text("constructor")) || ta_equal(text, ta_text("\"constructor\"")) ||
            ta_equal(text, ta_text("'constructor'"));
    }
    return false;
}

/* Whether a member of klass, static ones or instance ones, has a decorator: its initializers run
 * user code with the object (or the class) before the fields are defined. */
static bool ta_hint_decorated(const ta_syntax_node *klass, bool statics)
{
    ta_syntax_node member = *klass;
    if (!ta_hint_cursor_field(&member, TA_GRAMMAR_FIELD_body) || !ta_node_first(&member)) return false;
    do {
        if (ta_hint_has_token(&member, TA_GRAMMAR_kw_static) == statics &&
            ta_hint_has_token(&member, TA_GRAMMAR_decorator)) return true;
    } while (ta_node_next(&member));
    return false;
}

/* Whether the instance field initializers of scope->klass that start at or before until (or, with
 * constructor set, its constructor too), or a decorator on an instance member, can reach the
 * object being built. */
static bool ta_hint_body_reaches(const ta_hint_reach *scope, uint32_t until, bool constructor)
{
    ta_syntax_node body = *scope->klass;
    if (ta_hint_decorated(scope->klass, false)) return true;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body) || !ta_node_first(&body)) return false;
    do {
        if (ta_node_start(&body) > until) return false;
        ta_grammar_symbol symbol = ta_node_symbol(&body);
        if (constructor && ta_hint_is_constructor(scope->context, &body) && ta_hint_reaches(scope, &body)) return true;
        if (symbol != TA_GRAMMAR_field_definition || ta_hint_has_token(&body, TA_GRAMMAR_kw_static)) continue;
        ta_syntax_node value = body;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value) && ta_hint_reaches(scope, &value)) return true;
    } while (ta_node_next(&body));
    return false;
}

/* Whether code can read an instance field of klass before its initializer has run: a base class's
 * constructor can (it may call a method this class overrides) unless every base is a class here
 * whose constructor and field initializers never reach the object, and an initializer of this
 * class at or before the field (its start, until) can when it reaches the object. Such a field
 * reads as undefined then, as a field with no initializer does. */
static bool ta_hint_field_early(const ta_hint_context *context, const ta_syntax_node *klass, uint32_t until)
{
    if (ta_hint_body_reaches(&(ta_hint_reach){.context = context, .klass = klass}, until, false)) return true;
    ta_syntax_node current = *klass, base;
    for (uint32_t depth = 0; ta_hint_class_extends(context, &current, &base); ++depth) {
        if (base.syntax == NULL || depth == TA_HINT_MAX_DEPTH ||
            ta_hint_body_reaches(&(ta_hint_reach){.context = context, .klass = &base}, UINT32_MAX, true))
            return true;
        current = base;
    }
    return false;
}

/* Fields, parameter properties, and this.name assignments predict instance layout. Only an
 * explicit type annotation supplies a scalar contract; initializers remain layout evidence. */
static void ta_hint_class_field(const ta_hint_listing *listing, const ta_syntax_node *node)
{
    ta_grammar_symbol symbol = ta_node_symbol(node);
    ta_syntax_node key = *node, value = *node;
    bool annotated = false, has_value = false;
    if (symbol == TA_GRAMMAR_field_definition || symbol == TA_GRAMMAR_ambient_field_definition) {
        if (ta_hint_has_token(node, TA_GRAMMAR_kw_static) ||
            !ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_property)) return;
        annotated = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type) &&
                    ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type);
        has_value = annotated;
        if (!has_value) {
            value = *node;
            has_value = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value);
        }
    } else if (symbol == TA_GRAMMAR_formal_parameter) {
        if (!ta_hint_parameter_property(node, &key)) return;
        annotated = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type) &&
                    ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_type);
        has_value = annotated;
    } else if (symbol == TA_GRAMMAR_assignment_expression) {
        ta_syntax_node left = *node, head = *node;
        if (!ta_hint_cursor_field(&left, TA_GRAMMAR_FIELD_left) ||
            ta_node_symbol(&left) != TA_GRAMMAR_member_or_call) return;
        head = left;
        if (!ta_hint_cursor_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_symbol(&head) != TA_GRAMMAR_kw_this) return;
        ta_syntax_node tail = left;
        bool found = false;
        for (bool more = ta_node_first(&tail); more; more = ta_node_next(&tail)) {
            if (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail) continue;
            if (found) return;
            key = tail;
            if (!ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_property)) return;
            found = true;
        }
        if (!found) return;
        has_value = ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_right);
    } else return;
    ta_bytes name;
    if (!ta_hint_shape_key(listing->context, &key, &name)) return;
    /* Assignments must not overwrite a declaration's contract (or its nested value type). */
    if (!annotated)
        for (uint32_t index = 0; index < listing->search->count; ++index)
            if (ta_resolve_same_name(listing->search->names[index], name)) return;
    ta_hint_field_found(listing->search, name, has_value ? &value : NULL);
    if (ta_resolve_same_name(name, listing->search->wanted)) {
        listing->search->prediction_only = !annotated;
        ta_syntax_node klass;
        if (annotated && (symbol == TA_GRAMMAR_field_definition || symbol == TA_GRAMMAR_ambient_field_definition)) {
            ta_syntax_node initializer = *node;
            listing->search->uninitialized = !ta_hint_cursor_field(&initializer, TA_GRAMMAR_FIELD_value) ||
                !ta_hint_owning_class(node, &klass) || ta_hint_field_early(listing->context, &klass, ta_node_start(node));
        } else if (annotated) {
            /* A parameter property is defined undefined before the fields, and set after them. */
            listing->search->uninitialized = !ta_hint_owning_class(node, &klass) ||
                ta_hint_field_early(listing->context, &klass, UINT32_MAX);
        }
        if (annotated) listing->search->optional = ta_hint_optional_value(listing->search,
            listing->search->optional || ta_hint_has_token(node, TA_GRAMMAR_TOKEN_QUESTION) ||
            ta_hint_has_token(node, TA_GRAMMAR_TOKEN_QUESTION_COLON));
    }
}

static bool ta_hint_class_walk(const ta_hint_listing *listing, const ta_syntax_node *node)
{
    /* ta_class_instance_fields defines parameter properties before instance fields,
     * regardless of where the constructor appears in the class body. */
    ta_syntax_node member = *node;
    if (ta_node_symbol(node) != TA_GRAMMAR_class_body && !ta_hint_cursor_field(&member, TA_GRAMMAR_FIELD_body)) return false;
    for (bool more = ta_node_first(&member); more; more = ta_node_next(&member)) {
        ta_syntax_node parameter = member;
        if (!ta_hint_is_constructor(listing->context, &member) ||
            !ta_hint_cursor_field(&parameter, TA_GRAMMAR_FIELD_parameters)) continue;
        for (bool next = ta_node_first(&parameter); next; next = ta_node_next(&parameter))
            if (ta_node_symbol(&parameter) == TA_GRAMMAR_formal_parameter) ta_hint_class_field(listing, &parameter);
        break;
    }
    ta_syntax_node child = *node;
    uint32_t depth = 0;
    for (uint32_t budget = TA_HINT_SHAPE_STEPS * TA_LITERAL_FIELDS; budget != 0; --budget) {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (depth != 0 && symbol != TA_GRAMMAR_formal_parameter) ta_hint_class_field(listing, &child);
        bool nested_class = depth != 0 && (symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression);
        if (!nested_class && ta_node_first(&child)) {
            ++depth;
            continue;
        }
        while (depth != 0 && !ta_node_next(&child)) {
            if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&child.storage)) return false;
            --depth;
        }
        if (depth == 0) return true;
    }
    return false;
}

/* A class's instance members, then, for a name it declares with no type, those of the classes it
 * extends: a base's field is the derived object's field (written through this or super). An
 * inherited answer predicts no slot; a class whose base is not known here has unknown members. */
static bool ta_hint_class_fields(const ta_hint_listing *listing, const ta_syntax_node *node)
{
    ta_hint_search *search = listing->search;
    if (!ta_hint_class_walk(listing, node)) {
        search->has_value = false;
        return false;
    }
    ta_syntax_node current, base;
    bool known = true;
    if (!ta_hint_owning_class(node, &current)) {
        search->known_members = known;
        return true;
    }
    for (uint32_t depth = 0; ta_hint_class_extends(listing->context, &current, &base); ++depth) {
        if (base.syntax == NULL || depth == TA_HINT_MAX_DEPTH) {
            known = false;
            break;
        }
        if (search->has_value && !search->prediction_only) break;
        ta_hint_search inherited = {.wanted = search->wanted, .ordinal = TA_RESOLVE_NONE,
            .want_method = search->want_method, .optional_wrapper = search->optional_wrapper};
        if (!ta_hint_class_walk(&(ta_hint_listing){listing->context, &inherited, listing->stack}, &base)) {
            known = false;
            break;
        }
        if (inherited.has_value && (!search->has_value || !inherited.prediction_only)) {
            search->value = inherited.value;
            search->has_value = true;
            search->prediction_only = inherited.prediction_only;
            search->optional = inherited.optional;
            search->uninitialized = inherited.uninitialized;
            search->alternate_count = 0;
        }
        current = base;
    }
    search->known_members = known;
    return true;
}

/* A class declaration's static field, through the class's name: its annotation is a contract, an
 * initializer alone a prediction. The constructor's other properties (name, length, prototype,
 * inherited statics) are not listed, so a static answers no slot and no absence. A static field
 * reads undefined until its initializer runs, which an earlier static initializer or static block
 * that names this, super or the class can observe. */
static void ta_hint_static_member(const ta_hint_context *context, const ta_syntax_node *klass, ta_hint_search *search)
{
    ta_syntax_node name = *klass, member = *klass;
    ta_bytes own = ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name) ? ta_hint_text(context, &name) : (ta_bytes){0};
    if (search->want_method || !ta_hint_cursor_field(&member, TA_GRAMMAR_FIELD_body) || !ta_node_first(&member)) return;
    bool early = ta_hint_decorated(klass, true);
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&member);
        bool field = symbol == TA_GRAMMAR_field_definition && ta_hint_has_token(&member, TA_GRAMMAR_kw_static);
        ta_syntax_node value = member, key = member, type = member;
        bool initialized = field && ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value);
        if (!early && (symbol == TA_GRAMMAR_class_static_block || initialized))
            early = ta_hint_reaches(&(ta_hint_reach){.context = context, .name = own}, initialized ? &value : &member);
        ta_bytes key_name;
        if (!field || ta_hint_has_token(&member, TA_GRAMMAR_kw_accessor) || !ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_property) ||
            !ta_hint_shape_key(context, &key, &key_name) || !ta_resolve_same_name(key_name, search->wanted)) continue;
        bool annotated = ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type);
        search->has_value = annotated || initialized;
        search->value = annotated ? type : value;
        search->alternate_count = 0;
        search->prediction_only = !annotated;
        search->optional = ta_hint_optional_value(search, ta_hint_has_token(&member, TA_GRAMMAR_TOKEN_QUESTION) ||
            ta_hint_has_token(&member, TA_GRAMMAR_TOKEN_QUESTION_COLON));
        search->uninitialized = !initialized || early;
    } while (ta_node_next(&member));
}

static bool ta_hint_shape_step(const ta_hint_listing *listing, const ta_syntax_node *node)
{
    ta_syntax_node inner = *node;
    switch (ta_node_symbol(node)) {
        case TA_GRAMMAR_union_type:
            if (!ta_hint_only_child(&inner)) {
                if (listing->search->index) return false;
                return ta_hint_union_fields(listing, node);
            }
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
        case TA_GRAMMAR_interface_declaration:
            return ta_hint_push_declaration(listing, node);
        case TA_GRAMMAR_object_type: case TA_GRAMMAR_object:
            return ta_hint_object_fields(listing, node);
        case TA_GRAMMAR_class_declaration: case TA_GRAMMAR_class_expression: case TA_GRAMMAR_class_body:
            return ta_hint_class_fields(listing, node);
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
            ta_syntax_node arguments[2];
            uint32_t count = ta_hint_type_arguments(node, arguments);
            ta_syntax_node decl = name;
            if (ta_hint_find_type_decl(listing->context, &name, &decl)) {
                if (listing->search->index) return ta_hint_push_declaration(listing, &decl);
                ta_hint_fields built = {0};
                ta_ts_summary summary = {0};
                ta_hint_summary_source source = {listing->context, &decl, NULL};
                if (ta_hint_summary_build(&source, &summary, &built) && summary.kind == TA_TS_SUMMARY_FIELDS) {
                    summary.fields = built.fields;
                    return ta_hint_summary_fields_bound(listing, &summary, node);
                }
                return ta_hint_push_type_name(listing, &name);
            }
            if (count == 2 && ta_equal(text, ta_text("Record"))) {
                if (!listing->search->index) return ta_hint_record_fields(listing, arguments);
                ta_hint_index_result arm = ta_hint_index_signature(listing, arguments);
                ta_hint_index_merge(listing->search->index, &arm);
                return true;
            }
            if (count == 1 && ta_shape_utility(text)) {
                if (listing->search->optional_wrapper == TA_TS_WRAPPER_NONE) {
                    if (ta_equal(text, ta_text("Partial"))) listing->search->optional_wrapper = TA_TS_WRAPPER_OPTIONAL;
                    else if (ta_equal(text, ta_text("Required"))) listing->search->optional_wrapper = TA_TS_WRAPPER_REQUIRED;
                }
                return ta_hint_push(listing->stack, &arguments[0]);
            }
            const ta_ts_summary *summary = ta_hint_imported_summary(listing->context, &name);
            return summary != NULL && ta_hint_summary_fields_bound(listing, summary, node);
        }
        default:
            return false;
    }
}

static void ta_hint_search_node(const ta_hint_context *context, const ta_syntax_node *node, ta_hint_search *search)
{
    ta_hint_stack stack = {.nodes = {*node}, .depth = 1};
    const ta_hint_listing listing = {.context = context, .search = search, .stack = &stack};
    for (uint32_t budget = TA_HINT_SHAPE_STEPS; stack.depth != 0 && budget != 0; --budget) {
        ta_syntax_node top = stack.nodes[--stack.depth];
        if (!ta_hint_shape_step(&listing, &top)) {
            if (search->index) search->index->overflow = true;
            return;
        }
    }
    if (stack.depth && search->index) search->index->overflow = true;
}

static void ta_hint_lookup_member(const ta_hint_context *context, const ta_hint_shape *shape, ta_hint_search *search)
{
    if (shape->kind == TA_HINT_SUMMARY) {
        if (shape->summary == NULL || shape->summary->kind != TA_TS_SUMMARY_FIELDS) return;
        ta_hint_listing listing = {.context = context, .search = search};
        (void)ta_hint_summary_fields_bound(&listing, shape->summary, NULL);
        search->prediction_only = search->prediction_only || shape->prediction_only;
        return;
    }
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
    if (shape->kind == TA_HINT_STATIC) {
        ta_hint_static_member(context, &shape->node, search);
        search->prediction_only = search->prediction_only || shape->prediction_only;
        return;
    }
    if (shape->kind != TA_HINT_NODE || shape->peeled != 0) return;
    ta_hint_search_node(context, &shape->node, search);
    search->prediction_only = search->prediction_only || shape->prediction_only;
    if (shape->alternate_count == 0) return;
    bool absent = !search->has_value && search->ordinal == TA_RESOLVE_NONE && search->known_members;
    bool has_value = search->has_value || absent;
    search->optional = search->optional || absent;
    for (uint32_t index = 0; index < shape->alternate_count; ++index) {
        ta_hint_search arm = {.wanted = search->wanted, .ordinal = TA_RESOLVE_NONE, .want_method = search->want_method};
        ta_hint_search_node(context, &shape->alternates[index], &arm);
        if (search->ordinal != arm.ordinal) search->ordinal = TA_RESOLVE_NONE;
        if (!arm.has_value && arm.ordinal == TA_RESOLVE_NONE && arm.known_members)
            search->optional = true;
        else if (!ta_hint_append_values(search, &arm)) has_value = false;
        search->known_members = search->known_members && arm.known_members;
    }
    search->has_value = has_value && search->has_value;
}

static ta_hint_shape ta_hint_expression(ta_hint_context *context, const ta_syntax_node *node);
static ta_hint_shape ta_hint_chain(ta_hint_context *context, const ta_syntax_node *chain, uint32_t stop_start);

static bool ta_hint_shape_append(ta_hint_shape *result, const ta_hint_shape *next)
{
    if (next->kind != TA_HINT_NODE) return false;
    if (result->kind == TA_HINT_NONE) {
        *result = *next;
        return true;
    }
    if (result->peeled != next->peeled) return false;
    result->prediction_only = result->prediction_only || next->prediction_only;
    result->optional = result->optional || next->optional;
    result->keyed = result->keyed && next->keyed;
    if (!ta_hint_index_has_node(result, &next->node)) {
        if (result->alternate_count == TA_HINT_UNION_DEPTH) return false;
        result->alternates[result->alternate_count++] = next->node;
    }
    for (uint32_t index = 0; index < next->alternate_count; ++index) {
        if (ta_hint_index_has_node(result, &next->alternates[index])) continue;
        if (result->alternate_count == TA_HINT_UNION_DEPTH) return false;
        result->alternates[result->alternate_count++] = next->alternates[index];
    }
    return true;
}

static ta_hint_shape ta_hint_project_value(ta_hint_context *context, const ta_hint_search *search)
{
    if (!search->has_value || context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_hint_shape result = {0};
    for (uint32_t index = 0; index <= search->alternate_count; ++index) {
        ta_syntax_node value = index == 0 ? search->value : search->alternates[index - 1];
        ta_grammar_symbol symbol = ta_node_symbol(&value);
        ta_hint_shape next;
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_array ||
            symbol == TA_GRAMMAR_primary_type_head || symbol == TA_GRAMMAR_class_declaration)
            next = (ta_hint_shape){.node = value, .kind = TA_HINT_NODE};
        else {
            ++context->depth;
            next = ta_hint_expression(context, &value);
            --context->depth;
        }
        if (!ta_hint_shape_append(&result, &next)) return (ta_hint_shape){0};
    }
    result.prediction_only = result.prediction_only || search->prediction_only;
    return result;
}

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
    if (ta_node_symbol(&inner) == TA_GRAMMAR_pattern_element || ta_node_symbol(&inner) == TA_GRAMMAR_array_element) {
        ta_grammar_symbol element = ta_node_symbol(&inner);
        uint32_t start = ta_node_start(&inner), position = 0;
        if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&inner.storage)) return false;
        ta_grammar_symbol parent = ta_node_symbol(&inner);
        if (element == TA_GRAMMAR_pattern_element ? parent != TA_GRAMMAR_array_pattern :
            (parent != TA_GRAMMAR_array && parent != TA_GRAMMAR_array_pattern)) return false;
        for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner)) {
            if (ta_node_start(&inner) == start) { *out = position; return true; }
            if (ta_node_symbol(&inner) == TA_GRAMMAR_TOKEN_COMMA) ++position;
        }
        return false;
    }
    if (!ta_hint_unwrap_paren(&inner)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&inner);
    if (symbol != TA_GRAMMAR_number && symbol != TA_GRAMMAR_string) return false;
    ta_bytes text = ta_hint_text(context, &inner);
    enum { TA_HINT_INDEX_DIGITS = 10 };
    /* An array index has at most ten ASCII digits, each two bytes in decoded UTF-16.
     * A longer decoded string cannot be canonical: decoding refuses, never truncates. */
    uint8_t units[2 * TA_HINT_INDEX_DIGITS];
    size_t width = 1;
    if (symbol == TA_GRAMMAR_string) {
        ta_buffer decoded = {units, sizeof units, 0};
        if (!ta_string_decode(text, &decoded)) return false;
        text = (ta_bytes){units, decoded.length};
        width = 2;
        if (text.length > width && text.data[0] == '0') return false;
    }
    if (text.length == 0 || text.length > width * TA_HINT_INDEX_DIGITS) return false;
    uint32_t value = 0;
    for (size_t offset = 0; offset < text.length; offset += width) {
        if (width == 2 && text.data[offset + 1] != 0) return false;
        if (text.data[offset] < '0' || text.data[offset] > '9') return false;
        uint32_t digit = (uint32_t)(text.data[offset] - '0');
        if (value > (UINT32_MAX - 1u - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    *out = value;
    return true;
}

/* The open key domains a type names. Literal types stay finite named fields. */
static ta_hint_index_key ta_hint_index_domains(const ta_hint_context *context, const ta_syntax_node *type)
{
    ta_hint_stack stack = {.nodes = {*type}, .depth = 1};
    ta_hint_index_key result = TA_HINT_INDEX_NONE;
    for (uint32_t budget = TA_HINT_SHAPE_STEPS; stack.depth != 0; --budget) {
        if (budget == 0) return TA_HINT_INDEX_NONE;
        ta_syntax_node node = stack.nodes[--stack.depth];
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_type_identifier) {
            ta_bytes text = ta_hint_text(context, &node);
            if (ta_equal(text, ta_text("string"))) result |= TA_HINT_INDEX_STRING;
            else if (ta_equal(text, ta_text("number"))) result |= TA_HINT_INDEX_NUMBER;
            else if (symbol == TA_GRAMMAR_type_identifier) {
                ta_syntax_node declaration;
                if (ta_hint_find_type_decl(context, &node, &declaration) &&
                    ta_node_symbol(&declaration) == TA_GRAMMAR_type_alias_declaration) {
                    ta_syntax_node value = declaration;
                    if (!ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value) || !ta_hint_push(&stack, &value))
                        return TA_HINT_INDEX_NONE;
                }
            }
            continue;
        }
        if (symbol == TA_GRAMMAR_union_type) {
            ta_syntax_node member = node;
            for (bool more = ta_node_first(&member); more; more = ta_node_next(&member))
                if (ta_node_symbol(&member) == TA_GRAMMAR_intersection_type && !ta_hint_push(&stack, &member))
                    return TA_HINT_INDEX_NONE;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node member = node;
            bool found = false;
            for (bool more = ta_node_first(&member); more; more = ta_node_next(&member))
                if (ta_node_symbol(&member) == TA_GRAMMAR_type) {
                    if (!ta_hint_push(&stack, &member)) return TA_HINT_INDEX_NONE;
                    found = true;
                    break;
                }
            if (!found) return TA_HINT_INDEX_NONE;
            continue;
        }
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_intersection_type || symbol == TA_GRAMMAR_primary_type ||
            symbol == TA_GRAMMAR_primary_type_head) {
            if (!ta_hint_only_child(&node) || !ta_hint_push(&stack, &node)) return TA_HINT_INDEX_NONE;
            continue;
        }
        if (symbol == TA_GRAMMAR_literal_type || symbol == TA_GRAMMAR_kw_symbol) continue;
        return TA_HINT_INDEX_NONE;
    }
    return result;
}

static ta_hint_shape ta_hint_index_lookup(const ta_hint_context *context, const ta_syntax_node *node,
                                          ta_hint_index_key wanted)
{
    ta_hint_index_result index = {0};
    ta_hint_search search = {.index_wanted = wanted, .index = &index};
    ta_hint_search_node(context, node, &search);
    if (index.overflow) return (ta_hint_shape){0};
    return index.exact.kind != TA_HINT_NONE ? index.exact : index.fallback;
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
        bool optional = ta_hint_has_token(&child, TA_GRAMMAR_TOKEN_QUESTION) ||
            ta_hint_has_token(&child, TA_GRAMMAR_TOKEN_QUESTION_COLON);
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) {
            if (ta_node_symbol(&type) == TA_GRAMMAR_type_annotation &&
                !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
                return (ta_hint_shape){0};
            return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE, .optional = optional};
        }
        if (ta_node_first(&type)) {
            if (ta_node_symbol(&type) == TA_GRAMMAR_optional_type) {
                optional = true;
                if (!ta_node_first(&type)) return (ta_hint_shape){0};
            }
            if (ta_node_symbol(&type) == TA_GRAMMAR_type)
                return (ta_hint_shape){.node = type, .kind = TA_HINT_NODE, .optional = optional};
        }
        return (ta_hint_shape){0};
    } while (ta_hint_cursor_next(child.syntax, cursor));
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_element_type(ta_hint_context *context, const ta_hint_shape *shape,
                                          const ta_syntax_node *index_node);
static ta_hint_shape ta_hint_element_type_domain(ta_hint_context *context, const ta_hint_element_query *query);

/* A primary type's head and its [] suffix count. */
static bool ta_hint_primary_type_parts(ta_syntax_node node, ta_syntax_node *head, uint32_t *dimensions)
{
    ta_syntax_node child = node;
    bool has_head = false;
    *dimensions = 0;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
    if (!ta_hint_cursor_first(child.syntax, cursor)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_primary_type_head) {
            if (has_head) return false;
            *head = child;
            has_head = true;
        } else if (symbol == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
            if (!ta_hint_cursor_next(child.syntax, cursor) || ta_node_symbol(&child) != TA_GRAMMAR_TOKEN_RIGHT_BRACKET)
                return false;
            ++*dimensions;
        } else return false;
    } while (ta_hint_cursor_next(child.syntax, cursor));
    return has_head;
}

/* Replaces type parameters bound by enclosing alias frames, unwrapping type wrappers. True only
 * when at least one parameter changed; out is then the resolved type node. */
static bool ta_hint_resolve_bound_type(const ta_hint_context *context, ta_syntax_node node, ta_syntax_node *out)
{
    bool substituted = false;
    for (uint32_t step = 0; step < TA_HINT_SHAPE_STEPS; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_union_type || symbol == TA_GRAMMAR_intersection_type ||
            symbol == TA_GRAMMAR_primary_type_head) {
            ta_syntax_node inner = node;
            if (!ta_hint_only_child(&inner)) break;
            node = inner;
            continue;
        }
        if (symbol == TA_GRAMMAR_primary_type) {
            ta_syntax_node head;
            uint32_t dimensions;
            if (!ta_hint_primary_type_parts(node, &head, &dimensions)) return false;
            if (dimensions != 0) break;
            node = head;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node inner = node;
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) {
                    node = inner;
                    found = true;
                    break;
                }
            if (!found) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_readonly_type) {
            if (!ta_unwrap_readonly(&node)) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_type_identifier) {
            ta_hint_type_name found = ta_hint_lexical_type_name(context, &node);
            if (found.kind == TA_HINT_TYPE_SHADOW && ta_node_symbol(&found.declaration) == TA_GRAMMAR_type_parameter) {
                ta_syntax_node bound;
                if (ta_hint_bound_type_argument(context, &found.declaration, &bound)) {
                    node = bound;
                    substituted = true;
                    continue;
                }
            }
            if (substituted) {
                *out = node;
                return true;
            }
            return false;
        }
        break;
    }
    if (!substituted) return false;
    *out = node;
    return true;
}

static void ta_hint_shape_substitute(const ta_hint_context *context, ta_hint_shape *shape)
{
    if (shape->kind != TA_HINT_NODE || shape->peeled != 0) return;
    ta_syntax_node bound;
    if (ta_hint_resolve_bound_type(context, shape->node, &bound)) shape->node = bound;
}

typedef struct {
    ta_syntax_node arguments[2];
    uint32_t count;
    uint8_t kind;
} ta_hint_collection_arguments;

/* The kind of a built-in collection generic type, its type arguments and their count, when the
 * name is not shadowed by a lexical declaration, type parameter or imported type. */
static bool ta_hint_builtin_collection(const ta_hint_context *context, ta_syntax_node generic,
                                       ta_hint_collection_arguments *result)
{
    ta_syntax_node name = generic;
    if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return false;
    ta_bytes text = ta_hint_text(context, &name);
    const ta_hint_collection_entry *collection = ta_hint_collection_named(text);
    if (collection == NULL) return false;
    if (ta_hint_lexical_type_name(context, &name).kind != TA_HINT_TYPE_NONE) return false;
    /* Imports shadow built-ins even before their summaries have been linked. */
    if (ta_hint_imported_name(context, text)) return false;
    uint32_t given = ta_hint_type_arguments(&generic, result->arguments);
    if (given != collection->arguments) return false;
    result->kind = collection->kind;
    result->count = given;
    return true;
}

static ta_hint_shape ta_hint_element_node(ta_hint_context *context, const ta_hint_element_query *query)
{
    const ta_hint_shape *shape = query->shape;
    const ta_syntax_node *index_node = query->index_node;
    ta_hint_index_key wanted = query->wanted;
    if (context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    if (shape->kind == TA_HINT_SUMMARY) {
        if (shape->summary == NULL || shape->summary->kind != TA_TS_SUMMARY_COLLECTION || shape->summary->element == NULL)
            return (ta_hint_shape){0};
        return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = shape->summary->element,
            .optional = shape->optional || shape->summary->optional};
    }
    if (shape->kind != TA_HINT_NODE) return (ta_hint_shape){0};
    ta_syntax_node node = shape->node;
    uint8_t peeled = shape->peeled;
    for (uint32_t step = 0; step < TA_HINT_SHAPE_STEPS; ++step) {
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
            ta_syntax_node member = node;
            ta_hint_shape result = {0};
            if (!ta_hint_cursor_first(member.syntax, (tinyparse_tree_cursor *)&member.storage)) return (ta_hint_shape){0};
            do {
                if (ta_node_symbol(&member) != TA_GRAMMAR_intersection_type) continue;
                if (ta_hint_is_nullish_type(context, &member)) continue;
                ta_hint_shape arm = {.node = member, .kind = TA_HINT_NODE, .peeled = peeled};
                ++context->depth;
                ta_hint_shape element = ta_hint_element_type_domain(context,
                    &(ta_hint_element_query){.shape = &arm, .index_node = index_node, .wanted = wanted});
                --context->depth;
                if (!ta_hint_shape_append(&result, &element)) return (ta_hint_shape){0};
            } while (ta_hint_cursor_next(member.syntax, (tinyparse_tree_cursor *)&member.storage));
            return result;
        }
        if (symbol == TA_GRAMMAR_intersection_type) {
            ta_syntax_node sole = node;
            if (ta_hint_only_child(&sole)) {
                node = sole;
                continue;
            }
            return ta_hint_index_lookup(context, &node, wanted);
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
            ta_syntax_node head;
            uint32_t dimensions;
            if (!ta_hint_primary_type_parts(node, &head, &dimensions)) return (ta_hint_shape){0};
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
            ta_syntax_node generic = node;
            ta_syntax_node name = node;
            if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return (ta_hint_shape){0};
            ta_syntax_node declaration = name;
            if (ta_hint_find_type_decl(context, &name, &declaration)) {
                ta_grammar_symbol declared = ta_node_symbol(&declaration);
                if (declared == TA_GRAMMAR_type_alias_declaration) {
                    ta_syntax_node value = declaration;
                    if (!ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) return (ta_hint_shape){0};
                    if (ta_hint_type_parameters_start(&declaration) == 0) {
                        node = value;
                        continue;
                    }
                    ta_hint_context alias_context = *context;
                    if (!ta_hint_bind_type_parameters(&alias_context, &declaration, &generic) ||
                        alias_context.depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
                    ++alias_context.depth;
                    ta_hint_shape body = {.node = value, .kind = TA_HINT_NODE, .peeled = peeled};
                    return ta_hint_element_type_domain(&alias_context,
                        &(ta_hint_element_query){.shape = &body, .index_node = index_node, .wanted = wanted});
                }
                if (declared == TA_GRAMMAR_interface_declaration)
                    return ta_hint_index_lookup(context, &declaration, wanted);
                return (ta_hint_shape){0};
            }
            ta_hint_collection_arguments collection;
            if (ta_hint_builtin_collection(context, node, &collection)) {
                if (collection.kind == TA_ARRAY || collection.kind == TA_SET)
                    return (ta_hint_shape){.node = collection.arguments[0], .kind = TA_HINT_NODE};
                return (ta_hint_shape){0};
            }
            ta_bytes text = ta_hint_text(context, &name);
            ta_syntax_node arguments[2];
            uint32_t count = ta_hint_type_arguments(&node, arguments);
            bool unshadowed = ta_hint_lexical_type_name(context, &name).kind == TA_HINT_TYPE_NONE &&
                !ta_hint_imported_name(context, text);
            if (unshadowed && count == 2 && ta_equal(text, ta_text("Record"))) {
                ta_hint_index_key keys = ta_hint_index_domains(context, &arguments[0]);
                if ((keys & wanted) == 0 && !(wanted == TA_HINT_INDEX_NUMBER && (keys & TA_HINT_INDEX_STRING) != 0))
                    return (ta_hint_shape){0};
                return (ta_hint_shape){.node = arguments[1], .kind = TA_HINT_NODE,
                    .keyed = (keys & TA_HINT_INDEX_STRING) != 0};
            }
            if (unshadowed && count == 1 && ta_shape_utility(text)) {
                node = arguments[0];
                continue;
            }
            const ta_ts_summary *summary = ta_hint_imported_summary(context, &name);
            if (summary != NULL && summary->kind == TA_TS_SUMMARY_COLLECTION) {
                if (summary->parameter != 0) {
                    ta_syntax_node argument;
                    if (ta_hint_type_argument_at(&generic, (uint32_t)summary->parameter - 1u, &argument))
                        return (ta_hint_shape){.node = argument, .kind = TA_HINT_NODE, .optional = summary->optional};
                    return (ta_hint_shape){0};
                }
                if (summary->element != NULL)
                    return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = summary->element,
                        .optional = summary->optional};
            }
            return (ta_hint_shape){0};
        }
        if (symbol == TA_GRAMMAR_tuple_type) return ta_hint_tuple_element(context, &node, index_node);
        if (symbol == TA_GRAMMAR_object_type) return ta_hint_index_lookup(context, &node, wanted);
        if (symbol == TA_GRAMMAR_type_identifier) {
            ta_syntax_node bound;
            if (ta_hint_resolve_bound_type(context, node, &bound)) {
                node = bound;
                continue;
            }
            ta_syntax_node decl = node;
            if (ta_hint_find_type_decl(context, &node, &decl)) {
                if (ta_node_symbol(&decl) == TA_GRAMMAR_type_alias_declaration &&
                    ta_hint_cursor_field(&decl, TA_GRAMMAR_FIELD_value)) {
                    node = decl;
                    continue;
                }
                if (ta_node_symbol(&decl) == TA_GRAMMAR_interface_declaration)
                    return ta_hint_index_lookup(context, &decl, wanted);
            }
            ta_syntax_node constraint = node;
            if (ta_hint_type_param_constraint(context, &node, &constraint)) {
                node = constraint;
                continue;
            }
            const ta_ts_summary *summary = ta_hint_imported_summary(context, &node);
            if (summary != NULL && summary->kind == TA_TS_SUMMARY_COLLECTION && summary->element != NULL)
                return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = summary->element, .optional = summary->optional};
            return (ta_hint_shape){0};
        }
        if (symbol == TA_GRAMMAR_array) {
            ta_syntax_node elem = node;
            tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&elem.storage;
            if (!ta_hint_cursor_first(elem.syntax, cursor)) return (ta_hint_shape){0};
            ta_hint_shape result = {0};
            do {
                if (ta_node_symbol(&elem) != TA_GRAMMAR_array_element) continue;
                ta_syntax_node value = elem;
                if (!ta_node_first(&value) || ta_node_symbol(&value) == TA_GRAMMAR_spread_element) return (ta_hint_shape){0};
                ++context->depth;
                ta_hint_shape next = ta_hint_expression(context, &value);
                --context->depth;
                if (!ta_hint_shape_append(&result, &next)) return (ta_hint_shape){0};
            } while (ta_hint_cursor_next(elem.syntax, cursor));
            result.prediction_only = true;
            return result;
        }
        return (ta_hint_shape){0};
    }
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_element_type_domain(ta_hint_context *context, const ta_hint_element_query *query)
{
    ta_hint_shape result = ta_hint_element_node(context, query);
    if (result.kind == TA_HINT_NONE) return result;
    ta_hint_shape_substitute(context, &result);
    result.prediction_only = result.prediction_only || query->shape->prediction_only;
    for (uint32_t index = 0; index < query->shape->alternate_count; ++index) {
        ta_hint_shape arm = {.node = query->shape->alternates[index], .kind = TA_HINT_NODE, .peeled = query->shape->peeled};
        ta_hint_shape next = ta_hint_element_node(context,
            &(ta_hint_element_query){.shape = &arm, .index_node = query->index_node, .wanted = query->wanted});
        ta_hint_shape_substitute(context, &next);
        if (!ta_hint_shape_append(&result, &next)) return (ta_hint_shape){0};
    }
    return result;
}

/* A return statement's value expression: its child after `return` and before the semicolon. */
static bool ta_hint_return_argument(const ta_syntax_node *statement, ta_syntax_node *argument)
{
    ta_syntax_node child = *statement;
    if (!ta_node_first(&child)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_return || symbol == TA_GRAMMAR_semi || symbol == TA_GRAMMAR_TOKEN_SEMICOLON) continue;
        *argument = child;
        return true;
    } while (ta_node_next(&child));
    return false;
}

/* One shape for a function's return paths: predictions in any path withhold contracts from all. */
static bool ta_hint_shape_union(ta_hint_shape *result, const ta_hint_shape *next)
{
    if (next->kind == TA_HINT_NONE) return true;
    if (result->kind == TA_HINT_NONE) {
        *result = *next;
        return true;
    }
    if (result->kind == TA_HINT_NODE && next->kind == TA_HINT_NODE)
        return ta_hint_shape_append(result, next);
    if (result->kind != next->kind) return false;
    if (result->kind == TA_HINT_SUMMARY) {
        if (result->summary != next->summary) return false;
    } else if (result->kind == TA_HINT_HOST) {
        if (result->host != next->host) return false;
    } else if (result->kind == TA_HINT_STATIC) {
        if (!ta_hint_index_same_node(&result->node, &next->node)) return false;
    } else return false;
    result->prediction_only = result->prediction_only || next->prediction_only;
    result->optional = result->optional || next->optional;
    result->keyed = result->keyed && next->keyed;
    return true;
}

/* The shape of a block body's return paths, skipping returns of nested functions. */
static ta_hint_shape ta_hint_body_return(ta_hint_context *context, const ta_syntax_node *body)
{
    ta_hint_shape result = {0};
    ta_node_walk walk;
    ta_walk_begin(&walk, body);
    uint32_t budget = TA_HINT_SHAPE_STEPS * TA_LITERAL_FIELDS;
    bool skip = false;
    while (ta_walk_next(&walk, skip)) {
        if (budget-- == 0) return (ta_hint_shape){0};
        skip = false;
        ta_grammar_symbol symbol = ta_node_symbol(&walk.node);
        if (symbol == TA_GRAMMAR_return_statement) {
            ta_syntax_node argument;
            if (ta_hint_return_argument(&walk.node, &argument)) {
                ++context->depth;
                ta_hint_shape next = ta_hint_expression(context, &argument);
                --context->depth;
                if (!ta_hint_shape_union(&result, &next)) return (ta_hint_shape){0};
            }
            skip = true;
        } else if (ta_hint_function_boundary(symbol)) skip = true;
    }
    return result;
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
    ta_syntax_node body;
    if (!ta_function_body(func, &body)) return (ta_hint_shape){0};
    if (ta_node_symbol(&body) == TA_GRAMMAR_statement_block) return ta_hint_body_return(context, &body);
    ++context->depth;
    ta_hint_shape result = ta_hint_expression(context, &body);
    --context->depth;
    return result;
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

/* The declaring binding path, not a search for another identifier of the same spelling. A rest
 * creates a different object. Defaults may replace the source and therefore end predictions. */
typedef struct {
    ta_syntax_node declaration;
    ta_syntax_node properties[TA_HINT_MAX_DEPTH];
    uint32_t count;
    bool defaulted;
} ta_hint_binding_path;

/* A pattern property's key node: pattern_property or an assignment pattern's object_member
 * (through its pair). */
static bool ta_hint_pattern_property_key(const ta_syntax_node *property, ta_syntax_node *key)
{
    ta_syntax_node holder = *property;
    if (ta_node_symbol(&holder) == TA_GRAMMAR_object_member) {
        ta_syntax_node child = holder;
        if (ta_hint_cursor_first(holder.syntax, (tinyparse_tree_cursor *)&child.storage) &&
            ta_node_symbol(&child) == TA_GRAMMAR_pair) holder = child;
    }
    ta_syntax_node found = holder;
    if (ta_hint_cursor_field(&found, TA_GRAMMAR_FIELD_shorthand)) { *key = found; return true; }
    found = holder;
    if (!ta_hint_cursor_field(&found, TA_GRAMMAR_FIELD_key)) return false;
    if (ta_node_symbol(&found) == TA_GRAMMAR_property_key && !ta_hint_only_child(&found)) return false;
    if (ta_node_symbol(&found) == TA_GRAMMAR_computed_property_name) {
        ta_syntax_node expression = found;
        if (!ta_hint_cursor_field(&expression, TA_GRAMMAR_FIELD_expression) ||
            !ta_hint_unwrap_paren(&expression) || ta_node_symbol(&expression) != TA_GRAMMAR_string) return false;
        found = expression;
    }
    *key = found;
    return true;
}

static bool ta_hint_pattern_property_node(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_pattern_property || symbol == TA_GRAMMAR_object_member;
}

static bool ta_hint_pattern_element_node(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_pattern_element || symbol == TA_GRAMMAR_array_element;
}

/* An assignment_expression that is a nested pattern default (pair value or array_element),
 * not the destructuring assignment whose right side is the source. */
static bool ta_hint_pattern_default(const ta_syntax_node *assignment, const ta_syntax_node *child)
{
    ta_syntax_node left = *assignment;
    if (!ta_hint_cursor_field(&left, TA_GRAMMAR_FIELD_left) ||
        ta_node_start(&left) != ta_node_start(child) || ta_node_end(&left) != ta_node_end(child)) return false;
    ta_syntax_node parent = *assignment;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&parent);
    if (symbol == TA_GRAMMAR_pair) {
        ta_syntax_node value = parent;
        return ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value) &&
            ta_node_start(&value) == ta_node_start(assignment) && ta_node_end(&value) == ta_node_end(assignment);
    }
    return symbol == TA_GRAMMAR_array_element || symbol == TA_GRAMMAR_pattern_element;
}

static bool ta_hint_binding_path_read(const ta_syntax_node *identifier, ta_hint_binding_path *path)
{
    ta_syntax_node parent = *identifier;
    *path = (ta_hint_binding_path){0};
    while (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) {
        ta_grammar_symbol symbol = ta_node_symbol(&parent);
        if (symbol == TA_GRAMMAR_binding_target || symbol == TA_GRAMMAR_object_pattern || symbol == TA_GRAMMAR_array_pattern) continue;
        if (symbol == TA_GRAMMAR_pattern_property) {
            if (path->count == TA_HINT_MAX_DEPTH) return false;
            ta_syntax_node shorthand = parent, value = parent;
            if (ta_hint_cursor_field(&shorthand, TA_GRAMMAR_FIELD_shorthand) &&
                ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) path->defaulted = true;
            path->properties[path->count++] = parent;
            continue;
        }
        if (symbol == TA_GRAMMAR_pattern_element) {
            ta_syntax_node value = parent;
            if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) path->defaulted = true;
            value = parent;
            if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&value.storage) &&
                ta_node_symbol(&value) == TA_GRAMMAR_array_pattern) {
                if (path->count == TA_HINT_MAX_DEPTH) return false;
                path->properties[path->count++] = parent;
            }
            continue;
        }
        /* A rest parameter's annotation types the array it collects, made of the arguments. */
        if (symbol != TA_GRAMMAR_variable_declarator && symbol != TA_GRAMMAR_formal_parameter &&
            symbol != TA_GRAMMAR_rest_parameter && symbol != TA_GRAMMAR_for_in_of) return false;
        path->declaration = parent;
        return true;
    }
    return false;
}

/* The pattern's receiver shape after its enclosing properties/elements. A named step that no
 * declared field supplies may still come from an index signature or Record value shape. */
static ta_hint_shape ta_hint_project_binding(ta_hint_context *context, ta_hint_shape shape,
                                             const ta_hint_binding_path *path)
{
    for (uint32_t index = path->count; index != 0; --index) {
        ta_syntax_node key = path->properties[index - 1];
        if (ta_hint_pattern_element_node(ta_node_symbol(&key))) {
            shape = ta_hint_element_type(context, &shape, &key);
            if (shape.kind == TA_HINT_NONE) return shape;
            continue;
        }
        ta_syntax_node named;
        if (!ta_hint_pattern_property_key(&key, &named)) return (ta_hint_shape){0};
        ta_bytes name;
        if (!ta_hint_shape_key(context, &named, &name)) return (ta_hint_shape){0};
        ta_hint_search search = {.wanted = name, .ordinal = TA_RESOLVE_NONE};
        ta_hint_lookup_member(context, &shape, &search);
        if (search.has_value || search.ordinal != TA_RESOLVE_NONE) {
            shape = ta_hint_project_value(context, &search);
        } else {
            ta_hint_shape element = ta_hint_element_type(context, &shape, NULL);
            shape = element.kind != TA_HINT_NONE && element.keyed ? element : (ta_hint_shape){0};
        }
        if (shape.kind == TA_HINT_NONE) return shape;
    }
    return shape;
}

static ta_hint_shape ta_hint_binding_shape(ta_hint_context *context, uint32_t binding)
{
    if (binding >= context->resolved->binding_count || context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    if (entry->kind == TA_BIND_CLASS) {
        ta_syntax_node declaration;
        if (entry->assigned || entry->redeclared || !ta_hint_binding_node(context, binding, &declaration) ||
            !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declaration.storage) ||
            ta_node_symbol(&declaration) != TA_GRAMMAR_class_declaration) return (ta_hint_shape){0};
        return (ta_hint_shape){.node = declaration, .kind = TA_HINT_STATIC};
    }
    ta_syntax_node ident;
    if (!ta_hint_binding_node(context, binding, &ident)) return ta_hint_resolved_shape(context, entry->shape);
    ta_hint_binding_path path;
    if (!ta_hint_binding_path_read(&ident, &path)) return (ta_hint_shape){0};
    ta_syntax_node parent = path.declaration, type = parent;
    if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
        return ta_hint_project_binding(context, (ta_hint_shape){.node = type, .kind = TA_HINT_NODE}, &path);
    if (path.defaulted) return (ta_hint_shape){0};
    if (path.count == 0 && entry->shape != 0) {
        ta_hint_shape resolved = ta_hint_resolved_shape(context, entry->shape);
        if (resolved.kind != TA_HINT_NONE) {
            resolved.prediction_only = entry->assigned || entry->redeclared;
            return resolved;
        }
    }
    ta_grammar_symbol symbol = ta_node_symbol(&parent);
    if (symbol == TA_GRAMMAR_variable_declarator) {
        ta_syntax_node value = parent;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) {
            ++context->depth;
            ta_hint_shape result = ta_hint_expression(context, &value);
            --context->depth;
            /* An initializer predicts layout, but a reassigned unannotated binding no longer
             * promises even a constructor's explicit fields on the value it currently holds. */
            result.prediction_only = result.prediction_only || entry->assigned || entry->redeclared;
            return ta_hint_project_binding(context, result, &path);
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
            return ta_hint_project_binding(context, elem, &path);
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

/* An index expression's key domain: named/string keys by default, numeric literals, canonical
 * numeric strings, array pattern elements and number-typed identifiers as numeric keys. */
static bool ta_hint_index_numeric(ta_hint_context *context, const ta_syntax_node *index_node)
{
    if (index_node == NULL) return false;
    ta_syntax_node node = *index_node;
    if (ta_hint_pattern_element_node(ta_node_symbol(&node))) return true;
    if (!ta_hint_unwrap_paren(&node)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&node);
    if (symbol == TA_GRAMMAR_number) return true;
    uint32_t position;
    if (symbol == TA_GRAMMAR_string) return ta_hint_parse_index(context, &node, &position);
    if (symbol != TA_GRAMMAR_identifier) return false;
    uint32_t binding = ta_hint_ref_binding(context, &node);
    if (binding == TA_RESOLVE_NONE) return false;
    ta_hint_shape keys = ta_hint_binding_shape(context, binding);
    if (keys.kind != TA_HINT_NODE || keys.prediction_only || keys.alternate_count != 0) return false;
    ta_hint_field key = ta_hint_scalar_contract(context, &keys.node);
    return key.value_type == TA_NUMBER && !key.optional;
}

static ta_hint_shape ta_hint_element_type(ta_hint_context *context, const ta_hint_shape *shape,
                                          const ta_syntax_node *index_node)
{
    return ta_hint_element_type_domain(context, &(ta_hint_element_query){.shape = shape, .index_node = index_node,
        .wanted = ta_hint_index_numeric(context, index_node) ? TA_HINT_INDEX_NUMBER : TA_HINT_INDEX_STRING});
}

/* A reassigned function binding's inferred result predicts layouts, never contracts; its own
 * explicit return annotation remains its contract. */
static ta_hint_shape ta_hint_callee_result(ta_hint_context *context, const ta_syntax_node *func,
                                           const ta_resolved_binding *entry)
{
    ta_hint_shape shape = ta_hint_function_return(context, func);
    if (!entry->assigned && !entry->redeclared) return shape;
    ta_syntax_node ret = *func;
    bool annotated = ta_node_symbol(func) == TA_GRAMMAR_function_type ||
        (ta_hint_cursor_field(&ret, TA_GRAMMAR_FIELD_return_type) &&
         ta_node_symbol(&ret) == TA_GRAMMAR_return_type_annotation);
    if (!annotated) shape.prediction_only = true;
    return shape;
}

/* A type node's return shape when it is a function type, after transparent wrappers and local
 * non-generic function-type aliases, or a linked imported FUNCTION summary. */
static ta_hint_shape ta_hint_function_type_return(ta_hint_context *context, ta_syntax_node node)
{
    for (uint32_t depth = 0; depth < TA_HINT_MAX_DEPTH; ++depth) {
        while (ta_node_symbol(&node) == TA_GRAMMAR_type ||
               ta_node_symbol(&node) == TA_GRAMMAR_conditional_or_type ||
               ta_node_symbol(&node) == TA_GRAMMAR_union_type ||
               ta_node_symbol(&node) == TA_GRAMMAR_intersection_type ||
               ta_node_symbol(&node) == TA_GRAMMAR_primary_type ||
               ta_node_symbol(&node) == TA_GRAMMAR_primary_type_head) {
            if (!ta_hint_only_child(&node)) break;
        }
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (symbol == TA_GRAMMAR_function_type) return ta_hint_function_return(context, &node);
        if (symbol != TA_GRAMMAR_type_identifier) return (ta_hint_shape){0};
        ta_hint_type_name found = ta_hint_lexical_type_name(context, &node);
        if (found.kind == TA_HINT_TYPE_ALIAS) {
            ta_syntax_node parameters = found.declaration, value = found.declaration;
            if ((ta_hint_cursor_field(&parameters, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&parameters)) ||
                !ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) return (ta_hint_shape){0};
            node = value;
            continue;
        }
        if (found.kind != TA_HINT_TYPE_NONE) return (ta_hint_shape){0};
        const ta_ts_summary *summary = ta_hint_imported_summary(context, &node);
        if (summary != NULL && summary->kind == TA_TS_SUMMARY_FUNCTION && summary->element != NULL)
            return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = summary->element,
                .optional = summary->optional || summary->element->optional};
        return (ta_hint_shape){0};
    }
    return (ta_hint_shape){0};
}

/* The result shape of a value that is itself a function type, either a syntax function type or
 * a linked FUNCTION summary preserved through a callback value. */
static ta_hint_shape ta_hint_function_result(ta_hint_context *context, ta_hint_shape shape)
{
    if (shape.kind == TA_HINT_NODE) return ta_hint_function_type_return(context, shape.node);
    if (shape.kind == TA_HINT_SUMMARY && shape.summary != NULL &&
        shape.summary->kind == TA_TS_SUMMARY_FUNCTION && shape.summary->element != NULL) {
        return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = shape.summary->element,
            .optional = shape.optional || shape.summary->element->optional};
    }
    return (ta_hint_shape){0};
}

/* A local function's retained result summary, read by resolved binding and function identity. */
static const ta_ts_summary *ta_hint_function_summary(const ta_hint_context *context, uint32_t binding)
{
    if (context->facts == NULL || context->resolved == NULL || context->facts->tree_facts == NULL ||
        context->resolved->flow.binding_function == NULL) return NULL;
    uint32_t target = ta_resolve_alias_target(context->resolved, binding);
    if (target == TA_RESOLVE_NONE || target >= context->resolved->binding_count) return NULL;
    const ta_resolved_binding *entry = &context->resolved->bindings[target];
    if (entry->assigned || entry->redeclared) return NULL;
    uint32_t function = context->resolved->flow.binding_function[target];
    if (function == TA_RESOLVE_NONE) return NULL;
    const ta_ts_annotation *result = ta_tree_function_result(context->facts->tree_facts, function,
        context->resolved->function_count);
    return result != NULL ? result->summary : NULL;
}

/* A function value's retained FUNCTION summary when the return type is a function type
 * (including a type alias), else no shape so the syntax path can answer. */
static ta_hint_shape ta_hint_function_summary_shape(const ta_hint_context *context, uint32_t binding)
{
    const ta_ts_summary *summary = ta_hint_function_summary(context, binding);
    if (summary == NULL || summary->kind != TA_TS_SUMMARY_FUNCTION) return (ta_hint_shape){0};
    return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = summary, .optional = summary->optional};
}

static ta_hint_shape ta_hint_callee_return(ta_hint_context *context, const ta_syntax_node *head)
{
    if (ta_node_symbol(head) != TA_GRAMMAR_identifier) {
        ta_hint_shape shape = ta_hint_expression(context, head);
        return ta_hint_function_result(context, shape);
    }
    uint32_t binding = ta_hint_ref_binding(context, head);
    if (binding == TA_RESOLVE_NONE) return (ta_hint_shape){0};
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    if (entry->kind == TA_BIND_IMPORT) {
        if (context->facts != NULL)
            for (const ta_ts_annotation *linked = context->facts->annotations; linked != NULL; linked = linked->next)
                if (linked->imported && linked->owner == entry->start && linked->summary != NULL)
                    return (ta_hint_shape){.kind = TA_HINT_SUMMARY, .summary = linked->summary,
                        .optional = linked->summary->optional};
        return (ta_hint_shape){0};
    }
    if (!entry->assigned && !entry->redeclared) {
        ta_hint_shape summary = ta_hint_function_summary_shape(context, binding);
        if (summary.kind != TA_HINT_NONE) return summary;
    }
    ta_syntax_node ident;
    if (!ta_hint_binding_node(context, binding, &ident)) return (ta_hint_shape){0};
    ta_syntax_node parent = ident;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(&parent);
    if (symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression)
        return ta_hint_callee_result(context, &parent, entry);
    ta_hint_binding_path path;
    bool bound = symbol == TA_GRAMMAR_variable_declarator;
    if (symbol == TA_GRAMMAR_binding_target || symbol == TA_GRAMMAR_object_pattern || symbol == TA_GRAMMAR_array_pattern) {
        if (!ta_hint_binding_path_read(&ident, &path)) return (ta_hint_shape){0};
        parent = path.declaration;
        symbol = ta_node_symbol(&parent);
        bound = path.count == 0 && !path.defaulted;
    }
    if (symbol == TA_GRAMMAR_variable_declarator && bound) {
        ta_syntax_node type = parent;
        bool typed = ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type);
        if (typed) typed = ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type);
        ta_hint_shape declared = typed ? ta_hint_function_type_return(context, type) : (ta_hint_shape){0};
        ta_syntax_node value = parent;
        if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) {
            ta_grammar_symbol vsym = ta_node_symbol(&value);
            if (vsym == TA_GRAMMAR_arrow_function || vsym == TA_GRAMMAR_function_expression) {
                if (entry->assigned || entry->redeclared) {
                    if (declared.kind != TA_HINT_NONE) return declared;
                    if (typed) {
                        ta_hint_shape stale = ta_hint_function_return(context, &value);
                        stale.prediction_only = true;
                        return stale;
                    }
                }
                return ta_hint_callee_result(context, &value, entry);
            }
            if (declared.kind == TA_HINT_NONE && !entry->assigned && !entry->redeclared) {
                ++context->depth;
                ta_hint_shape shape = ta_hint_expression(context, &value);
                --context->depth;
                ta_hint_shape result = ta_hint_function_result(context, shape);
                if (result.kind != TA_HINT_NONE) return result;
            }
        }
        if (declared.kind != TA_HINT_NONE) return declared;
    }
    if (entry->kind == TA_BIND_PARAMETER) {
        ta_hint_shape pshape = ta_hint_binding_shape(context, binding);
        return ta_hint_function_result(context, pshape);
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
                } else {
                    shape = ta_hint_project_value(context, &search);
                }
            } else if (psym == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
                ta_syntax_node index_node = tail;
                const ta_syntax_node *index_ptr = ta_hint_cursor_field(&index_node, TA_GRAMMAR_FIELD_index)
                    ? &index_node : NULL;
                ta_syntax_node key = index_node;
                ta_bytes name;
                if (index_ptr != NULL && ta_hint_unwrap_paren(&key) && ta_node_symbol(&key) == TA_GRAMMAR_string &&
                    ta_hint_shape_key(context, &key, &name)) {
                    ta_hint_search search = {.wanted = name, .ordinal = TA_RESOLVE_NONE};
                    ta_hint_lookup_member(context, &shape, &search);
                    shape = ta_hint_project_value(context, &search);
                } else shape = ta_hint_element_type(context, &shape, index_ptr);
            } else if (psym == TA_GRAMMAR_arguments) {
                shape = ta_hint_function_result(context, shape);
                if (shape.kind == TA_HINT_NONE) return shape;
            } else {
                return (ta_hint_shape){0};
            }
        }
        if (!ta_hint_cursor_next(tail.syntax, cursor)) break;
    }
    return shape;
}

/* The instance this (or super, at node) stands for in a class's methods, accessors, constructor
 * and instance field initializers, including their arrows: the class; none elsewhere. */
static ta_hint_shape ta_hint_this_shape(const ta_syntax_node *node)
{
    ta_syntax_node owner = *node;
    while (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&owner.storage)) {
        ta_grammar_symbol enclosing = ta_node_symbol(&owner);
        if (enclosing == TA_GRAMMAR_function_declaration || enclosing == TA_GRAMMAR_function_expression)
            return (ta_hint_shape){0};
        if (enclosing == TA_GRAMMAR_method_definition) {
            ta_syntax_node parent = owner;
            if (ta_hint_has_token(&owner, TA_GRAMMAR_kw_static) ||
                !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) ||
                ta_node_symbol(&parent) != TA_GRAMMAR_class_body)
                return (ta_hint_shape){0};
        }
        if (enclosing == TA_GRAMMAR_class_static_block ||
            (enclosing == TA_GRAMMAR_field_definition && ta_hint_has_token(&owner, TA_GRAMMAR_kw_static)))
            return (ta_hint_shape){0};
        if (enclosing == TA_GRAMMAR_class_declaration || enclosing == TA_GRAMMAR_class_expression)
            return (ta_hint_shape){.node = owner, .kind = TA_HINT_NODE};
    }
    return (ta_hint_shape){0};
}

static ta_hint_shape ta_hint_expression(ta_hint_context *context, const ta_syntax_node *node)
{
    if (context->depth >= TA_HINT_MAX_DEPTH) return (ta_hint_shape){0};
    ta_grammar_symbol symbol = ta_node_symbol(node);
    if (symbol == TA_GRAMMAR_new_expression) {
        ta_syntax_node constructor = *node;
        if (!ta_hint_cursor_field(&constructor, TA_GRAMMAR_FIELD_constructor) ||
            ta_node_symbol(&constructor) != TA_GRAMMAR_identifier) return (ta_hint_shape){0};
        uint32_t binding = ta_hint_ref_binding(context, &constructor);
        if (binding == TA_RESOLVE_NONE || context->resolved->bindings[binding].assigned ||
            context->resolved->bindings[binding].redeclared) return (ta_hint_shape){0};
        ta_syntax_node declaration;
        if (!ta_hint_binding_node(context, binding, &declaration) ||
            !tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&declaration.storage)) return (ta_hint_shape){0};
        if (ta_node_symbol(&declaration) == TA_GRAMMAR_class_declaration)
            return (ta_hint_shape){.node = declaration, .kind = TA_HINT_NODE};
        if (ta_node_symbol(&declaration) == TA_GRAMMAR_variable_declarator &&
            ta_hint_cursor_field(&declaration, TA_GRAMMAR_FIELD_value) &&
            ta_node_symbol(&declaration) == TA_GRAMMAR_class_expression)
            return (ta_hint_shape){.node = declaration, .kind = TA_HINT_NODE};
        return (ta_hint_shape){0};
    }
    if (symbol == TA_GRAMMAR_kw_this) return ta_hint_this_shape(node);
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

/* Scalar contracts from TypeScript annotations. One reader serves every position that has a
 * contract: parameters and locals (resolve.c), results (ta_function_signature), and the fields,
 * elements and keys the member queries below read. Parameters and locals are classified during
 * resolve, before lower-tree-enum.c evaluates enums, so an enum is read from its syntax here. */
enum {
    /* The nodes an enum's lookup and its initializers may visit before the annotation gives no
     * contract: a larger enum is a missed check, never a wrong one. */
    TA_HINT_ENUM_STEPS = 4096,
};

typedef struct {
    const ta_hint_context *context;
    ta_syntax_node scope; /* The program or block whose statements declare the enum. */
    ta_bytes name;
    uint32_t budget;
} ta_hint_enum_reading;

/* A statement as an enum declaration: through export, the declaration wrapper and declare.
 * ambient is set for `declare enum`, whose members a non-const enum reads at run time. */
static bool ta_hint_enum_statement(ta_syntax_node *statement, bool *ambient)
{
    *ambient = false;
    for (uint32_t step = 0; step < 4; ++step) {
        ta_grammar_symbol symbol = ta_node_symbol(statement);
        if (symbol == TA_GRAMMAR_enum_declaration) return true;
        if (symbol == TA_GRAMMAR_ambient_declaration) *ambient = true;
        else if (symbol != TA_GRAMMAR_export_statement && symbol != TA_GRAMMAR_declaration) return false;
        ta_syntax_node child = *statement;
        bool found = false;
        for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
            ta_grammar_symbol inner = ta_node_symbol(&child);
            if (inner == TA_GRAMMAR_enum_declaration || inner == TA_GRAMMAR_declaration ||
                inner == TA_GRAMMAR_ambient_declaration) {
                found = true;
                break;
            }
        }
        if (!found) return false;
        *statement = child;
    }
    return false;
}

static bool ta_hint_enum_named(const ta_hint_enum_reading *reading, const ta_syntax_node *declaration)
{
    ta_syntax_node name = *declaration;
    return ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name) && ta_resolve_same_name(ta_hint_text(reading->context, &name), reading->name);
}

/* Whether the mapped-type clause of scope (or the clause itself) binds name as a type variable. */
static bool ta_hint_mapped_binder(const ta_hint_context *context, const ta_syntax_node *scope, ta_bytes name)
{
    ta_syntax_node clause = *scope;
    if (ta_node_symbol(scope) == TA_GRAMMAR_index_signature) {
        ta_syntax_node child = *scope;
        bool found = false;
        for (bool more = ta_node_first(&child); more; more = ta_node_next(&child))
            if (ta_node_symbol(&child) == TA_GRAMMAR_mapped_type_clause) {
                clause = child;
                found = true;
                break;
            }
        if (!found) return false;
    } else if (ta_node_symbol(scope) != TA_GRAMMAR_mapped_type_clause) return false;
    ta_syntax_node binder = clause;
    if (!ta_hint_cursor_field(&binder, TA_GRAMMAR_FIELD_name)) return false;
    return ta_resolve_same_name(ta_hint_text(context, &binder), name);
}

/* The declarations of name in one lexical type scope. A name declared twice in the scope is
 * ambiguous; a single type alias, interface/class or enum declaration names what the scope binds. */
static ta_hint_type_name ta_hint_scope_type_name(const ta_hint_context *context, const ta_syntax_node *scope, ta_bytes name)
{
    ta_hint_type_name result = {.kind = TA_HINT_TYPE_NONE, .scope = *scope};
    ta_hint_enum_reading reading = {.context = context, .scope = *scope, .name = name, .budget = TA_HINT_ENUM_STEPS};
    ta_node_walk walk;
    ta_walk_begin(&walk, scope);
    uint32_t types = 0, enums = 0;
    ta_syntax_node declaration = *scope;
    while (ta_hint_scope_next(&walk)) {
        ta_syntax_node candidate = walk.node, declared = walk.node;
        bool ambient;
        if (ta_hint_enum_statement(&candidate, &ambient)) {
            if (ta_hint_enum_named(&reading, &candidate)) {
                declaration = candidate;
                ++enums;
            }
            continue;
        }
        if (!ta_hint_declaration(&declared)) continue;
        ta_grammar_symbol symbol = ta_node_symbol(&declared);
        if (symbol != TA_GRAMMAR_interface_declaration && symbol != TA_GRAMMAR_type_alias_declaration &&
            symbol != TA_GRAMMAR_class_declaration) continue;
        ta_syntax_node decl_name = declared;
        if (!ta_hint_cursor_field(&decl_name, TA_GRAMMAR_FIELD_name) ||
            !ta_resolve_same_name(ta_hint_text(context, &decl_name), name)) continue;
        declaration = declared;
        ++types;
    }
    if (types == 0 && enums == 0) return result;
    if (types == 0) {
        result.kind = TA_HINT_TYPE_ENUM;
        result.declaration = declaration;
        return result;
    }
    if (types != 1 || enums != 0) {
        result.kind = TA_HINT_TYPE_AMBIGUOUS;
        return result;
    }
    result.declaration = declaration;
    result.kind = ta_node_symbol(&declaration) == TA_GRAMMAR_type_alias_declaration ?
        TA_HINT_TYPE_ALIAS : TA_HINT_TYPE_DECLARATION;
    return result;
}

/* The nearest lexical type-name binding for a use at at: type parameters and mapped binders shadow
 * declarations, and the nearest program, statement-block or switch-body declaration shadows outer
 * scopes even when a nearer scope declares only a different kind of type. */
static ta_hint_type_name ta_hint_lexical_type_name(const ta_hint_context *context, const ta_syntax_node *at)
{
    ta_hint_type_name none = {.kind = TA_HINT_TYPE_NONE};
    ta_bytes name = ta_hint_text(context, at);
    ta_syntax_node scope = *at;
    do {
        ta_syntax_node parameters = scope;
        if (ta_hint_cursor_field(&parameters, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&parameters)) {
            do {
                ta_syntax_node parameter_name = parameters;
                if (ta_node_symbol(&parameters) == TA_GRAMMAR_type_parameter &&
                    ta_hint_cursor_field(&parameter_name, TA_GRAMMAR_FIELD_name) &&
                    ta_resolve_same_name(ta_hint_text(context, &parameter_name), name))
                    return (ta_hint_type_name){.kind = TA_HINT_TYPE_SHADOW, .declaration = parameters, .scope = scope};
            } while (ta_node_next(&parameters));
        }
        if (ta_hint_mapped_binder(context, &scope, name))
            return (ta_hint_type_name){.kind = TA_HINT_TYPE_SHADOW, .declaration = scope, .scope = scope};
        ta_grammar_symbol symbol = ta_node_symbol(&scope);
        if (symbol == TA_GRAMMAR_program || symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_switch_body) {
            ta_hint_type_name found = ta_hint_scope_type_name(context, &scope, name);
            if (found.kind != TA_HINT_TYPE_NONE) return found;
        }
    } while (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&scope.storage));
    return none;
}

static bool ta_hint_enum_const(const ta_syntax_node *declaration)
{
    ta_syntax_node first = *declaration;
    return ta_node_first(&first) && ta_node_symbol(&first) == TA_GRAMMAR_kw_const;
}

/* Whether a member named name precedes the byte before in the enum's declarations. */
static bool ta_hint_enum_earlier(ta_hint_enum_reading *reading, ta_bytes name, uint32_t before)
{
    ta_node_walk walk;
    ta_walk_begin(&walk, &reading->scope);
    while (ta_hint_scope_next(&walk)) {
        if (reading->budget-- == 0) return false;
        ta_syntax_node statement = walk.node, declaration = statement, body;
        bool ambient;
        if (ta_node_start(&statement) >= before) return false;
        if (!ta_hint_enum_statement(&declaration, &ambient) || !ta_hint_enum_named(reading, &declaration)) continue;
        body = declaration;
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body)) continue;
        for (bool member = ta_node_first(&body); member; member = ta_node_next(&body)) {
            if (reading->budget-- == 0) return false;
            if (ta_node_symbol(&body) != TA_GRAMMAR_enum_member || ta_node_start(&body) >= before) continue;
            ta_syntax_node key = body;
            ta_bytes text;
            if (ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_name) && ta_hint_shape_key(reading->context, &key, &text) &&
                ta_equal(text, name)) return true;
        }
    }
    return false;
}

/* An operator an enum's constant arithmetic reads (lower-tree-enum.c's ta_enum_operate and its
 * unary minus, plus and complement), or a parenthesis. */
static bool ta_hint_enum_operator(ta_bytes text)
{
    static const char *const operators[] = {"+", "-", "~", "*", "/", "%", "**", "<<", ">>", ">>>", "&", "|", "^", "(", ")"};
    for (size_t at = 0; at < sizeof operators / sizeof operators[0]; ++at)
        if (ta_equal(text, ta_text(operators[at]))) return true;
    return false;
}

/* An initializer's scalar: a string literal or a reference to an earlier member stands alone; a
 * number is any arithmetic over numbers and earlier members. so_far is the members' scalar
 * before this one. 0 for anything else: a call, another enum's member, a template, a bigint. */
static uint8_t ta_hint_enum_value(ta_hint_enum_reading *reading, const ta_syntax_node *value, uint8_t so_far)
{
    ta_syntax_node node = *value;
    while (ta_node_symbol(&node) == TA_GRAMMAR_parenthesized_expression) {
        if (reading->budget-- == 0 || !ta_node_first(&node) || !ta_node_next(&node)) return 0;
    }
    ta_grammar_symbol symbol = ta_node_symbol(&node);
    if (symbol == TA_GRAMMAR_string) return TA_STRING;
    if (symbol == TA_GRAMMAR_identifier)
        return so_far != 0 && ta_hint_enum_earlier(reading, ta_hint_text(reading->context, &node), ta_node_start(&node)) ? so_far : 0;
    /* Every node under the initializer, depth first, with the cursor alone. */
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&node.storage;
    uint32_t depth = 0;
    for (;;) {
        if (reading->budget-- == 0) return 0;
        ta_grammar_symbol at = ta_node_symbol(&node);
        bool descend = false;
        if (at == TA_GRAMMAR_number) {
            ta_bytes text = ta_hint_text(reading->context, &node);
            if (text.length == 0 || text.data[text.length - 1] == 'n') return 0;
        } else if (at == TA_GRAMMAR_identifier) {
            if (so_far != TA_NUMBER || !ta_hint_enum_earlier(reading, ta_hint_text(reading->context, &node), ta_node_start(&node))) return 0;
        } else if (at == TA_GRAMMAR_parenthesized_expression || at == TA_GRAMMAR_prefixed_unary_expression ||
                   at == TA_GRAMMAR_bitwise_or_expression || at == TA_GRAMMAR_bitwise_xor_expression ||
                   at == TA_GRAMMAR_bitwise_and_expression || at == TA_GRAMMAR_shift_expression ||
                   at == TA_GRAMMAR_additive_expression || at == TA_GRAMMAR_multiplicative_expression ||
                   at == TA_GRAMMAR_exponent_expression || at == TA_GRAMMAR_unary_minus || at == TA_GRAMMAR_unary_plus) {
            descend = true;
        } else if (!ta_trivia_symbol(at)) {
            tinyparse_tree_cursor_storage probe = node.storage;
            if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&probe) ||
                !ta_hint_enum_operator(ta_hint_text(reading->context, &node))) return 0;
        }
        if (descend && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        for (;;) {
            if (depth == 0) return TA_NUMBER;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            if (!tinyparse_tree_cursor_goto_parent(cursor)) return 0;
            --depth;
        }
    }
}

/* The scalar every member of the enum declared in the reading's scope shares: TA_NUMBER, TA_STRING
 * or 0, under the same rules lower-tree-enum.c evaluates them by. */
static uint8_t ta_hint_enum_scalar(ta_hint_enum_reading *reading)
{
    uint8_t kind = 0;
    ta_node_walk walk;
    ta_walk_begin(&walk, &reading->scope);
    while (ta_hint_scope_next(&walk)) {
        if (reading->budget-- == 0) return 0;
        ta_syntax_node declaration = walk.node, body;
        bool ambient;
        if (!ta_hint_enum_statement(&declaration, &ambient) || !ta_hint_enum_named(reading, &declaration)) continue;
        if (ambient && !ta_hint_enum_const(&declaration)) return 0;
        body = declaration;
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body)) return 0;
        for (bool member = ta_node_first(&body); member; member = ta_node_next(&body)) {
            if (reading->budget-- == 0) return 0;
            if (ta_node_symbol(&body) != TA_GRAMMAR_enum_member) continue;
            ta_syntax_node value = body;
            uint8_t scalar = TA_NUMBER; /* A member without an initializer counts on from a number. */
            if (ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) scalar = ta_hint_enum_value(reading, &value, kind);
            else if (kind == TA_STRING) return 0;
            if (scalar == 0 || (kind != 0 && scalar != kind)) return 0;
            kind = scalar;
        }
    }
    return kind;
}

typedef enum { TA_HINT_NAME_NONE, TA_HINT_NAME_ALIAS, TA_HINT_NAME_ENUM, TA_HINT_NAME_REFERENCE } ta_hint_name_kind;
typedef struct { ta_syntax_node alias; uint8_t scalar, parameter; } ta_hint_named;

/* Only a parameter declared by this summary can be substituted by ordinal. A surrounding
 * function's first parameter and a nested interface's first parameter are unrelated. */
static ta_hint_name_kind ta_hint_scalar_name(const ta_hint_context *context, const ta_syntax_node *at, ta_hint_named *out)
{
    ta_hint_type_name found = ta_hint_lexical_type_name(context, at);
    if (found.kind == TA_HINT_TYPE_NONE) return TA_HINT_NAME_REFERENCE;
    if (found.kind == TA_HINT_TYPE_SHADOW && context->summary_owner &&
        ta_node_start(&found.scope) == ta_node_start(context->summary_owner) &&
        ta_node_symbol(&found.declaration) == TA_GRAMMAR_type_parameter) {
        out->parameter = ta_hint_type_parameter_ordinal(&found.declaration);
        return out->parameter ? TA_HINT_NAME_REFERENCE : TA_HINT_NAME_NONE;
    }
    if (found.kind == TA_HINT_TYPE_ALIAS) {
        ta_syntax_node alias = found.declaration;
        if (!ta_hint_cursor_field(&alias, TA_GRAMMAR_FIELD_value)) return TA_HINT_NAME_NONE;
        out->alias = alias;
        return TA_HINT_NAME_ALIAS;
    }
    if (found.kind != TA_HINT_TYPE_ENUM) return TA_HINT_NAME_NONE;
    ta_hint_enum_reading reading = {.context = context, .scope = found.scope, .name = ta_hint_text(context, at),
        .budget = TA_HINT_ENUM_STEPS};
    out->scalar = ta_hint_enum_scalar(&reading);
    return out->scalar == 0 ? TA_HINT_NAME_NONE : TA_HINT_NAME_ENUM;
}

/* An annotation's scalar contract: number, boolean or string, through aliases, enums whose
 * members share one, literal types of one tag and unions of them; optional when undefined is one
 * of the union's members. A union of two tags, null, an object, a type parameter, an intersection
 * (a brand) or a generic gives none. The contract checks the tag, never a literal's value. */
static ta_hint_field ta_hint_read_scalar(const ta_hint_context *context, const ta_syntax_node *type, ta_ts_field *symbolic)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    ta_hint_field result = none;
    ta_bytes reference = {0};
    uint8_t parameter = 0;
    ta_hint_stack stack = {.nodes = {*type}, .depth = 1};
    for (uint32_t budget = TA_HINT_SHAPE_STEPS; stack.depth != 0; --budget) {
        if (budget == 0) return none;
        ta_syntax_node node = stack.nodes[--stack.depth];
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        ta_bytes text = ta_hint_text(context, &node);
        uint8_t scalar = 0;
        if (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_type_identifier) {
            if (ta_equal(text, ta_text("number"))) scalar = TA_NUMBER;
            else if (ta_equal(text, ta_text("boolean"))) scalar = TA_BOOLEAN;
            else if (ta_equal(text, ta_text("string"))) scalar = TA_STRING;
        }
        if (scalar == 0 && symbol == TA_GRAMMAR_literal_type) {
            ta_syntax_node literal = node;
            if (ta_equal(text, ta_text("true")) || ta_equal(text, ta_text("false"))) scalar = TA_BOOLEAN;
            else if (ta_node_first(&literal)) {
                if (ta_node_symbol(&literal) == TA_GRAMMAR_string) scalar = TA_STRING;
                else if (ta_node_symbol(&literal) == TA_GRAMMAR_number && text.length != 0 &&
                    text.data[text.length - 1] != 'n') scalar = TA_NUMBER;
            }
        }
        if (scalar == 0 && symbol == TA_GRAMMAR_type_identifier && !ta_equal(text, ta_text("undefined"))) {
            ta_hint_named named = {0};
            ta_hint_name_kind kind = ta_hint_scalar_name(context, &node, &named);
            if (kind == TA_HINT_NAME_REFERENCE && symbolic && !reference.length && !result.value_type) {
                reference = text;
                parameter = named.parameter;
                continue;
            }
            if (kind == TA_HINT_NAME_ENUM) scalar = named.scalar;
            else if (kind == TA_HINT_NAME_ALIAS) {
                if (!ta_hint_push(&stack, &named.alias)) return none;
                continue;
            } else return none;
        }
        if (scalar != 0) {
            if (reference.length || (result.value_type != 0 && result.value_type != scalar)) return none;
            result.value_type = scalar;
            continue;
        }
        if ((symbol == TA_GRAMMAR_type_identifier || symbol == TA_GRAMMAR_predefined_type ||
             symbol == TA_GRAMMAR_literal_type || symbol == TA_GRAMMAR_kw_undefined) && ta_equal(text, ta_text("undefined"))) {
            result.optional = true;
            continue;
        }
        if (symbol == TA_GRAMMAR_union_type) {
            ta_syntax_node member = node;
            for (bool more = ta_node_first(&member); more; more = ta_node_next(&member))
                if (ta_node_symbol(&member) == TA_GRAMMAR_intersection_type && !ta_hint_push(&stack, &member)) return none;
            continue;
        }
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_intersection_type || symbol == TA_GRAMMAR_primary_type ||
            symbol == TA_GRAMMAR_primary_type_head) {
            if (!ta_hint_only_child(&node) || !ta_hint_push(&stack, &node)) return none;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node member = node;
            bool found = false;
            for (bool more = ta_node_first(&member); more; more = ta_node_next(&member))
                if (ta_node_symbol(&member) == TA_GRAMMAR_type) {
                    found = ta_hint_push(&stack, &member);
                    break;
                }
            if (found) continue;
        }
        return none;
    }
    if (symbolic) {
        symbolic->alias = reference;
        symbolic->parameter = parameter;
    }
    return result;
}

static ta_hint_field ta_hint_scalar_contract(const ta_hint_context *context, const ta_syntax_node *type)
{
    return ta_hint_read_scalar(context, type, NULL);
}

static uint8_t ta_hint_type_parameter_ordinal(const ta_syntax_node *parameter)
{
    ta_syntax_node parent = *parameter;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) ||
        ta_node_symbol(&parent) != TA_GRAMMAR_type_parameters) return 0;
    uint32_t ordinal = 0;
    ta_syntax_node child = parent;
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        if (ta_node_symbol(&child) != TA_GRAMMAR_type_parameter) continue;
        ++ordinal;
        if (ta_node_start(&child) == ta_node_start(parameter))
            return ordinal <= UINT8_MAX ? (uint8_t)ordinal : 0;
        if (ordinal >= UINT8_MAX) return 0;
    }
    return 0;
}

/* Unwraps the single-child type wrappers around an interface's or alias's object type. */
static bool ta_hint_summary_unwrap(ta_syntax_node *node)
{
    for (;;) {
        ta_grammar_symbol symbol = ta_node_symbol(node);
        if (symbol != TA_GRAMMAR_type && symbol != TA_GRAMMAR_conditional_or_type &&
            symbol != TA_GRAMMAR_union_type && symbol != TA_GRAMMAR_intersection_type &&
            symbol != TA_GRAMMAR_primary_type && symbol != TA_GRAMMAR_primary_type_head &&
            symbol != TA_GRAMMAR_parenthesized_type) return true;
        ta_syntax_node inner = *node;
        if (!ta_hint_only_child(&inner)) return false;
        *node = inner;
    }
}

static bool ta_hint_summary_object(const ta_hint_context *context, const ta_syntax_node *object, ta_hint_fields *built);

/* Unwraps type wrappers (not array brackets or generic arguments) to the node inside. */
static bool ta_hint_summary_inner(ta_syntax_node *node)
{
    for (uint32_t steps = 0; steps < TA_HINT_SHAPE_STEPS; ++steps) {
        ta_grammar_symbol symbol = ta_node_symbol(node);
        if (symbol == TA_GRAMMAR_readonly_type) {
            if (!ta_unwrap_readonly(node)) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node inner = *node;
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) { *node = inner; found = true; break; }
            if (!found) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_primary_type) {
            ta_syntax_node head;
            uint32_t dimensions;
            if (!ta_hint_primary_type_parts(*node, &head, &dimensions)) return false;
            if (dimensions != 0) return true;
            *node = head;
            continue;
        }
        if (symbol == TA_GRAMMAR_primary_type_head || symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_union_type || symbol == TA_GRAMMAR_intersection_type) {
            ta_syntax_node inner = *node;
            if (!ta_hint_only_child(&inner)) return false;
            *node = inner;
            continue;
        }
        return true;
    }
    return false;
}

static bool ta_hint_summary_element(const ta_hint_summary_target *target, ta_syntax_node node);

/* An array type from a primary type's head and [] dimensions: T[] or T[][]. */
static bool ta_hint_summary_dimensions(const ta_hint_summary_target *target, ta_syntax_node head, uint32_t dimensions)
{
    *target->summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = TA_ARRAY};
    if (dimensions == 1) return ta_hint_summary_element(target, head);
    if (target->arena == NULL) return true;
    ta_ts_summary *inner = ta_allocate(target->arena, sizeof *inner, _Alignof(ta_ts_summary));
    if (inner == NULL) return false;
    ta_hint_summary_target nested = {.context = target->context, .arena = target->arena, .summary = inner};
    if (!ta_hint_summary_dimensions(&nested, head, dimensions - 1)) return false;
    target->summary->element = inner;
    return true;
}

/* A collection type node: T[], Array<T>, ReadonlyArray<T>, readonly T[], Set<T>, Map<K, V>, ...;
 * built is false when the node is not a collection type. */
static bool ta_hint_summary_collection_node(const ta_hint_summary_target *target, ta_syntax_node node, bool *built)
{
    *built = false;
    for (uint32_t steps = 0; steps < TA_HINT_SHAPE_STEPS; ++steps) {
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type ||
            symbol == TA_GRAMMAR_primary_type_head || symbol == TA_GRAMMAR_union_type ||
            symbol == TA_GRAMMAR_intersection_type) {
            ta_syntax_node inner = node;
            if (!ta_hint_only_child(&inner)) return true;
            node = inner;
            continue;
        }
        if (symbol == TA_GRAMMAR_parenthesized_type) {
            ta_syntax_node inner = node;
            bool found = false;
            for (bool more = ta_node_first(&inner); more; more = ta_node_next(&inner))
                if (ta_node_symbol(&inner) == TA_GRAMMAR_type) { node = inner; found = true; break; }
            if (!found) return true;
            continue;
        }
        if (symbol == TA_GRAMMAR_readonly_type) {
            if (!ta_unwrap_readonly(&node)) return true;
            continue;
        }
        if (symbol == TA_GRAMMAR_primary_type) {
            ta_syntax_node head;
            uint32_t dimensions;
            if (!ta_hint_primary_type_parts(node, &head, &dimensions)) return true;
            if (dimensions == 0) {
                node = head;
                continue;
            }
            *built = true;
            return ta_hint_summary_dimensions(target, head, dimensions);
        }
        if (symbol == TA_GRAMMAR_generic_type) {
            ta_hint_collection_arguments collection;
            if (ta_hint_builtin_collection(target->context, node, &collection)) {
                *target->summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = collection.kind};
                *built = true;
                if (collection.kind == TA_ARRAY || collection.kind == TA_SET ||
                    collection.kind == TA_WEAK_REF || collection.kind == TA_WEAK_SET)
                    return ta_hint_summary_element(target, collection.arguments[0]);
                return true;
            }
            ta_syntax_node name = node;
            if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return true;
            ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &name);
            if (found.kind == TA_HINT_TYPE_ALIAS) {
                ta_syntax_node declaration = found.declaration, body = declaration;
                if (ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value) &&
                    ta_hint_bind_type_parameters(target->context, &declaration, &node)) {
                    bool ok = ta_hint_summary_collection_node(target, body, built);
                    --target->context->binding_count;
                    return ok;
                }
            }
            return true;
        }
        if (symbol == TA_GRAMMAR_tuple_type) {
            *target->summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_COLLECTION, .collection = TA_ARRAY};
            *built = true;
            return true;
        }
        return true;
    }
    return true;
}

/* The element summary of a collection: an inline collection, an object type or a scalar becomes a
 * stored summary; a named type is retained in the collection's alias until linked. */
static bool ta_hint_summary_element(const ta_hint_summary_target *target, ta_syntax_node node)
{
    ta_ts_summary nested = {0};
    ta_hint_summary_target nested_target = {.context = target->context, .arena = target->arena, .summary = &nested};
    bool built = false;
    if (!ta_hint_summary_collection_node(&nested_target, node, &built)) return false;
    if (built) {
        if (target->arena == NULL) return true;
        ta_ts_summary *stored = ta_allocate(target->arena, sizeof *stored, _Alignof(ta_ts_summary));
        if (stored == NULL) return false;
        *stored = nested;
        target->summary->element = stored;
        return true;
    }
    ta_syntax_node inner = node;
    if (!ta_hint_summary_inner(&inner)) {
        ta_hint_field scalar = ta_hint_read_scalar(target->context, &node, NULL);
        if (scalar.value_type != 0) {
            if (target->arena == NULL) return true;
            ta_ts_summary *stored = ta_allocate(target->arena, sizeof *stored, _Alignof(ta_ts_summary));
            if (stored == NULL) return false;
            *stored = (ta_ts_summary){.kind = TA_TS_SUMMARY_SCALAR, .type = scalar.value_type, .optional = scalar.optional};
            target->summary->element = stored;
        }
        return true;
    }
    ta_syntax_node bound;
    if (ta_hint_resolve_bound_type(target->context, inner, &bound)) inner = bound;
    ta_grammar_symbol symbol = ta_node_symbol(&inner);
    if (symbol == TA_GRAMMAR_object_type) {
        if (target->arena == NULL) return true;
        ta_hint_fields fields = {0};
        if (!ta_hint_summary_object(target->context, &inner, &fields)) return true;
        ta_ts_summary *stored = ta_allocate(target->arena, sizeof *stored, _Alignof(ta_ts_summary));
        if (stored == NULL) return false;
        *stored = (ta_ts_summary){.kind = TA_TS_SUMMARY_FIELDS, .count = (uint8_t)fields.count};
        if (fields.count != 0) {
            stored->fields = ta_allocate(target->arena, (size_t)fields.count * sizeof *stored->fields, _Alignof(ta_ts_field));
            if (stored->fields == NULL) return false;
            ta_copy(stored->fields, fields.fields, (size_t)fields.count * sizeof *stored->fields);
        }
        target->summary->element = stored;
        return true;
    }
    ta_hint_field scalar = ta_hint_read_scalar(target->context, &inner, NULL);
    if (scalar.value_type != 0) {
        if (target->arena == NULL) return true;
        ta_ts_summary *stored = ta_allocate(target->arena, sizeof *stored, _Alignof(ta_ts_summary));
        if (stored == NULL) return false;
        *stored = (ta_ts_summary){.kind = TA_TS_SUMMARY_SCALAR, .type = scalar.value_type, .optional = scalar.optional};
        target->summary->element = stored;
        return true;
    }
    if (symbol == TA_GRAMMAR_type_identifier) {
        ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &inner);
        if (found.kind == TA_HINT_TYPE_SHADOW) {
            if (target->context->summary_owner &&
                ta_node_start(&found.scope) == ta_node_start(target->context->summary_owner) &&
                ta_node_symbol(&found.declaration) == TA_GRAMMAR_type_parameter) {
                uint8_t ordinal = ta_hint_type_parameter_ordinal(&found.declaration);
                if (ordinal != 0) target->summary->parameter = ordinal;
            }
            return true;
        }
        ta_bytes name = ta_hint_text(target->context, &inner);
        if (name.length != 0) target->summary->alias = name;
    }
    return true;
}

/* A collection alias: T[], Array<T>, ReadonlyArray<T>, readonly T[], Set<T>, ...; a generic
 * alias keeps its type parameter references for use-site substitution. true with summary NONE when
 * the declaration is not such an alias, false only when the arena runs out. */
static bool ta_hint_summary_collection(const ta_hint_summary_target *target, const ta_syntax_node *declaration)
{
    ta_syntax_node body = *declaration;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value)) return true;
    bool built = false;
    if (!ta_hint_summary_collection_node(target, body, &built)) return false;
    if (!built) *target->summary = (ta_ts_summary){0};
    return true;
}

/* An alias declaration whose body applies another alias, local or imported, retains that
 * application and its argument summaries until module summaries link. */
static bool ta_hint_summary_application(const ta_hint_summary_target *target, const ta_syntax_node *declaration)
{
    ta_syntax_node body = *declaration;
    if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value)) return true;
    ta_syntax_node inner = body;
    if (!ta_hint_summary_inner(&inner)) return true;
    ta_grammar_symbol symbol = ta_node_symbol(&inner);
    ta_syntax_node arguments[2];
    ta_syntax_node reference = inner;
    uint32_t count = 0;
    ta_bytes name;
    if (symbol == TA_GRAMMAR_generic_type) {
        if (!ta_hint_cursor_field(&reference, TA_GRAMMAR_FIELD_name)) return true;
        name = ta_hint_text(target->context, &reference);
        count = ta_hint_type_arguments(&inner, arguments);
        if (count == 0 || count > 2) return true;
    } else if (symbol == TA_GRAMMAR_type_identifier) {
        name = ta_hint_text(target->context, &inner);
        if (name.length == 0) return true;
    } else return true;
    ta_hint_type_name found = ta_hint_lexical_type_name(target->context, &reference);
    if (found.kind != TA_HINT_TYPE_NONE && found.kind != TA_HINT_TYPE_ALIAS) return true;
    if (found.kind == TA_HINT_TYPE_ALIAS && target->context->summary_owner &&
        ta_node_start(&found.declaration) == ta_node_start(target->context->summary_owner)) return true;
    if (found.kind == TA_HINT_TYPE_NONE && !ta_result_imported_name(target->context, name)) return true;
    ta_ts_summary made = {.kind = TA_TS_SUMMARY_APPLICATION, .alias = name, .argument_count = (uint8_t)count};
    for (uint32_t index = 0; index < count; ++index) {
        if (!ta_result_argument_summary(target, arguments[index], &made.arguments[index])) return false;
        if (made.arguments[index] == NULL) return true;
    }
    *target->summary = made;
    return true;
}

/* An interface or object alias's named fields, in slot order. Any open or unsupported member makes
 * the whole summary unavailable rather than guessing an ordinal or a missing member. */
static bool ta_hint_summary_object(const ta_hint_context *context, const ta_syntax_node *object, ta_hint_fields *built)
{
    ta_syntax_node item = *object;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&item.storage;
    built->count = 0;
    if (!ta_hint_cursor_first(object->syntax, cursor)) return true;
    do {
        if (ta_node_symbol(&item) != TA_GRAMMAR_object_type_member) continue;
        ta_syntax_node entry = item;
        if (!ta_hint_only_child(&entry) || ta_node_symbol(&entry) != TA_GRAMMAR_property_signature) return false;
        ta_syntax_node key = entry;
        if (!ta_hint_cursor_field(&key, TA_GRAMMAR_FIELD_name)) return false;
        ta_bytes name;
        if (!ta_hint_shape_key(context, &key, &name) || built->count >= TA_LITERAL_FIELDS) return false;
        for (uint32_t index = 0; index < built->count; ++index)
            if (ta_resolve_same_name(built->fields[index].name, name)) return false;
        ta_ts_field field = {.name = name};
        ta_syntax_node type = entry;
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) {
            ta_hint_field contract = ta_hint_read_scalar(context, &type, &field);
            field.type = contract.value_type;
            field.optional = contract.optional;
        }
        ta_syntax_node token = entry;
        for (bool more = ta_node_first(&token); more; more = ta_node_next(&token))
            if (ta_node_symbol(&token) == TA_GRAMMAR_TOKEN_QUESTION ||
                ta_node_symbol(&token) == TA_GRAMMAR_TOKEN_QUESTION_COLON) field.optional = true;
        built->fields[built->count++] = field;
    } while (ta_hint_cursor_next(object->syntax, cursor));
    return true;
}

typedef struct {
    ta_syntax_node argument;
    ta_bytes name;
} ta_hint_shape_utility;

static bool ta_hint_shape_utility_at(const ta_hint_context *context, const ta_syntax_node *node,
                                     ta_hint_shape_utility *out)
{
    if (ta_node_symbol(node) != TA_GRAMMAR_generic_type) return false;
    ta_syntax_node name = *node;
    if (!ta_hint_cursor_field(&name, TA_GRAMMAR_FIELD_name)) return false;
    ta_bytes text = ta_hint_text(context, &name);
    if (!ta_shape_utility(text)) return false;
    ta_syntax_node declaration = name;
    if (ta_hint_find_type_decl(context, &name, &declaration) || ta_hint_imported_name(context, text)) return false;
    ta_syntax_node arguments[2];
    if (ta_hint_type_arguments(node, arguments) != 1) return false;
    out->argument = arguments[0];
    out->name = text;
    return true;
}

typedef struct {
    const ta_hint_context *context;
    ta_syntax_node node;
    uint8_t optional;
    bool seen;
} ta_hint_summary_wrap;

static bool ta_hint_summary_wrap_node(ta_hint_summary_wrap *wrap)
{
    for (uint32_t steps = 0; steps < TA_HINT_SHAPE_STEPS; ++steps) {
        if (!ta_hint_summary_inner(&wrap->node)) return false;
        ta_hint_shape_utility utility;
        if (!ta_hint_shape_utility_at(wrap->context, &wrap->node, &utility)) return true;
        if (wrap->optional == TA_TS_WRAPPER_NONE) {
            if (ta_equal(utility.name, ta_text("Partial"))) wrap->optional = TA_TS_WRAPPER_OPTIONAL;
            else if (ta_equal(utility.name, ta_text("Required"))) wrap->optional = TA_TS_WRAPPER_REQUIRED;
        }
        wrap->node = utility.argument;
        wrap->seen = true;
    }
    return false;
}

static void ta_hint_summary_apply_optional(ta_hint_fields *built, uint8_t optional)
{
    if (optional == TA_TS_WRAPPER_NONE) return;
    for (uint32_t index = 0; index < built->count; ++index)
        built->fields[index].optional = optional == TA_TS_WRAPPER_OPTIONAL;
}

typedef struct {
    const ta_hint_context *context;
    const ta_hint_summary_wrap *wrap;
    ta_ts_summary *summary;
    ta_hint_fields *built;
} ta_hint_summary_wrapped;

/* A named wrapper alias defers its fields until linking applies the wrapper to the target's
 * summary; an inline object type builds them here. */
static void ta_hint_summary_wrapped_fields(ta_hint_summary_wrapped *request)
{
    const ta_hint_summary_wrap *wrap = request->wrap;
    if (ta_node_symbol(&wrap->node) == TA_GRAMMAR_object_type) {
        if (!ta_hint_summary_object(request->context, &wrap->node, request->built)) return;
        ta_hint_summary_apply_optional(request->built, wrap->optional);
        *request->summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_FIELDS, .count = (uint8_t)request->built->count};
        return;
    }
    if (ta_node_symbol(&wrap->node) != TA_GRAMMAR_type_identifier) return;
    ta_bytes name = ta_hint_text(request->context, &wrap->node);
    ta_hint_type_name found = ta_hint_lexical_type_name(request->context, &wrap->node);
    if (found.kind != TA_HINT_TYPE_NONE) {
        /* A block-scoped or shadowing declaration is not the source-scope name the linker
         * resolves; leave it to the syntax path instead of linking a different type. */
        if (found.kind != TA_HINT_TYPE_ALIAS && found.kind != TA_HINT_TYPE_DECLARATION) return;
        const ta_ts_declaration *entry = request->context->facts == NULL ? NULL :
            ta_type_name_lookup(request->context->facts, name, ta_node_start(&wrap->node));
        /* Before the declaration walk records top-level types, the lexical scope already proves
         * the declaration is the source-scope name the linker resolves. */
        if (entry != NULL && entry->scope_end != 0) return;
        if (entry == NULL && ta_node_symbol(&found.scope) != TA_GRAMMAR_program) return;
    }
    if (name.length != 0)
        *request->summary = (ta_ts_summary){.kind = TA_TS_SUMMARY_APPLICATION, .alias = name, .wrapper = wrap->optional};
}

static bool ta_hint_summary_build(const ta_hint_summary_source *source, ta_ts_summary *summary, ta_hint_fields *built)
{
    ta_hint_context context = *source->context;
    context.summary_owner = source->node;
    context.binding_count = 0;
    ta_syntax_node node = *source->node;
    *summary = (ta_ts_summary){0};
    built->count = 0;
    ta_syntax_node body = node;
    if (ta_node_symbol(&node) == TA_GRAMMAR_interface_declaration) {
        ta_syntax_node child = node;
        if (ta_hint_cursor_first(child.syntax, (tinyparse_tree_cursor *)&child.storage)) {
            do {
                if (ta_node_symbol(&child) == TA_GRAMMAR_extends_type_clause) return true;
            } while (ta_hint_cursor_next(child.syntax, (tinyparse_tree_cursor *)&child.storage));
        }
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body)) return true;
    } else if (ta_node_symbol(&node) == TA_GRAMMAR_type_alias_declaration) {
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value)) return true;
    } else return true;
    ta_hint_summary_wrap wrap = {.context = &context, .node = body};
    if (!ta_hint_summary_wrap_node(&wrap)) {
        if (wrap.seen) return true;
    } else if (wrap.seen) {
        ta_hint_summary_wrapped request = {.context = &context, .wrap = &wrap, .summary = summary, .built = built};
        ta_hint_summary_wrapped_fields(&request);
        return true;
    }
    ta_ts_field reference = {0};
    ta_hint_field contract = ta_hint_read_scalar(&context, &body, &reference);
    if (contract.value_type != 0) {
        summary->kind = TA_TS_SUMMARY_SCALAR;
        summary->type = contract.value_type;
        summary->optional = contract.optional;
    } else if (reference.alias.length || (ta_hint_summary_unwrap(&body) && ta_node_symbol(&body) == TA_GRAMMAR_type_identifier)) {
        summary->kind = TA_TS_SUMMARY_ALIAS;
        summary->alias = reference.alias.length ? reference.alias : ta_hint_text(&context, &body);
        summary->optional = contract.optional;
        summary->parameter = reference.parameter;
    } else if (ta_node_symbol(&body) == TA_GRAMMAR_object_type && ta_hint_summary_object(&context, &body, built)) {
        summary->kind = TA_TS_SUMMARY_FIELDS;
        summary->count = (uint8_t)built->count;
    } else {
        ta_hint_summary_target target = {.context = &context, .arena = source->arena, .summary = summary};
        if (!ta_hint_summary_collection(&target, &node)) return false;
        if (summary->kind == TA_TS_SUMMARY_NONE && !ta_hint_summary_application(&target, &node)) return false;
    }
    return true;
}

bool ta_hint_type_summary(const ta_hint_summary_request *request, ta_ts_summary *summary)
{
    if (request == NULL || request->tree == NULL || request->node == NULL || request->arena == NULL || summary == NULL) return false;
    const ta_source_tree *tree = request->tree;
    ta_hint_context context = {.syntax = tree->syntax, .text = tree->text, .facts = tree->facts};
    ta_syntax_node node = {tree->syntax, *request->node};
    ta_hint_fields built = {0};
    ta_hint_summary_source source = {&context, &node, request->arena};
    if (!ta_hint_summary_build(&source, summary, &built)) return false;
    if (summary->kind == TA_TS_SUMMARY_NONE && ta_node_symbol(&node) == TA_GRAMMAR_type_alias_declaration) {
        ta_hint_summary_target target = {.context = &context, .arena = request->arena, .summary = NULL};
        ta_result_query query = {.target = &target, .depth = 0};
        ta_ts_summary *made = NULL;
        if (!ta_result_declaration_summary(&query, node, &made)) return false;
        if (made != NULL) *summary = *made;
    }
    if (summary->kind != TA_TS_SUMMARY_FIELDS) {
        summary->fields = NULL;
        return true;
    }
    /* Collection element summaries are already stored in the arena by ta_hint_summary_build. */
    ta_ts_field *stored = NULL;
    if (built.count != 0) {
        stored = ta_allocate(request->arena, (size_t)built.count * sizeof *stored, _Alignof(ta_ts_field));
        if (stored == NULL) return false;
        ta_copy(stored, built.fields, (size_t)built.count * sizeof *stored);
    }
    summary->fields = stored;
    return true;
}

/* The stored record field summary of a type node: an inline object type, a local interface or
 * object alias, or a linked imported type. Nested named aliases are followed only when they are
 * plain (non-generic) and depth remains. */
typedef struct {
    const ta_hint_context *context;
    ta_arena *arena;
    uint32_t depth;
} ta_hint_record_reading;

static const ta_ts_summary *ta_hint_record_summary_node(ta_hint_record_reading *reading, ta_syntax_node node)
{
    if (reading->depth >= TA_HINT_MAX_DEPTH || !ta_hint_summary_inner(&node)) return NULL;
    ta_grammar_symbol symbol = ta_node_symbol(&node);
    if (symbol == TA_GRAMMAR_object_type) {
        ta_hint_fields built = {0};
        if (!ta_hint_summary_object(reading->context, &node, &built) || built.count > UINT8_MAX) return NULL;
        ta_ts_summary *made = ta_allocate(reading->arena, sizeof *made, _Alignof(ta_ts_summary));
        if (made == NULL) return NULL;
        *made = (ta_ts_summary){.kind = TA_TS_SUMMARY_FIELDS, .count = (uint8_t)built.count};
        if (built.count != 0) {
            ta_ts_field *fields = ta_allocate(reading->arena, built.count * sizeof *fields, _Alignof(ta_ts_field));
            if (fields == NULL) return NULL;
            ta_copy(fields, built.fields, built.count * sizeof *fields);
            made->fields = fields;
        }
        return made;
    }
    if (symbol != TA_GRAMMAR_type_identifier) return NULL;
    ta_hint_type_name found = ta_hint_lexical_type_name(reading->context, &node);
    if (found.kind == TA_HINT_TYPE_SHADOW) return NULL;
    if (found.kind == TA_HINT_TYPE_DECLARATION) {
        ta_syntax_node declared_name = found.declaration;
        if (ta_hint_cursor_field(&declared_name, TA_GRAMMAR_FIELD_name)) {
            ta_bytes name = ta_hint_text(reading->context, &declared_name);
            const ta_ts_declaration *entry = ta_type_name_lookup(reading->context->facts, name, ta_node_start(&node));
            if (entry != NULL && entry->summary != NULL && entry->summary->kind == TA_TS_SUMMARY_FIELDS)
                return entry->summary;
        }
        ta_syntax_node body = found.declaration;
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_body) && !ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value))
            return NULL;
        ta_syntax_node params = found.declaration;
        if (ta_hint_cursor_field(&params, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&params)) return NULL;
        ++reading->depth;
        const ta_ts_summary *result = ta_hint_record_summary_node(reading, body);
        --reading->depth;
        return result;
    }
    if (found.kind == TA_HINT_TYPE_ALIAS) {
        ta_syntax_node params = found.declaration;
        if (ta_hint_cursor_field(&params, TA_GRAMMAR_FIELD_type_parameters) && ta_node_first(&params)) return NULL;
        ta_syntax_node body = found.declaration;
        if (!ta_hint_cursor_field(&body, TA_GRAMMAR_FIELD_value)) return NULL;
        ++reading->depth;
        const ta_ts_summary *result = ta_hint_record_summary_node(reading, body);
        --reading->depth;
        return result;
    }
    if (found.kind == TA_HINT_TYPE_NONE && reading->context->facts != NULL) {
        const ta_ts_summary *summary = ta_imported_type_summary(reading->context->facts, ta_hint_text(reading->context, &node));
        return summary != NULL && summary->kind == TA_TS_SUMMARY_FIELDS ? summary : NULL;
    }
    return NULL;
}

const ta_ts_summary *ta_hint_parameter_record_summary(const ta_hint_node_query *query, ta_arena *arena, bool *optional)
{
    if (optional != NULL) *optional = false;
    if (query == NULL || query->syntax == NULL || query->node == NULL || arena == NULL) return NULL;
    ta_syntax_node parameter = {query->syntax, *query->node};
    ta_syntax_node target = parameter;
    if (ta_node_symbol(&parameter) == TA_GRAMMAR_formal_parameter) {
        ta_syntax_node child = parameter;
        if (!ta_node_first(&child)) return NULL;
        do {
            ta_grammar_symbol symbol = ta_node_symbol(&child);
            ta_grammar_field field = ta_field(child.syntax, (const tinyparse_tree_cursor *)&child.storage);
            if (symbol == TA_GRAMMAR_rest_parameter || symbol == TA_GRAMMAR_rest_pattern ||
                field == TA_GRAMMAR_FIELD_value) return NULL;
            if (symbol == TA_GRAMMAR_TOKEN_QUESTION && optional != NULL) *optional = true;
            if (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_binding_target ||
                symbol == TA_GRAMMAR_object_pattern || symbol == TA_GRAMMAR_array_pattern) {
                if (target.syntax == NULL || ta_node_symbol(&target) != TA_GRAMMAR_identifier) target = child;
            }
        } while (ta_node_next(&child));
        while (ta_node_symbol(&target) == TA_GRAMMAR_binding_target && ta_node_first(&target)) {
            ta_syntax_node inner = target;
            ta_node_first(&inner);
            if (ta_node_symbol(&inner) != TA_GRAMMAR_identifier) return NULL;
            target = inner;
        }
        if (ta_node_symbol(&target) != TA_GRAMMAR_identifier) return NULL;
    } else if (ta_node_symbol(&parameter) == TA_GRAMMAR_identifier) {
        return NULL;
    } else return NULL;
    ta_syntax_node annotation = parameter;
    if (!ta_hint_cursor_field(&annotation, TA_GRAMMAR_FIELD_type)) return NULL;
    if (!ta_hint_cursor_field(&annotation, TA_GRAMMAR_FIELD_type)) return NULL;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved,
        .facts = query->facts, .text = query->text};
    ta_hint_record_reading reading = {&context, arena, 0};
    return ta_hint_record_summary_node(&reading, annotation);
}

ta_hint_field ta_hint_annotation_scalar(const ta_hint_node_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    if (query == NULL || query->syntax == NULL || query->node == NULL) return none;
    ta_syntax_node type = {query->syntax, *query->node};
    if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_return_type))
        return none;
    if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .facts = query->facts, .text = query->text};
    return ta_hint_scalar_contract(&context, &type);
}

ta_hint_field ta_hint_field_annotation(const ta_hint_node_query *query)
{
    ta_hint_field result = {.slot = UINT32_MAX};
    if (query == NULL || query->syntax == NULL || query->resolved == NULL || query->node == NULL) return result;
    ta_syntax_node field = {query->syntax, *query->node};
    if (ta_node_symbol(&field) != TA_GRAMMAR_field_definition) return result;
    ta_syntax_node token = field;
    bool marked = false;
    for (bool more = ta_node_first(&token); more; more = ta_node_next(&token))
        if (ta_node_symbol(&token) == TA_GRAMMAR_TOKEN_QUESTION) marked = true;
    result = ta_hint_annotation_scalar(query);
    result.optional = result.optional || marked;
    return result;
}

static ta_hint_field ta_hint_search_field(const ta_hint_context *context, const ta_hint_search *search)
{
    ta_hint_field contract = search->prediction_only ? (ta_hint_field){0} :
        search->value_type != 0 ? (ta_hint_field){.value_type = search->value_type, .optional = search->optional} :
        search->has_value ? ta_hint_scalar_contract(context, &search->value) : (ta_hint_field){0};
    for (uint32_t index = 0; contract.value_type != 0 && index < search->alternate_count; ++index) {
        ta_hint_field arm = ta_hint_scalar_contract(context, &search->alternates[index]);
        if (arm.value_type != contract.value_type) contract.value_type = 0;
        contract.optional = contract.optional || arm.optional;
    }
    return (ta_hint_field){.slot = search->ordinal < TA_LITERAL_FIELDS ? search->ordinal : UINT32_MAX,
        .value_type = contract.value_type, .optional = search->optional || contract.optional,
        .uninitialized = search->uninitialized};
}

/* The annotation's element contract is independent of the array's storage and the key's value.
 * The caller still performs ordinary lookup (including holes and prototypes) before checking. */
static ta_hint_field ta_hint_element_contract(ta_hint_context *context, const ta_hint_shape *element)
{
    if (element->kind == TA_HINT_SUMMARY) {
        if (element->summary == NULL || element->summary->kind != TA_TS_SUMMARY_SCALAR)
            return (ta_hint_field){.slot = UINT32_MAX};
        return (ta_hint_field){.slot = UINT32_MAX, .value_type = element->summary->type,
            .optional = element->optional || element->summary->optional};
    }
    if (element->kind != TA_HINT_NODE || element->peeled != 0) return (ta_hint_field){.slot = UINT32_MAX};
    ta_hint_search search = {.ordinal = TA_RESOLVE_NONE, .value = element->node, .has_value = true,
        .prediction_only = element->prediction_only, .optional = element->optional, .alternate_count = element->alternate_count};
    for (uint32_t arm = 0; arm < element->alternate_count; ++arm) search.alternates[arm] = element->alternates[arm];
    return ta_hint_search_field(context, &search);
}

ta_hint_field ta_hint_annotation_element(const ta_hint_node_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    if (query == NULL || query->syntax == NULL || query->node == NULL) return none;
    ta_syntax_node type = {query->syntax, *query->node};
    if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && !ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_return_type))
        return none;
    if (!ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type)) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .facts = query->facts, .text = query->text};
    ta_hint_shape shape = {.node = type, .kind = TA_HINT_NODE};
    ta_hint_shape element = ta_hint_element_type_domain(&context, &(ta_hint_element_query){
        .shape = &shape, .wanted = TA_HINT_INDEX_NUMBER});
    if (element.kind == TA_HINT_NONE || element.prediction_only) return none;
    return ta_hint_element_contract(&context, &element);
}

ta_hint_field ta_hint_expression_element(const ta_hint_node_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    if (query == NULL || query->syntax == NULL || query->resolved == NULL || query->node == NULL) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .facts = query->facts, .text = query->text};
    ta_syntax_node node = {query->syntax, *query->node};
    ++context.depth;
    ta_hint_shape shape = ta_hint_expression(&context, &node);
    --context.depth;
    if (shape.kind == TA_HINT_NONE || shape.prediction_only) return none;
    ta_hint_shape element = ta_hint_element_type_domain(&context, &(ta_hint_element_query){
        .shape = &shape, .wanted = TA_HINT_INDEX_NUMBER});
    if (element.kind == TA_HINT_NONE || element.prediction_only) return none;
    return ta_hint_element_contract(&context, &element);
}

static ta_hint_field ta_hint_element_field(ta_hint_context *context, const ta_hint_shape *receiver,
                                           const ta_syntax_node *index)
{
    ta_hint_shape element = ta_hint_element_type_domain(context, &(ta_hint_element_query){
        .shape = receiver, .index_node = index, .wanted = TA_HINT_INDEX_NUMBER});
    return ta_hint_element_contract(context, &element);
}

/* The value shape of a Record or index signature for a named key that no field supplies. */
static ta_hint_shape ta_hint_keyed_shape(ta_hint_context *context, const ta_hint_shape *receiver)
{
    ta_hint_shape element = ta_hint_element_type_domain(context, &(ta_hint_element_query){
        .shape = receiver, .wanted = TA_HINT_INDEX_STRING});
    if (element.kind == TA_HINT_NONE || !element.keyed) return (ta_hint_shape){0};
    return element;
}

/* A Record's or an index signature's value named by a string key: the key may name no entry, so
 * the contract admits undefined (an array's element, read by number, keeps its own contract). */
static ta_hint_field ta_hint_keyed_field(ta_hint_context *context, const ta_hint_shape *receiver,
                                         const ta_syntax_node *index)
{
    ta_hint_shape element = index == NULL ? ta_hint_keyed_shape(context, receiver) :
        ta_hint_element_type_domain(context, &(ta_hint_element_query){
            .shape = receiver, .index_node = index, .wanted = TA_HINT_INDEX_STRING});
    if (element.kind == TA_HINT_NONE || !element.keyed) return (ta_hint_field){.slot = UINT32_MAX};
    ta_hint_field field = ta_hint_element_contract(context, &element);
    field.slot = UINT32_MAX;
    field.optional = true;
    return field;
}

/* A named member's contract: declared fields first, then an index signature or Record value.
 * Named access and keyed string access share this answer. */
static ta_hint_field ta_hint_named_field(ta_hint_context *context, const ta_hint_shape *receiver,
                                         ta_bytes name)
{
    ta_hint_search search = {.wanted = name, .ordinal = TA_RESOLVE_NONE};
    ta_hint_lookup_member(context, receiver, &search);
    if (!search.has_value && search.ordinal == TA_RESOLVE_NONE)
        return ta_hint_keyed_field(context, receiver, NULL);
    return ta_hint_search_field(context, &search);
}

ta_hint_field ta_hint_pattern_field(const ta_hint_node_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    if (query == NULL || query->syntax == NULL || query->resolved == NULL || query->node == NULL) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .facts = query->facts, .text = query->text};
    ta_syntax_node node = {query->syntax, *query->node}, child = node;
    ta_hint_binding_path path = {0};
    bool declared = false;
    for (;;) {
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        if (ta_hint_pattern_property_node(symbol)) {
            if (path.count == TA_HINT_MAX_DEPTH) return none;
            path.properties[path.count++] = node;
        } else if (ta_hint_pattern_element_node(symbol)) {
            ta_syntax_node value = node;
            /* The selected element is checked after its default. An enclosing default may
             * replace the receiver, so it still ends the binding-path prediction unless an
             * annotation states the receiver's shape. */
            if (symbol == TA_GRAMMAR_pattern_element && path.count != 0 &&
                ta_hint_cursor_field(&value, TA_GRAMMAR_FIELD_value)) path.defaulted = true;
            ta_syntax_node parent = node;
            if (tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage) &&
                (ta_node_symbol(&parent) == TA_GRAMMAR_array_pattern || ta_node_symbol(&parent) == TA_GRAMMAR_array)) {
                if (path.count == TA_HINT_MAX_DEPTH) return none;
                path.properties[path.count++] = node;
            }
        } else if (symbol == TA_GRAMMAR_variable_declarator || symbol == TA_GRAMMAR_formal_parameter) {
            path.declaration = node;
            declared = true;
            break;
        } else if (symbol == TA_GRAMMAR_assignment_expression) {
            ta_syntax_node left = node;
            if (!ta_hint_cursor_field(&left, TA_GRAMMAR_FIELD_left) ||
                ta_node_start(&left) != ta_node_start(&child) || ta_node_end(&left) != ta_node_end(&child)) return none;
            if (ta_hint_pattern_default(&node, &child)) {
                path.defaulted = true;
            } else {
                path.declaration = node;
                declared = true;
                break;
            }
        } else if (symbol == TA_GRAMMAR_for_in_of) {
            ta_syntax_node left = node;
            if (!ta_hint_cursor_field(&left, TA_GRAMMAR_FIELD_left) ||
                ta_node_start(&left) != ta_node_start(&child) || ta_node_end(&left) != ta_node_end(&child)) return none;
            path.declaration = node;
            declared = true;
            break;
        } else if (symbol != TA_GRAMMAR_binding_target && symbol != TA_GRAMMAR_object_pattern &&
                   symbol != TA_GRAMMAR_array_pattern && symbol != TA_GRAMMAR_object &&
                   symbol != TA_GRAMMAR_array && symbol != TA_GRAMMAR_pair) return none;
        child = node;
        if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&node.storage)) break;
    }
    if (path.count == 0 || !declared) return none;
    ta_syntax_node type = path.declaration;
    ta_hint_shape receiver = {0};
    ta_grammar_symbol source_symbol = ta_node_symbol(&type);
    if (source_symbol == TA_GRAMMAR_variable_declarator || source_symbol == TA_GRAMMAR_formal_parameter) {
        if (ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type) && ta_hint_cursor_field(&type, TA_GRAMMAR_FIELD_type))
            receiver = (ta_hint_shape){.node = type, .kind = TA_HINT_NODE};
        else {
            if (path.defaulted) return none;
            ta_syntax_node source = path.declaration;
            if (!ta_hint_cursor_field(&source, TA_GRAMMAR_FIELD_value)) return none;
            receiver = ta_hint_expression(&context, &source);
        }
    } else if (source_symbol == TA_GRAMMAR_assignment_expression) {
        ta_syntax_node source = path.declaration;
        if (!ta_hint_cursor_field(&source, TA_GRAMMAR_FIELD_right)) return none;
        receiver = ta_hint_expression(&context, &source);
    } else if (source_symbol == TA_GRAMMAR_for_in_of) {
        ta_syntax_node op = path.declaration, source = path.declaration;
        if (!ta_hint_cursor_field(&op, TA_GRAMMAR_FIELD_operator) || ta_node_symbol(&op) != TA_GRAMMAR_kw_of ||
            !ta_hint_cursor_field(&source, TA_GRAMMAR_FIELD_right)) return none;
        ta_hint_shape iterable = ta_hint_expression(&context, &source);
        receiver = ta_hint_element_type(&context, &iterable, NULL);
    } else return none;
    ta_syntax_node property = path.properties[0];
    for (uint32_t index = 1; index < path.count; ++index) path.properties[index - 1] = path.properties[index];
    --path.count;
    receiver = ta_hint_project_binding(&context, receiver, &path);
    if (ta_hint_pattern_element_node(ta_node_symbol(&property)))
        return ta_hint_element_field(&context, &receiver, &property);
    ta_syntax_node key;
    if (!ta_hint_pattern_property_key(&property, &key)) return none;
    ta_bytes name;
    if (!ta_hint_shape_key(&context, &key, &name)) return none;
    return ta_hint_named_field(&context, &receiver, name);
}

/* A computed name is a name only when it is a source string, or every member of its explicit
 * string-literal type. The spelling of an index variable is never a field name. */
static ta_hint_field ta_hint_computed_field(ta_hint_context *context, const ta_hint_shape *receiver,
                                             const ta_syntax_node *index_node)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    ta_syntax_node index = *index_node;
    if (!ta_hint_unwrap_paren(&index)) return none;
    if (ta_node_symbol(&index) == TA_GRAMMAR_number) return ta_hint_element_field(context, receiver, &index);
    ta_hint_stack stack = {0};
    bool string_key = false;
    if (ta_node_symbol(&index) == TA_GRAMMAR_string) ta_hint_push(&stack, &index);
    else if (ta_node_symbol(&index) == TA_GRAMMAR_identifier) {
        uint32_t binding = ta_hint_ref_binding(context, &index);
        if (binding == TA_RESOLVE_NONE) return none;
        ta_hint_shape keys = ta_hint_binding_shape(context, binding);
        if (keys.kind == TA_HINT_NODE && !keys.prediction_only && keys.alternate_count == 0) {
            ta_hint_field key = ta_hint_scalar_contract(context, &keys.node);
            if (key.value_type == TA_NUMBER && !key.optional) return ta_hint_element_field(context, receiver, &index);
            string_key = key.value_type == TA_STRING && !key.optional;
        }
        if (keys.kind != TA_HINT_NODE || keys.alternate_count != 0 || !ta_hint_push(&stack, &keys.node)) return none;
    } else return none;
    ta_hint_field result = none;
    bool found = false;
    for (uint32_t budget = TA_HINT_SHAPE_STEPS; stack.depth != 0; --budget) {
        if (budget == 0) return none;
        ta_syntax_node node = stack.nodes[--stack.depth];
        ta_grammar_symbol symbol = ta_node_symbol(&node);
        /* Keep literal alternatives for named fields. Only a general string needs the index signature. */
        if (string_key && (symbol == TA_GRAMMAR_predefined_type || symbol == TA_GRAMMAR_type_identifier) &&
            ta_equal(ta_hint_text(context, &node), ta_text("string")))
            return ta_hint_keyed_field(context, receiver, &index);
        if (symbol == TA_GRAMMAR_string) {
            ta_hint_field field = none;
            uint32_t position;
            if (ta_hint_parse_index(context, &node, &position))
                field = ta_hint_element_field(context, receiver, &node);
            if (field.value_type == 0) {
                ta_bytes name;
                if (!ta_hint_shape_key(context, &node, &name)) return none;
                field = ta_hint_named_field(context, receiver, name);
            }
            if (!found) result = field;
            else {
                if (result.value_type != field.value_type) result.value_type = 0;
                if (result.slot != field.slot) result.slot = UINT32_MAX;
                result.optional = result.optional || field.optional;
                result.uninitialized = result.uninitialized || field.uninitialized;
            }
            found = true;
            continue;
        }
        if (symbol == TA_GRAMMAR_type_identifier) {
            ta_syntax_node declaration;
            if (!ta_hint_find_type_decl(context, &node, &declaration) ||
                ta_node_symbol(&declaration) != TA_GRAMMAR_type_alias_declaration ||
                !ta_hint_cursor_field(&declaration, TA_GRAMMAR_FIELD_value) || !ta_hint_push(&stack, &declaration)) return none;
            continue;
        }
        if (symbol == TA_GRAMMAR_union_type) {
            ta_syntax_node member = node;
            for (bool more = ta_node_first(&member); more; more = ta_node_next(&member))
                if (ta_node_symbol(&member) == TA_GRAMMAR_intersection_type && !ta_hint_push(&stack, &member)) return none;
            continue;
        }
        if (symbol == TA_GRAMMAR_type || symbol == TA_GRAMMAR_conditional_or_type || symbol == TA_GRAMMAR_intersection_type ||
            symbol == TA_GRAMMAR_primary_type || symbol == TA_GRAMMAR_primary_type_head || symbol == TA_GRAMMAR_literal_type) {
            if (!ta_hint_only_child(&node) || !ta_hint_push(&stack, &node)) return none;
            continue;
        }
        return none;
    }
    return result;
}

/* The explicit scalar element contract the resolver recorded for the member access's receiver
 * when that receiver is the chain's plain identifier head, skipping transparent non-null and
 * type-argument tails. A longer chain's receiver is another expression and takes the hints path. */
static ta_hint_field ta_hint_plain_receiver_element(const ta_hint_context *context, const ta_syntax_node *chain,
                                                    const ta_syntax_node *tail)
{
    ta_hint_field none = {.slot = UINT32_MAX};
    ta_syntax_node head = *chain;
    if (!ta_hint_cursor_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_symbol(&head) != TA_GRAMMAR_identifier)
        return none;
    ta_syntax_node first = *chain;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&first.storage;
    if (!ta_hint_cursor_first(first.syntax, cursor)) return none;
    while (ta_node_symbol(&first) != TA_GRAMMAR_call_tail)
        if (!ta_hint_cursor_next(first.syntax, cursor)) return none;
    while (ta_node_start(&first) < ta_node_start(tail)) {
        ta_syntax_node part;
        if (!ta_hint_tail_first_part(&first, &part)) return none;
        ta_grammar_symbol symbol = ta_node_symbol(&part);
        if (symbol != TA_GRAMMAR_non_null_bang && symbol != TA_GRAMMAR_type_arguments_instantiation) return none;
        if (!ta_hint_cursor_next(first.syntax, cursor)) return none;
        while (ta_node_symbol(&first) != TA_GRAMMAR_call_tail)
            if (!ta_hint_cursor_next(first.syntax, cursor)) return none;
    }
    if (ta_node_start(&first) != ta_node_start(tail)) return none;
    uint32_t binding = ta_hint_ref_binding(context, &head);
    if (binding == TA_RESOLVE_NONE || binding >= context->resolved->binding_count) return none;
    const ta_resolved_binding *entry = &context->resolved->bindings[binding];
    if (entry->element_contract == 0) return none;
    return (ta_hint_field){.slot = UINT32_MAX, .value_type = entry->element_contract, .optional = entry->element_optional};
}

ta_hint_field ta_hint_member_field(const ta_hint_member_query *query)
{
    ta_hint_field none = {.slot = UINT32_MAX, .value_type = 0};
    if (query == NULL || query->syntax == NULL || query->resolved == NULL || query->property == NULL) return none;
    ta_syntax_node prop = {query->syntax, *query->property};
    uint32_t property_start = ta_node_start(&prop);
    uint32_t member = ta_resolve_find(
        (ta_resolve_table){query->resolved->members, query->resolved->member_count, sizeof(ta_resolved_member)},
        property_start);
    if (member != TA_RESOLVE_NONE) none.slot = query->resolved->members[member].ordinal;
    if (query->chain == NULL || query->tail == NULL) return none;
    ta_hint_context context = {.syntax = query->syntax, .resolved = query->resolved, .facts = query->facts, .text = query->text};
    ta_syntax_node chain = {query->syntax, *query->chain};
    ta_syntax_node tail = {query->syntax, *query->tail};
    ta_syntax_node head = chain;
    ta_syntax_node named = tail;
    bool computed = !ta_hint_cursor_field(&named, TA_GRAMMAR_FIELD_property);
    if (computed && query->numeric_index) {
        ta_hint_field plain = ta_hint_plain_receiver_element(&context, &chain, &tail);
        if (plain.value_type != 0) return plain;
    }
    ta_hint_shape receiver;
    if (ta_hint_cursor_field(&head, TA_GRAMMAR_FIELD_head) && ta_node_symbol(&head) == TA_GRAMMAR_kw_super) {
        /* super.name reads the home object's prototype, never this's field; written, it lands on
         * this (SuperProperty [[Set]] with this as the receiver) unless it is a longer chain. */
        ta_syntax_node first = chain;
        if (!query->written || !ta_hint_cursor_first(first.syntax, (tinyparse_tree_cursor *)&first.storage)) return none;
        while (ta_node_symbol(&first) != TA_GRAMMAR_call_tail)
            if (!ta_hint_cursor_next(first.syntax, (tinyparse_tree_cursor *)&first.storage)) return none;
        if (ta_node_start(&first) != ta_node_start(&tail)) return none;
        receiver = ta_hint_this_shape(&head);
    } else receiver = ta_hint_chain(&context, &chain, ta_node_start(&tail));
    if (receiver.kind == TA_HINT_NONE) return none;
    if (computed) {
        if (query->numeric_index) return ta_hint_element_field(&context, &receiver, &prop);
        return ta_hint_computed_field(&context, &receiver, &prop);
    }
    ta_bytes name;
    if (!ta_hint_shape_key(&context, &prop, &name)) return none;
    ta_hint_field result = ta_hint_named_field(&context, &receiver, name);
    if (none.slot != UINT32_MAX) result.slot = none.slot;
    return result;
}
