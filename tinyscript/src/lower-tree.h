/* Lowering from the syntax tree through the IR (d-tree-input, d-typed-ir): the frame the lowering
 * families share. Every grammar symbol of the language is accounted for: lowered by a case,
 * consumed by its parent, erased, or explicitly refused with a named diagnostic.
 *
 * A case is a grammar symbol and what to do on entering and on leaving its node. Each family keeps
 * its cases in an array of its own file (lower-tree-expression.c, -statement.c, -pattern.c,
 * -function.c); the frame puts the four together into a table by symbol, so a family adds a symbol
 * by adding a row to its array and nobody edits a shared switch. The same rows are the coverage: a
 * function compiles only when every node of its subtree has a case.
 *
 * The walk (ta_tree_lower) goes over a subtree with an explicit stack of frames, no recursion. Each
 * node's lowering leaves its values on a stack of results: an expression leaves one IR node, a
 * statement one or none, a token none. A node whose case has no leave passes its children's values
 * up as they are (a parenthesized expression, an expression statement, a declaration's list); a
 * node with a leave reads its children's values, ta_tree_values, and pushes its own, ta_tree_push.
 * A failing lowering classifies its outcome explicitly (ta_tree_outcome): WIDEN retries with wider
 * types, LIMIT reports an exhausted workspace or frame limit, EARLY reports a SyntaxError,
 * UNSUPPORTED reports a named profile refusal, and BUG reports an internal lowering error. */
#ifndef TA_TINYSCRIPT_LOWER_TREE_H
#define TA_TINYSCRIPT_LOWER_TREE_H

/* Source operator tables and dynamic intrinsics retain their runtime selectors at this boundary. */
#define TA_IR_LEGACY_OPERATORS
#include "ir.h"
#include "resolve.h"

typedef struct ta_tree_lowering ta_tree_lowering;
typedef struct ta_tree_frame ta_tree_frame;

/* Frame slots, or other words of a lowering, kept in a table that doubles at the arena's top as it
 * fills (ta_tree_keep_slot). */
typedef struct {
    uint32_t *slots;
    uint32_t count, capacity;
} ta_tree_slots;

/* The bindings a function lowers as dynamic (ta_tree_widen): at most TA_TREE_WIDENED named, past
 * which every binding of the function is (all). */
enum { TA_TREE_WIDENED = 256 };
typedef struct {
    uint32_t bindings[TA_TREE_WIDENED];
    uint32_t count;
    bool all;
    bool asked; /* A case asked for a widening the last lowering did not have. */
    bool result; /* A non-contract result is lowered as dynamic (ta_tree_widen_result). */
    bool generic_math; /* The function is no kernel: Math's methods are read and called as properties. */
    /* Direct recursion of a function whose result is inferred (d-summaries): the result its calls of
     * itself are taken to give, the one the lowering before inferred (0: none, they dispatch), kept
     * when the lowering infers it again (ta_tree_function); self_called when one dispatched. */
    uint8_t self_result;
    bool self_called;
} ta_tree_widening;

/* The most Math methods a kernel calls by their operations, each guarded once (ta_tree_math_guard). */
enum { TA_TREE_MATH_NAMES = 8 };

/* What the walk does after a node's enter: its children, one field's child, none, or the node itself
 * (a block frame around a statement that is no block, ta_tree_using_body). */
typedef enum { TA_TREE_CHILDREN, TA_TREE_FIELD, TA_TREE_NONE, TA_TREE_SELF } ta_tree_visit;
typedef enum { TA_TREE_USE_VALUE, TA_TREE_USE_CONDITION, TA_TREE_USE_DISCARD } ta_tree_use;

/* A node being lowered: where it is, where its children's values start, and the case's own state. */
struct ta_tree_frame {
    tinyparse_tree_cursor_storage node;
    uint32_t values; /* The height of the value stack when the node was entered. */
    uint32_t state[3]; /* The case's: a definition, a local, an IR node. */
    uint32_t member_definition; /* A member call's proven definition + 1, set at its member tail; 0: none. */
    uint32_t call; /* A direct call's resolved call index, set on entering its chain. */
    const ta_callback_specialization *callback_formal; /* A helper variant's rewritten callback formal. */
    uint16_t symbol;
    uint8_t use; /* ta_tree_use: what the consumer observes. */
    uint8_t visit; /* ta_tree_visit; enter may change it. */
    uint8_t field; /* With TA_TREE_FIELD: the field whose child alone is walked. */
    bool leaving; /* Its children are done. */
    uint8_t member_slot; /* One-based predicted slot of the pending key, never proof of its value. */
    uint32_t taken; /* The temporaries taken when it was entered (ta_tree_take_temporary). */
};

typedef bool (*ta_tree_step)(ta_tree_lowering *lowering, ta_tree_frame *frame);

/* How coverage reads a symbol's subtree: checked node by node, or the case's own (types, comments),
 * which the walk does not enter either. */
typedef enum { TA_TREE_WALKED, TA_TREE_OPAQUE } ta_tree_coverage;

typedef struct {
    uint16_t symbol; /* ta_grammar_symbol */
    uint8_t coverage; /* ta_tree_coverage */
    ta_tree_step enter, leave; /* Either may be NULL. */
} ta_tree_case;

typedef struct {
    const ta_tree_case *cases;
    uint32_t count;
} ta_tree_cases;

/* Each family's rows (one file each), and the frame's own: punctuation and comments. */
extern const ta_tree_cases ta_tree_expression_cases;
extern const ta_tree_cases ta_tree_statement_cases;
extern const ta_tree_cases ta_tree_pattern_cases;
extern const ta_tree_cases ta_tree_function_cases;
extern const ta_tree_cases ta_tree_class_cases;
extern const ta_tree_cases ta_tree_frame_cases;
extern const ta_tree_cases ta_tree_module_cases; /* import() (lower-tree-module.c). */
extern const ta_tree_cases ta_tree_enum_cases; /* TypeScript enums (lower-tree-enum.c). */

/* What a name means where it is read (ta_tree_resolve), from the resolve pass's references: a local
 * of the function being lowered, or a top-level function it calls directly. */
typedef enum {
    TA_TREE_NAME_NONE, TA_TREE_NAME_LOCAL, TA_TREE_NAME_FUNCTION, TA_TREE_NAME_CELL,
    TA_TREE_NAME_MODULE, /* A module binding (ta_tree_module_name): a global; index is the resolve pass's binding. */
    TA_TREE_NAME_SESSION, /* A session variable of the request (ta_tree_session_name): index is its realm slot. */
    TA_TREE_NAME_GLOBAL /* A name no declaration binds, in a program with scripts (ta_tree_global_name): the realm's,
                         * by its name; index is the name's interned string. */
} ta_tree_name_kind;

typedef struct {
    uint8_t kind; /* ta_tree_name_kind */
    uint8_t type; /* A local's type code. */
    uint32_t index; /* A local's slot, or a function's definition. */
    uint32_t site; /* A global's: its identifier's site, where a write's ReferenceError is reported; 0 for others. */
} ta_tree_name;

/* A member's explicit field contract and predicted slot (lower-tree-expression.c). */
typedef struct { uint32_t slot; uint8_t value_type; bool optional; bool uninitialized; } ta_tree_field_contract;

/* A binding of the function held in a frame local: the resolve pass's binding, the slot and its
 * type. A binding that has none yet is not bound yet (a lexical one in its temporal dead zone). A
 * binding a nested function captures is a cell: its slot holds the cell's handle (an i32), and its
 * value, tagged, is read and written through the cell (ta_tree_name_read, ta_tree_name_write). */
typedef struct {
    uint32_t binding;
    uint32_t slot;
    uint8_t type;
    bool cell;
    /* A captured parameter nothing assigns (ta_tree_constant_capture), or a for-let binding the
     * resolver marked by_value: a plain local, and each closure that captures it gets a new cell
     * holding its value (ta_tree_capture). */
    bool by_value;
    /* A cell's binding that nothing writes once initialized (ta_tree_shadow): one past the plain
     * local that holds its value too, which this function's reads take; 0 for none. */
    uint32_t shadow;
    uint8_t shadow_type;
    /* A cell's: the scalar every value it holds meets (ta_tree_cell_contract), which a read of it
     * checks and unboxes; TA_DYNAMIC for none, 0 before it is decided. */
    uint8_t cell_contract;
} ta_tree_local;

/* A stable private record local whose record literal is held in scalar field locals instead of a
 * record allocation: every reference of the binding is a direct specialized call argument. */
typedef struct {
    uint32_t binding;
    uint32_t slot; /* The bound local's slot, filled after its declaration is bound. */
    uint32_t count;
    const ta_image_layout *layout;
    uint32_t fields[TA_LITERAL_FIELDS]; /* Hidden local slot per literal field ordinal. */
    uint8_t types[TA_LITERAL_FIELDS];
} ta_tree_private_record;

/* A pending private multi-result call: its IR node (CALL_MULTI or the snapshot sequence around
 * it), the caller lane locals, the planned consumer, and the result field keys for a local
 * alias's member reads. */
typedef struct {
    uint32_t value;
    uint32_t site;
    uint8_t count;
    uint8_t types[TA_LITERAL_FIELDS];
    uint32_t slots[TA_LITERAL_FIELDS];
    const ta_image_layout *layout;
    uint32_t binding; /* The alias binding, or TA_RESOLVE_NONE for a direct consumer. */
    uint8_t consumer;
    uint8_t consumed;
    uint8_t fields[TA_LITERAL_FIELDS];
    uint32_t member;
} ta_tree_multi_result;

/* The most frame slots the collections' iterator protocol shares in a function (ta_pattern_walk.shared_used is a 32-bit mask). */
enum { TA_TREE_COLLECTION_SLOTS = 32 };
/* Known callbacks evaluated while lowering one function: their capture cell handles wait in
 * temporary slots until the call that consumes them. */
typedef struct {
    const ta_callback_specialization *specialization;
    uint32_t slots[TA_SOURCE_PARAMETERS];
    uint8_t count;
} ta_tree_callback_env;

/* The typed outcome of a lowering attempt: distinguishes expected retries and named diagnostics
 * from an internal lowering bug. */
typedef enum {
    TA_TREE_OUTCOME_OK = 0,
    TA_TREE_OUTCOME_WIDEN,
    TA_TREE_OUTCOME_LIMIT,
    TA_TREE_OUTCOME_EARLY,
    TA_TREE_OUTCOME_UNSUPPORTED,
    TA_TREE_OUTCOME_BUG
} ta_tree_outcome;

struct ta_tree_lowering {
    ta_compilation *compilation;
    ta_program *program;
    ta_body *body;
    ta_place *place; /* The source's place: errors and throw sites. */
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    uint32_t function; /* The resolve pass's entry of the function being lowered. */
    /* Eval code's completion value (ta_tree_eval_code): the local each expression statement writes,
     * which the statements that start one again set to undefined, and the body returns. Inside a
     * finally it is the finally's own local (ta_tree_finally_enter): a finally that completes
     * normally keeps the try's value. */
    bool completes;
    uint32_t completion;
    ta_bytes text; /* The source's text. */
    const ta_tree_case *const *cases; /* By symbol. */
    ta_ir ir;
    /* The walk's frames, in chunks of TA_TREE_FRAME_CHUNK from the arena's top that never move, so a
     * frame stays where it is while the walk goes deeper (ta_tree_frame_at, ta_tree_push_frame). */
    ta_tree_frame **frame_chunks;
    uint32_t frame_count, frame_capacity, frame_chunk_capacity;
    uint32_t *values;
    uint32_t value_count, value_capacity;
    /* Where the arena's top was after the value stack or a table last grew (ta_tree_push,
     * ta_tree_add_entry, ta_tree_take_entry), or 0: the attempt gives the top back from there too. */
    size_t grown_low;
    ta_tree_local *locals; /* From the arena's top while an attempt runs, growing (ta_tree_add_entry). */
    uint32_t local_count, local_capacity;
    ta_tree_private_record *private_records; /* Stable private record locals of this attempt. */
    uint32_t private_record_count, private_record_capacity;
    ta_tree_multi_result *multi_results; /* Pending private multi-result calls of this attempt. */
    uint32_t multi_result_count, multi_result_capacity;
    uint32_t arguments; /* The arguments object's slot, one-based; 0 when the function makes none. */
    /* The arguments object is made when first read (ta_tree_arguments_value): its slot holds undefined
     * until then. arguments_read is the last such read, whose .length reads the call's count instead. */
    bool arguments_lazy;
    uint32_t arguments_read;
    uint32_t overflow; /* The slot of the arguments past the width (d-call-overflow), one-based; 0 when it takes none. */
    uint8_t returns; /* The type the returns give so far, 0 before the first. */
    /* A multi-result return's direct plain layout literal fields, before shape_literal construction. */
    uint32_t result_fields[TA_LITERAL_FIELDS];
    uint32_t result_field_count;
    bool result_literal;
    ta_tree_widening *widening; /* The bindings this function lowers as dynamic, kept across its lowerings. */
    tinyparse_tree_cursor_storage refused; /* The first node whose case refused, for the error. */
    bool has_refused;
    ta_tree_outcome outcome;
    const char *early; /* A message a case refused with (ta_tree_early_error, ta_tree_unsupported), reported at refused, */
    ta_tinyscript_status early_status; /* with this status. */
    /* A member target whose tails before its last include a call (f().p = v, o.m()[k]++): the chain at
     * frames[reference_frame] is lowered to its object and key, its last tail not read, while
     * reference_end, its end byte, is not 0 (ta_tree_member_reference). */
    uint32_t reference_end, reference_frame;
    /* What that target's chain makes where it ends, inside an optional chain's block when it has one
     * (lower-tree-expression.c): 0, its object and key; TA_TREE_REFERENCE_DELETE, the property deleted
     * (delete a?.b); TA_TREE_REFERENCE_METHOD, the property read as a method, its receiver kept in
     * reference_receiver ((a?.b)()). */
    uint8_t reference_use;
    uint32_t reference_receiver;
    uint32_t this_cell; /* A derived constructor's or an arrow's this cell: its local + 1, or 0 (lower-tree-class.c). */
    /* A derived constructor with a return inside a try that catches (ta_tree_derived_return): the
     * block its body runs in, which such a return leaves with its value in derived_kept (its local +
     * 1), and after which its one return makes the check; 0 for none. */
    uint32_t derived_exit, derived_kept;
    uint32_t new_target_cell; /* An arrow's new.target: its cell's local + 1, or 0 (lower-tree-function.c). */
    uint32_t arguments_cell; /* An arrow's arguments, its function's object: its cell's local + 1, or 0. */
    uint32_t home_cell; /* An arrow's super: its method's home object cell, the local holding it + 1, or 0. */
    uint32_t callee_cell; /* An arrow's super(): its constructor's function object's cell, local + 1, or 0. */
    /* The identifiers (their start bytes) read directly in their binding's dead zone, a parameter's
     * default's (a = b, b), a let's or a const's before it, a for-in's or for-of's head's: each
     * throws a ReferenceError when it runs (ta_tree_dead_name). A table like the slots' (ta_tree_keep_slot). */
    ta_tree_slots dead_reads;
    uint32_t parameter_zone; /* Where the parameters' dead zone begins (ta_tree_prologue); UINT32_MAX for none. */
    ta_tree_frame *top_using; /* A module's top level with using declarations: the frame holding its resources, or NULL. */
    ta_tree_slots spare; /* Frame slots no pattern, scope or statement uses any more (ta_tree_slot). */
    /* The frame slots every spread of an iterable of the function shares for the iterator protocol
     * (ta_tree_spread): that code runs no expression of the frame, so two never overlap. */
    uint32_t collection_slots[TA_TREE_COLLECTION_SLOTS];
    uint32_t collection_slot_count;
    /* The temporaries ta_tree_take_temporary gave out, in order: a statement of a statement list gives back
     * those it took when it is lowered (ta_tree_close). */
    uint32_t *taken; /* Growing as locals does (ta_tree_take_entry). */
    uint32_t taken_count, taken_capacity;
    uint32_t instance_fields_cell; /* An arrow's super(): its constructor's class.fields cell, local + 1, or 0. */
    uint32_t fields_cell; /* While a class evaluates: its instance fields' list's cell local + 1, or 0. */
    /* While an auto-accessor's getter and setter are made: the cell local + 1 of its storage's
     * private name, which each captures as accessor.storage; else 0. */
    uint32_t accessor_storage;
    /* While a decorated class evaluates: the local + 1 of its decorator record (decoratorsBegin's,
     * the decorators helper's), else 0. */
    uint32_t decorations;
    /* While an enum member's initializer lowers at run time (lower-tree-enum.c): the enum's object's
     * local + 1 and its first declaration, whose members its initializers name; enum_object 0 otherwise. */
    uint32_t enum_object, enum_group, enum_member; /* enum_member: the member whose initializer it is. */
    /* A const enum's member read at the head of a longer chain (P.L.toFixed()), its constant the
     * chain's first value: the head's and the first link's starts + 1, which lower to nothing; 0 otherwise. */
    uint32_t enum_skip_head, enum_skip_link;
    /* A chain on super goes on after its first tails (ta_tree_super_chain): where they end; 0 otherwise. */
    uint32_t super_skip_end;
    /* A kernel's Math (d-patched-builtins): its body is lowered twice, once calling the methods by
     * their operations and once reading them as properties, the first taken when every method it
     * calls is still the original. generic is the second body's widening (NULL: no kernel here). */
    ta_tree_widening *generic;
    bool math_generic; /* This body reads Math's methods as properties. */
    uint32_t math_names[TA_TREE_MATH_NAMES]; /* The methods the first body calls: their interned names. */
    uint32_t math_name_count;
    bool math_number; /* The first body converts with Number(x) by its operation: Number is guarded too. */
    ta_tree_callback_env *callback_envs;
    uint32_t callback_env_count, callback_env_capacity;
};

/* A frame of the walk by its depth (ta_tree_lowering's frame_chunks). */
enum { TA_TREE_FRAME_CHUNK = 64, TA_TREE_FIRST_FRAME_CHUNKS = 8 };
static inline ta_tree_frame *ta_tree_frame_at(const ta_tree_lowering *lowering, uint32_t depth)
{
    return &lowering->frame_chunks[depth / TA_TREE_FRAME_CHUNK][depth % TA_TREE_FRAME_CHUNK];
}

/* What an attempt takes at the top for its first frames: a chunk and the table of chunks. */
enum { TA_TREE_FRAME_BYTES = TA_TREE_FRAME_CHUNK * sizeof(ta_tree_frame) + TA_TREE_FIRST_FRAME_CHUNKS * sizeof(ta_tree_frame *) };
/* Points the lowering's frames at their first chunk and table at bytes. */
void ta_tree_frames(ta_tree_lowering *lowering, uint8_t *bytes);
/* Room for one more frame, a chunk more when they are full; false when the workspace has none (LIMIT). */
bool ta_tree_frame_room(ta_tree_lowering *lowering);

/* Moves node to its child under field; false when it has none (node is then undefined). */
bool ta_tree_child(const ta_tree_lowering *lowering, ta_grammar_field field, tinyparse_tree_cursor_storage *node);
bool ta_tree_has_operator(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The node's source text. */
ta_bytes ta_tree_text(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The node's throw site: its start byte plus one (ta_mark_token). */
uint32_t ta_tree_site(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* The values the frame's children left, in order. */
ta_ir_children ta_tree_values(const ta_tree_lowering *lowering, const ta_tree_frame *frame);
/* Leaves a value for the parent; false when there is no room or the node is 0 (the IR ran out). */
bool ta_tree_push(ta_tree_lowering *lowering, uint32_t node);

/* What the identifier at node means at this point of the function. */
ta_tree_name ta_tree_resolve(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The same for a binding of the resolve pass, by its index. */
ta_tree_name ta_tree_binding_name(ta_tree_lowering *lowering, uint32_t binding);
/* The resolve pass's binding the identifier at node refers to, or TA_RESOLVE_NONE. */
uint32_t ta_tree_binding_at(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The explicit scalar element contract of the collection expression at node: the resolver
 * binding fact for a name (through stable aliases), else the unified hints query. slot is
 * UINT32_MAX; value_type 0 when the expression has no explicit scalar element contract. */
ta_tree_field_contract ta_tree_element_contract(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* A specialized variant's source parameter count and type, or the function's own. */
uint32_t ta_function_source_parameters(const ta_function *function);
uint8_t ta_function_source_type(const ta_function *function, uint32_t index);
/* A private record local's declaration: when every reference of binding is a specialized call
 * argument, replace the record literal with field locals and return the declaration's value (0
 * leaves the literal as it is). attach records the bound local's slot. */
typedef struct {
    ta_tree_lowering *lowering;
    uint32_t binding;
    uint32_t literal;
} ta_tree_private_record_request;
uint32_t ta_tree_private_record_begin(ta_tree_private_record_request request);
void ta_tree_private_record_attach(ta_tree_lowering *lowering, uint32_t binding);

/* The program, source and resolved tables a callable binding lookup reads. */
typedef struct {
    const ta_program *program;
    uint32_t source;
    const ta_resolved_source *resolved;
} ta_callable_source;
/* The definition a binding's stable callable identity names: its lifted definition, a module function
 * or import resolved to a definition for good (never a mutable or live import binding), or the
 * target of local or module aliases; UINT32_MAX for none. */
uint32_t ta_callable_definition(ta_callable_source at, uint32_t binding);
/* Binds the binding declared by the identifier at node to a new frame local of type; the local's
 * slot, or UINT32_MAX when the frame is full or the identifier declares nothing of this function. */
uint32_t ta_tree_declare(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint8_t type);
/* The same for a binding of the resolve pass (a var hoisted to the function's start). */
uint32_t ta_tree_declare_binding(ta_tree_lowering *lowering, uint32_t binding, uint8_t type);
/* A var, function or parameter of the same name declared earlier in the binding's scope: the
 * binding is made a name of its local, whose slot is *slot (UINT32_MAX when it is the first).
 * False when a lexical declaration shares the name, an early error ta_resolve_redeclared reports
 * before lowering. */
bool ta_tree_redeclare(ta_tree_lowering *lowering, uint32_t binding, uint32_t *slot);
/* ToBoolean of a value (lower-tree-statement.c): a TA_BOOLEAN node, chosen by the value's type; 0 when the type has no truth here. */
uint32_t ta_tree_truth(ta_tree_lowering *lowering, uint32_t value, uint32_t site);
/* Evaluates value once, accepts exactly want (NUMBER, BOOLEAN or STRING), and returns it
 * unboxed. A mismatch traps through IR unreachable, never coerces or raises a guest exception.
 * A statically wrong value still runs for its effects. Every nonzero node has type want,
 * including a statically trapping expression; 0 reports lowering failure. */
uint32_t ta_tree_assert_scalar(ta_tree_lowering *lowering, uint32_t value, uint8_t want);
/* The source annotation, including while lowering a generic or closure body; 0 for none. */
uint8_t ta_tree_result_contract(const ta_tree_lowering *lowering);
/* A returned value checked against the source's result annotation: its scalar contract, or its
 * optional one (undefined or the scalar, kept tagged); unchanged without either. 0 on failure. */
uint32_t ta_tree_assert_result(ta_tree_lowering *lowering, uint32_t value);
uint32_t ta_tree_assert_optional(ta_tree_lowering *lowering, uint32_t value, uint8_t want);
/* Apply only an explicit scalar annotation recorded on the binding. Optional parameters keep
 * undefined; a binding without a scalar contract leaves value unchanged. */
uint32_t ta_tree_assert_binding(ta_tree_lowering *lowering, uint32_t binding, uint32_t value);
/* Refuses for a binding that needs a type wider than the one it was given: returns false, and the
 * function is lowered again with the binding dynamic (a local ta_tree_declare makes, a parameter). */
bool ta_tree_widen(ta_tree_lowering *lowering, uint32_t binding);
/* Widens a non-contract result to dynamic (for example an explicit void returning a value). */
bool ta_tree_widen_result(ta_tree_lowering *lowering);
/* Refuses with an early error (a SyntaxError, ECMA-262's early errors) at node: returns false, and
 * the compilation fails with message there. message is static text. */
bool ta_tree_early_error(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const char *message);
/* Refuses with a named reason (TA_TINYSCRIPT_UNSUPPORTED) at node for a construct outside the
 * supported profile, whatever the types. message is static text. */
bool ta_tree_unsupported(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const char *message);
/* Classifies a failed lowering attempt into its typed outcome. */
ta_tree_outcome ta_tree_classify_failure(const ta_tree_lowering *lowering);
/* Whether the function being lowered is eval code's (ta_wrapped_function.eval); through_arrows: or an
 * arrow inside it, which has eval code's new.target. */
bool ta_tree_eval_code(const ta_tree_lowering *lowering, bool through_arrows);
/* The cell handle a cell local holds, for an operand of a closure's capture (a direct eval's environment). */
uint32_t ta_tree_local_cell(ta_tree_lowering *lowering, uint32_t slot);
/* Whether this in the function being lowered is bound as a non-strict function binds it: a body
 * Function made with no "use strict" directive, or an arrow in it (d-function-this). */
bool ta_tree_sloppy_this(const ta_tree_lowering *lowering);
/* A function's frame is full: a LIMIT naming its locals, at the node lowered now. UINT32_MAX. */
uint32_t ta_tree_frame_full(ta_tree_lowering *lowering);
/* The diagnostic of a lowering that kept a message: an early error, a limit, or a refusal. */
bool ta_tree_report(const ta_place *reader, const ta_tree_lowering *lowering);
/* What an attempt takes from the arena's top beside its frame and value stacks to begin with: room
 * for TA_TREE_FIRST_ENTRIES locals and temporaries taken, which double as they fill (ta_tree_tables). */
enum { TA_TREE_FIRST_ENTRIES = 32, TA_TREE_TABLE_BYTES = TA_TREE_FIRST_ENTRIES * (sizeof(ta_tree_local) + sizeof(uint32_t)) };
/* Points the lowering's locals and taken at the tables at bytes. */
void ta_tree_tables(ta_tree_lowering *lowering, uint8_t *bytes);
/* A table of the walk doubled at the arena's top, its entries copied; NULL when the workspace has no room. */
typedef struct { const void *entries; uint32_t count, *capacity; size_t size; } ta_tree_growth;
void *ta_tree_grow_table(ta_tree_lowering *lowering, ta_tree_growth table);
/* Adds a binding's local entry; false past TA_MAX_LOCALS (the frame's LIMIT) or the workspace. */
bool ta_tree_add_entry(ta_tree_lowering *lowering, ta_tree_local entry);
/* A lowering whose IR ran out of the compilation's arena: LIMIT at the node it stopped at (a larger
 * workspace compiles it). */
bool ta_tree_exhausted(ta_place *reader, const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *whole);

/* lower-tree-function.c: what runs before the function's body (its statement_block at body), its
 * hoisted function declarations, as one statement in *prologue (0 for none); false refuses. */
bool ta_tree_prologue(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t *prologue);
/* Whether the parameter at index has a default or a pattern, or is the rest: the prologue binds it. */
bool ta_tree_parameter_form(const ta_function *source, uint32_t index);
/* A definition's function as a value, unboxed: its table slot, or in a linked image (and the
 * built-ins') a closure of it, since a slot there names the program's function. */
uint32_t ta_tree_definition_function(ta_tree_lowering *lowering, uint32_t definition, uint32_t site);
/* console.log(args.join(separator)) in a main called with the command line: log_arguments; 0 otherwise. */
uint32_t ta_tree_arguments_log(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* __namespace__() in a module's generated namespace module (imports.c, ta_write_namespace): its
 * namespace object, made by namespace_new from its plan's index. 0 for any other chain. */
uint32_t ta_tree_namespace_new(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* A generator's completion with value (27.5.3.2): generator_return, in a generator's generic
 * entry; value itself anywhere else. */
uint32_t ta_tree_generator_result(ta_tree_lowering *lowering, uint32_t value);
/* A return of value from where the lowering is, through the finally blocks it crosses
 * (lower-tree-statement.c); 0 when it cannot be made. */
uint32_t ta_tree_returning(ta_tree_lowering *lowering, uint32_t value, uint32_t site);
/* A cleanup's entry block and its dispatch, the node made right after it; the entry's index is the
 * completion kind's local (0 when it completed normally; each exit through it sets its own code
 * and branches to the entry), the next local is free for a thrown value. 0 when the frame is full.
 * A frame of symbol array_pattern whose state[2] is an entry is a cleanup too (lower-tree-pattern.c
 * pushes one per open array pattern around an expression that yields). */
uint32_t ta_tree_open_cleanup(ta_tree_lowering *lowering);
/* A block's function declarations, made as the block is entered (14.2.3); false when one fails. */
bool ta_tree_block_functions(ta_tree_lowering *lowering, const ta_tree_frame *frame);
bool ta_tree_clause_functions(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *body, uint32_t into);
/* The own body of a function that names arguments: its generic entry called through dispatch. */
uint32_t ta_tree_dispatch_entry(ta_tree_lowering *lowering);

/* lower-tree-function.c, names held in cells. A name ta_tree_resolve found (a local or a cell): its
 * value, an IR node; and name = value as a statement. 0 refuses. */
uint32_t ta_tree_name_read(ta_tree_lowering *lowering, const ta_tree_name *name);
/* The function's arguments object, made first when it is made lazily (ta_tree_lowering.arguments_lazy). */
uint32_t ta_tree_arguments_value(ta_tree_lowering *lowering);
uint32_t ta_tree_name_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value);
/* Declares the binding the identifier at node declares and initializes it with value, a local of
 * the value's type, or a cell when a nested function captures it: a statement, 0 refuses. */
uint32_t ta_tree_initialize(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t value);
/* The same, for a binding of the resolve pass (one no node starts, as a class's inner name). */
uint32_t ta_tree_initialize_binding(ta_tree_lowering *lowering, uint32_t binding, uint32_t value);
/* The resolve pass's binding the identifier at node declares (TA_RESOLVE_NONE for none). */
uint32_t ta_tree_declared(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* lower-tree-function.c, for classes. The closure of a class's constructor or method: the nested
 * function id, made with the captures its node refers to (none for a NULL node: a default
 * constructor). 0 refuses. */
typedef struct {
    const tinyparse_tree_cursor_storage *node;
    uint32_t id;
} ta_tree_member_site;
uint32_t ta_tree_member_closure(ta_tree_lowering *lowering, const ta_tree_member_site *site);
/* Gives the binding a cell, uninitialized, unless it has a local already: *statement makes it, 0
 * when it had one. false refuses. */
bool ta_tree_cell_declare(ta_tree_lowering *lowering, uint32_t binding, uint32_t *statement);
/* The cells of the captured let, const, class and function bindings of the block scope opening at
 * node, each holding the dead zone's mark: statements pushed (into 0) or attached to into. */
/* await (27.7.5.3) of operand in an async body: the generator's yield, resumed by the promise
 * driver with the fulfilled value or thrown into with the reason. 0 outside an async body. */
uint32_t ta_tree_await(ta_tree_lowering *lowering, uint32_t operand, uint32_t site);
/* Whether the formal parameter at node is TypeScript's this parameter, erased (ta_this_parameter). */
bool ta_tree_this_parameter(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
bool ta_tree_block_cells(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t into);

/* lower-tree-class.c. What a nested function is to its class: a method (of a class, or of an
 * object literal), the explicit constructor, or the default one, whose node is the class itself;
 * none for every other function. */
typedef enum {
    TA_TREE_MEMBER_NONE, TA_TREE_MEMBER_METHOD, TA_TREE_MEMBER_CONSTRUCTOR, TA_TREE_MEMBER_DEFAULT,
    TA_TREE_MEMBER_INITIALIZER, /* A field's value, an expression its unit returns. */
    TA_TREE_MEMBER_BLOCK, /* A static block. */
    TA_TREE_MEMBER_AUTO_ACCESSOR, /* An auto-accessor's getter or setter, its node the field. */
} ta_tree_member_kind;
typedef struct {
    const ta_syntax *syntax;
    ta_place *place;
    const ta_lexical *lexical;
} ta_tree_class_unit;
/* The member the unit's function is (ta_tree_member_kind), with node at the node it lowers from. */
uint8_t ta_tree_class_member(const ta_tree_class_unit *unit, tinyparse_tree_cursor_storage *node);
/* A class constructor's check that it was called with new, as a statement; 0 for another function. */
uint32_t ta_tree_class_prologue(ta_tree_lowering *lowering);
/* Whether the constructor around the code has parameter properties (TypeScript's public x), which its super() defines. */
bool ta_tree_has_parameter_properties(ta_tree_lowering *lowering);
/* A base class constructor's parameter properties assigned (this.total = total), a statement for the
 * prologue once the parameters are bound; 0 for none, or with ir.failed set when it cannot. */
uint32_t ta_tree_parameter_properties(ta_tree_lowering *lowering);
/* A default constructor's tree (its class has no fields and no heritage); 0 refuses. */
uint32_t ta_tree_default_constructor(ta_tree_lowering *lowering);
/* An auto-accessor's getter or setter: this's storage read, or written with its argument. */
uint32_t ta_tree_auto_accessor(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *field);
/* super(arguments), super.name and super[key] as a chain's head: the whole chain lowered, its
 * value pushed. */
/* Where a chain on super goes on after the tails ta_tree_super_chain lowered: end, where the tails
 * after them start (0: none), which the chain then takes as any value's; receiver, the local that
 * holds this when the next tail calls the property read, super.x`t` or super.x?.().y, else
 * UINT32_MAX. */
typedef struct {
    uint32_t end, receiver;
} ta_tree_super_rest;
/* A chain on super: its first tails, super(...), super.x or super[k] and super.x(...), lowered;
 * rest says how the chain goes on. 0 refuses. */
uint32_t ta_tree_super_chain(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, ta_tree_super_rest *rest);
/* A native function called through the dispatch driver with undefined as its receiver and count
 * tagged arguments: its result, tagged; 0 when the image's frame is narrower. */
typedef struct {
    uint32_t native, count, site;
    const uint32_t *values;
} ta_tree_native_call;
uint32_t ta_tree_native(ta_tree_lowering *lowering, const ta_tree_native_call *call);
/* import.meta in a module: its object, made at the first read (ta_import_meta, binding.c); 0 refuses. */
uint32_t ta_tree_import_meta(ta_tree_lowering *lowering, uint32_t site);
/* this in a function (9.4.4, ResolveThisBinding): a generic entry's receiver, a derived
 * constructor's this cell checked, undefined in a direct definition; 0 in an arrow (refused). */
uint32_t ta_tree_class_this(ta_tree_lowering *lowering);
/* super.name or super[key] as a method, (super.m)(): its value read with this, which is kept in
 * *receiver for the call (lower-tree-class.c). 0 for any other chain on super. */
uint32_t ta_tree_super_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, uint32_t *receiver);

/* super.name and super[key] as a target written, or read and written (lower-tree-class.c): setup
 * keeps this, the key (converted once) and the super base in locals, in the order 13.3.7 gives;
 * get reads the property with this as the receiver; set writes a tagged value and throws a TypeError
 * when the write is refused. */
typedef struct {
    uint32_t this_local, base_local, key_local, site;
    bool read; /* Given: the place is read before it is written, so its key is converted in setup. */
} ta_tree_super_place;
uint32_t ta_tree_super_place_setup(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, ta_tree_super_place *place);
uint32_t ta_tree_super_get(ta_tree_lowering *lowering, const ta_tree_super_place *place);
uint32_t ta_tree_super_set(ta_tree_lowering *lowering, const ta_tree_super_place *place, uint32_t value);
/* The cell holding super's home object (13.3.7.1): a method's last closure cell, or the one an
 * arrow captured from it; 0 where there is none. */
uint32_t ta_tree_home_cell(ta_tree_lowering *lowering);
/* Where a node's first token starts, past the comments the grammar puts first in it: a method's
 * closure is made at its parameters' first token (the resolve pass's ta_leading_start). */
/* A frame local of the type for a value an expression keeps a while: a spare one of the type (a
 * slot a finished statement or pattern gave back), else a new one; UINT32_MAX when the frame is full. */
uint32_t ta_tree_take_temporary(ta_tree_lowering *lowering, uint8_t type);
/* A frame slot of the type: the spare one given back last, else a new local; UINT32_MAX when the
 * frame is full. Nothing records it: the caller gives it back (ta_tree_keep_slot to lowering->spare). */
uint32_t ta_tree_slot(ta_tree_lowering *lowering, uint8_t type);
/* Appends slot to slots, the table doubled at the arena's top when full; false when the workspace
 * has no room (the IR is then failed, a LIMIT). */
bool ta_tree_keep_slot(ta_tree_lowering *lowering, ta_tree_slots *slots, uint32_t slot);
/* A completion local's write of value: undefined for a statement of no value (ta_tree_completes). */
uint32_t ta_tree_completion_write(ta_tree_lowering *lowering, uint32_t value);
/* The temporaries taken since lowering->taken_count was taken, given back as spares. */
void ta_tree_give_back(ta_tree_lowering *lowering, uint32_t taken);
/* Whether a declaration at node keeps what it holds past its end: a using or await using
 * declaration, whose resources are disposed of when its block or module ends. */
bool ta_tree_keeps_resources(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
uint32_t ta_tree_token_start(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node);
/* Moves to the node's first child that is no comment or space: a key's leaf after a comment in it.
 * False, unmoved, when it has none. */
bool ta_tree_first_token_child(const ta_syntax *syntax, tinyparse_tree_cursor *cursor);
/* The lexical function whose this an arrow's is: the nearest enclosing function that is no arrow
 * (the body's own when it is none); NULL at the top level. */
const ta_lexical *ta_tree_this_function(const ta_tree_lowering *lowering);
/* The class.fields cell of the constructor super() runs in (its closure's, or the one an arrow
 * captured from it), as a handle; 0 when it has none. */
uint32_t ta_tree_instance_fields_cell(ta_tree_lowering *lowering);
/* new.target (13.3.12): the entry's lane, an arrow's captured cell, undefined where none; 0 refuses. */
uint32_t ta_tree_new_target(ta_tree_lowering *lowering);
/* A derived constructor's returns: each value through TA_INTRINSIC_DERIVED_RESULT with its this
 * cell (15.7.14, [[Construct]] steps 10 to 12). false when the IR ran out. */
bool ta_tree_class_returns(ta_tree_lowering *lowering);
/* left instanceof right, both evaluated: a TA_BOOLEAN node; 0 refuses. */
typedef struct {
    uint32_t left, right, site;
} ta_tree_operands;
uint32_t ta_tree_instanceof(ta_tree_lowering *lowering, const ta_tree_operands *operands);
/* #x where it is read (o.#x, #x in o): its private name's symbol, tagged; 0 refuses (an undeclared
 * name is an early error). */
uint32_t ta_tree_private_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* What a binding does with the names of its target (lower-tree-pattern.c): declares them, as var,
 * let, const, a parameter or a catch parameter, or assigns to targets that exist, as an assignment
 * or a for-in or for-of head without a declaration does. */
typedef enum {
    TA_TREE_BIND_VAR, TA_TREE_BIND_LET, TA_TREE_BIND_CONST, TA_TREE_BIND_PARAMETER, TA_TREE_BIND_CATCH,
    TA_TREE_BIND_ASSIGN
} ta_tree_binding_kind;

typedef struct {
    /* binding_target, identifier, array_pattern or object_pattern; pattern_element or
     * formal_parameter, whose initializer is applied; rest_pattern. With ASSIGN, the left side as
     * the expression grammar parsed it: array, object, a name, a member, parenthesized. */
    tinyparse_tree_cursor_storage target;
    uint32_t value; /* The IR node of the value bound, evaluated once; 0 for undefined. */
    uint8_t kind; /* ta_tree_binding_kind */
} ta_tree_bind_request;

/* Reads the name at node (lower-tree-expression.c), or 0 on refusal. */
uint32_t ta_tree_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The resolved function a closure is, found by its source text, a constructor by its parameters (binding.c). */
uint32_t ta_lexical_function(const ta_resolved_source *resolved, const ta_lexical *fn);
/* Whether the name at node is in its binding's dead zone here, which a read or a write throws for. */
bool ta_tree_dead_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* The ReferenceError of naming the binding at node in its dead zone, as a value no one reads; 0 on refusal. */
uint32_t ta_tree_dead_zone_throw(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* Binds the value to the target, destructuring it: leaves one statement (ta_tree_push); false
 * fails lowering. A single name that a let or const declares
 * gets a local of the value's type; every other name a dynamic one. A var's name is written to the
 * local its binding has when one was declared before (the function's entry declares them). */
bool ta_tree_bind(ta_tree_lowering *lowering, const ta_tree_bind_request *binding);

/* Names and member references, for whatever writes to them (lower-tree-reference.c). Whether the
 * name at node (an identifier or identifier_name), its escapes decoded, is name. */
/* lower-tree-reference.c, session variables (an SCXML chart's data and system variables, the
 * request's session_variables): the name text names one, or kind TA_TREE_NAME_NONE; its read, and its
 * write of value (boxed; a read-only one throws TypeError), each 0 when it cannot be lowered. */
ta_tree_name ta_tree_session_name(const ta_tree_lowering *lowering, ta_bytes text);
uint32_t ta_tree_session_read(ta_tree_lowering *lowering, const ta_tree_name *name);
uint32_t ta_tree_session_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value);

bool ta_tree_name_is(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_bytes name);
/* The name at node, its escapes decoded, as an interned string's constant (i32, typed string); 0
 * when it cannot be interned. */
uint32_t ta_tree_name_string(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* An interned string of the text, as a tagged value; 0 when the image cannot hold it. */
uint32_t ta_tree_tagged_string(ta_tree_lowering *lowering, ta_literal literal, uint32_t site);
/* lower-tree-module.c: the importer a direct eval passes its code ($tinyscript$import), a dynamic
 * function of a specifier and options that resolves as a computed import() of this source does
 * (evalImporter, the import helper's); 0 when it cannot be made. */
uint32_t ta_tree_eval_importer(ta_tree_lowering *lowering, uint32_t site);

/* A member target's object and key, each an IR node, evaluated object first. */
typedef struct {
    uint32_t object, key;
    bool direct_this;
} ta_tree_reference;
/* Whether node is a chain whose every tail is TypeScript's non-null assertion (x!, x!!), which
 * erases; its head in *head then. */
bool ta_tree_bang_only(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node, tinyparse_tree_cursor_storage *head);
/* The member target at node (member_or_call: o.name, o[key], o any chain of property reads): its
 * object with every tail but the last read, and the last tail's key, not read. A dot's key is its
 * name's constant (ta_tree_name_string), an index's key its value as it is. false when node is not
 * such a member: a call, an optional or a private name in it. */
bool ta_tree_member_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node,
                              ta_tree_reference *reference);

/* A spread's iteration (lower-tree-pattern.c): every value the iterator of value gives, appended in
 * order to the array in the local array (TA_ARRAY), as an array literal's ...value does (13.2.4.1).
 * One statement, or 0 when it cannot. An iterator that throws is not closed (7.4.6). */
typedef struct {
    uint32_t array; /* The local of the array, TA_ARRAY. */
    uint32_t value; /* The IR node of the value spread, evaluated once. */
    uint32_t site;
} ta_tree_spread_request;
uint32_t ta_tree_spread(ta_tree_lowering *lowering, const ta_tree_spread_request *request);

/* A call or a construction whose arguments spread (13.3.8.1 ArgumentListEvaluation): the
 * operands before the arguments (the receiver and the callee, or new.target and the constructor)
 * kept in order, then the arguments in an array as an array literal's elements fill it, then the
 * lanes read from the array, as Reflect.apply reads them. The array's length is checked against the
 * image's frame width: more refuses the call at run time (LIMIT), never drops an argument. values
 * are the arguments' in order, a spread's the value it spreads. 0 refuses. */
typedef struct {
    const tinyparse_tree_cursor_storage *arguments; /* The arguments node. */
    ta_ir_children values;
    uint32_t operands[2];
    uint32_t definition; /* TA_CALL_DISPATCH, or UINT32_MAX to construct. */
    uint32_t site;
} ta_tree_spread_call;
uint32_t ta_tree_spread_dispatch(ta_tree_lowering *lowering, const ta_tree_spread_call *call);

/* lower-tree-statement.c, using and await using: a scope's resources, count of them, opened in
 * frame's state with their methods' resets pushed; the declarators of a block's or a module's using
 * declarations (*awaits set for an await using); and the scope closed around its statements, inner:
 * disposal however they end, awaited when awaits. */
bool ta_tree_using_open(ta_tree_lowering *lowering, ta_tree_frame *frame, uint32_t count);
uint32_t ta_tree_using_count_of(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, bool *awaits);
/* Whether node is the body of the for-of on top of the frames, a statement that is no block under a
 * head that declares with using: the walk opens a block frame around it (TA_TREE_SELF), entered with
 * ta_tree_using_scope_enter, so the head's resource is disposed of at the end of each turn as with
 * a block for its body (ECMA-262 14.7.5.7, ForIn/OfBodyEvaluation). */
bool ta_tree_using_body(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
bool ta_tree_using_scope_enter(ta_tree_lowering *lowering, ta_tree_frame *frame);
typedef struct {
    const ta_tree_frame *frame;
    uint32_t inner;
    bool awaits;
} ta_tree_using_scope;
uint32_t ta_tree_using_close(ta_tree_lowering *lowering, const ta_tree_using_scope *scope);

/* lower-tree-library.c, the library's own names in the bodies it compiles (ta_body.library): whether
 * a member_or_call's head is a library call, its kind kept in frame->state[0]; the call made from
 * its call tail's arguments (frame) and that kind (row); a library name read as a value, or 0. */
bool ta_tree_library_callee(ta_tree_lowering *lowering, ta_tree_frame *frame);
bool ta_tree_library_call(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t row);
uint32_t ta_tree_library_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* Lowers the subtree at node; its values are left on the stack. */
bool ta_tree_lower(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

/* Coverage: whether every node of the subtree at node has a case (cases by symbol); on false node is
 * moved to the first node that has none. */
bool ta_tree_covered(const ta_syntax *syntax, const ta_tree_case *const *cases, tinyparse_tree_cursor_storage *node);
/* Whether every node of the source has a case and none is one the parser inserted: then every
 * subtree is covered, and ta_tree_covered need not walk one. */
bool ta_tree_covers(const ta_resolved_source *resolved, const ta_tree_case *const *cases);
/* Whether the code lowered so far is a kernel's: it calls no function and no intrinsic that may
 * run guest code (ta_tree_math_guard). */
bool ta_tree_kernel(const ta_ir *ir);
/* Fills cases (TA_GRAMMAR_SYMBOL_COUNT entries) from the families' rows. */
void ta_tree_case_table(const ta_tree_case **cases);

/* At the scan (source.c, while the tree is alive): runs the resolve pass over the source into
 * facts->tree_facts; false when it fails (its status set). The tables are made then, before any
 * function is compiled, at the arena's bottom, and live for the compilation. */
/* TypeScript enums (lower-tree-enum.c): each enum declaration of a source and its members, in
 * document order, scanned with the resolve pass. A member's value is a constant when its
 * initializer is a constant enum expression (a number or string literal, unary + - ~, the binary
 * arithmetic and bitwise operators, parentheses, and earlier members of its enum or of another
 * enum by name); TA_ENUM_RUNTIME otherwise. */
typedef enum { TA_ENUM_NUMBER, TA_ENUM_STRING, TA_ENUM_RUNTIME } ta_enum_value;
typedef struct {
    uint32_t start; /* The member's node. */
    ta_literal name; /* Its name: a word, or a string literal as written. */
    ta_literal text; /* A string member's literal as written. */
    double number;
    uint8_t kind; /* ta_enum_value */
} ta_tree_enum_member;
typedef struct {
    uint32_t start, end, name_start, scope;
    ta_bytes name;
    uint32_t first, count; /* Its members, in the table's members. */
    uint32_t merged; /* The first declaration of the same enum in its scope: its index, its own when it is the first. */
    bool constant, ambient; /* const enum; declare enum: they bind nothing. */
    /* A regular enum's (on its first declaration): its binding, whether a declaration of it is
     * exported, and whether its object never escapes or changes in its source: every reference to it
     * there is a member read, not called and not written (lower-tree-enum.c). An exported one's
     * importers must read only its members too (escaping) for a constant member's read to fold. */
    uint32_t binding;
    bool exported, stable;
    const char *refused; /* The tsc error its declaration has, at refused_at; NULL when none. */
    uint32_t refused_at;
} ta_tree_enum;
typedef struct {
    ta_tree_enum *enums;
    ta_tree_enum_member *members;
    uint32_t count, member_count;
    /* By binding of the resolve pass: 1 for an import that is used other than by member reads
     * (passed, called, written), whose enum, if it is one, may escape; NULL when the source imports
     * nothing. */
    uint8_t *escaping;
} ta_tree_enums;

struct ta_tree_facts {
    ta_resolved_source resolved;
    ta_tree_enums enums;
    /* Per resolved function index, its retained result annotation, allocated on first use. */
    ta_ts_annotation **function_results;
};
/* Scans the source's enums into facts->enums, after its resolve pass; false when the workspace is
 * too small (its status set). */
bool ta_tree_enum_scan(const ta_resolve_request *request, struct ta_tree_facts *facts);
/* A member read of a const enum (declared or not), the chain at node being head.Name or head["Name"]: true
 * when the head names one, *value then the member's constant (0 with the lowering refused: an
 * early error for a member that is missing or not a constant, or for a head called or tagged). */
bool ta_tree_enum_fold(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain, uint32_t *value);
/* Whether the identifier at node names a const enum, which binds nothing: read on its
 * own it is an early error. */
bool ta_tree_enum_bare(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* Inside an enum member's initializer (lowering->enum_object), a name that is a member of the enum,
 * which the initializer reads from the enum's object as tsc's emit does (E.Name); 0 for any other. */
uint32_t ta_tree_enum_member_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
bool ta_tree_scan(const ta_resolve_request *request, ta_source_facts *facts);

/* The tree a source's functions lower from, and the text it was parsed from: a source whose text
 * was replaced since (each array visitor's, under one source) is parsed again. */
typedef struct ta_tree_source {
    tinyparse_parser *parser;
    ta_syntax syntax;
    uint32_t source;
    ta_bytes text;
} ta_tree_source;

/* What parsing a source again gives besides its parser: its grammar, or why it failed. */
typedef struct {
    const ta_grammar_table *grammar;
    ta_tinyscript_status status;
    ta_tinyscript_diagnostic diagnostic; /* Its source is the caller's to set. */
    bool module; /* In: the source is module code, its top level [+Await] (ta_source_module). */
} ta_tree_parsed;

/* source.c: parses a source again for lowering; NULL when it cannot, with parsed's status and diagnostic
 * saying why (a parser workspace spent by the trees already held is a LIMIT). */
tinyparse_parser *ta_tree_parse(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                ta_tree_parsed *parsed);

/* Compiles the function from its tree: true when its code is written. On false the compilation has
 * failed with a typed diagnostic (early error, limit, unsupported profile construct, or internal
 * lowering error). held keeps the source's tree. */
/* The trees a compile keeps parsed: each scan's, then the ones lowering parses, so a source is parsed
 * once and lowering that moves between sources (a program's functions, their generic entries, the
 * library's) finds its tree: a cache, not a limit. Past TA_TREE_KEPT sources the least recently used
 * tree is freed, and parsed again if asked for; a parse that runs out of parser workspace frees every
 * kept tree and parses again. current is the tree the last ta_tree_hold gave. */
enum { TA_TREE_KEPT = 8 };
typedef struct ta_tree_trees {
    ta_tree_source kept[TA_TREE_KEPT];
    uint32_t used[TA_TREE_KEPT], clock;
    ta_tree_source *current;
} ta_tree_trees;

typedef struct ta_tree_unit {
    ta_compilation *compilation;
    ta_tinyscript_compiler *scanner;
} ta_tree_unit;
bool ta_tree_function(const ta_tree_unit *unit, ta_place *place, ta_body *body);
/* Frees every kept tree. */
void ta_tree_release(ta_tree_trees *trees);
/* Keeps a tree, in place of the least recently used one when all are taken. */
void ta_tree_retain(ta_tree_trees *trees, ta_tree_source tree);
/* The source's tree, kept or parsed now, as the unit's current tree (ta_tree_held); false when the
 * parser refuses it. */
bool ta_tree_hold(const ta_tree_unit *unit, uint32_t source);
ta_tree_source *ta_tree_held(const ta_tree_unit *unit);

/* The refusal of a function whose frame is full. */
static const char TA_TREE_FRAME_FULL[] = "a function needs more than 4096 locals (its bindings and temporaries)";

/* An internal lowering error: reported only when lowering failed without a named early error,
 * limit, or profile refusal. */
typedef struct {
    ta_place *place;
    const ta_syntax *syntax;
    const char *what;
    const ta_function *function; /* Whose frame filled (frame_full): the refusal is a LIMIT that says so. */
} ta_tree_bug;
bool ta_tree_bug_at(const ta_tree_bug *error, const tinyparse_tree_cursor_storage *node);

/* lower-tree-module.c: a module's top level, its statements and its bindings' initializers in
 * order, lowered from its tree into the module steps' function (the start, or the async body a
 * top-level await runs them in); false fails the compilation. */
bool ta_tree_module(const ta_tree_unit *unit, ta_place *place, ta_body *body);
/* A classic Script's entry (a function marked script): its declarations instantiated in the realm
 * (ECMA-262 16.1.7), then its statements, or its declarations only (declarations_only). Its
 * top-level bindings are the realm's, read and written by name as module bindings are by global. */
bool ta_tree_script(const ta_tree_unit *unit, ta_place *place, ta_body *body);
/* An import()'s generated body (ta_function.evaluator): a module's evaluator, or the refusal. */
bool ta_tree_evaluator(const ta_tree_unit *unit, ta_place *reader, ta_body *body);
/* Code a generated body writes, built as a tree of its own: the start around its modules' top levels,
 * an import()'s evaluator (compiler.c). Begin takes the tree's nodes from the scratch arena; write
 * prepares and verifies it through the common pipeline, then emits only the selected backend. */
typedef struct {
    ta_body *body;
    ta_ir ir;
} ta_start_tree;
ta_ir *ta_start_begin(ta_start_tree *tree, ta_body *body, uint8_t result);
bool ta_start_write(ta_start_tree *tree, uint32_t root);
/* await awaited in an async body the compiler writes (body->generator set): the fulfilled value, or
 * the rejection thrown. */
uint32_t ta_start_awaited(ta_ir *ir, const ta_body *body, uint32_t awaited);
/* An evaluator as a value: its definition's one closure; 0 when it has none. */
uint32_t ta_tree_evaluator_value(ta_ir *ir, ta_body *body, uint32_t definition);
/* this (the frame's row of kw_this): a script's global object or a module's undefined at the top level, ta_tree_class_this in a function. */
bool ta_tree_this(ta_tree_lowering *lowering, ta_tree_frame *frame);
/* The value this has where the lowering is: a function's (ta_tree_class_this), or at the top level a
 * script's global object or a module's undefined. */
uint32_t ta_tree_this_value(ta_tree_lowering *lowering, uint32_t site);
/* A module binding the identifier at node refers to (not one it declares), as a name ta_tree_name_read
 * and ta_tree_name_write take (TA_TREE_NAME_MODULE); kind TA_TREE_NAME_NONE when it is none. */
ta_tree_name ta_tree_module_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
typedef struct { uint32_t operand; bool writable; } ta_tree_eval_binding;
bool ta_tree_eval_module(const ta_tree_lowering *lowering, uint32_t binding, ta_tree_eval_binding *found);
/* Whether the resolve pass's binding is one of the module's, held in a global, or a script's
 * top-level binding, held in the realm. */
bool ta_tree_module_binding(const ta_tree_lowering *lowering, uint32_t binding);
/* Whether it is a script's top-level binding: the realm's, which checks its writes itself. */
bool ta_tree_script_binding(const ta_tree_lowering *lowering, uint32_t binding);
/* Whether the binding is a script's top-level var of a session variable's name: the var declares
 * nothing, and its initializer writes the session variable (lower-tree-pattern.c). */
bool ta_tree_session_var(const ta_tree_lowering *lowering, uint32_t binding);
/* A module binding's read (its initialization checked) and write: an assignment's, its initialization
 * checked, or a declaration's (initialize), which marks it initialized. 0 refuses. */
uint32_t ta_tree_module_value(ta_tree_lowering *lowering, const ta_tree_name *name);
typedef struct {
    uint32_t binding; /* The resolve pass's. */
    uint32_t value, site;
    bool initialize;
} ta_tree_module_store;
uint32_t ta_tree_module_write(ta_tree_lowering *lowering, const ta_tree_module_store *store);
/* The realm's binding the identifier at node names when nothing declares it (TA_TREE_NAME_GLOBAL),
 * or kind TA_TREE_NAME_NONE; its read (script_environment READ), whether the realm has it
 * (script_environment PRESENT, a dynamic boolean), and its write. The write evaluates the value,
 * then throws the ReferenceError when the realm had no such binding as its reference was evaluated
 * (put->present, else asked before the value) or has none now (strict code's PutValue, ECMA-262
 * 6.2.5.6 step 3.a, and SetMutableBinding of an object environment, 9.1.1.2.5). 0 refuses. */
ta_tree_name ta_tree_global_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
uint32_t ta_tree_global_value(ta_tree_lowering *lowering, const ta_tree_name *name);
uint32_t ta_tree_global_present(ta_tree_lowering *lowering, const ta_tree_name *name);
typedef struct {
    const ta_tree_name *name;
    uint32_t value;
    uint32_t present; /* The frame local, plus one, holding whether the realm had the binding when the
                       * reference was evaluated (ta_tree_global_present); 0: the write asks first. */
} ta_tree_global_put;
uint32_t ta_tree_global_write(ta_tree_lowering *lowering, const ta_tree_global_put *put);

/* lower-tree-function.c: the closure of the nested function at node (a function expression, an
 * arrow or a declaration); 0 refuses. */
uint32_t ta_tree_make_closure(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);
/* A capture's cell handle: the local's cell, or a fresh cell holding a by-value local. 0 refuses. */
uint32_t ta_tree_capture_cell_for(ta_tree_lowering *lowering, uint32_t binding);

/* lower-tree-callback.c: known nonescaping callbacks across non-inlined helpers. */
/* One call's source values, each stored once in a temporary local in source order: a plain
 * argument, or each field of a split record literal. Physical variant arguments are arranged
 * from these slots afterward. */
enum { TA_ARGUMENT_SNAPSHOT_MAX = TA_MAX_PARAMETERS };
typedef struct {
    uint32_t slots[TA_ARGUMENT_SNAPSHOT_MAX];
    uint8_t types[TA_ARGUMENT_SNAPSHOT_MAX];
    uint32_t steps[TA_ARGUMENT_SNAPSHOT_MAX];
    uint32_t step_count;
    uint32_t count;
} ta_argument_snapshot;
typedef struct {
    ta_tree_lowering *lowering;
    const ta_argument_snapshot *snapshot;
    uint32_t call, site;
} ta_argument_snapshot_wrap_request;
typedef struct {
    ta_tree_lowering *lowering;
    uint32_t value;
    uint8_t got, want;
    uint32_t site;
} ta_callback_value_request;
typedef struct {
    ta_tree_lowering *lowering;
    ta_argument_snapshot *snapshot;
    uint32_t value;
    uint32_t slot; /* A preallocated temporary, or UINT32_MAX to take one. */
} ta_argument_snapshot_request;
/* Appends value to the snapshot in source order; returns its snapshot index, or UINT32_MAX. */
uint32_t ta_argument_snapshot_add(const ta_argument_snapshot_request *request);
uint32_t ta_argument_snapshot_read(const ta_argument_snapshot *snapshot, ta_tree_lowering *lowering, uint32_t index);
uint32_t ta_argument_snapshot_wrap(const ta_argument_snapshot_wrap_request *request);
uint32_t ta_tree_callback_value(const ta_callback_value_request *request);
const ta_callback_specialization *ta_callback_expression_for(const ta_tree_lowering *lowering, uint32_t start);
const ta_callback_specialization *ta_callback_formal_for(const ta_tree_lowering *lowering, uint32_t binding);
/* The current helper variant's callback formal carrying the same arrow and captures as target. */
const ta_callback_specialization *ta_callback_parent_formal(const ta_tree_lowering *lowering,
    const ta_callback_specialization *target);
uint32_t ta_tree_callback_expression(ta_tree_lowering *lowering, const ta_callback_specialization *specialization);
const ta_tree_callback_env *ta_callback_env_find(const ta_tree_lowering *lowering,
                                                 const ta_callback_specialization *specialization);
void ta_callback_env_release(ta_tree_lowering *lowering, const ta_callback_specialization *specialization);
uint32_t ta_tree_callback_formal_call(ta_tree_lowering *lowering, const ta_tree_frame *frame,
                                      const ta_callback_specialization *specialization);
/* Rebuild the ordinary closure for a specialized callback argument when the call declines. */
uint32_t ta_tree_callback_closure(ta_tree_lowering *lowering, const ta_callback_specialization *specialization);
bool ta_tree_callback_fallback(ta_tree_lowering *lowering, const ta_tree_frame *frame,
                               const ta_callback_specialization *specialization);

/* lower-tree.c: private multi-result calls and their lane consumers. */
typedef struct {
    ta_tree_lowering *lowering;
    const ta_call_specialization *plan;
    const ta_specialization_variant *variant;
    ta_ir_children arguments;
    const ta_argument_snapshot *snapshot;
    uint32_t site;
    uint32_t binding; /* The alias binding of a LOCAL_MEMBER_READ consumer, or TA_RESOLVE_NONE. */
} ta_tree_result_call_request;
uint32_t ta_tree_result_call(const ta_tree_result_call_request *request);
/* The alias binding a local member-read call declares at the current site, when its declaration
 * dominates every read of it; TA_RESOLVE_NONE when the call is not such a declaration or the proof
 * fails. */
uint32_t ta_tree_result_alias(const ta_tree_lowering *lowering);
/* Whether a planned call's result component matches its private variant and a consumer the
 * lowering supports; callers use it to keep eligibility before transforming arguments. */
bool ta_tree_result_compatible(const ta_tree_lowering *lowering, const ta_call_specialization *plan,
                               const ta_function *variant);
const ta_tree_multi_result *ta_tree_multi_result_at(const ta_tree_lowering *lowering, uint32_t value);
void ta_tree_multi_result_revalue(ta_tree_lowering *lowering, uint32_t value, uint32_t wrapped);
uint32_t ta_tree_multi_result_lane(ta_tree_lowering *lowering, const ta_tree_multi_result *result,
                                   uint32_t ordinal);

/* Leaf inlining (lower-tree-inline.c, d-inline-leaves). */
/* Keeps a copy of the function's body when it is a leaf small enough to inline; clears it otherwise. */
void ta_tree_inline_keep(ta_tree_lowering *lowering, uint32_t root);
/* A direct call's arguments before boxing dynamic parameters, and its throw site. */
typedef struct {
    ta_ir_children arguments;
    uint32_t site;
} ta_tree_inline_site;
/* The callee's kept body grafted at the call, its parameters bound to fresh locals; 0 when it has none. */
uint32_t ta_tree_inline_call(ta_tree_lowering *lowering, const ta_function *callee, ta_tree_inline_site site);

/* Checks a retrieved field value. uninitialized permits undefined only here, not on writes. */
uint32_t ta_tree_check_field(ta_tree_lowering *lowering, uint32_t value, ta_tree_field_contract field);
/* Checks a value written to a field: the declared contract, without the read-only uninitialized allowance. */
uint32_t ta_tree_check_field_write(ta_tree_lowering *lowering, uint32_t value, ta_tree_field_contract field);
/* A member assignment target, including a pattern's target: its explicit contract and slot. uninitialized
 * is kept for read/modify/write targets; writes clear it with ta_tree_check_field_write. */
ta_tree_field_contract ta_tree_target_field(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *left);
ta_tree_field_contract ta_tree_pattern_field(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node);

#endif
