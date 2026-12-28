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
    if (node->kind == TA_IR_RETURN && ir->result_shape != NULL) return 0;
    if (node->kind == TA_IR_RETURN_MULTI) {
        if (ir->result_shape == NULL || edge.ordinal >= ir->result_shape->count) return 0;
        return ir->result_shape->types[edge.ordinal];
    }
    if (node->kind == TA_IR_CALL_MULTI) {
        if (ir->program == NULL || node->index >= ir->program->function_count) return 0;
        const ta_function *function = &ir->program->functions[node->index];
        if (function->result_shape == NULL || function->result_shape->count < 2) return 0;
        if (edge.ordinal < function->parameter_count) return function->parameter_types[edge.ordinal];
        return edge.ordinal < function->parameter_count + function->result_shape->count ? TA_VOID : 0;
    }
    switch (rule->expects) {
        case TA_IR_EXPECT_ANY: {
            if (node->kind != TA_IR_CALL_DEFINITION || ir->program == NULL) return TA_IR_EXPECT_ANY;
            if ((node->index == TA_CALL_DISPATCH || ta_call_closure(node->index)) && node->bits != TA_IR_CALL_FRAME)
                return TA_DYNAMIC;
            if (node->index == TA_CALL_DISPATCH || node->index == UINT32_MAX)
                return edge.ordinal < ir->program->arity + 2u ? TA_DYNAMIC :
                    edge.ordinal == ir->program->arity + 2u ? TA_BOOLEAN : 0;
            if (node->index >= ir->program->function_count) return 0;
            const ta_function *function = &ir->program->functions[node->index];
            if (function->result_shape != NULL) return 0;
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

/* A private multi-result entry has at least two ordered result lanes and never enters an
 * exported, rebound, addressed or generic-callable path. */
static bool ta_ir_private_result_entry_ok(const ta_ir *ir, const ta_function *function)
{
    if (function == NULL || function->result_shape == NULL ||
        function->result_shape->count < 2 || function->result_shape->count > TA_LITERAL_FIELDS) return false;
    if (function->exported || function->rebound || function->closure_entry || function->wrapper ||
        function->generator || function->async) return false;
    /* Specialization variants live past the definitions and closures the addressed table covers;
     * a variant is never addressable itself and its own flags above keep it private. */
    if (function->specialization == NULL && ir->program != NULL && ir->program->functions != NULL &&
        ir->program->addressed != NULL) {
        uintptr_t base = (uintptr_t)ir->program->functions, address = (uintptr_t)function;
        if (address >= base && (address - base) % sizeof *function == 0) {
            uint32_t index = (uint32_t)((address - base) / sizeof *function);
            uint32_t definitions = ir->program->definitions + ir->program->closure_count;
            if (index < definitions && ir->program->addressed[index]) return false;
        }
    }
    return true;
}

static bool ta_ir_result_shape_same(const ta_ir_result_shape *left, const ta_ir_result_shape *right)
{
    return left == right || (left != NULL && right != NULL && left->count == right->count &&
        (left->count == 0 || ta_equal((ta_bytes){left->types, left->count}, (ta_bytes){right->types, right->count})));
}

static bool ta_ir_local_declared(const ta_ir *ir, uint32_t local, uint8_t type)
{
    if (ir->function == NULL) return false;
    const ta_function *function = ir->function;
    if (local >= function->parameter_count + function->local_count) return false;
    uint8_t declared = local < function->parameter_count ? function->parameter_types[local] :
        ta_local_type(function, local - function->parameter_count);
    return ta_ir_representation(declared) == ta_ir_representation(type);
}

static bool ta_ir_reads_local_in(const ta_ir *ir, uint32_t root, uint32_t local)
{
    if (root == 0) return false;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_GET && entry->index == local) return true;
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return false;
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
    if (node->kind == TA_IR_RETURN && (ir->result_shape != NULL || (node->first == 0 && ir->result != TA_VOID))) return false;
    if (node->kind == TA_IR_RETURN_MULTI) {
        if (ir->result_shape == NULL || ir->function == NULL || !ta_ir_private_result_entry_ok(ir, ir->function) ||
            !ta_ir_result_shape_same(ir->result_shape, ir->function->result_shape) ||
            ordinal != ir->result_shape->count) return false;
    }
    if (node->kind == TA_IR_LOCAL_TARGET) {
        if (ir->function == NULL || node->parent == 0 || ir->nodes[node->parent].kind != TA_IR_CALL_MULTI ||
            node->index < ir->function->parameter_count || !ta_ir_local_declared(ir, node->index, node->variable)) return false;
        const ta_ir_node *call = &ir->nodes[node->parent];
        if (ir->program == NULL || call->index >= ir->program->function_count) return false;
        const ta_function *callee = &ir->program->functions[call->index];
        if (callee->result_shape == NULL || callee->result_shape->count < 2) return false;
        uint32_t position = 0;
        for (uint32_t child = call->first; child != 0 && child != at; child = ir->nodes[child].next) ++position;
        if (position < callee->parameter_count) return false;
        uint32_t target = position - callee->parameter_count;
        if (target >= callee->result_shape->count || node->variable != callee->result_shape->types[target]) return false;
    }
    if (node->kind == TA_IR_CALL_MULTI) {
        if (ir->function == NULL || ir->program == NULL || node->index >= ir->program->function_count) return false;
        const ta_function *callee = &ir->program->functions[node->index];
        if (!ta_ir_private_result_entry_ok(ir, callee) || callee->result_shape->count < 2 ||
            ordinal != callee->parameter_count + callee->result_shape->count) return false;
        uint32_t child = node->first;
        for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
            if (child == 0) return false;
            child = ir->nodes[child].next;
        }
        uint32_t seen = 0;
        for (; child != 0; child = ir->nodes[child].next, ++seen) {
            if (ir->nodes[child].kind != TA_IR_LOCAL_TARGET || seen >= callee->result_shape->count) return false;
            uint32_t local = ir->nodes[child].index;
            if (local < ir->function->parameter_count) return false;
            for (uint32_t previous = node->first; previous != child; previous = ir->nodes[previous].next)
                if (ir->nodes[previous].kind == TA_IR_LOCAL_TARGET && ir->nodes[previous].index == local) return false;
            for (uint32_t argument = node->first; argument != child; argument = ir->nodes[argument].next)
                if (ir->nodes[argument].kind != TA_IR_LOCAL_TARGET && ta_ir_reads_local_in(ir, argument, local)) return false;
        }
    }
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
        } else if (ta_call_closure(node->index)) { /* A known-count dispatch's operands (TA_CALL_CLOSURE). */
            if (node->index - TA_CALL_CLOSURE >= ir->program->closure_count || ordinal < 2 || ordinal > ir->program->arity + 2u ||
                ordinal - 2u >= TA_CLOSURE_ADAPTERS || !ta_ir_same_representation(node->type, TA_DYNAMIC)) return false;
        } else if (node->index == TA_CALL_DISPATCH || node->index == UINT32_MAX) {
            if (ordinal != ir->program->arity + 3u || !ta_ir_same_representation(node->type, TA_DYNAMIC)) return false;
        } else {
            if (node->index >= ir->program->function_count) return false;
            const ta_function *function = &ir->program->functions[node->index];
            if (function->result_shape != NULL || ordinal != function->parameter_count ||
                !ta_ir_same_representation(node->type, function->result_type)) return false;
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
    if (ir->function != NULL && ir->function->result_shape != NULL) {
        if (!ta_ir_private_result_entry_ok(ir, ir->function) ||
            !ta_ir_result_shape_same(ir->result_shape, ir->function->result_shape)) return false;
    } else if (ir->result_shape != NULL) return false;
    ta_ir_preparation found = {0};
    for (uint32_t at = root; at != 0;) {
        if (!ta_ir_verify_node(ir, at)) return false;
        if (facts != NULL) {
            const ta_ir_node *node = &ir->nodes[at];
            if (node->kind == TA_IR_CALL_INTRINSIC && node->index == TA_INTRINSIC_CALL_UNARY)
                found.code_needs |= TA_CODE_NEEDS_DISPATCH;
            if (node->kind == TA_IR_CALL_DEFINITION) {
                if (node->index == UINT32_MAX) found.code_needs |= TA_CODE_NEEDS_CONSTRUCT;
                /* A closure's call is a dispatch call in register bytecode (TA_CALL_CLOSURE). */
                else if (node->index >= TA_CALL_DISPATCH || ta_call_closure(node->index)) found.code_needs |= TA_CODE_NEEDS_DISPATCH;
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
    if (ir->result_shape != NULL) {
        bool falls = false;
        if (!ta_ir_falls_through(ir, root, &falls) || falls) return false;
    }
    if (facts != NULL) *facts = found;
    return true;
}

bool ta_ir_verify(const ta_ir *ir, uint32_t root)
{
    return ta_ir_check(ir, root, NULL);
}

bool ta_ir_prepare(ta_ir *ir, uint32_t *root, bool optimize)
{
    ir->code_needs = 0;
    ir->named_initializers = 0;
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return false;
    if (optimize && !ta_ir_optimize(ir, root)) return false;
    if (!ta_ir_represent(ir)) return false;
    if (optimize) {
        if (!ta_ir_rewrite(ir, root)) return false;
        ta_ir_share_boxes(ir, *root);
    }
    ta_ir_preparation facts = {0};
    if (ir->failed || !ta_ir_check(ir, *root, &facts)) return ir->failed = true, false;
    ir->code_needs = facts.code_needs;
    ir->named_initializers = facts.named_initializers;
    return true;
}
