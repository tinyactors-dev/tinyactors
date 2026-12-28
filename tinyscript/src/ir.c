/* The machine assembler and diagnostic printer. */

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

/* Room for `room` more nodes, doubling the array as often as that takes, in one block. */
static bool ta_ir_grow(ta_ir *ir, uint32_t room)
{
    uint32_t count = ir->count ? ir->count : 1;
    if (room > UINT32_MAX - count) return false;
    uint32_t capacity = ir->capacity ? ir->capacity : TA_IR_FIRST_CAPACITY;
    while (capacity < count + room && capacity <= UINT32_MAX / 2) capacity *= 2;
    if (capacity < count + room || capacity <= ir->capacity) return false;
    ta_ir_node *nodes = ta_grow_table(ir->arena, (ta_bytes){(const uint8_t *)ir->nodes, (size_t)ir->count * sizeof *nodes},
                                      (size_t)capacity * sizeof *nodes);
    if (nodes == NULL) return false;
    ir->nodes = nodes;
    ir->capacity = capacity;
    if (ir->count == 0) ir->count = 1; /* Index 0 is no node. */
    ir->top = ir->arena->capacity;
    return true;
}

bool ta_ir_reserve(ta_ir *ir, uint32_t room)
{
    if (ir->failed) return false;
    uint32_t count = ir->count ? ir->count : 1; /* Index 0 is no node. */
    return (count <= ir->capacity && room <= ir->capacity - count) || ta_ir_grow(ir, room);
}

uint32_t ta_ir_add(ta_ir *ir, ta_ir_node node)
{
    if (ir->failed) return 0;
    if (node.kind == TA_IR_NONE || node.kind >= TA_IR_KIND_COUNT) return ir->failed = true, 0;
    if (ir->count >= ir->capacity && !ta_ir_grow(ir, 1)) {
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

const ta_ir_result_shape *ta_ir_result_shape_make(ta_arena *arena, uint8_t count, const uint8_t *types)
{
    if (arena == NULL || types == NULL || count < 2 || count > TA_LITERAL_FIELDS) return NULL;
    ta_ir_result_shape *shape = ta_allocate(arena, sizeof *shape + count, _Alignof(ta_ir_result_shape));
    if (shape == NULL) return NULL;
    shape->count = count;
    ta_copy(shape->types, types, count);
    return shape;
}

void ta_ir_attach(ta_ir *ir, uint32_t parent, uint32_t child)
{
    if (child == 0 || ir->failed) return;
    if (parent == 0 || parent >= ir->count || child >= ir->count || parent == child || ir->nodes[child].parent != 0) {
        ir->failed = true;
        return;
    }
    for (uint32_t ancestor = ir->nodes[parent].parent; ancestor != 0; ancestor = ir->nodes[ancestor].parent)
        if (ancestor == child) {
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
    if (type == TA_ARRAY && node->kind == TA_IR_UNARY && node->opcode == TA_IR_OP_I32_WRAP_I64 && node->parent == 0 &&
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

uint32_t ta_ir_tag_guard(ta_ir *ir, uint32_t value, uint8_t want)
{
    uint64_t mask = want == TA_NUMBER ? UINT64_C(0xffffff0000000000) : UINT64_C(0xffffffff00000000);
    uint64_t prefix = want == TA_NUMBER ? UINT64_C(0xfff9000000000000) : ta_tag_prefix(want);
    uint32_t masked = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_I64_AND,
        .type = TA_DYNAMIC,
        .left = value,
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = mask, .type = TA_DYNAMIC}),
    });
    return ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = want == TA_NUMBER ? TA_IR_OP_I64_NE : TA_IR_OP_I64_EQ,
        .type = TA_BOOLEAN,
        .left = masked,
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = prefix, .type = TA_DYNAMIC}),
    });
}

uint8_t ta_ir_representation(uint8_t type)
{
    if (type == TA_I64) return TA_DYNAMIC;
    if (type == TA_SYMBOL || type == TA_BIGINT || type == TA_NULL || type == TA_STRING || ta_object_type(type)) return TA_BOOLEAN;
    return type;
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

static void ta_ir_print_operands(const ta_ir *ir, uint32_t at, ta_writer *writer)
{
    const ta_ir_node *node = &ir->nodes[at];
    const ta_ir_kind *kind = &ta_ir_kinds[node->kind];
    for (uint32_t i = 0; i < kind->operand_count; ++i) {
        uint8_t operand = kind->operands[i];
        uint64_t value = ta_ir_operand_value(node, operand);
        ta_write_byte(writer, ' ');
        if (operand == TA_IR_OPERAND_LABEL) {
            ta_write_decimal(writer, node->target);
        } else if (operand == TA_IR_OPERAND_OPCODE) {
            const char *name = ta_ir_opcodes[node->opcode].name;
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
    if (node->kind == TA_IR_CALL_DEFINITION && node->index == TA_CALL_DISPATCH) {
        static const char *const reasons[] = {
            [TA_DIRECT] = "unselected", [TA_NO_ORIGIN] = "unknown-target", [TA_RECEIVER] = "receiver",
            [TA_ARGUMENT_TYPE] = "argument-type", [TA_ARITY] = "arity", [TA_PARAMETER_FORM] = "parameters",
            [TA_SUSPENDING] = "suspending", [TA_CLASS_CALL] = "class", [TA_UNSETTLED] = "unsettled",
            [TA_CALL_SHAPE] = "call-shape", [TA_OPTIONAL_CALL] = "optional", [TA_VOID_RESULT] = "void-result"
        };
        ta_write_text(writer, " dispatch=");
        ta_write_text(writer, node->bits == TA_IR_CALL_ARGUMENTS ? reasons[node->refusal] : "frame");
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
