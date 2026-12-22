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
    if (entry->kind == TA_IR_UNARY) return entry->opcode == TA_IR_OP_I32_EQZ;
    if (entry->kind == TA_IR_BINARY) {
        switch (entry->opcode) {
        case TA_IR_OP_I32_EQ: case TA_IR_OP_I32_NE:
        case TA_IR_OP_I32_LT_S: case TA_IR_OP_I32_LT_U:
        case TA_IR_OP_I32_GT_S: case TA_IR_OP_I32_GT_U:
        case TA_IR_OP_I32_LE_S: case TA_IR_OP_I32_LE_U:
        case TA_IR_OP_I32_GE_S: case TA_IR_OP_I32_GE_U:
        case TA_IR_OP_I64_EQ: case TA_IR_OP_I64_NE:
        case TA_IR_OP_F64_EQ: case TA_IR_OP_F64_NE:
        case TA_IR_OP_F64_LT: case TA_IR_OP_F64_GT:
        case TA_IR_OP_F64_LE: case TA_IR_OP_F64_GE:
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

/* ToInt32 of an f64 constant that is an integer in the int32 range is that integer; any other
 * constant stays for the runtime's reduction modulo 2^32. */
static uint32_t ta_ir_fold_int32(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    double value = ((ta_binary64){.bits = ir->nodes[match->nodes[0]].bits}).number;
    if (!(value >= -2147483648.0 && value <= 2147483647.0) || value != (double)(int32_t)value) return 0;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)value, .type = ir->nodes[node].type});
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
    case TA_IR_OP_I32_ADD: out = left_u + right_u; break;
    case TA_IR_OP_I32_SUB: out = left_u - right_u; break;
    case TA_IR_OP_I32_MUL: out = left_u * right_u; break;
    case TA_IR_OP_I32_AND: out = left_u & right_u; break;
    case TA_IR_OP_I32_OR: out = left_u | right_u; break;
    case TA_IR_OP_I32_XOR: out = left_u ^ right_u; break;
    case TA_IR_OP_I32_SHL: out = left_u << (right_u & 31u); break;
    case TA_IR_OP_I32_SHR_U: out = left_u >> (right_u & 31u); break;
    case TA_IR_OP_I32_SHR_S: out = (uint32_t)(left_s >> (right_u & 31u)); break;
    case TA_IR_OP_I32_EQ: out = left_u == right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_NE: out = left_u != right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_LT_S: out = left_s < right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_LT_U: out = left_u < right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_GT_S: out = left_s > right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_GT_U: out = left_u > right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_LE_S: out = left_s <= right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_LE_U: out = left_u <= right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_GE_S: out = left_s >= right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_GE_U: out = left_u >= right_u ? 1u : 0u; break;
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
    case TA_IR_OP_I64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_I64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_I64_OR:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left | right, .type = ir->nodes[node].type});
    case TA_IR_OP_I64_AND:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left & right, .type = ir->nodes[node].type});
    case TA_IR_OP_I64_XOR:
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
    case TA_IR_OP_F64_ADD: {
        double value = left + right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_SUB: {
        double value = left - right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_MUL: {
        double value = left * right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_DIV: {
        double value = left / right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_LT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left < right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_GT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left > right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_LE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left <= right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_GE:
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
    bool wide = opcode == TA_IR_OP_F64_REINTERPRET_I64 || opcode == TA_IR_OP_I32_WRAP_I64;
    if (kind != (wide ? TA_IR_I64_CONST : TA_IR_I32_CONST)) return 0;
    switch (opcode) {
    case TA_IR_OP_F64_REINTERPRET_I64:
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ((ta_binary64){.bits = bits}).number});
    case TA_IR_OP_I32_WRAP_I64:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(uint32_t)bits, .type = type});
    case TA_IR_OP_I64_EXTEND_I32_U:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = (uint64_t)(uint32_t)bits, .type = type});
    case TA_IR_OP_I64_EXTEND_I32_S:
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
    case TA_IR_OP_I32_EQ: return TA_IR_OP_I32_NE;
    case TA_IR_OP_I32_NE: return TA_IR_OP_I32_EQ;
    case TA_IR_OP_I32_LT_S: return TA_IR_OP_I32_GE_S;
    case TA_IR_OP_I32_GE_S: return TA_IR_OP_I32_LT_S;
    case TA_IR_OP_I32_LT_U: return TA_IR_OP_I32_GE_U;
    case TA_IR_OP_I32_GE_U: return TA_IR_OP_I32_LT_U;
    case TA_IR_OP_I32_GT_S: return TA_IR_OP_I32_LE_S;
    case TA_IR_OP_I32_LE_S: return TA_IR_OP_I32_GT_S;
    case TA_IR_OP_I32_GT_U: return TA_IR_OP_I32_LE_U;
    case TA_IR_OP_I32_LE_U: return TA_IR_OP_I32_GT_U;
    case TA_IR_OP_I64_EQ: return TA_IR_OP_I64_NE;
    case TA_IR_OP_I64_NE: return TA_IR_OP_I64_EQ;
    case TA_IR_OP_I64_LT_S: return TA_IR_OP_I64_GE_S;
    case TA_IR_OP_I64_GE_S: return TA_IR_OP_I64_LT_S;
    case TA_IR_OP_I64_LT_U: return TA_IR_OP_I64_GE_U;
    case TA_IR_OP_I64_GE_U: return TA_IR_OP_I64_LT_U;
    case TA_IR_OP_I64_GT_S: return TA_IR_OP_I64_LE_S;
    case TA_IR_OP_I64_LE_S: return TA_IR_OP_I64_GT_S;
    case TA_IR_OP_I64_GT_U: return TA_IR_OP_I64_LE_U;
    case TA_IR_OP_I64_LE_U: return TA_IR_OP_I64_GT_U;
    case TA_IR_OP_F64_EQ: return TA_IR_OP_F64_NE;
    case TA_IR_OP_F64_NE: return TA_IR_OP_F64_EQ;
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
    case TA_IR_OP_F64_MUL: return c == one;
    case TA_IR_OP_F64_ADD: return c == negative_zero;
    case TA_IR_OP_F64_SUB: return !on_left && c == 0;
    case TA_IR_OP_I32_ADD: case TA_IR_OP_I32_OR: case TA_IR_OP_I32_XOR:
        return (uint32_t)c == 0;
    case TA_IR_OP_I32_SUB: case TA_IR_OP_I32_SHL: case TA_IR_OP_I32_SHR_S: case TA_IR_OP_I32_SHR_U:
        return !on_left && (uint32_t)c == 0;
    case TA_IR_OP_I32_MUL: return (uint32_t)c == 1;
    case TA_IR_OP_I32_AND: return (uint32_t)c == UINT32_MAX;
    case TA_IR_OP_I64_ADD: case TA_IR_OP_I64_OR: case TA_IR_OP_I64_XOR:
        return c == 0;
    case TA_IR_OP_I64_SUB: return !on_left && c == 0;
    case TA_IR_OP_I64_AND: return c == UINT64_MAX;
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
    bool entering = true;
    while (!ir->failed) {
        if (entering && ir->nodes[current].first != 0) {
            current = ir->nodes[current].first;
            continue;
        }
        uint32_t parent = ir->nodes[current].parent;
        uint32_t next = ir->nodes[current].next;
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
        entering = next != 0;
        current = entering ? next : parent;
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

/* A branch to a block that is the block's last statement (through sequences), as an inlined
 * function's final return lowers, falls through instead: it is its value. The sequences on the way
 * end in that value now, so they take the block's type. */
static void ta_ir_fall_through(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0 && !ir->failed) {
        uint32_t at = stack[--depth];
        if (ir->nodes[at].kind == TA_IR_BLOCK) {
            uint32_t last = ir->nodes[at].last;
            /* An unreachable after a statement that never ends (an inlined body ending in its return) is dropped. */
            uint32_t previous = ir->nodes[at].first;
            while (previous != 0 && ir->nodes[previous].next != last) previous = ir->nodes[previous].next;
            uint32_t ending = previous;
            while (ending != 0 && ir->nodes[ending].kind == TA_IR_SEQUENCE) ending = ir->nodes[ending].last;
            if (last != 0 && ir->nodes[last].kind == TA_IR_UNREACHABLE && ending != 0 && ta_ir_is_terminator(ir->nodes[ending].kind)) {
                ir->nodes[previous].next = 0;
                ir->nodes[at].last = previous;
                ta_ir_clear_dead(ir, last, 0);
                last = previous;
            }
            while (last != 0 && ir->nodes[last].kind == TA_IR_SEQUENCE) last = ir->nodes[last].last;
            const ta_ir_node *branch = &ir->nodes[last];
            if (last != 0 && branch->kind == TA_IR_BR && branch->target == at && (branch->first == 0) == (ir->nodes[at].type == TA_VOID)) {
                uint32_t value = branch->first != 0 ? branch->first : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (value == 0) return;
                for (uint32_t up = ir->nodes[last].parent; up != at; up = ir->nodes[up].parent) ir->nodes[up].type = ir->nodes[at].type;
                ta_ir_replace_link(ir, last, value);
            }
        }
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next)
            if (ir->nodes[child].first != 0 && depth < TA_IR_OPT_STACK_LIMIT) stack[depth++] = child;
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
            uint8_t representation = ta_ir_representation(entry->variable);
            if (ta_ir_representation(ir->nodes[rhs].type) == representation) {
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

/* Whether an operator can trap: integer division and remainder, and float-to-integer truncation
 * (the extensions of an i32 numbered among the truncations cannot). */
static bool ta_ir_traps(uint8_t opcode)
{
    return (opcode >= TA_IR_OP_I32_DIV_S && opcode <= TA_IR_OP_I32_REM_U) ||
        (opcode >= TA_IR_OP_I64_DIV_S && opcode <= TA_IR_OP_I64_REM_U) ||
        (opcode >= TA_IR_OP_I32_TRUNC_F32_S && opcode <= TA_IR_OP_I64_TRUNC_F64_U &&
            opcode != TA_IR_OP_I64_EXTEND_I32_S && opcode != TA_IR_OP_I64_EXTEND_I32_U);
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

/* Dead-store elimination over a tree whose locals only it reads (ir->function): a store to a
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

/* Loop rotation: a loop that tests its exit first and ends by branching back,
 *     block B { loop L { br_if B (exit); body; br L } }
 * becomes a test before the loop and a conditional back edge,
 *     block B { if (eqz exit') { loop L { body; br_if L (eqz exit) } } }
 * so an iteration runs one branch instead of three (a compare, its exit jump and the back jump),
 * and the back edge's compare fuses with its jump in Backend A. exit' is a copy: the test runs
 * as often and in the same order as before. Only when nothing else in the loop branches to L (a
 * continue that re-tests would skip the test) and the test has no labels or branches of its own. */
enum { TA_IR_ROTATE_NODES = 24 };

/* Puts wrapper, a childless node, where node is in its parent, and node under it. */
static void ta_ir_wrap(ta_ir *ir, uint32_t node, uint32_t wrapper)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t parent = nodes[node].parent;
    if (nodes[parent].first == node) nodes[parent].first = wrapper;
    else
        for (uint32_t previous = nodes[parent].first; previous != 0; previous = nodes[previous].next)
            if (nodes[previous].next == node) {
                nodes[previous].next = wrapper;
                break;
            }
    if (nodes[parent].last == node) nodes[parent].last = wrapper;
    nodes[wrapper].parent = parent;
    nodes[wrapper].next = nodes[node].next;
    nodes[wrapper].first = nodes[wrapper].last = node;
    nodes[node].parent = wrapper;
    nodes[node].next = 0;
}

static bool ta_ir_copyable(uint8_t kind)
{
    switch (kind) {
    case TA_IR_I32_CONST: case TA_IR_I64_CONST: case TA_IR_F64_CONST: case TA_IR_LOCAL_GET: case TA_IR_GLOBAL_GET:
    case TA_IR_UNARY: case TA_IR_BINARY: case TA_IR_CALL_INTRINSIC:
    case TA_IR_SEQUENCE: /* A module binding's read: sequence(check, global.get). */
        return true;
    default:
        return false;
    }
}

/* A copy of a label-free subtree of at most TA_IR_ROTATE_NODES nodes, or 0. */
static uint32_t ta_ir_copy(ta_ir *ir, uint32_t root)
{
    uint32_t original[TA_IR_ROTATE_NODES], made[TA_IR_ROTATE_NODES], count = 0;
    for (uint32_t node = root; node != 0;) {
        if (count == TA_IR_ROTATE_NODES || !ta_ir_copyable(ir->nodes[node].kind)) return 0;
        original[count++] = node;
        if (ir->nodes[node].first != 0) {
            node = ir->nodes[node].first;
            continue;
        }
        while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
        node = node == root ? 0 : ir->nodes[node].next;
    }
    for (uint32_t at = 0; at < count; ++at) {
        ta_ir_node copy = ir->nodes[original[at]];
        uint32_t parent = copy.parent;
        made[at] = ta_ir_add(ir, copy);
        if (made[at] == 0) return 0;
        ir->nodes[made[at]].type = copy.type;
        for (uint32_t up = 0; at != 0 && up < at; ++up)
            if (original[up] == parent) {
                ta_ir_attach(ir, made[up], made[at]);
                break;
            }
    }
    return ir->failed ? 0 : made[0];
}

static bool ta_ir_rotate_loop(ta_ir *ir, uint32_t loop)
{
    ta_ir_node *nodes = ir->nodes;
    /* The loop's statements: its children, or those of the one sequence it holds. */
    uint32_t body = loop;
    if (nodes[loop].first != 0 && nodes[loop].first == nodes[loop].last && nodes[nodes[loop].first].kind == TA_IR_SEQUENCE)
        body = nodes[loop].first;
    uint32_t test = nodes[body].first, back = nodes[body].last, block = test ? nodes[test].target : 0;
    if ((nodes[loop].type != TA_VOID && nodes[loop].type != TA_IR_NEVER) || test == 0 || test == back || nodes[test].kind != TA_IR_BR_IF ||
        block == 0 || nodes[block].kind != TA_IR_BLOCK || nodes[test].first == 0 || nodes[nodes[test].first].next != 0 ||
        nodes[back].kind != TA_IR_BR || nodes[back].target != loop || nodes[back].first != 0)
        return false;
    /* Leaving the loop by its end must reach the block's end, as the exit branch did: the loop is
     * the block's last statement, through sequences. */
    for (uint32_t at = loop; at != block; at = nodes[at].parent) {
        uint32_t parent = nodes[at].parent;
        if (parent == 0 || nodes[parent].last != at || (parent != block && nodes[parent].kind != TA_IR_SEQUENCE)) return false;
    }
    for (uint32_t child = nodes[test].next; child != back; child = nodes[child].next)
        if (ta_ir_has_target(ir, child, loop)) return false;
    uint32_t exit = nodes[test].first;
    uint32_t copy = ta_ir_copy(ir, exit);
    if (copy == 0) return false;
    /* A branch tests nonzero, so eqz(eqz(x)) as a condition is x: the negated exit test of a loop
     * whose test is eqz(x) is x itself, whatever x's values. */
    bool negated = ir->nodes[exit].kind == TA_IR_UNARY && ir->nodes[exit].opcode == TA_IR_OP_I32_EQZ;
    uint32_t entry = negated ? ta_ir_take_value(ir, copy) :
        ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = copy});
    uint32_t then = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_THEN, .type = TA_VOID});
    uint32_t branch = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_IF, .type = TA_VOID});
    if (entry == 0 || then == 0 || branch == 0) return false;
    nodes = ir->nodes;
    /* The test leaves the loop's head; its condition, negated, becomes the back edge. */
    uint32_t previous = test;
    while (nodes[previous].next != back) previous = nodes[previous].next;
    nodes[body].first = nodes[test].next;
    nodes[previous].next = 0;
    nodes[body].last = previous;
    nodes[exit].parent = nodes[exit].next = 0;
    nodes[test].first = nodes[test].last = 0;
    ta_ir_clear_dead(ir, test, 0);
    ta_ir_clear_dead(ir, back, 0);
    uint32_t again = negated ? ta_ir_take_value(ir, exit) :
        ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = exit});
    uint32_t edge = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = loop, .condition = again});
    if (again == 0 || edge == 0) return false;
    ta_ir_attach(ir, body, edge);
    /* It now ends by falling through: a void loop, and so its sequence. */
    ir->nodes[loop].type = TA_VOID;
    ir->nodes[body].type = TA_VOID;
    /* The loop moves under the if's then. */
    ta_ir_wrap(ir, loop, then);
    ta_ir_wrap(ir, then, branch);
    nodes = ir->nodes;
    nodes[entry].parent = branch;
    nodes[entry].next = then;
    nodes[branch].first = entry;
    return !ir->failed;
}

static void ta_ir_rotate_loops(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0 && !ir->failed) {
        uint32_t at = stack[--depth];
        if (ir->nodes[at].kind == TA_IR_LOOP) (void)ta_ir_rotate_loop(ir, at);
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return;
            stack[depth++] = child;
        }
    }
}

/* Value numbering of pure expressions, scoped by dominance: a small pure expression over locals
 * (a box of a local, value_number(local_get L) or a handle's tag packed onto it; an unbox; scalar
 * arithmetic such as i - 1 and its box) evaluated again while an earlier evaluation of the same
 * expression still holds (none of the locals it reads written since, on every path from it) is a
 * read of a temporary the first evaluation tees. The expressions cannot trap and have no effect, so
 * the reuse is exact; a local feeding several dynamic operations is boxed once per write, and
 * series[i] > series[i - 1] ? series[i] - series[i - 1] : 0 computes i - 1 once.
 *
 * Availability follows execution order, children before their parent, which on the structured tree
 * is dominance: an expression evaluated earlier in a block, or before an if, dominates the later
 * one. Where paths merge, an expression evaluated before a structured node holds unless the node
 * writes one of its locals anywhere: at a loop's head (its back edge) and at the end of a block,
 * loop, if or try_table (branches and catches to it), where the expressions evaluated inside are
 * dropped too. An else starts from what held before its then (the then's own expressions dropped,
 * the ones it killed restored). */
enum { TA_IR_CSE_ENTRIES = 48, TA_IR_CSE_KILLS = 96, TA_IR_CSE_TEMPORARIES = 24, TA_IR_CSE_NODES = 12 };

typedef struct {
    uint32_t node, temporary; /* temporary: one past the slot of the first evaluation's tee, or 0. */
    bool valid;
} ta_ir_box_entry;

typedef struct {
    ta_ir *ir;
    ta_ir_box_entry entries[TA_IR_CSE_ENTRIES];
    uint32_t count, kills[TA_IR_CSE_KILLS], killed, temporaries;
    uint32_t first_temporary; /* The first slot this pass appends: a tee of one only names its value. */
    uint32_t fixed[TA_IR_FIXED_GLOBALS], fixed_count; /* ir->fixed less the globals the tree writes. */
    uint32_t forgets; /* How many times it forgot: a then that forgot leaves its else nothing to restore. */
    bool overflow; /* The kill log filled: an else can no longer be restored, so it forgets. */
} ta_ir_boxes;

typedef struct {
    uint32_t node, child, count, killed, forgets; /* An if's: the state its then began in. */
} ta_ir_cse_frame;

static void ta_ir_boxes_forget(ta_ir_boxes *boxes)
{
    boxes->count = boxes->killed = 0;
    boxes->overflow = false;
    ++boxes->forgets;
}

/* The temporary that holds entry's value: made on its first reuse, its evaluation teed into it. */
static uint32_t ta_ir_box_temporary(ta_ir_boxes *boxes, ta_ir_box_entry *entry)
{
    ta_ir *ir = boxes->ir;
    ta_function *function = ir->function;
    uint8_t type = ir->nodes[entry->node].type;
    if (entry->temporary != 0) return entry->temporary;
    if (boxes->temporaries == TA_IR_CSE_TEMPORARIES || function->parameter_count + function->local_count + 1 >= TA_MAX_LOCALS)
        return 0;
    uint32_t slot = function->parameter_count + function->local_count;
    uint32_t tee = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_LOCAL_TEE, .index = slot, .variable = type});
    if (tee == 0 || !ta_append_local_type(ir->arena, function, type)) return 0;
    ta_ir_wrap(ir, entry->node, tee);
    ++boxes->temporaries;
    return entry->temporary = slot + 1;
}

/* Whether node reads a fixed global: a const binding's, which this tree does not write. */
static bool ta_ir_fixed_read(const ta_ir_boxes *boxes, uint32_t node)
{
    const ta_ir_node *entry = &boxes->ir->nodes[node];
    if (entry->kind != TA_IR_GLOBAL_GET) return false;
    for (uint32_t at = 0; at < boxes->fixed_count; ++at)
        if (boxes->fixed[at] == entry->index) return true;
    return false;
}

/* Whether node is the check that a module binding is initialized, module_initialized(global.get
 * flag). The flag is set once and never cleared, so once one check of it passes, every later one
 * does. */
static bool ta_ir_initialized_check(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    return entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_MODULE_INITIALIZED && entry->first != 0 &&
        ir->nodes[entry->first].next == 0 && ir->nodes[entry->first].kind == TA_IR_GLOBAL_GET;
}

/* Whether node is a sequence of initialized checks, or of the empty sequences a dropped check
 * leaves, then its value: a module binding's read (ta_tree_module_read). */
static bool ta_ir_checked_read(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_SEQUENCE || entry->first == 0 || entry->first == entry->last) return false;
    for (uint32_t child = entry->first; child != entry->last; child = ir->nodes[child].next) {
        const ta_ir_node *step = &ir->nodes[child];
        if (!ta_ir_initialized_check(ir, child) && !(step->kind == TA_IR_SEQUENCE && step->first == 0)) return false;
    }
    return true;
}

/* A shareable expression's node as its value: past the checks of a module binding's read. */
static uint32_t ta_ir_checked_value(const ta_ir *ir, uint32_t node)
{
    while (ta_ir_checked_read(ir, node)) node = ir->nodes[node].last;
    return node;
}

/* The kind of the node that uses node's value: its parent's, or past a sequence it ends, the
 * sequence's user's (a module binding's read is sequence(check, global.get)). */
static uint8_t ta_ir_consumer(const ta_ir *ir, uint32_t node)
{
    uint32_t parent = ir->nodes[node].parent;
    while (parent != 0 && ir->nodes[parent].kind == TA_IR_SEQUENCE && ir->nodes[parent].last == node) {
        node = parent;
        parent = ir->nodes[node].parent;
    }
    return parent == 0 ? TA_IR_NONE : ir->nodes[parent].kind;
}

/* Leaves the globals a tree writes out of the fixed ones: the module's start initializes them. */
static void ta_ir_fixed_globals(ta_ir_boxes *boxes, uint32_t root)
{
    const ta_ir *ir = boxes->ir;
    uint32_t stack[TA_IR_OPT_STACK_LIMIT], depth = 0;
    boxes->fixed_count = ir->fixed_count;
    for (uint32_t at = 0; at < ir->fixed_count; ++at) boxes->fixed[at] = ir->fixed[at];
    stack[depth++] = root;
    while (depth > 0 && boxes->fixed_count != 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_GLOBAL_SET)
            for (uint32_t at = 0; at < boxes->fixed_count; ++at)
                if (boxes->fixed[at] == entry->index) boxes->fixed[at--] = boxes->fixed[--boxes->fixed_count];
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_OPT_STACK_LIMIT) {
                boxes->fixed_count = 0;
                return;
            }
            stack[depth++] = child;
        }
    }
}

/* What the expression at node costs, or 0 when it is not one to number: an operator, a box
 * (value_number) or a fixed global's read whose subtree, of at most TA_IR_CSE_NODES nodes, holds
 * only constants, local reads, fixed globals' reads, tees of this pass's temporaries and
 * non-trapping operators, and reads at least one local or fixed global. The cost counts its
 * operators and reads of globals, a box as two (a call). */
static uint32_t ta_ir_shareable(const ta_ir_boxes *boxes, uint32_t node)
{
    const ta_ir *ir = boxes->ir;
    const ta_ir_node *top = &ir->nodes[node];
    if (top->kind != TA_IR_UNARY && top->kind != TA_IR_BINARY && !ta_ir_fixed_read(boxes, node) &&
        !(top->kind == TA_IR_CALL_INTRINSIC && top->index == TA_INTRINSIC_VALUE_NUMBER)) return 0;
    uint32_t stack[TA_IR_CSE_NODES], depth = 0, seen = 0, cost = 0;
    bool reads = false;
    stack[depth++] = node;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if (++seen > TA_IR_CSE_NODES) return 0;
        if (entry->kind == TA_IR_UNARY || entry->kind == TA_IR_BINARY) {
            if (ta_ir_traps(entry->opcode)) return 0;
            cost += 1;
        } else if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_VALUE_NUMBER) cost += 2;
        else if (entry->kind == TA_IR_LOCAL_GET) reads = true;
        else if (entry->kind == TA_IR_GLOBAL_GET) {
            if (!ta_ir_fixed_read(boxes, at)) return 0;
            reads = true;
            cost += 1;
        } else if (entry->kind == TA_IR_LOCAL_TEE) {
            if (entry->index < boxes->first_temporary) return 0;
            reads = true;
        } else if (entry->kind == TA_IR_SEQUENCE) {
            /* A module binding's read, sequence(check, global.get): its value is the read's, its
             * check passed wherever an earlier evaluation dominates (a dropped one is empty). */
            if (!ta_ir_checked_read(ir, at)) return 0;
            if (depth == TA_IR_CSE_NODES) return 0;
            stack[depth++] = entry->last;
            continue;
        } else if (!ta_ir_is_const_kind(entry->kind)) return 0;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_CSE_NODES) return 0;
            stack[depth++] = child;
        }
    }
    return reads ? cost : 0;
}

/* Whether two shareable expressions compute the same value: the same kinds, operators, operands and
 * constants, child by child; a tee of a temporary and a read of it are the same value, the read
 * standing in for the tee's expression where an earlier reuse replaced it. */
static bool ta_ir_same_value(const ta_ir *ir, uint32_t left, uint32_t right)
{
    uint32_t stack[2 * TA_IR_CSE_NODES], depth = 0;
    stack[depth++] = left;
    stack[depth++] = right;
    while (depth > 0) {
        const ta_ir_node *b = &ir->nodes[ta_ir_checked_value(ir, stack[--depth])];
        const ta_ir_node *a = &ir->nodes[ta_ir_checked_value(ir, stack[--depth])];
        bool a_names = a->kind == TA_IR_LOCAL_TEE || a->kind == TA_IR_LOCAL_GET;
        bool b_names = b->kind == TA_IR_LOCAL_TEE || b->kind == TA_IR_LOCAL_GET;
        if (a_names && b_names && a->kind != b->kind) {
            if (a->index != b->index) return false;
            continue;
        }
        if (a->kind != b->kind || a->opcode != b->opcode || a->index != b->index || a->bits != b->bits ||
            a->type != b->type || a->variable != b->variable) return false;
        uint32_t x = a->first, y = b->first;
        for (; x != 0 && y != 0; x = ir->nodes[x].next, y = ir->nodes[y].next) {
            if (depth + 2 > 2 * TA_IR_CSE_NODES) return false;
            stack[depth++] = x;
            stack[depth++] = y;
        }
        if (x != y) return false;
    }
    return true;
}

/* Kills the expressions reading local among the first keep entries, logging each for an else to
 * restore. */
static void ta_ir_boxes_kill(ta_ir_boxes *boxes, uint32_t local, uint32_t keep)
{
    for (uint32_t at = 0; at < keep; ++at) {
        if (!boxes->entries[at].valid || !ta_ir_reads_local(boxes->ir, boxes->entries[at].node, local)) continue;
        boxes->entries[at].valid = false;
        if (boxes->killed == TA_IR_CSE_KILLS) boxes->overflow = true;
        else boxes->kills[boxes->killed++] = at;
    }
}

/* Kills the boxes among the first keep entries whose local the subtree at node writes: what holds
 * where every path through node merges (its end, or a loop's head). */
static void ta_ir_boxes_kill_writes(ta_ir_boxes *boxes, uint32_t node, uint32_t keep)
{
    const ta_ir *ir = boxes->ir;
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = node;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) ta_ir_boxes_kill(boxes, entry->index, keep);
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_OPT_STACK_LIMIT) {
                ta_ir_boxes_forget(boxes);
                return;
            }
            stack[depth++] = child;
        }
    }
}

/* A node finished: a write kills the expressions reading its local, a shareable expression is
 * reused or remembered. */
static void ta_ir_cse_leave(ta_ir_boxes *boxes, uint32_t node)
{
    ta_ir *ir = boxes->ir;
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
        ta_ir_boxes_kill(boxes, entry->index, boxes->count);
        return;
    }
    if (ta_ir_initialized_check(ir, node)) {
        /* A check of a flag an earlier one checked on every path here passes: it goes. */
        for (uint32_t at = 0; at < boxes->count; ++at) {
            if (!boxes->entries[at].valid || !ta_ir_same_value(ir, boxes->entries[at].node, node)) continue;
            uint32_t passed = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
            if (passed != 0) ta_ir_replace_link(ir, node, passed);
            return;
        }
        if (boxes->count < TA_IR_CSE_ENTRIES) boxes->entries[boxes->count++] = (ta_ir_box_entry){.node = node, .valid = true};
        return;
    }
    uint8_t type = entry->type; /* Read before a temporary's tee may move the nodes. */
    /* The extend of a handle's box is matched with the box, never alone: the emitter fuses the two
     * into one instruction (pack_word). */
    bool fused = entry->kind == TA_IR_UNARY &&
        (entry->opcode == TA_IR_OP_I64_EXTEND_I32_U || entry->opcode == TA_IR_OP_I64_EXTEND_I32_S) &&
        entry->parent != 0 && ta_ir_shareable(boxes, entry->parent) != 0;
    uint32_t cost = fused ? 0 : ta_ir_shareable(boxes, node);
    if (cost == 0) return;
    /* One operator read again costs what computing it does where its value is moved into a local
     * or returned; read as another operator's operand, the read is free. */
    uint8_t consumer = ta_ir_consumer(ir, node);
    bool reuse = cost > 1 || consumer == TA_IR_UNARY || consumer == TA_IR_BINARY || consumer == TA_IR_CALL_INTRINSIC;
    for (uint32_t at = 0; at < boxes->count; ++at) {
        ta_ir_box_entry *box = &boxes->entries[at];
        if (!box->valid || !ta_ir_same_value(ir, box->node, node)) continue;
        if (!reuse) return;
        uint32_t temporary = ta_ir_box_temporary(boxes, box);
        if (temporary == 0) return;
        uint32_t read = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = temporary - 1, .type = type});
        if (read == 0) return;
        /* The expressions recorded inside node go with it: entries after box, the last ones made. */
        for (uint32_t inner = boxes->count; inner-- > at + 1;) {
            uint32_t up = boxes->entries[inner].node;
            while (up != 0 && up != node) up = ir->nodes[up].parent;
            if (up == node) boxes->entries[inner].valid = false;
        }
        ta_ir_replace_link(ir, node, read);
        return;
    }
    if (boxes->count < TA_IR_CSE_ENTRIES) boxes->entries[boxes->count++] = (ta_ir_box_entry){.node = node, .valid = true};
}

void ta_ir_share_boxes(ta_ir *ir, uint32_t root)
{
    if (ir->failed || ir->function == NULL || root == 0) return;
    ta_ir_boxes boxes = {.ir = ir, .first_temporary = ir->function->parameter_count + ir->function->local_count};
    ta_ir_fixed_globals(&boxes, root);
    ta_ir_cse_frame stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = (ta_ir_cse_frame){.node = root, .child = ir->nodes[root].first};
    while (depth > 0 && !ir->failed) {
        ta_ir_cse_frame *frame = &stack[depth - 1];
        uint32_t child = frame->child;
        if (child == 0) {
            uint8_t kind = ir->nodes[frame->node].kind;
            uint32_t node = frame->node;
            --depth;
            if (kind == TA_IR_BLOCK || kind == TA_IR_LOOP || kind == TA_IR_IF || kind == TA_IR_TRY_TABLE) {
                if (boxes.count > frame->count) boxes.count = frame->count;
                ta_ir_boxes_kill_writes(&boxes, node, boxes.count);
            } else ta_ir_cse_leave(&boxes, node);
            continue;
        }
        frame->child = ir->nodes[child].next;
        uint8_t kind = ir->nodes[child].kind;
        if (kind == TA_IR_LOOP) ta_ir_boxes_kill_writes(&boxes, child, boxes.count);
        if (kind == TA_IR_ELSE) {
            /* What held before the then: its kills undone, its boxes dropped. */
            const ta_ir_cse_frame *branch = frame;
            if (boxes.overflow || boxes.forgets != branch->forgets) ta_ir_boxes_forget(&boxes);
            else {
                while (boxes.killed > branch->killed) boxes.entries[boxes.kills[--boxes.killed]].valid = true;
                if (boxes.count > branch->count) boxes.count = branch->count;
            }
        }
        if (kind == TA_IR_THEN) {
            frame->count = boxes.count;
            frame->killed = boxes.killed;
            frame->forgets = boxes.forgets;
        }
        if (depth == TA_IR_OPT_STACK_LIMIT) return;
        stack[depth++] = (ta_ir_cse_frame){.node = child, .child = ir->nodes[child].first, .count = boxes.count};
    }
}
bool ta_ir_optimize(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    if (!ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_const_prop(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ir->function && ta_ir_dead_stores(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    ta_ir_eliminate_tdz(ir, *root);
    ta_ir_trim_dead(ir, *root);
    ta_ir_fall_through(ir, *root);
    ta_ir_rotate_loops(ir, *root);
    return ta_ir_rewrite(ir, root);
}
