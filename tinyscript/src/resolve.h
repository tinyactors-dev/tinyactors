/* The resolve pass (docs/compiler.md, "Resolving names" and "Object shapes"): one walk over a
 * source's syntax tree that finds its scopes, bindings, references, functions, classes, calls and
 * shapes, and keeps them in side tables in the compilation's arena. The tree is not changed.
 *
 * A side table is keyed by node: each entry holds its node's start byte and symbol, and a table is
 * in document order (by start byte, an enclosing node before the nodes it contains), so a node
 * found with a cursor is found in its table by a binary search on its start (ta_resolve_find).
 * Within one table two entries rarely share a start (a source that begins with a block: the module's
 * scope and the block's); ta_resolve_find then finds the enclosing one, the first. */
#ifndef TA_TINYSCRIPT_RESOLVE_H
#define TA_TINYSCRIPT_RESOLVE_H

#include "internal.h"
#include "tinyparse.h"
#include "grammar-symbols.h"

/* A tree and the tables of the grammar that parsed it. A node's kind and field are the grammar's
 * ids; the tables (tools/grammar-symbols.xq) give them as ta_grammar_symbol and ta_grammar_field,
 * the same constant for a name both grammars have. */
typedef struct ta_syntax {
    const tinyparse_tree *tree;
    const ta_grammar_table *grammar;
} ta_syntax;

static inline ta_grammar_symbol ta_symbol(const ta_syntax *syntax, const tinyparse_tree_cursor *cursor)
{
    uint32_t id = tinyparse_tree_cursor_kind(cursor).id;
    return id < syntax->grammar->count ? (ta_grammar_symbol)syntax->grammar->symbols[id] : TA_GRAMMAR_NO_SYMBOL;
}

/* The field the node under the cursor holds in its parent. */
static inline ta_grammar_field ta_field(const ta_syntax *syntax, const tinyparse_tree_cursor *cursor)
{
    uint32_t id = tinyparse_tree_cursor_field(cursor).id;
    return id < syntax->grammar->count ? (ta_grammar_field)syntax->grammar->fields[id] : TA_GRAMMAR_NO_FIELD;
}

/* Move to the node's first child under a field; false, unmoved, when it has none. */
static inline bool ta_goto_field(const ta_syntax *syntax, tinyparse_tree_cursor *cursor, ta_grammar_field field)
{
    uint32_t id = syntax->grammar->field_ids[field];
    return id != UINT32_MAX && tinyparse_tree_cursor_goto_first_child_by_field_id(cursor, (tinyparse_symbol){id});
}

static const uint32_t TA_RESOLVE_NONE = UINT32_MAX;

/* What a scope belongs to. A function's parameters and its body's top level are one scope. */
typedef enum {
    TA_SCOPE_MODULE, TA_SCOPE_FUNCTION, TA_SCOPE_BLOCK, TA_SCOPE_CLASS, TA_SCOPE_CATCH
} ta_scope_kind;

typedef struct {
    uint32_t start, end;
    uint16_t symbol;
    uint8_t kind; /* ta_scope_kind */
    bool sees_eval; /* A block at the top level around a direct eval: its bindings stay in their cells. */
    uint32_t parent; /* TA_RESOLVE_NONE for the module's. */
    uint32_t function; /* The function whose frame holds the scope's bindings; TA_RESOLVE_NONE at the top level. */
    uint32_t first_binding; /* The scope's bindings are a list through ta_resolved_binding.next. */
} ta_resolved_scope;

/* How a name is declared. VAR, FUNCTION and the parameters belong to the function's scope (or the
 * module's); the others to the block that declares them. SELF is a function or class expression's
 * own name, visible only inside it. */
typedef enum {
    TA_BIND_VAR, TA_BIND_LET, TA_BIND_CONST, TA_BIND_CLASS, TA_BIND_FUNCTION, TA_BIND_PARAMETER,
    TA_BIND_CATCH, TA_BIND_IMPORT, TA_BIND_SELF
} ta_binding_kind;

typedef struct {
    uint32_t start; /* The declaring identifier's start byte. */
    ta_bytes name;
    uint32_t scope, next;
    uint32_t shape; /* One-based entry of shapes, or 0. */
    uint8_t kind; /* ta_binding_kind */
    bool pattern; /* Declared inside a destructuring pattern. */
    bool for_head; /* Declared by a for-in or for-of head. */
    bool captured; /* A function other than its own refers to it. */
    bool enumeration; /* A TypeScript enum's name (lower-tree-enum.c); merged declarations share it. */
    bool assigned; /* Written by name: an assignment's left side, an update's operand, a for-in or for-of head. */
    bool field_contents_exposed; /* A use is not a lone literal-data .name extraction initializing a variable. */
    bool redeclared; /* Another declaration has the same decoded name in this scope. */
    /* A function declaration at a function's top level that a call by its name may reach as a
     * definition of the program (ta_resolve_lift): one past its declaration's start; 0 otherwise. */
    uint32_t lifted;
    /* The guest table slot of a stable lexical function's closure, filled by the inventory once
     * definitions are numbered. A successful cell read retains this identity, not a closure value. */
    uint32_t callable_slot;
} ta_resolved_binding;

/* An identifier that reads or writes a name: the binding it finds, or TA_RESOLVE_NONE for a name the
 * source does not declare (a session variable, a global, or an error the run time reports). */
typedef struct {
    uint32_t start;
    uint32_t binding;
    uint32_t function; /* The function it is in; TA_RESOLVE_NONE at the top level. */
} ta_resolved_reference;

/* A function's form, as the token scanner names them (TA_FORM_*), and those the tree adds. */
typedef struct {
    uint32_t start, end;
    uint16_t symbol;
    uint8_t form; /* TA_FORM_FUNCTION, _ARROW, _DECLARATION, _METHOD; TA_FORM_NONE for a class field or static block. */
    uint32_t parameters; /* Start byte of the formal parameters, 0 for none. */
    uint32_t parameters_end; /* End byte of the formal parameters, 0 for none. */
    uint32_t inferred_name; /* Start byte of the name it gets from where it is assigned (named evaluation), */
    bool computed_name;     /* or a key evaluated at run time; neither: no inferred name. */
    bool has_inferred_name;
    bool initializer; /* The function itself is a variable declarator's value, not a conditional's arm. */
    uint32_t callable_binding; /* One-based binding whose only initializer makes this closure; 0 unknown. */
    bool sees_eval; /* It or a function inside it makes a direct eval: its closure captures every name in scope. */
    bool reaches_out; /* It or a function inside it refers to a binding of neither, nor the module's (ta_resolve_lift). */
    bool nests; /* A function or a class is inside it (ta_resolve_lift). */
    uint32_t parent; /* The enclosing function; TA_RESOLVE_NONE at the top level. */
    uint32_t scope;
} ta_resolved_function;

typedef struct {
    uint32_t start, end, body;
    uint32_t inferred_name;
    bool computed_name, has_inferred_name, declaration;
} ta_resolved_class;

/* A class element: its kind (TA_FIELD_INSTANCE, _STATIC, _BLOCK, or 0 for a method) and, for a field,
 * the start of its key and of its initializer (0 for none); a static block's value is its body. */
typedef struct {
    uint32_t start, end, property, value;
    uint8_t kind;
} ta_resolved_element;

/* A call or construction whose callee is a name: the caller, and the name's reference. */
typedef struct {
    uint32_t start; /* The callee identifier's start. */
    uint32_t function; /* The caller; TA_RESOLVE_NONE at the top level. */
    uint32_t reference;
    bool construct, optional, tagged;
    bool direct_eval; /* An unresolved eval identifier, called directly through parentheses only. */
} ta_resolved_call;

/* Shape sources (d-shape-facts). */
typedef enum { TA_SHAPE_TYPE, TA_SHAPE_LITERAL, TA_SHAPE_HOST, TA_SHAPE_CONSTRUCTOR } ta_shape_kind;

/* A shape: its source, a type's or a literal's node (start and symbol; 0 for a host layout), and
 * the shape asked for a field this one does not list: a binding's literal falls back to its
 * annotation, a host layout to the parameter's annotation. The table is in no order: an entry is
 * named by its one-based index. */
typedef struct {
    uint32_t start;
    uint16_t symbol;
    uint8_t kind;
    uint32_t fallback; /* One-based entry of shapes, or 0. */
    const ta_tinyscript_record_layout *host;
} ta_resolved_shape;

/* A member read or write by name whose receiver has a shape: the property's start, its ordinal
 * in the shape (below TA_LITERAL_FIELDS), and the shape of the field's value for the next member
 * of the chain. Only a member whose name the shape lists has an entry, in document order. */
typedef struct {
    uint32_t start;
    uint32_t ordinal;
    uint32_t nested; /* One-based entry of shapes, or 0. */
} ta_resolved_member;

/* Each table is an array and its count, in the compilation's arena. */
typedef struct {
    uint32_t source;
    ta_resolved_scope *scopes;
    ta_resolved_binding *bindings;
    ta_resolved_reference *references;
    ta_resolved_function *functions;
    ta_resolved_class *classes;
    ta_resolved_element *elements;
    ta_resolved_call *calls;
    ta_resolved_shape *shapes;
    ta_resolved_member *members;
    uint32_t scope_count, binding_count, reference_count, function_count, class_count, element_count,
        call_count, shape_count, member_count;
    /* The symbols of the nodes the walks enter (an erased type's own, not its contents'), a bit
     * each, and whether one of them is a node the parser inserted: what the lowering's coverage
     * check asks of every function in one look (ta_tree_covers). */
    uint64_t symbols[(TA_GRAMMAR_SYMBOL_COUNT + 63) / 64];
    bool missing;
    /* The first declaration where a statement stands alone, the body of a loop, an if, an else or a
     * label (an early error, 14.6.1, 14.7.1.1, 14.13.1): its start + 1, or 0. */
    uint32_t lone;
    /* At least the source's leaves (binding.c's ta_read_leaves): its nodes the walks enter, and the
     * bytes of the erased ones, whose contents they do not. */
    uint32_t leaf_bound;
} ta_resolved_source;

typedef struct {
    ta_compilation *compilation;
    const ta_syntax *syntax;
    uint32_t source;
} ta_resolve_request;

/* Resolves one source's tree into tables in the compilation's arena; false when the arena runs out
 * (the compilation's status says so). */
bool ta_resolve(const ta_resolve_request *request, ta_resolved_source *out);

/* Whether a compilation's source is module code, whose top level is [+Await] and reserves await
 * (16.2.1.1): every source but a Script entry that is not a module instance's, and code compiled at
 * run time (eval, Function: its source 0), which is a Script's. */
bool ta_source_module(const ta_compilation *compilation, uint32_t source);

/* A table to search: its entries (each beginning with its uint32_t start), their count and size. */
typedef struct {
    const void *entries;
    uint32_t count;
    size_t size;
} ta_resolve_table;

/* The entry of a table whose start is start: an index, or TA_RESOLVE_NONE. Entries are sorted by
 * start; the first entry at start is found. */
uint32_t ta_resolve_find(ta_resolve_table table, uint32_t start);

/* The function whose source text is start to end (a ta_function's text_start and text_end): the
 * entry at start, or else the one that ends at end and starts before start, at a class element's
 * static and the comments after it, which a method's source text leaves out (binding.c).
 * TA_RESOLVE_NONE when none. */
uint32_t ta_resolve_function_of(const ta_resolved_source *resolved, uint32_t start, uint32_t end);

/* The last function to start at or before offset (the table is in document order), or TA_RESOLVE_NONE. */
uint32_t ta_resolve_function_before(const ta_resolved_source *resolved, uint32_t offset);

/* Whether two identifiers' texts are the same name: the same code points once their escapes are
 * read (ECMA-262 12.7.1), so b\u{63} is bc. Text without a backslash is compared as bytes. */
bool ta_resolve_same_name(ta_bytes left, ta_bytes right);

/* Whether the node is a TypeScript namespace of types only (namespace T { export type X = ... }),
 * which declares no value and is erased whole: an internal_module or module_declaration whose body
 * holds only type aliases, interfaces, such namespaces, and exports of them. A namespace with a
 * value is no type namespace: it compiles to an object in tsc's emit, outside erasable TypeScript. */
bool ta_type_namespace(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node);

/* The first redeclaration early error of a resolved source: two declarations of a name in one
 * scope where one is lexical, or a var under a block that declares its name lexically (ECMA-262
 * 14.2.1, Annex B.3.4). The start of the declaring identifier at fault, with *message set; or
 * TA_RESOLVE_NONE. */
uint32_t ta_resolve_redeclared(const ta_resolved_source *resolved, const char **message);

/* Marks the function declarations a call may reach as definitions of the program, as a module's
 * own are (ta_resolved_binding.lifted): one directly in a function's body, the only binding of its
 * name in that scope, never written, whose code and the functions in it refer to no binding of an
 * enclosing function and make no direct eval; or, as well, the arrow or anonymous function
 * expression named by a const or a let never written. Its closure stays for every other use of the name.
 * Call after the eval zones are marked (sees_eval). */
void ta_resolve_lift(ta_resolved_source *resolved);


#endif
