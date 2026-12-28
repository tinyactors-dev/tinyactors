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
    uint32_t first_use; /* Earliest reference other than the declaration, or TA_RESOLVE_NONE. */
    uint32_t canonical; /* The binding whose storage this declaration shares: the first declaration
                         * of a legal redeclaration group, or itself when it declares a variable alone. */
    ta_bytes name;
    uint32_t scope, next;
    uint32_t shape; /* One-based entry of shapes, or 0. */
    uint8_t kind; /* ta_binding_kind */
    uint8_t scalar_contract; /* Explicit scalar annotation (ta_hint_annotation_scalar); 0 otherwise. */
    bool scalar_optional; /* Its contract also accepts undefined: an optional parameter, or `| undefined`. */
    bool scalar_initializer; /* A scalar declaration has an initializer, so its cell does not start undefined. */
    /* Explicit scalar element contract of a collection annotation (ta_hint_annotation_element):
     * T[], Array<T>, ReadonlyArray<T>, through aliases; 0 otherwise. The collection itself is not
     * checked; an element read, bound or iterated is. */
    uint8_t element_contract;
    bool element_optional; /* The element contract also accepts undefined. */
    bool pattern; /* Declared inside a destructuring pattern. */
    bool for_head; /* Declared by a for-in or for-of head. */
    bool captured; /* A function other than its own refers to it. */
    bool called : 1; /* Used as a callee, directly or through a stable alias. */
    bool receiver : 1; /* Head of a member or call chain. */
    bool forwarded : 1; /* Passed whole as an argument, including through parentheses. */
    bool exported : 1; /* A value export of this module names this local binding. */
    bool enumeration; /* A TypeScript enum's name (lower-tree-enum.c); merged declarations share it. */
    bool assigned; /* Written by name: an assignment's left side, an update's operand, a for-in or for-of head. */
    bool redeclared; /* Another declaration has the same decoded name in this scope. */
    bool by_value; /* A classic for head let whose only captures are in an immutable body (ta_resolve_value_captures). */
    /* A function declaration at a function's top level that a call by its name may reach as a
     * definition of the program (ta_resolve_lift): one past its declaration's start; 0 otherwise. */
    uint32_t lifted;
    /* A stable captured callee's (ta_resolve_stable_callee) one closure in the program, one-based,
     * when it is neither a generator nor async (ta_stable_closures, set by the closures' inventory,
     * binding.c); 0 otherwise. A call by the name enters that closure's generic entry directly. */
    uint32_t closure;
    /* A local or module const or let binding whose initializer is the name of another binding:
     * the initializer reference's index while the binding stays unwritten and outside eval (ta_resolve_lift),
     * TA_RESOLVE_NONE for every other binding. A Script's top-level binding is not one. */
    uint32_t alias;
    /* End of a function-body var initializer, or zero. ta_resolve_lift clears it
     * when the binding may be observed before initialization. */
    uint32_t definite_end;
    uint32_t initializer_end; /* End of a variable declarator's initializer, or 0. */
} ta_resolved_binding;

/* An identifier that reads or writes a name: the binding it finds, or TA_RESOLVE_NONE for a name the
 * source does not declare (a session variable, a global, or an error the run time reports). */
typedef struct {
    uint32_t start;
    uint32_t binding;
    uint32_t function; /* The function it is in; TA_RESOLVE_NONE at the top level. */
    uint32_t call; /* Direct call argument's call index, or TA_RESOLVE_NONE. */
    uint8_t argument; /* Zero-based argument position when call is set. */
    bool after_initializer; /* After its binding's initializer end. */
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
    bool reads_receiver; /* A use of this or super here or in an enclosed arrow. */
    bool sees_eval; /* It or a function inside it makes a direct eval: its closure captures every name in scope. */
    bool reaches_out; /* It or a function inside it refers to a binding of neither, nor the module's (ta_resolve_lift). */
    bool nests; /* A function or a class is inside it (ta_resolve_lift). */
    uint32_t parent; /* The enclosing function; TA_RESOLVE_NONE at the top level. */
    uint32_t scope;
    uint32_t definition; /* Program definition index after inventory, or TA_RESOLVE_NONE. */
    uint32_t closure_first; /* First entry in source->function_closures, or TA_RESOLVE_NONE. */
    uint32_t closure_count; /* Closures and definition entries for this function node. */
} ta_resolved_function;

/* One closure record attached to a resolved function node by the closure inventory: the owner that
 * makes the closure and its one-based closure id, or a program definition's index with closure 0.
 * A node with closures of different owners has one entry per owner, so lookup preserves them. */
typedef struct {
    uint32_t owner;
    uint32_t closure;
} ta_resolved_closure;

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

/* A static member path rooted at a name. call is the owning call index; linking fills that call's
 * definition for a namespace or a private record, and only the last step selects it. A property
 * spelling alone proves nothing. */
typedef struct {
    uint32_t start, offset, length, call;
    uint32_t initializer; /* One past the identifier initializing an own literal field, or zero. */
} ta_resolved_step;

/* One inline callback argument of a resolved call, recorded during resolution; the linked target
 * formal and closure identity are filled after module linking and closure inventory. */
typedef enum {
    TA_RESOLVED_CALLBACK_ARROW = 1,
    TA_RESOLVED_CALLBACK_FUNCTION = 2
} ta_resolved_callback_kind;

typedef struct {
    uint32_t binding, source;
} ta_resolved_capture;

typedef struct {
    uint32_t formal;          /* Zero-based direct argument ordinal. */
    uint32_t formal_binding;  /* Target formal binding, or TA_RESOLVE_NONE. */
    uint32_t source;          /* Source containing the callback expression. */
    uint32_t start, end;      /* Callback expression's span. */
    uint32_t function;        /* Resolved function index in source, or TA_RESOLVE_NONE. */
    uint32_t closure;         /* One-based closure id after inventory, or 0. */
    uint32_t capture_first;   /* First capture in source->callback_captures. */
    uint8_t capture_count;
    uint8_t parameters;       /* Declared parameter count. */
    uint8_t kind;             /* ta_resolved_callback_kind */
} ta_resolved_callback_argument;

/* A call or construction rooted at a name: the caller, reference and any member path. */
typedef struct {
    uint32_t start; /* The callee identifier's start. */
    uint32_t function; /* The caller; TA_RESOLVE_NONE at the top level. */
    uint32_t reference;
    uint32_t first, end; /* Half-open range of steps; empty for a bare name. */
    uint32_t argument_count; /* Direct arguments, spreads included. */
    uint32_t definition; /* Canonical callable definition after linking, or TA_RESOLVE_NONE. */
    uint32_t callback_first; /* First callback argument in source->callback_arguments, or TA_RESOLVE_NONE. */
    bool construct, optional, tagged;
    bool direct_eval; /* An unresolved eval identifier, called directly through parentheses only. */
    bool spread; /* A spread element among the direct arguments. */
    uint8_t callback_count; /* Inline callback arguments recorded. */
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
 * of the chain. A union's common ordinal alone does not establish its value's shape or a scalar
 * contract; syntax hints retain those facts separately. Only a member whose name the shape lists
 * has an entry, in document order. */
typedef struct {
    uint32_t start;
    uint32_t ordinal;
    uint32_t nested; /* One-based entry of shapes, or 0. */
} ta_resolved_member;

/* Inferred relations between values (docs/compiler.md, "Relations across calls"): what an expression
 * may hold, as at most TA_RELATION_WIDTH sites (an object or array literal of the source, the
 * object new makes of a function, or a function), and whether it may hold something else the
 * analysis does not follow (other: a primitive, an object from an unknown caller); top when more
 * sites than that may reach it. Nothing (no site, not other) is a value not known yet, or only
 * null and undefined. Each fact is only a prediction: it can give a member a predicted slot,
 * never a contract. */
enum { TA_RELATION_WIDTH = 8 };
static const uint32_t TA_RELATION_FUNCTION = UINT32_C(0x80000000); /* A site that is a function's index. */

typedef struct {
    uint8_t count;
    bool top, other;
    uint32_t sites[TA_RELATION_WIDTH]; /* In increasing order: an index of sites, or TA_RELATION_FUNCTION | a function. */
} ta_relation_value;

/* An object literal's fields in slot order (the listing resolve gives a literal's shape, at most
 * TA_LITERAL_FIELDS) and what each may hold; an array literal's one value, what its elements may hold. */
typedef struct {
    uint32_t start;
    uint16_t symbol;
    uint8_t field_count;
    const ta_bytes *names;
    ta_relation_value *fields;
} ta_relation_site;

/* One write of a followed local by name, by its binding and the node that writes it. */
typedef struct {
    uint32_t binding, start;
} ta_relation_write;

/* The relations of a source, joined over the whole source to a fixed point: per binding, per
 * function's result, per site's field. Only a function whose callers the source's flow
 * (ta_resolved_flow) knows takes what its calls pass in its parameters; ta_link_relations clears
 * the export bit of a function every import calls cleanly and passes those calls' facts in. */
typedef struct {
    ta_relation_site *sites;
    ta_relation_value *bindings, *results;
    uint32_t *parameters;       /* Per function from parameter_first[f], parameter_count[f] bindings (TA_RESOLVE_NONE for a pattern). */
    uint32_t *parameter_first, *parameter_count;
    /* Per function, the site of the object new makes of it (the this.name = v its body's
     * statements write first, in order), or TA_RESOLVE_NONE. */
    uint32_t *construction;
    uint32_t site_count;
    /* What a later linked walk of the source reuses: its sites and field values (which mirrored
     * sites from other sources extend), the write positions in document order, each call_tail's
     * start, and the capacities the walks' temporary tables need. */
    ta_relation_value *field_values;
    ta_relation_write *writes;
    uint32_t *tail_start;
    uint32_t site_capacity, field_count, field_capacity, object_sites;
    uint32_t write_total, write_capacity, tail_capacity;
    uint32_t frame_capacity, entry_capacity, pattern_capacity;
    uint32_t member_base; /* out->member_count before the relation predictions were appended. */
} ta_resolved_relations;

/* Why a function's callers are not all known, a bit each (ta_resolved_flow.escape). A binding's
 * bits say the same of the function it names; a function no binding names for good has VALUE_USE.
 * Each consumer masks them by its own semantics: the relations ignore CONSTRUCTED (new passes its
 * arguments as a call does); the scalar summaries (compiler.c) take every bit, and clear EXPORTED
 * only through explicit links between modules. */
enum {
    TA_ESCAPE_EXPORTED = 1u << 0,         /* An export of the module: callers outside the source. */
    TA_ESCAPE_ASSIGNED = 1u << 1,         /* Written by name or redeclared: no function for good. */
    TA_ESCAPE_VALUE_USE = 1u << 2,        /* A reference that is not a call by name (or no binding names it). */
    TA_ESCAPE_EVAL = 1u << 3,             /* A direct eval can see the binding. */
    TA_ESCAPE_SELF_NAMED = 1u << 4,       /* A function expression's own name is referred to. */
    TA_ESCAPE_SCRIPT_GLOBAL = 1u << 5,    /* A Script's top-level binding: a global other code reaches. */
    TA_ESCAPE_UNSTABLE_CAPTURE = 1u << 6, /* A nested declaration that is no stable captured callee (ta_resolve_stable_callee). */
    TA_ESCAPE_CONSTRUCTED = 1u << 7,      /* A new of its name: the result is the object new makes. */
    TA_ESCAPE_RECEIVER = 1u << 8         /* A literal used as a receiver, pending proof about this. */
};

/* Where a binding's value comes from (ta_resolved_flow.origin). OPEN: anything (a pattern's, a
 * catch's, a for head's, a redeclared name, a class's or a function expression's own name, one a
 * direct eval can see). */
typedef enum {
    TA_ORIGIN_OPEN, TA_ORIGIN_FUNCTION, TA_ORIGIN_PARAMETER, TA_ORIGIN_IMPORT, TA_ORIGIN_LOCAL
} ta_binding_origin;

/* The identity facts of one source (docs/compiler.md, "Relations across calls"), computed once by
 * resolve for the relations and the scalar summaries alike, whether or not the relations run.
 * They never look outside the source: an import is only IMPORT here; compiler.c links modules.
 * A nested declaration's stable closure is ta_resolve_stable_callee's and ta_resolved_binding's
 * closure. Every table is NULL when the arena ran out: then no function's callers are known. */
typedef struct {
    uint32_t *binding_function; /* Per binding, the function it names for good, or TA_RESOLVE_NONE. */
    uint8_t *origin;            /* Per binding, a ta_binding_origin. */
    uint16_t *binding_escape;   /* Per binding, TA_ESCAPE_* bits. */
    uint16_t *escape;           /* Per function, TA_ESCAPE_* bits. */
    /* Per call, the binding it calls when it is a call (plain or optional) or a new of a name;
     * TA_RESOLVE_NONE for a tagged template, a direct eval or an unresolved name. */
    uint32_t *call_target;
} ta_resolved_flow;

/* Each table is an array and its count, in the compilation's arena. */
typedef struct {
    uint32_t source;
    uint32_t node_count; /* Nodes visited by resolution, including erased roots but not their children. */
    ta_resolved_scope *scopes;
    ta_resolved_binding *bindings;
    ta_resolved_reference *references;
    ta_resolved_function *functions;
    ta_resolved_class *classes;
    ta_resolved_element *elements;
    ta_resolved_call *calls;
    ta_resolved_callback_argument *callback_arguments;
    ta_resolved_capture *callback_captures;
    uint32_t callback_argument_count, callback_capture_count;
    ta_resolved_closure *function_closures;
    uint32_t function_closure_count;
    ta_resolved_step *steps;
    uint32_t step_count;
    ta_resolved_shape *shapes;
    ta_resolved_member *members;
    uint32_t scope_count, binding_count, reference_count, function_count, class_count, element_count,
        call_count, shape_count, member_count;
    uint32_t member_capacity; /* The entries members has room for. */
    /* Module-scope import bindings, collected once after the declaration walk, for shadow checks
     * before the type facts exist: indices into bindings. */
    uint32_t *import_bindings;
    uint32_t import_count;
    ta_resolved_flow flow; /* ta_resolve_relate's first step; zero when it did not run. */
    ta_resolved_relations relations; /* ta_resolve_relate's; zero when it did not run. */
    /* The symbols of the nodes the walks enter (an erased type's own, not its contents'), a bit
     * each, and whether one of them is a node the parser inserted: what the lowering's coverage
     * check asks of every function in one look (ta_tree_covers). */
    uint64_t symbols[(TA_GRAMMAR_SYMBOL_COUNT + 63) / 64];
    bool missing;
    bool direct_eval; /* A call anywhere in this source can name module bindings by string. */
    /* The first declaration where a statement stands alone, the body of a loop, an if, an else or a
     * label (an early error, 14.6.1, 14.7.1.1, 14.13.1): its start + 1, or 0. */
    uint32_t lone;
    /* At least the source's leaves (binding.c's ta_read_leaves): its nodes the walks enter, and the
     * bytes of the erased ones, whose contents they do not. */
    uint32_t leaf_bound;
} ta_resolved_source;

/* One site of another source mirrored into this source's relations, keyed by its target source,
 * source and site index; and a mirrored site whose field values still need translating. */
typedef struct {
    uint32_t target, source, site, local;
    uint32_t generation; /* The translation that last drained the site's fields. */
    bool used;
} ta_relation_mirror;

typedef struct {
    uint32_t from, to;
} ta_relation_pending;

typedef struct {
    ta_relation_mirror *entries;
    uint32_t capacity, count;
    ta_relation_pending *pending;
    uint32_t pending_count, pending_capacity;
} ta_relation_mirrors;

/* The counts a source's relation walk is charged against its work budget. */
typedef struct {
    uint64_t nodes, bindings, functions, fields;
} ta_relation_work_counts;

uint64_t ta_relation_work_limit(ta_relation_work_counts counts);

/* The linked program a relation walk may cross: a call to a closed function of another source
 * joins its arguments into that source's parameters, and a change queues the sources that depend
 * on it (callees through their parameters, callers through their results). */
typedef struct {
    ta_compilation *compilation;
    ta_arena *scratch;
    uint32_t source_count;
    ta_resolved_source **sources;
    const bool *closed; /* Per program function definition: every caller is known. */
    const uint32_t *definition_source, *definition_function; /* Per definition: its source and resolved function. */
    uint32_t definition_count;
    const uint32_t *source_function_count; /* Per source: its resolved functions. */
    const uint32_t *source_offset; /* Per source: its resolved functions' offset in closed_resolved. */
    const bool *closed_resolved; /* Per source and resolved function: every caller is known. */
    const uint32_t *const *targets; /* Per source: binding to program definition, or UINT32_MAX. */
    bool *predict; /* Sources whose member predictions must be refreshed. */
    bool *queued; /* Sources waiting in the worklist. */
    uint32_t *queue_next; /* Per source: the next queued source, or UINT32_MAX. */
    uint32_t queue_head, queue_tail;
    uint32_t generation; /* The translation whose mirrored fields are being drained. */
    uint64_t work; /* Flow walk nodes visited across linked refreshes. */
    uint64_t work_limit; /* Bound on work; past it facts become conservative unknowns. */
    bool result_grew; /* The source just refreshed grew a function's result. */
    bool exhausted; /* The work budget ran out. */
    ta_relation_mirrors mirrors;
    uint8_t *work_memory; /* Reused by each refresh walk. */
    size_t work_capacity;
    bool propagate; /* False during the final prediction walk. */
} ta_relation_link;

void ta_relation_enqueue(ta_relation_link *link, uint32_t source);
void ta_relate_unknown_all(ta_resolved_source *resolved);

/* One source's relation walk after the initial pass: flow passes with the linked call targets, or
 * a prediction pass over the facts they reached. */
typedef struct {
    ta_compilation *compilation;
    const ta_syntax *syntax;
    uint32_t source;
    ta_resolved_source *out;
    ta_relation_link *link;
    bool predict;
} ta_relation_refresh_request;

bool ta_relate_refresh(const ta_relation_refresh_request *request);

bool ta_erased_node(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node);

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
/* The first reference at or after start, or reference_count. */
uint32_t ta_tree_first_reference(const ta_resolved_source *resolved, uint32_t start);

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

/* Marks the classic for head let bindings whose only captures are reads in an immutable body
 * (every write in the update, every capturing closure made in the body, no eval) with by_value:
 * lowering keeps them as plain locals and each closure snapshots their value. Call after the eval
 * zones are marked (sees_eval). */
void ta_resolve_value_captures(ta_resolved_source *resolved);

/* Marks the function declarations a call may reach as definitions of the program, as a module's
 * own are (ta_resolved_binding.lifted): one directly in a function's body, the only binding of its
 * name in that scope, never written, whose code and the functions in it refer to no binding of an
 * enclosing function and make no direct eval; or, as well, the arrow or anonymous function
 * expression named by a const or a let never written. Its closure stays for every other use of the name.
 * Call after the eval zones are marked (sees_eval). */
void ta_resolve_lift(ta_resolved_source *resolved);

/* Follow stable aliases to the original binding. A cycle has no target. */
uint32_t ta_resolve_alias_target(const ta_resolved_source *resolved, uint32_t binding);

/* The binding whose local or cell holds the variable binding declares: the first declaration of
 * its legal redeclaration group (a parameter, var or function of one decoded name in a function
 * scope, or var declarations in a module instance's program scope), or binding itself when it
 * declares a variable alone. TA_RESOLVE_NONE when binding is out of range. */
uint32_t ta_resolve_canonical_binding(const ta_resolved_source *resolved, uint32_t binding);

/* A stable captured callee: the function declaration whose name binding is, when that binding is
 * one whose value never changes once its function's declarations are instantiated. binding is a
 * function declaration directly in the body of a function F (a function, an arrow or a method,
 * not a class field or static block): its scope is F's, not a block's or a loop's, which make a
 * new binding on each entry; the only binding of its name there (no parameter, var or second
 * function shares it); never written by name, from F or from a function inside it; and no direct
 * eval can reach it (F's scope, F, and the declaration itself see none). F's instantiation makes
 * the declaration's closure and initializes the binding with it before any statement of F runs
 * or any closure F makes can be called (a parameter default runs earlier, but sees only the
 * parameters, ta_lookup, and so do the closures it makes), so a reference inside F, or inside a
 * function nested in F, always reads the closure that same invocation of F made, and a function
 * that reads a binding X of F (or of a function around F) through the same chain of cells holds
 * the cell that closure holds for X (or, for a parameter captured by value, a cell holding the
 * same value, which never changes). The declaration's resolved function, or TA_RESOLVE_NONE.
 * Whether it is a generator or async is the closure's (ta_stable_closures, binding.c). */
uint32_t ta_resolve_stable_callee(const ta_resolved_source *resolved, uint32_t binding);

/* Fills the source's flow (ta_resolved_flow), for every source but one discovery scans, then
 * infers the source's relations (ta_resolved_relations) and gives each `.name` member that has no
 * entry yet and whose receiver's sites agree on the name's slot an entry of members: a read when a
 * site lists the name, a write only when every site does. Bounded: TA_RELATION_WIDTH sites a value,
 * a few walks of the tree, tables sized by the source's counts in the compilation's arena. False
 * when the arena runs out (the compilation's status says so). Call after ta_resolve_lift. */
bool ta_resolve_relate(const ta_resolve_request *request, ta_resolved_source *resolved);


#endif
