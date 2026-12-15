/* The intermediate representation (d-typed-ir): the node array, the representation pass, and the
 * emitter and printer, which run the steps spec/ir.xsl generates (d-ir-steps). */
#include "ir.h"

enum { TA_IR_FIRST_CAPACITY = 64 };

void ta_ir_begin(ta_ir *ir, ta_arena *arena)
{
    *ir = (ta_ir){.arena = arena, .saved = arena->capacity, .top = arena->capacity, .result = TA_VOID};
}

void ta_ir_fix_global(ta_ir *ir, uint32_t global)
{
    for (uint32_t at = 0; at < ir->fixed_count; ++at)
        if (ir->fixed[at] == global) return;
    if (ir->fixed_count < TA_IR_FIXED_GLOBALS) ir->fixed[ir->fixed_count++] = global;
}

void ta_ir_end(ta_ir *ir)
{
    /* Every block the array took lies between the top it left and the top before it began. */
    if (ir->arena != NULL && ir->arena->capacity == ir->top) ir->arena->capacity = ir->saved;
    *ir = (ta_ir){.exhausted = ir->exhausted}; /* Kept for the refusal's report (ta_tree_bug_at). */
}

static bool ta_ir_grow(ta_ir *ir)
{
    uint32_t capacity = ir->capacity ? ir->capacity * 2 : TA_IR_FIRST_CAPACITY;
    if (capacity <= ir->capacity) return false;
    ta_ir_node *nodes = ta_grow_table(ir->arena, (ta_bytes){(const uint8_t *)ir->nodes, (size_t)ir->count * sizeof *nodes},
                                      (size_t)capacity * sizeof *nodes);
    if (nodes == NULL) return false;
    ir->nodes = nodes;
    ir->capacity = capacity;
    if (ir->count == 0) ir->count = 1; /* Index 0 is no node. */
    ir->top = ir->arena->capacity;
    return true;
}

uint32_t ta_ir_add(ta_ir *ir, ta_ir_node node)
{
    if (ir->failed) return 0;
    if (ir->count >= ir->capacity && !ta_ir_grow(ir)) {
        ir->failed = ir->exhausted = true;
        return 0;
    }
    const ta_ir_kind *kind = &ta_ir_kinds[node.kind];
    if (kind->result == TA_IR_RESULT_FIXED) node.type = kind->type;
    else if (kind->result == TA_IR_RESULT_VARIABLE) node.type = node.variable;
    else if (node.type == 0 && kind->type == TA_IR_FROM_OPCODE) node.type = ta_ir_opcodes[node.opcode].result;
    else if (node.type == 0) node.type = kind->type;
    node.parent = node.first = node.last = node.next = 0;
    ir->nodes[ir->count] = node;
    return ir->count++;
}

void ta_ir_attach(ta_ir *ir, uint32_t parent, uint32_t child)
{
    if (child == 0 || ir->failed) return;
    if (parent == 0 || parent >= ir->count || child >= ir->count || ir->nodes[child].parent != 0) {
        ir->failed = true;
        return;
    }
    ta_ir_node *nodes = ir->nodes;
    if (ta_ir_kinds[nodes[child].kind].result == TA_IR_RESULT_PARENT) nodes[child].type = nodes[parent].type;
    nodes[child].parent = parent;
    if (nodes[parent].last) nodes[nodes[parent].last].next = child;
    else nodes[parent].first = child;
    nodes[parent].last = child;
}

void ta_ir_attach_all(ta_ir *ir, uint32_t parent, ta_ir_children children)
{
    for (uint32_t i = 0; i < children.count; ++i) {
        if (children.nodes[i] == 0) ir->failed = true;
        ta_ir_attach(ir, parent, children.nodes[i]);
    }
}

uint32_t ta_ir_box(ta_ir *ir, uint32_t value, uint32_t site)
{
    if (value == 0 || ir->failed) return 0;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_DYNAMIC || type == TA_IR_NEVER) return value;
    /* An array unwrapped from its tagged word (a module const's, a class's field list): the word. */
    ta_ir_node *node = &ir->nodes[value];
    if (type == TA_ARRAY && node->kind == TA_IR_UNARY && node->opcode == TA_OP_I32_WRAP_I64 && node->parent == 0 &&
        ir->nodes[node->first].type == TA_DYNAMIC) {
        uint32_t word = node->first;
        node->first = node->last = 0;
        ir->nodes[word].parent = ir->nodes[word].next = 0;
        return word;
    }
    if (type == TA_NUMBER) return ta_ir_box_number(ir, (ta_ir_box_number_parameters){.value = value, .site = site});
    if (type == TA_VOID) return ta_ir_box_void(ir, (ta_ir_box_void_parameters){.value = value, .site = site});
    return ta_ir_box_handle(ir, (ta_ir_box_handle_parameters){.value = value, .kind = type, .site = site});
}

/* The WebAssembly type a type code is carried in; a node that never completes leaves nothing. */
static uint8_t ta_ir_wasm(uint8_t type)
{
    return type == TA_IR_NEVER ? TA_VOID : ta_wasm_type(type);
}

/* The rule of a node's child at position ordinal: a list rule takes every child from its own on. */
static const ta_ir_rule *ta_ir_rule_of(const ta_ir_kind *kind, uint32_t ordinal)
{
    if (kind->rule_count == 0) return NULL;
    uint32_t index = ordinal < kind->rule_count ? ordinal : kind->rule_count - 1u;
    const ta_ir_rule *rule = &ta_ir_rules[kind->first_rule + index];
    return ordinal < kind->rule_count || rule->list ? rule : NULL;
}

/* What a node expects of its child: a type code, or TA_IR_EXPECT_ANY. */
typedef struct {
    uint32_t node, child, ordinal;
} ta_ir_edge;

static uint8_t ta_ir_expected(const ta_ir *ir, ta_ir_edge edge)
{
    const ta_ir_node *node = &ir->nodes[edge.node];
    const ta_ir_rule *rule = ta_ir_rule_of(&ta_ir_kinds[node->kind], edge.ordinal);
    if (rule == NULL) return 0;
    switch (rule->expects) {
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

/* The conversion of the child at its place, linked where the child was. */
typedef struct {
    uint32_t parent, previous, child;
} ta_ir_place;

static uint32_t ta_ir_conversion(ta_ir *ir, uint32_t child, uint8_t want)
{
    uint8_t have = ir->nodes[child].type;
    if (want == TA_VOID) return ta_ir_drop(ir, (ta_ir_drop_fields){.value = child});
    if (want == TA_DYNAMIC) return ta_ir_box(ir, child, 0);
    if (have != TA_DYNAMIC) return 0;
    if (ta_ir_wasm(want) == TA_NUMBER) return ta_ir_unbox_number(ir, (ta_ir_unbox_number_parameters){.value = child});
    if (ta_ir_wasm(want) == TA_BOOLEAN)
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
            else if (want != TA_IR_EXPECT_ANY && have != TA_IR_NEVER && ta_ir_wasm(want) != ta_ir_wasm(have))
                child = ta_ir_convert(ir, (ta_ir_place){node, previous, child}, want);
            previous = child;
            child = next;
        }
    }
    return !ir->failed;
}

/* The position of child among its parent's children. */
static uint32_t ta_ir_ordinal(const ta_ir *ir, uint32_t parent, uint32_t child)
{
    uint32_t ordinal = 0;
    for (uint32_t at = ir->nodes[parent].first; at != 0 && at != child; at = ir->nodes[at].next) ++ordinal;
    return ordinal;
}

/* The branch depth from node to the label target: the labels the walk up meets before it, each
 * counted where its kind opens it (an if's condition is outside its label). UINT32_MAX when the
 * target is no label around the node. */
static uint32_t ta_ir_depth(const ta_ir *ir, uint32_t node, uint32_t target)
{
    uint32_t depth = 0;
    for (uint32_t from = node, at = ir->nodes[node].parent; at != 0; from = at, at = ir->nodes[at].parent) {
        const ta_ir_kind *kind = &ta_ir_kinds[ir->nodes[at].kind];
        bool inside = kind->opens && ta_ir_ordinal(ir, at, from) >= kind->opens_after;
        if (at == target) return inside ? depth : UINT32_MAX;
        if (inside) ++depth;
    }
    return UINT32_MAX;
}

static uint64_t ta_ir_operand_value(const ta_ir_node *node, uint8_t operand)
{
    switch (ta_ir_operands[operand].field) {
        case TA_IR_FIELD_INDEX: return node->index;
        case TA_IR_FIELD_TARGET: return node->target;
        case TA_IR_FIELD_OPCODE: return node->opcode;
        case TA_IR_FIELD_VARIABLE: return node->variable;
        default: return node->bits;
    }
}

/* One step of a node's bytes; false when the node is wrong (a label it is not inside), or when the
 * workspace has no room for a call or throw site (exhausted: a LIMIT, not a full image). */
static bool ta_ir_write_step(ta_ir *ir, ta_body *body, uint32_t at)
{
    const ta_ir_node *node = &ir->nodes[at];
    const ta_ir_step *step = &ta_ir_steps[ta_ir_kinds[node->kind].first_step + node->step];
    ta_writer *writer = &body->writer;
    bool operand = step->action >= TA_IR_STEP_UNSIGNED && step->action <= TA_IR_STEP_DEPTH;
    uint64_t value = operand ? ta_ir_operand_value(node, step->argument) : 0;
    switch (step->action) {
        case TA_IR_STEP_OPCODE: ta_write_byte(writer, step->from_node ? node->opcode : step->argument); return true;
        case TA_IR_STEP_BLOCK_TYPE: ta_write_byte(writer, ta_ir_wasm(node->type)); return true;
        case TA_IR_STEP_UNSIGNED: ta_write_unsigned(writer, (uint32_t)value); return true;
        case TA_IR_STEP_SIGNED: ta_write_signed(writer, (int32_t)(uint32_t)value); return true;
        case TA_IR_STEP_SIGNED64: ta_write_signed64(writer, value); return true;
        case TA_IR_STEP_DOUBLE: ta_write_double(writer, ((ta_binary64){.bits = value}).number); return true;
        case TA_IR_STEP_BYTE: ta_write_byte(writer, step->argument); return true;
        case TA_IR_STEP_CALL_INTRINSIC: ta_intrinsic_call(body, node->index); return true;
        case TA_IR_STEP_CALL_DEFINITION:
            if (!ta_definition_call(body, node->index)) return ir->exhausted = true, false;
            return true;
        case TA_IR_STEP_MARK:
            if (node->site != 0 && !ta_mark_token(body, node->site - 1u)) return ir->exhausted = true, false;
            return true;
        case TA_IR_STEP_DEPTH: {
            uint32_t depth = ta_ir_depth(ir, at, (uint32_t)value);
            if (depth == UINT32_MAX) return false;
            ta_write_unsigned(writer, depth);
            return true;
        }
        default: return true; /* open and close write nothing */
    }
}

static void ta_ir_enter(ta_ir *ir, uint32_t node)
{
    ir->nodes[node].step = 0;
    ir->nodes[node].cursor = ir->nodes[node].first;
}

/* The calls the tree's WebAssembly would make, with nothing written: its intrinsics imported and
 * its definitions' call sites listed, as ta_ir_emit does, for a body register code stands in for. */
static bool ta_ir_record_calls(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    body->calls_only = true;
    for (uint32_t at = root; at != 0 && !body->writer.failed;) {
        const ta_ir_node *node = &ir->nodes[at];
        const ta_ir_kind *kind = &ta_ir_kinds[node->kind];
        for (uint32_t step = 0; step < kind->step_count; ++step) {
            uint8_t action = ta_ir_steps[kind->first_step + step].action;
            if (action == TA_IR_STEP_CALL_INTRINSIC) ta_intrinsic_call(body, node->index);
            else if (action == TA_IR_STEP_CALL_DEFINITION && !ta_definition_call(body, node->index)) {
                body->calls_only = false;
                return ir->failed = ir->exhausted = true, false;
            }
        }
        if (node->first != 0) {
            at = node->first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    body->calls_only = false;
    return !body->writer.failed;
}

bool ta_ir_emit_code(ta_ir *ir, ta_body *body, uint32_t root)
{
    uint32_t target = body->program->target;
    bool registers = body->bc_series == NULL &&
        (target == TA_TINYSCRIPT_TARGET_DEFAULT || target == TA_TINYSCRIPT_TARGET_BYTECODE);
    body->function->bc_only = registers && ta_ir_emit_bc(ir, body, root);
    if (body->function->bc_only) {
        if (!ta_ir_record_calls(ir, body, root)) return false;
        ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
        return !body->writer.failed;
    }
    if (registers) {
        if (body->place && body->place->compilation->status == TA_TINYSCRIPT_OK)
            ta_fail(body->place->compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"function exceeds the register bytecode frame limit",
                    body->place->source_index, body->place->offset, {0}});
        return false;
    }
    if (!ta_ir_emit(ir, body, root)) return false;
    /* The WebAssembly target, or a tree of a series: the body, and register code beside it when the
     * walk gives some. A function the walk declines has none, and runs on its body; the compile
     * refuses one a --target wasm module could only run on register code (ta_runs_on_registers). */
    if (!registers && !ta_ir_emit_bc(ir, body, root))
        return !body->writer.failed && (body->bc_series != NULL || body->function->bc_code.length == 0);
    return !body->writer.failed;
}

bool ta_ir_emit(ta_ir *ir, ta_body *body, uint32_t root)
{
    if (ir->failed || root == 0 || root >= ir->count) return false;
    uint32_t at = root;
    ta_ir_enter(ir, root);
    while (!body->writer.failed) {
        ta_ir_node *node = &ir->nodes[at];
        const ta_ir_kind *kind = &ta_ir_kinds[node->kind];
        if (node->step == kind->step_count) {
            if (at == root) return true;
            at = node->parent;
            continue;
        }
        uint8_t action = ta_ir_steps[kind->first_step + node->step].action;
        if (action == TA_IR_STEP_CHILD || action == TA_IR_STEP_CHILDREN) {
            /* A child step takes one child, or none when an optional one is absent; children
             * takes each in turn and ends when none is left. */
            uint32_t child = node->cursor;
            if (action == TA_IR_STEP_CHILD || child == 0) ++node->step;
            if (child == 0) continue;
            node->cursor = ir->nodes[child].next;
            ta_ir_enter(ir, child);
            at = child;
            continue;
        }
        if (!ta_ir_write_step(ir, body, at)) {
            ir->failed = true;
            return false;
        }
        ++ir->nodes[at].step;
    }
    return false;
}

static void ta_ir_write_hex(ta_writer *writer, uint64_t bits)
{
    static const char digits[] = "0123456789abcdef";
    ta_write_text(writer, "0x");
    for (int shift = 60; shift >= 0; shift -= 4) ta_write_byte(writer, (uint8_t)digits[(bits >> shift) & 15u]);
}

static void ta_ir_print_type(ta_writer *writer, uint8_t type)
{
    const char *name = ta_ir_type_names[type];
    if (name != NULL) ta_write_text(writer, name);
    else {
        ta_write_text(writer, "type ");
        ta_write_decimal(writer, type);
    }
}

/* A node's operands after its name: a label as its depth, an opcode and an intrinsic by name,
 * constants as written. */
static void ta_ir_print_operands(const ta_ir *ir, uint32_t at, ta_writer *writer)
{
    const ta_ir_node *node = &ir->nodes[at];
    const ta_ir_kind *kind = &ta_ir_kinds[node->kind];
    for (uint32_t i = 0; i < kind->operand_count; ++i) {
        uint8_t operand = kind->operands[i];
        uint64_t value = ta_ir_operand_value(node, operand);
        ta_write_byte(writer, ' ');
        if (operand == TA_IR_OPERAND_LABEL) {
            uint32_t depth = ta_ir_depth(ir, at, node->target);
            if (depth == UINT32_MAX) ta_write_text(writer, "?");
            else ta_write_decimal(writer, depth);
        } else if (operand == TA_IR_OPERAND_OPCODE) {
            const char *name = ta_instructions[node->opcode].name;
            ta_write_text(writer, name ? name : "?");
        } else if (operand == TA_IR_OPERAND_INTRINSIC && node->index < TA_ALL_INTRINSICS) {
            ta_write_text(writer, ta_intrinsics[node->index].name);
        } else if (operand == TA_IR_OPERAND_INTRINSIC && node->index < TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) {
            ta_write_text(writer, ta_intrinsics[TA_INTRINSIC_SHAPE_LITERAL].name);
        } else if (operand == TA_IR_OPERAND_VARIABLE) {
            ta_ir_print_type(writer, node->variable);
        } else if (operand == TA_IR_OPERAND_I32) {
            int32_t number = (int32_t)(uint32_t)value;
            if (number < 0) ta_write_byte(writer, '-');
            ta_write_decimal(writer, number < 0 ? 0u - (uint32_t)number : (uint32_t)number);
        } else if (operand == TA_IR_OPERAND_I64 || operand == TA_IR_OPERAND_F64) {
            ta_ir_write_hex(writer, value);
        } else ta_write_decimal(writer, (uint32_t)value);
    }
}

void ta_ir_print(const ta_ir *ir, uint32_t root, ta_writer *writer)
{
    if (root == 0 || root >= ir->count) return;
    uint32_t at = root, level = 0;
    for (;;) {
        const ta_ir_node *node = &ir->nodes[at];
        for (uint32_t i = 0; i < level; ++i) ta_write_text(writer, "  ");
        ta_write_text(writer, ta_ir_kinds[node->kind].name);
        ta_ir_print_operands(ir, at, writer);
        ta_write_text(writer, " : ");
        ta_ir_print_type(writer, node->type);
        ta_write_byte(writer, '\n');
        if (node->first != 0) {
            at = node->first;
            ++level;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) {
            at = ir->nodes[at].parent;
            --level;
        }
        if (at == root) return;
        at = ir->nodes[at].next;
    }
}
