/* Mid-level IR optimizer (docs/ir.md): runs C analysis passes (dominating TDZ check elimination,
 * unreachable tail trimming) and spec-generated bottom-up local rewrite rules (build/ir-rewrite.inc)
 * over a function's flat ta_ir arena tree before either backend emits bytes. */
#include "ir.h"

enum {
    TA_IR_OPT_MAX_PASSES = 8,
    TA_IR_OPT_TDZ_SLOTS = 64,
    TA_IR_OPT_STACK_LIMIT = 512,
    TA_IR_OPT_CONST_LOCALS = 256,
};

typedef struct {
    uint32_t nodes[4];
    uint32_t count;
} ta_ir_match;

/* Pure leaf check: never traps, never reads mutable external state, never branches. */
static bool ta_ir_is_pure(const ta_ir *ir, uint32_t node)
{
    if (node == 0 || node >= ir->count) return false;
    switch (ir->nodes[node].kind) {
    case TA_IR_I32_CONST:
    case TA_IR_I64_CONST:
    case TA_IR_F64_CONST:
    case TA_IR_LOCAL_GET:
        return true;
    default:
        return false;
    }
}

/* True when a node is guaranteed to evaluate to 0 or 1 in its i32 lane. */
static bool ta_ir_is_01_boolean(const ta_ir *ir, uint32_t node)
{
    if (node == 0 || node >= ir->count) return false;
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind == TA_IR_I32_CONST) {
        uint32_t value = (uint32_t)entry->bits;
        return value == 0u || value == 1u;
    }
    if (entry->kind == TA_IR_UNARY) return entry->opcode == TA_OP_I32_EQZ;
    if (entry->kind == TA_IR_BINARY) {
        switch (entry->opcode) {
        case TA_OP_I32_EQ: case TA_OP_I32_NE:
        case TA_OP_I32_LT_S: case TA_OP_I32_LT_U:
        case TA_OP_I32_GT_S: case TA_OP_I32_GT_U:
        case TA_OP_I32_LE_S: case TA_OP_I32_LE_U:
        case TA_OP_I32_GE_S: case TA_OP_I32_GE_U:
        case TA_OP_I64_EQ: case TA_OP_I64_NE:
        case TA_OP_F64_EQ: case TA_OP_F64_NE:
        case TA_OP_F64_LT: case TA_OP_F64_GT:
        case TA_OP_F64_LE: case TA_OP_F64_GE:
            return true;
        default:
            return false;
        }
    }
    return false;
}

/* Marks dead_root and its descendants (excluding keep) inert so linear passes like ta_ir_represent
 * never visit replaced or trimmed nodes. */
static void ta_ir_clear_dead(ta_ir *ir, uint32_t dead_root, uint32_t keep)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    if (dead_root != 0 && dead_root != keep) stack[depth++] = dead_root;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (child != keep && depth < TA_IR_OPT_STACK_LIMIT) stack[depth++] = child;
        }
        ir->nodes[at].first = 0;
        ir->nodes[at].last = 0;
        ir->nodes[at].parent = 0;
        ir->nodes[at].next = 0;
    }
}

/* Replaces old_node in its parent's child list (or *root) with replacement. */
static void ta_ir_replace_link(ta_ir *ir, uint32_t old_node, uint32_t replacement)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t parent = nodes[old_node].parent;
    uint32_t next = nodes[old_node].next;
    if (parent != 0) {
        if (nodes[parent].first == old_node) {
            nodes[parent].first = replacement;
        } else {
            for (uint32_t prev = nodes[parent].first; prev != 0; prev = nodes[prev].next) {
                if (nodes[prev].next == old_node) {
                    nodes[prev].next = replacement;
                    break;
                }
            }
        }
        if (nodes[parent].last == old_node) nodes[parent].last = replacement;
    }
    ta_ir_clear_dead(ir, old_node, replacement);
    nodes[replacement].parent = parent;
    nodes[replacement].next = next;
}

static uint32_t ta_ir_rewrite_splice(ta_ir *ir, uint32_t node, uint32_t child)
{
    if (child == 0 || child == node) return 0;
    ir->nodes[child].parent = 0;
    ir->nodes[child].next = 0;
    return child;
}

/* Fold helpers invoked by build/ir-rewrite.inc (exact 3-parameter signature). */
static uint32_t ta_ir_fold_box_number(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    ta_binary64 value = {.bits = ir->nodes[match->nodes[0]].bits};
    uint64_t canonical = value.number == value.number ? value.bits : UINT64_C(0x7ff8000000000000);
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = canonical, .type = TA_DYNAMIC});
}

static uint32_t ta_ir_fold_pack_word(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t low = (uint32_t)ir->nodes[match->nodes[0]].bits;
    uint64_t tag = ir->nodes[match->nodes[1]].bits;
    uint8_t type = ir->nodes[node].type;
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = tag | (uint64_t)low, .type = type});
}

static uint32_t ta_ir_fold_double_eqz(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t inner = match->nodes[0];
    if (!ta_ir_is_01_boolean(ir, inner)) return 0;
    return ta_ir_rewrite_splice(ir, node, inner);
}

static uint32_t ta_ir_fold_i32_eqz(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint32_t value = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value == 0u ? 1 : 0, .type = TA_BOOLEAN});
}

static uint32_t ta_ir_fold_f64_neg(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint64_t flipped = ir->nodes[match->nodes[0]].bits ^ (UINT64_C(1) << 63);
    ta_binary64 result = {.bits = flipped};
    return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = result.number});
}

static uint32_t ta_ir_fold_i32_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    uint32_t left_u = (uint32_t)ir->nodes[match->nodes[1]].bits;
    uint32_t right_u = (uint32_t)ir->nodes[match->nodes[2]].bits;
    int32_t left_s = (int32_t)left_u;
    int32_t right_s = (int32_t)right_u;
    uint32_t out = 0;
    switch (opcode) {
    case TA_OP_I32_ADD: out = left_u + right_u; break;
    case TA_OP_I32_SUB: out = left_u - right_u; break;
    case TA_OP_I32_MUL: out = left_u * right_u; break;
    case TA_OP_I32_AND: out = left_u & right_u; break;
    case TA_OP_I32_OR: out = left_u | right_u; break;
    case TA_OP_I32_XOR: out = left_u ^ right_u; break;
    case TA_OP_I32_SHL: out = left_u << (right_u & 31u); break;
    case TA_OP_I32_SHR_U: out = left_u >> (right_u & 31u); break;
    case TA_OP_I32_SHR_S: out = (uint32_t)(left_s >> (right_u & 31u)); break;
    case TA_OP_I32_EQ: out = left_u == right_u ? 1u : 0u; break;
    case TA_OP_I32_NE: out = left_u != right_u ? 1u : 0u; break;
    case TA_OP_I32_LT_S: out = left_s < right_s ? 1u : 0u; break;
    case TA_OP_I32_LT_U: out = left_u < right_u ? 1u : 0u; break;
    case TA_OP_I32_GT_S: out = left_s > right_s ? 1u : 0u; break;
    case TA_OP_I32_GT_U: out = left_u > right_u ? 1u : 0u; break;
    case TA_OP_I32_LE_S: out = left_s <= right_s ? 1u : 0u; break;
    case TA_OP_I32_LE_U: out = left_u <= right_u ? 1u : 0u; break;
    case TA_OP_I32_GE_S: out = left_s >= right_s ? 1u : 0u; break;
    case TA_OP_I32_GE_U: out = left_u >= right_u ? 1u : 0u; break;
    default: return 0;
    }
    uint8_t type = ir->nodes[node].type;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)out, .type = type});
}

static uint32_t ta_ir_fold_i64_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    uint64_t left = ir->nodes[match->nodes[1]].bits;
    uint64_t right = ir->nodes[match->nodes[2]].bits;
    switch (opcode) {
    case TA_OP_I64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_I64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_I64_OR:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left | right, .type = ir->nodes[node].type});
    case TA_OP_I64_AND:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left & right, .type = ir->nodes[node].type});
    case TA_OP_I64_XOR:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left ^ right, .type = ir->nodes[node].type});
    default:
        return 0;
    }
}

static uint32_t ta_ir_fold_f64_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    double left = ((ta_binary64){.bits = ir->nodes[match->nodes[1]].bits}).number;
    double right = ((ta_binary64){.bits = ir->nodes[match->nodes[2]].bits}).number;
    switch (opcode) {
    case TA_OP_F64_ADD: {
        double value = left + right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_OP_F64_SUB: {
        double value = left - right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_OP_F64_MUL: {
        double value = left * right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_OP_F64_DIV: {
        double value = left / right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_OP_F64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_F64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_F64_LT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left < right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_F64_GT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left > right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_F64_LE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left <= right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_OP_F64_GE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left >= right ? 1 : 0, .type = TA_BOOLEAN});
    default:
        return 0;
    }
}

static uint32_t ta_ir_fold_drop_pure(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    (void)match;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
}

static uint32_t ta_ir_fold_drop_tee(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint32_t tee = match->nodes[0];
    uint32_t value = ir->nodes[tee].first;
    if (value == 0) return 0;
    uint32_t slot = ir->nodes[tee].index;
    uint8_t variable = ir->nodes[tee].variable;
    uint32_t site = ir->nodes[tee].site;
    ir->nodes[tee].first = 0;
    ir->nodes[tee].last = 0;
    ir->nodes[value].parent = 0;
    ir->nodes[value].next = 0;
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){
        .local = slot, .variable = variable, .site = site, .value = value});
}

/* A unary conversion of a constant: an i64 reinterpreted as f64 or wrapped to i32, an i32 extended
 * to i64. Each is a bit operation, so the constant's bits give the result exactly. */
static uint32_t ta_ir_fold_unary_const(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode, type = ir->nodes[node].type;
    uint8_t kind = ir->nodes[match->nodes[1]].kind;
    uint64_t bits = ir->nodes[match->nodes[1]].bits;
    bool wide = opcode == TA_OP_F64_REINTERPRET_I64 || opcode == TA_OP_I32_WRAP_I64;
    if (kind != (wide ? TA_IR_I64_CONST : TA_IR_I32_CONST)) return 0;
    switch (opcode) {
    case TA_OP_F64_REINTERPRET_I64:
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ((ta_binary64){.bits = bits}).number});
    case TA_OP_I32_WRAP_I64:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(uint32_t)bits, .type = type});
    case TA_OP_I64_EXTEND_I32_U:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = (uint64_t)(uint32_t)bits, .type = type});
    case TA_OP_I64_EXTEND_I32_S:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = (uint64_t)(int64_t)(int32_t)(uint32_t)bits, .type = type});
    default:
        return 0;
    }
}

/* The comparison that is true exactly when opcode's is false, or 0: integer orderings invert
 * (lt_s / ge_s), floating orderings do not (NaN makes both false), equality always does. */
static uint8_t ta_ir_inverse_compare(uint8_t opcode)
{
    switch (opcode) {
    case TA_OP_I32_EQ: return TA_OP_I32_NE;
    case TA_OP_I32_NE: return TA_OP_I32_EQ;
    case TA_OP_I32_LT_S: return TA_OP_I32_GE_S;
    case TA_OP_I32_GE_S: return TA_OP_I32_LT_S;
    case TA_OP_I32_LT_U: return TA_OP_I32_GE_U;
    case TA_OP_I32_GE_U: return TA_OP_I32_LT_U;
    case TA_OP_I32_GT_S: return TA_OP_I32_LE_S;
    case TA_OP_I32_LE_S: return TA_OP_I32_GT_S;
    case TA_OP_I32_GT_U: return TA_OP_I32_LE_U;
    case TA_OP_I32_LE_U: return TA_OP_I32_GT_U;
    case TA_OP_I64_EQ: return TA_OP_I64_NE;
    case TA_OP_I64_NE: return TA_OP_I64_EQ;
    case TA_OP_I64_LT_S: return TA_OP_I64_GE_S;
    case TA_OP_I64_GE_S: return TA_OP_I64_LT_S;
    case TA_OP_I64_LT_U: return TA_OP_I64_GE_U;
    case TA_OP_I64_GE_U: return TA_OP_I64_LT_U;
    case TA_OP_I64_GT_S: return TA_OP_I64_LE_S;
    case TA_OP_I64_LE_S: return TA_OP_I64_GT_S;
    case TA_OP_I64_GT_U: return TA_OP_I64_LE_U;
    case TA_OP_I64_LE_U: return TA_OP_I64_GT_U;
    case TA_OP_F64_EQ: return TA_OP_F64_NE;
    case TA_OP_F64_NE: return TA_OP_F64_EQ;
    default: return 0;
    }
}

/* i32.eqz of an invertible comparison is the inverted comparison: one node fewer, and a branch on
 * it is a fused compare-and-branch in Backend A. */
static uint32_t ta_ir_fold_eqz_compare(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t compare = match->nodes[0];
    uint8_t inverse = ta_ir_inverse_compare(ir->nodes[compare].opcode);
    if (inverse == 0 || ir->nodes[compare].type != ir->nodes[node].type) return 0;
    ir->nodes[compare].opcode = inverse;
    return ta_ir_rewrite_splice(ir, node, compare);
}

/* Whether c is the identity of opcode on the side it is on: x op c, or c op x when on_left. f64
 * keeps -0 and NaN: x * 1, x - +0 and x + -0 return x's value for every x (x + +0 does not: -0). */
static bool ta_ir_is_identity(uint8_t opcode, uint64_t c, bool on_left)
{
    uint64_t one = ta_ir_double_bits(1.0), negative_zero = UINT64_C(1) << 63;
    switch (opcode) {
    case TA_OP_F64_MUL: return c == one;
    case TA_OP_F64_ADD: return c == negative_zero;
    case TA_OP_F64_SUB: return !on_left && c == 0;
    case TA_OP_I32_ADD: case TA_OP_I32_OR: case TA_OP_I32_XOR:
        return (uint32_t)c == 0;
    case TA_OP_I32_SUB: case TA_OP_I32_SHL: case TA_OP_I32_SHR_S: case TA_OP_I32_SHR_U:
        return !on_left && (uint32_t)c == 0;
    case TA_OP_I32_MUL: return (uint32_t)c == 1;
    case TA_OP_I32_AND: return (uint32_t)c == UINT32_MAX;
    case TA_OP_I64_ADD: case TA_OP_I64_OR: case TA_OP_I64_XOR:
        return c == 0;
    case TA_OP_I64_SUB: return !on_left && c == 0;
    case TA_OP_I64_AND: return c == UINT64_MAX;
    default: return false;
    }
}

/* x op c (or c op x) with c op's identity is x, when x has the operation's type: the parent sees the
 * same value under the same representation. */
static uint32_t ta_ir_fold_identity(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[node].opcode;
    uint8_t input = ta_ir_opcodes[opcode].input;
    uint8_t want = input == TA_NUMBER ? TA_IR_F64_CONST : input == TA_DYNAMIC ? TA_IR_I64_CONST : TA_IR_I32_CONST;
    for (uint32_t side = 0; side < 2; ++side) {
        uint32_t constant = match->nodes[1 + side], value = match->nodes[2 - side];
        if (ir->nodes[constant].kind != want || ir->nodes[value].type != ir->nodes[node].type ||
            !ta_ir_is_identity(opcode, ir->nodes[constant].bits, side == 0)) continue;
        return ta_ir_rewrite_splice(ir, node, value);
    }
    return 0;
}

/* True if any branch inside subtree targets label_node (iterative, zero recursion). */
static bool ta_ir_has_target(const ta_ir *ir, uint32_t subtree, uint32_t label_node)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = subtree;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_BR || entry->kind == TA_IR_BR_IF || entry->kind == TA_IR_CASE) &&
            entry->target == label_node)
            return true;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return true; /* conservative on deep trees */
            stack[depth++] = child;
        }
    }
    return false;
}

static uint32_t ta_ir_fold_if_branch(ta_ir *ir, uint32_t node, uint32_t branch)
{
    if (branch == 0) return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (ta_ir_has_target(ir, branch, node)) return 0;
    ir->nodes[branch].kind = TA_IR_SEQUENCE;
    ir->nodes[branch].type = ir->nodes[node].type;
    return ta_ir_rewrite_splice(ir, node, branch);
}

static uint32_t ta_ir_fold_if_else(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t cond = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_fold_if_branch(ir, node, cond != 0u ? match->nodes[1] : match->nodes[2]);
}

static uint32_t ta_ir_fold_if_then(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t cond = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_fold_if_branch(ir, node, cond != 0u ? match->nodes[1] : 0);
}

#include "ir-rewrite.inc"

/* Iterative post-order bottom-up rewrite pass over root; zero C recursion. */
bool ta_ir_rewrite(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    uint32_t current = *root;
    ir->nodes[current].cursor = ir->nodes[current].first;
    while (!ir->failed) {
        uint32_t child = ir->nodes[current].cursor;
        if (child != 0) {
            ir->nodes[current].cursor = ir->nodes[child].next;
            ir->nodes[child].cursor = ir->nodes[child].first;
            current = child;
            continue;
        }
        uint32_t parent = ir->nodes[current].parent;
        uint32_t passes = 0;
        while (!ir->failed && passes < TA_IR_OPT_MAX_PASSES) {
            uint32_t replacement = ta_ir_rewrite_node(ir, current);
            if (replacement == 0 || replacement == current) break;
            ta_ir_replace_link(ir, current, replacement);
            if (current == *root) *root = replacement;
            current = replacement;
            ++passes;
        }
        if (parent == 0) break;
        current = parent;
    }
    return !ir->failed;
}

typedef struct {
    uint32_t node;
    uint32_t child;
    uint32_t saved_checked;
} ta_ir_tdz_frame;

/* Eliminates dominated duplicate TA_INTRINSIC_MODULE_INITIALIZED checks.
 * A module TDZ flag transitions monotonically 0 -> 1, so once a check succeeds on a dominating
 * path outside a try_table, any dominated check of the same flag cannot throw. */
static void ta_ir_eliminate_tdz(ta_ir *ir, uint32_t root)
{
    uint32_t checked[TA_IR_OPT_TDZ_SLOTS];
    uint32_t checked_count = 0;
    ta_ir_tdz_frame stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = (ta_ir_tdz_frame){.node = root, .child = ir->nodes[root].first, .saved_checked = 0};
    while (depth > 0 && !ir->failed) {
        ta_ir_tdz_frame *frame = &stack[depth - 1];
        uint32_t child = frame->child;
        if (child == 0) {
            uint8_t kind = ir->nodes[frame->node].kind;
            if (kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_LOOP ||
                kind == TA_IR_TRY_TABLE || kind == TA_IR_BLOCK)
                checked_count = frame->saved_checked;
            --depth;
            continue;
        }
        frame->child = ir->nodes[child].next;
        const ta_ir_node *entry = &ir->nodes[child];
        if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_MODULE_INITIALIZED &&
            entry->first != 0 && ir->nodes[entry->first].kind == TA_IR_GLOBAL_GET &&
            ir->nodes[entry->first].next == 0) {
            uint32_t flag = ir->nodes[entry->first].index;
            bool seen = false;
            for (uint32_t i = 0; i < checked_count; ++i) {
                if (checked[i] == flag) { seen = true; break; }
            }
            if (seen) {
                uint32_t empty = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (empty != 0) ta_ir_replace_link(ir, child, empty);
                continue;
            }
            if (checked_count < TA_IR_OPT_TDZ_SLOTS) checked[checked_count++] = flag;
            continue;
        }
        if (entry->first != 0 && depth < TA_IR_OPT_STACK_LIMIT) {
            stack[depth++] = (ta_ir_tdz_frame){
                .node = child, .child = entry->first, .saved_checked = checked_count};
        }
    }
}

/* Trims unreachable sibling statements following an unconditional transfer (return, throw, br,
 * br_table, unreachable) inside statement containers. Compound blocks/ifs are excluded because an
 * inner br can target the block's end even when its body's type is TA_IR_NEVER. */
static bool ta_ir_is_terminator(uint8_t kind)
{
    return kind == TA_IR_RETURN || kind == TA_IR_THROW || kind == TA_IR_BR ||
        kind == TA_IR_BR_TABLE || kind == TA_IR_UNREACHABLE;
}

static void ta_ir_trim_dead(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        uint8_t kind = ir->nodes[at].kind;
        bool container = kind == TA_IR_SEQUENCE || kind == TA_IR_BLOCK ||
            kind == TA_IR_THEN || kind == TA_IR_ELSE;
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (ir->nodes[child].first != 0 && depth < TA_IR_OPT_STACK_LIMIT)
                stack[depth++] = child;
            if (container && ta_ir_is_terminator(ir->nodes[child].kind) && ir->nodes[child].next != 0) {
                uint32_t dead = ir->nodes[child].next;
                ir->nodes[child].next = 0;
                ir->nodes[at].last = child;
                while (dead != 0) {
                    uint32_t following = ir->nodes[dead].next;
                    ta_ir_clear_dead(ir, dead, 0);
                    dead = following;
                }
                break;
            }
        }
    }
}

static bool ta_ir_is_const_kind(uint8_t kind)
{
    return kind == TA_IR_I32_CONST || kind == TA_IR_I64_CONST || kind == TA_IR_F64_CONST;
}

/* Propagates single-definition root-level constant locals to dominated local_get reads. */
static bool ta_ir_const_prop(ta_ir *ir, uint32_t root)
{
    if (ir->nodes[root].kind != TA_IR_SEQUENCE) return false;
    uint8_t writes[TA_IR_OPT_CONST_LOCALS] = {0};
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) &&
            entry->index < TA_IR_OPT_CONST_LOCALS && writes[entry->index] < 2u)
            ++writes[entry->index];
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return false;
            stack[depth++] = child;
        }
    }

    bool seen_read[TA_IR_OPT_CONST_LOCALS] = {0};
    uint32_t const_node[TA_IR_OPT_CONST_LOCALS] = {0};
    bool changed = false;
    for (uint32_t stmt = ir->nodes[root].first; stmt != 0 && !ir->failed; stmt = ir->nodes[stmt].next) {
        const ta_ir_node *entry = &ir->nodes[stmt];
        if (entry->kind == TA_IR_LOCAL_SET && entry->index < TA_IR_OPT_CONST_LOCALS &&
            writes[entry->index] == 1u && !seen_read[entry->index] &&
            entry->first != 0 && ta_ir_is_const_kind(ir->nodes[entry->first].kind)) {
            uint32_t rhs = entry->first;
            uint8_t slot_wasm = ta_wasm_type(entry->variable);
            if (ta_wasm_type(ir->nodes[rhs].type) == slot_wasm) {
                const_node[entry->index] = rhs;
                uint32_t empty = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (empty != 0) {
                    ta_ir_replace_link(ir, stmt, empty);
                    stmt = empty;
                    changed = true;
                }
                continue;
            }
        }
        depth = 0;
        stack[depth++] = stmt;
        while (depth > 0 && !ir->failed) {
            uint32_t at = stack[--depth];
            uint8_t kind = ir->nodes[at].kind;
            uint32_t slot = ir->nodes[at].index;
            if (kind == TA_IR_LOCAL_GET && slot < TA_IR_OPT_CONST_LOCALS) {
                if (const_node[slot] != 0) {
                    const ta_ir_node *src = &ir->nodes[const_node[slot]];
                    uint32_t cloned = ta_ir_add(ir, (ta_ir_node){
                        .kind = src->kind, .bits = src->bits, .type = ir->nodes[at].type});
                    if (cloned != 0) {
                        ta_ir_replace_link(ir, at, cloned);
                        changed = true;
                    }
                    continue;
                }
                seen_read[slot] = true;
            }
            for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
                if (depth >= TA_IR_OPT_STACK_LIMIT) return changed;
                stack[depth++] = child;
            }
        }
    }
    return changed;
}

/* Whether an operator can trap: integer division and remainder, and float-to-integer truncation. */
static bool ta_ir_traps(uint8_t opcode)
{
    return (opcode >= TA_OP_I32_DIV_S && opcode <= TA_OP_I32_REM_U) ||
        (opcode >= TA_OP_I64_DIV_S && opcode <= TA_OP_I64_REM_U) ||
        (opcode >= TA_OP_I32_TRUNC_F32_S && opcode <= TA_OP_I64_TRUNC_F64_U);
}

/* Whether a subtree computes a value with no effect: constants, local reads and non-trapping scalar
 * operators of them. Removing or repeating it changes nothing but the time it takes. */
static bool ta_ir_is_pure_tree(const ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_UNARY || entry->kind == TA_IR_BINARY) {
            if (ta_ir_traps(entry->opcode)) return false;
        } else if (!ta_ir_is_const_kind(entry->kind) && entry->kind != TA_IR_LOCAL_GET) return false;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return false;
            stack[depth++] = child;
        }
    }
    return true;
}

/* Whether a subtree reads local slot. */
static bool ta_ir_reads_local(const ta_ir *ir, uint32_t root, uint32_t slot)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_LOCAL_GET && entry->index == slot) return true;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return true;
            stack[depth++] = child;
        }
    }
    return false;
}

/* The store's value detached from it, the store left childless. */
static uint32_t ta_ir_take_value(ta_ir *ir, uint32_t store)
{
    uint32_t value = ir->nodes[store].first;
    ir->nodes[store].first = ir->nodes[store].last = 0;
    ir->nodes[value].parent = ir->nodes[value].next = 0;
    return value;
}

/* Whether the store of a pure value to its local at store is overwritten before anything can read
 * it: the statements that run next, entering blocks and sequences at their first statement, are
 * stores of pure values to other locals that do not read it, then a store to it whose value does
 * not read it. Anything else (a branch, a loop, an if, a call that might throw to a reader) ends
 * the search with no answer. */
static bool ta_ir_overwritten(const ta_ir *ir, uint32_t store)
{
    uint32_t slot = ir->nodes[store].index;
    uint32_t at = ir->nodes[store].next;
    while (at != 0) {
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_BLOCK || entry->kind == TA_IR_SEQUENCE) && entry->first != 0) {
            at = entry->first;
            continue;
        }
        if (entry->kind != TA_IR_LOCAL_SET || entry->first == 0) return false;
        if (ta_ir_reads_local(ir, entry->first, slot)) return false;
        if (entry->index == slot) return true;
        if (!ta_ir_is_pure_tree(ir, entry->first)) return false;
        at = entry->next;
    }
    return false;
}

/* Dead-store elimination over a tree whose locals only it reads (ir->private_locals): a store to a
 * local no local_get reads keeps only its value's effects (none for a pure value, drop for one
 * with effects; a tee becomes its value), and a store of a pure value that the next statements
 * overwrite before any read goes. */
static bool ta_ir_dead_stores(ta_ir *ir, uint32_t root)
{
    uint8_t read[TA_IR_OPT_CONST_LOCALS] = {0};
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_LOCAL_GET && entry->index < TA_IR_OPT_CONST_LOCALS) read[entry->index] = 1;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return false;
            stack[depth++] = child;
        }
    }
    bool changed = false;
    depth = 0;
    stack[depth++] = root;
    while (depth > 0 && !ir->failed) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) && entry->first != 0 &&
            entry->index < TA_IR_OPT_CONST_LOCALS) {
            uint32_t value = entry->first;
            bool unread = !read[entry->index];
            bool pure = ta_ir_is_pure_tree(ir, value);
            uint32_t replacement = 0;
            if (entry->kind == TA_IR_LOCAL_TEE) {
                if (unread && ir->nodes[value].type == entry->type) replacement = ta_ir_take_value(ir, at);
            } else if ((unread || ta_ir_overwritten(ir, at)) && pure) {
                replacement = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
            } else if (unread) {
                replacement = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_take_value(ir, at)});
            }
            if (replacement != 0) {
                ta_ir_replace_link(ir, at, replacement);
                changed = true;
                at = replacement;
            }
        }
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return changed;
            stack[depth++] = child;
        }
    }
    return changed;
}

bool ta_ir_optimize(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    if (!ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_const_prop(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ir->private_locals && ta_ir_dead_stores(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    ta_ir_eliminate_tdz(ir, *root);
    ta_ir_trim_dead(ir, *root);
    return !ir->failed;
}
