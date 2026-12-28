/* The machine assembler: typed operations and symbolic references in an arena-backed tree.
 * Generated builders describe behavior; backends own traversal state and byte encoding. */
#ifndef TA_TINYSCRIPT_IR_H
#define TA_TINYSCRIPT_IR_H

#include "compiler-internal.h"

/* The globals a tree may treat as fixed, at most this many: more are not optimized, never wrong. */
enum { TA_IR_FIXED_GLOBALS = 32 };

/* ta_tree_assert_scalar marks the sequence's otherwise unused opcode byte, so optimization can
 * identify the explicit assertion without matching its generated mask and branch structure. */
enum { TA_IR_ASSERT_SCALAR_MARK = 0xff };

/* Index 0 is no node: a link that is 0 ends a list, a child that is 0 is absent. */
typedef struct {
    uint64_t bits; /* An i32, i64 or f64 constant. */
    uint32_t parent, first, last, next;
    uint32_t index; /* A local, global, intrinsic, definition or tag. */
    uint32_t target; /* The node a branch leaves. Never used by calls. */
    uint32_t site; /* One-based token of a throw site, or 0. */
    uint8_t kind, type;
    union { uint8_t opcode, refusal; }; /* Dispatch calls have no opcode. */
    uint8_t variable;
} ta_ir_node;

/* A synchronous for-of whose array specialization waits for the final facts. Lowering leaves the
 * compact built-in iterator path and generic protocol in the tree and records where its start,
 * step, fallback and close live; after optimization has converged, the array decision is made
 * from the source's resolved type and the selected target, and the loop is expanded once before
 * representation and emission. The descriptor also names the loop node, its continue/body block,
 * source store, binding statements and close check, so a private projection can reuse the body
 * without rediscovering lowered nodes. */
typedef struct ta_ir_deferred {
    struct ta_ir_deferred *next;
    uint32_t entry, start, step, fallback, close_quiet, close_loud;
    uint32_t loop, body, source_store, binding, close_check, close_iterator;
    uint32_t source_node, source, cursor, iterator, method, value, index, builtin, exit;
    bool claimed; /* A bounded expansion already rewrote this loop; normal expansion skips it. */
    void *private_plan; /* A private scalar projection plan attached by scalar_private, or NULL. */
} ta_ir_deferred;

typedef struct {
    ta_arena *arena;
    ta_ir_node *nodes;
    uint32_t count, capacity;
    size_t top, saved; /* The arena's capacity after the array's last growth, and before its first. */
    uint8_t result; /* The function's single result type: what an ordinary return expects. */
    const ta_ir_result_shape *result_shape; /* Private multi-result entry; NULL for ordinary ABI. */
    uint8_t code_needs; /* Symbolic requirements of the successfully prepared reachable tree. */
    uint32_t named_initializers; /* Surviving named calls whose physical operands selection adds. */
    const ta_program *program; /* Signatures of symbolic definitions; NULL for standalone assembler tests. */
    /* The function whose whole body the tree is, or NULL: nothing but the tree's local_gets reads its
     * locals, so the optimizer may drop a store nothing reads and append temporaries to it (in the
     * arena above). ta_tree_attempt sets it; a module's steps share the start function with code
     * written around them. */
    ta_function *function;
    /* Globals of the module's const bindings the tree reads (ta_ir_fix_global): written once, by
     * the module's start before its flag is set, so a read after its check, or of one with no
     * check, always gives the same value. */
    uint32_t fixed[TA_IR_FIXED_GLOBALS], fixed_count;
    ta_ir_deferred *deferred; /* Synchronous for-of loops waiting for facts and the target. */
    uint8_t *value_facts; /* Per-node value type facts published by refinement, or NULL. */
    uint32_t value_facts_count, value_facts_capacity; /* Valid bytes, allocated capacity. */
    bool failed;
    bool exhausted; /* Failed for the arena: the compilation's workspace ran out (LIMIT, not a refusal). */
} ta_ir;

/* Rewrites a private specialized function's parameter reads to its hidden field parameters. */
bool ta_specialization_rewrite(ta_ir *ir, uint32_t *root);

typedef struct {
    const uint32_t *nodes;
    uint32_t count;
} ta_ir_children;

/* A bounded private element source for a deferred synchronous for-of loop. count is the number of
 * projected rows; the caller has rewritten every read of the loop value to selections keyed by
 * loop->index. guard is a detached boolean node evaluated once before the loop when guard_ready
 * is false; guard_ready uses guard_local already set by the caller. fallback is the detached array
 * source stored in the slow arm. slow_body and slow_binding are detached unprojected statement
 * sequences run with the ordinary protocol on that arm. */
typedef struct {
    uint32_t guard, count, fallback;
    uint32_t slow_body, slow_binding;
    uint32_t guard_local;
    bool guard_ready;
} ta_ir_for_of_elements;
bool ta_ir_for_of_expand_elements(ta_ir *ir, ta_ir_deferred *loop, const ta_ir_for_of_elements *elements);

/* What a node's type may also be, beside a type code: never, for a node that does not complete,
 * and in the tables what a child expects or a kind's type comes from. None is a type code. */
enum {
    TA_IR_EXPECT_ANY = 0xe0,
    TA_IR_EXPECT_VARIABLE,
    TA_IR_EXPECT_OPERAND,
    TA_IR_EXPECT_SIGNATURE,
    TA_IR_EXPECT_BODY,
    TA_IR_EXPECT_TARGET,
    TA_IR_EXPECT_RESULT,
    TA_IR_NEVER,
    TA_IR_FROM_OPCODE,
};

/* Where a kind's type comes from: the builder (or a default), its if (then, else), the written
 * variable's type, or the kind itself. */
enum { TA_IR_RESULT_GIVEN, TA_IR_RESULT_PARENT, TA_IR_RESULT_VARIABLE, TA_IR_RESULT_FIXED };

/* The node field an operand is kept in. */
enum { TA_IR_FIELD_INDEX, TA_IR_FIELD_TARGET, TA_IR_FIELD_BITS, TA_IR_FIELD_OPCODE, TA_IR_FIELD_VARIABLE };

typedef struct {
    uint8_t expects; /* A type code or a TA_IR_EXPECT_* */
    uint8_t kind; /* The kind the child must have, or 0. */
    bool optional, list;
} ta_ir_rule;

typedef struct {
    const char *name;
    uint8_t result, type; /* type: the fixed type, a default, TA_IR_FROM_OPCODE, or 0 */
    uint8_t operands[2], operand_count;
    uint8_t first_rule, rule_count;
    bool opens; /* The kind is a label a branch can leave. */
    uint8_t opens_after; /* Its children before the label opens: an if's condition. */
} ta_ir_kind;

typedef struct {
    const char *name;
    uint8_t field;
} ta_ir_operand;

static inline uint64_t ta_ir_double_bits(double number)
{
    return ((ta_binary64){.number = number}).bits;
}

/* The array grows from the arena's top; ta_ir_end gives it back when nothing took the top since. */
void ta_ir_begin(ta_ir *ir, ta_arena *arena);
void ta_ir_end(ta_ir *ir);
/* Room for `room` more nodes, so that adding them cannot fail; false, with the array, the arena
 * and ir->failed unchanged, when the arena has no room for the larger array. An optimization
 * that adds nodes reserves them first and declines on false. */
bool ta_ir_reserve(ta_ir *ir, uint32_t room);
/* A private multi-result shape of count (2..TA_LITERAL_FIELDS) ordered types, in arena; NULL when
 * the count is not private multi-result or the arena is spent. Ordinary single results use NULL. */
const ta_ir_result_shape *ta_ir_result_shape_make(ta_arena *arena, uint8_t count, const uint8_t *types);
static inline uint32_t ta_ir_result_count(const ta_ir *ir)
{
    return ir->result_shape != NULL ? ir->result_shape->count : ir->result == TA_VOID ? 0u : 1u;
}
static inline uint8_t ta_ir_result_type_at(const ta_ir *ir, uint32_t ordinal)
{
    return ir->result_shape != NULL ? ir->result_shape->types[ordinal] : ir->result;
}
static inline uint32_t ta_function_result_count(const ta_function *function)
{
    return function->result_shape != NULL ? function->result_shape->count :
        function->result_type == TA_VOID ? 0u : 1u;
}
static inline uint8_t ta_function_result_type_at(const ta_function *function, uint32_t ordinal)
{
    return function->result_shape != NULL ? function->result_shape->types[ordinal] : function->result_type;
}
/* A node, its type from its kind's rules when the kind fixes it; 0 when the arena is spent. */
uint32_t ta_ir_add(ta_ir *ir, ta_ir_node node);
/* Appends child to parent's children; a 0 child is an absent optional one. */
void ta_ir_attach(ta_ir *ir, uint32_t parent, uint32_t child);
void ta_ir_attach_all(ta_ir *ir, uint32_t parent, ta_ir_children children);
/* Records that global holds a module const binding's value (ir->fixed); once the table is full,
 * the global is left out. */
void ta_ir_fix_global(ta_ir *ir, uint32_t global);
/* A value boxed into a tagged word by its type. */
uint32_t ta_ir_box(ta_ir *ir, uint32_t value, uint32_t site);
/* Whether a tagged word is a value of the kind, as an i32 boolean: a Number's tag is any word
 * outside the private tag prefix (ta_tag_kind), the other kinds compare their full tag. */
uint32_t ta_ir_tag_guard(ta_ir *ir, uint32_t value, uint8_t want);
typedef struct {
    uint8_t left, right;
} ta_ir_scalar_facts;
/* Allocation-free, bottom-up scalar selection shared by copied argument types and flow facts.
 * Facts describe operand values at their reads, not their storage lanes; representation inserts
 * conversions when a selected scalar operation still has tagged children. True when the node
 * changed, so the driver can feed the new fact to other consumers. */
bool ta_ir_specialize_scalar(ta_ir *ir, uint32_t node, ta_ir_scalar_facts facts);
uint32_t ta_ir_constant_definition(const ta_ir *ir, uint32_t value);
/* A refusal belongs to the call that survives selection, not to a source
 * expression which may subsequently be inlined or scalarized. */
enum {
    TA_DIRECT, TA_NO_ORIGIN, TA_RECEIVER, TA_ARGUMENT_TYPE, TA_ARITY, TA_PARAMETER_FORM,
    TA_SUSPENDING, TA_CLASS_CALL, TA_UNSETTLED, TA_CALL_SHAPE, TA_OPTIONAL_CALL, TA_VOID_RESULT
};
uint8_t ta_ir_call_refusal(const ta_ir *ir, const ta_function *callee, ta_ir_children values);
/* A pure leaf: a constant or local read; no effect, trap or branch. Shared by optimization and
 * WebAssembly selection. */
bool ta_ir_is_pure(const ta_ir *ir, uint32_t node);
/* Whether the subtree computes a value with no effect and no trap: constants, local reads and
 * non-trapping scalar operators of them. Shared by optimization and WebAssembly selection. */
bool ta_ir_is_pure_tree(const ta_ir *ir, uint32_t root);
/* Mid-level IR optimization (src/ir-opt.c, build/ir-rewrite.inc): analysis plus spec-generated
 * bottom-up rewrite rules. ta_ir_rewrite runs the generated local rewrite pass alone. */
bool ta_ir_optimize(ta_ir *ir, uint32_t *root);
bool ta_ir_rewrite(ta_ir *ir, uint32_t *root);
typedef struct {
    ta_continuation_plan *plan;
    ta_frame_live *live;
    /* Optional caller storage, ir->count entries. NULL on return if intervals lack execution order. */
    uint32_t *positions;
} ta_ir_continuation_outputs;

/* Flattens a prepared machine tree into backend-neutral continuation steps. Successful plans
 * and their argument/edge arrays live at the arena's bottom, independently of the tree.
 * The same final graph computes the optional union of locals live across reachable calls and
 * exceptional successors, before compaction. Supply a zeroed live record with the function's
 * parameter_count + local_count bytes; unavailable facts return outputs->live == NULL.
 * Small functions may also retain conservative point intervals for sharing saved-local slots;
 * missing intervals preserve the distinct-slot layout without discarding the live-local union.
 * Restores all temporary scratch; failure leaves the arena and outputs unchanged. */
bool ta_ir_continuations(ta_ir *ir, uint32_t root, ta_ir_continuation_outputs *outputs);
/* Fills live->locals with the locals live across reachable calls or exceptional successors,
 * without building a continuation plan. live->count must be the function's parameter and
 * local count; false leaves the record unchanged when the graph or its scratch is unavailable. */
bool ta_ir_live_locals(ta_ir *ir, uint32_t root, ta_frame_live *live);
/* Whether a verified tree can reach the function's end without an explicit return, throw or
 * trap. False when the flow graph cannot be built within the arena's spare workspace. */
bool ta_ir_falls_through(const ta_ir *ir, uint32_t root, bool *falls);
/* The representation pass: a conversion wherever a child's type differs from what its parent
 * expects (d-ir-conversions); false when one cannot be made. */
bool ta_ir_represent(ta_ir *ir);
/* The value representation shared by the assembler and both backends, independent of encoding. */
uint8_t ta_ir_representation(uint8_t type);
/* Checks the reachable tree, operand types, child shapes and symbolic label references. */
bool ta_ir_verify(const ta_ir *ir, uint32_t root);
/* One preparation path for source functions, module pieces and generated adapters. Optimization
 * is optional: representation, verification and callable proofs still run when optimize is false.
 * Callers must prepare again after mutating a tree, before planning or selecting it. */
bool ta_ir_prepare(ta_ir *ir, uint32_t *root, bool optimize);
/* Dominator-scoped value numbering after the representation pass (src/ir-opt.c): a small pure
 * expression over locals (a box, an unbox, scalar arithmetic) evaluated again before any local it
 * reads is written reads the first evaluation from a temporary. Only for a function's own tree. */
void ta_ir_share_boxes(ta_ir *ir, uint32_t root);
/* Writes the tree at root into the body as WebAssembly (Backend B). */
bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root);
/* Emits only the selected target. A series appends a piece of the current function. */
bool ta_ir_emit_code(ta_ir *ir, ta_body *body, uint32_t root);
/* Opens a multi-piece function for the selected backend. */
bool ta_body_series_begin(ta_body *body, ta_arena *arena);
/* Finishes a function's selected backend body. Lowering never writes an instruction terminator. */
bool ta_body_finish(ta_body *body);
/* Writes the tree at root into body->function->bc_code as direct register bytecode (Backend A). */
/* With body->bc_series open, the tree is appended to the function's bytecode instead. */
bool ta_ir_emit_bc(ta_ir *ir, ta_body *body, uint32_t root);
/* A function written as several trees in turn, each through ta_ir_emit_bc: open takes the series'
 * arrays from arena, which must outlive the close; close writes the payload into
 * body->function->bc_code. Either is false when the arena is spent or the function declined. */
bool ta_bc_series_open(ta_body *body, ta_arena *arena);
bool ta_bc_series_close(ta_body *body);
/* Patches direct call targets in Backend A bytecode after intrinsic_count and dispatch settle. */
bool ta_bc_link(ta_program *program);
/* The tree at root as text, a node a line, its children indented (docs/compiler.md). */
void ta_ir_print(const ta_ir *ir, uint32_t root, ta_writer *writer);

#include "ir.inc"

#endif
