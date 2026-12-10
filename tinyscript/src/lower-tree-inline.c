/* Inlining of leaf callees (d-inline-leaves): a direct call of a small function of the same source
 * with no calls (but of intrinsics that read nothing of the frame: scalar ones, value operators,
 * property, array and string reads), cells, loops or locals of its own but scalar ones (its
 * switches' br_table included) is a copy of the callee's tree, its parameters bound to fresh
 * locals of the caller and each return a branch out of a block around the body. The callee's tree
 * is kept, in preorder, in the compilation's arena once its function is lowered, and only when it
 * qualifies; each call site grafts a fresh copy, which the caller's representation pass and
 * emitter then treat as its own nodes. */
#include "lower-tree.h"

/* The most nodes a kept tree has, and the most scalar locals it may use; a larger callee is called. */
enum { TA_TREE_INLINE_NODES = 96, TA_TREE_INLINE_LOCALS = 4 };

/* Whether a node of this kind may be in a kept tree: straight-line scalar code, locals and branches. */
static bool ta_tree_inline_kind(uint8_t kind)
{
    switch (kind) {
    case TA_IR_SEQUENCE: case TA_IR_BLOCK: case TA_IR_IF: case TA_IR_THEN: case TA_IR_ELSE:
    case TA_IR_BR: case TA_IR_BR_IF: case TA_IR_RETURN: case TA_IR_UNREACHABLE: case TA_IR_DROP:
    case TA_IR_LOCAL_GET: case TA_IR_LOCAL_SET: case TA_IR_LOCAL_TEE:
    case TA_IR_I32_CONST: case TA_IR_I64_CONST: case TA_IR_F64_CONST:
    case TA_IR_UNARY: case TA_IR_BINARY: case TA_IR_BR_TABLE: case TA_IR_CASE:
    case TA_IR_GLOBAL_GET: /* A module binding's value or its flag. */
        return true;
    default: return false;
    }
}

/* Whether a call of this intrinsic may be in a kept tree: one that reads nothing of its frame (no
 * receiver, cell, environment or arguments), only its operands and the heap, so a copy in the
 * caller does what the call did. One that throws throws the same error at the same point: an
 * error records no frames, and its site, a byte of the source, is the callee's own in the caller's
 * source (ta_tree_inline_call inlines a callee of the same source only). */
static bool ta_tree_inline_intrinsic(uint32_t intrinsic)
{
    switch (intrinsic) {
    case TA_INTRINSIC_NUMBER_CASE_INDEX: case TA_INTRINSIC_NUMBER_REMAINDER:
    case TA_INTRINSIC_VALUE_NUMBER: case TA_INTRINSIC_VALUE_TRUTH: case TA_INTRINSIC_VALUE_TYPEOF:
    case TA_INTRINSIC_VALUE_EQUAL: case TA_INTRINSIC_VALUE_LOOSE_EQUAL: case TA_INTRINSIC_VALUE_ADD:
    case TA_INTRINSIC_VALUE_ARITHMETIC: case TA_INTRINSIC_VALUE_RELATIONAL: case TA_INTRINSIC_VALUE_TO_NUMBER:
    case TA_INTRINSIC_VALUE_NUMERIC_PLUS: case TA_INTRINSIC_VALUE_TO_STRING: case TA_INTRINSIC_STRING_COERCE:
    case TA_INTRINSIC_STRING_EQUAL: case TA_INTRINSIC_STRING_CONCAT: case TA_INTRINSIC_STRING_LENGTH:
    case TA_INTRINSIC_STRING_PART_DEFAULT: case TA_INTRINSIC_STRING_PART_TEXT:
    case TA_INTRINSIC_STRING_JOIN_2: case TA_INTRINSIC_STRING_JOIN_3: case TA_INTRINSIC_STRING_JOIN_4:
    case TA_INTRINSIC_STRING_JOIN_5: case TA_INTRINSIC_STRING_JOIN_6: case TA_INTRINSIC_STRING_JOIN_7:
    case TA_INTRINSIC_STRING_JOIN_8:
    case TA_INTRINSIC_STRING_CHAR_CODE_AT: case TA_INTRINSIC_PROPERTY_READ: case TA_INTRINSIC_VALUE_READ_FIELD:
    case TA_INTRINSIC_OBJECT_READ_FIELD: case TA_INTRINSIC_SHAPE_READ: case TA_INTRINSIC_ARRAY_LENGTH:
    case TA_INTRINSIC_ARRAY_READ: case TA_INTRINSIC_MODULE_INITIALIZED:
        return true;
    default: return false;
    }
}

/* Whether a node branches to a label: its target is a node of the kept tree. */
static bool ta_tree_inline_branch(uint8_t kind)
{
    return kind == TA_IR_BR || kind == TA_IR_BR_IF || kind == TA_IR_CASE;
}

static bool ta_tree_inline_scalar(uint8_t type)
{
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_VOID;
}

/* The next node of root's subtree in preorder after node, or 0 at its end. */
static uint32_t ta_tree_inline_next(const ta_ir *ir, uint32_t root, uint32_t node)
{
    if (ir->nodes[node].first) return ir->nodes[node].first;
    while (node != root) {
        if (ir->nodes[node].next) return ir->nodes[node].next;
        node = ir->nodes[node].parent;
    }
    return 0;
}

/* The position in kept of the node original, or UINT32_MAX when it is not kept (yet). */
static uint32_t ta_tree_inline_position(const uint32_t *original, uint32_t count, uint32_t node)
{
    for (uint32_t at = 0; at < count; ++at)
        if (original[at] == node) return at;
    return UINT32_MAX;
}

void ta_tree_inline_keep(ta_tree_lowering *lowering, uint32_t root)
{
    ta_function *function = lowering->body->function;
    function->inline_nodes = NULL;
    function->inline_count = 0;
    const ta_ir *ir = &lowering->ir;
    if (lowering->body->generic_source || lowering->body->library || function->local_count > TA_TREE_INLINE_LOCALS ||
        function->generator || function->async || function->names_arguments || function->rest_parameter ||
        function->arguments_main || !(ta_tree_inline_scalar(function->result_type) || function->result_type == TA_DYNAMIC))
        return;
    for (uint32_t index = 0; index < function->local_count; ++index)
        if (!ta_tree_inline_scalar(function->local_types[index])) return;
    /* The body in preorder, the unreachable that ends it included (an if whose arms both return
     * is never, and a block must not end with it). A node's parent and a
     * branch's label come before it, so each is found among the nodes kept so far: a label that is
     * not leaves the body, and the body is not kept. */
    ta_ir_node kept[TA_TREE_INLINE_NODES];
    uint32_t original[TA_TREE_INLINE_NODES], count = 0;
    for (uint32_t node = root; node != 0; node = ta_tree_inline_next(ir, root, node)) {
        uint8_t kind = ir->nodes[node].kind;
        if (count == TA_TREE_INLINE_NODES || !(ta_tree_inline_kind(kind) ||
            (kind == TA_IR_CALL_INTRINSIC && ta_tree_inline_intrinsic(ir->nodes[node].index)))) return;
        ta_ir_node copy = ir->nodes[node];
        copy.parent = node == root ? UINT32_MAX : ta_tree_inline_position(original, count, copy.parent);
        if (ta_tree_inline_branch(copy.kind)) {
            copy.target = ta_tree_inline_position(original, count, copy.target);
            if (copy.target == UINT32_MAX) return;
        }
        original[count] = node;
        kept[count++] = copy;
    }
    ta_ir_node *nodes = ta_allocate(&lowering->compilation->arena, count * sizeof *nodes, _Alignof(ta_ir_node));
    if (nodes == NULL) return;
    for (uint32_t at = 0; at < count; ++at) nodes[at] = kept[at];
    function->inline_nodes = nodes;
    function->inline_count = count;
}

uint32_t ta_tree_inline_call(ta_tree_lowering *lowering, const ta_function *callee, ta_tree_inline_site site)
{
    ta_ir *ir = &lowering->ir;
    const ta_ir_node *kept = callee->inline_nodes;
    uint32_t count = callee->inline_count, parameters = callee->parameter_count, own_locals = 0;
    if (kept == NULL || count == 0 || count > TA_TREE_INLINE_NODES || site.arguments.count != parameters ||
        callee->source != lowering->body->function->source) return 0;
    bool parameter_written[TA_MAX_PARAMETERS] = {0};
    /* The callee's own locals are the ones its kept tree names: the temporaries its optimized tree
     * appended later (ta_ir_share_boxes) are not in the copy. */
    for (uint32_t index = 0; index < count; ++index) {
        uint8_t kind = kept[index].kind;
        if (kind == TA_IR_LOCAL_GET || kind == TA_IR_LOCAL_SET || kind == TA_IR_LOCAL_TEE) {
            if (kept[index].index >= parameters + callee->local_count) return 0;
            if (kept[index].index >= parameters + own_locals) own_locals = kept[index].index - parameters + 1;
            if (kind != TA_IR_LOCAL_GET && kept[index].index < parameters) parameter_written[kept[index].index] = true;
        }
    }
    if (own_locals > TA_TREE_INLINE_LOCALS) return 0;
    ta_function *caller = lowering->body->function;
    if (caller->parameter_count + caller->local_count + parameters + own_locals > TA_MAX_LOCALS) return 0;
    uint32_t statements[TA_MAX_PARAMETERS + TA_TREE_INLINE_LOCALS + 1];
    uint32_t locals[TA_MAX_PARAMETERS + TA_TREE_INLINE_LOCALS], made[TA_TREE_INLINE_NODES];
    /* Each argument once, in order, into a local of the parameter's type; a constant or a read of a
     * local is read again where an unwritten parameter is. */
    uint32_t bound = 0;
    for (uint32_t index = 0; index < parameters; ++index) {
        uint32_t argument = site.arguments.nodes[index];
        uint8_t kind = ir->nodes[argument].kind;
        if (!parameter_written[index] &&
            (kind == TA_IR_LOCAL_GET || kind == TA_IR_I32_CONST || kind == TA_IR_I64_CONST || kind == TA_IR_F64_CONST)) {
            locals[index] = UINT32_MAX - argument;
            continue;
        }
        uint8_t type = callee->parameter_types[index];
        locals[index] = caller->parameter_count + caller->local_count;
        if (!ta_append_local_type(lowering->program->scratch, caller, type)) return 0;
        statements[bound++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = locals[index], .variable = type,
            .site = site.site, .value = argument});
    }
    for (uint32_t index = 0; index < own_locals; ++index) {
        uint8_t type = callee->local_types[index];
        locals[parameters + index] = caller->parameter_count + caller->local_count;
        if (!ta_append_local_type(lowering->program->scratch, caller, type)) return 0;
        uint32_t zero = type == TA_NUMBER ? ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0}) :
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = type});
        statements[bound++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = locals[parameters + index],
            .variable = type, .site = site.site, .value = zero});
    }
    /* A body whose only effect is one return of a value is that value: no block, no branch. */
    uint32_t first = 0, end = count, returns = 0, value = 0;
    bool plain = own_locals == 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint8_t kind = kept[index].kind;
        if (kind == TA_IR_RETURN) {
            ++returns;
            value = index + 1;
        }
        plain = plain && !ta_tree_inline_branch(kind) && kind != TA_IR_BR_TABLE && kind != TA_IR_IF && kind != TA_IR_DROP &&
            kind != TA_IR_LOCAL_SET && kind != TA_IR_LOCAL_TEE;
    }
    if (plain && returns == 1 && value < count && kept[value].parent == value - 1) {
        uint32_t after = value + 1; /* The end of the value's subtree: its nodes follow it in preorder. */
        while (after < count) {
            uint32_t up = kept[after].parent;
            while (up != UINT32_MAX && up > value) up = kept[up].parent;
            if (up != value) break;
            ++after;
        }
        bool rest = true; /* Outside the value: sequences and the closing unreachable only. */
        for (uint32_t index = 0; index < count; ++index)
            if ((index < value - 1 || index >= after) && kept[index].kind != TA_IR_SEQUENCE &&
                kept[index].kind != TA_IR_UNREACHABLE) rest = false;
        if (rest) {
            first = value;
            end = after;
        }
    }
    uint32_t mark = ir->count;
    for (uint32_t index = first; index < end; ++index) {
        ta_ir_node node = kept[index];
        /* Its own site: what it throws is where the call would have thrown (the same source). */
        if (index == 0) { /* The body's sequence becomes the block its returns leave. */
            node.kind = TA_IR_BLOCK;
            node.type = callee->result_type;
        } else if (node.kind == TA_IR_RETURN) {
            node.kind = TA_IR_BR;
            node.target = made[0];
            node.type = 0;
        } else if (ta_tree_inline_branch(node.kind)) {
            node.target = made[node.target];
        } else if (node.kind == TA_IR_LOCAL_GET) {
            if (locals[node.index] > UINT32_MAX - ir->count) { /* The argument itself, read again. */
                uint32_t argument = UINT32_MAX - locals[node.index];
                uint32_t parent = node.parent;
                node = ir->nodes[argument];
                node.parent = parent;
                node.site = 0;
            } else node.index = locals[node.index];
        } else if (node.kind == TA_IR_LOCAL_SET || node.kind == TA_IR_LOCAL_TEE) {
            node.index = locals[node.index];
        }
        made[index] = ta_ir_add(ir, node);
        if (made[index] == 0) return 0;
        if (index != first) ta_ir_attach(ir, made[node.parent], made[index]);
    }
    if (ir->failed || ir->count != mark + end - first) return 0;
    if (bound == 0) return made[first];
    statements[bound] = made[first];
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = callee->result_type, .site = site.site,
        .body = {statements, bound + 1}});
}
