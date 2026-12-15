/* The intermediate representation (d-typed-ir, d-ir-shape): one tree per function, shaped like
 * WebAssembly, in a flat array of the compilation's arena. The spec declares the node kinds
 * (/tinyscript/ir); spec/ir.xsl generates their enum, the tables the emitter and the printer run,
 * and a builder per kind and per fragment (build/ir.inc). */
#ifndef TA_TINYSCRIPT_IR_H
#define TA_TINYSCRIPT_IR_H

#include "compiler-internal.h"

/* The globals a tree may treat as fixed, at most this many: more are not optimized, never wrong. */
enum { TA_IR_FIXED_GLOBALS = 32 };

/* Index 0 is no node: a link that is 0 ends a list, a child that is 0 is absent. */
typedef struct {
    uint64_t bits; /* An i32, i64 or f64 constant. */
    uint32_t parent, first, last, next;
    uint32_t index; /* A local, global, intrinsic, definition or tag. */
    uint32_t target; /* The node a branch leaves. */
    uint32_t site; /* One-based token of a throw site, or 0. */
    uint32_t cursor; /* The emitter's next child. */
    uint8_t kind, type, opcode, variable;
    uint8_t step; /* The emitter's next step. */
} ta_ir_node;

typedef struct {
    ta_arena *arena;
    ta_ir_node *nodes;
    uint32_t count, capacity;
    size_t top, saved; /* The arena's capacity after the array's last growth, and before its first. */
    uint8_t result; /* The function's result type: what a return expects. */
    /* The function whose whole body the tree is, or NULL: nothing but the tree's local_gets reads its
     * locals, so the optimizer may drop a store nothing reads and append temporaries to it (in the
     * arena above). ta_tree_attempt sets it; a module's steps share the start function with code
     * written around them. */
    ta_function *function;
    /* Globals of the module's const bindings the tree reads (ta_ir_fix_global): written once, by
     * the module's start before its flag is set, so a read after its check, or of one with no
     * check, always gives the same value. */
    uint32_t fixed[TA_IR_FIXED_GLOBALS], fixed_count;
    bool failed;
    bool exhausted; /* Failed for the arena: the compilation's workspace ran out (LIMIT, not a refusal). */
} ta_ir;

typedef struct {
    const uint32_t *nodes;
    uint32_t count;
} ta_ir_children;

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

/* The steps a kind's bytes are written in (/tinyscript/ir/node/emit). */
enum {
    TA_IR_STEP_OPCODE, /* argument: the instruction; 0 with the opcode operand: the node's */
    TA_IR_STEP_BLOCK_TYPE,
    TA_IR_STEP_UNSIGNED, /* argument: the operand */
    TA_IR_STEP_SIGNED,
    TA_IR_STEP_SIGNED64,
    TA_IR_STEP_DOUBLE,
    TA_IR_STEP_DEPTH,
    TA_IR_STEP_BYTE, /* argument: the byte */
    TA_IR_STEP_CALL_INTRINSIC,
    TA_IR_STEP_CALL_DEFINITION,
    TA_IR_STEP_MARK,
    TA_IR_STEP_OPEN,
    TA_IR_STEP_CLOSE,
    TA_IR_STEP_CHILD,
    TA_IR_STEP_CHILDREN,
};

typedef struct {
    uint8_t action, argument;
    bool from_node; /* An opcode step whose instruction is the node's opcode operand. */
} ta_ir_step;

typedef struct {
    uint8_t expects; /* A type code or a TA_IR_EXPECT_* */
    uint8_t kind; /* The kind the child must have, or 0. */
    bool optional, list;
} ta_ir_rule;

typedef struct {
    const char *name;
    uint8_t result, type; /* type: the fixed type, a default, TA_IR_FROM_OPCODE, or 0 */
    uint8_t operands[2], operand_count;
    uint8_t first_step, step_count, first_rule, rule_count;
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
/* A node, its type from its kind's rules when the kind fixes it; 0 when the arena is spent. */
uint32_t ta_ir_add(ta_ir *ir, ta_ir_node node);
/* Appends child to parent's children; a 0 child is an absent optional one. */
void ta_ir_attach(ta_ir *ir, uint32_t parent, uint32_t child);
void ta_ir_attach_all(ta_ir *ir, uint32_t parent, ta_ir_children children);
/* Records that global holds a module const binding's value (ir->fixed); once the table is full,
 * the global is left out. */
void ta_ir_fix_global(ta_ir *ir, uint32_t global);
/* A value boxed into a tagged word by its type (ta_box_value): the box fragment it needs. */
uint32_t ta_ir_box(ta_ir *ir, uint32_t value, uint32_t site);
/* Mid-level IR optimization (src/ir-opt.c, build/ir-rewrite.inc): analysis plus spec-generated
 * bottom-up rewrite rules. ta_ir_rewrite runs the generated local rewrite pass alone. */
bool ta_ir_optimize(ta_ir *ir, uint32_t *root);
bool ta_ir_rewrite(ta_ir *ir, uint32_t *root);
/* The representation pass: a conversion wherever a child's type differs from what its parent
 * expects (d-ir-conversions); false when one cannot be made. */
bool ta_ir_represent(ta_ir *ir);
/* Dominator-scoped value numbering after the representation pass (src/ir-opt.c): a small pure
 * expression over locals (a box, an unbox, scalar arithmetic) evaluated again before any local it
 * reads is written reads the first evaluation from a temporary. Only for a function's own tree. */
void ta_ir_share_boxes(ta_ir *ir, uint32_t root);
/* Writes the tree at root into the body as WebAssembly (Backend B). */
bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root);
/* The calls the tree's WebAssembly would make, with nothing written: its intrinsics imported and
 * its definitions' call sites listed, as ta_ir_emit does, for a body register code stands in for. */
bool ta_ir_record_calls(ta_ir *ir, ta_body *body, uint32_t root);
/* A whole function's tree, without its closing end: for an image the register machine runs, its
 * register code, and where it has some (body->function->bc_only) a WebAssembly body of unreachable
 * that only makes its calls known; otherwise its WebAssembly, and register code beside it. */
bool ta_ir_emit_code(ta_ir *ir, ta_body *body, uint32_t root);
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
