/* Representation conversion and independent machine verification. No instruction encoding. */

#include "ir.h"

static const ta_ir_rule *ta_ir_rule_of(const ta_ir_kind *kind, uint32_t ordinal)
{
    if (kind->rule_count == 0) return NULL;
    uint32_t index = ordinal < kind->rule_count ? ordinal : kind->rule_count - 1u;
    const ta_ir_rule *rule = &ta_ir_rules[kind->first_rule + index];
    return ordinal < kind->rule_count || rule->list ? rule : NULL;
}

typedef struct {
    uint32_t node, child, ordinal;
} ta_ir_edge;

static uint8_t ta_ir_expected(const ta_ir *ir, ta_ir_edge edge)
{
    const ta_ir_node *node = &ir->nodes[edge.node];
    const ta_ir_rule *rule = ta_ir_rule_of(&ta_ir_kinds[node->kind], edge.ordinal);
    if (rule == NULL) return 0;
    switch (rule->expects) {
        case TA_IR_EXPECT_ANY: {
            if (node->kind != TA_IR_CALL_DEFINITION || ir->program == NULL) return TA_IR_EXPECT_ANY;
            if (node->index == TA_CALL_DISPATCH && node->bits != TA_IR_CALL_FRAME) return TA_DYNAMIC;
            if (node->index == TA_CALL_DISPATCH || node->index == UINT32_MAX)
                return edge.ordinal < ir->program->arity + 2u ? TA_DYNAMIC :
                    edge.ordinal == ir->program->arity + 2u ? TA_BOOLEAN : 0;
            if (node->index >= ir->program->function_count) return 0;
            const ta_function *function = &ir->program->functions[node->index];
            return edge.ordinal < function->parameter_count ? function->parameter_types[edge.ordinal] : 0;
        }
        case TA_IR_EXPECT_VARIABLE: return node->variable;
        case TA_IR_EXPECT_OPERAND: return ta_ir_opcodes[node->opcode].input;
        case TA_IR_EXPECT_BODY: return ir->nodes[edge.child].next == 0 ? node->type : TA_VOID;
        case TA_IR_EXPECT_RESULT: return ir->result;
        case TA_IR_EXPECT_TARGET: {
            if (node->target == 0 || node->target >= ir->count) return 0;
            const ta_ir_node *target = &ir->nodes[node->target];
            return target->kind == TA_IR_LOOP ? TA_VOID : target->type;
        }
        case TA_IR_EXPECT_SIGNATURE: {
            /* A shape literal's import (TA_ALL_INTRINSICS + fields - 1, literal-fields): the layout's
             * ordinal, then one tagged value per field. */
            if (node->index >= TA_ALL_INTRINSICS) {
                if (node->index >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return 0;
                if (edge.ordinal == 0) return TA_BOOLEAN;
                return edge.ordinal <= node->index - TA_ALL_INTRINSICS + 1u ? TA_DYNAMIC : 0;
            }
            const uint8_t signature = ta_intrinsics[node->index].type;
            uint32_t count = ta_signatures[signature].count;
            /* A frame signature borrows an operand window between its fixed lanes and its count:
             * from its last fixed argument on, a child is taken as it is. */
            if (ta_signatures[signature].frame && count > 0 && edge.ordinal >= count - 1u) return TA_IR_EXPECT_ANY;
            if (count == 0 || (edge.ordinal >= count && !ta_signatures[signature].repeat_last)) return 0;
            uint8_t argument = ta_signatures[signature].arguments[edge.ordinal < count ? edge.ordinal : count - 1u];
            return argument == TA_I64 ? TA_DYNAMIC : argument;
        }
        default: return rule->expects;
    }
}

typedef struct {
    uint32_t parent, previous, child;
} ta_ir_place;

static uint32_t ta_ir_conversion(ta_ir *ir, uint32_t child, uint8_t want)
{
    uint8_t have = ir->nodes[child].type;
    if (want == TA_VOID) return ta_ir_drop(ir, (ta_ir_drop_fields){.value = child});
    if (want == TA_DYNAMIC) return ta_ir_box(ir, child, 0);
    if (have != TA_DYNAMIC) return 0;
    if (ta_ir_representation(want) == TA_NUMBER) return ta_ir_unbox_number(ir, (ta_ir_unbox_number_parameters){.value = child});
    if (ta_ir_representation(want) == TA_BOOLEAN)
        return ta_ir_unbox_word(ir, (ta_ir_unbox_word_parameters){.value = child, .type = want});
    return 0;
}

static uint32_t ta_ir_convert(ta_ir *ir, ta_ir_place place, uint8_t want)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t next = nodes[place.child].next;
    if (place.previous) nodes[place.previous].next = next;
    else nodes[place.parent].first = next;
    if (nodes[place.parent].last == place.child) nodes[place.parent].last = place.previous;
    nodes[place.child].parent = nodes[place.child].next = 0;
    uint32_t converted = ta_ir_conversion(ir, place.child, want);
    if (converted == 0) {
        ir->failed = true;
        return 0;
    }
    nodes = ir->nodes;
    nodes[converted].parent = place.parent;
    nodes[converted].next = next;
    if (place.previous) nodes[place.previous].next = converted;
    else nodes[place.parent].first = converted;
    if (next == 0) nodes[place.parent].last = converted;
    return converted;
}

bool ta_ir_represent(ta_ir *ir)
{
    for (uint32_t node = 1; node < ir->count && !ir->failed; ++node) {
        if (ir->nodes[node].first == 0) continue;
        uint32_t previous = 0, ordinal = 0;
        for (uint32_t child = ir->nodes[node].first; child != 0 && !ir->failed; ++ordinal) {
            uint32_t next = ir->nodes[child].next;
            uint8_t want = ta_ir_expected(ir, (ta_ir_edge){node, child, ordinal});
            uint8_t have = ir->nodes[child].type;
            if (want == 0) ir->failed = true;
            else if (want != TA_IR_EXPECT_ANY && have != TA_IR_NEVER && ta_ir_representation(want) != ta_ir_representation(have))
                child = ta_ir_convert(ir, (ta_ir_place){node, previous, child}, want);
            previous = child;
            child = next;
        }
    }
    return !ir->failed;
}

static bool ta_ir_topology(const ta_ir *ir, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count || ir->nodes[root].parent != 0) return false;
    uint32_t visited = 0;
    for (uint32_t at = root; at != 0;) {
        if (++visited >= ir->count) return false;
        const ta_ir_node *node = &ir->nodes[at];
        if (node->kind == TA_IR_NONE || node->kind >= TA_IR_KIND_COUNT ||
            node->first >= ir->count || node->last >= ir->count || node->next >= ir->count) return false;
        uint32_t last = 0, count = 0;
        for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next) {
            if (child >= ir->count || ++count >= ir->count || ir->nodes[child].parent != at) return false;
            last = child;
        }
        if (last != node->last) return false;
        if (node->first != 0) {
            at = node->first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return true;
}

static bool ta_ir_label(const ta_ir *ir, uint32_t at)
{
    uint32_t target = ir->nodes[at].target;
    if (target == 0 || target >= ir->count) return false;
    for (uint32_t from = at, parent = ir->nodes[at].parent; parent != 0; from = parent, parent = ir->nodes[parent].parent) {
        if (parent != target) continue;
        const ta_ir_kind *kind = &ta_ir_kinds[ir->nodes[parent].kind];
        uint32_t ordinal = 0;
        for (uint32_t child = ir->nodes[parent].first; child != from; child = ir->nodes[child].next) ++ordinal;
        return kind->opens && ordinal >= kind->opens_after;
    }
    return false;
}

static bool ta_ir_same_representation(uint8_t have, uint8_t want)
{
    return have == TA_IR_NEVER || want == TA_IR_EXPECT_ANY ||
        (want != 0 && ta_ir_representation(have) == ta_ir_representation(want));
}

static bool ta_ir_verify_node(const ta_ir *ir, uint32_t at)
{
    const ta_ir_node *node = &ir->nodes[at];
    const ta_ir_kind *kind = &ta_ir_kinds[node->kind];
    if (node->type == 0) return false;
    if (kind->result == TA_IR_RESULT_FIXED && node->type != kind->type) return false;
    for (uint32_t operand = 0; operand < kind->operand_count; ++operand)
        if (kind->operands[operand] == TA_IR_OPERAND_LABEL && !ta_ir_label(ir, at)) return false;
    if (node->kind == TA_IR_UNARY || node->kind == TA_IR_BINARY) {
        if (ta_ir_opcodes[node->opcode].input == 0 ||
            !ta_ir_same_representation(node->type, ta_ir_opcodes[node->opcode].result)) return false;
    }
    uint32_t ordinal = 0;
    for (uint32_t child = node->first; child != 0; child = ir->nodes[child].next, ++ordinal) {
        const ta_ir_rule *rule = ta_ir_rule_of(kind, ordinal);
        if (rule == NULL || (rule->kind != 0 && rule->kind != ir->nodes[child].kind)) return false;
        uint8_t want = ta_ir_expected(ir, (ta_ir_edge){at, child, ordinal});
        if (!ta_ir_same_representation(ir->nodes[child].type, want)) return false;
    }
    for (uint32_t missing = ordinal; missing < kind->rule_count; ++missing) {
        const ta_ir_rule *rule = &ta_ir_rules[kind->first_rule + missing];
        if (!rule->optional && !rule->list) return false;
    }
    if (node->kind == TA_IR_RETURN && node->first == 0 && ir->result != TA_VOID) return false;
    if (node->kind == TA_IR_BR && node->first == 0) {
        const ta_ir_node *target = &ir->nodes[node->target];
        if (target->kind != TA_IR_LOOP && target->type != TA_VOID) return false;
    }
    if (node->kind == TA_IR_BR_IF || node->kind == TA_IR_CASE) {
        const ta_ir_node *target = &ir->nodes[node->target];
        if (target->kind != TA_IR_LOOP && target->type != TA_VOID) return false;
    }
    if (node->kind == TA_IR_BR_TABLE && (ordinal < 2 || ordinal - 2 != node->index)) return false;
    if (node->kind == TA_IR_CASE && (node->parent == 0 || ir->nodes[node->parent].kind != TA_IR_BR_TABLE)) return false;
    if (node->kind == TA_IR_IF && node->type != TA_VOID && node->type != TA_IR_NEVER && ordinal != 3) return false;
    if (node->kind == TA_IR_CALL_DEFINITION && ir->program != NULL) {
        if (node->bits > TA_IR_CALL_NAMED_INITIALIZER ||
            (node->bits != TA_IR_CALL_ARGUMENTS && node->index != TA_CALL_DISPATCH)) return false;
        if (node->index == TA_CALL_DISPATCH && node->bits == TA_IR_CALL_NAMED_INITIALIZER) {
            if (ordinal != 3 || ir->program->arity == 0 ||
                !ta_ir_same_representation(node->type, TA_DYNAMIC)) return false;
        } else if (node->index == TA_CALL_DISPATCH && node->bits == TA_IR_CALL_ARGUMENTS) {
            if (ordinal < 2 || ordinal > ir->program->arity + 2u ||
                !ta_ir_same_representation(node->type, TA_DYNAMIC)) return false;
        } else if (node->index == TA_CALL_DISPATCH || node->index == UINT32_MAX) {
            if (ordinal != ir->program->arity + 3u || !ta_ir_same_representation(node->type, TA_DYNAMIC)) return false;
        } else {
            if (node->index >= ir->program->function_count) return false;
            const ta_function *function = &ir->program->functions[node->index];
            if (ordinal != function->parameter_count || !ta_ir_same_representation(node->type, function->result_type)) return false;
        }
    }
    if (node->kind == TA_IR_CALL_INTRINSIC) {
        if (node->index >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return false;
        if (node->index >= TA_ALL_INTRINSICS) return ordinal == node->index - TA_ALL_INTRINSICS + 2u;
        uint8_t signature = ta_intrinsics[node->index].type;
        if ((!ta_signatures[signature].frame && !ta_signatures[signature].repeat_last && ordinal != ta_signatures[signature].count) ||
            ((ta_signatures[signature].frame || ta_signatures[signature].repeat_last) && ordinal < ta_signatures[signature].count)) return false;
        if (!ta_ir_same_representation(node->type, ta_signatures[signature].result)) return false;
    }
    if (ir->function != NULL && (node->kind == TA_IR_LOCAL_GET || node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE)) {
        const ta_function *function = ir->function;
        if (node->index >= function->parameter_count + function->local_count) return false;
        uint8_t declared = node->index < function->parameter_count ? function->parameter_types[node->index] :
            ta_local_type(function, node->index - function->parameter_count);
        uint8_t used = node->kind == TA_IR_LOCAL_GET ? node->type : node->variable;
        if (!ta_ir_same_representation(used, declared)) return false;
    }
    return true;
}

/* The independent verifier and preparation share validation, never cached validity.
 * Preparation alone requests symbolic facts, committed only after the entire tree passes. */
typedef struct {
    uint8_t code_needs;
    uint32_t named_initializers;
} ta_ir_preparation;

static bool ta_ir_check(const ta_ir *ir, uint32_t root, ta_ir_preparation *facts)
{
    if (!ta_ir_topology(ir, root)) return false;
    ta_ir_preparation found = {0};
    for (uint32_t at = root; at != 0;) {
        if (!ta_ir_verify_node(ir, at)) return false;
        if (facts != NULL) {
            const ta_ir_node *node = &ir->nodes[at];
            if (node->kind == TA_IR_CALL_INTRINSIC && node->index == TA_INTRINSIC_CALL_UNARY)
                found.code_needs |= TA_CODE_NEEDS_DISPATCH;
            if (node->kind == TA_IR_CALL_DEFINITION) {
                if (node->index == UINT32_MAX) found.code_needs |= TA_CODE_NEEDS_CONSTRUCT;
                else if (node->index >= TA_CALL_DISPATCH) found.code_needs |= TA_CODE_NEEDS_DISPATCH;
                if (node->index == TA_CALL_DISPATCH && node->bits == TA_IR_CALL_NAMED_INITIALIZER)
                    ++found.named_initializers;
            }
        }
        if (ir->nodes[at].first != 0) {
            at = ir->nodes[at].first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    if (facts != NULL) *facts = found;
    return true;
}

bool ta_ir_verify(const ta_ir *ir, uint32_t root)
{
    return ta_ir_check(ir, root, NULL);
}

enum { TA_IR_GUEST_PROOF_STEPS = 4096 };

typedef struct {
    uint32_t writes[TA_MAX_LOCALS];
    uint32_t remaining;
} ta_ir_guest_proof;

/* Inventory once per preparation, including detached writes. This table uses
 * the IR's local limit, not a precision-dependent cache capacity. */
static void ta_ir_guest_inventory(const ta_ir *ir, ta_ir_guest_proof *proof)
{
    ta_zero(proof, sizeof *proof);
    if (ir->function == NULL || ir->program == NULL || ir->program->linked) return;
    for (uint32_t at = 1; at < ir->count; ++at) {
        const ta_ir_node *node = &ir->nodes[at];
        if ((node->kind != TA_IR_LOCAL_SET && node->kind != TA_IR_LOCAL_TEE) ||
            node->index >= TA_MAX_LOCALS) continue;
        uint32_t *write = &proof->writes[node->index];
        *write = *write ? UINT32_MAX : at;
    }
}

/* A whole-function local is private to this activation. Only a single store
 * which completes before the read can supply its identity. In particular a
 * store in another arm, after the read, or in a block a branch can leave is
 * not an initializer proof. Counting every write also rejects loop-carried
 * mutations and copies of reassigned locals, without guessing a reaching value.
 * Detached writes may cost the proof, never manufacture one. */
static uint32_t ta_ir_guest_local(const ta_ir *ir, uint32_t read, ta_ir_guest_proof *proof)
{
    uint32_t local = ir->nodes[read].index;
    if (ir->function == NULL || local >= TA_MAX_LOCALS) return 0;
    uint32_t write = proof->writes[local];
    if (!write || write == UINT32_MAX) return 0;
    for (uint32_t at = read; ir->nodes[at].parent; at = ir->nodes[at].parent) {
        if (!proof->remaining) return 0;
        --proof->remaining;
        const ta_ir_node *parent = &ir->nodes[ir->nodes[at].parent];
        /* These bodies execute their children in order. Do not equate the
         * order of an if's arms or a branch table's cases with execution. */
        switch (parent->kind) {
            case TA_IR_SEQUENCE: case TA_IR_BLOCK: case TA_IR_LOOP:
            case TA_IR_THEN: case TA_IR_ELSE: case TA_IR_TRY_TABLE: break;
            default: continue;
        }
        for (uint32_t child = parent->first; child && child != at; child = ir->nodes[child].next) {
            if (!proof->remaining) return 0;
            --proof->remaining;
            uint32_t completed = write;
            while (completed) {
                if (!proof->remaining) return 0;
                --proof->remaining;
                if (child == completed) return ir->nodes[write].first;
                uint32_t owner = ir->nodes[completed].parent;
                if (!owner) break;
                /* Declarations have nested sequences; a captured const's
                 * shadow tee can be inside cell_init's eager operands. None
                 * of these wrappers can complete without executing the store.
                 * Labels and conditional arms deliberately stop this walk. */
                switch (ir->nodes[owner].kind) {
                    case TA_IR_SEQUENCE: case TA_IR_LOCAL_SET: case TA_IR_LOCAL_TEE:
                    case TA_IR_UNARY: case TA_IR_BINARY: case TA_IR_DROP:
                    case TA_IR_CALL_INTRINSIC: case TA_IR_CALL_DEFINITION: case TA_IR_CALL_INDIRECT:
                        completed = owner;
                        break;
                    default: completed = 0; break;
                }
            }
        }
    }
    return 0;
}

/* Follow only operations which preserve the callable. Reads of cells or fields
 * need the frontend's producer fact, never a guess about the cell or property.
 * closure_new's first argument is a table slot; its result is an object handle,
 * and closure_capture returns that same handle unchanged. Keep the slot until
 * all generic bodies have been assigned their definitions. Full and compact
 * dispatch retain receiver/callee operand order. Linked references belong to
 * their running module, not this local table. */
static uint32_t ta_ir_guest_slot(const ta_ir *ir, const ta_ir_node *node, ta_ir_guest_proof *proof)
{
    if (ir->program == NULL || ir->program->linked || node->kind != TA_IR_CALL_DEFINITION ||
        node->index != TA_CALL_DISPATCH || !node->first || !ir->nodes[node->first].next) return 0;
    /* Identity and all predecessor walks share one bound per dispatch. A
     * difficult proof becomes unknown, never a preparation failure. */
    proof->remaining = TA_IR_GUEST_PROOF_STEPS;
    uint32_t at = ir->nodes[node->first].next;
    while (at && proof->remaining) {
        --proof->remaining;
        const ta_ir_node *callee = &ir->nodes[at];
        uint32_t slot = 0;
        if ((callee->kind == TA_IR_I64_CONST && ta_tag_kind(callee->bits) == TA_FUNCTION) ||
            (callee->kind == TA_IR_I32_CONST && callee->type == TA_FUNCTION)) slot = (uint32_t)callee->bits;
        else if (callee->kind == TA_IR_CALL_INTRINSIC && callee->callable_slot) slot = callee->callable_slot;
        else if (callee->kind == TA_IR_SEQUENCE && callee->last) { at = callee->last; continue; }
        else if (callee->kind == TA_IR_LOCAL_TEE) { at = callee->first; continue; }
        else if (callee->kind == TA_IR_LOCAL_GET) { at = ta_ir_guest_local(ir, at, proof); continue; }
        else if (callee->kind == TA_IR_UNARY && callee->opcode == TA_IR_OP_I32_WRAP_I64) {
            at = callee->first;
            continue;
        } else if (callee->kind == TA_IR_BINARY && callee->opcode == TA_IR_OP_I64_OR) {
            const ta_ir_node *first = &ir->nodes[callee->first], *last = &ir->nodes[callee->last];
            const ta_ir_node *tag = first->kind == TA_IR_I64_CONST ? first : last;
            const ta_ir_node *value = tag == first ? last : first;
            if (tag->kind != TA_IR_I64_CONST || tag->bits != ta_tag_prefix(TA_FUNCTION) ||
                value->kind != TA_IR_UNARY || value->opcode != TA_IR_OP_I64_EXTEND_I32_U) return 0;
            at = value->first;
            continue;
        } else if (callee->kind == TA_IR_CALL_INTRINSIC && callee->index == TA_INTRINSIC_CLOSURE_CAPTURE) {
            at = callee->first;
            continue;
        } else if (callee->kind == TA_IR_CALL_INTRINSIC && callee->index == TA_INTRINSIC_CLOSURE_NEW) {
            const ta_ir_node *target = &ir->nodes[callee->first];
            if (target->kind == TA_IR_I32_CONST) slot = (uint32_t)target->bits;
        }
        /* Negative function references name closure objects, never table slots. */
        return slot >= TA_FIRST_GUEST_SLOT && slot <= INT32_MAX ? slot : 0;
    }
    return 0;
}

static void ta_ir_prepare_callables(ta_ir *ir, uint32_t root)
{
    ta_ir_guest_proof proof;
    ta_ir_guest_inventory(ir, &proof);
    for (uint32_t at = root; at != 0;) {
        ta_ir_node *node = &ir->nodes[at];
        if (node->kind == TA_IR_CALL_DEFINITION && node->index == TA_CALL_DISPATCH)
            node->callable_slot = ta_ir_guest_slot(ir, node, &proof);
        if (node->first) { at = node->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
}

bool ta_ir_prepare(ta_ir *ir, uint32_t *root, bool optimize)
{
    ir->code_needs = 0;
    ir->named_initializers = 0;
    /* Derived dispatch facts are never inputs to another preparation, including
     * failed retries and trees whose formerly reachable calls were detached. */
    for (uint32_t at = 1; at < ir->count; ++at)
        if (ir->nodes[at].kind == TA_IR_CALL_DEFINITION) ir->nodes[at].callable_slot = 0;
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return false;
    if (optimize && !ta_ir_optimize(ir, root)) return false;
    if (!ta_ir_represent(ir)) return false;
    if (optimize) {
        if (!ta_ir_rewrite(ir, root)) return false;
        ta_ir_share_boxes(ir, *root);
    }
    ta_ir_preparation facts = {0};
    if (ir->failed || !ta_ir_check(ir, *root, &facts)) return ir->failed = true, false;
    ta_ir_prepare_callables(ir, *root);
    ir->code_needs = facts.code_needs;
    ir->named_initializers = facts.named_initializers;
    return true;
}
